// pio-testcard: firmware/testcard's real HSTX/DVI video pipeline and
// double-buffered framebuffer, combined with firmware/mirror_debug's
// PIO-based SPI0 slave receiver -- see this project's own CMakeLists.txt
// comment and hexigfx-mirror-status memory (2026-09-19) for the full
// history. Where testcard/src/main.c's own receiver spoke the OLDER
// badge_app/app.py synthetic-frame protocol (mode 3, an 8-byte 0xA55A
// marker, no real CS framing), this firmware speaks hazanjon's REAL
// `flow3r_bsp_display_mirror.c` protocol from badge-2024-software: mode 0
// (CPOL=0, CPHA=0), a real 4-byte "TDHD" header, one continuous CS-low
// burst per whole frame (header immediately followed by the raw 240x240
// RGB565 pixel payload, CS only deasserting once the whole frame is
// sent) -- exactly what mirror_debug proved receives correctly on real
// hardware via a from-scratch PIO program instead of the RP2350's own
// hardware SPI0/PL022 peripheral (which loses byte-alignment mid-burst
// and never recovers -- proven via a real logic-analyzer capture plus a
// fine-grained SSPSR/DMA trace, see spi_slave_rx.pio's own comment).
//
// Board: Metro RP2350 by default, same bench rig as testcard/mirror_debug
// (SPI0 on GPIO20-23, HSTX on GPIO12-19, I2C0/EEPROM emulation on GPIO4/5
// -- see eeprom_i2c.h). Or, with -DHEXI_BOARD=feather, an Adafruit Feather
// RP2350 + HSTX: same HSTX and I2C0 pins, SPI slave moved to GPIO9-11 and
// the NeoPixel to GPIO21 (see PIN_MOSI below). Carries testcard's
// hexpansion-EEPROM emulation (copied verbatim 2026-09-20) so the badge
// auto-enumerates this hexpansion and auto-launches the packed app.py,
// instead of needing a manual sideload of mirror_screen_test/
// display_manager on every badge used for testing.
//
// HSTX geometry, framebuffer layout, double-buffering, EMF test-card/
// static-noise fallback patterns, and the DMA ping-pong scanout itself
// are all UNCHANGED from testcard/src/main.c (already proven on real
// hardware) -- only the SPI0 receive path and main()'s own frame-
// assembly loop are new.

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/structs/bus_ctrl.h"
#include "hardware/structs/hstx_ctrl.h"
#include "hardware/structs/hstx_fifo.h"
#include "hardware/structs/m33.h"
#include "hardware/sync.h"
#include "hardware/vreg.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "draw_list.h"
#include "picture_link.h"
#include "eeprom_i2c.h"
#include "spi_slave_rx.pio.h"
#include "text_proto.h"
#include "text_render.h"
#include "ws2812.pio.h"

// ----------------------------------------------------------------------------
// DVI constants (standard CEA-861 VIC 1, 640x480@60) -- identical to
// firmware/testcard/src/main.c.

#define TMDS_CTRL_00 0x354u
#define TMDS_CTRL_01 0x0abu
#define TMDS_CTRL_10 0x154u
#define TMDS_CTRL_11 0x2abu

#define SYNC_V0_H0 (TMDS_CTRL_00 | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V0_H1 (TMDS_CTRL_01 | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V1_H0 (TMDS_CTRL_10 | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V1_H1 (TMDS_CTRL_11 | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))

#define MODE_H_FRONT_PORCH   16
#define MODE_H_SYNC_WIDTH    96
#define MODE_H_BACK_PORCH    48
#define MODE_H_ACTIVE_PIXELS 640

#define MODE_V_FRONT_PORCH   10
#define MODE_V_SYNC_WIDTH    2
#define MODE_V_BACK_PORCH    33
#define MODE_V_ACTIVE_LINES  480

#define MODE_V_TOTAL_LINES  ( \
    MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH + \
    MODE_V_BACK_PORCH  + MODE_V_ACTIVE_LINES \
)

#define HSTX_CMD_RAW_REPEAT  (0x1u << 12)
#define HSTX_CMD_TMDS        (0x2u << 12)
#define HSTX_CMD_NOP         (0xfu << 12)

// ----------------------------------------------------------------------------
// Source image: 240x240 (the real Tildagon screen's own resolution,
// matching hazanjon's real payload size of SRC_ROWS*ROW_RX_BYTES =
// 240*480 = 115200 bytes -- see [[hexigfx-mirror-status]]'s own repeated
// "~100-110ms per 115200-byte payload" measurements), pre-doubled
// horizontally to 480-wide RGB565 rows in SRAM -- unchanged geometry from
// testcard/src/main.c.

#define SRC_ROWS   240
#define DBL_W      480                 // 240 source pixels, doubled
#define DBL_WORDS  (DBL_W / 2)         // 2 RGB565 pixels/word -- also equals the real, undoubled pixels/row (240), since this image happens to be square
#define PILLARBOX  ((MODE_H_ACTIVE_PIXELS - DBL_W) / 2)  // 80px each side

static uint32_t framebuf[2][SRC_ROWS][DBL_WORDS];
static volatile int front_index = 0;
static volatile bool back_buffer_ready = false;
static volatile uint32_t swap_count = 0;  // TEMP DEBUG: real front/back swaps done by dma_irq_handler

// DIAGNOSTIC (2026-09-20): increments on every dma_irq_handler call --
// several times per scanline, entirely independent of SPI0/core0 activity
// -- so this is a direct "is core1/HSTX still alive" signal. Added to
// disambiguate a reinsertion-triggered blank-monitor bug: UART evidence so
// far shows core0 either stops printing "frame landed" or (this session)
// goes silent after a handful of real frames, and it was never clear
// whether core1/HSTX itself had also hung or was still scanning out fine
// with nothing new to show. See the DEBUG_SERIAL heartbeat print in the
// main loop below.
static volatile uint32_t hstx_irq_count = 0;

static inline int back_index(void) {
    return 1 - front_index;
}

// "No signal" pattern -- shown once a real frame has landed before, then
// the link goes idle. Unchanged from testcard/src/main.c.
static uint32_t rng_state = 0xC0FFEEu;

static inline uint32_t xorshift32(void) {
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return x;
}

static inline uint16_t random_gray_pixel(void) {
    uint8_t v = (uint8_t)(xorshift32() & 0xFF);
    return (uint16_t)(((v >> 3) << 11) | ((v >> 2) << 5) | (v >> 3));
}

static void fill_static_noise_row(int buf, int row) {
    for (int w = 0; w < DBL_WORDS; w++) {
        uint16_t c0 = random_gray_pixel();
        uint16_t c1 = random_gray_pixel();
        framebuf[buf][row][w] = (uint32_t)c0 | ((uint32_t)c1 << 16);
    }
}

static void fill_static_noise(void) {
    int buf = back_index();
    for (int row = 0; row < SRC_ROWS; row++) {
        fill_static_noise_row(buf, row);
    }
    back_buffer_ready = true;
}

// EMF Camp colour-bar + logo test card -- boot-time liveness indicator
// shown until the badge's first full frame arrives. Unchanged from
// testcard/src/main.c.
static const uint16_t bar_colours[8] = {
    0xFFFF, 0xFFE0, 0x07FF, 0x07E0, 0xF81F, 0xF800, 0x001F, 0x0000,
};

#define EMF_LOGO_SIZE 64
static const uint8_t emf_logo_bitmap[EMF_LOGO_SIZE][EMF_LOGO_SIZE / 8] = {
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0xc0,0x00,0x00,0x00},
    {0x1f,0x80,0x00,0x07,0xe0,0x00,0x00,0x00},
    {0x7f,0xfc,0x00,0x7f,0xfe,0x00,0x00,0x00},
    {0x78,0x00,0x01,0xff,0xff,0x80,0x00,0x00},
    {0x70,0x00,0x07,0xf0,0x0f,0xe0,0x00,0x38},
    {0x70,0x00,0x1f,0x80,0x01,0xf0,0x00,0x38},
    {0x70,0x00,0x1e,0x00,0x00,0x7c,0x00,0x10},
    {0x30,0x00,0x3c,0x00,0x00,0x3e,0x00,0x00},
    {0x30,0x00,0x78,0x00,0x00,0x1e,0x00,0x00},
    {0x10,0x00,0xf0,0x00,0x00,0x0f,0x00,0x00},
    {0x08,0x01,0xe0,0x00,0x00,0x07,0x80,0x00},
    {0x0c,0x01,0xc0,0x00,0x00,0x03,0x80,0x00},
    {0x06,0x03,0xc0,0x00,0x00,0x01,0xc0,0x00},
    {0x02,0x03,0x80,0x00,0x00,0x01,0xc0,0x00},
    {0x01,0x07,0x80,0x00,0x00,0x00,0xe0,0x00},
    {0x00,0x87,0x00,0x00,0x00,0x00,0xe0,0x00},
    {0x00,0x47,0x00,0x00,0x00,0x00,0xe0,0x00},
    {0x00,0x27,0x00,0x00,0x00,0x00,0xe0,0x00},
    {0x00,0x0e,0x00,0x1c,0x00,0x00,0x70,0x00},
    {0x00,0x0e,0x00,0x3f,0x07,0x00,0x70,0x00},
    {0x00,0x0e,0x00,0x7f,0xcf,0x00,0x70,0x00},
    {0x00,0x0f,0x00,0xff,0xfe,0x00,0x70,0x00},
    {0x00,0x0f,0x00,0xe1,0xfe,0x00,0x70,0x00},
    {0x00,0x06,0x00,0x40,0x78,0x00,0x78,0x00},
    {0x00,0x07,0x00,0x00,0x00,0x00,0xe4,0x00},
    {0x00,0x07,0x00,0x00,0x00,0x00,0xe2,0x00},
    {0x00,0x07,0x00,0x00,0x00,0x00,0xe1,0x00},
    {0x00,0x03,0x80,0x00,0x00,0x01,0xe0,0x80},
    {0x00,0x03,0x80,0x00,0x00,0x01,0xc0,0x40},
    {0x00,0x03,0xc0,0x00,0x00,0x03,0xc0,0x20},
    {0x00,0x01,0xc0,0x00,0x00,0x03,0x80,0x10},
    {0x00,0x01,0xe0,0x00,0x00,0x07,0x80,0x18},
    {0x00,0x00,0xf0,0x00,0x00,0x0f,0x00,0x08},
    {0x00,0x00,0x78,0x00,0x00,0x1e,0x00,0x0c},
    {0x00,0x00,0x3c,0x00,0x00,0x3c,0x00,0x0e},
    {0x00,0x00,0x1f,0x00,0x01,0xf8,0x00,0x06},
    {0x00,0x00,0x0f,0xc0,0x03,0xf8,0x00,0x0e},
    {0x00,0x00,0x03,0xfc,0x3f,0xe0,0x00,0x0f},
    {0x00,0x00,0x01,0xff,0xff,0x80,0xc0,0x3e},
    {0x00,0x00,0x00,0x3f,0xfc,0x00,0x1f,0xfc},
    {0x00,0x00,0x00,0x03,0xc0,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x01,0x80,0x00,0x00,0x00},
};

