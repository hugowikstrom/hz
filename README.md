<img src="logo/hz-logo.svg" alt="hyperZip" width="96" align="left" hspace="14">

# hyperZip — an archiver that knows what it is packing

> **hyperZip** — command `hz`, hZ for short — was published as **nvz**
> until 2026-11-19. Only the name changed: every hZ reads every nvz
> archive bit for bit, and the Swedish command aliases remain. The codec
> tools were born nvcm/nvjpg/nvgpu and were renamed hzcm/hzjpg/hzgpu on
> 2026-11-20; stream formats and register strings are unchanged.


`tar | zstd` is two programs that know nothing about each other. tar emits
files in whatever order the directory tree happens to hold them; the
compressor sees the stream through a window and is never told that file
4000 is a copy of file 12, or that the nine megabytes of "noise" it just
gave up on are really a PNG stream that can be unfolded.

hZ knows. It classifies the content, stores duplicates once, sorts similar
files next to each other, unfolds PNG deflate layers and finds the recipe
that stitches them back bit-exactly, recodes JPEG Huffman layers to
arithmetic coding without touching a pixel — and lets every block choose
its codec by probing instead of assuming. Everything is lossless and proven
at pack time: whatever cannot be reproduced exactly is stored raw.

![hyperZip vs the best established tool per corpus — smaller and faster on 6 of 9](report/img/dominance-table.png)

*Per corpus the opponent is whichever of gzip, bzip2, zstd and xz made the smallest archive, timed on the same machine; winning means beating it on both axes at once.*

