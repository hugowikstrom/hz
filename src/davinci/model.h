// SPDX-License-Identifier: GPL-2.0-only
/*
 * model.h - the model stack, the mixer, and one bit.
 *
 * Nothing here transmits anything.  The decoder runs the same models in the
 * same order with the same updates, which is why a single function serves
 * both directions: any divergence between two copies of this loop shows up
 * as corruption, not as a worse ratio.
 *
 * All hashed models share ONE table.  Different models have very different
 * numbers of live contexts - order 2 has at most 65 536 of them while order
 * 16 has one per byte of input - so giving each its own fixed slice wastes
 * most of the memory on the short orders and starves the long ones.  One
 * table with a check word per bucket lets them compete for it instead.
 */
#ifndef DV_MODEL_H
#define DV_MODEL_H

#include "dv.h"
#include "coder.h"
#include "counter.h"
#include "table.h"
#include "mixer.h"

/* ---------------------------------------------------------- model set 1 -- */

#define DV_MAXORD 32

/* The inputs, in mixer order.  Orders 0 and 1 are exact tables (17 and 4352
 * buckets): collision-free for a few hundred kilobytes. */
enum {
    DV_M_O0, DV_M_O1, DV_M_O2, DV_M_O3, DV_M_O4, DV_M_O6, DV_M_O8,
    DV_M_O12, DV_M_O16,
    DV_M_WORD,
    DV_M_SP23,        /* bytes at -2 and -3: ignores a noisy last byte */
    DV_M_SP13,        /* bytes at -1 and -3 */
    DV_M_SPHI,        /* the high nibbles of the last four bytes */
    DV_M_STRIDE,      /* the byte one record back, record length detected */
    DV_M_STRIDE2,     /* one and two records back */
    DV_M_COL,         /* which column of the record we are in, plus that
                       * column's previous value: a table's third field has
                       * its own alphabet, and an order-N context cannot see
                       * that because the fields before it keep changing */
    DV_M_COLB,        /* the column, plus the byte immediately before */
    DV_M_RUN,         /* the byte being repeated and how long the run is */
    DV_M_IND1,        /* INDIRECT: the last four bytes that followed this
                       * same single byte, used as a context in their own
                       * right.  A direct model asks "what follows ab?"; an
                       * indirect one asks "when the four bytes after ab
                       * looked like this, what came next?", which
                       * generalises across contexts that behave alike.
                       * Worth -13 % on ooffice.
                       *
                       * MEASURED AND REMOVED: the same trick keyed on three
                       * bytes, on the record column and on the current word
                       * added six more inputs for 0.00 %.  Indirection pays
                       * once, on a short context; a long one already has
                       * too few repeats for the history to generalise. */
    DV_M_IND2,        /* the same, keyed on the last two bytes */
    DV_M_WORD2,       /* the previous word plus the word begun so far */
    DV_NDIR,
    DV_M_MATCH = DV_NDIR,
    DV_M_MATCH2,                 /* the same idea on a much longer key */
    DV_NVOTE                     /* one vote per model */
};
/*
 * Each direct model contributes TWO inputs: its estimate, and how far its
 * fast estimate has run ahead of its slow one.  The second costs no cache
 * miss, because both live in the counter already fetched.
 */
#define DV_NMOD (DV_NVOTE + DV_NDIR)

static const signed char DV_ORDER_OF[DV_NDIR] = {
    0, 1, 2, 3, 4, 6, 8, 12, 16,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1
};
/*
 * MEASURED AND REJECTED - three attempts at the same idea, so that nobody
 * spends a second night on it.  The idea: a counter that has seen two bits
 * and reads 0.83 is overconfident, systematically and in the same direction
 * every time, because it starts at a half and moves by 2/(n+3) while the
 * honest answer from one observation is Laplace's 2/3.  Every model does
 * this in every context it has just met, and the mixer cannot tell an
 * overconfident new context from a well-earned certainty.
 *
 *   1. A LEARNED CALIBRATION MAP per model, 32 buckets of probability x 8 of
 *      observation count - lpaq's StateMap, keyed on the counter instead of
 *      on a bit history.  As a replacement for the counter: +0.38 %, because
 *      it quantises a converged counter into 32 buckets and throws away the
 *      resolution that made it good.  As a CORRECTION, the difference
 *      between map and counter: -0.25 %, and it won on every file.  It also
 *      cost 41 % of the running time - dickens 32.8 s to 46.1 s.
 *   2. A FIXED shrink by n/(n+2), the same correction in closed form, one
 *      multiply and no memory at all: +0.31 %.  The right shrink differs per
 *      model and per confidence; an analytic guess at it is worse than
 *      nothing.
 *   3. The shrunk value as a SECOND VIEW alongside the raw one: -0.07 % for
 *      +3 % time.
 *
 * In the currency this project uses - size won per unit of time spent - the
 * best of the three scores 0.023, against 0.061 for the APM chain, 0.078 for
 * the fifth mixer and 13.8 for training the mixer at all.  Four times the
 * table memory scores 0.0125, so the budget is better spent even there.  The
 * bias is real and the correction works; it is simply the most expensive way
 * to buy a quarter of a percent that this codec has been offered.
 *
 * MEASURED AND REMOVED, so nobody spends a day on it twice: a column DELTA
 * context - the difference between the last two values in this column, which
 * should catch a star catalogue's steadily climbing coordinates - gained
 * 0.04 % on sao and cost 0.19 % on dickens and 0.23 % on webster, for +0.04 %
 * overall.  An input that is useless on most data does not merely fail to
 * help, it dilutes the mixer for everything else.
 */
