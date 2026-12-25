"""Use the monitor on the HDMI hexpansion as a second screen, 640 x 480 in 16 colours.

    from monitor import Monitor

    with Monitor() as screen:              # the monitor changes from the mirror to this
        ctx = screen.ctx                   # the badge's own drawing calls, in monitor pixels
        ctx.rgb(0, 1, 0).rectangle(20, 20, 200, 60).fill()
        ctx.move_to(20, 120).text("Hello")
        screen.show()                      # send the picture; nothing shows before this
                                           # back to the mirror here, also after an error

Each picture starts black. Begin one with screen.keep() to change part of the last instead.

The top of the screen and the rest can have 16 colours each: screen.split(360). Colours are
chosen as they are used; past 16 in one part, the nearest is taken.

A framebuffer: keep your own picture in MicroPython's framebuf.GS4_HMSB format, and send all or
part of it. A whole screen takes about 0.13 s, a 160 x 120 part about 10 ms.

    screen.palette([(0, 0, 0), (1, 1, 1), ...])       # up to 16 colours, by number
    screen.blit(buffer, x, y, w, h)                   # w pixels a row, (w + 1) // 2 bytes
    screen.show()

While it is open the mirror is detached and its SPI pins are used, so an SD card in SPI mode or
anything else on SPI2 can't share it. It needs draw mode in the hexpansion's firmware.
"""
import math
import struct
import sys
from array import array

try:
    import micropython
except ImportError:     # a computer: the tests
    class micropython:
        native = staticmethod(lambda f: f)

W, H = 640, 480
_ADDR, _STATUS, _MODE = 0x50, 0x8020, 0x22
_VID, _PID = 0x1969, 0x4544
_BAUD = 10_000_000
_MAX = 16384            # the firmware's longest list
_FULL = _MAX - 700      # a list longer than this is sent before the next command, which may be 520 bytes
TAU = math.pi * 2



def _sum_py(buf, start, end):
    a = b = 0
    for i in range(start, end):
        a = (a + buf[i]) % 255
        b = (b + a) % 255
    return b << 8 | a


def _clamp(v):
    return -32000 if v < -32000 else 32000 if v > 32000 else v


def _lines_py(buf, n, pts, count, width):
    """Pack the lines through pts (x, then y * 2 + 1 to draw to it or + 0 to move there) from
    buf[n] on. Returns the new end."""
    at = runs = 0
    ax = ay = 0
    for i in range(0, count, 2):
        bx, by = _clamp(pts[i]), pts[i + 1]
        draw, by = by & 1, _clamp(by >> 1)
        if draw and i:                  # (the first point only starts: see stroke)
            if runs == 0 or runs == 255:
                buf[n], buf[n + 1], at = 7, width, n + 2
                n += 3
                runs = 0
            struct.pack_into("<hhhh", buf, n, ax, ay, bx, by)
            n += 8
            runs += 1
            buf[at] = runs
        ax, ay = bx, by
    return n


def _box_py(buf, n, op, x0, y0, x1, y1):
    """Pack a rectangle, at least a pixel each way, and return the new end."""
    x0, x1, y0, y1 = _clamp(min(x0, x1)), _clamp(max(x0, x1)), _clamp(min(y0, y1)), _clamp(max(y0, y1))
    struct.pack_into("<Bhhhh", buf, n, op, x0, y0, min(32000, max(1, x1 - x0)), min(32000, max(1, y1 - y0)))
    return n + 9


def _near_py(p, n, r, g, b):
    """The nearest of the n colours in p (3 bytes each) to r, g, b: how far << 4 | its number."""
    best = 1 << 26
    for i in range(n):
        x, y, z = p[i * 3] - r, p[i * 3 + 1] - g, p[i * 3 + 2] - b
        best = min(best, (3 * x * x + 6 * y * y + z * z) << 4 | i)
    return best


