// SPDX-License-Identifier: GPL-2.0-only
/*
 * Which DaVinci to run: the processor decides, not the build.
 *
 * cwrap_davinci.c is compiled twice - once for the baseline x86-64 that the
 * release has to run on, once with -march=x86-64-v3 - and this file picks
 * between the two the first time a stream is coded.  The measurement that
 * makes this worth doing is in cwrap_davinci.c: 256-bit vectors pack 2.78x
 * faster than scalar code and 1.66x faster than the SSE2 baseline.
 *
 * The reason it is allowed at all is that the choice cannot be observed in
 * the output.  DaVinci's mixer is integer arithmetic with clamped inputs and
 * weights sized so that no intermediate can overflow, so adding the lanes in
 * a different order cannot reach a different sum; all four widths were
 * measured to emit the same bytes.  If that ever stopped being true this
 * dispatch would turn one archive into two incompatible formats, which is
 * why tests/isa-identical.sh exists and compares the two variants byte for
 * byte on every run of `make test`.
 *
 * HZ_NO_AVX2=1 in the environment forces the baseline.  It is there for
 * exactly one job - proving the two paths agree on a machine that has AVX2 -
 * and it is not a tuning knob: the slow path is slow.
 */
#include <stdlib.h>
#ifdef _WIN32
#include "win/cpu_v3.h"      /* this toolchain's runtime cannot be asked */
#endif

int davinci_pack_base(int level);
int davinci_unpack_base(void);

#ifdef DV_HAVE_V3
int davinci_pack_v3(int level);
int davinci_unpack_v3(void);
#endif

/*
 * Resolved once and remembered.  __builtin_cpu_init() must run before
 * __builtin_cpu_supports(); the compiler inserts it in main(), but these
 * entry points are reached from a worker process that is not obliged to have
 * gone through one, so it is called here where it is cheap and certain.
 *
 * The feature asked for is the whole x86-64-v3 level rather than AVX2 alone,
 * because that is what the object file was compiled for: the compiler is
 * free to emit BMI2, FMA or LZCNT anywhere in it, and a machine with AVX2
 * but without those would fault on an instruction that has nothing to do
 * with the mixer.
 */
static int dv_use_v3(void) {
#ifdef DV_HAVE_V3
    static int chosen = -1;
    if (chosen < 0) {
        const char *off = getenv("HZ_NO_AVX2");
        if (off && *off && *off != '0') {
            chosen = 0;
        } else {
#ifdef _WIN32
            chosen = hz_cpu_v3();
#else
            __builtin_cpu_init();
            chosen = __builtin_cpu_supports("x86-64-v3") ? 1 : 0;
#endif
        }
    }
    return chosen;
#else
    return 0;
#endif
}

// Reported by `hz davinci isa`, so a run can be asked which path it took
// instead of being timed and guessed at.
const char *davinci_isa_name(void) {
    return dv_use_v3() ? "x86-64-v3" : "baseline";
}

int davinci_pack(int level) {
#ifdef DV_HAVE_V3
    if (dv_use_v3()) return davinci_pack_v3(level);
#endif
    return davinci_pack_base(level);
}

int davinci_unpack(void) {
#ifdef DV_HAVE_V3
    if (dv_use_v3()) return davinci_unpack_v3();
#endif
    return davinci_unpack_base();
}
