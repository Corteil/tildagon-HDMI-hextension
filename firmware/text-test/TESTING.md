# Testing text mode on real hardware (from a Raspberry Pi)

For Brian, or a Claude Code session on the Pi. Nothing here has run on hardware yet.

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
`.uf2` instead. Don't have it and the Debug Probe wired to the Pico at once.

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
4. `mpremote run badge/style_test.py`: each style looks right.
5. `mpremote cp badge/textmode.py :textmode.py`, then `mpremote run badge/textmode_demo.py`:
   the same screen over I2C and then SPI, with the time each took.

Read the counters again after each step. `worst_cycles` is the highest since reset.

## Report

For each step: what each script printed (including the times), the counters, and what the
grabber showed (dropouts, tearing, wrong characters), with the odd frames. Ask Brian what
he saw on the monitor. The times decide between I2C and SPI.

## Back to mirroring

Flash `../pio-testcard` built with `-DHEXI_BOARD=pico2` (target `pio_testcard`).