#define DV_IS_EXACT(i) ((i) == DV_M_O0 || (i) == DV_M_O1)

/* Odd multipliers, one per order, so no two models share a hash. */
static const U32 DV_PRIME[DV_MAXORD + 1] = {
    0x9E3779B1u, 0x85EBCA77u, 0xC2B2AE3Du, 0x27D4EB2Fu, 0x165667B1u,
    0x9E3779B9u, 0x7FEB352Du, 0x846CA68Bu, 0xD2B74407u, 0xA24BAED5u,
    0xBF58476Du, 0x94D049BBu, 0x2545F491u, 0x6F4F2F1Du, 0xDE3B2A5Fu,
    0x1B873593u, 0xCC9E2D51u, 0x9E3779B7u, 0x6A09E667u, 0xBB67AE85u,
    0x3C6EF373u, 0xA54FF53Bu, 0x510E527Fu, 0x9B05688Du, 0x1F83D9ABu,
    0x5BE0CD19u, 0xC67178F3u, 0x748F82EFu, 0x78A5636Fu, 0x84C87815u,
    0x8CC70209u, 0x90BEFFFBu, 0xA4506CEBu
};

#ifndef DV_MORD
/*
 * The first match model's key.  hzcm used six bytes, and on dickens an
 * order-6 match is live for 87 % of all bytes while predicting the next byte
 * correctly only 4.7 % of the time: six bytes of English coincide by chance.
 * That argument sent this to eight - and it was only half the argument.
 *
 * With a second match model keyed on thirty-two bytes covering the repeats
 * that are certain, the first one is free to be the noisy wide net it is good
 * at, and the mixer has a reliable vote to weigh it against.  MEASURED, sum
 * over dickens, ooffice, nci and sao:
 *
 *    4 bytes  8 876 032      6 bytes  8 874 717
 *    5 bytes  8 868 836      8 bytes  8 880 215
 *
 * Five.  The two models want opposite things, which is why one model could
 * never be set right: ooffice and nci want a wide net, prose wants a sharp
 * one, and neither answer was available until there were two nets.
 */
#define DV_MORD 5
#endif
#ifndef DV_MORD2
/*
 * The second match model's key, and it is deliberately enormous.
 *
 * The first match model keys on eight bytes, which is as sharp as prose
 * allows.  The second one asks a different question: not "has this happened
 * before" but "are we inside a long repeat".  MEASURED by sweeping the key:
 *
 *            xml        nci     dickens
 *   12    320 637  1 236 530   2 128 048
 *   16    319 181  1 234 508   2 128 884
 *   24    316 692  1 153 934   2 129 577
 *   32    315 284  1 154 003   2 129 734
 *   48    315 078  1 157 307   2 129 813
 *
 * nci falls 6.5 % between sixteen bytes and twenty-four, and xml keeps
 * falling to thirty-two.  Firing rarely and being right beats firing often
 * and being unsure, which is the same lesson the order-6 measurement taught
 * in the other direction - and prose is indifferent either way, because
 * thirty-two bytes of English never repeat at all.
 */
#define DV_MORD2 32
#endif
#ifndef DV_MIXLR
#define DV_MIXLR 6               /* mixer learning rate, hzcm's value */
#endif
/*
 * The final blend.  hzcm combined its two refinement stages with the fixed
 * ratio (pr + pr1 + 2*pr2) / 4, and lpaq uses 3:1 toward each stage in turn.
 * Both are guesses at a quantity that differs per file and per position, so
 * DaVinci learns it: a second mixing layer over the raw mix and the three
 * refinements, with a bias input so it can also shift the result.
 */
