// SPDX-License-Identifier: GPL-2.0-only
// Block codecs for nvz: zstd, xz (liblzma), nvcm and nvcm-p wrappers, plus
// the sampling probe that picks a codec per block.

#include "codec.hpp"
#include "worker.hpp"
#include "os.hpp"
#include <condition_variable>
#include <future>
#include <thread>
#include <atomic>
#include <functional>
#include <zstd.h>
#include <lzma.h>
#include "../fl2/fast-lzma2.h"
#include <cstring>
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace hz {
namespace {

// --- zstd -------------------------------------------------------------------
// The window log decides the result: zstd -19 with the default window gave
// 365 MiB on the archive corpus vs 261 MiB with --long=27. Parameters match
// the Python implementation's command lines exactly.
struct Zparam { int level; int window_log; };
Zparam zparam(const std::string &k) {
    if (k == "zstd3")  return {3, 0};
    // zstd3L: level 3 with long-distance matching (window 2^27 = 128 MiB),
    // for the cheap step of the two-step rule (archive.cpp). A one-megabyte
    // window cannot detect tens-of-percent redundancy when, as on
    // archives-of-archives, it sits hundreds of megabytes apart. Measured
    // on the archive corpus (410 833 681 bytes):
    //
    //     zstd -3                400 328 735 bytes   (2.6 %)     721 ms
    //     zstd -3 --long=27      297 348 678 bytes  (27.6 %)     725 ms
    //     zstd -19 --long=27     274 067 642 bytes  (33.3 %)   48 325 ms
    //
    // The window is free, the level is expensive. With plain zstd -3 the
    // escalation never fired: 271 MB archive instead of 248.
    if (k == "zstd3L") return {3, 27};
    if (k == "zstd19") return {19, 27};
    return {22, 31};                       // zstd22
}

Byte zstd_compress(const std::string &k, const u8 *d, size_t n, int threads) {
    Zparam p = zparam(k);
    ZSTD_CCtx *c = ZSTD_createCCtx();
    if (!c) throw Error("zstd: out of memory");
    ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, p.level);
    if (p.window_log) {
        ZSTD_CCtx_setParameter(c, ZSTD_c_enableLongDistanceMatching, 1);
        ZSTD_CCtx_setParameter(c, ZSTD_c_windowLog, p.window_log);
    }
    if (threads > 1) ZSTD_CCtx_setParameter(c, ZSTD_c_nbWorkers, threads);
    Byte out(ZSTD_compressBound(n));
    size_t r = ZSTD_compress2(c, out.data(), out.size(), d, n);
    ZSTD_freeCCtx(c);
    if (ZSTD_isError(r)) throw Error(std::string("zstd: ") + ZSTD_getErrorName(r));
    out.resize(r);
    return out;
}

Byte zstd_decompress(const u8 *d, size_t n, u64 raw_len) {
    ZSTD_DCtx *c = ZSTD_createDCtx();
    if (!c) throw Error("zstd: out of memory");
    // Archives packed with --long=31 carry a 2 GiB window. Without this the
    // decoder refuses with "Frame requires too much memory".
    ZSTD_DCtx_setParameter(c, ZSTD_d_windowLogMax, 31);
    u64 expect = raw_len;
    if (!expect) {
        unsigned long long g = ZSTD_getFrameContentSize(d, n);
        expect = (g == ZSTD_CONTENTSIZE_UNKNOWN || g == ZSTD_CONTENTSIZE_ERROR)
                 ? (u64)n * 8 + (1u << 20) : (u64)g;
    }
    Byte out(expect);
    size_t r = ZSTD_decompressDCtx(c, out.data(), out.size(), d, n);
    ZSTD_freeDCtx(c);
    if (ZSTD_isError(r)) throw Error(std::string("zstd: ") + ZSTD_getErrorName(r));
    out.resize(r);
    return out;
}

// --- xz ---------------------------------------------------------------------
// The dictionary must cover the block. Preset 9e fixes a 64 MiB dictionary
// while nvz blocks are larger: 192 MiB for ordinary classes, the whole
// corpus for opaque ones. LZMA cannot see a repeat further back than the
// dictionary, and long-range repeats are exactly what the similarity sort
// and the deduplication create. Measured on 120 MiB from the archive
// corpus:
//
//     64 MiB dictionary (preset 9e)     98 700 988 bytes    83 s
//     dictionary covering the input     96 559 784 bytes    73 s
//
// 2.17 % smaller and 12 % faster: a found match is cheaper than a continued
// search. This also closed the whole gap to 7-Zip's solid 512 MiB form
// (report section 3.6).
//
// Two constraints. First: lzma_stream_encoder_mt with block_size = 0 splits
// the input into independent pieces of roughly three dictionaries each, and
// independent pieces cannot match each other, which takes back what the
// dictionary gave. It is used only when the block exceeds the dictionary
// cap, where the split happens anyway.
//
// Second: memory. The encoder needs roughly ten times the dictionary, so
// four parallel blocks with 512 MiB dictionaries would need twenty
// gigabytes. The need is queried from liblzma and drawn from a gate
// budgeted from the machine's free memory. A lone request always passes,
// so the gate cannot deadlock.
//
// The floor is what the block needs, not preset 9e's 64 MiB: a dictionary
// larger than the block costs memory without being usable, and memory
// decides how many blocks compress at once. A 32 MiB block given a 64 MiB
// dictionary tied up 700 MB instead of 370 and halved the parallelism on a
// machine short of free memory.
constexpr u64 DICT_FLOOR = 4ull << 20;
constexpr u64 DICT_CAP   = 512ull << 20;

u64 mem_needed(u64 dict) {
    lzma_options_lzma o;
    if (lzma_lzma_preset(&o, 9 | LZMA_PRESET_EXTREME)) return dict * 11;
    o.dict_size = (u32)dict;
    lzma_filter f[2] = {{LZMA_FILTER_LZMA2, &o}, {LZMA_VLI_UNKNOWN, nullptr}};
    u64 b = lzma_raw_encoder_memusage(f);
    return b == UINT64_MAX ? dict * 11 : b;
}

// Cover the block, but not at the price of parallelism. On the PNG corpus,
// nine 192 MiB blocks each got a 256 MiB dictionary; at ~10x dictionary per
// encoder only one at a time fit through the memory gate, and pack time
// went from 268 to 841 seconds for an archive 0.06 % smaller. Shrink the
// dictionary until it fits the budget divided by the expected concurrent
// encoders, but never below the floor.
u32 dict_for(size_t n, int concurrent, u64 budget) {
    u64 d = DICT_FLOOR;
    while (d < (u64)n && d < DICT_CAP) d <<= 1;
    const u64 per = std::max<u64>(1, (u64)std::max(1, concurrent));
    while (d > DICT_FLOOR && mem_needed(d) * per > budget) d >>= 1;
    return (u32)std::min(d, DICT_CAP);
}

class MemoryGate {
    u64 budget, used = 0;
    std::mutex m;
    std::condition_variable cv;
public:
    explicit MemoryGate(u64 b) : budget(b) {}
    void resize(u64 b) { { std::lock_guard<std::mutex> l(m); budget = b; } cv.notify_all(); }
    void take(u64 n) {
        std::unique_lock<std::mutex> l(m);
        cv.wait(l, [&] { return used == 0 || used + n <= budget; });
        used += n;
    }
    u64 size() { std::lock_guard<std::mutex> l(m); return budget; }
    void release(u64 n) {
        { std::lock_guard<std::mutex> l(m); used -= n; }
        cv.notify_all();
    }
};

struct Hold {                             // a gate opens even on an exception
    MemoryGate &g; u64 n;
    Hold(MemoryGate &gate, u64 need) : g(gate), n(need) { g.take(n); }
    ~Hold() { g.release(n); }
};

u64 free_memory() { return os::free_memory(); }

// Budget all of free memory, not half: compression memory is transient, and
// half the budget made the PNG corpus compress two blocks at a time instead
// of four. The gate still caps total use at what the machine has. Known
// trade-off (report section 8): dictionary sizes — and with them ratio and
// pack time — depend on free memory at start-up; measure on an unloaded
// machine.
const u64 xz_budget = std::max<u64>(1ull << 30, free_memory());
MemoryGate xz_gate(xz_budget);

// pb (position bits) is LZMA's assumption about the data's word length:
// preset 9e sets pb = 2, i.e. position modulo four carries information,
// which holds for 32-bit numbers and machine code. Entropy-coded data —
// archives of archives, film, compressed streams — has no such alignment,
// and pb = 0 is better there. Measured on 120 MiB of archive data with a
// covering dictionary:
//
//     pb = 2 (preset 9e)   96 559 784 bytes
//     pb = 0               96 433 036 bytes     -0.13 %
//
// Unlike dictionary size this is a local property and shows in a sample, so
// the sample decides it (xz_variant). The stream carries its own filter
// parameters, so the decoder never needs to know which variant was chosen:
// archives from before and after this change decode through the same code.
// --- the x86 filter ---------------------------------------------------------
// Machine code calls its functions by distance: the same target is a
// different four bytes at every call site.  The BCJ filter of xz rewrites
// the operand of E8 and E9 (CALL, JMP) to the absolute address, so that
// calls to one function become one repeated string.  MEASURED with xz at
// one setting, without the filter and with it:
//
//   400 programs of /usr/bin as a tar, 419 MiB    99 795 664    95 817 572   -4.0 %
//   ooffice (Silesia), a 32-bit DLL                2 426 816     2 083 996  -14.1 %
//   mozilla (Silesia), a tar of mixed files       13 374 160    13 496 224   +0.9 %
//   libLLVM, the first 50 MB                       5 312 372     5 368 188   +1.1 %
//
// It helps where the block is code and costs a percent where it is not, so
// the sample decides (x86_pays).  The .xz container names its filters, which
// is why this is not a new format: liblzma undoes the filter on the way
// out, in every hz that reads xz, and the codec name only has to begin
// with "xz9e" for them to try.
//
// The encoder below is the filter's own algorithm, written for one buffer.
// Nothing rests on its being transcribed right: a block packed with it is
// decoded once by liblzma before it is kept (xz_compress).
void x86_encode(u8 *b, size_t n) {
    static const bool allowed[8] = {true, true, true, false, true, false, false, false};
    static const u32 bit_of[8] = {0, 1, 2, 2, 3, 3, 3, 3};
    auto edge = [](u8 c) { return c == 0x00 || c == 0xFF; };
    if (n < 5) return;
    u32 mask = 0, prev = (u32)-5;
    for (size_t i = 0; i <= n - 5;) {
        if (b[i] != 0xE8 && b[i] != 0xE9) { i++; continue; }
        const u32 off = (u32)i - prev;
        prev = (u32)i;
        if (off > 5) mask = 0;
        else for (u32 k = 0; k < off; k++) mask = (mask & 0x77) << 1;
        u8 top = b[i + 4];
        if (edge(top) && allowed[(mask >> 1) & 7] && (mask >> 1) < 0x10) {
            u32 src = (u32)top << 24 | (u32)b[i + 3] << 16 | (u32)b[i + 2] << 8 | b[i + 1], dest;
            for (;;) {
                dest = src + ((u32)i + 5);
                if (mask == 0) break;
                const u32 k = bit_of[mask >> 1];
                if (!edge((u8)(dest >> (24 - k * 8)))) break;
                src = dest ^ ((1u << (32 - k * 8)) - 1);
            }
            b[i + 4] = (u8)~(((dest >> 24) & 1) - 1);
            b[i + 3] = (u8)(dest >> 16);
            b[i + 2] = (u8)(dest >> 8);
            b[i + 1] = (u8)dest;
            i += 5;
            mask = 0;
        } else {
            i++;
            mask |= 1;
            if (edge(top)) mask |= 0x10;
        }
    }
}


// Is this code?  zstd -3 over the sample both ways answers in milliseconds.
// It sees less of the gain than LZMA does (1.3 % where xz went on to find
// 3.5 on the whole block), so half a percent is enough to ask xz itself.
bool x86_pays(const u8 *d, size_t n) {
    if (n < (64u << 10)) return false;
    Byte f(d, d + n);
    x86_encode(f.data(), n);
    const size_t plain = zstd_compress("zstd3", d, n, 1).size();
    const size_t with = zstd_compress("zstd3", f.data(), n, 1).size();
    return (double)with < (double)plain * 0.995;
}

Byte xz_slow(const u8 *d, size_t n, int threads, u32 pb, int concurrent = 1, bool x86 = false) {
    lzma_options_lzma opt;
    if (lzma_lzma_preset(&opt, 9 | LZMA_PRESET_EXTREME))
        throw Error("xz: could not load the preset");
    opt.dict_size = dict_for(n, concurrent, xz_budget);
    opt.pb = pb;
    lzma_filter chain[3] = {{LZMA_FILTER_X86, nullptr}, {LZMA_FILTER_LZMA2, &opt}, {LZMA_VLI_UNKNOWN, nullptr}};
    lzma_filter *filter = chain + (x86 ? 0 : 1);
    const bool covers = (u64)opt.dict_size >= (u64)n;

    lzma_stream s = LZMA_STREAM_INIT;
    lzma_ret r;
    lzma_mt mt{};
    u64 need;
    if (!covers && threads > 1) {
        mt.threads = (uint32_t)threads;
        mt.filters = filter;
        mt.check = LZMA_CHECK_CRC64;
        mt.block_size = 0;
        mt.timeout = 0;
        need = lzma_stream_encoder_mt_memusage(&mt);
    } else {
        need = lzma_raw_encoder_memusage(filter);
    }
    if (need == UINT64_MAX) need = (u64)opt.dict_size * 11;   // liblzma does not know: estimate
    Hold memory(xz_gate, need);

    r = (!covers && threads > 1) ? lzma_stream_encoder_mt(&s, &mt)
                                 : lzma_stream_encoder(&s, filter, LZMA_CHECK_CRC64);
    if (r != LZMA_OK) throw Error("xz: could not start the encoder");
    Byte out(n / 2 + (1u << 16));
    s.next_in = d; s.avail_in = n;
    s.next_out = out.data(); s.avail_out = out.size();
    for (;;) {
        r = lzma_code(&s, LZMA_FINISH);
        if (r == LZMA_STREAM_END) break;
        if (r == LZMA_OK && s.avail_out == 0) {
            size_t used = out.size() - s.avail_out;
            out.resize(out.size() * 2);
            s.next_out = out.data() + used;
            s.avail_out = out.size() - used;
            continue;
        }
        if (r != LZMA_OK) { lzma_end(&s); throw Error("xz: encoding failed"); }
    }
    out.resize(out.size() - s.avail_out);
    lzma_end(&s);
    return out;
}

// --- xz, the fast encoder ---------------------------------------------------
// liblzma's encoder finds its matches with a binary tree walked by one
// thread, and that walk is the whole of xz -9e's pack time.  Fast LZMA2
// (Conor McCarthy, vendored in src/fl2) builds the match table with a radix
// sort that every core takes part in, and then writes plain LZMA2.  MEASURED
// with eight threads and a dictionary covering the input, against xz -9e
// with the same dictionary:
//
//                        xz -9e                 Fast LZMA2
//   enwik8, 95 MiB       24 766 756   139 s     25 077 081   10 s   +1.25 %
//   source tar, 72 MiB    9 671 372    75 s      9 787 335    9 s   +1.20 %
//   mozilla, 49 MiB      13 376 240    40 s     13 395 410    4 s   +0.14 %
//   dickens, 10 MiB       2 831 212    12 s      2 868 480    1 s   +1.32 %
//   x-ray, 8 MiB          4 491 264     6 s      4 460 538    1 s   -0.68 %
//
// A percent for a tenth of the time is the trade mode `normal` exists to
// make; `smal` and `ultra` run both encoders and keep the smaller stream,
// which costs them a tenth more and wins where the radix table saw further
// (the x-ray row).
//
// The format does not change.  What Fast LZMA2 writes is a raw LZMA2
// stream; xz_fast() puts the .xz container around it by hand - stream
// header, one block header, the CRC64 of the input, index, footer - so the
// block is an ordinary .xz stream, named "xz9e" as before, and every hz
// that reads xz reads it, the Python tool included.
//
// Its dictionary is also the piece its match finder indexes at once: input
// beyond one dictionary is matched against only an overlap of the piece
// before.  So the dictionary covers the block whenever memory lets it,
// exactly as above; the radix table is four or five bytes a position, about
// half of what liblzma's tree needs.
constexpr size_t XZ_FAST_FROM = 4u << 20;    // below this liblzma is done in seconds, and smaller

u64 fl2_needed(u64 dict) { return dict * 6 + (64ull << 20); }

u32 fl2_dict(size_t n, int concurrent, u64 budget) {
    u64 d = 1ull << FL2_DICTLOG_MIN;
    while (d < (u64)n && d < DICT_CAP) d <<= 1;
    const u64 per = (u64)std::max(1, concurrent);
    while (d > DICT_FLOOR && fl2_needed(d) * per > budget) d >>= 1;
    return (u32)d;
}

Byte xz_fast(const u8 *d, size_t n, int threads, u32 pb, int concurrent = 1, bool x86 = false) {
    const u32 dict = fl2_dict(n, concurrent, xz_budget);
    Hold memory(xz_gate, fl2_needed(std::min<u64>(dict, n)));

    lzma_options_lzma opt;
    if (lzma_lzma_preset(&opt, 9 | LZMA_PRESET_EXTREME))
        throw Error("xz: could not load the preset");
    opt.dict_size = dict;
    opt.pb = pb;
    lzma_filter chain[3] = {{LZMA_FILTER_X86, nullptr}, {LZMA_FILTER_LZMA2, &opt}, {LZMA_VLI_UNKNOWN, nullptr}};
    lzma_filter *filter = chain + (x86 ? 0 : 1);
    // The filter is ours to apply: Fast LZMA2 has none, and the container
    // only says which one the reader is to undo.
    Byte filtered;
    const u8 *in = d;
    if (x86) { filtered.assign(d, d + n); x86_encode(filtered.data(), n); in = filtered.data(); }
    // The block header leaves the compressed size out, so its own size is
    // known before a byte is compressed and the stream is written in place.
    lzma_block blk{};
    blk.version = 0;
    blk.check = LZMA_CHECK_CRC64;
    blk.filters = filter;
    blk.compressed_size = LZMA_VLI_UNKNOWN;
    blk.uncompressed_size = n;
    lzma_stream_flags flags{};
    flags.version = 0;
    flags.check = LZMA_CHECK_CRC64;
    if (lzma_block_header_size(&blk) != LZMA_OK) throw Error("xz: could not size the block header");
    const size_t head = LZMA_STREAM_HEADER_SIZE + blk.header_size;
    const size_t bound = FL2_compressBound(n);
    Byte out(head + bound + 4 + 8 + 64 + LZMA_STREAM_HEADER_SIZE);
    if (lzma_stream_header_encode(&flags, out.data()) != LZMA_OK
        || lzma_block_header_encode(&blk, out.data() + LZMA_STREAM_HEADER_SIZE) != LZMA_OK)
        throw Error("xz: could not write the block header");

    FL2_CCtx *cx = FL2_createCCtxMt((unsigned)std::max(1, threads));
    if (!cx) throw Error("xz: out of memory");
    size_t e = 0, body = 0;
    auto set = [&](FL2_cParameter p, size_t v) { if (!FL2_isError(e)) e = FL2_CCtx_setParameter(cx, p, v); };
    set(FL2_p_highCompression, 1);
    set(FL2_p_compressionLevel, 10);
    set(FL2_p_dictionarySize, dict);
    // Past the top level: every search as deep as it goes.  On this data it
    // costs no time that can be measured and gives 0.06 to 0.1 %.
    set(FL2_p_searchDepth, FL2_SEARCH_DEPTH_MAX);
    set(FL2_p_fastLength, FL2_FASTLENGTH_MAX);
    set(FL2_p_hybridChainLog, FL2_CHAINLOG_MAX);
    set(FL2_p_hybridCycles, FL2_HYBRIDCYCLES_MAX);
    set(FL2_p_bufferResize, FL2_BUFFER_RESIZE_MAX);
    set(FL2_p_divideAndConquer, 0);
    set(FL2_p_posBits, pb);
    set(FL2_p_doXXHash, 0);              // the container carries a CRC64 instead
    set(FL2_p_omitProperties, 1);        // and the dictionary size, in the block header
    if (!FL2_isError(e)) e = body = FL2_compressCCtx(cx, out.data() + head, bound, in, n, 0);
    FL2_freeCCtx(cx);
    Byte().swap(filtered);
    if (FL2_isError(e)) throw Error(std::string("xz: ") + FL2_getErrorName(e));

    size_t at = head + body;
    while (at & 3) out[at++] = 0;        // block padding
    const u64 crc = lzma_crc64(d, n, 0);
    for (int i = 0; i < 8; i++) out[at++] = (u8)(crc >> (8 * i));

    blk.compressed_size = body;
    lzma_index *index = lzma_index_init(nullptr);
    bool ok = index && lzma_index_append(index, nullptr, lzma_block_unpadded_size(&blk), n) == LZMA_OK
              && lzma_index_buffer_encode(index, out.data(), &at, out.size() - LZMA_STREAM_HEADER_SIZE) == LZMA_OK;
    if (ok) {
        flags.backward_size = lzma_index_size(index);
        ok = lzma_stream_footer_encode(&flags, out.data() + at) == LZMA_OK;
    }
    lzma_index_end(index, nullptr);
    if (!ok) throw Error("xz: could not write the index");
    out.resize(at + LZMA_STREAM_HEADER_SIZE);
    return out;
}

// Which encoder writes the xz blocks: set once per pack, from the mode.
enum { XZ_SLOW, XZ_FAST, XZ_BOTH };
std::atomic<int> xz_engine{XZ_SLOW};

int xz_engine_for(size_t n) { return n < XZ_FAST_FROM ? (int)XZ_SLOW : xz_engine.load(); }

// How many cores an xz block can put to use.  The fast encoder gains almost
// in step up to eight (MEASURED on 49 MiB: 16.8, 8.7, 4.8, 2.7 s at 1, 2, 4
// and 8 threads, 2.0 s at 16) and needs a few megabytes a thread to cut.
u64 xz_cores(size_t n) {
    return xz_engine_for(n) == XZ_SLOW ? 1 : std::clamp<u64>(n >> 22, 1, 8);
}

Byte xz_decompress(const u8 *d, size_t n, u64 raw_len);

Byte xz_encode(const u8 *d, size_t n, int threads, u32 pb, int concurrent, bool x86) {
    const int engine = xz_engine_for(n);
    if (engine == XZ_SLOW) return xz_slow(d, n, threads, pb, concurrent, x86);
    if (engine == XZ_FAST) return xz_fast(d, n, threads, pb, concurrent, x86);
    // Both, side by side: liblzma's one thread sets the time, and the fast
    // encoder is done on the remaining cores long before it.
    auto fast_asked = std::async(std::launch::async, [&] {
        return xz_fast(d, n, std::max(1, threads - 1), pb, concurrent, x86); });
    Byte slow;
    try { slow = xz_slow(d, n, threads, pb, concurrent, x86); } catch (...) { fast_asked.wait(); throw; }
    Byte fast = fast_asked.get();
    return slow.size() <= fast.size() ? slow : fast;
}

Byte xz_compress(const u8 *d, size_t n, int threads, u32 pb, int concurrent = 1, bool x86 = false) {
    if (!x86) return xz_encode(d, n, threads, pb, concurrent, false);
    // A filtered block is read back before it is kept: the filter here and
    // the one in liblzma must be the same function, and this is where that
    // is known rather than believed.  A block that does not come back is
    // written without the filter; the name it goes under stays true enough,
    // since the stream says for itself what the reader has to undo.
    Byte out = xz_encode(d, n, threads, pb, concurrent, true);
    bool same = false;
    try {
        const Byte back = xz_decompress(out.data(), out.size(), n);
        same = back.size() == n && memcmp(back.data(), d, n) == 0;
    } catch (const Error &) {}
    return same ? out : xz_encode(d, n, threads, pb, concurrent, false);
}

Byte xz_decompress(const u8 *d, size_t n, u64 raw_len) {
    lzma_stream s = LZMA_STREAM_INIT;
    if (lzma_stream_decoder(&s, UINT64_MAX, LZMA_CONCATENATED) != LZMA_OK)
        throw Error("xz: could not start the decoder");
    Byte out(raw_len ? raw_len : n * 4 + (1u << 20));
    s.next_in = d; s.avail_in = n;
    s.next_out = out.data(); s.avail_out = out.size();
    for (;;) {
        lzma_ret r = lzma_code(&s, LZMA_FINISH);
        if (r == LZMA_STREAM_END) break;
        if (r == LZMA_OK || r == LZMA_BUF_ERROR) {
            if (s.avail_out == 0) {
                size_t used = out.size() - s.avail_out;
                out.resize(out.size() * 2);
                s.next_out = out.data() + used;
                s.avail_out = out.size() - used;
                continue;
            }
            if (r == LZMA_BUF_ERROR) { lzma_end(&s); throw Error("xz: broken stream"); }
            continue;
        }
        lzma_end(&s);
        throw Error("xz: decoding failed");
    }
    out.resize(out.size() - s.avail_out);
    lzma_end(&s);
    return out;
}

// --- nvcm -------------------------------------------------------------------
// The code is linked into the binary but runs in a worker process
// (run_self): a broken stream may kill the worker, never the packer.
//
// The gate is budgeted in memory, not slots. A worker's model tables cost
// ~550 MB for any input above ~4 MiB (the table size formula caps at 2^24
// counters), plus about twice the input for buffers. A fixed gate of four
// underused a 28 GB machine and would overuse a 4 GB one; a budget fits
// both, and a lone request always passes so the gate cannot deadlock.
// The other thing to queue for is a core: job_gate counts codecs, not bytes,
// and admits -j of them (set_job_limit).  Memory is taken first, so whoever
// holds a place has everything it needs to finish and give it back.
MemoryGate job_gate(std::max(1u, std::thread::hardware_concurrency()));
MemoryGate nvcm_gate(std::max<u64>(free_memory() / 2, (u64)1200 << 20));

// Both context-mixing codecs draw on the same budget, because they draw on
// the same memory: running one of each at once costs as much as two of
// either.  The figures are each worker's real peak, not an estimate of the
// table alone: MEASURED with wait4 on a 32 MiB shard at the default level,
// DaVinci peaks at 618 MiB resident - a 512 MiB table plus the ring buffer,
// the two match indexes and the input.  It was budgeted at 600, so four
// workers over-committed the gate by 72 MiB on a machine already deep in
// swap; 640 leaves the slack the comment always claimed, and a worker that
// cannot get its table fails cleanly instead of writing a short stream.
constexpr u64 HZCM_TABLE = 550ull << 20;

// --- DaVinci's level ------------------------------------------------------
// The level buys ratio with memory, and memory is what decides how many
// workers fit through the gate at once, so it is a ratio-against-parallelism
// trade.  It is set by how much input the worker gets, not by what the input
// holds, and that is a correction of the first design.
//
// MEASURED on 32 MiB shards of six content types, against level 6:
//
//                       level 5    level 4
//     archive, mixed    +0.03 %    +0.04 %
//     logs              +0.17 %    +0.68 %
//     x86 binary        +0.68 %    +1.61 %
//     source code       +0.87 %    +2.14 %
//     wikitext          +1.48 %    +3.31 %
//     English prose     +1.71 %    +3.94 %
//
// A content classifier was the obvious reading of that table and it is the
// wrong one: the cost is not monotone in any cheap statistic.  Logs have the
// highest share of recurring 4-grams of all six (99.5 %) and the second
// lowest cost, because their context set is tiny - 2 % distinct 4-grams -
// and fits any table; the x86 binary has 76 % distinct and a low cost
// because most of it is unpredictable either way.  Cost peaks in the middle,
// where the table size really does decide how many live contexts survive,
// and falls off at both ends.  A rule fitted to six points on a proxy with
// no mechanism behind it would be wrong on the seventh kind of data.  A
// sample probe cannot settle it either: 2 MB never fills even the small
// table, so it would report no difference for everything.
//
// What the table does say, with no classification at all, is that level 5
// costs at most 1.71 % on any content and halves a worker's footprint, so
// twice as many workers fit through the gate.  And it has the mechanism the
// classifier lacked: a 32 MiB shard cannot fill level 6's table in the first
// place - one bucket per input byte would be 2 GiB, so it already runs at a
// quarter of a bucket per byte, and level 5 makes that an eighth.
//
// MEASURED end to end, not extrapolated from one shard: the whole Silesia
// tree packed and unpacked as an hz archive, --codec davinci -j 24, on a
// 24-thread machine with 7.3 GiB free, round trip diffed both times.
//
//     shard level 6    39 861 886 B    pack 377.6 s    unpack 290.5 s
//     shard level 5    40 171 012 B    pack 235.9 s    unpack 228.8 s
//
// +0.78 % for 1.60x the pack speed and 1.27x the unpack speed.  Against the
// same corpus as one unsharded stream (39 243 502 B, 796.1 s, 804.3 s),
// sharding at level 5 is +2.36 % for 3.37x and 3.51x.
//
// Unpack gains less than pack because it had less serial work to begin with
// and was already running at 2.77x before the level changed.  Neither
// direction reaches the worker count the gate would allow - 980 s of shard
// work finishing in 236 s is 4.2 effective workers against a budget for 9 -
// because classification, sorting, the probe and I/O are serial, and a
// block's shards must all finish before the next phase starts.
//
// A single stream over a whole block is a different case and keeps level 6:
// there the table has 192 MiB of input to earn its place against.
constexpr int DV_LEVEL_MAX   = 6;   // one stream over a whole block
constexpr int DV_SHARD_LEVEL = 5;   // one stream over a 32 MiB shard
Byte cm_run(const char *tool, const char *cmd, const u8 *d, size_t n, u64 need,
            int level = 0) {
    Hold memory(nvcm_gate, need), place(job_gate, 1);   // in this order: see job_gate
    int exit_code = 0;
    std::vector<std::string> arg{tool, cmd};
    if (level > 0) arg.push_back(std::to_string(level));
    Byte out = run_self(arg, d, n, &exit_code);
    if (exit_code != 0) throw Error(strf("%s %s: exit status %d", tool, cmd, exit_code));
    return out;
}

// hzcm's table is a fixed 550 MiB whatever the input, so its budget takes
// the same shape as DaVinci's without the level ladder: the table, twice the
// input, and room for the worker itself.
u64 nv_need(int, size_t n) { return HZCM_TABLE + 2 * (u64)n + (16ull << 20); }


// --- dvz: DaVinci -----------------------------------------------------------
// The successor codec, wired in beside hzcm rather than over it, so an
// archive written with either stays readable and the two can be measured
// against each other on the same blocks.  Same worker-process discipline:
// the code is linked in, but a broken stream can only kill the worker.
// What a DaVinci worker really takes, derived the way the codec derives it,
// so the gate admits what will be used instead of a flat guess.  The table
// is 64 bytes per bucket over 2^(17+level) buckets - 512 MiB at level 6 -
// capped at one bucket per input byte, so a small block never reserves the
// whole ladder.  On top sit the ring buffer, the two match indexes and the
// input: MEASURED at 106 MiB for a 32 MiB shard, and twice the input plus
// 48 MiB covers every level to within 6 MiB.
u64 dv_need(int level, size_t n) {
    const int lvl = (level >= 1 && level <= 9) ? level : DV_LEVEL_MAX;
    int b = 12;
    const int cap = 17 + lvl;
    while (b < cap && ((u64)1 << b) < (u64)n) b++;
    return (64ull << b) + 2 * (u64)n + (48ull << 20);
}


// --- agz: Argus -------------------------------------------------------------
// DaVinci's model stack with a parser beside it for JSON, XML, line formats
// and tables.  The same worker discipline and the same table ladder; the
// parser's own state is small.  MEASURED upstream at level 6: 296 -> 315 MiB
// on a 2.3 MB XML file, 568 -> 595 MiB on 10 MB of prose, so DaVinci's
// figure plus 32 MiB covers it.
u64 ag_need(int level, size_t n) { return dv_need(level, n) + (32ull << 20); }


// --- the context-mixing ladder ----------------------------------------------
// The three context mixers in one table, cheapest first, because they are
// not alternatives but RUNGS: each costs more than the one below it and is
// taken only where it is smaller by a real margin.  hzcm came first and
// stays; DaVinci and Argus were added above it, and whatever comes next is
// another row here rather than another branch in the probe.
//
// What a row holds: the frozen register string, the worker verb this binary
// answers to, the memory the gate must admit, and the margin the rung must
// beat the rung below it by.  An entry whose `off` names a set environment
// variable is skipped, which is how a rung can be taken out of the question
// for a measurement without rebuilding.
//
// The margin is 2 % on every rung, which is not a coincidence but the same
// judgement three times: a model that needs more time and more memory has
// to pay for it in bytes, and two percent of a block is the point where it
// does.  The same figure gates the whole ladder against zstd and xz below
// it (see choose_codec).
struct CmRung {
    const char *codec;                  // register string - a format constant
    const char *tool;                   // `hz <tool> pack|unpack`
    u64 (*need)(int level, size_t n);   // what the memory gate must admit
    const char *off;                    // env var that removes the rung, or null
    char magic[6];                      // of its sharded container, version 1
};

const CmRung CM_LADDER[] = {
    {"nvcm", "hzcm",    nv_need, nullptr,       {'N','V','C','M','P','1'}},
    {"dvz",  "davinci", dv_need, nullptr,       {'D','V','Z','P','1'}},
    {"agz",  "argus",   ag_need, "HZ_NO_ARGUS", {'A','G','Z','P','1'}},
};
constexpr size_t CM_RUNGS = sizeof CM_LADDER / sizeof *CM_LADDER;
constexpr double CM_MARGIN = 0.98;      // a rung must be 2 % under the one below

bool rung_enabled(const CmRung &r) {
    if (!r.off) return true;
    const char *v = getenv(r.off);
    return !(v && *v && *v != '0');
}

// --- nvcm-p: nvcm in parallel shards ------------------------------------------
// nvcm is single-threaded per stream, which is the whole cost of mode
// `small` on text: 23 cores idle while one grinds at ~1 MB/s, in both
// directions. nvcm-p splits the block into independent shards, each a
// complete nvcm stream with a cold model, coded and decoded in parallel.
//
// Shard size is measured, not guessed (enwik8, 12 threads):
//
//      8 MiB shards   +5.59 % size   15.0 s   (8.5x vs the single stream)
//     16 MiB shards   +3.48 %        20.7 s   (6.2x)
//     32 MiB shards   +1.88 %        37.4 s   (3.4x)
//
// 32 MiB keeps the size loss under two percent while pack and unpack both
// gain 3-4x; the unpack gain answers the "100x slower to unpack" objection
// against mode `small`. The absolute minimum is still available as a single
// stream via --codec nvcm.
//
// Container: "NVCMP1" | u32 shard count | u64 raw total | u64 clen per
// shard | the shards, each an ordinary nvcm stream. Shards are defined by
// raw offsets (i*SHARD), so the decoder knows every shard's raw size from
// the header alone. The codec name "nvcm-p" is a format string: archives
// using it need an nvz from 2026-11-19 or later (or any version, if the
// block was small enough to stay plain "nvcm").
//
// Version 2 of all three containers ('2' where the '1' stood) adds one
// field: u32 shard bytes, after the raw total.  Version 1 is still read
// and means 32 MiB.
// Each mixer's container has a magic of its own (CM_LADDER), because the
// shards inside are a different bitstream and a reader must not be able to
// mistake one for the other.  A shard boundary falls wherever the shard
// size falls, usually in the middle of a document; Argus's parser is
// tolerant by construction, so a shard that starts mid-record costs it
// context for a few bytes and nothing else.

// The shard pool honors the caller's job budget. It used to ask the
// hardware directly and ignore -j entirely, so `hz pack -j 1` on text
// still started up to one hzcm process per shard PER BLOCK, held back
// only by the memory gate: -j was not a bound, and a single-threaded
// measurement of hz was not single-threaded. threads <= 0 keeps the
// old behaviour for callers that have no budget to give.
//
// The thread count enters nothing that is written: shards are defined
// by raw offsets (i * NVCM_SHARD) and the container stores the shard
// count, the raw total and each shard's compressed length. Output
// bytes are therefore identical at any -j, which the test suite checks.
void shard_parallel(size_t count, int threads, const std::function<void(size_t)> &fn) {
    int t = std::max(1, std::min<int>((int)count,
            threads > 0 ? threads
                        : (int)std::max(1u, std::thread::hardware_concurrency())));
    std::atomic<size_t> next{0};
    std::vector<std::thread> pool;
    std::mutex err_m; std::string first_err;
    for (int i = 0; i < t; i++)
        pool.emplace_back([&] {
            for (;;) {
                size_t k = next.fetch_add(1);
                if (k >= count) return;
                try { fn(k); }
                catch (const std::exception &e) {
                    std::lock_guard<std::mutex> l(err_m);
                    if (first_err.empty()) first_err = e.what();
                    next.store(count); return;
                }
            }
        });
    for (auto &x : pool) x.join();
    if (!first_err.empty()) throw Error(first_err);
}

// Compress a probe sample with one rung, in `parts` pieces at once.  A codec
// failure loses that candidate and nothing else: it returns 0 and the ladder
// carries on without it, which is why a broken worker cannot fail a pack.
//
// The sample is eight places in the block anyway, so cutting it in four
// costs the model little it could have known, and every rung is cut alike.
// MEASURED, 4 MiB whole / in four (bytes, seconds on a busy machine):
//
//                        DaVinci              Argus               time
//     corpus/kod     645 219 / 665 076   621 169 / 641 951   46.1 -> 9.3
//     silesia text   633 191 / 660 148   614 710 / 644 152   40.8 -> 9.5
//     silesia binary 1 223 215 / 1 229 040     the same       30.8 -> 11.5
//
// Every choice came out as before.  The pieces cost the mixers a few percent
// against zstd and xz, so a doubtful block goes to the cheaper codec.
size_t rung_probe(const CmRung &r, const u8 *d, size_t n, size_t parts) {
    try {
        std::atomic<size_t> sum{0};
        const size_t part = (n + parts - 1) / parts;
        shard_parallel(parts, (int)parts, [&](size_t i) {
            const size_t off = i * part, len = std::min(part, n - off);
            sum += cm_run(r.tool, "pack", d + off, len, r.need(DV_LEVEL_MAX, len)).size();
        });
        return sum;
    } catch (...) {
        return 0;
    }
}

void put_le(Byte &out, u64 v, int bytes) { for (int i = 0; i < bytes; i++) out.push_back((u8)(v >> (8 * i))); }
u64 get_le(const u8 *p, int bytes) { u64 v = 0; for (int i = 0; i < bytes; i++) v |= (u64)p[i] << (8 * i); return v; }

Byte shard_compress(const u8 *d, size_t n, int threads, const CmRung &r, size_t want) {
    // HZ_SHARD_V1 writes the first version, for the test that it is still read.
    const bool v1 = getenv("HZ_SHARD_V1") != nullptr;
    const size_t shard = v1 ? SHARD_V1 : want ? want : shard_for(n), K = (n + shard - 1) / shard;
    const int level = strcmp(r.tool, "hzcm") ? DV_SHARD_LEVEL : 0;
    std::vector<Byte> shards(K);
    shard_parallel(K, threads, [&](size_t i) {
        const size_t off = i * shard, len = std::min(shard, n - off);
        shards[i] = cm_run(r.tool, "pack", d + off, len, r.need(level, len), level);
    });
    Byte out(r.magic, r.magic + 6);
    if (!v1) *std::find(out.begin(), out.end(), (u8)'1') = '2';
    put_le(out, K, 4); put_le(out, n, 8);
    if (!v1) put_le(out, shard, 4);
    for (const Byte &s : shards) put_le(out, s.size(), 8);
    for (Byte &s : shards) { out.insert(out.end(), s.begin(), s.end()); Byte().swap(s); }
    return out;
}

Byte shard_decompress(const u8 *d, size_t n, int threads, const CmRung &r) {
    const std::string name = std::string(r.codec) + "-p";
    const char *label = name.c_str();
    char two[6]; memcpy(two, r.magic, 6); *std::find(two, two + 6, '1') = '2';
    const bool v2 = n >= 22 && !memcmp(d, two, 6);
    if (n < 18 || (!v2 && memcmp(d, r.magic, 6))) throw Error(strf("%s: broken container", label));
    const u32 K = (u32)get_le(d + 6, 4);
    const u64 raw = get_le(d + 10, 8);
    // The shard is what a worker is given memory for, so it is not believed
    // past what any writer has cut; and the count must be the one it implies.
    const u64 shard = v2 ? get_le(d + 18, 4) : SHARD_V1;
    size_t i = v2 ? 22 : 18;
    if (shard < (64u << 10) || shard > (256u << 20) || K != raw / shard + (raw % shard != 0))
        throw Error(strf("%s: implausible shards", label));
    if ((u64)K * 8 > n - i) throw Error(strf("%s: truncated header", label));
    std::vector<u64> clen(K), coff(K);
    u64 pos = i + (u64)K * 8;
    for (u32 k = 0; k < K; k++) {
        clen[k] = get_le(d + i + 8 * (size_t)k, 8); coff[k] = pos;
        if (clen[k] > n - pos) throw Error(strf("%s: lengths do not match the container", label));
        pos += clen[k];
    }
    if (pos != n) throw Error(strf("%s: lengths do not match the container", label));
    Byte out(raw);
    shard_parallel(K, threads, [&](size_t k) {
        const size_t roff = k * shard, rlen = std::min<u64>(shard, raw - roff);
        // Unpack takes no level argument - the worker reads it out of the
        // shard's own header, byte 7 of a DaVinci or Argus stream - but the
        // gate has to budget for what that worker will take, and the worst
        // case would give unpack half the workers pack had.  So the level
        // is read here the same way; an unreadable one falls back to the
        // largest, and the worker is left to reject the stream and say why.
        const int h = clen[k] > 7 ? d[coff[k] + 7] : 0;
        const Byte piece = cm_run(r.tool, "unpack", d + coff[k], clen[k],
                                  r.need(h >= 1 && h <= 9 ? h : DV_LEVEL_MAX, rlen));
        if (piece.size() != rlen) throw Error(strf("%s: shard has the wrong length", label));
        memcpy(out.data() + roff, piece.data(), rlen);
    });
    return out;
}

// A context mixer by its register name: one stream ("dvz") or shards
// ("dvz-p").  Archives from before the rename say "nvz" for hzcm.
const CmRung *cm_named(const std::string &codec, bool *shards) {
    *shards = codec.size() > 2 && codec.compare(codec.size() - 2, 2, "-p") == 0;
    const std::string base = *shards ? codec.substr(0, codec.size() - 2) : codec == "nvz" ? "nvcm" : codec;
    for (const CmRung &r : CM_LADDER) if (base == r.codec) return &r;
    return nullptr;
}

Byte cm_code(const std::string &codec, const char *cmd, const u8 *d, size_t n, int threads, bool *mine,
             size_t shard = 0, int level = 0) {
    bool shards;
    const CmRung *r = cm_named(codec, &shards);
    if (!(*mine = r != nullptr)) return {};
    if (!shards) {
        // One stream.  hzcm has no levels; the other two say theirs in byte
        // 7 of the stream, which is what unpack budgets its memory by.
        if (*cmd == 'p') {
            const int lv = strcmp(r->tool, "hzcm") ? level : 0;
            return cm_run(r->tool, cmd, d, n, r->need(lv ? lv : DV_LEVEL_MAX, n), lv);
        }
        const int h = n > 7 ? d[7] : 0;
        return cm_run(r->tool, cmd, d, n, r->need(h >= 1 && h <= 9 ? h : DV_LEVEL_MAX, n));
    }
    return *cmd == 'p' ? shard_compress(d, n, threads, *r, shard) : shard_decompress(d, n, threads, *r);
}

}  // namespace

