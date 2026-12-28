// Compressed pictures: 640x480 in 4 bits a pixel (153,600 bytes), unpacked as they are shown.
// Each 4x4 block has two RGB565 colours, a and b, and two blends of them; every pixel is one of the
// four. It is BC1 (DXT1) with blends that are quicker to work out, always four colours, little-endian.
#pragma once
#include <stdint.h>

#define PIC_W 640
#define PIC_H 480
#define PIC_COLS (PIC_W / 4)
#define PIC_ROWS (PIC_H / 4)
#define PIC_LINE_WORDS (PIC_W / 2)  // two pixels a word, the left one in the low half

typedef struct {
    uint16_t a, b;  // colours 0 and 1. Colour 2 is 11/16 a + 5/16 b, colour 3 the other way round
    uint32_t pick;  // 2 bits a pixel, the top left one lowest, row by row
} pic_block;        // 8 bytes: what is sent

typedef struct {
    uint32_t colours[2];  // the four colours, worked out
    uint32_t pick;
} pic_ready;              // 12 bytes: quicker to show

void pic_prepare(pic_ready *to, const pic_block *from, int count);
// Unpack one row of blocks into four lines, one after the other in memory.
void pic_draw_blocks(uint32_t *lines, const pic_block *row);
void pic_draw_ready(uint32_t *lines, const pic_ready *row);
