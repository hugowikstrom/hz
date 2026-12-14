// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * argus - a context-mixing codec for structured text, with a gzip command
 * line.
 *
 *     argus [flags] [file ...]      file -> file.agz
 *     argus -d file.agz             back again, byte for byte
 *     argus -t file.agz             verify against the stored CRC
 *     argus pack|unpack < in > out  worker path, for use inside an archiver
 *     argus raw|unraw   < in > out  length and body only, for a container
 *
 * What it is: DaVinci's model stack with two ideas from Aurgus grafted on.
 * A tolerant parser for JSON, XML, CSV or line formats runs beside the coder
 * and tells some of the models where in the document they are; a column
 * predictor looks up the previous token with the same structural address.
 * The bytes are never rewritten, so a wrong parse costs bits and never
 * correctness.  With no parser (-F none, or input that is not text) the
 * coded bytes are DaVinci's exactly.
 *
 * Like DaVinci it pays for its ratio with decode time, which is symmetric
 * with encode time, so it belongs in archives and backups, not page loads.
 *
 * This file is also the library: build it with -DARGUS_NO_MAIN and it
 * exports the argus_* functions of argus.h and nothing else.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include "ag.h"
#include "argus.h"
#include "coder.h"
#include "counter.h"
#include "crc32.h"
#include "filters.h"
#include "table.h"
#include "parser.h"
#include "model.h"

#define AG_VERSION "0.1.0"
#define AG_SUFFIX  ".agz"


/* ------------------------------------------------------------- little end -- */

static void put32(U8 *p, U32 v) {
    p[0] = (U8)v; p[1] = (U8)(v >> 8); p[2] = (U8)(v >> 16); p[3] = (U8)(v >> 24);
}
static void put64(U8 *p, U64 v) { put32(p, (U32)v); put32(p + 4, (U32)(v >> 32)); }
static U32 get32(const U8 *p) {
    return (U32)p[0] | ((U32)p[1] << 8) | ((U32)p[2] << 16) | ((U32)p[3] << 24);
}
static U64 get64(const U8 *p) { return (U64)get32(p) | ((U64)get32(p + 4) << 32); }

/* ------------------------------------------------------------------ codec -- */

/*
 * Run the model over the dictionary without coding anything.
 *
 * The point of a dictionary here is not the one brotli's -D makes.  An LZ
 * prefix dictionary offers match SOURCES and nothing else; this offers the
 * model's whole state - every context table, both match indices, the word
 * model, the stride detector and all five mixers start warm.  A
 * context-mixing codec pays its entire cost at the start of a stream, so on
 * a 500-byte payload that is nearly the whole bill.
 *
 * Both directions call this with the same bytes before the first coded bit,
 * so it cannot desynchronise them: priming touches the model only.
 */
static void ag_prime(AgModel *m, const U8 *d, size_t n) {
    for (size_t i = 0; i < n; i++) {
        U8 c = d[i];
        for (int b = 7; b >= 0; b--) ag_bit(m, NULL, AG_WARM, (c >> b) & 1);
        ag_byte(m, c);
    }
}

/*
 * Code one buffer with the model, returning the coded bytes.
 *
 * The tables are sized for dictionary PLUS payload, because the dictionary
 * occupies them exactly as the payload does; sizing them for the payload
 * alone would hash a 6 kB dictionary into a table built for 500 bytes and
 * spend the warm-up on collisions.
 */
static int ag_code_block(const U8 *in, size_t n, int level, int fmt, AgBuf *body,
                         const U8 *dict, size_t dictn) {
    AgModel *m = ag_model_new((U64)n + (U64)dictn, level, fmt);
    if (!m) return 0;
    AgCoder k;
    if (dictn) ag_prime(m, dict, dictn);
    ag_enc_init(&k, body);
    for (size_t i = 0; i < n; i++) {
        U8 c = in[i];
        for (int b = 7; b >= 0; b--) ag_bit(m, &k, 1, (c >> b) & 1);
        ag_byte(m, c);
    }
    ag_enc_flush(&k);
    ag_model_free(m);
    return !body->err;
}

/*
 * Choose a filter by measuring, not by assuming.  A slice from a third of
 * the way in is coded both ways at a cheap level; the winner is recorded in
 * the header.  The slice is small enough that the probe costs a fraction of
 * the run and large enough that the models have warmed up inside it.
 */
#define AG_PROBE (192u << 10)

