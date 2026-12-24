# Testing text mode on real hardware (from a Raspberry Pi)

For Brian, or a Claude Code session on the Pi. First run on 23 December 2026: see
[Results](#results).

## Rules

- **Ask Brian before flashing, or running anything on the badge**, and say what will happen.
- **Never connect USB to the Pico while the badge's 3V3 is on its VSYS pin.** Flash over SWD.
- The video timing is copied from the working mirror firmware. Don't change it, the clock
  or the voltage to make a test pass; report what was measured instead.
- Check for `TXT1` before writing over I2C (the badge scripts already do).

## Setup

- Branch `feature/text-mode-test`.
- Packages: `gcc-arm-none-eabi libnewlib-arm-none-eabi cmake openocd ffmpeg python3-numpy
  v4l-utils`, and `mpremote` (pip).
- Pico SDK 2.x with `PICO_SDK_PATH` set. If openocd has no `target/rp2350.cfg`, use
  Raspberry Pi's build of openocd.
- Wiring: the Pico 2 to badge port 4 as in the main [README](../../README.md); the Debug
  Probe's three-pin lead to the Pico's `SWCLK`, `GND`, `SWDIO`; the badge on USB to the Pi; the Pico's
  HDMI into a splitter, feeding the
  monitor and the video grabber on the Pi.

## Build and flash

```
cmake -S . -B build -DHEXI_BOARD=pico2 && make -C build -j4
openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c "adapter speed 5000" \
        -c "program build/text_test.elf verify reset exit"
```

The badge app [SWD-Probe](https://github.com/Corteil/tildagon-SWD-Probe) can flash the
`.uf2` instead. Don't have it and the Debug Probe wired to the Pico at once. If the screen stays
black afterwards, reset the Pico through its `RUN` pin (the button, or `LS_A` from the badge):
its second core can be left locked up by flashing over a running program.

## The video grabber

`v4l2-ctl --list-devices` shows its `/dev/video` number. Then:

```
tools/grab.py /tmp/step1 --device /dev/video0 --seconds 10
```

Look at the saved frames. With a still screen, `blank` and `changed` should both be 0.
While a test script is sending, `changed` is expected, so go by `blank` and the saved
frames. Start the recording first, in the background, then the script.

A grabber usually compresses the picture and may not take all 60 frames a second, so it can
miss a very short glitch and colours are only approximate. `late_lines` still counts lines
drawn too late.

With the splitter:

- A blank picture through it, but not when connected directly, may be the missing 5 V: some
  HDMI devices want it from the source. See the 5 V boost in the main README, or
  `../../docs/index.md`.
- A splitter may rebuild the signal and hide a marginal one. Once everything passes, try
  one run with the monitor connected directly.

## Tests, in order

1. **On its own.** The grabbed picture shows the test screen. `tools/read_stats.py build/text_test.elf`:
   `late_lines` 0, `worst_cycles` under 4000, `frames` rising by about 60 a second.
2. `mpremote run badge/i2c_test.py`: all 116 commands carried out, none dropped.
3. `mpremote run badge/spi_test.py`: 50 of 50 screens. If SPI will not open, try `SPI_ID = 2`.
   Run it twice, then `mpremote run badge/spi_reopen_test.py`: 20 of 20.
4. `mpremote run badge/style_test.py`: each style looks right.
5. Record `mpremote run badge/tear_test.py`: no frame with two colours, or with a row missing
   while it scrolls.
6. `mpremote cp badge/textmode.py :textmode.py`, then `mpremote run badge/textmode_demo.py`:
   the same screen over I2C and then SPI, with the time each took.

Read the counters again after each step. `worst_cycles` is the highest since reset.

## Report

For each step: what each script printed (including the times), the counters, and what the
grabber showed (dropouts, tearing, wrong characters), with the odd frames. Ask Brian what
he saw on the monitor. The times decide between I2C and SPI.

## Results

23 December 2026: Pico 2 + DVI Sock on badge port 2 (`PORT` changed in the scripts), flashed
from a proto hexpansion in port 1, USB video grabber connected directly.

| Test | Result |
|---|---|
| On its own | Screen correct |
| I2C | 116 of 116 commands, none dropped |
| SPI | 50 of 50 screens, twice |
| SPI opened and closed 20 times | 20 of 20 |
| Styles | All 16 right |
| `textmode.py` demo | Right over both buses |
| Counters at the end | worst 2844 of 4000 cycles, late 0 |

| Time | I2C | SPI |
|---|---:|---:|
| One character | 0.7 ms | whole screen |
| One line of 80 | 6.1 ms | whole screen |
| Whole screen in colour | 358 ms (29 lines) | 4.1 ms |
| Demo, 40 scrolling lines | 334 ms | 468 ms |

- **Found and fixed:** on the first run SPI worked once, then nothing was recognised. The badge
  makes a stray clock pulse each time it closes or opens its SPI, and the receiver counted it as
  a bit. It now starts afresh when chip select goes high (`cs_high_isr` in `src/text_link.c`).
- **Grabber recordings:** still screen, 15 s (644 frames): `blank` 0, `changed` 0. During the I2C,
  SPI and demo tests, 42 s (2425 frames): no dropouts. The 83 counted as `blank` all had text on a
  nearly empty screen. The grabber missed some frames, so a one-frame glitch could be missed.
- **Tearing, found and fixed:** the screen was drawn while the text was being changed. It is now
  copied in the vertical blank and drawn from the copy, and the text for a new line travels with
  the scroll command. `badge/tear_test.py`, recorded before and after (the "before" run sends the
  scroll and the new line as two commands, as `print()` did):

  | Recorded frames | Before | After |
  |---|---:|---:|
  | Torn, while the whole screen flips colour | 222 of 624 | 0 of 678 |
  | Row missing, while scrolling | 190 of 224 | 0 of 223 |

- **Keep the video core out of flash.** The first version of that copy was compiled into a call
  to `memcpy`, which is in flash. About a second after most resets the picture lost its place and
  went black (160 "frames" a second). With the copy in RAM: 16 of 16 resets good.
- After the change: I2C 116 of 116, SPI 50 of 50 twice, reopen 20 of 20, demo right over both
  buses (I2C 251 ms, SPI 474 ms), worst 2702 of 4000 cycles, late 0.
- **Decision:** I2C is the default for `textmode.py`; SPI stays as an option.
- **Not done:** `tools/read_stats.py` (no Debug Probe; the counters are from the bottom row).

## Back to mirroring

Flash `../pio-testcard` built with `-DHEXI_BOARD=pico2` (target `pio_testcard`).
