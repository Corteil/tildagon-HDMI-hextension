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

W, H = 640, 480
_ADDR, _STATUS, _MODE = 0x50, 0x8020, 0x22
_VID, _PID = 0x1969, 0x4544
_BAUD = 10_000_000
_MAX = 16384            # the firmware's longest list
_ROOM = 520             # the longest single command, bar pictures
TAU = math.pi * 2

try:
    ptr8
except NameError:
    pass
try:
    import micropython
    _viper = micropython.viper
except (ImportError, AttributeError):   # a computer: the tests
    _viper = None


def _sum_py(buf, start, end):
    a = b = 0
    for i in range(start, end):
        a = (a + buf[i]) % 255
        b = (b + a) % 255
    return b << 8 | a


if _viper is not None:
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
    def _line(buf, n: int, ax: int, ay: int, bx: int, by: int):
        p = ptr8(buf)
        p[n] = ax
        p[n + 1] = ax >> 8
        p[n + 2] = ay
        p[n + 3] = ay >> 8
        p[n + 4] = bx
        p[n + 5] = bx >> 8
        p[n + 6] = by
        p[n + 7] = by >> 8
else:
    _sum = _sum_py

    def _line(buf, n, ax, ay, bx, by):
        struct.pack_into("<HHHH", buf, n, ax & 65535, ay & 65535, bx & 65535, by & 65535)


