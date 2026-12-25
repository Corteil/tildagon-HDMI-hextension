#include "draw_list.h"

#include <string.h>

#ifdef PICO_ON_DEVICE
#include "pico.h"
#define IN_RAM(f) __not_in_flash_func(f)
#else
#define IN_RAM(f) f
#endif

// The font is text_render.c's, reached through this, so there is one copy in memory.
const uint8_t *text_glyph(unsigned c);

typedef struct {
    uint8_t *buf;
    int x0, y0, x1, y1;  // clip: always inside the picture
    uint8_t colour;
} state_t;

static inline int s16(const uint8_t *p) { return (int16_t)(p[0] | p[1] << 8); }

static inline void put(const state_t *s, int x, int y) {
    uint8_t *p = s->buf + y * DRAW_STRIDE + (x >> 1);
    *p = x & 1 ? (*p & 0xF0) | s->colour : (*p & 0x0F) | s->colour << 4;
}

// x0 <= x < x1, on a line inside the clip
static void IN_RAM(span)(const state_t *s, int x0, int x1, int y) {
    if (x0 < s->x0) x0 = s->x0;
    if (x1 > s->x1) x1 = s->x1;
    if (x0 >= x1) return;
    if (x0 & 1) put(s, x0++, y);
    if (x0 < x1 && (x1 & 1)) put(s, --x1, y);
    if (x0 < x1) memset(s->buf + y * DRAW_STRIDE + (x0 >> 1), s->colour * 0x11, (x1 - x0) >> 1);
}

static void IN_RAM(rect)(const state_t *s, int x, int y, int w, int h) {
    int y0 = y < s->y0 ? s->y0 : y, y1 = y + h > s->y1 ? s->y1 : y + h;
    for (; y0 < y1; y0++) span(s, x, x + w, y0);
}

// Cut a line to the clip, widened by m so that a thick line's edge is kept (Liang-Barsky).
static bool IN_RAM(cut)(const state_t *s, int m, int *ax, int *ay, int *bx, int *by) {
    const int x0 = s->x0 - m, x1 = s->x1 - 1 + m, y0 = s->y0 - m, y1 = s->y1 - 1 + m;
    if (*ax >= x0 && *ax <= x1 && *bx >= x0 && *bx <= x1 &&
        *ay >= y0 && *ay <= y1 && *by >= y0 && *by <= y1) return true;
    const float dx = *bx - *ax, dy = *by - *ay;
    const float p[4] = {-dx, dx, -dy, dy};
    const float q[4] = {(float)(*ax - x0), (float)(x1 - *ax), (float)(*ay - y0), (float)(y1 - *ay)};
    float t0 = 0, t1 = 1;
    for (int i = 0; i < 4; i++) {
        if (p[i] == 0) {
            if (q[i] < 0) return false;
        } else {
            const float r = q[i] / p[i];
            if (p[i] < 0) {
                if (r > t1) return false;
                if (r > t0) t0 = r;
            } else {
                if (r < t0) return false;
                if (r < t1) t1 = r;
            }
        }
    }
    const int ox = *ax, oy = *ay;
    *ax = ox + (int)(t0 * dx);
    *ay = oy + (int)(t0 * dy);
    *bx = ox + (int)(t1 * dx);
    *by = oy + (int)(t1 * dy);
    return true;
}

static void IN_RAM(line)(const state_t *s, int width, int ax, int ay, int bx, int by) {
    if (!cut(s, width, &ax, &ay, &bx, &by)) return;
    int dx = bx - ax, dy = by - ay;
    const int half = width / 2;
    const int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    if (adx >= ady) {  // more across than down: a short upright stroke at each x
        if (dx < 0) {
            ax = bx;
            ay = by;
            dy = -dy;
        }
        int32_t y = ay * 65536 + 0x8000;
        const int32_t step = adx ? (int32_t)((int64_t)dy * 65536 / adx) : 0;
        for (int i = 0, x = ax; i <= adx; i++, x++, y += step) {
            if (x < s->x0 || x >= s->x1) continue;
            int t = (y >> 16) - half;
            for (int k = 0; k < width; k++, t++) {
                if (t >= s->y0 && t < s->y1) put(s, x, t);
            }
        }
    } else {
        if (dy < 0) {
            ax = bx;
            ay = by;
            dx = -dx;
        }
        int32_t x = ax * 65536 + 0x8000;
        const int32_t step = (int32_t)((int64_t)dx * 65536 / ady);
        for (int i = 0, y = ay; i <= ady; i++, y++, x += step) {
            if (y < s->y0 || y >= s->y1) continue;
            const int l = (x >> 16) - half;
            span(s, l, l + width, y);
        }
    }
}

