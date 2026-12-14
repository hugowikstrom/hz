// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * mixer.h - the integer logistic mixer, scalar and vectorised.
 *
 * The mixer is a dot product of stretched votes against learned weights,
 * plus one gradient step per bit.  It runs for every bit of the input, so
 * its width decides how many models the codec can afford.  hzcm did nine
 * int16 multiply-accumulates per bit, scalar.  One AVX-512 VNNI-era
 * instruction, _mm512_madd_epi16, does thirty-two.  That is the whole
 * argument for the model stack being as wide as it is: going from nine
 * models to nineteen costs less time than the nine cost before.
 *
 * DETERMINISM.  Vectorising a sum is normally where bit-exactness dies,
 * because floating point addition is not associative and the lane order
 * changes the result.  Integer addition IS associative, so lane order
 * cannot change this sum - provided no intermediate overflows.  That is a
 * proof obligation, not a hope, so it is enforced:
 *
 *   |stretch| <= 2047                     (the logistic table's range)
 *   |weight|  <= AG_WMAX = 32767          (clamped on every update)
 *   32 lanes * 2047 * 32767 = 2.146e9 <   2^31 - 1 = 2.147e9
 *
 * The static assertion below fails if anyone widens the mixer or raises the
 * weight clamp past that bound, and tests/determinism.sh compares a scalar
 * build against the vector build byte for byte on every corpus file.
 */
#ifndef AG_MIXER_H
#define AG_MIXER_H

#include "ag.h"

/*
 * The weight clamp is the full int16 range, and that is not a coincidence:
 *
 *   32 lanes * 2047 * 32767 = 2 146 343 968  <  2^31 - 1 = 2 147 483 647
 *
 * with 1.1 million to spare.  A first version clamped to 16384 to be safe
 * and that cost 0.33 % of ratio for nothing, since the bound above is exact
 * and the static assertion holds it.
 */
#define AG_WMAX 32767

#if defined(__AVX512BW__) && !defined(AG_NO_SIMD)
#  define AG_SIMD "avx512"
#  include <immintrin.h>
#elif defined(__AVX2__) && !defined(AG_NO_SIMD)
#  define AG_SIMD "avx2"
#  include <immintrin.h>
#else
#  define AG_SIMD "scalar"
#endif

/* The vote and weight vectors are padded to this width with zeros: a padded
 * lane contributes nothing to the sum and its weight, starting at zero, is
 * multiplied by a zero vote and so never moves. */
#ifndef AG_LANES
#define AG_LANES 96
#endif
#define AG_GROUP 32              /* lanes per int32 accumulator */

/*
 * The bound is per GROUP, not per mixer: each group of 32 lanes is reduced
 * to its own int32, and the groups are added in 64 bits.  That is what lets
 * the mixer be sixty-four wide without halving the weight range - and the
 * grouping cannot change the result, because integer addition is
 * associative however it is parenthesised.
 */
_Static_assert((U64)AG_GROUP * 2047 * AG_WMAX < 2147483647ull,
               "a mixer group can overflow int32: lower AG_WMAX or AG_GROUP");
_Static_assert(AG_LANES % AG_GROUP == 0, "lanes must divide into groups");

/* ----------------------------------------------------------- dot product -- */

static inline I64 ag_dot_group(const short *st, const short *w) {
#if defined(__AVX512BW__) && !defined(AG_NO_SIMD)
    __m512i a = _mm512_loadu_si512((const void *)st);
    __m512i b = _mm512_loadu_si512((const void *)w);
    return _mm512_reduce_add_epi32(_mm512_madd_epi16(a, b));
#elif defined(__AVX2__) && !defined(AG_NO_SIMD)
    __m256i s = _mm256_setzero_si256();
    for (int i = 0; i < AG_GROUP; i += 16) {
        __m256i a = _mm256_loadu_si256((const __m256i *)(st + i));
        __m256i b = _mm256_loadu_si256((const __m256i *)(w + i));
        s = _mm256_add_epi32(s, _mm256_madd_epi16(a, b));
    }
    __m128i t = _mm_add_epi32(_mm256_castsi256_si128(s), _mm256_extracti128_si256(s, 1));
    t = _mm_add_epi32(t, _mm_shuffle_epi32(t, 0x4E));
    t = _mm_add_epi32(t, _mm_shuffle_epi32(t, 0xB1));
    return _mm_cvtsi128_si32(t);
#else
    int sum = 0;
    for (int i = 0; i < AG_GROUP; i++) sum += st[i] * w[i];
    return sum;
#endif
}

/*
 * `lanes` is how many are live, a multiple of AG_GROUP fixed when the model
 * is built: with no parser the structural inputs do not exist and the third
 * group is never touched, which is what keeps that mode at DaVinci's speed.
 * Skipping a group of zeros cannot change the sum.
 */
static inline I64 ag_dot(const short *st, const short *w, int lanes) {
    I64 sum = 0;
    for (int g = 0; g < lanes; g += AG_GROUP) sum += ag_dot_group(st + g, w + g);
    return sum;
}

/* ------------------------------------------------------------ the update -- */
/*
 * w += round((stretch * err) / 65536), clamped.  Written so the scalar and
 * vector forms compute the identical integer: the shift is arithmetic, the
 * rounding is the same +1 before the final halving, and the clamp is applied
 * to the 32-bit value before it is narrowed.
 */
static inline void ag_train_group(short *w, const short *st, int err) {
#if defined(__AVX512BW__) && !defined(AG_NO_SIMD)
    __m512i e  = _mm512_set1_epi32(err * 2);
    __m512i lo = _mm512_cvtepi16_epi32(_mm256_loadu_si256((const __m256i *)st));
    __m512i hi = _mm512_cvtepi16_epi32(_mm256_loadu_si256((const __m256i *)(st + 16)));
    __m512i wl = _mm512_cvtepi16_epi32(_mm256_loadu_si256((const __m256i *)w));
    __m512i wh = _mm512_cvtepi16_epi32(_mm256_loadu_si256((const __m256i *)(w + 16)));
    __m512i one = _mm512_set1_epi32(1);
    __m512i mx = _mm512_set1_epi32(AG_WMAX), mn = _mm512_set1_epi32(-AG_WMAX);
    __m512i dl = _mm512_srai_epi32(_mm512_mullo_epi32(lo, e), 16);
    __m512i dh = _mm512_srai_epi32(_mm512_mullo_epi32(hi, e), 16);
    wl = _mm512_add_epi32(wl, _mm512_srai_epi32(_mm512_add_epi32(dl, one), 1));
    wh = _mm512_add_epi32(wh, _mm512_srai_epi32(_mm512_add_epi32(dh, one), 1));
    wl = _mm512_max_epi32(mn, _mm512_min_epi32(mx, wl));
    wh = _mm512_max_epi32(mn, _mm512_min_epi32(mx, wh));
    _mm256_storeu_si256((__m256i *)w,        _mm512_cvtepi32_epi16(wl));
    _mm256_storeu_si256((__m256i *)(w + 16), _mm512_cvtepi32_epi16(wh));
#else
    for (int i = 0; i < AG_GROUP; i++) {
        int d = (st[i] * err * 2) >> 16;
        int nw = w[i] + ((d + 1) >> 1);
        if (nw > AG_WMAX) nw = AG_WMAX;
        if (nw < -AG_WMAX) nw = -AG_WMAX;
        w[i] = (short)nw;
    }
#endif
}

static inline void ag_train(short *w, const short *st, int err, int lanes) {
    for (int g = 0; g < lanes; g += AG_GROUP) ag_train_group(w + g, st + g, err);
}

#endif /* AG_MIXER_H */
