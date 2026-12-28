#!/usr/bin/env python3
"""showpic.py and make_picture.py against the firmware's own receiver, on this computer, with bytes
lost and changed on the way.     tests/test_showpic.py PHOTO"""
import ctypes
import os
import random
import subprocess
import sys
import tempfile
import time
import types

import numpy as np

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COMMON = HERE + "/../common"
sys.path.insert(0, HERE)
import make_picture as mp  # noqa: E402
import showpic  # noqa: E402

tmp = tempfile.mkdtemp()
cc = ["cc", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", "-I" + COMMON, "-o", tmp + "/l.so"]
subprocess.check_call(cc + [COMMON + "/" + f for f in ("picture.c", "picture_link.c", "draw_list.c", "text_render.c")] + ["-lm"])
lib = ctypes.CDLL(tmp + "/l.so")


class Link(ctypes.Structure):
    _fields_ = [("picture", ctypes.c_void_p), ("status", ctypes.c_void_p), ("have", ctypes.c_uint32),
                ("packet", ctypes.c_uint8 * 1288)]


class Board:
    """The Pico: the real receiver, and what is on the monitor."""
    def __init__(self):
        guard = 4096        # to notice a write past the end
        self.ready = (ctypes.c_uint8 * (230400 + guard))(*[0xA5] * (230400 + guard))
        self.status = (ctypes.c_uint8 * 32)(*b"PIC1")
        self.link, self.mode, self.hurt, self.log = Link(), 0, lambda d: d, []

    def readfrom_mem(self, a, reg, n, addrsize):
        if reg == 0x8040:
            return bytes(self.status[:n])
        raise AssertionError(reg)

    def writeto_mem(self, a, reg, data, addrsize):
        assert reg == 0x22
        self.mode = data[0]
        self.log.append("mode %d" % self.mode)
        if self.mode == 3:
            lib.pic_link_start(ctypes.byref(self.link), self.ready, self.status)
        self.status[5] = self.mode == 3

    def write(self, data):
        data = self.hurt(bytes(data))
        while data:                                   # in uneven pieces, as the ring gives them
            n = random.choice((1, 3, 7, 250, 2048))
            lib.pic_link_feed(ctypes.byref(self.link), data[:n], len(data[:n]))
            data = data[n:]

    def monitor(self):
        out = np.zeros((480, 640), "<u2")
        for r in range(120):
            lib.pic_draw_ready(ctypes.c_void_p(out.ctypes.data + r * 5120), ctypes.byref(self.ready, r * 1920))
        assert bytes(self.ready[230400:]) == b"\xa5" * 4096
        return out


board = Board()
pin = types.SimpleNamespace(init=lambda *a, **k: None, value=lambda v: None)
spi = types.SimpleNamespace(write=board.write, deinit=lambda: board.log.append("spi closed"))
sys.modules["machine"] = types.SimpleNamespace(I2C=lambda p: board, SPI=lambda *a, **k: spi, Pin=types.SimpleNamespace(OUT=1))
sys.modules["system"] = sys.modules["system.hexpansion"] = types.ModuleType("system")
sys.modules["system.hexpansion.config"] = types.SimpleNamespace(HexpansionConfig=lambda p: types.SimpleNamespace(pin=[pin] * 4))
sys.modules["system.hexpansion.util"] = types.SimpleNamespace(get_slots_by_vid_pid=lambda v, p: [2] if (v, p) == (0x1969, 0x4544) else [])
sys.modules["display"] = types.SimpleNamespace(detach_mirror=lambda p: board.log.append("detach"),
                                               attach_mirror=lambda **k: board.log.append("attach"))
time.sleep_ms = lambda ms: None

for shade, word in ((0, 0), (255, 0xFFFF)):     # black sides must be black
    flat = mp.compress(np.full((480, 640, 3), shade, "uint8"))
    assert (mp.expand(flat) == word).all(), shade
random.seed(4)
blocks = [mp.compress(mp.load(p, fill)) for p in sys.argv[1:2] for fill in (True, False)]
assert blocks, __doc__
files = []
for i, b in enumerate(blocks):
    files.append(tmp + "/%d.tdp" % i)
    open(files[-1], "wb").write(mp.tdp(b))
want = [mp.expand(b) for b in blocks]


def lose(d):            # bytes missing from one strip in ten
    if random.random() < .1:
        at = random.randrange(len(d))
        return d[:at] + d[at + random.randrange(1, 200):]
    return d


def change(d):
    if random.random() < .1:
        d = bytearray(d)
        d[random.randrange(len(d))] ^= 1 << random.randrange(8)
    return bytes(d)


with showpic.Picture() as s:
    assert not board.monitor().any(), "black before the first picture"
    for name, hurt in (("clean", lambda d: d), ("bytes lost", lose), ("bits changed", change)):
        for k in range(12):
            board.hurt = hurt
            s.show(files[k % 2])
            assert (board.monitor() == want[k % 2]).all(), (name, k)
            assert name != "clean" or s.resent == 0
        print("ok", name, "- the last picture had", s.resent, "strips sent again;", s.status())
    board.hurt = lambda d: b""
    try:
        s.show(files[0])
        assert False, "nothing arrived, and no error"
    except OSError as e:
        print("ok nothing arrives:", e)
assert board.log == ["detach", "mode 3", "mode 0", "spi closed", "attach"], board.log

# Anything at all may come in: it must never write outside the picture or stop working
board.hurt = lambda d: d
lib.pic_link_start(ctypes.byref(board.link), board.ready, board.status)
for _ in range(3000):
    board.write(random.choice((b"TDHP", b"TDTDHP", b"")) + os.urandom(random.randrange(600)))
board.monitor()
print("ok rubbish")
open(tmp + "/bad.tdp", "wb").write(b"JPEG")
with showpic.Picture() as s:
    try:
        s.show(tmp + "/bad.tdp")
        assert False
    except OSError as e:
        print("ok wrong file:", e)
    s.show(files[1])
    assert (board.monitor() == want[1]).all()
print("all passed")
