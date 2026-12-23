#!/usr/bin/env python3
"""Record from a video grabber and look for glitches.

    tools/grab.py OUTDIR [--device /dev/video0] [--seconds 10]

Saves first.png, up to six odd frames, and prints counts of:
  blank     almost black frames (lost signal, dropouts)
  changed   frames that differ from the typical picture. Only meaningful while the screen
            is still; the bottom row, where the counters update, is ignored.
--device may also be a video file. Needs ffmpeg and numpy.
"""
import argparse
import os
import subprocess
import sys

import numpy as np

W, H = 640, 480
STATS_ROW = 16     # pixels at the bottom, left out of the comparison
CHANGED = 0.005    # fraction of pixels; the blinking cursor is far below this


def record(device, seconds):
    command = ["ffmpeg", "-v", "error", "-nostdin"]
    if device.startswith("/dev/"):
        command += ["-f", "v4l2", "-video_size", "%dx%d" % (W, H)]
    command += ["-i", device, "-t", str(seconds), "-vf", "scale=%d:%d" % (W, H),
                "-f", "rawvideo", "-pix_fmt", "gray", "-"]
    run = subprocess.Popen(command, stdout=subprocess.PIPE)
    while True:
        data = run.stdout.read(W * H)
        if len(data) < W * H:
            break
        yield np.frombuffer(data, np.uint8).reshape(H, W)
    if run.wait():
        sys.exit("ffmpeg failed (try: v4l2-ctl --list-devices)")


def save(frame, path):
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "gray",
                    "-s", "%dx%d" % (W, H), "-i", "-", "-frames:v", "1", path],
                   input=frame.tobytes(), check=True)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("outdir")
    p.add_argument("--device", default="/dev/video0")
    p.add_argument("--seconds", type=float, default=10)
    a = p.parse_args()
    os.makedirs(a.outdir, exist_ok=True)

    early, typical, total, blank, changed, saved = [], None, 0, 0, 0, 0

    def judge(n, frame):
        nonlocal blank, changed, saved
        is_blank = frame.mean() < 3
        difference = np.abs(frame[:-STATS_ROW].astype(np.int16) - typical[:-STATS_ROW]) > 64
        is_changed = not is_blank and difference.mean() > CHANGED
        blank += is_blank
        changed += is_changed
        if (is_blank or is_changed) and saved < 6:
            save(frame, os.path.join(a.outdir, "odd-%05d.png" % n))
            saved += 1

    for frame in record(a.device, a.seconds):
        if total == 0:
            save(frame, os.path.join(a.outdir, "first.png"))
        total += 1
        if typical is not None:
            judge(total - 1, frame)
            continue
        early.append(frame)
        if len(early) == 31:  # the typical picture: the middle value of the first frames
            typical = np.median(np.stack(early), axis=0).astype(np.int16)
            for n, f in enumerate(early):
                judge(n, f)
    if not total:
        sys.exit("no frames recorded")
    if typical is None:
        typical = np.median(np.stack(early), axis=0).astype(np.int16)
        for n, f in enumerate(early):
            judge(n, f)
    print("frames", total)
    print("frames per second about", round(total / a.seconds))
    print("blank", blank)
    print("changed", changed)


if __name__ == "__main__":
    main()