#define MAX_POINTS 64
static void IN_RAM(poly)(const state_t *s, const uint8_t *p, int n) {
    int lo = 32767, hi = -32768;
    for (int i = 0; i < n; i++) {
        const int y = s16(p + i * 4 + 2);
        if (y < lo) lo = y;
        if (y > hi) hi = y;
    }
    if (lo < s->y0) lo = s->y0;
    if (hi > s->y1) hi = s->y1;
    for (int y = lo; y < hi; y++) {
        int xs[MAX_POINTS], count = 0;
        const float at = y + 0.5f;
        for (int i = 0, j = n - 1; i < n; j = i++) {
            const int ay = s16(p + j * 4 + 2), by = s16(p + i * 4 + 2);
            if ((ay <= y) == (by <= y)) continue;
            const int ax = s16(p + j * 4), bx = s16(p + i * 4);
            const int x = (int)(ax + (at - ay) * (bx - ax) / (by - ay) + 0.5f);
            int k = count++;
            for (; k > 0 && xs[k - 1] > x; k--) xs[k] = xs[k - 1];
            xs[k] = x;
        }
        for (int i = 0; i + 1 < count; i += 2) span(s, xs[i], xs[i + 1], y);
    }
}

static void IN_RAM(disc)(const state_t *s, int cx, int cy, int r) {
    if (r < 0) return;
    int y0 = cy - r, y1 = cy + r + 1;
    if (y0 < s->y0) y0 = s->y0;
    if (y1 > s->y1) y1 = s->y1;
    for (int y = y0; y < y1; y++) {
        const float dy = y - cy;
        const int w = (int)__builtin_sqrtf((float)r * r - dy * dy);
        span(s, cx - w, cx + w + 1, y);
    }
}

static void IN_RAM(text)(const state_t *s, int x, int y, int scale, const uint8_t *c, int n) {
    for (; n > 0; n--, c++, x += 8 * scale) {
        if (x >= s->x1 || x + 8 * scale <= s->x0) continue;
        const uint8_t *g = text_glyph(*c);
        if (!g) continue;
        for (int row = 0; row < 16; row++) {
            const unsigned bits = g[row];
            if (!bits) continue;
            for (int k = 0; k < scale; k++) {
                const int ly = y + row * scale + k;
                if (ly < s->y0 || ly >= s->y1) continue;
                for (int b = 0; b < 8; b++) {
                    if (bits & (0x80 >> b)) span(s, x + b * scale, x + (b + 1) * scale, ly);
                }
            }
        }
    }
}

static void IN_RAM(dim)(state_t s, int x, int y, int w, int h) {
    s.colour = 0;
    const int x0 = x < s.x0 ? s.x0 : x, x1 = x + w > s.x1 ? s.x1 : x + w;
    const int y0 = y < s.y0 ? s.y0 : y, y1 = y + h > s.y1 ? s.y1 : y + h;
    for (int ly = y0; ly < y1; ly++) {
        for (int lx = x0 + ((x0 ^ ly) & 1); lx < x1; lx += 2) put(&s, lx, ly);
    }
}

static void IN_RAM(blit)(uint8_t *buf, const uint8_t *p, int x, int y, int w, int h) {
    const int row = (w + 1) / 2;
    const state_t all = {buf, 0, 0, DRAW_W, DRAW_H, 0};
    for (int i = 0; i < h; i++, y++, p += row) {
        if (y < 0 || y >= DRAW_H) continue;
        if (!(x & 1) && !(w & 1) && x >= 0 && x + w <= DRAW_W) {
            memcpy(buf + y * DRAW_STRIDE + x / 2, p, row);
            continue;
        }
        state_t s = all;
        for (int k = 0; k < w; k++) {
            if (x + k < 0 || x + k >= DRAW_W) continue;
            s.colour = k & 1 ? p[k >> 1] & 15 : p[k >> 1] >> 4;
            put(&s, x + k, y);
        }
    }
}