if sys.implementation.name == "micropython":
    @micropython.viper
    def _near(buf, n: int, r: int, g: int, b: int) -> int:
        p = ptr8(buf)
        best = 1 << 26
        i = 0
        k = 0
        while i < n:
            x = p[k] - r
            y = p[k + 1] - g
            z = p[k + 2] - b
            d = 3 * x * x
            d += 6 * y * y
            d += z * z
            d = (d << 4) | i
            if d < best:
                best = d
            i += 1
            k += 3
        return best

    @micropython.viper
    def _sum(buf, start: int, end: int) -> int:
        p = ptr8(buf)
        a = 0
        b = 0
        i = start
        while i < end:
            stop = i + 256
            if stop > end:
                stop = end
            while i < stop:
                a += p[i]
                b += a
                i += 1
            a = a % 255
            b = b % 255
        return b << 8 | a

    @micropython.viper
    def _lines(buf, n: int, pts, count: int, width: int) -> int:
        p = ptr8(buf)
        q = ptr32(pts)
        at = 0
        runs = 0
        ax = 0
        ay = 0
        i = 0
        while i < count:
            bx = q[i]
            by = q[i + 1]
            draw = by & 1
            by = by >> 1
            if bx < -32000:
                bx = -32000
            elif bx > 32000:
                bx = 32000
            if by < -32000:
                by = -32000
            elif by > 32000:
                by = 32000
            if draw and i:
                if runs == 0 or runs == 255:
                    p[n] = 7
                    p[n + 1] = width
                    at = n + 2
                    n += 3
                    runs = 0
                p[n] = ax
                p[n + 1] = ax >> 8
                p[n + 2] = ay
                p[n + 3] = ay >> 8
                p[n + 4] = bx
                p[n + 5] = bx >> 8
                p[n + 6] = by
                p[n + 7] = by >> 8
                n += 8
                runs += 1
                p[at] = runs
            ax = bx
            ay = by
            i += 2
        return n

    @micropython.viper
    def _box(buf, n: int, op: int, x0: int, y0: int, x1: int, y1: int) -> int:
        p = ptr8(buf)
        if x1 < x0:
            t = x0
            x0 = x1
            x1 = t
        if y1 < y0:
            t = y0
            y0 = y1
            y1 = t
        if x0 < -15000:
            x0 = -15000
        if y0 < -15000:
            y0 = -15000
        if x1 > 15000:
            x1 = 15000
        if y1 > 15000:
            y1 = 15000
        x1 -= x0
        y1 -= y0
        if x1 < 1:
            x1 = 1
        if y1 < 1:
            y1 = 1
        p[n] = op
        p[n + 1] = x0
        p[n + 2] = x0 >> 8
        p[n + 3] = y0
        p[n + 4] = y0 >> 8
        p[n + 5] = x1
        p[n + 6] = x1 >> 8
        p[n + 7] = y1
        p[n + 8] = y1 >> 8
        return n + 9
else:
    _sum, _lines, _box, _near = _sum_py, _lines_py, _box_py, _near_py


def _lim(v):
    """A whole pixel that fits the 16 bits sent."""
    return -32000 if v < -32000 else 32000 if v > 32000 else int(v)


class Full(Exception):
    """The picture has more in it than one list holds."""


