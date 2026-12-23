// SPDX-License-Identifier: GPL-2.0-only
//
// nvz archive container: pack, unpack, verify, list, and the register
// readers/writers (v1 JSON, binary v2/v3).
//
// Layout:
//
//   "NVPACK\x01" | block 0 | block 1 | ... | register | <u64 offset, u64 raw len>
//
// The container matches the Python implementation on purpose: an archive it
// wrote must unpack with this binary. Only the register differs — Python
// writes JSON, this writes binary v2/v3. The reader keys on the first byte:
// '{' is v1, "NVZREG2" is v2 and v3.
//
// Format-frozen strings (see the language note in nvz.hpp): block class
// names written into registers are the original Swedish words and must stay
// byte-identical forever — "text", "binar" (binary), "opak" (opaque),
// "png", "jpeg", "png-ra" (unfolded PNG filter rows), "png-rest" (PNG
// skeleton), "jpeg-kropp" (JPEG body), "jpeg-rest" (JPEG header), and
// "blandat" (mixed, from --no-classing). Codec names likewise. The probe
// sentinels ("probe", "probe-cm", "probe-gpu", "opak-eskalera") never reach
// disk and are free to change.
#include <memory>
#include <map>
#include "archive.hpp"
#include <set>
#include "codec.hpp"
#include "tree.hpp"
#include "json.hpp"
#include "transform.hpp"
#include "os.hpp"
#include "names.hpp"
#include <cstring>
#include <algorithm>
#include <future>
#include <thread>
#include <atomic>
#include <mutex>
#include <ctime>
#include <functional>
#include <array>
#include <chrono>
#include <cerrno>

