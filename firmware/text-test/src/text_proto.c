#include "text_proto.h"
#include <string.h>

#ifdef PICO_ON_DEVICE
#include "pico.h"
#define IN_RAM(f) __not_in_flash_func(f)
#else
#define IN_RAM(f) f
#endif

#define QUEUE_SLOTS 32  // a power of two
#define SPI_HEADER 3    // flags, cursor column, cursor row

volatile int proto_cursor_col = -1, proto_cursor_row = 0;
volatile uint16_t proto_done, proto_dropped, proto_spi_frames;

static uint8_t *screen;

// I2C: the interrupt fills queue[head], proto_poll() empties queue[tail]
static struct {
    uint16_t len;
    uint8_t data[PROTO_MAX_COMMAND];
} queue[QUEUE_SLOTS];
static volatile uint32_t head, tail;
static uint16_t reg, length;
static int address_bytes;
static bool bad;

void proto_init(uint8_t *cells) {
    screen = cells;
    head = tail = 0;
    address_bytes = length = 0;
    bad = false;
}

void IN_RAM(proto_i2c_stop)(void) {
    if (address_bytes == 2 && reg == PROTO_REG_COMMAND && length) {
        if (bad) {
            proto_dropped++;
        } else {
            queue[head % QUEUE_SLOTS].len = length;
            head++;
        }
    }
    length = 0;  // the register address stays, for a read after a repeated START
    bad = false;
}

void IN_RAM(proto_i2c_rx)(bool first, uint8_t byte) {
    if (first) {
        proto_i2c_stop();
        address_bytes = 0;
    }
    if (address_bytes == 0) {
        reg = (uint16_t)(byte << 8);
        address_bytes = 1;
    } else if (address_bytes == 1) {
        reg |= byte;
        address_bytes = 2;
    } else if (reg == PROTO_REG_COMMAND) {
        if (length >= PROTO_MAX_COMMAND || head - tail >= QUEUE_SLOTS) bad = true;
        else queue[head % QUEUE_SLOTS].data[length++] = byte;
        if (bad && !length) length = 1;  // so that a full queue is still counted
    }
}

uint8_t IN_RAM(proto_i2c_read)(void) {
    const unsigned offset = (unsigned)reg - PROTO_REG_STATUS;
    reg++;
    switch (offset) {
    case 0: return 'T';
    case 1: return 'X';
    case 2: return 'T';
    case 3: return '1';
    case 4: return TEXT_COLS;
    case 5: return TEXT_ROWS;
    case 6: return proto_done & 0xFF;
    case 7: return proto_done >> 8;
    case 8: return proto_dropped & 0xFF;
    case 9: return proto_dropped >> 8;
    case 10: return proto_spi_frames & 0xFF;
    case 11: return proto_spi_frames >> 8;
    default: return 0xFF;  // blank EEPROM everywhere else
    }
}

static void blank_rows(int from, int to, uint8_t colour) {
    for (int i = from * TEXT_COLS; i < (to + 1) * TEXT_COLS; i++) {
        screen[i * 2] = ' ';
        screen[i * 2 + 1] = colour;
    }
}

static void put_chars(int col, int row, uint8_t colour, const uint8_t *chars, int n) {
    for (; n > 0 && col < TEXT_COLS; n--, col++) {
        screen[(row * TEXT_COLS + col) * 2] = *chars++;
        screen[(row * TEXT_COLS + col) * 2 + 1] = colour;
    }
}

static void run(const uint8_t *c, int n) {
    switch (c[0]) {
    case CMD_CLEAR:
        if (n >= 2) blank_rows(0, TEXT_ROWS - 1, c[1]);
        break;
    case CMD_TEXT:
        if (n >= 4 && c[2] < TEXT_ROWS) put_chars(c[1], c[2], c[3], c + 4, n - 4);
        break;
    case CMD_CELLS:
        if (n >= 3 && c[1] < TEXT_COLS && c[2] < TEXT_ROWS) {
            const int at = (c[2] * TEXT_COLS + c[1]) * 2;
            int bytes = (n - 3) & ~1;
            if (bytes > TEXT_CELL_BYTES - at) bytes = TEXT_CELL_BYTES - at;
            memcpy(screen + at, c + 3, (size_t)bytes);
        }
        break;
    case CMD_CURSOR:
        if (n >= 4) {
            proto_cursor_row = c[2];
            proto_cursor_col = (c[3] && c[1] < TEXT_COLS) ? c[1] : -1;
        }
        break;
    case CMD_STYLE:
        if (n >= 4) text_set_style(c[1], c[2] != 0, c[3]);
        break;
    case CMD_SCROLL:
        if (n >= 5 && c[1] <= c[2] && c[2] < TEXT_ROWS) {
            const int top = c[1], bottom = c[2], lines = (int8_t)c[3], height = bottom - top + 1;
            const int up = lines > 0 ? lines : -lines;
            if (up >= height) {
                blank_rows(top, bottom, c[4]);
            } else if (lines) {
                uint8_t *at = screen + top * TEXT_COLS * 2;
                const size_t shift = (size_t)up * TEXT_COLS * 2, keep = (size_t)(height - up) * TEXT_COLS * 2;
                if (lines > 0) {
                    memmove(at, at + shift, keep);
                    blank_rows(bottom - up + 1, bottom, c[4]);
                } else {
                    memmove(at + shift, at, keep);
                    blank_rows(top, top + up - 1, c[4]);
                }
            }
            if (lines) put_chars(0, lines > 0 ? bottom : top, c[4], c + 5, n - 5);
        }
        break;
    }
}

void proto_poll(void) {
    while (tail != head) {
        proto_lock();
        run(queue[tail % QUEUE_SLOTS].data, queue[tail % QUEUE_SLOTS].len);
        proto_unlock();
        tail++;
        proto_done++;
    }
}

static uint32_t window;
static int spi_at = -1;  // -1: looking for "TDHT"
static uint8_t spi_frame[SPI_HEADER + TEXT_CELL_BYTES];

void proto_spi_idle(void) {
    spi_at = -1;
    window = 0;
}

void proto_spi_byte(uint8_t byte) {
    if (spi_at < 0) {
        window = window << 8 | byte;
        if (window == 0x54444854u) spi_at = 0;  // "TDHT"
        return;
    }
    spi_frame[spi_at++] = byte;
    if (spi_at == (int)sizeof spi_frame) {
        proto_lock();
        memcpy(screen, spi_frame + SPI_HEADER, TEXT_CELL_BYTES);
        proto_cursor_row = spi_frame[2];
        proto_cursor_col = ((spi_frame[0] & 1) && spi_frame[1] < TEXT_COLS) ? spi_frame[1] : -1;
        proto_unlock();
        text_set_style((spi_frame[0] >> 1) & 3, spi_frame[0] & 8, (spi_frame[0] >> 4) & 1);
        proto_spi_frames++;
        proto_spi_idle();
    }
}
