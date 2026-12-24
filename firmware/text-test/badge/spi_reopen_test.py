# Opens and closes SPI over and over, sending one screen each time: run on the badge with the
# text-test firmware. Stray clock pulses between transfers must not put the receiver out of step.
#   mpremote run badge/spi_reopen_test.py
import struct
import time

from machine import I2C, SPI, Pin
from system.hexpansion.config import HexpansionConfig

PORT = 4       # the badge port the hexpansion is wired to
SPI_ID = 1
BAUD = 10_000_000
OPENS = 20

pins = HexpansionConfig(PORT).pin  # HS_F, HS_G, HS_H, HS_I
mosi, sck, cs = pins[0], pins[1], pins[2]


def spi_frames():
    """The firmware's count of screens received, read back over I2C."""
    data = I2C(PORT).readfrom_mem(0x50, 0x8000, 12, addrsize=16)
    if data[:4] != b"TXT1":
        return None
    return struct.unpack("<H", data[10:12])[0]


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
    cs.init(Pin.OUT, value=1)
    for n in range(OPENS):
        spi = SPI(SPI_ID, baudrate=BAUD, polarity=0, phase=0, sck=sck, mosi=mosi, miso=pins[3])
        title = "Opened SPI {} of {}".format(n + 1, OPENS).encode()
        cells = b"".join(bytes((c, 0x0F)) for c in title)
        cs.value(0)
        spi.write(b"TDHT" + bytes((0, 0, 0)) + cells + b" \x07" * (2400 - len(title)))
        cs.value(1)
        spi.deinit()
        sck.init(Pin.OUT, value=0)  # clock pulses with CS high: must be ignored
        for _ in range(n % 8):
            sck.value(1)
            sck.value(0)
        time.sleep_ms(20)
    time.sleep_ms(100)
    print("screens received:", (spi_frames() - before) & 0xFFFF, "of", OPENS)


main()
