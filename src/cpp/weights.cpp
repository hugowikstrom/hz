// SPDX-License-Identifier: GPL-2.0-only
// wts: the weight coder.
//
// Model weights are the one kind of data in this archiver that a general
// packer has nothing to say about.  Measured on 1.1 GB of fp16 (report
// section 4.8): neighbouring weights are independent - the high byte given
// the high byte before it costs 5.391 bits against 5.392 without - so there
// is nothing for a match finder to find and nothing for a context mixer to
// mix.  DaVinci spends 127 s on 32 MiB of high bytes to land 0.2 % under
// their order-0 entropy, and 146 s on the low bytes to save 0.03 %.
//
// What there is to know about a weight is known before it is read: which
// tensor it sits in, which row and column of that tensor, which byte of the
// number it is and - for a quantised record - which field.  None of that
// needs a model that learns as it goes.  So this coder does the whole job
// itself, with no LZ stage and no general packer underneath:
//
//   packing    reads the tensor table, cuts each tensor into parts, counts
//              every part and fits static frequency tables to it;
//   the stream carries the tables and one rANS stream per plane;
//   unpacking  is a table lookup and a multiply per byte.
//
// All the work that has to be done once is on the packing side, which is
// the contract of mode `modell`.
//
// Three models, one per kind of tensor:
//
//   floats     The number is split into byte planes.  The top plane (sign
//              and exponent) is coded given a SCALE CLASS: every row and
//              every column gets a class from its mean exponent, and a
//              weight's context is the sum of the two.  A weight's size is
//              to a first approximation its row's scale times its column's,
//              and the sum of two logs is that product.  Each lower plane
//              is coded given the byte above it; where that tells nothing -
//              the low mantissa byte under most exponents - the bytes are
//              stored as they are and cost the decoder a copy.
//
//   records    A quantised tensor is a row of fixed-size records: scales,
//              then packed quants.  A byte's place in the record says what
//              it is, so places with like distributions share a table.
//              Most formats also keep the bits of one quant in two bytes,
//              and then the second is cheap once the first is known - the
//              difference between a nibble that looks uniform and the bell
//              curve the quants really follow.  Which byte goes with which
//              is not looked up in a table of formats: the packer LEARNS it
//              from the records (wts_learn), so a format nobody has
//              described here is served like the ones somebody has.
//
//   the rest   The header (the vocabulary, mostly) is text and goes to
//              zstd.  That is the only place another packer is used.
//
// Every model is a candidate, never a decision: a part that does not come
// out smaller is stored raw, a context whose table does not pay for itself
// is not coded, and a record layout is used only when it beats the model
// that ignores it.  A wrong guess about a format therefore costs bytes and
// never correctness.
//
// Format constants (frozen): the magic WTSP1, the version, the part kinds,
// WTS_BITS, WTS_L, WTS_K and the plane layout below.  WTS_PART, WTS_Q,
// WTS_R, WTS_BAR and everything the layout learner is tuned by are packer
// policy - the stream says what was chosen.
#include "codec.hpp"
#include "json.hpp"
#include <zstd.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace hz {
namespace {

// Mode `fast`: records are coded by the layouts the coder knows, and none
// is learned.  MEASURED on a 491 MB Q4_K_M: 6.3 s against 13.1, 3.2 % larger.
bool wts_quick = false;

constexpr int    WTS_BITS = 12;            // frequencies sum to 1 << WTS_BITS
constexpr u32    WTS_TOT  = 1u << WTS_BITS;
constexpr u32    WTS_L    = 1u << 16;      // the rANS state lives in [L, L << 16)
constexpr int    WTS_K    = 64;            // scale classes a top plane may use
constexpr size_t WTS_PART = 16u << 20;     // bytes per independent part
constexpr u64    WTS_PART_MAX = (u64)128 << 20;   // the largest a part can come out: see wts_plan and wts_rows
constexpr int    WTS_Q    = 4;             // classes per step of the exponent
constexpr int    WTS_R    = 12;            // a row or column strays this far at most
constexpr double WTS_BAR  = 0.99;          // a context is coded when it saves 1 %
constexpr int    WTS_CLASSES = 32;         // tables a record's places may share out
constexpr u8     WTS_VER  = 2;             // 2: every part carries the sum of its bytes
constexpr u8     WTS_RAW = 0, WTS_ZSTD = 1, WTS_FLOAT = 2, WTS_RECORD = 4, WTS_REPEAT = 5, WTS_RECORD2 = 6;   // 3: retired, see wts_record_pack
constexpr u16    WTS_NOSRC = 0xFFFF;
const char WTS_MAGIC[5] = {'W','T','S','P','1'};
constexpr size_t WTS_HDR = 5 + 3 + 8 + 4;  // magic, version, 0, 0, raw length, part count
constexpr size_t WTS_ROW1 = 1 + 8 + 8;     // version 1: kind, raw length, packed length
constexpr size_t WTS_ROW = WTS_ROW1 + 16;  // version 2: and the BLAKE2b-128 of the raw bytes

// The stream is little-endian and so is every machine hz builds on; the
// memcpy is how that is said without a cast the compiler may not honour.
inline void put32(Byte &o, u32 v) { u8 b[4]; memcpy(b, &v, 4); o.insert(o.end(), b, b + 4); }
inline void put64(Byte &o, u64 v) { u8 b[8]; memcpy(b, &v, 8); o.insert(o.end(), b, b + 8); }
inline void put16(Byte &o, u16 v) { u8 b[2]; memcpy(b, &v, 2); o.insert(o.end(), b, b + 2); }

// Every read of a packed part goes through here, so a part that lies about
// a length ends as an Error and not as a read past the buffer.
struct Rd {
    const u8 *p, *e;
    const u8 *take(u64 n) {
        if ((u64)(e - p) < n) throw Error("wts: a part is cut short");
        const u8 *r = p; p += n; return r;
    }
    u8  b() { return *take(1); }
    u16 w() { u16 v; memcpy(&v, take(2), 2); return v; }
    u32 d() { u32 v; memcpy(&v, take(4), 4); return v; }
    u64 q() { u64 v; memcpy(&v, take(8), 8); return v; }
};

// --- tables --------------------------------------------------------------------
// Counts to frequencies that sum to WTS_TOT.  Every symbol seen keeps at
// least one slot.  The rounding goes to the largest remainders and ties to
// the lower symbol, in integers, so the table is a function of the counts
// and of nothing else - not of the thread count, not of the build.
bool wts_norm(const u64 *cnt, u16 *f) {
    u64 tot = 0; int present = 0, only = 0;
    for (int s = 0; s < 256; s++) if (cnt[s]) { tot += cnt[s]; present++; only = s; }
    memset(f, 0, 512);
    if (!present) return false;
    // A lone symbol cannot have the whole range: the table entry keeps a
    // frequency in twelve bits.  It gets all but one slot and a neighbour
    // that never occurs gets the last.
    if (present == 1) { f[only] = WTS_TOT - 1; f[only ^ 1] = 1; return true; }
    std::pair<u64, int> rem[256]; int nr = 0; long sum = 0;
    for (int s = 0; s < 256; s++) if (cnt[s]) {
        const u64 num = cnt[s] * WTS_TOT;
        u64 q = num / tot, r = num % tot;
        if (!q) { q = 1; r = 0; }
        f[s] = (u16)q; sum += (long)q; rem[nr++] = { r, s };
    }
    std::sort(rem, rem + nr, [](const std::pair<u64,int> &a, const std::pair<u64,int> &b) {
        return a.first != b.first ? a.first > b.first : a.second < b.second; });
    long diff = (long)WTS_TOT - sum;
    for (int k = 0; diff > 0; k = (k + 1) % nr) { f[rem[k].second]++; diff--; }
    for (int k = nr - 1; diff < 0; k = (k + nr - 1) % nr)
        if (f[rem[k].second] > 1) { f[rem[k].second]--; diff++; }
    return true;
}

// Bytes the counts cost under the table.  Only the packer asks, and only to
// decide between coding and not coding.
double wts_cost(const u64 *cnt, const u16 *f) {
    double bits = 0;
    for (int s = 0; s < 256; s++)
        if (cnt[s]) bits += (double)cnt[s] * (WTS_BITS - std::log2((double)f[s]));
    return bits / 8;
}

// A table on the wire: a bitmap of the symbols present, then each
// frequency in one byte below 128 and two above.
void wts_put_table(Byte &o, const u16 *f) {
    u8 map[32] = {0};
    for (int s = 0; s < 256; s++) if (f[s]) map[s >> 3] |= (u8)(1 << (s & 7));
    o.insert(o.end(), map, map + 32);
    for (int s = 0; s < 256; s++) if (f[s]) {
        if (f[s] < 128) o.push_back((u8)f[s]);
        else { o.push_back((u8)(0x80 | (f[s] & 127))); o.push_back((u8)(f[s] >> 7)); }
    }
}
size_t wts_table_bytes(const u16 *f) {
    size_t n = 32; for (int s = 0; s < 256; s++) if (f[s]) n += f[s] < 128 ? 1 : 2; return n;
}
// ...and as the decoder wants it.  Two small tables rather than one wide
// one: a byte per slot naming the symbol, then the symbol's frequency and
// where its range starts.  That is 5 KiB a context where one 32-bit entry
// per slot was 16, and the difference decides whether twenty contexts of a
// top plane live in the first-level cache or the second.  MEASURED on 1.1 GB
// of fp16: the wide table decoded in 1.75 s on 24 threads and 1.13 s on 12;
// this one in 1.25 s on 24.
constexpr size_t WTS_TAB = WTS_TOT + 256 * 4;     // bytes of one decode table
void wts_get_table(Rd &r, u8 *T) {
    const u8 *map = r.take(32); u32 at = 0;
    u16 *fc = (u16 *)(void *)(T + WTS_TOT);       // T is 4-aligned: see the allocation
    memset(fc, 0, 256 * 4);
    for (int s = 0; s < 256; s++) if (map[s >> 3] >> (s & 7) & 1) {
        u32 f = r.b(); if (f & 0x80) f = (f & 127) | (u32)r.b() << 7;
        if (!f || f > WTS_TOT - 1 || at + f > WTS_TOT) throw Error("wts: broken table");
        memset(T + at, s, f);
        fc[2 * s] = (u16)f; fc[2 * s + 1] = (u16)at;
        at += f;
    }
    if (at != WTS_TOT) throw Error("wts: broken table");
}

// --- one plane -------------------------------------------------------------------
// m symbols, each with a context below nctx (ctx == nullptr: one context).
//
//   bitmap of the contexts that are coded
//   one table per coded context
//   u64 count of stored bytes, then those bytes in order
//   u64 stream length, then the stream: eight states, then 16-bit words
//
// A context is coded when table and code together undercut its bytes by
// WTS_BAR.  The bar is not about size: a context that saves a tenth of a
// percent still makes the decoder do an entropy decode instead of a copy
// for every byte in it, and across the low mantissa bytes that trade was
// measured at 3x the decode time for 0.1 % of the archive.
// `rule`, when given, settles a context beforehand: 1 coded, 2 stored.
void wts_plane_pack(const u8 *sym, const u8 *ctx, size_t m, int nctx, Byte &out, bool all = false,
                    const u8 *rule = nullptr) {
    std::vector<u64> hist((size_t)nctx * 256, 0);
    if (ctx) for (size_t i = 0; i < m; i++) hist[(size_t)ctx[i] * 256 + sym[i]]++;
    else     for (size_t i = 0; i < m; i++) hist[sym[i]]++;
    std::vector<u16> F((size_t)nctx * 256), C((size_t)nctx * 256);
    std::vector<u8> coded(nctx, 0); Byte map((size_t)(nctx + 7) / 8, 0);
    size_t nc = 0;
    for (int c = 0; c < nctx; c++) {
        const u64 *h = &hist[(size_t)c * 256]; u16 *f = &F[(size_t)c * 256];
        u64 n = 0; for (int s = 0; s < 256; s++) n += h[s];
        if (!n || !wts_norm(h, f)) continue;
        const int say = rule ? rule[c] : 0;
        if (say == 2) continue;
        if (!all && say != 1 && wts_cost(h, f) + (double)wts_table_bytes(f) + 1 >= (double)n * WTS_BAR) continue;
        coded[c] = 1; map[c >> 3] |= (u8)(1 << (c & 7)); nc += n;
        u16 a = 0; for (int s = 0; s < 256; s++) { C[(size_t)c * 256 + s] = a; a = (u16)(a + f[s]); }
    }
    out.insert(out.end(), map.begin(), map.end());
    for (int c = 0; c < nctx; c++) if (coded[c]) wts_put_table(out, &F[(size_t)c * 256]);
    put64(out, m - nc);
    if (nc < m) {
        const size_t at = out.size(); out.resize(at + (m - nc)); u8 *w = out.data() + at;
        if (!nc) memcpy(w, sym, m);
        else for (size_t i = 0; i < m; i++) if (!coded[ctx ? ctx[i] : 0]) *w++ = sym[i];
    }
    if (!nc) { put64(out, 0); return; }
    // rANS writes backwards: the last symbol is coded first, so the decoder
    // meets them in order.  A symbol emits at most one word - its
    // probability is at least 2^-12 - so nc words always suffice.
    std::vector<u16> buf(nc + 32); u16 *p = buf.data() + buf.size();
    u32 x[8]; for (u32 &v : x) v = WTS_L;
    size_t j = nc;
    for (size_t i = m; i-- > 0;) {
        const int c = ctx ? ctx[i] : 0; if (!coded[c]) continue;
        j--;
        const u32 f = F[(size_t)c * 256 + sym[i]], cu = C[(size_t)c * 256 + sym[i]];
        u32 v = x[j & 7];
        if (v >= (f << 20)) { *--p = (u16)v; v >>= 16; }
        x[j & 7] = ((v / f) << WTS_BITS) + (v % f) + cu;
    }
    const size_t words = (size_t)(buf.data() + buf.size() - p);
    put64(out, 32 + (u64)words * 2);
    for (int k = 0; k < 8; k++) put32(out, x[k]);
    const size_t at = out.size(); out.resize(at + words * 2); memcpy(out.data() + at, p, words * 2);
}

// --- the decoder's kernel ----------------------------------------------------------
// One rANS stream, eight states taken in turn.  The kernel decodes the next
// n symbols of it into dst, each from the table its context names: toff[k]
// is that table's offset in the store, or `one` for all of them when toff
// is null.  Whoever calls it turns contexts into offsets first and puts the
// bytes where they belong after, a few thousand at a time, so the kernel
// itself is the same loop for a float's plane and a record's column.
//
// A stream that closes leaves all eight states where the encoder started
// them and the read pointer on the last word.  That is checked, and it is a
// real check: a damaged stream that still ends in exactly that state is as
// unlikely as a 256-bit collision, and the archive's BLAKE2b is behind it.
struct WtsRans { u32 x[8]; const u8 *p, *e; size_t q; };

inline void wts_rans_open(WtsRans &S, const u8 *st, u64 sl) {
    if (sl < 32) throw Error("wts: broken stream");
    memcpy(S.x, st, 32); S.p = st + 32; S.e = st + sl; S.q = 0;
}
inline void wts_rans_close(const WtsRans &S) {
    bool closed = S.p == S.e; for (u32 v : S.x) closed = closed && v == WTS_L;
    if (!closed) throw Error("wts: a stream does not close");
}

// One symbol with every read checked: the ends of a stream, and whatever
// does not start on the first of the eight states.
inline void wts_step(WtsRans &S, const u8 *T, u8 *dst) {
    u32 &X = S.x[S.q & 7];
    const u32 slot = X & (WTS_TOT - 1); const u8 sy = T[slot]; *dst = sy;
    u16 fc[2]; memcpy(fc, T + WTS_TOT + 4 * (size_t)sy, 4);
    X = (u32)fc[0] * (X >> WTS_BITS) + slot - fc[1];
    if (X < WTS_L) {
        if (S.e - S.p < 2) throw Error("wts: a stream runs dry");
        u16 w; memcpy(&w, S.p, 2); S.p += 2; X = X << 16 | w;
    }
    S.q++;
}

void wts_run_plain(WtsRans &S, const u8 *store, const u32 *toff, u32 one, size_t n, u8 *dst) {
    size_t k = 0;
    for (; k < n && (S.q & 7); k++) wts_step(S, store + (toff ? toff[k] : one), dst + k);
    u32 x0 = S.x[0], x1 = S.x[1], x2 = S.x[2], x3 = S.x[3], x4 = S.x[4], x5 = S.x[5], x6 = S.x[6], x7 = S.x[7];
    const u8 *p = S.p, *const e = S.e; const size_t k0 = k;
#define WTS_SYM(X, J) { const u8 *T = store + (toff ? toff[k + J] : one); \
        const u32 slot = X & (WTS_TOT - 1); const u8 sy = T[slot]; dst[k + J] = sy; \
        u16 fc[2]; memcpy(fc, T + WTS_TOT + 4 * (size_t)sy, 4); \
        X = (u32)fc[0] * (X >> WTS_BITS) + slot - fc[1]; }
    // The refill has no branch, and is written as arithmetic so that it
    // cannot be given one: whether a state needs sixteen more bits is a
    // coin toss the predictor loses.  Written as `low ? x << 16 | w : x`
    // the compiler chose to branch, and the top plane took 55 ms per
    // 16 MiB where this takes 32 (MEASURED).
#define WTS_FILL(X) { u16 w; memcpy(&w, p, 2); const u32 sh = (u32)(X < WTS_L) << 4; \
        X = (X << sh) | (w & ((1u << sh) - 1)); p += sh >> 3; }
    // Eight symbols first, the eight states knowing nothing of each other;
    // then the refills, whose only shared thread is the read pointer.  The
    // loop runs while sixteen bytes are left, which is the most it can read.
    for (; k + 8 <= n && (size_t)(e - p) >= 16; k += 8) {
        WTS_SYM(x0, 0) WTS_SYM(x1, 1) WTS_SYM(x2, 2) WTS_SYM(x3, 3)
        WTS_SYM(x4, 4) WTS_SYM(x5, 5) WTS_SYM(x6, 6) WTS_SYM(x7, 7)
        WTS_FILL(x0) WTS_FILL(x1) WTS_FILL(x2) WTS_FILL(x3)
        WTS_FILL(x4) WTS_FILL(x5) WTS_FILL(x6) WTS_FILL(x7)
    }
