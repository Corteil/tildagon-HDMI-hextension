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

// the sixteen colours of the full colour style
static const uint16_t full_colours[16] = {
    0x0000, 0x0015, 0x0540, 0x0555, 0xA800, 0xA815, 0xAAA0, 0xAD55,
    0x52AA, 0x52BF, 0x57EA, 0x57FF, 0xFAAA, 0xFABF, 0xFFEA, 0xFFFF,
};
// phosphor colours at full brightness, as red, green, blue
static const uint8_t tints[COLOURS_COUNT][3] = {
    [COLOURS_GREEN] = {60, 255, 90}, [COLOURS_AMBER] = {255, 176, 0}, [COLOURS_WHITE] = {225, 235, 235},
};
uint16_t text_palette[16];

// Four ready-made pixels for every colour byte and half of a glyph row, so that a line
// costs the same however often the colour changes, with little work per cell. The second
// table is at reduced brightness, for scanlines. 64 KB of RAM.
typedef struct {
    uint32_t left, right;  // two pixels each; the left pixel is the low half word
} quad_t;
static quad_t (*quads)[16], (*dim_quads)[16];  // 256 entries each, in memory lent to text_init()
_Static_assert(2 * 256 * 16 * sizeof(quad_t) == TEXT_TABLE_BYTES, "TEXT_TABLE_BYTES is wrong");

// A character's sixteen rows, for draw_list.c; NULL if the font has no such character.
const uint8_t *IN_RAM(text_glyph)(unsigned c) {
    return c >= FONT_FIRST && c <= FONT_LAST ? font8x16[FONT_MONO][c - FONT_FIRST] : 0;
}

static volatile int font_in_use = FONT_MONO;
static volatile bool scanlines_on = false;
static int colours_in_use = COLOURS_FULL;
static int rebuild_at = 256;  // next colour entry to rebuild; 256: up to date

// One colour screen: each of the sixteen colours becomes a shade, by how bright it is.
// Black stays black, and no other colour is too dim to read.
static void set_palette(int colours) {
    for (int i = 0; i < 16; i++) {
        const unsigned c = full_colours[i];
        if (colours == COLOURS_FULL || c == 0) {
            text_palette[i] = (uint16_t)c;
            continue;
        }
        const unsigned lum = ((c >> 11) * 255 / 31 * 30 + ((c >> 5) & 63) * 255 / 63 * 59
                              + (c & 31) * 255 / 31 * 11) / 100;
        const unsigned level = 90 + lum * 165 / 255;
        const unsigned r = tints[colours][0] * level / 255, g = tints[colours][1] * level / 255,
                       b = tints[colours][2] * level / 255;
        text_palette[i] = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
    }
}

static inline uint32_t dimmed(uint32_t two_pixels) {  // five eighths of the brightness
    return ((two_pixels >> 1) & 0x7BEF7BEFu) + ((two_pixels >> 3) & 0x18E318E3u);
}

void text_style_step(int entries) {
    if (!quads) return;
    for (; entries > 0 && rebuild_at < 256; entries--, rebuild_at++) {
        const uint32_t fg = text_palette[rebuild_at & 15], bg = text_palette[rebuild_at >> 4];
        for (int bits = 0; bits < 16; bits++) {
            quad_t q = {(bits & 8 ? fg : bg) | (bits & 4 ? fg : bg) << 16,
                        (bits & 2 ? fg : bg) | (bits & 1 ? fg : bg) << 16};
            quads[rebuild_at][bits] = q;
            q.left = dimmed(q.left);
            q.right = dimmed(q.right);
            dim_quads[rebuild_at][bits] = q;
        }
    }
}

void text_set_style(int colours, bool scanlines, int font) {
    font_in_use = font == FONT_RETRO ? FONT_RETRO : FONT_MONO;
    scanlines_on = scanlines;
    if (colours >= 0 && colours < COLOURS_COUNT && colours != colours_in_use) {
        colours_in_use = colours;
        set_palette(colours);
        rebuild_at = 0;
    }
}

void text_init(void *table) {
    quads = table;
    dim_quads = table ? quads + 256 : 0;
    set_palette(colours_in_use);
    rebuild_at = 0;
    text_style_step(256);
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
    // chosen once per line, so the work per cell does not depend on the style
    const quad_t (*table)[16] = (const quad_t (*)[16])((scanlines_on && (y & 1)) ? dim_quads : quads);
    const uint8_t (*font)[16] = font8x16[font_in_use];

    for (int col = 0; col < TEXT_COLS; col++, cell += 2, p += 2) {
        const unsigned glyph = (unsigned)cell[0] - FONT_FIRST;
        draw_cell(p, table[cell[1]], glyph <= FONT_LAST - FONT_FIRST ? font[glyph][gy] : 0);
    }
    if (row == cursor_row && gy >= 14 && cursor_col >= 0 && cursor_col < TEXT_COLS) {
        draw_cell((quad_t *)out + cursor_col * 2,
                  table[cells[(row * TEXT_COLS + cursor_col) * 2 + 1]], 0xFF);
    }
}
