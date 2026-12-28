"""Show a compressed photo on the HDMI hexpansion's monitor, 640 x 480 in full colour.

    from showpic import Picture

    with Picture() as screen:                  # the monitor changes from the mirror to this
        screen.show("/sdcard/photo.tdp")       # made by make_picture.py on a computer
        time.sleep(10)
                                               # back to the mirror here, also after an error

While it is open the mirror is detached and its SPI pins are used, so nothing else can use that SPI.
It needs picture mode in the hexpansion's firmware.
"""
import time

ROWS, ROW_BYTES = 120, 1280
_ADDR, _STATUS, _MODE = 0x50, 0x8040, 0x22
_VID, _PID = 0x1969, 0x4544
_BAUD = 10_000_000


def find_port():
    """The port the HDMI hexpansion is in, or None."""
    from system.hexpansion.util import get_slots_by_vid_pid
    ports = get_slots_by_vid_pid(_VID, _PID)
    return ports[0] if ports else None


class Picture:
    def __init__(self, port=None, spi_id=1):
        from machine import I2C
        if port is None:
            port = find_port()
            if port is None:
                raise OSError("no HDMI hexpansion found")
        self.port = port
        self._i2c = I2C(port)
        self._spi = None
        self._number = 0
        self.resent = 0         # strips the last picture needed again
        if self._read()[:4] != b"PIC1":
            raise OSError("the HDMI hexpansion's firmware has no picture mode")
        self._packet = bytearray(8 + ROW_BYTES)
        self._packet[:4] = b"TDHP"
        try:
            self._open(spi_id)
            self._i2c.writeto_mem(_ADDR, _MODE, b"\x03", addrsize=16)
            for _ in range(50):
                time.sleep_ms(10)
                if self._read()[5]:
                    break
            else:
                raise OSError("picture mode did not start")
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
            print("showpic: detach_mirror:", e)
        pins = HexpansionConfig(self.port).pin  # HS_F data, HS_G clock, HS_H chip select
        self._cs = pins[2]
        self._cs.init(Pin.OUT, value=1)
        self._spi = SPI(spi_id, baudrate=_BAUD, polarity=0, phase=0,
                        sck=pins[1], mosi=pins[0], miso=pins[3])

    def _read(self):
        return self._i2c.readfrom_mem(_ADDR, _STATUS, 32, addrsize=16)

    def status(self):
        s = self._read()
        two = lambda at: s[at] | s[at + 1] << 8
        return {"number": s[4], "refused": two(22), "late": two(24), "worst": two(26), "taken": two(28)}

    def _missing(self):
        s = self._read()
        if s[4] != self._number:
            return list(range(ROWS))
        return [r for r in range(ROWS) if not s[6 + r // 8] >> (r & 7) & 1]

    def _row(self, f, row):
        p = self._packet
        f.seek(4 + row * (2 + ROW_BYTES))
        f.readinto(self._sum)
        if f.readinto(self._data) != ROW_BYTES:
            raise OSError("the picture file is too short")
        check = (self._sum[0] | self._sum[1] << 8) + (row << 8) + self._number
        p[4], p[5], p[6], p[7] = row, self._number, check & 255, check >> 8 & 255
        self._cs.value(0)
        self._spi.write(p)
        self._cs.value(1)

    def show(self, path):
        """Show a .tdp file. Strips that did not arrive whole are sent again."""
        self._sum = bytearray(2)
        self._data = memoryview(self._packet)[8:]
        self._number = self._number % 255 + 1
        self.resent = 0
        with open(path, "rb") as f:
            if f.read(4) != b"TDP1":
                raise OSError("not a picture for the monitor")
            rows = range(ROWS)
            for _ in range(5):
                for row in rows:
                    self._row(f, row)
                time.sleep_ms(5)            # the last strip is still being unpacked
                rows = self._missing()
                if not rows:
                    return
                self.resent += len(rows)
        raise OSError("%d strips did not arrive" % len(rows))

    def close(self):
        """Back to the mirror."""
        try:
            self._i2c.writeto_mem(_ADDR, _MODE, b"\x00", addrsize=16)
        except Exception as e:
            print("showpic:", e)
        if self._spi is None:
            return
        time.sleep_ms(150)
        self._spi.deinit()
        self._spi = None
        if self._was_mirror:
            try:
                import display
                display.attach_mirror(port=self.port, driver={"header": b"TDHD", "baudrate": _BAUD}, baudrate=_BAUD)
            except Exception as e:
                print("showpic: attach_mirror:", e)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()
