// SPDX-License-Identifier: GPL-2.0-or-later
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
#ifndef AG_COUNTER_H
#define AG_COUNTER_H

#include "ag.h"

/*
 * Four bytes, and they must stay four: fifteen of these plus a check word is
 * exactly one cache line, which is the whole reason a nibble costs one miss
 * instead of fifteen.  So the fast estimate gets eight bits, not sixteen.
 * Eight is enough, because it is not used as a probability on its own - only
 * the DIFFERENCE between the fast and the slow estimate is fed to the mixer,
 * as a signal that this context has just changed its mind.  That input
 * costs no extra memory traffic at all: it is already in the line.
 */
typedef struct { U16 p; U8 n; U8 pf; } AgCounter;

#define AG_RMAX 60               /* n saturates here; 60 measured in hzcm */
#ifndef AG_FAST_SHIFT
#define AG_FAST_SHIFT 3          /* the fast estimate's rate */
#endif

/*
 * The rate is a table lookup, not a division: one division per model per bit
 * is several divisions per bit and is clearly visible in a profile.
 */
static int AG_RATE[AG_RMAX + 1];
static void ag_build_rates(void) {
    for (int i = 0; i <= AG_RMAX; i++) AG_RATE[i] = 65536 * 2 / (i + 3);
}

static inline int ag_ctr_p(const AgCounter *r) { return r->p >> 4; }   /* 16 -> 12 bits */

/* The fast estimate, widened from 8 to 12 bits for the logistic table. */
static inline int ag_ctr_pf(const AgCounter *r) {
    int v = ((int)r->pf << 4) | 8;
    return v < 1 ? 1 : v > 4094 ? 4094 : v;
}

/*
 * How far the fast estimate has run ahead of the slow one, halved so it
 * stays inside the +-2047 the mixer's overflow bound assumes.  Near zero
 * when a context is stable; large and signed when it has just flipped.
 */
static inline short ag_ctr_disagree(const AgCounter *r) {
    int d = (AG_STRETCH[ag_ctr_pf(r)] - AG_STRETCH[ag_ctr_p(r)]) >> 1;
    return (short)(d > 2047 ? 2047 : d < -2047 ? -2047 : d);
}

static inline void ag_ctr_update(AgCounter *r, int bit) {
    int target = bit ? 65535 : 0;
    r->p = (U16)((int)r->p + (((target - (int)r->p) * AG_RATE[r->n]) >> 16));
    if (r->n < AG_RMAX) r->n++;
    int tf = bit ? 255 : 0;
    r->pf = (U8)((int)r->pf + (((tf - (int)r->pf) + (1 << (AG_FAST_SHIFT - 1))) >> AG_FAST_SHIFT));
}

#define AG_CTR_INIT { 32768, 0, 128 }

/*
 * Adaptive probability map: given an already-formed probability and a small
 * context, it learns how the estimate tends to be skewed there.  33 buckets
 * across the logistic range with linear interpolation between neighbours.
 * Cheap, and worth a few percent early in a file before the models have
 * learned anything.
 */
typedef struct { AgCounter *t; U32 nctx; } AgApm;

static int ag_apm_alloc(AgApm *a, U32 nctx) {
    a->nctx = nctx;
    a->t = (AgCounter *)malloc((size_t)nctx * 33 * sizeof(AgCounter));
    if (!a->t) return 0;
    for (U32 i = 0; i < nctx * 33; i++) {
        a->t[i].p = (U16)(ag_squash(((int)(i % 33) - 16) * 128) * 16);
        a->t[i].n = 0;
        a->t[i].pf = (U8)(a->t[i].p >> 8);
    }
    return 1;
}
static inline int ag_apm_p(AgApm *a, int pr, U32 cx, int *lo) {
    int s = AG_STRETCH[pr] + 2048;          /* 0..4095 */
    int w = s & 127;
    int i = (int)(cx * 33) + (s >> 7);
    *lo = i;
    return (ag_ctr_p(&a->t[i]) * (128 - w) + ag_ctr_p(&a->t[i + 1]) * w) >> 7;
}
static inline void ag_apm_update(AgApm *a, int lo, int bit) {
    ag_ctr_update(&a->t[lo], bit);
    ag_ctr_update(&a->t[lo + 1], bit);
}

#endif /* AG_COUNTER_H */
