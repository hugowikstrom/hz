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
#
# Sizes are small on purpose. DaVinci codes at ~0.26 MiB/s on the v3 build
# and ~0.15 MiB/s on the baseline one, so every megabyte here costs about
# twelve seconds of `make test`; what this test varies is the INPUT, because
# the content decides which models fire and how far the mixer's weights
# swing, and that is the only thing that could make two vector widths
# disagree. The level is not varied: it scales the tables and cannot select
# a different mixer, which is compiled in. ISA_BYTES and ISA_LEVELS are
# there for a deliberately heavier run by hand.
set -u
HZ=${HZ:-./src/hz}
BYTES=${ISA_BYTES:-262144}
LEVELS=${ISA_LEVELS:-6}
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
cat src/cpp/*.cpp src/davinci/*.c 2>/dev/null | head -c "$BYTES" > "$tmp/text"
head -c "$BYTES" "$HZ" > "$tmp/code"
head -c "$BYTES" /dev/urandom > "$tmp/noise"

for f in text code noise; do
    [ -s "$tmp/$f" ] || continue
    for lvl in $LEVELS; do
        "$HZ" davinci pack "$lvl" < "$tmp/$f" > "$tmp/$f.v3"
        HZ_NO_AVX2=1 "$HZ" davinci pack "$lvl" < "$tmp/$f" > "$tmp/$f.base"
        if ! cmp -s "$tmp/$f.v3" "$tmp/$f.base"; then
            echo "isa-identical: FAIL - $f level $lvl differs between builds"
            fail=1
            continue
        fi
        # And each build must read the other's stream, not just match it.
        HZ_NO_AVX2=1 "$HZ" davinci unpack < "$tmp/$f.v3" > "$tmp/$f.back"
        cmp -s "$tmp/$f" "$tmp/$f.back" || {
            echo "isa-identical: FAIL - $f level $lvl does not round-trip across builds"
            fail=1
        }
    done
done

[ $fail -eq 0 ] && echo "isa-identical: both builds emit identical streams and read each other's"
exit $fail
