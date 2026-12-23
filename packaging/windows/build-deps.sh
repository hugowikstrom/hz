#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# The three libraries hz links, built for x86-64 Windows as static archives.
#
#   packaging/windows/build-deps.sh [DIR]     (default ~/.cache/hz-opt/win/deps)
#
# Fetches the release tags named below from their own repositories into
# DIR/{zlib,zstd,xz} - unless they are already there - and compiles their
# .c files directly with `zig cc`.  Nothing of theirs is run: no configure,
# no CMake, no generated code.  liblzma's config.h is ours (xz-config.h).
# The result is DIR/lib/lib{z,zstd,lzma}.a and DIR/include, which is what
# `make windows WINDEPS=DIR` takes.
#
# zlib is held at the version the Linux distributions ship: the PNG
# transform stores a recipe for zlib's deflate, and an image packed on one
# system is rebuilt on the other only if both have the same engine.
set -euo pipefail
here="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
deps="${1:-$HOME/.cache/hz-opt/win/deps}"
jobs="${JOBS:-8}"
target="${WINTARGET:-x86_64-windows-gnu}"
ZLIB_TAG=v1.3.1     # 51b7f2abdade71cd9bb0e7a373ef2610ec6f9daf
ZSTD_TAG=v1.5.7     # f8745da6ff1ad1e7bab384bd1f9d742439278e99
XZ_TAG=v5.8.5       # 4ff438ec456af147cd881dc2e168c7d555ef5b51

mkdir -p "$deps"
fetch() {   # name url tag
    [ -d "$deps/$1/.git" ] || git clone -q --depth 1 --branch "$3" "$2" "$deps/$1"
    printf '%-5s %s %s\n' "$1" "$(git -C "$deps/$1" describe --tags)" "$(git -C "$deps/$1" rev-parse HEAD)"
}
fetch zlib https://github.com/madler/zlib "$ZLIB_TAG"
fetch zstd https://github.com/facebook/zstd "$ZSTD_TAG"
fetch xz   https://github.com/tukaani-project/xz "$XZ_TAG"

# lib NAME FLAGS -- FILES: every file to an object of its own, then one archive.
lib() {
    local name="$1" flags="$2"; shift 3
    local obj="$deps/obj/$name"
    rm -rf "$obj"; mkdir -p "$obj" "$deps/lib"
    local n=0
    for f in "$@"; do
        n=$((n+1))
        printf '%s\0%s\0' "$f" "$obj/$n-$(basename "${f%.c}").o"
    done | xargs -0 -n 2 -P "$jobs" sh -c 'zig cc -target "$0" -O2 -w $1 -c "$2" -o "$3"' "$target" "$flags"
    rm -f "$deps/lib/lib$name.a"
    zig ar rcs "$deps/lib/lib$name.a" "$obj"/*.o
}

z="$deps/zlib"
lib z "" -- "$z"/{adler32,compress,crc32,deflate,inffast,inflate,inftrees,trees,uncompr,zutil}.c

s="$deps/zstd/lib"
# The Huffman decoder's assembly is for ELF and Mach-O; the C loop it
# replaces is the same decoder.
lib zstd "-DZSTD_MULTITHREAD -DZSTD_DISABLE_ASM -DXXH_NAMESPACE=ZSTD_ -I$s -I$s/common" -- \
    "$s"/common/*.c "$s"/compress/*.c "$s"/decompress/*.c

x="$deps/xz/src"
xinc=""
for d in liblzma/api liblzma/common liblzma/check liblzma/lz liblzma/rangecoder liblzma/lzma \
         liblzma/delta liblzma/simple common; do xinc="$xinc -I$x/$d"; done
mkdir -p "$deps/xz-config"; cp "$here/xz-config.h" "$deps/xz-config/config.h"
# Left out: the table generators (programs of their own), the small-memory
# variants of the checksums, and the lzip and MicroLZMA formats hz never reads.
xfiles=()
for f in "$x"/liblzma/{check,common,delta,lz,lzma,rangecoder,simple}/*.c "$x"/common/tuklib_{cpucores,physmem}.c; do
    case "$(basename "$f")" in
        *_tablegen.c|crc_clmul_consts_gen.c|crc32_small.c|crc64_small.c|lzip_decoder.c|microlzma_*.c) ;;
        *) xfiles+=("$f") ;;
    esac
done
lib lzma "-std=gnu11 -DHAVE_CONFIG_H -DLZMA_API_STATIC -DTUKLIB_SYMBOL_PREFIX=lzma_ -I$deps/xz-config $xinc" -- "${xfiles[@]}"

mkdir -p "$deps/include"
cp "$z/zlib.h" "$z/zconf.h" "$s/zstd.h" "$s/zstd_errors.h" "$deps/include/"
cp "$x/liblzma/api/lzma.h" "$deps/include/"; rm -rf "$deps/include/lzma"; cp -r "$x/liblzma/api/lzma" "$deps/include/lzma"
ls -l "$deps"/lib/*.a