static int within(int v, int top) { return v < 0 ? 0 : v > top ? top : v; }

bool IN_RAM(draw_run)(uint8_t *buf, draw_look_t *look, const uint8_t *p, uint32_t len) {
    state_t s = {buf, 0, 0, DRAW_W, DRAW_H, 1};
    const uint8_t *end = p + len;
    look->more = false;
#define NEED(n) do { if ((uint32_t)(end - p) < (uint32_t)(n)) return false; } while (0)
    while (p < end) {
        const uint8_t op = *p++;
        switch (op) {
        case 0x01: {
            NEED(3);
            const unsigned bank = p[0], first = p[1], n = p[2];
            p += 3;
            if (bank > 1 || first + n > 16) return false;
            NEED(n * 2);
            for (unsigned i = 0; i < n; i++, p += 2) look->palette[bank][first + i] = (uint16_t)s16(p);
            break;
        }
        case 0x02:
            NEED(2);
            look->split = within(s16(p), DRAW_H);
            p += 2;
            break;
        case 0x03:
            NEED(1);
            memset(buf, (*p++ & 15) * 0x11, DRAW_BYTES);
            break;
        case 0x04:
            NEED(8);
            s.x0 = within(s16(p), DRAW_W);
            s.y0 = within(s16(p + 2), DRAW_H);
            s.x1 = within(s16(p + 4), DRAW_W);
            s.y1 = within(s16(p + 6), DRAW_H);
            p += 8;
            break;
        case 0x05:
            NEED(1);
            s.colour = *p++ & 15;
            break;
        case 0x06:
            NEED(8);
            rect(&s, s16(p), s16(p + 2), s16(p + 4), s16(p + 6));
            p += 8;
            break;
        case 0x07: {
            NEED(2);
            const int width = p[0], n = p[1];
            p += 2;
            if (width < 1 || width > 8) return false;
            NEED(n * 8);
            for (int i = 0; i < n; i++, p += 8) line(&s, width, s16(p), s16(p + 2), s16(p + 4), s16(p + 6));
            break;
        }
        case 0x08: {
            NEED(1);
            const int n = *p++;
            if (n < 3 || n > MAX_POINTS) return false;
            NEED(n * 4);
            poly(&s, p, n);
            p += n * 4;
            break;
        }
        case 0x09: {
            NEED(6);
            const int x = s16(p), y = s16(p + 2), scale = p[4], n = p[5];
            p += 6;
            if (scale < 1 || scale > 4) return false;
            NEED(n);
            text(&s, x, y, scale, p, n);
            p += n;
            break;
        }
        case 0x0A:
            NEED(6);
            disc(&s, s16(p), s16(p + 2), s16(p + 4));
            p += 6;
            break;
        case 0x0B:
            NEED(8);
            dim(s, s16(p), s16(p + 2), s16(p + 4), s16(p + 6));
            p += 8;
            break;
        case 0x0C: {
            NEED(8);
            const int x = s16(p), y = s16(p + 2), w = s16(p + 4), h = s16(p + 6);
            p += 8;
            if (w < 0 || w > DRAW_W || h < 0 || h > DRAW_H) return false;
            NEED(h * ((w + 1) / 2));
            blit(buf, p, x, y, w, h);
            p += h * ((w + 1) / 2);
            break;
        }
        case 0x0D:
            if (look->shown && look->shown != buf) memcpy(buf, look->shown, DRAW_BYTES);
            break;
        case 0x0E:
            look->more = true;
            break;
        default:
            return false;
        }
    }
    return true;
}

uint16_t IN_RAM(draw_checksum)(const uint8_t *data, uint32_t len) {
    uint32_t a = 0, b = 0;
    while (len) {
        uint32_t n = len > 256 ? 256 : len;
        len -= n;
        while (n--) b += a += *data++;
        a %= 255;
        b %= 255;
    }
    return (uint16_t)(b << 8 | a);
}