#undef WTS_SYM
#undef WTS_FILL
    S.x[0] = x0; S.x[1] = x1; S.x[2] = x2; S.x[3] = x3; S.x[4] = x4; S.x[5] = x5; S.x[6] = x6; S.x[7] = x7;
    S.p = p; S.q += k - k0;
    for (; k < n; k++) wts_step(S, store + (toff ? toff[k] : one), dst + k);
}

// An eight-lane version of this loop was written and MEASURED, with the two
// table lookups as AVX2 gathers and the refill dealt to its lanes through a
// table of permutations: 6.1 s for the 1.1 GB of bge-m3 fp16 on one core
// where this loop takes 4.1 s (Ryzen AI 9 HX 470).  A gather is eight loads
// the core could have issued itself, plus the cost of asking; it is not
// here.
typedef void (*WtsRun)(WtsRans &, const u8 *, const u32 *, u32, size_t, u8 *);
inline WtsRun wts_run() { return wts_run_plain; }

constexpr size_t WTS_CHUNK = 4096;         // symbols handed to the kernel at a time
constexpr u32    WTS_NONE  = 0xFFFFFFFFu;  // "this context has no table"

// Symbols are written os bytes apart and contexts read cs bytes apart, so a
// float's planes are decoded straight into the numbers they belong to: the
// plane above is already in place when the plane below asks for it, and no
// byte is moved twice.
// What a plane says before its symbols: which contexts have tables, the
// stored bytes, and the stream.
struct WtsPlane {
    std::unique_ptr<u32[]> store;               // u32: aligned for the (freq, start) pairs
    std::vector<const u8 *> tab;                // per context; nullptr = stored
    u8 coded[256] = {0};
    u32 off[256];                               // per context: its table's offset in the store, or WTS_NONE
    const u8 *base = nullptr;                   // the store, as bytes
    const u8 *raw = nullptr, *st = nullptr; u64 nraw = 0, sl = 0;
};
void wts_plane_head(Rd &r, size_t m, int nctx, WtsPlane &P) {
    const u8 *map = r.take((size_t)(nctx + 7) / 8);
    int ncoded = 0; for (int c = 0; c < nctx; c++) ncoded += map[c >> 3] >> (c & 7) & 1;
    P.store.reset(new u32[(size_t)ncoded * WTS_TAB / 4 + 1]);
    u8 *T = (u8 *)(void *)P.store.get();
    P.tab.assign(nctx, nullptr); P.base = T;
    for (u32 &o : P.off) o = WTS_NONE;
    for (int c = 0, k = 0; c < nctx; c++) if (map[c >> 3] >> (c & 7) & 1) {
        wts_get_table(r, T + (size_t)k * WTS_TAB);
        P.tab[c] = T + (size_t)k * WTS_TAB; P.coded[c] = 1; P.off[c] = (u32)((size_t)k * WTS_TAB); k++;
    }
    P.nraw = r.q(); if (P.nraw > m) throw Error("wts: broken plane");
    P.raw = r.take(P.nraw);
    P.sl = r.q(); P.st = r.take(P.sl);
}

void wts_plane_unpack(Rd &r, const u8 *ctx, size_t cs, size_t m, int nctx, u8 *out, size_t os = 1) {
    WtsPlane P; wts_plane_head(r, m, nctx, P);
    const u8 *coded = P.coded; const u8 *raw = P.raw; const u64 nraw = P.nraw;
    const size_t nc = m - (size_t)nraw;
    if (!nc) {
        if (P.sl) throw Error("wts: broken plane");
        if (os == 1) { if (m) memcpy(out, raw, m); }
        else for (size_t i = 0; i < m; i++) out[i * os] = raw[i];
        return;
    }
    const WtsRun run = wts_run();
    WtsRans S; wts_rans_open(S, P.st, P.sl);
    u32 toff[WTS_CHUNK]; u8 tmp[WTS_CHUNK];
    if (!nraw) {
        // Every symbol is coded, so every context met must have a table: an
        // offset of WTS_NONE has all its bits set and shows in the OR.
        if (!ctx && !coded[0]) throw Error("wts: broken plane");
        for (size_t i = 0; i < m; i += WTS_CHUNK) {
            const size_t n = std::min(WTS_CHUNK, m - i);
            if (ctx) {
                u32 seen = 0; const u8 *cp = ctx + i * cs;
                for (size_t k = 0; k < n; k++, cp += cs) { toff[k] = P.off[*cp]; seen |= toff[k]; }
                if (seen == WTS_NONE) throw Error("wts: broken plane");
            }
            u8 *dst = os == 1 ? out + i : tmp;
            run(S, P.base, ctx ? toff : nullptr, P.off[0], n, dst);
            if (os != 1) { u8 *op = out + i * os; for (size_t k = 0; k < n; k++, op += os) *op = tmp[k]; }
        }
        wts_rans_close(S);
        return;
    }
    if (!ctx) throw Error("wts: broken plane");
    // Mixed: the stored bytes drop into place, the coded ones are listed
    // and decoded after.  Both counts are checked against the stream's own.
    // Counted first, so the pass that sorts them needs no test inside it:
    // which symbol is coded is close to a coin toss here too.  Every place
    // gets the next stored byte and every place is listed; the two cursors
    // move only when the byte or the entry was really theirs.  The byte
    // read past the last stored one is the stream's length field, which the
    // reader has already proven is there.
    size_t have = 0;
    { const u8 *cp = ctx; for (size_t i = 0; i < m; i++, cp += cs) have += coded[*cp]; }
    if (have != nc) throw Error("wts: broken plane");
    std::unique_ptr<u32[]> idx(new u32[nc + 1]);
    {
        const u8 *cp = ctx, *rp = raw; u8 *op = out; u32 *ip = idx.get();
        for (size_t i = 0; i < m; i++, cp += cs, op += os) {
            const size_t c = coded[*cp];
            *ip = (u32)i; ip += c;
            *op = *rp;    rp += 1 - c;
        }
    }
    for (size_t q = 0; q < nc; q += WTS_CHUNK) {
        const size_t n = std::min(WTS_CHUNK, nc - q); const u32 *ip = idx.get() + q;
        for (size_t k = 0; k < n; k++) toff[k] = P.off[ctx[(size_t)ip[k] * cs]];
        run(S, P.base, toff, 0, n, tmp);
        for (size_t k = 0; k < n; k++) out[(size_t)ip[k] * os] = tmp[k];
    }
    wts_rans_close(S);
}

// --- floats ----------------------------------------------------------------------
// The exponent field, by GGUF type id.  Only the packer needs it - to class
// rows and columns - so the decoder never learns what kind of float it is
// putting back together.
int wts_exp(const u8 *p, int type) {
    if (type == 1)  { u16 v; memcpy(&v, p, 2); return (v >> 10) & 31; }     // F16
    if (type == 30) { u16 v; memcpy(&v, p, 2); return (v >> 7) & 255; }     // BF16
    if (type == 0)  { u32 v; memcpy(&v, p, 4); return (v >> 23) & 255; }    // F32
    u64 v; memcpy(&v, p, 8); return (int)((v >> 52) & 2047);                // F64
}

//   u8 width   u32 columns (0: no scale classes)
//   [row classes as a plane, column classes as a plane]
//   the planes, top byte first; each below the top is coded given the byte above
Byte wts_float_pack(const u8 *d, size_t n, int w, size_t cols, int type) {
    const size_t m = n / w; Byte out; out.push_back((u8)w);
    std::vector<Byte> pl(w, Byte(m));
    for (size_t i = 0; i < m; i++) for (int p = 0; p < w; p++) pl[p][i] = d[i * w + p];
    Byte plain; wts_plane_pack(pl[w - 1].data(), nullptr, m, 1, plain, true);
    Byte classed;
    if (cols > 1 && m % cols == 0 && m / cols > 1) {
        const size_t rows = m / cols;
        std::vector<u64> rs(rows, 0), cs(cols, 0); u64 all = 0;
        for (size_t r = 0; r < rows; r++) for (size_t c = 0; c < cols; c++) {
            const u64 e = (u64)wts_exp(d + (r * cols + c) * w, type);
            rs[r] += e; cs[c] += e; all += e;
        }
        // class = round(Q * (mean - overall mean)), clamped, in integers:
        // sum * Q * other - all * Q is the same thing times the element
        // count, and dividing with rounding keeps doubles out of anything
        // that reaches the stream.
        auto cls = [&](u64 sum, u64 count) {
            const long long num = (long long)sum * WTS_Q * (long long)(m / count) - (long long)all * WTS_Q;
            const long long den = (long long)m;
            long long k = num >= 0 ? (num + den / 2) / den : -((-num + den / 2) / den);
            return (u8)(std::max<long long>(-WTS_R, std::min<long long>(WTS_R, k)) + WTS_R);
        };
        Byte rc(rows), cc(cols), k(m);
        for (size_t r = 0; r < rows; r++) rc[r] = cls(rs[r], cols);
        for (size_t c = 0; c < cols; c++) cc[c] = cls(cs[c], rows);
        for (size_t r = 0; r < rows; r++) for (size_t c = 0; c < cols; c++)
            k[r * cols + c] = (u8)std::min<int>(rc[r] + cc[c], WTS_K - 1);
        wts_plane_pack(rc.data(), nullptr, rows, 1, classed);
        wts_plane_pack(cc.data(), nullptr, cols, 1, classed);
        wts_plane_pack(pl[w - 1].data(), k.data(), m, WTS_K, classed, true);
    }
    if (!classed.empty() && classed.size() < plain.size()) {
        put32(out, (u32)cols); out.insert(out.end(), classed.begin(), classed.end());
    } else { put32(out, 0); out.insert(out.end(), plain.begin(), plain.end()); }
    for (int p = w - 2; p >= 0; p--) wts_plane_pack(pl[p].data(), pl[p + 1].data(), m, 256, out);
    return out;
}

