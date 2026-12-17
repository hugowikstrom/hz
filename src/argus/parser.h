// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * parser.h - the tolerant parsers that run beside the coder.
 *
 * The bytes are never rewritten.  A parser reads each byte AFTER it has been
 * coded, in both directions, and only supplies CONTEXT for the next one:
 * which key we are under, how far into the value we are, and what the
 * structural address of the token just begun is.  A parser that guesses
 * wrong therefore costs bits and never correctness - it is fed the same
 * bytes on both sides and is a pure function of them.  That is the whole
 * reason it is allowed to be tolerant: it accepts anything, recovers from
 * nothing in particular, and cannot fail.
 *
 * Carried over from Aurgus (hZqr, research/E26-smart-pack/src/sp.c), same
 * author.  The JSON, XML and line parsers are that file's, with the GNU
 * `typeof` removed and every depth and counter bounded; the CSV parser is
 * new here.  See AUTHORS for the licence note.
 *
 * What a parser publishes, after every byte:
 *
 *   kind    0..7  what sort of token we are in (per format, see below)
 *   K       hash  the key / tag / field this value belongs to
 *   Pth     hash  the path from the root to here
 *   tokh    hash  the bytes of the token so far
 *   tokpos  0..255  how many bytes into the token we are
 *   sib     hash  the previous sibling key
 *   seed    1 when a token has just begun, with seedid its structural
 *           address: the column predictor looks that address up.
 *
 * No floating point, no allocation, no recursion, no input-dependent loop
 * except the indent stack pop, which is bounded by AG_DEPTH.
 */
#ifndef AG_PARSER_H
#define AG_PARSER_H

#include "ag.h"
#include <string.h>

static inline U32 ag_h2(U32 a, U32 b) {
    U32 h = a * 0x2F0B3A55u ^ (b + 0x9E3779B9u) * 0x85EBCA6Bu;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 13;
    return h;
}
static inline U32 ag_h3(U32 a, U32 b, U32 c) { return ag_h2(ag_h2(a, b), c); }

/*
 * The format ids are written in the stream header, so they are format
 * constants: never renumber, only append.  CSV carries its delimiter in the
 * id because the parser cannot learn it from one byte the way the others
 * learn theirs, and the header is the only place both sides can read it.
 */
enum { AG_F_NONE = 0, AG_F_JSON = 1, AG_F_XML = 2, AG_F_LINES = 3,
       AG_F_CSV_COMMA = 4, AG_F_CSV_SEMI = 5, AG_F_CSV_TAB = 6, AG_F_CSV_PIPE = 7,
       AG_F_COUNT };

enum { AG_X_TEXT, AG_X_LT, AG_X_NAME, AG_X_INTAG, AG_X_ANAME, AG_X_AEQ, AG_X_AVAL,
       AG_X_CLOSE, AG_X_SPECIAL };
#define AG_DEPTH 48

typedef struct { U8 type, expect_key; U32 path, key, prevkey, pkey; } AgJsonFrame;

typedef struct {
    int fmt;
    /* what the model reads */
    U32 K, Pth, tokh, sib, ptok;
    int kind, tokpos, depth;
    int seed; U32 seedid;
    /* JSON */
    int in_str, esc, is_key;
    AgJsonFrame st[AG_DEPTH];
    int sp;
    /* XML */
    int xs, quote, selfclose;
    U32 xtag[AG_DEPTH], xpath[AG_DEPTH], xsib[AG_DEPTH], curattr, prevattr;
    /* lines */
    int in_indent, seen_sep, comment;
    U32 indent, prevind, field;
    U32 keyh, prevkey, base;
    struct { U32 indent; U32 path; } is[AG_DEPTH];
    int isp;
    /* CSV */
    U8 delim; int cq; U32 prevfield;
} AgParser;

static void ag_parser_reset(AgParser *p, int fmt) {
    memset(p, 0, sizeof *p);
    p->fmt = fmt;
    p->in_indent = 1;
    p->st[0].path = 0x5EED;
    p->xpath[0] = 0x7A6;
    p->seed = 1; p->seedid = 0xD0C + (U32)fmt;
    p->delim = fmt == AG_F_CSV_SEMI ? ';' : fmt == AG_F_CSV_TAB ? '\t'
             : fmt == AG_F_CSV_PIPE ? '|' : ',';
}
static inline void ag_seed(AgParser *p, U32 id) {
    p->ptok = p->tokh; p->seed = 1; p->seedid = id; p->tokh = 0; p->tokpos = 0;
}
static inline void ag_tok(AgParser *p, U8 c) {
    p->tokh = ag_h2(p->tokh, c);
    if (p->tokpos < 255) p->tokpos++;
}

