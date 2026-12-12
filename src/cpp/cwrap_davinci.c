// SPDX-License-Identifier: GPL-2.0-only
/*
 * DaVinci linked into the hz binary, compiled twice.
 *
 * The same trick as cwrap_hzcm.c: davinci.c is a standalone program, so its
 * main() is renamed away and the two stream verbs are exposed under names of
 * their own.  Everything else in the file is static, which is what keeps the
 * three codec wrappers from colliding - they are separate translation units.
 *
 * That everything is static is also what lets this one file be compiled more
 * than once.  DV_ISA names the variant and suffixes the three symbols that
 * leave the object file, so the Makefile can build a baseline object and an
 * -march=x86-64-v3 object out of the same source, and davinci_isa.c picks
 * between them on the processor it finds.  Nothing else here changes with
 * the variant.
 *
 * This file used to say that the vector width did not matter, and that the
 * portable build therefore cost nothing.  That was wrong, and wrong because
 * the measurement behind it was wrong: it compared -DDV_NO_SIMD against a
 * plain build while BOTH carried -march=x86-64-v3, so it only switched off
 * the hand-written mixer intrinsics and left the compiler auto-vectorising
 * everything else.  Measured properly, on one 16 MiB input, output
 * byte-identical in all four (1 466 584 B):
 *
 *     -fno-tree-vectorize   scalar          180.2 s
 *     default (x86-64)      SSE2, 128 bit   107.7 s   1.67x
 *     -march=x86-64-v3      AVX2, 256 bit    64.9 s   2.78x
 *     -march=x86-64-v4      AVX-512          63.8 s   2.82x
 *
 * So the width is worth 2.78x up to 256 bits and 2 % beyond it, and the
 * portable build was paying 1.66x for its portability.  It does not have to:
 * the streams are byte-identical across every width, because the mixer is
 * integer arithmetic that cannot reassociate into a different answer and
 * nothing in it overflows.  An archive written here is still readable by a
 * build made for any other machine - which is the whole point of the codec,
 * and the reason choosing the width at run time is free rather than a
 * trade.
 */
#ifndef DV_ISA
#define DV_ISA base
#endif
#define DV_CAT2(a, b) a##_##b
#define DV_CAT(a, b) DV_CAT2(a, b)
#define DV_SYM(name) DV_CAT(name, DV_ISA)

#define main DV_SYM(davinci_main_unused)
#include "../davinci/davinci.c"
#undef main

/*
 * The level is the caller's to choose, because it is the caller that knows
 * what the block holds.  It costs memory and buys ratio, and how much ratio
 * depends entirely on the content: MEASURED on 32 MiB shards, dropping from
 * level 6 to level 4 costs 1.61 % on an x86 binary and 3.94 % on English
 * prose, for the same four-fold cut in a worker's footprint.  Nothing about
 * the format changes: the level is written in every DaVinci stream header,
 * so unpack reads it back and needs no argument of its own.
 */
int DV_SYM(davinci_pack)(int level) {
    dv_build_stretch(); dv_build_rates(); dv_crc_init();
    opt_decompress = 0;
    if (level >= 1 && level <= 9) opt_level = level;
    return do_stream(stdin, stdout) ? 0 : 2;
}

int DV_SYM(davinci_unpack)(void) {
    dv_build_stretch(); dv_build_rates(); dv_crc_init();
    opt_decompress = 1;
    return do_stream(stdin, stdout) ? 0 : 2;
}
