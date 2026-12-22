// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * table.h - the context tables, where the speed actually goes.
 *
 * A bucket is one cache line and holds the fifteen counters a nibble needs
 * (the partial-nibble index runs 1..15), so all fifteen bit paths through a
 * nibble cost ONE cache miss instead of fifteen.
 *
 * The check word is the part hzcm lacked, and it is not cosmetic.  Measured
 * on Silesia, distinct contexts per available row at hzcm's 2^24 counters:
 *
 *             order 3   order 4   order 6   order 8
 *   dickens      0.0x      0.1x      0.7x      2.3x
 *   webster      0.0x      0.1x      0.8x      2.0x
 *   mozilla      3.2x      4.1x      4.9x      5.7x     (in a 10 MB sample;
 *                                                        mozilla is 51 MB,
 *                                                        so really 15-25x)
 *
 * Without a check, every one of those collisions is summed into the same
 * counters and the mixer is handed a confident vote assembled from
 * unrelated statistics.  hzcm loses to brotli on exactly one Silesia file,
 * mozilla, and that file is 32 % of all its output bytes.
 *
 * Three buckets are probed (i, i^1, i^2).  They are adjacent in memory, so
 * the hardware prefetcher covers the second and third, and a context that
 * has invested in its counters is not evicted by a one-off visitor.
 */
#ifndef AG_TABLE_H
#define AG_TABLE_H

#include "ag.h"
#include "counter.h"
#include <stdlib.h>
#include <sys/mman.h>

#define AG_SLOTS 15
typedef struct {
    U16 check;                   /* 0 = never used */
    U16 prio;                    /* how much is invested here */
    AgCounter c[AG_SLOTS];
} AgBucket;
_Static_assert(sizeof(AgBucket) == 64, "a bucket must be exactly one cache line");

typedef struct { AgBucket *b; U32 mask; U32 n; int exact; } AgTable;

/*
 * A nibble's bucket is keyed by the byte context AND by what the high
 * nibble turned out to be, which is 17 states: one at the byte boundary and
 * sixteen after four bits.  An exact table therefore holds nctx * 17
 * buckets and is indexed directly, with no hash and no check word, so it
 * cannot collide at all.  Only orders 0 and 1 are small enough to be worth
 * it: order 2 would need 68 MiB for a table a hashed one covers without
 * collisions anyway, since 65 536 contexts never fill a million buckets.
 */
#define AG_NIBSTATE 17

/*
 * Aligned, because calloc is not: a large calloc starts sixteen bytes into
 * its first page, and every "one cache line" bucket then lay across two.  A
 * big table also asks for huge pages, since a lookup is a random access and
 * otherwise pays for a page walk as well as the miss.  Every bucket is
 * written here, so huge pages cost no memory that would not be used anyway.
 */
static int ag_table_fill(AgTable *t, size_t n) {
    const size_t bytes = n * sizeof(AgBucket), huge = (size_t)2 << 20;
    void *p = NULL;
    if (posix_memalign(&p, bytes >= huge ? huge : 64, bytes)) p = NULL;
    t->b = (AgBucket *)p;
    t->n = (U32)n;
    if (!p) return 0;
#ifdef MADV_HUGEPAGE
    if (bytes >= huge) madvise(p, bytes, MADV_HUGEPAGE);     /* a wish only */
#endif
    AgBucket fresh = { 0 };                   /* unused, every p in the middle */
    for (int j = 0; j < AG_SLOTS; j++) { fresh.c[j].p = 32768; fresh.c[j].pf = 128; }
    for (size_t i = 0; i < n; i++) t->b[i] = fresh;
    return 1;
}
static int ag_table_alloc_exact(AgTable *t, U32 nctx) {
    t->mask = 0;
    t->exact = 1;
    return ag_table_fill(t, (size_t)nctx * AG_NIBSTATE);
}
static int ag_table_alloc(AgTable *t, int bucket_log, int exact) {
    t->mask = (U32)(((size_t)1 << bucket_log) - 1);
    t->exact = exact;
    return ag_table_fill(t, (size_t)1 << bucket_log);
}
static void ag_table_free(AgTable *t) { free(t->b); t->b = NULL; }

/*
 * Find the bucket for a context hash.  An exact table is addressed
 * directly: orders 1 and 2 have 256 and 65 536 contexts, which fit without
 * hashing, so they can never collide and need no check at all.  On Silesia
 * text, order 3 needs only 21 000 of the million rows hzcm gives it, so
 * hashing it was pure loss.
 */
static inline AgBucket *ag_table_exact(AgTable *t, U32 idx) {
    return &t->b[idx < t->n ? idx : 0];
}

static inline U64 ag_table_mix(U32 h) { return (U64)h * 0x9E3779B97F4A7C15ull; }

/*
 * Ask for all three places a context can be in, well before it is looked up.
 * Prefetching just before the lookup, as a first version did, only started
 * the misses the next line then waited for.
 */
static inline void ag_table_prefetch(const AgTable *t, U32 h) {
    U32 i = (U32)(ag_table_mix(h) >> 24) & t->mask;
    for (U32 j = 0; j < 3; j++) __builtin_prefetch(&t->b[(i ^ j) & t->mask], 1, 3);
}

static inline AgBucket *ag_table_find(AgTable *t, U32 h) {
    /*
     * Index and check must come from DISJOINT bits of a well-mixed value.
     * Taking the index from the low bits and the check from bits 16..31 of
     * the same 32-bit hash, as a first version did, means two contexts that
     * collide in the index already agree on part of the check - which is
     * precisely the case the check exists to catch.
     */
    U64 x = ag_table_mix(h);
    U32 i = (U32)(x >> 24) & t->mask;
    U16 chk = (U16)((x >> 48) | 1);          /* never 0, which means empty */
    AgBucket *best = NULL;
    int bestprio = 1 << 30;
    for (int j = 0; j < 3; j++) {
        AgBucket *b = &t->b[(i ^ (U32)j) & t->mask];
        if (b->check == chk) {                /* ours; it has earned a visit */
            if (b->prio < 0xffff) b->prio++;
            return b;
        }
        if (b->check == 0) {                  /* free, take it */
            b->check = chk; b->prio = 1;
            return b;
        }
        if (b->prio < bestprio) { bestprio = b->prio; best = b; }
    }
    /* All three belong to someone else: evict the least invested one. */
    best->check = chk;
    best->prio = 1;
    for (int j = 0; j < AG_SLOTS; j++) {
        best->c[j].p = 32768; best->c[j].n = 0; best->c[j].pf = 128;
    }
    return best;
}

#endif /* AG_TABLE_H */
