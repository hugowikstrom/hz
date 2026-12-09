// SPDX-License-Identifier: GPL-2.0-only
/*
 * davinci - a context-mixing codec with a gzip command line.
 *
 *     davinci [flags] [file ...]      file -> file.dvz
 *     davinci -d file.dvz             back again, byte for byte
 *     davinci -t file.dvz             verify against the stored CRC
 *     davinci pack|unpack < in > out  worker path, for use inside an archiver
 *
 * The surface is gzip's on purpose.  A codec that insists on its own verbs
 * cannot be dropped into an existing pipeline, and one that cannot be
 * dropped in never gets measured against anything.
 *
 * What it is: brotli and zlib spend their bits through a static prefix code,
 * which costs little when the model is weak and a great deal once the model
 * is strong - measured on Silesia, an optimal Huffman code over the same
 * order-2 model costs 3.7 % to 21.9 % more than arithmetic coding of that
 * model, and transmitting the trees costs 2.74 bits/byte on an executable.
 * DaVinci therefore has no code tables and no transmitted model at all: it
 * predicts each bit with many models at once and codes it arithmetically.
 * It pays for that with decode time, which is symmetric with encode time,
 * so it belongs in archives and backups rather than in page loads.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include "dv.h"
#include "coder.h"
#include "counter.h"
#include "crc32.h"
#include "filters.h"
#include "table.h"
#include "model.h"

#define DV_VERSION "0.1.0"
#define DV_SUFFIX  ".dvz"

static const char *prog = "davinci";
static int opt_level = 6, opt_stdout = 0, opt_keep = 0, opt_force = 0,
           opt_quiet = 0, opt_test = 0, opt_decompress = 0;
static int exit_code = 0;

static void die(const char *m) { fprintf(stderr, "%s: %s\n", prog, m); exit(2); }
static void warn(const char *m, const char *f) {
    if (!opt_quiet) fprintf(stderr, "%s: %s: %s\n", prog, f, m);
    if (exit_code < 1) exit_code = 1;
}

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

/* Code one buffer with the model, returning the coded bytes. */
static int dv_code_block(const U8 *in, size_t n, int level, DvBuf *body) {
    DvModel *m = dv_model_new((U64)n, level);
    if (!m) return 0;
    DvCoder k;
    dv_enc_init(&k, body);
    for (size_t i = 0; i < n; i++) {
        U8 c = in[i];
        for (int b = 7; b >= 0; b--) dv_bit(m, &k, 1, (c >> b) & 1);
        dv_byte(m, c);
    }
    dv_enc_flush(&k);
    dv_model_free(m);
    return !body->err;
}

/*
 * Choose a filter by measuring, not by assuming.  A slice from a third of
 * the way in is coded both ways at a cheap level; the winner is recorded in
 * the header.  The slice is small enough that the probe costs a fraction of
 * the run and large enough that the models have warmed up inside it.
 */
#define DV_PROBE (192u << 10)

static int dv_pick_filter(const U8 *in, size_t n) {
#ifdef DV_FILTER_OFF
    (void)in; (void)n; return DV_FILTER_NONE;      /* for A/B measurement */
#endif
    if (!dv_e8e9_worth_asking(in, n)) return DV_FILTER_NONE;
    size_t slice = n < DV_PROBE ? n : DV_PROBE;
    size_t off = (n - slice) / 3;
    U8 *a = (U8 *)malloc(slice), *b = (U8 *)malloc(slice);
    if (!a || !b) { free(a); free(b); return DV_FILTER_NONE; }
    memcpy(a, in + off, slice);
    memcpy(b, in + off, slice);
    /* The slice is filtered as if it began at its own offset zero, which is
     * not how the whole buffer will be filtered - but the question being
     * asked is only whether absolute addresses model better than relative
     * ones, and that answer does not depend on the base. */
    dv_e8e9(b, slice, 0);
    DvBuf pa = { 0, 0, 0, 0 }, pb = { 0, 0, 0, 0 };
    int ok = dv_code_block(a, slice, 1, &pa) && dv_code_block(b, slice, 1, &pb);
    /* A probe that could not finish is not an answer; fall back to no
     * filter rather than to a guess. */
    size_t sa = pa.n, sb = pb.n;
    dv_buf_free(&pa); dv_buf_free(&pb); free(a); free(b);
    if (!ok) return DV_FILTER_NONE;
    return sb < sa ? DV_FILTER_E8E9 : DV_FILTER_NONE;
}

