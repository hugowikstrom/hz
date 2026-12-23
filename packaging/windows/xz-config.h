/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * config.h for liblzma (XZ Utils 5.8.x) built for x86-64 Windows with a
 * mingw-w64 toolchain (zig cc).  Written by hand, because the Windows
 * build of hz compiles liblzma's sources directly and runs neither its
 * configure nor its CMake.  It answers what xz's CMakeLists.txt would have
 * found out: everything liblzma can code, native Windows threads, and the
 * C99 headers every mingw-w64 has.
 */
#ifndef HZ_XZ_CONFIG_H
#define HZ_XZ_CONFIG_H

#define PACKAGE_NAME "XZ Utils"
#define PACKAGE_BUGREPORT "xz@tukaani.org"
#define PACKAGE_URL "https://tukaani.org/xz/"

#define HAVE_STDBOOL_H 1
#define HAVE__BOOL 1
#define HAVE_STDINT_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_VISIBILITY 0

/* Integrity checks. */
#define HAVE_CHECK_CRC32 1
#define HAVE_CHECK_CRC64 1
#define HAVE_CHECK_SHA256 1

/* Coders: an archive may come from any hz, so the decoder knows them all. */
#define HAVE_ENCODERS 1
#define HAVE_DECODERS 1
#define HAVE_ENCODER_LZMA1 1
#define HAVE_DECODER_LZMA1 1
#define HAVE_ENCODER_LZMA2 1
#define HAVE_DECODER_LZMA2 1
#define HAVE_ENCODER_DELTA 1
#define HAVE_DECODER_DELTA 1
#define HAVE_ENCODER_X86 1
#define HAVE_DECODER_X86 1
#define HAVE_ENCODER_ARM 1
#define HAVE_DECODER_ARM 1
#define HAVE_ENCODER_ARMTHUMB 1
#define HAVE_DECODER_ARMTHUMB 1
#define HAVE_ENCODER_ARM64 1
#define HAVE_DECODER_ARM64 1
#define HAVE_ENCODER_POWERPC 1
#define HAVE_DECODER_POWERPC 1
#define HAVE_ENCODER_IA64 1
#define HAVE_DECODER_IA64 1
#define HAVE_ENCODER_SPARC 1
#define HAVE_DECODER_SPARC 1
#define HAVE_ENCODER_RISCV 1
#define HAVE_DECODER_RISCV 1

/* Match finders. */
#define HAVE_MF_HC3 1
#define HAVE_MF_HC4 1
#define HAVE_MF_BT2 1
#define HAVE_MF_BT3 1
#define HAVE_MF_BT4 1

/* Threads: the Vista primitives (SRW locks, condition variables). */
#define MYTHREAD_VISTA 1

/*
 * x86: the SSE2 match-length loop and the CLMUL checksums.  The CLMUL code
 * is compiled with a target attribute and chosen at run time by cpuid, so
 * the library still starts on a baseline x86-64.
 */
#define HAVE_IMMINTRIN_H 1
#define HAVE__MM_MOVEMASK_EPI8 1
#define HAVE_USABLE_CLMUL 1
#define HAVE_CPUID_H 1
#define HAVE_FUNC_ATTRIBUTE_CONSTRUCTOR 1
#define TUKLIB_FAST_UNALIGNED_ACCESS 1

#define SIZEOF_SIZE_T 8
#define NDEBUG 1

#endif
