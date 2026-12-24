#!/usr/bin/env python3
"""Computer test: runs the badge scripts against the firmware's protocol code, with fake
machine modules in between. Checks the two sides agree, not timing or wiring.

    python3 tests/test_proto.py
"""
import ctypes
import os
import runpy
import subprocess
import sys
import tempfile
import time
import types

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "..", "common")
lib_path = os.path.join(tempfile.mkdtemp(), "proto.so")
subprocess.check_call(["cc", "-shared", "-fPIC", "-Wall", "-Wextra", "-I" + SRC,
                       os.path.join(SRC, "text_proto.c"), os.path.join(SRC, "text_render.c"), "-o", lib_path])
lib = ctypes.CDLL(lib_path)
lib.proto_i2c_rx.argtypes = [ctypes.c_bool, ctypes.c_uint8]
lib.proto_i2c_read.restype = ctypes.c_uint8
cells = (ctypes.c_uint8 * 4800)()
table = (ctypes.c_uint32 * 16384)()
lib.text_init.argtypes = [ctypes.c_void_p]
lib.text_init(table)
lib.proto_init(cells)


def counter(name):
    return ctypes.c_uint16.in_dll(lib, name).value


def cursor():
    return (ctypes.c_int.in_dll(lib, "proto_cursor_col").value,
            ctypes.c_int.in_dll(lib, "proto_cursor_row").value)


def write(data, poll=True):
    for i, b in enumerate(data):
        lib.proto_i2c_rx(i == 0, b)
    lib.proto_i2c_stop()
    if poll:
        lib.proto_poll()


def text(row):
    return bytes(cells[row * 160:(row + 1) * 160:2]).decode()


class I2C:
    def __init__(self, port):
        pass

    def writeto_mem(self, addr, reg, data, addrsize):
        assert (addr, addrsize) == (0x50, 16)
        write(reg.to_bytes(2, "big") + bytes(data))

    def readfrom_mem(self, addr, reg, n, addrsize):
        write(reg.to_bytes(2, "big"))
        return bytes(lib.proto_i2c_read() for _ in range(n))


class Pin:
    OUT = 1

    def init(self, *a, **k):
        pass

    def value(self, v):
        pass


class SPI:
    def __init__(self, *a, **k):
        pass

    def write(self, data):
        for b in data:
            lib.proto_spi_byte(b)

    def deinit(self):
        pass


def module(name, **attrs):
    m = types.ModuleType(name)
    m.__dict__.update(attrs)
    sys.modules[name] = m


module("machine", I2C=I2C, SPI=SPI, Pin=Pin)
module("display", detach_mirror=lambda port: None, attach_mirror=lambda **k: None)
module("system")
module("system.hexpansion")
module("system.hexpansion.config",
       HexpansionConfig=lambda port: types.SimpleNamespace(pin=[Pin() for _ in range(4)]))
time.ticks_us = lambda: int(time.perf_counter() * 1e6)
time.ticks_diff = lambda a, b: a - b
time.sleep_ms = lambda ms: None

badge = os.path.join(HERE, "..", "badge")
runpy.run_path(os.path.join(badge, "i2c_test.py"))
assert text(28).startswith("  I2C test done _"), text(28)
assert text(27).startswith("  line 40 of 40"), text(27)
assert cursor() == (17, 28)
assert (counter("proto_done"), counter("proto_dropped")) == (116, 0)

runpy.run_path(os.path.join(badge, "spi_test.py"))
assert counter("proto_spi_frames") == 50
assert "screen 50 of 50" in text(1)
assert cursor() == (51, 3)

# half a screen, then quiet: dropped, and the next one is still received
SPI().write(b"TDHT" + bytes(2000))
lib.proto_spi_idle()
SPI().write(b"TDHT" + bytes(4803))
assert counter("proto_spi_frames") == 51

# a queue that is not emptied drops the extra commands and counts them
for _ in range(40):
    write(bytes((0x80, 0x10, 1, 7)), poll=False)
lib.proto_poll()
assert (counter("proto_done"), counter("proto_dropped")) == (116 + 32, 8)

# too long, out of range and short commands do nothing harmful
write(bytes((0x80, 0x10, 3, 0, 0)) + bytes(300))
assert counter("proto_dropped") == 9
for bad in ((2, 79, 30, 7, 65), (3, 80, 0, 65, 7), (5, 3, 2, 1, 0), (4,), (2,), (99,)):
    write(bytes((0x80, 0x10) + bad))
