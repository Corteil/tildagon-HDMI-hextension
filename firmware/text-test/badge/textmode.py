"""Write text on the monitor through the HDMI hexpansion's text mode, 80 x 30.

    from textmode import TextMode

    with TextMode() as screen:             # the monitor changes from the mirror to text
        screen.write(2, 1, "Hello", 0x0A)  # colour: high nibble background, low foreground
        screen.print("adds a line at the bottom, scrolling")
                                           # back to the mirror, also after an error

Without "with", call close() yourself: until then, or a reset, the monitor stays on text.
An app that runs from the menu opens it when it starts and closes it when it stops.
It needs the mirror firmware pico2-v7 or newer. The screen mirror can stay attached.

It also works with the text-test firmware, which only does text. There, bus="spi" is faster
when the whole screen changes at once: it keeps the changes until show(), which sends the
whole screen, and it detaches the mirror and takes its pins until close().
"""
from machine import I2C

COLS, ROWS = 80, 30
FULL, GREEN, AMBER, WHITE = 0, 1, 2, 3  # colour styles
MONO, RETRO = 0, 1                      # fonts

_ADDR, _STATUS, _COMMAND = 0x50, 0x8000, 0x8010
_MODE = 0x22  # 0 mirror, 1 text; reads 0xFF on firmware that only does text
_VID, _PID = 0x1969, 0x4544
_CLEAR, _TEXT, _CELLS, _CURSOR, _SCROLL, _STYLE = 1, 2, 3, 4, 5, 6
_BAUD = 10_000_000


def _encode(text):
    """Characters the font has; anything else becomes '?'."""
    return bytes(ord(c) if 32 <= ord(c) < 127 else 63 for c in text)


def find_port():
    """The port the HDMI hexpansion is in, or None."""
    try:
        from system.hexpansion.util import get_app_by_vid_pid
        return get_app_by_vid_pid(_VID, _PID).config.port
    except (ImportError, AttributeError):  # older badge firmware, or not plugged in
        return None


