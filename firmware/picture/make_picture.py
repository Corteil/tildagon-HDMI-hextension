#!/usr/bin/env python3
"""Compress photos for the HDMI hexpansion's picture mode: 640x480, 153,844 bytes each.

    make_picture.py PHOTO [PHOTO ...] [--out FOLDER] [--fill]     writes PHOTO.tdp for each
    make_picture.py PHOTO [PHOTO ...] --header FILE               for ../picture-test

The whole photo is shown, with black sides if it isn't 4:3; --fill crops it to fill the screen.
Needs Pillow and numpy.

A .tdp file: "TDP1", then for each of the 120 rows of blocks, from the top: u16 Fletcher-16 of its
blocks, and 160 blocks of 8 bytes (../common/picture.h). Little endian.
"""
import argparse
import os

import numpy as np
from PIL import Image, ImageOps

W, H = 640, 480
MOST = np.array([31, 63, 31])


def colours(a, b):
    """The four colours of each block, as the firmware works them out. a, b: whole numbers, 5 6 5 bits."""
    c = (11 * a + 5 * b + 8) >> 4
    return np.stack([a, b, c, a + b - c], 1)


def nearest(photo):
    """The blocks as (a, b, pick) arrays, each on its own as near as it can be. Skies show bands."""
    px = np.asarray(photo, float) / 255 * MOST
    b = px.reshape(H // 4, 4, W // 4, 4, 3).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 3)
    # errors are weighed as 8-bit steps, or green would count double
    scale = 255 / MOST
    mean = b.mean(1, keepdims=True)
    d = (b - mean) * scale
    axis = np.linalg.eigh(np.einsum("nij,nik->njk", d, d))[1][:, :, 2]
    t = np.einsum("nij,nj->ni", d, axis)
    e0 = mean[:, 0] + axis * t.max(1)[:, None] / scale
    e1 = mean[:, 0] + axis * t.min(1)[:, None] / scale
    weight = np.array([1, 0, 11 / 16, 5 / 16])
    best = None
    for _ in range(6):
        i0 = np.clip(np.round(e0), 0, MOST).astype(int)
        i1 = np.clip(np.round(e1), 0, MOST).astype(int)
        err = (((b[:, :, None] - colours(i0, i1)[:, None]) * scale) ** 2).sum(-1)
        pick = err.argmin(-1)
        err = err.min(-1).sum(-1)
        if best is None:
            best = [err, i0, i1, pick]
        else:
            better = err < best[0]
            for i, new in enumerate((err, i0, i1, pick)):
                best[i] = np.where(better.reshape(-1, *[1] * (new.ndim - 1)), new, best[i])
        w = weight[pick]                    # the best two colours for these picks: least squares
        aa, ab, bb = (w * w).sum(1), (w * (1 - w)).sum(1), ((1 - w) ** 2).sum(1)
        x, y = np.einsum("ni,nij->nj", w, b), np.einsum("ni,nij->nj", 1 - w, b)
        det = aa * bb - ab * ab
        ok = np.abs(det) > 1e-6
        div = np.where(ok, det, 1)[:, None]
        e0 = np.where(ok[:, None], (bb[:, None] * x - ab[:, None] * y) / div, e0)
        e1 = np.where(ok[:, None], (aa[:, None] * y - ab[:, None] * x) / div, e1)
    _, i0, i1, pick = best

    def pack(c):
        return c[:, 0] << 11 | c[:, 1] << 5 | c[:, 2]
    return pack(i0), pack(i1), (pick.astype(np.uint64) << np.arange(0, 32, 2, dtype=np.uint64)).sum(1)


def compress(photo):
    """The blocks as (a, b, pick) arrays, with neighbouring shades mixed so that skies stay smooth."""
    px = np.asarray(photo, float) / 255 * MOST
    b = px.reshape(H // 4, 4, W // 4, 4, 3).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 3)
    ends = []
    for c in nearest(photo)[:2]:
        c = np.asarray(c).astype(int)
        ends.append(np.stack([c >> 11, c >> 5 & 63, c & 31], 1))
    # A smooth block gets the whole numbers either side of its shades. Which of its two colours has
    # the higher red, green or blue is by chance, so blocks side by side can make any shade between.
    low, high = b.min(1), b.max(1)
    smooth = ((high - low) * 255 / MOST).max(1) < 20
    down = np.floor(low + 1e-6).astype(int)
    up = np.minimum(np.maximum(np.ceil(high - 1e-6).astype(int), down + 1), MOST)
    down = np.minimum(down, up - 1)
    swap = np.random.default_rng(1).integers(0, 2, (len(b), 3)).astype(bool)
    e0 = np.where(smooth[:, None], np.where(swap, down, up), ends[0])
    e1 = np.where(smooth[:, None], np.where(swap, up, down), ends[1])

    # Pick each pixel's colour, handing what is left over to its neighbours (Floyd-Steinberg)
    four = (colours(e0, e1).reshape(H // 4, W // 4, 4, 3) * (255 / MOST)).tolist()
    image = (px * 255 / MOST).tolist()
    pick = np.zeros((H, W), int)
    most = 12.0             # a sharp edge would hand on more, and smear
    below = [[0.0] * 3 for _ in range(W + 2)]
    for y in range(H):
        here, below = below, [[0.0] * 3 for _ in range(W + 2)]
        left = (0.0, 0.0, 0.0)
        for x in range(W):
            want = [v + max(-most, min(most, l + h)) for v, l, h in zip(image[y][x], left, here[x + 1])]
            best = 1e9
            for i, c in enumerate(four[y >> 2][x >> 2]):
                r, g, bl = want[0] - c[0], want[1] - c[1], want[2] - c[2]
                err = .30 * r * r + .55 * g * g + .15 * bl * bl
                if err < best:
                    best, over = err, (r, g, bl)
                    pick[y, x] = i
            left = [v * 7 / 16 for v in over]
            for at, part in ((x, 3 / 16), (x + 1, 5 / 16), (x + 2, 1 / 16)):
                for i in range(3):
                    below[at][i] += over[i] * part
    pick = pick.reshape(H // 4, 4, W // 4, 4).transpose(0, 2, 1, 3).reshape(-1, 16)

    def pack(c):
        return c[:, 0] << 11 | c[:, 1] << 5 | c[:, 2]
    return pack(e0), pack(e1), (pick.astype(np.uint64) << np.arange(0, 32, 2, dtype=np.uint64)).sum(1)


def expand(blocks):
    """The picture as RGB565 numbers, worked out here to check the firmware's code with."""
    a, b, pick = (x.astype(int) for x in blocks)

    def split(c):
        return np.stack([c >> 11, c >> 5 & 63, c & 31], 1)
    four = colours(split(a), split(b))
    out = four[np.arange(len(a))[:, None], pick[:, None] >> np.arange(0, 32, 2) & 3]
    out = out[..., 0] << 11 | out[..., 1] << 5 | out[..., 2]
    return out.reshape(H // 4, W // 4, 4, 4).transpose(0, 2, 1, 3).reshape(H, W)


def load(path, fill=True):
    photo = ImageOps.exif_transpose(Image.open(path)).convert("RGB")
    if fill:
        return ImageOps.fit(photo, (W, H), Image.LANCZOS)
    return ImageOps.pad(photo, (W, H), Image.LANCZOS)


def raw(blocks):
    out = np.zeros(len(blocks[0]), dtype=[("a", "<u2"), ("b", "<u2"), ("pick", "<u4")])
    out["a"], out["b"], out["pick"] = blocks
    return out.tobytes()


def fletcher(data):
    a = b = 0
    for x in data:
        a = (a + x) % 255
        b = (b + a) % 255
    return b << 8 | a


def tdp(blocks):
    data = raw(blocks)
    rows = [data[i:i + W * 2] for i in range(0, len(data), W * 2)]
    return b"TDP1" + b"".join(fletcher(r).to_bytes(2, "little") + r for r in rows)


def header(photos):
    out = ["// Made by ../picture/make_picture.py", "#define PHOTOS %d" % len(photos),
           "static const uint32_t photos[PHOTOS][%d] = {" % (W * H // 8)]
    for blocks in photos:
        out.append("{" + ",".join("0x%x" % w for w in np.frombuffer(raw(blocks), "<u4")) + "},")
    return "\n".join(out + ["};", ""])


def main():
    ask = argparse.ArgumentParser(usage=__doc__)
    ask.add_argument("photos", nargs="+")
    ask.add_argument("--out")
    ask.add_argument("--fill", action="store_true")
    ask.add_argument("--header")
    a = ask.parse_args()
    if a.header:
        with open(a.header, "w") as f:
            f.write(header([compress(load(p)) for p in a.photos]))
        return
    for p in a.photos:
        name = os.path.splitext(os.path.basename(p))[0] + ".tdp"
        path = os.path.join(a.out or os.path.dirname(p), name)
        with open(path, "wb") as f:
            f.write(tdp(compress(load(p, a.fill))))
        print(path)


if __name__ == "__main__":
    main()
