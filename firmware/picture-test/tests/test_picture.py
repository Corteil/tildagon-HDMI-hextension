#!/usr/bin/env python3
"""The firmware's unpacking code, compiled for this computer, against a separate one in Python.

    tests/test_picture.py [PHOTO ...]
"""
import ctypes
import os
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, HERE + "/../picture")
import make_picture as mp  # noqa: E402

with tempfile.TemporaryDirectory() as tmp:
    so = tmp + "/picture.so"
    subprocess.check_call(["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", "-o", so,
                           HERE + "/../common/picture.c"])
    lib = ctypes.CDLL(so)

rng = np.random.default_rng(1)
n = mp.W * mp.H // 16
tests = {"any bits at all": (rng.integers(0, 65536, n), rng.integers(0, 65536, n), rng.integers(0, 2 ** 32, n, dtype=np.uint64)),
         "black, white": (np.resize([0, 0xFFFF], n), np.resize([0xFFFF, 0, 0, 0xFFFF], n), rng.integers(0, 2 ** 32, n, dtype=np.uint64))}
for p in sys.argv[1:]:
    tests[os.path.basename(p)] = mp.compress(mp.load(p))

for name, blocks in tests.items():
    want = mp.expand(blocks)
    data = ctypes.create_string_buffer(mp.raw(blocks), n * 8)
    ready = ctypes.create_string_buffer(n * 12)
    lib.pic_prepare(ready, data, n)
    for draw, source, size in ((lib.pic_draw_blocks, data, 8), (lib.pic_draw_ready, ready, 12)):
        out = np.full((mp.H, mp.W), 0x1234, "<u2")
        for row in range(mp.H // 4):
            draw(ctypes.c_void_p(out.ctypes.data + row * 4 * mp.W * 2),
                 ctypes.byref(source, row * mp.W // 4 * size))
        assert (out == want).all(), (name, size, np.argwhere(out != want)[:3])
    print("ok", name)
for p in sys.argv[1:]:
    c = mp.expand(tests[os.path.basename(p)])
    got = np.stack([c >> 11, c >> 5 & 63, c & 31], 2) * (255 / mp.MOST)
    print("  %s: error %.1f of 255" % (os.path.basename(p), np.sqrt(((got - np.asarray(mp.load(p), float)) ** 2).mean())))