void wts_float_unpack(const u8 *d, size_t n, u8 *out, size_t raw) {
    Rd r{ d, d + n }; const int w = r.b(); const size_t cols = r.d();
    if ((w != 2 && w != 4 && w != 8) || raw % w) throw Error("wts: broken float part");
    const size_t m = raw / w;
    if (cols) {
        if (cols > m || m % cols) throw Error("wts: broken float part");
        const size_t rows = m / cols; Byte rc(rows), cc(cols);
        std::unique_ptr<u8[]> k(new u8[m]);
        wts_plane_unpack(r, nullptr, 1, rows, 1, rc.data());
        wts_plane_unpack(r, nullptr, 1, cols, 1, cc.data());
        // min(row class + column class, K - 1) through a table, so the
        // inner loop is one load and one add per weight.
        u8 lut[512]; for (int v = 0; v < 512; v++) lut[v] = (u8)std::min(v, WTS_K - 1);
        for (size_t a = 0; a < rows; a++) {
            const u8 *row = lut + rc[a]; u8 *o = k.get() + a * cols;
            for (size_t c = 0; c < cols; c++) o[c] = row[cc[c]];
        }
        wts_plane_unpack(r, k.get(), 1, m, WTS_K, out + (w - 1), w);
    } else wts_plane_unpack(r, nullptr, 1, m, 1, out + (w - 1), w);
    for (int p = w - 2; p >= 0; p--) wts_plane_unpack(r, out + p + 1, w, m, 256, out + p, w);
    if (r.p != r.e) throw Error("wts: broken float part");
}

// --- records ---------------------------------------------------------------------
// What a record layout tells the coder: for a place in the record, which
// earlier-decoded place holds its high bits (src), and which fold turns
// that byte into a small number.  A place with a source is coded in a
// second plane, after the places without one, with context
//     cls[place] + fold[fd[place]][record[src[place]]].
// A place may have a second source (src2, fd2), whose fold is added to the
// first's: the folds are made so that the sum numbers the pairs.
struct WtsLayout {
    std::vector<u16> src, src2; Byte fd, fd2, base; std::vector<Byte> folds; int nctx = 0;
    bool any() const { return !folds.empty(); }
};

// Bytes a histogram costs as one table: its entropy plus the table itself.
double wts_hcost(const u64 *h) {
    u64 n = 0; int nz = 0;
    for (int s = 0; s < 256; s++) if (h[s]) { n += h[s]; nz++; }
    if (!n) return 0;
    double b = 0;
    for (int s = 0; s < 256; s++) if (h[s]) b += (double)h[s] * std::log2((double)n / (double)h[s]);
    return b / 8 + 32 + nz * 1.5;
}

// Gather the places of a record into classes.  Bottom-up: every place
// starts alone, and the pair whose merged table costs least over their two
// is joined, until no merge saves anything and at most WTS_CLASSES remain.
// `use` says which places take part; the rest get class 0 and are somebody
// else's business.
int wts_classes(const u8 *d, size_t n, size_t B, const std::vector<char> &use, Byte &cls) {
    std::vector<u64> h(B * 256, 0);
    for (size_t i = 0, k = 0; i < n; i++) { h[k * 256 + d[i]]++; if (++k == B) k = 0; }
    std::vector<int> owner(B); std::vector<char> live(use); std::vector<double> cost(B, 0);
    size_t alive = 0;
    for (size_t k = 0; k < B; k++) { owner[k] = (int)k; if (live[k]) { cost[k] = wts_hcost(&h[k * 256]); alive++; } }
    std::vector<double> gain(B * B, 0);
    auto pair = [&](size_t a, size_t b) {
        u64 t[256]; for (int s = 0; s < 256; s++) t[s] = h[a * 256 + s] + h[b * 256 + s];
        return wts_hcost(t) - cost[a] - cost[b];
    };
    for (size_t a = 0; a < B; a++) if (live[a]) for (size_t b = a + 1; b < B; b++) if (live[b]) gain[a * B + b] = pair(a, b);
    while (alive >= 2) {
        double best = 1e300; size_t ba = 0, bb = 0;
        for (size_t a = 0; a < B; a++) if (live[a]) for (size_t b = a + 1; b < B; b++)
            if (live[b] && gain[a * B + b] < best) { best = gain[a * B + b]; ba = a; bb = b; }
        if (best >= 0 && alive <= (size_t)WTS_CLASSES) break;
        for (int s = 0; s < 256; s++) h[ba * 256 + s] += h[bb * 256 + s];
        live[bb] = 0; alive--; cost[ba] = wts_hcost(&h[ba * 256]);
        for (size_t k = 0; k < B; k++) if (owner[k] == (int)bb) owner[k] = (int)ba;
        for (size_t k = 0; k < B; k++) if (live[k] && k != ba)
            gain[std::min(k, ba) * B + std::max(k, ba)] = pair(std::min(k, ba), std::max(k, ba));
    }
    std::vector<int> id(B, -1); int ncls = 0; cls.assign(B, 0);
    for (size_t k = 0; k < B; k++) if (use[k]) { if (id[owner[k]] < 0) id[owner[k]] = ncls++; cls[k] = (u8)id[owner[k]]; }
    return std::max(ncls, 1);
}

// --- learning a layout -----------------------------------------------------------
// Where a quantised format keeps the bits of one weight in two bytes, the
// second byte is cheap once the first is known - and which byte goes with
// which is a fact about the format that the records themselves give away.
// So the packer does not carry a table of formats.  From a sample of
// records it measures, for every place, how much each other place tells
// about it; for the best few it looks for the bits that carry the news; and
// what survives becomes a layout in the terms the stream already has: a
// source place, a fold of the source byte, a context base.
//
// The steps, for a place p:
//   1. mutual information between byte p and each half of byte s, for
//      every s, with the Miller-Madow correction for what a finite sample
//      shows between independent things;
//   2. for the three best s, a mask of at most WTS_MBITS bits of byte s,
//      grown one bit at a time while the coded cost keeps falling;
//   3. the best (s, mask) is kept if it saves WTS_GAIN of the place's cost.
// Then, over all places: the dependencies are taken best first and one that
// would close a circle is dropped; and the places are merged bottom-up into
// groups that share their contexts and settle their mask together.
//
// All of it is integer counts and comparisons of sums of logs taken in one
// fixed order, on one thread per place: the layout is a function of the
// sample, and the sample is a function of the block.
void wts_parallel(size_t count, int threads, const std::function<void(size_t)> &fn);

constexpr int    WTS_MBITS  = 4;           // bits of a source byte a fold may read
constexpr double WTS_GAIN   = 0.003;       // a dependency must save this share of a place
constexpr size_t WTS_SAMPLE = 65535;       // records a layout is learned from
constexpr size_t WTS_LEARN_B = 512;        // longer records are not searched
constexpr int    WTS_LCTX   = 192;         // contexts a learned layout may use

inline int wts_pext(int v, int mask) {
    int o = 0, k = 0;
    for (int b = 0; b < 8; b++) if (mask >> b & 1) { o |= (v >> b & 1) << k; k++; }
    return o;
}
// The other way: the low bits of v laid out where the mask has bits.
inline int wts_pdep(int v, int mask) {
    int o = 0, k = 0;
    for (int b = 0; b < 8; b++) if (mask >> b & 1) { o |= (v >> k & 1) << b; k++; }
    return o;
}

// Bytes it costs to code one place under a mask of its source: a table and
// its entropy per class.  J is the 256 x 256 joint count, source value first.
double wts_mask_cost(const u16 *J, int mask) {
    const int nc = 1 << __builtin_popcount((unsigned)mask);
    u64 h[16][256]; memset(h, 0, sizeof(u64) * 256 * (size_t)nc);
    for (int v = 0; v < 256; v++) {
        u64 *row = h[wts_pext(v, mask)]; const u16 *j = J + v * 256;
        for (int q = 0; q < 256; q++) row[q] += j[q];
    }
    // Entropy, and what a table this thin over-fits by - not the table's
    // own bytes: places share tables, and whether a table pays is settled
    // where the sharing is known, in the merge below and in the trial
    // against the plain model.
    double c = 0;
    for (int k = 0; k < nc; k++) {
        u64 n = 0; int nz = 0;
        for (int q = 0; q < 256; q++) if (h[k][q]) { n += h[k][q]; nz++; }
        for (int q = 0; q < 256; q++) if (h[k][q]) c += (double)h[k][q] * std::log2((double)n / (double)h[k][q]) / 8;
        if (nz) c += (nz - 1) * 0.18;
    }
    return c;
}

// gain1 is what the first source saves alone, plain what the place costs with none
struct WtsEdge { size_t p, s; int mask; double gain; double rank = 0; size_t s2 = 0; int mask2 = 0; double gain1 = 0, plain = 0; };

// The first half is steps 1 to 3, a place at a time; the second makes a
// layout of what they found, and is run twice - once with the second
// sources and once without, see wts_model_pack.
std::vector<WtsEdge> wts_learn_edges(const u8 *col, size_t N, size_t B, int threads) {
    std::vector<WtsEdge> best(B);
    for (WtsEdge &e : best) e = WtsEdge{ 0, 0, 0, 0, 0 };
    if (B < 2 || B > WTS_LEARN_B || N < 1024) return best;
    wts_parallel(B, threads, [&](size_t p) {
        const u8 *cp = col + p * N;
        u64 hp[256] = {0}; for (size_t i = 0; i < N; i++) hp[cp[i]]++;
        int np = 0; for (int q = 0; q < 256; q++) np += hp[q] != 0;
        if (np < 2) return;
        auto ent = [&](const u64 *h, int n) { double e = 0; for (int q = 0; q < n; q++) if (h[q]) e -= (double)h[q] * std::log2((double)h[q] / (double)N); return e; };
        const double ep = ent(hp, 256);
        std::vector<u16> J(65536);
        struct Cand { double mi; size_t s; } top[3] = { { 0, 0 }, { 0, 0 }, { 0, 0 } };
        // The screen looks at a source half a byte at a time: 16 x 256 cells
        // hold 65 000 records, 256 x 256 do not - two near-uniform bytes that
        // determine each other fill every cell once and show nothing.
        std::vector<u32> Q(2 * 16 * 256);
        for (size_t s = 0; s < B; s++) {
            if (s == p) continue;
            const u8 *cs = col + s * N;
            std::fill(Q.begin(), Q.end(), 0);
            for (size_t i = 0; i < N; i++) { Q[(size_t)(cs[i] & 15) * 256 + cp[i]]++; Q[4096 + (size_t)(cs[i] >> 4) * 256 + cp[i]]++; }
            double mi = 0;
            for (int half = 0; half < 2; half++) {
                const u32 *q = &Q[(size_t)half * 4096];
                u64 hs[16] = {0}; double ej = 0; int cells = 0, ns = 0;
                for (int v = 0; v < 16; v++) {
                    for (int y = 0; y < 256; y++) if (q[v * 256 + y]) { hs[v] += q[v * 256 + y]; cells++; ej -= (double)q[v * 256 + y] * std::log2((double)q[v * 256 + y] / (double)N); }
                    ns += hs[v] != 0;
                }
                if (ns < 2) continue;
                // bits over the sample, less what chance alone would show
                const double m = ep + ent(hs, 16) - ej - (double)(cells - np - ns + 1) / (2 * 0.6931471805599453);
                if (m > 0) mi += m;
            }
            if (mi > top[2].mi) {
                top[2] = { mi, s };
                if (top[2].mi > top[1].mi) std::swap(top[1], top[2]);
                if (top[1].mi > top[0].mi) std::swap(top[0], top[1]);
            }
        }
        std::fill(J.begin(), J.end(), 0);
        for (size_t i = 0; i < N; i++) J[cp[i]]++;
        const double plain = wts_mask_cost(J.data(), 0);
        WtsEdge e{ p, 0, 0, 0, 0 };
        for (const Cand &c : top) {
            if (c.mi <= 0) continue;
            const u8 *cs = col + c.s * N;
            std::fill(J.begin(), J.end(), 0);
            for (size_t i = 0; i < N; i++) J[(size_t)cs[i] * 256 + cp[i]]++;
            int mask = 0; double cost = plain;
            for (int round = 0; round < WTS_MBITS; round++) {
                int pick = -1; double low = cost;
                for (int b = 0; b < 8; b++) if (!(mask >> b & 1)) {
                    const double t = wts_mask_cost(J.data(), mask | 1 << b);
                    if (t < low) { low = t; pick = b; }
                }
                if (pick < 0 || cost - low < plain * 0.001) break;
                mask |= 1 << pick; cost = low;
            }
            if (mask && plain - cost > e.gain) e = { p, c.s, mask, plain - cost, 0 };
        }
        // A second source.  Some formats keep what one byte depends on in
        // two others - Q5_0 packs two quants' low halves into a byte and
        // their high bits into two different bytes of a bit field - and one
        // source then explains half of the byte.  The bits of the first
        // stay as they were found; bits of another candidate are added the
        // same way, one at a time, to WTS_MBITS in all.
        // MEASURED on four tensors of whisper large-v3-turbo Q5_0: the
        // nibble bytes alone 100 %, with one high bit 92.2-96.7 %, with
        // both 85.5-93.5 %.
        const int b1 = __builtin_popcount((unsigned)e.mask);
        e.gain1 = e.gain; e.plain = plain;
        if (e.mask && b1 < WTS_MBITS) {
            const u8 *c1 = col + e.s * N;
            std::vector<u16> K((size_t)1 << (b1 + 16));       // [class by the first][second's byte][symbol]
            std::vector<u64> h(16 * 256);
            const double single = plain - e.gain;
            for (const Cand &c : top) {
                if (c.mi <= 0 || c.s == e.s) continue;
                const u8 *c2 = col + c.s * N;
                std::fill(K.begin(), K.end(), 0);
                for (size_t i = 0; i < N; i++) K[(size_t)wts_pext(c1[i], e.mask) << 16 | (size_t)c2[i] << 8 | cp[i]]++;
                auto pcost = [&](int m2) {
                    const int b2 = __builtin_popcount((unsigned)m2), nc = 1 << (b1 + b2);
                    std::fill(h.begin(), h.begin() + (size_t)nc * 256, 0);
                    for (int a = 0; a < 1 << b1; a++) for (int v = 0; v < 256; v++) {
                        u64 *row = &h[(size_t)(a << b2 | wts_pext(v, m2)) * 256]; const u16 *k = &K[(size_t)a << 16 | (size_t)v << 8];
                        for (int q = 0; q < 256; q++) row[q] += k[q];
                    }
                    double t = 0;
                    for (int g = 0; g < nc; g++) {
                        const u64 *r = &h[(size_t)g * 256]; u64 n = 0; int nz = 0;
                        for (int q = 0; q < 256; q++) if (r[q]) { n += r[q]; nz++; }
                        for (int q = 0; q < 256; q++) if (r[q]) t += (double)r[q] * std::log2((double)n / (double)r[q]) / 8;
                        if (nz) t += (nz - 1) * 0.18;
                    }
                    return t;
                };
                int m2 = 0; double cost = single;
                while (b1 + __builtin_popcount((unsigned)m2) < WTS_MBITS) {
                    int pick = -1; double low = cost;
                    for (int b = 0; b < 8; b++) if (!(m2 >> b & 1)) {
                        const double t = pcost(m2 | 1 << b);
                        if (t < low) { low = t; pick = b; }
                    }
                    if (pick < 0 || cost - low < plain * 0.001) break;
                    m2 |= 1 << pick; cost = low;
                }
                if (m2 && plain - cost > e.gain) { e.s2 = c.s; e.mask2 = m2; e.gain = plain - cost; }
            }
        }
        if (e.gain > plain * WTS_GAIN) best[p] = e;
    });
    return best;
}