static int dv_compress(const U8 *in, size_t n, int level, DvBuf *out) {
    U8 hdr[DV_HDR];
    int filter = n ? dv_pick_filter(in, n) : DV_FILTER_NONE;
    U8 *work = NULL;
    if (filter == DV_FILTER_E8E9) {
        work = (U8 *)malloc(n);
        if (!work) return 0;
        memcpy(work, in, n);
        dv_e8e9(work, n, 0);
    }
    memset(hdr, 0, sizeof hdr);
    memcpy(hdr, DV_MAGIC, 4);
    hdr[4] = DV_FORMAT;
    hdr[5] = DV_PROFILE_CM;
    hdr[6] = 1;                      /* model set */
    hdr[7] = (U8)level;
    hdr[8] = 0;                      /* one block for the whole input */
    hdr[9] = (U8)filter;
    put64(hdr + 12, (U64)n);
    put32(hdr + 20, dv_crc(0, in, n));   /* over the ORIGINAL bytes */
    for (size_t i = 0; i < DV_HDR; i++) dv_buf_put(out, hdr[i]);

    if (n) {
        DvBuf body = { 0, 0, 0, 0 };
        if (!dv_code_block(work ? work : in, n, level, &body)) {
            free(work); dv_buf_free(&body); return 0;
        }
        U8 bh[DV_BLKHDR];
        put32(bh, (U32)n);
        put32(bh + 4, (U32)body.n);
        for (size_t i = 0; i < DV_BLKHDR; i++) dv_buf_put(out, bh[i]);
        for (size_t i = 0; i < body.n; i++) dv_buf_put(out, body.d[i]);
        dv_buf_free(&body);
    }
    free(work);
    U8 end[DV_BLKHDR] = { 0 };
    for (size_t i = 0; i < DV_BLKHDR; i++) dv_buf_put(out, end[i]);
    return !out->err;
}

/*
 * Decompression refuses anything it cannot reproduce exactly rather than
 * doing its best: a codec whose output depends on how it guessed is not a
 * codec.  Unknown version, profile or model set are all refusals.
 */
static const char *dv_decompress(const U8 *in, size_t n, DvBuf *out, U32 *crc_out) {
    if (n < DV_HDR || memcmp(in, DV_MAGIC, 4) != 0) return "not a DaVinci stream";
    if (in[4] != DV_FORMAT) return "unknown format version";
    if (in[5] != DV_PROFILE_CM) return "unknown profile";
    if (in[6] != 1) return "unknown model set";
    int level = in[7];
    if (level < 1 || level > 9) return "bad level";
    int filter = in[9];
    if (filter > DV_FILTER_E8E9 || in[10] || in[11]) return "unknown filter";
    U64 total = get64(in + 12);
    *crc_out = get32(in + 20);

    size_t p = DV_HDR;
    U64 got = 0;
    for (;;) {
        if (p + DV_BLKHDR > n) return "truncated stream";
        U32 raw = get32(in + p), coded = get32(in + p + 4);
        p += DV_BLKHDR;
        if (raw == 0) break;
        if (coded > n - p) return "truncated block";
        if (total != 0xffffffffffffffffull && got + raw > total) return "block overruns length";
        DvModel *m = dv_model_new(raw, level);
        if (!m) return "out of memory";
        DvCoder k;
        dv_dec_init(&k, in + p, coded);
        for (U32 i = 0; i < raw; i++) {
            U32 c = 0;
            for (int b = 0; b < 8; b++) c = (c << 1) | (U32)dv_bit(m, &k, 0, 0);
            dv_buf_put(out, (U8)c);
            dv_byte(m, (U8)c);
        }
        dv_model_free(m);
        if (out->err) return "out of memory";
        p += coded;
        got += raw;
    }
    if (total != 0xffffffffffffffffull && got != total) return "length mismatch";
    if (filter == DV_FILTER_E8E9 && out->d) dv_e8e9(out->d, out->n, 1);
    return NULL;
}

/* ------------------------------------------------------------------- i/o -- */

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

/* ------------------------------------------------------------------- main -- */

static void usage(FILE *f) {
    fprintf(f,
"usage: %s [-cdfkqtV19] [file ...]\n"
"  -d  decompress      -c  write to stdout      -k  keep the input file\n"
"  -t  test: verify the stored CRC without writing the result\n"
"  -f  force           -q  quiet                -V  version\n"
"  -1..-9  level: higher means more models and more memory (default 6)\n"
"\n"
"Packs a file to file%s and replaces it, as gzip does.  Smaller than\n"
"brotli -q11 and faster to pack; much slower to unpack, because the model\n"
"must be rebuilt bit by bit on the way out as well.  Built for archives.\n", prog, DV_SUFFIX);
}

