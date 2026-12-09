// SPDX-License-Identifier: GPL-2.0-only
/*
 * crc32.h - the standard CRC-32 (reflected, polynomial 0xEDB88320).
 *
 * It guards the raw stream so `davinci -t` can prove a file unpacks to the
 * right bytes without writing them anywhere, and so a damaged stream is
 * reported rather than delivered.  The table is built at startup, which is
 * cheaper than shipping 1 KiB of constants and is identical everywhere.
 */
#ifndef DV_CRC32_H
#define DV_CRC32_H

#include "dv.h"

static U32 DV_CRCT[256];
static void dv_crc_init(void) {
    for (U32 i = 0; i < 256; i++) {
        U32 c = i;
        for (int j = 0; j < 8; j++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        DV_CRCT[i] = c;
    }
}
static U32 dv_crc(U32 crc, const U8 *d, size_t n) {
    crc = ~crc;
    for (size_t i = 0; i < n; i++) crc = DV_CRCT[(crc ^ d[i]) & 0xff] ^ (crc >> 8);
    return ~crc;
}

#endif /* DV_CRC32_H */
