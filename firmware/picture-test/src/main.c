// Picture mode speed test: shows compressed 640x480 photos (../../common/picture.h), unpacked just
// before they are sent, and counts the lines that weren't ready in time. The results are written on
// the picture. It takes nothing from the badge. See ../README.md.
// The video timing and HSTX setup are copied from ../text-test/src/main.c.
#include <stdio.h>
#include <string.h>
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/structs/bus_ctrl.h"
#include "hardware/structs/hstx_ctrl.h"
#include "hardware/structs/hstx_fifo.h"
#include "hardware/structs/m33.h"
#include "hardware/sync.h"
#include "hardware/vreg.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "picture.h"
#include "photos.h"
#define FONT_RAM
#include "font8x16.h"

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

#define DMACH_PING 0
#define DMACH_PONG 1
#define ROW_CYCLES 16000  // four lines of 800 pixel clocks at 25.2 MHz, with clk_sys at 126 MHz

static pic_block picture[PIC_ROWS * PIC_COLS];  // 153,600 bytes
static pic_ready ready[PIC_ROWS * PIC_COLS];    // 230,400 bytes: the size of one mirror picture
static uint32_t lines[2][4][PIC_LINE_WORDS];    // block row r is unpacked into lines[r & 1]
static uint32_t scratch[8192];                  // what the other core copies into, to be busy

// The tests, shown in turn
#define TESTS 4
static const char *const test_name[TESTS] = {
    "8 byte blocks, quiet", "8 byte blocks, busy ", "12 byte blocks, quiet", "12 byte blocks, busy "};
#define IS_READY(t) ((t) >= 2)
#define IS_BUSY(t)  ((t) & 1)

static bool dma_pong = false;
static uint v_scanline = 2;
static bool pixels_next = false;
static volatile int want_row = 0, drawn_row = -1;
static volatile int test_wanted = 0, test_shown = 0;  // changed only between pictures
static volatile uint32_t frames = 0;
static volatile uint32_t late[TESTS], worst[TESTS], shown_frames[TESTS];

void __scratch_x("") dma_irq_handler(void) {
    uint ch_num = dma_pong ? DMACH_PONG : DMACH_PING;
    dma_channel_hw_t *ch = &dma_hw->ch[ch_num];
    dma_hw->intr = 1u << ch_num;
    dma_pong = !dma_pong;

    if (v_scanline >= MODE_V_FRONT_PORCH && v_scanline < MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH) {
        ch->read_addr = (uintptr_t)vblank_line_vsync_on;
        ch->transfer_count = count_of(vblank_line_vsync_on);
    } else if (v_scanline < MODE_V_TOTAL_LINES - MODE_V_ACTIVE_LINES) {
        ch->read_addr = (uintptr_t)vblank_line_vsync_off;
        ch->transfer_count = count_of(vblank_line_vsync_off);
    } else if (!pixels_next) {
        ch->read_addr = (uintptr_t)vactive_line;
        ch->transfer_count = count_of(vactive_line);
        pixels_next = true;
        return;
    } else {
        const int y = (int)(v_scanline - (MODE_V_TOTAL_LINES - MODE_V_ACTIVE_LINES));
        const int row = y >> 2;
        ch->read_addr = (uintptr_t)lines[row & 1][y & 3];
        ch->transfer_count = PIC_LINE_WORDS;
        pixels_next = false;
        // Only at a row's first line: by its last one, the next row is often drawn already
        if ((y & 3) == 0 && drawn_row != row) late[test_shown]++;
        // The line before this one has been sent, so at the first line of a row the other four are free
        if ((y & 3) == 0 && row < PIC_ROWS - 1) want_row = row + 1;
        if (y == MODE_V_ACTIVE_LINES - 1) {
            frames++;
            shown_frames[test_shown]++;
        }
        // Row 0 uses the lines of row 118, which are free, but row 119 is still being sent
        if (y == MODE_V_ACTIVE_LINES - 1) want_row = 0;
    }
    v_scanline = (v_scanline + 1) % MODE_V_TOTAL_LINES;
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

// core1: video, and unpacking each four lines just before they are needed. All of it in RAM: waiting
// for flash could hold up the video interrupt until the picture loses its place.
static void __not_in_flash_func(draw_row)(int test, int row) {
    if (IS_READY(test)) pic_draw_ready(lines[row & 1][0], &ready[row * PIC_COLS]);
    else pic_draw_blocks(lines[row & 1][0], &picture[row * PIC_COLS]);
}

static void __not_in_flash_func(core1_video_entry)(void) {
    m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    draw_row(0, 0);
    drawn_row = 0;
    hstx_dvi_init();
    for (;;) {
        const int row = want_row;
        if (row == drawn_row) continue;
        if (row == 0) test_shown = test_wanted;
        const int test = test_shown;
        const uint32_t start = m33_hw->dwt_cyccnt;
        draw_row(test, row);
        const uint32_t taken = m33_hw->dwt_cyccnt - start;
        drawn_row = row;
        if (taken > worst[test]) worst[test] = taken;
    }
}

// Write text on the picture itself: a letter is 2 x 4 blocks, white on black.
static void put_text(int col, int row, const char *s) {
    for (; *s && col < PIC_COLS / 2; s++, col++) {
        const uint8_t *shape = font8x16[0][*s - FONT_FIRST];
        for (int by = 0; by < 4; by++) {
            for (int bx = 0; bx < 2; bx++) {
                pic_block k = {0xFFFF, 0x0000, 0};
                for (int i = 0; i < 16; i++) {
                    const int x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
                    if (!(shape[y] >> (7 - x) & 1)) k.pick |= 1u << (2 * i);
                }
                const int at = (row * 4 + by) * PIC_COLS + col * 2 + bx;
                picture[at] = k;
                pic_prepare(&ready[at], &k, 1);
            }
        }
    }
}

static void show_photo(int n) {
    memcpy(picture, photos[n], sizeof picture);
    pic_prepare(ready, picture, count_of(picture));
}

static void show_results(uint32_t seconds) {
    char s[PIC_COLS / 2 + 1];
    for (int t = 0; t < TESTS; t++) {
        snprintf(s, sizeof s, "%c %-21s  worst %5lu of %d  late %lu  pictures %lu ",
                 t == test_shown ? '>' : ' ', test_name[t], (unsigned long)worst[t], ROW_CYCLES,
                 (unsigned long)late[t], (unsigned long)shown_frames[t]);
        put_text(2, 24 + t, s);
    }
    snprintf(s, sizeof s, "  %lu pictures in %lu s ", (unsigned long)frames, (unsigned long)seconds);
    put_text(2, 28, s);
}

int main(void) {
    dma_channel_claim(DMACH_PING);
    dma_channel_claim(DMACH_PONG);
    set_sys_clock_khz(126000, true);
    vreg_set_voltage(VREG_VOLTAGE_1_20);
    sleep_ms(10);

    show_photo(0);
    multicore_launch_core1(core1_video_entry);

    // Each test for 5 seconds. A new photo is put in while the old one is on the screen.
    for (uint32_t second = 0;; second++) {
        const int step = second / 5;
        if (second % 5 == 0) {
            test_wanted = step % TESTS;
            show_photo(step / TESTS % PHOTOS);
        }
        show_results(second);
        const absolute_time_t end = from_us_since_boot((uint64_t)(second + 1) * 1000000);
        while (!time_reached(end)) {
            // As hard on the memory as this core can be: far more than a picture arriving over SPI
            if (IS_BUSY(test_wanted)) memcpy(scratch, picture, sizeof scratch);
        }
    }
}
