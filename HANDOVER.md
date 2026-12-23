# Handover: HDMI-hextension (23 December 2026)

What a new session needs to pick this up. The [README](README.md) has the detail.

## State

| Part | State |
|---|---|
| Screen mirror (`firmware/pio-testcard`) | Works on hardware (Metro RP2350, Pico 2 + DVI Sock). Latest release: `pico2-v3` |
| 10 s wait before the disconnected screen | On `main`, built, **not tried on hardware, not released** |
| Release workflow (`.github/workflows/release.yml`) | Build runs pass; the publish step has **never run** |
| 80×30 text mode, `textmode.py` | On branch `feature/text-mode-test` only. Computer tests pass; **never run on hardware** |
| PCB | Layout is a work in progress; see `hardware/TODO.md` (HDMI tracks to reroute) and `hardware/DESIGN_REVIEW.md` |

The README on `main` still says the layout has not started; that is out of date.

## Next, in order

1. Flash `main`'s Pico 2 build and check the 10 s wait. If good:
   `git checkout main && git pull && git tag pico2-v4 && git push origin pico2-v4`,
   then check the release, and update the link and checksum in `docs/index.md`.
2. Run the text mode tests: `firmware/text-test/TESTING.md` on `feature/text-mode-test`.
3. Choose I2C or SPI from the measured times. Merge the branch only after that.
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
