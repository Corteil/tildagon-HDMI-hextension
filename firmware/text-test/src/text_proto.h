// What the badge sends, over I2C (commands) or SPI (whole screens), and what it does to
// the screen. No Pico dependencies, so it also builds on a computer for the tests.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "text_render.h"

// I2C: address 0x50 with a 16-bit register address, like the ID EEPROM.
#define PROTO_REG_STATUS  0x8000  // read: "TXT1", cols, rows, done, dropped, spi frames (u16 LE)
#define PROTO_REG_COMMAND 0x8010  // write: one command per transaction
#define PROTO_MAX_COMMAND 192

enum {
    CMD_CLEAR = 1,  // colour
    CMD_TEXT,       // col, row, colour, characters...
    CMD_CELLS,      // col, row, (character, colour)...
    CMD_CURSOR,     // col, row, visible
    CMD_SCROLL,     // top row, bottom row, lines (signed, + is up), colour, then optional characters for
                    // the last blank row (first if scrolling down), so both changes show together
    CMD_STYLE,      // colours (0 full, 1 green, 2 amber, 3 white), scanlines, font (0 mono, 1 retro)
};

extern volatile int proto_cursor_col, proto_cursor_row;  // col -1: hidden
extern volatile uint16_t proto_done, proto_dropped, proto_spi_frames;

void proto_init(uint8_t *cells);

// Held while the cells are changed, so that the video core never copies a half-done change.
// The device provides these (main.c); on a computer they do nothing.
#ifdef PICO_ON_DEVICE
void proto_lock(void);
void proto_unlock(void);
#else
static inline void proto_lock(void) {}
static inline void proto_unlock(void) {}
#endif

void proto_i2c_rx(bool first, uint8_t byte);  // first: first byte after the I2C address
void proto_i2c_stop(void);                    // STOP or repeated START
uint8_t proto_i2c_read(void);
void proto_poll(void);                        // carry out the queued I2C commands

void proto_spi_byte(uint8_t byte);  // "TDHT", flags, col, row, 4800 cell bytes. Flags: bit 0 cursor, bits 1-2 colours,
                                    // bit 3 scanlines, bit 4 retro font
void proto_spi_idle(void);          // the line has gone quiet: drop a part-received screen
