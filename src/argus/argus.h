/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * argus.h - the codec as a library.
 *
 * Build src/argus.c with -DARGUS_NO_MAIN (`make lib`) and link the object;
 * this header declares everything that leaves it.  Every other symbol in
 * the codec is static, so the object can sit beside DaVinci's and hzcm's in
 * one program without a name in common.  See INTEGRATION.md.
 *
 * Every function returns NULL on success and a static, human-readable
 * message on failure; nothing is written to stderr and nothing exits.  On
 * success *out is a malloc'd buffer the caller releases with argus_free().
 * On failure *out is NULL.
 *
 * Reentrant: no global is written after argus_init(), which the functions
 * below call themselves.  Call it once before starting threads if two
 * threads may enter the codec for the first time at the same moment.
 */
#ifndef ARGUS_H
#define ARGUS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Parser ids.  They are written in the stream, so they never change. */
#define ARGUS_PARSER_AUTO  (-1)   /* sniff the input */
#define ARGUS_PARSER_NONE  0      /* no parser: DaVinci's model, bit for bit */
#define ARGUS_PARSER_JSON  1
#define ARGUS_PARSER_XML   2
#define ARGUS_PARSER_LINES 3      /* YAML, INI, .properties, .conf, logs */
#define ARGUS_PARSER_CSV   4      /* comma; 5 semicolon, 6 tab, 7 pipe */

void argus_init(void);

/* The model set this build writes and reads.  A container that stores RAW
 * streams must record it, because a raw stream does not. */
int argus_modelset(void);

/* Framed: a 24-byte header (magic, model set, level, parser, length,
 * CRC-32), so the stream describes itself and unpack verifies it. */
const char *argus_pack(const uint8_t *in, size_t n, int level,
                       uint8_t **out, size_t *outn);
const char *argus_unpack(const uint8_t *in, size_t n,
                         uint8_t **out, size_t *outn);

/* The same with a parser choice and a dictionary (NULL, 0 for none).  The
 * dictionary primes the whole model; unpack must be given the same bytes. */
const char *argus_pack_ex(const uint8_t *in, size_t n, int level, int parser,
                          const uint8_t *dict, size_t dictn,
                          uint8_t **out, size_t *outn);
const char *argus_unpack_ex(const uint8_t *in, size_t n,
                            const uint8_t *dict, size_t dictn,
                            uint8_t **out, size_t *outn);

/* Raw: LEB128(length * 8 + parser) and the coded bytes.  No magic, no model
 * set, no checksum - the container owns all three.  `max` bounds the output
 * unpack will produce (0 = unbounded, which is unsafe on untrusted input).
 * The level must be the one the stream was packed with. */
const char *argus_raw_pack(const uint8_t *in, size_t n, int level, int parser,
                           const uint8_t *dict, size_t dictn,
                           uint8_t **out, size_t *outn);
const char *argus_raw_unpack(const uint8_t *in, size_t n, int level,
                             const uint8_t *dict, size_t dictn, uint64_t max,
                             uint8_t **out, size_t *outn);

void argus_free(uint8_t *p);

#ifdef __cplusplus
}
#endif

#endif /* ARGUS_H */