/* ------------------------------------------------------------------ JSON -- */
/* kind: 0 structure, 1 key, 2 string value, 3 bare value (number, literal) */

static void ag_json_ctx(AgParser *p) {
    AgJsonFrame *f = &p->st[p->sp];
    p->depth = p->sp;
    if (p->kind == 1 || (f->type == '{' && f->expect_key)) {
        p->K = ag_h2(f->pkey, 1); p->Pth = ag_h2(f->pkey, f->prevkey); p->sib = f->prevkey;
    } else {
        p->K = f->key;
        p->Pth = f->type == '{' ? ag_h2(f->path, f->key) : ag_h2(f->path, 0xA11A);
        p->sib = f->prevkey;
    }
}
static void ag_json_byte(AgParser *p, U8 c) {
    AgJsonFrame *f = &p->st[p->sp];
    if (p->in_str) {
        if (p->esc) p->esc = 0;
        else if (c == '\\') p->esc = 1;
        else if (c == '"') {
            p->in_str = 0;
            if (p->is_key) f->key = p->tokh;
            p->kind = 0;
            ag_json_ctx(p);
            return;
        }
        ag_tok(p, c);
        return;
    }
    switch (c) {
    case '"':
        p->in_str = 1;
        p->is_key = f->type == '{' && f->expect_key;
        p->kind = p->is_key ? 1 : 2;
        p->tokh = 0; p->tokpos = 0;
        break;
    case '{': case '[': {
        U32 path = f->type == '{' ? ag_h2(f->path, f->key) : ag_h2(f->path, 0xA11A);
        U32 pkey = f->key;
        if (p->sp < AG_DEPTH - 1) p->sp++;
        f = &p->st[p->sp];
        f->type = c; f->path = path; f->pkey = pkey; f->prevkey = 0;
        f->key = c == '[' ? pkey : 0;
        f->expect_key = c == '{';
        p->kind = c == '{' ? 0 : 3;
        ag_seed(p, c == '{' ? ag_h3(path, 0, 1) : ag_h2(path, 0xA11A));
        break;
    }
    case '}': case ']':
        if (p->sp > 0) p->sp--;
        p->kind = 0;
        break;
    case ':':
        f->expect_key = 0;
        p->kind = 3;
        ag_seed(p, ag_h2(f->path, f->key));
        break;
    case ',':
        if (f->type == '{') {
            f->prevkey = f->key; f->expect_key = 1; p->kind = 0;
            ag_seed(p, ag_h3(f->path, f->prevkey, 1));
        } else {
            p->kind = 3;
            ag_seed(p, ag_h2(f->path, 0xA11A));
        }
        break;
    case ' ': case '\n': case '\r': case '\t':
        break;
    default:
        p->kind = 3;
        ag_tok(p, c);
    }
    ag_json_ctx(p);
}

/* ------------------------------------------------------------------- XML -- */
/* kind: 0 text, 1 tag name, 2 inside a tag, 3 attribute value, 4 <! or <? */