WtsLayout wts_learn_layout(const u8 *col, size_t N, size_t B, double scale, int threads, const std::vector<WtsEdge> &best, bool pairs) {
    WtsLayout L;
    // Best first; a dependency that would close a circle is dropped.
    std::vector<WtsEdge> edges;
    for (WtsEdge e : best) if (e.mask) {
        if (!pairs) { e.mask2 = 0; e.gain = e.gain1; if (e.gain <= e.plain * WTS_GAIN) continue; }
        edges.push_back(e);
    }
    // Two bytes that tell about each other can be taken either way round,
    // and the saving is much the same.  The one that more places lean on
    // goes first: its dependants then read the same bits of it and share
    // their tables, where the other way round every one of them would be a
    // source with a mask of its own.
    { std::vector<int> leans(B, 0);
      for (const WtsEdge &e : edges) { leans[e.s]++; if (e.mask2) leans[e.s2]++; }
      for (WtsEdge &e : edges) e.rank = e.gain * leans[e.s]; }
    std::stable_sort(edges.begin(), edges.end(), [](const WtsEdge &a, const WtsEdge &b) { return a.rank > b.rank; });
    std::vector<int> srcof(B, -1), maskof(B, 0), src2of(B, -1), mask2of(B, 0);
    // Does place `from` come, by any chain of sources, to depend on `target`?
    auto reaches = [&](int from, size_t target) {
        std::vector<int> todo{ from }; std::vector<char> seen(B, 0);
        while (!todo.empty()) {
            const int a = todo.back(); todo.pop_back();
            if (a < 0 || seen[a]) continue;
            if ((size_t)a == target) return true;
            seen[a] = 1; todo.push_back(srcof[a]); todo.push_back(src2of[a]);
        }
        return false;
    };
    for (const WtsEdge &e : edges) {
        if (reaches((int)e.s, e.p)) continue;
        srcof[e.p] = (int)e.s; maskof[e.p] = e.mask;
        // a second source that would close a circle is let go; the first stays
        if (e.mask2 && !reaches((int)e.s2, e.p)) { src2of[e.p] = (int)e.s2; mask2of[e.p] = e.mask2; }
    }
    // Places share their contexts where they agree - and they settle the
    // mask together.  One place alone sees a weak dependency through noise
    // and keeps two of its four bits; thirty-two places that read the same
    // bits of thirty-two sources see it plainly.  So every place starts as
    // a group of its own, holding its joint counts, and the pair that is
    // cheapest merged is merged, under whichever mask serves the two best:
    // either's, or both together.  A group costs what it will cost in a
    // part - `scale` times its entropy over the sample, plus its tables.
    // MEASURED on bge-m3 Q6_K (457.7 MB of records, with the fp32 tensors
    // and the header 499.4 MB): masks chosen place by place 458 845 606
    // bytes for the file, settled together 456 489 158; the layout that
    // was written by hand before any of this, 457 389 278.
    //
    // A place with two sources joins in as if it had one: a byte made of
    // the bits it reads, the lower-numbered source's on top, packed tight.
    // Its mask is over those packed bits, so two such places share a group
    // although one reads bit 3 of its sources and the other bit 4 - which
    // is how the sixteen nibble bytes of a Q5_0 block come to four tables
    // between them.  Such a group does not merge with a one-source group,
    // whose mask is over the bits of the source byte as they lie.
    struct Group { int mask; std::vector<size_t> places; std::vector<u32> J; double cost = 0; bool live; bool two; };
    // per place with two sources: the lower-numbered (a) and the other (b), and their masks
    std::vector<int> pa(B, -1), pb(B, -1), pma(B, 0), pmb(B, 0);
    auto jcost = [&](const u32 *J, int mask) {
        const int nc = 1 << __builtin_popcount((unsigned)mask);
        u64 h[16][256]; memset(h, 0, sizeof(u64) * 256 * (size_t)nc);
        for (int v = 0; v < 256; v++) { u64 *row = h[wts_pext(v, mask)]; const u32 *j = J + v * 256; for (int q = 0; q < 256; q++) row[q] += j[q]; }
        double e = 0, t = 0;
        for (int k = 0; k < nc; k++) {
            u64 n = 0; int nz = 0;
            for (int q = 0; q < 256; q++) if (h[k][q]) { n += h[k][q]; nz++; }
            for (int q = 0; q < 256; q++) if (h[k][q]) e += (double)h[k][q] * std::log2((double)n / (double)h[k][q]) / 8;
            if (nz) t += 32 + nz * 1.5;
        }
        return e * scale + t;
    };
    std::vector<Group> gs;
    for (size_t p = 0; p < B; p++) if (srcof[p] >= 0) {
        Group g; g.mask = maskof[p]; g.places = { p }; g.live = true; g.two = src2of[p] >= 0; g.J.assign(65536, 0);
        const u8 *cp = col + p * N, *cs = col + (size_t)srcof[p] * N;
        if (!g.two) for (size_t i = 0; i < N; i++) g.J[(size_t)cs[i] * 256 + cp[i]]++;
        else {
            const bool first = srcof[p] < src2of[p];
            pa[p] = first ? srcof[p] : src2of[p]; pma[p] = first ? maskof[p] : mask2of[p];
            pb[p] = first ? src2of[p] : srcof[p]; pmb[p] = first ? mask2of[p] : maskof[p];
            const u8 *ca = col + (size_t)pa[p] * N, *cb = col + (size_t)pb[p] * N;
            const int bb = __builtin_popcount((unsigned)pmb[p]);
            g.mask = (1 << (bb + __builtin_popcount((unsigned)pma[p]))) - 1;
            for (size_t i = 0; i < N; i++) g.J[(size_t)(wts_pext(ca[i], pma[p]) << bb | wts_pext(cb[i], pmb[p])) * 256 + cp[i]]++;
        }
        gs.push_back(std::move(g));
    }
    const size_t G = gs.size();
    if (!G) return L;
    wts_parallel(G, threads, [&](size_t a) { gs[a].cost = jcost(gs[a].J.data(), gs[a].mask); });
    struct Pair { double delta; int mask; };
    std::vector<Pair> pr(G * G, Pair{ 0, 0 });
    auto pair = [&](size_t a, size_t b) {
        if (gs[a].two != gs[b].two) return Pair{ 1e300, 0 };
        std::vector<u32> J(65536);
        for (size_t i = 0; i < 65536; i++) J[i] = gs[a].J[i] + gs[b].J[i];
        const int both = gs[a].mask | gs[b].mask;
        int cand[3] = { gs[a].mask, gs[b].mask, __builtin_popcount((unsigned)both) <= WTS_MBITS ? both : gs[a].mask };
        Pair best{ 1e300, 0 };
        for (int k = 0; k < 3; k++) {
            if (k && (cand[k] == cand[0] || (k == 2 && cand[2] == cand[1]))) continue;
            const double c = jcost(J.data(), cand[k]);
            if (c < best.delta) best = { c, cand[k] };
        }
        best.delta -= gs[a].cost + gs[b].cost;
        return best;
    };
    wts_parallel(G, threads, [&](size_t a) { for (size_t b = a + 1; b < G; b++) pr[a * G + b] = pair(a, b); });
    auto contexts = [&] { int c = 0; for (const Group &g : gs) if (g.live) c += 1 << __builtin_popcount((unsigned)g.mask); return c; };
    for (;;) {
        double low = 1e300; size_t ba = 0, bb = 0;
        for (size_t a = 0; a < G; a++) if (gs[a].live) for (size_t b = a + 1; b < G; b++)
            if (gs[b].live && pr[a * G + b].delta < low) { low = pr[a * G + b].delta; ba = a; bb = b; }
        if (low == 1e300 || (low >= 0 && contexts() <= WTS_LCTX)) break;
        for (size_t i = 0; i < 65536; i++) gs[ba].J[i] += gs[bb].J[i];
        gs[ba].places.insert(gs[ba].places.end(), gs[bb].places.begin(), gs[bb].places.end());
        gs[ba].mask = pr[ba * G + bb].mask; gs[bb].live = false; std::vector<u32>().swap(gs[bb].J);
        gs[ba].cost = jcost(gs[ba].J.data(), gs[ba].mask);
        wts_parallel(G, threads, [&](size_t k) {
            if (!gs[k].live || k == ba) return;
            pr[std::min(k, ba) * G + std::max(k, ba)] = pair(std::min(k, ba), std::max(k, ba));
        });
    }
    // A group that does not beat the plain model in a part of the largest
    // size is given back to it.
    for (Group &g : gs) if (g.live) {
        if (g.mask && jcost(g.J.data(), g.mask) < jcost(g.J.data(), 0)) continue;
        g.live = false;
        for (size_t p : g.places) srcof[p] = src2of[p] = -1;
    }
    bool some = false; for (const Group &g : gs) some = some || g.live;
    if (!some || contexts() > WTS_LCTX) return L;
    // The folds, each once.  One source: the masked bits, packed.  Two: the
    // group's mask is over the packed bits of both, so it is taken apart
    // into the bits it keeps of each; the first source's fold is shifted
    // past the second's, and the two add up to the number of the pair.
    std::vector<int> masks;                            // one-source masks in order, as before pairs
    for (const Group &g : gs) if (g.live && !g.two && std::find(masks.begin(), masks.end(), g.mask) == masks.end()) masks.push_back(g.mask);
    std::sort(masks.begin(), masks.end());
    std::map<Byte, int> have;
    auto fold = [&](int mask, int shift) {
        Byte f(256); for (int v = 0; v < 256; v++) f[v] = (u8)(wts_pext(v, mask) << shift);
        auto it = have.find(f);
        if (it == have.end()) { it = have.emplace(f, (int)L.folds.size()).first; L.folds.push_back(f); }
        return it->second;
    };
    for (int m : masks) fold(m, 0);
    L.src.assign(B, WTS_NOSRC); L.src2.assign(B, WTS_NOSRC); L.fd.assign(B, 0); L.fd2.assign(B, 0); L.base.assign(B, 0);
    int at = 0;
    for (const Group &g : gs) if (g.live) {
        for (size_t p : g.places) {
            L.base[p] = (u8)at;
            if (!g.two) { L.src[p] = (u16)srcof[p]; L.fd[p] = (u8)std::min(255, fold(g.mask, 0)); continue; }
            const int bb = __builtin_popcount((unsigned)pmb[p]), ba = __builtin_popcount((unsigned)pma[p]);
            const int lo = g.mask & ((1 << bb) - 1), hi = g.mask >> bb & ((1 << ba) - 1);
            L.src[p] = (u16)pa[p]; L.fd[p] = (u8)std::min(255, fold(wts_pdep(hi, pma[p]), __builtin_popcount((unsigned)lo)));
            if (lo) { L.src2[p] = (u16)pb[p]; L.fd2[p] = (u8)std::min(255, fold(wts_pdep(lo, pmb[p]), 0)); }
        }
        at += 1 << __builtin_popcount((unsigned)g.mask);
    }
    if (L.folds.size() > 255) return WtsLayout();
    L.nctx = at;
    // HZ_WTS_LEARNED=1 prints the layout: place <- source / mask @ base.
    if (getenv("HZ_WTS_LEARNED")) {
        std::string t = strf("  wts learned B=%zu contexts=%d:", B, at);
        auto bits = [&](int fd) { int m = 0; for (int b = 0; b < 8; b++) if (L.folds[fd][1 << b] != L.folds[fd][0]) m |= 1 << b; return m; };
        for (size_t p = 0; p < B; p++) if (L.src[p] != WTS_NOSRC) {
            t += strf(" %zu<-%u/%02x", p, (unsigned)L.src[p], (unsigned)bits(L.fd[p]));
            if (L.src2[p] != WTS_NOSRC) t += strf("+%u/%02x", (unsigned)L.src2[p], (unsigned)bits(L.fd2[p]));
            t += strf("@%d", (int)L.base[p]);
        }
        fprintf(stderr, "%s\n", t.c_str());
    }
    return L;
}

