# Plan: mirror and text in one firmware

Status: **agreed, steps 1 to 4 done, step 5 under way** on branch `feature/combined-firmware` (24 December 2026).

One Pico firmware that starts as the screen mirror, as now, and switches to 80×30 text when a
badge app asks. No flashing to change mode. It would be released as `pico2-v7`.

Today these are two firmwares: `firmware/pio-testcard` (mirror, `pico2-v6`) and
`firmware/text-test` (text). Both work on the Pico 2, so this is mostly joining tested parts.

## How it would look to an app

```python
from textmode import TextMode

with TextMode(port) as screen:      # the monitor changes to text
    screen.print("Hello")
                                    # back to the mirror here, also after an error
```

- The mirror stays the default, after power-on and after every reset.
- The mirror can stay attached while text is shown, so its picture comes straight back.
- Existing apps, the relay app and HDMI Manager need no changes.

## The three things to solve

### 1. Memory: only one large part has to be shared

| In the Pico's 512 KB main memory | Bytes |
|---|---:|
| Mirror firmware now | 474,220 |
| of which the two picture buffers (230,400 each) | 460,800 |
| Free | 50,068 |
| Text: screen, its copy, line buffers, command queue, font | about 21,400 |
| Text: the colour table | 65,536 |

Everything for text fits in the free space except the colour table. In text mode the table can
borrow the mirror's **back** buffer. The front buffer is left alone, so the last mirror picture is
still there to show on the way back.

While text is on, nothing else may write to the back buffer. In the mirror code that means the
incoming frames, the "disconnected" noise and the blinking test card.

### 2. I2C: one address, two jobs

Both firmwares answer at `0x50`. They use different register addresses, so one interrupt handler
can serve both:

| Register | Use |
|---|---|
| `0x0000`-`0x1FFF` | The emulated EEPROM: ID, relay app, boost (`0x20`), round mask (`0x21`) |
| `0x0022` (new) | Mode: 0 mirror (default), 1 text |
| `0x8000` | Text status (`TXT1`, counters), readable in either mode |
| `0x8010` | Text commands |

- `pico2-v6` and older wrap a text command round to address 0 and **overwrite the ID data** until
  the next reset. So `textmode.py` must keep checking for `TXT1` before it writes anything.
- The badge reads the relay app through this handler each time the board is plugged in, so a
  mistake here could stop the board being recognised. It gets its own step and tests.

### 3. Video: change over between frames

Both modes use the same 640×480 timing, clock and HSTX settings, and none of that changes. They
differ in who prepares the lines: the mirror sends its buffer directly, and text draws each line
on the second core just before it is needed.

To text:

1. Stop taking mirror frames, and wait for any finished frame to be shown.
2. Build the colour table in the back buffer.
3. At the next frame start, the video interrupt changes mode and the second core draws line 0.
   The vertical blank gives it about 1.4 ms; the copy and one line need under 0.1 ms.

To mirror: change mode at a frame start and show the front buffer, then allow new frames again.

Rule from `pico2-v6`: **nothing the second core runs may be in flash**, including `memcpy` calls the
compiler adds by itself. Check the built file each time.

## Left out of the first version

- **Text over SPI.** I2C is the default and needs no change of pins. Leaving SPI out keeps the
  mirror attached and its receiver as it is. The SPI option stays in `text-test`.
- **40 columns**, and more than one text screen.
- **Going back to the mirror by itself** when an app stops sending. A still page of text is a normal
  use, so silence does not mean the app has crashed. `with` covers errors; otherwise a reset or
  reattaching from the relay app brings the mirror back.

## Steps

Each ends with something that works, and is not started until the one before passes.

1. **Share the code.** Move `text_render`, `text_proto` and the font to `firmware/common`, used by
   both firmwares, and add that folder to the release workflow's triggers. One copy means a fix
   cannot miss one of them, as happened with the SPI receiver.
   *Pass:* both build, the text tests on the computer pass, no change in behaviour.
   **Done:** tests pass; both built files are the same as before, apart from the build date.
2. **One I2C handler** in the mirror firmware, serving the EEPROM and the text registers. Text is
   stored but not shown yet.
   *Pass:* the EEPROM reads back byte for byte the same as `pico2-v6`; the relay app starts after 10
   of 10 badge restarts; boost and round mask work; 116 of 116 text commands, none dropped.
   **Done** (Pico 2, 24 December 2026): all of that, and 300 text commands mixed with EEPROM reads and
   writes with none wrong; 0 lost pictures in 42 quick restarts and 252 attaches.
3. **Switch the video** on register `0x22`.
   *Pass:* see the tests below.
   **Done** (Pico 2, 24 December 2026): 100 of 100 switches each way at random moments, then 200
   rapid ones, with the right video rate after each. With mirror frames arriving: 0 late lines, worst
   2568 of 4000 cycles. 0 torn in 238 colour flips and 246 scrolling frames, sampled from the
   viewer's window. 116 of 116 commands; EEPROM the same as `pico2-v6` apart from `0x22`; 0 lost
   pictures in 42 quick restarts; 16 of 16 reattaches.
   Recorded with the grabber: 357 changes at 30 frames a second, no frame part one and part the other.
   At 60 the grabber (not the firmware) splits detailed pictures: 44 with a full text screen, but 0 in
   286 changes with a plain one, and 10 with detailed mirror pictures and no switching at all. **Record
   at 30.** Mirror frames lost: 10 to 13%, the same before and after text.
4. **`textmode.py`:** switch on opening, switch back on `close()`, support `with`, and use all 30
   rows (the test firmware keeps the last for its counters).
   *Pass:* the demo runs from the badge menu with the mirror attached, and returns to it, also
   after an error in the app.
   **Done** with pretend button presses (24 December 2026): `badge/text_demo` opened, changed style,
   made an error on purpose, opened again and closed, with the mirror attached throughout.
   Brian then ran it from the menu with the real buttons: works.
5. **Docs and release** `pico2-v7`, then flash the published file and test it.

## Tests for the finished firmware

| Test | Pass |
|---|---|
| Switch mirror to text and back, mirror attached | 100 of 100, no black or torn frame in the recording |
| Video rate in both modes, read over SWD | 60 frames a second throughout |
| Late lines in text mode, with mirror frames still arriving | 0; worst line under 4000 cycles (2702 now, without the mirror) |
| Text tearing test | 0 torn frames |
| Quick restarts, then attach | 0 lost pictures in 60 |
| Mirror reattach without a reset | 16 of 16 |
| Mirror frames lost | no worse than now (14%) |
| Round mask, before and after a spell of text | unchanged |

## Main risks

- **Text drawing while mirror frames arrive** has not been tried. The frames are thrown away, but
  they still use the memory bus. If lines come late, `textmode.py` can detach the mirror and
  reattach it afterwards.
- **The ID data**, as above. If it goes wrong, reflashing over SWD still works.
- **Metro and Feather** builds share this code but can't be tested on the current setup.

## Decided (24 December 2026)

1. Text over SPI is left out of the first version.
2. Text stays on until told otherwise, with no time limit.
3. It is released as `pico2-v7` once it passes. The separate text firmware is kept only for tests.
