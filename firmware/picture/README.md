# Picture mode

A photo on the whole monitor, 640 x 480 in up to 65,536 colours, sent once and shown until the next.
The mirror, text and monitor modes work as before.

- `make_picture.py PHOTO` (on a computer; numpy and Pillow) writes `PHOTO.tdp`, 153,844 bytes. It takes
  about 5 seconds a photo on a Pi 5, mixing neighbouring shades so that skies show no bands.
- `showpic.py` (on the badge) sends one: `with Picture() as screen: screen.show("/sdcard/photo.tdp")`.

How it works: the photo is 160 x 120 blocks of 4 x 4 pixels, 8 bytes each (`../common/picture.h`). The
badge writes 3 to control byte 0x22 and sends the 120 rows of blocks over the mirror's SPI wires, each
with its own check (`../common/picture_link.h`). It then reads at I2C register 0x8040 which rows
arrived whole, and sends the others again. The Pico works the blends out as a row arrives and
keeps the picture in the mirror's back buffer; the front buffer keeps the last mirror picture. The
picture is replaced from the top down: there is no memory for a second one.

`../picture-test` is the speed test that this is built on.

    tests/test_showpic.py PHOTO     # the badge's code against the firmware's receiver, on a computer

## Results (2026-12-28, Pico 2 on a Tildagon badge, photos on an SD card)

- Two photos shown twice each: 0.27 s a photo, no rows sent again, none late, slowest four lines 10,411
  of 16,000 cycles. 480 blocks of each read back over SWD, all right.
- The mirror came up at all 40 of 40 restarts, and carried on after the photos.
