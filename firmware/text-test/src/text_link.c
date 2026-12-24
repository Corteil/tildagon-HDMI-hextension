// The I2C and SPI receivers. The SPI setup and pins are copied from
// ../../pio-testcard/src/main.c (see its comments for why they are as they are), and the
// I2C target setup from its eeprom_i2c.c.
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "pico/stdlib.h"
#include "spi_slave_rx.pio.h"
#include "text_link.h"
#include "text_proto.h"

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
#define SPI_RING_BITS 11
#define SPI_RING_SIZE (1u << SPI_RING_BITS)
#define SPI_QUIET_US  5000

#define I2C_SDA_PIN 4
#define I2C_SCL_PIN 5
#define I2C_ADDR    0x50

static uint8_t spi_rx_ring[SPI_RING_SIZE] __scratch_y("spi_rx_ring") __attribute__((aligned(SPI_RING_SIZE)));
static uint32_t spi_read_pos;
static uint spi_rx_dma_chan;
static uint spi_offset;
static absolute_time_t last_byte;

// After a transfer's last bit the state machine is already waiting for the next clock, and
// that wait does not look at CS. The badge makes a stray clock pulse when it closes or opens
// its SPI, which was taken as a bit: every later byte was then out of step and no screen was
// recognised. So start the state machine afresh, with no bits held, when CS goes high.
static void __not_in_flash_func(cs_high_isr)(void) {
    if (!(gpio_get_irq_event_mask(PIN_CS) & GPIO_IRQ_EDGE_RISE)) return;
    gpio_acknowledge_irq(PIN_CS, GPIO_IRQ_EDGE_RISE);
    if (!gpio_get(PIN_CS)) return;  // the next transfer has already begun
    pio_sm_restart(SPI_SLAVE_PIO, SPI_SLAVE_SM);
    pio_sm_exec(SPI_SLAVE_PIO, SPI_SLAVE_SM, pio_encode_jmp(spi_offset));  // to "idle"
}

static void pio_spi_slave_init(void) {
    pio_gpio_init(SPI_SLAVE_PIO, PIN_MOSI);
    pio_gpio_init(SPI_SLAVE_PIO, PIN_CS);
    pio_gpio_init(SPI_SLAVE_PIO, PIN_SCK);
    gpio_disable_pulls(PIN_MOSI);
    gpio_disable_pulls(PIN_CS);
    gpio_disable_pulls(PIN_SCK);
    gpio_disable_pulls(PIN_MISO);

    const uint offset = spi_offset = pio_add_program(SPI_SLAVE_PIO, &spi_slave_rx_program);
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset + spi_slave_rx_wrap_target, offset + spi_slave_rx_wrap);
    sm_config_set_in_pins(&c, PIN_MOSI);
    sm_config_set_jmp_pin(&c, PIN_CS);
    sm_config_set_in_shift(&c, false, true, 8);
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
    dma_channel_configure(
        spi_rx_dma_chan, &c2,
        spi_rx_ring, &SPI_SLAVE_PIO->rxf[SPI_SLAVE_SM],
        0xFFFFFFFFu,
        true
    );

    gpio_add_raw_irq_handler(PIN_CS, cs_high_isr);
    gpio_set_irq_enabled(PIN_CS, GPIO_IRQ_EDGE_RISE, true);
    irq_set_enabled(IO_IRQ_BANK0, true);
}

static void __not_in_flash_func(i2c_isr)(void) {
    i2c_hw_t *hw = i2c0->hw;
    const uint32_t stat = hw->intr_stat;

    while (hw->status & I2C_IC_STATUS_RFNE_BITS) {
        const uint32_t d = hw->data_cmd;
        proto_i2c_rx(d & I2C_IC_DATA_CMD_FIRST_DATA_BYTE_BITS, (uint8_t)d);
    }
    if (stat & I2C_IC_INTR_STAT_R_RESTART_DET_BITS) {
        hw->clr_restart_det;
        proto_i2c_stop();
    }
    if (stat & I2C_IC_INTR_STAT_R_STOP_DET_BITS) {
        hw->clr_stop_det;
        proto_i2c_stop();
    }
    if (stat & I2C_IC_INTR_STAT_R_RD_REQ_BITS) {
        hw->clr_rd_req;
        hw->data_cmd = proto_i2c_read();
    }
    if (stat & I2C_IC_INTR_STAT_R_TX_ABRT_BITS) hw->clr_tx_abrt;
}

static void i2c_target_init(void) {
    gpio_init(I2C_SDA_PIN);
    gpio_init(I2C_SCL_PIN);
    gpio_set_function(I2C_SDA_PIN, GPIO_FUNC_I2C);
    gpio_set_function(I2C_SCL_PIN, GPIO_FUNC_I2C);
    gpio_pull_up(I2C_SDA_PIN);
    gpio_pull_up(I2C_SCL_PIN);

    i2c_init(i2c0, 100000);
    i2c0->hw->enable = 0;
    i2c0->hw->con = I2C_IC_CON_SPEED_VALUE_FAST << I2C_IC_CON_SPEED_LSB
                    | I2C_IC_CON_IC_RESTART_EN_BITS | I2C_IC_CON_TX_EMPTY_CTRL_BITS
                    | I2C_IC_CON_RX_FIFO_FULL_HLD_CTRL_BITS;  // stretch the clock, lose nothing
    i2c0->hw->sar = I2C_ADDR;
    i2c0->hw->rx_tl = 0;
    i2c0->hw->enable = 1;
    i2c0->hw->intr_mask = I2C_IC_INTR_MASK_M_RX_FULL_BITS | I2C_IC_INTR_MASK_M_RD_REQ_BITS
                          | I2C_IC_INTR_MASK_M_STOP_DET_BITS | I2C_IC_INTR_MASK_M_RESTART_DET_BITS
                          | I2C_IC_INTR_MASK_M_TX_ABRT_BITS;
    irq_set_exclusive_handler(I2C0_IRQ, i2c_isr);
    irq_set_enabled(I2C0_IRQ, true);
}

void link_start(void) {
    pio_spi_slave_init();
    i2c_target_init();
}

void link_poll(void) {
    const uint32_t write_addr = dma_channel_hw_addr(spi_rx_dma_chan)->write_addr;
    const uint32_t write_pos = (write_addr - (uintptr_t)spi_rx_ring) & (SPI_RING_SIZE - 1);
    if (spi_read_pos != write_pos) {
        last_byte = get_absolute_time();
        while (spi_read_pos != write_pos) {
            proto_spi_byte(spi_rx_ring[spi_read_pos]);
            spi_read_pos = (spi_read_pos + 1) & (SPI_RING_SIZE - 1);
        }
    } else if (absolute_time_diff_us(last_byte, get_absolute_time()) > SPI_QUIET_US) {
        proto_spi_idle();
    }
    proto_poll();
    text_style_step(4);  // after a change of colours: a few microseconds at a time
}