// --- tsr: the tensor transform ----------------------------------------------
// Model weights are arrays of fixed-width floats, and that width is the whole
// story.  In an IEEE fp16 the high byte carries the sign, the exponent and
// the top of the mantissa, and across a weight tensor those are tightly
// clustered; the low byte is mantissa noise.  Interleaved they ruin each
// other, because every match an LZ matcher could find in the high plane is
// broken by a random byte in between.  De-interleaving puts each plane next
// to itself.
//
// MEASURED on 256 MiB out of the middle of an fp16 GGUF: 7.261 bits/byte
// interleaved, against 5.339 for the high plane and 7.996 for the low one.
// On a Q5_K quantisation of the same model the three figures are 7.914,
// 7.907 and 7.919 - the quantiser already took that structure, and the
// transform has to decline rather than charge for nothing.  tsr_stride()
// is what declines.
//
// The transform is a permutation, so it cannot lose data, and the backend is
// an LZ codec, so the stream stays cheap to decode.  That asymmetry is the
// entire point of mode `modell`: a context mixer would be smaller and would
// decode as slowly as it encoded, which is the wrong trade for a file that
// is written once and read on every load.
const char TSR_MAGIC[5] = {'T','S','R','P','1'};
constexpr size_t TSR_HDR   = 5 + 1 + 1 + 1 + 3 * 8; // magic, version, backend, 0, raw, chunk, count
constexpr size_t TSR_CHUNK = 32u << 20;          // independent unit; a multiple of 8
constexpr size_t TSR_SNIFF = 1u << 20;           // bytes weighed when picking a stride
constexpr u8     TSR_VER   = 2;                // 2: every chunk carries the sum of its bytes
constexpr u8     TSR_BE_ZSTD22 = 0;              // backend ids are format constants
constexpr u8     TSR_BE_XZ9E   = 1;

