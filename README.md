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
corpora** — source code −0.50 % and 3 % faster than `xz -9e`, PNG −10.2 %
and 10 % faster than `zstd -22`, logs −60.7 % and 50 % faster than
`xz -9e` — and never meaningfully larger on the other three. The full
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
**small**. Exit status is gzip's: 0 success, 1 error, 2 warning.

hZ's own flags: `-j/--jobs=N`, `--mode=`, `--codec=`, `--no-dedup`,
`--no-transform`, `--block-cap=MiB`, `--portable`, and the ablation flags
`--no-sort` and `--no-classing`.

**One deliberate deviation.** gzip says `is a directory -- ignored` for a
directory. A directory is exactly what hZ is for, so a directory operand
is packed into **one** archive of the whole tree — with deduplication and
sorting between the files, which is most of the win. The source tree is
**always** left in place; `-r` instead does gzip's literal thing, one file
at a time.

**The subcommands** do the same work with explicit targets:

```
hz pack   <dir> <archive.hz> [--mode fast|normal|small] [--codec ...] [-j N]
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

Whole archives in the default mode, no `--codec`, every one unpacked and
compared against the source tree, and the old archives read back by the new
binary. On the standard corpora the codec measures 1.481 bits/byte on
Silesia (39 243 502 B, 20.8 % under `brotli -q 11`) against hzcm's 1.677,
and 1.587 on enwik8 (19 842 422 B) against 1.713.

The pack time is the honest cost: roughly 3.7× for 8–12 % of the bytes. Mode
`small` exists to be smallest and already pays for whole extra compressions
to settle questions, so that is in character — but it is the reason mode
`normal` does not touch this codec, and the reason the single-stream path is
only taken below 64 MiB.

The price is ~0.3 MB/s per stream against hzcm's ~1, which is why only mode
`small` uses it, only on blocks where it wins the probe, and in parallel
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
and how the work is spread. Mode `small`, 2.1 against 2.2 in turn on one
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
`small` took 728 s and 317 s with 2.0 and 654 s and 327 s with 2.1. The three rungs
of the ladder (hzcm, DaVinci, Argus) are also asked at the same time in
the probe instead of one after another; the decisions are the same.

Mode `small`, no other option, the 2.0 binary against 2.1 on a quiet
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
2.1. The result tables further down carry mode `small` as 2.1 measured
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
| `fast` | zstd −3, no transforms | matches a plain `tar \| zstd -3` script (`-1`) |
| `normal` | transforms on; zstd −19 or covering-dictionary xz by probe; opaque blocks settled by the two-step rule | `-4` .. `-6` |
| `small` | plus DaVinci where it wins (in parallel 8 MiB shards, `davinci-p`, on blocks larger than one shard), LZMA with a covering dictionary as an extra candidate on opaque blocks, and a whole-block re-check when the probe's lead was thin | **default** |
| `gpu` | plus hzlz (GPU LZ77) in the probe | never — see the GPU section |
| `modell` | Model files (GGUF, safetensors, whisper ggml): the weight coder — static models per tensor and rANS, nothing else under it; a file of 256 MiB and up is streamed, never held in memory. Everything else (streamed from 1 GiB): the tensor container, 32 MiB chunks, each de-interleaved, rank-coded or split into columns by trial, then zstd −22. No context mixer, no xz | model weights and training data — packed once, unpacked on every load |

The difference between `normal` and `small` is time, not just codec
choice: `small` pays for entire extra compressions to settle questions
the sample cannot answer. That is why `normal` is the mode that wins on
**time** against the established tools, and `small` the one that wins on
**size**. `modell` is the one mode built around the *unpack* time; it has
its own section below.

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
4.1 s to unpack. It is not the smallest archive hz can make — `small` is,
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

## Results

The row `tar.zst -3 (the baseline)` is the pipeline hZ replaces. The
tables are regenerated with `python3 benchmark/report.py --into-readme`;
never edit them by hand.

![The full matrix: every corpus, every packer and its algorithm](report/img/full-matrix.png)

*All nine corpora against every packer; every number regenerates from `results/*.json`.*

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
| **hz fast** | 12.75 | 5.17× | −1.7 % | 1 s | 1 s | yes |
| **hz, tricks off** | 9.19 | 7.17× | −29.1 % | 47 s | 1 s | yes |
| **hz normal** | 9.18 | 7.17× | −29.2 % | 47 s | 5 s | yes |
| **hz small** | **7.18** | 9.17× | −44.6 % | 90 s | 68 s | yes |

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
| **hz fast** | 283.61 | 1.54× | −22.7 % | 2 s | 1 s | yes |
| **hz, tricks off** | 261.00 | 1.67× | −28.9 % | 42 s | 1 s | yes |
| **hz normal** | 224.34 | 1.94× | −38.9 % | 130 s | 8 s | yes |
| **hz small** | **214.67** | 2.03× | −41.5 % | 266 s | 11 s | yes |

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
| **hz fast** | 25.10 | 1.00× | +0.3 % | 0 s | 0 s | yes |
| **hz, tricks off** | 25.06 | 1.00× | +0.1 % | 3 s | 0 s | yes |
| **hz normal** | 22.36 | 1.12× | −10.7 % | 3 s | 1 s | yes |
| **hz small** | **22.35** | 1.12× | −10.7 % | 4 s | 2 s | yes |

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
| **hz fast** | 3.55 | 3.68× | −72.9 % | 0 s | 0 s | yes |
| **hz, tricks off** | 3.55 | 3.68× | −72.9 % | 1 s | 0 s | yes |
| **hz normal** | 3.55 | 3.68× | −72.9 % | 1 s | 0 s | yes |
| **hz small** | 3.55 | 3.68× | −72.9 % | 1 s | 0 s | yes |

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
| **hz fast** | 524.12 | 1.01× | +0.7 % | 3 s | 2 s | yes |
| **hz, tricks off** | 513.61 | 1.03× | −1.4 % | 56 s | 2 s | yes |
| **hz normal** | 513.62 | 1.03× | −1.4 % | 56 s | 2 s | yes |
| **hz small** | 513.62 | 1.03× | −1.4 % | 67 s | 3 s | yes |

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
| **hz fast** | 1,179.92 | 1.05× | −3.6 % | 8 s | 6 s | yes |
| **hz, tricks off** | 1,225.33 | 1.01× | +0.1 % | 10 s | 6 s | yes |
| **hz normal** | 1,162.43 | 1.07× | −5.1 % | 11 s | 6 s | yes |
| **hz small** | **1,082.45** | 1.15× | −11.6 % | 1197 s | 48 s | yes |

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
| **hz fast** | 89.79 | 11.58× | +0.0 % | 8 s | 7 s | yes |
| **hz, tricks off** | 40.66 | 25.57× | −54.7 % | 7400 s | 12 s | yes |
| **hz normal** | 40.66 | 25.57× | −54.7 % | 5684 s | 11 s | yes |
| **hz small** | **16.01** | 64.92× | −82.2 % | 659 s | 648 s | yes |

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
| **hz small** | **279.10** | 6.50× | −38.4 % | 325 s | 207 s | yes |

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
| **hz fast** | 63.17 | 3.20× | +0.0 % | 1 s | 1 s | yes |
| **hz, tricks off** | 46.14 | 4.38× | −26.9 % | 93 s | 3 s | yes |
| **hz normal** | 46.14 | 4.38× | −26.9 % | 92 s | 2 s | yes |
| **hz small** | **38.21** | 5.29× | −39.5 % | 164 s | 121 s | yes |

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
| **hz fast** | 33.80 | 2.82× | +0.0 % | 1 s | 1 s | yes |
| **hz, tricks off** | 23.59 | 4.04× | −30.2 % | 124 s | 2 s | yes |
| **hz normal** | 23.59 | 4.04× | −30.2 % | 126 s | 2 s | yes |
| **hz small** | **20.51** | 4.65× | −39.3 % | 104 s | 55 s | yes |

<!-- SLUT TABELLER -->

### Smaller AND faster: six of nine corpora

Harder than either column alone: does hZ beat the **same** opponent on
both axes at once? (`python3 experiment/dominance.py`, hz 2.1, measured
2026-12-21; the established packers' rows are from 2026-12-18 on the same
corpora.)

```
corpus     best established                 bytes    sec | hz               bytes    sec | outcome
kod        tar.xz -9e                   9 672 348     48 | normal       9 624 447     47 | DOMINATES (-0.50 % size, -3 % time)
png        tar.zst -22 --ultra        261 952 621    144 | normal     235 235 738    130 | DOMINATES (-10.20 % size, -10 % time)
foto       tar.zst -22 --ultra         26 122 192      7 | liten       23 437 604      4 | DOMINATES (-10.28 % size, -41 % time)
gif        tar.zst -22 --ultra          3 719 184      1 | snabb        3 719 843      0 | faster, but larger (+0.02 % size, -96 % time)
film       tar.zst -22 --ultra        538 519 656    253 | normal     538 572 362     56 | faster, but larger (+0.01 % size, -78 % time)
arkiv      tar.zst -22 --ultra      1 139 605 520    365 | liten    1 135 031 099   1197 | smaller, but slower (-0.40 % size, +228 % time)
logg       tar.xz -9e                  42 728 236   1322 | liten       16 790 577    659 | DOMINATES (-60.70 % size, -50 % time)
silesia    tar.xz -9e                  48 408 228    154 | normal      48 380 400     92 | DOMINATES (-0.06 % size, -40 % time)
enwik8     tar.xz -9e                  24 832 100    118 | liten       21 508 503    104 | DOMINATES (-13.38 % size, -12 % time)

dominates on 6 of 9 corpora
```

The three that do not dominate have next to nothing to win: gif and film
are already entropy-coded (0.02 % and 0.01 % from the best), and the
archive corpus gives up its last 0.40 % only to an extra LZMA pass that
takes three times `zstd -22`'s time. enwik8 came back in 2.1: one text
file fills one block, and the 8 MiB shards pack it in 104 s where 2.0
took 189 s and `xz -9e` takes 118 — for 4.2 % of size. The same shards
cost the log corpus 7.5 % (16 790 577 bytes against 15 615 228) and
bought it nothing, because its one block of 964 MiB already had more
shards than the memory gate lets run; it still dominates by a wide
margin, but that is 2.1's worst trade and the first thing to fix.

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

hZ gains 1.5–3.6× in `fast` and up to 4.3× in `small`, the latter from the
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
```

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

## How it is built

**One C++17 binary** (`src/cpp/`, ~430 kB): hzcm and hzjpg are linked in
and executed as worker processes via `/proc/self/exe`; zstd, xz and zlib
are called as in-process libraries. `small` (Swedish alias `liten`) is
the default mode.

```
src/cpp/main.cpp       command line and worker dispatch
src/cpp/cli.cpp        the gzip surface
src/cpp/archive.cpp    blocks, register (v1/v2/v3), pack/unpack
src/cpp/codec.cpp      zstd/xz/DaVinci/hzcm/hzlz + the probe
src/cpp/transform.cpp  PNG recipes and the JPEG worker calls
src/cpp/tree.cpp       classification and the tree walk
src/cpp/worker.cpp     fork/exec workers (the three traps are commented)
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
  and only mode `small` uses it.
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

The tests of release 2.1 in one place — the suite, thirteen model files,
a 42 GB model against zstd and xz, mode `small` before and after:
[report/hz-2.1-tests.md](report/hz-2.1-tests.md)
([PDF](report/hz-2.1-tests.pdf)).

```bash
make test                             # roundtrip on corpus/kod + every JPEG
bash tests/test-all.sh                # 104 checks: symlinks, åäö, newlines
                                      #   in names, 1985/2031 timestamps, modes
python3 tests/random-trees.py 400     # randomized trees, full roundtrip,
                                      #   failures print their seed
bash tests/flaws.sh                   # the three review flaws as regressions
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
