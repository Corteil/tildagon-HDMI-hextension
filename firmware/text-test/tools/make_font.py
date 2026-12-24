#!/usr/bin/env python3
"""Make ../common/font8x16.h from two fonts, characters 32-126:

  Spleen 8x16 (BSD 2-clause, see LICENSE-Spleen)   github.com/fcambus/spleen
  Unscii 8x8 (public domain), each row doubled     github.com/viznut/unscii

    tools/make_font.py spleen-8x16.bdf unscii-8.hex > ../common/font8x16.h
"""
import sys


def bdf(path):
    glyphs, code, rows, inside = {}, None, [], False
    for line in open(path, encoding="latin-1"):
        word = line.split()
        if word[:1] == ["ENCODING"]:
            code = int(word[1])
        elif word[:1] == ["BITMAP"]:
            rows, inside = [], True
        elif word[:1] == ["ENDCHAR"]:
            glyphs[code], inside = rows, False
        elif word[:1] == ["BBX"]:
            assert word[1:3] == ["8", "16"], "expected 8x16 glyphs"
        elif inside:
            rows.append(int(word[0], 16))
    return glyphs


def hex8(path):
    glyphs = {}
    for line in open(path):
        code, data = line.strip().split(":")
        if len(data) == 16:  # 8x8
            glyphs[int(code, 16)] = [b for b in bytes.fromhex(data) for _ in range(2)]
    return glyphs


fonts = [bdf(sys.argv[1]), hex8(sys.argv[2])]
print("// Characters 32-126 of Spleen 8x16 (font 0; Copyright (c) 2018-2026, Frederic Cambus,")
print("// BSD 2-clause, see LICENSE-Spleen) and of Unscii 8x8 by viznut with each row doubled")
print("// (font 1; public domain). Made by tools/make_font.py.")
print("#define FONT_FIRST 32\n#define FONT_LAST 126\n#define FONT_COUNT 2\n")
print("static const uint8_t FONT_RAM font8x16[FONT_COUNT][FONT_LAST - FONT_FIRST + 1][16] = {")
for glyphs in fonts:
    print("{")
    for c in range(32, 127):
        assert len(glyphs[c]) == 16
        print("    {%s},  // %d" % (", ".join("0x%02X" % b for b in glyphs[c]), c))
    print("},")
print("};")