static int ag_pick_filter(const U8 *in, size_t n) {
#ifdef AG_FILTER_OFF
    (void)in; (void)n; return AG_FILTER_NONE;      /* for A/B measurement */
#endif
    if (!ag_e8e9_worth_asking(in, n)) return AG_FILTER_NONE;
    size_t slice = n < AG_PROBE ? n : AG_PROBE;
    size_t off = (n - slice) / 3;
    U8 *a = (U8 *)malloc(slice), *b = (U8 *)malloc(slice);
    if (!a || !b) { free(a); free(b); return AG_FILTER_NONE; }
    memcpy(a, in + off, slice);
    memcpy(b, in + off, slice);
    /* The slice is filtered as if it began at its own offset zero, which is
     * not how the whole buffer will be filtered - but the question being
     * asked is only whether absolute addresses model better than relative
     * ones, and that answer does not depend on the base. */
    ag_e8e9(b, slice, 0);
    AgBuf pa = { 0, 0, 0, 0 }, pb = { 0, 0, 0, 0 };
    /* The probe asks one question - do absolute addresses model better than
     * relative ones - and a dictionary changes both answers by the same
     * amount, so it is not primed.  That keeps the probe cheap. */
    int ok = ag_code_block(a, slice, 1, AG_F_NONE, &pa, NULL, 0)
          && ag_code_block(b, slice, 1, AG_F_NONE, &pb, NULL, 0);
    /* A probe that could not finish is not an answer; fall back to no
     * filter rather than to a guess. */
    size_t sa = pa.n, sb = pb.n;
    ag_buf_free(&pa); ag_buf_free(&pb); free(a); free(b);
    if (!ok) return AG_FILTER_NONE;
    return sb < sa ? AG_FILTER_E8E9 : AG_FILTER_NONE;
}

/*
 * fmt < 0 asks for sniffing.  The answer is written in the header, so the
 * decoder never repeats the question and a better sniffer changes nothing
 * about old streams.
 *
 * For text the sniffer is always sure.  For binary data that is dense in
 * markup it only proposes, and the question is settled the way DaVinci
 * settles its filter: by measuring.  A slice from a third of the way in is
 * coded with the XML parser and with none, at a cheap level, and the parser
 * is kept only if it wins by AG_PROBE_MARGIN.  The effect being looked for
 * there is large (a fifth of the slice on Silesia's xml), which is what
 * makes a small cold probe good enough for it; it was NOT good enough to
 * decide about prose, where the effect is a percent or two and only shows
 * on a whole file.  The probe costs the encoder two codings of at most
 * AG_PARSE_PROBE bytes and the decoder nothing.
 */
#define AG_PARSE_PROBE (128u << 10)
#define AG_PROBE_MARGIN 100          /* the parser must win by 1/100 */

static int ag_pick_fmt(const U8 *in, size_t n, int fmt) {
    if (fmt >= 0 && fmt < AG_F_COUNT) return fmt;
    int sure = 1;
    fmt = ag_detect(in, n, AGT(CSV), &sure);
    if (sure || fmt == AG_F_NONE) return fmt;
    if (!AGT(PROBE)) return AGT(PROBE_ELSE) ? fmt : AG_F_NONE;
    size_t slice = n < AG_PARSE_PROBE ? n : AG_PARSE_PROBE;
    size_t off = (n - slice) / 3;
    AgBuf pa = { 0, 0, 0, 0 }, pb = { 0, 0, 0, 0 };
    int ok = ag_code_block(in + off, slice, 1, fmt, &pa, NULL, 0)
          && ag_code_block(in + off, slice, 1, AG_F_NONE, &pb, NULL, 0);
    size_t with = pa.n, without = pb.n;
    ag_buf_free(&pa); ag_buf_free(&pb);
    /* A probe that could not finish is not an answer: no parser. */
    if (!ok) return AG_F_NONE;
    return with + with / AG_PROBE_MARGIN < without ? fmt : AG_F_NONE;
}

/*
 * One stream is one block and a block's length is 32 bits, so 4 GiB is the
 * most a stream can hold.  DaVinci writes the low 32 bits of a longer input
 * and reports success; the stream then fails "length mismatch" when it is
 * read back, which is the backup that cannot be restored.  Here it is
 * refused before a byte is written.  (Read off the code, not reproduced: it
 * needs a 4 GiB input and several hours.)
 */
#define AG_MAX_INPUT 0xfffffffeull
static const char *ag_too_large = "input too large: one stream holds at most 4 GiB";

