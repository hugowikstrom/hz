// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * coder.h - the logistic domain and the binary arithmetic coder.
 *
 * Probabilities are mixed on the logistic scale, log(p/(1-p)), not linearly:
 * there, adding two opinions weighs evidence together and a confident model
 * pulls hard.  squash() goes back to a probability, STRETCH[] comes from one.
 * Both are integer tables, so they give the same answer on every machine.
 *
 * The coder is carryless: the interval [x1,x2] is split in proportion to the
 * probability and the top byte is emitted as soon as it can no longer change.
 * It codes within about 0.01 % of the model's entropy, which is why no
 * effort beyond this file is spent on the coding step itself.
 *
 * Carried over from hyperZip's hzcm (src/hzcm.c:51-115), with the FILE*
 * coupling replaced by a buffer: a codec that can only talk to stdio cannot
 * be used inside an archiver, and cannot be fuzzed without a filesystem.
 */
#ifndef AG_CODER_H
#define AG_CODER_H

#include "ag.h"
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------- logistic transform -- */

static int ag_squash(int d) {
    static const int t[33] = {1,2,3,6,10,16,27,45,73,120,194,310,488,747,1101,
        1546,2047,2549,2994,3348,3607,3785,3901,3975,4024,4050,4068,4079,4085,
        4089,4092,4093,4094};
    if (d > 2047) return 4095;
    if (d < -2047) return 0;
    int w = d & 127;
    d = (d >> 7) + 16;
    return (t[d] * (128 - w) + t[d + 1] * w + 64) >> 7;
}

/*
 * STRETCH inverts squash().  Precomputed once: the inverse would otherwise
 * need a search per lookup, and it runs for every model on every bit.
 */
static short AG_STRETCH[4096 + 2];     /* two spare: a gather reads 32 bits */
static int AG_STRETCH_FAST[256];       /* the same for the 8-bit fast estimate */
static void ag_build_stretch(void) {
    int pi = 0;
    for (int x = -2047; x <= 2047; x++) {
        int v = ag_squash(x);
        for (int p = pi; p <= v; p++) AG_STRETCH[p] = (short)x;
        pi = v + 1;
    }
    for (int p = pi; p < 4096; p++) AG_STRETCH[p] = 2047;
    for (int v = 0; v < 256; v++) AG_STRETCH_FAST[v] = AG_STRETCH[v * 16 + 8];
}

/* --------------------------------------------------------- byte buffers -- */

/*
 * A growable byte buffer that REMEMBERS having failed.
 *
 * The first version of this dropped bytes silently when realloc returned
 * NULL, on the theory that running out of memory is rare.  It is not rare -
 * three measurements at once on a machine with 6 GiB free was enough - and
 * the consequence was not a clean error but a truncated stream that only
 * failed its checksum later, which is how a backup tool loses data.  So the
 * failure is sticky, every caller checks it, and nothing is ever written to
 * a buffer that has already failed.
 */
typedef struct { U8 *d; size_t n, cap; int err; } AgBuf;

static void ag_buf_put(AgBuf *b, U8 c) {
    if (b->err) return;
    if (b->n == b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 1 << 16;
        U8 *p = (U8 *)realloc(b->d, cap);
        if (!p) { b->err = 1; return; }       /* b->d stays valid and owned */
        b->d = p; b->cap = cap;
    }
    b->d[b->n++] = c;
}
static void ag_buf_free(AgBuf *b) { free(b->d); b->d = NULL; b->n = b->cap = 0; b->err = 0; }

/* ------------------------------------------------------ arithmetic coder -- */

typedef struct {
    U32 x1, x2, x;
    AgBuf *out;                  /* encoding */
    const U8 *in; size_t in_n, in_p;   /* decoding */
    U32 over;                    /* bytes asked for past the end */
} AgCoder;

static void ag_enc_init(AgCoder *k, AgBuf *out) {
    k->x1 = 0; k->x2 = 0xffffffffu; k->x = 0;
    k->out = out; k->in = NULL; k->in_n = k->in_p = 0; k->over = 0;
}
static int ag_dec_byte(AgCoder *k) {
    /*
     * Past the end of the coded bytes the decoder is fed zeros and COUNTS
     * them.  DaVinci stops at the first half of that sentence: it decodes on
     * to the declared length and refuses only then, which is correct and
     * slow - 7.6 s measured for a header declaring 3 MB over 2 kB of coded
     * bytes, so hours for one declaring 4 GiB.
     *
     * The count is an exact test, not a heuristic.  The decoder reads four
     * bytes to start and one for every byte the encoder shifted out, and the
     * encoder ends with a four-byte flush, so a decoder following a real
     * stream reads exactly the bytes that were written and never one more.
     * AG_OVERRUN bytes past the end therefore means the stream is cut short
     * or its length is a lie, and the caller stops there (ag_dec_overrun).
     * It also bounds the work a hostile stream can demand: a coded byte
     * cannot carry more than about 2.8 kB of output, because no probability
     * here is ever above 4095/4096.
     */
    if (k->in_p < k->in_n) return k->in[k->in_p++];
    if (k->over < 0xffffffffu) k->over++;
    return 0;
}
#define AG_OVERRUN 8
static inline int ag_dec_overrun(const AgCoder *k) { return k->over > AG_OVERRUN; }
static void ag_dec_init(AgCoder *k, const U8 *in, size_t n) {
    k->x1 = 0; k->x2 = 0xffffffffu; k->x = 0;
    k->out = NULL; k->in = in; k->in_n = n; k->in_p = 0; k->over = 0;
    for (int i = 0; i < 4; i++) k->x = (k->x << 8) | (U32)ag_dec_byte(k);
}

static inline void ag_encode(AgCoder *k, int p, int bit) {   /* p = P(1), 12 bits */
    U32 mid = k->x1 + (U32)(((U64)(k->x2 - k->x1) * (U32)p) >> 12);
    if (bit) k->x2 = mid; else k->x1 = mid + 1;
    while (((k->x1 ^ k->x2) & 0xff000000u) == 0) {
        ag_buf_put(k->out, (U8)(k->x2 >> 24));
        k->x1 <<= 8; k->x2 = (k->x2 << 8) | 255;
    }
}
static inline int ag_decode(AgCoder *k, int p) {
    U32 mid = k->x1 + (U32)(((U64)(k->x2 - k->x1) * (U32)p) >> 12);
    int bit = k->x <= mid;
    if (bit) k->x2 = mid; else k->x1 = mid + 1;
    while (((k->x1 ^ k->x2) & 0xff000000u) == 0) {
        k->x1 <<= 8; k->x2 = (k->x2 << 8) | 255;
        k->x = (k->x << 8) | (U32)ag_dec_byte(k);
    }
    return bit;
}
static void ag_enc_flush(AgCoder *k) {
    for (int i = 0; i < 4; i++) { ag_buf_put(k->out, (U8)(k->x1 >> 24)); k->x1 <<= 8; }
}

#endif /* AG_CODER_H */