#define EMF_LOGO_ROW0 88
#define EMF_LOGO_COL0 88
#define EMF_LOGO_ORANGE 0xF3E0u
#define EMF_LOGO_BLACK  0x0000u

static void fill_test_card_row(int buf, int row) {
    for (int w = 0; w < DBL_WORDS; w++) {
        int x0 = w * 2;
        int x1 = w * 2 + 1;
        uint16_t c0 = bar_colours[x0 / 60];
        uint16_t c1 = bar_colours[x1 / 60];
        framebuf[buf][row][w] = (uint32_t)c0 | ((uint32_t)c1 << 16);
    }
}

static void fill_test_card(int buf) {
    for (int row = 0; row < SRC_ROWS; row++) {
        fill_test_card_row(buf, row);
    }
}

static void draw_test_card_logo_row(int buf, int logo_row) {
    int fr = EMF_LOGO_ROW0 + logo_row;
    for (int w = 0; w < EMF_LOGO_SIZE; w++) {
        int fw = EMF_LOGO_COL0 + w;
        bool ink = (emf_logo_bitmap[logo_row][w / 8] >> (7 - (w % 8))) & 1;
        uint16_t colour = ink ? EMF_LOGO_ORANGE : EMF_LOGO_BLACK;
        framebuf[buf][fr][fw] = (uint32_t)colour | ((uint32_t)colour << 16);
    }
}

static uint16_t row_half_width[MODE_V_ACTIVE_LINES];

static void build_row_table(void) {
    const float radius = DBL_W / 2.0f;
    const float centre = (MODE_V_ACTIVE_LINES - 1) / 2.0f;
    for (int row = 0; row < MODE_V_ACTIVE_LINES; row++) {
        float dy = row - centre;
        float hw = 0.0f;
        if (fabsf(dy) < radius) {
            hw = sqrtf(radius * radius - dy * dy);
        }
        int half_width = (int)(hw + 0.5f);
        half_width -= half_width & 1;
        if (half_width < 0) half_width = 0;
        if (half_width > (int)radius) half_width = (int)radius;
        row_half_width[row] = (uint16_t)half_width;
    }
}

// ----------------------------------------------------------------------------
// HSTX command lists -- unchanged from testcard/src/main.c.

static uint32_t vblank_line_vsync_off[] = {
    HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH,
    SYNC_V1_H1,
    HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH,
    SYNC_V1_H0,
    HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH + MODE_H_ACTIVE_PIXELS),
    SYNC_V1_H1,
    HSTX_CMD_NOP
};

static uint32_t vblank_line_vsync_on[] = {
    HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH,
    SYNC_V0_H1,
    HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH,
    SYNC_V0_H0,
    HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH + MODE_H_ACTIVE_PIXELS),
    SYNC_V0_H1,
    HSTX_CMD_NOP
};

static uint32_t vactive_line[] = {
    HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH,
    SYNC_V1_H1,
    HSTX_CMD_NOP,
    HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH,
    SYNC_V1_H0,
    HSTX_CMD_NOP,
    HSTX_CMD_RAW_REPEAT | MODE_H_BACK_PORCH,
    SYNC_V1_H1,
    HSTX_CMD_TMDS       | MODE_H_ACTIVE_PIXELS
};

// Mask fill -- the pillarbox bars either side, and the corners the circular
// cutout excludes. Grey near the visible content, fading to black over
// MASK_FADE_WORDS words as it approaches the true left/right screen edge, so
// the mask reads as a vignette rather than a hard-edged grey band.
#define MASK_COLOUR 0x738Eu
#define MASK_FADE_WORDS 16  // 32px fade band (each word = 2 pixels)

#define ZERO_BUF_WORDS 160
// Both buffers put MASK_COLOUR at the word closest to the visible content
// and fade to black over MASK_FADE_WORDS words moving away from it, staying
// flat black the rest of the way to the true screen edge -- a mirror image
// of each other. right_mask_buf's content-adjacent word is index 0 (phase 3
// starts reading right where the content ends). left_mask_buf's
// content-adjacent word is its LAST index (ZERO_BUF_WORDS - 1) instead,
// since phase 1 reads towards the content, not away from it -- so its read
// is started at an offset (see dma_irq_handler's phase 1 branch) chosen so
// the read always ends on that last word, whatever the actual transfer
// length for the current row.
static uint32_t left_mask_buf[ZERO_BUF_WORDS];
static uint32_t right_mask_buf[ZERO_BUF_WORDS];
static uint32_t black_buf[ZERO_BUF_WORDS];  // the sides when the round mask is off

static volatile bool round_mask_wanted = true;  // set by the main loop from the badge's setting
static bool round_mask = true;                  // what this frame uses, changed between frames