//   u32 record size   u16 contexts   u16 tile   context base of each place
//   u8 folds
//   [fold tables, 256 bytes each
//    u16 source of each place (0xFFFF: none)   u8 fold of each place
//    part kind 6 only: u16 second source of each place, u8 its fold
//    u16 visiting order of the places]
//   then one plane's worth: bitmap, tables, stored bytes, stream
//
// The records are taken a TILE at a time - a few hundred of them, 32 KiB or
// so - and within a tile place by place in the visiting order: first every
// record's byte at the first place, then every record's byte at the second.
// A place's context is its base, plus the fold of its source byte when it
// has one, plus the fold of its second source's when it has two - which is
// why the order is in the stream: a source has to be
// visited before the place that asks for it, and Q6_K keeps its high bits
// behind its low ones.
//
// The order is for the decoder.  Record by record (part kind 3, which this
// replaced before any archive left the machine it was written on) a symbol's
// context hung on a byte decoded a few symbols earlier, and the eight states
// of the stream queued behind one another: MEASURED 140 MiB/s per core on
// Q5_K.  Place by place, the whole column a context is read from is already
// there, the contexts of a column are turned into table offsets in one pass,
// and the kernel decodes it as it decodes a float's plane.  The tile keeps
// the columns in the first-level cache until they are turned back into
// records.
//
// The last record of a part may be short; places are counted from the
// part's first byte, a place beyond the end has no symbol, and a source
// beyond the end reads as zero.
struct WtsVisit { u16 pos, src; u8 base, fd; u16 src2; u8 fd2; };

// *pairs comes back true when some place of the result has two sources:
// the part is then of kind WTS_RECORD2, which carries them.  With `est`
// nothing is packed: *est is what the layout looks to cost on this part,
// from the histograms alone, for choosing between two layouts.
Byte wts_record_pack(const u8 *d, size_t n, size_t B, const WtsLayout *L, bool *pairs = nullptr, double *est = nullptr) {
    // A layout is learned for a kind of record, and a part is one piece of
    // one tensor: in a small one a group of places may not earn the tables
    // its contexts need.  Each group - the places that share their contexts
    // - is costed both ways on this part's own bytes, and goes back to the
    // plain model where that is no dearer.
    std::vector<u16> src(B, WTS_NOSRC), src2(B, WTS_NOSRC);
    // what the sources of place k say in the record at `base`, and the most they can say
    auto lean = [&](size_t k, size_t base, size_t len) {
        int c = L->folds[L->fd[k]][src[k] < len ? d[base + src[k]] : 0];
        if (src2[k] != WTS_NOSRC) c += L->folds[L->fd2[k]][src2[k] < len ? d[base + src2[k]] : 0];
        return c;
    };
    auto top_of = [&](size_t k) {
        int a = 0, b = 0;
        for (int v = 0; v < 256; v++) a = std::max<int>(a, L->folds[L->fd[k]][v]);
        if (src2[k] != WTS_NOSRC) for (int v = 0; v < 256; v++) b = std::max<int>(b, L->folds[L->fd2[k]][v]);
        return a + b;
    };
    if (L && L->any()) {
        src = L->src; src2 = L->src2;
        std::vector<u64> hp(B * 256, 0), hc((size_t)L->nctx * 256, 0);
        // An estimate is made from some 65 000 records spread over the
        // part, each counted for as many as it stands for.
        const size_t stride = est ? std::max<size_t>(1, n / B / 65536) : 1;
        for (size_t base = 0; base < n; base += B * stride) {
            const size_t len = std::min(B, n - base);
            for (size_t k = 0; k < len; k++) {
                hp[k * 256 + d[base + k]] += stride;
                if (src[k] != WTS_NOSRC) hc[(size_t)(L->base[k] + lean(k, base, len)) * 256 + d[base + k]] += stride;
            }
        }
        for (int g = 0; g < L->nctx; g++) {
            double each = 0, lay = 0; u64 sum[256] = {0}; int top = -1;
            for (size_t k = 0; k < B; k++) if (src[k] != WTS_NOSRC && L->base[k] == g) {
                each += wts_hcost(&hp[k * 256]);
                for (int q = 0; q < 256; q++) sum[q] += hp[k * 256 + q];
                top = std::max(top, top_of(k));
            }
            if (top < 0) continue;
            for (int c = g; c <= g + top; c++) lay += wts_hcost(&hc[(size_t)c * 256]);
            if (lay >= std::min(each, wts_hcost(sum))) {
                for (size_t k = 0; k < B; k++) if (src[k] != WTS_NOSRC && L->base[k] == g) src[k] = src2[k] = WTS_NOSRC;
            } else if (est) *est += lay;
        }
        if (est) for (size_t k = 0; k < B; k++) if (src[k] == WTS_NOSRC) *est += wts_hcost(&hp[k * 256]);
    }
    if (est) return Byte();
    bool two = false;
    std::vector<char> use(B, 1);
    bool both = false;
    for (size_t k = 0; k < B; k++) { use[k] = src[k] == WTS_NOSRC; two = two || !use[k]; both = both || src2[k] != WTS_NOSRC; }
    if (pairs) *pairs = both;
    Byte cls; const int ncls = wts_classes(d, n, B, use, cls);
    const int nctx = ncls + (two ? L->nctx : 0);
    if (two) for (size_t k = 0; k < B; k++) if (!use[k]) cls[k] = (u8)(ncls + L->base[k]);
    // Visiting order: a place after its source, which a learned layout may
    // chain; among the ready, by place.
    std::vector<u16> ord; ord.reserve(B);
    { std::vector<char> done(B, 0);
      while (ord.size() < B) {
          const size_t before = ord.size();
          std::vector<u16> now;
          for (size_t k = 0; k < B; k++)
              if (!done[k] && (use[k] || (done[src[k]] && (src2[k] == WTS_NOSRC || done[src2[k]])))) now.push_back((u16)k);
          for (u16 k : now) { done[k] = 1; ord.push_back(k); }
          if (ord.size() == before) throw Error("wts: a layout runs in a circle");
      } }
    // The tile: whole groups of eight records, about 32 KiB of them.
    const size_t T = std::max<size_t>(8, std::min<size_t>(4096, (32768 / B) & ~(size_t)7));
    Byte out; put32(out, (u32)B); put16(out, (u16)nctx); put16(out, (u16)T);
    out.insert(out.end(), cls.begin(), cls.end());
    out.push_back(two ? (u8)L->folds.size() : 0);
    if (two) {
        for (const Byte &f : L->folds) out.insert(out.end(), f.begin(), f.end());
        for (size_t k = 0; k < B; k++) put16(out, src[k]);
        out.insert(out.end(), L->fd.begin(), L->fd.end());
        if (both) { for (size_t k = 0; k < B; k++) put16(out, src2[k]); out.insert(out.end(), L->fd2.begin(), L->fd2.end()); }
        for (u16 v : ord) put16(out, v);
    }
    Byte sym(n), ctx(n); size_t at = 0;
    const size_t R = (n + B - 1) / B;
    for (size_t r0 = 0; r0 < R; r0 += T) {
        const size_t r1 = std::min(R, r0 + T);
        for (size_t t = 0; t < B; t++) {
            const size_t k = ord[t];
            for (size_t r = r0; r < r1; r++) {
                const size_t base = r * B, len = std::min(B, n - base);
                if (k >= len) continue;
                int c = cls[k];
                if (!use[k]) c += lean(k, base, len);
                sym[at] = d[base + k]; ctx[at] = (u8)c; at++;
            }
        }
    }
    // The contexts a fold hands out are coded together or not at all.  One
    // by one, some of a place's contexts would clear the bar and some would
    // not, and then whether the decoder decodes or copies the next byte
    // would hang on the data.  The decoder relies on it: it takes a column
    // as coded or as stored, and refuses one that is half of each.
    Byte rule(nctx, 0);
    if (two) {
        std::vector<u64> hist((size_t)nctx * 256, 0);
        for (size_t i = 0; i < n; i++) hist[(size_t)ctx[i] * 256 + sym[i]]++;
        std::vector<double> coded(L->folds.size(), 0), stored(L->folds.size(), 0);
        std::vector<int> group(nctx, -1);
        for (size_t k = 0; k < B; k++) if (!use[k]) {
            const int top = top_of(k);
            for (int c = cls[k]; c <= cls[k] + top; c++) group[c] = L->fd[k];
        }
        for (int c = ncls; c < nctx; c++) if (group[c] >= 0) {
            const u64 *h = &hist[(size_t)c * 256]; u16 f[256];
            u64 cnt = 0; for (int q = 0; q < 256; q++) cnt += h[q];
            if (!cnt || !wts_norm(h, f)) continue;
            coded[group[c]] += wts_cost(h, f) + (double)wts_table_bytes(f) + 1; stored[group[c]] += (double)cnt;
        }
        for (int c = ncls; c < nctx; c++) if (group[c] >= 0)
            rule[c] = coded[group[c]] < stored[group[c]] * WTS_BAR ? 1 : 2;
    }
    wts_plane_pack(sym.data(), ctx.data(), n, nctx, out, false, rule.data());
    return out;
}

void wts_record_unpack(const u8 *d, size_t n, u8 *out, size_t raw, bool pairs) {
    auto bad = [] { throw Error("wts: broken record part"); };
    Rd r{ d, d + n }; const size_t B = r.d(); const int nctx = r.w(); const size_t T = r.w();
    if (!B || B > 65535 || nctx < 1 || nctx > 256 || !T || (u64)T * B > ((u64)8 << 20)) bad();
    const u8 *cls = r.take(B);
    const int nfold = r.b();
    const u8 *folds = r.take((u64)nfold * 256);
    std::vector<WtsVisit> v(B);
    for (size_t k = 0; k < B; k++) v[k] = { (u16)k, WTS_NOSRC, cls[k], 0, WTS_NOSRC, 0 };
    if (pairs && !nfold) bad();
    if (nfold) {
        std::vector<u16> src(B), src2(B, WTS_NOSRC); for (size_t k = 0; k < B; k++) src[k] = r.w();
        const u8 *fd = r.take(B), *fd2 = nullptr;
        if (pairs) { for (size_t k = 0; k < B; k++) src2[k] = r.w(); fd2 = r.take(B); }
        std::vector<int> top(nfold, 0), when(B, -1);
        for (int f = 0; f < nfold; f++) for (int b = 0; b < 256; b++) top[f] = std::max<int>(top[f], folds[f * 256 + b]);
        // The order must name every place once, a source must come before
        // the place that reads it, and no context may fall outside the
        // tables: all checked here, once, so the loop below can index
        // without asking.
        for (size_t t = 0; t < B; t++) {
            const u16 k = r.w(); if (k >= B || when[k] >= 0) bad();
            when[k] = (int)t;
            const bool second = src2[k] != WTS_NOSRC;
            v[t] = { k, src[k], cls[k], src[k] == WTS_NOSRC ? (u8)0 : fd[k], src2[k], second ? fd2[k] : (u8)0 };
            if (src[k] == WTS_NOSRC) { if (cls[k] >= nctx || second) bad(); continue; }
            if (src[k] >= B || src[k] == k || when[src[k]] < 0 || fd[k] >= nfold) bad();
            int reach = top[fd[k]];
            if (second) {
                if (src2[k] >= B || src2[k] == k || when[src2[k]] < 0 || fd2[k] >= nfold) bad();
                reach += top[fd2[k]];
            }
            if (cls[k] + reach >= nctx) bad();
        }
    } else for (size_t k = 0; k < B; k++) if (cls[k] >= nctx) bad();
    WtsPlane P; wts_plane_head(r, raw, nctx, P);
    if (r.p != r.e) bad();
    if (P.nraw == raw) { if (P.sl) bad(); if (raw) memcpy(out, P.raw, raw); return; }
    // What a source byte says, as the offset of the table it selects: one
    // table of 256 per (base, fold) that some place uses.
    std::vector<std::vector<u32>> offs; std::vector<int> which(B, -1);
    { std::map<std::pair<int, int>, int> seen;
      for (size_t t = 0; t < B; t++) if (v[t].src != WTS_NOSRC && v[t].src2 == WTS_NOSRC) {
          const std::pair<int, int> key{ v[t].base, v[t].fd };
          auto it = seen.find(key);
          if (it == seen.end()) {
              std::vector<u32> o(256);
              for (int b = 0; b < 256; b++) o[b] = P.off[(size_t)v[t].base + folds[(size_t)v[t].fd * 256 + b]];
              it = seen.emplace(key, (int)offs.size()).first; offs.push_back(std::move(o));
          }
          which[t] = it->second;
      } }
    const WtsRun run = wts_run();
    WtsRans S; wts_rans_open(S, P.st, P.sl);
    const u8 *rp = P.raw, *const re = P.raw + P.nraw;
    const size_t R = (raw + B - 1) / B, last = raw - (R - 1) * B;
    Byte col(T * B); std::vector<u32> toff(T);
    for (size_t r0 = 0; r0 < R; r0 += T) {
        const size_t cnt = std::min(T, R - r0);
        const bool cut = r0 + cnt == R && last < B;
        if (cut) memset(col.data(), 0, col.size());
        for (size_t t = 0; t < B; t++) {
            const WtsVisit &w = v[t];
            const size_t m = cnt - (cut && w.pos >= last ? 1 : 0);
            if (!m) continue;
            u8 *dst = &col[(size_t)w.pos * T];
            u32 one = P.off[w.base]; const u32 *offp = nullptr;
            if (w.src != WTS_NOSRC) {
                // A column is coded or stored as a whole - the packer sees
                // to that - and one that is half of each is damage.
                const u8 *sc = &col[(size_t)w.src * T];
                u32 any = 0, all = WTS_NONE;
                if (w.src2 == WTS_NOSRC) {
                    const u32 *TO = offs[(size_t)which[t]].data();
                    for (size_t k = 0; k < m; k++) { const u32 o = TO[sc[k]]; toff[k] = o; any |= o; all &= o; }
                } else {
                    // two sources: their folds add up to the context
                    const u8 *F1 = folds + (size_t)w.fd * 256, *F2 = folds + (size_t)w.fd2 * 256, *sc2 = &col[(size_t)w.src2 * T];
                    const u32 *PO = &P.off[w.base];
                    for (size_t k = 0; k < m; k++) { const u32 o = PO[F1[sc[k]] + F2[sc2[k]]]; toff[k] = o; any |= o; all &= o; }
                }
                if (all != WTS_NONE && any == WTS_NONE) bad();
                one = all; offp = toff.data();
            }
            if (one == WTS_NONE) {
                if ((size_t)(re - rp) < m) bad();
                memcpy(dst, rp, m); rp += m;
            } else run(S, P.base, offp, one, m, dst);
        }
        // the columns back into records
        for (size_t k = 0; k < cnt; k++) {
            u8 *rec = out + (r0 + k) * B; const size_t len = cut && k + 1 == cnt ? last : B;
            const u8 *c = col.data() + k;
            for (size_t q = 0; q < len; q++, c += T) rec[q] = *c;
        }
    }
    if (rp != re) bad();
    wts_rans_close(S);
}

