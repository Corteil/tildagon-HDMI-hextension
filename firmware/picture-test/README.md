# Picture mode speed test

Can the Pico 2 show a compressed 640 x 480 photo, unpacking each line just before it is sent? This
is a test program, not the hexpansion's firmware: it shows two built-in photos and takes nothing
from the badge. To go back, put the released firmware on again.

A photo is 153,600 bytes in 4 x 4 blocks of 8 bytes (`../common/picture.h`). Two ways of keeping it
are timed: as sent (8 bytes a block), and with the blended colours worked out beforehand (12 bytes a
block, 230,400 bytes: exactly one of the mirror's two picture buffers). Each is run with the other core
quiet, then copying memory all the time. A test takes 5 seconds, all four 20 seconds.

The results are written at the bottom of the picture. `worst` must stay below 16,000 (the time four
lines take) and `late` (rows of blocks not ready in time) must be 0. The last line should show about 60 pictures a second.

    ../picture/make_picture.py PHOTO PHOTO --header src/photos.h   # needs numpy and Pillow
    tests/test_picture.py PHOTO PHOTO        # checks the unpacking on this computer
    cmake -S . -B build -DHEXI_BOARD=pico2   # needs PICO_SDK_PATH
    make -C build

## Results (2026-12-28, Pico 2 on a Tildagon badge, read over SWD after 44 seconds)

| Kept as | Other core | Slowest four lines (of 16,000) | Late rows of blocks | Pictures |
|---|---|---|---|---|
| 8 bytes a block | quiet | 16,696 | 95,462 | 809 |
| 8 bytes a block | busy | 16,715 | 70,800 | 600 |
| 12 bytes a block | quiet | 10,576 | 0 | 600 |
| 12 bytes a block | busy | 10,587 | 0 | 600 |

60.00 pictures a second throughout. So: work the colours out as the picture arrives, and keep 12 bytes
a block. As sent, it is about 4% too slow and nearly every row is late.

On the monitor, the text and sharp edges were broken in the 8 byte tests and clean in the 12 byte ones.
