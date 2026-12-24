# Plan: text mode

Status: **steps 1 and 2 work on a Pico 2** (23 December 2026,
[results](firmware/text-test/TESTING.md#results)). Both SPI (below) and I2C commands (see
[firmware/text-test](firmware/text-test)) work; I2C is the default.
Next: [mirror and text in one firmware](combined-firmware-plan.md).
The first user would be TildaText, a planned text editor for the badge.

## What it does

The badge sends characters and colours instead of pixels, and the RP2350 draws
them on the full 640×480 output: **80 columns × 30 rows** with an 8×16 font, no
round mask. The badge's own screen is then free for menus and status.

## Why not send pixels

| | Bytes per update | At 10 MHz (wire time) |
|---|---:|---:|
| Mirror, 240×240 RGB565 | 115,200 | ~92 ms |
| Proposed stills, 480×480 RGB565 | 460,800 | ~370 ms |
| Text, 80×30 cells of 2 bytes | 4,800 | ~4 ms |

## Wire format (draft, v1)

Same link as the mirror: SPI mode 0, MSB first, one CS-low burst per update.

| Bytes | Meaning |
|---|---|
| 4 | ASCII `TDHT` |
| 1 | flags: bit 0 = show cursor, bits 1-2 = colours (full, green, amber, paper white), bit 3 = scanlines, bit 4 = retro font |
| 1 | cursor column, 0-79 |
| 1 | cursor row, 0-29 |
| 4,800 | 2,400 cells, row by row: character, then colour (high nibble background, low nibble foreground) |

The whole screen is sent each time, so a lost update is fixed by the next one.
Colours come from a fixed 16-entry palette. The next `TDHD` frame returns to
mirroring.

## RP2350 side

- Scan out 640 pixels per line, built from the cells and the font just ahead of
  the beam. A 640×480 RGB565 buffer (614,400 bytes) does not fit in SRAM, and
  line-by-line drawing needs only the cells and a few line buffers.
- Keep two cell buffers and swap at vertical blank, to avoid tearing.
- The cursor blinks in the hexpansion, so blinking costs no traffic.
- Characters 32-126 first. Pick a font whose licence allows redistribution.

## Badge side

- Detach the mirror, send over the same pins with `machine.SPI`, and reattach the
  mirror on exit, including on errors.
- The link is one-way, so the app cannot ask whether the firmware has text mode.
  Old firmware ignores `TDHT`. Start with a setting in the app.

## To check first

1. A line of text can be built within one scanline (about 32 µs).
2. An app can drive the hexpansion's pins itself after detaching the mirror, and
   which SPI host is free. The mirror and SD cards also compete for SPI.
3. The header scan accepts `TDHT` as well as `TDHD` without false matches.

## Steps

1. RP2350: text scan-out with a fixed test screen.
2. RP2350: receive `TDHT` and switch modes both ways.
3. Badge: a small test app that types onto the monitor.
4. Use it from TildaText.