/*
 * FOUR mixers, not one.
 *
 * A single mixer has one weight set per situation, and it picks the
 * situation by one context - here the partial byte and the match length.
 * That forces one compromise: a model that is worth everything on markup and
 * nothing on prose gets a single weight for both.  The model-count curve on
 * dickens shows what it costs - thirteen models beat twenty-one by 0.26 %,
 * because the last eight dilute a mixer that cannot learn to ignore them in
 * one place and trust them in another.
 *
 * So the votes are mixed five times over, each weighted by a different
 * question about where we are: the partial byte and the match length; the
 * previous byte; the position in the record; the state of the match; the two
 * previous bytes.  The learned layer above then decides which of the five
 * readings to believe, per partial byte and bit position.  This is paq8's
 * arrangement, and it is affordable here for a reason the ablation measured:
 * the dot product is 2.5 % of the running time and its training 0.5 %, while
 * the models they weigh cost 0.9 s each.
 *
 * MEASURED, on dickens+xml+sao+ooffice whole, against one mixer:
 *
 *     4 mixers   -1.17 %   +15 % time   (added: previous byte, column, match)
 *     5 mixers   -1.28 %   +21 %        (added: the two previous bytes)
 *     6 mixers   -1.29 %   +26 %        (added: the current word - 0.01 %)
 *
 * Five is where the curve flattens.  The sixth selector was the word hash,
 * which the word models already carry, so it asked a question that had
 * already been answered.
 */
#define DV_NMIX 5
#define DV_NFINAL (DV_NMIX + 4)      /* the mixers, three APMs, one bias */

#ifndef DV_STRIDE_MAX
#define DV_STRIDE_MAX 64         /* longest record length detected */
#endif
#ifndef DV_STRIDE_EVERY
#define DV_STRIDE_EVERY 1024     /* how often the record length is re-decided.
                                  * Periodic and counted, never timed, so the
                                  * decoder decides at the same bytes. */
#endif

typedef struct {
    DvTable shared;              /* every hashed model lives here */
    DvTable ex0, ex1;            /* orders 0 and 1, exact */
    U32 h[DV_MAXORD + 1];        /* chained hash of the last k bytes */
    U32 wordh;
    U32 ctx[DV_NDIR];            /* this byte's context hash per model */
    DvBucket *bk[DV_NDIR];
    U8  seen[4096], serial;      /* spots two models in one bucket, below */
    int shared_slot;

    U8  *buf; U32 bufmask; U32 pos;
    U64 c8;                      /* the eight most recent bytes */

    U32 *mindex; U32 mmask;
    U32 mpos; int mlen;
    U32 *mindex2;
    U32 mpos2; int mlen2;
    DvCounter mp[64][2];
    DvCounter mp2[64][2];

    U32 stride_hit[DV_STRIDE_MAX + 1];
    U32 lastpos[256];            /* where each byte value was last seen */
    int stride, stride2;
    U32 colnow;                  /* this byte's column, for mixer 2 */
    U32 runlen; U8 runbyte;
    U32 ind1[256];               /* history of what followed each byte */
    U32 *ind2;                   /* the same for each byte pair */
    U32 word_prev;

    short (*weight)[DV_LANES];        /* mixer 0 */
    short (*wx[DV_NMIX])[DV_LANES];   /* all four, wx[0] == weight */
    U32 nwx[DV_NMIX];
    U32 nweight;
    DvApm apm1, apm2, apm3;
    short (*w2)[DV_GROUP];      /* the second mixing layer */

    U32 c0, c0n;
    int bitpos;
} DvModel;

static void dv_set_buckets(DvModel *m);

/* ------------------------------------------------------------- lifetime -- */

/*
 * Every size is a function of the block length and the level only, both of
 * which are in the header, so the decoder derives exactly the same sizes.
 * Nothing is sized from free memory, the thread count or the host, because
 * all three differ between two machines that must produce the same bytes.
 */
/*
 * Table size.  A bucket is claimed per (context, nibble state), so a long
 * order wants roughly two buckets per input byte and can never have them:
 * 2 MB of input would ask for 1.2 GB.  Collisions are therefore inevitable
 * and the check word plus eviction is what makes them harmless.  What the
 * size still decides is how much of the table is live, so it is capped both
 * by the level and by the input.  MEASURED: cutting the table from one
 * bucket per input byte to a quarter of one cost 2.6 % on dickens and 3.2 %
 * on webster, so the table is worth its cache misses and the rule is one
 * bucket per byte up to the level's cap.
 */
#ifndef DV_BPB_SHIFT
#define DV_BPB_SHIFT 0           /* buckets per input byte, as a shift */
#endif
static int dv_bucket_log(U64 n, int max_log) {
    int b = 12;                                  /* 4096 buckets = 256 KiB */
    while (b < max_log && ((U64)1 << b) < (n << DV_BPB_SHIFT)) b++;
    return b;
}

static void dv_model_free(DvModel *m) {
    dv_table_free(&m->shared); dv_table_free(&m->ex0); dv_table_free(&m->ex1);
    free(m->buf); free(m->mindex); free(m->mindex2); free(m->ind2);
    for (int j = 0; j < DV_NMIX; j++) free(m->wx[j]);
    free(m->apm1.t); free(m->apm2.t); free(m->apm3.t); free(m->w2);
    free(m);
}

