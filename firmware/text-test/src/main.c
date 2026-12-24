// Text mode test: an 80x30 screen on the whole 640x480 output. It starts with a fixed test
// screen, then shows what the badge sends over I2C or SPI. The bottom row shows the time
// taken to draw each line. Steps 1 and 2 of hdmi-text-mode-plan.md.
// The video timing and HSTX setup are copied from ../pio-testcard/src/main.c.
#include <stdio.h>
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
#include "test_screen.h"
#include "text_link.h"
#include "text_proto.h"
#include "text_render.h"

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
#define LINE_CYCLES 4000  // 800 pixel clocks at 25.2 MHz, with clk_sys at 126 MHz

static uint8_t cells[TEXT_CELL_BYTES] __attribute__((aligned(4)));  // what the badge changes
static uint8_t shown[TEXT_CELL_BYTES] __attribute__((aligned(4)));  // this frame's copy, drawn from
static int shown_cursor_col = -1, shown_cursor_row = 0;
static spin_lock_t *cells_lock;
static uint32_t colour_table[TEXT_TABLE_BYTES / 4];
static uint32_t line_buf[2][TEXT_LINE_WORDS];  // line y is drawn into line_buf[y & 1]

static bool dma_pong = false;
static uint v_scanline = 2;
static bool pixels_next = false;
static volatile int want_line = 0, drawn_line = -1;
static volatile uint32_t frames = 0, late_lines = 0, worst_cycles = 0;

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
        ch->read_addr = (uintptr_t)line_buf[y & 1];
        ch->transfer_count = TEXT_LINE_WORDS;
        pixels_next = false;
        if (drawn_line != y) late_lines++;
        want_line = (y + 1) % MODE_V_ACTIVE_LINES;
        if (want_line == 0) frames++;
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

// Interrupts stay on while it is held: core1 has a video interrupt to answer every line, and
// no interrupt handler takes this lock.
void __not_in_flash_func(proto_lock)(void) { spin_lock_unsafe_blocking(cells_lock); }
void __not_in_flash_func(proto_unlock)(void) { spin_unlock_unsafe(cells_lock); }

// Take a copy of the screen for the next frame, so that a change never shows half done.
// Called at the start of the vertical blank, which is far longer than the copy.
static void __not_in_flash_func(take_screen)(void) {
    proto_lock();
    const uint32_t *from = (const uint32_t *)cells;
    uint32_t *to = (uint32_t *)shown;
    for (int i = 0; i < TEXT_CELL_BYTES / 4; i++) {
        to[i] = from[i];
        // Stops the compiler calling memcpy instead: that is in flash, where a cache miss can
        // hold up the video interrupt until the picture loses its place.
        __compiler_memory_barrier();
    }
    shown_cursor_col = proto_cursor_col;
    shown_cursor_row = proto_cursor_row;
    proto_unlock();
}

static void __not_in_flash_func(draw_line)(int y) {
    const bool blink_on = (frames / 30) & 1;
    text_render_line(line_buf[y & 1], shown, y, blink_on ? shown_cursor_col : -1, shown_cursor_row);
}

// core1: video, and drawing each line just before it is needed
static void __not_in_flash_func(core1_video_entry)(void) {
    m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    take_screen();
    draw_line(0);
    drawn_line = 0;
    hstx_dvi_init();
    for (;;) {
        const int y = want_line;
        if (y == drawn_line) continue;
        if (y == 0) take_screen();
        const uint32_t start = m33_hw->dwt_cyccnt;
        draw_line(y);
        const uint32_t taken = m33_hw->dwt_cyccnt - start;
        drawn_line = y;
        if (taken > worst_cycles) worst_cycles = taken;
    }
}

int main(void) {
    dma_channel_claim(DMACH_PING);
    dma_channel_claim(DMACH_PONG);
    set_sys_clock_khz(126000, true);
    vreg_set_voltage(VREG_VOLTAGE_1_20);
    sleep_ms(10);

    cells_lock = spin_lock_init(spin_lock_claim_unused(true));
    text_init(colour_table);
    fill_test_screen(cells);
    proto_init(cells);
    proto_cursor_col = 24;
    proto_cursor_row = 13;
    multicore_launch_core1(core1_video_entry);
    link_start();  // after the launch, as in pio-testcard

    absolute_time_t next_stats = make_timeout_time_ms(1000);
    for (;;) {
        link_poll();
        if (!time_reached(next_stats)) continue;
        next_stats = make_timeout_time_ms(1000);
        char s[TEXT_COLS + 1];
        snprintf(s, sizeof s, "worst %lu/%d  late %lu  i2c %u  dropped %u  spi %u      ",
                 (unsigned long)worst_cycles, LINE_CYCLES, (unsigned long)late_lines,
                 proto_done, proto_dropped, proto_spi_frames);
        proto_lock();
        put_text(cells, 0, TEXT_ROWS - 1, late_lines ? 0x4F : 0x70, s);
        proto_unlock();
    }
}