static int ag_compress(const U8 *in, size_t n, int level, int fmt, AgBuf *out,
                      const U8 *dict, size_t dictn) {
    U8 hdr[AG_HDR];
    fmt = ag_pick_fmt(in, n, fmt);
    /* A parser and the x86 filter never meet: the filter is for machine
     * code, and machine code is never given a parser. */
    int filter = n && fmt == AG_F_NONE ? ag_pick_filter(in, n) : AG_FILTER_NONE;
    U8 *work = NULL;
    if (filter == AG_FILTER_E8E9) {
        work = (U8 *)malloc(n);
        if (!work) return 0;
        memcpy(work, in, n);
        ag_e8e9(work, n, 0);
    }
    memset(hdr, 0, sizeof hdr);
    memcpy(hdr, AG_MAGIC, 4);
    hdr[4] = AG_FORMAT;
    hdr[5] = AG_PROFILE_CM;
    hdr[6] = AG_MODELSET;
    hdr[7] = (U8)level;
    hdr[8] = 0;                      /* one block for the whole input */
    hdr[9] = (U8)filter;
    hdr[10] = (U8)fmt;
    hdr[11] = dictn ? AG_FLAG_DICT : 0;
    put64(hdr + 12, (U64)n);
    put32(hdr + 20, ag_crc(0, in, n));   /* over the ORIGINAL bytes */
    for (size_t i = 0; i < AG_HDR; i++) ag_buf_put(out, hdr[i]);
    if (dictn) {
        U8 dh[AG_DICTHDR];
        put32(dh, ag_crc(0, dict, dictn));
        for (size_t i = 0; i < AG_DICTHDR; i++) ag_buf_put(out, dh[i]);
    }

    if (n) {
        AgBuf body = { 0, 0, 0, 0 };
        if (!ag_code_block(work ? work : in, n, level, fmt, &body, dict, dictn)) {
            free(work); ag_buf_free(&body); return 0;
        }
        U8 bh[AG_BLKHDR];
        put32(bh, (U32)n);
        put32(bh + 4, (U32)body.n);
        for (size_t i = 0; i < AG_BLKHDR; i++) ag_buf_put(out, bh[i]);
        for (size_t i = 0; i < body.n; i++) ag_buf_put(out, body.d[i]);
        ag_buf_free(&body);
    }
    free(work);
    U8 end[AG_BLKHDR] = { 0 };
    for (size_t i = 0; i < AG_BLKHDR; i++) ag_buf_put(out, end[i]);
    return !out->err;
}

/*
 * Decompression refuses anything it cannot reproduce exactly rather than
 * doing its best: a codec whose output depends on how it guessed is not a
 * codec.  Unknown version, profile or model set are all refusals.
 */
static const char *ag_decompress(const U8 *in, size_t n, AgBuf *out, U32 *crc_out,
                                 const U8 *dict, size_t dictn) {
    if (n < AG_HDR || memcmp(in, AG_MAGIC, 4) != 0) return "not an Argus stream";
    if (in[4] != AG_FORMAT) return "unknown format version";
    if (in[5] != AG_PROFILE_CM) return "unknown profile";
    if (in[6] != AG_MODELSET) return "unknown model set";
    int level = in[7];
    if (level < 1 || level > 9) return "bad level";
    int filter = in[9];
    if (filter > AG_FILTER_E8E9) return "unknown filter";
    int fmt = in[10];
    if (fmt >= AG_F_COUNT) return "unknown parser";
    if (in[11] & ~(U8)AG_FLAG_DICT) return "unknown flags";
    U64 total = get64(in + 12);
    /*
     * 0xffff...ff means "length not known in advance".  Nothing writes it -
     * ag_compress always has the whole buffer - and accepting it is what let
     * a hand-built stream with one block claiming 4 GiB run until it was
     * killed, because `got + raw > total` cannot bound anything against a
     * total that is already the maximum.  Refusing it closes that exactly,
     * with no invented constant.  A streaming writer may have it back when it
     * also says how a reader is to bound itself.
     *
     * What is still NOT refused, and should be said rather than hidden: a
     * stream that honestly declares 4 GiB is decoded, slowly, and fails its
     * CRC at the end.  That is the decoder doing what the stream says.
     */
    if (total == 0xffffffffffffffffull) return "length not declared";
    *crc_out = get32(in + 20);

    size_t p = AG_HDR;
    /*
     * A dictionary mismatch is refused here, before a single bit is decoded.
     * It would otherwise decode to garbage that only fails the CRC at the
     * end - a true answer, but one that cannot say WHY, and the reader needs
     * to be told it has the wrong dictionary rather than a damaged file.
     */
    int want_dict = (in[11] & AG_FLAG_DICT) != 0;
    if (want_dict) {
        if (!dictn) return "stream needs a dictionary (-D)";
        if (p + AG_DICTHDR > n) return "truncated stream";
        if (get32(in + p) != ag_crc(0, dict, dictn)) return "wrong dictionary";
        p += AG_DICTHDR;
    } else if (dictn) {
        return "stream was packed without a dictionary";
    }
    U64 got = 0;
    for (;;) {
        if (p + AG_BLKHDR > n) return "truncated stream";
        U32 raw = get32(in + p), coded = get32(in + p + 4);
        p += AG_BLKHDR;
        if (raw == 0) break;
        if (coded > n - p) return "truncated block";
        if (got + raw > total) return "block overruns length";
        AgModel *m = ag_model_new((U64)raw + (U64)dictn, level, fmt);
        if (!m) return "out of memory";
        AgCoder k;
        if (dictn) ag_prime(m, dict, dictn);
        ag_dec_init(&k, in + p, coded);
        int cut = 0;
        for (U32 i = 0; i < raw; i++) {
            U32 c = 0;
            for (int b = 0; b < 8; b++) c = (c << 1) | (U32)ag_bit(m, &k, 0, 0);
            if (ag_dec_overrun(&k)) { cut = 1; break; }
            ag_buf_put(out, (U8)c);
            ag_byte(m, (U8)c);
        }
        ag_model_free(m);
        if (cut) return "truncated block";
        if (out->err) return "out of memory";
        p += coded;
        got += raw;
    }
    if (got != total) return "length mismatch";
    if (filter == AG_FILTER_E8E9 && out->d) ag_e8e9(out->d, out->n, 1);
    return NULL;
}

