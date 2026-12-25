// Draw mode: the badge sends a list of what to draw, and this draws it, 640 x 480 in 16
// colours. No Pico dependencies, so it also builds on a computer for the tests.
//
// The list, little endian (coordinates are signed 16-bit pixels):
//   "TDHL", u16 length of the commands, u16 checksum (Fletcher-16 of the commands), commands
//
//   0x01 PALETTE  bank (0 above the split line, 1 below), first, count, count x RGB565
//   0x02 SPLIT    y: the first line that uses bank 1
//   0x03 CLEAR    colour
//   0x04 CLIP     x0, y0, x1, y1 (the ends are not included)
//   0x05 COLOUR   colour
//   0x06 RECT     x, y, w, h
//   0x07 LINES    width (1-8), count, count x (x0, y0, x1, y1)
//   0x08 POLY     count (3-64), count x (x, y): filled, even-odd
//   0x09 TEXT     x, y, scale (1-4), length, characters: x, y is the top left
//   0x0A DISC     x, y, radius: filled
//   0x0B DIM      x, y, w, h: every other pixel black, for a see-through panel
//   0x0C BLIT     x, y, w, h, then h rows of (w + 1) / 2 bytes: pixels, the left one in the high
//                 half, as MicroPython's framebuf.GS4_HMSB. Not clipped to CLIP, only to the picture
//   0x0D KEEP     start from the picture on the screen, to change part of it (the first command)
//   0x0E MORE     another list follows for the same picture: don't show it yet (the last command)
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define DRAW_W 640
#define DRAW_H 480
#define DRAW_STRIDE (DRAW_W / 2)              // two pixels a byte, the left one in the high half
#define DRAW_BYTES (DRAW_STRIDE * DRAW_H)
#define DRAW_MAX_LIST 16384

typedef struct {
    uint16_t palette[2][16];
    int split;
    const uint8_t *shown;  // the picture on the screen, for KEEP (NULL: none)
    bool more;             // set by MORE
} draw_look_t;

// Carry out a list's commands on buf (4-byte aligned). Returns false, having stopped there, at
// anything that is not a whole, known command. Never writes outside buf, whatever the list says.
bool draw_run(uint8_t *buf, draw_look_t *look, const uint8_t *list, uint32_t len);

uint16_t draw_checksum(const uint8_t *data, uint32_t len);
