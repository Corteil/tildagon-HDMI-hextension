// Pictures as they arrive from the badge: 120 packets, one for each row of blocks, in any order.
//   "TDHP", row (0-119), picture number, u16 check, 160 blocks of 8 bytes (picture.h)
// Little endian. check = Fletcher-16 of the blocks (draw_checksum) + row * 256 + number.
// A new picture number starts a new picture: the old one stays until its rows are replaced.
#pragma once
#include <stdint.h>
#include "picture.h"

#define PIC_PACKET (8 + PIC_COLS * 8)
#define PIC_STATUS_BYTES 32

typedef struct {
    pic_ready *picture;           // PIC_ROWS * PIC_COLS of them
    volatile uint8_t *status;     // what the badge can read, below
    uint32_t have;
    uint8_t packet[PIC_PACKET] __attribute__((aligned(4)));
} pic_link;

// Status, read at I2C address 0x8040: "PIC1", picture number, 1 while pictures are shown,
// 15 bytes with a bit for each row that has arrived (row 0 lowest), 0, then u16s: packets
// refused, late rows, the longest row's drawing time in cycles, rows taken; and 2 spare bytes.
#define PIC_STATUS_NUMBER 4
#define PIC_STATUS_SHOWN 5
#define PIC_STATUS_ROWS 6
#define PIC_STATUS_REFUSED 22
#define PIC_STATUS_LATE 24
#define PIC_STATUS_WORST 26
#define PIC_STATUS_TAKEN 28

void pic_link_start(pic_link *l, pic_ready *picture, volatile uint8_t *status);
void pic_link_feed(pic_link *l, const uint8_t *data, uint32_t len);
void pic_status_put(volatile uint8_t *status, int at, uint32_t value);
