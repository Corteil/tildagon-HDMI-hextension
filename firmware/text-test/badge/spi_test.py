# Text mode over SPI: run on the badge with the text-test firmware on the hexpansion.
#   mpremote run badge/spi_test.py
import struct
import time

from machine import I2C, SPI, Pin
from system.hexpansion.config import HexpansionConfig

PORT = 4       # the badge port the hexpansion is wired to
SPI_ID = 1     # try 2 if this one is busy
BAUD = 10_000_000
FRAMES = 50

pins = HexpansionConfig(PORT).pin  # HS_F, HS_G, HS_H, HS_I
mosi, sck, cs = pins[0], pins[1], pins[2]


def spi_frames():
    """The firmware's count of screens received, read back over I2C."""
    data = I2C(PORT).readfrom_mem(0x50, 0x8000, 12, addrsize=16)
    if data[:4] != b"TXT1":
        return None
    return struct.unpack("<H", data[10:12])[0]


def screen(n):
    frame = bytearray(7 + 4800)
    frame[0:7] = b"TDHT" + bytes((1, 2 + n % 60, 3))
    title = "Sent over SPI: screen {} of {}".format(n + 1, FRAMES).encode()
    for i in range(2400):
        row, col = divmod(i, 80)
        if row == 1 and 2 <= col < 2 + len(title):
            char, colour = title[col - 2], 0x0F
        elif 5 <= row < 29:
            char, colour = 33 + (row + col + n) % 94, 1 + (row + col) % 15
        else:
            char, colour = 32, 0x07
        frame[7 + i * 2] = char
        frame[8 + i * 2] = colour
    return frame


def main():
    before = spi_frames()
    if before is None:
        print("No text mode firmware found on port", PORT)
        return
    try:
        import display
        display.detach_mirror(PORT)
    except Exception as e:
        print("detach_mirror:", e)
    # miso is named too, or MicroPython may claim a default pin. Nothing drives HS_I.
    spi = SPI(SPI_ID, baudrate=BAUD, polarity=0, phase=0, sck=sck, mosi=mosi, miso=pins[3])
    cs.init(Pin.OUT, value=1)
    frames = [screen(n) for n in range(FRAMES)]
    total = 0
    for frame in frames:
        start = time.ticks_us()
        cs.value(0)
        spi.write(frame)
        cs.value(1)
        total += time.ticks_diff(time.ticks_us(), start)
        time.sleep_ms(20)
    time.sleep_ms(100)
    print("one screen: {:.1f} ms".format(total / FRAMES / 1000))
    print("screens received:", (spi_frames() - before) & 0xFFFF, "of", FRAMES)
    spi.deinit()


main()