static uint16_t lerp565(uint16_t from, uint16_t to, float t) {
    int fr = (from >> 11) & 0x1F, fg = (from >> 5) & 0x3F, fb = from & 0x1F;
    int tr = (to >> 11) & 0x1F, tg = (to >> 5) & 0x3F, tb = to & 0x1F;
    int r = fr + (int)((tr - fr) * t + 0.5f);
    int g = fg + (int)((tg - fg) * t + 0.5f);
    int b = fb + (int)((tb - fb) * t + 0.5f);
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void fill_mask_buf(void) {
    for (int i = 0; i < ZERO_BUF_WORDS; i++) {
        int dist_from_content_right = i;
        int dist_from_content_left = ZERO_BUF_WORDS - 1 - i;
        float t_right = (dist_from_content_right >= MASK_FADE_WORDS)
            ? 1.0f : (float)dist_from_content_right / (float)MASK_FADE_WORDS;
        float t_left = (dist_from_content_left >= MASK_FADE_WORDS)
            ? 1.0f : (float)dist_from_content_left / (float)MASK_FADE_WORDS;
        uint16_t right_px = lerp565(MASK_COLOUR, 0x0000, t_right);
        uint16_t left_px = lerp565(MASK_COLOUR, 0x0000, t_left);
        left_mask_buf[i] = (uint32_t)left_px | ((uint32_t)left_px << 16);
        right_mask_buf[i] = (uint32_t)right_px | ((uint32_t)right_px << 16);
    }
}

// ----------------------------------------------------------------------------
// DMA scanout -- unchanged from testcard/src/main.c.

#define DMACH_PING 0
#define DMACH_PONG 1

static bool dma_pong = false;
static volatile uint v_scanline = 2;
static int active_phase = 0;

// ----------------------------------------------------------------------------
// Text mode (../../common, ../../../combined-firmware-plan.md). core1 draws each line of text just
// before it is sent. The large colour table it needs is lent the mirror's back buffer while text
// is shown; the front buffer keeps the last mirror picture for the way back.

static uint8_t text_cells[TEXT_CELL_BYTES] __attribute__((aligned(4)));  // what the badge changes
static uint8_t text_shown[TEXT_CELL_BYTES] __attribute__((aligned(4)));  // this frame's copy
static int text_cursor_col = -1, text_cursor_row = 0;
// Picture mode unpacks block row r into picture_lines[r & 1]; text and draw mode use the first two
// lines: line y is drawn into text_line[y & 1].
static uint32_t picture_lines[2][4][PIC_LINE_WORDS];
#define text_line picture_lines[0]
_Static_assert(TEXT_LINE_WORDS == PIC_LINE_WORDS, "one line length for all");
static spin_lock_t *text_lock;

static volatile bool text_wanted = false;   // set by core0 once the colour table is ready
// core1 makes the lines (text, draw or picture mode), changed only between frames. One flag for both: with
// the mirror's round picture the video interrupt has about 200 cycles to spare at the top of the
// screen, and one more test there lost the picture at 5 of 14 starts.
static volatile bool text_mode = false;
static volatile bool text_drawing = false;  // core1 may be using the colour table
static volatile int text_want_line = 0, text_drawn_line = -1;
static volatile uint32_t text_frames = 0;
static volatile uint32_t text_late_lines = 0, text_worst_cycles = 0;  // read over SWD

// Interrupts stay on while it is held: core1 has a video interrupt to answer every line, and no
// interrupt handler takes this lock.
void __not_in_flash_func(proto_lock)(void) { spin_lock_unsafe_blocking(text_lock); }
void __not_in_flash_func(proto_unlock)(void) { spin_unlock_unsafe(text_lock); }

// Take a copy of the text for the next frame, so that a change never shows half done.
static void __not_in_flash_func(text_take_screen)(void) {
    proto_lock();
    const uint32_t *from = (const uint32_t *)text_cells;
    uint32_t *to = (uint32_t *)text_shown;
    for (int i = 0; i < TEXT_CELL_BYTES / 4; i++) {
        to[i] = from[i];
        // Stops the compiler calling memcpy instead: that is in flash, where a cache miss can
        // hold up the video interrupt until the picture loses its place.
        __compiler_memory_barrier();
    }
    text_cursor_col = proto_cursor_col;
    text_cursor_row = proto_cursor_row;
    proto_unlock();
}

// ----------------------------------------------------------------------------
// Draw mode (../../common/draw_list.h). The mirror's two buffers become two 640x480 pictures in 16
// colours, the memory the lists arrive in, and the colour tables. core1 turns each line into
// RGB565 just before it is sent, as for text.
//
// The mirror's memory is only reused while the video shows neither: going in, the screen is first
// switched to draw mode with no picture (black); coming out, the memory is blacked first.

#define DRAW_RING_BITS 15
#define DRAW_RING_SIZE (1u << DRAW_RING_BITS)
typedef struct {
    uint8_t ring[DRAW_RING_SIZE];         // first: the DMA needs it aligned to its size
    uint32_t colours[2][2][256];          // per picture, per bank: two pixels for each byte
    uint8_t picture[2][DRAW_BYTES];
    uint8_t list[DRAW_MAX_LIST];
} draw_mem_t;
_Static_assert(sizeof(draw_mem_t) + DRAW_RING_SIZE <= sizeof(framebuf), "draw mode needs more memory");

static draw_mem_t *draw_mem;
static int draw_split[2];
static volatile int draw_front = -1;      // the picture shown, -1: black. Only core1 changes it to 0 or 1
static volatile int draw_next = -1;       // a finished picture, taken at the next line 0
static volatile bool draw_wanted = false; // as text_wanted
static volatile bool draw_mode = false;  // and it is draw mode
static volatile uint32_t draw_late_lines = 0, draw_worst_cycles = 0, draw_shown = 0;

static void __not_in_flash_func(draw_render_line)(uint32_t *out, int y) {
    if (y == 0 && draw_next >= 0) {
        draw_front = draw_next;
        __dmb();
        draw_next = -1;
        draw_shown++;
    }
    const int front = draw_front;
    if (front < 0) {
        for (int i = 0; i < TEXT_LINE_WORDS; i++) {
            out[i] = 0;
            __compiler_memory_barrier();  // no memset: it is in flash
        }
        return;
    }
    const uint32_t *in = (const uint32_t *)(draw_mem->picture[front] + y * DRAW_STRIDE);
    const uint32_t *colours = draw_mem->colours[front][y >= draw_split[front]];
    for (int i = 0; i < DRAW_STRIDE / 4; i++, out += 4) {
        const uint32_t four = in[i];
        out[0] = colours[four & 255];
        out[1] = colours[four >> 8 & 255];
        out[2] = colours[four >> 16 & 255];
        out[3] = colours[four >> 24];
    }
}

// ----------------------------------------------------------------------------
// Picture mode (../../common/picture_link.h): one compressed 640x480 picture in the mirror's back
// buffer, unpacked four lines at a time. The front buffer keeps the last mirror picture. Here
// text_want_line and text_drawn_line are rows of blocks, 0-119.

static pic_ready *picture_blocks;
_Static_assert(sizeof(pic_ready) * PIC_ROWS * PIC_COLS == sizeof(framebuf[0]), "it fills one buffer");
// Draw mode shows this picture instead of its own. Core0 changes it only while draw mode is off, so
// the video interrupt has nothing more to do for the mirror, which has no time to spare.
static volatile bool picture_mode = false;
static volatile uint32_t picture_late_rows = 0, picture_worst_cycles = 0;

// core1's main loop: draws the line the interrupt asks for
static void __not_in_flash_func(text_draw_wanted)(void) {
    text_drawing = true;
    __dmb();  // core0 sees this before text_mode is read: it waits for both to be false
    if (draw_mode && picture_mode) {
        const int row = text_want_line;
        if (row != text_drawn_line) {
            const uint32_t start = m33_hw->dwt_cyccnt;
            pic_draw_ready(picture_lines[row & 1][0], picture_blocks + row * PIC_COLS);
            const uint32_t taken = m33_hw->dwt_cyccnt - start;
            text_drawn_line = row;
            if (taken > picture_worst_cycles) picture_worst_cycles = taken;
        }
    } else if (draw_mode) {
        const int y = text_want_line;
        if (y != text_drawn_line) {
            const uint32_t start = m33_hw->dwt_cyccnt;
            draw_render_line(text_line[y & 1], y);
            const uint32_t taken = m33_hw->dwt_cyccnt - start;
            text_drawn_line = y;
            if (taken > draw_worst_cycles) draw_worst_cycles = taken;
        }
    } else if (text_mode) {
        const int y = text_want_line;
        if (y != text_drawn_line) {
            if (y == 0) text_take_screen();
            const uint32_t start = m33_hw->dwt_cyccnt;
            const bool blink_on = (text_frames / 30) & 1;
            text_render_line(text_line[y & 1], text_shown, y, blink_on ? text_cursor_col : -1,
                             text_cursor_row);
            const uint32_t taken = m33_hw->dwt_cyccnt - start;
            text_drawn_line = y;
            if (taken > text_worst_cycles) text_worst_cycles = taken;
        }
    }
    __dmb();
    text_drawing = false;
}

// The video interrupt's part for picture mode. Not inlined, and it works everything out for itself:
// passing it anything cost the mirror's path another register to save (check with objdump).
static void __attribute__((noinline)) __scratch_x("") picture_send_line(void) {
    dma_channel_hw_t *ch = &dma_hw->ch[dma_pong ? DMACH_PING : DMACH_PONG];  // dma_pong is the next one
    const uint y = v_scanline - (MODE_V_TOTAL_LINES - MODE_V_ACTIVE_LINES);
    const uint row = y >> 2;
    ch->read_addr = (uintptr_t)picture_lines[row & 1][y & 3];
    ch->transfer_count = PIC_LINE_WORDS;
    active_phase = 0;
    // At a row's first line the row before it has been sent, so its four lines are free
    if ((y & 3) == 0) {
        if (text_drawn_line != (int)row) picture_late_rows++;
        if (row < PIC_ROWS - 1) text_want_line = (int)row + 1;
    }
    if (y == MODE_V_ACTIVE_LINES - 1) text_want_line = 0;
    v_scanline = (v_scanline + 1) % MODE_V_TOTAL_LINES;
}

void __scratch_x("") dma_irq_handler(void) {
    hstx_irq_count++;
    uint ch_num = dma_pong ? DMACH_PONG : DMACH_PING;
    dma_channel_hw_t *ch = &dma_hw->ch[ch_num];
    dma_hw->intr = 1u << ch_num;
    dma_pong = !dma_pong;

    if (v_scanline == 0) {
        round_mask = round_mask_wanted;
        const bool lines_wanted = text_wanted || draw_wanted;
        if (lines_wanted && !text_mode) {  // core1 now has the whole vertical blank for line 0
            text_drawn_line = -1;
            text_want_line = 0;
        }
        draw_mode = draw_wanted;
        text_mode = lines_wanted;
    }
    if (v_scanline == 0 && back_buffer_ready) {
        front_index = 1 - front_index;
        back_buffer_ready = false;
        swap_count++;
    }

    if (v_scanline >= MODE_V_FRONT_PORCH && v_scanline < (MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH)) {
        ch->read_addr = (uintptr_t)vblank_line_vsync_on;
        ch->transfer_count = count_of(vblank_line_vsync_on);
        v_scanline = (v_scanline + 1) % MODE_V_TOTAL_LINES;
        return;
    }
    if (v_scanline < MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH + MODE_V_BACK_PORCH) {
        ch->read_addr = (uintptr_t)vblank_line_vsync_off;
        ch->transfer_count = count_of(vblank_line_vsync_off);
        v_scanline = (v_scanline + 1) % MODE_V_TOTAL_LINES;
        return;
    }

    uint v_active = v_scanline - (MODE_V_TOTAL_LINES - MODE_V_ACTIVE_LINES);

    if (text_mode) {
        if (active_phase == 0) {
            ch->read_addr = (uintptr_t)vactive_line;
            ch->transfer_count = count_of(vactive_line);
            active_phase = 1;
        } else if (picture_mode) {
            picture_send_line();
            return;
        } else {
            ch->read_addr = (uintptr_t)text_line[v_active & 1];
            ch->transfer_count = TEXT_LINE_WORDS;
            active_phase = 0;
            if (text_drawn_line != (int)v_active) {
                if (draw_mode) draw_late_lines++;
                else text_late_lines++;
            }
            if (v_active == MODE_V_ACTIVE_LINES - 1) {
                text_want_line = 0;
                text_frames++;
            } else {
                text_want_line = (int)v_active + 1;
            }
            v_scanline = (v_scanline + 1) % MODE_V_TOTAL_LINES;
        }
        return;
    }

    uint half_width = round_mask ? row_half_width[v_active] : DBL_W / 2;
    uint left_black = PILLARBOX + (DBL_W / 2 - half_width);
    uint right_black = left_black;

    if (active_phase == 0) {
        ch->read_addr = (uintptr_t)vactive_line;
        ch->transfer_count = count_of(vactive_line);
        active_phase = 1;
    } else if (active_phase == 1) {
        uint left_words = left_black / 2;
        ch->read_addr = (uintptr_t)(&(round_mask ? left_mask_buf : black_buf)[ZERO_BUF_WORDS - left_words]);
        ch->transfer_count = left_words;
        active_phase = 2;
    } else if (active_phase == 2) {
        uint src_row = (v_active / 2) % SRC_ROWS;
        uint col_word_offset = (DBL_W / 2 - half_width) / 2;
        ch->read_addr = (uintptr_t)(&framebuf[front_index][src_row][col_word_offset]);
        ch->transfer_count = half_width;
        active_phase = 3;
    } else {
        ch->read_addr = (uintptr_t)(round_mask ? right_mask_buf : black_buf);
        ch->transfer_count = right_black / 2;
        active_phase = 0;
        v_scanline = (v_scanline + 1) % MODE_V_TOTAL_LINES;
    }
}

static void hstx_dvi_init(void) {
    hstx_ctrl_hw->expand_tmds =
        4  << HSTX_CTRL_EXPAND_TMDS_L2_NBITS_LSB |
        8  << HSTX_CTRL_EXPAND_TMDS_L2_ROT_LSB   |
        5  << HSTX_CTRL_EXPAND_TMDS_L1_NBITS_LSB |
        3  << HSTX_CTRL_EXPAND_TMDS_L1_ROT_LSB   |
        4  << HSTX_CTRL_EXPAND_TMDS_L0_NBITS_LSB |
        29 << HSTX_CTRL_EXPAND_TMDS_L0_ROT_LSB;

    hstx_ctrl_hw->expand_shift =
        2  << HSTX_CTRL_EXPAND_SHIFT_ENC_N_SHIFTS_LSB |
        16 << HSTX_CTRL_EXPAND_SHIFT_ENC_SHIFT_LSB |
        1  << HSTX_CTRL_EXPAND_SHIFT_RAW_N_SHIFTS_LSB |
        0  << HSTX_CTRL_EXPAND_SHIFT_RAW_SHIFT_LSB;

    hstx_ctrl_hw->csr = 0;
    hstx_ctrl_hw->csr =
        HSTX_CTRL_CSR_EXPAND_EN_BITS |
        5u << HSTX_CTRL_CSR_CLKDIV_LSB |
        5u << HSTX_CTRL_CSR_N_SHIFTS_LSB |
        2u << HSTX_CTRL_CSR_SHIFT_LSB |
        HSTX_CTRL_CSR_EN_BITS;

    hstx_ctrl_hw->bit[2] = HSTX_CTRL_BIT0_CLK_BITS;
    hstx_ctrl_hw->bit[3] = HSTX_CTRL_BIT0_CLK_BITS | HSTX_CTRL_BIT0_INV_BITS;

#if defined(HEXI_BOARD_PICO2)
    // Adafruit DVI Sock: D0=GP12/13, D1=GP18/19, D2=GP16/17 (CK=GP14/15,
    // same as the other boards). HSTX bit = GPIO-12.
    static const int lane_to_output_bit[3] = {0, 6, 4};
#else
    static const int lane_to_output_bit[3] = {6, 4, 0};
#endif
    for (uint lane = 0; lane < 3; ++lane) {
        int bit = lane_to_output_bit[lane];
        uint32_t lane_data_sel_bits =
            (lane * 10    ) << HSTX_CTRL_BIT0_SEL_P_LSB |
            (lane * 10 + 1) << HSTX_CTRL_BIT0_SEL_N_LSB;
        hstx_ctrl_hw->bit[bit    ] = lane_data_sel_bits;
        hstx_ctrl_hw->bit[bit + 1] = lane_data_sel_bits | HSTX_CTRL_BIT0_INV_BITS;
    }

    for (int i = 12; i <= 19; ++i) {
        gpio_set_function(i, 0);  // HSTX
    }

    dma_channel_config c;
    c = dma_channel_get_default_config(DMACH_PING);
    channel_config_set_chain_to(&c, DMACH_PONG);
    channel_config_set_dreq(&c, DREQ_HSTX);
    channel_config_set_high_priority(&c, true);
    dma_channel_configure(
        DMACH_PING, &c, &hstx_fifo_hw->fifo,
        vblank_line_vsync_off, count_of(vblank_line_vsync_off), false
    );
    c = dma_channel_get_default_config(DMACH_PONG);
    channel_config_set_chain_to(&c, DMACH_PING);
    channel_config_set_dreq(&c, DREQ_HSTX);
    channel_config_set_high_priority(&c, true);
    dma_channel_configure(
        DMACH_PONG, &c, &hstx_fifo_hw->fifo,
        vblank_line_vsync_off, count_of(vblank_line_vsync_off), false
    );

    dma_hw->ints0 = (1u << DMACH_PING) | (1u << DMACH_PONG);
    dma_hw->inte0 = (1u << DMACH_PING) | (1u << DMACH_PONG);
    irq_set_exclusive_handler(DMA_IRQ_0, dma_irq_handler);
    irq_set_enabled(DMA_IRQ_0, true);
    irq_set_priority(DMA_IRQ_0, PICO_HIGHEST_IRQ_PRIORITY);

    bus_ctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;

    dma_channel_start(DMACH_PING);
}

// In RAM, not flash: when core0 runs code that isn't in the flash cache yet (the first frame from
// the badge), core1 fetching this loop from flash could be held up long enough to delay the video
// interrupt, and the picture lost its place and stayed black until the next reset.
static void __not_in_flash_func(core1_video_entry)(void) {
    m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;  // the cycle counter, to time the text drawing
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    hstx_dvi_init();
    for (;;) {
        text_draw_wanted();
    }
}

// ----------------------------------------------------------------------------
// SPI0 slave receiver -- PIO-based (see spi_slave_rx.pio's own comment and
// hexigfx-mirror-status memory, 2026-09-19, for the full evidence trail),
// speaking hazanjon's REAL protocol: mode 0, a real 4-byte "TDHD" header,
// one continuous CS-low burst per whole frame. Unlike mirror_debug (which
// only ever tracked byte/header counters for a diagnostic border colour),
// this receiver writes real pixels straight into the framebuffer as they
// arrive.

// spi_slave_rx.pio reads CS and SCK as "pin 1" and "pin 2" relative to
// its IN base (MOSI), so MOSI/CS/SCK MUST be three consecutive GPIOs.
// MISO is never driven (RX-only) -- it only has its pulls disabled.
#if defined(HEXI_BOARD_PICO2)
// Pico 2 + Adafruit DVI Sock: GP0-3 are free (HSTX owns GP12-19, I2C0
// GP4/5). MISO (GP3) is just kept pull-free like the other boards.
#define PIN_MOSI 0
#define PIN_CS   1
#define PIN_SCK  2
#define PIN_MISO 3
#elif defined(ADAFRUIT_FEATHER_RP2350)
// Feather RP2350: GPIO21 is its onboard NeoPixel and isn't broken out, so
// the Metro's GPIO20-23 block can't be used. The PIO receiver doesn't
// need hardware-SPI0 pins, so any consecutive trio works; D9/D10/D11 is
// a labelled one clear of the EEPROM emulation's I2C0 (GPIO4/5) and the
// analog pins. MISO sits on the Feather's own "MI" pad.
#define PIN_MOSI 9
#define PIN_CS   10
#define PIN_SCK  11
#define PIN_MISO 20
#else
#define PIN_MOSI 20
#define PIN_CS   21
#define PIN_SCK  22
#define PIN_MISO 23
#endif

#define SPI_SLAVE_PIO pio1
#define SPI_SLAVE_SM  0

// 2048, not 4096: SRAM_SCRATCH_Y is 4KB total but the SDK's default linker
// script already places core0's own stack at its end (2KB, see
// sections_stack.incl), leaving only 2KB genuinely free -- confirmed by a
// real link-time overflow error when this was first tried at 4096. Still
// ~1.6ms of buffering margin at SPI0's real ~1.25MB/s max byte rate, and
// the actual point of this move (see spi_rx_ring's own declaration
// comment) is bank ISOLATION from HSTX's own SRAM traffic, not raw size.
#define SPI_RING_BITS 11
#define SPI_RING_SIZE (1u << SPI_RING_BITS)
// Placed in SRAM_SCRATCH_Y (a genuinely separate 4KB SRAM region from the
// main striped SRAM banks framebuf/vactive_line/etc. live in, RP2350's own
// dma_irq_handler already uses the OTHER such region, SCRATCH_X, for the
// same reason -- see that function's own __scratch_x attribute above).
// Added after real hardware evidence (this session) that header_match_count
// stays at exactly 0 -- total data corruption, not just occasional glitches
// -- specifically whenever HSTX video is genuinely active, despite the
// FIFO-join fix and normal (non-boosted) SPI DMA priority: this ring is the
// highest-bandwidth, most timing-critical DMA destination in the whole SPI
// receive path (a continuous ~1.25MB/s stream from PIO's own FIFO), so if
// it happens to share a physical SRAM bank with whatever HSTX is hammering
// for its own zero-margin scanout reads, that's real bank-level contention
// no DMA-channel-priority setting can arbitrate away. SPI_RING_SIZE is
// exactly 4096 bytes -- fits the whole scratch region precisely, and
// SRAM_SCRATCH_Y_BASE is itself 4096-aligned, satisfying the DMA ring's own
// alignment requirement for free.
static uint8_t spi_rx_ring[SPI_RING_SIZE] __scratch_y("spi_rx_ring") __attribute__((aligned(SPI_RING_SIZE)));
static uint32_t spi_ring_read_pos = 0;
static uint spi_rx_dma_chan;
static uint spi_rx_offset;  // where the PIO program is loaded

// "TDHD" as hazanjon's driver sends it (MSB-first per byte).
#define TDHD_MARKER_VALUE 0x54444844u
// volatile (2026-09-20): written by cs_edge_irq_handler() (an ISR) and
// read/written by spi0_process_ring() (main-loop context) -- without
// volatile, the compiler is free to keep this cached in a register across
// spi0_process_ring()'s byte-draining while loop and never notice the ISR
// reset it in memory mid-loop, permanently desyncing header detection from
// the real byte stream while cs_fall_count/total_bytes_seen (both
// correctly volatile or ISR-local) keep advancing normally underneath it.
// Root-caused via live UART diagnostics: header_match_count getting stuck
// forever while total_bytes_seen and cs_fall_count kept climbing by
// millions of bytes and dozens of CS pulses -- see hstx_irq_count's own
// comment for the fuller diagnostic trail.
static volatile uint32_t marker_window = 0;

#define PIXELS_PER_ROW DBL_WORDS               // 240 real (undoubled) pixels/row
#define TOTAL_PIXELS   (SRC_ROWS * PIXELS_PER_ROW)  // 57600 -- 115200 payload bytes / 2

static volatile bool header_matched = false;   // true once "TDHD" has been seen in the CURRENT CS-low burst
static volatile uint32_t pixel_index = 0;      // 0..TOTAL_PIXELS-1 once header_matched
static uint8_t pending_high_byte = 0;
static volatile bool have_high_byte = false;   // also written by cs_edge_irq_handler() -- same reasoning as marker_window

// Set the instant "TDHD" is matched; cleared by main() once it has safely
// claimed a fresh back buffer for this frame (waiting out any in-progress
// front/back flip first) -- see main()'s own comment. Bytes arriving while
// this is still true are dropped (not written, not counted into
// pixel_index), which only ever costs the very first few pixels of one
// frame in the (expected to be effectively never, per testcard's own
// original reasoning: a frame takes >>1 vblank period to arrive) case
// where the wait actually takes any real time.
static volatile bool frame_start_pending = false;
static int recv_buf = 0;                        // touched only by main(), see above
static volatile bool frame_complete = false;    // set once pixel_index reaches TOTAL_PIXELS; cleared by main()

// TEMP DEBUG counters, same spirit as mirror_debug's own diagnostics.
static volatile uint32_t total_bytes_seen = 0;
static volatile uint32_t header_match_count = 0;
static volatile uint32_t frames_received = 0;

// Diagnostic for the "header_match_count runs ahead of frames_received"
// mystery: badge-side CS is now a plain software-driven GPIO (see
// flow3r_bsp_display_mirror.c's mirror_sink_send_frame(), which holds CS
// low across the whole header+payload with no per-chunk toggle any more),
// so a real cause candidate is a spurious/glitchy extra CS-falling edge
// mid-frame, un-debounced, resetting header_matched and letting a
// coincidental "TDHD" match land in ordinary pixel data. cs_fall_count is a
// running total of every CS-falling edge seen since boot; cs_falls_at_
// header_match snapshots it at the moment a header is matched;
// last_frame_extra_cs_falls is set at frame-complete time to how many
// additional CS falls happened after that snapshot -- should read 0 on
// every single frame if this theory is wrong, nonzero if it's right.
static volatile uint32_t cs_fall_count = 0;
static volatile uint32_t cs_falls_at_header_match = 0;
static volatile uint32_t last_frame_extra_cs_falls = 0;

// Direct confirmation for the "a newer frame pre-empts an in-progress one"
// theory: incremented whenever a fresh header match arrives while the
// previous attempt's pixel_index was already > 0 and hadn't yet reached
// TOTAL_PIXELS -- i.e. the previous frame was abandoned mid-stream, not
// glitched (cs_fall_count == header_match_count and last_frame_extra_cs_
// falls == 0 already ruled out a spurious CS edge as the cause).
static volatile uint32_t abandoned_frame_count = 0;

static void pio_spi_slave_init(void) {
    pio_gpio_init(SPI_SLAVE_PIO, PIN_MOSI);
    pio_gpio_init(SPI_SLAVE_PIO, PIN_CS);
    pio_gpio_init(SPI_SLAVE_PIO, PIN_SCK);
    gpio_disable_pulls(PIN_MOSI);
    gpio_disable_pulls(PIN_CS);
    gpio_disable_pulls(PIN_SCK);
    gpio_disable_pulls(PIN_MISO);

    const uint offset = spi_rx_offset = pio_add_program(SPI_SLAVE_PIO, &spi_slave_rx_program);
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset + spi_slave_rx_wrap_target, offset + spi_slave_rx_wrap);
    sm_config_set_in_pins(&c, PIN_MOSI);
    sm_config_set_jmp_pin(&c, PIN_CS);
    sm_config_set_in_shift(&c, false, true, 8);
    // This SM never transmits (RX-only), so join the unused TX FIFO to the
    // RX side: doubles the RX FIFO from 4 to 8 words. Added after directly
    // confirming (via PIO1's own FDEBUG.RXSTALL bit for this SM, read live
    // over SWD) that the RX FIFO was genuinely overflowing once the SPI RX
    // DMA channel was made non-high-priority (see this function's own DMA
    // config comment below for why that change was needed) -- HSTX's own
    // bus bursts could occasionally starve DMA servicing for long enough
    // to overrun a plain 4-word FIFO. This directly doubles the real time
    // margin (400ns -> 800ns at the badge's 10MHz SCK) with no DMA-
    // priority/bus-arbitration tradeoff at all.
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    sm_config_set_clkdiv(&c, 1.0f);

    pio_sm_init(SPI_SLAVE_PIO, SPI_SLAVE_SM, offset, &c);
    pio_sm_set_enabled(SPI_SLAVE_PIO, SPI_SLAVE_SM, true);

    spi_rx_dma_chan = dma_claim_unused_channel(true);
    dma_channel_config c2 = dma_channel_get_default_config(spi_rx_dma_chan);
    channel_config_set_transfer_data_size(&c2, DMA_SIZE_8);
    channel_config_set_read_increment(&c2, false);
    channel_config_set_write_increment(&c2, true);
    channel_config_set_dreq(&c2, pio_get_dreq(SPI_SLAVE_PIO, SPI_SLAVE_SM, false));  // false = RX
    channel_config_set_ring(&c2, true, SPI_RING_BITS);
    // Deliberately NOT high-priority, unlike mirror_debug's own copy of
    // this init function -- testcard/src/main.c's own history (see its
    // hstx_dvi_init() comment) already documents that a competing DMA
    // channel broke HDMI sync on this exact HSTX geometry even WITHOUT
    // being marked high-priority, which is the whole reason video runs on
    // its own core here. This session's own first attempt at this port
    // copied mirror_debug's high-priority flag verbatim and produced a
    // real, reproducible loss of signal (confirmed via a control-test
    // reflash of testcard's own long-proven bringup.elf on the identical
    // physical rig, which displayed correctly, isolating the cause to
    // this firmware specifically) -- removing it is the direct fix:
    // competing with HSTX's own two high-priority channels at the SAME
    // top arbitration tier undermines the very isolation the two-DMA-
    // channel/two-core split was designed to provide, whereas SPI0's own
    // real byte rate (~1.25MB/s at 10MHz) has enormous slack against a
    // plain (non-boosted) DMA channel's normal throughput.
    dma_channel_configure(
        spi_rx_dma_chan, &c2,
        spi_rx_ring, &SPI_SLAVE_PIO->rxf[SPI_SLAVE_SM],
        0xFFFFFFFFu,
        true
    );
}

