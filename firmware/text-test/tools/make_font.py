#!/usr/bin/env python3
"""Make src/font8x16.h from Spleen's spleen-8x16.bdf (BSD 2-clause, see LICENSE-Spleen).

    tools/make_font.py spleen-8x16.bdf > src/font8x16.h
"""
import sys

glyphs, code, rows, inside = {}, None, [], False
for line in open(sys.argv[1], encoding="latin-1"):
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
        rows.append("0x" + word[0])

print("// Spleen 8x16, characters 32-126. Copyright (c) 2018-2026, Frederic Cambus.")
print("// BSD 2-clause licence: see LICENSE-Spleen. Made by tools/make_font.py.")
print("#define FONT_FIRST 32\n#define FONT_LAST 126\n")
print("static const uint8_t FONT_RAM font8x16[FONT_LAST - FONT_FIRST + 1][16] = {")
for c in range(32, 127):
    assert len(glyphs[c]) == 16
    print("    {%s},  // %d" % (", ".join(glyphs[c]), c))
print("};")
