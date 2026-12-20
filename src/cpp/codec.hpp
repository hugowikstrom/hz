// SPDX-License-Identifier: GPL-2.0-only
// Block codecs: compression, decompression and codec selection.
#pragma once
#include <cstdlib>
#include <functional>
#include <cstdio>
#include "hz.hpp"

namespace hz {

// Codec names are archive format constants, shared with the Python-era
// archives so a register means the same thing in both: ra, zstd3, zstd3L,
// zstd19, zstd22, xz9e, xz9e-j0, nvcm, nvlz. Unlike the Python
// implementation, the libraries — libzstd and liblzma — are called in
// process; Python started the zstd and xz programs, which cost a process
// per block and forced data through pipes.
//
// `concurrent` = how many blocks are expected to be compressing at once. It
// governs how large a dictionary xz may take: a dictionary that does not fit
// in memory divided by the number of encoders serializes the packing instead
// of shrinking the archive.
Byte compress(const std::string &codec, const u8 *d, size_t n, int threads,
              int concurrent = 1);
// `threads` bounds the nvcm-p shard pool; 0 means "ask the hardware".
// Callers that already run inside a parallel_for pass 1, so the block
// loop provides the parallelism instead of multiplying it.
Byte decompress(const std::string &codec, const u8 *d, size_t n, u64 raw_len,
                int threads = 0);

// Which xz variant suits the data? See the comment at `pb` in codec.cpp.
std::string xz_variant(const u8 *d, size_t n);

// Compresses a sample of the block with each candidate and picks the winner.
// Same sample (8 spots, 4 MiB total) and same thresholds as the Python
// implementation.
//
// The last parameter answers a second question: how sure was the choice? It
// is set to the winner's margin against the xz candidate on the sample. A
// thin lead means the ranking can flip when the whole block is compressed
// (see the re-check in archive.cpp).
std::string choose_codec(const u8 *d, size_t n, bool with_cm, bool with_gpu, int threads,
                         bool opaque = false, double *xz_margin = nullptr,
                         bool with_tensor = false);

// wts, the weight coder (weights.cpp): static models per tensor and rANS,
// with no general packer underneath.  wts_wants() says whether a block
// starts with a tensor table the coder can read; the container decodes
// whatever it was given, so the question is only ever about what pays.
bool wts_wants(const u8 *d, size_t n);
Byte wts_compress(const u8 *d, size_t n, int threads);
Byte wts_decompress(const u8 *d, size_t n, u64 raw_len, int threads);
// The same container to and from a file, a window of parts at a time: for a
// block that does not fit in memory beside its packed form.  The bytes are
// those of wts_compress.  wts_pack_threads() cuts a thread count to what
// the free memory carries.
u64  wts_compress_to(const u8 *d, size_t n, int threads, FILE *out, const std::string &what);
void wts_decompress_to(const u8 *d, size_t n, u64 raw_len, int threads, bool check,
                       const std::function<void(const u8 *, size_t)> &sink);
bool wts_has_sums(const u8 *d, size_t n);
int  wts_pack_threads(int threads);
// The tensor container the same two ways.  From version 2 its chunks
// carry sums too, checked when `check` is set; tsr_has_sums() says whether
// they are there and whether checking by them is the faster way here.
u64  tsr_compress_to(const u8 *d, size_t n, int threads, FILE *out, const std::string &what);
void tsr_decompress_to(const u8 *d, size_t n, u64 raw_len, int threads, bool check,
                       const std::function<void(const u8 *, size_t)> &sink);
bool tsr_has_sums(const u8 *d, size_t n);

constexpr size_t PROBE_BYTES = 4u << 20;

// The shard the parallel containers (nvcm-p, dvz-p) cut a block into. It
// lives here rather than in codec.cpp because archive.cpp decides whether a
// block is worth cutting, and that decision has to be made out of the same
// number the cut is made with. It used to be made out of a second copy of
// it, and the copy was wrong: see the threshold in archive.cpp.
//
// A context mixer decodes one bit at a time and no faster than it coded, so
// the only way a block unpacks faster is as more streams at once: the shard
// IS the unpack speed.  It was 32 MiB, fixed by the format; the second
// container version writes it down, and it is 8 MiB.  MEASURED against one
// stream over 32 MiB (DaVinci level 5 / hzcm):
//
//                        16 MiB           8 MiB            4 MiB
//     wikitext        +1.77 / +1.52   +4.32 / +3.70   +7.28 / +6.22 %
//     four file kinds +0.07 / +0.11   -1.44 / +0.63   -1.26 / +1.19 %
//     x86 binary          - / +0.12       - / +0.88       - / +1.88 %
//
// One kind of text all the way through is the worst case and pays four
// percent for four times the streams; a block of several kinds - which is
// what an archive is - pays under one, or gains, because each shard keeps
// a model of its own kind.  Warming every shard on the block's first
// megabytes was MEASURED too and is not done: it took 1.3 % back on
// wikitext at the same latency, lost 1 % on the x86 binary, and needs
// three times the workers the memory gate admits.
constexpr size_t SHARD_V1    = 32u << 20;   // what a version-1 container means
constexpr size_t SHARD_BYTES = 8u << 20;    // what is written now
inline size_t shard_bytes() {                // SHARD_BYTES, or HZ_SHARD_MIB for measuring
    const char *v = getenv("HZ_SHARD_MIB");
    const long m = v ? atol(v) : 0;
    return m >= 1 && m <= 256 ? (size_t)m << 20 : SHARD_BYTES;
}

}  // namespace hz
