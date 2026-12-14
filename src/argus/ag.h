// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * ag.h - shared types, the stream format, and the compile-time knobs.
 *
 * Argus is DaVinci's context-mixing model with a parser beside it.  It
 * predicts the next BIT with many models voting at once, mixes their votes,
 * and hands one probability to a binary arithmetic coder; what is new is
 * that some of the models are told where in a JSON, XML, CSV or line
 * document the bit is.  See model.h and parser.h.
 *
 * This file, coder.h, counter.h, crc32.h, filters.h, mixer.h and table.h are
 * carried over from DaVinci (same author, GPL-2.0-or-later) with the prefix
 * changed.  Measurements quoted in their comments were taken on DaVinci
 * unless they say otherwise; they are kept because they are the reasons the
 * code is the way it is.
 */
#ifndef AG_H
#define AG_H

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
 * Header, 24 bytes, every field little-endian and explicit.
 *
 *   0   4  magic "AGZ1"
 *   4   1  format version (AG_FORMAT)
 *   5   1  profile: 1 = context mixing
 *   6   1  model set (AG_MODELSET): which frozen stack of models AND PARSERS
 *          produced this stream.  A decoder that does not know the id refuses
 *          the stream rather than guessing, because guessing cannot be
 *          bit-exact.  It must be raised whenever a model, a mixer, a
 *          counter, a parser or the order of any of them changes: a parser's
 *          output is context, and context decides the bits.
 *          Set 1: DaVinci's model set 2, plus the structural models, mixers
 *          and APMs listed in model.h (2026-12-13).
 *   7   1  level 1..9: scales memory.
 *   8   1  log2 of the block size; 0 means one block for the whole input.
 *   9   1  filter id (0 = none, 1 = E8E9)
 *  10   1  parser id (AG_F_* in parser.h; 0 = none).  With 0 the coded bytes
 *          are exactly DaVinci model set 2's.
 *  11   1  flags.  Bit 0 (AG_FLAG_DICT): the stream was primed with a
 *          dictionary, and four more bytes follow this header holding the
 *          CRC-32 of that dictionary.  Every other bit must be 0.
 *  12   8  total raw length
 *  20   4  CRC-32 of the whole raw stream, so -t can verify without unpacking
 *          into a file
 *
 * Then a sequence of blocks, each preceded by
 *   0   4  raw bytes in this block  (0 terminates the stream)
 *   4   4  coded bytes that follow
 *
 * Every table size and every model parameter is derived from these header
 * fields alone.  Nothing is derived from free memory, the thread count, the
 * clock, the environment or the host, because all of those differ between
 * two machines that must produce the same bytes.  The parser is CHOSEN by
 * looking at the input (parser.h, ag_detect) but the choice is written in
 * byte 10, so the decoder never repeats the question.
 */
#define AG_MAGIC      "AGZ1"
#define AG_FORMAT     1
#define AG_PROFILE_CM 1
/*
 * The model set this build writes and reads.  One constant, used by both
 * sides and printed by `argus modelset`, so a container that stores raw
 * streams can record it at build time.
 */
#define AG_MODELSET   1
#define AG_HDR        24
#define AG_BLKHDR     8
#define AG_FLAG_DICT  1
#define AG_DICTHDR    4          /* dictionary CRC, present iff AG_FLAG_DICT */

/*
 * The third mode of ag_bit().  0 decodes, 1 encodes, AG_WARM updates the
 * model over bytes that are never coded - see model.h.
 */
#define AG_WARM       2

/* ------------------------------------------------------------ the knobs -- */
/*
 * Tunables are macros so tests/sweep.sh can rebuild and measure each
 * variant; every default below carries the measurement that chose it.
 */

#ifndef AG_MEM_LOG
#define AG_MEM_LOG 24            /* log2 counters per hashed model, level 6 */
#endif

#ifndef AG_CHECK
#define AG_CHECK 1               /* bucket check bytes; see table.h */
#endif

#ifndef AG_MATCH_LOG
#define AG_MATCH_LOG 22          /* log2 entries in the match model's index */
#endif

#endif /* AG_H */