// --- reading GGUF ------------------------------------------------------------------
// Just enough of the format to know where each tensor lies and what it is
// made of.  Nothing here is trusted further than the plan it produces: the
// plan only says how to cut the block, and every cut is checked against
// the block's length.
struct GTensor { std::vector<u64> dims; u32 type = 0; u64 off = 0, bytes = 0; };

bool gguf_tensors(const u8 *d, size_t n, u64 &data_start, std::vector<GTensor> &ts) {
    size_t p = 0; bool ok = true;
    auto need = [&](u64 k) { if ((u64)(n - p) < k) ok = false; return ok; };
    auto r32 = [&] { u32 v = 0; if (need(4)) { memcpy(&v, d + p, 4); p += 4; } return v; };
    auto r64 = [&] { u64 v = 0; if (need(8)) { memcpy(&v, d + p, 8); p += 8; } return v; };
    auto str = [&](std::string *s) { const u64 l = r64(); if (need(l)) { if (s) s->assign((const char *)d + p, l); p += l; } };
    if (n < 24 || memcmp(d, "GGUF", 4)) return false;
    p = 4;
    const u32 ver = r32(); if (ver < 2 || ver > 3) return false;
    const u64 nt = r64(), nk = r64(); u64 align = 32;
    static const int sz[13] = {1,1,2,2,4,4,4,1,0,0,8,8,8};
    std::function<void(u32, int)> skip = [&](u32 ty, int depth) {
        if (!ok) return;
        if (ty == 8) { str(nullptr); return; }
        if (ty == 9) {
            const u32 et = r32(); const u64 c = r64();
            if (!ok || depth > 4) { ok = false; return; }
            if (et < 13 && sz[et]) { if (c > (u64)(n - p) / sz[et]) ok = false; else p += c * sz[et]; }
            else for (u64 i = 0; i < c && ok; i++) skip(et, depth + 1);
            return;
        }
        if (ty > 12) { ok = false; return; }
        if (need(sz[ty])) p += sz[ty];
    };
    for (u64 i = 0; i < nk && ok; i++) {
        std::string key; str(&key); const u32 ty = r32();
        if (ok && key == "general.alignment" && ty == 4) { u32 a = 0; if (need(4)) memcpy(&a, d + p, 4); align = a; }
        skip(ty, 0);
    }
    if (!ok || nt > (1u << 20) || !align || align > (1u << 20)) return false;
    ts.resize(nt);
    for (u64 i = 0; i < nt && ok; i++) {
        str(nullptr); const u32 nd = r32(); if (nd > 8) return false;
        for (u32 k = 0; k < nd; k++) ts[i].dims.push_back(r64());
        ts[i].type = r32(); ts[i].off = r64();
    }
    if (!ok) return false;
    data_start = (p + align - 1) / align * align;
    if (data_start > n) return false;
    std::sort(ts.begin(), ts.end(), [](const GTensor &a, const GTensor &b) { return a.off < b.off; });
    // A block may hold only the front of a file (a slice, or a file cut by
    // the block cap).  The tensors that start inside it are kept and the
    // last of them is cut at the block's end; the rest are not here.
    while (!ts.empty() && ts.back().off >= n - data_start) ts.pop_back();
    for (size_t k = 0; k < ts.size(); k++) {
        GTensor &t = ts[k];
        // A tensor runs to the next one's start, or to the end of the block.
        const u64 end = k + 1 < ts.size() ? ts[k + 1].off : n - data_start;
        if (end < t.off) return false;
        t.bytes = end - t.off;
    }
    return true;
}

// --- reading safetensors -------------------------------------------------------------
// Eight bytes of length, a JSON object, then the tensors' bytes:
//
//   {"name": {"dtype": "F16", "shape": [rows, cols], "data_offsets": [from, to]}, ...}
//
// The tensors come out in the terms the GGUF reader uses - the type ids, and
// the dimensions with the fastest first - so the plan below does not know
// which kind of file it is cutting.  The header is somebody else's JSON and
// is trusted exactly as far: its depth is checked before the parser sees it,
// its offsets must be in order and must not overlap, and a file that fails
// any of it is simply not a tensor file to this coder.
bool st_tensors(const u8 *d, size_t n, u64 &data_start, std::vector<GTensor> &ts) {
    if (n < 10) return false;
    u64 hl; memcpy(&hl, d, 8);
    if (hl < 2 || hl > ((u64)64 << 20) || hl > n - 8 || d[8] != '{') return false;
    { int depth = 0; bool in = false;
      for (u64 i = 0; i < hl; i++) {
          const u8 c = d[8 + i];
          if (in) { if (c == '\\') i++; else if (c == '"') in = false; continue; }
          if (c == '"') in = true;
          else if (c == '{' || c == '[') { if (++depth > 6) return false; }
          else if (c == '}' || c == ']') depth--;
      } }
    Jptr j;
    try { j = parse_json(std::string((const char *)d + 8, (size_t)hl)); } catch (const std::exception &) { return false; }
    if (!j || j->k != Jvalue::K::Obj) return false;
    data_start = 8 + hl;
    static const struct { const char *name; u32 type; } kinds[] = {
        { "F32", 0 }, { "F16", 1 }, { "BF16", 30 }, { "F64", 28 }, { "I8", 24 }, { "U8", 24 }, { "BOOL", 24 },
        { "I16", 25 }, { "U16", 25 }, { "I32", 26 }, { "U32", 26 }, { "I64", 27 }, { "U64", 27 } };
    for (const auto &kv : j->obj) {
        if (kv.first == "__metadata__") continue;
        const Jptr &v = kv.second;
        if (!v || v->k != Jvalue::K::Obj || !v->has("dtype") || !v->has("shape") || !v->has("data_offsets")) return false;
        const Jptr &ty = v->at("dtype"), &sh = v->at("shape"), &of = v->at("data_offsets");
        if (ty->k != Jvalue::K::Str || sh->k != Jvalue::K::List || of->k != Jvalue::K::List || of->list.size() != 2) return false;
        GTensor t; t.type = 99;                          // unknown: left to zstd
        for (const auto &k : kinds) if (ty->s == k.name) t.type = k.type;
        if (sh->list.size() > 8) return false;
        for (size_t i = sh->list.size(); i-- > 0;) {
            const i64 x = sh->list[i] ? sh->list[i]->as_num() : -1; if (x < 0) return false;
            t.dims.push_back((u64)x);
        }
        const i64 from = of->list[0] ? of->list[0]->as_num() : -1, to = of->list[1] ? of->list[1]->as_num() : -1;
        if (from < 0 || to < from) return false;
        t.off = (u64)from; t.bytes = (u64)(to - from);
        if (t.bytes) ts.push_back(t);
    }
    std::sort(ts.begin(), ts.end(), [](const GTensor &a, const GTensor &b) { return a.off < b.off; });
    for (size_t k = 1; k < ts.size(); k++) if (ts[k].off < ts[k - 1].off + ts[k - 1].bytes) return false;
    while (!ts.empty() && ts.back().off >= n - data_start) ts.pop_back();
    if (!ts.empty()) ts.back().bytes = std::min<u64>(ts.back().bytes, n - data_start - ts.back().off);
    return true;
}

// --- reading whisper.cpp's ggml ------------------------------------------------------
// The format GGUF replaced, still what whisper.cpp ships its models in:
//
//   "lmgg"   eleven int32 of hyperparameters
//   int32 n_mel, n_fft, and that many float32 of mel filters
//   int32 count, and that many (uint32 length, bytes) of vocabulary
//   then, to the end of the file, per tensor:
//     int32 dimensions, name length, type;  the dimensions;  the name;  the data
//
// There is no table and no alignment: where a tensor ends is known only from
// its type and size, so a type this reader has no size for ends the walk -
// and the file is then not taken at all, rather than half understood.  The
// walk has to land exactly on the end of the block, or stop inside the last
// tensor of a block that holds only the front of a file.
bool ggml_tensors(const u8 *d, size_t n, u64 &data_start, std::vector<GTensor> &ts) {
    size_t p = 0;
    auto i32 = [&](i64 &v) { if (n - p < 4) return false; int32_t x; memcpy(&x, d + p, 4); p += 4; v = x; return true; };
    if (n < 64 || memcmp(d, "lmgg", 4)) return false;
    p = 4;
    i64 hp[11];
    for (i64 &h : hp) if (!i32(h) || h < 0 || h > (1 << 24)) return false;
    i64 n_mel, n_fft, n_vocab;
    if (!i32(n_mel) || !i32(n_fft) || n_mel < 0 || n_fft < 0 || n_mel > 4096 || n_fft > 65536) return false;
    if ((u64)n_mel * (u64)n_fft * 4 > n - p) return false;
    p += (size_t)(n_mel * n_fft * 4);
    if (!i32(n_vocab) || n_vocab < 0 || n_vocab > (1 << 22)) return false;
    for (i64 k = 0; k < n_vocab; k++) {
        i64 len; if (!i32(len) || len < 0 || len > 4096 || (u64)len > n - p) return false;
        p += (size_t)len;
    }
    // bytes per block of weights, weights per block - by llama.cpp's type ids
    static const struct { u32 type; u32 bytes, per; } sizes[] = {
        { 0, 4, 1 }, { 1, 2, 1 }, { 2, 18, 32 }, { 3, 20, 32 }, { 6, 22, 32 }, { 7, 24, 32 }, { 8, 34, 32 },
        { 10, 84, 256 }, { 11, 110, 256 }, { 12, 144, 256 }, { 13, 176, 256 }, { 14, 210, 256 }, { 15, 292, 256 } };
    data_start = 0;
    while (p < n) {
        i64 nd, name, type;
        if (!i32(nd) || !i32(name) || !i32(type) || nd < 1 || nd > 4 || name < 1 || name > 512) return false;
        GTensor t; u64 elems = 1;
        for (i64 k = 0; k < nd; k++) {
            i64 x; if (!i32(x) || x < 1) return false;
            if (elems > (UINT64_MAX >> 1) / (u64)x) return false;
            elems *= (u64)x; t.dims.push_back((u64)x);
        }
        if ((u64)name > n - p) return false;
        p += (size_t)name;
        const u32 ty = (u32)type; u64 bytes = 0;
        for (const auto &z : sizes) if (z.type == ty && elems % z.per == 0) bytes = elems / z.per * z.bytes;
        if (!bytes) return false;
        t.type = ty; t.off = p; t.bytes = std::min<u64>(bytes, n - p);
        ts.push_back(t);
        if (bytes > n - p) break;                  // the block ends inside this tensor
        p += (size_t)bytes;
    }
    return !ts.empty();
}

// Either kind of file, by what it starts with.
bool wts_tensors(const u8 *d, size_t n, u64 &data_start, std::vector<GTensor> &ts) {
    if (gguf_tensors(d, n, data_start, ts)) return true;
    ts.clear();
    if (ggml_tensors(d, n, data_start, ts)) return true;
    ts.clear();
    return st_tensors(d, n, data_start, ts);
}

// B2 and learned2: a second record size to try, see the plan.
// The p-layouts are the ones learned with two sources allowed.
struct WPart { u8 kind; u64 off, len; int w; u32 type; size_t cols, B; const WtsLayout *learned = nullptr;
               size_t B2 = 0; const WtsLayout *learned2 = nullptr; const WtsLayout *learnedp = nullptr, *learned2p = nullptr; };

