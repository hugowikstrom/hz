// SPDX-License-Identifier: GPL-2.0-only
// Shared helpers: string utilities, blake2b-128, checked file I/O.
#include <ftw.h>
#include "hz.hpp"
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <cstdarg>
#include <algorithm>

namespace hz {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

std::string extension_of(const std::string &path) {
    size_t slash = path.find_last_of('/');
    size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return "";
    if (slash != std::string::npos && dot < slash) return "";
    if (dot == 0 || (slash != std::string::npos && dot == slash + 1))
        return "";                       // ".hidden" is not an extension
    return lower(path.substr(dot));
}

std::string hex(const u8 *d, size_t n) {
    static const char *digits = "0123456789abcdef";
    std::string out(n * 2, '0');
    for (size_t i = 0; i < n; i++) {
        out[i*2]   = digits[d[i] >> 4];
        out[i*2+1] = digits[d[i] & 15];
    }
    return out;
}

std::string temp_dir() {
    const char *t = getenv("TMPDIR");
    return (t && t[0]) ? t : "/tmp";
}

// --- blake2b-128 ------------------------------------------------------------
// The same hash the Python implementation used (hashlib.blake2b,
// digest_size=16), so archives from both carry the same object keys.
// Lifted from src/hzgpu.c, where it already serves as the oracle for the
// GPU kernel.
namespace {
const u64 IV[8] = {
    0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL,
    0xa54ff53a5f1d36f1ULL, 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
    0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL };
const u8 SIGMA[12][16] = {
    {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15},
    {14,10,4,8,9,15,13,6,1,12,0,2,11,7,5,3},
    {11,8,12,0,5,2,15,13,10,14,3,6,7,1,9,4},
    {7,9,3,1,13,12,11,14,2,6,5,10,4,0,15,8},
    {9,0,5,7,2,4,10,15,14,1,11,12,6,8,3,13},
    {2,12,6,10,0,11,8,3,4,13,7,5,15,14,1,9},
    {12,5,1,15,14,13,4,10,0,7,6,3,9,2,8,11},
    {13,11,7,14,12,1,3,9,5,0,15,4,8,6,2,10},
    {6,15,14,9,11,3,0,8,12,2,13,7,1,4,10,5},
    {10,2,8,4,7,6,1,5,15,11,9,14,3,12,13,0},
    {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15},
    {14,10,4,8,9,15,13,6,1,12,0,2,11,7,5,3}};

inline u64 rotr(u64 x, int n) { return (x >> n) | (x << (64 - n)); }

// The compression function with the sixteen state words in locals, so the
// compiler keeps them in registers, and the message read a word at a time.
//
// The first version indexed a v[16] array through a function taking the
// indices as arguments and assembled every message word from eight separate
// bytes.  It was correct and it ran at about 200 MiB/s, which nobody saw
// while the codecs were slower than that.  Mode `modell` decodes at over a
// gigabyte per second, and then MEASURED on a 256 MiB file the unpack spent
// 0.24 s decoding and 1.54 s in the write-and-verify phase - the checksum
// had become most of the unpack.  The digest is unchanged, bit for bit: it
// is a format constant of every archive, and tests/test-all.sh holds it
// against hashlib.
#define B2B_G(a, b, c, d, x, y) do {                      \
        a = a + b + (x); d = rotr(d ^ a, 32);             \
        c = c + d;       b = rotr(b ^ c, 24);             \
        a = a + b + (y); d = rotr(d ^ a, 16);             \
        c = c + d;       b = rotr(b ^ c, 63);             \
    } while (0)

//
// An AVX2 version - the four columns of a round in one register, the message
// words set into vectors from the block - was written and MEASURED on the
// same file: 3.58 s per GiB against 2.15 s for this one (Ryzen AI 9 HX 470
// at 2 GHz), same digest.  Building eight message vectors a round costs more
// than the four-wide mixing saves.  What made the checksum of a large file
// fast was not hashing faster but hashing in parallel: see the part sums in
// weights.cpp.
void b2b_round(u64 h[8], const u8 *blk, u64 t, bool last) {
    u64 m[16];
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    memcpy(m, blk, 128);
#else
    for (int i = 0; i < 16; i++) {
        u64 x = 0;
        for (int b = 7; b >= 0; b--) x = (x << 8) | blk[i*8 + b];
        m[i] = x;
    }
#endif
    u64 v0 = h[0], v1 = h[1], v2 = h[2], v3 = h[3],
        v4 = h[4], v5 = h[5], v6 = h[6], v7 = h[7],
        v8 = IV[0], v9 = IV[1], v10 = IV[2], v11 = IV[3],
        v12 = IV[4] ^ t, v13 = IV[5],
        v14 = IV[6] ^ (last ? ~0ULL : 0ULL), v15 = IV[7];
    for (int r = 0; r < 12; r++) {
        const u8 *s = SIGMA[r];
        B2B_G(v0, v4, v8,  v12, m[s[0]],  m[s[1]]);
        B2B_G(v1, v5, v9,  v13, m[s[2]],  m[s[3]]);
        B2B_G(v2, v6, v10, v14, m[s[4]],  m[s[5]]);
        B2B_G(v3, v7, v11, v15, m[s[6]],  m[s[7]]);
        B2B_G(v0, v5, v10, v15, m[s[8]],  m[s[9]]);
        B2B_G(v1, v6, v11, v12, m[s[10]], m[s[11]]);
        B2B_G(v2, v7, v8,  v13, m[s[12]], m[s[13]]);
        B2B_G(v3, v4, v9,  v14, m[s[14]], m[s[15]]);
    }
    h[0] ^= v0 ^ v8;  h[1] ^= v1 ^ v9;  h[2] ^= v2 ^ v10; h[3] ^= v3 ^ v11;
    h[4] ^= v4 ^ v12; h[5] ^= v5 ^ v13; h[6] ^= v6 ^ v14; h[7] ^= v7 ^ v15;
}
#undef B2B_G
}  // namespace