class TextMode:
    def __init__(self, port=None, bus="i2c", spi_id=1, bottom=None):
        """port: found by itself if left out. bottom: the last row print() uses, normally the
        last on the screen. The text-test firmware shows its own figures there, so it is left
        free with that."""
        if bus not in ("i2c", "spi"):
            raise ValueError('bus must be "i2c" or "spi"')
        if port is None:
            port = find_port()
            if port is None:
                raise OSError("no HDMI hexpansion found")
        self.port, self.bus = port, bus
        self._i2c = I2C(port)
        # Ask before writing anything: the mirror firmware would let a write damage its ID data.
        if self._i2c.readfrom_mem(_ADDR, _STATUS, 4, addrsize=16) != b"TXT1":
            raise OSError("no text mode firmware on port {}".format(port))
        # Can this firmware mirror as well?
        self._switches = self._i2c.readfrom_mem(_ADDR, _MODE, 1, addrsize=16)[0] in (0, 1)
        if self._switches and bus == "spi":
            raise ValueError("this firmware takes text over I2C only")
        self.bottom = bottom if bottom is not None else ROWS - (1 if self._switches else 2)
        self._cells = bytearray(b" \x07" * (COLS * ROWS))
        self._cursor = (0, 0, False)
        self._style = (FULL, False, MONO)
        self._spi = None
        if bus == "spi":
            self._open_spi(spi_id)
        self.style()
        self.cursor(0, 0, False)
        self.clear()
        self._show_text(True)  # last, so that an earlier app's text never shows

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def _show_text(self, on):
        if self._switches:
            self._i2c.writeto_mem(_ADDR, _MODE, bytes((1 if on else 0,)), addrsize=16)

    def _open_spi(self, spi_id):
        from machine import SPI, Pin
        from system.hexpansion.config import HexpansionConfig

        try:
            import display
            display.detach_mirror(self.port)
        except Exception as e:
            print("textmode: detach_mirror:", e)
        pins = HexpansionConfig(self.port).pin  # HS_F data, HS_G clock, HS_H chip select
        self._cs = pins[2]
        self._cs.init(Pin.OUT, value=1)
        # miso is named too, or MicroPython may claim a default pin. Nothing drives HS_I.
        self._spi = SPI(spi_id, baudrate=_BAUD, polarity=0, phase=0,
                        sck=pins[1], mosi=pins[0], miso=pins[3])

    def _send(self, *values, data=b""):
        if self.bus == "i2c":
            self._i2c.writeto_mem(_ADDR, _COMMAND, bytes(values) + data, addrsize=16)

    def clear(self, colour=0x07):
        self._cells[:] = bytes((32, colour)) * (COLS * ROWS)
        self._send(_CLEAR, colour)

    def write(self, col, row, text, colour=0x07):
        """Text from (col, row). What runs past the right edge is cut off."""
        if not (0 <= col < COLS and 0 <= row < ROWS):
            return
        data = _encode(text[:COLS - col])
        at = (row * COLS + col) * 2
        for i, char in enumerate(data):
            self._cells[at + i * 2] = char
            self._cells[at + i * 2 + 1] = colour
        if data:
            self._send(_TEXT, col, row, colour, data=data)

    def cells(self, col, row, data):
        """Characters in many colours in one go: a character byte, then a colour byte, for
        each. What runs past the right edge is cut off."""
        if not (0 <= col < COLS and 0 <= row < ROWS):
            return
        data = data[:(COLS - col) * 2]
        at = (row * COLS + col) * 2
        self._cells[at:at + len(data)] = data
        if data:
            self._send(_CELLS, col, row, data=data)

    def scroll(self, lines=1, top=0, bottom=ROWS - 1, colour=0x07, text=""):
        """Move rows top..bottom up by lines (down if negative), blanking what is left.
        text goes on the new row at the edge, and appears together with the move."""
        if not (0 <= top <= bottom < ROWS) or not lines:
            return
        height = bottom - top + 1
        lines = max(-height, min(height, lines))
        start, end, shift = top * COLS * 2, (bottom + 1) * COLS * 2, abs(lines) * COLS * 2
        blank = bytes((32, colour)) * (shift // 2)
        if lines > 0:
            self._cells[start:end] = self._cells[start + shift:end] + blank
        else:
            self._cells[start:end] = blank + self._cells[start:end - shift]
        data = _encode(text[:COLS])
        at = (bottom if lines > 0 else top) * COLS * 2
        for i, char in enumerate(data):
            self._cells[at + i * 2] = char
        self._send(_SCROLL, top, bottom, lines & 0xFF, colour, data=data)

    def print(self, text="", colour=0x07):
        """Add lines at the bottom, scrolling the screen up and wrapping long ones."""
        for line in str(text).split("\n"):
            for start in range(0, max(len(line), 1), COLS):
                self.scroll(1, 0, self.bottom, colour, line[start:start + COLS])

    def cursor(self, col, row, visible=True):
        col, row = max(0, min(COLS - 1, col)), max(0, min(ROWS - 1, row))
        self._cursor = (col, row, visible)
        self._send(_CURSOR, col, row, 1 if visible else 0)

    def style(self, colours=FULL, scanlines=False, font=MONO):
        self._style = (colours, scanlines, font)
        self._send(_STYLE, colours, 1 if scanlines else 0, font)

    def show(self):
        """Make the changes visible. Only SPI needs it, but it is safe on both."""
        if self._spi is None:
            return
        col, row, visible = self._cursor
        colours, scanlines, font = self._style
        flags = (1 if visible else 0) | colours << 1 | (8 if scanlines else 0) | font << 4
        self._cs.value(0)
        self._spi.write(b"TDHT" + bytes((flags, col, row)) + self._cells)
        self._cs.value(1)

    def close(self, reattach=True):
        """Go back to the mirror. With SPI: give the pins back, and by default reattach it."""
        try:
            self._show_text(False)
        except OSError as e:  # unplugged: nothing left to switch
            print("textmode: close:", e)
        if self._spi is None:
            return
        self._spi.deinit()
        self._spi = None
        if reattach:
            try:
                import display
                driver = {"header": b"TDHD", "baudrate": _BAUD}
                display.attach_mirror(port=self.port, driver=driver, baudrate=_BAUD)
            except Exception as e:
                print("textmode: attach_mirror:", e)