static void ag_xml_push(AgParser *p, U32 tag) {
    if (p->sp < AG_DEPTH - 1) p->sp++;
    p->xtag[p->sp] = tag;
    p->xpath[p->sp] = ag_h2(p->xpath[p->sp - 1], tag);
    p->xsib[p->sp] = 0;
}
static void ag_xml_pop(AgParser *p) {
    if (p->sp > 0) { U32 t = p->xtag[p->sp]; p->sp--; p->xsib[p->sp] = t; }
}
static void ag_xml_text(AgParser *p, U32 why) {
    p->xs = AG_X_TEXT; p->kind = 0;
    p->K = p->xtag[p->sp]; p->Pth = p->xpath[p->sp]; p->sib = p->xsib[p->sp];
    ag_seed(p, ag_h3(p->xpath[p->sp], p->xsib[p->sp], why));
}
static void ag_xml_byte(AgParser *p, U8 c) {
    int ws = c == ' ' || c == '\n' || c == '\t' || c == '\r';
    switch (p->xs) {
    case AG_X_TEXT:
        if (c == '<') {
            p->xs = AG_X_LT; p->kind = 1;
            p->K = p->xtag[p->sp]; p->Pth = ag_h2(p->xpath[p->sp], p->xsib[p->sp]);
            ag_seed(p, ag_h3(p->xpath[p->sp], p->xsib[p->sp], 2));
        } else ag_tok(p, c);
        break;
    case AG_X_LT:
        if (c == '/') p->xs = AG_X_CLOSE;
        else if (c == '!' || c == '?') { p->xs = AG_X_SPECIAL; p->kind = 4; }
        else { p->xs = AG_X_NAME; ag_tok(p, c); }
        break;
    case AG_X_NAME:
        if (ws || c == '>' || c == '/') {
            U32 tag = p->tokh;
            ag_xml_push(p, tag);
            p->prevattr = 0; p->selfclose = 0;
            if (c == '>') ag_xml_text(p, 4);
            else {
                p->xs = AG_X_INTAG; p->kind = 2; p->K = tag; p->Pth = ag_h2(tag, 0);
                if (c == '/') p->selfclose = 1;
                ag_seed(p, ag_h3(tag, 0, 3));
            }
        } else ag_tok(p, c);
        break;
    case AG_X_INTAG:
        if (ws) break;
        if (c == '/') p->selfclose = 1;
        else if (c == '>') {
            if (p->selfclose) { ag_xml_pop(p); ag_xml_text(p, 6); } else ag_xml_text(p, 4);
        } else { p->xs = AG_X_ANAME; p->tokh = 0; p->tokpos = 0; ag_tok(p, c); }
        break;
    case AG_X_ANAME:
        if (c == '=' || ws) { p->curattr = p->tokh; p->xs = AG_X_AEQ; }
        else ag_tok(p, c);
        break;
    case AG_X_AEQ:
        if (c == '"' || c == '\'') {
            p->quote = c; p->xs = AG_X_AVAL; p->kind = 3;
            p->K = ag_h2(p->xtag[p->sp], p->curattr);
            p->Pth = ag_h2(p->xpath[p->sp], p->curattr);
            ag_seed(p, ag_h3(p->xpath[p->sp], p->curattr, 5));
        } else if (c == '>') ag_xml_text(p, 4);
        break;
    case AG_X_AVAL:
        if (c == p->quote) {
            p->xs = AG_X_INTAG; p->kind = 2; p->prevattr = p->curattr;
            p->K = p->xtag[p->sp]; p->Pth = ag_h2(p->xtag[p->sp], p->prevattr);
            ag_seed(p, ag_h3(p->xtag[p->sp], p->prevattr, 3));
        } else ag_tok(p, c);
        break;
    case AG_X_CLOSE:
        if (c == '>') { ag_xml_pop(p); ag_xml_text(p, 6); }
        break;
    case AG_X_SPECIAL:
        if (c == '>') ag_xml_text(p, 7);
        else ag_tok(p, c);
        break;
    }
    p->depth = p->sp;
}

/* ----------------------------------------------------------------- lines -- */
/* YAML, INI, .properties, .conf, logs.
 * kind: 0 line start / indent, 1 key, 2 value or field, 3 comment */

static void ag_lines_byte(AgParser *p, U8 c) {
    if (c == '\n') {
        if (!p->seen_sep) p->keyh = p->tokh;
        p->prevkey = p->keyh; p->prevind = p->indent;
        p->in_indent = 1; p->indent = 0; p->seen_sep = 0; p->field = 0; p->comment = 0;
        p->keyh = 0; p->kind = 0;
        p->K = p->prevkey; p->Pth = ag_h2(p->prevkey, p->prevind);
        ag_seed(p, ag_h3(p->prevkey, p->prevind, 8));
        return;
    }
    if (c == '\r') return;
    if (p->in_indent) {
        if (c == ' ' || c == '\t' || c == '-') {
            if (p->indent < 0xffffu) p->indent++;
            ag_tok(p, c);
            return;
        }
        p->in_indent = 0;
        while (p->isp > 0 && p->is[p->isp].indent >= p->indent) p->isp--;
        p->base = p->isp > 0 ? p->is[p->isp].path : 0;
        if (c == '#' || c == ';') { p->comment = 1; p->kind = 3; }
        else p->kind = 1;
        p->K = p->base; p->Pth = ag_h2(p->base, p->indent);
        p->tokh = 0; p->tokpos = 0;
        ag_tok(p, c);
        return;
    }
    if (p->comment) { ag_tok(p, c); return; }
    if (!p->seen_sep && p->field == 0 && (c == ':' || c == '=' || c == ' ' || c == '\t')) {
        p->seen_sep = 1; p->keyh = p->tokh;
        if (p->isp < AG_DEPTH - 1) p->isp++;
        p->is[p->isp].indent = p->indent;
        p->is[p->isp].path = ag_h2(p->base, p->keyh);
        p->kind = 2; p->K = p->keyh; p->Pth = ag_h2(p->base, p->keyh);
        ag_seed(p, ag_h3(p->base, p->keyh, 9));
        return;
    }
    if (c == ',' || c == ';' || c == '|' || c == '\t') {
        if (p->field < 0xffffu) p->field++;
        if (!p->seen_sep) p->kind = 2;
        p->K = ag_h2(p->keyh, p->field); p->Pth = ag_h3(p->base, p->keyh, p->field);
        ag_seed(p, ag_h3(ag_h2(p->base, p->keyh), p->field, 10));
        return;
    }
    ag_tok(p, c);
}

