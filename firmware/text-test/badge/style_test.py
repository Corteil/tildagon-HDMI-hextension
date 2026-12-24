# Steps through the screen styles: run on the badge with the text-test firmware.
#   mpremote run badge/style_test.py
import time

from machine import I2C

PORT = 4  # the badge port the hexpansion is wired to
ADDR, STATUS, COMMAND = 0x50, 0x8000, 0x8010
TEXT, STYLE = 2, 6
COLOURS = ("full colour", "green", "amber", "paper white")
FONTS = ("mono", "retro")

i2c = I2C(PORT)


def send(cmd, *args, data=b""):
    i2c.writeto_mem(ADDR, COMMAND, bytes((cmd,) + args) + data, addrsize=16)


def show(colours, scanlines, font):
    send(STYLE, colours, scanlines, font)
    name = "{}, {} font{}".format(COLOURS[colours], FONTS[font], ", scanlines" if scanlines else "")
    send(TEXT, 3, 15, 0x0F, data="{:<50}".format(name).encode())
    print(name)


def main():
    if i2c.readfrom_mem(ADDR, STATUS, 4, addrsize=16) != b"TXT1":
        print("No text mode firmware found on port", PORT)
        return
    for font in (0, 1):
        for colours in range(4):
            for scanlines in (0, 1):
                show(colours, scanlines, font)
                time.sleep_ms(2500)
    show(0, 0, 0)


main()
