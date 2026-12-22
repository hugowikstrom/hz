// SPDX-License-Identifier: GPL-2.0-only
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
#ifndef DV_CODER_H
#define DV_CODER_H

#include "dv.h"
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------- logistic transform -- */

static int dv_squash(int d) {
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
static short DV_STRETCH[4096 + 2];     /* two spare: a gather reads 32 bits */
static int DV_STRETCH_FAST[256];       /* the same for the 8-bit fast estimate */
static void dv_build_stretch(void) {
    int pi = 0;
    for (int x = -2047; x <= 2047; x++) {
        int v = dv_squash(x);
        for (int p = pi; p <= v; p++) DV_STRETCH[p] = (short)x;
        pi = v + 1;
    }
    for (int p = pi; p < 4096; p++) DV_STRETCH[p] = 2047;
    for (int v = 0; v < 256; v++) DV_STRETCH_FAST[v] = DV_STRETCH[v * 16 + 8];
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
typedef struct { U8 *d; size_t n, cap; int err; } DvBuf;

static void dv_buf_put(DvBuf *b, U8 c) {
    if (b->err) return;
    if (b->n == b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 1 << 16;
        U8 *p = (U8 *)realloc(b->d, cap);
        if (!p) { b->err = 1; return; }       /* b->d stays valid and owned */
        b->d = p; b->cap = cap;
    }
    b->d[b->n++] = c;
}
static void dv_buf_free(DvBuf *b) { free(b->d); b->d = NULL; b->n = b->cap = 0; b->err = 0; }

/* ------------------------------------------------------ arithmetic coder -- */

typedef struct {
    U32 x1, x2, x;
    DvBuf *out;                  /* encoding */
    const U8 *in; size_t in_n, in_p;   /* decoding */
} DvCoder;

static void dv_enc_init(DvCoder *k, DvBuf *out) {
    k->x1 = 0; k->x2 = 0xffffffffu; k->x = 0;
    k->out = out; k->in = NULL; k->in_n = k->in_p = 0;
}
static int dv_dec_byte(DvCoder *k) {
    /*
     * Past the end of a truncated stream we feed zeros rather than fail: the
     * block's raw length says when to stop, and the CRC catches damage.  A
     * decoder that reads past its input is how fuzzers find crashes.
     */
    return k->in_p < k->in_n ? k->in[k->in_p++] : 0;
}
static void dv_dec_init(DvCoder *k, const U8 *in, size_t n) {
    k->x1 = 0; k->x2 = 0xffffffffu; k->x = 0;
    k->out = NULL; k->in = in; k->in_n = n; k->in_p = 0;
    for (int i = 0; i < 4; i++) k->x = (k->x << 8) | (U32)dv_dec_byte(k);
}

static inline void dv_encode(DvCoder *k, int p, int bit) {   /* p = P(1), 12 bits */
    U32 mid = k->x1 + (U32)(((U64)(k->x2 - k->x1) * (U32)p) >> 12);
    if (bit) k->x2 = mid; else k->x1 = mid + 1;
    while (((k->x1 ^ k->x2) & 0xff000000u) == 0) {
        dv_buf_put(k->out, (U8)(k->x2 >> 24));
        k->x1 <<= 8; k->x2 = (k->x2 << 8) | 255;
    }
}
static inline int dv_decode(DvCoder *k, int p) {
    U32 mid = k->x1 + (U32)(((U64)(k->x2 - k->x1) * (U32)p) >> 12);
    int bit = k->x <= mid;
    if (bit) k->x2 = mid; else k->x1 = mid + 1;
    while (((k->x1 ^ k->x2) & 0xff000000u) == 0) {
        k->x1 <<= 8; k->x2 = (k->x2 << 8) | 255;
        k->x = (k->x << 8) | (U32)dv_dec_byte(k);
    }
    return bit;
}
static void dv_enc_flush(DvCoder *k) {
    for (int i = 0; i < 4; i++) { dv_buf_put(k->out, (U8)(k->x1 >> 24)); k->x1 <<= 8; }
}

#endif /* DV_CODER_H */
