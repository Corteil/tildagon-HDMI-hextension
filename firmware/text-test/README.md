# text-test: text mode test

Steps 1 and 2 of [hdmi-text-mode-plan.md](../../hdmi-text-mode-plan.md): an 80×30 screen on
the whole 640×480 output. It starts with a fixed test screen, then shows what the badge
sends, over **I2C** (commands) or **SPI** (whole screens). It works on a Pico 2: see the
[results](TESTING.md#results).

The screen is copied between frames and drawn from the copy, so a change never shows half
done.

The video timing and HSTX setup are copied unchanged from `../pio-testcard`, as are the SPI
receiver and pins. Video runs on core1, both receivers on core0. The HDMI +5 V boost enable
(GPIO6) is left undriven. This firmware does not pretend to be a full ID EEPROM, so the
badge will not auto-start any app.

On a Raspberry Pi with a Debug Probe, follow [TESTING.md](TESTING.md).

## Build and flash

```
cmake -S . -B build -DHEXI_BOARD=metro     # or feather, pico2; needs PICO_SDK_PATH
make -C build
```

Hold BOOTSEL while plugging in, then copy `build/text_test.uf2` to the drive.

## What to look for

- A steady picture with the column ruler along the top and a blinking underline cursor.
- `worst NNNN/4000` on the bottom row: the longest time taken to draw one line, in clock
  cycles. It should be well under 4000.
- `late`: should stay at 0.
- The block of colour-changing characters is the worst case for drawing.

## Test from the badge

Wired to the badge as for `pio-testcard` (port 4: `HS_F` data, `HS_G` clock, `HS_H` chip
select, plus the I2C pair). Change `PORT` at the top of the scripts for another port.

```
mpremote run badge/i2c_test.py
mpremote run badge/spi_test.py
mpremote run badge/spi_reopen_test.py  # opens and closes SPI, with stray clock pulses
mpremote run badge/tear_test.py    # fast full-screen changes, to look for tearing
mpremote run badge/style_test.py   # steps through every colour, scanline and font style
```

Each prints the time taken and how much the hexpansion received. Watch the monitor during
both for flicker or dropouts, then check `late` and `worst`. The SPI script reads its
count back over I2C.

## textmode.py

[`badge/textmode.py`](badge/textmode.py) is what a badge app uses. With the combined firmware in
[pio-testcard](../pio-testcard) it changes the monitor from the mirror to text, and back again when
it is closed, also after an error:

```python
with TextMode() as screen:
    screen.print("Hello")
```

`TextMode()` finds the hexpansion's port itself; `TextMode(4)` names it. [`badge/text_demo`](badge/text_demo)
is a small app that shows how to use it from the menu: copy that folder and `textmode.py` to
`/apps/text_demo/` on the badge.

It uses I2C, where a line takes about 6 ms and the SPI pins stay free. With this text-only firmware
there is also `bus="spi"`, which sends whole screens in about 4 ms: call `show()` after your changes.
`badge/textmode_demo.py` tries both.

## I2C protocol

Address 0x50, 16-bit register addresses, one command per write:

| Register | Use |
|---|---|
| `0x8000` | Read: `TXT1`, columns, rows, then commands done, dropped, SPI screens (u16, low byte first) |
| `0x8010` | Write: a command byte and its values |

| Command | Values |
|---|---|
| 1 clear | colour |
| 2 text | column, row, colour, characters |
| 3 cells | column, row, then character and colour pairs |
| 4 cursor | column, row, visible |
| 5 scroll | top row, bottom row, lines (signed, + is up), colour, then optional characters for the new row |
| 6 style | colours (0 full, 1 green, 2 amber, 3 paper white), scanlines (0/1), font (0 mono, 1 retro) |

A command is at most 192 bytes. **Check for `TXT1` before writing:** the mirror firmware
would wrap such a write round onto its ID data.

SPI uses the `TDHT` frame from the plan, with the style in its flags byte.

## Computer tests

```
cc -Wall -Isrc -I../common tests/test_render.c ../common/text_render.c -o /tmp/test_render && /tmp/test_render screen.ppm
python3 tests/test_proto.py   # runs the badge scripts against the protocol code
```

## Styles and fonts

One-colour styles show the sixteen colours as shades. Scanlines dim every other line.
The drawing work per character is the same in every style. 40 columns is not done.

| Font | Source | Licence |
|---|---|---|
| mono | Spleen 8x16, Frederic Cambus | BSD 2-clause ([LICENSE-Spleen](../common/LICENSE-Spleen)) |
| retro | Unscii 8x8 by viznut, rows doubled | Public domain |

`tools/make_font.py` rebuilds `../common/font8x16.h` from `spleen-8x16.bdf` and `unscii-8.hex`.