// CS-edge GPIO IRQ: only needed to reset header/marker state at the start
// of each fresh burst (the PIO program itself handles bit-level framing
// entirely in hardware -- see spi_slave_rx.pio's own comment).
//
// KNOWN UNFIXED RACE (2026-09-20, follow-up not done this session): this
// handler unconditionally resets header_matched/marker_window/have_high_byte
// on EVERY CS falling edge, regardless of whether spi0_process_ring() has
// finished draining the PREVIOUS burst's bytes out of spi_rx_ring yet. If
// the main loop ever falls behind by more than one burst, this ISR keeps
// resetting scanner state for bursts whose bytes haven't been processed
// yet, desyncing "which burst the parser thinks it's on" from "whose bytes
// it's actually reading" -- observed as header_match_count freezing
// permanently while total_bytes_seen/cs_fall_count kept climbing normally.
// Root-caused via a Kingst LA2016 capture (SCK/CS/MOSI on GPIO22/21/20)
// during a live freeze: manually reconstructing the wire bytes found 42
// valid "TDHD" matches across 46 bursts over the same window the real
// receiver's header_match_count was frozen at 10 -- proof the bug is here,
// not in the badge's protocol. Confirmed specific to the DEBUG_SERIAL
// build in testing (pio_testcard_debug, with printf() over slow 115200-baud
// UART blocking the main loop long enough for bursts to back up); the
// plain release build (pio_testcard, this file's normal deployed target)
// did NOT reproduce it under the same reinsertion/static-content
// conditions that froze the debug build every time. Real fix needs the
// reset to be aware of backlog (e.g. a per-burst sequence number, or move
// the reset into spi0_process_ring() itself instead of the ISR) rather
// than relying on an ISR that can't know if the ring buffer has caught up.
static void cs_edge_irq_handler(uint gpio, uint32_t events) {
    if (gpio != PIN_CS) return;
    // After a frame's last bit the state machine is already waiting for the next clock, and that
    // wait does not look at CS. A stray clock pulse while the badge closes or opens its SPI
    // (detaching and attaching the mirror) was taken as a bit, so every later byte was out of
    // step and no frame was recognised until this chip was reset. Start it afresh instead.
    if ((events & GPIO_IRQ_EDGE_RISE) && gpio_get(PIN_CS)) {
        pio_sm_restart(SPI_SLAVE_PIO, SPI_SLAVE_SM);
        pio_sm_exec(SPI_SLAVE_PIO, SPI_SLAVE_SM, pio_encode_jmp(spi_rx_offset));  // to "idle"
    }
    if (events & GPIO_IRQ_EDGE_FALL) {
        cs_fall_count++;
        header_matched = false;
        marker_window = 0;
        have_high_byte = false;
    }
}