static DvModel *dv_model_new(U64 blocklen, int level) {
    DvModel *m = (DvModel *)calloc(1, sizeof *m);
    if (!m) return NULL;

    /* level 6 -> 2^21 buckets = 128 MiB for the whole model stack. */
/*
 * The level ladder.  MEASURED on a whole 10 MB file, which is the only size
 * that tells the truth here: 32 MiB of table gives 2 331 934 bytes, 128 MiB
 * gives 2 216 963, 256 MiB gives 2 182 472 and 512 MiB gives 2 160 485.
 * That is 2.5 % between the old default and this one.
 *
 * A first version read the curve off 2 MB samples instead and concluded that
 * four times the memory was worth 0.19 %, because a 2 MB input never fills
 * even the small table.  Measuring a codec on samples that fit in its tables
 * measures the samples.
 *
 * Level 6 is the default and asks for 512 MiB, the same as hzcm used; level
 * 1 asks for 16 MiB and level 9 for 4 GiB.  The table is still capped by the
 * input length, so a small file never allocates the whole ladder.
 */
#ifndef DV_MEMLOG_BASE
#define DV_MEMLOG_BASE 17
#endif
    int max_log = DV_MEMLOG_BASE + (level < 1 ? 1 : level > 9 ? 9 : level);
    int hb = dv_bucket_log(blocklen, max_log);
    if (!dv_table_alloc(&m->shared, hb, 0)
        || !dv_table_alloc_exact(&m->ex0, 1)
        || !dv_table_alloc_exact(&m->ex1, 256)) { dv_model_free(m); return NULL; }

    U32 bl = 16;
    while (bl < 31 && ((U64)1 << bl) < blocklen) bl++;
    m->bufmask = ((U32)1 << bl) - 1;
    m->buf = (U8 *)calloc((size_t)m->bufmask + 1, 1);

    int mlog = DV_MATCH_LOG;
    while (mlog > 12 && ((U64)1 << (mlog - 1)) > blocklen) mlog--;
    m->mmask = ((U32)1 << mlog) - 1;
    m->mindex = (U32 *)calloc((size_t)m->mmask + 1, sizeof(U32));
    m->mindex2 = (U32 *)calloc((size_t)m->mmask + 1, sizeof(U32));
    m->ind2 = (U32 *)calloc(1u << 16, sizeof(U32));   /* 256 KiB */

    /* One weight set per (partial byte, match-length bucket): a long running
     * match changes what every other vote is worth. */
    m->nweight = 256 * 4;
    m->nwx[0] = 256 * 4;       /* partial byte x match-length bucket */
    m->nwx[1] = 256 * 8;       /* previous byte x bit position */
    m->nwx[2] = 64 * 8;        /* column in the record x bit position */
    m->nwx[3] = 32 * 3 * 8;    /* match state x bit position */
    m->nwx[4] = 256 * 8;       /* the two previous bytes, hashed */
    for (int j = 0; j < DV_NMIX; j++) {
        m->wx[j] = (short (*)[DV_LANES])calloc(m->nwx[j], sizeof(*m->weight));
        if (!m->wx[j]) { dv_model_free(m); return NULL; }
    }
    m->weight = m->wx[0];
    if (!m->buf || !m->mindex || !m->mindex2 || !m->weight || !m->ind2) {
        dv_model_free(m); return NULL;
    }

    /*
     * Weights start at an equal share rather than at zero: with zero the
     * first thousands of bits are coded at p=0.5 while the mixer finds its
     * feet, which is pure loss on small inputs.
     */
    /*
     * The votes start at an equal share; with zero weights the first
     * thousands of bits are coded at p=0.5 while the mixer finds its feet,
     * which is pure loss on small inputs.  The disagreement inputs start at
     * zero instead: they are a correction, not a prediction, and should earn
     * their weight rather than be assumed.
     */
    short w0 = (short)(65536 / DV_NVOTE);
    for (int j = 0; j < DV_NMIX; j++)
        for (U32 i = 0; i < m->nwx[j]; i++)
            for (int v = 0; v < DV_NVOTE; v++) m->wx[j][i][v] = w0;

    /*
     * apm3 is keyed on the match state, which is what mcm found worth doing:
     * when a long match is running and the bit disagrees with it, that is
     * exactly the moment the raw mix is most overconfident.
     */
    if (!dv_apm_alloc(&m->apm1, 1024) || !dv_apm_alloc(&m->apm2, 4096)
        || !dv_apm_alloc(&m->apm3, 32 * 3 * 8)) { dv_model_free(m); return NULL; }
    m->w2 = (short (*)[DV_GROUP])calloc(256 * 8, sizeof(*m->w2));
    if (!m->w2) { dv_model_free(m); return NULL; }
    short f0 = (short)(65536 / DV_NFINAL);
    for (U32 i = 0; i < 256 * 8; i++)
        for (int j = 0; j < DV_NFINAL; j++) m->w2[i][j] = f0;
    for (int i = 0; i < 64; i++) for (int j = 0; j < 2; j++) {
        m->mp[i][j].p = 32768;  m->mp[i][j].n = 0;  m->mp[i][j].pf = 128;
        m->mp2[i][j].p = 32768; m->mp2[i][j].n = 0; m->mp2[i][j].pf = 128;
    }
    m->stride = 1; m->stride2 = 2;
    m->c0 = 1; m->c0n = 1;
    dv_set_buckets(m);
    return m;
}

