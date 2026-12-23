# A short demo of textmode.py, over both buses. Copy the module to the badge first:
#   mpremote cp badge/textmode.py :textmode.py
#   mpremote run badge/textmode_demo.py
import time

import textmode

PORT = 4

for bus in ("i2c", "spi"):
    start = time.ticks_ms()
    screen = textmode.TextMode(PORT, bus=bus)
    screen.write(2, 1, "textmode.py over " + bus.upper(), 0x0F)
    screen.show()
    for n in range(1, 41):
        screen.print("  line {} of 40".format(n), 0x0A)
        screen.show()
    screen.cursor(2, 28)
    screen.show()
    print("{}: {} ms".format(bus, time.ticks_diff(time.ticks_ms(), start)))
    screen.close(reattach=False)  # the test firmware has no mirror to go back to
    time.sleep_ms(3000)
