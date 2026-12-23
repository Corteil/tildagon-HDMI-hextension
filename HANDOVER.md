# Handover: HDMI-hextension (23 December 2026)

What a new session needs to pick this up. The [README](README.md) has the detail.

## State

| Part | State |
|---|---|
| Screen mirror (`firmware/pio-testcard`) | Works on hardware (Metro RP2350, Pico 2 + DVI Sock). Latest release: `pico2-v5` |
| 10 s wait before the disconnected screen | Works on the Pico 2 (23 December 2026: 9.8 to 10.8 s, timed from an HDMI capture). Released in `pico2-v4` |
| Reattaching without a Pico reset | Fixed in `pico2-v5`. Pico 2, 23 December 2026: 16 of 16 reattaches worked; `pico2-v4` managed 2 of 16 (every 8th). Frame loss unchanged (14%, v4 17%) |
| Release workflow (`.github/workflows/release.yml`) | Works: `pico2-v4` was its first publish, checksum checked |
| 80×30 text mode, `textmode.py` | On branch `feature/text-mode-test` only. Works on a Pico 2 over I2C and SPI ([results](firmware/text-test/TESTING.md#results)) |
| PCB | Layout is a work in progress; see `hardware/TODO.md` (HDMI tracks to reroute) and `hardware/DESIGN_REVIEW.md` |

## Next, in order

1. Text mode: change the text only between frames, to stop tearing while it scrolls.
2. Choose I2C or SPI from the measured times. Merge the branch only after that.
3. Mirror firmware: `pio-testcard` has the same SPI receiver, without the fix made in
   `text-test/src/text_link.c` (`cs_high_isr`). Try it there: it may be why the mirror needs a
   Pico reset between detaching and attaching (not proven).
4. Later: 40-column mode, PCB.

## Take care

- Video timing is delicate. Don't change timing, clock or voltage to make a test pass.
- Never connect USB to the Pico while the badge's 3V3 is on VSYS.
- Ask Brian before flashing or running anything on the badge.
- Wiring on every port: HS_F MOSI, HS_G SCK, HS_H CS, HS_I MISO.
- The bench 5 V boost enable is GPIO6; the planned PCB uses GPIO29, and the EEPROM
  emulation and LED pins move too (README, "Next step").
- Flashing: Debug Probe over SWD, or the badge app
  [SWD-Probe](https://github.com/Corteil/tildagon-SWD-Probe) with Brian's proto hexpansion.