/* ------------------------------------------------------------------- raw -- */
/*
 * The container primitive: coded bytes behind a length, and nothing else.
 *
 * The 24-byte header earns its place in a file but not in a QR code, where a
 * payload is 300-3000 bytes and 28 bytes of magic, version, filter id, CRC
 * and dictionary CRC is 4-9 % of the symbol.  Every field in it is something
 * the container already knows: hZqr's own header names the codec, the
 * profile and the dictionary version, and hz's block table carries the
 * length and the checksum.  Paying for it twice is paying for it once too
 * often.
 *
 * So raw mode writes LEB128(raw length) followed by the coded block.  What it
 * does NOT write is the model set, and that is a real obligation on the
 * caller rather than an oversight: these bits are only decodable by the model
 * stack that produced them, so a container that stores raw streams must pin
 * the model set in ITS codec identifier and mint a new one when the models
 * change.  hZqr versions its dictionaries for exactly this reason, and the
 * same discipline covers this.  A format that cannot say what it needs must
 * be used only where something else can.
 */
static void ag_put_leb(AgBuf *b, U64 v) {
    do { U8 c = (U8)(v & 127); v >>= 7; ag_buf_put(b, (U8)(c | (v ? 128 : 0))); } while (v);
}
static const U8 *ag_get_leb(const U8 *p, const U8 *end, U64 *out) {
    U64 v = 0;
    int shift = 0;
    while (p < end) {
        U8 c = *p++;
        v |= (U64)(c & 127) << shift;
        if (!(c & 128)) { *out = v; return p; }
        shift += 7;
        if (shift > 63) return NULL;
    }
    return NULL;
}

/*
 * Argus adds one thing to DaVinci's raw form: the parser id rides in the low
 * three bits of the length, because the decoder cannot run without it and
 * the container has nowhere else to learn it.  It costs a whole extra byte
 * only for lengths that straddle a LEB128 boundary.
 */
static int ag_raw_pack(const U8 *in, size_t n, int level, int fmt, AgBuf *out,
                       const U8 *dict, size_t dictn) {
    fmt = ag_pick_fmt(in, n, fmt);
    if ((U64)n >> 60) return 0;
    ag_put_leb(out, ((U64)n << 3) | (U64)fmt);
    if (!n) return !out->err;
    AgBuf body = { 0, 0, 0, 0 };
    if (!ag_code_block(in, n, level, fmt, &body, dict, dictn)) { ag_buf_free(&body); return 0; }
    for (size_t i = 0; i < body.n; i++) ag_buf_put(out, body.d[i]);
    ag_buf_free(&body);
    return !out->err;
}

/*
 * `max` is the largest output the caller will accept, and it is not optional
 * courtesy: raw mode has no magic, no version and no checksum, so a length
 * read out of attacker-chosen bytes is indistinguishable from a real one.
 * Two thousand bytes of noise happily declare 2^63 and the decoder grinds
 * until it is killed - which is the whole surface a scanned QR code is.
 *
 * There is no bound the format can supply instead.  A ratio cap looks
 * principled and is not: eight MiB of zeros codes to 5 922 bytes, 1 417:1,
 * and the ratio keeps climbing with length because the cost is the warm-up,
 * so any constant would refuse legitimate data.  The container knows its own
 * limit - hZqr's is one QR symbol - so the container states it.
 */