write(bytes((0x80, 0x10, 3, 79, 29)) + b"Z\x07" * 20)  # runs off the end: clipped
assert cells[4798] == ord("Z")
# writes anywhere else are ignored
write(bytes((0x00, 0x20, 1)))
assert counter("proto_dropped") == 9
palette = (ctypes.c_uint16 * 16).in_dll(lib, "text_palette")
full = list(palette)
runpy.run_path(os.path.join(badge, "style_test.py"))
assert list(palette) == full  # it ends back in full colour
write(bytes((0x80, 0x10, 6, 1, 0, 0)))
assert palette[0] == 0 and all(c >> 5 & 63 > c >> 11 for c in palette[1:])  # all green
SPI().write(b"TDHT" + bytes(4803))
assert list(palette) == full  # the flags of an SPI screen set the style too
# text sent with a scroll lands in the same command; no lines, no text
before = counter("proto_done")
write(bytes((0x80, 0x10, 5, 0, 28, 1, 7)) + b"with the scroll")
assert counter("proto_done") == before + 1 and text(28).startswith("with the scroll ")
write(bytes((0x80, 0x10, 5, 0, 28, 0, 7)) + b"nothing")
assert text(28).startswith("with the scroll ")
# textmode.py: the same calls give the same screen over either bus
sys.path.insert(0, badge)
import textmode


def session(bus):
    s = textmode.TextMode(4, bus=bus)
    s.style(textmode.AMBER, True, textmode.RETRO)
    s.write(0, 0, "top line", 0x1F)
    s.write(75, 2, "cut off here", 0x0A)
    s.write(99, 2, "off screen")
    for i in range(35):
        s.print("line %d" % i)
    s.print("x" * 100 + "\n\u00e9 end", 0x0E)
    s.write(1, 3, "moved", 0x0B)
    s.cells(78, 4, b"a\x0Ab\x0Bcut off")
    s.scroll(-2, 3, 10, 0x20)
    s.scroll(99, 12, 14, 0x30)
    s.scroll(-1, 16, 18, 0x0C, "new top row")
    s.scroll(1, 20, 22, 0x0D, "new bottom row " * 9)
    s.cursor(200, 5)
    s.show()
    lib.proto_poll()
    assert bytes(cells) == bytes(s._cells), bus + " screen differs from the module's copy"
    assert cursor() == (79, 5)
    s.close()
    return bytes(cells), list(palette)


real_write = write
results = [session("i2c"), session("spi")]
assert results[0] == results[1]
assert text(28).startswith("? end") and text(26).startswith("x" * 80) and "moved" in text(5)
# the mirror firmware: it switches to text once the screen is ready, and always back
assert textmode.TextMode(4).bottom == 28  # this library is the text-only firmware
mode, log = [0], []
read, writeto = I2C.readfrom_mem, I2C.writeto_mem
I2C.readfrom_mem = lambda self, a, reg, n, addrsize: bytes(mode) if reg == 0x22 else read(self, a, reg, n, addrsize)


def write_mode(self, a, reg, data, addrsize):
    if reg == 0x22:
        mode[0] = data[0]
        log.append((data[0], bytes(cells) == b" \x07" * 2400))
    else:
        writeto(self, a, reg, data, addrsize)


I2C.writeto_mem = write_mode
with textmode.TextMode(4) as s:
    assert mode == [1] and log == [(1, True)] and s.bottom == 29
    s.print("on the last row")
    assert text(29).startswith("on the last row")
assert mode == [0]
try:
    with textmode.TextMode(4) as s:
        raise KeyError("app error")
except KeyError:
    assert mode == [0]
for wrong in (lambda: textmode.TextMode(4, bus="spi"), lambda: textmode.TextMode()):
    try:
        wrong()
    except (ValueError, OSError):
        assert mode == [0]
    else:
        raise AssertionError("should have been refused")
I2C.readfrom_mem, I2C.writeto_mem = read, writeto
try:
    textmode.TextMode(4, bus="uart")
except ValueError:
    pass
else:
    raise AssertionError("an unknown bus was accepted")
print("protocol tests passed")
