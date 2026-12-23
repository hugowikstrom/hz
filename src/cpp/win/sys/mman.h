/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * <sys/mman.h> for the Windows build of hz, and nothing else: this
 * directory is on the include path of `make windows` only.
 *
 * DaVinci and Argus are vendored (src/davinci, src/argus) and not edited.
 * Their table.h asks for three things mingw-w64 does not have, all in one
 * place, and this header - the first thing table.h includes - supplies
 * them:
 *
 *   <sys/mman.h> itself.  It is wanted for madvise(MADV_HUGEPAGE), which
 *   table.h already leaves out where the macro is not defined.
 *
 *   posix_memalign().  Windows has _aligned_malloc(), whose memory must go
 *   back through _aligned_free() and never through free() - and table.h
 *   releases its tables with free().
 *
 *   So free() is replaced too, for the rest of the translation unit, by one
 *   that knows which pointers were handed out aligned.  There are three
 *   tables to a model and one model to a worker process, which is
 *   single-threaded: a short list with no lock is all it takes.
 */
#ifndef HZ_WIN_SYS_MMAN_H
#define HZ_WIN_SYS_MMAN_H

#include <errno.h>
#include <malloc.h>
#include <stdlib.h>

#define HZ_ALIGNED_MAX 64
static void *hz_aligned[HZ_ALIGNED_MAX];

__attribute__((unused))
static int hz_posix_memalign(void **out, size_t align, size_t n) {
    for (int i = 0; i < HZ_ALIGNED_MAX; i++) {
        if (hz_aligned[i]) continue;
        void *p = _aligned_malloc(n, align);
        if (!p) return ENOMEM;
        hz_aligned[i] = p;
        *out = p;
        return 0;
    }
    return ENOMEM;
}

__attribute__((unused))
static void hz_free(void *p) {
    for (int i = 0; p && i < HZ_ALIGNED_MAX; i++) {
        if (hz_aligned[i] != p) continue;
        hz_aligned[i] = NULL;
        _aligned_free(p);
        return;
    }
    free(p);
}

#define posix_memalign hz_posix_memalign
#define free hz_free

#endif
