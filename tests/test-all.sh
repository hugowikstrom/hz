#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# The 44-edge-case suite: builds a tree of empty files, duplicates,
# symlinks (relative, broken, to directories), newline and non-ASCII file
# names, odd permissions and 1985/2031 timestamps; packs it in every mode
# and demands every byte, permission and timestamp back. Also tests the
# gzip surface contract (exit statuses, -c/-k/-r, stdin) and, when built,
# the GPU part.
#
#   bash tests/test-all.sh
#
# None of the edge cases is decorative. Every line below corresponds to
# something that actually breaks in archivers: empty files that look like
# missing ones, links that point out of the tree, file names with embedded
# newlines, files that are exact copies of each other (which dedup must
# hand back as two real files, not as a link), and permissions that
# silently become 644.
set -u
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
work="$(mktemp -d)"
trap 'rm -rf -- "$work"' EXIT
failed=0
pass() { printf '  \033[32mok\033[0m    %s\n' "$1"; }
fail() { printf '  \033[31mFAIL\033[0m  %s\n' "$1"; failed=$((failed+1)); }

printf '\nnvpack test suite\n\n'

# --- 1. the building blocks on their own ------------------------------------
printf 'Building blocks\n'

bits=$work/bits; mkdir -p "$bits"
head -c 3000000 /dev/urandom > "$bits/random.bin"
find "$root/src" -name '*.c' -o -name '*.py' | xargs cat > "$bits/text.txt" 2>/dev/null

if "$root/src/hzcm" pack < "$bits/text.txt" | "$root/src/hzcm" unpack | cmp -s - "$bits/text.txt"
then pass "nvcm: text round trip"; else fail "nvcm: text round trip"; fi

if "$root/src/hzcm" pack < "$bits/random.bin" | "$root/src/hzcm" unpack | cmp -s - "$bits/random.bin"
then pass "nvcm: incompressible random data"; else fail "nvcm: incompressible random data"; fi

: > "$bits/empty"
if "$root/src/hzcm" pack < "$bits/empty" | "$root/src/hzcm" unpack | cmp -s - "$bits/empty"
then pass "nvcm: empty stream"; else fail "nvcm: empty stream"; fi

# DaVinci is tested through the hz binary's own verb, which is the entry
# point hz actually uses - a standalone src/davinci would prove nothing
# about the copy linked in here.  The last check is the one that matters for
# the archive format: the scalar build inside hz must emit the same bytes as
# an upstream build with -march, or an archive written on one machine stops
# being readable on another.
if "$root/src/hz" davinci pack < "$bits/text.txt" | "$root/src/hz" davinci unpack | cmp -s - "$bits/text.txt"
then pass "dvz: text round trip"; else fail "dvz: text round trip"; fi

if "$root/src/hz" davinci pack < "$bits/random.bin" | "$root/src/hz" davinci unpack | cmp -s - "$bits/random.bin"
then pass "dvz: incompressible random data"; else fail "dvz: incompressible random data"; fi

if "$root/src/hz" davinci pack < "$bits/empty" | "$root/src/hz" davinci unpack | cmp -s - "$bits/empty"
then pass "dvz: empty stream"; else fail "dvz: empty stream"; fi

if [ -x /home/hugo/davinci/src/davinci ]; then
    head -c 2000000 "$bits/text.txt" > "$bits/dv2m"
    "$root/src/hz" davinci pack < "$bits/dv2m" > "$bits/dv.hz"
    /home/hugo/davinci/src/davinci -c "$bits/dv2m" > "$bits/dv.up"
    if cmp -s "$bits/dv.hz" "$bits/dv.up"
    then pass "dvz: hz's scalar build is byte-identical to upstream"
    else fail "dvz: hz's build differs from upstream - the format has split"; fi
fi

# Argus, through the hz binary's own verb for the same reason.  Structured
# input is where it differs from DaVinci, so that is what is round-tripped;
# on data with no structure it must fall back to DaVinci's bytes, and a
# stream that only differs in its header is the proof that it did.
python3 - "$bits" <<'PY'
import json, random, sys
random.seed(7)
rows = [{"id": 4100 + i, "name": random.choice(["Dichtsatz", "Ventil", "Pumpe", "Filter"]) + " %d/%d" % (50 + i % 9, 28 + i % 5),
         "priceSek": 1240 + 35 * (i % 17), "inStock": i % 3 != 0, "tags": ["hydraulik", "ersatz"][: 1 + i % 2]} for i in range(4000)]
open(sys.argv[1] + "/rows.json", "w").write(json.dumps({"items": rows}, indent=1))
open(sys.argv[1] + "/rows.xml", "w").write("<items>\n" + "".join(
    '  <item id="%d"><name>%s</name><price cur="SEK">%d</price></item>\n' % (r["id"], r["name"], r["priceSek"]) for r in rows) + "</items>\n")
PY
for f in rows.json rows.xml text.txt random.bin empty; do
    if "$root/src/hz" argus pack < "$bits/$f" | "$root/src/hz" argus unpack | cmp -s - "$bits/$f"
    then pass "agz: $f round trip"; else fail "agz: $f round trip"; fi
done
a=$("$root/src/hz" argus pack < "$bits/rows.json" | wc -c)
d=$("$root/src/hz" davinci pack < "$bits/rows.json" | wc -c)
if [ "$a" -lt "$d" ]
then pass "agz: smaller than dvz on structured JSON ($a < $d)"
else fail "agz: not smaller than dvz on structured JSON ($a vs $d)"; fi
a=$("$root/src/hz" argus pack < "$bits/random.bin" | wc -c)
d=$("$root/src/hz" davinci pack < "$bits/random.bin" | wc -c)
if [ $((a - d)) -le 64 ] && [ $((d - a)) -le 64 ]
then pass "agz: on data with no structure it is dvz plus a header ($a vs $d)"
else fail "agz: differs from dvz on unstructured data ($a vs $d)"; fi
HZ_NO_AVX2=1 "$root/src/hz" argus pack < "$bits/rows.xml" > "$bits/ag.base"
"$root/src/hz" argus pack < "$bits/rows.xml" > "$bits/ag.v3"
if cmp -s "$bits/ag.base" "$bits/ag.v3"
then pass "agz: the baseline and the vector build emit the same bytes"
else fail "agz: the two builds differ - the format has split"; fi

# Two models can land in one hash bucket, and the vectorised counter update
# must still train it twice.  These records make that happen where it shows:
# a build without the check writes other bytes for them.
python3 - "$bits/records" <<'PY'
import random, sys
r = random.Random(0); out = bytearray()
recs = [bytes(r.randrange(256) for _ in range(12)) for _ in range(400)]
while len(out) < 200000: out += r.choice(recs) + bytes([r.randrange(4)])
open(sys.argv[1], 'wb').write(out[:200000])
PY
for c in davinci argus; do
    HZ_NO_AVX2=1 "$root/src/hz" $c pack < "$bits/records" > "$bits/rec.base"
    "$root/src/hz" $c pack < "$bits/records" > "$bits/rec.v3"
    if cmp -s "$bits/rec.base" "$bits/rec.v3" && "$root/src/hz" $c unpack < "$bits/rec.v3" | cmp -s - "$bits/records"
    then pass "$c: models sharing a bucket code alike in both builds"
    else fail "$c: a shared bucket splits the two builds"; fi
done

# The ladder.  hzcm, DaVinci and Argus are rungs of one table (CM_LADDER in
# codec.cpp), and the probe climbs it: a rung is taken only where it is 2 %
# under the one below.  Which content wins which rung is a measurement and
# not a promise, so what is checked here is the contract the table makes -
# every rung is reachable by name, and every rung restores.  A row added to
# that table without a working unpack path would pass every other test in
# this file and lose data.
mkdir -p "$bits/stege" && cp "$bits/rows.json" "$bits/rows.xml" "$bits/stege/"
for c in hzcm davinci argus; do
    rm -rf "$bits/stege-$c.hz" "$bits/stege-$c.ut"
    if "$root/src/hz" pack "$bits/stege" "$bits/stege-$c.hz" --codec "$c" -q \
       && "$root/src/hz" unpack "$bits/stege-$c.hz" "$bits/stege-$c.ut" -q \
       && diff -rq --no-dereference "$bits/stege" "$bits/stege-$c.ut/stege" > /dev/null
    then pass "ladder rung $c: forced, packed and restored bit for bit"
    else fail "ladder rung $c: not reachable or does not restore"; fi
done
if [ -x /home/hugo/argus/src/argus ]; then
    /home/hugo/argus/src/argus pack < "$bits/rows.xml" > "$bits/ag.up"
    if cmp -s "$bits/ag.v3" "$bits/ag.up"
    then pass "agz: hz's build is byte-identical to upstream"
    else fail "agz: hz's build differs from upstream - the format has split"; fi
fi
# The sharded containers: a block cut into streams that are coded and
# decoded at once.  The shard is 8 MiB and written into the container
# (version 2); HZ_SHARD_MIB=1 makes three shards of a small file, so the
# cut, the header and the join are exercised in seconds.  The same bytes
# must come out whatever -j was (asked of the block: the register at the
# tail carries the time), the tree must come back, and a container
# claiming another shard size than its count implies must be refused.
mkdir -p "$bits/shard/t"
python3 - "$bits/shard/t/words.txt" <<'PY'
import random, sys
random.seed(7); w = [b'alpha', b'beta', b'gamma', b'delta', b'epsilon', b'zeta', b'eta', b'theta']
out = bytearray()
while len(out) < (5 << 19) + 4321: out += b' '.join(random.choice(w) for _ in range(12)) + b'\n'
open(sys.argv[1], 'wb').write(out)
PY
for c in davinci argus; do
    rm -rf "$bits/shard/o"
    if HZ_SHARD_MIB=1 "$root/src/hz" pack "$bits/shard/t" "$bits/shard/$c.hz" --codec $c -q -j 8 \
       && HZ_SHARD_MIB=1 "$root/src/hz" pack "$bits/shard/t" "$bits/shard/$c.1.hz" --codec $c -q -j 1 \
       && "$root/src/hz" list "$bits/shard/$c.hz" | grep -q "$c-p" \
       && cmp -s -n $(( $(stat -c %s "$bits/shard/$c.hz") - 4096 )) "$bits/shard/$c.hz" "$bits/shard/$c.1.hz" \
       && "$root/src/hz" unpack "$bits/shard/$c.hz" "$bits/shard/o" -q && cmp -s "$bits/shard/t/words.txt" "$bits/shard/o/t/words.txt"
    then pass "shards: $c in three 1 MiB shards, the same at -j 1 and -j 8, and restored"
    else fail "shards: $c in three shards did not round-trip"; fi
done
python3 - "$bits/shard/davinci.hz" "$bits/shard/bad.hz" <<'PY'
import sys
d = bytearray(open(sys.argv[1], 'rb').read()); i = d.index(b'DVZP2\0')
assert int.from_bytes(d[i+18:i+22], 'little') == 1 << 20
d[i+18:i+22] = (2 << 20).to_bytes(4, 'little')         # three streams, and a shard size that implies two
open(sys.argv[2], 'wb').write(d)
PY
rm -rf "$bits/shard/o"
if ! "$root/src/hz" unpack "$bits/shard/bad.hz" "$bits/shard/o" -q 2>/dev/null
then pass "shards: a container whose shard size does not match its count is refused"
else fail "shards: a container with an implausible shard size was unpacked"; fi
# The shard follows the amount of context-mixed data, and nothing else.
cat > "$bits/shard/rule.cpp" <<'CC'
#include "codec.hpp"
int main() {
    const unsigned long long M = 1ull << 20;
    return !(hz::shard_for(0) == 8 * M && hz::shard_for(512 * M) == 8 * M && hz::shard_for(512 * M + 64) == 9 * M
             && hz::shard_for(1024 * M) == 16 * M && hz::shard_for(2048 * M) == 32 * M && hz::shard_for(M * M) == 32 * M);
}
CC
if ${CXX:-g++} -std=c++17 -I "$root/src/cpp" -o "$bits/shard/rule" "$bits/shard/rule.cpp" \
   && env -u HZ_SHARD_MIB "$bits/shard/rule"
