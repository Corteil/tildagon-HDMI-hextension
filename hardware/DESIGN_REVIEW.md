# RP2350 HDMI Hexpansion: Design Review

10 November 2026

## Summary

The board is not ready to order: four issues should be fixed first, and the most serious is the HDMI drive.

The rest of the design is sound. The netlist matches the intended circuit, the RP2354A support circuitry follows Raspberry Pi's reference, and the outline is closed and clears neighbouring hexpansions.

| # | Fix before ordering | Why it matters |
| --- | --- | --- |
| 1 | Add series resistors to the eight TMDS lines | GPIO12–19 connect straight to the HDMI socket. Both bench setups that worked had about 220 Ω in series. |
| 2 | Rework the 5 V boost layout around U4 | The output capacitor C26 is 6.8 mm from U4 on a 0.15 mm track. The switching loop is long and thin. |
| 3 | Bring the schematic, PCB and BOM back in step | C16 is on the schematic but not the board. The BOM lists 32 parts that are not on the board and omits SW3. |
| 4 | Order the 0.1 mm prepreg stackup with impedance control | The TMDS widths assume 0.1 mm prepreg. A thicker default prepreg would push the pairs far above 100 Ω. |

Nine lower-priority findings are in the sections below.

## Scope and method

The review covers the KiCad files on `main` at commit 7de05be (22 October 2026): the schematic, the PCB and `bom.csv`.

I read the files with scripts, not in KiCad. The netlist, track lengths, via positions, copper pours and part positions come from the PCB file. Impedance and current figures are hand estimates.

Not checked:

- DRC and ERC were not re-run. The last DRC report, on 22 October, had no errors.
- Mounting-hole positions and the edge-connector footprint were not compared with the official hexpansion template.
- Component datasheets were not re-read, apart from the TPD4E05U06 earlier. Ratings such as inductor saturation current are unverified.
- Firmware was only searched for pin usage.

## Schematic findings

The circuit is correct apart from the HDMI drive, which has no series resistors.

### 1. TMDS lines have no series resistors (fix before ordering)

GPIO12–19 run straight to the ESD arrays and the HDMI socket. A monitor terminates each line with 50 Ω to its own 3.3 V.

- With no series resistance, a low output sinks about 40 mA, by my estimate of 3.3 V across 50 Ω plus roughly 30 Ω of driver. Four lines are low at any time.
- The swing at the monitor is then about 2 V. TMDS expects about 0.5 V.
- `HISTORY.md` says the footprints were dropped because "the bench has always driven TMDS directly". The README says otherwise: the Pico DVI Sock has 220 Ω series resistors, and the Metro route went through Adafruit's adapter.

Recommendation: add eight 0402 resistors of 220–270 Ω, one per line, between U1 and U6/U7. With 270 Ω the swing is about 0.5 V and the current about 10 mA per line.

### Lower-priority findings

| # | Finding | Detail | Suggested action |
| --- | --- | --- | --- |
| 5 | Hot-plug detect and badge-rail sense are not connected | J5 pin 19 is open, and GPIO2 and GPIO28 go nowhere. The dividers R12–R17 are off the board. | Decide whether firmware needs either. If not, delete the nets. |
| 6 | Schematic notes are out of date | They still describe `3V3_BADGE`, U11, the PSRAM and "HPD is read on GPIO2". | Rewrite the notes block. |
| 7 | SWD is the only way to load firmware | USB D+/D− and QSPI_SS have no pads. There is no BOOTSEL button. | Add three test pads if you want a USB fallback. |
| 8 | SK6805 runs from 3.3 V | Its datasheet minimum is usually 3.7 V. It often works at 3.3 V, with dimmer blue. | Accept, or test one on the bench first. |

### Checked and correct

- **HDMI pinout:** all 19 pins of J5 match the Type A assignment. The shields and pin 17 are grounded.
- **ESD arrays:** U6 and U7 pin assignments match the TPD4E05U06 datasheet. They have no supply pin, so they cannot back-feed the 3.3 V rail.
- **5 V boost:** R19 and R20 (200 k / 27 k) set 5.0 V, assuming the TPS61023's 0.595 V reference from memory. R18 holds the enable low at reset.
- **Core regulator:** L1, C13, C14, the 33 Ω / 4.7 µF filter on VREG_AVDD and VREG_FB all follow the Raspberry Pi reference.
- **Crystal:** ABM8-272-T3 with 15 pF load capacitors and a 1 k series resistor, as the hardware design guide specifies.
- **Badge interface:** HEXP_DET is grounded. I2C is on GPIO24/25 with no pull-ups. SPI has 33 Ω series resistors and a 10 k pull-up on chip select.
- **Reset:** R3 pulls RUN up, SW3 pulls it down, and R53 lets the badge reset the chip through LS_A.
- **Connectors:** SWD matches the Raspberry Pi debug connector order. Qwiic matches the standard pinout, on I2C1.

## PCB layout findings

The layout is electrically complete, and the main weakness is the 5 V boost converter.

### 2. Boost converter layout (fix before ordering)

U4 switches at about 1 MHz, so its output capacitor and switch node need short, wide copper. They have neither.

- **Output capacitor:** C26 is 6.8 mm from U4's VOUT pin, joined by about 7.6 mm of 0.15 mm track. Its ground returns through a via 1.5 mm away.
- **Switch node:** L3 to U4 is 3.1 mm of 0.15 mm track.
- **Input:** U4's VIN pin reaches C25 through 2.9 mm of 0.15 mm track.