void blake2b128(const u8 *data, size_t n, u8 out[16]) {
    u64 h[8];
    for (int i = 0; i < 8; i++) h[i] = IV[i];
    h[0] ^= 0x01010000ULL ^ 16ULL;          // no key, 16 bytes of output
    u8 blk[128];
    size_t left = n, t = 0;
    const u8 *p = data;
    while (left > 128) {                    // straight from the input: no copy
        t += 128;
        b2b_round(h, p, t, false);
        p += 128; left -= 128;
    }
    memset(blk, 0, 128);
    memcpy(blk, p, left); t += left;
    b2b_round(h, blk, t, true);
    for (int i = 0; i < 2; i++)
        for (int b = 0; b < 8; b++) out[i*8 + b] = (u8)(h[i] >> (8*b));
}

Blake2b::Blake2b() {
    for (int i = 0; i < 8; i++) h[i] = IV[i];
    h[0] ^= 0x01010000ULL ^ 16ULL;
}

// The last block is hashed with a flag, so a full buffer is only spent once
// more bytes are known to follow it.
void Blake2b::update(const u8 *d, size_t n) {
    while (n) {
        if (fill == 128) { t += 128; b2b_round(h, buf, t, false); fill = 0; }
        if (fill == 0) {
            while (n > 128) { t += 128; b2b_round(h, d, t, false); d += 128; n -= 128; }
        }
        const size_t k = std::min(n, (size_t)128 - fill);
        memcpy(buf + fill, d, k); fill += k; d += k; n -= k;
    }
}

void Blake2b::final(u8 out[16]) {
    memset(buf + fill, 0, 128 - fill); t += fill;
    b2b_round(h, buf, t, true);
    for (int i = 0; i < 2; i++)
        for (int b = 0; b < 8; b++) out[i*8 + b] = (u8)(h[i] >> (8*b));
}