then pass "shards: 8 MiB for small archives, a 64th of the mixed data after that, 32 MiB at most"
else fail "shards: the size rule has changed"; fi
# The first container version fixed the shard at 32 MiB, so reading one
# takes a block larger than that through a context mixer: minutes.  Run
# with HZ_TEST_SLOW=1.
if [ -n "${HZ_TEST_SLOW:-}" ]; then
    mkdir -p "$bits/shard1/t"; for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14; do cat "$bits/shard/t/words.txt"; done > "$bits/shard1/t/words.txt"
    if HZ_SHARD_V1=1 "$root/src/hz" pack "$bits/shard1/t" "$bits/shard1/a.hz" --codec davinci -q \
       && grep -q -a 'DVZP1' "$bits/shard1/a.hz" && ! grep -q -a 'DVZP2' "$bits/shard1/a.hz" \
       && "$root/src/hz" unpack "$bits/shard1/a.hz" "$bits/shard1/o" -q && cmp -s "$bits/shard1/t/words.txt" "$bits/shard1/o/t/words.txt"
    then pass "shards: a version-1 container (32 MiB shards) is still read"
    else fail "shards: a version-1 container is no longer read"; fi
fi
# A tree of structured files must choose agz by itself, and must unpack.
mkdir -p "$bits/agtree" && cp "$bits/rows.json" "$bits/rows.xml" "$bits/agtree/"
if "$root/src/hz" pack "$bits/agtree" "$bits/agtree.hz" --mode smal -q && "$root/src/hz" list "$bits/agtree.hz" | grep -q argus
then pass "agz: chosen for a tree of structured files"
else fail "agz: not chosen for a tree of structured files"; fi
rm -rf "$bits/agout"
if "$root/src/hz" unpack "$bits/agtree.hz" "$bits/agout" -q && diff -r "$bits/agtree" "$bits/agout/agtree" >/dev/null 2>&1
then pass "agz: the archive unpacks to the same tree"
else fail "agz: the archive does not unpack to the same tree"; fi
if HZ_NO_ARGUS=1 "$root/src/hz" pack "$bits/agtree" "$bits/agtree-dv.hz" --mode smal -q && ! "$root/src/hz" list "$bits/agtree-dv.hz" | grep -q argus
then pass "agz: HZ_NO_ARGUS=1 keeps DaVinci"
else fail "agz: HZ_NO_ARGUS=1 was ignored"; fi

# Mode `modell`: arrays of fixed-width numbers, slow to pack, fast to unpack.
# The weights are synthetic on purpose - a Gaussian in fp16 has exactly the
# property the transform lives on, a clustered high byte over a noisy low
# one - and three bytes are appended so the file is NOT a whole number of
# elements: the tail is where a de-interleave goes wrong first.
python3 - "$bits" <<'PY'
import random, struct, sys, pathlib
out = pathlib.Path(sys.argv[1]); random.seed(20261219)
w = [random.gauss(0.0, 0.05) for _ in range(1_500_000)]
(out / 'fp16.bin').write_bytes(struct.pack('<%de' % len(w), *w) + b'\x01\x02\x03')
(out / 'fp32.bin').write_bytes(struct.pack('<%df' % 400_000, *w[:400_000]) + b'\x09')
PY
mkdir -p "$bits/mod" && cp "$bits/fp16.bin" "$bits/fp32.bin" "$bits/mod/" \
    && : > "$bits/mod/empty" && printf 'x' > "$bits/mod/one"
hz="$root/src/hz"
if "$hz" pack "$bits/mod" "$bits/mod.hz" --mode modell -q \
   && "$hz" unpack "$bits/mod.hz" "$bits/mod.ut" -q \
   && diff -rq --no-dereference "$bits/mod" "$bits/mod.ut/mod" > /dev/null
then pass "modell: fp16, fp32, an odd tail, an empty file and one byte restored bit for bit"
else fail "modell: the tree did not come back"; fi

if "$hz" list "$bits/mod.hz" | grep -q tensor
then pass "modell: the tensor container was chosen by the probe"
else fail "modell: the probe did not reach the tensor container"; fi

# The transform has to earn its place against its own backend, not against
# a weaker one: the same bytes through plain zstd -22 must come out larger.
mkdir -p "$bits/mod16" && cp "$bits/fp16.bin" "$bits/mod16/"
"$hz" pack "$bits/mod16" "$bits/m-t.hz" --codec tensor -q
"$hz" pack "$bits/mod16" "$bits/m-z.hz" --codec zstd22 -q
ts=$(stat -c%s "$bits/m-t.hz"); zs=$(stat -c%s "$bits/m-z.hz")
if [ "$ts" -lt "$zs" ]
then pass "modell: de-interleaved fp16 is smaller than the same zstd -22 flat ($ts < $zs)"
else fail "modell: the transform did not pay ($ts vs $zs)"; fi

# The contract is a fast decoder, so neither xz nor any context mixer may
# appear - not even on text, where both would be smaller.
mkdir -p "$bits/modtext" && cp "$bits/text.txt" "$bits/rows.json" "$bits/modtext/"
"$hz" pack "$bits/modtext" "$bits/modtext.hz" --mode modell -q
if "$hz" list "$bits/modtext.hz" | grep -Eq 'xz9e|hzcm|davinci|argus'
then fail "modell: a slow decoder was chosen"
else pass "modell: no xz and no context mixer, even on text"; fi

# Noise has no planes.  It must come back, and must not be charged for a
# transform that found nothing.
mkdir -p "$bits/modrand" && cp "$bits/random.bin" "$bits/modrand/"
if "$hz" pack "$bits/modrand" "$bits/modrand.hz" --mode modell -q \
   && "$hz" unpack "$bits/modrand.hz" "$bits/modrand.ut" -q \
   && cmp -s "$bits/random.bin" "$bits/modrand.ut/modrand/random.bin" \
   && [ "$(stat -c%s "$bits/modrand.hz")" -lt 3010000 ]
then pass "modell: random data restored, and not inflated"
else fail "modell: random data"; fi

# One thread and many must agree: the chunks are independent, and the answer
# may not depend on who packed them.
"$hz" pack "$bits/mod16" "$bits/m-j1.hz" --codec tensor -j 1 -q
"$hz" unpack "$bits/m-j1.hz" "$bits/m-j1.ut" -j 1 -q
# The register at an archive's tail is not the same from one pack to the
# next - a few bytes of it move - so "the same" is asked of the block:
# everything but the last 4 kB.
same_block() { cmp -s -n $(( $(stat -c%s "$1") - 4096 )) "$1" "$2"; }
if same_block "$bits/m-t.hz" "$bits/m-j1.hz" && cmp -s "$bits/fp16.bin" "$bits/m-j1.ut/mod16/fp16.bin"
then pass "modell: -j 1 and -j N write the same block and both restore"
else fail "modell: the thread count changed the result"; fi

# Token ids: a Zipf draw over a shuffled vocabulary, so the common ids are
# scattered over the whole range the way a real tokenizer's are, stored as
# uint32 with three stray bytes on the end.  Rank coding has to be chosen,
# has to beat the same container without its table, and must not be chosen
# for the weights above.
python3 - "$bits" <<'PY'
import random, struct, sys, pathlib, itertools
random.seed(20261219)
V = 50_000
ids = list(range(V)); random.shuffle(ids)
cum = list(itertools.accumulate(1.0 / (k + 1) for k in range(V)))
seq = random.choices(ids, cum_weights=cum, k=600_000)
(pathlib.Path(sys.argv[1]) / 'ids.bin').write_bytes(struct.pack('<%dI' % len(seq), *seq) + b'\x07\x08\x09')
PY
mkdir -p "$bits/modtok" && cp "$bits/ids.bin" "$bits/modtok/"
"$hz" pack "$bits/modtok" "$bits/tok.hz" --mode modell -q
HZ_NO_RANKS=1 "$hz" pack "$bits/modtok" "$bits/tok-flat.hz" --mode modell -q
"$hz" pack "$bits/modtok" "$bits/tok-j1.hz" --mode modell -j 1 -q
ks=$(stat -c%s "$bits/tok.hz"); fs=$(stat -c%s "$bits/tok-flat.hz")
if "$hz" unpack "$bits/tok.hz" "$bits/tok.ut" -q && cmp -s "$bits/ids.bin" "$bits/tok.ut/modtok/ids.bin" \
   && "$hz" unpack "$bits/tok-flat.hz" "$bits/tok-flat.ut" -q && cmp -s "$bits/ids.bin" "$bits/tok-flat.ut/modtok/ids.bin"
then pass "modell: token ids restored bit for bit, with the rank table and without"
else fail "modell: token ids did not come back"; fi
if [ "$ks" -lt $((fs * 95 / 100)) ]
then pass "modell: rank-coded ids are at least 5 % under the same container flat ($ks < $fs)"
else fail "modell: rank coding did not pay ($ks vs $fs)"; fi
if same_block "$bits/tok.hz" "$bits/tok-j1.hz"
then pass "modell: the rank table does not depend on the thread count (blocks identical)"
else fail "modell: -j 1 and -j N wrote different token archives"; fi
"$hz" pack "$bits/mod16" "$bits/m-nr.hz" --codec tensor -q; HZ_NO_RANKS=1 "$hz" pack "$bits/mod16" "$bits/m-nr2.hz" --codec tensor -q
# (Sixteen bytes of slack: the two registers carry their own timestamps and
# may pack a byte apart, which is not what is being asked.)
if [ "$(stat -c%s "$bits/m-nr.hz")" -le $(( $(stat -c%s "$bits/m-nr2.hz") + 16 )) ]
then pass "modell: the rank table never makes weights larger"
else fail "modell: weights grew with the rank table on"; fi

# JSON lines.  The records are regular; the lines between them are not, and
# those are the test: escaped quotes and backslashes, a colon and a brace
# inside a string, nested objects, arrays of objects, spacing that differs
# from line to line, an empty line, a line that is not JSON at all, CRLF, a
# NUL byte, a truncated record - and no newline at the end of the file.
python3 - "$bits" <<'PY'
import json, random, sys, pathlib
random.seed(20261219)
words = 'the of and to in is that for model token weight layer loss batch epoch data'.split()
L = []
for i in range(40_000):
    L.append(json.dumps({'id': 'r-%07d' % i, 'q': ' '.join(random.choices(words, k=random.randint(3, 30))),
        'lang': random.choice(['en', 'sv', 'de']), 'score': round(random.random(), 4),
        'ts': 1760000000 + i * 37, 'meta': {'split': 'train', 'ok': random.random() < 0.9}}))
    if i % 997 == 0:
        L += ['{"a":"quote \\" and \\\\","b":"colon: brace} [","c":[{"x":1},{"y":"]"}]}',
              '{ "a" : 1 , "b" :   null}', '', 'not json at all: {', '{"a":"cr"}\r',
              '{"a":"nul\x00byte"}', '{"a":"cut', '{}', '{"k":{"k":{"k":[]}}}', '[1,2,3]']
