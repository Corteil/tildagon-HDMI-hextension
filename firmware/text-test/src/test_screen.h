// The fixed test screen: column ruler, every character, all 16 colours.
#pragma once
#include <stdint.h>
#include "text_render.h"

static inline void put_text(uint8_t *cells, int col, int row, uint8_t attr, const char *s) {
    for (; *s && col < TEXT_COLS; s++, col++) {
        cells[(row * TEXT_COLS + col) * 2] = (uint8_t)*s;
        cells[(row * TEXT_COLS + col) * 2 + 1] = attr;
    }
}

static inline void fill_test_screen(uint8_t *cells) {
    for (int i = 0; i < TEXT_COLS * TEXT_ROWS; i++) {
        cells[i * 2] = ' ';
        cells[i * 2 + 1] = 0x07;
    }
    char ruler[TEXT_COLS + 1];
    for (int i = 0; i < TEXT_COLS; i++) ruler[i] = (char)('0' + (i + 1) % 10);
    ruler[TEXT_COLS] = 0;
    put_text(cells, 0, 0, 0x70, ruler);
    put_text(cells, 0, TEXT_ROWS - 1, 0x70, ruler);
    for (int r = 1; r < TEXT_ROWS - 1; r++) {
        put_text(cells, 0, r, 0x08, "|");
        put_text(cells, TEXT_COLS - 1, r, 0x08, "|");
    }
    put_text(cells, 3, 2, 0x0F, "HDMI hexpansion: 80 x 30 text mode test");
    for (int c = 32; c <= 126; c++) {
        char s[2] = {(char)c, 0};
        put_text(cells, 3 + (c - 32) % 32, 4 + (c - 32) / 32, 0x07, s);
    }
    for (int i = 0; i < 16; i++) {
        put_text(cells, 3 + i * 4, 8, (uint8_t)(i | (i == 0 ? 0x80 : 0)), "Ab3");
        put_text(cells, 3 + i * 4, 9, (uint8_t)(i << 4 | (i < 7 ? 0x0F : 0)), " x ");
    }
    put_text(cells, 3, 11, 0x0A, "def blink(led, n=10):");
    put_text(cells, 3, 12, 0x07, "    for i in range(n):");
    put_text(cells, 3, 13, 0x03, "        led.on()  # on");
    // worst case for the renderer: a new colour and a printable character in every cell
    put_text(cells, 3, 18, 0x0F, "Every cell below changes colour:");
    for (int r = 19; r < TEXT_ROWS - 1; r++) {
        for (int c = 1; c < TEXT_COLS - 1; c++) {
            char s2[2] = {(char)('!' + (r + c) % 94), 0};
            put_text(cells, c, r, (uint8_t)(1 + (r + c) % 15), s2);
        }
    }
}
