#!/bin/sh
# Computer tests for draw mode.
set -e
cd "$(dirname "$0")"
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
cc -O2 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover -I../../common \
    test_draw.c ../../common/draw_list.c ../../common/text_render.c -o "$OUT/test_draw" -lm
"$OUT/test_draw"
