// SPDX-License-Identifier: GPL-2.0-only
/*
 * DaVinci linked into the hz binary.
 *
 * The same trick as cwrap_hzcm.c: davinci.c is a standalone program, so its
 * main() is renamed away and the two stream verbs are exposed under names of
 * their own.  Everything else in the file is static, which is what keeps the
 * three codec wrappers from colliding - they are separate translation units.
 *
 * Built without -march, so the scalar mixer path is the one that runs here.
 * That is deliberate and costs nothing: the measurement upstream found
 * scalar, AVX2 and AVX-512 to take the same time, because scattered table
 * lookups dominate, and all three emit byte-identical streams.  An hz
 * archive written on this machine is therefore readable by a build made for
 * any other, which is the whole point of the codec.
 */
#define main davinci_main_unused
#include "../davinci/davinci.c"
#undef main

int davinci_pack(void) {
    dv_build_stretch(); dv_build_rates(); dv_crc_init();
    opt_decompress = 0;
    return do_stream(stdin, stdout) ? 0 : 2;
}

int davinci_unpack(void) {
    dv_build_stretch(); dv_build_rates(); dv_crc_init();
    opt_decompress = 1;
    return do_stream(stdin, stdout) ? 0 : 2;
}
