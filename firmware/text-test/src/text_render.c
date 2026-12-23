#include "text_render.h"

#ifdef PICO_ON_DEVICE
#include "pico.h"
#define IN_RAM(f) __not_in_flash_func(f)
// Without this the compiler puts the font in flash, where a cache miss would stall a line.
#define FONT_RAM __not_in_flash("font")
#else
#define IN_RAM(f) f
#define FONT_RAM
#endif
#include "font8x16.h"

uint16_t text_palette[16] = {
    0x0000, 0x0015, 0x0540, 0x0555, 0xA800, 0xA815, 0xAAA0, 0xAD55,
    0x52AA, 0x52BF, 0x57EA, 0x57FF, 0xFAAA, 0xFABF, 0xFFEA, 0xFFFF,
};

// Four ready-made pixels for every colour byte and half of a glyph row, so that a line
// costs the same however often the colour changes, with little work per cell. 32 KB of RAM.
typedef struct {
    uint32_t left, right;  // two pixels each; the left pixel is the low half word
} quad_t;
static quad_t quads[256][16];

void text_init(void) {
    for (int attr = 0; attr < 256; attr++) {
        const uint32_t fg = text_palette[attr & 15], bg = text_palette[attr >> 4];
        for (int bits = 0; bits < 16; bits++) {
            quads[attr][bits].left = (bits & 8 ? fg : bg) | (bits & 4 ? fg : bg) << 16;
            quads[attr][bits].right = (bits & 2 ? fg : bg) | (bits & 1 ? fg : bg) << 16;
        }
    }
}

static inline void draw_cell(quad_t *out, const quad_t *colour, unsigned bits) {
    out[0] = colour[bits >> 4];
    out[1] = colour[bits & 15];
}

void IN_RAM(text_render_line)(uint32_t out[TEXT_LINE_WORDS], const uint8_t *cells, int y,
                              int cursor_col, int cursor_row) {
    const int row = y >> 4, gy = y & 15;
    const uint8_t *cell = cells + row * TEXT_COLS * 2;
    quad_t *p = (quad_t *)out;

    for (int col = 0; col < TEXT_COLS; col++, cell += 2, p += 2) {
        const unsigned glyph = (unsigned)cell[0] - FONT_FIRST;
        draw_cell(p, quads[cell[1]], glyph <= FONT_LAST - FONT_FIRST ? font8x16[glyph][gy] : 0);
    }
    if (row == cursor_row && gy >= 14 && cursor_col >= 0 && cursor_col < TEXT_COLS) {
        draw_cell((quad_t *)out + cursor_col * 2,
                  quads[cells[(row * TEXT_COLS + cursor_col) * 2 + 1]], 0xFF);
    }
}
