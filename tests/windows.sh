#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# The Windows build, run here: hz.exe under Wine against the Linux hz.
#
#   make && make windows && bash tests/windows.sh
#
# What it holds hz.exe to is that it is the same program: an archive from
# either unpacks with the other, byte for byte, in every mode; the three
# surfaces answer as they do on Linux; names that are not ASCII survive;
# and an archive that writes where nobody asked is refused - the seven
# ways test-all.sh knows, and the ones only Windows has (names.hpp).
#
# Wine is not Windows.  What this cannot show is said at the end of the
# README's section on the Windows build.
#
# WINE names the loader (default wine64), HZ_EXE the binary.  Wine keeps
# its own prefix under the scratch directory and leaves ~/.wine alone.
set -u
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
hz="$root/src/hz"
exe="${HZ_EXE:-$root/dist/hz-windows-x64/hz.exe}"
wine="${WINE:-wine64}"
[ -x "$hz" ] || { echo "no $hz: run make"; exit 1; }
[ -f "$exe" ] || { echo "no $exe: run make windows"; exit 1; }
command -v "$wine" > /dev/null || { echo "no $wine: the Windows build cannot be run here"; exit 1; }

work="$(mktemp -d)"
trap 'rm -rf -- "$work"' EXIT
export WINEPREFIX="${WINEPREFIX:-$work/wine}" WINEDEBUG=-all
win() { "$wine" "$exe" "$@"; }
failed=0; passed=0
pass() { printf '  \033[32mok\033[0m    %s\n' "$1"; passed=$((passed+1)); }
fail() { printf '  \033[31mFAIL\033[0m  %s\n' "$1"; failed=$((failed+1)); }

printf '\nhz.exe under %s\n\n' "$("$wine" --version 2>/dev/null)"
# The first start makes Wine's prefix, and Wine has been seen to hang there.
timeout 300 "$wine" "$exe" --version > /dev/null 2>&1 || { echo "hz.exe does not start (if Wine hung making its prefix, run again)"; exit 1; }
cd "$work" || exit 1

