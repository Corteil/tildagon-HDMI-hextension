# text-test: text mode test screen

Step 1 of [hdmi-text-mode-plan.md](../../hdmi-text-mode-plan.md): a fixed 80×30 screen on
the whole 640×480 output, to check that the RP2350 can draw text in time. It receives
nothing over SPI and needs no badge. **Not yet run on hardware.**

The video timing and HSTX setup are copied unchanged from `../pio-testcard`. The HDMI +5 V
boost enable (GPIO6) is left undriven.

## Build and flash

```
cmake -S . -B build -DHEXI_BOARD=metro     # or feather, pico2; needs PICO_SDK_PATH
make -C build
```

Hold BOOTSEL while plugging in, then copy `build/text_test.uf2` to the drive.

## What to look for

- A steady picture with both column rulers complete and a blinking underline cursor.
- `worst line NNNN of 4000 cycles`: the longest time taken to draw one line. It should
  be well under 4000.
- `late lines`: should stay at 0.
- The block of colour-changing characters at the bottom is the worst case for drawing.

## Computer test

```
cc -Wall -Isrc tests/test_render.c src/text_render.c -o /tmp/test_render && /tmp/test_render screen.ppm
```

## Font

Spleen 8x16 by Frederic Cambus, BSD 2-clause ([LICENSE-Spleen](LICENSE-Spleen)).
`tools/make_font.py` rebuilds `src/font8x16.h` from `spleen-8x16.bdf`.