/* ------------------------------------------------------------------- CSV -- */
/*
 * New in Argus.  The line parser above treats the first space on a line as
 * the end of a key, which is right for `key value` and wrong for a table
 * whose first cell is "Acme Corp": every row then gets a different address
 * and the column predictor never finds the row above.  Here the address of
 * a cell is its field number and nothing else.
 *
 * kind: 0 row start, 1 bare cell, 2 quoted cell, 3 the first row's cells
 * are not special-cased - a header row simply fails to predict row two.
 *
 * A quote toggles; a newline always ends the row, quoted or not.  That is
 * wrong for a cell with an embedded newline and right for a file with one
 * stray quote, and the second mistake would otherwise last to the end of
 * the file while the first lasts one row.
 */
static void ag_csv_byte(AgParser *p, U8 c) {
    if (c == '\n') {
        p->prevfield = p->field;
        p->field = 0; p->cq = 0; p->kind = 0;
        p->K = 0xC5F0; p->Pth = ag_h2(0xC5F0, 0); p->sib = 0;
        ag_seed(p, ag_h2(0xC5F1, 0));
        return;
    }
    if (c == '\r') return;
    if (c == '"') { p->cq = !p->cq; p->kind = 2; ag_tok(p, c); return; }
    if (c == p->delim && !p->cq) {
        p->sib = p->tokh;
        if (p->field < 0xffffu) p->field++;
        p->kind = 1;
        p->K = 0xC5F0 + p->field; p->Pth = ag_h2(0xC5F0, p->field);
        ag_seed(p, ag_h2(0xC5F1, p->field));
        return;
    }
    if (p->kind == 0) p->kind = 1;
    ag_tok(p, c);
}

static inline void ag_parser_byte(AgParser *p, U8 c) {
    switch (p->fmt) {
    case AG_F_JSON: ag_json_byte(p, c); break;
    case AG_F_XML: ag_xml_byte(p, c); break;
    case AG_F_LINES: ag_lines_byte(p, c); break;
    case AG_F_CSV_COMMA: case AG_F_CSV_SEMI: case AG_F_CSV_TAB: case AG_F_CSV_PIPE:
        ag_csv_byte(p, c); break;
    default: break;
    }
}

/* ------------------------------------------------------------- sniffing -- */
/*
 * Which parser?  Decided from the first bytes and recorded in the header,
 * so the decoder never repeats the question.
 *
 *   text     no NUL bytes and almost no control characters.  JSON if it
 *            starts with { or [, XML if it starts with <, CSV if it is a
 *            table, and the line parser for EVERYTHING else - prose and
 *            source code included.
 *   binary   no parser, unless it is dense in tags (a tar of XML files);
 *            then XML is proposed and the caller MEASURES, by coding a slice
 *            with and without it (argus.c, ag_pick_fmt).
 *
 * The line parser for all text is a measurement, not a default left over
 * from Aurgus.  An earlier sniffer asked whether most lines looked like
 * `key: value` and probed when they did not; on 32 files of source code,
 * markdown, gettext catalogues and plain text from outside the corpus the
 * line parser then turned out to be worth 6.3 % in total and never cost
 * more than 0.03 %, while the probe - 128 kB, cold, at level 1 - saw
 * -0.19 % on dickens where the whole file gains 1.66 %.  A probe that cannot
 * see the effect is not a guard.  See log.md, R13.
 *
 * With no parser Argus is DaVinci's model, bit for bit.
 */