# --- a tree with something for every codec and every transform ---------------
t=tree; mkdir -p $t/code $t/bin "$t/räksmörgås/日本語" $t/empty-dir $t/deep/a/b/c
cat "$root"/src/cpp/*.cpp > $t/code/all.cpp
cp "$root"/src/cpp/*.hpp $t/code/
cp "$root/src/hz" $t/bin/hz.elf
head -c 300000 /dev/urandom > $t/bin/random.bin
: > $t/empty
cp $t/code/hz.hpp $t/deep/a/b/c/copy-of-hz.hpp               # a duplicate, for the dedup
printf 'hej\n' > "$t/räksmörgås/blåbärssylt.txt"
printf 'こんにちは\n' > "$t/räksmörgås/日本語/こんにちは 🌍.txt"
printf 'a\r\nb\x1a\r\nc\n' > $t/crlf-and-ctrl-z.txt           # what text mode would eat
python3 - $t <<'PY'
import sys, random
from PIL import Image
random.seed(7)
im = Image.new("RGB", (320, 240))
im.putdata([(x * 3 % 256, y * 5 % 256, (x * y) % 256) for y in range(240) for x in range(320)])
im.save(sys.argv[1] + "/gradient.png")
im.save(sys.argv[1] + "/photo.jpg", quality=85)
PY
touch -d '1999-12-31 23:59:58' $t/code/hz.hpp
touch -d '2031-05-06 07:08:09' "$t/räksmörgås/blåbärssylt.txt"

# Whole seconds of mtime for every file, relative names: what Windows keeps
# of a time is 100 ns, and seconds are what a round trip must not lose.
times() { ( cd "$1" && find . -type f -printf '%P %Ts\n' | sort ); }

printf 'Every mode, both ways\n'
for mode in fast normal smal ultra; do
    rm -rf l2w w2l; mkdir l2w w2l
    if "$hz" pack $t $mode.l.hz --mode $mode -q && win unpack $mode.l.hz l2w -q 2>/dev/null \
       && diff -r $t l2w/$t > /dev/null && [ "$(times $t)" = "$(times l2w/$t)" ]
    then pass "$mode: packed on Linux, unpacked by hz.exe, identical with its times"
    else fail "$mode: Linux -> hz.exe"; fi
    if win pack $t $mode.w.hz --mode $mode -q 2>/dev/null && "$hz" unpack $mode.w.hz w2l -q \
       && diff -r $t w2l/$t > /dev/null && [ "$(times $t)" = "$(times w2l/$t)" ]
    then pass "$mode: packed by hz.exe, unpacked on Linux, identical with its times"
    else fail "$mode: hz.exe -> Linux"; fi
done
# The transforms and the workers were in that, or it proved less than it says.
if "$hz" list normal.w.hz | grep -q "transformed: {'jpeg': 1, 'png': 1}" \
   && "$hz" list smal.w.hz | grep -Eq 'hzcm|davinci|argus'
then pass "hz.exe ran the PNG and JPEG transforms and a context mixer in a worker process"
else fail "hz.exe packed without a transform or without a context mixer"; fi
if [ "$("$hz" tf normal.w.hz | sort)" = "$("$hz" tf normal.l.hz | sort)" ] \
   && "$hz" tvf normal.w.hz | grep -q '^drwxr-xr-x .* tree/code/$' \
   && "$hz" tvf normal.w.hz | grep -q '^-rw-r--r-- .* tree/code/hz.hpp$'
then pass "an archive from hz.exe names what the Linux one names, modes 755 and 644"
else fail "hz.exe's archive names something else, or other modes"; fi

# The context mixers are compiled by another compiler here, and twice.  A
# stream is a format: the same bytes from hz.exe on the AVX2 path, from
# hz.exe on the baseline path, and from the Linux binary.
same=0
for c in hzcm davinci argus; do
    a="$(win $c pack < $t/code/all.cpp 2>/dev/null | sha256sum)"
    b="$(HZ_NO_AVX2=1 win $c pack < $t/code/all.cpp 2>/dev/null | sha256sum)"
    [ "$a" = "$b" ] && [ "$a" = "$("$hz" $c pack < $t/code/all.cpp | sha256sum)" ] && same=$((same+1))
done
[ "$same" = 3 ] && [ "$(HZ_NO_AVX2=1 win davinci isa 2>/dev/null | tr -d '\r')" = baseline ] \
    && pass "hzcm, DaVinci and Argus: hz.exe's streams are the Linux binary's, byte for byte, on both processor paths" \
    || fail "a context mixer's stream differs between hz.exe and the Linux binary ($same of 3 the same)"

printf '\nThe three surfaces\n'
if win -t normal.l.hz 2>/dev/null && win -tv smal.w.hz 2>/dev/null | grep -q 'OK' \
   && win list normal.l.hz 2>/dev/null | grep -q 'root=tree' && win -l normal.l.hz 2>/dev/null | grep -q 'tree/'
then pass "hz.exe -t, list and -l"
else fail "hz.exe -t, list or -l"; fi
head -c 100 normal.l.hz > cut.hz
win -t cut.hz > /dev/null 2>&1; [ "$?" = 1 ] && pass "hz.exe -t: a truncated archive is an error" || fail "hz.exe -t passed a truncated archive"

mkdir g; cp $t/code/all.cpp g/a.cpp; cp g/a.cpp g/orig; touch -d '2001-02-03 04:05:06' g/a.cpp
was="$(stat -c %Y g/a.cpp)"
if ( cd g && win a.cpp 2>/dev/null ) && [ -f g/a.cpp.hz ] && [ ! -e g/a.cpp ] \
   && [ "$(stat -c %Y g/a.cpp.hz)" = "$was" ] \
   && ( cd g && win -d a.cpp.hz 2>/dev/null ) && cmp -s g/a.cpp g/orig && [ ! -e g/a.cpp.hz ] \
   && [ "$(stat -c %Y g/a.cpp)" = "$was" ]
then pass "gzip surface: hz.exe FILE replaces it, -d brings it back, the time kept both ways"
else fail "gzip surface: hz.exe FILE / -d"; fi
if ( cd g && win -k a.cpp && win -dc a.cpp.hz | cmp -s - orig && "$hz" -dc a.cpp.hz | cmp -s - orig ) 2>/dev/null \
   && [ -f g/a.cpp ] && win < g/orig 2>/dev/null | "$hz" -d | cmp -s - g/orig \
   && "$hz" < $t/crlf-and-ctrl-z.txt | win -d 2>/dev/null | cmp -s - $t/crlf-and-ctrl-z.txt
then pass "gzip surface: -k, -c, and standard in to standard out as bytes (CR LF and ^Z intact)"
else fail "gzip surface: -k, -c or the stream"; fi
( cd g && win a.cpp < /dev/null > /dev/null 2>&1 ); [ "$?" = 2 ] \
    && pass "gzip surface: exit status 2 when the archive is already there" || fail "gzip surface: wrong status for an existing archive"

mkdir x1 x2 x3 x4 x5 x6
if win cf t.hz $t 2>/dev/null && win xf t.hz -C x1 2>/dev/null && diff -r $t x1/$t > /dev/null \
   && [ "$(win tf t.hz 2>/dev/null | tr -d '\r')" = "$("$hz" tf t.hz)" ] \
   && win tvf t.hz 2>/dev/null | grep -q 'blåbärssylt.txt'
then pass "tar surface: hz.exe cf, xf -C and tf, the names as Linux prints them"
else fail "tar surface: cf, xf or tf"; fi
if [ "$(win cf - $t 2>/dev/null | win tf - 2>/dev/null | tr -d '\r')" = "$("$hz" tf t.hz)" ] \
   && win cf - $t 2>/dev/null | "$hz" xf - -C x2 && diff -r $t x2/$t > /dev/null \
   && "$hz" cf - $t | win xf - -C x3 2>/dev/null && diff -r $t x3/$t > /dev/null
then pass "tar surface: an archive through a pipe, hz.exe at either end and at both"
else fail "tar surface: the pipe"; fi
if ( cd $t && win cf ../m.hz code "räksmörgås" empty gradient.png ) 2>/dev/null \
   && "$hz" xf m.hz -C x4 && diff -r $t/code x4/code > /dev/null && diff -r "$t/räksmörgås" "x4/räksmörgås" > /dev/null \
   && cmp -s $t/gradient.png x4/gradient.png && [ -f x4/empty ] \
   && win xf m.hz -C x5 code/hz.hpp "räksmörgås/日本語" 2>/dev/null \
   && [ "$(cd x5 && find . -type f | sort | tr '\n' ' ')" = "./code/hz.hpp ./räksmörgås/日本語/こんにちは 🌍.txt " ] \
   && ! win xf m.hz -C x5 nope 2>/dev/null && ! ( cd $t && win cf ../twice.hz code deep/../code ) 2>/dev/null
then pass "tar surface: several members in one archive, members picked out, a member named twice refused"
else fail "tar surface: members"; fi
if win cf e.hz $t --exclude='*.hpp' --exclude=tree/bin 2>/dev/null \
   && [ "$("$hz" tf e.hz | grep -c -e '\.hpp$' -e '/bin/')" = 0 ] && "$hz" tf e.hz | grep -q 'all.cpp' \
   && [ "$(win xf t.hz -O "tree/räksmörgås/blåbärssylt.txt" 2>/dev/null)" = hej ] \
   && win xf t.hz -C x6 --strip-components=2 tree/deep 2>/dev/null && [ -f x6/a/b/c/copy-of-hz.hpp ]
then pass "tar surface: --exclude, -O and --strip-components"
else fail "tar surface: --exclude, -O or --strip-components"; fi

printf '\nNames and links\n'
# Paths as Windows users type them: '\' between the components, a drive in
# front.  Z: is Wine's name for /.
mkdir bs1 bs2; here="Z:$(pwd | tr / '\\')"
if win cf 'bs.hz' "$t\\code" 2>/dev/null && [ "$("$hz" tf bs.hz | head -1)" = code/ ] \
   && win xf "$here\\bs.hz" -C "$here\\bs1" 2>/dev/null && diff -r $t/code bs1/code > /dev/null \
   && win unpack "$here\\t.hz" "$here\\bs2\\new\\place" -q 2>/dev/null && diff -r $t bs2/new/place/$t > /dev/null
then pass "paths with backslashes and a drive letter, and a target made with its parents"
else fail "paths with backslashes and a drive letter"; fi
mkdir r; cp $t/code/*.hpp r/; cp -r r r-orig
if win test $t -q 2>/dev/null | grep -q 'identical bit for bit' && win -r r 2>/dev/null \
   && [ "$(ls r | grep -vc '\.hz$')" = 0 ] && win -dr r 2>/dev/null && diff -r r r-orig > /dev/null
then pass "hz.exe test, and -r into a directory and back"
else fail "hz.exe test or -r"; fi
long="$(printf 'a-long-directory-name/%.0s' 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16)"      # 352 characters deep
mkdir -p "lp/$long"; echo far > "lp/${long}file.txt"; mkdir lpo
if win cf lp.hz lp 2>/dev/null && win xf lp.hz -C lpo 2>/dev/null && diff -r lp lpo/lp > /dev/null
then pass "a path longer than MAX_PATH, packed and unpacked by hz.exe"
else fail "a path longer than MAX_PATH"; fi

# Links.  Packed on Linux; what hz.exe makes of them depends on whether it
# may create links here, and both answers are right - a link, or one left
# out and counted.  Never the file it points at.
mkdir -p ln/d lno; echo target > ln/d/file; ln -s d/file ln/to-file; ln -s d ln/to-dir; ln -s /nowhere/at/all ln/broken
"$hz" cf ln.hz ln
out="$(win xf ln.hz -C lno 2>&1)"; status=$?
if [ "$status" = 0 ] && cmp -s ln/d/file lno/ln/d/file; then
    made=0; for l in to-file to-dir broken; do [ -L "lno/ln/$l" ] && made=$((made+1)); done
    if [ "$made" = 3 ] && [ "$(readlink lno/ln/to-file | tr '\\' /)" = d/file ]
    then pass "links from a Linux archive: created by hz.exe as links"
    elif [ "$made" = 0 ] && ! [ -e lno/ln/to-file ] && printf '%s' "$out" | grep -q '3 symbolic links were not created'
    then pass "links from a Linux archive: not permitted here, left out and counted (3)"
    else fail "links from a Linux archive: $made of 3 made, and no count of the rest"; fi
else fail "links from a Linux archive: the rest of the archive did not unpack"; fi
# And the other way, where Wine can show it: a link in a tree hz.exe packs
# is stored as a link, not followed.
if win cf lnw.hz ln 2>/dev/null && "$hz" tvf lnw.hz | grep -q 'ln/to-file -> d/file'
then pass "links in a tree hz.exe packs: stored as links"
else printf '  --    %s\n' "links in a tree hz.exe packs: Wine shows them as plain files here (not counted)"; fi

printf '\nHostile archives\n'
mkdir -p h/src/a/sub; echo x > h/src/a/x.txt; echo y > h/src/a/sub/y.txt; echo z > h/src/a/z.txt
python3 - "$root/portable" "$work/h" <<'PY'
import os, sys
sys.path.insert(0, sys.argv[1])
import hzpy
pw = sys.argv[2]
out = os.path.join(pw, "deep")
real = hzpy.write_register
def craft(name, change, after=lambda raw: raw):
    def w(reg):
        change(reg)
        return after(real(reg))
    hzpy.write_register = w
    hzpy.pack(os.path.join(pw, "src", "a"), os.path.join(pw, name + ".hz"), quiet=True)
    hzpy.write_register = real
def rename(old, new):
    def change(reg):
        for e in reg["entries"]:
            if e["path"] == old: e["path"] = new
    return change
def root(reg): reg["root"] = "../.."
def link(reg):
    for e in reg["entries"]:
        if e["path"] == "sub" and e["kind"] == "d": e["kind"], e["target"] = "l", out
def pivot(spelling, linkname="sub"):
    def change(reg):
        for e in reg["entries"]:
            if e["path"] == "sub" and e["kind"] == "d": e["path"], e["kind"], e["target"] = linkname, "l", out
            if e["path"] == "sub/y.txt": e["path"] = spelling
    return change
def same(name):
    def change(reg):
        es = reg["entries"]
        i = next(k for k, e in enumerate(es) if e["path"] == "x.txt")
        es.insert(i, {"path": name, "kind": "l", "target": os.path.join(out, "x"), "mode": 0, "mtime_ns": 0})
    return change
def dot(reg): reg["entries"].append({"path": ".", "kind": "d", "mode": 0o777, "mtime_ns": 0})
# The seven of test-all.sh: what Linux refuses, hz.exe refuses.
craft("dotdot", rename("x.txt", "../../escaped.txt")); craft("root", root); craft("link", link)
craft("dotpivot", pivot("./sub/y.txt")); craft("slashes", pivot("sub//y.txt"))
craft("same", same("x.txt")); craft("dot", dot)
# And what only Windows reads as a way out.
craft("w-backslash", rename("x.txt", "..\\..\\escaped.txt"))
craft("w-drive", rename("x.txt", "C:escaped.txt"))
craft("w-stream", rename("x.txt", "z.txt:hidden"))
craft("w-dot", rename("x.txt", "z.txt."))
craft("w-space", rename("x.txt", "z.txt "))
craft("w-device", rename("x.txt", "NUL"))
craft("w-device-ext", rename("x.txt", "com1.txt"))
craft("w-device-dir", rename("sub/y.txt", "sub/aux.c"))
craft("w-case", same("X.TXT"))
craft("w-case-pivot", pivot("SUB/y.txt"))
craft("w-case-utf8", pivot("ÅSUB/y.txt", "åsub"))
craft("w-short", pivot("LONGLI~1/y.txt", "longlinkname"))
craft("w-root", lambda reg: reg.update(root="con"))
craft("w-utf8", lambda reg: None, lambda raw: raw.replace(b"x.txt", b"x\xfftxt"))
PY
posix="dotdot root link dotpivot slashes same dot"
windows="w-backslash w-drive w-stream w-dot w-space w-device w-device-ext w-device-dir w-case w-case-pivot w-case-utf8 w-short w-root"
clean() { rm -rf h/deep escaped.txt h/escaped.txt; mkdir -p h/deep/target; }
wrote() { [ -n "$(find h/deep -type f -o -type l)" ] || [ -e escaped.txt ] || [ -e h/escaped.txt ] || [ -e "$root/escaped.txt" ]; }
refused=0; n=0
for bad in $posix $windows; do
    n=$((n+1)); clean
    if ! win unpack h/$bad.hz h/deep/target -q 2>/dev/null && ! win xf h/$bad.hz -C h/deep/target 2>/dev/null \
       && ! win -t h/$bad.hz 2>/dev/null && ! wrote
    then refused=$((refused+1)); else printf '        not refused by hz.exe: %s\n' "$bad"; fi
done
[ "$refused" = "$n" ] && pass "hz.exe refuses all $n: the seven of test-all.sh and the $((n-7)) that are Windows's own, nothing written" \
    || fail "hz.exe: an archive wrote outside its target ($refused of $n refused)"
# The same rules on Linux when they are asked for, and only then: these are
# good names here.
refused=0; taken=0; n=0
for bad in $windows; do
    n=$((n+1)); clean
    HZ_WIN_NAMES=1 "$hz" unpack h/$bad.hz h/deep/target -q 2>/dev/null || refused=$((refused+1))
    wrote && refused=-100
    case $bad in w-case-pivot|w-case-utf8|w-short|w-case|w-root) continue ;; esac     # links out of the target, or no member at all
    clean; "$hz" unpack h/$bad.hz h/deep/target -q 2>/dev/null && taken=$((taken+1))
done
[ "$refused" = "$n" ] && [ "$taken" = 8 ] && pass "the Windows rules on Linux: all $n refused under HZ_WIN_NAMES=1, the 8 harmless here unpack without it" \
    || fail "the Windows rules on Linux: $refused of $n refused with HZ_WIN_NAMES=1, $taken of 8 taken without"
clean
if ! win xf h/w-utf8.hz -C h/deep/target 2>/dev/null && ! wrote
then pass "a name that is not UTF-8 is refused by hz.exe"
else fail "a name that is not UTF-8 was given some other name"; fi

printf '\n'
if [ "$failed" -eq 0 ]; then printf 'Everything passed (%d).\n\n' "$passed"; else printf '%d of %d failed.\n\n' "$failed" "$((passed+failed))"; fi
exit $((failed > 0))
