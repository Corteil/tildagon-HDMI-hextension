// 80x30 text, drawn one scanline at a time. See hdmi-text-mode-plan.md.
// No Pico dependencies, so it also builds on a computer for the tests.
#pragma once
#include <stdint.h>

#define TEXT_COLS 80
#define TEXT_ROWS 30
#define TEXT_CELL_BYTES (TEXT_COLS * TEXT_ROWS * 2)  // per cell: character, colour
#define TEXT_LINE_WORDS 320                          // 640 RGB565 pixels

extern uint16_t text_palette[16];

// Build the colour table. Call once before drawing, and again if the palette changes.
void text_init(void);

// Draw scanline y (0-479). Colour: high nibble background, low nibble foreground.
// The cursor underlines its cell; pass cursor_col = -1 to hide it.
void text_render_line(uint32_t out[TEXT_LINE_WORDS], const uint8_t *cells, int y,
                      int cursor_col, int cursor_row);
