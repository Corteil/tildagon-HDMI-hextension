#!/usr/bin/env python3
"""Read text-test's counters from a running Pico over SWD, without stopping it.

    tools/read_stats.py build/text_test.elf

Needs a CMSIS-DAP probe (Raspberry Pi Debug Probe), openocd and arm-none-eabi-nm.
The .elf must be the one that was flashed.
"""
import re
import subprocess
import sys

COUNTERS = {  # symbol: bytes
    "worst_cycles": 4, "late_lines": 4, "frames": 4,
    "proto_done": 2, "proto_dropped": 2, "proto_spi_frames": 2,
}


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    address = {}
    for line in subprocess.check_output(["arm-none-eabi-nm", sys.argv[1]], text=True).splitlines():
        part = line.split()
        if len(part) == 3 and part[2] in COUNTERS:
            address[part[2]] = int(part[0], 16)
    missing = sorted(set(COUNTERS) - set(address))
    if missing:
        sys.exit("not in this .elf: " + ", ".join(missing))

    command = ["openocd", "-f", "interface/cmsis-dap.cfg", "-f", "target/rp2350.cfg",
               "-c", "adapter speed 5000", "-c", "init"]
    for name, size in COUNTERS.items():
        read = "mdw" if size == 4 else "mdh"
        # prints: name=0xADDRESS: VALUE
        command += ["-c", 'echo "%s=[capture {%s 0x%08x}]"' % (name, read, address[name])]
    command += ["-c", "exit"]
    run = subprocess.run(command, capture_output=True, text=True)
    values = dict(re.findall(r"(\w+)=0x[0-9a-f]+: ([0-9a-f]+)", run.stdout + run.stderr))
    if set(values) != set(COUNTERS):
        sys.exit("could not read the Pico:\n" + run.stderr)
    for name in COUNTERS:
        print(name, int(values[name], 16))


if __name__ == "__main__":
    main()