(pathlib.Path(sys.argv[1]) / 'rows.jsonl').write_bytes('\n'.join(L).encode() + b'\n{"last":"no newline"}')
PY
mkdir -p "$bits/modjsl" && cp "$bits/rows.jsonl" "$bits/modjsl/"
"$hz" pack "$bits/modjsl" "$bits/jsl.hz" --mode modell -q
HZ_NO_JSL=1 "$hz" pack "$bits/modjsl" "$bits/jsl-flat.hz" --mode modell -q
js=$(stat -c%s "$bits/jsl.hz"); jf=$(stat -c%s "$bits/jsl-flat.hz")
if "$hz" unpack "$bits/jsl.hz" "$bits/jsl.ut" -q && cmp -s "$bits/rows.jsonl" "$bits/jsl.ut/modjsl/rows.jsonl"
then pass "modell: JSON lines restored bit for bit, the irregular lines included"
else fail "modell: JSON lines did not come back"; fi
if [ "$js" -lt $((jf * 95 / 100)) ]
then pass "modell: columns are at least 5 % under the same container flat ($js < $jf)"
else fail "modell: the column split did not pay ($js vs $jf)"; fi

# A flipped byte in the payload must be refused, by the container or by the
# register's checksum - never handed back as weights.
python3 - "$bits/m-t.hz" "$bits/m-bad.hz" <<'PY'
import sys
d = bytearray(open(sys.argv[1], 'rb').read()); d[len(d) * 3 // 5] ^= 0x40
open(sys.argv[2], 'wb').write(d)
PY
if "$hz" unpack "$bits/m-bad.hz" "$bits/m-bad.ut" -q 2> /dev/null
then fail "modell: a damaged archive was unpacked without complaint"
else pass "modell: a damaged tensor container is refused"; fi

# The weight coder: a GGUF file is cut by its tensor table and every tensor
# gets a static model of its own - floats by plane and scale class,
# quantised records by place and high bits - with no other packer under it.
mkdir -p "$bits/modgg"
python3 "$root/tests/make-gguf.py" "$bits/modgg/m.gguf"
"$hz" pack "$bits/modgg" "$bits/gg.hz" --mode modell -q
"$hz" pack "$bits/modgg" "$bits/gg-j1.hz" --mode modell -j 1 -q
"$hz" pack "$bits/modgg" "$bits/gg-tsr.hz" --codec tensor -q
HZ_NO_LAYOUT=1 "$hz" pack "$bits/modgg" "$bits/gg-flat.hz" --mode modell -q
if "$hz" list "$bits/gg.hz" | grep -q ' weights ' \
   && "$hz" unpack "$bits/gg.hz" "$bits/gg.ut" -q \
   && "$hz" unpack "$bits/gg.hz" "$bits/gg1.ut" -j 1 -q \
   && cmp -s "$bits/modgg/m.gguf" "$bits/gg.ut/modgg/m.gguf" \
   && cmp -s "$bits/modgg/m.gguf" "$bits/gg1.ut/modgg/m.gguf"
then pass "weights: a GGUF file goes to the weight coder and comes back bit for bit, -j 1 and -j N"
else fail "weights: the GGUF file did not come back"; fi
gw=$(stat -c%s "$bits/gg.hz"); gt=$(stat -c%s "$bits/gg-tsr.hz"); gf=$(stat -c%s "$bits/gg-flat.hz")
if [ "$gw" -lt $((gt * 97 / 100)) ]
then pass "weights: at least 3 % under the tensor container on the same file ($gw < $gt)"
else fail "weights: the coder did not beat the tensor container ($gw vs $gt)"; fi
if [ "$gw" -lt $((gf * 99 / 100)) ] && "$hz" unpack "$bits/gg-flat.hz" "$bits/ggf.ut" -q \
   && cmp -s "$bits/modgg/m.gguf" "$bits/ggf.ut/modgg/m.gguf"
then pass "weights: low quant bits given their high bits pay at least 1 % ($gw < $gf)"
else fail "weights: the record layout did not pay ($gw vs $gf)"; fi
if same_block "$bits/gg.hz" "$bits/gg-j1.hz"
then pass "weights: the thread count does not reach the stream (blocks identical)"
else fail "weights: -j 1 and -j N wrote different archives"; fi
# A file cut in the middle of a tensor, a file that is no GGUF at all under
# a forced --codec weights, and a GGUF beside other files in mode modell.
mkdir -p "$bits/modcut" "$bits/modmix"
head -c 600001 "$bits/modgg/m.gguf" > "$bits/modcut/cut.gguf"
head -c 300000 /dev/urandom > "$bits/modcut/noise.bin"
printf 'GGUF' > "$bits/modcut/four.gguf"
cp "$bits/modgg/m.gguf" "$bits/modmix/"; cp "$bits/fp16.bin" "$bits/modmix/"; echo text > "$bits/modmix/readme.txt"
if "$hz" pack "$bits/modcut" "$bits/cut.hz" --codec weights -q \
   && "$hz" unpack "$bits/cut.hz" "$bits/cut.ut" -q && diff -r "$bits/modcut" "$bits/cut.ut/modcut" > /dev/null \
   && "$hz" pack "$bits/modcut" "$bits/cut2.hz" --mode modell -q \
   && "$hz" unpack "$bits/cut2.hz" "$bits/cut2.ut" -q && diff -r "$bits/modcut" "$bits/cut2.ut/modcut" > /dev/null
then pass "weights: a GGUF cut short, a bare magic and a file that is no GGUF all restored"
else fail "weights: an irregular file did not come back"; fi
if "$hz" pack "$bits/modmix" "$bits/mix.hz" --mode modell -q \
   && "$hz" unpack "$bits/mix.hz" "$bits/mix.ut" -q && diff -r "$bits/modmix" "$bits/mix.ut/modmix" > /dev/null
then pass "weights: a GGUF among other files in mode modell, all restored"
else fail "weights: the mixed tree did not come back"; fi
# safetensors: the other framing of the same floats.  It has to reach the
# weight coder, beat the tensor container, and come back; and a header that
# lies - JSON cut short, tensors that overlap, brackets nested past reason -
# has to be packed as an ordinary file and still come back.
mkdir -p "$bits/modst" "$bits/modstbad"
python3 "$root/tests/make-gguf.py" "$bits/modst/m.safetensors"
"$hz" pack "$bits/modst" "$bits/st.hz" --mode modell -q
"$hz" pack "$bits/modst" "$bits/st-tsr.hz" --codec tensor -q
sw=$(stat -c%s "$bits/st.hz"); st=$(stat -c%s "$bits/st-tsr.hz")
if "$hz" list "$bits/st.hz" | grep -q ' weights ' && [ "$sw" -lt $((st * 99 / 100)) ] \
   && "$hz" unpack "$bits/st.hz" "$bits/st.ut" -q && cmp -s "$bits/modst/m.safetensors" "$bits/st.ut/modst/m.safetensors"
then pass "weights: a safetensors file goes to the weight coder, under the tensor container, and comes back ($sw < $st)"
else fail "weights: the safetensors file was not taken, did not pay or did not come back ($sw vs $st)"; fi
python3 - "$bits/modst/m.safetensors" "$bits/modstbad" <<'PY'
import json, struct, sys
d = open(sys.argv[1], 'rb').read(); n = struct.unpack('<Q', d[:8])[0]; head = json.loads(d[8:8 + n]); body = d[8 + n:]
def write(name, text): open(sys.argv[2] + '/' + name, 'wb').write(struct.pack('<Q', len(text)) + text + body)
write('cut.safetensors', d[8:8 + n - 40])                                  # JSON that stops in the middle
over = json.loads(json.dumps(head)); k = [x for x in over if x != '__metadata__']
over[k[1]]['data_offsets'] = over[k[0]]['data_offsets']                    # two tensors on the same bytes
write('overlap.safetensors', json.dumps(over).encode())
write('deep.safetensors', b'{"a":' + b'[' * 5000 + b']' * 5000 + b'}')     # brackets five thousand deep
far = json.loads(json.dumps(head)); far[k[0]]['data_offsets'] = [0, 1 << 60]
write('far.safetensors', json.dumps(far).encode())                         # a tensor that ends beyond the file
open(sys.argv[2] + '/long.safetensors', 'wb').write(struct.pack('<Q', 1 << 50) + b'{' + body[:1000])
PY
if "$hz" pack "$bits/modstbad" "$bits/stbad.hz" --mode modell -q \
   && "$hz" unpack "$bits/stbad.hz" "$bits/stbad.ut" -q && diff -r "$bits/modstbad" "$bits/stbad.ut/modstbad" > /dev/null \
   && "$hz" pack "$bits/modstbad" "$bits/stbad2.hz" --codec weights -q \
   && "$hz" unpack "$bits/stbad2.hz" "$bits/stbad2.ut" -q && diff -r "$bits/modstbad" "$bits/stbad2.ut/modstbad" > /dev/null
then pass "weights: five safetensors files with lying headers, all packed and restored"
else fail "weights: a safetensors file with a bad header was not restored"; fi
# whisper.cpp's ggml: no tensor table, a header in front of each tensor.  One
# Q5_0 block in ten of the test file is a copy of an earlier one; the coder
# has to find the tensors, say "the same as before" for the copies, and
# return the file.  Cut in the middle of a tensor it is still a ggml file;
# with one tensor's type made unknown it is not, and comes back anyway.
mkdir -p "$bits/modgm" "$bits/modgmbad"
python3 "$root/tests/make-gguf.py" "$bits/modgm/w.bin"
"$hz" pack "$bits/modgm" "$bits/gm.hz" --mode modell -q
HZ_NO_REPEATS=1 "$hz" pack "$bits/modgm" "$bits/gm-nr.hz" --mode modell -q
mw=$(stat -c%s "$bits/gm.hz"); mn=$(stat -c%s "$bits/gm-nr.hz")
if "$hz" list "$bits/gm.hz" | grep -q ' weights ' \
   && "$hz" unpack "$bits/gm.hz" "$bits/gm.ut" -q && cmp -s "$bits/modgm/w.bin" "$bits/gm.ut/modgm/w.bin" \
   && "$hz" unpack "$bits/gm-nr.hz" "$bits/gmn.ut" -q && cmp -s "$bits/modgm/w.bin" "$bits/gmn.ut/modgm/w.bin"
then pass "weights: a whisper ggml file goes to the weight coder and comes back, with repeats listed and without"
else fail "weights: the ggml file was not taken or did not come back"; fi
if [ "$mw" -lt $((mn * 97 / 100)) ]
then pass "weights: blocks that repeat are said to, at least 3 % smaller ($mw < $mn)"
else fail "weights: listing the repeats did not pay ($mw vs $mn)"; fi
# A Q5_0 nibble byte holds the low halves of two quants whose high bits lie
# in two other bytes.  The learner has to find both: with second sources
# switched off the same file must be larger, and both archives come back.
HZ_NO_PAIRS=1 "$hz" pack "$bits/modgm" "$bits/gm-np.hz" --mode modell -q
mp=$(stat -c%s "$bits/gm-np.hz")
if [ "$mw" -lt $((mp * 99 / 100)) ] && "$hz" unpack "$bits/gm-np.hz" "$bits/gmp.ut" -q && cmp -s "$bits/modgm/w.bin" "$bits/gmp.ut/modgm/w.bin"
then pass "weights: a byte that leans on two others is given both, at least 1 % smaller ($mw < $mp)"
else fail "weights: the second source did not pay or did not come back ($mw vs $mp)"; fi
head -c 200001 "$bits/modgm/w.bin" > "$bits/modgmbad/cut.bin"
python3 - "$bits/modgm/w.bin" "$bits/modgmbad/type.bin" <<'PY'
import sys
d = bytearray(open(sys.argv[1], 'rb').read()); k = d.find(b'encoder.blocks.0.mlp.0.weight')
d[k - 12] = 77                                                              # that tensor's type: one nobody has
open(sys.argv[2], 'wb').write(d)
PY
if "$hz" pack "$bits/modgmbad" "$bits/gmbad.hz" --mode modell -q \
   && "$hz" unpack "$bits/gmbad.hz" "$bits/gmbad.ut" -q && diff -r "$bits/modgmbad" "$bits/gmbad.ut/modgmbad" > /dev/null
then pass "weights: a ggml file cut short and one with an unknown tensor type, both restored"
else fail "weights: an irregular ggml file did not come back"; fi
# The same file as a block of its own, packed from a map and written out a
# window of parts at a time: what a model larger than memory goes through.
# HZ_ALONE_FROM brings the 256 MiB threshold down to a file a test can make.
# The four modes are promises about time, and what they share: a file of
# weights goes to the weight coder in each of them, among other files too.
# normal, the default, takes no context mixer; small cuts one into shards;
# ultra runs it as a single stream.
mkdir -p "$bits/modes/t" && cp "$bits/modgg/m.gguf" "$bits/modes/t/" && cp "$bits/shard/t/words.txt" "$bits/modes/t/"
modes_ok=1
for m in fast normal smal ultra; do
    rm -rf "$bits/modes/o"
    HZ_SHARD_MIB=1 "$hz" pack "$bits/modes/t" "$bits/modes/$m.hz" --mode $m -q \
        && "$hz" list "$bits/modes/$m.hz" | grep -q ' weights ' \
        && "$hz" unpack "$bits/modes/$m.hz" "$bits/modes/o" -q \
        && diff -rq "$bits/modes/t" "$bits/modes/o/t" > /dev/null || { modes_ok=0; echo "        mode $m"; }
done
if [ $modes_ok = 1 ]; then pass "modes: a GGUF beside other files goes to the weight coder in fast, normal, smal and ultra"
else fail "modes: a mode lost the weight coder or the tree"; fi
"$hz" pack "$bits/modes/t" "$bits/modes/default.hz" -q
l() { "$hz" list "$bits/modes/$1.hz" | grep ' text '; }
if "$hz" pack "$bits/modes/t" "$bits/modes/say.hz" | grep -q 'mode normal' \
   && ! l default | grep -Eq 'davinci|argus|hzcm' && ! l normal | grep -Eq 'davinci|argus|hzcm'
then pass "modes: the default is normal, and normal takes no context mixer"
else fail "modes: the default mode is not normal, or normal took a context mixer"; fi
if l smal | grep -Eq '(davinci|argus|hzcm)-p ' && l ultra | grep -Eq '(davinci|argus|hzcm) ' \
   && [ "$(stat -c%s "$bits/modes/ultra.hz")" -lt "$(stat -c%s "$bits/modes/smal.hz")" ]
then pass "modes: smal cuts the mixer's block into shards, ultra codes it as one stream and is smaller"
else fail "modes: smal and ultra do not differ as they should"; fi
# tar's way of typing it: cf, xf, tf, dashed or not, and - for a pipe.
tw="$bits/tar"; mkdir -p "$tw/src/d/sub" "$tw/o1" "$tw/o2" "$tw/o3" "$tw/o4"
cp "$bits/shard/t/words.txt" "$tw/src/d/a.txt"; echo hi > "$tw/src/d/sub/b.txt"; ln -s a.txt "$tw/src/d/l"
if ( cd "$tw" && "$hz" cf d.hz -C src d && "$hz" xf d.hz -C o1 && diff -r src/d o1/d > /dev/null \
     && "$hz" -cf d2.hz src/d && "$hz" -xf d2.hz -C o3 && diff -r src/d o3/d > /dev/null \
     && [ "$("$hz" tf d.hz | tr '\n' ' ')" = "d/ d/a.txt d/l -> a.txt d/sub/ d/sub/b.txt " ] \
     && "$hz" tvf d.hz | grep -q '^-rw.* d/sub/b.txt$' )
then pass "tar surface: cf, xf -C and tf, with and without the dash"
else fail "tar surface: cf, xf or tf did not do what tar's do"; fi
if ( cd "$tw/src" && "$hz" cf - d ) | "$hz" xf - -C "$tw/o2" && diff -r "$tw/src/d" "$tw/o2/d" > /dev/null \
   && "$hz" czf "$tw/f.hz" "$tw/src/d/a.txt" && "$hz" xf "$tw/f.hz" -C "$tw/o4" && cmp -s "$tw/src/d/a.txt" "$tw/o4/a.txt" \
   && tar cf - -C "$tw/src" d | "$hz" | "$hz" -d | tar tf - | grep -q '^d/sub/b.txt$'
then pass "pipes: hz cf - | hz xf -, one file through czf, and tar | hz | hz -d | tar"
else fail "pipes: an archive did not survive a pipe"; fi
# Several members in one archive unpack side by side, into a target that
# keeps its own mode; members are picked out by the names tf prints.
mkdir -p "$tw/m/a/sub" "$tw/m/b" "$tw/p1" "$tw/p2" "$tw/p3"; chmod 750 "$tw/p1"
cp "$bits/shard/t/words.txt" "$tw/m/a/x.txt"; echo deep > "$tw/m/a/sub/y.txt"; echo other > "$tw/m/b/z.txt"; echo one > "$tw/m/f.txt"
if ( cd "$tw/m" && "$hz" cf ../m.hz a b f.txt ) && "$hz" xf "$tw/m.hz" -C "$tw/p1" \
   && diff -r "$tw/m" "$tw/p1" > /dev/null && [ "$(stat -c %a "$tw/p1")" = 750 ] \
   && [ "$("$hz" tf "$tw/m.hz" | tr '\n' ' ')" = "f.txt a/ a/x.txt a/sub/ a/sub/y.txt b/ b/z.txt " ]
then pass "tar surface: several members in one archive, unpacked side by side"
else fail "tar surface: several members did not come back as they went in"; fi
if "$hz" xf "$tw/m.hz" -C "$tw/p2" a/sub b/z.txt && [ "$(cd "$tw/p2" && find . -type f | sort | tr '\n' ' ')" = "./a/sub/y.txt ./b/z.txt " ] \
   && ( cd "$tw/m" && "$hz" cf - a b ) | "$hz" xf - -C "$tw/p3" b && [ "$(cd "$tw/p3" && find . -type f)" = "./b/z.txt" ] \
   && "$hz" xf "$tw/d.hz" -C "$tw/p3" d/sub/b.txt && [ -f "$tw/p3/d/sub/b.txt" ] && [ ! -e "$tw/p3/d/a.txt" ]
then pass "tar surface: members picked out by name, from a file and from a pipe"
else fail "tar surface: picking members out did not give those and only those"; fi
if ! "$hz" xf "$tw/d.hz" member 2>/dev/null && ! ( cd "$tw" && "$hz" cf two.hz m/a p1/a ) 2>/dev/null \
   && ( cd "$tw" && "$hz" -c -f -k src/d/a.txt | "$hz" -d | cmp -s - src/d/a.txt )
then pass "tar surface: what it does not do is refused, and gzip's -c -f is still gzip's"
else fail "tar surface: a refusal is missing, or it took gzip's flags"; fi

# The mode is smal.  It was named small until 2.3.1, and that name is gone;
# the Swedish liten still means it.
"$hz" pack "$bits/modes/t" "$bits/modes/a-liten.hz" --läge liten -q
if ! "$hz" pack "$bits/modes/t" "$bits/modes/a-small.hz" --mode small -q 2>/dev/null \
   && "$hz" list "$bits/modes/a-liten.hz" | grep ' text ' | grep -Eq 'davinci|argus|hzcm'
then pass "modes: the mode is named smal; small is refused and liten still means it"
else fail "modes: small was accepted, or liten no longer means smal"; fi
if [ "$(stat -c%s "$bits/modes/fast.hz")" -ge "$(stat -c%s "$bits/modes/normal.hz")" ]
then pass "modes: fast is not smaller than normal"
else fail "modes: fast came out smaller than normal"; fi
# Token ids and JSON lines reach the tensor container outside mode modell
# too, where the probe finds it 2 % under zstd and xz.
mkdir -p "$bits/modes/j" && cp "$bits/rows.jsonl" "$bits/modes/j/"
if "$hz" pack "$bits/modes/j" "$bits/modes/j.hz" --mode normal -q \
   && "$hz" unpack "$bits/modes/j.hz" "$bits/modes/jo" -q && cmp -s "$bits/rows.jsonl" "$bits/modes/jo/j/rows.jsonl"
then pass "modes: JSON lines in mode normal come back ($("$hz" list "$bits/modes/j.hz" | awk '/block/{print $4}' | tr '\n' ' '))"
else fail "modes: JSON lines in mode normal did not come back"; fi

if HZ_ALONE_FROM=100000 "$hz" pack "$bits/modgg" "$bits/gg-str.hz" --mode modell -q \
   && same_block "$bits/gg.hz" "$bits/gg-str.hz" \
   && HZ_ALONE_FROM=100000 "$hz" unpack "$bits/gg-str.hz" "$bits/ggs.ut" -q \
   && HZ_ALONE_FROM=100000 "$hz" unpack "$bits/gg-str.hz" "$bits/ggs1.ut" -j 1 -q \
   && cmp -s "$bits/modgg/m.gguf" "$bits/ggs.ut/modgg/m.gguf" \
   && cmp -s "$bits/modgg/m.gguf" "$bits/ggs1.ut/modgg/m.gguf" \
   && "$hz" unpack "$bits/gg-str.hz" "$bits/ggs2.ut" -q && cmp -s "$bits/modgg/m.gguf" "$bits/ggs2.ut/modgg/m.gguf"
then pass "weights: streamed to and from the archive, the same block and the same file"
else fail "weights: the streaming path disagrees with the one in memory"; fi
if HZ_ALONE_FROM=100000 "$hz" pack "$bits/modmix" "$bits/mix-str.hz" --mode modell -q \
   && HZ_ALONE_FROM=100000 "$hz" unpack "$bits/mix-str.hz" "$bits/mixs.ut" -q \
   && diff -r "$bits/modmix" "$bits/mixs.ut/modmix" > /dev/null
then pass "weights: large files as blocks of their own beside small ones, all restored"
else fail "weights: the mixed tree did not come back through the streaming path"; fi
# A streamed unpack that fails must not leave half a model behind.
python3 - "$bits/gg-str.hz" "$bits/gg-strbad.hz" <<'PY'
import sys
d = bytearray(open(sys.argv[1], 'rb').read()); d[len(d) * 6 // 10] ^= 0x41
open(sys.argv[2], 'wb').write(d)
PY
if ! HZ_ALONE_FROM=100000 "$hz" unpack "$bits/gg-strbad.hz" "$bits/ggsb.ut" -q 2>/dev/null \
   && [ ! -e "$bits/ggsb.ut/modgg/m.gguf" ]
then pass "weights: a damaged archive refused mid-stream leaves no partial file"
else fail "weights: a damaged streamed archive was accepted or left a partial file"; fi
# An archive says where its files go, and an archive can be written by
# anyone.  The register of an honest one is rewritten to name a path above
# the target and an absolute one; both must be refused with nothing written
# outside, and the same rewrite to a harmless name must still unpack - or
# the refusals would prove nothing.
mkdir -p "$bits/trav/tree/aa" "$bits/trav/out/deep/er"
python3 - "$bits/trav" "$hz" <<'PY'
import os, struct, subprocess, sys
W, hz = sys.argv[1], sys.argv[2]
open(W + '/tree/aa/bbbbbbb.txt', 'w').write('hello\n' * 50)
subprocess.run([hz, 'pack', W + '/tree', W + '/a.hz', '--mode', 'fast', '-q'], check=True)
d = open(W + '/a.hz', 'rb').read(); off, rawlen = struct.unpack('<QQ', d[-16:])
reg = subprocess.run(['zstd', '-d', '-c'], input=d[off:-16], capture_output=True, check=True).stdout
for name, new in (('up.hz', b'../../evil.txt'), ('abs.hz', b'/tmp/hz-evil.t'), ('ok.hz', b'aa/ccccccc.txt')):
    r = reg.replace(b'aa/bbbbbbb.txt', new); assert r != reg
    z = subprocess.run(['zstd', '-19', '-c'], input=r, capture_output=True, check=True).stdout
    open(W + '/' + name, 'wb').write(d[:off] + z + struct.pack('<QQ', off, len(r)))
PY
rm -f /tmp/hz-evil.t
if "$hz" unpack "$bits/trav/ok.hz" "$bits/trav/out/deep/er" -q && [ -f "$bits/trav/out/deep/er/tree/aa/ccccccc.txt" ] \
   && ! "$hz" unpack "$bits/trav/up.hz" "$bits/trav/out/deep/er" -q 2>/dev/null \
   && ! "$hz" unpack "$bits/trav/abs.hz" "$bits/trav/out/deep/er" -q 2>/dev/null \
   && [ ! -e "$bits/trav/out/deep/evil.txt" ] && [ ! -e "$bits/trav/out/evil.txt" ] && [ ! -e /tmp/hz-evil.t ]
then pass "unpack: an archive naming a path above the target or an absolute one is refused, nothing written outside"
else fail "unpack: an archive wrote, or could have written, outside its target"; fi
# A safetensors header whose brackets hide from a lexical depth count
# behind a malformed literal ran the JSON reader's stack out.  The reader
# now counts for itself; the file is an ordinary file and comes back.
mkdir -p "$bits/moddeep"
python3 - "$bits/moddeep/m.safetensors" <<'PY'
import struct, sys
h = b'{"a":t"xx,"b":' + b'[' * 400000
open(sys.argv[1], 'wb').write(struct.pack('<Q', len(h)) + h + bytes(4096))
PY
if "$hz" pack "$bits/moddeep" "$bits/deep.hz" --mode modell -q 2>/dev/null \
   && "$hz" unpack "$bits/deep.hz" "$bits/deep.ut" -q && cmp -s "$bits/moddeep/m.safetensors" "$bits/deep.ut/moddeep/m.safetensors"
then pass "weights: four hundred thousand brackets in a safetensors header, packed and restored"
else fail "weights: a deeply nested safetensors header crashed the packer or was not restored"; fi
# Training data streams too: token ids and JSON lines in the tensor
# container, and a file nothing shrinks, stored as it is.  The tensor
# container streams from four times HZ_ALONE_FROM.  The streamed archive
# must unpack through both readers, and an archive packed in memory must
# unpack through the streaming one - the container is the same.
mkdir -p "$bits/modtr"
cp "$bits/ids.bin" "$bits/rows.jsonl" "$bits/modtr/"
head -c 300000 /dev/urandom > "$bits/modtr/noise.dat"
ts=$(stat -c%s "$bits/ids.bin"); js=$(stat -c%s "$bits/rows.jsonl"); from=$(( (ts < js ? ts : js) / 4 ))
[ "$from" -gt 300000 ] && from=300000
if HZ_ALONE_FROM=$from "$hz" pack "$bits/modtr" "$bits/tr-str.hz" --mode modell -q \
   && "$hz" pack "$bits/modtr" "$bits/tr-mem.hz" --mode modell -q \
   && HZ_ALONE_FROM=$from "$hz" unpack "$bits/tr-str.hz" "$bits/trs.ut" -q && diff -r "$bits/modtr" "$bits/trs.ut/modtr" > /dev/null \
   && HZ_ALONE_FROM=$from "$hz" unpack "$bits/tr-str.hz" "$bits/trs1.ut" -j 1 -q && diff -r "$bits/modtr" "$bits/trs1.ut/modtr" > /dev/null \
   && "$hz" unpack "$bits/tr-str.hz" "$bits/trs2.ut" -q && diff -r "$bits/modtr" "$bits/trs2.ut/modtr" > /dev/null \
   && HZ_ALONE_FROM=$from "$hz" unpack "$bits/tr-mem.hz" "$bits/trm.ut" -q && diff -r "$bits/modtr" "$bits/trm.ut/modtr" > /dev/null \
   && HZ_ALONE_FROM=$from "$hz" -t "$bits/tr-str.hz" > /dev/null 2>&1 \
   && [ "$("$hz" list "$bits/tr-str.hz" | grep -c ' tensor ')" -ge 2 ]
then pass "modell: token ids and JSON lines streamed to and from the archive, both readers agree"
else fail "modell: training data did not come back through the streaming path"; fi
# The tensor container gained a sum per chunk (version 2).  One written the
# old way must still be read, by both readers, and is 16 bytes a chunk
# smaller for it.
if HZ_TSR_V1=1 HZ_ALONE_FROM=$from "$hz" pack "$bits/modtr" "$bits/tr-v1.hz" --mode modell -q \
   && [ "$(stat -c%s "$bits/tr-v1.hz")" -lt "$(stat -c%s "$bits/tr-str.hz")" ] \
   && HZ_ALONE_FROM=$from "$hz" unpack "$bits/tr-v1.hz" "$bits/trv1.ut" -q && diff -r "$bits/modtr" "$bits/trv1.ut/modtr" > /dev/null \
   && "$hz" unpack "$bits/tr-v1.hz" "$bits/trv1m.ut" -q && diff -r "$bits/modtr" "$bits/trv1m.ut/modtr" > /dev/null
then pass "modell: a tensor container of version 1 is still read, streamed and in memory"
else fail "modell: a version 1 tensor container did not come back"; fi
# A file nothing shrinks is stored as it is, and a large one is written
# from its map and read back from the archive's without a copy in between.
mkdir -p "$bits/modra"
head -c 400000 /dev/urandom > "$bits/modra/noise.dat"
python3 - "$bits/modra" <<'PY'
import sys; open(sys.argv[1] + '/note.txt', 'w').write('a small file beside the large one\n' * 20)
PY
if HZ_ALONE_FROM=100000 "$hz" pack "$bits/modra" "$bits/ra-str.hz" --mode modell -q \
   && "$hz" list "$bits/ra-str.hz" | grep -q ' ra ' \
   && HZ_ALONE_FROM=100000 "$hz" unpack "$bits/ra-str.hz" "$bits/ras.ut" -q && diff -r "$bits/modra" "$bits/ras.ut/modra" > /dev/null \
   && "$hz" unpack "$bits/ra-str.hz" "$bits/ras2.ut" -q && diff -r "$bits/modra" "$bits/ras2.ut/modra" > /dev/null \
   && HZ_ALONE_FROM=100000 "$hz" -t "$bits/ra-str.hz" > /dev/null 2>&1
then pass "modell: a stored file streamed to and from the archive"
else fail "modell: the stored file did not come back through the streaming path"; fi
python3 - "$bits/ra-str.hz" "$bits/ra-strbad.hz" <<'PY'
import sys
d = bytearray(open(sys.argv[1], 'rb').read()); d[len(d) // 2] ^= 0x41
open(sys.argv[2], 'wb').write(d)
PY
if ! HZ_ALONE_FROM=100000 "$hz" unpack "$bits/ra-strbad.hz" "$bits/rasb.ut" -q 2>/dev/null \
   && [ ! -e "$bits/rasb.ut/modra/noise.dat" ]
then pass "modell: a stored file with one byte changed is refused and not left behind"
else fail "modell: a damaged stored file was accepted or left behind"; fi
trbad=0
for at in 23 47 71; do
    python3 - "$bits/tr-str.hz" "$bits/tr-strbad.hz" "$at" <<'PY'
import sys
d = bytearray(open(sys.argv[1], 'rb').read()); k = int(sys.argv[3]); d[len(d) * k // 100] ^= 0x41
open(sys.argv[2], 'wb').write(d)
PY
    if HZ_ALONE_FROM=$from timeout 60 "$hz" unpack "$bits/tr-strbad.hz" "$bits/trsb$at.ut" -q 2> /dev/null; then
        diff -r "$bits/modtr" "$bits/trsb$at.ut/modtr" > /dev/null || trbad=$((trbad+1))
    else
        # whichever file the damage was in must not be there, wrong
        for f in ids.bin rows.jsonl noise.dat; do
            [ -e "$bits/trsb$at.ut/modtr/$f" ] && ! cmp -s "$bits/modtr/$f" "$bits/trsb$at.ut/modtr/$f" && trbad=$((trbad+1))
        done
    fi
done
if [ $trbad -eq 0 ]
then pass "modell: three damaged streamed archives refused, no wrong file left behind"
else fail "modell: $trbad damaged streamed archives were accepted or left a wrong file"; fi
# Damage anywhere in the archive is an error message: never a crash, never
# a hang, and never weights that are not the ones that went in.
bad=0
for at in 3 9 17 29 41 53 61 67 73 79 83 89 97; do
    python3 - "$bits/gg.hz" "$bits/gg-bad.hz" "$at" <<'PY'
import sys
d = bytearray(open(sys.argv[1], 'rb').read()); k = int(sys.argv[3])
d[len(d) * k // 100] ^= 1 << (k % 8); d[len(d) * k // 100 + 7] ^= 0xA5
open(sys.argv[2], 'wb').write(d)
PY
    rm -rf "$bits/gg-bad.ut"
    timeout 60 "$hz" unpack "$bits/gg-bad.hz" "$bits/gg-bad.ut" -q 2> /dev/null; rc=$?
    if [ $rc -eq 0 ] && cmp -s "$bits/modgg/m.gguf" "$bits/gg-bad.ut/modgg/m.gguf"; then :   # damage outside the data
    elif [ $rc -eq 0 ] || [ $rc -ge 124 ]; then bad=$((bad+1)); fi
done
if [ $bad -eq 0 ]
then pass "weights: thirteen damaged archives, each refused with an error"
else fail "weights: $bad damaged archives crashed, hung or unpacked wrong"; fi

jpg="$(find "$root/corpus/foto" -name '*.jpg' 2>/dev/null | head -1)"
if [ -n "$jpg" ]; then
    if "$root/src/hzjpg" pack < "$jpg" | "$root/src/hzjpg" unpack | cmp -s - "$jpg"
    then pass "nvjpg: baseline JPEG round trip"; else fail "nvjpg: baseline JPEG"; fi
fi

# A PNG with no known deflate engine must be refused, not stored wrong.
python3 - "$root" <<'PY' && pass "png: unknown engine refused instead of guessed" || fail "png: unknown engine"
import sys, zlib, struct, pathlib
sys.path.insert(0, sys.argv[1] + '/src')
import png
# A PNG whose IDAT was packed with a stream no zlib setting reproduces
# (here: raw deflate with an atypical level combination via two
# concatenated streams).
raw = bytes(range(256)) * 64
c = zlib.compressobj(9, zlib.DEFLATED, 15, 9, 0)
stream = c.compress(raw[:100]) + c.flush(zlib.Z_FULL_FLUSH)
c2 = zlib.compressobj(1, zlib.DEFLATED, 15, 9, 0)
stream += c2.compress(raw[100:]) + c2.flush()
def chunk(kind, data):
    return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
blob = (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 16, 16, 8, 6, 0, 0, 0))
        + chunk(b'IDAT', stream) + chunk(b'IEND', b''))
p = pathlib.Path(sys.argv[1]) / 'tests' / '.tmp.png'
p.write_bytes(blob)
try:
    r = png.unfold(str(p))             # the module's API name
finally:
    p.unlink()
sys.exit(0 if r is None else 1)
PY

# --- 2. the whole tree of edge cases -----------------------------------------
printf '\nEdge cases in the tree\n'
t="$work/tree"
mkdir -p "$t/empty-dir" "$t/deep/one/two/three/four" "$t/names"
: > "$t/zero-byte"
printf 'a' > "$t/one-byte"
printf 'same content\n' > "$t/dup-a"
printf 'same content\n' > "$t/dup-b"
printf 'same content\n' > "$t/deep/one/dup-c"
head -c 200000 /dev/urandom > "$t/random.bin"
head -c 1000000 /dev/zero > "$t/zeros.bin"
seq 1 50000 > "$t/numbers.txt"
printf '#!/bin/sh\necho hi\n' > "$t/script.sh"; chmod 755 "$t/script.sh"
chmod 600 "$t/one-byte"; chmod 444 "$t/zero-byte"
printf 'secret' > "$t/locked"; chmod 400 "$t/locked"
ln -s ../dup-a "$t/deep/link-relative"
ln -s /does/not/exist "$t/link-broken"
ln -s . "$t/link-dir"
printf 'x' > "$t/names/with spaces and ÅÄÖ.txt"
printf 'y' > "$t/names/$(printf 'new\nline')"
printf 'z' > "$t/names/-starts-with-dash"
printf 'q' > "$t/names/.hidden"
cp "$jpg" "$t/photo.jpg" 2>/dev/null || true
find "$root/corpus/png" -name '*.png' 2>/dev/null | head -2 | while read -r f; do cp "$f" "$t/image-$(basename "$f")"; done
touch -d '1985-03-14 12:34:56.123456789' "$t/numbers.txt"
touch -d '2031-01-01 00:00:00' "$t/one-byte"
chmod 700 "$t/empty-dir"

# The gpu mode is tried only if the gpu part is built AND the device
# answers. A machine without vulkan must run the rest of the suite without
# seeing a single failure.
modes="fast normal smal ultra"
if [ -x "$root/src/hzgpu" ] && "$root/src/hzgpu" device --quiet >/dev/null 2>&1; then
    modes="$modes gpu"
fi

for mode in $modes; do
    ark="$work/test-$mode.nv"; out="$work/out-$mode"
    if ! "$root/src/hz" pack "$t" "$ark" -q --mode "$mode" 2>"$work/err.txt"; then
        fail "mode $mode: packing failed"; sed 's/^/        /' "$work/err.txt"; continue
    fi
    mkdir -p "$out"
    if ! "$root/src/hz" unpack "$ark" "$out" -q 2>"$work/err.txt"; then
        fail "mode $mode: unpacking failed"; sed 's/^/        /' "$work/err.txt"; continue
    fi
    if diff -rq --no-dereference "$t" "$out/$(basename "$t")" > "$work/diff.txt" 2>&1; then
        pass "mode $mode: contents identical ($(stat -c%s "$ark") bytes)"
    else
        fail "mode $mode: contents differ"; head -5 "$work/diff.txt" | sed 's/^/        /'
    fi
    # Permissions and times are compared separately: diff does not see them.
    ( cd "$t" && find . -printf '%P %m %T@\n' | sort ) > "$work/a.txt"
    ( cd "$out/$(basename "$t")" && find . -printf '%P %m %T@\n' | sort ) > "$work/b.txt"
    if cmp -s "$work/a.txt" "$work/b.txt"; then
        pass "mode $mode: permissions and times identical"
    else
        fail "mode $mode: permissions or times differ"
        diff "$work/a.txt" "$work/b.txt" | head -5 | sed 's/^/        /'
    fi
    # Duplicates must come back as real files, not as hard links.
    if [ "$(stat -c%h "$out/$(basename "$t")/dup-a")" = 1 ]; then
        pass "mode $mode: dedup returns independent files"
    else
        fail "mode $mode: dedup left hard links behind"
    fi
done

# The Swedish verbs (packa, packa-upp, lista, prova, --läge) are a permanent
# alias surface: published measurements and old scripts call them, so this
# one round exercises the aliases ON PURPOSE — everything else in the suite
# speaks English to the binary.
if "$root/src/hz" packa "$t" "$work/alias.nv" -q --läge snabb 2>/dev/null \
   && mkdir -p "$work/out-alias" \
   && "$root/src/hz" packa-upp "$work/alias.nv" "$work/out-alias" -q 2>/dev/null \
   && diff -rq --no-dereference "$t" "$work/out-alias/$(basename "$t")" >/dev/null 2>&1 \
   && "$root/src/hz" lista "$work/alias.nv" >/dev/null 2>&1
then pass "Swedish aliases: packa/packa-upp/lista round trip"
else fail "Swedish aliases: the permanent alias surface broke"; fi

# --- 2b. the GPU part (nvgpu and the nvlz codec) -----------------------------
# Three things are tested, and they are the three that make the gpu path
# usable or not: the hash is EXACTLY the Python side's (otherwise dedup
# points wrong), the matcher's answers are identical on gpu and cpu
# (otherwise the timing comparison means nothing), and an nvlz archive can
# be unpacked WITHOUT a gpu — an archive must never be hostage to a
# graphics driver.
printf '\nThe GPU part\n'
if [ ! -x "$root/src/hzgpu" ]; then
    printf '  --    skipped: src/hzgpu is not built (make gpu)\n'
elif ! "$root/src/hzgpu" device --quiet >/dev/null 2>&1; then
    printf '  --    skipped: no vulkan device answers here\n'
else
    if "$root/src/hzgpu" selftest --quiet > "$work/gputest.txt" 2>&1
    then pass "hzgpu selftest: test vectors, gpu==cpu, matcher==cpu"
    else fail "hzgpu selftest failed"; sed 's/^/        /' "$work/gputest.txt" | head -8; fi

    # The hash against python's own hashlib, on real files from src/.
    find "$root/src" -maxdepth 1 -type f | sort > "$work/gpufiles.txt"
    "$root/src/hzgpu" hash --quiet < "$work/gpufiles.txt" > "$work/gpuhash.txt" 2>/dev/null
    if python3 - "$work/gpuhash.txt" <<'PYEOF'
import hashlib, sys
bad = 0
for line in open(sys.argv[1]):
    h, _, path = line.rstrip('\n').partition('  ')
    with open(path, 'rb') as f:
        if hashlib.blake2b(f.read(), digest_size=16).hexdigest() != h:
            print('differs:', path); bad += 1
sys.exit(1 if bad else 0)
PYEOF
    then pass "nvgpu hash: bit-exact vs hashlib.blake2b(digest_size=16)"
    else fail "nvgpu hash: deviates from hashlib"; fi

    # The codec round trip on text, random data and the empty stream.
    for name in text.txt random.bin empty; do
        if "$root/src/hzgpu" pack --quiet < "$bits/$name" \
           | "$root/src/hzgpu" unpack | cmp -s - "$bits/$name"
        then pass "nvlz: $name round trip"
        else fail "nvlz: $name round trip"; fi
    done

    # Data larger than one chunk (32 MiB) — the chunk boundary is where a
    # packer tends to drop a byte.
    cat "$bits/text.txt" "$bits/text.txt" "$bits/text.txt" "$bits/text.txt" \
        "$bits/text.txt" "$bits/text.txt" > "$work/big.bin" 2>/dev/null
    if [ "$(stat -c%s "$work/big.bin")" -gt 1000 ]; then
        if "$root/src/hzgpu" pack --quiet < "$work/big.bin" \
           | "$root/src/hzgpu" unpack | cmp -s - "$work/big.bin"
        then pass "nvlz: $(( $(stat -c%s "$work/big.bin") / 1048576 )) MiB across the chunk boundary"
        else fail "nvlz: multiple chunks"; fi
    fi

    # Unpacking must survive entirely without vulkan. VK_ICD_FILENAMES
    # pointed at an empty file makes the loader find no driver at all.
    "$root/src/hzgpu" pack --quiet < "$bits/text.txt" > "$work/without.nvlz"
    if VK_ICD_FILENAMES=/dev/null VK_DRIVER_FILES=/dev/null \
       "$root/src/hzgpu" unpack < "$work/without.nvlz" | cmp -s - "$bits/text.txt"
    then pass "nvlz: unpacking without a vulkan driver"
    else fail "nvlz: unpacking requires a gpu — the archive is hostage"; fi

    # And packing must be able to fall back to the cpu with the same format.
    if VK_ICD_FILENAMES=/dev/null VK_DRIVER_FILES=/dev/null \
       "$root/src/hzgpu" pack --cpu --quiet < "$bits/text.txt" \
       | "$root/src/hzgpu" unpack | cmp -s - "$bits/text.txt"
    then pass "nvlz: packing without a gpu (cpu matcher, same format)"
    else fail "nvlz: the cpu fallback does not pack"; fi

    # A whole archive with the codec forced, and the register must say nvlz.
    if "$root/src/hz" pack "$t" "$work/nvlz.nv" -q --codec nvlz 2>"$work/err.txt" \
       && "$root/src/hz" unpack "$work/nvlz.nv" "$work/out-nvlz" -q 2>>"$work/err.txt" \
       && diff -rq --no-dereference "$t" "$work/out-nvlz/$(basename "$t")" >/dev/null 2>&1
    then pass "nvz --codec nvlz: archive round trip"
    else fail "nvz --codec nvlz: archive does not round-trip"
         head -3 "$work/err.txt" | sed 's/^/        /'; fi
    if "$root/src/hz" list "$work/nvlz.nv" 2>/dev/null | grep -q hzlz
    then pass "nvz list: blocks reported as nvlz"
    else fail "nvz list: the codec is missing from the register"; fi
fi

# --- 3. a damaged archive must refuse, not guess -----------------------------
printf '\nDamaged archives\n'
ark="$work/test-normal.nv"
cp "$ark" "$work/broken.nv"
printf 'BAD' | dd of="$work/broken.nv" bs=1 seek=2 conv=notrunc status=none
if "$root/src/hz" unpack "$work/broken.nv" "$work/out-broken" -q 2>/dev/null; then
    fail "damaged magic was accepted"
else
    pass "damaged magic is refused"
fi

# --- 4. the gzip surface -----------------------------------------------------
# The surface is gzip's, and what is tested here are exactly those promises:
# the original is replaced, the round trip is bit-exact, the flags mean what
# they mean in gzip, and the exit status separates error (1) from warning
# (2). The tests run in their own directory, because the whole point of the
# surface is that it writes into the directory it stands in.
printf '\nThe command line gzip surface\n'

nv="$root/src/hz"
y="$work/surface"; mkdir -p "$y/tree/sub"
python3 - "$y" <<'PYEOF'
import os, random, sys
y = sys.argv[1]; random.seed(11)
lines = ''.join(f'def f{i}(x):\n    return x * {i}\n' for i in range(300))
open(f'{y}/tree/code.py','w').write(lines)
open(f'{y}/tree/sub/copy.py','w').write(lines)           # duplicate: dedup must see it
open(f'{y}/tree/random.bin','wb').write(bytes(random.randrange(256) for _ in range(20000)))
open(f'{y}/alone.txt','w').write('hey ho\n' * 1500)
os.symlink('code.py', f'{y}/tree/link.py')
PYEOF
chmod 640 "$y/alone.txt"; touch -d '2021-03-04 05:06:07' "$y/alone.txt"
sha="$(sha256sum "$y/alone.txt" | cut -d' ' -f1)"
perms="$(stat -c '%a %Y' "$y/alone.txt")"
cp -a "$y/tree" "$y/tree-orig"

# One file: the original must be gone, and the archive must inherit its
# time and permissions.
( cd "$y" && "$nv" -q alone.txt )
if [ ! -e "$y/alone.txt" ] && [ -f "$y/alone.txt.hz" ]; then
    pass "nvz file: original replaced by file.hz"
else fail "nvz file: the original was not replaced"; fi
if [ "$(stat -c '%a %Y' "$y/alone.txt.hz")" = "$perms" ]; then
    pass "nvz file: the archive inherited time and permissions"
else fail "nvz file: the archive got different times than the file"; fi

( cd "$y" && "$nv" -dq alone.txt.hz )
if [ "$(sha256sum "$y/alone.txt" | cut -d' ' -f1)" = "$sha" ] \
   && [ "$(stat -c '%a %Y' "$y/alone.txt")" = "$perms" ] && [ ! -e "$y/alone.txt.hz" ]; then
    pass "nvz -d: bit-exact back, archive gone"
else fail "nvz -d: the file did not come back unchanged"; fi

# -c and -k leave the file alone, and the stream must unpack again.
( cd "$y" && "$nv" -ckq alone.txt > "$work/via-stdout.hz" )
if [ -f "$y/alone.txt" ] && "$nv" -dcq "$work/via-stdout.hz" | cmp -s - "$y/alone.txt"; then
    pass "-c -k: file untouched, archive to stdout"
else fail "-c -k: the stream or the file is wrong"; fi

# No file name: stdin -> stdout, both directions.
if cat "$y/alone.txt" | "$nv" -9q | "$nv" -dq | cmp -s - "$y/alone.txt"; then
    pass "stdin -> stdout, round trip"
else fail "the pipe did not return the same bytes"; fi

# A directory as operand: ONE archive of the tree, and the tree is kept.
( cd "$y" && "$nv" -q tree )
if [ -f "$y/tree.hz" ] && [ -d "$y/tree" ]; then
    pass "directory: one archive of the tree, source tree kept"
else fail "directory: wrong outcome (archive missing or tree deleted)"; fi
if "$nv" -tq "$y/tree.hz"; then pass "-t: the archive is tested against the register"
else fail "-t: the test rejected a healthy archive"; fi
rm -rf "$y/tree"
( cd "$y" && "$nv" -dq tree.hz )
if diff -rq --no-dereference "$y/tree-orig" "$y/tree" >/dev/null 2>&1; then
    pass "-d on a tree archive: the whole tree back"
else fail "-d on a tree archive: the tree differs"; fi

# -r is gzip's literal behavior: one file at a time, and repeatable.
( cd "$y" && "$nv" -rq tree && "$nv" -rq tree )
if [ -f "$y/tree/code.py.hz" ] && [ ! -e "$y/tree/code.py" ] && [ -L "$y/tree/link.py" ]; then
    pass "-r: file by file, symlinks left alone"
else fail "-r: the sweep did not pack the way gzip does"; fi
( cd "$y" && "$nv" -rdq tree )
if diff -rq --no-dereference "$y/tree-orig" "$y/tree" >/dev/null 2>&1; then
    pass "-r -d: the sweep back bit for bit"
else fail "-r -d: the sweep did not return the tree"; fi

# Exit status: 1 is error, 2 is warning. Scripts hang on the difference.
"$nv" -q "$work/does-not-exist" 2>/dev/null; [ "$?" = 1 ] \
    && pass "exit status 1 when the file does not exist" || fail "wrong exit status for a missing file"
# The legacy suffix: archives from the nvz era are named .nv and must
# unpack with no byte changed.
cp "$work/via-stdout.hz" "$y/legacy.nv"
( cd "$y" && "$nv" -dq legacy.nv )
if [ -f "$y/legacy" ] && cmp -s "$y/legacy" "$y/alone.txt"; then
    pass ".nv archives from the nvz era unpack with the suffix clipped"
else fail "the .nv legacy suffix"; fi

( cd "$y" && "$nv" -q alone.txt && "$nv" -kq alone.txt.hz ) 2>/dev/null; [ "$?" = 2 ] \
    && pass "exit status 2 when the file is already packed" || fail "wrong exit status for an already packed file"
( cd "$y" && "$nv" -dq tree-orig/code.py ) 2>/dev/null; [ "$?" = 2 ] \
    && pass "exit status 2 on an unknown suffix" || fail "wrong exit status for an unknown suffix"
"$nv" --no-such-flag 2>/dev/null; [ "$?" = 1 ] \
    && pass "exit status 1 on an unknown flag" || fail "wrong exit status for an unknown flag"
"$nv" --l 2>/dev/null; [ "$?" = 1 ] \
    && pass "ambiguous abbreviation refused" || fail "ambiguous abbreviation accepted"

# A tree archive is not a byte stream and must not pretend to be one.
( cd "$y" && "$nv" -q tree && "$nv" -dcq tree.hz >/dev/null ) 2>/dev/null; [ "$?" = 1 ] \
    && pass "tree archive refuses to be written to stdout" || fail "a tree archive was poured into a stream"

# --- the portable tool ---------------------------------------------------------
# portable/hzpy.py is what macOS and Windows run.  It reads the same
# register, so it owes the same refusals, and it speaks the same tar.
printf '\nThe portable tool (portable/hzpy.py)\n'
py="python3 $root/portable/hzpy.py"
pw="$bits/py"; mkdir -p "$pw/src/a/sub" "$pw/src/b" "$pw/o1" "$pw/o2" "$pw/o3" "$pw/o4" "$pw/o5" "$pw/deep/target"
cp "$bits/shard/t/words.txt" "$pw/src/a/x.txt"; echo deep > "$pw/src/a/sub/y.txt"; ln -s x.txt "$pw/src/a/lnk"
echo other > "$pw/src/b/z.txt"; echo one > "$pw/src/f.txt"
if ( cd "$pw/src" && $py cf ../p.hz a ) && "$hz" xf "$pw/p.hz" -C "$pw/o1" && diff -r "$pw/src/a" "$pw/o1/a" > /dev/null \
   && ( cd "$pw/src" && "$hz" cf ../m.hz a b f.txt --portable ) && $py xf "$pw/m.hz" -C "$pw/o2" \
   && diff -r "$pw/src" "$pw/o2" > /dev/null \
   && [ "$($py tf "$pw/m.hz" | tr '\n' ' ')" = "$("$hz" tf "$pw/m.hz" | tr '\n' ' ')" ]
then pass "portable: its archives unpack with hz, and hz --portable archives with it, members and all"
else fail "portable: the two tools do not read each other's archives"; fi
if $py xf "$pw/m.hz" -C "$pw/o3" a/sub b/z.txt && [ "$(cd "$pw/o3" && find . -type f | sort | tr '\n' ' ')" = "./a/sub/y.txt ./b/z.txt " ] \
   && ( cd "$pw/src" && $py cf - a ) | $py xf - -C "$pw/o4" && diff -r "$pw/src/a" "$pw/o4/a" > /dev/null \
   && ( cd "$pw/src" && $py cf ../s.hz f.txt ) && "$hz" xf "$pw/s.hz" -C "$pw/o5" && cmp -s "$pw/src/f.txt" "$pw/o5/f.txt" \
   && ! $py xf "$pw/m.hz" -C "$pw/o5" nope 2>/dev/null && ! $py tf "$pw/missing.hz" 2>/dev/null
then pass "portable: tar's cf, xf and tf, members picked out, a pipe, a single file"
else fail "portable: the tar surface of the portable tool is not hz's"; fi
# Three archives that write where nobody asked: a path with .. in it, a
# root with .. in it, and a file below a link the archive itself creates.
python3 - "$root/portable" "$pw" <<'PY'
import os, sys
sys.path.insert(0, sys.argv[1])
import hzpy
pw = sys.argv[2]
real = hzpy.write_register
def craft(name, change):
    def w(reg):
        change(reg)
        return real(reg)
    hzpy.write_register = w
    hzpy.pack(os.path.join(pw, "src", "a"), os.path.join(pw, name), quiet=True)
    hzpy.write_register = real
def dotdot(reg):
    for e in reg["entries"]:
        if e["path"] == "x.txt": e["path"] = "../../escaped.txt"
def root(reg):
    reg["root"] = "../.."
def link(reg):
    for e in reg["entries"]:
        if e["path"] == "sub" and e["kind"] == "d":
            e["kind"], e["target"] = "l", os.path.join(pw, "deep")
# Four more, found by review: the same file in another spelling under a
# link (./pivot/x, pivot//x), a link and a file of one name, and "." as
# an entry.  The first and the third went through the Linux binary too.
out = os.path.join(pw, "deep")
def pivot(spelling):
    def change(reg):
        for e in reg["entries"]:
            if e["path"] == "sub" and e["kind"] == "d": e["kind"], e["target"] = "l", out
            if e["path"] == "sub/y.txt": e["path"] = spelling
    return change
def same(reg):
    es = reg["entries"]
    i = next(k for k, e in enumerate(es) if e["path"] == "x.txt")
    es.insert(i, {"path": "x.txt", "kind": "l", "target": os.path.join(out, "x"), "mode": 0, "mtime_ns": 0})
def dot(reg):
    reg["entries"].append({"path": ".", "kind": "d", "mode": 0o777, "mtime_ns": 0})
craft("dotdot.hz", dotdot); craft("root.hz", root); craft("link.hz", link)
craft("dotpivot.hz", pivot("./sub/y.txt")); craft("slashes.hz", pivot("sub//y.txt"))
craft("same.hz", same); craft("dot.hz", dot)
PY
refused=0
for bad in dotdot root link dotpivot slashes same dot; do
    rm -rf "$pw/deep"; mkdir -p "$pw/deep/target"
    if ! $py unpack "$pw/$bad.hz" "$pw/deep/target" -q 2>/dev/null && ! $py xf "$pw/$bad.hz" -C "$pw/deep/target" 2>/dev/null \
       && ! "$hz" unpack "$pw/$bad.hz" "$pw/deep/target" -q 2>/dev/null \
       && [ -z "$(find "$pw/deep" -type f)" ] && [ ! -e "$pw/escaped.txt" ] && [ ! -e "$bits/escaped.txt" ]
    then refused=$((refused+1)); fi
done
if [ "$refused" = 7 ]
then pass "hostile archives: seven ways to write outside the target, refused by hz and by the portable tool, nothing written"
else fail "hostile archives: an archive wrote outside its target ($refused of 7 refused)"; fi
# What Windows reads as a way out and Linux as a name: '\' and ':' in a
# component, a trailing dot, a device, and two names that differ in case
# only - one of them a link.  hz.exe refuses them; here they are refused
# when HZ_WIN_NAMES asks, and are ordinary names when it does not.
python3 - "$root/portable" "$pw" <<'PY'
import os, sys
sys.path.insert(0, sys.argv[1])
import hzpy
pw = sys.argv[2]
real = hzpy.write_register
def craft(name, old, new, link=None):
    def w(reg):
        for e in reg["entries"]:
            if e["path"] == old: e["path"] = new
            if link and e["path"] == "sub" and e["kind"] == "d":
                e["path"], e["kind"], e["target"] = link, "l", os.path.join(pw, "deep")
        return real(reg)
    hzpy.write_register = w
    hzpy.pack(os.path.join(pw, "src", "a"), os.path.join(pw, name), quiet=True)
    hzpy.write_register = real
craft("w1.hz", "x.txt", "..\\..\\escaped.txt"); craft("w2.hz", "x.txt", "C:escaped.txt")
craft("w3.hz", "x.txt", "x.txt."); craft("w4.hz", "x.txt", "nul.txt"); craft("w5.hz", "sub/y.txt", "sub/COM1")
craft("w6.hz", "sub/y.txt", "SUB/y.txt", link="sub"); craft("w7.hz", "sub/y.txt", "ÅSUB/y.txt", link="åsub")
craft("w8.hz", "sub/y.txt", "LONGLI~1/y.txt", link="longlinkname")
PY
refused=0; taken=0
for k in 1 2 3 4 5 6 7 8; do
    rm -rf "$pw/deep"; mkdir -p "$pw/deep/target"
    if ! HZ_WIN_NAMES=1 "$hz" unpack "$pw/w$k.hz" "$pw/deep/target" -q 2>/dev/null \
       && [ -z "$(find "$pw/deep" -type f -o -type l)" ]; then refused=$((refused+1)); fi
    if [ "$k" -le 5 ] && "$hz" unpack "$pw/w$k.hz" "$pw/deep/target" -q 2>/dev/null; then taken=$((taken+1)); fi
done
if [ "$refused" = 8 ] && [ "$taken" = 5 ]
then pass "the Windows name rules: eight ways out that only Windows has, refused under HZ_WIN_NAMES=1; plain names without it"
else fail "the Windows name rules: $refused of 8 refused under HZ_WIN_NAMES=1, $taken of 5 taken without it"; fi
# Members keep the mode and time of the directory they were, not of the
# link they were packed through; -d asks before it writes over a member;
# tf and xvf name what was picked, and a name that is not there is an error.
mkdir -p "$pw/mm/priv/s" "$pw/mm/o" "$pw/mm/g"; chmod 700 "$pw/mm/priv"; echo a > "$pw/mm/priv/s/f"; echo new > "$pw/mm/pub.txt"
touch -d "2020-01-02 03:04:05" "$pw/mm/priv"
if ( cd "$pw/mm" && "$hz" cf mm.hz priv pub.txt && "$hz" xf mm.hz -C o ) \
   && [ "$(stat -c '%a %Y' "$pw/mm/o/priv")" = "$(stat -c '%a %Y' "$pw/mm/priv")" ] \
   && [ "$("$hz" xvf "$pw/mm/mm.hz" -C "$pw/mm/o" pub.txt)" = "pub.txt" ] \
   && [ "$("$hz" tf "$pw/mm/mm.hz" priv/s | tr '\n' ' ')" = "priv/s/ priv/s/f " ] \
   && ! "$hz" tf "$pw/mm/mm.hz" nope 2>/dev/null && ! $py tf "$pw/m.hz" nope 2>/dev/null
then pass "members: a directory keeps its mode and time; tf and xvf name what was picked"
else fail "members: a mode or time was lost, or the listing does not follow the picking"; fi
cp "$pw/mm/mm.hz" "$pw/mm/g/"; echo old > "$pw/mm/g/pub.txt"
( cd "$pw/mm/g" && "$hz" -d mm.hz < /dev/null 2>/dev/null ); guarded=$?
if [ "$guarded" = 2 ] && [ "$(cat "$pw/mm/g/pub.txt")" = old ] \
   && ( cd "$pw/mm/g" && "$hz" -df mm.hz ) && [ "$(cat "$pw/mm/g/pub.txt")" = new ]
then pass "members: -d does not write over a member that is there, -f does"
else fail "members: -d wrote over an existing member without -f"; fi
# The three flags of tar's that are typed most after cf, xf and tf.
tf3="$pw/flags"; mkdir -p "$tf3/p/src/sub" "$tf3/p/build" "$tf3/o1" "$tf3/o2" "$tf3/o3" "$tf3/c/a" "$tf3/c/b"
echo main > "$tf3/p/src/main.c"; echo junk > "$tf3/p/src/main.o"; echo deep > "$tf3/p/src/sub/x.c"
echo obj > "$tf3/p/build/out.bin"; echo top > "$tf3/p/README"; echo 1 > "$tf3/c/a/x"; echo 2 > "$tf3/c/b/x"
if ( cd "$tf3" && "$hz" cf e.hz p --exclude='*.o' --exclude=p/build && "$hz" cf a.hz p && cd c && "$hz" cf ../c.hz a b ) \
   && [ "$("$hz" tf "$tf3/e.hz" | tr '\n' ' ')" = "p/ p/README p/src/ p/src/main.c p/src/sub/ p/src/sub/x.c " ] \
   && [ "$("$hz" xf "$tf3/a.hz" -O p/src/main.c p/README | tr '\n' ' ')" = "top main " ] \
   && [ "$( ( cd "$tf3" && "$hz" cf - p ) | "$hz" xf - --to-stdout p/src/sub)" = deep ]
then pass "tar surface: --exclude leaves names out, -O sends picked files to standard out"
else fail "tar surface: --exclude or -O did not do what tar's do"; fi
if "$hz" xf "$tf3/a.hz" -C "$tf3/o1" --strip-components=1 && diff -r "$tf3/p" "$tf3/o1" > /dev/null \
   && "$hz" xf "$tf3/a.hz" -C "$tf3/o2" --strip-components 2 p/src \
   && [ "$(cd "$tf3/o2" && find . -type f | sort | tr '\n' ' ')" = "./main.c ./main.o ./sub/x.c " ] \
   && ! "$hz" xf "$tf3/c.hz" -C "$tf3/o3" --strip-components=1 2>/dev/null && [ -z "$(ls "$tf3/o3")" ]
then pass "tar surface: --strip-components takes leading names off, and refuses two members on one name"
else fail "tar surface: --strip-components put something in the wrong place"; fi
mkdir -p "$pw/it's"
if ( cd "$pw/mm" && TMPDIR="$pw/it's" "$hz" cf - priv | TMPDIR="$pw/it's" "$hz" tf - > /dev/null ) && [ -z "$(ls "$pw/it's")" ]
then pass "scratch space with an apostrophe in its name is used and cleared"
else fail "scratch space with an apostrophe in its name was left behind"; fi

# --- the fast xz encoder -----------------------------------------------------
# Mode `normal` writes its xz blocks with Fast LZMA2 inside a container hz
# builds by hand.  The block must be an .xz stream like any other: the
# portable tool reads it through Python's lzma, which knows nothing of how
# it was made.  HZ_XZ picks the encoder; "both" may never lose to either
# (give or take the register, whose timestamp packs to a byte more or less).
printf '\nThe fast xz encoder\n'
fx="$bits/fastxz"; mkdir -p "$fx/t"
python3 - "$fx/t/text.txt" <<'PY'
import random, sys
r = random.Random(7)
words = ["".join(r.choice("abcdefghijklmnopqrstuvwxyz") for _ in range(r.randint(2, 9))) for _ in range(4000)]
with open(sys.argv[1], "w") as f:
    n = 0
    while n < 6 << 20:
        line = " ".join(r.choice(words) for _ in range(r.randint(4, 14))) + "\n"
        f.write(line); n += len(line)
PY
ok=1
for e in slow fast both; do
    HZ_XZ=$e "$hz" pack "$fx/t" "$fx/$e.hz" --codec xz9e -q && "$hz" unpack "$fx/$e.hz" "$fx/$e.ut" -q \
        && cmp -s "$fx/t/text.txt" "$fx/$e.ut/t/text.txt" || ok=0
done
sl=$(stat -c%s "$fx/slow.hz"); fa=$(stat -c%s "$fx/fast.hz"); bo=$(stat -c%s "$fx/both.hz")
if [ $ok = 1 ] && ! same_block "$fx/slow.hz" "$fx/fast.hz" && [ "$bo" -le $(( sl + 64 )) ] && [ "$bo" -le $(( fa + 64 )) ] \
   && [ "$fa" -lt $(( sl + sl / 20 )) ]
then pass "fast xz: both encoders restore the block, the fast one within 5 %, and 'both' keeps the smaller"
else fail "fast xz: an encoder lost data or 'both' kept the larger stream ($sl, $fa, $bo)"; fi
mkdir -p "$fx/py"
if HZ_XZ=fast "$hz" pack "$fx/t" "$fx/p.hz" --portable -q && HZ_XZ=slow "$hz" pack "$fx/t" "$fx/ps.hz" --portable -q \
   && ! same_block "$fx/p.hz" "$fx/ps.hz" && "$hz" list "$fx/p.hz" | grep -q 'xz9e' \
   && $py xf "$fx/p.hz" -C "$fx/py" && cmp -s "$fx/t/text.txt" "$fx/py/t/text.txt" \
   && "$hz" pack "$fx/t" "$fx/n.hz" -q && "$hz" -t "$fx/n.hz" > /dev/null \
   && HZ_XZ=fast "$hz" pack "$fx/t" "$fx/p2.hz" --portable -q && same_block "$fx/p.hz" "$fx/p2.hz"
then pass "fast xz: the block is an ordinary .xz stream - the portable tool reads it - and the same bytes twice"
else fail "fast xz: the portable tool could not read a block the fast encoder wrote"; fi

# The x86 filter: machine code goes out as xz9e-x86, a block whose .xz
# container names the BCJ filter beside LZMA2.  Both encoders must write it
# (the fast one applies the filter itself), and a reader that knows nothing
# of it - Python's lzma - must give the programs back.
xf="$bits/x86"; mkdir -p "$xf/t" "$xf/py"
cp "$root/src/hz" "$xf/t/hz"; cp -L "$(command -v python3)" "$xf/t/python3"; cp -L /bin/bash "$xf/t/bash"
ok=1
for e in slow fast; do
    HZ_XZ=$e "$hz" pack "$xf/t" "$xf/$e.hz" --portable -q && "$hz" list "$xf/$e.hz" | grep -q 'xz9e-x86' \
        && "$hz" unpack "$xf/$e.hz" "$xf/$e.ut" -q && diff -r "$xf/t" "$xf/$e.ut/t" > /dev/null || ok=0
done
HZ_XZ=fast "$hz" pack "$xf/t" "$xf/plain.hz" --codec xz9e -q
if [ $ok = 1 ] && [ "$(stat -c%s "$xf/fast.hz")" -lt "$(stat -c%s "$xf/plain.hz")" ] \
   && $py xf "$xf/fast.hz" -C "$xf/py" && diff -r "$xf/t" "$xf/py/t" > /dev/null
then pass "x86 filter: programs go out as xz9e-x86 from both encoders, smaller, and the portable tool restores them"
else fail "x86 filter: a block of programs was not filtered, or did not come back"; fi

printf '\n'
if [ "$failed" -eq 0 ]; then printf 'Everything passed.\n\n'; else printf '%d tests failed.\n\n' "$failed"; fi
exit $((failed > 0))