// Cut a block into parts.  A GGUF file: the header, then every tensor in
// file order - floats in pieces of whole rows, quantised tensors in pieces
// of whole records, anything else to zstd.  Any other block: zstd in equal
// pieces, which is not what this codec is for but is what `--codec weights`
// on the wrong file should still survive.
void wts_plan(const u8 *d, size_t n, std::vector<WPart> &parts) {
    u64 data_start = 0; std::vector<GTensor> ts; u64 at = 0;
    auto fill = [&](u64 upto) {
        for (; at < upto; at += std::min<u64>(WTS_PART, upto - at))
            parts.push_back({ WTS_ZSTD, at, std::min<u64>(WTS_PART, upto - at), 0, 0, 0, 0, nullptr, 0, nullptr });
    };
    if (!wts_tensors(d, n, data_start, ts)) { fill(n); return; }
    fill(data_start);
    for (const GTensor &t : ts) {
        const u64 start = data_start + t.off;
        fill(start);                          // never backwards: the tensors are sorted
        u64 elems = 1; bool sane = true;
        for (u64 x : t.dims) { if (x && elems > UINT64_MAX / x) sane = false; else elems *= x; }
        const int w = t.type == 0 ? 4 : (t.type == 1 || t.type == 30) ? 2 : t.type == 28 ? 8 : 0;
        if (sane && w && elems) {
            // The tensor's own bytes; padding up to the next tensor falls to
            // fill(), and so does the odd end of a tensor the block cuts.
            const u64 bytes = std::min<u64>(elems, t.bytes / w) * w;
            if (!bytes) continue;
            const size_t cols = t.dims.size() >= 2 && t.dims[0] > 1 && t.dims[0] <= (1u << 24) ? (size_t)t.dims[0] : 0;
            const u64 rowb = cols ? (u64)cols * w : (u64)w;
            const u64 step = std::max<u64>(rowb, WTS_PART / rowb * rowb);
            for (u64 o = 0; o < bytes; o += step)
                parts.push_back({ WTS_FLOAT, start + o, std::min<u64>(step, bytes - o), w, t.type, cols, 0, nullptr, 0, nullptr });
            at = start + bytes;
            continue;
        }
        // The record size comes from the tensor itself, not from a table of
        // type ids: llama.cpp's quantised types pack 256 weights to a
        // record (the older ones 32, and eight of those are a record too),
        // so bytes / (elements / 256) is the size when it comes out whole.
        size_t B = 0;
        if (sane && t.type >= 24 && t.type <= 27) B = (size_t)1 << (t.type - 24);     // I8 .. I64
        else if (sane && elems >= 256 && elems % 256 == 0) {
            const u64 records = elems / 256, b = t.bytes / records;
            if (b >= 1 && b <= 4096 && t.bytes - b * records < 64) B = (size_t)b;
            // Cut short, the bytes no longer say the size; the type does,
            // for the two record sizes this coder knows by heart.
            else if (t.type == 13) B = 176;
            else if (t.type == 14) B = 210;
        }
        // The formats older than the K-quants pack 32 weights to a block,
        // and eight identical blocks are one "record" by the rule above.
        // Both sizes are tried on every part.  The block is the unit a
        // repeat is counted in (wts_part_pack) and gives each place eight
        // times the statistics; the record of eight lets a place lean on
        // the block next door, which MEASURED on bge-m3 Q8_0 is worth
        // 0.24 % - the scale of one block says something of its neighbour.
        size_t B2 = 0;
        if (B && B % 8 == 0 && (t.type == 2 || t.type == 3 || t.type == 6 || t.type == 7 || t.type == 8)) B2 = B / 8;
        if (B) {
            const u64 step = std::max<u64>(B, WTS_PART / B * B);
            for (u64 o = 0; o < t.bytes; o += step)
                parts.push_back({ WTS_RECORD, start + o, std::min<u64>(step, t.bytes - o), 0, t.type, 0, B, nullptr, B2, nullptr });
            at = start + t.bytes;
        }
        // No model: the bytes are picked up by the next fill().
    }
    fill(n);
}

// One part by its own model, from s: the bytes the plan gave it, or what is
// left of them once the repeats are out.
Byte wts_model_pack(const u8 *s, size_t len, const WPart &p, u8 &kind) {
    Byte o; kind = p.kind;
    if (p.kind == WTS_FLOAT) o = wts_float_pack(s, len, p.w, p.cols, (int)p.type);
    else if (p.kind == WTS_RECORD) {
        o = wts_record_pack(s, len, p.B, nullptr);
        // HZ_NO_LAYOUT is a measurement switch: places only, nothing learned.
        const bool layouts = !getenv("HZ_NO_LAYOUT");
        bool pairs = false, with = false;              // of the trial, of the winner
        // A record size may have two layouts, learned with and without
        // second sources.  Neither is always the better - MEASURED on
        // eleven quantisations of bge-m3: with pairs Q5_0 is 1.3 % smaller
        // and Q6_K 0.56 % larger, the pairs standing in the way of tables
        // the one-source places would have shared.  The part's histograms
        // say which to try; the trial against the plain model is the same.
        auto pick = [&](size_t B, const WtsLayout *one, const WtsLayout *two) -> const WtsLayout * {
            if (!layouts) return nullptr;
            const bool a = one && one->any(), b = two && two->any();
            if (!a || !b) return a ? one : b ? two : nullptr;
            double ea = 0, eb = 0;
            wts_record_pack(s, len, B, one, nullptr, &ea); wts_record_pack(s, len, B, two, nullptr, &eb);
            return eb < ea ? two : one;
        };
        if (const WtsLayout *L = pick(p.B, p.learned, p.learnedp)) {
            Byte t = wts_record_pack(s, len, p.B, L, &pairs); if (t.size() < o.size()) { o.swap(t); with = pairs; }
        }
        if (p.B2) {
            Byte t = wts_record_pack(s, len, p.B2, nullptr); if (t.size() < o.size()) { o.swap(t); with = false; }
            if (const WtsLayout *L = pick(p.B2, p.learned2, p.learned2p)) {
                Byte u = wts_record_pack(s, len, p.B2, L, &pairs); if (u.size() < o.size()) { o.swap(u); with = pairs; }
            }
        }
        if (with) kind = WTS_RECORD2;
    } else if (p.kind == WTS_ZSTD) {
        o.resize(ZSTD_compressBound(len));
        const size_t z = ZSTD_compress(o.data(), o.size(), s, len, 19);
        if (ZSTD_isError(z)) throw Error("wts: zstd failed");
        o.resize(z);
    }
    if (p.kind == WTS_RAW || o.size() >= len) { kind = WTS_RAW; o.assign(s, s + len); }
    return o;
}

// --- repeats -----------------------------------------------------------------------
// A model of probabilities has no way to say "the same as before", and some
// weights are exactly that.  MEASURED: 4.1 % of the 32-weight blocks of
// whisper large-v3-turbo Q5_0 are byte-for-byte copies of an earlier block
// of the same tensor, and 0.5 % of the first 1.5 GB of Qwen3-8B Q5_K_M is
// embedding rows that are copies of another row; on the whisper file the
// coder without this lost to plain zstd underneath a byte split, 523.2 MB
// against 516.6.  So a part is first looked through for units - a row of a
// float tensor, a record of a quantised one - that have occurred before in
// it.  Where they amount to half a percent they are taken out and listed,
// and the model codes what is left:
//
//   u32 unit   u32 repeats
//   per repeat, as varints: units since the last repeat, units back to its source
//   u8 kind of the inner part, and the inner part
//
// A source is always an earlier unit of the same part, so the decoder fills
// the part front to back with nothing to look up.
constexpr size_t WTS_UNIT_MIN = 16;        // shorter units cost more to list than to code

inline void put_varint(Byte &o, u64 v) { while (v >= 128) { o.push_back((u8)(v | 128)); v >>= 7; } o.push_back((u8)v); }

Byte wts_part_pack(const u8 *d, const WPart &p, u8 &kind) {
    const u8 *s = d + p.off;
    Byte o = wts_model_pack(s, p.len, p, kind);
    const size_t unit = p.kind == WTS_RECORD ? (p.B2 ? p.B2 : p.B) : p.kind == WTS_FLOAT && p.cols ? p.cols * (size_t)p.w : 0;
    if (unit < WTS_UNIT_MIN || p.len < 4 * unit || getenv("HZ_NO_REPEATS")) return o;
    const size_t units = p.len / unit;
    // First occurrence by hash, confirmed by the bytes.  The table is open
    // addressing over a power of two at least twice the units.
    size_t cap = 16; while (cap < units * 2) cap <<= 1;
    std::vector<u32> slot(cap, 0xFFFFFFFFu);
    Byte kept; kept.reserve(p.len); Byte list; size_t repeats = 0, since = 0;
    for (size_t i = 0; i < units; i++) {
        const u8 *u = s + i * unit;
        u64 h = 1469598103934665603ull; for (size_t k = 0; k < unit; k++) { h ^= u[k]; h *= 1099511628211ull; }
        size_t at = (size_t)(h ^ (h >> 29)) & (cap - 1); bool found = false;
        for (; slot[at] != 0xFFFFFFFFu; at = (at + 1) & (cap - 1))
            if (!memcmp(s + (size_t)slot[at] * unit, u, unit)) { found = true; break; }
        if (found) { put_varint(list, since); put_varint(list, i - slot[at]); repeats++; since = 0; }
        else { slot[at] = (u32)i; kept.insert(kept.end(), u, u + unit); since++; }
    }
    if (repeats * unit < p.len / 200) return o;
    kept.insert(kept.end(), s + units * unit, s + p.len);
    Byte w; put32(w, (u32)unit); put32(w, (u32)repeats);
    w.insert(w.end(), list.begin(), list.end());
    // What is left is no longer whole records of eight once blocks are out
    // of it: the inner model is the block's.
    WPart q = p;
    if (p.B2) { q.B = p.B2; q.learned = p.learned2; q.learnedp = p.learned2p; q.B2 = 0; q.learned2 = q.learned2p = nullptr; }
    u8 inner; const Byte body = wts_model_pack(kept.data(), kept.size(), q, inner);
    w.push_back(inner); w.insert(w.end(), body.begin(), body.end());
    if (w.size() < o.size()) { o.swap(w); kind = WTS_REPEAT; }
    return o;
}

void wts_part_unpack(u8 kind, const u8 *d, size_t n, u8 *out, size_t raw);

void wts_repeat_unpack(const u8 *d, size_t n, u8 *out, size_t raw) {
    auto bad = [] { throw Error("wts: broken repeat part"); };
    Rd r{ d, d + n }; const size_t unit = r.d(), repeats = r.d();
    if (unit < WTS_UNIT_MIN || repeats > raw / unit) bad();
    const size_t units = raw / unit;
    auto varint = [&] { u64 v = 0; for (int sh = 0;; sh += 7) { const u8 b = r.b(); if (sh > 56) bad(); v |= (u64)(b & 127) << sh; if (!(b & 128)) return v; } };
    // which unit, and how far back: checked as they are read
    std::vector<u32> where(repeats), back(repeats); u64 at = 0;
    for (size_t k = 0; k < repeats; k++) {
        const u64 skip = varint(), dist = varint();
        at += skip; if (at >= units || !dist || dist > at) bad();
        where[k] = (u32)at; back[k] = (u32)dist; at++;
    }
    const u8 inner = r.b();
    if (inner == WTS_REPEAT) bad();
    const size_t left = raw - repeats * unit;
    Byte kept(left);
    wts_part_unpack(inner, r.p, (size_t)(r.e - r.p), kept.data(), left);
    const u8 *kp = kept.data(); size_t k = 0;
    for (size_t i = 0; i < units; i++) {
        u8 *u = out + i * unit;
        if (k < repeats && where[k] == i) { memcpy(u, u - (size_t)back[k] * unit, unit); k++; }
        else { memcpy(u, kp, unit); kp += unit; }
    }
    memcpy(out + units * unit, kp, raw - units * unit);
}

void wts_part_unpack(u8 kind, const u8 *d, size_t n, u8 *out, size_t raw) {
    if (kind == WTS_RAW) { if (n != raw) throw Error("wts: a raw part has the wrong length"); if (raw) memcpy(out, d, raw); }
    else if (kind == WTS_ZSTD) { const size_t z = ZSTD_decompress(out, raw, d, n); if (ZSTD_isError(z) || z != raw) throw Error("wts: broken zstd part"); }
    else if (kind == WTS_FLOAT)  wts_float_unpack(d, n, out, raw);
    else if (kind == WTS_RECORD || kind == WTS_RECORD2) wts_record_unpack(d, n, out, raw, kind == WTS_RECORD2);
    else if (kind == WTS_REPEAT) wts_repeat_unpack(d, n, out, raw);
    else throw Error("wts: unknown part kind");
}

// Parts are independent, so they are the unit of parallelism in both
// directions.  Nothing a thread count could change reaches the stream: the
// cut is a function of the block alone.
void wts_parallel(size_t count, int threads, const std::function<void(size_t)> &fn) {
    const int t = std::max(1, std::min<int>((int)std::min<size_t>(count, 1024),
        threads > 0 ? threads : (int)std::max(1u, std::thread::hardware_concurrency())));
    std::atomic<size_t> next{0}; std::mutex m; std::string err;
    auto run = [&] {
        for (;;) {
            const size_t i = next.fetch_add(1); if (i >= count) return;
            try { fn(i); }
            catch (const std::exception &e) { std::lock_guard<std::mutex> l(m); if (err.empty()) err = e.what(); next.store(count); return; }
        }
    };
    std::vector<std::thread> pool;
    for (int i = 1; i < t; i++) pool.emplace_back(run);
    run();
    for (auto &th : pool) th.join();
    if (!err.empty()) throw Error(err);
}

// One layout per kind of record in the block, learned from records spread
// evenly over every part of that kind.  The sample is laid out by place, so
// that the counting loops read two straight columns.
typedef std::map<std::pair<u32, size_t>, WtsLayout> WtsLearned;      // by (type, record size)
constexpr u32 WTS_PAIRS = 0x80000000u;      // on the type: the layout learned with second sources

