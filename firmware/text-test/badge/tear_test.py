# Flips the whole screen between two colours, over I2C and then SPI: run on the badge with the
# text-test firmware while recording the picture. No frame should show both colours. Then it
# scrolls a screen full of # signs: no frame should have an empty row above the last one.
#   mpremote run badge/tear_test.py
import time

from machine import I2C, SPI, Pin
from system.hexpansion.config import HexpansionConfig

PORT = 4  # the badge port the hexpansion is wired to
SECONDS = 8
BLUE, GREEN = 0x10, 0x20  # backgrounds


def main():
    i2c = I2C(PORT)
    if i2c.readfrom_mem(0x50, 0x8000, 4, addrsize=16) != b"TXT1":
        print("No text mode firmware found on port", PORT)
        return
    n, start = 0, time.ticks_ms()
    while time.ticks_diff(time.ticks_ms(), start) < SECONDS * 1000:
        n += 1
        i2c.writeto_mem(0x50, 0x8010, bytes((1, GREEN if n & 1 else BLUE)), addrsize=16)
        time.sleep_ms(23)  # not a multiple of the frame time, so it lands all over the picture
    print("I2C: changed", n, "times")

    def send(*values):
        i2c.writeto_mem(0x50, 0x8010, bytes(values), addrsize=16)

    for row in range(29):
        send(2, 0, row, 0x4F, *[35] * 80)
    n, start = 0, time.ticks_ms()
    while time.ticks_diff(time.ticks_ms(), start) < SECONDS * 1000:
        n += 1
        send(5, 0, 28, 1, 0x4F, *[35] * 80)
    print("I2C: scrolled", n, "lines")

    try:
        import display
        display.detach_mirror(PORT)
    except Exception as e:
        print("detach_mirror:", e)
    pins = HexpansionConfig(PORT).pin
    cs = pins[2]
    cs.init(Pin.OUT, value=1)
    spi = SPI(1, baudrate=10_000_000, polarity=0, phase=0, sck=pins[1], mosi=pins[0], miso=pins[3])
    frames = [b"TDHT" + bytes(3) + bytes((32, colour)) * 2400 for colour in (BLUE, GREEN)]
    n, start = 0, time.ticks_ms()
    while time.ticks_diff(time.ticks_ms(), start) < SECONDS * 1000:
        n += 1
        cs.value(0)
        spi.write(frames[n & 1])
        cs.value(1)
        time.sleep_ms(23)
    print("SPI: changed", n, "times")
    spi.deinit()


main()
