#!/usr/bin/env python3
"""Compress photos for the picture test: 640x480 in the format of ../../common/picture.h.

    tools/make_picture.py PHOTO [PHOTO ...]      writes src/photos.h (not kept in git)

Needs Pillow and numpy. Each photo is cropped to 4:3.
"""
import os
import sys

import numpy as np
from PIL import Image, ImageOps

W, H = 640, 480
MOST = np.array([31, 63, 31])


def colours(a, b):
    """The four colours of each block, as the firmware works them out. a, b: whole numbers, 5 6 5 bits."""
    c = (11 * a + 5 * b + 8) >> 4
    return np.stack([a, b, c, a + b - c], 1)


def compress(photo):
    """The blocks as (a, b, pick) arrays."""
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


def expand(blocks):
    """The picture as RGB565 numbers, worked out here to check the firmware's code with."""
    a, b, pick = (x.astype(int) for x in blocks)

    def split(c):
        return np.stack([c >> 11, c >> 5 & 63, c & 31], 1)
    four = colours(split(a), split(b))
    out = four[np.arange(len(a))[:, None], pick[:, None] >> np.arange(0, 32, 2) & 3]
    out = out[..., 0] << 11 | out[..., 1] << 5 | out[..., 2]
    return out.reshape(H // 4, W // 4, 4, 4).transpose(0, 2, 1, 3).reshape(H, W)


def load(path):
    return ImageOps.fit(Image.open(path).convert("RGB"), (W, H), Image.LANCZOS)


def raw(blocks):
    out = np.zeros(len(blocks[0]), dtype=[("a", "<u2"), ("b", "<u2"), ("pick", "<u4")])
    out["a"], out["b"], out["pick"] = blocks
    return out.tobytes()


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    with open(here + "/src/photos.h", "w") as f:
        f.write("// Made by tools/make_picture.py\n#define PHOTOS %d\n" % (len(sys.argv) - 1))
        f.write("static const uint32_t photos[PHOTOS][%d] = {\n" % (W * H // 32 * 4))
        for p in sys.argv[1:]:
            words = np.frombuffer(raw(compress(load(p))), "<u4")
            f.write("{" + ",".join("0x%x" % w for w in words) + "},\n")
        f.write("};\n")
    print("wrote src/photos.h:", len(sys.argv) - 1, "photos")
