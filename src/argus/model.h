// SPDX-License-Identifier: GPL-2.0-or-later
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
 *
 * Two layers of history are in this file.  Everything up to AG_NDIR0, the
 * two match models, the five mixers selected by byte context and the three
 * APMs are DaVinci's model set 2, carried over unchanged, and the comments
 * that quote measurements for them are DaVinci's measurements.  The
 * structural models, the column predictor, mixers 5-7 and APMs 4-5 are
 * Argus's, grafted from Aurgus; their measurements are in ../log.md.
 */
#ifndef AG_MODEL_H
#define AG_MODEL_H

#include "ag.h"
#include "coder.h"
#include "counter.h"
#include "table.h"
#include "mixer.h"
#include "parser.h"
#include "tune.h"

/* ------------------------------------------------------------ the models -- */

#define AG_MAXORD 32

/* The inputs, in mixer order.  Orders 0 and 1 are exact tables (17 and 4352
 * buckets): collision-free for a few hundred kilobytes. */
enum {
    AG_M_O0, AG_M_O1, AG_M_O2, AG_M_O3, AG_M_O4, AG_M_O6, AG_M_O8,
    AG_M_O12, AG_M_O16,
    AG_M_WORD,
    AG_M_SP23,        /* bytes at -2 and -3: ignores a noisy last byte */
    AG_M_SP13,        /* bytes at -1 and -3 */
    AG_M_SPHI,        /* the high nibbles of the last four bytes */
    AG_M_STRIDE,      /* the byte one record back, record length detected */
    AG_M_STRIDE2,     /* one and two records back */
    AG_M_COL,         /* which column of the record we are in, plus that
                       * column's previous value: a table's third field has
                       * its own alphabet, and an order-N context cannot see
                       * that because the fields before it keep changing */
    AG_M_COLB,        /* the column, plus the byte immediately before */
    AG_M_RUN,         /* the byte being repeated and how long the run is */
    AG_M_IND1,        /* INDIRECT: the last four bytes that followed this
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
    AG_M_IND2,        /* the same, keyed on the last two bytes */
    AG_M_WORD2,       /* the previous word plus the word begun so far */
    AG_NDIR0,         /* everything above is DaVinci's model set 2, unchanged */

    /*
     * The structural models.  Each is an ordinary direct model in the same
     * shared table; what is new is only where its context comes from - the
     * parser in parser.h rather than the last k bytes.  They exist only when
     * a parser is running: with AG_F_NONE none of them is looked up, none
     * votes, and the bits are DaVinci's.
     */
    AG_S_KTOK = AG_NDIR0, /* kind, key, token so far: "what follows `tru`
                           * in a value of THIS key" */
    AG_S_PTOK,        /* path, token so far */
    AG_S_KC1,         /* kind, key, previous byte */
    AG_S_TPC1,        /* kind, position in the token, previous byte */
    AG_S_KWORD,       /* key, word begun so far */
    AG_S_KTP,         /* key, position in the token */
    AG_S_PC2,         /* path, previous two bytes */
    AG_S_EKC1,        /* the column predictor's byte, kind, previous byte */
    AG_S_EK,          /* the column predictor's byte, key */
    AG_S_ABOVE,       /* the byte above in the previous line, previous byte,
                       * column */
    AG_S_NUM,         /* numbers: see ag_struct_byte */
    AG_S_NUM2,
    AG_S_E2,          /* the predictor's byte and the one after it */
    AG_S_SIB,         /* the previous sibling, token so far */
    AG_NDIR
};
/*
 * Beside the direct models there are three predictors that vote without a
 * table of their own: two match models (DaVinci's, keyed on 5 and on 32
 * bytes) and the column predictor.
 */
#define AG_NPRED 3
#define AG_NVOTE0 (AG_NDIR0 + 2)     /* DaVinci's votes: its models, two matches */
#define AG_NS (AG_NDIR - AG_NDIR0)
/*
 * Each direct model contributes TWO inputs: its estimate, and how far its
 * fast estimate has run ahead of its slow one.  The second costs no cache
 * miss, because both live in the counter already fetched.
 *
 * Lanes are handed out when the model is built, to the models that are live
 * and to no others: votes first, then the three predictors, then the
 * disagreements.  Which lane an input sits in cannot change a sum of
 * integers, so this is free to differ from DaVinci's layout and still give
 * DaVinci's bits.
 */
#define AG_NMOD (2 * AG_NDIR + AG_NPRED)
_Static_assert(AG_NMOD <= AG_LANES, "more inputs than mixer lanes");

