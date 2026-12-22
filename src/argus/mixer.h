// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * mixer.h - the integer logistic mixer, scalar and vectorised.
 *
 * The mixer is a dot product of stretched votes against learned weights,
 * plus one gradient step per bit.  It runs for every bit of the input, so
 * its width decides how many models the codec can afford.  hzcm did nine
 * int16 multiply-accumulates per bit, scalar.  One AVX2 instruction,
 * _mm256_madd_epi16, does sixteen, and three of them cover every input the
 * model stack has.  AVX-512 was here too and is gone: MEASURED, it was no
 * faster, and it was a third version of the same arithmetic to keep equal.
 *
 * DETERMINISM.  Vectorising a sum is normally where bit-exactness dies,
 * because floating point addition is not associative and the lane order
 * changes the result.  Integer addition IS associative, so lane order
 * cannot change this sum - provided no intermediate overflows.  That is a
 * proof obligation, not a hope, so it is enforced:
 *
 *   |stretch| <= 2047                     (the logistic table's range)
 *   |weight|  <= AG_WMAX = 32767          (clamped on every update)
 *   16 lanes * 2047 * 32767 = 1.073e9 <   2^31 - 1 = 2.147e9
 *
 * The static assertion below fails if anyone widens the mixer or raises the
 * weight clamp past that bound, and tests/determinism.sh compares a scalar
 * build against the vector build byte for byte on every corpus file.
 */
#ifndef AG_MIXER_H
#define AG_MIXER_H

#include "ag.h"

/*
 * The weight clamp is the full int16 range.  A first version clamped to
 * 16384 to be safe and that cost 0.33 % of ratio for nothing, since the
 * bound above is exact and the static assertion holds it.
 */
#define AG_WMAX 32767

#if defined(__AVX2__) && !defined(AG_NO_SIMD)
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
#define AG_GROUP 16              /* lanes per int32 accumulator */

/*
 * The bound is per GROUP, not per mixer: each group of 16 lanes is reduced
 * to its own int32, and the groups are added in 64 bits.  That is what lets
 * the mixer be as wide as it likes without halving the weight range - and the
 * grouping cannot change the result, because integer addition is
 * associative however it is parenthesised.
 */
_Static_assert((U64)AG_GROUP * 2047 * AG_WMAX < 2147483647ull,
               "a mixer group can overflow int32: lower AG_WMAX or AG_GROUP");
_Static_assert(AG_LANES % AG_GROUP == 0, "lanes must divide into groups");

/* ----------------------------------------------------------- dot product -- */

static inline I64 ag_dot(const short *st, const short *w, int lanes) {
    I64 sum = 0;
    for (int g = 0; g < lanes; g += AG_GROUP) {
#if defined(__AVX2__) && !defined(AG_NO_SIMD)
        __m256i s = _mm256_madd_epi16(_mm256_loadu_si256((const __m256i *)(st + g)),
                                      _mm256_loadu_si256((const __m256i *)(w + g)));
        __m128i t = _mm_add_epi32(_mm256_castsi256_si128(s), _mm256_extracti128_si256(s, 1));
        t = _mm_add_epi32(t, _mm_shuffle_epi32(t, 0x4E));
        t = _mm_add_epi32(t, _mm_shuffle_epi32(t, 0xB1));
        sum += _mm_cvtsi128_si32(t);
#else
        int s = 0;
        for (int i = g; i < g + AG_GROUP; i++) s += st[i] * w[i];
        sum += s;
#endif
    }
    return sum;
}

/* ------------------------------------------------------------ the update -- */
/*
 * w += round((stretch * err) / 65536), clamped.  Written so the scalar and
 * vector forms compute the identical integer: the shift is arithmetic, the
 * rounding is the same +1 before the final halving, and the clamp is applied
 * to the 32-bit value before it is narrowed.
 */
/*
 * The vector form does it in sixteen bits: st * err is a 32-bit product whose
 * rounded high half is mulhi plus the top bit of mullo, which is the scalar
 * expression below digit for digit; err fits because |err| <= 4096 * AG_MIXLR.
 * The saturating add is the upper clamp and the max is the lower one.
 */
static inline void ag_train(short *w, const short *st, int err, int lanes) {
#if defined(__AVX2__) && !defined(AG_NO_SIMD)
    const __m256i e = _mm256_set1_epi16((short)err), floor = _mm256_set1_epi16(-AG_WMAX);
    for (int i = 0; i < lanes; i += 16) {
        __m256i a = _mm256_loadu_si256((const __m256i *)(st + i));
        __m256i d = _mm256_add_epi16(_mm256_mulhi_epi16(a, e),
                                     _mm256_srli_epi16(_mm256_mullo_epi16(a, e), 15));
        __m256i v = _mm256_adds_epi16(_mm256_loadu_si256((const __m256i *)(w + i)), d);
        _mm256_storeu_si256((__m256i *)(w + i), _mm256_max_epi16(v, floor));
    }
#else
    for (int i = 0; i < lanes; i++) {
        int d = (st[i] * err * 2) >> 16;
        int nw = w[i] + ((d + 1) >> 1);
        if (nw > AG_WMAX) nw = AG_WMAX;
        if (nw < -AG_WMAX) nw = -AG_WMAX;
        w[i] = (short)nw;
    }
#endif
}

#endif /* AG_MIXER_H */
