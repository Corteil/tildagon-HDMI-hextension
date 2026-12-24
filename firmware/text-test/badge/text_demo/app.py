"""Text Demo: 80 x 30 text on the monitor while the badge keeps its own screen.

Shows how an app uses textmode.py: open it when the app is in use, close it when it is not,
also after an error. Copy ../textmode.py into this folder as well.
"""
import app
from events.input import BUTTON_TYPES, Buttons

from .textmode import AMBER, FULL, GREEN, MONO, RETRO, TextMode

LINE_MS = 200
STYLES = ((FULL, False, MONO), (GREEN, True, RETRO), (AMBER, True, RETRO))


class TextDemo(app.App):
    def __init__(self):
        super().__init__()
        self.buttons = Buttons(self)
        self.screen = None
        self.message = ""
        self.lines = self.wait = self.style = 0

    def _open(self):
        self.lines = self.style = 0
        try:
            self.screen = TextMode()
            self.screen.cursor(0, 29)
            self.message = "Text is on the monitor"
        except Exception as e:
            self.message = str(e)

    def _close(self, message):
        self.message = message
        if self.screen:
            screen, self.screen = self.screen, None
            screen.close()

    def update(self, delta):
        pressed = self.buttons.pressed
        if pressed(BUTTON_TYPES["CANCEL"]):
            self._close("")
            self.minimise()
            return
        try:
            if pressed(BUTTON_TYPES["CONFIRM"]):
                if self.screen:
                    self._close("Back to the mirror")
                else:
                    self._open()
            if self.screen:
                self._run(delta, pressed)
        except Exception as e:
            self._close("Error: {}".format(e))

    def _run(self, delta, pressed):
        if pressed(BUTTON_TYPES["RIGHT"]):
            self.style = (self.style + 1) % len(STYLES)
            self.screen.style(*STYLES[self.style])
        if pressed(BUTTON_TYPES["DOWN"]):
            raise ValueError("made on purpose")
        self.wait -= delta
        if self.wait <= 0:
            self.wait = LINE_MS
            self.lines += 1
            self.screen.print("line {} from the badge ".format(self.lines) + "." * (self.lines % 40),
                              1 + self.lines % 15)

    def draw(self, ctx):
        ctx.save()
        ctx.rgb(0.05, 0.06, 0.10).rectangle(-120, -120, 240, 240).fill()
        ctx.text_align, ctx.text_baseline = ctx.CENTER, ctx.MIDDLE
        ctx.font_size = 24
        ctx.rgb(0.8, 0.85, 1.0).move_to(0, -70).text("Text Demo")
        ctx.font_size = 15
        ctx.rgb(1.0, 0.95, 0.4).move_to(0, -35).text(self.message[:28])
        ctx.rgb(0.9, 0.9, 0.9)
        if self.screen:
            keys = ("lines: %d" % self.lines, "OK: back to the mirror", "Right: next style", "Down: make an error")
        else:
            keys = ("OK: show text", "Cancel: leave")
        for n, line in enumerate(keys):
            ctx.move_to(0, n * 22).text(line)
        ctx.restore()


__app_export__ = TextDemo