// Plane p of a stride-s array, then the tail that is not a whole element.
void tsr_split(const u8 *d, size_t n, int stride, u8 *out) {
    const size_t rows = n / (size_t)stride;
    for (int p = 0; p < stride; p++) {
        u8 *dst = out + (size_t)p * rows;
        const u8 *src = d + p;
        for (size_t r = 0; r < rows; r++) dst[r] = src[r * (size_t)stride];
    }
    memcpy(out + rows * (size_t)stride, d + rows * (size_t)stride,
           n - rows * (size_t)stride);
}

void tsr_join(const u8 *d, size_t n, int stride, u8 *out) {
    const size_t rows = n / (size_t)stride;
    for (int p = 0; p < stride; p++) {
        const u8 *src = d + (size_t)p * rows;
        u8 *dst = out + p;
        for (size_t r = 0; r < rows; r++) dst[r * (size_t)stride] = src[r];
    }
    memcpy(out + rows * (size_t)stride, d + rows * (size_t)stride,
           n - rows * (size_t)stride);
}

// Order-0 entropy, in bits per byte, of every `step`th byte from `off`.
double tsr_entropy(const u8 *d, size_t n, size_t step, size_t off) {
    u64 hist[256] = {0};
    size_t count = 0;
    for (size_t i = off; i < n; i += step) { hist[d[i]]++; count++; }
    if (!count) return 8.0;
    double h = 0.0;
    for (int i = 0; i < 256; i++)
        if (hist[i]) {
            const double q = (double)hist[i] / (double)count;
            h -= q * std::log2(q);
        }
    return h;
}

