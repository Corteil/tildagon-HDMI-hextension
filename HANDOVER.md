# Handover: HDMI-hextension (28 December 2026)

What a new session needs to pick this up. The [README](README.md) has the detail.

## State

| Part | State |
|---|---|
| Screen mirror (`firmware/pio-testcard`) | Works on hardware (Metro RP2350, Pico 2 + DVI Sock). Latest release: `pico2-v9` |
| 10 s wait before the disconnected screen | Works on the Pico 2 (23 December 2026: 9.8 to 10.8 s, timed from an HDMI capture). Released in `pico2-v4` |
| Reattaching without a Pico reset | Fixed in `pico2-v5`. Pico 2, 23 December 2026: 16 of 16 reattaches worked; `pico2-v4` managed 2 of 16 (every 8th). Frame loss unchanged (14%, v4 17%) |
| Round mask switch | Works on the Pico 2 (24 December 2026): byte `0x21` of the emulated EEPROM, set from tildagon-hdmi-manager and applied by the relay app after a restart. Released in `pico2-v6` |
| Black picture after a reset | Fixed in `pico2-v6`. The video core's idle loop ran from flash and could be held up on the first frame. Quick restarts with attaches: `pico2-v5` lost the picture in 15 of 50, the fix in 0 of 63 |
| Release workflow (`.github/workflows/release.yml`) | Works: `pico2-v4` was its first publish, checksum checked |
| 80×30 text mode, `textmode.py` | In the mirror firmware from `pico2-v7`: apps switch to text and back over I2C ([results](combined-firmware-plan.md)). `firmware/text-test` is now only for tests |
| Monitor mode, `monitor.py` | Apps draw on the whole 640 x 480 monitor over the mirror's SPI wires. Works on the Pico 2 (25 December 2026: 1,000 pictures at 40 a second, none refused; 30 restarts, all with a picture). Released in `pico2-v8` |
| Picture mode, `showpic.py` | Full-colour photos on the whole 640 x 480 monitor, compressed on a computer first. Works on the Pico 2 (28 December 2026: 40 of 40 restarts with the mirror right, 0.27 s a photo, no rows sent again). Released in `pico2-v9` |
| PCB | Layout is a work in progress; see `hardware/TODO.md` (HDMI tracks to reroute) and `hardware/DESIGN_REVIEW.md` |

## Next, in order

1. Later: use text mode in TildaText, 40-column text, PCB.
2. `firmware/mirror_debug` (a debugging tool, Metro only) has the reattach and black picture fixes since
   24 December 2026, but they have only been built there, not run: try them when a Metro is connected.

## Take care

- Video timing is delicate. Don't change timing, clock or voltage to make a test pass.
- Never connect USB to the Pico while the badge's 3V3 is on VSYS.
- Ask Brian before flashing or running anything on the badge.
- Wiring on every port: HS_F MOSI, HS_G SCK, HS_H CS, HS_I MISO.
- The bench 5 V boost enable is GPIO6; the planned PCB uses GPIO29, and the EEPROM
  emulation and LED pins move too (README, "Next step").
- Flashing: Debug Probe over SWD, or the badge app
  [SWD-Probe](https://github.com/Corteil/tildagon-SWD-Probe) with Brian's proto hexpansion.
