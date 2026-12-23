# Text mode over I2C: run on the badge with the text-test firmware on the hexpansion.
#   mpremote run badge/i2c_test.py
import struct
import time

from machine import I2C

PORT = 4  # the badge port the hexpansion is wired to
ADDR, STATUS, COMMAND = 0x50, 0x8000, 0x8010
CLEAR, TEXT, CELLS, CURSOR, SCROLL = 1, 2, 3, 4, 5

i2c = I2C(PORT)


def status():
    data = i2c.readfrom_mem(ADDR, STATUS, 12, addrsize=16)
    return data[:4], struct.unpack("<HHH", data[6:12])


def send(cmd, *args, data=b""):
    i2c.writeto_mem(ADDR, COMMAND, bytes((cmd,) + args) + data, addrsize=16)


def timed(name, action):
    start = time.ticks_us()
    action()
    print("{}: {:.1f} ms".format(name, time.ticks_diff(time.ticks_us(), start) / 1000))


def full_screen():
    for row in range(29):  # the bottom row holds the firmware's timing figures
        line = bytearray()
        for col in range(80):
            line.append(33 + (row + col) % 94)
            line.append(1 + (row + col) % 15)
        send(CELLS, 0, row, data=bytes(line))


def main():
    # Check before writing anything: older firmware would let a write damage its ID data.
    if status()[0] != b"TXT1":
        print("No text mode firmware found on port", PORT)
        return
    before = status()[1]
    send(CLEAR, 0x07)
    send(TEXT, 2, 1, 0x0F, data=b"Sent over I2C")
    timed("one character", lambda: send(TEXT, 2, 3, 0x0A, data=b"x"))
    timed("one line", lambda: send(TEXT, 0, 4, 0x07, data=b"-" * 80))
    timed("29 lines with colour", full_screen)
    timed("scroll", lambda: send(SCROLL, 0, 28, 1, 0x07))
    for i in range(40):
        send(TEXT, 2, 28, 0x0E, data=b"line %d of 40" % (i + 1))
        send(SCROLL, 0, 28, 1, 0x07)
    send(TEXT, 2, 28, 0x0F, data=b"I2C test done _")
    send(CURSOR, 17, 28, 1)
    time.sleep_ms(100)
    done, dropped, _ = status()[1]
    print("commands carried out:", (done - before[0]) & 0xFFFF, "of 116")
    print("dropped:", (dropped - before[1]) & 0xFFFF)


main()