// While text is shown: throw away the mirror frames, but count them, so that the picture is not
// taken for a lost connection on the way back.
static void spi0_discard_ring(void) {
    uint32_t write_addr = dma_channel_hw_addr(spi_rx_dma_chan)->write_addr;
    uint32_t write_pos = (uint32_t)(write_addr - (uintptr_t)spi_rx_ring) & (SPI_RING_SIZE - 1);
    total_bytes_seen += (write_pos - spi_ring_read_pos) & (SPI_RING_SIZE - 1);
    spi_ring_read_pos = write_pos;
}

// Point the receiver's DMA at another ring. Only between bytes: anything on its way is lost.
static void spi_rx_retarget(uint8_t *ring, uint bits) {
    dma_channel_abort(spi_rx_dma_chan);
    dma_channel_config c = dma_channel_get_default_config(spi_rx_dma_chan);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, pio_get_dreq(SPI_SLAVE_PIO, SPI_SLAVE_SM, false));
    channel_config_set_ring(&c, true, bits);
    dma_channel_configure(spi_rx_dma_chan, &c, ring, &SPI_SLAVE_PIO->rxf[SPI_SLAVE_SM], 0xFFFFFFFFu, true);
}

static uint32_t draw_pos = 0;                 // how far into the ring the lists have been read
static uint16_t draw_done = 0, draw_refused = 0, draw_longest = 0;
static draw_look_t draw_look;
static bool draw_part = false;                // a picture is part drawn (MORE)