// Which element width, if any, is worth de-interleaving for.  Returns 0 when
// no width pays - quantised weights look the same on every plane, and paying
// a transform for them would be pure loss.  The margin is deliberately
// coarse: this decides whether to ASK the backend, and the probe still
// compares the answer against the untransformed block.
int tsr_stride(const u8 *d, size_t n) {
    if (n < 4096) return 0;
    const size_t look = std::min<size_t>(n, TSR_SNIFF);
    const size_t off = (n > look) ? ((n - look) / 2) & ~(size_t)3 : 0;
    const u8 *s = d + off;
    const double whole = tsr_entropy(s, look, 1, 0);
    int best = 0;
    double best_h = whole;
    for (int stride : {2, 4}) {
        double sum = 0.0;
        for (int p = 0; p < stride; p++) sum += tsr_entropy(s, look, stride, p);
        const double mean = sum / stride;
        // Two percent of a bit per byte is the smallest gain worth a pass
        // over the data; below that the backend decides it anyway.
        if (mean < best_h * 0.98) { best_h = mean; best = stride; }
    }
    return best;
}

// --- rank coding: token ids ---------------------------------------------------
//
// A tokenised corpus is an array of fixed-width integers too, but nothing
// like weights: the VALUES repeat, heavily and unevenly, and the bytes of a
// value mean nothing apart.  De-interleaving makes it worse - MEASURED on
// 12.6 million Qwen ids stored as uint32, 16 426 615 bytes in planes
// against 12 904 235 flat.  What helps is to stop spending four bytes on
// "the": each value is replaced by its rank in the block's own frequency
// order and the rank is written as a varint, so the common ids are one
// byte and the LZ stage sees a text again.  The same ids: 12 099 030,
// table included, and zstd -22 gets there in a fifth of the time because
// it is handed 40 % of the bytes.
//
// A static order-1 model with rANS was measured for this slot and lost.
// The empirical order-1 entropy is 6.03 bits/token against the 7.65 this
// reaches, but it is spread over 2.2 million distinct pairs, and a table
// of those shipped in the archive costs more than it saves.
//
// The table is one per block, not one per chunk: at 150 000 ids it is
// 165 kB packed, which is 1.4 % of a 50 MB corpus and nothing of a 50 GB
// one - but it would be that 1.4 % again in every chunk.
constexpr u8  TSR_TOK        = 0x40;      // chunk mode bit: ranks as varints
constexpr u8  TSR_FLAG_RANKS = 1;         // header flag: a rank table follows
constexpr u32 TSR_RANK_MAX   = 1u << 24;  // values at or above this are not ids
constexpr u64 TSR_PACK_NEED  = (u64)480 << 20;  // one chunk through zstd -22, measured 440

struct TsrRanks {
    int width = 0;                 // 2 or 4; 0 = no table
    std::vector<u32> by_rank;      // rank  -> value
    std::vector<u32> rank_of;      // value -> rank (pack side only)
};