namespace hz {
namespace {

const u8 MAGIC[7] = {'N','V','P','A','C','K',1};
const char REG2[8] = {'N','V','Z','R','E','G','2','\0'};

// Codec per class and mode. "probe": the block decides by compressing a
// sample with each candidate; "probe-cm" adds nvcm as a candidate. The
// table is the Python implementation's MODES table, verbatim.
std::map<std::string, std::string> mode_codecs(const std::string &mode) {
    if (mode == "fast")
        return {{"text","zstd3"},{"binar","zstd3"},{"png-ra","zstd3"},{"png-rest","zstd3"},
                {"jpeg-rest","zstd3"},{"jpeg-kropp","ra"},{"jpeg","ra"},{"opak","ra"},
                {"png","zstd3"}};
    if (mode == "normal")
        return {{"text","probe"},{"binar","probe"},{"png-ra","probe"},{"png-rest","zstd19"},
                {"jpeg-rest","zstd19"},{"jpeg-kropp","ra"},{"jpeg","probe"},{"opak","probe"},
                {"png","probe"}};
    if (mode == "gpu")
        // Like normal, but nvlz competes for every block. Measurement
        // instrument only: on this machine it never wins a block (see
        // README).
        return {{"text","probe-gpu"},{"binar","probe-gpu"},{"png-ra","probe-gpu"},
                {"png-rest","probe-gpu"},{"jpeg-rest","probe-gpu"},{"jpeg-kropp","ra"},
                {"jpeg","probe"},{"opak","probe"},{"png","probe-gpu"}};
    if (mode == "modell")
        // modell: large arrays of fixed-width numbers - model weights, and
        // anything else shaped like them. The point is the ASYMMETRY. A
        // context mixer would be smaller here and would decode as slowly as
        // it encoded, which is the wrong trade for a file written once and
        // read on every load; so this mode reaches for the tensor transform
        // and an LZ backend instead, and never for the ladder - nor for xz,
        // which decodes twenty times slower than zstd. Every class goes
        // through the same probe: a token dump classifies as binary and a
        // safetensors file opens with a JSON header, so the class says
        // little here, and the tensor candidate declines by itself on
        // anything that is not an array of fixed-width numbers.
        return {{"text","probe-tensor"},{"binar","probe-tensor"},{"png-ra","probe-tensor"},
                {"png-rest","probe-tensor"},{"jpeg-rest","probe-tensor"},{"jpeg-kropp","ra"},
                {"jpeg","probe-tensor"},{"opak","probe-tensor"},{"png","probe-tensor"}};
    // small and ultra: a context mixer wherever it wins the probe. Unfolded
    // image data (png-ra) is too voluminous for one; that class probes
    // zstd/xz.  What ultra does differently is in pack(): one stream per
    // block instead of shards, a larger table, and no margin asked.
    return {{"text","probe-cm"},{"binar","probe-cm"},{"png-ra","probe"},{"png-rest","probe-cm"},
            {"jpeg-rest","probe-cm"},{"jpeg-kropp","ra"},{"jpeg","probe"},{"opak","probe"},
            {"png","probe"}};
}

// Read/write helpers for the binary register.
struct Out {
    Byte d;
    void u8v(u8 v) { d.push_back(v); }
    void u32v(u32 v) { for (int i = 0; i < 4; i++) d.push_back((u8)(v >> (8*i))); }
    void u64v(u64 v) { for (int i = 0; i < 8; i++) d.push_back((u8)(v >> (8*i))); }
    void i64v(i64 v) { u64v((u64)v); }
    void strv(const std::string &s) {
        u32v((u32)s.size());
        d.insert(d.end(), s.begin(), s.end());
    }
    void rawv(const u8 *p, size_t n) { d.insert(d.end(), p, p + n); }
};

struct In {
    const u8 *p, *end;
    void need(size_t n) { if ((size_t)(end - p) < n) throw Error("the register is truncated"); }
    u8 u8v() { need(1); return *p++; }
    u32 u32v() { need(4); u32 v = 0; for (int i = 0; i < 4; i++) v |= (u32)p[i] << (8*i); p += 4; return v; }
    u64 u64v() { need(8); u64 v = 0; for (int i = 0; i < 8; i++) v |= (u64)p[i] << (8*i); p += 8; return v; }
    i64 i64v() { return (i64)u64v(); }
    std::string strv() { u32 n = u32v(); need(n); std::string s((const char*)p, n); p += n; return s; }
    void rawv(u8 *out, size_t n) { need(n); memcpy(out, p, n); p += n; }
};

Byte write_register(const Register &r) {
    Out u;
    u.rawv((const u8*)REG2, 8);
    u.u32v(r.version);
    u.strv(r.root);
    u.u8v(r.flat ? 1 : 0);
    // v3 stores epoch seconds instead of an ISO string (20 bytes -> 8).
    if (r.version >= 3) u.i64v(r.created_epoch);
    else                u.strv(r.created);
    u.u32v((u32)r.blocks.size());
    for (const Block &b : r.blocks) {
        u.u32v(b.index); u.strv(b.cls); u.strv(b.codec);
        u.u64v(b.off); u.u64v(b.clen); u.u64v(b.raw_len);
    }
    u.u32v((u32)r.objects.size());
    // v3 shrank the hash from 16 bytes to 4. Its only job is `nvz -t`,
    // which recomputes it from the unpacked file to catch a mis-assembled
    // archive; that does not need 128 bits. Bit errors in a compressed
    // stream are already caught by the blocks' own checksums (CRC64 in xz,
    // xxhash in zstd); what remains is nvz's own assembly faults — swapped
    // objects, wrong offsets — where any deviation mismatches with
    // probability 1 - 2^-32.
    //
    // The twelve extra bytes were expensive because hashes are random and
    // therefore incompressible: on the code corpus (5 898 objects) they
    // were 94 368 bytes of a 239 049-byte register — 1.1 % of the whole
    // archive, more than the entire distance up to `xz -9e`.
    const size_t hl = r.version >= 3 ? 4 : 16;
    for (const Object &o : r.objects) { u.rawv(o.hash, hl); u.u64v(o.size); }
    for (const Object &o : r.objects) { u.u32v(o.blk); u.u64v(o.off); u.u64v(o.len); }
    // Transformed objects are few; store them separately rather than as
    // empty fields on every row.
    u32 ntr = 0;
    for (const Object &o : r.objects) if (!o.transform.empty()) ntr++;
    u.u32v(ntr);
    for (u32 i = 0; i < r.objects.size(); i++) {
        const Object &o = r.objects[i];
        if (o.transform.empty()) continue;
        u.u32v(i); u.strv(o.transform); u.strv(o.recipe);
        u.u32v(o.rblk); u.u64v(o.roff); u.u64v(o.rlen);
    }
    u.u32v((u32)r.entries.size());
    for (const Entry &p : r.entries) {
        u.strv(p.path); u.u8v((u8)p.kind);
        u.u32v(p.mode); u.i64v(p.mtime_ns);
        if (p.kind == Kind::Link) u.strv(p.target);
        if (p.kind == Kind::File) u.i64v(p.obj);
    }
    return u.d;
}

Register read_register_v2(const u8 *d, size_t n) {
    In in{d + 8, d + n};
    Register r;
    r.version = in.u32v();
    r.root = in.strv();
    r.flat = in.u8v() != 0;
    if (r.version >= 3) {
        r.created_epoch = in.i64v();
        char buf[32] = "";
        struct tm tm{};
        // localtime, not gmtime: v2 wrote local time as a string, and
        // `nvz list` must show the same thing for both formats.
        if (os::local_time(r.created_epoch, &tm)) strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%S", &tm);
        r.created = buf;
    } else {
        r.created = in.strv();
    }
    u32 nb = in.u32v();
    r.blocks.resize(nb);
    for (Block &b : r.blocks) {
        b.index = in.u32v(); b.cls = in.strv(); b.codec = in.strv();
        b.off = in.u64v(); b.clen = in.u64v(); b.raw_len = in.u64v();
    }
    u32 no = in.u32v();
    r.objects.resize(no);
    r.hash_len = r.version >= 3 ? 4 : 16;
    for (Object &o : r.objects) { in.rawv(o.hash, r.hash_len); o.size = in.u64v(); }
    for (Object &o : r.objects) { o.blk = in.u32v(); o.off = in.u64v(); o.len = in.u64v(); }
    u32 ntr = in.u32v();
    for (u32 i = 0; i < ntr; i++) {
        u32 id = in.u32v();
        if (id >= r.objects.size()) throw Error("the register points outside the object list");
        Object &o = r.objects[id];
        o.transform = in.strv(); o.recipe = in.strv();
        o.rblk = in.u32v(); o.roff = in.u64v(); o.rlen = in.u64v();
    }
    u32 np = in.u32v();
    r.entries.resize(np);
    for (Entry &p : r.entries) {
        p.path = in.strv();
        p.kind = (Kind)in.u8v();
        p.mode = in.u32v(); p.mtime_ns = in.i64v();
        if (p.kind == Kind::Link) p.target = in.strv();
        if (p.kind == Kind::File) p.obj = in.i64v();
    }
    return r;
}

// v1: the Python implementation's JSON register. Block positions are not
// stored in v1 but derived from the lengths, in exactly the order the
// objects were appended — same derivation as in src/hz.py. The JSON keys
// are format constants; do not translate.
Register read_register_v1(const std::string &text) {
    Jptr j = parse_json(text);
    Register r;
    r.hash_len = 8;
    r.version = (u32)j->at("version")->as_num();
    r.root = j->at("rot")->as_str();
    r.flat = j->at("platt")->b;
    r.created = j->at("skapad")->as_str();
    for (const Jptr &b : j->at("block")->list) {
        Block bl;
        bl.index = (u32)b->at("i")->as_num();
        bl.cls = b->at("klass")->as_str();
        bl.codec = b->at("kodek")->as_str();
        bl.off = (u64)b->at("off")->as_num();
        bl.clen = (u64)b->at("clen")->as_num();
        bl.raw_len = (u64)b->at("rålen")->as_num();
        r.blocks.push_back(bl);
    }
    const Jptr &o = j->at("objekt");
    const auto &blk = o->at("blk")->list;
    const auto &len = o->at("len")->list;
    const auto &sl  = o->at("s")->list;
    const auto &hl  = o->at("h")->list;
    const Jptr &tr  = o->at("tr");
    r.objects.resize(blk.size());
    std::map<u32, u64> running;
    for (size_t i = 0; i < blk.size(); i++) {
        Object &ob = r.objects[i];
        ob.id = (u32)i;
        ob.blk = (u32)blk[i]->as_num();
        ob.len = (u64)len[i]->as_num();
        ob.size = (u64)sl[i]->as_num();
        const std::string &hx = hl[i]->as_str();
        for (size_t k = 0; k + 1 < hx.size() && k / 2 < 16; k += 2)
            ob.hash[k/2] = (u8)strtoul(hx.substr(k, 2).c_str(), nullptr, 16);
        auto it = tr->obj.find(std::to_string(i));
        if (it != tr->obj.end() && it->second->list.size() >= 3) {
            const auto &t = it->second->list;
            ob.transform = t[0]->as_str();
            ob.rblk = (u32)t[1]->as_num();
            ob.rlen = (u64)t[2]->as_num();
            if (t.size() > 3 && t[3]->k == Jvalue::K::List && t[3]->list.size() == 4)
                ob.recipe = strf("%lld,%lld,%lld,%lld",
                                 (long long)t[3]->list[0]->as_num(),
                                 (long long)t[3]->list[1]->as_num(),
                                 (long long)t[3]->list[2]->as_num(),
                                 (long long)t[3]->list[3]->as_num());
            else if (t.size() > 3 && t[3]->k == Jvalue::K::Str)
                ob.recipe = t[3]->as_str();
            ob.roff = running[ob.rblk];
            running[ob.rblk] = ob.roff + ob.rlen;
        }
        ob.off = running[ob.blk];
        running[ob.blk] = ob.off + ob.len;
    }
    for (const Jptr &p : j->at("poster")->list) {
        Entry e;
        e.path = p->at("p")->as_str();
        e.kind = (Kind)p->at("t")->as_str()[0];
        e.mode = p->has("m") ? (u32)p->at("m")->as_num() : 0644;
        e.mtime_ns = p->at("mt")->as_num();
        if (p->has("mal")) e.target = p->at("mal")->as_str();
        e.obj = p->has("o") ? p->at("o")->as_num() : -1;
        r.entries.push_back(e);
    }
    return r;
}

// Run n tasks on up to the given number of threads. The first exception
// wins and stops the rest at the next task boundary.
void parallel_for(size_t n, int threads, const std::function<void(size_t)> &fn) {
    if (n == 0) return;
    int t = std::max(1, std::min<int>(threads, (int)n));
    std::atomic<size_t> next{0};
    std::vector<std::thread> tr;
    std::mutex err_mutex;
    std::string first_err;
    for (int i = 0; i < t; i++) {
        tr.emplace_back([&] {
            for (;;) {
                size_t k = next.fetch_add(1);
                if (k >= n) return;
                try { fn(k); }
                catch (const std::exception &e) {
                    std::lock_guard<std::mutex> l(err_mutex);
                    if (first_err.empty()) first_err = e.what();
                    next.store(n);
                    return;
                }
            }
        });
    }
    for (auto &x : tr) x.join();
    if (!first_err.empty()) throw Error(first_err);
}

}  // namespace

// --codec accepts the hz-era tool names as input; the register keeps the
// frozen format strings (hz.hpp), so hzcm maps to "nvcm" and so on. The
// frozen name is also still accepted.

// The register stores the frozen nv-era codec strings; the listing shows
// today's tool names. Data unchanged, display honest about what runs.
std::string display_codec(const std::string &c) {
    if (c == "nvcm")   return "hzcm";
    if (c == "nvcm-p") return "hzcm-p";
    if (c == "nvlz")   return "hzlz";
    if (c == "nvz")    return "hzcm";      // pre-rename register spelling
    if (c == "dvz")    return "davinci";
    if (c == "dvz-p")  return "davinci-p";
    if (c == "agz")    return "argus";
    if (c == "agz-p")  return "argus-p";
    if (c == "tsr")    return "tensor";
    if (c == "wts")    return "weights";
    return c;
}

std::string canonical_codec(const std::string &c) {
    if (c == "hzcm")   return "nvcm";
    if (c == "hzcm-p") return "nvcm-p";
    if (c == "hzlz")   return "nvlz";
    if (c == "davinci")   return "dvz";
    if (c == "davinci-p") return "dvz-p";
    if (c == "argus")     return "agz";
    if (c == "argus-p")   return "agz-p";
    if (c == "tensor")    return "tsr";
    if (c == "weights")   return "wts";
    return c;
}

std::string canonical_mode(const std::string &mode) {
    if (mode == "fast"   || mode == "snabb") return "fast";
    if (mode == "normal")                    return "normal";
    if (mode == "smal"   || mode == "liten") return "smal";
    if (mode == "ultra")                     return "ultra";
    if (mode == "gpu")                       return "gpu";
    if (mode == "modell" || mode == "model")  return "modell";
    return "";
}

u64 file_size(const std::string &p) {
    const os::Stat st = os::stat(p, true);
    if (!st) throw Error(p + ": does not exist");
    return st.size;
}

Register read_register(const std::string &archive) {
    u64 n = file_size(archive);
    if (n < sizeof MAGIC + 16) throw Error("Not an hz archive.");
    FILE *f = os::open(archive, "rb");
    if (!f) throw Error(archive + ": cannot open");
    u8 magic[sizeof MAGIC];
    if (fread(magic, 1, sizeof magic, f) != sizeof magic || memcmp(magic, MAGIC, sizeof MAGIC)) {
        fclose(f); throw Error("Not an hz archive.");
    }
    u8 tail[16];
    if (fseeko(f, -16, SEEK_END) != 0 || fread(tail, 1, 16, f) != 16) {
        fclose(f); throw Error("the archive is truncated");
    }
    u64 reg_off = 0, raw_len = 0;
    for (int i = 0; i < 8; i++) reg_off |= (u64)tail[i] << (8*i);
    for (int i = 0; i < 8; i++) raw_len |= (u64)tail[8+i] << (8*i);
    if (n < 16 || reg_off > n - 16) { fclose(f); throw Error("the register points outside the archive"); }
    Byte packed(n - 16 - reg_off);
    if (fseeko(f, (off_t)reg_off, SEEK_SET) != 0 ||
        fread(packed.data(), 1, packed.size(), f) != packed.size()) {
        fclose(f); throw Error("could not read the register");
    }
    fclose(f);
    // The register's compressor is identified by the stream's own magic,
    // not by the version field — that sits inside the register and is
    // unreadable until the register is unpacked. xz starts with
    // FD 37 7A 58 5A 00.
    const bool reg_xz = packed.size() >= 6 && packed[0] == 0xFD && packed[1] == 0x37 &&
                        packed[2] == 0x7A && packed[3] == 0x58 && packed[4] == 0x5A &&
                        packed[5] == 0x00;
    Byte raw = decompress(reg_xz ? "xz9e" : "zstd19", packed.data(), packed.size(), raw_len);
    if (raw.size() >= 8 && !memcmp(raw.data(), REG2, 8)) return read_register_v2(raw.data(), raw.size());
    if (!raw.empty() && raw[0] == '{')
        return read_register_v1(std::string((const char*)raw.data(), raw.size()));
    throw Error("unknown register format");
}

// Files from MAP_FROM up are hashed through a map rather than a copy.  In
// mode `modell` a file from 256 MiB up is a block of its own, which a
// GGUF file is then packed from and unpacked to without ever being whole in
// memory.  Both are packer policy; the reader goes by the register.
//
// HZ_ALONE_FROM=BYTES moves the second threshold, for the tests: the path
// has to be exercised by a file a test suite can afford to make.
const u64 MAP_FROM   = (u64)64 << 20;
const u64 WEIGHTS_FROM = (u64)64 << 10;     // below this a tensor file is not worth a block
// ultra's table for one stream over n bytes, as DaVinci's level: 512 MiB at
// level 6, twice that per level.  MEASURED on enwik8 as one stream, against
// the 21 508 503 bytes mode `small` makes of it in 8 MiB shards:
//
//                 DaVinci       Argus        table     time
//     level 6   19 842 422   19 733 913    512 MiB    497 s
//     level 7   19 523 094                   1 GiB    513 s
//     level 8   19 267 074   19 142 441      2 GiB    521 s
//     level 9   19 076 601                   4 GiB
//
// Level 8 is where it stops: the ninth buys one percent for twice the
// memory, and the unpack needs the same table - at 4 GiB a stream an
// archive of several blocks could no longer run two of them at once.  A
// small block gets a smaller table because it cannot fill a larger one.
int ultra_level(u64 n) { return n > ((u64)48 << 20) ? 8 : n > ((u64)12 << 20) ? 7 : 6; }

u64 alone_from() {
    static const u64 v = [] {
        const char *e = getenv("HZ_ALONE_FROM");
        const u64 n = e ? strtoull(e, nullptr, 10) : 0;
        return n ? n : (u64)256 << 20;
    }();
    return v;
}


// ----------------------------------------------------------------------------
// Packing
// ----------------------------------------------------------------------------
u64 pack(const std::string &root_in, const std::string &archive, const PackOpts &o) {
    auto t0 = std::chrono::steady_clock::now();
    int jobs = o.jobs > 0 ? o.jobs : std::min(24u, std::max(1u, std::thread::hardware_concurrency()));
    auto codecs = mode_codecs(o.mode);
    // The two modes that are after the smallest archive.  ultra goes on
    // where small stops for the sake of the unpack: see the modes in main.cpp.
    const bool ultra = o.mode == "ultra", smallest = ultra || o.mode == "smal";
    wts_set_quick(o.mode == "fast");
    // A second, whole-block pass of xz where the sample could not rank it.
    // It was `smal`'s alone while xz meant liblzma on one thread; the fast
    // encoder makes it cheap enough for `normal` (HZ_COVER=0 measures without).
    const char *cover_env = getenv("HZ_COVER");
    const bool covering = smallest || (o.mode == "normal" && !(cover_env && *cover_env == '0'));
    {   // HZ_XZ overrides, for measuring one encoder against the other.
        const char *e = getenv("HZ_XZ");
        xz_set_engine(e ? e : smallest ? "both" : "fast");
    }
    if (os::WINDOWS && o.mode == "gpu") throw Error("mode gpu is not part of the Windows build");
    const std::string root = os::real_path(root_in);
    if (root.empty()) throw Error(root_in + ": does not exist");
    // Where a name of the tree is read from: see Members in tree.hpp.
    auto at = [&](const std::string &rel) { return tree_path(root, o.top, rel); };
    auto say = [&](const std::string &s) { if (!o.quiet) { printf("%s\n", s.c_str()); fflush(stdout); } };

    size_t skipped = 0;
    std::vector<Entry> entries = scan_tree(root, &skipped, o.top, o.exclude,
        o.root_name == "." ? "" : (o.root_name.empty() ? root.substr(root.find_last_of('/') + 1) : o.root_name) + "/");
    if (o.root_name == "." && !entries.empty()) {   // the scratch root has no mode or time worth keeping
        entries[0].mode = 0755; entries[0].mtime_ns = 0;
    }
    if (skipped)
        fprintf(stderr, "  warning: %zu special files (pipes/sockets/devices) were skipped\n", skipped);

    std::vector<size_t> file_index;
    u64 raw_bytes = 0;
    for (size_t i = 0; i < entries.size(); i++)
        if (entries[i].kind == Kind::File) { file_index.push_back(i); raw_bytes += entries[i].size; }
    say(strf("  %zu entries, %.1f MiB, mode %s%s", entries.size(),
             raw_bytes / 1048576.0, o.mode.c_str(), o.portable ? " (portable)" : ""));

    // --- 1. hash and classify -------------------------------------------------
    std::vector<std::string> classes(file_index.size());
    std::vector<std::array<u8,16>> hashes(file_index.size());
    // The checksum of a file that will be a block of its own, and whose size
    // no other file shares, is not needed yet: it cannot be anyone's
    // duplicate.  It is computed beside the packing instead of before it -
    // BLAKE2b is one thread however many there are, and MEASURED on the
    // 5.85 GB of Qwen3-8B it was 11 s of a 41 s pack during which the other
    // cores had nothing to do.
    std::map<u64, int> of_size;
    for (size_t k = 0; k < file_index.size(); k++) of_size[entries[file_index[k]].size]++;
    std::vector<char> late(file_index.size(), 0);
    for (size_t k = 0; k < file_index.size(); k++) {
        const Entry &p = entries[file_index[k]];
        late[k] = o.mode == "modell" && p.size >= alone_from() && of_size[p.size] == 1;
    }
    struct LateSums {
        std::vector<std::thread> pool; std::atomic<bool> stop{false};
        std::mutex m; std::string err;
        void join() { for (auto &t : pool) if (t.joinable()) t.join(); }
        ~LateSums() { stop = true; join(); }
    } late_sums;
    {
        std::vector<size_t> todo;
        for (size_t k = 0; k < file_index.size(); k++) if (late[k]) todo.push_back(k);
        auto next = std::make_shared<std::atomic<size_t>>(0);
        for (size_t t = 0; t < std::min<size_t>(todo.size(), 4); t++)
            late_sums.pool.emplace_back([&, todo, next] {
                for (;;) {
                    const size_t i = next->fetch_add(1); if (i >= todo.size() || late_sums.stop) return;
                    try {
                        Mapped m(at(entries[file_index[todo[i]]].path));
                        Blake2b sum;
                        for (size_t at = 0; at < m.n && !late_sums.stop; at += (size_t)64 << 20)
                            sum.update(m.p + at, std::min<size_t>((size_t)64 << 20, m.n - at));
                        sum.final(hashes[todo[i]].data());
                    } catch (const std::exception &e) {
                        std::lock_guard<std::mutex> l(late_sums.m);
                        if (late_sums.err.empty()) late_sums.err = e.what();
                    }
                }
            });
    }
    parallel_for(file_index.size(), jobs, [&](size_t k) {
        const Entry &p = entries[file_index[k]];
        // A large file is mapped, not read: what a map holds is page cache
        // the kernel can take back, and a model file may be larger than
        // the memory it is packed in.
        if (p.size >= MAP_FROM) {
            Mapped m(at(p.path));
            if (!late[k]) blake2b128(m.p, m.n, hashes[k].data());
            classes[k] = classify(p.path, m.p, m.n);
            return;
        }
        Byte d = read_file(at(p.path));
        blake2b128(d.data(), d.size(), hashes[k].data());
        classes[k] = classify(p.path, d.data(), d.size());
    });

    // --- 2. dedup -------------------------------------------------------------
    std::vector<Object> objects;
    std::map<std::string, u32> seen;
    for (size_t k = 0; k < file_index.size(); k++) {
        Entry &p = entries[file_index[k]];
        std::string key = late[k] ? "late:" + p.path : hex(hashes[k].data(), 16);
        if (!o.dedup) key += ":" + p.path;
        auto it = seen.find(key);
        if (it == seen.end()) {
            Object ob;
            memcpy(ob.hash, hashes[k].data(), 16);
            ob.size = p.size; ob.cls = classes[k];
            ob.ext = extension_of(p.path);
            ob.source = p.path;
            ob.id = (u32)objects.size();
            seen[key] = ob.id;
            objects.push_back(ob);
            p.obj = (i64)ob.id;
        } else {
            p.obj = (i64)it->second;
        }
    }
    u64 unique = 0;
    for (const Object &ob : objects) unique += ob.size;
    if (o.dedup && raw_bytes > unique)
        say(strf("  dedup: %zu duplicates, %.1f MiB",
                 file_index.size() - objects.size(), (raw_bytes - unique) / 1048576.0));

    // --- 3. sort --------------------------------------------------------------
    // Class first, then extension, then path: similar files land next to
    // each other in the stream.
    std::vector<u32> order(objects.size());
    for (u32 i = 0; i < order.size(); i++) order[i] = i;
    if (o.sort)
        std::sort(order.begin(), order.end(), [&](u32 a, u32 b) {
            const Object &x = objects[a], &y = objects[b];
            if (x.cls != y.cls) return x.cls < y.cls;
            if (x.ext != y.ext) return x.ext < y.ext;
            // Large files first within the group, the rest in path order.
            //
            // A large file builds the dictionary the smaller, similar
            // files then match into — a known heuristic in solid archives.
            // Measured on zlib-ng/corpora: neuro is two volumes of the same
            // scan, 38 and 19 MiB, and path order (19 before 38) cost 2.0 %.
            //
            // The rule must not apply to all files: on the whole group it
            // cost 2.99 % on the code corpus, because a real project tree
            // already has its similarity gathered per directory — `.py`
            // sits with `.py` in the same package — and size order tears
            // that locality apart. The threshold limits the rule to files
            // with a mechanism: only a file large enough to fill a
            // noticeable share of the block's window can serve as the base
            // for the ones that follow. Hence an eighth of the block cap
            // rather than a fixed number — 24 MiB with the default 192 MiB
            // cap.
            //
            // The boundary is measured. At 4 MiB the gif corpus's largest
            // file (7.4 MiB) qualified, moved first, changed the codec
            // probe's sample and cost 0.95 % on that corpus. At an eighth
            // of the cap it falls outside, while neuro's 36 MiB volume —
            // the case the rule exists for — stays inside.
            const u64 DICT_BUILDER = (o.block_cap ? o.block_cap : BLOCK_CAP) / 8;
            const bool xl = x.size >= DICT_BUILDER, yl = y.size >= DICT_BUILDER;
            if (xl != yl) return xl;                       // large before small
            if (xl && x.size != y.size) return x.size > y.size;  // largest first among the large
            return x.source < y.source;
        });
    std::vector<u32> renum(objects.size());
    for (u32 i = 0; i < order.size(); i++) renum[order[i]] = i;
    std::vector<Object> sorted(objects.size());
    for (u32 i = 0; i < order.size(); i++) {
        sorted[i] = objects[order[i]];
        sorted[i].id = i;
    }
    objects.swap(sorted);
    for (Entry &p : entries) if (p.kind == Kind::File && p.obj >= 0) p.obj = renum[p.obj];

    // --- 4. transform and place into blocks -----------------------------------
    // Transforms run in rounds of `jobs` so the sort order survives and
    // memory stays bounded: an unfolded PNG can be a hundred times its file
    // size, and 24 of those in flight fills the machine.
    // A block's bytes are either gathered in `raw` or, for one large file
    // in mode `modell`, mapped straight from the file (see `alone` below).
    struct Building {
        Block b; Byte raw; Mapped map;
        const u8 *data() const { return map.p ? map.p : raw.data(); }
        size_t size() const { return map.p ? map.n : raw.size(); }
    };
    std::vector<Building> blocks;
    std::map<std::string, size_t> open;
    // Opaque blocks are not split at 192 MiB. The cap exists for
    // parallelism, but on opaque data a split is a compression limit:
    // whatever similarity exists sits between files far apart, and two
    // independent blocks cannot match each other by construction (report
    // section 4.2: the whole gain lives in the window). zstd is
    // multithreaded inside the block, so the parallelism survives anyway.
    const u64 cap = o.block_cap ? o.block_cap : BLOCK_CAP;
    // Unfolded image data is split finer in the fast modes. png-ra is PNG
    // filter rows, special in three ways: it is the only class that
    // inflates (a 431 MiB tree becomes 2 GiB of blocks), its similarity
    // sits between neighbouring images rather than hundreds of megabytes
    // away, and it is therefore the class where splitting costs the least
    // ratio per second saved. Measured on the PNG corpus:
    //
    //     192 MiB blocks   261 s   218 956 236 bytes
    //      64 MiB blocks   201 s   221 495 996   (1.30x faster, +1.16 %)
    //      32 MiB blocks   137 s   231 569 236   (1.90x faster, +5.76 %)
    //
    // The best established tool on that corpus is zstd -22 at 257 132 369
    // bytes in 156 s: at 32 MiB nvz is still 9.9 % smaller and faster,
    // which is what `normal` exists for; `small` keeps the full cap and
    // takes the last 5.8 %. The split also keeps memory down: a 32 MiB
    // block gets a 64 MiB dictionary instead of 256, and several encoders
    // then fit at once instead of the memory gate serializing them.
    const bool fast_modes = !smallest;
    auto cap_for = [&](const std::string &cls) {
        if (cls == "opak") return (u64)16 << 30;
        if (cls == "png-ra" && fast_modes && !o.block_cap) return (u64)32 << 20;
        return cap;
    };
    auto place = [&](const std::string &cls_in, const u8 *d, size_t n) {
        // With --no-classing everything lands in one block stream. Objects
        // address their content with (block, offset, length), and unpacking
        // reads only the block's codec and the object's transform tag —
        // never the class — so the merge is invisible there; only the
        // compressor's window notices. Verified bit-exact with PNG- and
        // JPEG-transformed objects in the same block.
        //
        // Side effect when the flag is used for measurement: the merged
        // block is named "blandat" (format string), so the two-step rule
        // for opaque blocks (which keys on the class name below) never
        // fires. Intentional — the ablation measures nvz without tricks —
        // but it makes the row unsuitable as a reference for opaque data.
        const std::string cls = o.class_blocks ? cls_in : std::string("blandat");
        auto it = open.find(cls);
        if (it == open.end() || blocks[it->second].raw.size() >= cap_for(cls)) {
            Building nb;
            nb.b.index = (u32)blocks.size();
            nb.b.cls = cls;
            nb.b.codec = codecs.count(cls) ? codecs[cls] : "probe";
            // Reserve the block's cap up front. Otherwise the vector grows
            // in steps and each step re-copies everything already there —
            // for a block headed for 192 MiB roughly one extra full copy,
            // plus a doubled memory peak during the reallocation. The
            // reservation is virtual memory until the pages are touched, so
            // a block that stays small costs nothing. Opaque blocks
            // (16 GiB cap) get a more careful advance.
            nb.raw.reserve((size_t)std::min<u64>(cap_for(cls), 256u << 20));
            blocks.push_back(std::move(nb));
            open[cls] = blocks.size() - 1;
            it = open.find(cls);
        }
        Building &b = blocks[it->second];
        u64 off = b.raw.size();
        b.raw.insert(b.raw.end(), d, d + n);
        return std::make_tuple(b.b.index, off, (u64)n);
    };

    int png_done = 0, png_all = 0, jpeg_done = 0, jpeg_all = 0;
    const bool do_transform = o.transform && !o.portable;
    // In mode `modell` a large file is a block of its own, mapped and never
    // copied.  Model files are the reason: they run to tens of gigabytes,
    // and a packer that holds the file, its block and its packed form at
    // once needs three times the file in memory.  A GGUF block of this kind
    // is then packed a window of parts at a time straight into the archive
    // (wts_compress_to), so that what the pack needs is the window.
    //
    // In every other mode the same goes for a file of weights, whatever its
    // size: the weight coder reads the tensor table at the head of a block,
    // so the file has to be one.  Which files those are is asked of their
    // first bytes - the coder's own answer, not the name's.
    std::vector<char> weights(objects.size(), 0);
    if (o.mode != "modell" && o.codec.empty() && !o.portable)
        parallel_for(objects.size(), jobs, [&](size_t k) {
            const Object &ob = objects[k];
            if (ob.size < WEIGHTS_FROM || ob.cls == "png" || ob.cls == "jpeg") return;
            const Mapped m(at(ob.source));
            weights[k] = wts_wants(m.p, m.n);
        });
    auto alone = [&](const Object &ob) {
        if (weights[(size_t)(&ob - objects.data())]) return true;
        return o.mode == "modell" && ob.size >= alone_from()
            && !(do_transform && (ob.cls == "png" || ob.cls == "jpeg"));
    };
    for (size_t start = 0; start < objects.size(); start += (size_t)jobs) {
        size_t count = std::min<size_t>((size_t)jobs, objects.size() - start);
        std::vector<std::optional<Unfolded>> result(count);
        std::vector<Byte> raw(count);
        parallel_for(count, jobs, [&](size_t k) {
            Object &ob = objects[start + k];
            if (alone(ob)) return;
            Byte d = read_file(at(ob.source));
            if (d.size() != ob.size) throw Error(ob.source + ": file changed during packing");
            if (do_transform && ob.cls == "png")
                result[k] = png_unfold(d, PNG_INFLATION_CAP);
            else if (do_transform && ob.cls == "jpeg")
                result[k] = jpeg_unfold(d);
            if (!result[k]) raw[k] = std::move(d);
        });
        for (size_t k = 0; k < count; k++) {
            Object &ob = objects[start + k];
            if (alone(ob)) {
                Building nb;
                const std::string cls = o.class_blocks ? ob.cls : std::string("blandat");
                nb.b.index = (u32)blocks.size();
                nb.b.cls = cls;
                nb.b.codec = weights[start + k] ? "wts" : codecs.count(cls) ? codecs[cls] : "probe";
                nb.map = Mapped(at(ob.source));
                if (nb.map.n != ob.size) throw Error(ob.source + ": file changed during packing");
                ob.blk = nb.b.index; ob.off = 0; ob.len = nb.map.n;
                blocks.push_back(std::move(nb));
                continue;
            }
            if (ob.cls == "png") png_all++;
            if (ob.cls == "jpeg") jpeg_all++;
            if (result[k]) {
                const Unfolded &un = *result[k];
                (un.tag == "png" ? png_done : jpeg_done)++;
                ob.transform = un.tag;
                ob.recipe = un.recipe;
                std::tie(ob.rblk, ob.roff, ob.rlen) = place(un.tag + "-rest", un.rest.data(), un.rest.size());
                std::tie(ob.blk, ob.off, ob.len) =
                    place(un.tag == "png" ? "png-ra" : "jpeg-kropp", un.body.data(), un.body.size());
            } else {
                std::tie(ob.blk, ob.off, ob.len) = place(ob.cls, raw[k].data(), raw[k].size());
            }
        }
    }
    if (do_transform && png_all)  say(strf("  png: %d/%d transformed", png_done, png_all));
    if (do_transform && jpeg_all) say(strf("  jpeg: %d/%d transformed", jpeg_done, jpeg_all));
    for (Building &b : blocks) b.b.raw_len = b.size();
    say(strf("  %zu blocks", blocks.size()));

    // --- 5. compress the blocks -----------------------------------------------
    std::vector<Byte> packed(blocks.size());
    std::vector<char> streamed(blocks.size(), 0);
    int per_block = std::max(1, jobs / std::max<int>(1, (int)blocks.size()));
    const int concurrent = std::min<int>((int)blocks.size(), jobs);
    set_job_limit(jobs);

    // The codec probe runs per class, not per block.
    //
    // A probe costs a couple of seconds (zstd19 and xz on 4 MiB) —
    // negligible while a tree produced a handful of blocks. Once unfolded
    // image data started splitting at 32 MiB there were sixty blocks of
    // the same kind of data, and sixty probes with the same answer took
    // over half the pack time: the PNG corpus ran in 191 seconds of which
    // roughly 130 were probes.
    //
    // The class is nvz's answer to "what is this data" — set by the
    // content, and every block in a class carries the same kind of content
    // by construction. So the first block of each class is probed and the
    // rest inherit the answer. This is a simplification: two blocks of
    // class `binar` could in principle want different codecs, but finding
    // out would mean paying the probe sixty times.
    // Token ids and JSON lines turn up in any tree, so every mode that
    // probes asks the tensor container too, of the classes they land in.
    // ultra asks no margin of a context mixer: smaller is taken.
    auto ask_tensor = [&](const std::string &cls) {
        return !o.portable && o.mode != "fast" && o.mode != "gpu" && (cls == "text" || cls == "binar" || cls == "blandat");
    };
    const double cm_margin = ultra ? 1.0 : 0.98;
    std::map<std::string, std::pair<std::string, double>> probe_answer;
    {
        std::vector<size_t> firsts;      // one block per class that needs probing
        std::set<std::string> seen_cls;
        for (size_t k = 0; k < blocks.size(); k++) {
            const std::string cod = o.codec.empty() ? blocks[k].b.codec : o.codec;
            if (cod.rfind("probe", 0) != 0) continue;
            if (!seen_cls.insert(blocks[k].b.cls).second) continue;
            firsts.push_back(k);
        }
        std::vector<std::pair<std::string, double>> answers(firsts.size());
        parallel_for(firsts.size(), jobs, [&](size_t i) {
            Building &b = blocks[firsts[i]];
            const std::string cod = o.codec.empty() ? b.b.codec : o.codec;
            double m = 1.0;
            std::string chosen = choose_codec(b.data(), b.size(), cod == "probe-cm",
                                              cod == "probe-gpu", per_block,
                                              b.b.cls == "opak", &m,
                                              cod == "probe-tensor", ask_tensor(b.b.cls), cm_margin);
            answers[i] = {chosen, m};
        });
        for (size_t i = 0; i < firsts.size(); i++)
            probe_answer[blocks[firsts[i]].b.cls] = answers[i];
    }

    // How much of the archive goes to the context mixers decides how large
    // their shards are, so it is added up before any block is packed.
    u64 mixed = 0;
    for (const Building &b : blocks) {
        const std::string cod = o.codec.empty() ? b.b.codec : o.codec;
        const auto it = probe_answer.find(b.b.cls);
        const bool asked = cod.rfind("probe", 0) == 0 && it != probe_answer.end();
        if (is_mixer(asked ? it->second.first : cod)) mixed += b.size();
    }
    const size_t shard = shard_for(mixed);

    parallel_for(blocks.size(), jobs, [&](size_t k) {
        Building &b = blocks[k];
        std::string cod = o.codec.empty() ? b.b.codec : o.codec;
        double margin = 1.0;      // 1.0: no probe was run
        const bool tensor_probe = cod == "probe-tensor";
        if (cod.rfind("probe", 0) == 0) {
            auto it = probe_answer.find(b.b.cls);
            if (it != probe_answer.end()) { cod = it->second.first; margin = it->second.second; }
            else cod = choose_codec(b.data(), b.size(), cod == "probe-cm",
                                    cod == "probe-gpu", per_block,
                                    b.b.cls == "opak", &margin,
                                    cod == "probe-tensor", ask_tensor(b.b.cls), cm_margin);
        }
        // In mode `modell` the probe speaks for a whole class, but whether
        // a block has a tensor table is a fact about that block: a GGUF
        // file goes to the weight coder and anything else stays with what
        // the probe said, whichever kind the class's first block happened
        // to be.  The weight coder is not asked through the probe at all:
        // the probe judges by zstd on a sample, and quantised weights are
        // exactly the data zstd calls incompressible - MEASURED, a 4.6 MiB
        // GGUF of Q5_K and Q6_K records came back as `zstd3` at x1.02 where
        // the weight coder makes x1.05.  It stores what it cannot shrink,
        // part by part, so nothing is lost by asking it first.  Only a
        // probed answer is revised - a forced --codec is what it says.
        if (o.codec.empty() && tensor_probe) {
            if (wts_wants(b.data(), b.size())) cod = "wts";
            else if (cod == "wts") cod = "tsr";
        }
        // Portable archives may only write {ra, xz9e, xz9e-j0}: what a
        // pure-stdlib Python reader can decode (the lzma module). The probe
        // still ran with its full candidate set — it only guides the choice
        // — but anything that is not raw becomes xz here, with the pb
        // variant settled on a sample. Deliberately slower and sometimes
        // larger: portability is the point, see PackOpts.
        if (o.portable && cod != "ra" && cod.rfind("xz9e", 0) != 0)
            cod = xz_variant(b.data(), b.size());
        // A mapped block for the weight coder is not packed here but while
        // the archive is written, part by part: see step 6.  The same goes
        // for the tensor container, whose chunks are as independent - a
        // training corpus is as likely to outgrow memory as a model is -
        // and for a block that is stored as it is, which needs no memory
        // at all once nobody copies it.
        //
        // Streamed blocks are packed one after another, each on all the
        // cores it has work for - and the tensor container's chunks are
        // large, so a file of a few hundred megabytes is two or three of
        // them.  MEASURED: six such files streamed took 301 s where packed
        // side by side in memory they took 157.  So the tensor container
        // streams from four times the size at which a file becomes a block
        // of its own (1 GiB), where the file itself keeps the cores busy
        // and holding it twice starts to matter.
        if (b.map.p && (cod == "wts" || cod == "ra" || (cod == "tsr" && b.size() >= 4 * alone_from())))
            { b.b.codec = cod; streamed[k] = 1; return; }
        // A context mixer is single-threaded per stream and unpacks no
        // faster than it packs, so a block larger than one shard is cut into
        // several (codec.hpp has the measured trade-off).  --codec hzcm is
        // left alone: the forced name is the single-stream minimum.
        //
        // ultra does not cut: one stream sees the whole block, which is the
        // most one shard can borrow from another, and it is given a table
        // to match.  Blocks still run side by side.
        if (is_mixer(cod) && !ultra && b.size() > shard && !(cod == "nvcm" && !o.codec.empty())) cod += "-p";
        if (cod == "opak-eskalera") {
            // Two questions, and the first one must be cheap.
            //
            // The sample cannot tell film from archives-of-archives: both
            // are entropy-coded and locally dense in 4 MiB (report section
            // 4.2). But "does this block have tens of percent to give?"
            // needs no strong compressor — just an honest pass over the
            // whole block. Measured on the gif corpus:
            //
            //     zstd -3     14 983 720 bytes      68 ms
            //     zstd -19    14 868 267 bytes   4 388 ms
            //     zstd -22    14 867 123 bytes   3 856 ms
            //
            // zstd -3 sees 47.8 of the 48 percentage points available, in
            // a sixtieth of the time — but only when the redundancy is
            // local. On archives-of-archives it sits hundreds of megabytes
            // apart, and plain zstd -3 with its megabyte window saw just
            // 2.6 % of the 33 that existed: the escalation never fired and
            // the archive grew from 248 to 271 MB. The step is therefore
            // zstd3L — the same level with long-distance matching, 27.6 %
            // in the same 725 ms.
            cod = "zstd3L";
            packed[k] = compress(cod, b.data(), b.size(), per_block, concurrent);
            if ((double)packed[k].size() < (double)b.size() * 0.90) {
                // Similarity between files exists, so the window decides:
                // zstd -22 with its 2 GiB window is the right candidate;
                // zstd -19 is dominated and skipped.
                // It runs beside the xz pass below rather than before it;
                // the two are compared in the order they always were.
                auto costly_asked = std::async(std::launch::async, [&] {
                    return compress("zstd22", b.data(), b.size(), per_block, concurrent); });
                Byte lz;
                std::string variant;
                if (covering && !o.portable) {
                    variant = xz_variant(b.data(), b.size());
                    lz = compress(variant, b.data(), b.size(), per_block, concurrent);
                }
                Byte costly = costly_asked.get();
                if (costly.size() < packed[k].size()) {
                    packed[k] = std::move(costly);
                    cod = "zstd22";
                }
                // Mode `small` only: LZMA with a dictionary covering the
                // whole block — the only candidate whose window reaches
                // across an entire opaque block, and exactly the form 7-Zip
                // beat nvz with in section 3.6 of the report. The step is a
                // full extra compression, worth 2.3 % on the archive corpus
                // — affordable only in the mode that exists to be smallest.
                if (!lz.empty() && (double)lz.size() < (double)packed[k].size() * (smallest ? 1.0 : 0.99)) {
                    packed[k] = std::move(lz);
                    cod = variant;
                }
            } else {
                // Film-like: half a percent to collect, not tens. zstd -19
                // takes the per-mille and is both cheaper and better than
                // zstd -22 on such data (film: 557 863 118 bytes in 56 s
                // vs 557 873 791 in 264 s).
                Byte z19 = compress("zstd19", b.data(), b.size(), per_block, concurrent);
                if (z19.size() < packed[k].size()) {
                    packed[k] = std::move(z19);
                    cod = "zstd19";
                }
            }
            // A portable archive must not keep a zstd block even here.
            if (o.portable && cod.rfind("zstd", 0) == 0) {
                std::string variant = xz_variant(b.data(), b.size());
                Byte lz = compress(variant, b.data(), b.size(), per_block, concurrent);
                u64 raw_n = b.size();
                if (lz.size() < raw_n) { packed[k] = std::move(lz); cod = variant; }
                else { if (b.map.p) packed[k].assign(b.data(), b.data() + b.size()); else packed[k] = std::move(b.raw); cod = "ra"; }
            }
        } else if (cod == "ra") {
            // Move the block instead of copying it: the film corpus is
            // 537 MB that was otherwise memcpy'd for nothing, with a
            // matching memory peak.
            if (b.map.p) packed[k].assign(b.data(), b.data() + b.size()); else packed[k] = std::move(b.raw);
        } else {
            const bool pooled = is_mixer(cod) || cod == "tsr" || cod == "wts";   // these queue for cores themselves
            packed[k] = compress(cod, b.data(), b.size(), pooled ? jobs : per_block, concurrent, shard,
                                 ultra ? ultra_level(b.size()) : 0);
            // The sample has a blind spot that costs percent. The probe
            // takes 4 MiB as eight disjoint pieces of the block — the right
            // construction for seeing what the data is, but it tears apart
            // exactly the long-range structure that separates the codecs.
            // Eight pieces from different parts of the block hold no
            // repeats between them, so the probe cannot see what a
            // dictionary covering the whole block can do. Measured on a
            // 120 MiB block from the archive corpus: the probe chose
            // zstd19 and got 100.13 MiB where xz with a covering dictionary
            // gave 91.97 — the probe missed 8 percent.
            //
            // A cheap predictive signal does not work: zstd -3's ratio on
            // the sample vs the whole block does differ (1.016 vs 1.025 on
            // two blocks) but ranks them wrongly, so it cannot replace a
            // measurement.
            //
            // Hence, in mode `small`, where size outranks time, the whole
            // block is re-tried with covering-dictionary xz when the probe
            // chose something else — but only when the probe's lead was
            // thin. On text nvcm wins the probe by tens of percent and
            // wins the whole block too, so unconditional re-checking cost a
            // full xz pass for nothing: enwik8 went from 131 to 259
            // seconds without saving a byte. Where the ranking actually
            // flipped (the archive-corpus block, 8.2 %) the probe's lead
            // was under one percent. The threshold stands at eight percent,
            // with margin on the safe side.
            if (covering && !o.portable && cod.rfind("xz9e", 0) != 0 && cod != "ra"
                && margin < 0.08 && b.size() > (16u << 20)) {
                std::string variant = xz_variant(b.data(), b.size());
                Byte lz = compress(variant, b.data(), b.size(), per_block, concurrent);
                // `normal` also answers for the unpack: xz restores a tenth
                // as fast as zstd, so there it has to earn the block by a
                // percent.  `smal` takes any byte.
                if ((double)lz.size() < (double)packed[k].size() * (smallest ? 1.0 : 0.99)) {
                    packed[k] = std::move(lz);
                    cod = variant;
                }
            }
        }
        b.b.codec = cod;
        Byte().swap(b.raw);
        b.map = Mapped();
    });

    // --- 6. write the archive -------------------------------------------------
    FILE *out = os::open(archive, "wb");
    if (!out) throw Error(archive + ": cannot write");
    // Every write is checked, and an archive that did not finish is removed
    // rather than left behind looking valid. See write_checked in util.cpp:
    // the gzip surface deletes the source after a successful pack, so
    // success must mean the bytes are on disk.
    struct Cleanup {
        const std::string &name; FILE *f; bool done = false;
        ~Cleanup() { if (!done) { if (f) fclose(f); os::remove(name); } }
    } cleanup{archive, out};
    write_checked(out, MAGIC, sizeof MAGIC, archive);
    u64 pos = sizeof MAGIC;
    for (size_t k = 0; k < blocks.size(); k++) {
        blocks[k].b.off = pos;
        if (streamed[k]) {
            const u8 *d = blocks[k].data(); const size_t n = blocks[k].size();
            const std::string &c = blocks[k].b.codec;
            if (c == "wts") blocks[k].b.clen = wts_compress_to(d, n, wts_pack_threads(jobs), out, archive);
            else if (c == "tsr") blocks[k].b.clen = tsr_compress_to(d, n, jobs, out, archive);
            else {                                         // "ra": the file itself, a piece at a time
                for (size_t at = 0; at < n; at += (size_t)64 << 20) write_checked(out, d + at, std::min<size_t>((size_t)64 << 20, n - at), archive);
                blocks[k].b.clen = n;
            }
            blocks[k].map = Mapped();
            pos += blocks[k].b.clen;
            continue;
        }
        blocks[k].b.clen = packed[k].size();
        write_checked(out, packed[k].data(), packed[k].size(), archive);
        pos += packed[k].size();
        Byte().swap(packed[k]);
    }
    Register reg;
    reg.version = 3;                 // v3: short hash, epoch time, selectable register codec
    reg.root = o.root_name.empty() ? root.substr(root.find_last_of('/') + 1) : o.root_name;
    reg.flat = o.flat;
    time_t now = time(nullptr);
    reg.created_epoch = (i64)now;
    char buf[64];
    strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%S", localtime(&now));
    reg.created = buf;
    for (Building &b : blocks) reg.blocks.push_back(b.b);
    // The late checksums are in by now, or are waited for.
    late_sums.join();
    if (!late_sums.err.empty()) throw Error(late_sums.err);
    for (size_t k = 0; k < file_index.size(); k++) if (late[k]) {
        const Entry &p = entries[file_index[k]];
        if (p.obj >= 0) memcpy(objects[(size_t)p.obj].hash, hashes[k].data(), 16);
    }
    reg.objects = objects;
    reg.entries = entries;
    Byte raw = write_register(reg);
    // The register is text and numbers and compresses better with xz than
    // with zstd — 227 048 vs 239 053 bytes on the code corpus. But xz's
    // container is ~60 bytes against zstd's ~13, so on a tiny archive xz
    // loses on its own frame. Both are tried and the smaller wins; the
    // reader keys on the stream's magic. A portable archive skips the zstd
    // candidate: its reader may have no zstd at all.
    Byte reg_x = compress("xz9e", raw.data(), raw.size(), jobs);
    Byte reg_packed;
    if (o.portable) {
        reg_packed = std::move(reg_x);
    } else {
        Byte reg_z = compress("zstd19", raw.data(), raw.size(), jobs);
        reg_packed = reg_x.size() < reg_z.size() ? std::move(reg_x) : std::move(reg_z);
    }
    write_checked(out, reg_packed.data(), reg_packed.size(), archive);
    u8 tail[16];
    for (int i = 0; i < 8; i++) tail[i] = (u8)(pos >> (8*i));
    for (int i = 0; i < 8; i++) tail[8+i] = (u8)(raw.size() >> (8*i));
    write_checked(out, tail, 16, archive);
    close_checked(out, archive, true);
    cleanup.f = nullptr; cleanup.done = true;

    u64 bytes = file_size(archive);
    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    say(strf("  done: %.2f MiB (x%.2f) in %.1fs", bytes / 1048576.0,
             bytes ? (double)raw_bytes / bytes : 0.0, sec));
    return bytes;
}

// ----------------------------------------------------------------------------
// Unpacking
// ----------------------------------------------------------------------------
void unpack(const std::string &archive, const std::string &target, const PackOpts &o) {
    auto t0 = std::chrono::steady_clock::now();
    int jobs = o.jobs > 0 ? o.jobs : std::min(24u, std::max(1u, std::thread::hardware_concurrency()));
    auto say = [&](const std::string &s) { if (!o.quiet) { printf("%s\n", s.c_str()); fflush(stdout); } };
    Register reg = read_register(archive);

    // Create the target directory with parents: `nvz unpack arkiv.nv
    // new/place` must work without new/place existing beforehand.
    std::string built;
    for (size_t i = 0; i <= target.size(); i++) {
        if (i == target.size() || target[i] == '/') {
            if (!built.empty() && !os::make_dir(built, 0755))
                throw Error(built + ": cannot create");
        }
        if (i < target.size()) built += target[i];
    }
    const bool win = windows_names();
    auto known = [&](const std::string &p) { return win ? windows_fold(p) : p; };
    // The register is somebody else's bytes, and it says where files go.
    // A name is taken only if it stays below the target: not absolute, no
    // ".." in it, and not underneath something the same archive creates as
    // a link - the three ways an archive writes where nobody asked it to.
    // And an object is taken only if the block it names is there.
    {
        // A name is taken in one spelling only: components with something
        // in them, none of them "." or "..", no NUL.  "./pivot/x" and
        // "pivot//x" are the same file to the kernel and were different
        // names to the check below - which is how a file got in under a
        // link called pivot.
        auto below = [](const std::string &p) {          // the empty name is the root itself
            if (p.find('\0') != std::string::npos) return false;
            if (p.empty()) return true;
            for (size_t a = 0; a <= p.size();) {
                const size_t b = std::min(p.find('/', a), p.size());
                if (b == a || (b - a == 1 && p[a] == '.') || (b - a == 2 && p[a] == '.' && p[a + 1] == '.')) return false;
                a = b + 1;
            }
            return true;
        };
        if (!reg.flat && reg.root != "." && (reg.root.empty() || reg.root.find('/') != std::string::npos || !below(reg.root)))
            throw Error("the archive names a root outside the target");
        // On Windows a name has more spellings than one, and more ways
        // out: names.hpp has the rules.  A name is then known by its fold.
        if (win && !reg.flat && reg.root != "." && windows_refuses(reg.root))
            throw Error(reg.root + ": " + windows_refuses(reg.root));
        // And a name is taken once.  A link and a file of one name is a
        // file written to wherever the link points.
        std::set<std::string> links, seen;
        for (const Entry &q : reg.entries) {
            if (!below(q.path)) throw Error(q.path + ": the archive names a path outside the target");
            if (win && windows_refuses(q.path)) throw Error(q.path + ": " + windows_refuses(q.path));
            if (q.path.empty() && q.kind != Kind::Dir) throw Error("the archive's root is not a directory");
            if (!seen.insert(known(q.path)).second) throw Error(q.path + ": the archive names it twice");
            if (q.kind == Kind::Link) links.insert(known(q.path));
        }
        if (!links.empty()) for (const Entry &q : reg.entries) {
            for (size_t cut = q.path.find('/'); cut != std::string::npos; cut = q.path.find('/', cut + 1))
                if (links.count(known(q.path.substr(0, cut)))) throw Error(q.path + ": the archive writes through its own link");
            if (win && windows_short_name(q.path))
                throw Error(q.path + ": could be the short name of a link the archive creates");
        }
        for (const Object &ob : reg.objects) {
            if (ob.blk >= reg.blocks.size() || (!ob.transform.empty() && ob.rblk >= reg.blocks.size()))
                throw Error("the register names a block that is not there");
        }
    }
    // A root named "." is no directory of the archive's: its members go
    // straight into the target, and the target keeps its mode and time.
    const bool bare = reg.flat || reg.root == ".";
    // Where an entry goes; empty = nowhere: the root of a bare archive,
    // and a name with no more components than --strip-components takes.
    auto place = [&](const Entry &e) -> std::string {
        std::string name = bare ? e.path : e.path.empty() ? reg.root : reg.root + "/" + e.path;
        for (int k = 0; k < o.strip && !name.empty(); k++) {
            const size_t cut = name.find('/');
            name = cut == std::string::npos ? "" : name.substr(cut + 1);
        }
        return name.empty() ? "" : target + "/" + name;
    };
    say(strf("  %zu entries, %zu blocks", reg.entries.size(), reg.blocks.size()));

    // Members picked by name.  want: 1 = unpack it, 2 = a directory on the
    // way to something picked, created but left without mode and time.
    // Only the blocks the picked files lie in are decoded.
    std::vector<char> want(reg.entries.size(), 1), needed(reg.blocks.size(), 1);
    if (!o.members.empty()) {
        std::vector<std::string> picks;
        for (std::string m : o.members) {
            while (m.size() > 1 && m.back() == '/') m.pop_back();
            if (m.rfind("./", 0) == 0) m = m.substr(2);
            picks.push_back(m);
        }
        std::vector<char> hit(picks.size(), 0);
        for (size_t i = 0; i < reg.entries.size(); i++) {
            const Entry &e = reg.entries[i];
            const std::string name = reg.flat ? archived_name(reg) : reg.root == "." ? e.path
                                   : e.path.empty() ? reg.root : reg.root + "/" + e.path;
            want[i] = 0;
            for (size_t k = 0; k < picks.size(); k++) {
                const std::string &m = picks[k];
                if (name == m || (name.size() > m.size() && name.compare(0, m.size(), m) == 0 && name[m.size()] == '/'))
                    { want[i] = 1; hit[k] = 1; }
                else if (!want[i] && e.kind == Kind::Dir
                         && (name.empty() || (m.size() > name.size() && m.compare(0, name.size(), name) == 0 && m[name.size()] == '/')))
                    want[i] = 2;
            }
        }
        for (size_t k = 0; k < picks.size(); k++)
            if (!hit[k]) throw Error(picks[k] + ": not in the archive");
        std::fill(needed.begin(), needed.end(), 0);
        for (size_t i = 0; i < reg.entries.size(); i++) {
            const Entry &e = reg.entries[i];
            if (want[i] != 1 || e.kind != Kind::File || e.obj < 0 || (size_t)e.obj >= reg.objects.size()) continue;
            const Object &ob = reg.objects[(size_t)e.obj];
            needed[ob.blk] = 1;
            if (!ob.transform.empty()) needed[ob.rblk] = 1;
        }
    }
    auto wanted = [&](const Entry &e) { return want[(size_t)(&e - reg.entries.data())]; };
    // Names with components taken off can meet: a/x and b/x are both x,
    // and a file can land below what was somebody else's link.  The
    // checks above were made on the whole names, so they are made again.
    if (o.strip > 0) {
        std::map<std::string, Kind> placed;
        std::set<std::string> links;
        for (const Entry &e : reg.entries) {
            const std::string s = wanted(e) ? place(e) : "";
            if (s.empty()) continue;
            auto was = placed.find(known(s));
            if (was != placed.end() && !(was->second == Kind::Dir && e.kind == Kind::Dir))
                throw Error(s + ": two members land on this name with the components taken off");
            placed[known(s)] = e.kind;
            if (e.kind == Kind::Link) links.insert(known(s));
        }
        if (!links.empty()) for (const auto &pl : placed)
            for (size_t cut = pl.first.find('/', target.size() + 1); cut != std::string::npos; cut = pl.first.find('/', cut + 1))
                if (links.count(pl.first.substr(0, cut))) throw Error(pl.first + ": the archive writes through its own link");
    }

    // Each block is decompressed once and kept in memory while the files
    // are written out.
    std::vector<Byte> block_data(reg.blocks.size());
    FILE *f = os::open(archive, "rb");
    if (!f) throw Error(archive + ": cannot open");
    // A large block of the weight coder that is one whole file is not
    // unpacked into memory at all: its file is written a window of parts at
    // a time, straight from the mapped archive (the mirror of `alone` in
    // pack).  Which blocks those are is read off the register.
    std::vector<char> streamed(reg.blocks.size(), 0);
    {
        std::vector<int> users(reg.blocks.size(), 0); std::vector<char> whole(reg.blocks.size(), 0);
        for (const Object &ob : reg.objects) {
            if (ob.blk < reg.blocks.size()) {
                users[ob.blk]++;
                whole[ob.blk] = ob.transform.empty() && ob.off == 0 && ob.len == reg.blocks[ob.blk].raw_len;
            }
            if (!ob.transform.empty() && ob.rblk < reg.blocks.size()) users[ob.rblk] += 2;
        }
        for (size_t i = 0; i < reg.blocks.size(); i++)
            streamed[i] = (reg.blocks[i].codec == "wts" || reg.blocks[i].codec == "tsr" || reg.blocks[i].codec == "ra")
                          && reg.blocks[i].raw_len >= alone_from() && users[i] == 1 && whole[i];
    }
    Mapped mapped_archive;
    if (std::find(streamed.begin(), streamed.end(), (char)1) != streamed.end()) {
        mapped_archive = Mapped(archive);
        for (size_t i = 0; i < reg.blocks.size(); i++)
            if (streamed[i] && (reg.blocks[i].off > mapped_archive.n || reg.blocks[i].clen > mapped_archive.n - reg.blocks[i].off))
                { fclose(f); throw Error("the archive is truncated"); }
    }
    std::vector<Byte> packed(reg.blocks.size());
    for (size_t i = 0; i < reg.blocks.size(); i++) {
        if (streamed[i] || !needed[i]) continue;
        packed[i].resize(reg.blocks[i].clen);
        if (fseeko(f, (off_t)reg.blocks[i].off, SEEK_SET) != 0 ||
            fread(packed[i].data(), 1, packed[i].size(), f) != packed[i].size())
            { fclose(f); throw Error("the archive is truncated"); }
    }
    fclose(f);
    // HZ_TIMING=1 prints where an unpack spent its time, one line per phase.
    // Mode `modell` is sold on this number, and a number that is sold has to
    // be inspectable: the first measurement put most of it outside the
    // decoder, where nobody had been looking.
    const bool timing = getenv("HZ_TIMING") != nullptr;
    auto lap = [&, last = std::chrono::steady_clock::now()](const char *what) mutable {
        auto now = std::chrono::steady_clock::now();
        if (timing) fprintf(stderr, "  timing %-8s %7.3f s\n", what,
                            std::chrono::duration<double>(now - last).count());
        last = now;
    };
    // Every block may use every thread; set_job_limit() is what holds the
    // total at -j, so the last block left gets the whole machine.  The
    // tensor codecs keep their own pools and are given an even part.
    set_job_limit(jobs);
    const int per_block_un = std::max(1, jobs / std::max<int>(1, (int)reg.blocks.size()));
    parallel_for(reg.blocks.size(), jobs, [&](size_t i) {
        if (streamed[i] || !needed[i]) return;
        block_data[i] = decompress(reg.blocks[i].codec, packed[i].data(),
                                   packed[i].size(), reg.blocks[i].raw_len,
                                   is_mixer(reg.blocks[i].codec) ? jobs : per_block_un);
        if (block_data[i].size() != reg.blocks[i].raw_len)
            throw Error("block " + std::to_string(i) + ": wrong length after decompression");
        Byte().swap(packed[i]);
    });
    lap("decode");

    // Directories first, in order, so everything has somewhere to go.
    for (const Entry &p : reg.entries) {
        if (p.kind != Kind::Dir || !wanted(p)) continue;
        if (bare && p.path.empty()) continue;       // the root dir belongs to the archive, not the target
        std::string s = place(p);
        if (s.empty()) continue;
        if (!os::make_dir(s, 0700))
            throw Error(s + ": cannot create");
    }
    // Files are written in parallel — not for the disks but for the
    // transforms: every JPEG is rebuilt by a worker process, and 1 143
    // photos in sequence is two minutes where 24 abreast is eight seconds.
    // Directories already exist and no two entries write the same file,
    // so the only shared state is the blocks, which are only read.
    std::atomic<size_t> no_link{0};
    std::vector<const Entry*> file_entries;
    for (const Entry &q : reg.entries)
        if (q.kind != Kind::Dir && wanted(q) == 1 && !place(q).empty()) file_entries.push_back(&q);
    parallel_for(file_entries.size(), jobs, [&](size_t fi) {
        const Entry &p = *file_entries[fi];
        std::string s = place(p);
        if (p.kind == Kind::Link) {
            os::remove(s);
            if (!os::make_link(p.target, s)) {
                // Windows keeps links for those with the privilege.  The
                // rest of the archive is still theirs to have: the link is
                // left out and counted, never replaced by what it names.
                if (!os::WINDOWS) throw Error(s + ": cannot create the link");
                no_link++;
                return;
            }
            set_metadata(s, 0, p.mtime_ns, true);
        } else if (p.kind == Kind::File) {
            if (p.obj < 0 || (size_t)p.obj >= reg.objects.size()) throw Error(s + ": entry points wrong");
            const Object &ob = reg.objects[(size_t)p.obj];
            if (ob.blk < streamed.size() && streamed[ob.blk]) {
                const Block &bl = reg.blocks[ob.blk];
                os::remove(s);                  // what is there may be a link, or have other names
                FILE *wf = os::open(s, "wb");
                if (!wf) throw Error(s + ": cannot write");
                // A container whose parts carry sums is checked part by
                // part, on every core, as it is decoded; the one sum over
                // the whole file is then not recomputed - on a model file
                // it is the slowest thing in the unpack (weights.cpp has
                // the measurement).  HZ_SUM_WHOLE=1 computes it anyway,
                // and so does `hz -t`, whose business is the register.
                // A stored block has no sums of its own, nor has a tensor
                // container of version 1, and the whole file is then
                // summed as it is written.
                const u8 *packed = mapped_archive.p + bl.off;
                const bool by_part = ((bl.codec == "wts" && wts_has_sums(packed, (size_t)bl.clen))
                                      || (bl.codec == "tsr" && tsr_has_sums(packed, (size_t)bl.clen)))
                                     && !o.sum_whole && !getenv("HZ_SUM_WHOLE");
                Blake2b sum;
                // One streamed file at a time.  Each takes every core and
                // two windows of memory, and the files of an archive are
                // otherwise written side by side: twenty-four models at
                // once would be twenty-four times the windows.
                static std::mutex one_stream;
                std::lock_guard<std::mutex> turn(one_stream);
                try {
                    const std::function<void(const u8 *, size_t)> sink = [&](const u8 *d, size_t n) {
                        if (by_part) { write_checked(wf, d, n, s); return; }
                        // Writing and summing wait on different things, as
                        // below: side by side.
                        std::thread hasher([&] { sum.update(d, n); });
                        try { write_checked(wf, d, n, s); }
                        catch (...) { hasher.join(); throw; }
                        hasher.join();
                    };
                    if (bl.codec == "wts") wts_decompress_to(packed, (size_t)bl.clen, bl.raw_len, jobs, by_part, sink);
                    else if (bl.codec == "tsr") tsr_decompress_to(packed, (size_t)bl.clen, bl.raw_len, jobs, by_part, sink);
                    else {
                        if (bl.clen != bl.raw_len) throw Error(s + ": a stored block of the wrong length");
                        for (u64 at = 0; at < bl.clen; at += (u64)64 << 20) sink(packed + at, (size_t)std::min<u64>((u64)64 << 20, bl.clen - at));
                    }
                } catch (...) { fclose(wf); os::remove(s); throw; }   // half a model is worse than none
                // A flush that fails leaves a short file, and when the
                // parts were checked one by one nothing later would notice.
                try { close_checked(wf, s, true); } catch (...) { os::remove(s); throw; }
                if (!by_part) {
                    u8 h[16]; sum.final(h);
                    if (memcmp(h, ob.hash, reg.hash_len)) { os::remove(s); throw Error(s + ": content does not match the register"); }
                }
                set_metadata(s, p.mode, p.mtime_ns, false);
                return;
            }
            const Byte &b = block_data[ob.blk];
            if (ob.off > b.size() || ob.len > b.size() - ob.off) throw Error(s + ": object lies outside its block");
            Byte whole;
            const u8 *data = b.data() + ob.off;
            u64 len = ob.len;
            if (!ob.transform.empty()) {
                // Transformed: stitch the original from rest + body. The
                // body sits at (blk, off, len), the rest at
                // (rblk, roff, rlen).
                const Byte &rb = block_data[ob.rblk];
                if (ob.roff > rb.size() || ob.rlen > rb.size() - ob.roff) throw Error(s + ": the rest lies outside its block");
                Byte rest(rb.begin() + ob.roff, rb.begin() + ob.roff + ob.rlen);
                Byte body(b.begin() + ob.off, b.begin() + ob.off + ob.len);
                whole = (ob.transform == "png") ? png_rebuild(rest, body, ob.recipe)
                                                : jpeg_rebuild(rest, body);
                data = whole.data(); len = whole.size();
            }
            // The check is not free, but an archive that silently hands out
            // wrong bytes is worse than one that is slow.
            //
            // Writing and verifying read the same bytes and wait on
            // different things - the page cache and the CPU - so on a large
            // file they run side by side. Below 8 MiB a thread costs more
            // than it saves, and the file loop is already parallel.
            u8 h[16];
            os::remove(s);                      // what is there may be a link, or have other names
            if (len >= (8u << 20)) {
                std::thread hasher([&] { blake2b128(data, len, h); });
                try { write_file(s, data, len); }
                catch (...) { hasher.join(); throw; }
                hasher.join();
            } else {
                write_file(s, data, len);
                blake2b128(data, len, h);
            }
            // A file that failed its check is removed, as gzip removes
            // the output of a stream that failed its CRC: what is left on
            // disk after an error should not look like the file.
            if (memcmp(h, ob.hash, reg.hash_len)) { os::remove(s); throw Error(s + ": content does not match the register"); }
            set_metadata(s, p.mode, p.mtime_ns, false);
        }
    });
    lap("write");
    // Directory times last: writing into a directory changes its mtime.
    for (auto it = reg.entries.rbegin(); it != reg.entries.rend(); ++it) {
        if (it->kind != Kind::Dir || wanted(*it) != 1) continue;
        if (bare && it->path.empty()) continue;
        std::string s = place(*it);
        if (s.empty()) continue;
        set_metadata(s, it->mode, it->mtime_ns, false);
    }
    if (no_link)
        fprintf(stderr, "  warning: %zu symbolic links were not created (Windows asks a privilege for them)\n", no_link.load());
    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    say(strf("  done in %.1fs", sec));
}

u64 pack_file(const std::string &file, const std::string &archive, const PackOpts &o,
              const std::string &name) {
    // Hard-link the file into a scratch directory next to the archive and
    // pack the tree flat. A link costs nothing; if it fails (filesystem
    // boundary) the file is copied, which may cost.
    std::string dir = archive.substr(0, archive.find_last_of('/') + 1);
    if (dir.empty()) dir = ".";
    const std::string d = os::make_temp_dir(dir + "/hz-one-");
    if (d.empty()) throw Error("could not create scratch space");
    std::string base = name.empty() ? file.substr(file.find_last_of('/') + 1) : name;
    std::string inner = d + "/" + base;
    if (!os::hard_link(file, inner)) {
        Byte content = read_file(file);
        write_file(inner, content.data(), content.size());
        if (const os::Stat st = os::stat(file, true))
            set_metadata(inner, st.mode, st.mtime_ns, false);
    }
    PackOpts po = o; po.flat = true;
    u64 bytes;
    try { bytes = pack(d, archive, po); }
    catch (...) { os::remove(inner); os::remove_dir(d); throw; }
    os::remove(inner); os::remove_dir(d);
    return bytes;
}

void unpack_file(const std::string &archive, const std::string &target, const PackOpts &o) {
    // Unpack next to the target and move into place: the target either
    // does not exist at all or is complete, never half-written.
    std::string dir = target.substr(0, target.find_last_of('/') + 1);
    if (dir.empty()) dir = ".";
    const std::string d = os::make_temp_dir(dir + "/hz-one-");
    if (d.empty()) throw Error("could not create scratch space");
    try {
        PackOpts po = o; po.quiet = true;
        unpack(archive, d, po);
        Register reg = read_register(archive);
        std::string name = archived_name(reg);
        if (name.empty()) throw Error(archive + ": not a single-file archive");
        if (!os::rename(d + "/" + name, target))
            throw Error(target + ": could not move into place");
    } catch (...) {
        remove_tree(d);
        throw;
    }
    remove_tree(d);
}

std::string archived_name(const Register &reg) {
    if (!reg.flat) return "";
    for (const Entry &p : reg.entries)
        if (p.kind == Kind::File) return p.path;
    return "";
}

u64 unpacked_size(const Register &reg) {
    u64 tot = 0;
    for (const Entry &p : reg.entries)
        if (p.kind == Kind::File && p.obj >= 0 && (size_t)p.obj < reg.objects.size())
            tot += reg.objects[(size_t)p.obj].size;
    return tot;
}

bool verify(const std::string &archive, const PackOpts &o) {
    const std::string d = os::make_temp_dir(temp_dir() + "/nvz-test-");
    if (d.empty()) throw Error("could not create scratch space");
    bool ok = true;
    try {
        PackOpts po = o; po.quiet = true; po.sum_whole = true;
        unpack(archive, d, po);      // every file is checked against its hash
    } catch (const std::exception &) {
        ok = false;
    }
    remove_tree(d);
    return ok;
}

void list_archive(const std::string &archive) {
    Register reg = read_register(archive);
    printf("hz v%u  root=%s  created %s\n", reg.version, reg.root.c_str(), reg.created.c_str());
    std::map<std::string, int> tf;
    for (const Object &ob : reg.objects) if (!ob.transform.empty()) tf[ob.transform]++;
    std::string tf_text;
    for (auto &kv : tf) tf_text += strf("%s'%s': %d", tf_text.empty() ? "" : ", ",
                                        kv.first.c_str(), kv.second);
    printf("%zu entries, %zu objects, %zu blocks%s%s\n", reg.entries.size(), reg.objects.size(),
           reg.blocks.size(), tf_text.empty() ? "" : ", transformed: {",
           tf_text.empty() ? "" : (tf_text + "}").c_str());
    for (const Block &b : reg.blocks)
        printf("  block %3u  %-11s %-7s %9.2f -> %8.2f MiB  x%.2f\n", b.index, b.cls.c_str(),
               display_codec(b.codec).c_str(), b.raw_len / 1048576.0, b.clen / 1048576.0,
               b.clen ? (double)b.raw_len / b.clen : 0.0);
}

}  // namespace hz