Measured against the **best established tool per corpus** (whichever of
gzip, bzip2, zstd and xz produced the smallest archive, with its own pack
time on the same machine), hZ is **both smaller and faster on six of nine
corpora** — PNG −10.7 % and 16 % faster than `zstd -22`, Silesia −17.2 %
and 35 % faster than `xz -9e`, logs −60.7 % and 50 % faster than
`xz -9e`. On source code it is 22 % smaller in 7 % more time, or 0.7 %
larger in a sixth of the time; gif and film are already compressed. With
7-Zip (`7z -mx=9`) added to that field the count is **three of nine**: it
is the harder opponent on time, though never both smaller and faster
than hZ ([below](#smaller-and-faster-six-of-nine-corpora)). The full
evaluation, with every number regenerable from `results/*.json`:

* **[report/broad-evaluation.md](report/broad-evaluation.md)** — the full
  report
* **<https://nattviken.com/projekt/hz/>** — project page with FAQ
  (Swedish; English at [/en/projects/hz/](https://nattviken.com/en/projects/hz/))


```bash
make                       # builds hz (DaVinci linked in), hzcm, hzjpg (needs libzstd-dev,
                           # liblzma-dev, zlib1g-dev; g++ with C++17)
./src/hz mytree           # -> mytree.hz, ONE archive of the whole tree
./src/hz -d mytree.hz     # the tree back, bit for bit
./src/hz -t mytree.hz     # verify: every file against its hash
```

---

The archive suffix is `.hz` (the nvz-era `.nv` is always read). In
running text the tool is written **hZ**; the command is `hz`.

## The case for hZ, and the case against

What hZ has over the other archivers, each point with the measurement
behind it (the tables are under [Every corpus and model in one
table](#every-corpus-and-model-in-one-table); gzip, zstd, xz and 7-Zip
were measured here, zip and RAR were not, and what is said of those two
is what their formats do).

**It reads the files before it packs them.** tar, zip, 7-Zip and RAR
hand bytes to a general compressor; hZ first asks what the bytes are.

* *Files that are already compressed.* A PNG is unfolded to its pixels
  and a JPEG's Huffman layer is recoded, both restored bit for bit. On
  the PNG corpus hZ is 13 to 16 % under `zstd -19` where `xz -9e` is 6 %
  over it and `7z -mx=9` 3 % under; on the photos it is 10 % under where
  gzip, zstd, xz and 7-Zip all land within 1 % of the input. No general compressor can do this,
  whatever its level.
* *Model weights.* A GGUF or safetensors file goes to a coder built for
  tensors: 4 to 13 % under zstd and 4 to 7 % under 7-Zip, packed 3 to
  34 times faster than zstd, and on
  unquantised weights unpacked two to three times faster as well.
* *Copies.* A file that occurs twice is stored once, however far apart
  the two are: 29 % of the bytes of the PNG corpus and 47 % of the GIF
  corpus are copies. zip stores each again; a solid 7-Zip or RAR archive
  finds a copy only if it lies within the dictionary.
* *Order.* Similar files are placed next to each other before they are
  compressed, so the compressor's window is spent on neighbours that
  resemble each other, not on the order the directory happened to have.

**One switch, and it means time.** `fast`, `normal`, `smal`: the mode
says how long you are willing to wait and hZ picks the codec, block by
block, by trying them on a sample. There are no levels, dictionary
sizes or filters to tune, and a tree of mixed content gets a different
codec for its text, its images and its binaries without being told.

**xz's size in a fraction of xz's time.** `normal` lands within a
percent or two of `xz -9e` on text and code and packs them in 8 s
against 48 (source code), 11 against 118 (enwik8), 13 against 154
(Silesia) and 122 against 1 322 (logs), because the LZMA2 encoder runs
on every core. 7-Zip, with the same LZMA2, takes 23, 83, 79 and 115 s
for the same four, and on the logs its archive is 31 % larger than
hZ's. `fast` packs 12 to 87 times faster than `zstd -19`.

**The smallest archive when time does not matter.** `smal` is 18 to
68 % under `zstd -19` on code, text and logs, and 13 to 61 % under
`xz -9e`, and 13 to 71 % under `7z -mx=9`. None of the three has a
setting that reaches it; among the
archivers above only a context mixer could.

**Proven at pack time.** Every transform is run backwards before the
archive is written, and what does not come back bit for bit is stored
raw. `hz -t` checks every file against its hash. The same tree packed
twice gives the same blocks.

**Nothing is locked in.** The command line is gzip's and tar's. The xz
and zstd blocks inside an archive are ordinary xz and zstd streams;
`hz pack --portable` writes an archive that a single Python file with
no dependencies can unpack on macOS and Windows; there is a native
`hz.exe`. The source is GPL-2.0-only and builds with `make`.

And where another tool is the better choice:

* **You unpack often.** zstd unpacks faster than hZ on all nine corpora,
  from 3 to 34 times in `normal`, and `smal` unpacks as slowly as it
  packs, hundreds of times slower than zstd. An archive that is read
  every day belongs in zstd, or in hZ `fast`.
* **You need a password, a recovery record or a pipe.** hZ has no
  encryption (7-Zip, RAR and zip do), no redundancy against a damaged
  medium (RAR does), and does not read from stdin.
* **The receiver has nothing installed.** zip opens everywhere, tar.gz
  and tar.xz nearly everywhere. An hZ archive needs hz or its Python
  reader.
* **Memory is short.** hZ holds on the order of 1.4 times the tree in
  memory while packing.
* **The data is already compressed and not PNG, JPEG or weights.** On
  film and GIF every packer here ends within a percent of the others,
  and zstd gets there first.
* **A format with one implementation and one author** is a risk tar, zip
  and xz do not carry. The format is new, where theirs have had decades.

## The command line is gzip's

The surface is gzip's because gzip's surface is the one your fingers
already know. Same flags, same default behavior: a packed file is replaced
by `file.hz`.

```
hz file                # -> file.hz, original gone
hz -d file.hz          # -> file, archive gone
hz -c file > out.nv    # to standard out, file untouched
hz -k -9 file          # keep the file, pack as small as possible
hz -l ark.nv           # packed, unpacked, ratio
hz -t ark.nv           # unpack and compare against the register
cat file | hz | ...    # no file name: standard in -> standard out
```

`-c -d -f -k -l -q -r -S -t -v -V` and `-1`…`-9` mean what they mean in
gzip. `-1`–`-3` select mode **fast**, `-4`–`-6` **normal**, `-7`–`-9`
**smal**; no digit is **normal** since 2.3 (it was the smallest mode
before), and **ultra** is asked for by name, `--mode=ultra`. The mode
`smal` was spelled `small` until 2.3.1; that name is no longer accepted. Exit status is gzip's:
0 success, 1 error, 2 warning.

hZ's own flags: `-j/--jobs=N`, `--mode=`, `--codec=`, `--no-dedup`,
`--no-transform`, `--block-cap=MiB`, `--portable`, and the ablation flags
`--no-sort` and `--no-classing`.

**One deliberate deviation.** gzip says `is a directory -- ignored` for a
directory. A directory is exactly what hZ is for, so a directory operand
is packed into **one** archive of the whole tree — with deduplication and
sorting between the files, which is most of the win. The source tree is
**always** left in place; `-r` instead does gzip's literal thing, one file
at a time.

**tar's way works too**, because that is the other thing fingers know:

```
hz cf  src.hz src             # create
hz xf  src.hz -C /target      # extract (into . without -C)
hz tf  src.hz                 # list; tvf with modes, sizes and times
hz cf - src | ssh host 'hz xf - -C /srv'      # - is a pipe
tar cf - src | hz | ssh host 'hz -d | tar xf -'   # or as a filter, like gzip
```

`cf`, `xf`, `tf` are read as tar's with or without the dash, with `v`
for names; `z`, `j`, `J` and `a` are accepted and mean nothing, since
`czf` is typed by habit. `hz cf a.hz dir1 dir2 file` puts several
members in one archive and they unpack side by side; `hz xf a.hz dir1/x`
picks members out by the names `tf` prints, decoding only the blocks
they lie in. Members are stored under their last path component, so two
of one name do not go in one archive. Three more of tar's flags are
taken: `--exclude=PATTERN` with `cf` (a shell pattern against a name's
last component or its path), `-O` with `xf` (the picked files on
standard out) and `--strip-components=N` with `xf`. An archive is not a
stream (the register is written last and read first), so a piped one is
spooled through scratch space on the way. gzip's `-c -f` and `-t -f`
have to be written apart; together they are tar's.

**The subcommands** do the same work with explicit targets:

```
hz pack   <dir> <archive.hz> [--mode fast|normal|smal|ultra] [--codec ...] [-j N]
hz unpack <archive.hz> <target>
hz list   <archive.hz>
hz test   <dir>            # pack, unpack, compare bit for bit
```

**Swedish aliases are permanent.** The tool was born Swedish and the
published reports and measurement scripts use the old names, so they all
keep working: `packa`, `packa-upp`, `lista`, `prova`, `--läge`, `--kodek`,
`--blocktak`, `--jobb`, `--utan-dedup`, `--utan-omvandling`,
`--utan-sortering`, `--utan-klassning`, and the mode values
`snabb`/`liten`.

---

## The five things tar does not do

### 1. Identical files are stored once

Content is hashed with blake2b; duplicates become pointers into the same
block. tar stores every copy and hopes the compressor finds them, which it
only does if they happen to sit within the window. In the PNG corpus
28.7 % of the bytes are duplicates — in the code corpus 0.7 %, where
deduplication accordingly does nothing. Both numbers are in the tables:
the row **hz, tricks off** is the same packer with deduplication and
transforms disabled.

### 2. Similar files are placed next to each other

Entries are sorted by class and extension before compression, so all the
JavaScript sits in one run and all the screenshots in another.

**But measure it before you believe it.** When this was finally measured
in isolation (report §7.1, flag `--no-sort`), the sort was worth **zero**
on both the code and the PNG corpus — with a small window even slightly
negative. The reasons: the PNG corpus has a single file type, so the sort
reproduces directory order; the code corpus fits entirely inside
`xz -9e`'s dictionary; and a real project tree already keeps similar
files together, directory by directory. The sort pays only when
similarity is **scattered** and the window **small**: the same
5 974 code files thrown into 200 random
directories give −8.0 % through a 2 MiB window and −2.2 % through a 64 MiB
dictionary (`experiment/sorting.sh`). This is also exactly what the
prior art says (gwern.net/sort): the method is old, and its value is a
function of the window. hZ's measured wins come from items 3, 4 and hzcm
— not from this one.

One sorting rule did survive measurement: within a group, files larger
than an eighth of the block cap go first — the large file builds the
dictionary the smaller, similar files then match into. Worth 2.0 % on
corpora with multi-volume scans (zlib-ng's `neuro`), neutral elsewhere.

### 3. PNGs are unfolded and recompressed

A PNG is already deflate-compressed, and 1996-vintage deflate is a poor
wrapper for image data: a 32 kB window, one file at a time. hZ unfolds
the IDAT stream to raw filter rows and compresses them together with every
other image's raw data.

The way back is the hard part. Deflate is not canonical — the same input
gives different output depending on level, memory level, strategy **and
implementation** — so hZ finds the **recipe**: the zlib parameter set that
reproduces exactly the stream the file already has, and stores it together
with a behavioral fingerprint of the deflate engine. On unpack every IDAT
chunk is verified against its CRC; on an engine mismatch the parameter
space is searched, and if nothing reproduces the stream hZ refuses with
both engines named — never wrong data. (This portability hole, and two
more, came out of an external code review; see *The three flaws* below.)

Unfolding pays even for images deflate already squeezed 50:1 — the win
lies in the similarity **between** images, not within them: −42.9 % on a
corpus of 4 618 real PNGs.

### 4. JPEGs are recoded without touching a pixel

A JPEG is DCT coefficients entropy-coded with Huffman, and Huffman cannot
put a symbol in less than one whole bit. hzjpg decodes the stream and
recodes the *same* coefficients with an adaptive binary arithmetic coder
whose contexts are the neighbouring blocks and slots: −15.1 % on 1 143
real photos, bit-exact, proven per file by re-encoding to Huffman and
comparing before the transform is accepted. Not a new idea — packJPG
(2006) and Lepton (2016) publish −20 to −22 % — but hZ's is 762 lines of
C you can read in an afternoon.

### 5. Nothing is assumed — everything is probed

"Already compressed" is not a property of a file extension. Every block
chooses its codec by compressing a sample with every candidate, with three
outcomes (raw / cheap / strong) rather than two — because half a percent
of 2.9 GB of film is fourteen megabytes, and a cheap codec takes them for
free. Opaque-but-compressible blocks get a two-step rule on the whole
block, since a sample cannot tell film from archives-of-archives (report
§4.2).

---

## Prior work: where the five things come from

None of the five is new. That belongs here, not just in a comment thread,
because the question "isn't this all known technique?" has an honest
answer: yes.

| part | known since | hZ vs the prior art |
|:--|:--|:--|
| similarity sorting | *Sort Before Compression* (<https://gwern.net/sort>), solid archives in RAR/7-Zip, lrzip | same idea; its contribution measured separately with `--no-sort` |
| dedup | borg, restic, ZFS; chunking since LBFS (2001) | weaker — whole files, not chunks |
| deflate back to raw + recipe | precomp, preflate, reflate | narrower — only streams zlib itself wrote |
| lossless JPEG recoding | packJPG, Lepton (Dropbox 2016), brunsli → JPEG XL | **worse** — hZ −15.1 %, published −20 to −22 % |
| context mixing (DaVinci, hzcm) | PAQ (Matt Mahoney), lpaq, zpaq, cmix | smaller model — paq8px beats DaVinci on enwik8, 15.8 vs 19.8 MB |
| content-aware filter choice | FreeArc, zpaq method strings | same thought; hZ probes the data instead of trusting the extension |

What is original is the packaging — the parts in one format with one
reconstruction guarantee, codec choice settled by probing — and the
measurement of what the packaging is worth. Full treatment with numbers:
report §7.

---

## DaVinci: the in-house compressor for text and source code

Dictionary compressors pay bits for a reference even when the next
character was completely predictable. The context-mixing codec predicts the
next **bit** instead, with many models voting at once, weighted by a mixer
that learns which model to trust in this kind of data. There is no code
table and no transmitted model, so nothing is spent describing how the
prediction was made.

hz has carried such a codec since the start — `hzcm`, eight models, 1.677
bits/byte on Silesia. Since 2026-12-09 the automatic choice is **DaVinci**
(`davinci`, frozen codec string `dvz`), its successor: 21 models, checksummed
context rows, dual-rate counters, five mixers each selected by a different
context, two match models with deliberately opposite key lengths, and an x86
call filter. On hz's own blocks:

| `hz pack` on | before | after | | pack time |
|:--|--:|--:|--:|:--|
| `corpus/kod`, 58 196 050 B | 7 582 604 | 6 977 715 | **−8.0 %** | 64 s → 243 s |
| `corpus/logg`, 238 699 136 B | 10 577 950 | 9 311 997 | **−12.0 %** | 73 s → 260 s |

Whole archives in mode `smal`, no `--codec`, every one unpacked and
compared against the source tree, and the old archives read back by the new
binary. On the standard corpora the codec measures 1.481 bits/byte on
Silesia (39 243 502 B, 20.8 % under `brotli -q 11`) against hzcm's 1.677,
and 1.587 on enwik8 (19 842 422 B) against 1.713.

The pack time is the honest cost: roughly 3.7× for 8–12 % of the bytes. Mode
`smal` exists to be smallest and already pays for whole extra compressions
to settle questions, so that is in character — but it is the reason mode
`normal` does not touch this codec, and the reason the single-stream path is
only taken below 64 MiB.

The price is ~0.3 MB/s per stream against hzcm's ~1, which is why only mode
`smal` uses it, only on blocks where it wins the probe, and in parallel
8 MiB shards on every block larger than one shard. hzcm stays in the binary: every archive ever written
with it still unpacks, and `--codec hzcm` still forces it.

### The shards run at level 5, because they cannot fill level 6

DaVinci's level buys ratio with memory, and memory is what decides how many
workers fit through the gate at once, so for a sharded block it is a
ratio-against-parallelism trade. A 32 MiB shard cannot fill the default
level's 512 MiB table — one bucket per input byte would be 2 GiB — so it
already runs at a quarter of a bucket per byte, and level 5 makes that an
eighth while halving what a worker reserves.

Measured on 32 MiB shards of six content types, against level 6: mixed
archive data +0.03 %, logs +0.17 %, an x86 binary +0.68 %, source +0.87 %,
wikitext +1.48 %, English prose +1.71 %. The first design chose the level
per content class from that table, which is the wrong reading of it: the
cost is not monotone in any cheap statistic. Logs have the highest share of
recurring 4-grams of all six and the second lowest cost, because their
context set is too small for the table size to matter. Cost peaks in the
middle and falls off at both ends, so no threshold captures it, and a sample
probe cannot settle it either — 2 MB never fills even the small table.

What the table says without any classification is that level 5 costs at most
1.71 % anywhere, so the shards take it. End to end on the Silesia tree,
`--codec davinci -j 24`, round trip diffed both times:

| shard level | archive | pack | unpack |
|:--|--:|--:|--:|
| 6 | 39 861 886 | 377.6 s | 290.5 s |
| **5** | **40 171 012** | **235.9 s** | **228.8 s** |

+0.78 % for 1.60× the pack speed and 1.27× the unpack speed; against one
unsharded stream (39 243 502 B, 796.1 s, 804.3 s) it is +2.36 % for 3.37×
and 3.51×. Unpack gains less because it had less serial work to begin with
and was already at 2.77×. Neither direction reaches the worker count the
gate allows — 980 s of shard work finishing in 236 s is 4.2 effective
workers against a budget for 9 — because classification, sorting, the probe
and I/O are serial, and a block's shards must all finish before the next
phase starts.

Nothing in the archive format changed for this. The level is written in
every DaVinci stream header, so unpack reads it back and takes no argument
of its own; an archive written at any level is readable by any build. What
did change is the memory gate, which now derives a worker's footprint the
way the codec derives it instead of guessing one figure — measured against
`wait4`, the derivation is within 6 MiB on every level, and the flat guess
it replaced was 18 MiB short of the truth.

DaVinci lives in its own repository and is vendored into `src/davinci/`;
its bitstream is a format constant of every archive that uses it, so that
copy is not edited here. hz builds it **without** `-march`, so the portable
scalar path is what ships, and the test suite checks that those bytes are
identical to an upstream build with AVX-512 — otherwise an archive written
on one machine would stop being readable on another.

### 2.2: the same bytes in less time

Every codec stream is what 2.1 wrote; what changed is how it is computed
and how the work is spread. Mode `smal`, 2.1 against 2.2 in turn on one
machine, every archive unpacked and compared with its tree (2026-12-22;
the first three are means of two rounds, the rest one round each):

| corpus | 2.1 bytes | 2.2 bytes | 2.1 pack / unpack | 2.2 pack / unpack |
|:--|--:|--:|--:|--:|
| `corpus/kod` | 7 529 283 | 7 529 283 | 81 s / 63 s | **52 s / 50 s** |
| enwik8 | 21 508 503 | 21 508 503 | 85 s / 68 s | **56 s / 46 s** |
| Silesia | 40 068 122 | 40 068 122 | 132 s / 108 s | **100 s / 97 s** |
| `corpus/logg`, 1.1 GB | 16 790 577 | **16 037 193** | 516 s / 502 s | **452 s / 407 s** |
| `corpus/png` | 222 103 734 | 222 103 734 | 266 s / 10 s | 266 s / 11 s |
| `corpus/arkiv` | 1 135 031 099 | 1 135 031 099 | 1 068 s / 46 s | 1 058 s / 49 s |

Photos, GIFs and film came out byte for byte the same size, in times that
differ by no more than seconds. Where xz or zstd does the work there was
nothing to win.

* **DaVinci and Argus** read and train a bit's counters eight at a time,
  and fetch the next nibble's table rows while the last bit of this one is
  coded. The tables are now aligned to cache lines, which `calloc` never
  did, and ask for huge pages.
* **The probe** cuts its sample in four and asks all pieces at once:
  about 46 s became 9 s on `kod` on a busy machine. Every corpus chose the
  codecs it chose before.
* **The cores** are shared by all blocks through one limit, `-j`, instead
  of split evenly between them in advance.
* **The shard** grows with the archive: 8 MiB up to 512 MiB of
  context-mixed data, then a 64th of it, 32 MiB at most. More shards than
  that cost size and buy no time.

### 2.1: the shards are 8 MiB, and the probe asks everyone at once

A context mixer decodes exactly as slowly as it encodes — every bit goes
through the whole model before the next can be read — and its inner loop
waits on memory: building hzcm for the machine's own
instruction set, a prefetch pass just before DaVinci's lookups and a lower level per shard were all
measured and moved nothing (2.2 found that the prefetch has to start a bit earlier). What can be had is more streams at once: a block
between 8 and 64 MiB, which used to be one stream on one core, is now
cut, and a block above that into four times as many pieces. A worker
does not get cheaper by it — DaVinci at level 5 reserves 320 MiB for an
8 MiB shard and 368 for one of 32 — so a block so large that the memory
gate was already the limit gains nothing: a 491 MB model file in mode
`smal` took 728 s and 317 s with 2.0 and 654 s and 327 s with 2.1. The three rungs
of the ladder (hzcm, DaVinci, Argus) are also asked at the same time in
the probe instead of one after another; the decisions are the same.

Mode `smal`, no other option, the 2.0 binary against 2.1 on a quiet
machine, every archive unpacked and compared with the tree:

| corpus | 2.0 bytes | 2.1 bytes | | 2.0 pack / unpack | 2.1 pack / unpack | unpack |
|:--|--:|--:|--:|--:|--:|--:|
| enwik8, 100 MB of one text | 20 637 405 | 21 508 503 | +4.22 % | 190 s / 142 s | 66 s / 43 s | 3.3× |
| Silesia, 212 MB in 12 files | 39 898 459 | 40 068 122 | +0.43 % | 259 s / 213 s | 139 s / 110 s | 1.9× |
| `corpus/kod`, 69 MB of source | 7 371 979 | 7 529 283 | +2.13 % | 253 s / 203 s | 81 s / 55 s | 3.7× |

The cost is what a shard has not seen: on one homogeneous text it is the
4 % above, on files of different kinds it is a fraction of that, because
a shard boundary there mostly falls where the content changes anyway.
Priming each shard with the block's first megabytes was measured and
halved the cost on wikitext, but made an x86 binary and a mixed block
worse and took a quarter to a half more CPU; it is not in.
`HZ_SHARD_MIB=32` gives the old shard size back, `--codec davinci` on a block under one shard is
still the single stream, and `--codec hzcm` always is.

The shard size is now written in the container (`NVCMP2`, `DVZP2`,
`AGZP2`), so it can change again without a format change. 2.1 reads
every archive 2.0 wrote; 2.0 does not read a sharded block written by
2.1. The result tables further down carry mode `smal` as 2.1 measured
it on 2026-12-21; every other row is from 2026-12-18 on the same
corpora.

### Argus: DaVinci with a parser, where the data has structure

Since 2026-12-13 a block DaVinci has won gets one more question. **Argus**
(`argus`, frozen codec string `agz`; `argus-p` in shards) is DaVinci's model
stack with a tolerant parser for JSON, XML, line formats and CSV beside it,
telling the models which key, depth and column each byte belongs to. Where it
finds no structure it writes DaVinci's bytes, so it is asked only when
DaVinci has already won, and taken only when it is 2 % smaller on the sample.

| | DaVinci | Argus | | pack time |
|---|---:|---:|---:|---|
| 125 structured files it never saw, one by one | 455 085 | 425 657 | −6.5 % | 1.4–1.5× |
| the same files as an hz archive | 318 807 | 301 248 | −5.5 % | 30 → 60 s |
| `corpus/kod`, 58 MB of source code | 6 884 591 | 6 587 175 | −4.3 % | 162 → 254 s |
| `corpus/silesia`, 212 MB | 40 171 012 | 39 898 459 | −0.7 % | 176 → 264 s |

Every archive was unpacked and compared with its tree. The last row is the
honest one about cost: half as long again for 0.7 %. `HZ_NO_ARGUS=1` keeps
DaVinci, and `--codec davinci` forces it. Argus lives in its own repository
and is vendored into `src/argus/`, built twice and dispatched on the
processor exactly as DaVinci is; `tests/test-all.sh` checks that hz's build
writes upstream's bytes.

---

## The modes

| mode | what happens | when |
|:--|:--|:--|
| `fast` | zstd −3, no transforms | quick both ways; matches a plain `tar \| zstd -3` script (`-1` .. `-3`) |
| `normal` | transforms on; zstd −19, covering-dictionary xz (written on every core since 2.4) or the tensor container by probe; opaque blocks settled by the two-step rule, and a whole-block xz pass where it wins a percent. Never a context mixer | **default** (`-4` .. `-6`): a moderate pack, a fast unpack |
| `smal` | plus the context mixers where they win by 2 %, cut into parallel shards of 8 to 32 MiB; LZMA with a covering dictionary as an extra candidate on opaque blocks, and a whole-block re-check when the probe's lead was thin | after the size; the unpack is slow but runs on every core (`-7` .. `-9`) |
| `ultra` | as `smal`, but a context mixer codes each block as ONE stream with a table of up to 2 GiB, and is taken wherever it is smaller at all | after the size alone: unpacks as slowly as it packs, one core a block, and needs the table's memory again |
| `gpu` | plus hzlz (GPU LZ77) in the probe | never — see the GPU section |
| `modell` | Model files (GGUF, safetensors, whisper ggml): the weight coder — static models per tensor and rANS, nothing else under it; a file of 256 MiB and up is streamed, never held in memory. Everything else (streamed from 1 GiB): the tensor container, 32 MiB chunks, each de-interleaved, rank-coded or split into columns by trial, then zstd −22. No context mixer, no xz | model weights and training data — packed once, unpacked on every load |

A file of model weights (GGUF, safetensors, ggml) goes to the weight
coder in all four modes, as a block of its own; `fast` skips the pass that
learns record layouts. The modes differ on everything else.

The difference between `normal` and `smal` is time, not just codec
choice: `smal` pays for entire extra compressions to settle questions
the sample cannot answer. That is why `normal` is the mode that wins on
**time** against the established tools, and `smal` the one that wins on
**size**. `modell` is the one mode built around the *unpack* time; it has
its own section below.

### 2.3: four modes, each a promise about time

Until 2.3 the modes were steps on one scale and the default was its far
end: `smal`, whose unpack is fifty to a hundred times slower than
`normal`'s on text. Now each mode promises something about both
directions, and the default is the one that unpacks fast.

| mode | packing | unpacking | how |
|:--|:--|:--|:--|
| `fast` | as fast as the disk | as fast as the disk | zstd −3 and no transforms; the weight coder without the pass that learns record layouts |
| `normal`, the default | takes its time | fast | the probe among zstd −19, xz with a covering dictionary and the tensor container; never a codec that decodes as slowly as it encodes |
| `smal` | long | slow, but on every core | adds the three context mixers where they win by 2 %, cut into shards of 8 to 32 MiB |
| `ultra` | longest | as slow as the pack: one core and up to 2.4 GiB a block | a context mixer wherever it is smaller at all, each block ONE stream with a table of 512 MiB to 2 GiB |

Every mode uses the cores there are. Blocks, shards, the weight coder's
16 MiB parts and the tensor container's chunks queue for the same `-j`
cores; in `ultra` it is the blocks that run side by side, because one
stream of a context mixer is one core by nature.

**Language models.** A GGUF, safetensors or ggml file is recognised by
its first bytes and goes to the weight coder in all four modes, as a
block of its own beside whatever else the tree holds. Before 2.3 only
`--mode modell` did that, and the default spent 654 s packing a 491 MB
model and 327 s unpacking it. Thirteen models, each packed and unpacked in every
mode and every restore compared with its source (2026-12-22, the file in
the page cache; zstd `-19 --long=27 -T0` and xz `-9e -T0` are from
2026-12-20). `normal`, `smal` and `ultra` came out within a few bytes of
each other on every file, so they share a column, and their time is the
median of the three runs:

| file | bytes | zstd −19 | xz −9e | `fast` | `normal` = `smal` = `ultra` | pack: `fast` / the three | unpack: `fast` / the three |
|:--|--:|--:|--:|--:|--:|--:|--:|
| `deepseek-r1-1.5b-IQ3_M.gguf` | 876 941 408 | 860 503 833 | 860 635 044 | 837 698 723 | **829 922 739** | 6.5 s / 12 s | 1.1 s / 1.9 s |
| `deepseek-r1-1.5b-Q6_K.gguf` | 1 464 178 784 | 1 445 834 678 | 1 448 674 368 | 1 408 053 440 | **1 387 639 466** | 13 s / 17 s | 2.0 s / 2.1 s |
| `deepseek-r1-1.5b-f16.gguf` | 3 560 416 352 | 2 669 268 955 | 2 491 857 284 | **2 324 034 778** | **2 324 034 779** | 19 s / 23 s | 6.1 s / 12 s |
| `llama-3.2-1b-IQ4_XS.gguf` | 743 141 504 | 728 629 228 | 730 852 276 | 711 895 585 | **707 823 966** | 7.4 s / 13 s | 1.3 s / 1.6 s |
| `llama-3.2-1b-Q4_K_M.gguf` | 807 694 464 | 789 006 270 | 791 563 212 | 766 506 844 | **760 636 753** | 8.2 s / 17 s | 1.3 s / 6.4 s |
| `llama-3.2-1b-Q8_0.gguf` | 1 321 083 008 | 1 262 285 661 | 1 273 763 592 | 1 230 173 024 | **1 221 003 256** | 15 s / 21 s | 1.6 s / 2.0 s |
| `mistral-7b-Q4_K_M.gguf` | 4 368 439 584 | 4 280 392 322 | 4 288 226 504 | 4 147 902 846 | **4 123 125 109** | 21 s / 42 s | 4.7 s / 10.0 s |
| `phi-3-mini-q4.gguf` | 2 393 231 072 | 2 359 348 565 | 2 363 830 768 | 2 295 904 887 | **2 270 853 703** | 12 s / 28 s | 2.7 s / 6.6 s |
| `qwen2.5-0.5b-bf16.safetensors` | 988 097 824 | 748 323 832 | 693 112 636 | **651 952 980** | **651 952 979** | 4.0 s / 4.3 s | 1.3 s / 5.8 s |
| `qwen2.5-0.5b-q4_k_m.gguf` | 491 400 032 | 476 500 491 | 477 688 136 | 463 297 445 | **448 911 722** | 5.2 s / 17 s | 0.5 s / 3.9 s |
| `smollm2-360m.safetensors` | 723 674 912 | 550 605 803 | 508 586 028 | **476 794 914** | **476 794 911** | 2.9 s / 3.9 s | 1.0 s / 2.9 s |
| `tinyllama-1.1b-Q4_K_M.gguf` | 668 788 096 | 654 781 145 | 656 409 700 | 635 410 440 | **632 158 957** | 3.5 s / 9.0 s | 0.7 s / 1.6 s |
| `tinyllama-1.1b-Q5_0.gguf` | 767 001 984 | 764 481 773 | 764 534 280 | 732 952 585 | **699 139 930** | 4.5 s / 15 s | 0.7 s / 3.0 s |
| **sum** | 19 174 089 024 | 17 589 962 556 | 17 349 733 828 | 16 682 578 491 | 16 533 998 270 | | |

That the three slower modes make the same archive of a model is a
result, not an omission: neighbouring weights are
independent — DaVinci gets 0.2 % under an order-0 model on them — so a
slower mode has nothing more to look for. `fast` skips the pass that
learns the layout of quantised records and comes out +0.9 % on the
thirteen together; on unquantised floats it is the same archive. Packed
with no flag at all the thirteen come out 13.8 % under their own size
(6.0 % under zstd −19, 4.7 % under xz −9e) and unpack about as fast as
the disk writes.

**Training data** is where the modes part (pack, unpack and the codecs
chosen are `fast / normal / smal / ultra`; seconds):

| file | bytes | `fast` | `normal` | `smal` | `ultra` | pack, s | unpack, s | codecs |
|:--|--:|--:|--:|--:|--:|--:|--:|:--|
| `corpus.jsonl` | 106 904 170 | 36 031 643 | 25 203 321 | 21 873 832 | **19 444 003** | 0.6 / 223 / 53 / 576 | 0.4 / 1.8 / 48 / 577 | zstd3 / xz9e-j0 / davinci-p / argus |
| `qwen-u32.bin` | 50 583 516 | 17 660 663 | 11 627 076 | 11 627 078 | **10 451 749** | 0.3 / 66 / 63 / 294 | 0.2 / 1.3 / 1.0 / 236 | zstd3 / xz9e / xz9e / davinci |
| `short.jsonl` | 78 071 118 | 16 900 446 | 9 767 526 | 8 037 896 | **7 187 604** | 0.4 / 50 / 57 / 425 | 0.3 / 0.9 / 62 / 399 | zstd3 / tensor / argus-p / argus |
| `tokens-u16.bin` | 78 700 934 | 28 660 225 | 20 390 031 | 19 592 033 | **17 851 542** | 0.5 / 106 / 140 / 481 | 0.3 / 2.0 / 41 / 352 | zstd3 / xz9e / davinci-p / davinci |
| `tokens-u32.bin` | 157 401 868 | 35 193 414 | 20 532 953 | 20 347 267 | **18 087 576** | 0.7 / 196 / 290 / 848 | 0.6 / 2.0 / 76 / 636 | zstd3 / xz9e / davinci-p / davinci |
| **sum** | 471 661 606 | 134 446 391 | 87 520 907 | 81 478 106 | 73 022 474 | | | |

Against `normal`: `fast` +53.6 %, `smal` −6.9 %, `ultra` −16.6 %.
`normal` now asks the tensor container in its probe and takes it where
it is 2 % under zstd and xz: the short JSON lines are split into columns
and come out 12.6 % smaller than 2.1 made them, in a third of the time.
On these token ids xz was the smaller and was kept.

**Ordinary corpora**: source code (65.8 MiB in 6 916 files), enwik8 and
Silesia.

| corpus | mode | bytes | against `normal` | pack | unpack | codecs |
|:--|:--|--:|--:|--:|--:|:--|
| source code | `fast` | 13 368 145 | +38.9 % | 1.4 s | 0.5 s | zstd3 |
|  | `normal` | 9 624 423 |  | 54 s | 10 s | xz9e-j0 |
|  | `smal` | 7 529 283 | −21.8 % | 70 s | 64 s | argus-p |
|  | `ultra` | 7 097 582 | −26.3 % | 376 s | 360 s | argus |
| enwik8 | `fast` | 35 446 058 | +43.3 % | 0.5 s | 0.4 s | zstd3 |
|  | `normal` | 24 735 442 |  | 141 s | 2.5 s | xz9e-j0 |
|  | `smal` | 21 508 503 | −13.0 % | 48 s | 63 s | davinci-p |
|  | `ultra` | 19 142 592 | −22.6 % | 541 s | 539 s | argus |
| Silesia | `fast` | 66 233 374 | +36.9 % | 0.7 s | 0.4 s | 2×zstd3 |
|  | `normal` | 48 380 400 |  | 109 s | 3.7 s | xz9e + xz9e-j0 |
|  | `smal` | 40 068 122 | −17.2 % | 110 s | 101 s | argus-p + davinci-p |
|  | `ultra` | 38 920 348 | −19.6 % | 545 s | 549 s | argus + davinci |

On text `normal` packed more slowly than `smal` in 2.3: its xz was one
thread with a dictionary covering the whole block, where the shards of
`smal` take every core (2.4 put xz on every core too: see below). What `normal` buys is the other direction — enwik8 back
in seconds, not a minute. `ultra` is the same bargain pushed the other
way: the smallest archive, and every second of the pack paid again when
unpacking.

**How large a table.** One stream over enwik8 instead of 8 MiB shards,
by level (the table doubles with each):

| level, table | DaVinci | Argus | against `smal`'s 21 508 503 |
|:--|--:|--:|--:|
| 6, 512 MiB | 19 842 422 | 19 733 913 | −7.7 % / −8.3 % |
| 7, 1 GiB | 19 523 094 | | −9.2 % |
| 8, 2 GiB | 19 267 074 | 19 142 441 | −10.4 % / −11.0 % |
| 9, 4 GiB | 19 076 601 | | −11.3 % |

`ultra` stops at level 8 (a block over 48 MiB; level 7 from 12 MiB,
level 6 below): the ninth buys one percent for twice the memory, and the
unpack needs the same table. The level is written in the stream, so the
reader asks for what the writer used.

**Borrowing between shards.** A shard starts with a model that knows
nothing, which is what sharding costs. Argus on 32 MiB as four 8 MiB
shards, cold; then each later shard primed with the block's first
megabyte before it codes; then all four primed with a megabyte sampled
across the whole block (the sample's own cost left out, so this is the
most that scheme can give); then as one stream:

| 32 MiB of | cold shards | primed, first MiB | primed, spread MiB | one stream |
|:--|--:|--:|--:|--:|
| enwik8 | 7 179 017 | −1.2 % | −1.2 % | **−5.7 %** |
| source code | 3 252 713 | −0.7 % | −0.7 % | **−5.7 %** |
| mozilla (Silesia) | 8 871 883 | +0.2 % | −0.2 % | **−2.2 %** |

A megabyte of borrowed patterns gets back a fifth of what the cut costs
on text at best, and nothing on binaries, and every shard pays for running the
model over it in both directions. What a shard is missing is not a
sample of the others but all of them — which is what `ultra` gives it,
at the price of the cores. Priming stays out.

**Packing backwards, unpacking forwards.** Measured by reversing the
bytes of 2 to 4 MiB samples and packing both:

| sample | zstd −19 fwd / rev | xz −9e fwd / rev | DaVinci fwd / rev |
|:--|--:|--:|--:|
| wiki text | 629 795 / 631 019 | 611 088 / 614 504 | 482 910 / 487 187 |
| mozilla | 1 228 356 / 1 232 417 | 1 196 260 / 1 190 340 | 1 145 291 / 1 131 337 |
| logs | 71 699 / 69 402 | 56 900 / 57 296 | 34 358 / 47 332 |
| token ids | 1 284 841 / 1 276 184 | 1 181 952 / 1 183 544 | 1 055 292 / 1 051 682 |
| JSON lines | 1 155 305 / 1 156 671 | 1 128 940 / 1 132 324 | 877 812 / 887 895 |

For the LZ codecs the direction is worth ±1 %, in either sign. For a
context mixer it is worth up to 38 % the wrong way on logs, where a line
is predicted by its beginning. And a stream cannot be written in one
direction and read in the other: the decoder has to meet the bytes in
the order the model learnt them, so reversing moves no work from the
unpack to the pack. The asymmetry that does exist is the one `normal`
is built on — analyse twice at pack time, write down what was found, and
let the decoder look it up: the weight coder's fitted models, the rank
table of the token ids, the columns of the JSON lines.

### 2.4: xz on every core

Until 2.4 the pack time of `normal` was liblzma's match finder: a binary
tree walked by one thread, 162 s for enwik8 while twenty-three cores
watched. 2.4 writes the same LZMA2 with
[Fast LZMA2](https://github.com/conor42/fast-lzma2) (Conor McCarthy,
vendored in `src/fl2`), whose match finder is a radix sort that every core
takes part in. Its output is a raw LZMA2 stream; hz builds the `.xz`
container around it by hand — stream header, block header, CRC64, index,
footer — so the block is an ordinary xz stream under the old codec name.
**The format does not change:** hz 2.0 and the portable Python tool read
a 2.4 archive, and the suite has the Python tool do it.

One block, eight threads, the dictionary covering the input in both
columns:

| input | xz −9e | | Fast LZMA2 | | bytes |
|:--|--:|--:|--:|--:|--:|
| enwik8, 95 MiB | 24 766 756 | 139 s | 25 077 081 | 10 s | +1.25 % |
| source code as a tar, 72 MiB | 9 671 372 | 75 s | 9 787 335 | 9 s | +1.20 % |
| Silesia as a tar, 202 MiB | 48 368 412 | 202 s | 48 613 499 | 19 s | +0.51 % |
| mozilla, 49 MiB | 13 376 240 | 40 s | 13 395 410 | 4 s | +0.14 % |
| dickens, 10 MiB | 2 831 212 | 12 s | 2 868 480 | 1 s | +1.32 % |
| x-ray, 8 MiB | 4 491 264 | 6 s | 4 460 538 | 1 s | −0.68 % |

A percent for a tenth of the time is `normal`'s trade, so `normal` takes
the fast encoder. `smal` and `ultra` are after bytes: they run both
encoders side by side and keep the smaller stream, which costs no wall
time — liblzma's one thread sets it, as before — and wins where the radix
table saw further (the x-ray row). `HZ_XZ=slow|fast|both` overrides, for
measuring. Blocks under 4 MiB stay with liblzma, which is done with them
in seconds.

Three things followed from xz being cheap:

- **A block queues for the cores it can use.** Threads used to be the
  cores divided by the blocks, which left the last large block of a pack
  on one core beside twenty idle ones. An xz block now waits for one core
  per 4 MiB, up to eight — the encoder gains almost in step that far
  (49 MiB: 16.8, 8.7, 4.8, 2.7 s at 1, 2, 4 and 8 threads) — and the
  dictionary is sized against the blocks the queue lets in at once. The
  count comes from the block's size and `-j`, never from what is free at
  the moment, because the encoder cuts a block once per thread: the same
  pack twice is the same archive.
- **The probe samples with the encoder that will write the block.** Five
  seconds of liblzma on the 4 MiB sample were a quarter of the source
  corpus's whole pack.
- **`normal` gets the whole-block pass.** Where the sample cannot rank
  xz — repeats that lie hundreds of megabytes apart — `smal` re-tried the
  whole block with a covering dictionary. `normal` now does too, and keeps
  the result where it wins a percent (xz restores more slowly than zstd,
  so it has to earn the block). The archive corpus is 6.9 % smaller for
  it and passes `zstd -22 --ultra`, which `normal` never did.

**Programs get the x86 filter.** Machine code calls its functions by
distance, so one target is a different four bytes at every call site;
xz's BCJ filter rewrites the operand to the absolute address and the
calls become one repeated string. `xz -9e` leaves it off. hz asks the
sample: zstd −3 both ways first, which takes milliseconds, then xz itself
with the filter, which has to win a percent. Such a block goes out as
`xz9e-x86` — the `.xz` container names its filters, so liblzma undoes it
on the way out, in every version of hz that reads xz. A filtered block is
decoded once before it is kept: the fast encoder applies the filter
itself, and nothing rests on that being the same function as liblzma's.

| 270 programs from `/usr/bin`, 420 MB | bytes | pack |
|:--|--:|--:|
| hz 2.3.2 `normal` | 94 990 519 | 184 s |
| hz 2.4 `normal`, without the filter | 95 627 483 | 20 s |
| hz 2.4 `normal` | 92 249 803 | 25 s |

2.9 % under 2.3.2 in a seventh of the time. Where code and data share a
block the filter loses and is left off — Silesia's `mozilla` is a percent
larger with it, and Silesia's blocks stay as they were.

`normal`, before and after (the harness's rows, `results/*.json`; 2.3.2
under `results/fore-2.4-20261223/`):

| corpus | 2.3.2 bytes | pack | unpack | 2.4 bytes | pack | unpack | bytes |
|:--|--:|--:|--:|--:|--:|--:|--:|
| Source code | 9 624 447 | 47 s | 4.6 s | 9 735 995 | 8.0 s | 5.3 s | +1.16 % |
| enwik8 | 24 735 442 | 126 s | 2.0 s | 25 035 314 | 11 s | 1.6 s | +1.21 % |
| Silesia | 48 380 400 | 92 s | 2.5 s | 48 640 688 | 13 s | 2.5 s | +0.54 % |
| PNG | 235 235 738 | 130 s | 8.2 s | 234 028 534 | 121 s | 11 s | −0.51 % |
| Archives | 1 218 897 992 | 11 s | 6.4 s | 1 135 433 683 | 107 s | 50 s | −6.85 % |
| Logs | 42 638 251 | 5684 s | 11 s | 43 511 255 | 122 s | 7.3 s | +2.05 % |

The log corpus is the far end: its two blocks of half a gigabyte each
took liblzma an hour and a half, and take the radix sort two minutes.
The archive corpus pays for its 6.9 % on the way back — xz restores its
1.2 GiB in 50 s where zstd took 6 — which is the trade the one-percent
rule is there to judge, block by block.

The three corpora without a row — gif, photos, film — hold no xz block
and are the same bytes as before.

### `modell`: weights and training data

Model weights and training corpora are packed once and unpacked on every
download and every load, so this mode spends pack time to buy unpack
time. It never uses a context mixer — DaVinci decodes exactly as slowly
as it encodes, 148 s for 64 MiB of fp16 — and never xz. Blocks are cut
into independent chunks, and each chunk is packed the way that came out
smallest in a trial: its bytes de-interleaved (fp16 and fp32 weights), its
values replaced by frequency ranks (token ids), its lines split into
columns (JSONL), or left alone (quantised weights).

| file | MiB | zstd -3 | zstd -19 --long | zstd -22 --ultra | xz -9e | hz normal | hz modell |
|:--|--:|--:|--:|--:|--:|--:|--:|
| `traning/corpus.jsonl` | 102 | 36 031 484 | 26 883 392 | 25 707 156 | 25 326 888 | **25 203 321** | 25 703 599 |
| `traning/qwen-u32.bin` | 48 | 17 660 504 | 13 253 705 | 12 904 235 | **11 626 924** | 11 627 078 | 12 055 471 |
| `traning/short.jsonl` | 74 | 16 900 293 | 12 267 919 | 11 863 736 | 11 199 720 | 11 176 911 | **9 767 509** |
| `traning/tokens-u16.bin` | 75 | 28 660 065 | 22 364 557 | 21 679 901 | 20 396 212 | **20 390 031** | 21 246 582 |
| `traning/tokens-u32.bin` | 150 | 35 193 253 | 23 764 509 | 22 866 394 | 20 718 980 | **20 532 953** | 21 592 254 |
| `vikter/fp16-256M.gguf-skiva` | 256 | 244 447 428 | 244 157 061 | 244 398 526 | 237 281 216 | 237 443 844 | **224 429 211** |
| `vikter/q5k-256M.gguf-skiva` | 256 | 259 773 754 | 249 709 172 | 249 291 051 | **243 213 296** | 243 240 041 | 250 736 797 |

The decoder restores fp16 weights at 531 MiB/s on one core and about
1,170 MiB/s on all of them; token ids at 278 MiB/s a core. A whole model,
`bge-m3-FP16.gguf`: 1,157,671,200 → 968,128,658 bytes, 82 s to pack,
4.1 s to unpack. It is not the smallest archive hz can make — `smal` is,
by 0.6 % on fp16 and 10 % on token ids — and a file has to fit in memory
unless it is a model file, below.
Report §4.7 has the times, what was tried and not built, and the limits.

**A model file gets a coder of its own.** The table above is on slices
with no header. A whole model file — GGUF, safetensors or whisper.cpp's
ggml — goes to the weight coder instead, which reads the list of tensors
and codes each tensor itself: no LZ stage, no other packer underneath.
Floats are coded by byte plane, the top plane given a scale class for its
row and column. Quantised tensors are coded by the byte's place in its
record and by whatever else in the record that byte depends on — which
the packer *measures* on the file's own records; no quantisation format
is described in the code, so one that appears next year is modelled the
day it appears. A byte may lean on two others (Q5_0 keeps the high bits
of the two quants in a nibble byte in two different places). Rows and
records that are exact copies of an earlier one are listed, not coded. The tables are fitted when packing, so unpacking
is a lookup and a multiply per byte.

| file | bytes | zstd −19 −−long | xz −9e | hz `modell` | hz saves | hz packs | hz restores | zstd packs | xz packs |
|:--|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| `bge-m3-FP16.gguf` (fp16) | 1 157 671 200 | 1 042 321 315 | 1 013 983 508 | **945 450 585** | 18.33 % | 7.7 s | 1.80 s | 99 s | 271 s |
| `Qwen3-8B-Q5_K_M.gguf` | 5 851 112 224 | 5 802 211 981 | 5 797 801 120 | **5 560 734 762** | 4.96 % | 38.2 s | 6.10 s | 350 s | 926 s |
| `bge-m3-fp16.safetensors`¹ | 1 150 865 696 | 1 040 650 679 | 1 012 394 740 | **943 714 220** | 18.00 % | 5.0 s | 1.15 s | 98 s | 264 s |
| `ggml-large-v3-turbo-q5_0.bin` | 574 041 195 | 517 857 476 | 512 948 932 | **496 169 345** | 13.57 % | 8.3 s | 0.74 s | 54 s | 150 s |
| `ggml-kb-whisper-large-q5_0.bin` | 1 081 140 203 | 1 033 015 821 | 1 026 889 340 | **976 562 248** | 9.67 % | 12.9 s | 1.19 s | 91 s | 198 s |
| `ggml-large-v3.bin` (fp16) | 3 095 033 483 | 2 833 367 480 | 2 743 824 260 | **2 587 936 036** | 16.38 % | 14.2 s | 2.51 s | 209 s | 534 s |

¹ the fp16 tensors of the GGUF file, the same bytes in safetensors framing, written by a script here.

Every hz archive was unpacked and compared bit for bit. "Restores" is the
whole unpack — decode, checksum, write; zstd and xz decode the same files
to `/dev/null` in 0.6–6.6 s and 5.6–14.4 s.

A file of 256 MiB and up is never held in memory: it is packed from a map
and unpacked straight into the file, each 16 MiB part carrying its own
BLAKE2b sum. The 5.85 GB Qwen file above was packed with 2.4 GiB and
unpacked with 0.8 GiB of memory, on a machine that could not have held it
twice. Training data in the tensor container streams the same way from
1 GiB: 2.2 GB of token ids unpack in 3.3–4.2 s with 2.5–2.9 GiB of memory
(5.1 s with 0.8 GiB when little is free), where holding the file took
6.2 s and 5.0 GiB.

Eleven quantisations of one model (bge-m3, made with `llama-quantize`),
every archive unpacked and compared:

| | Q2_K | Q3_K_M | Q4_0 | Q4_1 | Q4_K_M | Q5_0 | Q5_K_M | Q6_K | Q8_0 | IQ3_S | IQ4_XS |
|:--|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| zstd −19 −−long, MB | 342.2 | 377.8 | 389.4 | 411.4 | 412.0 | 436.6 | 445.1 | 476.3 | 594.1 | 358.3 | 388.0 |
| hz `modell`, MB | **326.6** | **362.2** | **372.7** | **389.1** | **395.8** | **410.3** | **426.5** | **456.5** | **574.3** | **343.7** | **374.8** |

Thirteen files nobody here made, fetched afterwards, of seven families
(Qwen 2.5, SmolLM2, TinyLlama, Llama 3.2, DeepSeek R1, Phi-3, Mistral 7B)
— the coder had seen none of them when it was written. Every archive
unpacked and compared:

| file | bytes | zstd −19 −−long | xz −9e | hz `modell` | hz saves | against the better of the two | hz packs | hz restores | zstd packs | xz packs |
|:--|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| `qwen2.5-0.5b-q4_k_m.gguf` | 491 400 032 | 476 500 491 | 477 688 136 | **448 911 718** | 8.65 % | −5.79 % | 14.1 s | 1.74 s | 53 s | 159 s |
| `qwen2.5-0.5b-bf16.safetensors` | 988 097 824 | 748 323 832 | 693 112 636 | **651 952 977** | 34.02 % | −5.94 % | 8.4 s | 1.94 s | 133 s | 348 s |
| `smollm2-360m.safetensors` | 723 674 912 | 550 605 803 | 508 586 028 | **476 794 910** | 34.11 % | −6.25 % | 7.0 s | 1.31 s | 91 s | 302 s |
| `tinyllama-1.1b-Q4_K_M.gguf` | 668 788 096 | 654 781 145 | 656 409 700 | **632 158 956** | 5.48 % | −3.45 % | 8.0 s | 1.66 s | 64 s | 166 s |
| `tinyllama-1.1b-Q5_0.gguf` | 767 001 984 | 764 481 773 | 764 534 280 | **699 139 926** | 8.85 % | −8.55 % | 11.7 s | 1.67 s | 69 s | 170 s |
| `llama-3.2-1b-IQ4_XS.gguf` | 743 141 504 | 728 629 228 | 730 852 276 | **707 823 962** | 4.75 % | −2.86 % | 13.2 s | 2.22 s | 65 s | 164 s |
| `llama-3.2-1b-Q4_K_M.gguf` | 807 694 464 | 789 006 270 | 791 563 212 | **760 636 752** | 5.83 % | −3.60 % | 11.8 s | 1.27 s | 71 s | 166 s |
| `llama-3.2-1b-Q8_0.gguf` | 1 321 083 008 | 1 262 285 661 | 1 273 763 592 | **1 221 003 253** | 7.58 % | −3.27 % | 21.6 s | 2.59 s | 105 s | 319 s |
| `deepseek-r1-1.5b-IQ3_M.gguf` | 876 941 408 | 860 503 833 | 860 635 044 | **829 922 732** | 5.36 % | −3.55 % | 11.1 s | 1.95 s | 76 s | 155 s |
| `deepseek-r1-1.5b-Q6_K.gguf` | 1 464 178 784 | 1 445 834 678 | 1 448 674 368 | **1 387 639 459** | 5.23 % | −4.03 % | 14.3 s | 1.63 s | 104 s | 308 s |
| `deepseek-r1-1.5b-f16.gguf` | 3 560 416 352 | 2 669 268 955 | 2 491 857 284 | **2 324 034 776** | 34.73 % | −6.73 % | 17.8 s | 6.16 s | 410 s | 1162 s |
| `phi-3-mini-q4.gguf` | 2 393 231 072 | 2 359 348 565 | 2 363 830 768 | **2 270 853 701** | 5.11 % | −3.75 % | 21.6 s | 3.72 s | 160 s | 476 s |
| `mistral-7b-Q4_K_M.gguf` | 4 368 439 584 | 4 280 392 322 | 4 288 226 504 | **4 123 125 101** | 5.62 % | −3.67 % | 31.3 s | 4.53 s | 278 s | 835 s |
| **all thirteen** | 19 174 089 024 | 17 589 962 556 | 17 349 733 828 | **16 533 998 223** | 13.77 % | | | | | |

The quantised files give up 4.8 to 8.9 % where zstd and xz find 0.3 to
4.5;
the three unquantised ones (bf16, fp16) give up a third. And one large one,
`llama-3.3-70b-Q4_K_M.gguf`: 42 520 398 816 bytes to 40 259 789 526
(5.32 %) in 280 s with 2.4 GiB of memory, unpacked in 412 s with 1.1 GiB
and compared bit for bit. That unpack is 98 MiB/s where the 4.4 GB
Mistral file restores at over 900: the file is larger than the machine's
memory, and what was timed there is the disk taking 42 GB, not the
decoder. `zstd -19 --long` makes 41 729 279 849 bytes of it (1.86 %) in
41 minutes, `xz -9e` 41 821 459 220 (1.64 %) in 116.

On the same 64 MiB of fp16, DaVinci needs 148 s to unpack 55 990 203
bytes; this coder unpacks 55 275 683 in a fifth of a second. Neighbouring
weights are independent, so a context mixer has nothing to mix — what a
weight depends on is where it sits, and that is known in advance. Report
§4.8 has the measurements behind each choice, §4.9 what was added since
and what was tried and thrown away (an AVX2 decode loop, AVX2 BLAKE2b,
coding a fine-tune against its base — all three lost).

```bash
python3 corpus/build-modell.py --fp16 A.gguf --quant B.gguf   # the corpus
python3 benchmark/modell.py                                   # the table
python3 benchmark/weights.py A.gguf B.safetensors C.bin       # whole files
```

---

### Every corpus and model in one table

`zstd -19 --long` is the reference, the black rule in the figure; a
mark to the left of it is a smaller archive, a quicker pack or a quicker
unpack.

![xz, 7-Zip and hz against zstd -19: archive size, pack time and unpack time for nine corpora and six model files](report/img/against-zstd.png)

The same in figures, three lines a corpus. zstd's own column is archive
size in % of the input, seconds to pack and seconds to unpack. In every
other column the size line is the archive against zstd's, − for smaller
and + for larger, and the pack and unpack lines are how many times
faster or slower than zstd. The best on each line is in bold
(`python3 benchmark/overview.py`, from `results/`). hz packs the nine
corpora as trees, 7-Zip packs them as trees into a solid `.7z`
(`7z a -mx=9`, 7-Zip 26.00), and gzip, zstd and xz get them through
`tar`; the six model files are packed one at a time.

| | | gzip −6 | zstd −19 (reference) | xz −9e | 7z −mx=9 | hz `fast` | hz `normal` | hz `smal` |
|:--|:--|--:|--:|--:|--:|--:|--:|--:|
| kod | size | +55.2 % | 14.5 % | −3.6 % | −3.6 % | +33.2 % | −3.0 % | **−25.0 %** |
|  | pack | 12× faster | 32 s | 1.5× slower | 1.4× faster | **28× faster** | 4.1× faster | 1.6× slower |
|  | unpack | 1.8× slower | **0.19 s** | 3.3× slower | 4.6× slower | 6.7× slower | 28× slower | 250× slower |
| enwik8 | size | +38.4 % | 26.4 % | −5.9 % | −6.0 % | +34.3 % | −5.1 % | **−18.5 %** |
|  | pack | 8.1× faster | 61 s | 1.9× slower | 1.4× slower | **63× faster** | 5.6× faster | 1.7× slower |
|  | unpack | 2.6× slower | **0.26 s** | 5.3× slower | 5.5× slower | 3.6× slower | 6.3× slower | 213× slower |
| silesia | size | +29.7 % | 24.8 % | −8.0 % | −7.4 % | +25.9 % | −7.5 % | **−23.8 %** |
|  | pack | 5.2× faster | 62 s | 2.5× slower | 1.3× slower | **76× faster** | 4.7× faster | 1.6× slower |
|  | unpack | 2.5× slower | **0.46 s** | 5.9× slower | 6.7× slower | 1.4× slower | 5.4× slower | 212× slower |
| logg | size | +96.0 % | 4.9 % | −19.5 % | +7.4 % | +77.4 % | −18.0 % | **−68.4 %** |
|  | pack | 14× faster | 212 s | 6.2× slower | 1.8× faster | **27× faster** | 1.7× faster | 3.1× slower |
|  | unpack | 2.1× slower | **0.95 s** | 1.9× slower | 2.3× slower | 7.2× slower | 7.7× slower | 682× slower |
| png | size | +58.2 % | 59.0 % | +6.1 % | −3.1 % | +10.4 % | −13.1 % | **−16.4 %** |
|  | pack | 1.9× faster | 38 s | 3.0× slower | 1.2× faster | **19× faster** | 3.2× slower | 7.0× slower |
|  | unpack | 4.3× slower | **0.59 s** | 8.1× slower | 11× slower | 2.1× slower | 18× slower | 18× slower |
| gif | size | +267.9 % | **27.1 %** | +0.1 % | +0.1 % | +0.0 % | +0.0 % | +0.0 % |
|  | pack | 1.2× faster | 0.74 s | 3.5× slower | 1.6× slower | **12× faster** | 1.1× faster | 1.1× faster |
|  | unpack | 4.0× slower | **0.02 s** | 2.0× slower | 2.5× slower | 3.0× slower | 8.0× slower | 1.5× slower |
| foto | size | +0.5 % | 99.1 % | +0.4 % | +0.2 % | +0.7 % | −10.2 % | **−10.3 %** |
|  | pack | 8.4× faster | 9.5 s | 1.3× slower | 3.8× faster | **87× faster** | 3.1× faster | 2.3× faster |
|  | unpack | 3.5× slower | **0.04 s** | 23× slower | 12× slower | 3.2× slower | 25× slower | 45× slower |
| film | size | +1.1 % | **97.1 %** | +1.0 % | +0.2 % | +2.0 % | +0.0 % | +0.0 % |
|  | pack | 2.4× faster | 54 s | 2.8× slower | 1.4× faster | **19× faster** | 1.1× slower | 1.2× slower |
|  | unpack | 4.6× slower | **0.38 s** | 14× slower | 12× slower | 4.2× slower | 2.9× slower | 7.9× slower |
| arkiv | size | +9.2 % | 90.2 % | −0.7 % | −3.2 % | +5.3 % | −3.4 % | **−3.4 %** |
|  | pack | 1.7× faster | 95 s | 2.7× slower | 1.7× faster | **12× faster** | 1.1× slower | 13× slower |
|  | unpack | 3.9× slower | **1.5 s** | 5.4× slower | 8.0× slower | 4.1× slower | 34× slower | 33× slower |
| Qwen2.5‑0.5B Q4 | size | +0.1 % | 97.0 % | +0.2 % | +0.3 % | −2.8 % | **−5.8 %** | **−5.8 %** |
|  | pack | 2.4× faster | 53 s | 3.0× slower | as zstd | **8.1× faster** | 3.6× faster | 3.3× faster |
|  | unpack | 6.4× slower | **0.50 s** | 13× slower | 19× slower | 1.4× slower | 1.4× slower | 1.8× slower |
| SmolLM2‑360M f16 | size | +4.1 % | 76.1 % | −7.6 % | −7.7 % | **−13.4 %** | **−13.4 %** | **−13.4 %** |
|  | pack | 1.3× slower | 91 s | 3.3× slower | 2.4× slower | 28× faster | **30× faster** | **30× faster** |
|  | unpack | 2.2× slower | 3.0 s | 3.7× slower | 4.1× slower | 2.1× faster | **3.3× faster** | 2.7× faster |
| Qwen2.5‑0.5B bf16 | size | +4.6 % | 75.7 % | −7.4 % | −7.5 % | **−12.9 %** | **−12.9 %** | **−12.9 %** |
|  | pack | 1.2× slower | 133 s | 2.6× slower | 1.9× slower | 20× faster | **34× faster** | **34× faster** |
|  | unpack | 2.5× slower | 3.7 s | 3.1× slower | 3.3× slower | 2.8× faster | **3.4× faster** | 3.1× faster |
| bge‑m3 f16 | size | +0.5 % | 90.0 % | −2.7 % | −2.7 % | **−9.3 %** | **−9.3 %** | **−9.3 %** |
|  | pack | 1.3× faster | 99 s | 2.7× slower | 1.1× faster | 8.8× faster | **14× faster** | 13× faster |
|  | unpack | 3.2× slower | 2.8 s | 4.4× slower | 7.0× slower | **2.3× faster** | 2.2× faster | 1.9× faster |
| Whisper‑v3 f16 | size | +0.6 % | 91.5 % | −3.2 % | −3.1 % | **−8.7 %** | **−8.7 %** | **−8.7 %** |
|  | pack | 1.2× faster | 209 s | 2.6× slower | as zstd | **14× faster** | 6.9× faster | 12× faster |
|  | unpack | 3.6× slower | 6.6 s | 2.2× slower | 2.5× slower | 1.9× faster | 2.1× faster | **2.6× faster** |
| Qwen3‑8B Q5 | size | +0.5 % | 99.2 % | −0.1 % | −0.1 % | −1.7 % | **−4.2 %** | −4.2 % |
|  | pack | 1.5× faster | 350 s | 2.6× slower | 1.1× faster | **11× faster** | 8.1× faster | 8.2× faster |
|  | unpack | 3.0× slower | 5.9 s | 1.5× slower | 2.0× slower | 1.1× slower | **1.3× faster** | 1.2× faster |

All on the same machine, 24 threads. `normal` is measured with 2.4.0 on
every line, `fast` and `smal` with 2.4.0 on the models, and `smal` also
on kod and silesia; the remaining `fast` and `smal` rows are the 2.3
measurements and have not been run again. The reading: 7-Zip is xz's
LZMA2 with a better frame around it — the same size as `xz -9e` on
text, code and weights, packed up to twice as fast, 9 % under xz on
PNG, and a third over it on the logs. It is never the smallest here and never the fastest. Against it hz
`normal` is within 1 % on code, text and Silesia in a third to an
eighth of the pack time, 10 % smaller on PNG and photos, 24 % smaller
on logs and 4 to 7 % smaller on the models. And zstd unpacks
quickest on every corpus, and nothing here comes near it; hz `fast`
packs quickest on all nine, 12 to 87 times faster than zstd. `normal`
is 3 to 18 % under zstd on text, code, logs and PNG, packs four to six
times faster on code and text, and unpacks five to thirty times
slower. `smal` is 16 to 68 % under it where a context mixer gets to
work, and unpacks hundreds of times slower, as slowly as it packs. On
model files the order turns: hz is 4 to 13 % smaller, packs 3 to 34
times faster and, on the unquantised ones, unpacks two to
three times faster. Where zstd unpacks in hundredths of a second (gif,
foto) the unpack ratios are ratios of very small numbers.

### Language models, as an example

Six model files, each through hz in `fast`, `normal` and `smal` and
through three packers everybody has (`python3 benchmark/models.py`,
`results/models.json`, hz 2.4.0, 2026-12-23). Archive size as a share of
the file:

| model | bytes | gzip −6 | zstd −19 | xz −9e | hz `fast` | hz `normal` | hz `smal` | `normal` against the best of the three |
|:--|--:|--:|--:|--:|--:|--:|--:|--:|
| Qwen2.5 0.5B, Q4_K_M (GGUF) | 491 400 032 | 97.1 % | 97.0 % | 97.2 % | 94.3 % | 91.4 % | 91.4 % | −5.8 % |
| SmolLM2 360M, 16-bit floats (safetensors) | 723 674 912 | 79.2 % | 76.1 % | 70.3 % | 65.9 % | 65.9 % | 65.9 % | −6.3 % |
| Qwen2.5 0.5B, bf16 (safetensors) | 988 097 824 | 79.2 % | 75.7 % | 70.1 % | 66.0 % | 66.0 % | 66.0 % | −5.9 % |
| bge-m3, fp16 (GGUF) | 1 157 671 200 | 90.5 % | 90.0 % | 87.6 % | 81.7 % | 81.7 % | 81.7 % | −6.8 % |
| Whisper large-v3, fp16 (ggml) | 3 095 033 483 | 92.1 % | 91.5 % | 88.7 % | 83.6 % | 83.6 % | 83.6 % | −5.7 % |
| Qwen3 8B, Q5_K_M (GGUF) | 5 851 112 224 | 99.6 % | 99.2 % | 99.1 % | 97.5 % | 95.0 % | 95.0 % | −4.1 % |
| **all six** | 12 306 989 675 | 93.9 % | 93.1 % | 91.3 % | 88.0 % | 86.7 % | 86.7 % | −5.0 % |

Pack time, and what hz takes to restore the file to disk with its
checksum:

| model | gzip −6 | zstd −19 | xz −9e | hz `fast` | hz `normal` | hz `smal` | hz restores |
|:--|--:|--:|--:|--:|--:|--:|--:|
| Qwen2.5 0.5B, Q4_K_M (GGUF) | 23 s | 53 s | 159 s | 7 s | 15 s | 16 s | 1 s |
| SmolLM2 360M, 16-bit floats (safetensors) | 115 s | 91 s | 302 s | 3 s | 3 s | 3 s | 1 s |
| Qwen2.5 0.5B, bf16 (safetensors) | 157 s | 133 s | 348 s | 7 s | 4 s | 4 s | 1 s |
| bge-m3, fp16 (GGUF) | 77 s | 99 s | 271 s | 11 s | 7 s | 8 s | 1 s |
| Whisper large-v3, fp16 (ggml) | 181 s | 209 s | 534 s | 15 s | 30 s | 17 s | 3 s |
| Qwen3 8B, Q5_K_M (GGUF) | 238 s | 350 s | 926 s | 32 s | 43 s | 43 s | 4 s |

hz knows a model file by its first bytes and gives it to the weight
coder in every mode — a static model per tensor and rANS, on every core
— which is why the three modes agree: `normal` and `smal` are the same
bytes, and `fast` differs only on the quantised files, where it skips
the pass that learns record layouts. Floating-point weights give up a
sixth to a third of their size; a quantised file has 5 % to give where gzip, zstd
and xz find under 1 %. Every hz archive was unpacked and compared with
the model bit for bit. gzip was measured in this run; the zstd and xz
rows are from the earlier measurement of the same files
(`results/weights.json`), since `xz -9e` takes three to fifteen minutes
a model.

## Results

The row `tar.zst -3 (the baseline)` is the pipeline hZ replaces. The
tables are regenerated with `python3 benchmark/report.py --into-readme`;
never edit them by hand.

![The full matrix: every corpus, every packer and its algorithm](report/img/full-matrix.png)

*Every corpus and six language models against every packer. A cell is how much smaller the archive is than the raw data: 100 MB packed to 10 MB reads −90 %. Every number regenerates from `results/*.json`.*

<!-- TABELLER -->

### Source code — 65.8 MiB in 6 916 files

| packer | size MiB | ratio | vs baseline | pack | unpack | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (uncompressed) | 72.12 | 0.91× | +456.2 % | 1 s | 0 s | yes |
| tar.gz -6 | 14.85 | 4.43× | +14.5 % | 3 s | 0 s | yes |
| tar.gz -9 (pigz) | 14.69 | 4.48× | +13.3 % | 0 s | 0 s | yes |
| tar.bz2 -9 | 11.39 | 5.78× | −12.2 % | 8 s | 3 s | yes |
| tar.zst -3 (the baseline) | 12.97 | 5.08× | +0.0 % | **0 s** | 0 s | yes |
| tar.zst -19 --long | 9.57 | 6.88× | −26.2 % | 32 s | 0 s | yes |
| tar.zst -22 --ultra | 9.46 | 6.96× | −27.0 % | 60 s | 0 s | yes |
| tar.xz -9e | 9.22 | 7.14× | −28.9 % | 48 s | 1 s | yes |
| 7z -mx=9 | 9.22 | 7.14× | −28.9 % | 23 s | 1 s | yes |
| **hz fast** | 12.75 | 5.17× | −1.7 % | 1 s | 1 s | yes |
| **hz, tricks off** | 9.19 | 7.17× | −29.1 % | 47 s | 1 s | yes |
| **hz normal** | 9.28 | 7.09× | −28.4 % | 8 s | 5 s | yes |
| **hz smal** | **7.18** | 9.17× | −44.6 % | 51 s | 48 s | yes |

### Images (PNG) — 435.7 MiB in 4 634 files

| packer | size MiB | ratio | vs baseline | pack | unpack | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (uncompressed) | 443.07 | 0.98× | +20.7 % | 3 s | 0 s | yes |
| tar.gz -6 | 406.27 | 1.07× | +10.7 % | 20 s | 3 s | yes |
| tar.gz -9 (pigz) | 406.50 | 1.07× | +10.8 % | 2 s | 3 s | yes |
| tar.bz2 -9 | 390.42 | 1.12× | +6.4 % | 67 s | 44 s | yes |
| tar.zst -3 (the baseline) | 366.99 | 1.19× | +0.0 % | **0 s** | 0 s | yes |
| tar.zst -19 --long | 256.86 | 1.70× | −30.0 % | 38 s | 1 s | yes |
| tar.zst -22 --ultra | 249.82 | 1.74× | −31.9 % | 144 s | 1 s | yes |
| tar.xz -9e | 272.44 | 1.60× | −25.8 % | 113 s | 5 s | yes |
| 7z -mx=9 | 249.01 | 1.75× | −32.1 % | 31 s | 6 s | yes |
| **hz fast** | 283.61 | 1.54× | −22.7 % | 2 s | 1 s | yes |
| **hz, tricks off** | 261.00 | 1.67× | −28.9 % | 42 s | 1 s | yes |
| **hz normal** | 223.19 | 1.95× | −39.2 % | 121 s | 11 s | yes |
| **hz smal** | **214.67** | 2.03× | −41.5 % | 266 s | 11 s | yes |

### Photos (JPEG) — 25.1 MiB in 517 files

| packer | size MiB | ratio | vs baseline | pack | unpack | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (uncompressed) | 25.52 | 0.98× | +1.9 % | 0 s | 0 s | yes |
| tar.gz -6 | 25.04 | 1.00× | +0.0 % | 1 s | 0 s | yes |
| tar.gz -9 (pigz) | 25.04 | 1.00× | +0.0 % | 0 s | 0 s | yes |
| tar.bz2 -9 | 25.08 | 1.00× | +0.2 % | 4 s | 2 s | yes |
| tar.zst -3 (the baseline) | 25.03 | 1.00× | +0.0 % | **0 s** | 0 s | yes |
| tar.zst -19 --long | 24.92 | 1.01× | −0.5 % | 10 s | 0 s | yes |
| tar.zst -22 --ultra | 24.91 | 1.01× | −0.5 % | 7 s | 0 s | yes |
| tar.xz -9e | 25.01 | 1.00× | −0.1 % | 12 s | 1 s | yes |
| 7z -mx=9 | 24.95 | 1.01× | −0.3 % | 3 s | 0 s | yes |
| **hz fast** | 25.10 | 1.00× | +0.3 % | 0 s | 0 s | yes |
| **hz, tricks off** | 25.06 | 1.00× | +0.1 % | 3 s | 0 s | yes |
| **hz normal** | 22.36 | 1.12× | −10.7 % | 3 s | 1 s | yes |
| **hz smal** | **22.35** | 1.12× | −10.7 % | 4 s | 2 s | yes |

### Images (GIF) — 13.1 MiB in 12 files

| packer | size MiB | ratio | vs baseline | pack | unpack | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (uncompressed) | 13.10 | 1.00× | +0.1 % | **0 s** | 0 s | yes |
| tar.gz -6 | 13.05 | 1.00× | −0.2 % | 1 s | 0 s | yes |
| tar.gz -9 (pigz) | 13.05 | 1.00× | −0.2 % | 0 s | 0 s | yes |
| tar.bz2 -9 | 13.13 | 1.00× | +0.4 % | 2 s | 1 s | yes |
| tar.zst -3 (the baseline) | 13.08 | 1.00× | +0.0 % | 0 s | 0 s | yes |
| tar.zst -19 --long | 3.55 | 3.69× | −72.9 % | 1 s | 0 s | yes |
| tar.zst -22 --ultra | **3.55** | 3.69× | −72.9 % | 1 s | 0 s | yes |
| tar.xz -9e | 3.55 | 3.68× | −72.9 % | 3 s | 0 s | yes |
| 7z -mx=9 | 3.55 | 3.68× | −72.9 % | 1 s | 0 s | yes |
| **hz fast** | 3.55 | 3.68× | −72.9 % | 0 s | 0 s | yes |
| **hz, tricks off** | 3.55 | 3.68× | −72.9 % | 1 s | 0 s | yes |
| **hz normal** | 3.55 | 3.68× | −72.9 % | 1 s | 0 s | yes |
| **hz smal** | 3.55 | 3.68× | −72.9 % | 1 s | 0 s | yes |

### Film (h264/VP9) — 529.2 MiB in 72 files

| packer | size MiB | ratio | vs baseline | pack | unpack | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (uncompressed) | 529.24 | 1.00× | +1.6 % | 1 s | 0 s | yes |
| tar.gz -6 | 519.10 | 1.02× | −0.3 % | 22 s | 2 s | yes |
| tar.gz -9 (pigz) | 519.26 | 1.02× | −0.3 % | 2 s | 2 s | yes |
| tar.bz2 -9 | 522.14 | 1.01× | +0.3 % | 77 s | 51 s | yes |
| tar.zst -3 (the baseline) | 520.65 | 1.02× | +0.0 % | **0 s** | 0 s | yes |
| tar.zst -19 --long | 513.60 | 1.03× | −1.4 % | 54 s | 0 s | yes |
| tar.zst -22 --ultra | **513.57** | 1.03× | −1.4 % | 253 s | 0 s | yes |
| tar.xz -9e | 518.87 | 1.02× | −0.3 % | 149 s | 5 s | yes |
| 7z -mx=9 | 514.51 | 1.03× | −1.2 % | 37 s | 4 s | yes |
| **hz fast** | 524.12 | 1.01× | +0.7 % | 3 s | 2 s | yes |
| **hz, tricks off** | 513.61 | 1.03× | −1.4 % | 56 s | 2 s | yes |
| **hz normal** | 513.62 | 1.03× | −1.4 % | 57 s | 1 s | yes |
| **hz smal** | 513.62 | 1.03× | −1.4 % | 67 s | 3 s | yes |

### Archives (zip/tar.gz) — 1 242.7 MiB in 47 files

| packer | size MiB | ratio | vs baseline | pack | unpack | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (uncompressed) | 1,242.74 | 1.00× | +1.5 % | 1 s | 1 s | yes |
| tar.gz -6 | 1,223.94 | 1.02× | −0.1 % | 58 s | 6 s | yes |
| tar.gz -9 (pigz) | 1,224.38 | 1.01× | −0.0 % | 3 s | 5 s | yes |
| tar.bz2 -9 | 1,219.81 | 1.02× | −0.4 % | 190 s | 126 s | yes |
| tar.zst -3 (the baseline) | 1,224.58 | 1.01× | +0.0 % | **1 s** | 1 s | yes |
| tar.zst -19 --long | 1,120.47 | 1.11× | −8.5 % | 95 s | 1 s | yes |
| tar.zst -22 --ultra | 1,086.81 | 1.14× | −11.3 % | 365 s | 3 s | yes |
| tar.xz -9e | 1,112.55 | 1.12× | −9.1 % | 261 s | 8 s | yes |
| 7z -mx=9 | 1,084.51 | 1.15× | −11.4 % | 57 s | 12 s | yes |
| **hz fast** | 1,179.92 | 1.05× | −3.6 % | 8 s | 6 s | yes |
| **hz, tricks off** | 1,225.33 | 1.01× | +0.1 % | 10 s | 6 s | yes |
| **hz normal** | 1,082.83 | 1.15× | −11.6 % | 107 s | 50 s | yes |
| **hz smal** | **1,082.45** | 1.15× | −11.6 % | 1197 s | 48 s | yes |

### Log files — 1 039.6 MiB in 36 files

| packer | size MiB | ratio | vs baseline | pack | unpack | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (uncompressed) | 1,039.59 | 1.00× | +1,057.8 % | 1 s | 1 s | yes |
| tar.gz -6 | 99.22 | 10.48× | +10.5 % | 15 s | 2 s | yes |
| tar.gz -9 (pigz) | 89.54 | 11.61× | −0.3 % | 3 s | 2 s | yes |
| tar.bz2 -9 | 62.33 | 16.68× | −30.6 % | 123 s | 22 s | yes |
| tar.zst -3 (the baseline) | 89.79 | 11.58× | +0.0 % | **1 s** | 2 s | yes |
| tar.zst -19 --long | 50.62 | 20.54× | −43.6 % | 212 s | 1 s | yes |
| tar.zst -22 --ultra | 50.57 | 20.56× | −43.7 % | 3809 s | 2 s | yes |
| tar.xz -9e | 40.75 | 25.51× | −54.6 % | 1322 s | 2 s | yes |
| 7z -mx=9 | 54.39 | 19.11× | −39.4 % | 115 s | 2 s | yes |
| **hz fast** | 89.79 | 11.58× | +0.0 % | 8 s | 7 s | yes |
| **hz, tricks off** | 40.66 | 25.57× | −54.7 % | 7400 s | 12 s | yes |
| **hz normal** | 41.50 | 25.05× | −53.8 % | 122 s | 7 s | yes |
| **hz smal** | **16.01** | 64.92× | −82.2 % | 659 s | 648 s | yes |

### Mixed project tree (symbios-3d) — 1 814.4 MiB in 15 139 files

| packer | size MiB | ratio | vs baseline | pack | unpack | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (uncompressed) | 1,804.14 | 1.01× | +298.4 % | 7 s | 2 s | yes |
| tar.gz -6 | 494.04 | 3.67× | +9.1 % | 99 s | 10 s | yes |
| tar.gz -9 (pigz) | 489.62 | 3.71× | +8.1 % | 19 s | 9 s | yes |
| tar.bz2 -9 | 442.88 | 4.10× | −2.2 % | 208 s | 82 s | yes |
| tar.zst -3 (the baseline) | 452.83 | 4.01× | +0.0 % | **2 s** | 3 s | yes |
| tar.zst -19 --long | 319.30 | 5.68× | −29.5 % | 149 s | 4 s | yes |
| tar.zst -22 --ultra | 301.21 | 6.02× | −33.5 % | 623 s | 4 s | yes |
| tar.xz -9e | 297.54 | 6.10× | −34.3 % | 289 s | 5 s | yes |
| **hz fast** | 407.37 | 4.45× | −10.0 % | 14 s | 4 s | yes |
| **hz normal** | 282.25 | 6.43× | −37.7 % | 315 s | 8 s | yes |
| **hz smal** | **279.10** | 6.50× | −38.4 % | 325 s | 207 s | yes |

### Silesia (standard corpus) — 202.1 MiB in 12 files

| packer | size MiB | ratio | vs baseline | pack | unpack | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (uncompressed) | 202.14 | 1.00× | +220.1 % | **0 s** | 0 s | yes |
| tar.gz -6 | 65.06 | 3.11× | +3.0 % | 12 s | 1 s | yes |
| tar.gz -9 (pigz) | 64.52 | 3.13× | +2.2 % | 2 s | 1 s | yes |
| tar.bz2 -9 | 52.04 | 3.88× | −17.6 % | 24 s | 10 s | yes |
| tar.zst -3 (the baseline) | 63.15 | 3.20× | +0.0 % | 0 s | 0 s | yes |
| tar.zst -19 --long | 50.17 | 4.03× | −20.6 % | 62 s | 0 s | yes |
| tar.zst -22 --ultra | 49.82 | 4.06× | −21.1 % | 175 s | 0 s | yes |
| tar.xz -9e | 46.17 | 4.38× | −26.9 % | 154 s | 3 s | yes |
| 7z -mx=9 | 46.43 | 4.35× | −26.5 % | 78 s | 3 s | yes |
| **hz fast** | 63.17 | 3.20× | +0.0 % | 1 s | 1 s | yes |
| **hz, tricks off** | 46.14 | 4.38× | −26.9 % | 93 s | 3 s | yes |
| **hz normal** | 46.39 | 4.36× | −26.5 % | 13 s | 2 s | yes |
| **hz smal** | **38.21** | 5.29× | −39.5 % | 101 s | 98 s | yes |

### enwik8 (standard corpus) — 95.4 MiB in 1 files

| packer | size MiB | ratio | vs baseline | pack | unpack | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (uncompressed) | 95.37 | 1.00× | +182.1 % | **0 s** | 0 s | yes |
| tar.gz -6 | 34.83 | 2.74× | +3.0 % | 7 s | 1 s | yes |
| tar.gz -9 (pigz) | 34.80 | 2.74× | +2.9 % | 1 s | 1 s | yes |
| tar.bz2 -9 | 27.66 | 3.45× | −18.2 % | 11 s | 6 s | yes |
| tar.zst -3 (the baseline) | 33.80 | 2.82× | +0.0 % | **0 s** | 0 s | yes |
| tar.zst -19 --long | 25.17 | 3.79× | −25.5 % | 61 s | 0 s | yes |
| tar.zst -22 --ultra | 24.10 | 3.96× | −28.7 % | 117 s | 0 s | yes |
| tar.xz -9e | 23.68 | 4.03× | −29.9 % | 118 s | 1 s | yes |
| 7z -mx=9 | 23.65 | 4.03× | −30.0 % | 83 s | 1 s | yes |
| **hz fast** | 33.80 | 2.82× | +0.0 % | 1 s | 1 s | yes |
| **hz, tricks off** | 23.59 | 4.04× | −30.2 % | 124 s | 2 s | yes |
| **hz normal** | 23.88 | 3.99× | −29.4 % | 11 s | 2 s | yes |
| **hz smal** | **20.51** | 4.65× | −39.3 % | 104 s | 55 s | yes |

<!-- SLUT TABELLER -->

### Smaller AND faster: six of nine corpora

Harder than either column alone: does hZ beat the **same** opponent on
both axes at once? (`python3 experiment/dominance.py`; hz 2.4 `normal`
on all nine and `smal` on source code and Silesia measured 2026-12-23,
the other hz rows 2026-12-21, the established packers' rows 2026-12-18
on the same corpora.)

```
corpus     best established                 bytes    sec | hz               bytes    sec | outcome
kod        tar.xz -9e                   9 672 348     48 | liten        7 529 283     51 | smaller, but slower (-22.16 % size, +6 % time)
png        tar.zst -22 --ultra        261 952 621    144 | normal     234 028 534    121 | DOMINATES (-10.66 % size, -16 % time)
foto       tar.zst -22 --ultra         26 122 192      7 | liten       23 437 604      4 | DOMINATES (-10.28 % size, -41 % time)
gif        tar.zst -22 --ultra          3 719 184      1 | snabb        3 719 843      0 | faster, but larger (+0.02 % size, -96 % time)
film       tar.zst -22 --ultra        538 519 656    253 | normal     538 572 362     57 | faster, but larger (+0.01 % size, -77 % time)
arkiv      tar.zst -22 --ultra      1 139 605 520    365 | normal   1 135 433 683    107 | DOMINATES (-0.37 % size, -71 % time)
logg       tar.xz -9e                  42 728 236   1322 | liten       16 790 577    659 | DOMINATES (-60.70 % size, -50 % time)
silesia    tar.xz -9e                  48 408 228    154 | liten       40 068 122    101 | DOMINATES (-17.23 % size, -35 % time)
enwik8     tar.xz -9e                  24 832 100    118 | liten       21 508 503    104 | DOMINATES (-13.38 % size, -12 % time)

dominates on 6 of 9 corpora
```

Six, as in 2.1, but not the same six. The archive corpus is new: the
whole-block xz pass that `normal` got in 2.4 puts it under `zstd -22` in
a third of the time. Source code went the other way. There `normal`
used to edge out `xz -9e` by 0.50 % in the same 47 seconds; with the
fast encoder it is 0.66 % *larger* and done in 8 seconds, and `smal` is
22 % smaller but 7 % slower — nothing beats xz on both axes at once,
and either mode beats it by a wide margin on one. Silesia is the same
story with a better end: `normal` 0.48 % over xz in 13 s instead of
154, and `smal` 17 % under in two thirds of the time.

**With 7-Zip in the field the count is three of nine**
(`python3 experiment/dominance.py --with-7z`): photos, logs and
Silesia. 7-Zip makes the smallest established archive on source code,
PNG, archives and enwik8, and makes it 1.4 to 6 times faster than the
tool it replaces there, because its LZMA2 runs on more than one core.
hZ still has the smaller archive on all four (22 %, 14 %, 0.2 % and
13 % in `smal`) but not in less time. The other way round, 7-Zip is
never both smaller and faster than an hZ mode on any corpus: `normal`
is within 1 % of it on source code and enwik8 in a third and an eighth
of its time, and smaller and six times faster on Silesia.

gif and film have next to nothing to win: both are already
entropy-coded (0.02 % and 0.01 % from the best). The 8 MiB shards still
cost the log corpus 7.5 % in `smal` (16 790 577 bytes against
15 615 228), 2.1's worst trade and still open.

### And then reality

On the live archive this project was started for — 2.9 GB that is mostly
TikTok film — the total win is −0.09 %. Film is already compressed, and no
archiver changes that. The code and images inside it (25 of 2 900 MB) do
gain −3.8 %. Know what your data is before you swap your pipeline.

---

## How fast can it get? The floor is not the codec

`hz fast` already beats zip soundly — 29.5 % smaller and 3× faster than
`zip -6` on the code corpus — but making it faster *by compressing worse*
buys nothing: with compression disabled entirely (`--codec ra`) the mode
takes 660 of its 740 ms. The codec is eleven percent of the time; the rest
is five sweeps over the data (read, hash, read again, copy into the block,
write), and thread scaling flattens at 1.9× on 24 threads because the work
is memory-bound. A genuinely faster mode means fewer sweeps — hash during
the pack read, stream blocks through the codec — not a weaker codec.
Details and measurements: report §8 and `results/speed-floor.json`.

### One core, and all of them

![One core against as many as the algorithm allows](report/img/thread-scaling.png)

*Pack time at one thread and at twenty-four, measured per corpus
(`python3 benchmark/threads.py <corpus>`).*

Measuring both ends turned up something that reframes every time column
above: **at these settings the heavy established packers cannot use a
second core.** `xz -9e` codes 192 MiB blocks, so a smaller corpus is one
block and one thread however many are requested — 1.00× on source code,
1.06× on Silesia. `zstd -22 --ultra` is the same story through its 2 GiB
window; `zstd -19` splits only once the corpus passes 128 MiB. gzip, bzip2
and brotli have no parallel mode at all, and `pigz` — the parallel deflate
— is the only tool here that uses the machine, at 14–15×.

hZ gains 1.5–3.6× in `fast` and up to 4.3× in `smal`, the latter from the
hzcm-p shards. Archive size moves by at most 0.24 % between one thread and
twenty-four, so none of it is bought with ratio.

Two notes for anyone reproducing this. `-j` changes **the archive, not only
the time**: the job count sizes the xz dictionary budget and the hzcm-p
shard count, and the default is `min(24, cores)` for both packing and
unpacking. And the machine matters — these numbers are from an AMD Ryzen
AI 9 HX 470, 24 logical / 12 physical cores pinned at 2.0 GHz by the
powersave governor, 28 GiB RAM, NVMe. A boosting CPU would flatter the
single-thread column.

---

## The GPU mode: built, measured, and not worth it

The question was whether a GPU mode makes packing faster. The answer is
**no on this machine** — measured at four levels rather than argued
(`src/hzgpu.c` is a real Vulkan compute host with three kernels and its
own codec, `hzlz`):

1. **The ceiling.** The GPU is integrated and shares the memory bus:
   34 881 MiB/s for the GPU against 31 349 for 24 CPU threads — 1.11×.
   And the expensive lesson: a CPU reading the GPU's write-combined memory
   runs **67× slower**; buffers the CPU reads back must be HOST_CACHED.
2. **The kernels.** blake2b hashing: the GPU loses. LZ77 matching: the GPU
   wins 2.1–2.7×, with zero deviations over 16.8 million positions — the
   only broadly parallel part of a packer.
3. **The codec.** hzlz with the GPU matcher and with the CPU matcher take
   the same time: the parallel half is a quarter of the codec, and entropy
   coding is serial by construction. Amdahl wins. `zstd -6` gives a better
   ratio in an eighth of the time.
4. **The archive.** Mode `gpu` lets hzlz compete for every block; the
   probe — hZ's own mechanism for not assuming — rejects it by itself.

The code stays in the repo as a measurement instrument. Unpacking hzlz is
pure CPU: an archive must never be hostage to a graphics driver.

---

## Portable: macOS and Windows

The Linux binary is the optimized implementation. For everywhere else
there is **`portable/hzpy.py`** — pure standard-library Python (3.8+), no
build, no dependencies:

```bash
python3 portable/hzpy.py pack   mytree mytree.hz
python3 portable/hzpy.py unpack mytree.hz out/
python3 portable/hzpy.py list   mytree.hz
python3 portable/hzpy.py test   mytree.hz

python3 portable/hzpy.py cf mytree.hz mytree        # tar's way, as in hz
python3 portable/hzpy.py xf mytree.hz -C out/ [MEMBER...]
python3 portable/hzpy.py tf mytree.hz               # - is a pipe here too
```

It reads archives with several members and picks members out, as hz
does; it writes one directory or one file per archive.

**Use 2.3.2 or later on archives you did not make yourself — this tool
and the Linux binary both.** Before 2.3.2 the portable tool checked no
names at all, and the Linux binary could be led outside the target two
ways: a file under `./link/`, where the same archive creates `link`, and
a link and a file of one name. Since 2.3.2 both take a name in one
spelling only (no empty, `.` or `..` component, nothing absolute), take
it once, refuse a root outside the target and a path through a link the
archive itself creates — before anything is written. A file that is
already there is removed before it is written, so an existing link or
hard link is not written through. What is *not* guarded: a directory in
the target that is already a link to somewhere else is followed, as tar
follows it.

It writes ordinary hZ v3 archives restricted to the codecs
{ra, xz9e, xz9e-j0} with no transforms — the Linux hZ unpacks them bit
for bit, and vice versa for archives made with **`hz pack --portable`**.
Other hZ archives are read as far as their codecs allow: xz and raw
blocks always, zstd blocks if the optional `zstandard` package is
installed, and hzcm/hzlz blocks or transformed objects are refused with a
message that says what to do — never with wrong data. It is deliberately
slow and slightly larger: that is the price of running everywhere, and the
measured trade is stated rather than hidden. Windows cannot always create
symlinks; those are skipped with a warning and exit status 2.

---

## Windows: hz.exe

The same C++ program, built for 64-bit Windows: one `hz.exe`, statically
linked, with zstd, liblzma and zlib inside. It is cross-compiled on Linux
with [zig](https://ziglang.org) as the compiler - no Windows machine and
no SDK:

```bash
packaging/windows/build-deps.sh       # once: zlib 1.3.1, zstd 1.5.7, xz 5.8.5
make windows                          # -> dist/hz-windows-x64/hz.exe
bash tests/windows.sh                 # runs it under Wine against the Linux hz
```

`build-deps.sh` fetches the three release tags from their own
repositories into `~/.cache/hz-opt/win/deps` (or the directory it is
given, which `make windows WINDEPS=DIR` then takes) and compiles their C
files directly; nothing of theirs is run. zlib is held at the version the
Linux distributions ship, because the PNG transform is a recipe for
zlib's deflate and an image packed on one system must be rebuilt on the
other.

Archives are the same bytes in the same format: what one system packs
the other unpacks, in every mode, and the three command lines are the
ones above. All that knows which system it is on is `src/cpp/os.hpp` and
its two implementations. What is different on Windows:

- **Paths.** `\` in an argument is read as `/`. Inside an archive names
  are UTF-8 with `/`, as everywhere; Windows is spoken to in UTF-16, so
  names outside the code page survive, and paths longer than 260
  characters work.
- **Names an archive may not have.** Beyond what Linux refuses, an unpack
  on Windows refuses a name with `\` or `:` in it, one ending in a dot or
  a space, a device (`CON`, `NUL`, `COM1` ..., with or without an
  extension), two names that differ only in case, and - where the archive
  creates links - anything that could be a short name (`LONGNA~1`). Each
  is a way to write outside the target that only Windows has.
  `HZ_WIN_NAMES=1 hz -t archive.hz` applies the same rules on Linux, to
  check an archive before sending it to someone on Windows.
- **Permissions** are not kept: directories are packed as 755 and files
  as 644, and unpacking sets none. Times are kept, to 100 ns.
- **Symbolic links** in a tree are packed as links. Unpacking creates
  them where the account may (administrator, or developer mode);
  otherwise they are left out and counted in a warning - never replaced
  by a copy of what they point at. Junctions are not followed and not
  stored.
- **Not built:** the GPU mode (`--mode gpu`, codec hzlz) and the
  standalone `hzcm` and `hzjpg` programs; both codecs are inside `hz.exe`,
  which starts itself as its workers the way the Linux binary does.

What has been tested is `hz.exe` under Wine 10 (`tests/windows.sh`, 27
checks): both directions in all four modes, the three surfaces, pipes,
names that are not ASCII, and twenty hostile archives. What Wine cannot
show has not been tested: creating and reading links on NTFS, junctions,
a real console, and a file system that itself folds case.

---

## How it is built

**One C++17 binary** (`src/cpp/`, ~430 kB): hzcm and hzjpg are linked in
and executed as worker processes via `/proc/self/exe`; zstd, xz and zlib
are called as in-process libraries. `normal` is the default mode since
2.3 (it was `smal`, Swedish alias `liten`, before).

```
src/cpp/main.cpp       command line and worker dispatch
src/cpp/cli.cpp        the gzip surface
src/cpp/archive.cpp    blocks, register (v1/v2/v3), pack/unpack
src/cpp/codec.cpp      zstd/xz/DaVinci/hzcm/hzlz + the probe
src/cpp/transform.cpp  PNG recipes and the JPEG worker calls
src/cpp/tree.cpp       classification and the tree walk
src/cpp/worker.cpp     fork/exec workers (the three traps are commented)
src/cpp/os.hpp         what hz asks of the system: os_posix.cpp, os_win.cpp
src/cpp/names.cpp      the names Windows may not be handed on unpack
src/hzcm.c             the first context mixer (also a standalone binary)
src/davinci/           DaVinci, vendored from its own repository
src/argus/             Argus, vendored from its own repository
src/hzjpg.c            the JPEG recoder (also a standalone binary)
src/hzgpu.c            the Vulkan measurement instrument
portable/hzpy.py       the stdlib-Python portable implementation
src/hz.py             RETIRED Python implementation, kept verbatim as the
                       v1 format reference (deliberately untranslated)
```

**Language note.** The source, CLI, Makefile, man pages and the main test
and experiment entry points are English (translated 2026-11-19); Swedish
CLI names remain as permanent aliases. The older measurement scripts
(prova-allt.sh, benchmark/, aterskapning, protokoll, bygg-korpus and a few
one-off experiments) carry an English header and keep their Swedish inline
comments for now — they are verified by their own runs and are translated
as each is next touched, rather than wholesale, which would risk silent
drift in verified measurement code.
Three kinds of Swedish survive on purpose: **archive format strings**
(block classes like `binar`/`opak`/`jpeg-kropp`, codec names — millions of
archived bytes contain them), **top-level directory and corpus names**
(`corpus/kod`, `report/`, `tests/flaws.sh` … are referenced by published
reports, PDFs and links; renaming them would break every published
reproduction command), and the **retired `src/hz.py`**. The report lives
in `report/`.

**Three faults the port exposed** (general enough to be worth repeating):
a malloc
between fork and exec in a threaded process can deadlock forever; pipes
inherited across parallel workers suppress EOF; and a build rule that
tracks one header links object files that disagree about a struct's
layout. All three are documented at the place in the code where they
happened.

**The three flaws from the external review** (Ted Lyngmo, 2026-11-18):
PNG recipes were not portable across deflate engines — and hid a
silent-corruption path for streams of the right length but wrong bytes;
write
failures could cost data because no write was checked while the gzip
surface deletes originals; an unreadable file crashed the process with a
core dump. All three fixed, all three regression-tested in
`tests/flaws.sh`, all three documented in report §6. They shared a cause
worth stating: hZ's own self-check packs and unpacks on the same machine,
in a successful flow, with readable files and free disk — all three lived
outside that boundary.

---

## What does not work

* **Progressive JPEG** is stored raw (hzjpg covers baseline sequential).
* **PNG from unknown deflate engines** (zlib-ng, libdeflate, Chrome) is
  stored raw at pack time; at unpack time a foreign-engine archive is
  rescued by parameter search or refused — never corrupted.
* **rANS was tried and removed.** An order-0 interleaved rANS coder
  (Duda's ANS, Giesen's rans_byte construction) was implemented,
  measured and deleted the same day: 63.7 % vs zstd -3's 35.4 % on
  enwik8 — a pure entropy stage cannot beat match finding, and zstd's
  FSE is already ANS. The code lives in git history; the measurement is
  the answer.
* **The context mixer is slow** — DaVinci ~0.3 MB/s per stream, hzcm ~1 —
  and only mode `smal` uses it.
  A block larger than one shard is coded as `hzcm-p`, `davinci-p` or
  `argus-p` — independent shards of 8 to 32 MiB in parallel (32 MiB before 2.1,
  which cut enwik8 from 129/132 s pack/unpack to 49/43 s for +1.9 %).
  `--codec hzcm` still forces the single-stream minimum. The shard curve
  is in `src/cpp/codec.hpp`.
* **Memory scales with the whole tree** (~1.4× raw data), and the xz
  dictionary budget depends on free memory at start — measure on an
  unloaded machine. Report §8 holds the full ranked list of fourteen
  limitations, each with its measurement.
* **No encryption, no redundancy, no streaming stdin.**

---

## The test suite

The tests of release 2.4 in one place — the suite, the Windows build
under Wine, `normal` before and after the fast xz encoder, thirteen
language models and five files of training data in all four modes:
[report/hz-2.4-tests.md](report/hz-2.4-tests.md)
([PDF](report/hz-2.4-tests.pdf)). The report for 2.1, with a 42 GB model
against zstd and xz:
[report/hz-2.1-tests.md](report/hz-2.1-tests.md)
([PDF](report/hz-2.1-tests.pdf)).

```bash
make test                             # roundtrip on corpus/kod + every JPEG
bash tests/test-all.sh                # 134 checks: symlinks, åäö, newlines
                                      #   in names, 1985/2031 timestamps, modes
python3 tests/random-trees.py 400     # randomized trees, full roundtrip,
                                      #   failures print their seed
bash tests/flaws.sh                   # the three review flaws as regressions
bash tests/windows.sh                 # hz.exe under Wine against the Linux hz
bash experiment/kernel-test.sh        # the Linux kernel from kernel.org,
                                      #   md5 manifests before and after
bash experiment/corpora.sh            # zlib-ng/corpora: eight third-party
                                      #   corpora (part of every full test run)
bash experiment/ablation.sh kod xz9e  # one trick at a time
python3 experiment/dominance.py       # both axes against the best opponent
```

The suite found real faults at every stage — a directory symlink that
vanished silently, directory mtimes never restored, the struct-layout
build fault, the three review flaws. That is what it is for.

## Author

The idea and direction: **Hugo Wikström** — <hugo.wikstrom@gmail.com>,
also on Facebook. Every design decision in hZ is measured rather than
guessed; the per-technique prior art is named in
[report/broad-evaluation.md](report/broad-evaluation.md).

## License

GPL-2.0-only — the kernel's license. See `LICENSE`, the per-file SPDX
identifiers, and `PACKAGING.md` for what a distribution package ships.

`src/fl2` is Fast LZMA2 by Conor McCarthy, dual-licensed BSD and GPLv2
and taken here under GPLv2; its notices are in that directory. The
Windows binary also links zstd (BSD), zlib (zlib licence) and liblzma
(0BSD) statically, and its package carries their notices.