def _lim(v):
    """A whole pixel that fits the 16 bits sent."""
    return -32000 if v < -32000 else 32000 if v > 32000 else int(v + 32768.5) - 32768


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
        self._maps = ({}, {})       # each bank: packed colour -> number
        self._lists = ([], [])      # and the colours, by number
        self._new = [0, 0]          # how many of each the monitor has been sent
        self._last = ([], [])       # the colours of the picture on the screen (keep)
        self.start()

    # ---- the list -------------------------------------------------------------
    def start(self, clear=True):
        self.n = 8
        self._ink = -1
        self._rgb = 0xFFFFFF
        self._pts = []              # outlines: lists of x, y
        self._shape = None
        if not self.fixed:
            for bank in (0, 1):
                self._maps[bank].clear()
                self._lists[bank][:] = []
                self._new[bank] = 0
                if clear:
                    self._colour(0, bank)   # number 0 is black: the background
                else:                       # the monitor still has these
                    for c in self._last[bank]:
                        self._maps[bank][c] = len(self._lists[bank])
                        self._lists[bank].append(c)
                    self._new[bank] = len(self._last[bank])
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

    def _need(self, size=_ROOM):
        if self.n + size + 160 > _MAX:      # 160: room to end with (finish)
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
                for c in colours[first:]:
                    self._put(struct.pack("<H", (c >> 8 & 0xF800) | (c >> 5 & 0x7E0) | (c >> 3 & 31)))
                self._new[bank] = len(colours)
        if more:
            self._put(b"\x0e")
        else:
            for bank in (0, 1):
                self._last[bank][:] = self._lists[bank]
        n = self.n
        struct.pack_into("<HH", self.buf, 4, n - 8, _sum(self.buf, 8, n))
        return memoryview(self.buf)[:n]

    # ---- colours ----------------------------------------------------------------
    def rgb(self, r, g, b):
        self._rgb = (int(r * 255 + 0.5) & 255) << 16 | (int(g * 255 + 0.5) & 255) << 8 | (int(b * 255 + 0.5) & 255)
        return self

    def rgba(self, r, g, b, a):
        """No mixing with what is behind: fainter instead, and a see-through black panel is a
        chequered one (fill())."""
        self._dim = r == 0 and g == 0 and b == 0 and a < 1
        if self._dim:
            self._rgb = -1
            return self
        return self.rgb(r * a, g * a, b * a)

    def _colour(self, rgb, bank):
        i = self._maps[bank].get(rgb)
        if i is None:
            colours = self._lists[bank]
            if len(colours) < 16 and not self.fixed:
                i = len(colours)
                colours.append(rgb)
            else:
                best = 1 << 30
                i = 0
                r, g, b = rgb >> 16, rgb >> 8 & 255, rgb & 255
                for k, c in enumerate(colours):
                    dr, dg, db = (c >> 16) - r, (c >> 8 & 255) - g, (c & 255) - b
                    d = 3 * dr * dr + 6 * dg * dg + db * db
                    if d < best:
                        best, i = d, k
            self._maps[bank][rgb] = i
        return i

    def _pen(self, y):
        """The colour for something whose top is at pixel y."""
        rgb = self._rgb if self._rgb >= 0 else 0
        i = self._colour(rgb, 1 if y >= self.split_at else 0)
        if i != self._ink:
            self._ink = i
            self.buf[self.n] = 5
            self.buf[self.n + 1] = i
            self.n += 2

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

    def begin_path(self):
        self._pts = []
        self._shape = None
        return self

    def move_to(self, x, y):
        self._pts.append([x, y])
        return self

    def line_to(self, x, y):
        if not self._pts:
            return self.move_to(x, y)
        p = self._pts[-1]
        p.append(x)
        p.append(y)
        return self

    def close_path(self):
        if self._pts:
            p = self._pts[-1]
            p.append(p[0])
            p.append(p[1])
        return self

    def rectangle(self, x, y, w, h):
        self._shape = (0, x, y, w, h)
        return self

    def arc(self, x, y, r, a0, a1, d=0):
        self._shape = (1, x, y, r, a0, a1)
        return self

    def _done(self):
        self._pts = []
        self._shape = None
        return self

    def fill(self):
        self._need()
        k, ox, oy = self.scale, self.ox, self.oy
        sh = self._shape
        if sh is not None and sh[0] == 0:
            _, x, y, w, h = sh
            x0, y0, x1, y1 = _lim(ox + x * k), _lim(oy + y * k), _lim(ox + (x + w) * k), _lim(oy + (y + h) * k)
            if x1 < x0:
                x0, x1 = x1, x0
            if y1 < y0:
                y0, y1 = y1, y0
            if x1 == x0 and w:          # thin things still show
                x1 += 1
            if y1 == y0 and h:
                y1 += 1
            if self._rgb < 0:
                op = 11
            else:
                op = 6
                self._pen(y0)
            self.buf[self.n] = op
            _line(self.buf, self.n + 1, x0, y0, min(32000, x1 - x0), min(32000, y1 - y0))
            self.n += 9
        elif sh is not None:
            _, x, y, r, a0, a1 = sh
            if abs(a1 - a0) >= TAU - 0.001:
                cy, pr = _lim(oy + y * k), _lim(r * k)
                self._pen(cy - pr)
                self._put(struct.pack("<Bhhh", 10, _lim(ox + x * k), cy, pr))
            else:
                self._poly([x, y] + self._arc_points())
        for p in self._pts:
            if len(p) >= 6:
                self._poly(p)
        return self._done()

    def _poly(self, p):
        self._need()
        k, ox, oy = self.scale, self.ox, self.oy
        n = min(64, len(p) // 2)
        pts = [_lim((oy if i & 1 else ox) + p[i] * k) for i in range(n * 2)]
        self._pen(min(pts[1::2]))
        self._put(struct.pack("<BB%dh" % (n * 2), 8, n, *pts))

    def _arc_points(self):
        _, x, y, r, a0, a1 = self._shape
        n = max(8, min(60, int(abs(r * self.scale * (a1 - a0)) / 6)))
        out = []
        for i in range(n + 1):
            a = a0 + (a1 - a0) * i / n
            out.append(x + r * math.cos(a))
            out.append(y + r * math.sin(a))
        return out

    def stroke(self):
        sh = self._shape
        if sh is not None and sh[0] == 0:
            _, x, y, w, h = sh
            self._pts.append([x, y, x + w, y, x + w, y + h, x, y + h, x, y])
        elif sh is not None:
            self._pts.append(self._arc_points())
        k, ox, oy = self.scale, self.ox + 32768.5, self.oy + 32768.5
        width = max(1, min(8, int(self.line_width * k + 0.5)))
        self._need()
        self._pen(oy - 32768 if not self._pts else _lim(self.oy + self._pts[0][1] * k))
        buf = self.buf
        at = n = 0          # where this run's count is, and how many lines it has
        for p in self._pts:
            m = len(p)
            if m < 4:
                continue
            ax, ay = _lim(self.ox + p[0] * k), _lim(self.oy + p[1] * k)
            for i in range(2, m, 2):
                bx, by = _lim(self.ox + p[i] * k), _lim(self.oy + p[i + 1] * k)
                if n == 0 or n == 60:
                    if n:
                        buf[at] = n
                    before = self.n
                    self._need()
                    if self.n < before:     # a new list: the pen again
                        self._pen(ay)
                    j = self.n
                    buf[j] = 7
                    buf[j + 1] = width
                    at = j + 2
                    self.n = j + 3
                    n = 0
                j = self.n
                _line(buf, j, ax, ay, bx, by)
                self.n = j + 8
                n += 1
                ax, ay = bx, by
        if n:
            buf[at] = n
        return self._done()

    # ---- text: one fixed font, 8 x 16 pixels, up to 4 times as big ----------------
    def _text_scale(self):
        px = self.font_size * self.scale
        return 1 if px < 25 else 2 if px < 41 else 3 if px < 57 else 4

    def text_width(self, s):
        return len(s) * 8 * self._text_scale() / self.scale

    def text(self, s):
        data = bytes([ord(c) if 32 <= ord(c) < 127 else 63 for c in str(s)])[:255]
        p = self._pts[-1] if self._pts else (0, 0)
        big = self._text_scale()
        x, y = self.ox + p[-2] * self.scale, self.oy + p[-1] * self.scale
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
        return self._done()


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
        if colours is not None:
            for b in ((0, 1) if c.split_at >= H else (bank,)):
                c._maps[b].clear()
                c._lists[b][:] = [int(r * 255) << 16 | int(g * 255) << 8 | int(bl * 255) for r, g, bl in colours[:16]]
                c._new[b] = 0
        c.start()

    def blit(self, buf, x=0, y=0, w=W, h=H):
        """Copy a picture in framebuf.GS4_HMSB format to (x, y)."""
        row = (w + 1) // 2
        view = memoryview(buf)
        ctx = self.ctx
        done = 0
        while done < h:
            rows = min(h - done, (_MAX - 400) // row)
            ctx._need(9 + rows * row)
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
