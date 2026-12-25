"""The firmware's drawing code on a computer: lists in, a picture out. Used by the tests, and by
Ace Commander's to see its cockpit without a badge."""
import ctypes
import os
import struct
import subprocess
import tempfile
import zlib

COMMON = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "common")


class Look(ctypes.Structure):
    _fields_ = [("palette", ctypes.c_uint16 * 16 * 2), ("split", ctypes.c_int),
                ("shown", ctypes.c_void_p), ("more", ctypes.c_bool)]


class Screen:
    def __init__(self):
        so = os.path.join(tempfile.mkdtemp(), "draw.so")
        subprocess.check_call(["cc", "-O2", "-shared", "-fPIC", "-I" + COMMON, os.path.join(COMMON, "draw_list.c"),
                               os.path.join(COMMON, "text_render.c"), "-o", so, "-lm"])
        self.lib = ctypes.CDLL(so)
        self.lib.draw_run.restype = ctypes.c_bool
        self.lib.draw_checksum.restype = ctypes.c_uint16
        self.bufs = [(ctypes.c_uint8 * 153600)() for _ in range(2)]
        self.look = Look()
        self.front = 0
        self.shown = 0
        self.lists = []

    def take(self, data):
        data = bytes(data)
        magic, n, check = struct.unpack("<4sHH", data[:8])
        assert magic == b"TDHL" and n == len(data) - 8 and n <= 16384, (magic, n, len(data))
        assert check == self.lib.draw_checksum(data[8:], n), "checksum"
        self.look.shown = ctypes.addressof(self.bufs[self.front])
        assert self.lib.draw_run(self.bufs[1 - self.front], ctypes.byref(self.look), data[8:], n), "refused"
        self.lists.append(len(data))
        if not self.look.more:
            self.front = 1 - self.front
            self.shown += 1

    def pixel(self, x, y):
        b = self.bufs[self.front][y * 320 + x // 2]
        c = self.look.palette[1 if y >= self.look.split else 0][b & 15 if x & 1 else b >> 4]
        return (c >> 11) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31

    def png(self, path):
        rows = []
        for y in range(480):
            pal = [((c >> 11) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31)
                   for c in self.look.palette[1 if y >= self.look.split else 0]]
            row = bytearray(b"\0")
            for b in bytes(self.bufs[self.front][y * 320:y * 320 + 320]):
                row += bytes(pal[b >> 4]) + bytes(pal[b & 15])
            rows.append(bytes(row))
        def chunk(t, d):
            return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
        with open(path, "wb") as f:
            f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 640, 480, 8, 2, 0, 0, 0))
                    + chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))