#define AG_SNIFF (64u << 10)

static int ag_detect(const U8 *b, size_t n, int allow_csv, int *sure) {
    size_t look = n < AG_SNIFF ? n : AG_SNIFF;
    *sure = 1;
    if (look == 0) return AG_F_NONE;
    size_t ctl = 0, nul = 0, lines = 0, lt = 0, gt = 0, seen = look;
    /* A file that opens as text and turns binary further in - a PostScript
     * file with an embedded image, a mailbox with a raw attachment - must
     * not get a parser, so the middle and the end are asked the same
     * question as the start. */
    for (int win = 1; win <= 2; win++) {
        size_t off = win == 1 ? (n - look) / 2 : n - look;
        if (off < look) continue;                /* overlaps the start */
        seen += look;
        for (size_t i = 0; i < look; i++) {
            U8 c = b[off + i];
            if (c == 0) nul++;
            else if (c < 32 && c != '\n' && c != '\r' && c != '\t' && c != 0x0c && c != 0x1b) ctl++;
        }
    }
    for (size_t i = 0; i < look; i++) {
        U8 c = b[i];
        if (c == 0) nul++;
        else if (c < 32 && c != '\n' && c != '\r' && c != '\t' && c != 0x0c && c != 0x1b) ctl++;
        if (c == '\n') lines++;
        if (c == '>') gt++;
        if (c == '<' && i + 1 < look) {
            U8 d = b[i + 1];
            if ((d >= 'a' && d <= 'z') || (d >= 'A' && d <= 'Z') || d == '/' || d == '?' || d == '!') lt++;
        }
    }
    if (nul || ctl * 100 > seen) {
        /* Binary.  A tar of XML files is binary too, and worth a parser: at
         * least one tag per 64 bytes, opened about as often as closed. */
        if (lt * 64 >= look && gt * 2 >= lt && lt * 2 >= gt) { *sure = 0; return AG_F_XML; }
        return AG_F_NONE;
    }
    size_t i = 0;
    if (look >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) i = 3;   /* BOM */
    while (i < look && (b[i] == ' ' || b[i] == '\n' || b[i] == '\t' || b[i] == '\r')) i++;
    if (i < look && (b[i] == '{' || b[i] == '[')) {
        /* An INI file also starts with '[': JSON does not follow it with a
         * section name, a ']' and the end of the line. */
        if (b[i] == '[') {
            size_t j = i + 1;
            while (j < look && b[j] != '\n' && b[j] != ']' && b[j] != '"' && b[j] != '{'
                   && b[j] != '[' && b[j] != ',') j++;
            if (j < look && b[j] == ']' && j > i + 1) {
                size_t k = j + 1;
                while (k < look && (b[k] == ' ' || b[k] == '\r' || b[k] == '\t')) k++;
                if (k < look && b[k] == '\n' && b[i + 1] != ' ' && !(b[i + 1] >= '0' && b[i + 1] <= '9')
                    && b[i + 1] != '-')
                    return AG_F_LINES;
            }
        }
        return AG_F_JSON;
    }
    if (i < look && b[i] == '<') return AG_F_XML;
    if (allow_csv && lines >= 4) {
        /* A table: some delimiter occurs the same number of times, at least
         * twice, outside quotes, on nearly every one of the first lines. */
        static const U8 dl[4] = { ',', ';', '\t', '|' };
        int best = -1; size_t bestrows = 0;
        for (int d = 0; d < 4; d++) {
            size_t cnt[64], rows = 0, cur = 0;
            int q = 0;                    /* inside a quoted cell */
            for (size_t j = 0; j < look && rows < 64; j++) {
                if (b[j] == '\n') { cnt[rows++] = cur; cur = 0; q = 0; }
                else if (b[j] == '"') q = !q;
                else if (b[j] == dl[d] && !q) cur++;
            }
            if (rows < 4) continue;
            size_t mode = 0, modec = 0;   /* the modal count */
            for (size_t r = 0; r < rows; r++) {
                size_t k = 0;
                for (size_t s = 0; s < rows; s++) if (cnt[s] == cnt[r]) k++;
                if (k > modec) { modec = k; mode = cnt[r]; }
            }
            if (mode >= 2 && modec * 10 >= rows * 8 && modec > bestrows) { bestrows = modec; best = d; }
        }
        if (best >= 0) return AG_F_CSV_COMMA + best;
    }
    return AG_F_LINES;
}

#endif /* AG_PARSER_H */