// --- files ------------------------------------------------------------------
Mapped::Mapped(const std::string &path) {
    const int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) throw Error(path + ": cannot open");
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { close(fd); throw Error(path + ": cannot map"); }
    n = (size_t)st.st_size;
    if (n) {
        void *m = mmap(nullptr, n, PROT_READ, MAP_PRIVATE, fd, 0);
        if (m == MAP_FAILED) { close(fd); n = 0; throw Error(path + ": cannot map"); }
        p = (const u8 *)m;
    }
    close(fd);
}
Mapped::~Mapped() { if (p) munmap((void *)p, n); }
Mapped &Mapped::operator=(Mapped &&o) noexcept {
    if (this != &o) { if (p) munmap((void *)p, n); p = o.p; n = o.n; o.p = nullptr; o.n = 0; }
    return *this;
}

Byte read_file(const std::string &path) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) throw Error(path + ": cannot open");
    // One allocation, one read. Reading in 64 kB chunks into a growing
    // vector re-copies roughly the whole file once — measurable in a
    // packer whose fast mode is dominated by these sweeps. The size from
    // fstat is a hint, not a guarantee (the file may grow between stat and
    // read), so any tail beyond st_size is read chunkwise below.
    struct stat st;
    Byte d;
    if (fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
        d.resize((size_t)st.st_size);
        size_t got = fread(d.data(), 1, d.size(), f);
        d.resize(got);
    }
    u8 buf[1 << 16];
    size_t r;
    while ((r = fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + r);
    fclose(f);
    return d;
}

// Every write must be checked, for a reason specific to a packer with a
// gzip surface: the original is deleted once the pack has succeeded. If a
// write fails silently — full disk, exceeded quota, a file-size limit —
// and hz still reports success, the source is deleted, the archive is
// truncated and the data is gone.
//
// Found in Ted Lyngmo's code review of 2026-11-18, reproduced under
// RLIMIT_FSIZE: truncated archive, exit status 0, original deleted, and
// `hz -d` afterwards said the register pointed outside the archive. The
// reference behaviour: `gzip -c file > /dev/full` returns 1; hz
// returned 0.
//
// Three traps these helpers cover. (i) fwrite buffers, so ENOSPC often
// surfaces only when the buffer is flushed — hence fflush before fclose,
// with the error read before the stream is closed. (ii) fclose frees the
// stream even when it fails, so an error only fclose sees would otherwise
// be lost. (iii) fsync: a packer that deletes its source needs the bytes
// on disk, not merely accepted by the kernel. EINVAL is tolerated for
// targets that cannot be synced (pipes, /dev/null).
void write_checked(FILE *f, const void *d, size_t n, const std::string &what) {
    if (n && fwrite(d, 1, n, f) != n)
        throw Error(what + ": write failed (" + std::strerror(errno) + ")");
}

void close_checked(FILE *f, const std::string &what, bool sync) {
    if (fflush(f) != 0) {
        int e = errno; fclose(f);
        throw Error(what + ": could not flush (" + std::strerror(e) + ")");
    }
    if (sync && fsync(fileno(f)) != 0 && errno != EINVAL && errno != ENOTTY) {
        int e = errno; fclose(f);
        throw Error(what + ": could not sync to disk (" + std::strerror(e) + ")");
    }
    if (fclose(f) != 0)
        throw Error(what + ": could not close (" + std::strerror(errno) + ")");
}

// A scratch tree goes the way it came: by system calls. It went through
// `rm -rf '...'` in a shell before, and an apostrophe in TMPDIR ended the
// quoting there.
void remove_tree(const std::string &path) {
    nftw(path.c_str(), [](const char *p, const struct stat *, int, struct FTW *) { return remove(p); },
         32, FTW_DEPTH | FTW_PHYS);
}

void write_file(const std::string &path, const u8 *d, size_t n) {
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) throw Error(path + ": cannot write");
    try { write_checked(f, d, n, path); }
    catch (...) { fclose(f); throw; }
    close_checked(f, path, true);
}

std::string strf(const char *fmt, ...) {
    va_list a, b;
    va_start(a, fmt); va_copy(b, a);
    int n = vsnprintf(nullptr, 0, fmt, a);
    va_end(a);
    std::string out((size_t)(n < 0 ? 0 : n), '\0');
    if (n > 0) vsnprintf(out.data(), (size_t)n + 1, fmt, b);
    va_end(b);
    return out;
}

}  // namespace hz
