// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * crc32.h - the standard CRC-32 (reflected, polynomial 0xEDB88320).
 *
 * It guards the raw stream so `davinci -t` can prove a file unpacks to the
 * right bytes without writing them anywhere, and so a damaged stream is
 * reported rather than delivered.  The table is built at startup, which is
 * cheaper than shipping 1 KiB of constants and is identical everywhere.
 */
#ifndef AG_CRC32_H
#define AG_CRC32_H

#include "ag.h"

static U32 AG_CRCT[256];
static void ag_crc_init(void) {
    for (U32 i = 0; i < 256; i++) {
        U32 c = i;
        for (int j = 0; j < 8; j++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        AG_CRCT[i] = c;
    }
}
static U32 ag_crc(U32 crc, const U8 *d, size_t n) {
    crc = ~crc;
    for (size_t i = 0; i < n; i++) crc = AG_CRCT[(crc ^ d[i]) & 0xff] ^ (crc >> 8);
    return ~crc;
}

#endif /* AG_CRC32_H */
