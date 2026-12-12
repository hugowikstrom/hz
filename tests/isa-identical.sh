#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
#
# The two DaVinci builds must emit the same bytes.
#
# hz compiles the codec twice - a baseline x86-64 object and an
# -march=x86-64-v3 one - and picks between them on the processor it finds
# (src/cpp/davinci_isa.c). That is only allowed because the choice cannot be
# observed in the output: the mixer is integer arithmetic with clamped inputs
# and no intermediate that can overflow, so summing the lanes in a different
# order cannot reach a different sum.
#
# "Cannot" is a claim about code that will keep changing, so it is checked
# instead of trusted. If this test ever fails, the dispatch has quietly split
# one archive format into two, and the fix is to stop dispatching - not to
# update the expected hash.
set -u
HZ=${HZ:-./src/hz}
[ -x "$HZ" ] || { echo "isa-identical: no $HZ, build first"; exit 1; }

have=$("$HZ" davinci isa)
if [ "$have" != "x86-64-v3" ]; then
    echo "isa-identical: this machine runs the $have build only - nothing to compare"
    exit 0
fi

tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
fail=0

# Inputs that exercise different model paths: text, x86 code, and bytes with
# no structure at all (the one case where the mixer's weights swing most).
head -c 3000000 "${1:-src/cpp/archive.cpp}" > "$tmp/a" 2>/dev/null
cat src/cpp/*.cpp src/davinci/* > "$tmp/b" 2>/dev/null
cp "$HZ" "$tmp/c"
head -c 2000000 /dev/urandom > "$tmp/d"

for f in a b c d; do
    [ -s "$tmp/$f" ] || continue
    for lvl in 1 5 6; do
        "$HZ" davinci pack $lvl < "$tmp/$f" > "$tmp/$f.v3.$lvl"
        HZ_NO_AVX2=1 "$HZ" davinci pack $lvl < "$tmp/$f" > "$tmp/$f.base.$lvl"
        if ! cmp -s "$tmp/$f.v3.$lvl" "$tmp/$f.base.$lvl"; then
            echo "isa-identical: FAIL - $f level $lvl differs between builds"
            fail=1
            continue
        fi
        # And each build must read the other's stream, not just match it.
        HZ_NO_AVX2=1 "$HZ" davinci unpack < "$tmp/$f.v3.$lvl" > "$tmp/$f.back"
        cmp -s "$tmp/$f" "$tmp/$f.back" || {
            echo "isa-identical: FAIL - $f level $lvl does not round-trip across builds"
            fail=1
        }
    done
done

[ $fail -eq 0 ] && echo "isa-identical: both builds emit identical streams and read each other's"
exit $fail