static void draw_status_put(int at, uint32_t v) {
    draw_status[at] = (uint8_t)v;
    draw_status[at + 1] = (uint8_t)(v >> 8);
}

static void draw_start(void) {
    draw_mem = (draw_mem_t *)(((uintptr_t)framebuf + DRAW_RING_SIZE - 1) & ~(uintptr_t)(DRAW_RING_SIZE - 1));
    memset(framebuf, 0, sizeof(framebuf));
    memset(&draw_look, 0, sizeof(draw_look));
    draw_look.split = DRAW_H;
    draw_part = false;
    draw_pos = 0;
    draw_done = draw_refused = draw_longest = 0;
    draw_late_lines = draw_worst_cycles = draw_shown = 0;
    spi_rx_retarget(draw_mem->ring, DRAW_RING_BITS);
}

static void draw_stop(void) {
    spi_rx_retarget(spi_rx_ring, SPI_RING_BITS);
    spi_ring_read_pos = 0;
    memset(framebuf, 0, sizeof(framebuf));
}

static inline uint32_t draw_ring_at(uint32_t i) { return draw_mem->ring[(draw_pos + i) & (DRAW_RING_SIZE - 1)]; }

// Draws one list, if a whole one has arrived. A damaged one is skipped a byte at a time until the
// next "TDHL", so it costs only itself.
static void draw_poll(void) {
    static absolute_time_t part_since;
    const uint32_t write_pos = (dma_channel_hw_addr(spi_rx_dma_chan)->write_addr - (uintptr_t)draw_mem->ring)
                               & (DRAW_RING_SIZE - 1);
    static uint32_t last_write;
    uint32_t have = (write_pos - draw_pos) & (DRAW_RING_SIZE - 1);
    if (write_pos != last_write) {
        total_bytes_seen += (write_pos - last_write) & (DRAW_RING_SIZE - 1);
        last_write = write_pos;
        part_since = get_absolute_time();
    }
    while (have >= 4 && !(draw_ring_at(0) == 'T' && draw_ring_at(1) == 'D' && draw_ring_at(2) == 'H' && draw_ring_at(3) == 'L')) {
        draw_pos = (draw_pos + 1) & (DRAW_RING_SIZE - 1);
        have--;
    }
    if (have >= 8) {
        const uint32_t len = draw_ring_at(4) | draw_ring_at(5) << 8, sum = draw_ring_at(6) | draw_ring_at(7) << 8;
        if (len <= DRAW_MAX_LIST && have < 8 + len) {
            // part-received: wait, but not for ever, or the next list would be eaten to complete it
            if (absolute_time_diff_us(part_since, get_absolute_time()) < 20000) return;
        } else if (len <= DRAW_MAX_LIST) {
            const uint32_t from = (draw_pos + 8) & (DRAW_RING_SIZE - 1);
            const uint32_t first = len < DRAW_RING_SIZE - from ? len : DRAW_RING_SIZE - from;
            memcpy(draw_mem->list, draw_mem->ring + from, first);
            memcpy(draw_mem->list + first, draw_mem->ring, len - first);
            if (draw_checksum(draw_mem->list, len) == sum) {
                draw_pos = (from + len) & (DRAW_RING_SIZE - 1);
                // the last finished picture must be on the screen before its other one is reused
                const absolute_time_t deadline = make_timeout_time_ms(50);
                while (draw_next >= 0 && !time_reached(deadline)) tight_loop_contents();
                const int back = draw_front == 0 ? 1 : 0;
                draw_look.shown = draw_front >= 0 ? draw_mem->picture[draw_front] : NULL;
                const uint32_t start = time_us_32();
                const bool good = draw_run(draw_mem->picture[back], &draw_look, draw_mem->list, len);
                draw_status_put(8, time_us_32() - start);
                if (len > draw_longest) draw_longest = (uint16_t)len;
                if (good) draw_done++;
                else draw_refused++;
                draw_part = good && draw_look.more;
                if (good && !draw_part) {
                    for (int bank = 0; bank < 2; bank++) {
                        for (int i = 0; i < 256; i++) {
                            draw_mem->colours[back][bank][i] = draw_look.palette[bank][i >> 4]
                                | (uint32_t)draw_look.palette[bank][i & 15] << 16;
                        }
                    }
                    draw_split[back] = draw_look.split;
                    __dmb();
                    draw_next = back;
                }
                draw_status_put(4, draw_done);
                draw_status_put(6, draw_refused);
                draw_status_put(14, draw_longest);
                return;
            }
        }
        draw_refused++;
        draw_status_put(6, draw_refused);
        draw_pos = (draw_pos + 1) & (DRAW_RING_SIZE - 1);
    }
}

static pic_link picture_link;

// Picture mode: hand what has arrived to the picture receiver
static void picture_poll(void) {
    const uint32_t write_addr = dma_channel_hw_addr(spi_rx_dma_chan)->write_addr;
    const uint32_t write_pos = (uint32_t)(write_addr - (uintptr_t)spi_rx_ring) & (SPI_RING_SIZE - 1);
    while (spi_ring_read_pos != write_pos) {
        const uint32_t end = write_pos > spi_ring_read_pos ? write_pos : SPI_RING_SIZE;
        pic_link_feed(&picture_link, spi_rx_ring + spi_ring_read_pos, end - spi_ring_read_pos);
        total_bytes_seen += end - spi_ring_read_pos;
        spi_ring_read_pos = end & (SPI_RING_SIZE - 1);
    }
    pic_status_put(picture_status, PIC_STATUS_LATE, picture_late_rows);
    pic_status_put(picture_status, PIC_STATUS_WORST, picture_worst_cycles);
}