class Ctx:
    """The badge's ctx calls that apps use most, packed into a list for the monitor.
    ox, oy: where (0, 0) is, in pixels. scale: pixels for each unit."""
    CENTER, LEFT, RIGHT, MIDDLE = "center", "left", "right", "middle"

    def __init__(self, ox=0, oy=0, scale=1):
        self.ox, self.oy, self.scale = ox, oy, scale
        self.buf = bytearray(_MAX + 8)
        self.buf[0:4] = b"TDHL"
        self.on_full = None         # called when the list is full (Monitor sends what there is)
        self.font_size = 16
        self.line_width = 1
        self.text_align = self.LEFT
        self.text_baseline = "top"
        self._saved = []
        self.split_at = H
        self.fixed = False          # the palette was given by number: colours aren't added
        self._path = array("i", bytes(2048))  # the lines: x, then y * 2 + 1 to draw to it, + 0 to move
        self._k = 0                 # how much of it is used
        self._maps = ({}, {})       # each bank: colour (r, g, b) -> number
        self._lists = ([], [])      # and the colours, by number
        self._ints = (bytearray(48), bytearray(48))     # the same, 0-255
        self._new = [0, 0]          # how many of each the monitor has been sent
        self._over = [False, False] # more colours were wanted than there are: start afresh
        self._old = None            # what was put aside then, for keep()
        self._count = 0
        self._still = {}
        self.start()

    # ---- the list -------------------------------------------------------------
    def start(self, clear=True):
        self.n = 8
        self._ink = -1
        self._rgb = (1, 1, 1)
        self._panel = False
        self._k = 0
        self._shape = None
        # The monitor remembers the colours, so they are only sent when new, and all of them now
        # and then in case a picture was lost.
        if clear:
            self._old = None
            if not self.fixed and (self._over[0] or self._over[1] or not self._lists[0]):
                self._old = (self._maps, self._lists, self._new, self._ints)
                self._maps = ({}, {})
                self._lists = ([], [])
                self._ints = (bytearray(48), bytearray(48))
                self._new = [0, 0]
                self._over = [False, False]
                self._colour((0, 0, 0), 0)      # number 0 is black: the background
                self._colour((0, 0, 0), 1)
            self._count += 1
            if self._count & 63 == 0:
                self._new = [0, 0]
        elif self._old is not None:             # keep(): the last picture's colours after all
            self._maps, self._lists, self._new, self._ints = self._old
            self._old = None
        self._put(b"\x03\x00" if clear else b"\x0d")
        self._put(struct.pack("<BH", 2, self.split_at))

    def again(self):
        """A second list for the same picture."""
        self.n = 8
        self._ink = -1

    def _put(self, data):
        n = self.n
        end = n + len(data)
        self.buf[n:end] = data
        self.n = end

    def _need(self, size=0):
        """Room for the next command, and size bytes more."""
        if self.n + size > _FULL:
            if self.on_full is None:
                raise Full()
            self.on_full()

    def finish(self, more=False):
        """Close the list and return what to send."""
        for bank in (0, 1):
            colours = self._lists[bank]
            first = self._new[bank]
            if first < len(colours):
                self._put(bytes((1, bank, first, len(colours) - first)))
                for r, g, b in colours[first:]:
                    self._put(struct.pack("<H", int(r * 31 + 0.5) << 11 | int(g * 63 + 0.5) << 5 | int(b * 31 + 0.5)))
                self._new[bank] = len(colours)
        if more:
            self._put(b"\x0e")
        n = self.n
        struct.pack_into("<HH", self.buf, 4, n - 8, _sum(self.buf, 8, n))
        return memoryview(self.buf)[:n]

    def still(self, name, draw):
        """draw() makes a part that never changes: it is
        packed once, then only copied. Its place and scale must be the same each time."""
        kept = self._still.get(name)
        if kept is not None and kept[1] == (self._lists[0][:kept[2]], self._lists[1][:kept[3]]):
            self._need(len(kept[0]))
            self._put(kept[0])
            self._ink = -1
            return
        self._need(4000)
        self._ink = -1
        n = self.n
        draw()
        self._ink = -1
        if self.n > n:              # (not if it went in two lists)
            a, b = len(self._lists[0]), len(self._lists[1])
            self._still[name] = (bytes(self.buf[n:self.n]), (list(self._lists[0]), list(self._lists[1])), a, b)

    # ---- colours ----------------------------------------------------------------
    @micropython.native
    def rgb(self, *rgb):
        self._rgb = rgb
        self._panel = False
        return self

    def rgba(self, r, g, b, a):
        """No mixing with what is behind: fainter instead, and a see-through black panel is a
        chequered one (fill())."""
        self._panel = a < 1 and r == 0 and g == 0 and b == 0
        self._rgb = (r * a, g * a, b * a)
        return self

    def _colour(self, rgb, bank):
        """The number of a colour not seen before. One very like it does (shades made by sums
        would soon use up all 16), or the nearest if there are no more."""
        colours = self._lists[bank]
        ints = self._ints[bank]
        c = tuple([min(1.0, max(0.0, v)) for v in rgb])
        r, g, b = int(c[0] * 255), int(c[1] * 255), int(c[2] * 255)
        n = len(colours)
        near = _near(ints, n, r, g, b)
        i = near & 15
        if n < 16 and not self.fixed:
            if near >> 4 > (3 * r * r + 6 * g * g + b * b) >> 8 or not n:
                i = n
                colours.append(c)
                ints[n * 3], ints[n * 3 + 1], ints[n * 3 + 2] = r, g, b
        elif not self.fixed and near >> 4 > (3 * r * r + 6 * g * g + b * b) >> 7:
            self._over[bank] = True
        m = self._maps[bank]
        if len(m) > 200:            # shades that never come again
            m.clear()
        m[rgb] = i
        return i

    @micropython.native
    def _pen(self, y):
        """The colour for something whose top is at pixel y."""
        bank = 1 if y >= self.split_at else 0
        i = self._maps[bank].get(self._rgb)
        if i is None:
            i = self._colour(self._rgb, bank)
        if i != self._ink:
            self._ink = i
            n = self.n
            self.buf[n] = 5
            self.buf[n + 1] = i
            self.n = n + 2

    # ---- paths ------------------------------------------------------------------
    def save(self):
        self._saved.append((self.ox, self.oy, self.scale, self._rgb, self.font_size, self.line_width,
                            self.text_align, self.text_baseline))
        return self

    def restore(self):
        if self._saved:
            (self.ox, self.oy, self.scale, self._rgb, self.font_size, self.line_width,
             self.text_align, self.text_baseline) = self._saved.pop()
        return self

    def translate(self, x, y):
        self.ox += x * self.scale
        self.oy += y * self.scale
        return self

    def clip(self, x, y, w, h):
        """Draw only inside this part of the monitor, in its pixels."""
        self._need()
        self._put(struct.pack("<Bhhhh", 4, x, y, x + w, y + h))
        return self

    def no_clip(self):
        return self.clip(0, 0, W, H)

    @micropython.native
    def begin_path(self):
        self._k = 0
        self._shape = None
        return self

    @micropython.native
    def move_to(self, x, y):
        k = self._k
        p = self._path
        if k >= len(p):
            p.extend(p)
        p[k] = int(x * self.scale + self.ox)
        p[k + 1] = int(y * self.scale + self.oy) << 1
        self._k = k + 2
        return self

    @micropython.native
    def line_to(self, x, y):
        k = self._k
        p = self._path
        if k >= len(p):
            p.extend(p)
        p[k] = int(x * self.scale + self.ox)
        p[k + 1] = int(y * self.scale + self.oy) << 1 | (1 if k else 0)
        self._k = k + 2
        return self

    def close_path(self):
        p = self._path
        k = i = self._k
        while i:
            i -= 2
            if not p[i + 1] & 1:        # where this outline started
                if k >= len(p):
                    p.extend(p)
                p[k] = p[i]
                p[k + 1] = p[i + 1] | 1
                self._k = k + 2
                break
        return self

    @micropython.native
    def rectangle(self, x, y, w, h):
        self._shape = (x, y, w, h)
        return self

    def arc(self, x, y, r, a0, a1, d=0):
        self._shape = (x, y, r, a0, a1)
        return self

    @micropython.native
    def fill(self):
        if self.n > _FULL:
            self._need()
        sh = self._shape
        if sh is not None and len(sh) == 4:
            k = self.scale
            x, y, w, h = sh
            x0, y0 = int(x * k + self.ox), int(y * k + self.oy)
            if w and h:
                if self._panel:
                    op = 11
                else:
                    op = 6
                    self._pen(y0)
                self.n = _box(self.buf, self.n, op, x0, y0, int((x + w) * k + self.ox), int((y + h) * k + self.oy))
        elif sh is not None:
            x, y, r, a0, a1 = sh
            if abs(a1 - a0) >= TAU - 0.001:
                k = self.scale
                cy, pr = _lim(self.oy + y * k), _lim(r * k)
                self._pen(cy - pr)
                self._put(struct.pack("<Bhhh", 10, _lim(self.ox + x * k), cy, pr))
            else:
                self.move_to(x, y)
                self._arc(False)
        n = self._k
        if n:
            p = self._path
            i = 0
            while i < n:
                j = i + 2
                while j < n and p[j + 1] & 1:
                    j += 2
                if j - i >= 6:
                    self._poly(i, min(j, i + 128))
                i = j
            self._k = 0
        self._shape = None
        return self

    def _poly(self, i, j):
        self._need()
        p = self._path
        pts = [_lim(p[k] >> 1 if k & 1 else p[k]) for k in range(i, j)]
        self._pen(min(pts[1::2]))
        self._put(struct.pack("<BB%dh" % len(pts), 8, len(pts) // 2, *pts))

    def _arc(self, move=True):
        x, y, r, a0, a1 = self._shape
        n = max(8, min(60, int(abs(r * self.scale * (a1 - a0)) / 6)))
        for i in range(n + 1):
            a = a0 + (a1 - a0) * i / n
            (self.move_to if i == 0 and move else self.line_to)(x + r * math.cos(a), y + r * math.sin(a))

    def stroke(self):
        sh = self._shape
        if sh is not None:
            if len(sh) == 4:
                x, y, w, h = sh
                self.move_to(x, y).line_to(x + w, y).line_to(x + w, y + h).line_to(x, y + h).line_to(x, y)
            else:
                self._arc()
            self._shape = None
        k = self._k
        if k:
            width = max(1, min(8, int(self.line_width * self.scale + 0.5)))
            p = self._path
            i = 0
            while i < k:                # in runs that fit a list: a run is at most 1,000 numbers
                j = min(k, i + 1000)
                self._need(4100)
                self._pen(p[1] >> 1)
                self.n = _lines(self.buf, self.n, memoryview(p)[i:j], j - i, width)
                i = j if j == k else j - 2      # the last point again: where the next starts
            self._k = 0
        return self

    # ---- text: one fixed font, 8 x 16 pixels, up to 4 times as big ----------------
    def _text_scale(self):
        px = self.font_size * self.scale
        return 1 if px < 25 else 2 if px < 41 else 3 if px < 57 else 4

    def text_width(self, s):
        return len(s) * 8 * self._text_scale() / self.scale

    def text(self, s):
        data = bytes([ord(c) if 32 <= ord(c) < 127 else 63 for c in str(s)])[:255]
        big = self._text_scale()
        k = self._k
        x, y = (self._path[k - 2], self._path[k - 1] >> 1) if k else (self.ox, self.oy)
        w = len(data) * 8 * big
        if self.text_align == self.CENTER:
            x -= w / 2
        elif self.text_align == self.RIGHT:
            x -= w
        if self.text_baseline == self.MIDDLE:
            y -= 8 * big
        elif self.text_baseline in ("bottom", "alphabetic"):
            y -= 13 * big
        if data:
            self._need()
            y = _lim(y)
            self._pen(y)
            self._put(struct.pack("<BhhBB", 9, _lim(x), y, big, len(data)))
            self._put(data)
        self._k = 0
        return self


def find_port():
    """The port the HDMI hexpansion is in, or None."""
    try:
        from system.hexpansion.util import get_app_by_vid_pid
        return get_app_by_vid_pid(_VID, _PID).config.port
    except (ImportError, AttributeError):
        return None


class Monitor:
    def __init__(self, port=None, spi_id=1):
        from machine import I2C
        if port is None:
            port = find_port()
            if port is None:
                raise OSError("no HDMI hexpansion found")
        self.port = port
        self._i2c = I2C(port)
        # Ask before writing anything: older firmware may let a write damage its ID data.
        if self._i2c.readfrom_mem(_ADDR, _STATUS, 4, addrsize=16) != b"DRW1":
            raise OSError("the HDMI hexpansion's firmware has no draw mode")
        self._spi = None
        self.sent = 0
        self.ctx = Ctx()
        self.ctx.on_full = self._part
        try:
            self._open(spi_id)
            self._i2c.writeto_mem(_ADDR, _MODE, b"\x02", addrsize=16)
            import time
            time.sleep_ms(120)      # it finishes with the mirror first
        except Exception:
            self.close()
            raise

    def _open(self, spi_id):
        from machine import SPI, Pin
        from system.hexpansion.config import HexpansionConfig
        self._was_mirror = False
        try:
            import display
            display.detach_mirror(self.port)
            self._was_mirror = True
        except Exception as e:
            print("monitor: detach_mirror:", e)
        pins = HexpansionConfig(self.port).pin  # HS_F data, HS_G clock, HS_H chip select
        self._cs = pins[2]
        self._cs.init(Pin.OUT, value=1)
        self._spi = SPI(spi_id, baudrate=_BAUD, polarity=0, phase=0,
                        sck=pins[1], mosi=pins[0], miso=pins[3])

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def _send(self, data):
        self._cs.value(0)
        self._spi.write(data)
        self._cs.value(1)
        self.sent += 1

    def _part(self):
        self._send(self.ctx.finish(more=True))
        self.ctx.again()

    def show(self):
        """Show the picture, and start the next on black."""
        self._send(self.ctx.finish())
        self.ctx.start()

    def keep(self):
        """Start this picture from the last one shown, to change part of it. Call it first."""
        self.ctx.start(clear=False)

    def split(self, y):
        """From line y down, the picture has 16 colours of its own. Applies from the next picture
        or keep()."""
        self.ctx.split_at = max(0, min(H, int(y)))
        self.ctx.start()

    def palette(self, colours, bank=0):
        """Give up to 16 colours by number, each (r, g, b) from 0 to 1. None: chosen as used."""
        c = self.ctx
        c.fixed = colours is not None
        if colours is None:
            c._over = [True, True]
        if colours is not None:
            for b in ((0, 1) if c.split_at >= H else (bank,)):
                c._maps[b].clear()
                c._over[b] = False
                c._lists[b][:] = [tuple(rgb) for rgb in colours[:16]]
                for i, rgb in enumerate(c._lists[b]):
                    for j in (0, 1, 2):
                        c._ints[b][i * 3 + j] = int(min(1.0, max(0.0, rgb[j])) * 255)
                c._new[b] = 0
        c.start()

    def blit(self, buf, x=0, y=0, w=W, h=H):
        """Copy a picture in framebuf.GS4_HMSB format to (x, y)."""
        row = (w + 1) // 2
        view = memoryview(buf)
        ctx = self.ctx
        done = 0
        while done < h:
            rows = min(h - done, (_FULL - 700) // row)
            ctx._need(rows * row)
            ctx._put(struct.pack("<Bhhhh", 12, x, y + done, w, rows))
            ctx._put(view[done * row:(done + rows) * row])
            done += rows

    def status(self):
        """What the hexpansion says: a dict of counts since the monitor was opened."""
        d = struct.unpack("<HHHHHH", self._i2c.readfrom_mem(_ADDR, _STATUS + 4, 12, addrsize=16))
        return dict(zip(("drawn", "refused", "draw_us", "late", "shown", "longest"), d))

    def close(self):
        """Back to the mirror."""
        try:
            self._i2c.writeto_mem(_ADDR, _MODE, b"\x00", addrsize=16)
        except OSError as e:        # unplugged
            print("monitor: close:", e)
        if self._spi is None:
            return
        import time
        time.sleep_ms(150)
        self._spi.deinit()
        self._spi = None
        if self._was_mirror:
            try:
                import display
                display.attach_mirror(port=self.port, driver={"header": b"TDHD", "baudrate": _BAUD}, baudrate=_BAUD)
            except Exception as e:
                print("monitor: attach_mirror:", e)