static const char *ag_raw_unpack(const U8 *in, size_t n, int level, AgBuf *out,
                                 const U8 *dict, size_t dictn, U64 max) {
    U64 raw = 0;
    const U8 *p = ag_get_leb(in, in + n, &raw);
    if (!p) return "truncated raw stream";
    int fmt = (int)(raw & 7);
    raw >>= 3;
    if (max && raw > max) return "raw length exceeds the limit";
    if (!raw) return NULL;
    AgModel *m = ag_model_new(raw + (U64)dictn, level, fmt);
    if (!m) return "out of memory";
    if (dictn) ag_prime(m, dict, dictn);
    AgCoder k;
    ag_dec_init(&k, p, (size_t)(in + n - p));
    int cut = 0;
    for (U64 i = 0; i < raw; i++) {
        U32 c = 0;
        for (int b = 0; b < 8; b++) c = (c << 1) | (U32)ag_bit(m, &k, 0, 0);
        if (ag_dec_overrun(&k)) { cut = 1; break; }
        ag_buf_put(out, (U8)c);
        ag_byte(m, (U8)c);
    }
    ag_model_free(m);
    if (cut) return "truncated raw stream";
    return out->err ? "out of memory" : NULL;
}

/* --------------------------------------------------------------- library -- */
/*
 * The entry points declared in argus.h.  They are the only symbols with
 * external linkage in this file apart from main(), and main() is compiled
 * out by -DARGUS_NO_MAIN.  Nothing here prints or exits.
 */
void argus_init(void) {
    static int done;
    if (done) return;
    ag_build_stretch();
    ag_build_rates();
    ag_crc_init();
    ag_tune_init();
    done = 1;
}

int argus_modelset(void) { return AG_MODELSET; }

void argus_free(uint8_t *p) { free(p); }

static const char *ag_hand_over(AgBuf *b, const char *err, uint8_t **out, size_t *outn) {
    if (!err && b->err) err = "out of memory";
    if (err) { ag_buf_free(b); *out = NULL; *outn = 0; return err; }
    if (!b->d) {                         /* an empty result is still a buffer */
        b->d = (U8 *)malloc(1);
        if (!b->d) { *out = NULL; *outn = 0; return "out of memory"; }
    }
    *out = b->d; *outn = b->n;
    return NULL;
}

const char *argus_pack_ex(const uint8_t *in, size_t n, int level, int parser,
                          const uint8_t *dict, size_t dictn,
                          uint8_t **out, size_t *outn) {
    AgBuf b = { 0, 0, 0, 0 };
    argus_init();
    if (level < 1 || level > 9) { *out = NULL; *outn = 0; return "bad level"; }
    if (parser >= AG_F_COUNT) { *out = NULL; *outn = 0; return "unknown parser"; }
    if (!dict) dictn = 0;
    if ((U64)n > AG_MAX_INPUT) { *out = NULL; *outn = 0; return ag_too_large; }
    int ok = ag_compress(in, n, level, parser, &b, dict, dictn);
    return ag_hand_over(&b, ok ? NULL : "out of memory", out, outn);
}

const char *argus_unpack_ex(const uint8_t *in, size_t n,
                            const uint8_t *dict, size_t dictn,
                            uint8_t **out, size_t *outn) {
    AgBuf b = { 0, 0, 0, 0 };
    U32 crc = 0;
    argus_init();
    if (!dict) dictn = 0;
    const char *err = ag_decompress(in, n, &b, &crc, dict, dictn);
    if (!err && !b.err && ag_crc(0, b.d, b.n) != crc) err = "checksum mismatch";
    return ag_hand_over(&b, err, out, outn);
}

const char *argus_pack(const uint8_t *in, size_t n, int level,
                       uint8_t **out, size_t *outn) {
    return argus_pack_ex(in, n, level, ARGUS_PARSER_AUTO, NULL, 0, out, outn);
}

const char *argus_unpack(const uint8_t *in, size_t n, uint8_t **out, size_t *outn) {
    return argus_unpack_ex(in, n, NULL, 0, out, outn);
}

const char *argus_raw_pack(const uint8_t *in, size_t n, int level, int parser,
                           const uint8_t *dict, size_t dictn,
                           uint8_t **out, size_t *outn) {
    AgBuf b = { 0, 0, 0, 0 };
    argus_init();
    if (level < 1 || level > 9) { *out = NULL; *outn = 0; return "bad level"; }
    if (parser >= AG_F_COUNT) { *out = NULL; *outn = 0; return "unknown parser"; }
    if (!dict) dictn = 0;
    if ((U64)n > AG_MAX_INPUT) { *out = NULL; *outn = 0; return ag_too_large; }
    int ok = ag_raw_pack(in, n, level, parser, &b, dict, dictn);
    return ag_hand_over(&b, ok ? NULL : "out of memory", out, outn);
}

