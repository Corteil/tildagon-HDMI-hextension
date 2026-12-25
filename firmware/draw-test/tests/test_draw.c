// Draw mode on a computer: guard bytes round the picture, exact shapes, then random and damaged
// lists. Run with tests/run.sh, which builds it with the address and undefined sanitizers.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "draw_list.h"

#define GUARD 4096
static uint8_t mem[GUARD + DRAW_BYTES + GUARD];
static uint8_t *buf = mem + GUARD;
static draw_look_t look;

static int at(int x, int y) { return (buf[y * DRAW_STRIDE + x / 2] >> (x & 1 ? 0 : 4)) & 15; }
static int count(int c) {
    int n = 0;
    for (int y = 0; y < DRAW_H; y++) for (int x = 0; x < DRAW_W; x++) n += at(x, y) == c;
    return n;
}
static void guards(void) {
    for (int i = 0; i < GUARD; i++) assert(mem[i] == 0xA5 && mem[GUARD + DRAW_BYTES + i] == 0xA5);
}
static uint8_t l[DRAW_MAX_LIST];
static int n;
static void b(int v) { l[n++] = (uint8_t)v; }
static void w(int v) { b(v & 255); b(v >> 8 & 255); }
static void start(void) { n = 0; b(3); b(0); }
static bool run(void) { bool ok = draw_run(buf, &look, l, n); guards(); return ok; }

int main(void) {
    memset(mem, 0xA5, sizeof mem);
    start(); b(5); b(7); b(6); w(3); w(5); w(10); w(4); assert(run()); assert(count(7) == 40);
    assert(at(3, 5) == 7 && at(12, 8) == 7 && at(2, 5) == 0 && at(13, 8) == 0 && at(3, 9) == 0);
    start(); b(5); b(7); b(6); w(-5); w(-5); w(700); w(500); assert(run()); assert(count(7) == DRAW_W * DRAW_H);
    // lines: level, upright, slanted, reversed, far outside
    start(); b(5); b(2); b(7); b(1); b(2); w(10); w(20); w(19); w(20); w(30); w(40); w(30); w(31);
    assert(run()); assert(count(2) == 20);
    start(); b(5); b(2); b(7); b(1); b(1); w(-30000); w(100); w(30000); w(100); assert(run()); assert(count(2) == DRAW_W);
    start(); b(5); b(2); b(7); b(1); b(1); w(0); w(0); w(479); w(479); assert(run());
    for (int i = 0; i < 480; i++) assert(at(i, i) == 2);
    start(); b(5); b(2); b(7); b(2); b(1); w(5); w(5); w(5); w(5); assert(run()); assert(count(2) >= 1);
    // clip, polygon, disc, text, panel
    start(); b(4); w(100); w(100); w(110); w(110); b(5); b(3); b(6); w(0); w(0); w(640); w(480); assert(run()); assert(count(3) == 100);
    start(); b(5); b(4); b(8); b(4); w(10); w(10); w(20); w(10); w(20); w(20); w(10); w(20); assert(run()); assert(count(4) == 100);
    start(); b(5); b(4); b(10); w(100); w(100); w(20); assert(run()); assert(abs(count(4) - 1257) < 60);
    start(); b(5); b(6); b(9); w(0); w(0); b(1); b(1); b('A'); assert(run()); const int one = count(6); assert(one > 20);
    start(); b(5); b(6); b(9); w(0); w(0); b(2); b(1); b('A'); assert(run()); assert(count(6) == 4 * one);
    start(); b(5); b(6); b(6); w(0); w(0); w(20); w(10); b(11); w(0); w(0); w(20); w(10); assert(run()); assert(count(6) == 100);
    start(); b(1); b(1); b(14); b(2); w(0x1234); w(0xFFFF); b(2); w(360); assert(run());
    assert(look.palette[1][14] == 0x1234 && look.palette[1][15] == 0xFFFF && look.split == 360);
    // pictures: even and odd places, over the edges, keep, more
    for (int k = 0; k < 4; k++) {
        static const int xs[4] = {10, 11, -3, 636}, want[4] = {8, 8, 4, 8};
        start(); b(12); w(xs[k]); w(20); w(8); w(2); for (int i = 0; i < 4; i++) b(0x12); for (int i = 0; i < 4; i++) b(0x34);
        assert(run());
        if (k < 2) assert(at(xs[k], 20) == 1 && at(xs[k] + 1, 20) == 2 && at(xs[k] + 7, 21) == 4 && count(1) + count(2) == want[k]);
    }
    static uint8_t other[DRAW_BYTES];
    memset(other, 0x99, sizeof other);
    look.shown = other;
    n = 0; b(13); b(14); assert(run()); assert(count(9) == DRAW_W * DRAW_H && look.more);
    start(); assert(run()); assert(!look.more);
    start(); b(12); w(0); w(0); w(20); w(20); b(1); assert(!run());
    // refused: unknown, cut short, out of range
    start(); b(99); assert(!run());
    start(); b(6); w(1); assert(!run());
    start(); b(1); b(0); b(10); b(7); for (int i = 0; i < 7; i++) w(1); assert(!run());
    start(); b(9); w(0); w(0); b(9); b(0); assert(!run());
    start(); b(8); b(2); w(0); w(0); w(1); w(1); assert(!run());

    srand(1);
    int whole = 0;
    for (int k = 0; k < 60000; k++) {  // likely commands with wild numbers
        n = 0;
        const int cmds = 1 + rand() % 6;
        for (int c = 0; c < cmds; c++) {
            static const int fixed[15] = {0, 0, 2, 1, 8, 1, 8, 0, 0, 0, 6, 8, 0, 0, 0};
            const int op = 1 + rand() % 14, wild = rand() % 3;
            b(op);
            int len = fixed[op];
            if (op == 1) { b(rand() % 2); b(rand() % 8); const int m = rand() % 8; b(m); len = m * 2; }
            if (op == 7) { b(1 + rand() % 8); const int m = rand() % 6; b(m); len = m * 8; }
            if (op == 8) { const int m = 3 + rand() % 20; b(m); len = m * 4; }
            if (op == 12) { w(rand() % 800 - 80); w(rand() % 600 - 60); const int pw = rand() % 30, ph = rand() % 9; w(pw); w(ph); len = ph * ((pw + 1) / 2); }
            if (op == 9) { w(rand() % 800 - 80); w(rand() % 600 - 60); b(1 + rand() % 4); const int m = rand() % 20; b(m); len = m; }
            if (op == 11 || op == 10 || op == 8 || op == 7 || op == 6 || op == 4) {
                for (int i = 0; i < len; i += 2) w(wild == 0 ? rand() & 0xFFFF : rand() % 900 - 130);
            } else {
                for (int i = 0; i < len; i++) b(rand());
            }
        }
        whole += run();
    }
    assert(whole > 59000);
    for (int k = 0; k < 200000; k++) {  // noise
        n = rand() % 60;
        for (int i = 0; i < n; i++) l[i] = rand() % 4 ? rand() : 1 + rand() % 11;
        uint8_t *copy = malloc(n ? n : 1);  // its own block, so reading past the end is caught
        memcpy(copy, l, n);
        draw_run(buf, &look, copy, n);
        free(copy);
    }
    guards();
    assert(draw_checksum((const uint8_t *)"abcde", 5) == 0xC8F0);
    printf("draw list: all passed (%d of 60000 random lists whole)\n", whole);
}
