/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Is this processor an x86-64-v3, asked of the processor itself.
 *
 * davinci_isa.c and argus_isa.c ask the compiler's runtime on Linux
 * (__builtin_cpu_supports).  The runtime `zig cc` links for Windows has no
 * such table - the call compiles and then does not link - so the Windows
 * build reads CPUID here.  The level is everything the -march=x86-64-v3
 * object may use, not AVX2 alone (davinci_isa.c says why), and the system
 * must be saving the YMM registers, which is a separate question.
 */
#ifndef HZ_WIN_CPU_V3_H
#define HZ_WIN_CPU_V3_H

#include <cpuid.h>

static int hz_cpu_v3(void) {
    unsigned a, b, c, d;
    /* leaf 1, ECX: SSE3 SSSE3 FMA CX16 SSE4.1 SSE4.2 MOVBE POPCNT OSXSAVE AVX F16C */
    const unsigned one = 1u << 0 | 1u << 9 | 1u << 12 | 1u << 13 | 1u << 19 | 1u << 20
                       | 1u << 22 | 1u << 23 | 1u << 27 | 1u << 28 | 1u << 29;
    if (!__get_cpuid(1, &a, &b, &c, &d) || (c & one) != one) return 0;
    /* leaf 7, EBX: BMI1 AVX2 BMI2 */
    const unsigned seven = 1u << 3 | 1u << 5 | 1u << 8;
    if (!__get_cpuid_count(7, 0, &a, &b, &c, &d) || (b & seven) != seven) return 0;
    /* leaf 0x80000001, ECX: LAHF LZCNT */
    if (!__get_cpuid(0x80000001u, &a, &b, &c, &d) || (c & 0x21) != 0x21) return 0;
    /* XCR0: the system keeps XMM and YMM across a switch.  OSXSAVE, tested
     * above, is what makes the instruction legal. */
    __asm__ volatile("xgetbv" : "=a"(a), "=d"(d) : "c"(0));
    return (a & 6) == 6;
}

#endif
