// SPDX-License-Identifier: GPL-2.0-only
/*
 * Which build of Argus this processor gets.  The twin of davinci_isa.c: the
 * same question, the same switch (HZ_NO_AVX2), the same answer, because the
 * two codecs share a mixer.
 */
#include <stdlib.h>
#ifdef _WIN32
#include "win/cpu_v3.h"      /* this toolchain's runtime cannot be asked */
#endif

int argus_worker_pack_base(int level);
int argus_worker_unpack_base(void);

#ifdef DV_HAVE_V3
int argus_worker_pack_v3(int level);
int argus_worker_unpack_v3(void);
#endif

static int ag_use_v3(void) {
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

const char *argus_isa_name(void) {
    return ag_use_v3() ? "x86-64-v3" : "baseline";
}

int argus_worker_pack(int level) {
#ifdef DV_HAVE_V3
    if (ag_use_v3()) return argus_worker_pack_v3(level);
#endif
    return argus_worker_pack_base(level);
}

int argus_worker_unpack(void) {
#ifdef DV_HAVE_V3
    if (ag_use_v3()) return argus_worker_unpack_v3();
#endif
    return argus_worker_unpack_base();
}
