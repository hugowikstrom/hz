// SPDX-License-Identifier: GPL-2.0-only
/*
 * counter.h - the probability estimator, which is the real inner loop.
 *
 * Every model is ultimately a table of these, and the codec touches one per
 * model per bit.  The representation therefore decides both the ratio and
 * the speed.
 *
 * A counter is a probability with its own learning rate: the first
 * observations in a fresh context move the estimate far, later ones only
 * polish it.  That beats a fixed shift (LZMA's scheme) early in a context's
 * life, which matters because most contexts are seen only a few times.
 *
 * Carried over from hyperZip's hzcm (src/hzcm.c:117-137).
 */
#ifndef DV_COUNTER_H
#define DV_COUNTER_H

#include "dv.h"

/*
 * Four bytes, and they must stay four: fifteen of these plus a check word is
 * exactly one cache line, which is the whole reason a nibble costs one miss
 * instead of fifteen.  So the fast estimate gets eight bits, not sixteen.
 * Eight is enough, because it is not used as a probability on its own - only
 * the DIFFERENCE between the fast and the slow estimate is fed to the mixer,
 * as a signal that this context has just changed its mind.  That input
 * costs no extra memory traffic at all: it is already in the line.
 */
typedef struct { U16 p; U8 n; U8 pf; } DvCounter;

#define DV_RMAX 60               /* n saturates here; 60 measured in hzcm */
#ifndef DV_FAST_SHIFT
#define DV_FAST_SHIFT 3          /* the fast estimate's rate */
#endif

/*
 * The rate is a table lookup, not a division: one division per model per bit
 * is several divisions per bit and is clearly visible in a profile.
 */
static int DV_RATE[DV_RMAX + 1];
static void dv_build_rates(void) {
    for (int i = 0; i <= DV_RMAX; i++) DV_RATE[i] = 65536 * 2 / (i + 3);
}

static inline int dv_ctr_p(const DvCounter *r) { return r->p >> 4; }   /* 16 -> 12 bits */

/* The fast estimate, widened from 8 to 12 bits for the logistic table. */
static inline int dv_ctr_pf(const DvCounter *r) {
    int v = ((int)r->pf << 4) | 8;
    return v < 1 ? 1 : v > 4094 ? 4094 : v;
}

/*
 * How far the fast estimate has run ahead of the slow one, halved so it
 * stays inside the +-2047 the mixer's overflow bound assumes.  Near zero
 * when a context is stable; large and signed when it has just flipped.
 */
static inline short dv_ctr_disagree(const DvCounter *r) {
    int d = (DV_STRETCH[dv_ctr_pf(r)] - DV_STRETCH[dv_ctr_p(r)]) >> 1;
    return (short)(d > 2047 ? 2047 : d < -2047 ? -2047 : d);
}

static inline void dv_ctr_update(DvCounter *r, int bit) {
    int target = bit ? 65535 : 0;
    r->p = (U16)((int)r->p + (((target - (int)r->p) * DV_RATE[r->n]) >> 16));
    if (r->n < DV_RMAX) r->n++;
    int tf = bit ? 255 : 0;
    r->pf = (U8)((int)r->pf + (((tf - (int)r->pf) + (1 << (DV_FAST_SHIFT - 1))) >> DV_FAST_SHIFT));
}

#define DV_CTR_INIT { 32768, 0, 128 }

/*
 * Adaptive probability map: given an already-formed probability and a small
 * context, it learns how the estimate tends to be skewed there.  33 buckets
 * across the logistic range with linear interpolation between neighbours.
 * Cheap, and worth a few percent early in a file before the models have
 * learned anything.
 */
typedef struct { DvCounter *t; U32 nctx; } DvApm;

static int dv_apm_alloc(DvApm *a, U32 nctx) {
    a->nctx = nctx;
    a->t = (DvCounter *)malloc((size_t)nctx * 33 * sizeof(DvCounter));
    if (!a->t) return 0;
    for (U32 i = 0; i < nctx * 33; i++) {
        a->t[i].p = (U16)(dv_squash(((int)(i % 33) - 16) * 128) * 16);
        a->t[i].n = 0;
        a->t[i].pf = (U8)(a->t[i].p >> 8);
    }
    return 1;
}
static inline int dv_apm_p(DvApm *a, int pr, U32 cx, int *lo) {
    int s = DV_STRETCH[pr] + 2048;          /* 0..4095 */
    int w = s & 127;
    int i = (int)(cx * 33) + (s >> 7);
    *lo = i;
    return (dv_ctr_p(&a->t[i]) * (128 - w) + dv_ctr_p(&a->t[i + 1]) * w) >> 7;
}
static inline void dv_apm_update(DvApm *a, int lo, int bit) {
    dv_ctr_update(&a->t[lo], bit);
    dv_ctr_update(&a->t[lo + 1], bit);
}

#endif /* DV_COUNTER_H */