inline u32 tsr_elem(const u8 *p, int w) {
    return w == 2 ? (u32)p[0] | (u32)p[1] << 8
                  : (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

// Count every element of the block at width w and order the values by
// frequency.  Refuses - cheaply - anything that cannot be a token stream:
// a 32-bit float has its exponent in the top byte, so the first weight
// read at width 4 is already past TSR_RANK_MAX and the scan stops there.
bool tsr_ranks_build(const u8 *d, size_t n, int w, TsrRanks &r) {
    const size_t m = n / (size_t)w;
    if (m < (1u << 15)) return false;              // a table would cost more than it saves
    u32 top = 0;
    if (w == 2) top = 0xffff;
    else for (size_t i = 0; i < m; i++) {
        const u32 v = tsr_elem(d + i * 4, 4);
        if (v >= TSR_RANK_MAX) return false;
        if (v > top) top = v;
    }
    std::vector<u64> count((size_t)top + 1, 0);
    for (size_t i = 0; i < m; i++) count[tsr_elem(d + i * (size_t)w, w)]++;
    r.by_rank.clear();
    for (u32 v = 0; v <= top; v++) if (count[v]) r.by_rank.push_back(v);
    // Ties broken by value, so the table - and therefore the archive - does
    // not depend on the sort or on how many threads packed it.
    std::sort(r.by_rank.begin(), r.by_rank.end(), [&](u32 x, u32 y) {
        return count[x] != count[y] ? count[x] > count[y] : x < y;
    });
    r.rank_of.assign((size_t)top + 1, 0);
    for (size_t k = 0; k < r.by_rank.size(); k++) r.rank_of[r.by_rank[k]] = (u32)k;
    r.width = w;
    return true;
}

// Ranks as LEB128 varints, then the bytes that are not a whole element.
Byte tsr_rank_encode(const u8 *d, size_t n, const TsrRanks &r) {
    const size_t w = (size_t)r.width, m = n / w;
    Byte out;
    out.reserve(m + m / 2 + w);
    for (size_t i = 0; i < m; i++) {
        u32 v = r.rank_of[tsr_elem(d + i * w, r.width)];
        while (v >= 128) { out.push_back((u8)(v | 128)); v >>= 7; }
        out.push_back((u8)v);
    }
    out.insert(out.end(), d + m * w, d + n);
    return out;
}

void tsr_rank_decode(const u8 *p, size_t pn, const TsrRanks &r, u8 *out, size_t n) {
    const size_t w = (size_t)r.width, m = n / w, tail = n - m * w;
    const u8 *end = p + pn;
    const u32 limit = (u32)r.by_rank.size();
    for (size_t i = 0; i < m; i++) {
        u32 v = 0;
        int shift = 0;
        for (;;) {
            if (p >= end || shift > 28) throw Error("tsr: a rank runs off its chunk");
            const u8 c = *p++;
            v |= (u32)(c & 127) << shift;
            if (!(c & 128)) break;
            shift += 7;
        }
        if (v >= limit) throw Error("tsr: a rank outside the table");
        const u32 x = r.by_rank[v];
        out[0] = (u8)x; out[1] = (u8)(x >> 8);
        if (w == 4) { out[2] = (u8)(x >> 16); out[3] = (u8)(x >> 24); }
        out += w;
    }
    if ((size_t)(end - p) != tail) throw Error("tsr: chunk has the wrong length");
    if (tail) memcpy(out, p, tail);
}

// Pick the width the block's table is built for, if any: the one whose
// ranks pack smallest on a sample from the middle, and only if that beats
// the same sample left alone.  Whether each CHUNK then uses the table is
// the chunk's own decision.
void tsr_ranks_choose(const u8 *d, size_t n, TsrRanks &best) {
    best = TsrRanks();
    const char *off = getenv("HZ_NO_RANKS");
    if (off && *off && strcmp(off, "0")) return;
    const size_t look = std::min<size_t>(n, 4u << 20) & ~(size_t)7;
    if (look < (1u << 16)) return;
    const u8 *s = d + (((n - look) / 2) & ~(size_t)7);
    size_t bar = zstd_compress("zstd3", s, look, 1).size();
    for (int w : {2, 4}) {
        TsrRanks r;
        if (!tsr_ranks_build(d, n, w, r)) continue;
        Byte e = tsr_rank_encode(s, look, r);
        const size_t z = zstd_compress("zstd3", e.data(), e.size(), 1).size();
        if ((double)z < (double)bar * 0.99) { bar = z; best = std::move(r); }
    }
}

// --- column split: JSON lines -------------------------------------------------
//
// Training text ships as JSONL, one record a line, and every line repeats
// the same keys around different values.  An LZ coder pays for that twice:
// a match for the keys on every line, and - the larger cost - a score next
// to a sentence next to a timestamp, so no value sits near the values it
// resembles.  The split cuts each line into its skeleton (the bytes that
// are not values, a NUL where a value was) and its values, and writes the
// values column by column: all the scores together, all the timestamps
// together.
//
// MEASURED, zstd -19 on both sides.  Records of a few hundred bytes with
// nine fields: 12 267 919 flat, 10 244 082 in columns, -16.5 %.  Records
// that are one long text field: 12 182 896 against 12 054 702, -1.05 % -
// there is nothing to gather.  So this is decided per chunk like the rest,
// and long-text corpora pass through untouched.
//
// Nothing is parsed and re-serialised.  A line is cut at byte positions and
// rejoined at the same positions, so spacing, key order, escapes and
// number formatting survive without the transform knowing about them; a
// line it cannot cut is stored whole.  The chunk is decoded again before it
// is accepted, and compared.
constexpr u8     TSR_JSL     = 0x20;      // chunk mode: JSON lines in columns
constexpr size_t JSL_MAX_TPL = 255;       // skeleton ids 0..254; 255 = a line kept whole

// Cut one line.  The skeleton gets every byte that is not a value and a NUL
// per value; `vals` gets the value spans in order.  A nested object's keys
// are skeleton; an array is one value.
bool jsl_scan(const u8 *p, size_t n, std::string &tpl, std::vector<std::pair<u32, u32>> &vals) {
    tpl.clear(); vals.clear();
    if (n < 2 || p[0] != '{' || memchr(p, 0, n)) return false;
    auto str_end = [&](size_t j) {           // j at the opening quote; returns one past the closing
        for (j++; j < n && p[j] != '"'; ) j += (p[j] == '\\') ? 2 : 1;
        return j < n ? j + 1 : (size_t)0;
    };
    size_t i = 0;
    while (i < n) {
        const u8 c = p[i];
        if (c == '"') {                       // a key
            const size_t e = str_end(i);
            if (!e) return false;
            tpl.append((const char *)p + i, e - i);
            i = e;
        } else if (c == ':') {
            tpl.push_back(':'); i++;
            while (i < n && (p[i] == ' ' || p[i] == '\t')) tpl.push_back((char)p[i++]);
            if (i >= n) return false;
            if (p[i] == '{') continue;        // nested object: descend
            size_t j = i;
            if (p[i] == '"') {
                j = str_end(i);
                if (!j) return false;
            } else if (p[i] == '[') {
                int depth = 0;
                while (j < n) {
                    if (p[j] == '"') { j = str_end(j); if (!j) return false; continue; }
                    if (p[j] == '[') depth++;
                    else if (p[j] == ']' && --depth == 0) { j++; break; }
                    j++;
                }
                if (depth != 0) return false;
            } else {
                while (j < n && p[j] != ',' && p[j] != '}' && p[j] != ' ') j++;
            }
            vals.emplace_back((u32)i, (u32)(j - i));
            tpl.push_back('\0');
            i = j;
        } else { tpl.push_back((char)c); i++; }
    }
    return !vals.empty();
}

void jsl_decode(const u8 *p, size_t pn, u8 *out, size_t n);

// Layout of the split chunk, before zstd:
//   u32 lines, u32 skeletons
//   per skeleton: u32 length, bytes
//   one byte per line: its skeleton, or 255
//   per skeleton, per column: u32 length, the values, each ended by '\n'
//   u32 length, the lines kept whole, each ended by '\n'
//   u32 length, the bytes after the last '\n'
bool jsl_encode(const u8 *d, size_t n, Byte &out) {
    std::unordered_map<std::string, u32> ids;
    std::vector<std::string> tpls;
    std::vector<std::vector<Byte>> cols;
    Byte line_ids, whole;
    std::string tpl;
    std::vector<std::pair<u32, u32>> vals;
    size_t i = 0, kept = 0;
    while (i < n) {
        const u8 *nl = (const u8 *)memchr(d + i, '\n', n - i);
        if (!nl) break;                         // the rest is the tail
        const size_t len = (size_t)(nl - (d + i));
        bool cut = len <= (64u << 20) && jsl_scan(d + i, len, tpl, vals);
        u32 id = 0;
        if (cut) {
            auto it = ids.find(tpl);
            if (it != ids.end()) id = it->second;
            else if (tpls.size() < JSL_MAX_TPL) {
                id = (u32)tpls.size();
                ids.emplace(tpl, id); tpls.push_back(tpl); cols.emplace_back(vals.size());
            } else cut = false;                 // too many shapes: not regular data
        }
        if (cut) {
            for (size_t k = 0; k < vals.size(); k++) {
                Byte &c = cols[id][k];
                c.insert(c.end(), d + i + vals[k].first, d + i + vals[k].first + vals[k].second);
                c.push_back('\n');
            }
            line_ids.push_back((u8)id);
        } else {
            whole.insert(whole.end(), d + i, nl + 1);
            line_ids.push_back(255);
            kept++;
        }
        i += len + 1;
    }
    // Columns need lines to gather.  Mostly-uncut data is not JSONL.
    if (line_ids.size() < 16 || kept * 2 > line_ids.size()) return false;
    out.clear();
    out.reserve(n + n / 16 + 4096);
    auto u32v = [&](size_t v) { for (int k = 0; k < 4; k++) out.push_back((u8)(v >> (8 * k))); };
    u32v(line_ids.size()); u32v(tpls.size());
    for (const std::string &t : tpls) { u32v(t.size()); out.insert(out.end(), t.begin(), t.end()); }
    out.insert(out.end(), line_ids.begin(), line_ids.end());
    for (const auto &tc : cols)
        for (const Byte &c : tc) { u32v(c.size()); out.insert(out.end(), c.begin(), c.end()); }
    u32v(whole.size()); out.insert(out.end(), whole.begin(), whole.end());
    u32v(n - i);        out.insert(out.end(), d + i, d + n);
    // The proof: decode it, and compare.  An archiver does not get to assume
    // its own transform is exact.
    Byte back(n);
    try { jsl_decode(out.data(), out.size(), back.data(), n); }
    catch (const Error &) { return false; }
    return !n || !memcmp(back.data(), d, n);
}

void jsl_decode(const u8 *p, size_t pn, u8 *out, size_t n) {
    const u8 *end = p + pn;
    u8 *o = out, *oend = out + n;
    auto bad = [] { throw Error("tsr: broken JSON-lines chunk"); };
    auto u32v = [&]() {
        if ((size_t)(end - p) < 4) bad();
        const u32 v = (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
        p += 4; return v;
    };
    struct Span { const u8 *p, *e; };
    auto span = [&]() {
        const u32 len = u32v();
        if ((size_t)(end - p) < len) bad();
        Span s{p, p + len}; p += len; return s;
    };
    auto put = [&](const u8 *src, size_t len) {
        if ((size_t)(oend - o) < len) bad();
        memcpy(o, src, len); o += len;
    };
    const u32 lines = u32v(), nt = u32v();
    if (nt > JSL_MAX_TPL) bad();
    std::vector<Span> tpls(nt);
    std::vector<size_t> first(nt + 1, 0);
    for (u32 t = 0; t < nt; t++) {
        tpls[t] = span();
        size_t c = 0;
        for (const u8 *q = tpls[t].p; q < tpls[t].e; q++) c += (*q == 0);
        first[t + 1] = first[t] + c;
    }
    if ((size_t)(end - p) < lines) bad();
    const u8 *ids = p; p += lines;
    if (first[nt] > (size_t)(end - p) / 4) bad();      // a column is four bytes of length at the least
    std::vector<Span> cols(first[nt]);
    for (Span &c : cols) c = span();
    Span whole = span(), tail = span();
    if (p != end) bad();
    auto take = [&](Span &s, bool keep_nl) {       // one '\n'-ended item out of a stream
        const u8 *nl = (const u8 *)memchr(s.p, '\n', (size_t)(s.e - s.p));
        if (!nl) bad();
        put(s.p, (size_t)(nl - s.p) + (keep_nl ? 1 : 0));
        s.p = nl + 1;
    };
    for (u32 k = 0; k < lines; k++) {
        const u8 id = ids[k];
        if (id == 255) { take(whole, true); continue; }
        if (id >= nt) bad();
        const u8 *q = tpls[id].p, *qe = tpls[id].e;
        size_t col = first[id];
        while (q < qe) {
            const u8 *z = (const u8 *)memchr(q, 0, (size_t)(qe - q));
            if (!z) { put(q, (size_t)(qe - q)); break; }
            put(q, (size_t)(z - q));
            take(cols[col++], false);
            q = z + 1;
        }
        const u8 nl = '\n';
        put(&nl, 1);
    }
    put(tail.p, (size_t)(tail.e - tail.p));
    if (o != oend) bad();
}

// One chunk: a mode byte, then a zstd frame.  Modes 1..8 are a stride (1 is
// an honest "nothing to de-interleave"); TSR_TOK | width is rank coding;
// TSR_JSL is JSON lines in columns.
Byte tsr_chunk_pack(const u8 *d, size_t n, int stride, const TsrRanks *ranks) {
    bool tok = false, jsl = false;
    Byte je;
    if (stride <= 0) {
        // Decided by trial, not by estimate.  The entropy of the planes says
        // whether a width is plausible; it does not say what an LZ coder
        // will make of it, and a token stream is the case where the two
        // disagree.  zstd -3 over the whole chunk at each width is a few
        // hundred milliseconds beside the seconds zstd -22 is about to
        // spend, so the chunk is simply packed each way and the smallest
        // kept - with one percent in hand for leaving the bytes alone,
        // since an untransformed chunk is one pass cheaper to decode.
        stride = 1;
        size_t best = zstd_compress("zstd3", d, n, 1).size();
        const double bar = (double)best * 0.99;
        Byte t(n);
        for (int w : {2, 4}) {
            if (n < (size_t)w * 64) continue;
            tsr_split(d, n, w, t.data());
            const size_t z = zstd_compress("zstd3", t.data(), n, 1).size();
            if ((double)z < bar && z < best) { best = z; stride = w; }
        }
        if (ranks && ranks->width && n >= (size_t)ranks->width * 64) {
            Byte e = tsr_rank_encode(d, n, *ranks);
            const size_t z = zstd_compress("zstd3", e.data(), e.size(), 1).size();
            if ((double)z < bar && z < best) { best = z; tok = true; }
        }
        // Columns are tried only on what opens like a record, and have to
        // win by three percent rather than one: their decoder is a copy per
        // field where the others are a pass over the chunk.
        // A chunk boundary falls mid-line, so "opens like a record" is asked
        // of the first WHOLE line, not of the first byte.
        const char *nj = getenv("HZ_NO_JSL");
        const u8 *l1 = n >= 4096 ? (const u8 *)memchr(d, '\n', std::min<size_t>(n - 1, 4u << 20)) : nullptr;
        const bool record = n >= 4096 && (d[0] == '{' || (l1 && l1[1] == '{'));
        if (record && !(nj && *nj && strcmp(nj, "0")) && jsl_encode(d, n, je)) {
            const size_t z = zstd_compress("zstd3", je.data(), je.size(), 1).size();
            if ((double)z < bar * 0.98 && z < best) { best = z; jsl = true; tok = false; }
        }
    }
    Byte work;
    const u8 *src = d;
    size_t len = n;
    u8 mode = (u8)stride;
    if (jsl) {
        src = je.data(); len = je.size();
        mode = TSR_JSL;
    } else if (tok) {
        work = tsr_rank_encode(d, n, *ranks);
        src = work.data(); len = work.size();
        mode = (u8)(TSR_TOK | ranks->width);
    } else if (stride > 1) {
        work.resize(n); tsr_split(d, n, stride, work.data()); src = work.data();
    }
    Byte body = zstd_compress("zstd22", src, len, 1);
    Byte out;
    out.reserve(1 + body.size());
    out.push_back(mode);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

// The container cuts the block into independent chunks, and that is not a
// detail.  hz never splits a file across blocks, so a 16 GiB model is ONE
// block, and as one zstd frame it packed on one core and unpacked on one
// core: MEASURED on 256 MiB of fp16, 228 s to pack and 126 MiB/s to unpack.
// Weights have no redundancy 32 MiB apart for a single frame to exploit, so
// cutting costs almost nothing in size and buys every core in both
// directions.
//
// The transform is chosen PER CHUNK.  A GGUF file holds tensors of several
// types - fp16 matrices beside quantised ones beside a metadata header -
// and tensor data is aligned in the file, so a chunk keeps its phase.  Each
// chunk therefore declines or accepts on its own evidence, which gets most
// of what parsing the header would give without trusting a header.
//
// Layout, every integer little-endian:
//   "TSRP1"  version  backend  flags
//   u64 raw length   u64 chunk size   u64 chunk count
//   u64 packed length of each chunk
//   version 2:     the BLAKE2b-128 of each chunk's raw bytes, 16 bytes each
//   if flags & 1:  u64 length, then a zstd frame holding the rank table -
//                  width (1 byte), count (u32), count values of that width
//   the chunks, each a mode byte and a zstd frame
// Weights have nothing 32 MiB back worth finding; text has.  MEASURED on
// 102 MiB of JSONL: 27 076 686 bytes in 32 MiB chunks against 25 707 156
// as one zstd -22 frame, 5.3 % given away to the cut, and 3.6 % on a token
// stream.
//
// The honest way to decide would be to try both, and that was tried: the
// same 64 MiB as one frame and as two differ by 0.1 % at zstd -3 and by
// 1.1 % at -19.  The loss only appears with the window -22 uses, so no
// cheap trial sees it.  What a cheap trial does see is which KIND of data
// this is - weights pack to 0.93-0.98 of themselves at zstd -3, text and
// token ids to 0.2-0.4 - so anything under 0.6 gets chunks four times the
// size.  The decoder reads the chunk size from the header and does not
// care.
size_t tsr_chunk_size(const u8 *d, size_t n) {
    if (n <= TSR_CHUNK) return TSR_CHUNK;
    const size_t look = 4u << 20;
    const u8 *mid = d + (((n - look) / 2) & ~(size_t)7);
    const size_t z = zstd_compress("zstd3", mid, look, 1).size();
    return (double)z < (double)look * 0.6 ? 4 * TSR_CHUNK : TSR_CHUNK;
}

// The rank table as it lies in the container: width, count, the values.
Byte tsr_table(const TsrRanks &ranks) {
    Byte t;
    const u32 cnt = (u32)ranks.by_rank.size();
    t.push_back((u8)ranks.width);
    for (int k = 0; k < 4; k++) t.push_back((u8)(cnt >> (8 * k)));
    for (u32 v : ranks.by_rank)
        for (int k = 0; k < ranks.width; k++) t.push_back((u8)(v >> (8 * k)));
    return zstd_compress("zstd22", t.data(), t.size(), 1);
}

// Everything before the chunks: the header, the chunk lengths, the sums,
// the table.  The sums are for the reader that streams: a file's one
// checksum is a single thread at 2 s/GiB, and with a sum on every chunk
// the chunks are checked where they are decoded, on every core.
Byte tsr_head(u64 n, u64 CH, const std::vector<u64> &lens, const Byte &sums, const Byte *table) {
    // HZ_TSR_V1=1 writes the container as it was before the sums: for the
    // test that a version 1 archive is still read.
    const bool v1 = getenv("HZ_TSR_V1") != nullptr;
    Byte out;
    out.insert(out.end(), TSR_MAGIC, TSR_MAGIC + 5);
    out.push_back(v1 ? 1 : TSR_VER);
    out.push_back(TSR_BE_ZSTD22);
    out.push_back(table ? TSR_FLAG_RANKS : 0);
    auto u64v = [&](u64 v) { for (int i = 0; i < 8; i++) out.push_back((u8)(v >> (8 * i))); };
    u64v(n);
    u64v(CH);
    u64v((u64)lens.size());
    for (u64 l : lens) u64v(l);
    if (!v1) out.insert(out.end(), sums.begin(), sums.end());
    if (table) { u64v((u64)table->size()); out.insert(out.end(), table->begin(), table->end()); }
    return out;
}

// One chunk, queued at the memory gate.  zstd -22 keeps its match finder's
// tables per chunk, and they are not small: MEASURED, 920 MiB peak packing
// 256 MiB on one thread and 3 992 MiB on eight, so about 440 MiB a thread.
// Twenty-four of those is more than this machine has free on an ordinary
// day, so the chunks queue at the same gate as the context mixers.  The
// decoder needs none of it and is not gated.
Byte tsr_chunk_gated(const u8 *d, size_t n, size_t CH, size_t i, int stride, const TsrRanks &ranks, u8 *sum) {
    const u64 need = TSR_PACK_NEED * (CH / TSR_CHUNK);
    const size_t off = i * CH;
    blake2b128(d + off, std::min(CH, n - off), sum);
    Hold memory(nvcm_gate, need), place(job_gate, 1);
    return tsr_chunk_pack(d + off, std::min(CH, n - off), stride, &ranks);
}

Byte tsr_compress(const u8 *d, size_t n, int threads, int stride) {
    const size_t CH = tsr_chunk_size(d, n);
    const size_t K = n ? (n + CH - 1) / CH : 0;
    TsrRanks ranks;
    if (stride <= 0) tsr_ranks_choose(d, n, ranks);
    std::vector<Byte> parts(K); Byte sums(K * 16);
    shard_parallel(K, threads, [&](size_t i) { parts[i] = tsr_chunk_gated(d, n, CH, i, stride, ranks, &sums[i * 16]); });
    // A table no chunk wanted is not shipped.
    bool used = false;
    for (const Byte &c : parts) if ((c[0] & TSR_TOK) && c[0] != TSR_JSL) used = true;
    Byte table;
    if (used) table = tsr_table(ranks);
    std::vector<u64> lens(K);
    for (size_t i = 0; i < K; i++) lens[i] = parts[i].size();
    Byte out = tsr_head((u64)n, (u64)CH, lens, sums, used ? &table : nullptr);
    for (Byte &c : parts) { out.insert(out.end(), c.begin(), c.end()); Byte().swap(c); }
    return out;
}

// The same container written a window of chunks at a time: for a block that
// is a map of a file larger than memory.  The head is written blank, the
// chunks behind it as they are packed, and the head again once their
// lengths are known.  One difference from tsr_compress: whether any chunk
// uses the rank table is known only after the last, and the table lies in
// front of the first - so when a table was chosen it is shipped, used or
// not.  The decoder cannot tell the two writers apart.
u64 tsr_compress_to(const u8 *d, size_t n, int threads, FILE *out, const std::string &what) {
    const size_t CH = tsr_chunk_size(d, n);
    const size_t K = n ? (n + CH - 1) / CH : 0;
    TsrRanks ranks;
    tsr_ranks_choose(d, n, ranks);
    Byte table; if (ranks.width) table = tsr_table(ranks);
    std::vector<u64> lens(K, 0); Byte sums(K * 16);
    const Byte blank = tsr_head((u64)n, (u64)CH, lens, sums, ranks.width ? &table : nullptr);
    const off_t start = ftello(out);
    if (start < 0) throw Error(what + ": cannot seek");
    write_checked(out, blank.data(), blank.size(), what);
    u64 total = blank.size();
    // The window: what the free memory carries of packed chunks and their
    // packers' tables together, a chunk per thread at most.
    const int want = threads > 0 ? threads : (int)std::max(1u, std::thread::hardware_concurrency());
    const size_t win = (size_t)std::max<u64>(1, std::min<u64>((u64)want,
        free_memory() / 2 / (TSR_PACK_NEED * (CH / TSR_CHUNK) + 2 * (u64)CH)));
    for (size_t base = 0; base < K; base += win) {
        const size_t cnt = std::min(win, K - base);
        std::vector<Byte> parts(cnt);
        shard_parallel(cnt, threads, [&](size_t i) { parts[i] = tsr_chunk_gated(d, n, CH, base + i, 0, ranks, &sums[(base + i) * 16]); });
        for (size_t i = 0; i < cnt; i++) {
            write_checked(out, parts[i].data(), parts[i].size(), what);
            lens[base + i] = parts[i].size(); total += parts[i].size();
        }
    }
    const Byte head = tsr_head((u64)n, (u64)CH, lens, sums, ranks.width ? &table : nullptr);
    if (fseeko(out, start, SEEK_SET) != 0) throw Error(what + ": cannot seek");
    write_checked(out, head.data(), head.size(), what);
    if (fseeko(out, 0, SEEK_END) != 0) throw Error(what + ": cannot seek");
    return total;
}

// The container's head, read and checked: where every chunk lies and what
// it unpacks to, before a byte of any chunk is believed.
struct TsrPlan { u64 raw = 0, chunk = 0, K = 0; std::vector<u64> clen, coff; TsrRanks ranks; const u8 *sums = nullptr; };

void tsr_open(const u8 *d, size_t n, u64 raw_len, TsrPlan &P) {
    if (n < TSR_HDR || memcmp(d, TSR_MAGIC, 5))
        throw Error("tsr: broken container");
    if (d[5] != 1 && d[5] != TSR_VER) throw Error("tsr: unknown container version");
    const size_t per = d[5] >= 2 ? 24 : 8;      // of the table, a chunk: its length, and from version 2 its sum
    if (d[6] != TSR_BE_ZSTD22) throw Error("tsr: unknown backend");
    if (d[7] & ~TSR_FLAG_RANKS) throw Error("tsr: unknown container flags");
    size_t i = 8;
    auto u64v = [&]() { u64 v = 0; for (int k = 0; k < 8; k++) v |= (u64)d[i + k] << (8 * k); i += 8; return v; };
    const u64 raw = P.raw = u64v(), chunk = P.chunk = u64v(), K = P.K = u64v();
    std::vector<u64> &clen = P.clen, &coff = P.coff; TsrRanks &ranks = P.ranks;
    if (raw_len && raw != raw_len) throw Error("tsr: length disagrees with the register");
    // The chunk size is the writer's choice between two, and the reader
    // allocates by it: nothing above the larger is believed.  The count is
    // worked out without adding to `raw`, which a chunk size near 2^64
    // wrapped to "no chunks at all".
    if (!chunk || chunk > 4 * (u64)TSR_CHUNK || K != raw / chunk + (raw % chunk != 0) || K > (n - i) / per)
        throw Error("tsr: implausible chunk table");
    clen.resize(K); coff.resize(K);
    for (u64 k = 0; k < K; k++) clen[k] = u64v();
    if (per == 24) { P.sums = d + i; i += (size_t)K * 16; }
    if (d[7] & TSR_FLAG_RANKS) {
        if (n - i < 8) throw Error("tsr: the rank table is cut short");
        const u64 tl = u64v();
        if (tl > n - i) throw Error("tsr: the rank table overruns the container");
        // The frame says how large the table is; the largest honest one is
        // 2^24 four-byte values, and nothing beyond that is allocated for.
        const unsigned long long claim = ZSTD_getFrameContentSize(d + i, tl);
        if (claim == ZSTD_CONTENTSIZE_UNKNOWN || claim == ZSTD_CONTENTSIZE_ERROR ||
            claim < 5 || claim > 5 + (u64)TSR_RANK_MAX * 4)
            throw Error("tsr: implausible rank table");
        Byte t = zstd_decompress(d + i, tl, claim);
        i += tl;
        const int w = t.size() >= 5 ? t[0] : 0;
        const u32 cnt = t.size() >= 5 ? (u32)t[1] | (u32)t[2] << 8 | (u32)t[3] << 16 | (u32)t[4] << 24 : 0;
        if ((w != 2 && w != 4) || cnt > TSR_RANK_MAX || t.size() != 5 + (u64)cnt * w)
            throw Error("tsr: broken rank table");
        ranks.width = w;
        ranks.by_rank.resize(cnt);
        for (u32 k = 0; k < cnt; k++) ranks.by_rank[k] = tsr_elem(t.data() + 5 + (size_t)k * w, w);
    }
    u64 pos = i;
    for (u64 k = 0; k < K; k++) {
        if (clen[k] < 1 || clen[k] > n - pos) throw Error("tsr: chunk lengths overrun the container");
        coff[k] = pos; pos += clen[k];
    }
    if (pos != n) throw Error("tsr: lengths do not match the container");
}

void tsr_chunk_decode(const u8 *d, const TsrPlan &P, size_t k, u8 *to);

// Chunk k of an opened container into `to`, which has room for its raw
// length; with `check`, compared with its sum where the container has one.
void tsr_chunk_unpack(const u8 *d, const TsrPlan &P, size_t k, u8 *to, bool check) {
    tsr_chunk_decode(d, P, k, to);
    if (check && P.sums) {
        u8 h[16]; blake2b128(to, (size_t)std::min<u64>(P.chunk, P.raw - k * P.chunk), h);
        if (memcmp(h, P.sums + k * 16, 16)) throw Error("tsr: a chunk does not match its sum");
    }
}

void tsr_chunk_decode(const u8 *d, const TsrPlan &P, size_t k, u8 *to) {
    const std::vector<u64> &clen = P.clen, &coff = P.coff; const TsrRanks &ranks = P.ranks;
    const u64 rlen = std::min<u64>(P.chunk, P.raw - k * P.chunk);
    {
        const u8 mode = d[coff[k]];
        if (mode & TSR_TOK) {
            const int w = mode & ~TSR_TOK;
            if (!ranks.width || w != ranks.width) throw Error("tsr: a chunk asks for a rank table that is not there");
            // A rank is at most five bytes, so the packed chunk has a ceiling.
            Byte e = zstd_decompress(d + coff[k] + 1, clen[k] - 1, (rlen / w) * 5 + rlen % w + 1);
            tsr_rank_decode(e.data(), e.size(), ranks, to, rlen);
            return;
        }
        if (mode == TSR_JSL) {
            // The split chunk is the raw one plus its bookkeeping, and the
            // frame says how large; anything claiming more than twice the
            // chunk is not one of ours.
            const unsigned long long claim = ZSTD_getFrameContentSize(d + coff[k] + 1, clen[k] - 1);
            if (claim == ZSTD_CONTENTSIZE_UNKNOWN || claim == ZSTD_CONTENTSIZE_ERROR ||
                claim < 20 || claim > rlen * 2 + (1u << 20))
                throw Error("tsr: implausible JSON-lines chunk");
            Byte e = zstd_decompress(d + coff[k] + 1, clen[k] - 1, claim);
            jsl_decode(e.data(), e.size(), to, rlen);
            return;
        }
        const int stride = mode;
        if (stride < 1 || stride > 8) throw Error("tsr: implausible element width");
        Byte planes = zstd_decompress(d + coff[k] + 1, clen[k] - 1, rlen);
        if (planes.size() != rlen) throw Error("tsr: chunk has the wrong length");
        if (stride == 1) memcpy(to, planes.data(), rlen);
        else tsr_join(planes.data(), rlen, stride, to);
    }
}

Byte tsr_decompress(const u8 *d, size_t n, u64 raw_len, int threads) {
    TsrPlan P; tsr_open(d, n, raw_len, P);
    Byte out(P.raw);
    // No chunk sums here: a block unpacked into memory is checked file by
    // file as it is written, and once is enough.
    shard_parallel(P.K, threads, [&](size_t k) { tsr_chunk_unpack(d, P, k, out.data() + k * P.chunk, false); });
    return out;
}

// Unpacking a window of chunks at a time and handing the bytes on in order,
// as wts_decompress_to does and for the same reason.  There are two
// windows, one being decoded while the other is written.
// The window of a streamed unpack that checks by chunk: see the table in
// tsr_decompress_to.
inline u64 tsr_window() { return std::min<u64>((u64)1 << 30, std::max<u64>((u64)256 << 20, free_memory() / 16)); }

// Whether to check a streamed container by its chunks' sums: it has to have
// them, and the window has to hold four chunks - with fewer, the one sum
// over the file, computed beside the writing, is the faster check (6.2 s
// against 5.1 s in that table's first column).
bool tsr_has_sums(const u8 *d, size_t n) {
    if (n < TSR_HDR || memcmp(d, TSR_MAGIC, 5) || d[5] < 2) return false;
    u64 chunk; memcpy(&chunk, d + 16, 8);
    return chunk && tsr_window() / chunk >= 4;
}

void tsr_decompress_to(const u8 *d, size_t n, u64 raw_len, int threads, bool check,
                       const std::function<void(const u8 *, size_t)> &sink) {
    TsrPlan P; tsr_open(d, n, raw_len, P);
    const int want = threads > 0 ? threads : (int)std::max(1u, std::thread::hardware_concurrency());
    // How wide a window is decides how many chunks are decoded at once, and
    // a chunk of text or token ids is 128 MiB.  MEASURED on 2.2 GB of token
    // ids, 16 chunks, time and peak memory by window:
    //                     256 MiB   512 MiB   1 GiB     2 GiB
    //   sums by chunk     6.2 s     4.3 s     3.6 s     2.6 s
    //   one sum, whole    5.1 s     5.3 s     5.3 s     6.2 s
    //   peak memory       0.8 GiB   1.7 GiB   3.3 GiB   4.6 GiB
    // With one sum over the file a wider window only waits for the hash.
    // With sums by chunk it is memory for time, so the window is a
    // sixteenth of what is free - a fifth of it at the peak - between
    // 256 MiB and 1 GiB.
    const u64 winb = check && P.sums ? tsr_window() : (u64)256 << 20;
    const size_t win = (size_t)std::max<u64>(1, std::min<u64>((u64)want, winb / P.chunk));
    Byte buf[2]; std::thread out; std::exception_ptr failed; int turn = 0;
    auto settle = [&] { if (out.joinable()) out.join(); if (failed) std::rethrow_exception(failed); };
    try {
        for (u64 base = 0; base < P.K; base += win, turn ^= 1) {
            const size_t cnt = (size_t)std::min<u64>(win, P.K - base);
            const u64 from = base * P.chunk, upto = std::min<u64>(P.raw, (base + cnt) * P.chunk);
            Byte &b = buf[turn];
            b.resize((size_t)(upto - from));
            shard_parallel(cnt, threads, [&](size_t i) { tsr_chunk_unpack(d, P, (size_t)base + i, b.data() + i * P.chunk, check); });
            settle();
            out = std::thread([&sink, &failed, &b] {
                try { sink(b.data(), b.size()); } catch (...) { failed = std::current_exception(); }
            });
        }
        settle();
    } catch (...) { if (out.joinable()) out.join(); throw; }
}

void xz_set_engine(const std::string &e) { xz_engine = e == "fast" ? XZ_FAST : e == "both" ? XZ_BOTH : XZ_SLOW; }

void set_job_limit(int jobs) { job_gate.resize((u64)std::max(1, jobs)); }

bool is_mixer(const std::string &codec) { bool shards; return cm_named(codec, &shards) != nullptr; }

Byte compress(const std::string &codec, const u8 *d, size_t n, int threads,
              int concurrent, size_t shard, int level) {
    if (codec == "ra")   return Byte(d, d + n);
    bool cm;
    Byte mixed = cm_code(codec, "pack", d, n, threads, &cm, shard, level);
    if (cm) return mixed;
    if (codec == "tsr")  return tsr_compress(d, n, threads, 0);
    if (codec == "wts")  return wts_compress(d, n, wts_pack_threads(threads));
    if (codec == "xz9e" || codec == "xz9e-j0" || codec == "xz9e-x86") {
        // The threads asked for were the cores divided by the blocks, which
        // left the last large block of a pack on one core beside twenty
        // idle ones.  The block queues for the cores it can use instead.
        // How many is a matter of its size and of -j alone, never of what
        // happens to be free: the fast encoder cuts the block once a
        // thread, so the count is in the bytes, and the same pack twice
        // has to be the same archive.  liblzma keeps what it was given: it
        // threads only a block larger than its dictionary may be.
        const u64 want = std::min(xz_cores(n), job_gate.size());
        Hold places(job_gate, want);
        const int cores = xz_engine_for(n) == XZ_SLOW ? threads : (int)want;
        // And so no more blocks are in the encoder at once than the queue
        // lets in, which is what the dictionary is sized against: counted
        // as one block a core, seventy PNG blocks were each given a
        // dictionary smaller than themselves, by however much memory was
        // free that minute.
        concurrent = std::min<int>(concurrent, (int)std::max<u64>(1, job_gate.size() / want));
        return xz_compress(d, n, cores, codec == "xz9e-j0" ? 0 : 2, concurrent, codec == "xz9e-x86");
    }
    Hold place(job_gate, 1);
    if (codec == "nvlz") {
        // The GPU codec lives in hzgpu — a separate program, because the
        // Vulkan dependency must not get into nvz. A measurement
        // instrument, not a production path: see the README.
        int exit_code = 0;
        Byte out = run_program(sibling_binary("hzgpu"), {"pack", "--quiet"}, d, n, &exit_code);
        if (exit_code != 0) throw Error("hzgpu pack: exit status " + std::to_string(exit_code));
        return out;
    }
    if (codec == "zstd22") {
        // It may run beside xz (opak-eskalera in archive.cpp), so it queues
        // for memory with it, and takes its place first as xz does: two
        // orders would deadlock.  MEASURED at 8.7 GiB on a 1.3 GB block.
        Hold memory(xz_gate, (2ull << 30) + 5 * (u64)n);
        return zstd_compress(codec, d, n, threads);
    }
    if (codec.rfind("zstd", 0) == 0) return zstd_compress(codec, d, n, threads);
    throw Error("unknown codec: " + codec);
}

Byte decompress(const std::string &codec, const u8 *d, size_t n, u64 raw_len,
                int threads) {
    if (codec == "ra")   return Byte(d, d + n);
    if (codec.rfind("xz9e", 0) == 0) return xz_decompress(d, n, raw_len);
    bool cm;
    Byte mixed = cm_code(codec, "unpack", d, n, threads, &cm);
    if (cm) return mixed;
    if (codec == "nvlz") {
        int exit_code = 0;
        Byte out = run_program(sibling_binary("hzgpu"), {"unpack", "--quiet"}, d, n, &exit_code);
        if (exit_code != 0) throw Error("hzgpu unpack: exit status " + std::to_string(exit_code));
        return out;
    }
    if (codec == "tsr")  return tsr_decompress(d, n, raw_len, threads);
    if (codec == "wts")  return wts_decompress(d, n, raw_len, threads);
    if (codec.rfind("zstd", 0) == 0) return zstd_decompress(d, n, raw_len);
    throw Error("unknown codec: " + codec);
}

// A part being packed holds its planes, its contexts and two candidate
// outputs: about twelve times its 16 MiB at the worst (a record part tried
// both ways).  The pool is cut to what the machine has free rather than left
// to find out.
int wts_pack_threads(int threads) {
    const int want = threads > 0 ? threads : (int)std::max(1u, std::thread::hardware_concurrency());
    const int cap = (int)std::max<u64>(1, free_memory() / 2 / ((u64)192 << 20));
    return std::min(want, cap);
}

// --- the probe --------------------------------------------------------------
std::string choose_codec(const u8 *d, size_t n, bool with_cm, bool with_gpu, int threads,
                         bool opaque, double *xz_margin, bool with_tensor, bool ask_tensor,
                         double cm_margin) {
    if (n == 0) return "ra";

    // Sample eight spots spread through the block: blocks are sorted by
    // extension, so the first megabytes are a single file type and say
    // nothing about the rest.
    Byte probe;
    if (n <= PROBE_BYTES) {
        probe.assign(d, d + n);
    } else {
        const size_t parts = 8, part = PROBE_BYTES / parts;
        probe.reserve(PROBE_BYTES);
        for (size_t i = 0; i < parts; i++) {
            // Aligned to eight bytes, which is every element width that
            // occurs in practice.  An arbitrary start cuts the sample in
            // the middle of a float, and the concatenation then interleaves
            // the planes of eight independently phase-shifted arrays: the
            // high bytes of one part land where the low bytes of the next
            // are expected, and a stride that is plainly there in the block
            // is invisible in the sample.  MEASURED on 64 MiB of fp16 GGUF:
            // unaligned, the probe picked xz at 59 541 679 bytes; aligned,
            // it picks the tensor transform at 56 347 878 - 5.4 % smaller,
            // packed faster, and decoded in under a second instead of five.
            // Alignment costs at most 56 bytes of sample.
            size_t start = (i * (n - part) / (parts - 1)) & ~(size_t)7;
            probe.insert(probe.end(), d + start, d + start + part);
        }
    }
    size_t pn = probe.size();
    // Every rung of the ladder is asked now, each on a thread of its own,
    // while zstd has another and xz is asked here.  They were asked one after another
    // - a minute a class on this machine, with twenty cores idle - and
    // Argus only once DaVinci had won; asked at once the probe takes as
    // long as its slowest question.  The answers and what is done with
    // them are the same, so the archive is the same bytes.
    std::future<size_t> rung_asked[CM_RUNGS];
    if (with_cm)
        for (size_t i = 0; i < CM_RUNGS; i++)
            if (rung_enabled(CM_LADDER[i]))
                rung_asked[i] = std::async(std::launch::async, rung_probe, std::cref(CM_LADDER[i]),
                                           probe.data(), pn, n > PROBE_BYTES ? 4 : 1);
    // Outside mode `modell` the tensor container is one candidate among the
    // others: token ids and JSON lines are where it beats xz, and it decodes
    // like zstd.  The rank table is fitted to the sample, as it would be to
    // the block, and counted.
    std::future<size_t> tensor_asked;
    if (ask_tensor && !with_tensor && !opaque)
        tensor_asked = std::async(std::launch::async, [&] {
            TsrRanks ranks;
            tsr_ranks_choose(probe.data(), pn, ranks);
            const Byte c = tsr_chunk_pack(probe.data(), pn, 0, &ranks);
            return c.size() + ((c[0] & TSR_TOK) && c[0] != TSR_JSL ? tsr_table(ranks).size() : 0);
        });
    auto zstd_asked = std::async(std::launch::async, [&] { return zstd_compress("zstd19", probe.data(), pn, 1).size(); });

    // xz on the sample is the probe's most expensive item. Two measured
    // cuts:
    //
    //   Opaque blocks skip xz here: they go to the two-step rule
    //   (opak-eskalera), which settles the matter on the whole block, so
    //   an xz pass on the sample is wasted. On the gif corpus it was 4 of
    //   10 seconds.
    //
    //   The pb variant is decided on a tenth of the sample. pb is a local
    //   property — the data's word length — and shows in half a megabyte
    //   as well as in four; deciding on the full sample doubled the
    //   probe's cost with no better answer.
    size_t xb = 0;
    bool j0 = false, x86 = false;
    // Mode `modell` promises a fast decoder, and xz is not one: MEASURED on
    // 64 MiB of fp16 weights, xz -9e unpacks at 18 MiB/s where zstd unpacks
    // the same bytes at 300-600.  A mode whose contract is the unpack time
    // does not get to spend it on two percent of size, so xz is not asked.
    if (!opaque && !with_tensor) {
        const size_t pbn = std::min<size_t>(pn, 512u << 10);
        const size_t a = xz_slow(probe.data(), pbn, 1, 2).size();
        const size_t b0 = xz_slow(probe.data(), pbn, 1, 0).size();
        j0 = b0 < a;
        // The sample is judged by the encoder that will write the block:
        // the fast one is a percent behind liblzma and takes a tenth of
        // its five seconds here, which was a quarter of a 72 MiB pack.
        auto sample = [&](u32 pb, bool f) {
            return (xz_engine == XZ_FAST && pn >= XZ_FAST_FROM
                        ? xz_fast(probe.data(), pn, std::clamp(threads, 1, 4), pb, 1, f)
                        : xz_slow(probe.data(), pn, 1, pb, 1, f)).size();
        };
        xb = sample(j0 ? 0 : 2, false);
        // Code is asked a second time with the x86 filter, and the filter
        // has to win a percent to be worth a pass on the way back.
        if (x86_pays(probe.data(), pn)) {
            const size_t fb = sample(2, true);
            if ((double)fb < (double)xb * 0.99) { xb = fb; x86 = true; j0 = false; }
        }
    }
    const size_t zb = zstd_asked.get();
    // Reference the expensive codecs must beat. With xz skipped (opaque
    // blocks) zstd stands in; spelled out because `std::min(zb, xb)` with
    // xb == 0 silently made the threshold unbeatable.
    size_t cheap_ref = xb ? std::min(zb, xb) : zb;
    // The container has to be 2 % under both to be taken: it is a transform
    // to undo, and where it only ties, the plain stream is the better file.
    const size_t tb = tensor_asked.valid() ? tensor_asked.get() : 0;
    const bool tensor_leads = tb && (double)tb < (double)cheap_ref * 0.98;
    if (tensor_leads) cheap_ref = tb;

    // The tensor candidate (mode `modell` only).  It is asked FIRST and
    // separately from the ladder, because it answers a different question:
    // not "is a stronger model worth it" but "is this block an array of
    // fixed-width numbers".  tsr_stride() returns 0 when the planes look
    // alike, which is what quantised weights do, and then nothing is
    // compressed on spec at all.
    //
    // The comparison is against the SAME backend without the transform, so
    // what is measured is the transform and not zstd -22 versus zstd -19.
    // That is the only honest way to decide it: if de-interleaving does not
    // beat leaving the bytes alone, the archive should not carry a
    // transform it has to undo.
    if (with_tensor) {
        const int stride = tsr_stride(probe.data(), pn);
        if (stride > 0) {
            const size_t flat = zstd_compress("zstd22", probe.data(), pn, 1).size();
            const size_t tb = tsr_chunk_pack(probe.data(), pn, stride, nullptr).size();
            if (tb < flat && (double)tb < (double)cheap_ref * CM_MARGIN) {
                if (xz_margin) *xz_margin = 1.0;
                return "tsr";
            }
        }
    }
    // The context-mixing candidates are the rungs of CM_LADDER.  DaVinci is
    // the dearest of the two that are probed and is measured well under the
    // hzcm it was added above:
    //
    //     corpus kod   58 196 050 B   hzcm 7 582 604 -> dvz 6 977 715   -8.0 %
    //     corpus logg 238 699 136 B   hzcm 10 365 874 -> dvz 9 311 997  -10.2 %
    //
    // and on the standard corpora, -9.6 % on Silesia and -5.3 % on enwik8.
    // Winning everywhere measured is not the same as being worth its time
    // everywhere, which is why hzcm is still asked: an archive is a mixture
    // of content, and a block where the dearer model gains almost nothing is
    // a block the cheaper model should keep.
    //
    // The probe is run with the real codecs rather than with a cheap one and
    // a scaling factor, because it can afford to be: the probe answer is
    // cached per content class (see archive.cpp), not taken per block, so
    // the extra cost is about twelve seconds per class on this machine - a
    // handful of classes in an archive, against pack times in the minutes.
    // An estimate would have been cheaper and would have had to carry a
    // constant nobody could re-derive later.
    //
    // Both of the two lower rungs are probed, hzcm as well as DaVinci.  A
    // ladder that only asked the dearest model would make hzcm a formality
    // reachable through --codec and nothing else; asking both is what lets
    // the margin below send a block back down to the cheaper model.  Argus
    // is NOT probed here: it writes DaVinci's bytes wherever it finds no
    // structure, so there is nothing to learn from it until DaVinci has
    // won, and its answer is read one rung further down in the code.
    size_t rung_bytes[CM_RUNGS] = {0};
    for (size_t i = 0; i < CM_RUNGS; i++)
        if (rung_asked[i].valid()) rung_bytes[i] = rung_asked[i].get();
    // What the ladder achieved at all, for the gate against zstd and xz. It
    // is the BEST of the rungs and not hzcm's own figure: DaVinci is
    // measured 8-10 % under hzcm, so a block where only DaVinci clears the
    // threshold is a real case, and chaining the gates would have thrown it
    // away before DaVinci was ever consulted.
    size_t cb = 0;
    for (size_t i = 0; i + 1 < CM_RUNGS; i++)
        if (rung_bytes[i] && (!cb || rung_bytes[i] < cb)) cb = rung_bytes[i];
    size_t gb = 0;
    if (with_gpu) {
        int exit_code = 0;
        try {
            Byte g = run_program(sibling_binary("hzgpu"), {"pack", "--quiet"},
                                 probe.data(), pn, &exit_code);
            if (exit_code == 0) gb = g.size();
        } catch (...) { gb = 0; }
    }
    size_t best = cheap_ref;
    if (cb) best = std::min(best, cb);
    if (gb) best = std::min(best, gb);
    // The margin against the xz candidate: 0 means "xz was as good or
    // better", 0.15 means "the winner was 15 % smaller than xz on the
    // sample".
    if (xz_margin) *xz_margin = xb ? (double)(xb - best) / (double)xb : 0.0;

    // Three outcomes, not two — see the comment in src/hz.py: half a
    // percent of 2.9 GB of film is fourteen megabytes, and a cheap codec
    // takes them for free.
    if ((double)best > pn * 0.998) return "ra";
    if ((double)best > pn * 0.98)  return "zstd3";
    // Every context mixer is far more expensive than zstd; require a real
    // margin on the sample before any of them is chosen at all.
    if (cb && (double)cb < cheap_ref * cm_margin) {
        // The ladder has won the block; now which rung.  Climb from the
        // cheapest, and step up only where the dearer model is 2 % under the
        // one held - so hzcm keeps a block DaVinci barely improves, and
        // DaVinci keeps a block Argus barely improves. A rung that failed to
        // produce a stream is 0 and is simply not climbed to.
        size_t held = 0;
        const CmRung *chosen = nullptr;
        for (size_t i = 0; i + 1 < CM_RUNGS; i++) {
            if (!rung_bytes[i]) continue;
            if (!chosen || (double)rung_bytes[i] < (double)held * cm_margin) {
                held = rung_bytes[i];
                chosen = &CM_LADDER[i];
            }
        }
        // The top rung is asked last and only if DaVinci below it was taken.
        // Argus is DaVinci plus a parser, costs 1.4-1.5x its time, and writes
        // the same bytes where it finds no structure - so there is nothing to
        // learn from probing it earlier, and it is taken only where the
        // sample says the parser earns that time: 2 % under DaVinci.
        // MEASURED upstream on 125 structured files it never saw: -6.47 %;
        // on Silesia's seven binary files: 0 bytes of difference, which is
        // the case this margin sends back to DaVinci.  HZ_NO_ARGUS=1 takes
        // the question away, for comparing the two on a whole archive.
        //
        // MEASURED that way, same binary, -j 8, every archive unpacked and
        // compared (2026-12-13; times from a shared machine):
        //
        //   tree                          dvz          agz          pack s
        //   125 structured files, 3.7 MB    318 807      301 248  -5.5 %   30 -> 60
        //   corpus/kod, 58 MB             6 884 591    6 587 175  -4.3 %  162 -> 254
        //   corpus/silesia, 212 MB       40 171 012   39 898 459  -0.7 %  176 -> 264
        //
        // The last row is the one to argue with: half as long again for
        // 0.7 %, because one of Silesia's two blocks is text enough to pass
        // the 2 % test on its sample and the other half of the block is not
        // structured at all.  Mode `small` promises the smallest archive and
        // gets it; anyone who would rather have the time sets HZ_NO_ARGUS.
        const CmRung &top = CM_LADDER[CM_RUNGS - 1];
        if (chosen && strcmp(chosen->codec, "dvz") == 0 && rung_enabled(top)) {
            const size_t ab = rung_bytes[CM_RUNGS - 1];
            if (ab && (double)ab < (double)held * cm_margin) return top.codec;
        }
        if (chosen) return chosen->codec;
    }
    // nvlz needs a margin for the same reason.
    if (gb && (double)gb < cheap_ref * 0.98) return "nvlz";
    // Opaque yet compressible is ambiguous at sample scale: film and
    // archives-of-archives look the same in 4 MiB — both entropy-coded and
    // locally dense. Only compressing the whole block separates them:
    // film's ratio stops at a percent or so, between-file similarity in
    // archives yields tens. The probe therefore answers "escalate":
    // compress the block cheaply for real, and pay for zstd22 only once
    // the cheap pass has proven there is something to collect (report
    // section 4.2).
    // Everything compressible in mode `modell` goes into the tensor
    // container, whether or not any chunk ends up de-interleaved.  The
    // container is what makes one huge file parallel: a block that fell
    // through to a plain zstd frame here packed on one core for 136 s
    // (MEASURED, 256 MiB of Q5_K) and would unpack on one core too.  Inside
    // it every chunk gets zstd's strongest setting - the pack time is the
    // cheap side of this mode, and the decoder does not care which level
    // wrote the frame.
    if (with_tensor || tensor_leads) return "tsr";
    if (opaque) return "opak-eskalera";
    if (!xb || (double)xb >= zb * 0.995) return "zstd19";
    return x86 ? "xz9e-x86" : j0 ? "xz9e-j0" : "xz9e";
}

std::string xz_variant(const u8 *d, size_t n) {
    // A small contiguous sample is enough: pb is a local property. It is
    // taken from the middle to avoid file headers at the start of the block.
    const size_t pn = std::min<size_t>(n, 1u << 20);
    const size_t start = (n - pn) / 2;
    size_t a = xz_slow(d + start, pn, 1, 2).size();
    size_t b = xz_slow(d + start, pn, 1, 0).size();
    if (x86_pays(d + start, pn)
        && (double)xz_slow(d + start, pn, 1, 2, 1, true).size() < (double)std::min(a, b) * 0.99)
        return "xz9e-x86";
    return b < a ? "xz9e-j0" : "xz9e";
}

}  // namespace hz
