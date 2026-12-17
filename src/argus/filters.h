// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * filters.h - reversible transforms applied before the model sees the data.
 *
 * A filter does not compress anything.  It rewrites the bytes so that the
 * models can see the structure that was there all along, and the inverse is
 * applied on the way out.  Every filter here must be EXACTLY reversible for
 * every input, including inputs it was not designed for, because the choice
 * is recorded in the header and the decoder has no way to second-guess it.
 *
 * E8E9, the x86 call filter, is the one that matters most here.  A CALL or
 * JMP instruction stores its target as an offset from the instruction, so
 * the same function called from a thousand places produces a thousand
 * different byte patterns.  Rewriting those offsets as absolute addresses
 * turns them back into the same bytes.  hzcm loses to brotli on exactly one
 * Silesia file - mozilla, which is executables - and that file is 32 % of
 * all its output.
 */
#ifndef AG_FILTERS_H
#define AG_FILTERS_H

#include "ag.h"

#define AG_FILTER_NONE 0
#define AG_FILTER_E8E9 1

static U32 ag_rd32(const U8 *p) {
    return (U32)p[0] | ((U32)p[1] << 8) | ((U32)p[2] << 16) | ((U32)p[3] << 24);
}
static void ag_wr32(U8 *p, U32 v) {
    p[0] = (U8)v; p[1] = (U8)(v >> 8); p[2] = (U8)(v >> 16); p[3] = (U8)(v >> 24);
}

/*
 * Forward and inverse differ only in the sign, and both make their decisions
 * from bytes the other one sees identically: a transformed offset is always
 * skipped over, so it can never act as a trigger.  That is what makes the
 * pair exact rather than merely usually right.
 */
static void ag_e8e9(U8 *d, size_t n, int inverse) {
    if (n < 5) return;
    for (size_t i = 0; i + 4 < n; i++) {
        if ((d[i] & 0xFEu) == 0xE8u) {
            U32 v = ag_rd32(d + i + 1);
            U32 off = (U32)(i + 5);
            ag_wr32(d + i + 1, inverse ? v - off : v + off);
            i += 4;
        }
    }
}

/*
 * Is it worth applying?  Not decided by a guess about the file type: the
 * density of call opcodes only decides whether it is worth ASKING, and then
 * a slice of the real data is compressed both ways and the smaller wins.
 * The answer goes in the header, so the decoder never has to repeat the
 * question - which is also why the probe may be as expensive as it likes
 * without affecting decode time at all.
 */
static int ag_e8e9_worth_asking(const U8 *d, size_t n) {
    size_t look = n < (4u << 20) ? n : (4u << 20);
    if (look < 4096) return 0;
    size_t count = 0;
    for (size_t i = 0; i + 4 < look; i++) {
        if ((d[i] & 0xFEu) == 0xE8u) {
            /* A real relative offset is small, so its top byte is 0x00 for
             * a forward jump or 0xff for a backward one. */
            U8 top = d[i + 4];
            if (top == 0x00 || top == 0xFFu) count++;
        }
    }
    return count * 500 > look;       /* 0.2 % of positions */
}

#endif /* AG_FILTERS_H */
