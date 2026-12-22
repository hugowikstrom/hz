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
#if defined(__AVX2__) && !defined(AG_NO_SIMD)
#  include <immintrin.h>
#endif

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

/*
 * The same two steps for all the counters of one bit, eight at a time.  The
 * counters lie in different cache lines, so they are picked up and put back
 * one by one, but the arithmetic between is integer and lane-independent:
 * the vector form gives the scalar form's bits.  Slots must be distinct, and
 * `vote` and `dis` must have room for a whole last group.
 */
#if defined(__AVX2__) && !defined(AG_NO_SIMD)
static inline __m256i ag_bank_load(AgCounter *const *slot, int n) {
    int v[8] = { 0 };
    for (int j = 0; j < 8 && j < n; j++) memcpy(&v[j], slot[j], 4);
    return _mm256_set_epi32(v[7], v[6], v[5], v[4], v[3], v[2], v[1], v[0]);
}
#endif
static inline void ag_bank_votes(AgCounter *const *slot, int n, short *vote, short *dis) {
#if defined(__AVX2__) && !defined(AG_NO_SIMD)
    const __m256i top = _mm256_set1_epi32(2047), bot = _mm256_set1_epi32(-2047);
    /* Last group first: its unused lanes are then written over, not left. */
    for (int i = (n - 1) & ~7; i >= 0; i -= 8) {
        __m256i x = ag_bank_load(slot + i, n - i);
        __m256i p = _mm256_and_si256(_mm256_srli_epi32(x, 4), _mm256_set1_epi32(4095));
        __m256i s = _mm256_i32gather_epi32((const int *)(const void *)AG_STRETCH, p, 2);
        s = _mm256_srai_epi32(_mm256_slli_epi32(s, 16), 16);
        __m256i q = _mm256_i32gather_epi32(AG_STRETCH_FAST, _mm256_srli_epi32(x, 24), 4);
        q = _mm256_srai_epi32(_mm256_sub_epi32(q, s), 1);
        q = _mm256_max_epi32(bot, _mm256_min_epi32(top, q));
        s = _mm256_permute4x64_epi64(_mm256_packs_epi32(s, q), 0xD8);
        _mm_storeu_si128((__m128i *)(vote + i), _mm256_castsi256_si128(s));
        _mm_storeu_si128((__m128i *)(dis + i), _mm256_extracti128_si256(s, 1));
    }
#else
    for (int i = 0; i < n; i++) {
        vote[i] = AG_STRETCH[ag_ctr_p(slot[i])];
        dis[i] = ag_ctr_disagree(slot[i]);
    }
#endif
}

static inline void ag_bank_update(AgCounter *const *slot, int n, int bit) {
#if defined(__AVX2__) && !defined(AG_NO_SIMD)
    const __m256i target = _mm256_set1_epi32(bit ? 65535 : 0), lo16 = _mm256_set1_epi32(65535);
    const __m256i fast = _mm256_set1_epi32((bit ? 255 : 0) + (1 << (AG_FAST_SHIFT - 1)));
    const __m256i lo8 = _mm256_set1_epi32(255), nmax = _mm256_set1_epi32(AG_RMAX);
    for (int i = 0; i < n; i += 8) {
        __m256i x = ag_bank_load(slot + i, n - i);
        __m256i p = _mm256_and_si256(x, lo16), f = _mm256_srli_epi32(x, 24);
        __m256i c = _mm256_and_si256(_mm256_srli_epi32(x, 16), lo8);
        __m256i r = _mm256_i32gather_epi32(AG_RATE, c, 4);
        p = _mm256_add_epi32(p, _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(target, p), r), 16));
        f = _mm256_add_epi32(f, _mm256_srai_epi32(_mm256_sub_epi32(fast, f), AG_FAST_SHIFT));
        c = _mm256_min_epi32(nmax, _mm256_add_epi32(c, _mm256_set1_epi32(1)));
        x = _mm256_or_si256(_mm256_and_si256(p, lo16),
                            _mm256_or_si256(_mm256_slli_epi32(c, 16), _mm256_slli_epi32(f, 24)));
        U32 v[8] __attribute__((aligned(32)));
        _mm256_store_si256((__m256i *)v, x);
        for (int j = 0; j < 8 && j < n - i; j++) memcpy(slot[i + j], &v[j], 4);
    }
#else
    for (int i = 0; i < n; i++) ag_ctr_update(slot[i], bit);
#endif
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
#endif /* AG_COUNTER_H */
