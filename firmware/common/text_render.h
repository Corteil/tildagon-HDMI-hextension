// 80x30 text, drawn one scanline at a time. See hdmi-text-mode-plan.md.
// No Pico dependencies, so it also builds on a computer for the tests.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define TEXT_COLS 80
#define TEXT_ROWS 30
#define TEXT_CELL_BYTES (TEXT_COLS * TEXT_ROWS * 2)  // per cell: character, colour
#define TEXT_LINE_WORDS 320                          // 640 RGB565 pixels

extern uint16_t text_palette[16];

enum { COLOURS_FULL, COLOURS_GREEN, COLOURS_AMBER, COLOURS_WHITE, COLOURS_COUNT };
enum { FONT_MONO, FONT_RETRO };

// The look of the screen. Font and scanlines apply from the next line drawn; new colours
// need the table rebuilt, which text_style_step() does a little at a time.
void text_set_style(int colours, bool scanlines, int font);
void text_style_step(int entries);  // rebuild up to this many of the 256 colour entries

// The colour table is large, so the caller lends the memory for it (4-byte aligned).
#define TEXT_TABLE_BYTES 65536
// Build the colour table there. Call before drawing. NULL gives the memory back: nothing may
// be drawn until the next text_init() with memory, but text_set_style() still works.
void text_init(void *table);

// Draw scanline y (0-479). Colour: high nibble background, low nibble foreground.
// The cursor underlines its cell; pass cursor_col = -1 to hide it.
void text_render_line(uint32_t out[TEXT_LINE_WORDS], const uint8_t *cells, int y,
                      int cursor_col, int cursor_row);