/* ------------------------------------------------------------- one nibble -- */
/*
 * The bucket moves at every nibble boundary: the low nibble gets a bucket of
 * its own, keyed by what the high nibble turned out to be.  Fifteen bit
 * paths then share one cache line.
 */
/*
 * DV_DROPMASK silences a set of models and their table traffic both, so a
 * trimmed set is measurably faster and not merely quieter.  It is
 * instrumentation, not a feature: it is how the leave-one-out table in the
 * README was measured, and it defaults to changing nothing.
 */
#ifndef DV_DROPMASK
#define DV_DROPMASK 0u
#endif
#define DV_DROPPED(i) ((DV_DROPMASK >> (i)) & 1u)
static DvBucket dv_void_bucket;

static inline int dv_wordch(U8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
/*
 * One bit before a nibble ends, seven bits of eight are known and the last is
 * predicted (or known, when encoding), so the next nibble's buckets can be on
 * their way while that bit is coded.  A wrong guess costs a prefetch and
 * nothing else: nothing here is written, so no output depends on it.
 */
static void dv_prefetch_nibble(const DvModel *m, U32 nib) {
    const U32 salt = nib * 0x85EBCA6Bu;
    for (int i = DV_M_O1 + 1; i < DV_NDIR; i++)
        dv_table_prefetch(&m->shared, m->ctx[i] + salt);
}
/* The same across the byte boundary, for the contexts that miss: the high
 * orders, the words and the match indices.  Must mirror dv_byte(). */
static void dv_prefetch_byte(const DvModel *m, U8 c) {
#define DV_HASH(k) ((m->h[(k) - 1] + c + 1) * DV_PRIME[k])
    for (int i = DV_M_O2; i <= DV_M_O16; i++)
        dv_table_prefetch(&m->shared, DV_HASH(DV_ORDER_OF[i]));
    U32 word = dv_wordch(c) ? m->wordh * 0x6F4F2F1Du + c + 1 : 0;
    U32 prev = !word && m->wordh ? m->wordh : m->word_prev;
    dv_table_prefetch(&m->shared, word * 0x2545F491u + 0x9E3779B1u);
    dv_table_prefetch(&m->shared, (word ^ (prev * 0x1B873593u)) * 0xCC9E2D51u + 0xBBu);
    dv_table_prefetch(&m->shared, ((U32)((m->c8 << 8) | c) & 0xF0F0F0F0u) * 0x27220A95u + 0x33u);
    U32 a = DV_HASH(DV_MORD), b = DV_HASH(DV_MORD2);
    __builtin_prefetch(&m->mindex[(a ^ (a >> 15)) & m->mmask], 1, 3);
    __builtin_prefetch(&m->mindex2[(b ^ (b >> 13)) & m->mmask], 1, 3);
    __builtin_prefetch(&m->ind2[((m->c8 & 0xff) << 8) | c], 1, 3);
#undef DV_HASH
}
static void dv_set_buckets(DvModel *m) {
    U32 nib = m->c0;                         /* 1 at byte start, 16..31 later */
    U32 nibsel = nib == 1 ? 0 : nib - 15;    /* 0..16 */
    U32 salt = nibsel ? nib * 0x85EBCA6Bu : 0;
    for (int i = 0; i < DV_NDIR; i++) {
        if (DV_DROPPED(i)) {
            m->bk[i] = &dv_void_bucket;
        } else if (i == DV_M_O0) {
            m->bk[i] = dv_table_exact(&m->ex0, nibsel);
        } else if (i == DV_M_O1) {
            m->bk[i] = dv_table_exact(&m->ex1, (U32)(m->c8 & 0xff) * DV_NIBSTATE + nibsel);
        } else {
            m->bk[i] = dv_table_find(&m->shared, m->ctx[i] + salt);
        }
    }
    /*
     * Two models can land in ONE bucket: equal check words from different
     * contexts.  Its counter must then be trained twice in a row, which a
     * vector cannot do, so such a nibble takes the scalar path.  A stamp per
     * bucket number finds every such pair; a false alarm only costs time.
     */
    m->serial++; m->shared_slot = 0;
    for (int i = DV_M_O1 + 1; i < DV_NDIR; i++) {
        if (DV_DROPPED(i)) { m->shared_slot = 1; continue; }
        U8 *s = &m->seen[(size_t)(m->bk[i] - m->shared.b) & 4095];
        m->shared_slot |= *s == m->serial;
        *s = m->serial;
    }
}

/* ---------------------------------------------------------------- one bit -- */

static int dv_bit(DvModel *m, DvCoder *k, int encode, int bit_in) {
    DvCounter *slot[DV_NVOTE], *bank[DV_NDIR + 6];
    short st[DV_LANES] = { 0 };
    int si = (int)(m->c0n & 15) - 1;         /* 0..14 within the bucket */

    for (int i = 0; i < DV_NDIR; i++) slot[i] = &m->bk[i]->c[si];
    dv_bank_votes(slot, DV_NDIR, st, st + DV_NVOTE);
    for (int i = DV_NMOD; i < DV_LANES; i++) st[i] = 0;

    /* The match model: the bit the earlier occurrence predicts, if any. */
    int mbit = -1;
    if (m->mlen > 0) {
        U32 predicted = m->buf[m->mpos & m->bufmask];
        if ((U32)((predicted | 256) >> (8 - m->bitpos)) == m->c0)
            mbit = (int)(predicted >> (7 - m->bitpos)) & 1;
        else
            m->mlen = 0;                     /* broke mid-byte */
    }
    int mbucket = m->mlen > 31 ? 31 : m->mlen;
    if (mbit >= 0) {
        slot[DV_M_MATCH] = &m->mp[mbucket * 2 + mbit][0];
        /*
         * The counter learns how often a match of this length is right, so a
         * one-byte match contributes a correctly weak vote and a 40-byte
         * match a strong one.  The sign follows the predicted bit.
         */
        st[DV_M_MATCH] = (short)(mbit ? DV_STRETCH[dv_ctr_p(slot[DV_M_MATCH])]
                                      : -DV_STRETCH[dv_ctr_p(slot[DV_M_MATCH])]);
    } else {
        slot[DV_M_MATCH] = &m->mp[0][1];
        st[DV_M_MATCH] = 0;
    }

    int mbit2 = -1;
    if (m->mlen2 > 0) {
        U32 predicted = m->buf[m->mpos2 & m->bufmask];
        if ((U32)((predicted | 256) >> (8 - m->bitpos)) == m->c0)
            mbit2 = (int)(predicted >> (7 - m->bitpos)) & 1;
        else
            m->mlen2 = 0;
    }
    int mbucket2 = m->mlen2 > 31 ? 31 : m->mlen2;
    if (mbit2 >= 0) {
        slot[DV_M_MATCH2] = &m->mp2[mbucket2 * 2 + mbit2][0];
        st[DV_M_MATCH2] = (short)(mbit2 ? DV_STRETCH[dv_ctr_p(slot[DV_M_MATCH2])]
                                        : -DV_STRETCH[dv_ctr_p(slot[DV_M_MATCH2])]);
    } else {
        slot[DV_M_MATCH2] = &m->mp2[0][1];
        st[DV_M_MATCH2] = 0;
    }

    U32 mstate0 = (U32)(mbucket * 3 + (mbit < 0 ? 0 : mbit + 1));
    U32 wsel[DV_NMIX];
    wsel[0] = (m->c0 & 255) + 256u * (U32)(m->mlen == 0 ? 0 : m->mlen < 8 ? 1
                                         : m->mlen < 24 ? 2 : 3);
    wsel[1] = (U32)(m->c8 & 0xff) * 8u + (U32)m->bitpos;
    wsel[2] = (m->colnow & 63u) * 8u + (U32)m->bitpos;
    wsel[3] = mstate0 * 8u + (U32)m->bitpos;
    wsel[4] = (((U32)(m->c8 & 0xffffu) * 0x9E3779B1u) >> 24) * 8u + (U32)m->bitpos;
    short *w[DV_NMIX];
    int prm[DV_NMIX];
    for (int j = 0; j < DV_NMIX; j++) {
        w[j] = m->wx[j][wsel[j]];
        prm[j] = dv_squash(dv_dot(st, w[j], DV_LANES) >> 16);
    }
    int pr = prm[0];

    int lo1, lo2, lo3;
    int pr1 = dv_apm_p(&m->apm1, pr, m->c0 & 1023, &lo1);
    int pr2 = dv_apm_p(&m->apm2, pr, (U32)(((m->c8 & 0xff) << 4) | (m->c0 & 15)), &lo2);
    int pr3 = dv_apm_p(&m->apm3, pr, mstate0 * 8 + (U32)m->bitpos, &lo3);

    short f[DV_GROUP] = { 0 };
    for (int j = 0; j < DV_NMIX; j++) f[j] = DV_STRETCH[prm[j]];
    f[DV_NMIX + 0] = DV_STRETCH[pr1];
    f[DV_NMIX + 1] = DV_STRETCH[pr2];
    f[DV_NMIX + 2] = DV_STRETCH[pr3];
    f[DV_NMIX + 3] = 256;                /* bias */
    short *w2 = m->w2[(m->c0 & 255) * 8 + (U32)m->bitpos];
    int prf = dv_squash(dv_dot(f, w2, DV_GROUP) >> 16);
    int final = prf;
    if (final < 1) final = 1;
    if (final > 4094) final = 4094;

    if ((m->bitpos & 3) == 3) {
        U32 next = (m->c0 << 1) | (U32)(encode ? bit_in : final >> 11);
        if (m->bitpos == 3) dv_prefetch_nibble(m, next);
        else dv_prefetch_byte(m, (U8)next);
    }

    int bit;
    if (encode) { bit = bit_in; dv_encode(k, final, bit); }
    else bit = dv_decode(k, final);

    /* Train both layers against their own error, then every vote. */
    dv_train(w2, f, ((bit << 12) - prf) * DV_MIXLR, DV_GROUP);
    for (int j = 0; j < DV_NMIX; j++)
        dv_train(w[j], st, ((bit << 12) - prm[j]) * DV_MIXLR, DV_LANES);
    for (int i = 0; i < DV_NDIR; i++) bank[i] = slot[i];
    bank[DV_NDIR + 0] = &m->apm1.t[lo1]; bank[DV_NDIR + 1] = bank[DV_NDIR + 0] + 1;
    bank[DV_NDIR + 2] = &m->apm2.t[lo2]; bank[DV_NDIR + 3] = bank[DV_NDIR + 2] + 1;
    bank[DV_NDIR + 4] = &m->apm3.t[lo3]; bank[DV_NDIR + 5] = bank[DV_NDIR + 4] + 1;
    if (m->shared_slot) for (int i = 0; i < DV_NDIR + 6; i++) dv_ctr_update(bank[i], bit);
    else dv_bank_update(bank, DV_NDIR + 6, bit);
    if (mbit >= 0) dv_ctr_update(slot[DV_M_MATCH], bit == mbit);
    if (mbit2 >= 0) dv_ctr_update(slot[DV_M_MATCH2], bit == mbit2);

    if (mbit >= 0 && bit != mbit) m->mlen = 0;
    if (mbit2 >= 0 && bit != mbit2) m->mlen2 = 0;

    m->c0 = (m->c0 << 1) | (U32)bit;
    m->c0n = (m->c0n << 1) | (U32)bit;
    m->bitpos++;
    if (m->bitpos == 4) { m->c0n = 1; dv_set_buckets(m); }
    return bit;
}

/* --------------------------------------------------------------- one byte -- */

static inline U8 dv_at(const DvModel *m, U32 back) {
    return m->buf[(m->pos - back) & m->bufmask];
}

/*
 * Record length detection.  For every candidate length the model counts how
 * often the byte one record back equalled this byte; every DV_STRIDE_EVERY
 * bytes the best two win.  It is a count, not a clock, so the decoder
 * re-decides at exactly the same byte positions.
 *
 * This is what a container-level "record transform" would do, except that it
 * follows the data as it changes instead of being decided once per file -
 * which is why it belongs in the inner algorithm.
 */
static void dv_pick_stride(DvModel *m) {
    U32 b1 = 0, b2 = 0;
    int s1 = 1, s2 = 2;
    for (int s = 1; s <= DV_STRIDE_MAX; s++) {
        U32 v = m->stride_hit[s];
        if (v > b1) { b2 = b1; s2 = s1; b1 = v; s1 = s; }
        else if (v > b2) { b2 = v; s2 = s; }
        m->stride_hit[s] = v >> 1;     /* halve, so old evidence fades */
    }
    m->stride = s1;
    m->stride2 = s2 == s1 ? (s1 == 1 ? 2 : 1) : s2;
}

static void dv_byte(DvModel *m, U8 c) {
    /*
     * Evidence for a record length, in constant time: the distance back to
     * the previous occurrence of this same byte value.  In a table of fixed
     * width that distance is the row width far more often than chance, and
     * the vote accumulates.  Comparing all 64 candidate lengths per byte
     * would measure the same thing and cost 64 loads a byte, which is more
     * than the rest of the model put together.
     */
    U32 d = m->pos - m->lastpos[c];
    if (m->lastpos[c] && d <= DV_STRIDE_MAX) m->stride_hit[d]++;
    m->lastpos[c] = m->pos;

    if (m->pos && c == m->runbyte) { if (m->runlen < 0xffffffffu) m->runlen++; }
    else { m->runbyte = c; m->runlen = 0; }

    m->buf[m->pos & m->bufmask] = c;
    m->pos++;
    m->c8 = (m->c8 << 8) | c;

    if ((m->pos & (DV_STRIDE_EVERY - 1)) == 0) dv_pick_stride(m);

    /* Word model: identifier characters extend the hash, anything else ends
     * the word. */
    if (dv_wordch(c)) {
        m->wordh = m->wordh * 0x6F4F2F1Du + c + 1;
    } else {
        if (m->wordh) m->word_prev = m->wordh;   /* remember the word just ended */
        m->wordh = 0;
    }

    /*
     * Chained hashes: the last k bytes ending here are the last k-1 bytes
     * ending at the previous position plus this one.  One multiply per order
     * per byte, where hzcm recomputed every order from scratch and paid
     * about twenty-four.
     */
    U32 old[DV_MAXORD];
    memcpy(old, m->h, sizeof old);
    for (int i = 0; i < DV_MAXORD; i++) m->h[i + 1] = (old[i] + c + 1) * DV_PRIME[i + 1];

    for (int i = 0; i < DV_NDIR; i++) {
        int ord = DV_ORDER_OF[i];
        if (ord >= 0) m->ctx[i] = m->h[ord];
    }
    m->ctx[DV_M_WORD] = m->wordh * 0x2545F491u + 0x9E3779B1u;
    m->ctx[DV_M_SP23] = ((U32)dv_at(m, 2) | ((U32)dv_at(m, 3) << 8)) * 0x3B9ACB93u + 0x11u;
    m->ctx[DV_M_SP13] = ((U32)dv_at(m, 1) | ((U32)dv_at(m, 3) << 8)) * 0x5BD1E995u + 0x22u;
    m->ctx[DV_M_SPHI] = ((U32)(m->c8 & 0xF0F0F0F0u)) * 0x27220A95u + 0x33u;
    m->ctx[DV_M_STRIDE] = ((U32)dv_at(m, (U32)m->stride) | ((U32)m->stride << 8))
                          * 0x7FEB352Du + 0x44u;
    m->ctx[DV_M_STRIDE2] = ((U32)dv_at(m, (U32)m->stride)
                            | ((U32)dv_at(m, (U32)m->stride * 2) << 8)
                            | ((U32)m->stride << 16)) * 0x846CA68Bu + 0x55u;
    U32 col = m->stride ? m->pos % (U32)m->stride : 0;
    m->colnow = col;
    m->ctx[DV_M_COL]  = (col | ((U32)dv_at(m, (U32)m->stride) << 8)
                             | ((U32)m->stride << 16)) * 0xA24BAED4u + 0x66u;
    m->ctx[DV_M_COLB] = (col | ((U32)dv_at(m, 1) << 8)
                             | ((U32)m->stride << 16)) * 0xBF58476Du + 0x77u;
    U32 rb = m->runlen > 31 ? 31 : m->runlen;
    m->ctx[DV_M_RUN]  = ((U32)m->runbyte | (rb << 8)) * 0x94D049BBu + 0x88u;

    U32 b1 = (U32)(m->c8 & 0xff), b2 = (U32)(m->c8 & 0xffff);
    m->ind1[b1] = (m->ind1[b1] << 8) | c;
    m->ind2[b2] = (m->ind2[b2] << 8) | c;
    m->ctx[DV_M_IND1] = (m->ind1[b1] ^ (b1 << 24)) * 0x2545F491u + 0x99u;
    m->ctx[DV_M_IND2] = m->ind2[b2] * 0xDE3B2A5Fu + 0xAAu;
    m->ctx[DV_M_WORD2] = (m->wordh ^ (m->word_prev * 0x1B873593u)) * 0xCC9E2D51u + 0xBBu;

    /* Match model.  A hash may lie, and a false match is worse than none: it
     * hands the mixer a confident vote that is wrong.  So it is verified. */
    if (m->pos >= DV_MORD) {
        U32 idx = (m->h[DV_MORD] ^ (m->h[DV_MORD] >> 15)) & m->mmask;
        if (m->mlen > 0 && m->buf[m->mpos & m->bufmask] == c) {
            m->mpos++;
            if (m->mlen < 63) m->mlen++;
        } else {
            U32 cand = m->mindex[idx];
            m->mlen = 0;
            if (cand >= DV_MORD && cand < m->pos) {
                int ok = 1;
                for (int j = 1; j <= DV_MORD; j++)
                    if (m->buf[(cand - j) & m->bufmask] != m->buf[(m->pos - j) & m->bufmask]) { ok = 0; break; }
                if (ok) { m->mpos = cand; m->mlen = 1; }
            }
        }
        m->mindex[idx] = m->pos;
    }
    if (m->pos >= DV_MORD2) {
        U32 idx2 = (m->h[DV_MORD2] ^ (m->h[DV_MORD2] >> 13)) & m->mmask;
        if (m->mlen2 > 0 && m->buf[m->mpos2 & m->bufmask] == c) {
            m->mpos2++;
            if (m->mlen2 < 63) m->mlen2++;
        } else {
            U32 cand = m->mindex2[idx2];
            m->mlen2 = 0;
            if (cand >= DV_MORD2 && cand < m->pos) {
                int ok = 1;
                for (int j = 1; j <= DV_MORD2; j++)
                    if (m->buf[(cand - j) & m->bufmask]
                        != m->buf[(m->pos - j) & m->bufmask]) { ok = 0; break; }
                if (ok) { m->mpos2 = cand; m->mlen2 = 1; }
            }
        }
        m->mindex2[idx2] = m->pos;
    }

    m->c0 = 1; m->c0n = 1; m->bitpos = 0;
    dv_set_buckets(m);
}

#endif /* DV_MODEL_H */