static const signed char AG_ORDER_OF[AG_NDIR0] = {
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
#define AG_IS_EXACT(i) ((i) == AG_M_O0 || (i) == AG_M_O1)

/* Odd multipliers, one per order, so no two models share a hash. */
static const U32 AG_PRIME[AG_MAXORD + 1] = {
    0x9E3779B1u, 0x85EBCA77u, 0xC2B2AE3Du, 0x27D4EB2Fu, 0x165667B1u,
    0x9E3779B9u, 0x7FEB352Du, 0x846CA68Bu, 0xD2B74407u, 0xA24BAED5u,
    0xBF58476Du, 0x94D049BBu, 0x2545F491u, 0x6F4F2F1Du, 0xDE3B2A5Fu,
    0x1B873593u, 0xCC9E2D51u, 0x9E3779B7u, 0x6A09E667u, 0xBB67AE85u,
    0x3C6EF373u, 0xA54FF53Bu, 0x510E527Fu, 0x9B05688Du, 0x1F83D9ABu,
    0x5BE0CD19u, 0xC67178F3u, 0x748F82EFu, 0x78A5636Fu, 0x84C87815u,
    0x8CC70209u, 0x90BEFFFBu, 0xA4506CEBu
};

#ifndef AG_MORD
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
#define AG_MORD 5
#endif
#ifndef AG_MORD2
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
#define AG_MORD2 32
#endif
#ifndef AG_MIXLR
#define AG_MIXLR 6               /* mixer learning rate, hzcm's value */
#endif
/*
 * The final blend.  hzcm combined its two refinement stages with the fixed
 * ratio (pr + pr1 + 2*pr2) / 4, and lpaq uses 3:1 toward each stage in turn.
 * Both are guesses at a quantity that differs per file and per position, so
 * DaVinci learns it: a second mixing layer over the raw mix and the three
 * refinements, with a bias input so it can also shift the result.
 */
/*
 * FIVE mixers, not one.  (DaVinci's; Argus adds its own below.)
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
#define AG_NMIX0 5                   /* DaVinci's five */
/*
 * Three more, selected by what the parser knows.  A weight set per kind of
 * token and position in it; one per key; one per state of the column
 * predictor.  Aurgus measured "one mixer instead of five" at +3.2 to +3.9 %
 * on small documents; what they are worth on top of DaVinci's five is in
 * log.md.
 */
#define AG_NMIX 8
#define AG_NAPM0 3
#define AG_NAPM 5                    /* + one keyed by key, one by the
                                      * predictor's byte */
#define AG_NFINAL0 (AG_NMIX0 + AG_NAPM0 + 1)
#define AG_NFINAL (AG_NMIX + AG_NAPM + 1)   /* mixers, APMs, one bias */


#ifndef AG_STRIDE_MAX
#define AG_STRIDE_MAX 64         /* longest record length detected */
#endif
#ifndef AG_STRIDE_EVERY
#define AG_STRIDE_EVERY 1024     /* how often the record length is re-decided.
                                  * Periodic and counted, never timed, so the
                                  * decoder decides at the same bytes. */
#endif

typedef struct {
    AgTable shared;              /* every hashed model lives here */
    AgTable ex0, ex1;            /* orders 0 and 1, exact */
    U32 h[AG_MAXORD + 1];        /* chained hash of the last k bytes */
    U32 wordh;
    U32 ctx[AG_NDIR];            /* this byte's context hash per model */
    AgBucket *bk[AG_NDIR];
    U8  seen[4096], serial;      /* spots two models in one bucket, below */
    int shared_slot;

    U8  *buf; U32 bufmask; U32 pos;
    U64 c8;                      /* the eight most recent bytes */

    U32 *mindex; U32 mmask;
    U32 mpos; int mlen;
    U32 *mindex2;
    U32 mpos2; int mlen2;
    AgCounter mp[64][2];
    AgCounter mp2[64][2];

    U32 stride_hit[AG_STRIDE_MAX + 1];
    U32 lastpos[256];            /* where each byte value was last seen */
    int stride, stride2;
    U32 colnow;                  /* this byte's column, for mixer 2 */
    U32 runlen; U8 runbyte;
    U32 ind1[256];               /* history of what followed each byte */
    U32 *ind2;                   /* the same for each byte pair */
    U32 word_prev;

    /* structure: all of it idle when fmt is AG_F_NONE */
    int fmt;
    U64 active;                  /* which direct models are looked up */
    int live[AG_NDIR], nlive;    /* the same as a list, in mixer order */
    int nv, lanes;               /* votes; lanes in use, a multiple of 32 */
    int plain;                   /* no parser and nothing dropped: DaVinci */
    U32 mixon, apmon;            /* which extra mixers and APMs run */
    int colp;                    /* the column predictor votes */
    AgParser ps;
    U32 *seedid, *seedpos; U8 *seedlen; U32 seedmask, curseed, tokstart;
    U32 cptr; int crun, cmiss, cvalid, expbyte, plen;
    AgCounter cm[16 * 4 * 8][2];
    U32 line0, line1;
    U32 ksel;                    /* key, hashed for mixer 6 and apm4 */
    int dpos, nfrac, cdiff;      /* numbers: see ag_struct_byte */
    AgApm apm4, apm5;

    short (*weight)[AG_LANES];        /* mixer 0 */
    short (*wx[AG_NMIX])[AG_LANES];   /* all of them, wx[0] == weight */
    U32 nwx[AG_NMIX];
    U32 nweight;
    AgApm apm1, apm2, apm3;
    short (*w2)[AG_GROUP];      /* the second mixing layer */

    U32 c0, c0n;
    int bitpos;
} AgModel;

static void ag_set_buckets(AgModel *m);

/*
 * THE PARSER'S MODEL SET, in mixer order.  It is not DaVinci's twenty-one
 * plus some: six of DaVinci's models are silent whenever a parser runs, and
 * seven structural ones take their place, so the mixer stays within
 * DaVinci's 64 lanes.  (A bit still costs 1.4 to 1.5 times what it costs
 * there: README.md, "Time and memory".)
 *
 * MEASURED on dev (log.md, R10-R14).  With every structural model live,
 * removing any ONE of them moved the total by -0.11 % to +0.15 %: thirteen
 * contexts were saying nearly the same thing.  Seven of them alone beat all
 * thirteen.  And leaving out DaVinci's record models (STRIDE, COL, COLB),
 * its run model and both indirect models made the output SMALLER by 0.31 %,
 * not larger - they are the models for binary tables and executables, and
 * on text a parser already describes they only dilute the mixer.
 *
 * MEASURED AND TAKEN BACK: order 12 was silent too, for another 0.08 % on
 * dev.  On Silesia's reymont (a PDF, which the sniffer calls text) that one
 * model is worth 1.3 %, and the file came out 0.38 % LARGER than DaVinci's
 * with it gone and 0.90 % smaller with it back.  Dev is XML and JSON; a
 * model set fitted to it is not a model set for text.  The six that stay
 * silent were checked on reymont and dickens as well.  Orders 1 and 8 were
 * tried and cost 0.27 %; order 16 cost 0.09 %.
 *
 * This list and the defaults of SMASK and DDROP in tune.h must describe the
 * same set; ag_model_new refuses to build a model if they do not.
 */
static const signed char AG_LIVE_S[] = {
    AG_M_O0, AG_M_O1, AG_M_O2, AG_M_O3, AG_M_O4, AG_M_O6, AG_M_O8, AG_M_O12,
    AG_M_O16, AG_M_WORD, AG_M_SP23, AG_M_SP13, AG_M_SPHI, AG_M_STRIDE2, AG_M_WORD2,
    AG_S_KC1, AG_S_KWORD, AG_S_PC2, AG_S_ABOVE, AG_S_NUM, AG_S_NUM2, AG_S_E2
};
#ifndef AG_DROPMASK
#define AG_DROPMASK 0u               /* instrumentation: silence DaVinci models */
#endif
#ifdef AG_TUNE
#define AG_FIXED 0
#else
#define AG_FIXED 1
_Static_assert(AG_DROPMASK == 0, "AG_DROPMASK needs an AG_TUNE build");
#endif
#define AG_NLIVE_S ((int)(sizeof AG_LIVE_S / sizeof AG_LIVE_S[0]))
#define AG_LANES_S ((2 * AG_NLIVE_S + AG_NPRED + AG_GROUP - 1) / AG_GROUP * AG_GROUP)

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
#ifndef AG_BPB_SHIFT
#define AG_BPB_SHIFT 0           /* buckets per input byte, as a shift */
#endif
static int ag_bucket_log(U64 n, int max_log) {
    int b = 12;                                  /* 4096 buckets = 256 KiB */
    while (b < max_log && ((U64)1 << b) < (n << AG_BPB_SHIFT)) b++;
    return b;
}

static void ag_model_free(AgModel *m) {
    ag_table_free(&m->shared); ag_table_free(&m->ex0); ag_table_free(&m->ex1);
    free(m->buf); free(m->mindex); free(m->mindex2); free(m->ind2);
    for (int j = 0; j < AG_NMIX; j++) free(m->wx[j]);
    free(m->apm1.t); free(m->apm2.t); free(m->apm3.t); free(m->w2);
    free(m->apm4.t); free(m->apm5.t);
    free(m->seedid); free(m->seedpos); free(m->seedlen);
    free(m);
}

static AgModel *ag_model_new(U64 blocklen, int level, int fmt) {
    AgModel *m = (AgModel *)calloc(1, sizeof *m);
    if (!m) return NULL;
    m->fmt = fmt;
    m->active = (((U64)1 << AG_NDIR0) - 1) & ~(U64)AG_DROPMASK;
    if (fmt != AG_F_NONE) {
        m->active |= ((U64)AGT(SMASK) << AG_NDIR0) & (((U64)1 << AG_NDIR) - 1);
        m->active &= ~(U64)AGT(DDROP) | ~(((U64)1 << AG_NDIR0) - 1);
        m->mixon = (U32)AGT(XMIX);
        m->apmon = (U32)AGT(XAPM);
        m->colp = AGT(COLP);
    }
    for (int i = 0; i < AG_NDIR; i++)
        if ((m->active >> i) & 1) m->live[m->nlive++] = i;
    /* The shipped build reads the parser's model set from AG_LIVE_S and the
     * instrument reads it from the tunables; they must describe one set. */
    if (AG_FIXED && fmt != AG_F_NONE) {
        int same = m->nlive == AG_NLIVE_S;
        for (int k = 0; same && k < m->nlive; k++) same = m->live[k] == AG_LIVE_S[k];
        if (!same) { free(m); return NULL; }
    }
    m->nv = m->nlive + AG_NPRED;
    m->lanes = (m->nv + m->nlive + AG_GROUP - 1) / AG_GROUP * AG_GROUP;
    m->plain = fmt == AG_F_NONE && m->nlive == AG_NDIR0;
    ag_parser_reset(&m->ps, fmt);
    m->ps.seed = 0;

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
#ifndef AG_MEMLOG_BASE
#define AG_MEMLOG_BASE 17
#endif
    int max_log = AG_MEMLOG_BASE + (level < 1 ? 1 : level > 9 ? 9 : level);
    int hb = ag_bucket_log(blocklen, max_log);
    if (!ag_table_alloc(&m->shared, hb, 0)
        || !ag_table_alloc_exact(&m->ex0, 1)
        || !ag_table_alloc_exact(&m->ex1, 256)) { ag_model_free(m); return NULL; }

    U32 bl = 16;
    while (bl < 31 && ((U64)1 << bl) < blocklen) bl++;
    m->bufmask = ((U32)1 << bl) - 1;
    m->buf = (U8 *)calloc((size_t)m->bufmask + 1, 1);

    int mlog = AG_MATCH_LOG;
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
    m->nwx[5] = 8 * 8 * 8;     /* kind x position in the token x bit position */
    m->nwx[6] = 128 * 8;       /* the key, hashed, x bit position */
    m->nwx[7] = 3 * 4 * 4 * 8; /* the column predictor's state x bit position */
    for (int j = 0; j < AG_NMIX; j++) {
        if (j >= AG_NMIX0 && !((m->mixon >> (j - AG_NMIX0)) & 1)) m->nwx[j] = 1;
        m->wx[j] = (short (*)[AG_LANES])calloc(m->nwx[j], sizeof(*m->weight));
        if (!m->wx[j]) { ag_model_free(m); return NULL; }
    }
    m->weight = m->wx[0];
    if (!m->buf || !m->mindex || !m->mindex2 || !m->weight || !m->ind2) {
        ag_model_free(m); return NULL;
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
    /*
     * With no parser the share is DaVinci's exactly, 65536 / 23, over its
     * own twenty-three votes: that is one of the things that makes the two
     * codecs agree bit for bit in that mode.  With a parser the share is
     * taken over the votes that are actually live.
     */
    int share = m->nlive + 2 + (m->colp ? 1 : 0);
    if (fmt == AG_F_NONE) share = AG_NVOTE0;
    short w0 = (short)(65536 / share);
    for (int j = 0; j < AG_NMIX; j++)
        for (U32 i = 0; i < m->nwx[j]; i++)
            for (int v = 0; v < m->nv; v++)
                m->wx[j][i][v] = (v == m->nlive + 2 && !m->colp) ? 0 : w0;

    /*
     * apm3 is keyed on the match state, which is what mcm found worth doing:
     * when a long match is running and the bit disagrees with it, that is
     * exactly the moment the raw mix is most overconfident.
     */
    if (!ag_apm_alloc(&m->apm1, 1024) || !ag_apm_alloc(&m->apm2, 4096)
        || !ag_apm_alloc(&m->apm3, 32 * 3 * 8)) { ag_model_free(m); return NULL; }
    m->w2 = (short (*)[AG_GROUP])calloc(256 * 8 * 8, sizeof(*m->w2));
    if (!m->w2) { ag_model_free(m); return NULL; }
    int nfin = AG_NFINAL0;
    for (int j = 0; j < AG_NMIX - AG_NMIX0; j++) nfin += (int)((m->mixon >> j) & 1);
    for (int j = 0; j < AG_NAPM - AG_NAPM0; j++) nfin += (int)((m->apmon >> j) & 1);
    short f0 = (short)(65536 / nfin);
    for (U32 i = 0; i < 256 * 8 * 8; i++)
        for (int j = 0; j < AG_NFINAL; j++) m->w2[i][j] = f0;
    if (fmt != AG_F_NONE) {
        /* The address table of the column predictor, sized by the input like
         * everything else: one slot per sixteen bytes, 2^10 .. 2^20. */
        int sl = 10;
        while (sl < 20 && ((U64)1 << (sl + 4)) < blocklen) sl++;
        m->seedmask = ((U32)1 << sl) - 1;
        m->seedid = (U32 *)calloc((size_t)m->seedmask + 1, sizeof(U32));
        m->seedpos = (U32 *)calloc((size_t)m->seedmask + 1, sizeof(U32));
        m->seedlen = (U8 *)calloc((size_t)m->seedmask + 1, 1);
        if (!m->seedid || !m->seedpos || !m->seedlen) { ag_model_free(m); return NULL; }
        if (!ag_apm_alloc(&m->apm4, 65536) || !ag_apm_alloc(&m->apm5, 257 * 256)) {
            ag_model_free(m); return NULL;
        }
        for (int i = 0; i < 16 * 4 * 8; i++) for (int j = 0; j < 2; j++) {
            m->cm[i][j].p = 32768; m->cm[i][j].n = 0; m->cm[i][j].pf = 128;
        }
        m->expbyte = 256;
    }
    for (int i = 0; i < 64; i++) for (int j = 0; j < 2; j++) {
        m->mp[i][j].p = 32768;  m->mp[i][j].n = 0;  m->mp[i][j].pf = 128;
        m->mp2[i][j].p = 32768; m->mp2[i][j].n = 0; m->mp2[i][j].pf = 128;
    }
    m->stride = 1; m->stride2 = 2;
    m->c0 = 1; m->c0n = 1;
    ag_set_buckets(m);
    return m;
}

/* ------------------------------------------------------------- one nibble -- */
/*
 * The bucket moves at every nibble boundary: the low nibble gets a bucket of
 * its own, keyed by what the high nibble turned out to be.  Fifteen bit
 * paths then share one cache line.
 */
/*
 * AG_DROPMASK silences a set of models and their table traffic both, so a
 * trimmed set is measurably faster and not merely quieter.  It is
 * instrumentation, not a feature: it is how the leave-one-out table in the
 * README was measured, and it defaults to changing nothing.
 */
static inline int ag_wordch(U8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

/*
 * One bit before a nibble ends, seven bits of eight are known and the last is
 * predicted (or known, when encoding), so the next nibble's buckets can be on
 * their way while that bit is coded.  A wrong guess costs a prefetch and
 * nothing else: nothing here is written, so no output depends on it.
 */
static void ag_prefetch_nibble(const AgModel *m, U32 nib) {
    const U32 salt = nib * 0x85EBCA6Bu;
    for (int k = 0; k < m->nlive; k++)
        if (!AG_IS_EXACT(m->live[k])) ag_table_prefetch(&m->shared, m->ctx[m->live[k]] + salt);
}
/* The same across the byte boundary, for the contexts that miss: the high
 * orders, the words and the match indices.  Must mirror ag_byte(). */
static void ag_prefetch_byte(const AgModel *m, U8 c) {
#define AG_HASH(k) ((m->h[(k) - 1] + c + 1) * AG_PRIME[k])
    for (int i = AG_M_O2; i <= AG_M_O16; i++)
        ag_table_prefetch(&m->shared, AG_HASH(AG_ORDER_OF[i]));
    U32 word = ag_wordch(c) ? m->wordh * 0x6F4F2F1Du + c + 1 : 0;
    U32 prev = !word && m->wordh ? m->wordh : m->word_prev;
    ag_table_prefetch(&m->shared, word * 0x2545F491u + 0x9E3779B1u);
    ag_table_prefetch(&m->shared, (word ^ (prev * 0x1B873593u)) * 0xCC9E2D51u + 0xBBu);
    ag_table_prefetch(&m->shared, ((U32)((m->c8 << 8) | c) & 0xF0F0F0F0u) * 0x27220A95u + 0x33u);
    U32 a = AG_HASH(AG_MORD), b = AG_HASH(AG_MORD2);
    __builtin_prefetch(&m->mindex[(a ^ (a >> 15)) & m->mmask], 1, 3);
    __builtin_prefetch(&m->mindex2[(b ^ (b >> 13)) & m->mmask], 1, 3);
    __builtin_prefetch(&m->ind2[((m->c8 & 0xff) << 8) | c], 1, 3);
#undef AG_HASH
}
static void ag_set_buckets(AgModel *m) {
    U32 nib = m->c0;                         /* 1 at byte start, 16..31 later */
    U32 nibsel = nib == 1 ? 0 : nib - 15;    /* 0..16 */
    U32 salt = nibsel ? nib * 0x85EBCA6Bu : 0;
    for (int k = 0; k < m->nlive; k++) {
        int i = m->live[k];
        if (i == AG_M_O0) {
            m->bk[i] = ag_table_exact(&m->ex0, nibsel);
        } else if (i == AG_M_O1) {
            m->bk[i] = ag_table_exact(&m->ex1, (U32)(m->c8 & 0xff) * AG_NIBSTATE + nibsel);
        } else {
            m->bk[i] = ag_table_find(&m->shared, m->ctx[i] + salt);
        }
    }
    /*
     * Two models can land in ONE bucket: equal check words from different
     * contexts.  Its counter must then be trained twice in a row, which a
     * vector cannot do, so such a nibble takes the scalar path.  A stamp per
     * bucket number finds every such pair; a false alarm only costs time.
     */
    m->serial++; m->shared_slot = 0;
    for (int k = 0; k < m->nlive; k++) {
        if (AG_IS_EXACT(m->live[k])) continue;
        U8 *s = &m->seen[(size_t)(m->bk[m->live[k]] - m->shared.b) & 4095];
        m->shared_slot |= *s == m->serial;
        *s = m->serial;
    }
}

/* ---------------------------------------------------------------- one bit -- */

/*
 * One function, compiled three ways.  `S` is a constant at each call site:
 *
 *   S = 0   no parser.  Every bound is DaVinci's and known to the compiler:
 *           21 models, 64 lanes, 5 mixers, 9 final inputs.  The structural
 *           code is not merely skipped, it is not there.
 *   S = 1   a parser is running.  In the shipped build the bounds are again
 *           constants (the live structural models are the first AG_NKEEP of
 *           the enum); in an AG_TUNE build they are read from the model, so
 *           that one binary can measure any subset.
 *
 * The first version read every bound from the model in every mode and was
 * 15 % slower than DaVinci on input it treats identically.
 */
#if defined(__GNUC__)
#define AG_INLINE static inline __attribute__((always_inline))
#else
#define AG_INLINE static inline
#endif

AG_INLINE int ag_bit_core(AgModel *m, AgCoder *k, int encode, int bit_in, const int S) {
    AgCounter *slot[AG_NDIR + AG_NPRED], *bank[AG_NDIR + 2 * AG_NAPM];
    short st[AG_LANES];
    int si = (int)(m->c0n & 15) - 1;         /* 0..14 within the bucket */
    const int nlive = !S ? AG_NDIR0 : AG_FIXED ? AG_NLIVE_S : m->nlive;
    const int nv = nlive + AG_NPRED;
    const int lanes = !S ? 3 * AG_GROUP : AG_FIXED ? AG_LANES_S : m->lanes;
    const int nmix = S ? AG_NMIX : AG_NMIX0;
    const U32 mixon = !S ? 0u : AG_FIXED ? (U32)AGT(XMIX) : m->mixon;
    const U32 apmon = !S ? 0u : AG_FIXED ? (U32)AGT(XAPM) : m->apmon;
    const int colp = !S ? 0 : AG_FIXED ? AGT(COLP) : m->colp;
    const int AG_M_MATCH = nlive, AG_M_MATCH2 = nlive + 1, AG_M_COLP = nlive + 2;
#define AG_LIVE(k) (!S ? (k) : AG_FIXED ? AG_LIVE_S[k] : m->live[k])

    for (int k = 0; k < nlive; k++) slot[k] = &m->bk[AG_LIVE(k)]->c[si];
    ag_bank_votes(slot, nlive, st, st + nv);
    for (int i = nv + nlive; i < lanes; i++) st[i] = 0;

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
        slot[AG_M_MATCH] = &m->mp[mbucket * 2 + mbit][0];
        /*
         * The counter learns how often a match of this length is right, so a
         * one-byte match contributes a correctly weak vote and a 40-byte
         * match a strong one.  The sign follows the predicted bit.
         */
        st[AG_M_MATCH] = (short)(mbit ? AG_STRETCH[ag_ctr_p(slot[AG_M_MATCH])]
                                      : -AG_STRETCH[ag_ctr_p(slot[AG_M_MATCH])]);
    } else {
        slot[AG_M_MATCH] = &m->mp[0][1];
        st[AG_M_MATCH] = 0;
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
        slot[AG_M_MATCH2] = &m->mp2[mbucket2 * 2 + mbit2][0];
        st[AG_M_MATCH2] = (short)(mbit2 ? AG_STRETCH[ag_ctr_p(slot[AG_M_MATCH2])]
                                        : -AG_STRETCH[ag_ctr_p(slot[AG_M_MATCH2])]);
    } else {
        slot[AG_M_MATCH2] = &m->mp2[0][1];
        st[AG_M_MATCH2] = 0;
    }

    /*
     * The column predictor: the byte that stood at this offset in the last
     * token with the same structural address.  It votes exactly as a match
     * model does - a counter learns how often a prediction in this state is
     * right - but it is found by ADDRESS, not by the preceding bytes, so it
     * fires where no match can: the first byte of a value, straight after
     * punctuation that precedes every value in the file.
     */
    int cbit = -1;
    U32 cstate = 0;
    slot[AG_M_COLP] = &m->cm[0][1];
    st[AG_M_COLP] = 0;
    if (S && m->cvalid) {
        U32 e = (U32)m->expbyte;
        if (((e | 256) >> (8 - m->bitpos)) == m->c0) cbit = (int)(e >> (7 - m->bitpos)) & 1;
    }
    if (cbit >= 0) {
        int r = m->crun < 15 ? m->crun : 15, ms = m->cmiss < 3 ? m->cmiss : 3;
        cstate = (U32)(1 + cbit) * 16u + (U32)(m->crun == 0 ? 0 : m->crun < 4 ? 1 : m->crun < 16 ? 2 : 3) * 4u
               + (U32)ms;
        if (colp) {
            slot[AG_M_COLP] = &m->cm[(r * 4 + ms) * 8 + (m->ps.kind & 7)][0];
            st[AG_M_COLP] = (short)(cbit ? AG_STRETCH[ag_ctr_p(slot[AG_M_COLP])]
                                         : -AG_STRETCH[ag_ctr_p(slot[AG_M_COLP])]);
        }
    }

    U32 mstate0 = (U32)(mbucket * 3 + (mbit < 0 ? 0 : mbit + 1));
    U32 wsel[AG_NMIX];
    wsel[0] = (m->c0 & 255) + 256u * (U32)(m->mlen == 0 ? 0 : m->mlen < 8 ? 1
                                         : m->mlen < 24 ? 2 : 3);
    wsel[1] = (U32)(m->c8 & 0xff) * 8u + (U32)m->bitpos;
    wsel[2] = (m->colnow & 63u) * 8u + (U32)m->bitpos;
    wsel[3] = mstate0 * 8u + (U32)m->bitpos;
    wsel[4] = (((U32)(m->c8 & 0xffffu) * 0x9E3779B1u) >> 24) * 8u + (U32)m->bitpos;
    if (S) {
        int tp = m->ps.tokpos;
        U32 tpb = (U32)(tp < 3 ? tp : tp < 6 ? 3 : tp < 12 ? 4 : tp < 24 ? 5 : tp < 48 ? 6 : 7);
        wsel[5] = (((U32)m->ps.kind & 7u) * 8u + tpb) * 8u + (U32)m->bitpos;
        wsel[6] = (m->ksel & 127u) * 8u + (U32)m->bitpos;
        wsel[7] = cstate * 8u + (U32)m->bitpos;
    }
    short *w[AG_NMIX];
    int prm[AG_NMIX];
    for (int j = 0; j < AG_NMIX0; j++) {
        w[j] = m->wx[j][wsel[j]];
        prm[j] = ag_squash(ag_dot(st, w[j], lanes) >> 16);
    }
    for (int j = AG_NMIX0; j < nmix; j++) {
        if (!((mixon >> (j - AG_NMIX0)) & 1)) { w[j] = NULL; prm[j] = 2048; continue; }
        w[j] = m->wx[j][wsel[j]];
        prm[j] = ag_squash(ag_dot(st, w[j], lanes) >> 16);
    }
    int pr = prm[0];

    int lo1, lo2, lo3;
    int pr1 = ag_apm_p(&m->apm1, pr, m->c0 & 1023, &lo1);
    int pr2 = ag_apm_p(&m->apm2, pr, (U32)(((m->c8 & 0xff) << 4) | (m->c0 & 15)), &lo2);
    int pr3 = ag_apm_p(&m->apm3, pr, mstate0 * 8 + (U32)m->bitpos, &lo3);

    /*
     * The final layer's inputs, DaVinci's nine first so that the no-parser
     * build of this loop stops after them: five mixers, three APMs, the
     * bias; then the structural mixers and APMs.
     */
    int lo4 = 0, lo5 = 0;
    short f[AG_GROUP] = { 0 };
    for (int j = 0; j < AG_NMIX0; j++) f[j] = AG_STRETCH[prm[j]];
    f[AG_NMIX0 + 0] = AG_STRETCH[pr1];
    f[AG_NMIX0 + 1] = AG_STRETCH[pr2];
    f[AG_NMIX0 + 2] = AG_STRETCH[pr3];
    f[AG_NMIX0 + 3] = 256;               /* bias */
    if (S) {
        for (int j = AG_NMIX0; j < AG_NMIX; j++) f[AG_NFINAL0 + j - AG_NMIX0] = w[j] ? AG_STRETCH[prm[j]] : 0;
        f[AG_NFINAL - 2] = 0;
        f[AG_NFINAL - 1] = 0;
        if (apmon & 1)
            f[AG_NFINAL - 2] = AG_STRETCH[ag_apm_p(&m->apm4, pr, ((m->ksel >> 8) & 0xff) * 256u + (m->c0 & 255), &lo4)];
        if (apmon & 2)
            f[AG_NFINAL - 1] = AG_STRETCH[ag_apm_p(&m->apm5, pr, (U32)m->expbyte * 256u + (m->c0 & 255), &lo5)];
    }
    short *w2 = m->w2[(m->c0 & 255) * 8 + (U32)m->bitpos
                      + (S && AGT(W2K) ? ((U32)m->ps.kind & 7u) * 2048u : 0u)];
    int prf = ag_squash(ag_dot(f, w2, AG_GROUP) >> 16);
    int final = prf;
    if (final < 1) final = 1;
    if (final > 4094) final = 4094;

    if ((m->bitpos & 3) == 3) {
        U32 next = (m->c0 << 1) | (U32)(encode ? bit_in : final >> 11);
        if (m->bitpos == 3) ag_prefetch_nibble(m, next);
        else ag_prefetch_byte(m, (U8)next);
    }

    int bit;
    /*
     * AG_WARM runs the whole model forward over bytes that are NOT coded:
     * every table, mixer, counter and match index is updated exactly as if
     * they had been, but the arithmetic coder is never touched.  That is how
     * a dictionary works here, and it is strictly more than an LZ prefix
     * dictionary can be: brotli's -D only offers back-reference sources,
     * while this warms every model AND fills the match index.
     *
     * It is bit-exact across the two directions for the same reason the
     * codec is: encoder and decoder prime over the same bytes in the same
     * order and perform the same updates, and nothing here reads `k`.
     */
    if (encode == AG_WARM) bit = bit_in;
    else if (encode) { bit = bit_in; ag_encode(k, final, bit); }
    else bit = ag_decode(k, final);

    /* Train both layers against their own error, then every vote. */
    ag_train(w2, f, ((bit << 12) - prf) * AG_MIXLR, AG_GROUP);
    for (int j = 0; j < nmix; j++)
        if (w[j]) ag_train(w[j], st, ((bit << 12) - prm[j]) * AG_MIXLR, lanes);
    if (cbit >= 0 && colp) ag_ctr_update(slot[AG_M_COLP], bit == cbit);
    if (mbit >= 0) ag_ctr_update(slot[AG_M_MATCH], bit == mbit);
    if (mbit2 >= 0) ag_ctr_update(slot[AG_M_MATCH2], bit == mbit2);
    int nb = nlive;
    for (int k = 0; k < nlive; k++) bank[k] = slot[k];
#define AG_APM(a, lo) (bank[nb] = &m->a.t[lo], bank[nb + 1] = bank[nb] + 1, nb += 2)
    AG_APM(apm1, lo1); AG_APM(apm2, lo2); AG_APM(apm3, lo3);
    if (apmon & 1) AG_APM(apm4, lo4);
    if (apmon & 2) AG_APM(apm5, lo5);
#undef AG_APM
    if (m->shared_slot) for (int i = 0; i < nb; i++) ag_ctr_update(bank[i], bit);
    else ag_bank_update(bank, nb, bit);

    if (mbit >= 0 && bit != mbit) m->mlen = 0;
    if (mbit2 >= 0 && bit != mbit2) m->mlen2 = 0;

    m->c0 = (m->c0 << 1) | (U32)bit;
    m->c0n = (m->c0n << 1) | (U32)bit;
    m->bitpos++;
    if (m->bitpos == 4) { m->c0n = 1; ag_set_buckets(m); }
    return bit;
#undef AG_LIVE
}

static int ag_bit(AgModel *m, AgCoder *k, int encode, int bit_in) {
    return m->plain ? ag_bit_core(m, k, encode, bit_in, 0)
                    : ag_bit_core(m, k, encode, bit_in, 1);
}

/* --------------------------------------------------------------- one byte -- */

static inline U8 ag_at(const AgModel *m, U32 back) {
    return m->buf[(m->pos - back) & m->bufmask];
}

/*
 * Record length detection.  For every candidate length the model counts how
 * often the byte one record back equalled this byte; every AG_STRIDE_EVERY
 * bytes the best two win.  It is a count, not a clock, so the decoder
 * re-decides at exactly the same byte positions.
 *
 * This is what a container-level "record transform" would do, except that it
 * follows the data as it changes instead of being decided once per file -
 * which is why it belongs in the inner algorithm.
 */
static void ag_pick_stride(AgModel *m) {
    U32 b1 = 0, b2 = 0;
    int s1 = 1, s2 = 2;
    for (int s = 1; s <= AG_STRIDE_MAX; s++) {
        U32 v = m->stride_hit[s];
        if (v > b1) { b2 = b1; s2 = s1; b1 = v; s1 = s; }
        else if (v > b2) { b2 = v; s2 = s; }
        m->stride_hit[s] = v >> 1;     /* halve, so old evidence fades */
    }
    m->stride = s1;
    m->stride2 = s2 == s1 ? (s1 == 1 ? 2 : 1) : s2;
}

/*
 * What the parser adds, once per byte, after DaVinci's own contexts are set.
 * The byte has already been appended to the history and m->pos points at the
 * byte about to be coded.
 */
static void ag_struct_byte(AgModel *m, U8 c) {
    AgParser *q = &m->ps;
    /* The column pointer follows the old token, right or wrong: a predictor
     * that gave up at the first differing byte would lose "2026-12-13" after
     * "2026-12-12" exactly where the next token agrees again. */
    if (m->cvalid) {
        U8 was = m->buf[m->cptr & m->bufmask];
        if (was == c) { if (m->crun < 255) m->crun++; }
        else {
            /* how the token first departed from the one it is compared with:
             * a counter or a timestamp departs by +1 and then runs low */
            if (m->cmiss == 0) {
                int d = (int)c - (int)was;
                int bothd = c >= '0' && c <= '9' && was >= '0' && was <= '9';
                m->cdiff = !bothd ? 4 : d > 3 ? 3 : d < -3 ? -3 : d;
            }
            m->crun = 0; if (m->cmiss < 255) m->cmiss++;
        }
        m->cptr++;
        if (m->cptr >= m->pos) m->cvalid = 0;
    }
    if (c == '\n') { m->line0 = m->line1; m->line1 = m->pos; }
    ag_parser_byte(q, c);
    if (q->seed) {
        q->seed = 0;
        U32 id = q->seedid | 1, s = (ag_h2(id, 77) >> 8) & m->seedmask;
        /* close the token that just ended: its length, for the next token
         * at its address */
        {
            U32 len = m->pos - 1 - m->tokstart;
            m->seedlen[m->curseed] = (U8)(len > 255 ? 255 : len);
        }
        if (m->seedid[s] == id) {
            m->cptr = m->seedpos[s]; m->cvalid = 1; m->plen = m->seedlen[s];
        } else { m->cvalid = 0; m->plen = 0; }
        m->crun = 0; m->cmiss = 0; m->cdiff = 0;
        m->seedid[s] = id; m->seedpos[s] = m->pos;
        m->curseed = s; m->tokstart = m->pos;
    }
    U32 kind = (U32)q->kind, K = q->K, Pt = q->Pth, tokh = q->tokh, tp = (U32)q->tokpos;
    U32 c1 = (U32)(m->c8 & 0xff), c2 = (U32)(m->c8 & 0xffff);
    U32 e = m->cvalid ? m->buf[m->cptr & m->bufmask] : 256u;
    m->expbyte = (int)e;
    m->ksel = ag_h2(K, kind + 0x51u);
#define AG_ON(i) ((m->active >> (i)) & 1)
    if (AG_ON(AG_S_KTOK))  m->ctx[AG_S_KTOK]  = ag_h3(9, kind, ag_h2(K, tokh));
    if (AG_ON(AG_S_PTOK))  m->ctx[AG_S_PTOK]  = ag_h3(10, Pt, tokh);
    if (AG_ON(AG_S_KC1))   m->ctx[AG_S_KC1]   = ag_h3(11, kind, ag_h2(K, c1));
    if (AG_ON(AG_S_TPC1))  m->ctx[AG_S_TPC1]  = ag_h3(12, kind, ag_h2(tp < 15 ? tp : 15, c1));
    if (AG_ON(AG_S_KWORD)) m->ctx[AG_S_KWORD] = ag_h3(17, K, m->wordh);
    if (AG_ON(AG_S_KTP))   m->ctx[AG_S_KTP]   = ag_h3(24, K, tp);
    if (AG_ON(AG_S_PC2))   m->ctx[AG_S_PC2]   = ag_h3(16, Pt, c2);
    if (AG_ON(AG_S_EKC1))  m->ctx[AG_S_EKC1]  = ag_h3(13, e, ag_h2(kind, c1));
    if (AG_ON(AG_S_EK))    m->ctx[AG_S_EK]    = ag_h3(14, e, K);
    if (AG_ON(AG_S_ABOVE)) {
        U32 col = m->pos - m->line1, ab = m->line0 + col;
        U32 above = ab < m->line1 ? m->buf[ab & m->bufmask] : 0;
        m->ctx[AG_S_ABOVE] = ag_h3(22, above, ag_h2(c1, col < 255 ? col : 255));
    }
    /*
     * Numbers.  Aurgus never measured them - its documents were mostly
     * strings - and large structured files are where they live: ids, sizes,
     * coordinates, timestamps.  Two contexts:
     *
     *   NUM   the key, how many digits into the number we are, and whether
     *         we are past its decimal point: the third digit of a "port" is
     *         not the third digit of a "latitude".
     *   NUM2  the digit the previous record had here, how this number first
     *         departed from that one (cdiff), and how many characters that
     *         one still had to go.  After "1041" a sorted file writes
     *         "1042": equal, equal, equal, then +1 on the last digit.
     */
    {
        int isd = c >= '0' && c <= '9';
        U32 cls = isd ? 0u : c == '.' ? 1u : (c == '-' || c == '+') ? 2u : 3u;
        if (isd) { if (m->dpos < 15) m->dpos++; }
        else {
            if (c == '.' && m->dpos) m->nfrac = 1; else m->nfrac = 0;
            m->dpos = 0;
        }
        int rem = m->cvalid ? m->plen - (int)(m->pos - m->tokstart) : -1;
        U32 remb = rem < 0 ? 0u : rem > 6 ? 7u : (U32)rem + 1u;
        m->ctx[AG_S_NUM]  = ag_h3(27, K, (U32)m->dpos | ((U32)m->nfrac << 4) | (cls << 5));
        m->ctx[AG_S_NUM2] = ag_h3(28, e | ((U32)(m->cdiff + 4) << 9),
                                  remb | (cls << 3) | ((U32)(m->dpos < 7 ? m->dpos : 7) << 5));
    }
    if (AG_ON(AG_S_E2)) {
        U32 e2 = m->cvalid && m->cptr + 1 < m->pos ? m->buf[(m->cptr + 1) & m->bufmask] : 256u;
        m->ctx[AG_S_E2] = ag_h3(25, e | (e2 << 9), (U32)(m->crun < 3 ? m->crun : 3) | (kind << 2));
    }
    if (AG_ON(AG_S_SIB)) m->ctx[AG_S_SIB] = ag_h3(26, q->sib, tokh);
#undef AG_ON
}

static void ag_byte(AgModel *m, U8 c) {
    /*
     * Evidence for a record length, in constant time: the distance back to
     * the previous occurrence of this same byte value.  In a table of fixed
     * width that distance is the row width far more often than chance, and
     * the vote accumulates.  Comparing all 64 candidate lengths per byte
     * would measure the same thing and cost 64 loads a byte, which is more
     * than the rest of the model put together.
     */
    U32 d = m->pos - m->lastpos[c];
    if (m->lastpos[c] && d <= AG_STRIDE_MAX) m->stride_hit[d]++;
    m->lastpos[c] = m->pos;

    if (m->pos && c == m->runbyte) { if (m->runlen < 0xffffffffu) m->runlen++; }
    else { m->runbyte = c; m->runlen = 0; }

    m->buf[m->pos & m->bufmask] = c;
    m->pos++;
    m->c8 = (m->c8 << 8) | c;

    if ((m->pos & (AG_STRIDE_EVERY - 1)) == 0) ag_pick_stride(m);

    /* Word model: identifier characters extend the hash, anything else ends
     * the word. */
    if (ag_wordch(c)) {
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
    U32 old[AG_MAXORD];
    memcpy(old, m->h, sizeof old);
    for (int i = 0; i < AG_MAXORD; i++) m->h[i + 1] = (old[i] + c + 1) * AG_PRIME[i + 1];

    for (int i = 0; i < AG_NDIR0; i++) {
        int ord = AG_ORDER_OF[i];
        if (ord >= 0) m->ctx[i] = m->h[ord];
    }
    m->ctx[AG_M_WORD] = m->wordh * 0x2545F491u + 0x9E3779B1u;
    m->ctx[AG_M_SP23] = ((U32)ag_at(m, 2) | ((U32)ag_at(m, 3) << 8)) * 0x3B9ACB93u + 0x11u;
    m->ctx[AG_M_SP13] = ((U32)ag_at(m, 1) | ((U32)ag_at(m, 3) << 8)) * 0x5BD1E995u + 0x22u;
    m->ctx[AG_M_SPHI] = ((U32)(m->c8 & 0xF0F0F0F0u)) * 0x27220A95u + 0x33u;
    m->ctx[AG_M_STRIDE] = ((U32)ag_at(m, (U32)m->stride) | ((U32)m->stride << 8))
                          * 0x7FEB352Du + 0x44u;
    m->ctx[AG_M_STRIDE2] = ((U32)ag_at(m, (U32)m->stride)
                            | ((U32)ag_at(m, (U32)m->stride * 2) << 8)
                            | ((U32)m->stride << 16)) * 0x846CA68Bu + 0x55u;
    U32 col = m->stride ? m->pos % (U32)m->stride : 0;
    m->colnow = col;
    m->ctx[AG_M_COL]  = (col | ((U32)ag_at(m, (U32)m->stride) << 8)
                             | ((U32)m->stride << 16)) * 0xA24BAED4u + 0x66u;
    m->ctx[AG_M_COLB] = (col | ((U32)ag_at(m, 1) << 8)
                             | ((U32)m->stride << 16)) * 0xBF58476Du + 0x77u;
    U32 rb = m->runlen > 31 ? 31 : m->runlen;
    m->ctx[AG_M_RUN]  = ((U32)m->runbyte | (rb << 8)) * 0x94D049BBu + 0x88u;

    U32 b1 = (U32)(m->c8 & 0xff), b2 = (U32)(m->c8 & 0xffff);
    m->ind1[b1] = (m->ind1[b1] << 8) | c;
    m->ind2[b2] = (m->ind2[b2] << 8) | c;
    m->ctx[AG_M_IND1] = (m->ind1[b1] ^ (b1 << 24)) * 0x2545F491u + 0x99u;
    m->ctx[AG_M_IND2] = m->ind2[b2] * 0xDE3B2A5Fu + 0xAAu;
    m->ctx[AG_M_WORD2] = (m->wordh ^ (m->word_prev * 0x1B873593u)) * 0xCC9E2D51u + 0xBBu;

    /* Match model.  A hash may lie, and a false match is worse than none: it
     * hands the mixer a confident vote that is wrong.  So it is verified. */
    if (m->pos >= AG_MORD) {
        U32 idx = (m->h[AG_MORD] ^ (m->h[AG_MORD] >> 15)) & m->mmask;
        if (m->mlen > 0 && m->buf[m->mpos & m->bufmask] == c) {
            m->mpos++;
            if (m->mlen < 63) m->mlen++;
        } else {
            U32 cand = m->mindex[idx];
            m->mlen = 0;
            if (cand >= AG_MORD && cand < m->pos) {
                int ok = 1;
                for (int j = 1; j <= AG_MORD; j++)
                    if (m->buf[(cand - j) & m->bufmask] != m->buf[(m->pos - j) & m->bufmask]) { ok = 0; break; }
                if (ok) { m->mpos = cand; m->mlen = 1; }
            }
        }
        m->mindex[idx] = m->pos;
    }
    if (m->pos >= AG_MORD2) {
        U32 idx2 = (m->h[AG_MORD2] ^ (m->h[AG_MORD2] >> 13)) & m->mmask;
        if (m->mlen2 > 0 && m->buf[m->mpos2 & m->bufmask] == c) {
            m->mpos2++;
            if (m->mlen2 < 63) m->mlen2++;
        } else {
            U32 cand = m->mindex2[idx2];
            m->mlen2 = 0;
            if (cand >= AG_MORD2 && cand < m->pos) {
                int ok = 1;
                for (int j = 1; j <= AG_MORD2; j++)
                    if (m->buf[(cand - j) & m->bufmask]
                        != m->buf[(m->pos - j) & m->bufmask]) { ok = 0; break; }
                if (ok) { m->mpos2 = cand; m->mlen2 = 1; }
            }
        }
        m->mindex2[idx2] = m->pos;
    }

    if (m->fmt != AG_F_NONE) {
        ag_struct_byte(m, c);
        /* these contexts need the whole byte; start their misses together */
        for (int k = 0; k < m->nlive; k++)
            if (m->live[k] >= AG_NDIR0) ag_table_prefetch(&m->shared, m->ctx[m->live[k]]);
    }

    m->c0 = 1; m->c0n = 1; m->bitpos = 0;
    ag_set_buckets(m);
}

#endif /* AG_MODEL_H */
