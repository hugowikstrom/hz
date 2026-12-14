// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * tune.h - the switches the evolution was measured with.
 *
 * In the shipped build every AGT(x) is a compile-time constant and the
 * codec reads nothing from its environment - it must not, because the bits
 * are a format constant.  Built with -DAG_TUNE, the same names are read
 * once from ARGUS_TUNE="name=value,..." so that one binary can measure a
 * round's variants.  An AG_TUNE build is an instrument and not a codec: its
 * streams are only readable with the same settings, and tests/ never use it.
 */
#ifndef AG_TUNE_H
#define AG_TUNE_H

#define AG_TUNABLES(X) \
    X(SMASK, 0x1e54)   /* which structural models are live, one bit each */ \
    X(COLP,  1)        /* the column predictor votes */ \
    X(XMIX,  3)        /* the three structural mixers, one bit each */ \
    X(XAPM,  1)        /* the two structural APMs */ \
    X(CSV,   1)        /* sniff tables and give them the CSV parser */ \
    X(DDROP, 0xfa000)  /* DaVinci models to silence when a parser runs */ \
    X(W2K,   0)        /* select the final layer by token kind as well */ \
    X(PROBE, 1)        /* settle an unsure sniff by coding a slice both ways */ \
    X(PROBE_ELSE, 0)   /* with PROBE off: 1 trusts the sniff, 0 uses no parser */

enum {
#define X(n, v) AG_T_##n,
    AG_TUNABLES(X)
#undef X
    AG_T_COUNT
};

#ifdef AG_TUNE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int ag_tune[AG_T_COUNT] = {
#define X(n, v) v,
    AG_TUNABLES(X)
#undef X
};
static void ag_tune_init(void) {
    static const char *names[AG_T_COUNT] = {
#define X(n, v) #n,
        AG_TUNABLES(X)
#undef X
    };
    const char *e = getenv("ARGUS_TUNE");
    if (!e) return;
    char *s = strdup(e), *save = NULL;
    for (char *t = strtok_r(s, ",", &save); t; t = strtok_r(NULL, ",", &save)) {
        char *eq = strchr(t, '=');
        int ok = 0;
        if (!eq) continue;
        *eq = 0;
        for (int i = 0; i < AG_T_COUNT; i++)
            if (!strcasecmp(t, names[i])) { ag_tune[i] = (int)strtol(eq + 1, NULL, 0); ok = 1; }
        if (!ok) { fprintf(stderr, "argus: unknown tunable %s\n", t); exit(2); }
    }
    free(s);
}
#define AGT(n) (ag_tune[AG_T_##n])
#else
enum {
#define X(n, v) AG_TV_##n = (v),
    AG_TUNABLES(X)
#undef X
};
#define AGT(n) (AG_TV_##n)
static void ag_tune_init(void) {}
#endif

#endif /* AG_TUNE_H */