void wts_learn_all(const u8 *d, std::vector<WPart> &parts, int threads, WtsLearned &out) {
    if (wts_quick || getenv("HZ_NO_LEARN")) return;
    // every (type, record size) some part will try, with the bytes it has to learn from
    std::map<std::pair<u32, size_t>, u64> bytes;
    for (const WPart &p : parts) if (p.kind == WTS_RECORD)
        for (size_t B : { p.B, p.B2 }) if (B >= 2 && B <= WTS_LEARN_B) bytes[{ p.type, B }] += p.len;
    for (const auto &kv : bytes) {
        const u32 type = kv.first.first; const size_t B = kv.first.second;
        // Too few records to learn from: said before the parts are walked,
        // because a file may claim a million tensor types of one record
        // each, and a walk per type is then a million walks.
        if (kv.second / B < 1024) continue;
        auto mine = [&](const WPart &p) { return p.kind == WTS_RECORD && p.type == type && (p.B == B || p.B2 == B); };
        u64 R = 0, most = 0;
        for (const WPart &p : parts) if (mine(p)) { R += p.len / B; most = std::max(most, p.len / B); }
        const size_t N = (size_t)std::min<u64>(R, WTS_SAMPLE);
        if (N < 1024) continue;
        Byte col(N * B); size_t got = 0; u64 seen = 0;
        for (const WPart &p : parts) if (mine(p)) {
            const u64 here = p.len / B;
            // record number r of the kind is taken when it is the first to reach got * R / N
            for (; got < N; got++) {
                const u64 r = (u64)got * R / N; if (r >= seen + here) break;
                const u8 *rec = d + p.off + (r - seen) * B;
                for (size_t k = 0; k < B; k++) col[k * N + got] = rec[k];
            }
            seen += here;
        }
        // The layout is sized for the largest part of the kind; a smaller
        // one strikes what it cannot afford, see wts_record_pack.
        const std::vector<WtsEdge> edges = wts_learn_edges(col.data(), got, B, threads);
        const double scale = (double)most / (double)got;
        out[kv.first] = wts_learn_layout(col.data(), got, B, scale, threads, edges, false);
        // And once more with second sources allowed, kept if it has any.
        // HZ_NO_PAIRS is a measurement switch.
        bool paired = false; for (const WtsEdge &e : edges) paired = paired || e.mask2;
        if (paired && !getenv("HZ_NO_PAIRS")) {
            WtsLayout two = wts_learn_layout(col.data(), got, B, scale, threads, edges, true);
            bool any = false; for (u16 x : two.src2) any = any || x != WTS_NOSRC;
            if (any) out[{ type | WTS_PAIRS, B }] = std::move(two);
        }
    }
    for (WPart &p : parts) if (p.kind == WTS_RECORD) {
        auto find = [&](u32 type, size_t B) { auto it = out.find({ type, B }); return it == out.end() ? nullptr : &it->second; };
        p.learned = find(p.type, p.B); p.learnedp = find(p.type | WTS_PAIRS, p.B);
        if (p.B2) { p.learned2 = find(p.type, p.B2); p.learned2p = find(p.type | WTS_PAIRS, p.B2); }
    }
}

}  // namespace

void wts_set_quick(bool quick) { wts_quick = quick; }

bool wts_wants(const u8 *d, size_t n) {
    u64 data_start = 0; std::vector<GTensor> ts;
    return wts_tensors(d, n, data_start, ts) && !ts.empty();
}

//   "WTSP1"  version  0  0   u64 raw length   u32 part count
//   per part: u8 kind, u64 raw length, u64 packed length, 16 bytes of sum
//   the parts
//
// The sum is the BLAKE2b-128 of the part's raw bytes.  It is there for the
// file that is too large to check any other way in reasonable time: the
// archive's own checksum is one BLAKE2b over the whole file, which is one
// thread at half a gigabyte a second, and MEASURED on the 5.85 GB of
// Qwen3-8B that was 10.9 s of an unpack whose decoding took 5.9.  Sixteen
// megabytes at a time the same function runs on every core at once.  Every
// byte that leaves the decoder is still covered by a 128-bit sum; what is
// no longer recomputed on that path is the one sum over all of them (see
// unpack in archive.cpp, and HZ_SUM_WHOLE there).
//
// Version 1 had no sums and is still read.
namespace {
Byte wts_head(u64 n, const std::vector<WPart> &parts, const Byte &kinds, const std::vector<u64> &lens, const Byte &sums) {
    Byte out; out.reserve(WTS_HDR + parts.size() * WTS_ROW);
    out.insert(out.end(), WTS_MAGIC, WTS_MAGIC + 5);
    out.push_back(WTS_VER); out.push_back(0); out.push_back(0);
    put64(out, n); put32(out, (u32)parts.size());
    for (size_t i = 0; i < parts.size(); i++) {
        out.push_back(kinds[i]); put64(out, parts[i].len); put64(out, lens[i]);
        out.insert(out.end(), sums.begin() + (long)(i * 16), sums.begin() + (long)(i * 16 + 16));
    }
    return out;
}

struct WRow { u8 kind; u64 raw, off, len, at; const u8 *sum; };

// The part table, checked against the container and the block before a
// byte of any part is believed.
u64 wts_rows(const u8 *d, size_t n, u64 raw_len, std::vector<WRow> &rows) {
    if (n < WTS_HDR || memcmp(d, WTS_MAGIC, 5)) throw Error("wts: broken container");
    if (d[5] != 1 && d[5] != WTS_VER) throw Error("wts: unknown container version");
    if (d[6] || d[7]) throw Error("wts: unknown container flags");
    const size_t row = d[5] == 1 ? WTS_ROW1 : WTS_ROW;
    u64 raw; u32 np; memcpy(&raw, d + 8, 8); memcpy(&np, d + 16, 4);
    if (raw_len && raw != raw_len) throw Error("wts: length disagrees with the register");
    if ((u64)np > (n - WTS_HDR) / row) throw Error("wts: implausible part table");
    rows.resize(np);
    u64 pos = WTS_HDR + (u64)np * row, at = 0;
    for (u32 i = 0; i < np; i++) {
        const u8 *r = d + WTS_HDR + (size_t)i * row; WRow &w = rows[i];
        w.kind = r[0]; memcpy(&w.raw, r + 1, 8); memcpy(&w.len, r + 9, 8);
        w.sum = d[5] == 1 ? nullptr : r + 17;
        if (w.len > n - pos) throw Error("wts: part lengths overrun the container");
        if (w.raw > raw - at) throw Error("wts: part lengths overrun the block");
        // No part of this coder shrinks its input by more than a few
        // thousand to one; a claim beyond that is an allocation attack.
        if (w.raw > 64 && w.raw / 4096 > w.len + 64 && w.kind != WTS_ZSTD) throw Error("wts: implausible part");
        // Nor does the packer cut a part larger than one row of 2^24
        // doubles; the reader allocates by this number, and a streamed
        // unpack is only bounded if it is.
        if (w.raw > WTS_PART_MAX) throw Error("wts: implausible part");
        w.off = pos; w.at = at; pos += w.len; at += w.raw;
    }
    if (pos != n || at != raw) throw Error("wts: lengths do not match the container");
    return raw;
}

// One part out, and held against its sum when the caller asks: the caller
// that checks the whole file afterwards does not need both.
void wts_row_unpack(const u8 *d, const WRow &w, u8 *out, bool check) {
    wts_part_unpack(w.kind, d + w.off, (size_t)w.len, out, (size_t)w.raw);
    if (check && w.sum) {
        u8 h[16]; blake2b128(out, (size_t)w.raw, h);
        if (memcmp(h, w.sum, 16)) throw Error("wts: a part does not match its sum");
    }
}
}  // namespace

// Whether a container's parts carry sums, so that unpacking it with the
// check on leaves nothing unchecked.
bool wts_has_sums(const u8 *d, size_t n) { return n >= WTS_HDR && !memcmp(d, WTS_MAGIC, 5) && d[5] >= 2; }

Byte wts_compress(const u8 *d, size_t n, int threads) {
    std::vector<WPart> parts; wts_plan(d, n, parts);
    WtsLearned learned; wts_learn_all(d, parts, threads, learned);
    std::vector<Byte> packed(parts.size()); Byte kinds(parts.size()), sums(parts.size() * 16);
    wts_parallel(parts.size(), threads, [&](size_t i) {
        packed[i] = wts_part_pack(d, parts[i], kinds[i]);
        blake2b128(d + parts[i].off, (size_t)parts[i].len, &sums[i * 16]);
    });
    std::vector<u64> lens(parts.size());
    u64 total = WTS_HDR + (u64)parts.size() * WTS_ROW;
    for (size_t i = 0; i < parts.size(); i++) { lens[i] = packed[i].size(); total += lens[i]; }
    // HZ_WTS_STAT=1 prints what each tensor type came to: the measurement a
    // new layout is judged by.
    if (getenv("HZ_WTS_STAT")) {
        std::map<std::pair<int, u32>, std::pair<u64, u64>> sum;
        for (size_t i = 0; i < parts.size(); i++) {
            auto &e = sum[{ parts[i].kind, parts[i].type }]; e.first += parts[i].len; e.second += lens[i];
        }
        for (const auto &kv : sum)
            fprintf(stderr, "  wts kind %d type %2u  %12llu -> %12llu  %.4f\n", kv.first.first, kv.first.second,
                    (unsigned long long)kv.second.first, (unsigned long long)kv.second.second,
                    kv.second.first ? (double)kv.second.second / kv.second.first : 0.0);
    }
    Byte out = wts_head(n, parts, kinds, lens, sums); out.reserve(total);
    for (Byte &p : packed) { out.insert(out.end(), p.begin(), p.end()); Byte().swap(p); }
    return out;
}

// The same container written straight to a file, a window of parts at a
// time, for a block that is larger than the memory it is packed in.  The
// part table goes first in the container and is known last, so its place is
// held and filled in at the end: the file must be one that can seek.
u64 wts_compress_to(const u8 *d, size_t n, int threads, FILE *out, const std::string &what) {
    std::vector<WPart> parts; wts_plan(d, n, parts);
    WtsLearned learned; wts_learn_all(d, parts, threads, learned);
    const size_t np = parts.size();
    Byte kinds(np), sums(np * 16); std::vector<u64> lens(np);
    const off_t start = ftello(out);
    if (start < 0) throw Error(what + ": cannot seek");
    const Byte blank(WTS_HDR + np * WTS_ROW);
    write_checked(out, blank.data(), blank.size(), what);
    u64 total = blank.size();
    // A window is as many parts as come to a full part for every thread,
    // not a part for every thread: a file of many small tensors (whisper's
    // have a bias between every two matrices) would otherwise give most
    // threads nothing to do.  The memory held is the same at most.
    const u64 room = (u64)std::max(1, threads) * WTS_PART;
    for (size_t base = 0, cnt; base < np; base += cnt) {
        u64 held = 0;
        for (cnt = 0; base + cnt < np && (!cnt || held + parts[base + cnt].len <= room); cnt++) held += parts[base + cnt].len;
        std::vector<Byte> packed(cnt);
        wts_parallel(cnt, threads, [&](size_t i) {
            packed[i] = wts_part_pack(d, parts[base + i], kinds[base + i]);
            blake2b128(d + parts[base + i].off, (size_t)parts[base + i].len, &sums[(base + i) * 16]);
        });
        for (size_t i = 0; i < cnt; i++) {
            write_checked(out, packed[i].data(), packed[i].size(), what);
            lens[base + i] = packed[i].size(); total += packed[i].size();
        }
    }
    const Byte head = wts_head(n, parts, kinds, lens, sums);
    if (fseeko(out, start, SEEK_SET) != 0) throw Error(what + ": cannot seek");
    write_checked(out, head.data(), head.size(), what);
    if (fseeko(out, 0, SEEK_END) != 0) throw Error(what + ": cannot seek");
    return total;
}

Byte wts_decompress(const u8 *d, size_t n, u64 raw_len, int threads) {
    std::vector<WRow> rows;
    const u64 raw = wts_rows(d, n, raw_len, rows);
    Byte out(raw);
    // No part sums here: a block unpacked into memory is checked file by
    // file as it is written, and once is enough.
    wts_parallel(rows.size(), threads, [&](size_t i) { wts_row_unpack(d, rows[i], out.data() + rows[i].at, false); });
    return out;
}

// Unpacking a window of parts at a time and handing the bytes on in order:
// what a block larger than memory is written and checksummed from.
void wts_decompress_to(const u8 *d, size_t n, u64 raw_len, int threads, bool check,
                       const std::function<void(const u8 *, size_t)> &sink) {
    std::vector<WRow> rows;
    wts_rows(d, n, raw_len, rows);
    // Two buffers: while one window is being handed on - written and
    // summed, which waits on the disk - the next is already being decoded
    // into the other.  The sink still sees the bytes in order, one call at
    // a time.
    // A window is measured in bytes, as when packing: see wts_compress_to.
    const u64 room = (u64)std::max(1, threads) * WTS_PART;
    Byte buf[2]; std::thread out; std::exception_ptr failed; int turn = 0;
    // HZ_TIMING=1: how long the windows took to decode and to hand on.
    const bool timing = getenv("HZ_TIMING") != nullptr; double t_dec = 0, t_out = 0;
    auto now = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    auto settle = [&] { if (out.joinable()) out.join(); if (failed) std::rethrow_exception(failed); };
    try {
        for (size_t base = 0, cnt; base < rows.size(); base += cnt, turn ^= 1) {
            u64 held = 0;
            for (cnt = 0; base + cnt < rows.size() && (!cnt || held + rows[base + cnt].raw <= room); cnt++) held += rows[base + cnt].raw;
            const u64 from = rows[base].at, upto = rows[base + cnt - 1].at + rows[base + cnt - 1].raw;
            Byte &b = buf[turn];
            b.resize((size_t)(upto - from));
            const double t0 = now();
            wts_parallel(cnt, threads, [&](size_t i) {
                const WRow &w = rows[base + i];
                wts_row_unpack(d, w, b.data() + (w.at - from), check);
            });
            t_dec += now() - t0;
            settle();
            out = std::thread([&sink, &failed, &b, &t_out, &now] {
                const double t1 = now();
                try { sink(b.data(), b.size()); } catch (...) { failed = std::current_exception(); }
                t_out += now() - t1;
            });
        }
        settle();
        if (timing) fprintf(stderr, "  timing stream   decode %.3f s, write and sum %.3f s\n", t_dec, t_out);
    } catch (...) { if (out.joinable()) out.join(); throw; }
}

}  // namespace hz