// Drains whatever spi_rx_dma_chan has written into spi_rx_ring since the
// last call, scans for "TDHD", then writes real pixels straight into
// framebuf[recv_buf] as they arrive. Called directly from main()'s loop,
// once per iteration -- not an interrupt handler.
static void spi0_process_ring(void) {
    uint32_t write_addr = dma_channel_hw_addr(spi_rx_dma_chan)->write_addr;
    uint32_t write_pos = (uint32_t)(write_addr - (uintptr_t)spi_rx_ring) & (SPI_RING_SIZE - 1);

    while (spi_ring_read_pos != write_pos) {
        uint8_t b = spi_rx_ring[spi_ring_read_pos];
        spi_ring_read_pos = (spi_ring_read_pos + 1) & (SPI_RING_SIZE - 1);
        total_bytes_seen++;

        if (!header_matched) {
            marker_window = (marker_window << 8) | b;
            if (marker_window == TDHD_MARKER_VALUE) {
                header_matched = true;
                header_match_count++;
                cs_falls_at_header_match = cs_fall_count;
                have_high_byte = false;
                // Unconditionally treats every "TDHD" match as the start
                // of a fresh frame (reset pixel_index, claim a new back
                // buffer). A "smarter" version that tried to detect and
                // handle a possible per-chunk header re-send (treating a
                // mid-frame match as a continuation instead) was tried
                // this session and made things WORSE (header_match_count
                // got stuck at exactly 0) for reasons not fully understood
                // -- reverted. header_match_count does sometimes run
                // slightly ahead of frames_received in practice (a header
                // match that doesn't lead to a completed frame), which may
                // point to a genuine per-chunk resend, but a correct fix
                // for that needs more careful investigation than this
                // session had time for. See hexigfx-mirror-status memory,
                // 2026-09-19/20, for the full evidence trail.
                if (pixel_index > 0 && pixel_index < (uint32_t)TOTAL_PIXELS) {
                    abandoned_frame_count++;
                }
                pixel_index = 0;
                frame_start_pending = true;
            }
            continue;  // this byte was part of the marker scan, not payload
        }

        if (frame_start_pending) {
            continue;  // main() hasn't claimed a fresh back buffer yet -- see its own declaration comment
        }

        if (pixel_index >= (uint32_t)TOTAL_PIXELS) {
            continue;  // trailing bytes before CS actually rises -- ignore
        }

        if (!have_high_byte) {
            pending_high_byte = b;
            have_high_byte = true;
        } else {
            have_high_byte = false;
            // hazanjon's attach_mirror sink forwards tildagon_fb raw
            // (CTX_FORMAT_RGB565_BYTESWAPPED) -- high byte first, matching
            // testcard/src/main.c's own original byte-order derivation.
            uint32_t px = ((uint32_t)pending_high_byte << 8) | b;
            uint32_t row = pixel_index / PIXELS_PER_ROW;
            uint32_t col = pixel_index % PIXELS_PER_ROW;
            framebuf[recv_buf][row][col] = px | (px << 16);
            pixel_index++;
            if (pixel_index == (uint32_t)TOTAL_PIXELS) {
                frame_complete = true;
            }
        }
    }
}

// ----------------------------------------------------------------------------

#if defined(HEXI_BOARD_PICO2)
// Pico 2 has no onboard NeoPixel (GP25 is a plain LED, see status_led_*);
// an external WS2812 data line goes on GP22 (header pin 29), clear of
// SPI (GP0-3), I2C0 (GP4/5), HSTX (GP12-19) and the debug UART (GP8/9).
#define PIN_NEOPIXEL   22
#elif defined(ADAFRUIT_FEATHER_RP2350)
#define PIN_NEOPIXEL   21
#else
#define PIN_NEOPIXEL   25
#endif
#define NEOPIXEL_PIO   pio0
#define NEOPIXEL_SM    0

static inline void neopixel_put(uint8_t r, uint8_t g, uint8_t b) {
    uint32_t grb = ((uint32_t)g << 24) | ((uint32_t)r << 16) | ((uint32_t)b << 8);
    pio_sm_put_blocking(NEOPIXEL_PIO, NEOPIXEL_SM, grb);
}

static void neopixel_init(void) {
    uint offset = pio_add_program(NEOPIXEL_PIO, &ws2812_program);
    ws2812_program_init(NEOPIXEL_PIO, NEOPIXEL_SM, offset, PIN_NEOPIXEL, 800000.0f, false);
    neopixel_put(0, 0, 0);
}

#if defined(HEXI_BOARD_PICO2)
// Plain onboard LED on GP25: 1Hz = running, no frames arriving;
// 5Hz = frames arriving (one landed within the last FRAME_ACTIVE_MS).
#define PIN_STATUS_LED    25
#define FRAME_ACTIVE_MS   500
static void status_led_init(void) {
    gpio_init(PIN_STATUS_LED);
    gpio_set_dir(PIN_STATUS_LED, GPIO_OUT);
    gpio_put(PIN_STATUS_LED, 0);
}
static void status_led_update(bool receiving, absolute_time_t *next_toggle, bool *on) {
    if (!time_reached(*next_toggle)) return;
    *on = !*on;
    gpio_put(PIN_STATUS_LED, *on);
    // Half-period: 500ms for 1Hz, 100ms for 5Hz.
    *next_toggle = delayed_by_ms(*next_toggle, receiving ? 100 : 500);
}
#endif

// 3V3->5V boost converter enable (powers the HDMI connector's +5V pin).
// Active-high. Starts off to save power; the badge enables it through
// eeprom_i2c's control register (bit 0, written by the relay app and the
// HDMI Manager app from their saved setting) once the main loop is running.
#define PIN_BOOST_EN 6

// Follows the badge's choice of mirror or text. Returns true while text is on: then mirror frames
// are thrown away and nothing else may write to the back buffer.
static bool text_on = false, draw_on = false, picture_on = false;  // one at most: each waits for the other to end
static bool text_mode_update(void) {
    const bool asked = eeprom_i2c_text_mode() && !draw_on && !picture_on;
    if (asked == text_on) {
        if (text_on) text_style_step(16);  // after a change of colours: a little at a time
        return text_on;
    }
    // Longer than two frames, so only reached if the video has stopped.
    const absolute_time_t deadline = make_timeout_time_ms(50);
    if (asked) {
        while (back_buffer_ready && !time_reached(deadline)) tight_loop_contents();
        back_buffer_ready = false;
        text_init(framebuf[back_index()]);
        __dmb();
        text_wanted = true;
    } else {
        text_wanted = false;
        while (text_mode && !time_reached(deadline)) tight_loop_contents();
        __dmb();
        while (text_drawing && !time_reached(deadline)) tight_loop_contents();
        text_init(NULL);
    }
    // Forget any part-received mirror frame.
    header_matched = false;
    frame_start_pending = false;
    frame_complete = false;
    pixel_index = 0;
    text_on = asked;
    return text_on;
}

// Follows the badge's choice of draw mode; returns true while it is on.
static bool draw_mode_update(void) {
    const bool asked = eeprom_i2c_draw_mode() && !text_on && !picture_on;
    if (asked == draw_on) return draw_on;
    const absolute_time_t deadline = make_timeout_time_ms(100);
    if (asked) {
        while (back_buffer_ready && !time_reached(deadline)) tight_loop_contents();
        back_buffer_ready = false;
        draw_front = draw_next = -1;
        draw_wanted = true;
        while (!(text_mode && draw_mode) && !time_reached(deadline)) tight_loop_contents();
        draw_start();
    } else {
        draw_next = -1;
        draw_front = -1;
        sleep_ms(40);  // two frames: core1 has stopped reading the pictures
        draw_stop();
        __dmb();
        draw_wanted = false;
        while (draw_mode && !time_reached(deadline)) tight_loop_contents();
        while (text_drawing && !time_reached(deadline)) tight_loop_contents();
    }
    header_matched = false;
    frame_start_pending = false;
    frame_complete = false;
    pixel_index = 0;
    draw_on = asked;
    return draw_on;
}

// Follows the badge's choice of picture mode; returns true while it is on.
static bool picture_mode_update(void) {
    const bool asked = eeprom_i2c_picture_mode() && !text_on && !draw_on;
    if (asked == picture_on) return picture_on;
    const absolute_time_t deadline = make_timeout_time_ms(50);
    if (asked) {
        while (back_buffer_ready && !time_reached(deadline)) tight_loop_contents();
        back_buffer_ready = false;
        picture_blocks = (pic_ready *)framebuf[back_index()];
        pic_link_start(&picture_link, picture_blocks, picture_status);
        spi0_discard_ring();
        picture_late_rows = picture_worst_cycles = 0;
        picture_mode = true;
        __dmb();
        draw_wanted = true;
        picture_status[PIC_STATUS_SHOWN] = 1;  // ready for the picture
    } else {
        picture_status[PIC_STATUS_SHOWN] = 0;
        draw_wanted = false;
        while (draw_mode && !time_reached(deadline)) tight_loop_contents();
        __dmb();
        while (text_drawing && !time_reached(deadline)) tight_loop_contents();
        picture_mode = false;
    }
    header_matched = false;
    frame_start_pending = false;
    frame_complete = false;
    pixel_index = 0;
    picture_on = asked;
    return picture_on;
}

