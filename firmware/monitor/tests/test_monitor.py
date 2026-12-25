#!/usr/bin/env python3
"""monitor.py against the firmware's own drawing code, with a pretend badge between them.
    python3 test_monitor.py [picture.png]"""
import math
import os
import random
import sys
import time
import types

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..")]
from sim import Screen

screen = Screen()
log = []


class I2C:
    ok = True

    def __init__(self, port):
        pass

    def readfrom_mem(self, a, reg, n, addrsize):
        return (b"DRW1" if self.ok else b"\0\0\0\0") if reg == 0x8020 else bytes(n)

    def writeto_mem(self, a, reg, data, addrsize):
        log.append((reg, bytes(data)))


class Pin:
    OUT = 1

    def init(self, *a, **k):
        pass

    def value(self, v):
        log.append(v)


class SPI:
    def __init__(self, *a, **k):
        pass

    def write(self, data):
        assert log[-1] == 0, "chip select"
        screen.take(data)

    def deinit(self):
        log.append("deinit")


time.sleep_ms = lambda ms: None
sys.modules["machine"] = types.SimpleNamespace(I2C=I2C, SPI=SPI, Pin=Pin)
sys.modules["display"] = types.SimpleNamespace(detach_mirror=lambda p: log.append("detach"),
                                               attach_mirror=lambda **k: log.append("attach"))
for m in ("system", "system.hexpansion"):
    sys.modules[m] = types.ModuleType(m)
sys.modules["system.hexpansion.config"] = types.SimpleNamespace(HexpansionConfig=lambda p: types.SimpleNamespace(pin=[Pin() for _ in range(4)]))
import monitor
from monitor import Monitor

# opening and closing, also after an error
try:
    with Monitor(2) as m:
        assert log[0] == "detach" and (0x22, b"\x02") in log
        raise KeyError
except KeyError:
    pass
assert (0x22, b"\x00") in log and log[-2:] == ["deinit", "attach"]
I2C.ok = False
del log[:]
try:
    Monitor(2)
    raise SystemExit("opened without draw mode")
except OSError:
    assert log == [], "wrote to a firmware without draw mode"
I2C.ok = True

m = Monitor(2)
c = m.ctx
c.rgb(0, 1, 0).rectangle(20, 20, 200, 60).fill()
c.rgb(1, 0, 0).begin_path()
c.move_to(300, 100).line_to(400, 100)
c.stroke()
c.rgb(0, 0, 1).arc(500, 200, 30, 0, 2 * math.pi, 0).fill()
c.rgb(1, 1, 0).move_to(300, 300).line_to(340, 300).line_to(320, 340).fill()
c.rgb(1, 1, 1).move_to(20, 400).text("Hello")
m.show()
assert screen.pixel(20, 20) == (0, 255, 0) and screen.pixel(219, 79) == (0, 255, 0) and screen.pixel(220, 79) == (0, 0, 0)
assert screen.pixel(350, 100) == (255, 0, 0) and screen.pixel(500, 200) == (0, 0, 255) and screen.pixel(320, 310) == (255, 255, 0)
# part of the last picture
m.keep()
c.rgb(1, 0, 0).rectangle(20, 20, 5, 5).fill()
m.show()
assert screen.pixel(20, 20) == (255, 0, 0) and screen.pixel(100, 50) == (0, 255, 0)
# two sets of colours; more than 16 in one takes the nearest
m.split(360)
for i in range(16):
    c.rgb(i / 15, 0, 0).rectangle(i * 10, 0, 10, 10).fill()
    c.rgb(0, i / 15, 0).rectangle(i * 10, 400, 10, 10).fill()
c.rgb(1, 0.05, 0).rectangle(300, 0, 10, 10).fill()
m.show()
assert screen.pixel(155, 5) == (255, 0, 0) and screen.pixel(155, 405) == (0, 255, 0) and screen.pixel(305, 5) == (255, 0, 0)
m.split(480)
# a picture too big for one list goes in several and shows once
before = screen.shown, len(screen.lists)
for i in range(60):
    c.rgb(0, 1, 1).begin_path()
    for k in range(50):
        c.move_to(random.randrange(-99999, 99999), random.randrange(480)).line_to(random.randrange(640), random.randrange(480))
    c.stroke()
m.show()
assert screen.shown == before[0] + 1 and len(screen.lists) > before[1] + 1
# a part that never changes, and colours that run out and start again
def part():
    c.rgb(0, 0.5, 1).rectangle(600, 440, 20, 20).fill()
