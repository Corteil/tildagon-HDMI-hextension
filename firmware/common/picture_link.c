#include "picture_link.h"
#include <stdbool.h>
#include <string.h>
#include "draw_list.h"

void pic_status_put(volatile uint8_t *status, int at, uint32_t v) {
    if (v > 0xFFFF) v = 0xFFFF;
    status[at] = (uint8_t)v;
    status[at + 1] = (uint8_t)(v >> 8);
}

static void count(pic_link *l, int at) {
    pic_status_put(l->status, at, (l->status[at] | l->status[at + 1] << 8) + 1u);
}

void pic_link_start(pic_link *l, pic_ready *picture, volatile uint8_t *status) {
    l->picture = picture;
    l->status = status;
    l->have = 0;
    memset(picture, 0, sizeof(pic_ready) * PIC_ROWS * PIC_COLS);  // black
    for (int i = PIC_STATUS_NUMBER; i < PIC_STATUS_BYTES; i++) status[i] = 0;
}

static bool take(pic_link *l) {
    const uint8_t *p = l->packet;
    const uint32_t row = p[4], number = p[5];
    const uint32_t check = (draw_checksum(p + 8, PIC_PACKET - 8) + (row << 8) + number) & 0xFFFF;
    if (row >= PIC_ROWS || check != (uint32_t)(p[6] | p[7] << 8)) return false;
    if (number != l->status[PIC_STATUS_NUMBER]) {
        for (int i = 0; i < PIC_ROWS / 8; i++) l->status[PIC_STATUS_ROWS + i] = 0;
        l->status[PIC_STATUS_NUMBER] = (uint8_t)number;
    }
    pic_prepare(l->picture + row * PIC_COLS, (const pic_block *)(const void *)(p + 8), PIC_COLS);
    l->status[PIC_STATUS_ROWS + row / 8] |= (uint8_t)(1u << (row & 7));
    count(l, PIC_STATUS_TAKEN);
    return true;
}

// Drop everything before the next place in the packet, from `from` on, where one could start
static void resync(pic_link *l, uint32_t from) {
    for (; from < l->have; from++) {
        const uint32_t n = l->have - from < 4 ? l->have - from : 4;
        if (!memcmp(l->packet + from, "TDHP", n)) break;
    }
    l->have -= from;
    memmove(l->packet, l->packet + from, l->have);
}

void pic_link_feed(pic_link *l, const uint8_t *data, uint32_t len) {
    while (len) {
        // up to the end of the four letters first, then the rest in one go
        const uint32_t to = l->have < 4 ? 4 : PIC_PACKET;
        const uint32_t n = to - l->have < len ? to - l->have : len;
        memcpy(l->packet + l->have, data, n);
        l->have += n;
        data += n;
        len -= n;
        if (l->have <= 4) {
            resync(l, 0);
        } else if (l->have == PIC_PACKET) {
            if (take(l)) {
                l->have = 0;
            } else {
                count(l, PIC_STATUS_REFUSED);
                resync(l, 1);  // bytes were lost: the next packet may have begun inside this one
            }
        }
    }
}