const char *argus_raw_unpack(const uint8_t *in, size_t n, int level,
                             const uint8_t *dict, size_t dictn, uint64_t max,
                             uint8_t **out, size_t *outn) {
    AgBuf b = { 0, 0, 0, 0 };
    argus_init();
    if (level < 1 || level > 9) { *out = NULL; *outn = 0; return "bad level"; }
    if (!dict) dictn = 0;
    const char *err = ag_raw_unpack(in, n, level, &b, dict, dictn, max);
    return ag_hand_over(&b, err, out, outn);
}

#ifndef ARGUS_NO_MAIN
/* ------------------------------------------------------------------- i/o -- */

static const char *prog = "argus";
static int opt_level = 6, opt_stdout = 0, opt_keep = 0, opt_force = 0,
           opt_quiet = 0, opt_test = 0, opt_decompress = 0;
static int exit_code = 0;
static int opt_fmt = -1;               /* -F: parser, or -1 to sniff */
static const U8 *opt_dict = NULL;      /* -D: dictionary bytes, or NULL */
static size_t opt_dictn = 0;

static void die(const char *m) { fprintf(stderr, "%s: %s\n", prog, m); exit(2); }
static void warn(const char *m, const char *f) {
    if (!opt_quiet) fprintf(stderr, "%s: %s: %s\n", prog, f, m);
    if (exit_code < 1) exit_code = 1;
}

static int fmt_of(const char *s) {
    static const char *nm[AG_F_COUNT] = { "none", "json", "xml", "lines",
                                          "csv", "csv-semicolon", "tsv", "csv-pipe" };
    if (strcmp(s, "auto") == 0) return -1;
    for (int i = 0; i < AG_F_COUNT; i++) if (strcmp(s, nm[i]) == 0) return i;
    die("-F takes auto, none, json, xml, lines, csv, csv-semicolon, tsv or csv-pipe");
    return -1;
}

static U8 *slurp(FILE *f, size_t *n) {
    size_t cap = 1 << 20, len = 0;
    U8 *d = (U8 *)malloc(cap);
    if (!d) die("out of memory");
    for (;;) {
        if (len == cap) {
            cap *= 2;
            U8 *q = (U8 *)realloc(d, cap);
            if (!q) { free(d); die("out of memory"); }
            d = q;
        }
        size_t r = fread(d + len, 1, cap - len, f);
        len += r;
        if (r == 0) break;
    }
    *n = len;
    return d;
}

static int spit(FILE *f, const U8 *d, size_t n) {
    return n == 0 || fwrite(d, 1, n, f) == n;
}

/*
 * raw/unraw: argus raw [-D dict] [-F parser] [-n max] [-1..-9] < in > out
 *
 * Its own tiny argument parser, because the gzip surface above owns -c, -k
 * and suffix rules that mean nothing to a stream with no header.
 */
static int do_raw(int argc, char **argv) {
    int unpack = argv[1][0] == 'u';
    const U8 *dict = NULL;
    size_t dictn = 0;
    int level = 6;
    /*
     * A CLI policy, not a format rule: 64 MiB is far past any payload a
     * container with no header would carry, and small enough that a lie is
     * refused rather than run.  -n raises or removes it.
     */
    U64 max = 64ull << 20;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-n") == 0) {
            if (++i >= argc) die("-n needs a byte count");
            max = strtoull(argv[i], NULL, 10);
            continue;
        }
        if (strcmp(a, "-D") == 0) {
            if (++i >= argc) die("-D needs a file");
            FILE *df = fopen(argv[i], "rb");
            if (!df) die("cannot open the dictionary");
            size_t dn;
            U8 *d = slurp(df, &dn);
            fclose(df);
            if (!dn) die("the dictionary is empty");
            dict = d; dictn = dn;
        } else if (a[0] == '-' && a[1] >= '1' && a[1] <= '9' && a[2] == 0) {
            level = a[1] - '0';
        } else if (strcmp(a, "-q") == 0) {
            opt_quiet = 1;
        } else if (strcmp(a, "-F") == 0) {
            if (++i >= argc) die("-F needs a parser name");
            opt_fmt = fmt_of(argv[i]);
        } else {
            die("usage: argus raw|unraw [-D dict] [-F parser] [-n max] [-1..-9] < in > out");
        }
    }
    size_t n;
    U8 *in = slurp(stdin, &n);
    AgBuf out = { 0, 0, 0, 0 };
    int ok;
    if (unpack) {
        const char *err = ag_raw_unpack(in, n, level, &out, dict, dictn, max);
        if (err) { fprintf(stderr, "%s: %s\n", prog, err); return 2; }
        ok = spit(stdout, out.d, out.n);
    } else {
        if ((U64)n > AG_MAX_INPUT) die(ag_too_large);
        if (!ag_raw_pack(in, n, level, opt_fmt, &out, dict, dictn)) die("out of memory");
        ok = spit(stdout, out.d, out.n);
    }
    free(in); ag_buf_free(&out);
    return ok ? 0 : 2;
}