static int do_stream(FILE *fin, FILE *fout) {
    size_t n;
    U8 *in = slurp(fin, &n);
    DvBuf out = { 0, 0, 0, 0 };
    int ok;
    if (opt_decompress) {
        U32 crc = 0;
        const char *err = dv_decompress(in, n, &out, &crc);
        if (err) { free(in); dv_buf_free(&out); fprintf(stderr, "%s: %s\n", prog, err); return 0; }
        if (dv_crc(0, out.d, out.n) != crc) {
            free(in); dv_buf_free(&out);
            fprintf(stderr, "%s: checksum mismatch\n", prog); return 0;
        }
    } else if (!dv_compress(in, n, opt_level, &out)) {
        free(in); dv_buf_free(&out); die("out of memory");
    }
    ok = spit(fout, out.d, out.n);
    free(in); dv_buf_free(&out);
    return ok;
}

static int do_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { warn(strerror(errno), path); return 0; }
    size_t n;
    U8 *in = slurp(f, &n);
    fclose(f);

    DvBuf out = { 0, 0, 0, 0 };
    U32 crc = 0;
    if (opt_decompress || opt_test) {
        const char *err = dv_decompress(in, n, &out, &crc);
        if (!err && dv_crc(0, out.d, out.n) != crc) err = "checksum mismatch";
        if (err) { warn(err, path); free(in); dv_buf_free(&out); return 0; }
        if (opt_test) {
            if (!opt_quiet) printf("%s: OK, %zu bytes\n", path, out.n);
            free(in); dv_buf_free(&out); return 1;
        }
    } else if (!dv_compress(in, n, opt_level, &out)) {
        free(in); dv_buf_free(&out); die("out of memory");
    }
    free(in);

    if (opt_stdout) {
        int ok = spit(stdout, out.d, out.n);
        dv_buf_free(&out);
        if (!ok) warn("write failed", path);
        return ok;
    }

    /* Build the destination name the way gzip does. */
    size_t plen = strlen(path), slen = strlen(DV_SUFFIX);
    char *dst;
    if (opt_decompress) {
        if (plen <= slen || strcmp(path + plen - slen, DV_SUFFIX) != 0) {
            warn("unknown suffix, skipped", path); dv_buf_free(&out); return 0;
        }
        dst = (char *)malloc(plen - slen + 1);
        if (!dst) die("out of memory");
        memcpy(dst, path, plen - slen); dst[plen - slen] = 0;
    } else {
        dst = (char *)malloc(plen + slen + 1);
        if (!dst) die("out of memory");
        memcpy(dst, path, plen); memcpy(dst + plen, DV_SUFFIX, slen + 1);
    }

    struct stat st;
    if (!opt_force && stat(dst, &st) == 0) {
        warn("output exists, use -f", dst);
        free(dst); dv_buf_free(&out); return 0;
    }
    FILE *o = fopen(dst, "wb");
    if (!o) { warn(strerror(errno), dst); free(dst); dv_buf_free(&out); return 0; }
    int ok = spit(o, out.d, out.n);
    if (fclose(o) != 0) ok = 0;
    dv_buf_free(&out);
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
    dv_build_stretch();
    dv_build_rates();
    dv_crc_init();

    int first = 1;
    if (argc > 1 && (strcmp(argv[1], "pack") == 0 || strcmp(argv[1], "unpack") == 0)) {
        opt_decompress = (argv[1][0] == 'u');
        return do_stream(stdin, stdout) ? 0 : 2;
    }
    int i;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || a[1] == 0) break;
        if (strcmp(a, "--help") == 0) { usage(stdout); return 0; }
        if (strcmp(a, "--version") == 0) { printf("%s %s\n", prog, DV_VERSION); return 0; }
        for (int j = 1; a[j]; j++) {
            switch (a[j]) {
            case 'd': opt_decompress = 1; break;
            case 'c': opt_stdout = 1; break;
            case 'k': opt_keep = 1; break;
            case 'f': opt_force = 1; break;
            case 'q': opt_quiet = 1; break;
            case 't': opt_test = 1; break;
            case 'h': usage(stdout); return 0;
            case 'V': printf("%s %s\n", prog, DV_VERSION); return 0;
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
