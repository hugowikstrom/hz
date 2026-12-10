// SPDX-License-Identifier: GPL-2.0-only
/*
 * dv.h - shared types, the stream format, and the compile-time knobs.
 *
 * DaVinci is a context-mixing codec: it predicts the next BIT with many
 * models voting at once, mixes their votes, and hands one probability to a
 * binary arithmetic coder.  There is no Huffman tree and no transmitted
 * model, because both are measurably expensive once the model is good:
 *
 *   optimal Huffman over the SAME model, measured on Silesia's first 2 MB
 *   order 0:  +0.3 % to +0.9 %      (the textbook "Huffman is near optimal")
 *   order 2:  +3.7 % to +21.9 %     (a sharp context is nearly determined,
 *                                    and Huffman cannot charge less than one
 *                                    whole bit for a symbol worth 0.05)
 *   and TRANSMITTING the order-2 trees costs 2.74 bits/byte on mozilla,
 *   more than the data.  An adaptive coder transmits nothing.
 *
 * So the coder is never where the bits are lost, but a static code is: it
 * puts a ceiling on how good the model is allowed to be.  Every design
 * decision below therefore spends its effort on the model.
 */
#ifndef DV_H
#define DV_H

#include <stddef.h>
#include <stdint.h>

typedef uint8_t  U8;
typedef uint16_t U16;
typedef uint32_t U32;
typedef uint64_t U64;
typedef int32_t  I32;
typedef int64_t  I64;

/* ------------------------------------------------------------ the format -- */
/*
 * Header, 24 bytes, every field little-endian and explicit.  hzcm wrote its
 * length with fwrite(&len, 8, 1, f) in the machine's own byte order, which
 * is a real portability defect; it does not come along.
 *
 *   0   4  magic "DVZ1"
 *   4   1  format version (DV_FORMAT)
 *   5   1  profile: 1 = context mixing.  Reserved so a future fast-decode
 *          profile can be added without invalidating old streams.
 *   6   1  model set (DV_MODELSET): which frozen stack of models produced
 *          this stream.  A decoder that does not know the id refuses the
 *          stream rather than guessing, because guessing cannot be bit-exact.
 *          It must be raised whenever the models, the mixers, the counters
 *          or their order change, because all of those change the bits.
 *          Set 1: 21 models, one mixer, one match model on 6 bytes.
 *          Set 2: five mixers each selected by a different context, and two
 *          match models keyed on 5 and 32 bytes (2026-12-10).
 *   7   1  level 1..9: scales memory and model count.
 *   8   1  log2 of the block size; 0 means one block for the whole input.
 *   9   1  filter id (0 = none)
 *  10   1  filter parameter
 *  11   1  flags, must be 0 in version 1
 *  12   8  total raw length, or 0xffffffffffffffff when not known in advance
 *  20   4  CRC-32 of the whole raw stream, so -t can verify without unpacking
 *          into a file
 *
 * Then a sequence of blocks, each preceded by
 *   0   4  raw bytes in this block  (0 terminates the stream)
 *   4   4  coded bytes that follow
 *
 * Every table size and every model parameter is derived from these header
 * fields alone.  Nothing is derived from free memory, the thread count, the
 * clock or the host, because all four differ between two machines that must
 * produce the same bytes.
 */
#define DV_MAGIC      "DVZ1"
#define DV_FORMAT     1
#define DV_PROFILE_CM 1
/*
 * The model set the models in this build produce.  It lived as a bare 1 in
 * two places - the writer and the reader - and stayed 1 through a change
 * that replaced one mixer with five and added a second match model, which
 * is exactly the change the byte exists to announce.  A stream from set 1
 * decoded by set 2 does not survive its CRC, so nothing was ever read back
 * wrong, but it failed as "checksum mismatch" instead of saying which of
 * the two builds it needed.  One constant, used by both sides.
 */
#define DV_MODELSET   2
#define DV_HDR        24
#define DV_BLKHDR     8

/* ------------------------------------------------------------ the knobs -- */
/*
 * Tunables are macros so tests/sweep.sh can rebuild and measure each
 * variant; every default below carries the measurement that chose it.
 */

#ifndef DV_MEM_LOG
#define DV_MEM_LOG 24            /* log2 counters per hashed model, level 6 */
#endif

#ifndef DV_CHECK
#define DV_CHECK 1               /* bucket check bytes; see table.h */
#endif

#ifndef DV_MATCH_LOG
#define DV_MATCH_LOG 22          /* log2 entries in the match model's index */
#endif

#endif /* DV_H */
