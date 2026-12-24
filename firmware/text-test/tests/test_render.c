// Computer test of the renderer. With a file name, also saves the test screen as a PPM.
//   cc -Wall -Isrc -I../common tests/test_render.c ../common/text_render.c -o /tmp/test_render && /tmp/test_render
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "test_screen.h"

static uint8_t cells[TEXT_CELL_BYTES];
static uint32_t line[TEXT_LINE_WORDS];

static uint16_t pixel(int x) { return (uint16_t)(line[x / 2] >> (16 * (x & 1))); }

int main(int argc, char **argv) {
    static uint32_t table[TEXT_TABLE_BYTES / 4];
    text_style_step(256);  // no memory yet: must do nothing
    text_init(table);
    const uint16_t fg = text_palette[15], bg = text_palette[1];
    memset(cells, 0, sizeof cells);
    put_text(cells, 79, 29, 0x1F, "A");
    // every pixel of one glyph row matches the font: find a row with ink, then compare
    int ink = 0;
    for (int gy = 0; gy < 16; gy++) {
        text_render_line(line, cells, 29 * 16 + gy, -1, -1);
        for (int x = 0; x < 632; x++) assert(pixel(x) == 0);
        for (int x = 632; x < 640; x++) {
            assert(pixel(x) == fg || pixel(x) == bg);
            ink += pixel(x) == fg;
        }
    }
    assert(ink > 10);
    // the cursor underlines only its own cell, on the last two rows
    for (int gy = 0; gy < 16; gy++) {
        text_render_line(line, cells, gy, 1, 0);
        for (int x = 0; x < 16; x++) assert(pixel(x) == 0);  // colour 0 on 0 stays black
    }
    put_text(cells, 1, 0, 0x1F, " ");
    for (int gy = 0; gy < 16; gy++) {
        text_render_line(line, cells, gy, 1, 0);
        for (int x = 8; x < 16; x++) assert(pixel(x) == (gy >= 14 ? fg : bg));
        assert(pixel(7) == 0 && pixel(16) == 0);
    }
    // scanlines dim the odd lines only, and the retro font differs
    memset(cells, 0, sizeof cells);
    put_text(cells, 0, 0, 0x0F, "A");
    uint32_t mono[16][4];
    for (int gy = 0; gy < 16; gy++) {
        text_render_line(line, cells, gy, -1, -1);
        memcpy(mono[gy], line, 16);
    }
    text_set_style(COLOURS_FULL, true, FONT_MONO);
    for (int gy = 0; gy < 16; gy++) {
        text_render_line(line, cells, gy, -1, -1);
        for (int x = 0; x < 8; x++) {
            const uint16_t was = (uint16_t)(mono[gy][x / 2] >> (16 * (x & 1)));
            assert((gy & 1) && was ? pixel(x) && pixel(x) < was : pixel(x) == was);
        }
    }
    text_set_style(COLOURS_FULL, false, FONT_RETRO);
    int differs = 0;
    for (int gy = 0; gy < 16; gy++) {
        text_render_line(line, cells, gy, -1, -1);
        differs |= memcmp(mono[gy], line, 16) != 0;
    }
    assert(differs);
    text_set_style(COLOURS_FULL, false, FONT_MONO);
    if (argc > 1) {
        if (argc > 4) {
            text_set_style(atoi(argv[2]), atoi(argv[3]), atoi(argv[4]));
            text_style_step(256);
        }
        fill_test_screen(cells);
        put_text(cells, 3, 16, 0x0E, "worst line (measured on the board)");
        FILE *f = fopen(argv[1], "wb");
        fprintf(f, "P6 640 480 255\n");
        for (int y = 0; y < 480; y++) {
            text_render_line(line, cells, y, 24, 13);
            for (int x = 0; x < 640; x++) {
                uint16_t p = pixel(x);
                fputc((p >> 11) * 255 / 31, f);
                fputc(((p >> 5) & 63) * 255 / 63, f);
                fputc((p & 31) * 255 / 31, f);
            }
        }
        fclose(f);
    }
    puts("render tests passed");
    return 0;
}