/* ------------------------------------------------------------------- main -- */

static void usage(FILE *f) {
    fprintf(f,
"usage: %s [-cdfkqtV19] [-F parser] [-D dict] [file ...]\n"
"  -d  decompress      -c  write to stdout      -k  keep the input file\n"
"  -t  test: verify the stored CRC without writing the result\n"
"  -f  force           -q  quiet                -V  version\n"
"  -F  parser: auto (default), none, json, xml, lines, csv, csv-semicolon,\n"
"      tsv, csv-pipe.  The parser only supplies context, so a wrong one\n"
"      costs bits and never correctness; it is recorded in the stream.\n"
"  -D  dict: prime the model on this file first - give the SAME file when\n"
"      unpacking.  Unlike an LZ prefix dictionary it warms every model, so\n"
"      it is what makes short payloads worth packing at all.\n"
"  -1..-9  level: higher means bigger tables (default 6).  The table is\n"
"      capped by the input, so below a few hundred kB every level gives\n"
"      byte-identical output - measured, not assumed.\n"
"\n"
"Container verbs: pack|unpack (framed), raw|unraw (length and body only,\n"
"for a container that owns the codec identity), modelset (prints it).\n"
"`%s sniff file ...` prints the parser that would be chosen.\n"
"\n"
"Packs a file to file%s and replaces it, as gzip does.  Unpacking takes as\n"
"long as packing, because the model is rebuilt bit by bit on the way out\n"
"as well.  Built for archives.\n", prog, prog, AG_SUFFIX);
}

static int do_stream(FILE *fin, FILE *fout) {
    size_t n;
    U8 *in = slurp(fin, &n);
    AgBuf out = { 0, 0, 0, 0 };
    int ok;
    if (opt_decompress) {
        U32 crc = 0;
        const char *err = ag_decompress(in, n, &out, &crc, opt_dict, opt_dictn);
        if (err) { free(in); ag_buf_free(&out); fprintf(stderr, "%s: %s\n", prog, err); return 0; }
        if (ag_crc(0, out.d, out.n) != crc) {
            free(in); ag_buf_free(&out);
            fprintf(stderr, "%s: checksum mismatch\n", prog); return 0;
        }
    } else if ((U64)n > AG_MAX_INPUT) {
        free(in); die(ag_too_large);
    } else if (!ag_compress(in, n, opt_level, opt_fmt, &out, opt_dict, opt_dictn)) {
        free(in); ag_buf_free(&out); die("out of memory");
    }
    ok = spit(fout, out.d, out.n);
    free(in); ag_buf_free(&out);
    return ok;
}

static int do_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { warn(strerror(errno), path); return 0; }
    size_t n;
    U8 *in = slurp(f, &n);
    fclose(f);

    AgBuf out = { 0, 0, 0, 0 };
    U32 crc = 0;
    if (opt_decompress || opt_test) {
        const char *err = ag_decompress(in, n, &out, &crc, opt_dict, opt_dictn);
        if (!err && ag_crc(0, out.d, out.n) != crc) err = "checksum mismatch";
        if (err) { warn(err, path); free(in); ag_buf_free(&out); return 0; }
        if (opt_test) {
            if (!opt_quiet) printf("%s: OK, %zu bytes\n", path, out.n);
            free(in); ag_buf_free(&out); return 1;
        }
    } else if ((U64)n > AG_MAX_INPUT) {
        warn(ag_too_large, path); free(in); return 0;
    } else if (!ag_compress(in, n, opt_level, opt_fmt, &out, opt_dict, opt_dictn)) {
        free(in); ag_buf_free(&out); die("out of memory");
    }
    free(in);

    if (opt_stdout) {
        int ok = spit(stdout, out.d, out.n);
        ag_buf_free(&out);
        if (!ok) warn("write failed", path);
        return ok;
    }

    /* Build the destination name the way gzip does. */
    size_t plen = strlen(path), slen = strlen(AG_SUFFIX);
    char *dst;
    if (opt_decompress) {
        if (plen <= slen || strcmp(path + plen - slen, AG_SUFFIX) != 0) {
            warn("unknown suffix, skipped", path); ag_buf_free(&out); return 0;
        }
        dst = (char *)malloc(plen - slen + 1);
        if (!dst) die("out of memory");
        memcpy(dst, path, plen - slen); dst[plen - slen] = 0;
    } else {
        dst = (char *)malloc(plen + slen + 1);
        if (!dst) die("out of memory");
        memcpy(dst, path, plen); memcpy(dst + plen, AG_SUFFIX, slen + 1);
    }

    struct stat st;
    if (!opt_force && stat(dst, &st) == 0) {
        warn("output exists, use -f", dst);
        free(dst); ag_buf_free(&out); return 0;
    }
    FILE *o = fopen(dst, "wb");
    if (!o) { warn(strerror(errno), dst); free(dst); ag_buf_free(&out); return 0; }
    int ok = spit(o, out.d, out.n);
    if (fclose(o) != 0) ok = 0;
    ag_buf_free(&out);
    if (!ok) { warn("write failed", dst); unlink(dst); free(dst); return 0; }

    /* Carry the timestamp and mode over, then drop the input unless asked. */
    if (stat(path, &st) == 0) {
        struct utimbuf ut = { st.st_atime, st.st_mtime };
        chmod(dst, st.st_mode & 07777);
        utime(dst, &ut);
    }
    if (!opt_keep && unlink(path) != 0) warn(strerror(errno), path);
    free(dst);
    return 1;
}