for k in range(200):
    c.rgb(1, 0, 0).rectangle(0, 0, 9, 9).fill()
    c.still("part", part)
    c.rgb(0, 1, 0).rectangle(20, 0, 9, 9).fill()
    if 50 < k < 100:
        c.rgb(k / 100, k / 100, 0).rectangle(40, 0, 9, 9).fill()
    m.show()
    assert screen.pixel(5, 5) == (255, 0, 0) and screen.pixel(25, 5) == (0, 255, 0), k
    q = screen.pixel(610, 450)
    assert q[0] < 9 and 110 < q[1] < 145 and q[2] == 255, (k, q)
# one very long line, in runs: nothing from the corner
c.rgb(1, 1, 1).begin_path()
c.move_to(300, 200)
for i in range(3000):
    c.line_to(300 + i % 50, 200 + i % 37)
c.stroke()
m.show()
assert screen.pixel(300, 200)[0] == 255 and not any(screen.pixel(x, y)[0] for x in range(290) for y in range(0, 190, 3))
# the framebuffer: whole, part, odd sizes
pal = [(i / 15, i / 15, 0) for i in range(16)]
m.palette(pal)
pic = bytes((x // 20 + y // 30) % 16 << 4 | (x // 20 + y // 30) % 16 for y in range(480) for x in range(320))
m.blit(pic)
m.show()
for _ in range(300):
    x, y = random.randrange(640), random.randrange(480)
    v = (x // 2 // 20 + y // 30) % 16
    assert screen.pixel(x, y)[0] == int(v / 15 * 31 + 0.5) * 255 // 31, (x, y)
m.keep()
m.blit(b"\xff\xf0" * 3, 101, 51, 3, 3)
m.show()
assert screen.pixel(103, 53)[0] == 255 and screen.pixel(300, 300)[0] == int(((150 // 20 + 10) % 16) / 15 * 31 + 0.5) * 255 // 31
m.palette(None)
# a filled shape of any number of points is whole: the firmware takes 64 at once
for n in (63, 64, 65, 96, 127, 128, 300):
    c.rgb(0, 0, 1).begin_path()
    for i in range(n):
        t = 2 * math.pi * i / n
        (c.line_to if i else c.move_to)(320 + 200 * math.cos(t), 240 + 200 * math.sin(t))
    c.fill()
    m.show()
    for i in range(0, 360, 5):
        t = math.radians(i)
        assert screen.pixel(int(320 + 195 * math.cos(t)), int(240 + 195 * math.sin(t))) == (0, 0, 255), (n, i)
        assert screen.pixel(int(320 + 205 * math.cos(t)), int(240 + 205 * math.sin(t))) == (0, 0, 0), (n, i)
# a line that starts below the split and goes up past it has the top part's colour there (a laser
# from behind a dashboard was drawn in one the top part didn't have: black)
m.split(360)
for i in range(1, 9):
    c.rgb(0, i / 10, i / 10).rectangle(i * 20, 400, 10, 10).fill()
c.rgb(1, 0, 1).begin_path()
c.move_to(200, 380).line_to(200, 180).move_to(300, 380).line_to(300, 180).stroke()
m.show()
assert screen.pixel(200, 280) == screen.pixel(300, 280) == (255, 0, 255), screen.pixel(200, 280)
m.split(480)
# a part kept by its key is packed again when that changes
for key, x in ((1, 50), (1, 90), (2, 90)):
    c.still("part", lambda: c.rgb(0, 1, 0).rectangle(x, 50, 10, 10).fill(), key)
    m.show()
    want = 90 if key == 2 else 50
    assert screen.pixel(want + 5, 55) == (0, 255, 0) and screen.pixel(140 - want + 5, 55) == (0, 0, 0)
# never more pictures than the monitor shows: a stand-in for the badge's clock, 3 ms of work each
clock = [0]
time.ticks_us, time.ticks_diff = lambda: clock[0], lambda a, b: a - b
time.sleep_us = lambda us: clock.__setitem__(0, clock[0] + us)
for _ in range(60):
    m.show()
    clock[0] += 3000
assert 59 * 16667 <= clock[0] - 3000 <= 59 * 17100, clock
before = clock[0] = clock[0] + 50000
m.show()                            # a slow picture isn't held up
assert clock[0] == before
del time.ticks_us, time.ticks_diff, time.sleep_us
assert monitor._sum(bytes(range(256)) * 9, 3, 2000) == monitor._sum_py(bytes(range(256)) * 9, 3, 2000)
if len(sys.argv) > 1:
    screen.png(sys.argv[1])
print("monitor.py: all passed")
