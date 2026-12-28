#include "picture.h"
#ifdef PICO_ON_DEVICE
#include "pico.h"
#define IN_RAM(f) __not_in_flash_func(f)
#else
#define IN_RAM(f) f
#endif

// The blends of all three channels at once: spread out, each has room for 4 more bits.
#define SPREAD 0x07E0F81Fu
#define HALF   0x01004008u  // 8 in each channel, to round

static inline uint32_t spread(uint32_t c) { return (c | c << 16) & SPREAD; }
static inline uint32_t pack(uint32_t s) { return (s | s >> 16) & 0xFFFFu; }

static inline void colours_of(uint32_t out[2], const pic_block *k) {
    const uint32_t ab = k->a | (uint32_t)k->b << 16;
    const uint32_t a = spread(k->a), b = spread(k->b);
    const uint32_t c = ((11 * a + 5 * b + HALF) >> 4) & SPREAD;
    const uint32_t d = a + b - c;
    out[0] = ab;
    out[1] = pack(c) | pack(d) << 16;
}

// Two colours are read out of each word, so the compiler must know the types overlap
typedef uint16_t __attribute__((may_alias)) half;

// Eight words of two pixels: two in each of the four lines
static inline void put(uint32_t *to, const half *colour, uint32_t pick) {
#define PAIR(n) (colour[pick >> (4 * (n)) & 3] | (uint32_t)colour[pick >> (4 * (n) + 2) & 3] << 16)
    to[0] = PAIR(0);
    to[1] = PAIR(1);
    to[PIC_LINE_WORDS] = PAIR(2);
    to[PIC_LINE_WORDS + 1] = PAIR(3);
    to[2 * PIC_LINE_WORDS] = PAIR(4);
    to[2 * PIC_LINE_WORDS + 1] = PAIR(5);
    to[3 * PIC_LINE_WORDS] = PAIR(6);
    to[3 * PIC_LINE_WORDS + 1] = PAIR(7);
#undef PAIR
}

void pic_prepare(pic_ready *to, const pic_block *from, int count) {
    for (int i = 0; i < count; i++) {
        uint32_t c[2];
        colours_of(c, &from[i]);
        to[i].colours[0] = c[0];
        to[i].colours[1] = c[1];
        to[i].pick = from[i].pick;
    }
}

void IN_RAM(pic_draw_blocks)(uint32_t *lines, const pic_block *row) {
    for (const pic_block *end = row + PIC_COLS; row < end; row++, lines += 2) {
        uint32_t c[2];
        colours_of(c, row);
        put(lines, (const half *)c, row->pick);
    }
}

void IN_RAM(pic_draw_ready)(uint32_t *lines, const pic_ready *row) {
    for (const pic_ready *end = row + PIC_COLS; row < end; row++, lines += 2)
        put(lines, (const half *)row->colours, row->pick);
}