int main(int argc, char **argv) {
    argus_init();

    int first = 1;
    if (argc > 1 && (strcmp(argv[1], "pack") == 0 || strcmp(argv[1], "unpack") == 0)) {
        opt_decompress = (argv[1][0] == 'u');
        return do_stream(stdin, stdout) ? 0 : 2;
    }
    if (argc > 1 && (strcmp(argv[1], "raw") == 0 || strcmp(argv[1], "unraw") == 0))
        return do_raw(argc, argv);
    /*
     * A raw stream carries no model set, so a container that stores one must
     * pin it in its own codec identifier.  It can only do that if it can ask,
     * and a promise in a README is not something a build can check.
     */
    /*
     * What would be chosen, without packing anything: the parser, and
     * whether the sniffer was sure or a probe had to settle it.
     */
    if (argc > 1 && strcmp(argv[1], "sniff") == 0) {
        static const char *nm[AG_F_COUNT] = { "none", "json", "xml", "lines",
                                              "csv", "csv-semicolon", "tsv", "csv-pipe" };
        for (int i = 2; i < argc; i++) {
            FILE *f = fopen(argv[i], "rb");
            if (!f) { warn(strerror(errno), argv[i]); continue; }
            size_t n;
            U8 *in = slurp(f, &n);
            fclose(f);
            int sure = 1, guess = ag_detect(in, n, AGT(CSV), &sure);
            int fmt = ag_pick_fmt(in, n, -1);
            printf("%s: %s (%s%s)\n", argv[i], nm[fmt],
                   sure ? "sure" : "probed, sniffer proposed ", sure ? "" : nm[guess]);
            free(in);
        }
        return exit_code;
    }
    if (argc > 1 && strcmp(argv[1], "modelset") == 0) {
        printf("%d\n", AG_MODELSET);
        return 0;
    }
    int i;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || a[1] == 0) break;
        if (strcmp(a, "--help") == 0) { usage(stdout); return 0; }
        if (strcmp(a, "--version") == 0) { printf("%s %s\n", prog, AG_VERSION); return 0; }
        if (a[1] == 'F' && a[2] == 0) {
            if (++i >= argc) die("-F needs a parser name");
            opt_fmt = fmt_of(argv[i]);
            continue;
        }
        /* -D takes a path, so it is handled before the bundled-flag loop. */
        if (a[1] == 'D' && a[2] == 0) {
            if (++i >= argc) die("-D needs a file");
            FILE *df = fopen(argv[i], "rb");
            if (!df) die("cannot open the dictionary");
            size_t dn;
            U8 *d = slurp(df, &dn);
            fclose(df);
            if (!dn) die("the dictionary is empty");
            opt_dict = d; opt_dictn = dn;     /* freed by exit */
            continue;
        }
        for (int j = 1; a[j]; j++) {
            switch (a[j]) {
            case 'd': opt_decompress = 1; break;
            case 'c': opt_stdout = 1; break;
            case 'k': opt_keep = 1; break;
            case 'f': opt_force = 1; break;
            case 'q': opt_quiet = 1; break;
            case 't': opt_test = 1; break;
            case 'h': usage(stdout); return 0;
            case 'V': printf("%s %s\n", prog, AG_VERSION); return 0;
            case '1': case '2': case '3': case '4': case '5':
            case '6': case '7': case '8': case '9':
                opt_level = a[j] - '0'; break;
            default:
                fprintf(stderr, "%s: unknown flag -%c\n", prog, a[j]);
                usage(stderr);
                return 2;
            }
        }
    }
    first = i;
    if (first >= argc) return do_stream(stdin, stdout) ? exit_code : 2;
    for (; first < argc; first++) do_file(argv[first]);
    return exit_code;
}
#endif /* ARGUS_NO_MAIN */
