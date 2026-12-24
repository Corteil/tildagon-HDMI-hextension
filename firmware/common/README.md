# Shared text mode code

Used by [text-test](../text-test) and, as it is built, by the combined firmware in
[pio-testcard](../pio-testcard) ([plan](../../combined-firmware-plan.md)). No Pico
dependencies, so it also builds on a computer for the tests in `../text-test/tests`.

| File | What it does |
|---|---|
| `text_render.c` | Draws 80×30 text one line at a time |
| `text_proto.c` | Carries out what the badge sends |
| `font8x16.h` | The two fonts, made by `../text-test/tools/make_font.py` |
