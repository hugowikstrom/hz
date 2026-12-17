// SPDX-License-Identifier: GPL-2.0-only
/*
 * Argus linked into the hz binary, compiled twice.
 *
 * Argus is DaVinci's model stack with a tolerant parser beside it: on JSON,
 * XML, line formats and tables the parser tells the models where in the
 * structure each byte is.  Where the sniffer finds no structure it writes
 * the bytes DaVinci would have, so it can never lose to DaVinci by more than
 * its header.  It costs 1.4-1.5x DaVinci's time, which is why codec.cpp only
 * chooses it when a sample says the structure is worth having.
 *
 * Same arrangement as cwrap_davinci.c, for the same reasons: main() is
 * renamed away, and AG_ISA suffixes everything that leaves the object file
 * so the Makefile can build a baseline object and an -march=x86-64-v3 object
 * from one source.  Unlike davinci.c, argus.c also exports nine library
 * functions; they are renamed per variant too, or the two objects would
 * collide.  The streams are byte-identical at every vector width - upstream's
 * tests/determinism.sh compares eight builds - so choosing at run time is
 * free here as well.
 */
#ifndef AG_ISA
#define AG_ISA base
#endif
#define AG_CAT2(a, b) a##_##b
#define AG_CAT(a, b) AG_CAT2(a, b)
#define AG_SYM(name) AG_CAT(name, AG_ISA)

#define argus_init       AG_SYM(argus_init)
#define argus_modelset   AG_SYM(argus_modelset)
#define argus_free       AG_SYM(argus_free)
#define argus_pack       AG_SYM(argus_pack)
#define argus_unpack     AG_SYM(argus_unpack)
#define argus_pack_ex    AG_SYM(argus_pack_ex)
#define argus_unpack_ex  AG_SYM(argus_unpack_ex)
#define argus_raw_pack   AG_SYM(argus_raw_pack)
#define argus_raw_unpack AG_SYM(argus_raw_unpack)
#define main AG_SYM(argus_main_unused)
#include "../argus/argus.c"
#undef main

/* The level is the caller's, exactly as for DaVinci: it is in the stream
 * header, so unpack reads it back and takes no argument. */
int AG_SYM(argus_worker_pack)(int level) {
    argus_init();
    opt_decompress = 0;
    if (level >= 1 && level <= 9) opt_level = level;
    return do_stream(stdin, stdout) ? 0 : 2;
}

int AG_SYM(argus_worker_unpack)(void) {
    argus_init();
    opt_decompress = 1;
    return do_stream(stdin, stdout) ? 0 : 2;
}