int main(void) {
    gpio_init(PIN_BOOST_EN);
    gpio_set_dir(PIN_BOOST_EN, GPIO_OUT);
    gpio_put(PIN_BOOST_EN, 0);

    dma_channel_claim(DMACH_PING);
    dma_channel_claim(DMACH_PONG);

    set_sys_clock_khz(126000, true);

    vreg_set_voltage(VREG_VOLTAGE_1_20);
    sleep_ms(10);

    text_lock = spin_lock_init(spin_lock_claim_unused(true));
    for (int i = 0; i < TEXT_CELL_BYTES; i += 2) {
        text_cells[i] = ' ';
        text_cells[i + 1] = 0x07;
    }
    text_init(NULL);  // no colour table yet
    proto_init(text_cells);

    build_row_table();
    fill_mask_buf();
    fill_test_card(back_index());
    back_buffer_ready = true;

    // Nothing but the bare minimum happens between the vreg settle delay
    // and multicore_launch_core1() -- pio_spi_slave_init() (a PIO program
    // load), neopixel_init() (also a PIO program load), the CS-edge GPIO
    // IRQ enable, and eeprom_i2c_start() (enables I2C0_IRQ) are ALL
    // deferred until AFTER the launch. Matches mirror_debug's own
    // hard-won lesson (see its src/main.c's identical comment): anything
    // that can preempt or briefly block core0 -- an IRQ, or PIO program
    // loading/SM config -- risks disrupting multicore_launch_core1()'s
    // SIO-FIFO-based handoff sequence if it lands mid-handshake (a
    // documented RP2350 core1-launch erratum). mirror_debug itself only
    // moved neopixel_init() after the launch and left its own
    // pio_spi_slave_init() call before it -- this file goes one step
    // further and moves both, since this session's first attempt at this
    // exact ordering (PIO SPI init before the launch) produced a
    // healthy-looking SPI/frame-counter trail but no monitor picture at
    // all, consistent with core1 never actually reaching hstx_dvi_init().
    // eeprom_i2c_start() hit the SAME symptom (2026-09-20) when placed at
    // the very top of main(), ahead of this launch, despite
    // eeprom_i2c.h's own "call first" instruction -- that instruction
    // predates pio-testcard's multicore split (testcard/src/main.c is
    // single-core) and doesn't hold here. Moved after the launch instead;
    // it's still the very next thing that runs, so the enumeration-speed
    // budget (section 5 mitigation #1, <20ms from power-good) is barely
    // touched -- core1 launch itself takes on the order of microseconds.
    multicore_launch_core1(core1_video_entry);

    pio_spi_slave_init();
    neopixel_init();
#if defined(HEXI_BOARD_PICO2)
    status_led_init();
#endif
    eeprom_i2c_start();
    gpio_set_irq_enabled_with_callback(PIN_CS, GPIO_IRQ_EDGE_FALL | GPIO_IRQ_EDGE_RISE, true, &cs_edge_irq_handler);

    bool heartbeat_red_on = false;
    absolute_time_t next_red_toggle = make_timeout_time_ms(500);
    absolute_time_t green_flash_until = nil_time;
#if defined(HEXI_BOARD_PICO2)
    absolute_time_t last_frame_time = nil_time;
    absolute_time_t next_led_toggle = make_timeout_time_ms(500);
    bool status_led_on = false;
#endif

    // Long, because the badge sends nothing while it loads an app or is busy: that is not a
    // disconnection, so the last picture stays up.
    #define IDLE_AFTER_MS 10000
    absolute_time_t last_byte_time = get_absolute_time();
    uint32_t last_total_bytes_seen = 0;

    bool ever_received_frame = false;
    bool testcard_logo_on = false;
    absolute_time_t next_testcard_blink = make_timeout_time_ms(700);

#ifdef DEBUG_SERIAL
    stdio_init_all();
    sleep_ms(200);
    printf("\npio_testcard DEBUG_SERIAL build: entering SPI0 receive loop (PIO-based, mode 0, TDHD header)\n");
    // Heartbeat (2026-09-20): printed every second regardless of whether
    // any frame has landed -- see hstx_irq_count's own comment. If this
    // stops advancing, core0's main loop itself has hung (e.g. stuck in
    // the frame_start_pending wait above, or somewhere in
    // spi0_process_ring()). If hstx_irq_count stops while heartbeat_count
    // keeps printing, core1/HSTX has hung independently. If both keep
    // advancing but frames_received doesn't, the badge simply isn't
    // sending -- not a firmware hang at all.
    absolute_time_t next_heartbeat = make_timeout_time_ms(1000);
    uint32_t heartbeat_count = 0;
#endif

    for (;;) {
        proto_poll();  // text commands from the badge
        draw_mode_update();
        text_mode_update();
        picture_mode_update();
        const bool mirror_off = text_on || draw_on || picture_on;  // the mirror's memory is in use
        if (draw_on) {
            draw_poll();
            draw_status_put(10, draw_late_lines);
            draw_status_put(12, draw_shown);
        } else if (picture_on) {
            picture_poll();
            last_byte_time = get_absolute_time();  // a picture may stay up for hours: not a lost connection
        } else if (text_on) {
            spi0_discard_ring();
        } else {
            spi0_process_ring();
        }

        gpio_put(PIN_BOOST_EN, (eeprom_i2c_ctrl() & EEPROM_CTRL_BOOST_EN) != 0);
        round_mask_wanted = eeprom_i2c_round_mask();

        if (total_bytes_seen != last_total_bytes_seen) {
            last_total_bytes_seen = total_bytes_seen;
            last_byte_time = get_absolute_time();
        }

        if (frame_start_pending) {
            // Same reasoning as testcard/src/main.c's original row_index==0
            // wait: a full frame takes ~100ms+ to arrive at 10MHz, many
            // multiples of one ~16ms vblank period, so in practice the
            // previous flip is always long done by the time a new frame's
            // header arrives -- this essentially never actually spins.
            // Bounded anyway (2026-09-20): a spurious frame_start_pending
            // (e.g. CS-line electrical bounce during physical hexpansion
            // reinsertion) landing while back_buffer_ready was
            // unexpectedly still set spun this forever on real hardware
            // -- confirmed via HDMI-capture evidence (identical
            // static-noise frames byte-for-byte across several seconds,
            // meaning the WHOLE main loop had stopped, not just the SPI
            // link, since fill_static_noise() below re-randomizes every
            // iteration in normal operation). A stuck flip is never
            // expected, so this bailout should never actually fire
            // normally -- if it ever does, pressing on with a possibly-
            // torn frame beats hanging the firmware permanently.
            absolute_time_t swap_wait_deadline = make_timeout_time_ms(50);
            while (back_buffer_ready && !time_reached(swap_wait_deadline)) {
                tight_loop_contents();
            }
            recv_buf = back_index();
            frame_start_pending = false;
        }

        if (frame_complete) {
            frame_complete = false;
            frames_received++;
            ever_received_frame = true;
            back_buffer_ready = true;
            green_flash_until = make_timeout_time_ms(80);
#if defined(HEXI_BOARD_PICO2)
            last_frame_time = get_absolute_time();
#endif
            last_frame_extra_cs_falls = cs_fall_count - cs_falls_at_header_match;
#ifdef DEBUG_SERIAL
            printf("frame landed #%lu, recv_buf=%d, front_index=%d, swap_count=%lu, header_match_count=%lu, total_bytes_seen=%lu, extra_cs_falls=%lu, abandoned_frames=%lu\n",
                   (unsigned long)frames_received, recv_buf, front_index,
                   (unsigned long)swap_count, (unsigned long)header_match_count,
                   (unsigned long)total_bytes_seen, (unsigned long)last_frame_extra_cs_falls,
                   (unsigned long)abandoned_frame_count);
#endif
        }

        bool genuinely_idle =
            absolute_time_diff_us(last_byte_time, get_absolute_time()) >= IDLE_AFTER_MS * 1000;
        if (genuinely_idle && ever_received_frame && !mirror_off) {
            fill_static_noise();
        }

#ifdef DEBUG_SERIAL
        if (time_reached(next_heartbeat)) {
            heartbeat_count++;
            next_heartbeat = delayed_by_ms(next_heartbeat, 1000);
            printf("heartbeat #%lu, hstx_irq_count=%lu, frames_received=%lu, header_match_count=%lu, total_bytes_seen=%lu, cs_fall_count=%lu\n",
                   (unsigned long)heartbeat_count, (unsigned long)hstx_irq_count,
                   (unsigned long)frames_received, (unsigned long)header_match_count,
                   (unsigned long)total_bytes_seen, (unsigned long)cs_fall_count);
        }
#endif

        if (total_bytes_seen == 0 && !mirror_off && time_reached(next_testcard_blink)) {
            testcard_logo_on = !testcard_logo_on;
            next_testcard_blink = delayed_by_ms(next_testcard_blink, 700);
            int buf = back_index();
            fill_test_card(buf);
            if (testcard_logo_on) {
                for (int logo_row = 0; logo_row < EMF_LOGO_SIZE; logo_row++) {
                    draw_test_card_logo_row(buf, logo_row);
                }
            }
            back_buffer_ready = true;
        }

        if (time_reached(next_red_toggle)) {
            heartbeat_red_on = !heartbeat_red_on;
            next_red_toggle = delayed_by_ms(next_red_toggle, 500);
        }
        bool green_active = !is_nil_time(green_flash_until) && !time_reached(green_flash_until);
        if (green_active) {
            neopixel_put(0, 20, 0);
        } else {
            neopixel_put(heartbeat_red_on ? 20 : 0, 0, 0);
        }

#if defined(HEXI_BOARD_PICO2)
        bool receiving = !is_nil_time(last_frame_time) &&
            absolute_time_diff_us(last_frame_time, get_absolute_time()) < FRAME_ACTIVE_MS * 1000;
        status_led_update(receiving, &next_led_toggle, &status_led_on);
#endif

        sleep_us(200);
    }
}