Recommendation: move C26 beside U4 pins 6 and 4, and use 0.4–0.5 mm tracks or small pours for SW, VIN, VOUT and ground. Expect ringing and noise on the 5 V rail otherwise.

### 4. Stackup must be specified at order (fix before ordering)

The board file assumes 0.1 mm prepreg, a 0.64 mm core and 35 µm inner copper.

- With 0.1 mm prepreg, the 0.10 mm / 0.20 mm pairs come out near 100 Ω by my estimate.
- I believe JLCPCB's default 1.0 mm four-layer build uses about 0.2 mm prepreg. That would put the pairs near 160 Ω.
- JLCPCB's inner copper is 0.5 oz (about 17.5 µm) by default, not 35 µm.

Recommendation: choose impedance control with the thin-prepreg stackup in the order form, and confirm the widths in JLCPCB's impedance calculator.

### TMDS routing as built

All four pairs are 0.10 mm wide, on F.Cu then In2, with two vias per line. Length matching is good enough for 252 Mbit/s.

| Pair | P length (mm) | N length (mm) | Mismatch (mm) |
| --- | --- | --- | --- |
| Clock | 20.3 | 21.4 | 1.1 |
| D0 | 23.4 | 24.7 | 1.4 |
| D1 | 21.5 | 22.9 | 1.3 |
| D2 | 15.4 | 16.9 | 1.5 |

A 1.5 mm mismatch is about 10 ps, against a bit time of about 4 ns.

### Lower-priority findings

| # | Finding | Detail | Suggested action |
| --- | --- | --- | --- |
| 9 | Few ground vias beside the TMDS vias | Only 2 of the 16 TMDS vias have a ground via within 1 mm. The rest are 1.3–3.0 mm away. | Add a ground via within 1 mm of each pair's layer change. |
| 10 | DVDD track cuts the plane under two pairs | A 0.5 mm DVDD track on B.Cu crosses under D0 and D1 where they run on In2. | Move the DVDD link, or accept it at this data rate. |
| 11 | Two decoupling capacitors are far from their pins | IOVDD pin 20 is 4.2 mm from its nearest capacitor. DVDD pin 23 is 4.0 mm from C11. The others are 1.5–3.0 mm. | Move C5 and C11 closer if space allows. |
| 12 | Crystal is 10 mm from the chip | The XIN track is 12.6 mm long. Nothing noisy runs within 0.6 mm of it. | Accept, or move Y1 closer on the next revision. |
| 13 | The 3.3 V feed is thin at the edge connector | All board current enters through two 0.25 mm tracks about 6 mm long. C14 hangs off pin 49 on a 0.15 mm track. | Widen both to the pad width. The voltage drop is only millivolts. |

### Checked and correct

- **Outline:** closed, 49.1 × 54.3 mm including the tab. Neighbouring hexpansions of the same shape clear it by more than 10 mm.
- **Planes:** In1 is unbroken ground. In2 carries only the TMDS pairs. B.Cu is ground with a few signal tracks.
- **U1 thermal pad:** nine ground vias.
- **Crystal:** its own ground island with four vias, and no tracks underneath.
- **ESD arrays:** 3.4 mm from the HDMI socket, with the pairs routed through the pads.
- **Regulator:** L1, C13 and C14 sit in a row below pins 47–50, with a pour on VREG_LX.

## BOM and assembly findings

### 3. Schematic, PCB and BOM disagree (fix before ordering)

The board has 57 footprints, 50 of them with LCSC part numbers. `bom.csv` lists 88 designators.

| Mismatch | Detail |
| --- | --- |
| C16 missing from the board | The 10 µF bulk capacitor on 3.3 V is on the schematic and marked for the board. The next Update PCB from Schematic will add it back. |
| 32 BOM parts are not on the board | The USB-C, buck, power-mux, PSRAM and EEPROM parts, plus R34, R35, R40 and SW2, which are not in the schematic either. |
| SW3 missing from the BOM | The reset button is on the board. The BOM lists SW1 and SW2 instead. |
| 25 removed symbols still count for the BOM | They are set off-board but still "in BOM", so a KiCad-generated BOM includes them. |
| Totals are out of date | The totals row still says 80 parts and $5.11. The C13/C14 row has no price or JLC type. |
| Spreadsheet is older still | `hexpansion_bom.xlsx` dates from September and matches neither file. |

Recommendation: decide on C16, set the 25 removed symbols to "exclude from BOM", then regenerate `bom.csv` from the schematic. Every LCSC number that appears in both the board and the BOM matches.

## Recommended actions

The first four are needed before ordering, and the rest can wait for a later revision if space is tight.

- [ ] Add eight 220–270 Ω series resistors on the TMDS lines, between U1 and U6/U7 (finding 1).
- [ ] Move C26 next to U4 and widen the SW, VIN, VOUT and ground copper (finding 2).
- [ ] Restore or remove C16, exclude the 25 removed symbols from the BOM, and regenerate `bom.csv` (finding 3).
- [ ] Select the thin-prepreg, impedance-controlled stackup when ordering, and check the pair widths in JLCPCB's calculator (finding 4).
- [ ] Add a ground via beside each TMDS layer change, and reroute DVDD away from D0 and D1 (findings 9 and 10).
- [ ] Move C5 and C11 closer to pins 20 and 23 (finding 11).
- [ ] Widen the 3.3 V tracks from the edge connector and to C14 (finding 13).
- [ ] Decide on hot-plug detect, badge-rail sense and USB test pads, then update the schematic notes (findings 5–7).
- [ ] Re-run ERC and DRC with warnings on after the changes.
- [ ] Compare the mounting holes and edge connector with the official hexpansion template.
