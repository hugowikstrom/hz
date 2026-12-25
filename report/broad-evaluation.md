# hz — broad evaluation

> **Renamed:** the tool was named **nvz** when these measurements were
> made and was renamed **hz** on 2026-11-19. Only the name changed — every
> hz reads every nvz archive bit for bit. The row keys in
> `results/*.json` keep the old name as frozen measurement ids. The codec tools were
> renamed nvcm→hzcm, nvjpg→hzjpg, nvgpu→hzgpu on 2026-11-20; the stream
> formats are unchanged.


**Empirical evaluation of a content-aware archiver: compression ratio,
wall-clock cost, and correctness across eight data types and two standard
corpora.**

*2026-11-16 · Ryzen AI 9 HX 470 (24 threads), 28 GiB RAM, NVMe ·
source code, measurement data, and this report: <https://github.com/hugowikstrom/hz> ·
every figure is generated from `results/*.json` and can be reproduced per appendix A ·
last revised 2026-12-24 for hz 2.4: `normal` measured again on all nine corpora, 7-Zip measured on the same corpora and added to the tables of section 3, dominance counted with and without it (3.9), section 4.12 added; before that 2026-12-22 for hz 2.3: four modes and a new default, section 4.11 added; before that for 2.1: mode `liten` measured again on all nine corpora, sections 4.7 to 4.10 added; the thread sweep of 3.10 and the analyses of section 4.1 to 4.6 are those of 2.0*

## Abstract

hz is an archiver that classifies its input and applies content-specific,
lossless transforms — deduplication, similarity ordering, PNG inflation with
recipe recovery, JPEG re-encoding to arithmetic code, and context-mixing
compression (hzcm, DaVinci and Argus) — before selecting a codec per block
by sampling. This
report evaluates hz against seven established compressors on eleven corpora
and tests two hypotheses:

- **H1 (compression):** content awareness yields measurably smaller archives
  than generic stream compression on data with exploitable structure,
  without degrading the result on data that lacks it.
- **H2 (correctness):** every archive reproduces the source tree bit-exactly
  — contents, permissions, timestamps, symbolic links — and a damaged
  archive is rejected rather than yielding incorrect data.

The results support both hypotheses, with one quantified deviation from H1.
In summary:

| observation | measured | reference |
|:--|--:|:--|
| log files, ratio | **64.9×** (16.01 of 1,039.6 MiB) | xz −9e: 25.5× |
| log files, vs. best classical | **−60.7 %** | vs. xz −9e |
| Silesia, hzcm (single thread) | **1.677 bits/byte** | xz −9e: 1.829 |
| enwik8, hzcm (single thread) | **1.713 bits/byte** | xz −9e: 1.986 |
| video, all compressors | within 1 % of raw size | expected: already coded |
| archives-of-archives, hz vs. zstd −22 | **−0.4 %** after remedy (+20.0 % before) | diagnosed and fixed, section 4.2 |
| restoration, 7 corpora | bit-exact, all entries | section 5 |
| damage tests, 5 damage classes | all rejected | section 5.2 |

The initially measured deviation from H1 (+20.0 % on the corpus of
already-compressed archives) was diagnosed as the codec probe's sample
selection, remedied during the evaluation, and re-measured to −0.1 %
against zstd −22. A complementary measurement against LZMA2 at full
strength (7-Zip, 512 MiB dictionary; section 3.6) moves the reference,
however: there hz trails by +2.3 % on that corpus, while its lead on
text actually grows. H1 thus stands with one known, quantified
counterexample — archives-of-archives against LZMA2-extreme — and none
elsewhere.

**With hz 2.4 (2026-12-24)** mode `normal` writes its LZMA2 on every
core and packs text six to forty-seven times faster than 2.3.2 did, for
0.5 to 2.1 % more bytes; and 7-Zip (`7z a -mx=9`) has been measured on
the nine corpora beside the tar pipeline's tools. It is the harder
opponent on time: hz is smaller *and* faster than the best of gzip,
bzip2, zstd and xz on six corpora of nine, and on three of nine when
7-Zip joins them (3.9). Against 7-Zip itself mode `normal` is at most
0.9 % larger (source code and enwik8, in a third and an eighth of the
time) and up to 24 % smaller (4.12).

## 1. Introduction

A conventional archiving pipeline (`tar | zstd`) treats the tree as an
unordered byte stream: the compressor sees neither file duplicates outside
its window, nor embedded compression layers (deflate in PNG, Huffman in
JPEG), nor the opportunity to place similar files adjacently. hz exploits
all three, and every transform is verified at pack time by full
re-synthesis and comparison against the original; a transform that cannot
be proven reversible falls back to raw storage.

Previous measurements covered three homogeneous corpora (source code, PNG,
JPEG photographs) and one mixed project tree. They do not answer how the
archiver behaves on data without exploitable structure (video, GIF,
already-compressed archives), on highly redundant log data, or in
comparison with published results. The present evaluation extends the
evidence with four corpora of real data, two standard corpora (Silesia,
enwik8), and a systematic correctness assessment.

## 2. Method

### 2.1 Reference compressors

Seven configurations of four established tools: gzip (−6, −9 via pigz),
bzip2 (−9), zstd (−3, −19 `--long=27`, −22 `--ultra --long=31`), and
xz (−9e). Their threading differs by construction and is stated here
because the tables cannot show it: gzip and bzip2 have no parallel mode,
`pigz` is the parallel deflate and is given all 24 threads, zstd and xz are
run with `-T0`. What `-T0` yields in practice is measured in 3.10.
7-Zip 26.00 (`7z a -t7z -mx=9`, a solid archive of the tree, its own
threading) was added on 2026-12-23 as an eighth configuration; it is not
part of the tar pipeline and the dominance count of 3.9 is given both
with and without it.
`tar | zstd −3` is labelled *current* and serves as the baseline,
as it matches the machine's existing archival script. hz is measured in
modes `snabb` ("fast": zstd −3, no transforms), `normal` (transforms, codec
probe per block), and `liten` ("small": additionally the three context
mixers as candidates; the default until 2.3), plus `utan knep` ("no tricks": mode
normal with
deduplication and transforms disabled) to isolate the transforms'
contribution.

### 2.2 Measurement procedure

Each data point is a complete cycle: pack, unpack into an empty directory,
recursive comparison against the source tree
(`diff -rq --no-dereference`). The *exact* column in the tables is the
outcome of that comparison, not an assumption. Times are wall-clock, and
each tool runs at its own default threading, which differs between them:
`pigz` is parallel where `gzip` cannot be, zstd takes `-T0`, and `xz -9e
-T0` asks for 24 threads but is cut to about five by its memory limiter —
and to one by its block size on any corpus below 192 MiB. Section 3.10
measures those ends deliberately instead of assuming them, and is the
reference for what each row's thread count actually was. Measurements ran
under `nice 19` and `ionice -c 3`; control runs showed no measurable effect
of the priority. The codec-level measurement (section 3.4) instead follows
the field's convention: one file at a time, one thread, no tar, no
deduplication.

Competing load invalidates a timing measurement, and on this machine it is
not hypothetical: agent timers fire every minute. The thread sweep therefore
records the foreign CPU time it observed per data point and flags itself
disturbed rather than reporting the noise as a result; the logs corpus was
re-measured for that reason. Section 4.5's requirement — measure on an
otherwise unloaded machine, or you measure the memory gate rather than the
compression — applies to every table here.

Archive size is not deterministic across runs: two identical
`--läge normal` runs produced 8 597 884 and 8 597 603 bytes
(a 3·10⁻⁵ difference). Differences within a few hundred bytes are
therefore not significant.

### 2.3 Corpora

The six below complement the earlier three (code 55.3 MiB/5 974 files,
PNG 431.1/4 618, photo 408.5/1 143). Local corpora are built as hard links
by `corpus/build-corpus.py`; the log corpus is instead copied once, since
log files are written during measurement and a mutating corpus invalidates
the cycle comparison. Files modified within the last 15 minutes are
excluded.

| corpus | size | contents | rationale |
|:--|--:|:--|:--|
| `gif` | 105 files, 27.4 MiB | web graphics, animations, duplicates across several `node_modules` | LZW entropy layer that hz does not open; high duplicate share |
| `film` | 67 files, 536.7 MiB | h264 (TikTok), VP9 (screen recording) | transform-coded data; expected null result |
| `arkiv` | 133 files, 391.8 MiB | zip and tar.gz, incl. two bit-identical pairs and eight daily database backups | compressed data with redundancy *between* files |
| `logg` | 76 files, 238.3 MiB | syslog, kern.log, app logs, JSONL transcripts | maximally repetitive text; a growing archive class |
| `silesia` | 12 files, 211 938 580 B | the Silesia corpus | comparability: standard in lzbench et al. |
| `enwik8` | 1 file, 10⁸ B | English Wikipedia, first 10⁸ bytes | comparability: Large Text Compression Benchmark |

The duplicate share per corpus is quantified below, since it determines how
much of a ratio is explained by deduplication rather than compression.

<!-- DUBBLETTER -->

| corpus | files | unique files | raw MiB | exact duplicates MiB | share |
|:--|--:|--:|--:|--:|--:|
| kod | 5,974 | 5,898 | 55.3 | 0.4 | 0.7 % |
| png | 4,618 | 1,963 | 431.1 | 123.8 | 28.7 % |
| foto | 1,143 | 1,142 | 408.5 | 0.0 | 0.0 % |
| gif | 105 | 59 | 27.4 | 13.0 | 47.3 % |
| film | 67 | 67 | 536.7 | 0.0 | 0.0 % |
| arkiv | 133 | 130 | 391.8 | 62.8 | 16.0 % |
| logg | 76 | 74 | 238.3 | 0.0 | 0.0 % |
| silesia | 12 | 12 | 202.1 | 0.0 | 0.0 % |
| enwik8 | 1 | 1 | 95.4 | 0.0 | 0.0 % |

<!-- SLUT DUBBLETTER -->

## 3. Results

### 3.1 Overview

Best hz mode against the baseline and against the best classical tool per
corpus. Negative values denote smaller archives.

<!-- ÖVERSIKT -->

| corpus | raw MiB | current MiB | best classical MiB | best hz MiB | vs. current | vs. best classical | pack time hz/classical |
|:--|--:|--:|--:|--:|--:|--:|--:|
| Source code | 66 | 13.0 | 9.2 (7z -mx=9) | 7.2 (liten) | −44.6 % | −22.1 % | 51 / 23 s |
| Images (PNG) | 436 | 367.0 | 249.0 (7z -mx=9) | 214.7 (liten) | −41.5 % | −13.8 % | 266 / 31 s |
| Photos (JPEG) | 25 | 25.0 | 24.9 (zst -22) | 22.4 (liten) | −10.7 % | −10.3 % | 4 / 7 s |
| Images (GIF) | 13 | 13.1 | 3.5 (zst -22) | 3.5 (snabb) | −72.9 % | +0.0 % | 0 / 1 s |
| Video (h264 and VP9) | 529 | 520.7 | 513.6 (zst -22) | 513.6 (normal) | −1.4 % | +0.0 % | 57 / 253 s |
| Archives (zip and tar.gz) | 1,243 | 1,224.6 | 1,084.5 (7z -mx=9) | 1,082.5 (liten) | −11.6 % | −0.2 % | 1197 / 57 s |
| Log files | 1,040 | 89.8 | 40.7 (xz -9e) | 16.0 (liten) | −82.2 % | −60.7 % | 659 / 1322 s |
| Silesia (archive level) | 202 | 63.1 | 46.2 (xz -9e) | 38.2 (liten) | −39.5 % | −17.2 % | 101 / 154 s |
| enwik8 (archive level) | 95 | 33.8 | 23.7 (7z -mx=9) | 20.5 (liten) | −39.3 % | −13.3 % | 104 / 83 s |

<!-- SLUT ÖVERSIKT -->

### 3.2 Full matrix

All compressors across all corpora, in three panels: size, pack time,
unpack time. The silesia and enwik8 columns refer to the archive level
(whole corpus through a tar-equivalent path), not the codec level of 3.4.

![Every corpus, every packer and its algorithm](img/full-matrix.png)

*The full matrix at a glance: every corpus and six language models against every packer and its algorithm. A cell is how much smaller the archive is than the raw data — 100 MB packed to 10 MB reads −90 % — with pack and unpack seconds in small print. The models were measured only with the seven packers that have a figure in their rows.*

<!-- MATRIS -->

**Archive size**

| compressor | kod | png | foto | gif | film | arkiv | logg | silesia | enwik8 |
|:--|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| tar (okomprimerad) | 72.1 | 443.1 | 25.5 | 13.1 | 529.2 | 1,242.7 | 1,039.6 | 202.1 | 95.4 |
| tar.gz -6 | 14.8 | 406.3 | 25.0 | 13.1 | 519.1 | 1,223.9 | 99.2 | 65.1 | 34.8 |
| tar.gz -9 (pigz) | 14.7 | 406.5 | 25.0 | 13.0 | 519.3 | 1,224.4 | 89.5 | 64.5 | 34.8 |
| tar.bz2 -9 | 11.4 | 390.4 | 25.1 | 13.1 | 522.1 | 1,219.8 | 62.3 | 52.0 | 27.7 |
| tar.zst -3 (dagens) | 13.0 | 367.0 | 25.0 | 13.1 | 520.7 | 1,224.6 | 89.8 | 63.1 | 33.8 |
| tar.zst -19 --long | 9.6 | 256.9 | 24.9 | 3.5 | 513.6 | 1,120.5 | 50.6 | 50.2 | 25.2 |
| tar.zst -22 --ultra | 9.5 | 249.8 | 24.9 | **3.5** | **513.6** | 1,086.8 | 50.6 | 49.8 | 24.1 |
| tar.xz -9e | 9.2 | 272.4 | 25.0 | 3.5 | 518.9 | 1,112.5 | 40.7 | 46.2 | 23.7 |
| 7z -mx=9 | 9.2 | 249.0 | 25.0 | 3.5 | 514.5 | 1,084.5 | 54.4 | 46.4 | 23.7 |
| **hz snabb** | 12.7 | 283.6 | 25.1 | 3.5 | 524.1 | 1,179.9 | 89.8 | 63.2 | 33.8 |
| **hz utan knep** | 9.2 | 261.0 | 25.1 | 3.5 | 513.6 | 1,225.3 | 40.7 | 46.1 | 23.6 |
| **hz normal** | 9.3 | 223.2 | 22.4 | 3.5 | 513.6 | 1,082.8 | 41.5 | 46.4 | 23.9 |
| **hz liten** | **7.2** | **214.7** | **22.4** | 3.5 | 513.6 | **1,082.5** | **16.0** | **38.2** | **20.5** |

*MiB per corpus; column minimum in bold. Raw sizes: kod 66, png 436, foto 25, gif 13, film 529, arkiv 1,243, logg 1,040, silesia 202, enwik8 95 MiB.*

**Pack time**

| compressor | kod | png | foto | gif | film | arkiv | logg | silesia | enwik8 |
|:--|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| tar (okomprimerad) | 1 | 3 | 0 | **0** | 1 | 1 | 1 | **0** | **0** |
| tar.gz -6 | 3 | 20 | 1 | 1 | 22 | 58 | 15 | 12 | 7 |
| tar.gz -9 (pigz) | 0 | 2 | 0 | 0 | 2 | 3 | 3 | 2 | 1 |
| tar.bz2 -9 | 8 | 67 | 4 | 2 | 77 | 190 | 123 | 24 | 11 |
| tar.zst -3 (dagens) | **0** | **0** | **0** | 0 | **0** | **1** | **1** | 0 | **0** |
| tar.zst -19 --long | 32 | 38 | 10 | 1 | 54 | 95 | 212 | 62 | 61 |
| tar.zst -22 --ultra | 60 | 144 | 7 | 1 | 253 | 365 | 3809 | 175 | 117 |
| tar.xz -9e | 48 | 113 | 12 | 3 | 149 | 261 | 1322 | 154 | 118 |
| 7z -mx=9 | 23 | 31 | 3 | 1 | 37 | 57 | 115 | 78 | 83 |
| **hz snabb** | 1 | 2 | 0 | 0 | 3 | 8 | 8 | 1 | 1 |
| **hz utan knep** | 47 | 42 | 3 | 1 | 56 | 10 | 7400 | 93 | 124 |
| **hz normal** | 8 | 121 | 3 | 1 | 57 | 107 | 122 | 13 | 11 |
| **hz liten** | 51 | 266 | 4 | 1 | 67 | 1197 | 659 | 101 | 104 |

*s per corpus; column minimum in bold. Raw sizes: kod 66, png 436, foto 25, gif 13, film 529, arkiv 1,243, logg 1,040, silesia 202, enwik8 95 MiB.*

**Unpack time**

| compressor | kod | png | foto | gif | film | arkiv | logg | silesia | enwik8 |
|:--|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| tar (okomprimerad) | **0** | **0** | **0** | **0** | **0** | **1** | **1** | **0** | **0** |
| tar.gz -6 | 0 | 3 | 0 | 0 | 2 | 6 | 2 | 1 | 1 |
| tar.gz -9 (pigz) | 0 | 3 | 0 | 0 | 2 | 5 | 2 | 1 | 1 |
| tar.bz2 -9 | 3 | 44 | 2 | 1 | 51 | 126 | 22 | 10 | 6 |
| tar.zst -3 (dagens) | 0 | 0 | **0** | **0** | 0 | 1 | 2 | 0 | 0 |
| tar.zst -19 --long | 0 | 1 | **0** | **0** | 0 | 1 | 1 | 0 | 0 |
| tar.zst -22 --ultra | 0 | 1 | **0** | **0** | 0 | 3 | 2 | 0 | 0 |
| tar.xz -9e | 1 | 5 | 1 | 0 | 5 | 8 | 2 | 3 | 1 |
| 7z -mx=9 | 1 | 6 | 0 | 0 | 4 | 12 | 2 | 3 | 1 |
| **hz snabb** | 1 | 1 | 0 | 0 | 2 | 6 | 7 | 1 | 1 |
| **hz utan knep** | 1 | 1 | 0 | 0 | 2 | 6 | 12 | 3 | 2 |
| **hz normal** | 5 | 11 | 1 | 0 | 1 | 50 | 7 | 2 | 2 |
| **hz liten** | 48 | 11 | 2 | 0 | 3 | 48 | 648 | 98 | 55 |

*s per corpus; column minimum in bold. Raw sizes: kod 66, png 436, foto 25, gif 13, film 529, arkiv 1,243, logg 1,040, silesia 202, enwik8 95 MiB.*

<!-- SLUT MATRIS -->

### 3.3 Per corpus

Complete series per corpus. *vs. current* is the size change relative to
`tar.zst −3`; *exact* is the bit-exactness outcome.

<!-- TABELLER -->

### Images (GIF) — 13.1 MiB in 12 files

| compressor | size MiB | ratio | vs. current | pack time | unpack time | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (okomprimerad) | 13.10 | 1.00× | +0.1 % | **0 s** | 0 s | yes |
| tar.gz -6 | 13.05 | 1.00× | −0.2 % | 1 s | 0 s | yes |
| tar.gz -9 (pigz) | 13.05 | 1.00× | −0.2 % | 0 s | 0 s | yes |
| tar.bz2 -9 | 13.13 | 1.00× | +0.4 % | 2 s | 1 s | yes |
| tar.zst -3 (dagens) | 13.08 | 1.00× | +0.0 % | 0 s | 0 s | yes |
| tar.zst -19 --long | 3.55 | 3.69× | −72.9 % | 1 s | 0 s | yes |
| tar.zst -22 --ultra | **3.55** | 3.69× | −72.9 % | 1 s | 0 s | yes |
| tar.xz -9e | 3.55 | 3.68× | −72.9 % | 3 s | 0 s | yes |
| 7z -mx=9 | 3.55 | 3.68× | −72.9 % | 1 s | 0 s | yes |
| **hz snabb** | 3.55 | 3.68× | −72.9 % | 0 s | 0 s | yes |
| **hz utan knep** | 3.55 | 3.68× | −72.9 % | 1 s | 0 s | yes |
| **hz normal** | 3.55 | 3.68× | −72.9 % | 1 s | 0 s | yes |
| **hz liten** | 3.55 | 3.68× | −72.9 % | 1 s | 0 s | yes |

### Video (h264 and VP9) — 529.2 MiB in 72 files

| compressor | size MiB | ratio | vs. current | pack time | unpack time | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (okomprimerad) | 529.24 | 1.00× | +1.6 % | 1 s | 0 s | yes |
| tar.gz -6 | 519.10 | 1.02× | −0.3 % | 22 s | 2 s | yes |
| tar.gz -9 (pigz) | 519.26 | 1.02× | −0.3 % | 2 s | 2 s | yes |
| tar.bz2 -9 | 522.14 | 1.01× | +0.3 % | 77 s | 51 s | yes |
| tar.zst -3 (dagens) | 520.65 | 1.02× | +0.0 % | **0 s** | 0 s | yes |
| tar.zst -19 --long | 513.60 | 1.03× | −1.4 % | 54 s | 0 s | yes |
| tar.zst -22 --ultra | **513.57** | 1.03× | −1.4 % | 253 s | 0 s | yes |
| tar.xz -9e | 518.87 | 1.02× | −0.3 % | 149 s | 5 s | yes |
| 7z -mx=9 | 514.51 | 1.03× | −1.2 % | 37 s | 4 s | yes |
| **hz snabb** | 524.12 | 1.01× | +0.7 % | 3 s | 2 s | yes |
| **hz utan knep** | 513.61 | 1.03× | −1.4 % | 56 s | 2 s | yes |
| **hz normal** | 513.62 | 1.03× | −1.4 % | 57 s | 1 s | yes |
| **hz liten** | 513.62 | 1.03× | −1.4 % | 67 s | 3 s | yes |

### Archives (zip and tar.gz) — 1,242.7 MiB in 47 files

| compressor | size MiB | ratio | vs. current | pack time | unpack time | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (okomprimerad) | 1,242.74 | 1.00× | +1.5 % | 1 s | 1 s | yes |
| tar.gz -6 | 1,223.94 | 1.02× | −0.1 % | 58 s | 6 s | yes |
| tar.gz -9 (pigz) | 1,224.38 | 1.01× | −0.0 % | 3 s | 5 s | yes |
| tar.bz2 -9 | 1,219.81 | 1.02× | −0.4 % | 190 s | 126 s | yes |
| tar.zst -3 (dagens) | 1,224.58 | 1.01× | +0.0 % | **1 s** | 1 s | yes |
| tar.zst -19 --long | 1,120.47 | 1.11× | −8.5 % | 95 s | 1 s | yes |
| tar.zst -22 --ultra | 1,086.81 | 1.14× | −11.3 % | 365 s | 3 s | yes |
| tar.xz -9e | 1,112.55 | 1.12× | −9.1 % | 261 s | 8 s | yes |
| 7z -mx=9 | 1,084.51 | 1.15× | −11.4 % | 57 s | 12 s | yes |
| **hz snabb** | 1,179.92 | 1.05× | −3.6 % | 8 s | 6 s | yes |
| **hz utan knep** | 1,225.33 | 1.01× | +0.1 % | 10 s | 6 s | yes |
| **hz normal** | 1,082.83 | 1.15× | −11.6 % | 107 s | 50 s | yes |
| **hz liten** | **1,082.45** | 1.15× | −11.6 % | 1197 s | 48 s | yes |

### Log files — 1,039.6 MiB in 36 files

| compressor | size MiB | ratio | vs. current | pack time | unpack time | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| tar (okomprimerad) | 1,039.59 | 1.00× | +1,057.8 % | 1 s | 1 s | yes |
| tar.gz -6 | 99.22 | 10.48× | +10.5 % | 15 s | 2 s | yes |
| tar.gz -9 (pigz) | 89.54 | 11.61× | −0.3 % | 3 s | 2 s | yes |
| tar.bz2 -9 | 62.33 | 16.68× | −30.6 % | 123 s | 22 s | yes |
| tar.zst -3 (dagens) | 89.79 | 11.58× | +0.0 % | **1 s** | 2 s | yes |
| tar.zst -19 --long | 50.62 | 20.54× | −43.6 % | 212 s | 1 s | yes |
| tar.zst -22 --ultra | 50.57 | 20.56× | −43.7 % | 3809 s | 2 s | yes |
| tar.xz -9e | 40.75 | 25.51× | −54.6 % | 1322 s | 2 s | yes |
| 7z -mx=9 | 54.39 | 19.11× | −39.4 % | 115 s | 2 s | yes |
| **hz snabb** | 89.79 | 11.58× | +0.0 % | 8 s | 7 s | yes |
| **hz utan knep** | 40.66 | 25.57× | −54.7 % | 7400 s | 12 s | yes |
| **hz normal** | 41.50 | 25.05× | −53.8 % | 122 s | 7 s | yes |
| **hz liten** | **16.01** | 64.92× | −82.2 % | 659 s | 648 s | yes |

<!-- SLUT TABELLER -->

### 3.4 Standard corpora, codec level

This comparison isolates the hzcm compressor — one file at a time, one
thread — since published figures for these corpora are defined that way.
hz as an archiver appears in 3.1–3.3.

<!-- STANDARD -->

**Silesia** — 211,938,580 bytes

| codec | size bytes | ratio | bits/byte | pack MiB/s | unpack MiB/s | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| gzip -9 | 67,631,990 | 3.134× | 2.553 | 6.8 | 157.9 | yes |
| bzip2 -9 | 54,506,769 | 3.888× | 2.058 | 8.1 | 19.2 | yes |
| zstd -19 | 52,895,350 | 4.007× | 1.997 | 1.6 | 374.3 | yes |
| zstd -22 --ultra | 52,369,178 | 4.047× | 1.977 | 1.2 | 360.9 | yes |
| brotli -q 11 | 49,564,563 | 4.276× | 1.871 | 0.3 | 175.8 | yes |
| xz -9e | 48,456,004 | 4.374× | 1.829 | 1.3 | 66.5 | yes |
| **nvcm** | 44,439,240 | 4.769× | 1.677 | 0.9 | 0.8 | yes |

**enwik8** — 100,000,000 bytes

| codec | size bytes | ratio | bits/byte | pack MiB/s | unpack MiB/s | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| gzip -9 | 36,445,248 | 2.744× | 2.916 | 10.2 | 138.2 | yes |
| bzip2 -9 | 29,008,758 | 3.447× | 2.321 | 8.7 | 16.5 | yes |
| zstd -19 | 26,944,227 | 3.711× | 2.155 | 1.1 | 340.6 | yes |
| brotli -q 11 | 25,742,001 | 3.885× | 2.059 | 0.3 | 207.3 | yes |
| zstd -22 --ultra | 25,272,471 | 3.957× | 2.022 | 0.8 | 381.5 | yes |
| xz -9e | 24,831,648 | 4.027× | 1.986 | 0.8 | 69.6 | yes |
| **nvcm** | 21,417,184 | 4.669× | 1.713 | 0.8 | 0.7 | yes |

<!-- SLUT STANDARD -->

Per file on Silesia, whose heterogeneity is the point of the corpus:

<!-- SILESIA-PER-FIL -->

| file | contents | raw bytes | zstd -19 | brotli -q 11 | xz -9e | hzcm | hzcm vs. best |
|:--|:--|--:|--:|--:|--:|--:|--:|
| `dickens` | English literature, text | 10,193,352 | 2,849,945 | 2,827,777 | 2,831,212 | 2,234,894 | −20.2 % |
| `mozilla` | executables (tar) | 51,215,653 | 15,071,672 | 13,872,265 | 13,376,240 | 14,366,242 | +7.4 % |
| `mr` | medical 3D image | 9,970,424 | 3,106,737 | 2,823,136 | 2,751,892 | 2,205,358 | −9.7 % |
| `nci` | chemical structures, text | 33,553,317 | 1,664,988 | 1,519,768 | 1,449,272 | 1,505,038 | +3.8 % |
| `ooffice` | executable DLL | 6,151,755 | 2,595,377 | 2,478,855 | 2,427,224 | 2,379,789 | −2.0 % |
| `osdb` | database dump, binary | 10,084,646 | 3,100,177 | 2,816,278 | 2,844,556 | 2,395,972 | −14.5 % |
| `reymont` | Polish literature, PDF source | 6,627,493 | 1,348,462 | 1,332,158 | 1,315,592 | 1,053,488 | −15.5 % |
| `samba` | source code (tar) | 21,606,321 | 3,894,675 | 3,766,340 | 3,739,524 | 3,377,043 | −9.7 % |
| `sao` | star catalogue, binary | 7,250,892 | 5,000,576 | 4,586,092 | 4,425,664 | 4,509,261 | +1.9 % |
| `webster` | dictionary, text | 41,458,740 | 8,679,705 | 8,428,575 | 8,368,672 | 6,317,041 | −24.5 % |
| `x-ray` | X-ray, 16-bit | 8,475,800 | 5,129,827 | 4,682,753 | 4,491,264 | 3,742,075 | −7.6 % |
| `xml` | XML | 5,345,363 | 453,209 | 430,566 | 434,892 | 353,039 | −18.0 % |

<!-- SLUT SILESIA-PER-FIL -->

As a reference against published results (LTCB; other machines and program
versions; not our measurements):

| program | enwik8 (bytes) | bits/byte | method |
|:--|--:|--:|:--|
| gzip 1.3.5 | 36,445,248 | 2.92 | dictionary |
| bzip2 1.0.2 | 29,008,736 | 2.32 | block sorting |
| zstd 0.6.0 | 25,405,601 | 2.03 | dictionary |
| xz 5.2.1 | 24,703,772 | 1.98 | dictionary (LZMA) |
| nanozip 0.09a | 18,594,163 | 1.49 | context mixing |
| zpaq 6.42 | 17,855,729 | 1.43 | context mixing |
| paq8px_v206fix1 | 15,849,084 | 1.27 | context mixing |
| cmix v21 | 14,623,723 | 1.17 | context mixing |

<!-- ENWIK8-PLATS -->

Our own measurement: **hzcm compresses enwik8 to 21,417,184 bytes, 1.713 bits/byte** — 13.8 % smaller than `xz -9e` on the same machine (24,831,648 bytes, 1.986 bpb).

At 1.71 bits/byte hzcm lands between the dictionary packers and the heavy context mixers in the table above: it collects what a dictionary packer cannot see, but it has eight models where cmix has hundreds, and it runs at a couple of MiB/s where cmix runs at kilobytes per second.

<!-- SLUT ENWIK8-PLATS -->

### 3.5 Throughput

Seconds are not comparable across corpora of different size; the table
therefore reports MiB/s of raw data through the wall clock.

<!-- TIDER -->

| corpus | hz normal pack | hz normal unpack | hz liten pack | hz liten unpack | zstd -3 pack | zstd -19 pack | xz -9e pack |
|:--|--:|--:|--:|--:|--:|--:|--:|
| Source code | 8.3 | 12 | 1.3 | 1.4 | 387 | 2.0 | 1.4 |
| Images (PNG) | 3.6 | 41 | 1.6 | 41 | 908 | 12 | 3.8 |
| Photos (JPEG) | 8.3 | 25 | 6.1 | 14 | 314 | 2.6 | 2.1 |
| Images (GIF) | 19 | 82 | 19 | >2,000 | 218 | 18 | 5.0 |
| Video (h264 and VP9) | 9.2 | 477 | 7.9 | 177 | 1,176 | 9.8 | 3.6 |
| Archives (zip and tar.gz) | 12 | 25 | 1.0 | 26 | 1,308 | 13 | 4.8 |
| Log files | 8.5 | 142 | 1.6 | 1.6 | 1,890 | 4.9 | 0.8 |
| Silesia (archive level) | 15 | 82 | 2.0 | 2.1 | 632 | 3.3 | 1.3 |
| enwik8 (archive level) | 8.8 | 58 | 0.9 | 1.7 | 502 | 1.6 | 0.8 |

*MiB per second, raw data through the wall clock.*

<!-- SLUT TIDER -->

### 3.6 LZMA2 at full strength

`xz −9e` in the tables above is LZMA2 with a 64 MiB dictionary. The
format's full form is a different opponent: 7-Zip at `-mx=9` with a
**512 MiB dictionary** and solid archive — the dictionary then covers
each corpus in full except video, the same playing field as hz's large
blocks. The comparison ran as complete cycles
(`experiment/lzma2-extreme.sh`), no filters, LZMA2 alone against hz in
its default mode (then `liten`):

<!-- LZMA2 -->

| corpus | raw MiB | LZMA2-extreme MiB | hz MiB | hz vs. LZMA2-extreme | pack time LZMA2/hz | exact |
|:--|--:|--:|--:|--:|--:|:-:|
| Source code | 55 | 8.22 | **7.28** | −11.4 % | 19 / 70 s | yes |
| Log files | 238 | 14.16 | **10.03** | −29.2 % | 70 / 196 s | yes |
| Archives (zip/tar.gz) | 392 | 237.12 | 242.53 | +2.3 % | 43 / 195 s | yes |
| Images (PNG) | 431 | 242.99 | **208.81** | −14.1 % | 40 / 268 s | yes |
| Silesia | 202 | 46.43 | **43.54** | −6.2 % | 78 / 102 s | yes |
| enwik8 | 95 | 23.65 | **20.43** | −13.6 % | 79 / 132 s | yes |

<!-- SLUT LZMA2 -->

Two observations. hz's lead on text persists against even the strongest
LZMA2 form — context mixing collects what a larger dictionary cannot. On
the archive corpus, however, LZMA2 at full strength beats zstd −22 and
thus became the new best classical reference there: **hz trailed by
+2.3 %**. 7-Zip also packs consistently faster (multithreaded LZMA2).

**Remedied 2026-11-18.** The gap had a mechanism, not merely a number:
hz's LZMA codec ran `preset 9e`'s fixed 64 MiB dictionary, while 7-Zip at
maximum had 512 MiB and therefore covered the whole block. hz's dictionary
is now scaled to the block (see 4.2 and the comment in
`src/cpp/kodek.cpp`), and LZMA was given a place as a candidate in the
opaque escalation. Re-measured, hz is 0.05 % **below** LZMA2 at maximum on
the archive corpus — 248,512,199 against 248,636,548 bytes. The archive row
in the table above is therefore out of date; it stands as measured on
2026-11-17, and the re-measurement is in 4.2.

### 3.7 The Linux kernel: a corpus that is not ours

Every corpus above was chosen by us, and the objection that a result may be
tuned to its test data cannot be answered with more of the same data.
`experiment/kernel-test.sh` therefore runs the whole round trip on a third-party
tree: Linux kernel 6.12, downloaded from `cdn.kernel.org`, with a checksum we
did not set ourselves. No threshold and no parameter in hz was chosen with
it in mind.

<!-- KARNTEST -->

| packer | bytes | vs. kernel.org's own | pack time |
|:--|--:|--:|--:|
| kernel.org `tar.xz` (as shipped) | 147,906,904 | ±0 | — |
| `tar.zst -19 --long` | 147,274,821 | -0.4 % | 117 s |
| `7z` LZMA2 `-mx=9`, 512 MiB dictionary, solid | 141,350,334 | -4.4 % | 264 s |
| `tar.xz -9e` (local, 64 MiB dictionary) | 140,072,812 | -5.3 % | 304 s |
| `hz --läge normal` | 141,787,458 | -4.1 % | 201 s |
| **`hz --läge liten`** | **123,217,795** | **-16.7 %** | 443 s |

*1,476,500,559 bytes in 86,618 files. Unpacking `liten`: 439 s.*

<!-- SLUT KARNTEST -->

Against the best classical tool on the same machine hz is 12.0 % smaller,
and against LZMA2 in its maximum form (3.6) 12.8 % smaller. `normal` trails
`xz -9e` by 1.2 % but packs 1.5 times faster. That the outcome (-12.0 %) is
of the same order as our own code corpus (-11.6 %, 3.1) is the real result of
this test: the margin carries over to data we did not choose.

The correctness half was run as a manifest before and after, checked by
`md5sum -c` rather than by hz's own code: **86,618 of 86,618 files OK, 0
FAILED**, with the manifests identical line by line.

### 3.8 zlib-ng/corpora: eight corpora chosen by someone else

The suggestion came from outside, and the value lies in the selection:
`zlib-ng/corpora` collects the literature's old standard corpora — Calgary
and Canterbury — alongside `artificial` (pathological cases), `neuro`
(measurement data), `snappy`, `large` and Silesia. Calgary and Canterbury
consist of **small** files, which is where hz is weakest (section 8, item
3), so the selection is not a favourable one. Every row was run as a full
round trip with bit-exact comparison.

<!-- CORPORA -->

| corpus | raw | gzip -9 | bzip2 -9 | zstd -19 | xz -9e | hz `normal` | hz `liten` | hz vs. best classical |
|:--|--:|--:|--:|--:|--:|--:|--:|--:|
| artificial | 300,001 | 77,226 | 76,304 | 75,598 | 77,128 | 75,521 | **75,521** | **-0.1 %** |
| calgary | 3,251,493 | 1,061,241 | 893,979 | 896,593 | 855,732 | 851,964 | **726,530** | **-15.1 %** |
| canterbury | 2,788,958 | 730,537 | 565,459 | 509,973 | 479,812 | 481,525 | **404,235** | **-15.8 %** |
| large | 11,094,363 | 3,193,076 | 2,598,816 | 2,596,688 | 2,557,956 | 2,542,474 | **2,222,537** | **-13.1 %** |
| miscellaneous | 1,000,000 | 470,636 | 431,450 | 428,047 | 436,608 | 426,341 | **417,715** | **-2.4 %** |
| neuro | 57,213,632 | 26,878,246 | 24,253,357 | 25,070,122 | 22,026,428 | 22,468,734 | 22,243,418 | **+1.0 %** |
| silesia | 210,806,959 | 67,458,471 | 54,586,956 | 52,501,333 | 48,355,076 | 48,301,220 | **45,655,803** | **-5.6 %** |
| snappy | 1,742,488 | 547,936 | 459,545 | 419,541 | 404,200 | 385,195 | **372,174** | **-7.9 %** |

*Bytes per corpus, the whole subdirectory as a tree. The round trip was
bit-exact in all 24 runs (three modes × eight corpora).*

<!-- SLUT CORPORA -->

Seven of eight corpora go to hz, with -15.8 % on Canterbury as the best
outcome. The eighth is `neuro`, where hz trails `xz -9e` by **1.0 %**: the
material is binary measurement data without the between-file similarity that
hz's transforms and deduplication live on, leaving only the codec — and
there LZMA with a 64 MiB dictionary is stronger than hzcm on that particular
data. It is the same pattern as the archive corpus in 4.2 and should be read
as the boundary of H1: hz improves data with exploitable structure, and on
data without it the result is barely a percent worse, not better.

### 3.9 Dominance: smaller AND faster, corpus by corpus

The tables above compare size and time separately. The harder question is
whether hz can beat the **same** opponent on both axes at once — a
requirement raised on 2026-11-18: *better than the established tools,
everywhere, faster and at least as good.* `experiment/dominance.py` tests it:
the opponent per corpus is whichever established packer produced the
smallest archive, with its own measured pack time on the same machine, and
of hz's modes the smallest of those that dominate is counted.

<!-- DOMINANS -->

Against the tar pipeline's four tools — gzip, bzip2, zstd and xz — which
is the field the question was put to:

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

*Max-thread verdict: each tool at its own best configuration. Section
3.10 shows what that configuration is worth in cores — a tool that
cannot use more of them does not get credit for leaving them idle.*

*hz's `normal` rows on all nine corpora and its `liten` rows on source
code and Silesia were measured with 2.4 on 2026-12-23; the other
`liten` rows with 2.1 on 2026-12-21; the established packers' rows on
2026-12-18. The corpora are byte for byte the same throughout.*

Six of nine, as with 2.1 and 2.3, but not the same six. The archive
corpus is new: the whole-block xz pass that `normal` got in 2.4 puts it
0.37 % under `zstd -22` in a third of the time. Source code went the
other way. There `normal` used to edge out `xz -9e` by 0.50 % in the
same 47 seconds; with the fast encoder it is 0.66 % *larger* and done in
8 seconds, and `liten` is 22 % smaller but 6 % slower — nothing beats xz
on both axes at once, and either mode beats it by a wide margin on one.

**With 7-Zip in the field** (`experiment/dominance.py --with-7z`) the
count is three of nine:

```
corpus     best established                 bytes    sec | hz               bytes    sec | outcome
kod        7z -mx=9                     9 670 396     23 | liten        7 529 283     51 | smaller, but slower (-22.14 % size, +119 % time)
png        7z -mx=9                   261 106 589     31 | liten      225 093 942    266 | smaller, but slower (-13.79 % size, +749 % time)
foto       tar.zst -22 --ultra         26 122 192      7 | liten       23 437 604      4 | DOMINATES (-10.28 % size, -41 % time)
gif        tar.zst -22 --ultra          3 719 184      1 | snabb        3 719 843      0 | faster, but larger (+0.02 % size, -96 % time)
film       tar.zst -22 --ultra        538 519 656    253 | normal     538 572 362     57 | faster, but larger (+0.01 % size, -77 % time)
arkiv      7z -mx=9                 1 137 196 209     57 | liten    1 135 031 099   1197 | smaller, but slower (-0.19 % size, +1989 % time)
logg       tar.xz -9e                  42 728 236   1322 | liten       16 790 577    659 | DOMINATES (-60.70 % size, -50 % time)
silesia    tar.xz -9e                  48 408 228    154 | liten       40 068 122    101 | DOMINATES (-17.23 % size, -35 % time)
enwik8     7z -mx=9                    24 799 970     83 | liten       21 508 503    104 | smaller, but slower (-13.27 % size, +25 % time)

dominates on 3 of 9 corpora
```

7-Zip takes over as the smallest established archive on four corpora —
source code, PNG, archives and enwik8 — and on each of them it is also
1.4 to 6 times faster than the tool it replaced, because its LZMA2
runs on more than one core where `xz -9e` and `zstd -22 --ultra` do
not. hz still makes the smaller archive on every one of the four (22 %,
14 %, 0.2 % and 13 % smaller in `liten`), but not in less time. The
verdict the other way round is that 7-Zip is never smaller *and* faster
than an hz mode on any corpus: `normal` is within 1 % of it on source
code and enwik8 in a third and an eighth of its time, smaller and six
times faster on Silesia, and 10 to 24 % smaller on PNG, photos and logs.
The six-of-nine figure stands for the field it was defined on; against
every established packer measured here the honest count is three.

*The 8 MiB shards of 2.1 still cost the log corpus 7.5 % in `liten` —
16 790 577 bytes against 15 615 228 with 2.0 — and bought it nothing:
659 s to pack against 594 s. Its text is one block of 964 MiB, which
2.0 already cut into thirty shards, more than the memory gate lets run
at once. Section 4.10 has the mechanism; a shard size that follows the
block's size is the remedy and is still open.*

<!-- SLUT DOMINANS -->

![Dominance per corpus against gzip, bzip2, zstd and xz: smaller and faster on 6 of 9](img/dominance-table.png)

*Dominance per corpus: hz against the smallest archive of gzip, bzip2, zstd and xz, on size and time at once. 7-Zip is not in this figure; with it the count is three of nine.*

The pattern is not random. hz makes the smaller archive wherever there
is structure to exploit — source code, logs, photographs, images, text —
and where it falls short it falls short on TIME, never on size by more
than hundredths of a percent: film and gif are already entropy-coded,
and on source code the context mixer needs 51 s where xz needs 48 and
7-Zip 23.

The boundary therefore does not run between data types but between
*exploitable structure and none*: the same conclusion as H1, but measured on
two axes instead of one. What 7-Zip adds to it is that the time axis is
the contested one: a multi-threaded LZMA2 in a solid archive is a far
stronger opponent on the clock than the tar pipeline's `xz`, and
`normal`'s answer to it in 2.4 is the same technique (4.12).

### 3.10 Thread scaling: one core against as many as the algorithm allows

Every table above reports wall-clock time with each tool at its own default
threading, which is not the same thing for any two of them. This section
measures the two ends deliberately: every packer at one thread, and every
packer at twenty-four, on the same corpora and the same machine
(`python3 benchmark/threads.py <corpus>`, results in
`results/threads-<corpus>.json`).

Three columns are needed rather than one, because "as many cores as the
algorithm allows" turns out to be four different ceilings: the flag, the
memory limiter, the structural block size, and the data itself. The
parenthesised figure is cpu time divided by wall time — the parallelism
actually achieved, and the only one of the three that cannot be misreported.

<!-- TRADSKALNING -->

| packer | kod 1T / max / × | enwik8 1T / max / × | silesia 1T / max / × | logg 1T / max / × |
|:--|--:|--:|--:|--:|
| gzip −6 | 2.2 s / — / — | 7.3 s / — / — | 12 s / — / — | 4.4 s / — / — |
| pigz −9 | 6.0 / 0.4 s / 14.92× (20.26) | 8.8 / 0.6 s / 15.47× (22.98) | 27 / 1.9 s / 14.66× (19.32) | 9.8 / 0.7 s / 14.17× (21.09) |
| bzip2 −9 | 6.7 s / — / — | 11 s / — / — | 24 s / — / — | 31 s / — / — |
| zstd −3 | 0.4 / 0.1 s / 2.40× (4.06) | 1.0 / 0.2 s / 4.80× (7.52) | 1.4 / 0.3 s / 5.00× (11.91) | 0.6 / 0.2 s / 3.56× (8.15) |
| zstd −19 --long | 32 / 32 s / 1.00× (1.0) | 93 / 60 s / 1.57× (1.66) | 155 / 62 s / 2.48× (2.61) | 272 / 112 s / 2.42× (2.8) |
| zstd −22 --ultra | 51 / 51 s / 1.00× (1.0) | 113 / 114 s / 1.00× (1.0) | 175 / 175 s / 1.00× (1.0) | 955 / 955 s / 1.00× (1.0) |
| xz −9e | 40 / 40 s / 1.00× (1.0) | 116 / 117 s / 0.99× (1.0) | 163 / 154 s / 1.06× (1.06) | 901 / 856 s / 1.05× (1.04) |
| brotli −q 11 | 130 s / — / — | 302 s / — / — | 579 s / — / — | 634 s / — / — |
| hz fast | 1.7 / 0.9 s / 1.82× (2.27) | 1.6 / 0.9 s / 1.75× (2.4) | 2.8 / 0.8 s / 3.57× (6.43) | 2.4 / 1.6 s / 1.53× (1.91) |
| hz normal | 40 / 40 s / 1.01× (1.02) | 122 / 122 s / 1.00× (1.0) | 177 / 94 s / 1.88× (1.92) | 921 / 858 s / 1.07× (1.07) |
| hz smal | 61 / 61 s / 1.01× (1.01) | 114 / 47 s / 2.42× (2.54) | 177 / 93 s / 1.91× (1.99) | 202 / 47 s / 4.28× (4.51) |

*Pack seconds at one thread and at 24, with the speedup and, in parentheses, the parallelism actually achieved (cpu time ÷ wall time). A dash means the program has no parallel mode: gzip, bzip2 and brotli are single-threaded by construction, and pigz is the parallel deflate. 24 logical / 12 physical cores at 2000.0000 MHz, powersave governor.*

<!-- SLUT TRADSKALNING -->

![One core against as many as the algorithm allows](img/thread-scaling.png)

*Pack time at one thread and at twenty-four, per corpus and per packer.*

The result reframes every time column in this report. **At the settings
measured here, the heavy established packers cannot use a second core.**
`xz -9e` codes 192 MiB blocks, so any corpus below that size is a single
block and a single thread however many are requested — 1.00× on source code
and enwik8, and only 1.06× on the 202 MiB Silesia corpus. `zstd -22 --ultra`
behaves the same way for the same reason: its 2 GiB window makes one job.
`zstd -19 --long` begins to split only once the corpus exceeds its 128 MiB
window (1.00× on code, 1.57× on enwik8, 2.48× on Silesia). gzip, bzip2 and
brotli have no parallel mode at all; `pigz` is the parallel deflate, and at
14–15× it is the only tool in the lineup that uses the machine.

hz sits between the two: `fast` gains 1.5–3.6×, and `smal` gains 4.3× on
logs and 2.4× on enwik8 — the hzcm-p shards, which only became visible once
`-j` was made to bound the shard pool (section 6). On corpora that fill a
single block, hz gains nothing either, for exactly the reason xz does not.

Two things this does **not** license. First, the dominance verdict in 3.9
compares each tool at its own best configuration, and it stands: a tool that
cannot use more cores does not get credit for cores it leaves idle. Second,
the speedups are not bought with ratio — archive size moves by at most
0.24 % between one thread and twenty-four across every row measured, so the
comparison is like for like.

## 4. Analysis

### 4.1 Log data: compressor choice dominates

The log corpus exhibits the evaluation's highest ratio, 64.9× with 2.1
(69.8× with 2.0, whose larger shards suit one block of 964 MiB better —
section 3.9), and the
source can be isolated through the mode comparison: `normal` and `liten`
differ only in whether the context mixers participate in the codec probe.

| mode | size | pack time | active difference |
|:--|--:|--:|:--|
| `normal` | 40.66 MiB | 5,684 s | codec probe zstd/xz |
| `liten` | **14.89 MiB** | **594 s** | the three context mixers added |

The table, the register below and the factors drawn from them are the 2.0
measurement, kept because the analysis is about the choice of codec, which
2.1 does not change. With 2.1 the `liten` row is 16.01 MiB in 659 s.

Argus won the probe for every text block, which the archive register
confirms — two blocks, both `argus-p`:

```
block 0  text  argus-p   964.16 ->  13.74 MiB  x70.18
block 1  text  argus-p    75.39 ->   1.15 MiB  x65.47
```

That the smaller archive also packs **9.6 times faster** is the sharpest
result in this report, and it has two causes rather than one. The first is
parallelism: hz's blocks compress independently, whereas `xz -9e -T0` on
this input runs essentially single-threaded — 3.10 puts xz at 1.0–1.3×
between one thread and twenty-four on every corpus tested, because its
192 MiB block size leaves nothing to split. The second is that mode
`normal` has nowhere good to go on this data: it lands on LZMA2 at full
strength, pays 5,684 s for it, and still produces 2.7 times the bytes that
a context mixer produces in a tenth of the time. Where a corpus is this
compressible, choosing the heavier algorithm is not the expensive option —
it is the cheap one.

The two blocks' ratios, 70.18× and 65.47×, run the opposite way to block
order: the larger block compresses better, not the later one. That is what
independent streams predict. Each block is its own stream with its own
model built from zero, so nothing carries from block 0 into block 1, and
the only thing that differs is how much syslog each model had to learn
from — 964 MiB against 75 MiB.

### 4.2 Already-compressed archives: the limit of sampling

On the archive corpus, hz is 20.0 % larger than
`zstd −22 --ultra --long=31` (291.3 vs. 242.8 MiB). Two explanatory
hypotheses were tested experimentally (`experiment/archive-window.sh`):
(a) block partitioning prevents cross-block matching; (b) the codec probe
selects the wrong codec.

| configuration | size |
|:--|--:|
| zstd −19, default window (8 MiB) | 365.3 MiB |
| zstd −19 `--long=27`, whole stream | 261.4 MiB |
| zstd −22 `--ultra --long=31`, whole stream | 242.8 MiB |
| hz, probe selects | 291.3 MiB |
| hz, `--kodek zstd19` | 260.2 MiB |
| hz, `--kodek zstd22` | **244.6 MiB** |

Hypothesis (a) is falsified: with a manually chosen codec, partitioning
costs 1.2 MiB (0.7 %). Hypothesis (b) is confirmed: the probe compresses
4 MiB sampled across the block, while the corpus's redundancy lies in
nearly identical files hundreds of megabytes apart — a property a sparse
sample cannot observe. The probe therefore classifies the block as poorly
compressible and selects a cheap codec. Deduplication captures the exact
copies (62.8 MiB, 16.0 %); the remainder consists of *near*-copies
(distinct gzip streams of similar raw data), visible only to long-range
matching over the whole stream.

**Remedy and re-measurement.** The diagnosis was implemented as two
rules: (i) opaque blocks are not split at 192 MiB — on opaque data, block
partitioning is a compression bound rather than a memory optimization,
and zstd parallelizes within the block; (ii) for opaque blocks that the
sample classifies as compressible, the sampled choice is replaced by a
two-stage rule, since a sample cannot distinguish video from
archives-of-archives — both are locally dense, and the difference only
shows over the whole block. The block is first compressed with zstd −19
(2²⁷ window); a gain above 10 % indicates inter-file redundancy, and the
block is recompressed with zstd −22 (2³¹ window), which collects the
remainder. Video stops at around one percent and never pays for the
expensive path. Re-measured:

| configuration | size |
|:--|--:|
| zstd −22 `--ultra --long=31`, whole stream | 242.8 MiB |
| hz after remedy (1 block, escalated to zstd22) | **242.5 MiB** |

The video corpus exercises the rule's other branch: escalation does not
trigger (zstd −19 gains 0.9 %), and pack time stays at 60 s against the
255 s an unconditional zstd −22 would have cost.

hz thus moves from +20.0 % to −0.1 % against the best classical tool on
this corpus; the margin is deduplication's 62.8 MiB, which the classical
pipeline must rediscover as matches rather than never storing.

**Second re-measurement, 2026-11-18.** The two-step rule had two weaknesses
that surfaced when the question was raised whether hz can beat the best
established tool *everywhere*:

*The cheap step was not cheap.* The rule used `zstd -19` to answer the
question "does this block have tens of percent to give?". But that question
needs no strong compressor, only an honest run over the whole block. Measured
on the gif corpus:

| codec over the whole block | size | time |
|:--|--:|--:|
| `zstd -3` | 14,983,720 | **68 ms** |
| `zstd -19` | 14,868,267 | 4,388 ms |
| `zstd -22` | 14,867,123 | 3,856 ms |

`zstd -3` sees 47.8 of the 48 percentage points available, in one sixtieth of
the time. The first step is therefore `zstd -3`. The branch for film-like
data keeps `zstd -19` as its final step, since it is both cheaper and better
than `zstd -22` on such data (film: 557,863,118 bytes in 56 s versus
557,873,791 in 264 s).

*The expensive branch lacked its strongest candidate.* Where the cheap step
has shown that the block holds between-file similarity, mode `liten` now also
tries **LZMA with a dictionary covering the whole block** — the only
candidate whose window can reach across an opaque block of several hundred
megabytes, and precisely the form 7-Zip beat hz with in 3.6. With it:

| configuration | size | vs. hz |
|:--|--:|--:|
| `zstd -22 --ultra --long=31`, whole stream | 254,310,751 | +2.3 % |
| 7-Zip LZMA2 `-mx=9`, 512 MiB dictionary, solid | 248,636,548 | +0.04 % |
| **hz `liten` after the remedy** | **248,512,199** | — |

hz is thus **0.04 % smaller than LZMA2 in its maximum form** on the corpus
that was the evaluation's only counter-instance to H1. The price is time:
188 s against 7-Zip's 43 s, since the step is an entire additional
compression of the block. That trade-off is framed by the modes — `normal`
does not make it, `liten` does.


### 4.3 Video: the null result and its price

All twelve configurations land within 1 % of raw size — expected, since
transform-coded video has no entropy layer accessible to generic
compression. The relevant comparison is thus the cost of establishing
this: hz `normal` reaches the same size as `zstd −22` in 16 % of the time
(61 vs. 266 s), because the codec probe classifies the blocks as
raw-storage cases from samples instead of compressing them in full.

### 4.4 GIF: ratio without compression contribution

The GIF corpus's 1.93× ratio is fully explained by duplicates (47.3 % of
the corpus) and by the corpus (27.4 MiB) fitting inside every modern
compressor's window: hz, zstd −19/−22 and xz reach the same size, and
`hz utan knep` is identical to `hz normal`. hz's transforms contribute
nothing on LZW-coded content — the format is not opened. A GIF
counterpart to hzjpg (LZW → arithmetic coding of the frames) is thus an
identified but unmeasured opportunity; the corpus to measure it now
exists.

### 4.5 The dictionary, the memory and the parallelism

Letting LZMA's dictionary cover the block (4.2) gained 2.17 % on archive
data. But the change had a second-order effect visible only on a machine
short of memory, and it was worse than the gain.

The encoder needs roughly ten times the dictionary. The PNG corpus's blocks
are 192 MiB and therefore received a 256 MiB dictionary and a memory
requirement of 2.7 GiB each. Nine such blocks do not fit in free memory, so
the gate admitted **one at a time**: pack time went from 268 to 841 seconds
for an archive 0.06 % smaller. A dictionary gain that removes the
parallelism is not a gain.

Three corrections, in order of impact:

| change | PNG corpus pack time |
|:--|--:|
| dictionary covering the block, with no regard for memory | 841 s |
| dictionary shrunk until it fits the budget divided by the number of concurrent encoders | 191 s |
| codec probe run per class instead of per block | 178 s |
| dictionary covers the block but never exceeds it, and the budget is all free memory | **129 s** |

The last row is the most important and the most obvious in hindsight: a
32 MiB block received a 64 MiB dictionary because the floor had been set to
`preset 9e`'s value. A dictionary larger than the block cannot be used by
construction — but it costs memory, and memory is what decides how many
blocks are compressed at once. The floor is therefore gone: the dictionary
is exactly what the block needs, rounded up to a power of two.

In addition, the class `png-ra` — unfolded PNG filter rows — is split at
32 MiB in every mode but `liten`. The class is special in three ways: it is
the only one that is inflated (431 MiB of files become 2 GiB of blocks), its
similarity lies between neighbouring images rather than hundreds of
megabytes away, and it is therefore the class where splitting costs the
least ratio per second saved:

| block cap for png-ra | pack time | archive |
|--:|--:|--:|
| 192 MiB (`liten`) | 280 s | 217,308,163 |
| 32 MiB (`normal`) | **127 s** | 230,452,176 |

The best established tool on this corpus is `zstd -22` at 257,132,369 bytes
in 156 s. `normal` is therefore 10.4 % smaller **and** 18 % faster, while
`liten` still takes the last 5.7 % for those who want them. That is the
trade-off the modes exist for, now measured at both ends.

The price of this whole section is on the record too: hz's dictionary — and
with it both ratio and time — now depends on how much memory the machine has
free. Measurements must therefore be made on an otherwise unloaded machine,
or one measures the gate rather than the compression.

### 4.6 The context-mixer ladder: three compressors, one decision

Mode `liten` does not have *a* context mixer. It has three, arranged as a
ladder, and the probe climbs it one rung at a time. The three share a
lineage and are best read in order.

**hzcm** is the original: eight models, a fixed 550 MiB table, a 30 kB
binary. **DaVinci** keeps the shape and widens it — 21 direct models, five
mixers each selected by a different context, two match models keyed on 5
and 32 bytes, three APM stages. **Argus** is DaVinci's model stack plus a
tolerant parser for JSON, XML, CSV and line-oriented formats, which adds 14
structural models, takes the mixers from five to eight and the APM stages
from three to five, and silences six of DaVinci's models whenever a parser
is running. It is a substitution, not only an addition.

The parser is the part that needs justifying, because a tolerant parser
inside a compressor sounds like a correctness risk. It is not, and the
reason is structural rather than careful: the parser reads each byte *after*
that byte has been coded, in both directions, and supplies only context for
the next bit. Both encoder and decoder therefore compute it from bytes they
already agree on. A wrong guess about the grammar costs bits and can never
cost correctness, which is exactly why the parser is allowed to be tolerant
instead of strict. With no parser selected, Argus emits DaVinci's bytes bit
for bit — the test suite asserts this on unstructured input, where both
produce 3,000,972 bytes.

Each rung must earn its place by 2 % on the sampled block, the same
threshold the probe already used against the cheap codecs:

| sample | raw | hzcm | DaVinci | vs. hzcm | Argus | vs. DaVinci | kept |
|:--|--:|--:|--:|--:|--:|--:|:--|
| syslog, 400 kB | 400,000 | 30,151 | 22,641 | −24.91 % | 21,820 | −3.63 % | Argus |
| C and C++ source, 284 kB | 290,531 | 64,550 | 61,351 | −4.96 % | 59,176 | −3.55 % | Argus |
| JSON, 185 kB | 189,428 | 34,779 | 32,934 | −5.30 % | 31,399 | −4.66 % | Argus |
| this report's README, 40 kB | 40,554 | 12,923 | 12,292 | −4.88 % | 12,231 | −0.50 % | DaVinci |

*Each codec forced by name at level 6; every stream decoded and compared
byte for byte.*

The last row is the ladder working as designed rather than failing. Argus
is genuinely smaller there, by 61 bytes, and is still rejected, because
0.50 % does not pay for a parser's time. The 2 % margin exists to stop the
ladder from buying tenths of a percent with whole seconds.

Two honest consequences. First, **hzcm now loses nearly every probe it
enters.** DaVinci beats it by 5–25 % on all four samples above, and by 5–18 %
on binaries and Silesia members. hzcm is kept as a candidate because
winning everywhere measured is not the same as being worth its time
everywhere, and because its 30 kB binary and lower table pressure matter
when the memory gate is tight — but the report should not imply the
competition is close. It is not.

Second, **the ladder costs probe time on every content class.** The three
packs above took 638 / 2,073 / 3,144 ms on the syslog sample: asking all
three rungs costs roughly 4× what asking hzcm alone cost. The probe answer
is cached per content class rather than per block, so the cost is paid once
per class per archive, and section 3.9 shows where it is nonetheless
decisive — `arkiv` and `enwik8` moved from dominating to trading on time
alone.

### 4.7 Mode `modell`: weights, training data, and what a fast decoder costs

Every other mode in this report is judged on the archive's size and the
time to make it. Model weights and training corpora invert that: they are
packed once, by whoever publishes them, and unpacked on every download and
every load. `--mode modell` is built around the unpack time and spends
pack time freely to get it.

**Why the context mixers cannot be that decoder.** The obvious candidate
was DaVinci, which is the smallest thing hz has. It is also symmetric by
construction: `dv_bit()` is one function for both directions, and the only
line that differs is whether the bit is handed to the encoder or taken from
the decoder. The 21 model lookups, the five mixers, the three APM stages
and all of the training run identically on both sides, and bit *N*+1
cannot be predicted until bit *N* has been decoded and learned from —
there is nothing to vectorise across bits and nothing to hand to a GPU.
Measured on 64 MiB of fp16 weights: 236 s to pack, **148 s to unpack**,
for an archive 0.64 % smaller than the one below that unpacks in a tenth of
a second. A fast DaVinci would need a static model — fitted at pack time,
shipped in the archive, read from tables by the decoder — and a
table-driven entropy coder such as rANS. That is a different bitstream
and a different compressor, and it was tried here where it had the best
case (below): it lost.

**What the mode does instead.** Blocks go into one container (`tsr` in the
register, magic `TSRP1`) that cuts them into independent 32 MiB chunks.
Each chunk is packed several ways with zstd −3, the smallest kept, and
that one packed with zstd −22:

* *byte planes* — the bytes of each 2- or 4-byte element de-interleaved.
  In fp16 the high byte is sign, exponent and the top of the mantissa and
  clusters; the low byte is noise. Measured on 256 MiB of an fp16 GGUF:
  7.261 bits per byte interleaved, 5.339 in the high plane, 7.996 in the
  low.
* *ranks* — for token ids. Each value is replaced by its rank in the
  block's own frequency order and written as a varint, so the common ids
  cost one byte. One table per block.
* *columns* — for JSON lines. Each line is cut into its skeleton and its
  values, and the values stored column by column. Lines are cut and
  rejoined at byte positions, never parsed and re-serialised, and the
  chunk is decoded and compared before it is accepted.
* *nothing* — quantised weights have no planes (7.914 / 7.907 / 7.919 bits
  per byte whichever way they are cut) and are left alone, in the same
  file as fp16 tensors that are not.

Measured file by file (`python3 benchmark/modell.py`; the corpus is built
by `corpus/build-modell.py` from two GGUF files and enwik8). Bytes,
smallest in bold:

| file | MiB | zstd -3 | zstd -19 --long | zstd -22 --ultra | xz -9e | hz normal | hz modell |
|:--|--:|--:|--:|--:|--:|--:|--:|
| `traning/corpus.jsonl` | 102 | 36 031 484 | 26 883 392 | 25 707 156 | 25 326 888 | **25 203 321** | 25 703 599 |
| `traning/qwen-u32.bin` | 48 | 17 660 504 | 13 253 705 | 12 904 235 | **11 626 924** | 11 627 078 | 12 055 471 |
| `traning/short.jsonl` | 74 | 16 900 293 | 12 267 919 | 11 863 736 | 11 199 720 | 11 176 911 | **9 767 509** |
| `traning/tokens-u16.bin` | 75 | 28 660 065 | 22 364 557 | 21 679 901 | 20 396 212 | **20 390 031** | 21 246 582 |
| `traning/tokens-u32.bin` | 150 | 35 193 253 | 23 764 509 | 22 866 394 | 20 718 980 | **20 532 953** | 21 592 254 |
| `vikter/fp16-256M.gguf-skiva` | 256 | 244 447 428 | 244 157 061 | 244 398 526 | 237 281 216 | 237 443 844 | **224 429 211** |
| `vikter/q5k-256M.gguf-skiva` | 256 | 259 773 754 | 249 709 172 | 249 291 051 | **243 213 296** | 243 240 041 | 250 736 797 |

Pack and unpack wall clock, and the decoder's own throughput with all
cores. hz's unpack time includes syncing the file to disk and verifying its
checksum, which the stream tools do not do, so the last column is the
like-for-like figure:

| file | zstd -3 pack / unpack | zstd -19 --long pack / unpack | zstd -22 --ultra pack / unpack | xz -9e pack / unpack | hz normal pack / unpack | hz modell pack / unpack | hz modell decoder |
|:--|--:|--:|--:|--:|--:|--:|--:|
| `traning/corpus.jsonl` | 0 s / 0.3 s | 65 s / 0.3 s | 170 s / 0.6 s | 158 s / 1.5 s | 167 s / 1.7 s | 150 s / 0.5 s | 395 MiB/s |
| `traning/qwen-u32.bin` | 0 s / 0.1 s | 38 s / 0.1 s | 46 s / 0.2 s | 49 s / 0.8 s | 54 s / 0.8 s | 17 s / 0.3 s | 246 MiB/s |
| `traning/short.jsonl` | 0 s / 0.1 s | 58 s / 0.2 s | 137 s / 0.2 s | 138 s / 0.7 s | 143 s / 0.9 s | 43 s / 0.3 s | 449 MiB/s |
| `traning/tokens-u16.bin` | 0 s / 0.1 s | 54 s / 0.2 s | 77 s / 0.2 s | 80 s / 1.3 s | 86 s / 1.4 s | 55 s / 0.6 s | 177 MiB/s |
| `traning/tokens-u32.bin` | 0 s / 0.3 s | 67 s / 0.3 s | 159 s / 0.3 s | 162 s / 1.4 s | 173 s / 1.7 s | 48 s / 0.8 s | 380 MiB/s |
| `vikter/fp16-256M.gguf-skiva` | 0 s / 0.4 s | 47 s / 0.7 s | 159 s / 0.6 s | 163 s / 11.1 s | 225 s / 15.8 s | 25 s / 0.9 s | 1 219 MiB/s |
| `vikter/q5k-256M.gguf-skiva` | 0 s / 0.2 s | 46 s / 0.4 s | 129 s / 0.5 s | 146 s / 4.7 s | 182 s / 8.2 s | 16 s / 0.9 s | 1 094 MiB/s |

Read against the mode's contract, not against the smallest column. Against
`zstd -22 --ultra`, the strongest tool with a comparably fast decoder,
`modell` is 8.2 % smaller on fp16 weights, 17.7 % on short JSONL records,
6.6 % on Qwen ids, 5.6 % and 2.0 % on the word-id streams, level on
long-text JSONL and 0.6 % *larger* on quantised weights, where there is
nothing to find and the chunking costs a little. It packs in a third to a
tenth of zstd −22's time on every file but long-text JSONL, because the
chunks run in parallel. Against xz and mode `normal` it is smaller only
where a transform applies (fp16, short records) and 1.5–4.2 % larger
elsewhere — and unpacks the fp16 slice in 0.9 s where they take 11 and
16.

**Two things were measured for this mode and not built.** Splitting fp16
by its fields rather than its bytes — sign and exponent, mantissa top,
mantissa low — loses to plain byte planes, 57,071,979 bytes against
56,362,485 on 64 MiB: the fields are not independent enough to pay for
breaking byte alignment. And a static order-1 model with rANS over token
ids, the "fast DaVinci" idea in its natural habitat: the empirical order-1
entropy of the Qwen stream is 6.03 bits per token against the 7.65 that
rank coding reaches, but it is spread over 2.2 million distinct pairs, and
a table of those costs more than it saves. LZ over ranked ids already
captures the repeats that matter.

**Parallelism, in both directions.** hz already ran blocks in parallel and
context-mixer shards in parallel, packing and unpacking. What it could not
do was split one file: a file is never cut across blocks, so a model was
one block and one zstd frame — 228 s to pack 256 MiB on one core, and one
core to unpack it. The chunks are what changed that: 26 s to pack. On the
unpack side the decoder alone restores those 256 MiB in 0.482 s on one
core (531 MiB/s), 0.246 s on four and 0.223 s on twelve or twenty-four,
where it is bound by memory bandwidth rather than cores. Token ids decode
at 278 MiB/s on one core, JSON columns at 396.

That measurement found the real bottleneck somewhere else. With the
decoder at 0.24 s, the unpack still took 1.8 s: the BLAKE2b that verifies
every restored file ran at about 200 MiB/s, which nobody had seen while
every codec was slower than that. Rewritten with its state in registers
(the digest is unchanged, bit for bit) and run beside the write instead
of after it, the same unpack is 0.9 s. What remains is the disk and one
sequential hash per file.

Packing is bounded by memory, not cores: zstd −22 was measured at 440 MiB
per thread, so the chunks queue at the same memory gate as the context
mixers — whose own bound is tighter still, 368 MiB per 32 MiB shard at
DaVinci's shard level, which is why about thirteen of this machine's
twenty-four threads run at once in mode `smal`.

**A whole model.** `bge-m3-FP16.gguf`, 1,157,671,200 bytes: 968,128,658
in mode `modell` (×1.196; `zstd -19 --long` gives 1,042,321,315, 7.1 %
more), 82 s to pack with a peak of 6.7 GiB, 4.1 s to unpack of which the
decoder is 1.0 s, bit for bit.

**What this does not show.**

* *Size is not what this mode wins.* On token ids DaVinci is still 10.8 %
  smaller (10,793,752 against 12,099,030 on the Qwen stream) and on fp16
  0.64 % smaller. Anyone who unpacks once and stores for years should use
  `smal`.
* *Chunking costs size on text-like data, and the remedy is a rule, not a
  measurement.* In 32 MiB chunks the long-text JSONL was 27,076,686 bytes
  against 25,707,156 as one zstd −22 frame, 5.3 % given away. A trial
  cannot see this cheaply — the same 64 MiB as one frame and as two differ
  by 0.1 % at zstd −3 and 1.1 % at −19; the loss needs −22's window — so
  the packer asks what kind of data it has instead: a block that zstd −3
  takes below 60 % gets 128 MiB chunks, anything else 32. That recovered
  the loss on every file here (the table above is with the rule), at four
  times the memory per thread, and it is a threshold fitted to seven
  files.
* *A file must fit in memory.* hz holds a block in RAM while it works on
  it, and a file is one block. A 16 GiB model on this 28 GiB machine is
  out of reach until blocks are streamed, which is not done.
* *The Qwen ids are not Qwen's tokenisation.* They come from the model's
  own vocabulary by greedy longest match, so the numbering is real and
  the token boundaries are not exactly BPE's.
* *No comparison with ZipNN or other weight-specific packers* was run —
  none is installed here — so nothing above is a claim of novelty. Byte
  grouping for floating-point data is well known; what is measured is
  what it is worth inside this archiver.

### 4.8 The weight coder: what the context mixers find in weights, and a decoder that finds more of it a thousand times faster

Section 4.7 answered "can DaVinci be a fast decoder" with no, and left
weights to byte planes and zstd −22. This section asks the question the
other way round: what is there in a weight matrix for *any* model to
find, and what is the cheapest decoder that can use it? The answer became
a codec of its own, `weights` (register string `wts`), which mode
`modell` now uses for every GGUF file. It has no LZ stage and no general
packer under it; it codes the whole matrix itself.

**What Argus and DaVinci give.** 64 MiB of fp16 from `bge-m3`, split into
its two byte planes, each plane to each packer on its own:

| packer | high bytes (33 554 432) | low bytes (33 554 432) | pack | unpack |
|:--|--:|--:|--:|--:|
| order-0 entropy | 22 617 600 | 33 538 103 | | |
| zstd −22 | 22 807 275 | 33 555 213 | 34 s | 0.1 s |
| xz −9e | 23 081 540 | 33 556 156 | 50 s | 1.5 s |
| hzcm | 22 658 530 | 33 661 934 | 91 s | 107 s |
| DaVinci | 22 569 858 | 33 544 072 | 274 s | 287 s |
| Argus | 22 569 858 | 33 544 072 | 314 s | 324 s |

Argus lands on DaVinci's byte count exactly — there is no structure for
its parser — and DaVinci lands 0.2 % under the order-0 entropy of the
high bytes and 0.03 % under eight bits for the low ones, for nine minutes
of work. The reason is in the data and not in the packers: the high byte
given the high byte before it costs 5.391 bits against 5.392 alone.
*Neighbouring weights are independent.* A match finder has nothing to
match and a context mixer has no context; twenty-one models and five
mixers converge on a histogram.

**What a weight does depend on** is where it sits, and all of that is
known before the weight is read:

* *Which tensor.* One table for the whole file costs 963 999 332 bytes on
  the 1.116 GB of fp16 in `bge-m3`; one table per tensor 936 552 044
  (−2.8 %). Layers differ in scale and one histogram blurs them.
* *Which row and column.* Giving the high byte a class built from its
  row's and its column's mean exponent takes another 1.8 % off that
  plane; a weight is roughly its row's scale times its column's. The
  column alone gives 1.4 %, the row alone 0.5 %, the byte above in the
  same column 0.6 %.
* *Which byte of the number.* The low mantissa byte is uniform under most
  exponents and worth 4 % under two of them (the tail binades, where the
  density falls fast enough to tilt eight bits). Those contexts are coded
  and the rest are stored.
* *For quantised tensors, which field.* A Q5_K or Q6_K tensor is a row of
  176- or 210-byte records — scales, high bits, low nibbles — and a
  general packer sees one stream of near-random bytes: on 64 MiB of
  Q5_K, zstd −22 and xz −9e both find 0.2 %. Coding each byte by its
  place in the record finds 2.2 % in Q5_K and 7.5 to 9.4 % in Q6_K,
  depending on the tensors. Coding a quant's low nibble
  *given its high bits* — the two halves of one number that the format
  stores in different bytes — takes the nibble bytes from −0.3 % to
  −3.5 % (Q5_K) and from −7.1 % to −14.5 % (Q6_K): together the nibble
  and its high bits are a bell curve, apart they look flat.

None of this needs a model that learns while it decodes. So the coder
fits static tables when packing — per 16 MiB part of a tensor — ships
them, and decodes with rANS: a table lookup and a multiply per byte,
eight interleaved states, parts on every core. That is the asymmetric
design 4.7 said a fast DaVinci would have to be, and on weights it does
not lose to the real one. On the same 64 MiB:

| | bytes | unpack |
|:--|--:|--:|
| DaVinci (`hz smal`) | 55 990 203 | 148 s |
| weight coder, tables only | 56 002 438 | |
| weight coder, with row and column classes | **55 275 683** | 0.2 s on one core |

Even with the context mixer at its best the static coder is 1.3 % smaller,
because it was told where the rows are and DaVinci was not.

**Whole files**, this machine, 24 threads; every hz row unpacked and
compared bit for bit. `unpack` for hz is the whole restore, write and
BLAKE2b included; for zstd and xz it is the decoder writing to
`/dev/null`.

`bge-m3-FP16.gguf`, 1 157 671 200 bytes:

| packer | bytes | ratio | pack | unpack | decoder alone |
|:--|--:|--:|--:|--:|--:|
| hz `modell` (weight coder) | **945 443 849** | 1.2245× | 12.6 s | 3.87 s | 0.82 s |
| hz tensor container | 968 128 658 | 1.1958× | 64.3 s | 3.75 s | 0.95 s |
| zstd −19 −−long | 1 042 321 315 | 1.1107× | 99.3 s | 2.76 s | — |
| xz −9e | 1 013 983 508 | 1.1417× | 271.4 s | 12.18 s | — |

`Qwen3-8B-Q5_K_M.gguf`, first 1 024 MiB (output layer in Q6_K, embedding
and first blocks in Q5_K), 1 073 741 824 bytes:

| packer | bytes | ratio | pack | unpack | decoder alone |
|:--|--:|--:|--:|--:|--:|
| hz `modell` (weight coder) | **1 023 204 913** | 1.0494× | 9.3 s | 3.75 s | 1.17 s |
| hz tensor container | 1 059 549 030 | 1.0134× | 37.1 s | 3.31 s | 0.70 s |
| zstd −19 −−long | 1 059 512 556 | 1.0134× | 86.3 s | 0.95 s | — |
| xz −9e | 1 061 840 688 | 1.0112× | 187.2 s | 2.76 s | — |

On fp16 the coder is 2.3 % smaller than the tensor container it replaces,
packs five times faster (it has no zstd −22 to wait for) and decodes a
little faster. On quantised weights it removes 4.7 % where everything
else removes 1.3 % — if the rest of the 5.85 GB file behaves like its
first GiB, the difference between saving 75 MB and saving 275 MB — and
there it is the *slower* decoder,
1.17 s against 0.70 s, because the container it replaces was copying
bytes it could not compress. The restore is the same four seconds either
way; the disk and the checksum are most of it.

**What was tried on the way, measured:**

* The decode table as one 32-bit entry per slot, 16 KiB a context, made
  24 threads slower than 12 (1.75 s against 1.13 s for 1.1 GB): twenty
  contexts did not fit the first-level cache. Split into a byte per slot
  and a pair per symbol, 5 KiB a context: 1.25 s on 24 threads.
* The rANS refill written as `x < L ? x << 16 | w : x` was compiled to a
  branch, which the predictor loses half the time: 55 ms per 16 MiB of
  top plane. Written as arithmetic: 32 ms.
* Judging each context on its own whether to code it left a quantised
  record's contexts half coded and half stored, by data — an
  unpredictable branch at every byte, 113 MiB/s per core. A fold's
  contexts are now coded together or not at all: 140 MiB/s and 0.08 %
  smaller.
* A context that saves less than 1 % of its bytes is stored, not coded.
  Without that bar the low mantissa plane was three times slower to
  decode for 0.1 % of the archive.

**Limits.**

* *GGUF only.* The tensor table is what the coder reads; a safetensors
  file, or a slice with no header, still goes to the tensor container.
  The container format has nothing GGUF-specific in it, so another
  reader is a packer change and not a format change.
* *Two record layouts.* Q5_K and Q6_K are described by name because those
  are the files that were here to measure. Q4_K, Q3_K, Q8_0 and the IQ
  types get the place-in-record model only. A layout is a candidate that
  must beat the plain model on the part, so a wrong description costs
  nothing but its trial.
* *One core is slow.* 287 MiB/s on fp16 and 140 MiB/s on quantised
  records against 470 MiB/s for the tensor container's zstd; the coder
  wins the wall clock only because parts run in parallel. An AVX2 decode
  loop would help and is not written.
* *The clock.* This machine ran at about 2 GHz while these were measured
  (a calibrated multiply chain said so); the ratios between rows are the
  result, not the absolute seconds.
* *Still no ZipNN comparison*, and the file still has to fit in memory —
  the Qwen model is measured on its first GiB for that reason.

Section 4.9 takes up the first three of these and the memory half of the
last.

### 4.9 The weight coder a night later: it learns the formats, streams, and reads three kinds of file

Section 4.8 ended on five limits. Three of them, and half of a fourth,
were worked on in one night, 19–20 December 2026; this section is what was built, what it measured,
and what was tried and thrown away. Same machine, same caveat about its
clock.

**Layouts are learned, not written down.** 4.8 described Q5_K and Q6_K by
name and gave every other format the place-in-record model. The two
descriptions are gone. For each kind of record in a file the packer now
samples up to 65 535 records and measures, for every place in the record,
how much each half of every other place's byte says about it; the best
three sources of a place get a bit mask grown greedily; the dependencies
that pay for their tables are kept, ranked so that a byte many places
lean on comes first, and merged into shared tables where two places read
the same way. The result is expressed in the stream as *which byte is
the context of which* — the decoder has no idea a format exists. Each
16 MiB part then re-costs every dependency on its own bytes and strikes
the ones that do not pay there.

It found the two hand-written layouts again, and things in them nobody
had written down. Eleven quantisations of `bge-m3`, made here with
`llama-quantize` from the fp16 file, each packed, unpacked and compared:

| type | file | zstd −19 −−long | hz, 4.8's coder | hz now | of the file |
|:--|--:|--:|--:|--:|--:|
| Q2_K | 366 114 880 | 342 172 995 | 329 501 031 | **326 629 875** | 0.8922 |
| Q3_K_M | 402 290 752 | 377 793 695 | 365 130 851 | **362 164 155** | 0.9003 |
| Q4_0 | 421 558 336 | 389 440 223 | 373 287 227 | **372 655 501** | 0.8840 |
| Q4_1 | 440 432 704 | 411 380 864 | 390 637 891 | **389 094 388** | 0.8834 |
| Q4_K_M | 437 778 496 | 412 016 396 | 396 523 940 | **395 831 186** | 0.9042 |
| Q5_0 | 459 307 072 | 436 626 688 | 422 245 499 | **410 308 978** | 0.8933 |
| Q5_K_M | 467 662 912 | 445 066 836 | 427 071 389 | **426 514 643** | 0.9120 |
| Q6_K | 499 415 104 | 476 309 005 | 457 389 278 | **456 495 938** | 0.9141 |
| Q8_0 | 634 553 760 | 594 118 935 | 576 052 059 | **574 324 625** | 0.9051 |
| IQ3_S | 381 450 304 | 358 294 459 | — | **343 706 202** | 0.9011 |
| IQ4_XS | 414 087 232 | 388 004 542 | 375 452 271 | **374 832 497** | 0.9052 |

(The last column is of the whole file, metadata and vocabulary included.
4.8's coder was not run on IQ3_S.) The gain over 4.8's coder is small
where a layout had been written by hand and 2.8 % where it had not
(Q5_0, half of it from the second source described below). The point is the other one: a format that appears next year is
modelled the day it appears.

What the learner had to get right, each found by a file it lost on:

* A 256 × 256 joint histogram of two bytes is undersampled at 65 535
  records and looks informative when it is not. Sources are screened on
  half-bytes, 16 × 256 cells, with the Miller–Madow correction.
* Charging each place for its own tables rejected dependencies that are
  real but shared. Places are judged on entropy with a penalty per used
  cell; tables are paid for once, per group of places that share them.
* A layout sized for the sample is too rich for a small tensor. It is
  sized for the largest part of its kind, and a smaller part strikes
  what it cannot afford.

**A model larger than memory.** In mode `modell` a file of 256 MiB or more
is a block of its own, mapped and never read whole: the coder packs a
window of parts at a time and writes them out, and unpacks from the
mapped archive straight into the file, decoding the next window while
the previous one is written. The file's checksum for the register is
computed beside the packing by its own thread — a file whose size no
other file shares cannot be a duplicate, so nothing waits for it.
`Qwen3-8B-Q5_K_M.gguf`, 5 851 112 224 bytes, on a machine with 28 GiB of
which 6 to 13 were free:

| | bytes | pack | unpack | peak memory |
|:--|--:|--:|--:|--:|
| hz `modell` | **5 560 734 762** | 38.2 s | 6.10 s | 2.4 GiB packing, 0.8 unpacking |
| zstd −19 −−long, all threads | 5 802 211 981 | 349.6 s | 5.89 s to `/dev/null` | |
| xz −9e, all threads | 5 797 801 120 | 926.1 s | 9.00 s to `/dev/null` | |

4.96 % off a file zstd takes 0.84 % off, in a ninth of the time. (With
the file out of the page cache the pack is 45 s; the disk reads it at
that speed.)

**A sum on every part.** With the decoder at six seconds for that file,
the restore at first took seventeen: BLAKE2b over the output is one thread at
2.0 s/GiB. Every part now carries the BLAKE2b-128 of its own bytes,
checked on the core that decoded it, and `hz unpack` relies on those for
a streamed file; `hz -t` still computes the whole-file sum and compares
it with the register (12.9 s). Container version 2; version 1 is still
read.

**Columns for the decoder.** A quantised record's symbols were coded
record by record, so the decoder changed table at every byte. They are
now coded a tile of records at a time, place by place — all the first
bytes, then all the second — so a run of symbols shares its table and the
unrolled loop that the float planes use applies. The first GiB of Qwen:
7.3 s to 4.65 s on one core, 1.17 s to 0.83 s on all. The earlier order
(part kind 3) never left this machine and is not read.

**"The same as before."** A model of probabilities cannot say that, and
some weights are exactly that. 4.1 % of the 32-weight blocks of whisper
large-v3-turbo in Q5_0 are byte-for-byte copies of an earlier block of
the same tensor, and the embedding of Qwen3-8B has rows that are copies
of other rows (0.5 % of its first 1.5 GB). On the whisper file the coder
lost to zstd under a byte split, because LZ can say it. So a part is
first searched for rows or records that occurred earlier in it; where
they come to half a percent they are listed — how many units on, how
many back — and the model codes the rest (part kind 5). That file:
522 494 963 bytes without, 509 746 549 with (both before the next
paragraph's change).

**Two sources.** Q5_0, whisper.cpp's usual quantisation, packs the low
halves of two quants into one byte and their high bits into two
different bytes of a bit field, so one source per place explained half
of each nibble byte. Measured on four tensors of whisper large-v3-turbo:
the nibble bytes cost 92.2–96.7 % of themselves given one high bit and
85.5–93.5 % given both. The learner now tries bits of a second source
for a place that has a first, to four bits in all, and a place with two
takes part in the merging as if it read one byte made of those bits
packed tight — so places that read different bits of different bytes can
share tables, and the sixteen nibble bytes of a block come to a handful
between them. In the stream the two folds simply add up to the context
(part kind 6; kind 4 is still written where no place has two).

It is not always better: on Q6_K the pairs stood in the way of tables
the one-source places had shared, and the file grew 0.56 %. So a record
size gets both layouts from one pass over the sample, and each part
estimates both on its own histograms and tries the cheaper. With that,
`ggml-large-v3-turbo-q5_0.bin` went from 509 746 549 to 496 169 345
bytes (−2.66 %), `ggml-kb-whisper-large-q5_0.bin` from 1 003 268 359 to
976 562 248 (−2.66 %), bge-m3 Q5_0 from 416 115 937 to 410 308 978
(−1.40 %), and of the eleven quantisations none grew by more than 524
bytes. Packing is about a fifth slower for it.

**Three kinds of file.** The plan of a file — where its tensors are and
what they hold — now comes from a GGUF tensor table, a safetensors JSON
header, or a walk through whisper.cpp's ggml framing, and nothing after
the plan knows which. A header that lies (JSON cut short, tensors that
overlap, brackets nested five thousand deep, a tensor type of unknown
size) makes the file an ordinary file. 250 damaged copies of each kind
were packed and unpacked: no crash, no hang, none not restored.

**Whole files**, 24 threads, as they stand at the end of the night:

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

The streamed path first gave each thread one part per window. Whisper's
files have a bias between every two matrices, so most parts were a few
kilobytes and most threads idle; a window is now measured in bytes. That
alone took `ggml-large-v3-turbo-q5_0.bin` from 21.1 s to 6.9 s packing
and 1.51 s to 0.70 s unpacking, and the fp16 `ggml-large-v3.bin` from
6.62 s to 2.50 s unpacking.

The formats that pack 32 weights to a block (Q4_0, Q4_1, Q5_0, Q5_1,
Q8_0) are tried two ways on every part, with one block as the record and
with eight: the block is what repeats, and eight of them let a byte lean
on the block next door, worth 0.24 % on Q8_0.

**Training data larger than memory.** The tensor container of 4.7 — token
ids, JSON lines, float arrays without a header — has independent chunks
and a table of their lengths in front, so it streams the same way: the
head written blank, the chunks a window at a time, the head again; and
back, one window decoded while the previous is written and summed. A
block that is stored as it is goes from the file's map to the archive
and back with no copy in between. On 2.2 GB of token ids (fourteen
copies of the 157 MB sample of 4.7, so the ratio means nothing and the
memory does):

| | time | peak memory |
|:--|--:|--:|
| packed, streamed, to 297 673 657 bytes | 275–368 s | 2.3 GiB |
| unpacked, streamed, one sum over the file | 4.8 s | 0.8 GiB |
| unpacked, streamed, a sum on every chunk | 3.3–4.2 s | 2.5–2.9 GiB |
| unpacked, in memory | 6.2 s | 5.0 GiB |

Streamed blocks are packed one after another, each on the cores it has
work for, and this container's chunks are 32 or 128 MiB: six files of 50
to 150 MB streamed took 301 s where side by side in memory they took
157. So it streams from 1 GiB, four times the size at which a file
becomes a block of its own, where the file alone keeps the cores busy.
Its chunks carried no sums, so the file's checksum was one thread at
2 s/GiB and the slowest thing in that unpack. They now do (container
version 2; version 1 is still read) — and the first measurement with them
was *slower*, 6.2 s: a chunk of token ids is 128 MiB, a 256 MiB window
holds two, and the summing had moved from the writer's thread into a
decoding stage that only two threads were in. With sums by chunk the
window is memory for time (512 MiB 4.3 s, 1 GiB 3.6 s, 2 GiB 2.6 s at
1.7, 3.3 and 4.6 GiB), so it is sized from what is free: a sixteenth of
it, between 256 MiB and 1 GiB. Where that holds fewer than four chunks
the reader goes back to the one sum over the file, which is then the
faster check (5.1 s).

**What a second reader found.** The night's decoders were fuzzed as they
were written — 3 700 damaged archives over the container kinds, 750
damaged model headers at pack time: no crash, no hang, no wrong file. An
independent review of the same code, asked for logic holes that bit
flips do not find, found no out-of-bounds access in the decoders and
found nine other things, each confirmed before it was fixed. The worst
was older than the night: the register's names went straight into the
output path, so an archive naming `../../x` wrote there. Names are now
checked (relative, no `..`, not through a link the archive itself
creates), block indexes and offsets too; the JSON reader counts its own
depth after 400 000 brackets in a safetensors header ran its stack out;
chunk and part sizes are capped at what the packers cut, after a 42-byte
container cost 6 GiB; streamed files take turns. Left as it is: a
hostile model file can still make *packing* slow.

**Tried and not kept, measured:**

* *An AVX2 gather for the decode loop* — eight states stepped at once.
  6.1 s against 4.1 s for 1.1 GB on one core: the gather's latency is
  longer than the scalar loop's whole step, and the eight states were
  already independent work for the out-of-order core.
* *AVX2 BLAKE2b.* 3.58 s/GiB against 2.15 s/GiB for the compiler's scalar
  code, digest identical. BLAKE2b is 64-bit adds and rotates; four lanes
  of them do not beat one register file here. The part sums solved the
  problem the hash had instead.
* *An ONNX reader.* The initializers of a Piper voice (62.6 MB of fp32)
  were lifted into safetensors framing by a script: 52 594 015 bytes with
  the weight coder against 53 012 468 in the tensor container, 0.8 %.
  Half of an fp32 weight is mantissa noise that nothing codes. And the
  37 voices on this machine share no weights with one another (0.9 % of
  4 KiB blocks equal between two of the same size).
* *A weight's context from its scale* — coding a quant given how large
  its block's scale is relative to the tensor's. 0.5 to 0.8 %.
* *Coding a fine-tuned model against its base.* `kb-whisper-large` is a
  fine-tune of whisper large-v3, the same 3.1 GB layout. 0.01 % of the
  fp16 weights are identical, under 1 % share a high byte, and the
  16-bit difference costs 15.2 to 15.7 bits a weight where a weight on
  its own costs 14.5 to 14.8. Full fine-tuning moves every weight by
  more than fp16's last bits; there is nothing to subtract.

**Limits, as they stand.**

* *Three readers.* ONNX and PyTorch pickles still go to the tensor
  container, and so does a slice with no header.
* *Streaming is for three kinds of block*: the weight coder's, the
  tensor container's from 1 GiB, and stored ones. A large file that the
  probe sends to a plain zstd frame is still held in memory.
* *Part sums replace the whole-file sum only on that streamed path*, and
  only in `hz unpack`; everything else is verified as before.
* *One core is still slow* next to zstd; the wall clock is won by parts
  in parallel.
* *Two real models and a third family.* Qwen3-8B, bge-m3 and three
  whisper files were here; the eleven quantisations are all of bge-m3.
  The formats are covered, the variety of models is not.
  (Section 4.10 adds thirteen files of seven model families and one
  of 42 GB.)
* *Still no ZipNN comparison*, and the clock is still 2 GHz.

### 4.10 Models nobody here chose, one of 42 GB, and hz 2.1: the context mixers get more streams instead of a faster loop

**Thirteen more model files.** Section 4.9 ended on a limit: two models
and a whisper family had been measured, and eleven quantisations of one
of them. Thirteen files of seven model families were then fetched — Qwen 2.5,
SmolLM2, TinyLlama, Llama 3.2, DeepSeek R1, Phi-3 and Mistral 7B, as GGUF
and safetensors, in six quantisations and two unquantised float types —
and packed by the weight coder as it stood, nothing tuned to them. Every
hz archive was unpacked and compared with `cmp`:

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

"Restores" is the whole unpack. The weight coder is the smallest on all
thirteen. On the ten quantised files it removes 4.8 to 8.9 % where the
better of zstd and xz removes 0.3 to 4.5 %; on the three unquantised ones
(bf16 and fp16) it removes 34 to 35 % against 30 % for xz, in 7 to 18 s
where xz takes 5 to 19 minutes. The tensor container (section 4.7), which
is what `modell` was before the weight coder, lands within 0.2 % of
zstd on every quantised file, as it did on the first ones: the gain there
is the weight coder's and nothing else's.

**One file larger than the machine's memory.**
`llama-3.3-70b-Q4_K_M.gguf`, 42 520 398 816 bytes on a machine with
28 GiB, 2.1 binary, mode `modell`:

| | bytes | time | peak memory |
|:--|--:|--:|--:|
| pack | 40 259 789 526 (−5.32 %) | 280 s | 2.4 GiB |
| unpack, then `cmp` against the source: identical | 42 520 398 816 | 412 s | 1.1 GiB |

It is one block of 40 550 MiB, streamed both ways. The saving is where
Mistral 7B's Q4_K_M put it (5.62 %). The unpack is 98 MiB/s
where the 4.4 GB Mistral file, which fits in the page cache, restores at
over 900: what the clock measured is this disk accepting 42 GB while the
machine was 36 GiB into swap, not the decoder. That reading is an
inference from the smaller files, not a measurement of its own — the
decoder was not timed apart from the write on this file.
`zstd -19 --long=27 -T0` on the same file gives 41 729 279 849 bytes
(−1.86 %) in 2 483 s, part of that time with the test suite running
beside it: the weight coder's archive is 3.52 % smaller and was packed
in a ninth of the time. `xz -9e -T0` gives 41 821 459 220 bytes (−1.64 %)
in 6 932 s, larger than zstd's and 25 times the weight coder's pack time.

**The speed of the context mixers.** hzcm, DaVinci and Argus decode as
slowly as they encode, and profiling DaVinci says why nothing local
helps: 52 % of the time is in the bit step and 39 % in fetching the
buckets a byte's contexts hash to — a loop that waits on memory. Three
attempts at the loop itself were measured and none kept: hzcm built with
`-march=x86-64-v3`, `-march=native` and `-O2` (no difference), every
bucket of a byte prefetched before the first is used (33–35 s against
34–36 s on the same input, the streams identical, inside the noise),
and a lower DaVinci level for the shards (level 3 against 4: 33.9 s
against 35.0 s). The vendored trees are as they were.

What the machine does have is cores the mixers were not using. A block
used to be cut into 32 MiB shards only from 64 MiB up, so everything
below that was one stream on one core, and a block of 100 MiB was four.
2.1 cuts every block larger than one shard into 8 MiB shards. A worker
does not get cheaper by it: DaVinci's table at level 5 is 256 MiB from
4 MiB of input up, so a worker reserves 320 MiB for an 8 MiB shard and
368 for one of 32, and where the memory gate was already the limit
nothing is gained (the 491 MB block at the end of this section). The cost was measured before the size was chosen:

| shard | wikitext, DaVinci L5 | wikitext, hzcm | four kinds of file, DaVinci / hzcm | x86 binary, hzcm |
|:--|--:|--:|--:|--:|
| 16 MiB | +1.77 % | +1.52 % | +0.07 % / +0.11 % | +0.12 % |
| **8 MiB** | +4.32 % | +3.70 % | −1.44 % / +0.63 % | +0.88 % |
| 4 MiB | +7.28 % | +6.22 % | −1.26 % / +1.19 % | +1.88 % |

against one stream over the same bytes. One homogeneous text is the worst
case; where a block holds different kinds of data a boundary mostly
falls where the statistics change anyway, and DaVinci even gains. The
probe, which asked hzcm, DaVinci and Argus in turn, now asks all three at
once; its decisions are unchanged.

Mode `smal` end to end, the 2.0 binary against 2.1, machine otherwise
idle, every archive unpacked and compared with the tree:

| corpus | 2.0 bytes | 2.1 bytes | | 2.0 pack / unpack | 2.1 pack / unpack | pack | unpack |
|:--|--:|--:|--:|--:|--:|--:|--:|
| enwik8, 100 MB | 20 637 405 | 21 508 503 | +4.22 % | 189.7 s / 141.7 s | 66.3 s / 42.8 s | 2.9× | 3.3× |
| Silesia, 212 MB | 39 898 459 | 40 068 122 | +0.43 % | 259.3 s / 213.4 s | 138.6 s / 109.9 s | 1.9× | 1.9× |
| `corpus/kod`, 69 MB | 7 371 979 | 7 529 283 | +2.13 % | 253.0 s / 202.9 s | 81.2 s / 55.4 s | 3.1× | 3.7× |

A 30 MB block of four kinds of file, which 2.0 coded as one stream,
shows the other side: DaVinci forced on it gives 8 008 620 bytes against
8 163 519 (−1.9 %) in 45 s each way against 83 and 84, Argus 7 965 495
against 8 128 997 (−2.0 %) in 61 and 67 s against 92 and 93. Those four
timings were taken while another measurement was running and are
indicative only.

*Tried and not kept:* priming every shard with the block's first one or
two megabytes, so that it does not start from nothing. On wikitext at
8 MiB the cost fell from +3.70 to +1.81 % (hzcm) and from +4.32 to
+2.15 % (DaVinci); on the x86 binary it rose from +0.88 to +1.89 %, the
mixed block got worse too, the CPU time went up by a quarter to a half
and the gate has to admit three times the workers.

*What did not get faster:* modes `fast` and `normal` (30 MB unpack in
0.10 and 0.53 s; xz's decoder is single-threaded per block and was left
alone), the weight coder, and a forced single stream. One core of a
context mixer is exactly as slow as before.

**The models again, 2.0 against 2.1.** The thirteen files were packed
once more with both binaries, one after the other on the same clock,
unpacked and compared. The weight coder was not touched by the speed
work and the measurement says so — the sizes differ by the bytes of a
timestamp, and the times by the machine's load, which this run had (the
unpack column spans 1.2 to 18 s for work that took 1.3 to 6.2 s in the
first run). `zstd -3 -T0` is added as the fast reference; zstd −19 and
xz are the first run's.

| file | bytes | hz 2.0 `modell` | hz 2.1 `modell` | 2.0 pack / unpack | 2.1 pack / unpack | zstd −3 | zstd −3 packs | zstd −19 | xz −9e |
|:--|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| `qwen2.5-0.5b-q4_k_m.gguf` | 491 400 032 | 448 911 722 | **448 911 722** | 15.6 s / 1.9 s | 13.2 s / 4.6 s | 477 420 582 | 0.5 s | 476 500 491 | 477 688 136 |
| `tinyllama-1.1b-Q4_K_M.gguf` | 668 788 096 | 632 158 957 | **632 158 957** | 11.3 s / 7.7 s | 9.3 s / 6.6 s | 655 929 536 | 0.6 s | 654 781 145 | 656 409 700 |
| `smollm2-360m.safetensors` | 723 674 912 | 476 794 911 | **476 794 914** | 9.7 s / 8.1 s | 6.9 s / 3.3 s | 565 609 036 | 0.5 s | 550 605 803 | 508 586 028 |
| `llama-3.2-1b-IQ4_XS.gguf` | 743 141 504 | 707 823 966 | **707 823 966** | 13.8 s / 2.1 s | 13.0 s / 1.2 s | 733 582 360 | 0.8 s | 728 629 228 | 730 852 276 |
| `tinyllama-1.1b-Q5_0.gguf` | 767 001 984 | 699 139 930 | **699 139 930** | 9.3 s / 4.7 s | 12.3 s / 8.2 s | 765 045 620 | 0.6 s | 764 481 773 | 764 534 280 |
| `llama-3.2-1b-Q4_K_M.gguf` | 807 694 464 | 760 636 756 | **760 636 752** | 12.3 s / 1.5 s | 11.8 s / 1.5 s | 791 440 476 | 0.8 s | 789 006 270 | 791 563 212 |
| `deepseek-r1-1.5b-IQ3_M.gguf` | 876 941 408 | 829 922 739 | **829 922 734** | 13.9 s / 2.6 s | 13.7 s / 1.9 s | 863 972 848 | 1.2 s | 860 503 833 | 860 635 044 |
| `qwen2.5-0.5b-bf16.safetensors` | 988 097 824 | 651 952 979 | **651 952 978** | 7.8 s / 2.2 s | 6.8 s / 4.3 s | 769 511 592 | 0.8 s | 748 323 832 | 693 112 636 |
| `llama-3.2-1b-Q8_0.gguf` | 1 321 083 008 | 1 221 003 253 | **1 221 003 255** | 22.1 s / 2.4 s | 21.6 s / 1.6 s | 1 263 373 849 | 1.5 s | 1 262 285 661 | 1 273 763 592 |
| `deepseek-r1-1.5b-Q6_K.gguf` | 1 464 178 784 | 1 387 639 466 | **1 387 639 466** | 18.1 s / 2.0 s | 14.5 s / 3.4 s | 1 451 835 809 | 1.3 s | 1 445 834 678 | 1 448 674 368 |
| `phi-3-mini-q4.gguf` | 2 393 231 072 | 2 270 853 703 | **2 270 853 703** | 18.6 s / 13.2 s | 18.3 s / 18.1 s | 2 362 268 868 | 1.9 s | 2 359 348 565 | 2 363 830 768 |
| `deepseek-r1-1.5b-f16.gguf` | 3 560 416 352 | 2 324 034 778 | **2 324 034 779** | 22.7 s / 9.5 s | 26.9 s / 9.4 s | 2 718 647 476 | 4.2 s | 2 669 268 955 | 2 491 857 284 |
| `mistral-7b-Q4_K_M.gguf` | 4 368 439 584 | 4 123 125 106 | **4 123 125 109** | 31.0 s / 5.3 s | 22.9 s / 13.2 s | 4 289 722 582 | 4.0 s | 4 280 392 322 | 4 288 226 504 |
| **all thirteen** | 19 174 089 024 | 16 533 998 266 | **16 533 998 265** | 206 s / 63 s | 191 s / 77 s | 17 708 360 634 | 19 s | 17 589 962 556 | 17 349 733 828 |

All thirteen: hz removes 13.77 % in 191 s (96 MiB/s), `zstd -3` 7.64 %
in 19 s, `zstd -19 --long` 8.26 % and `xz -9e` 9.51 % in 28 and 79
minutes.

The smallest of them, `qwen2.5-0.5b-q4_k_m.gguf`, also went through mode
`smal`, where it is one block of 469 MiB that the probe gives to
DaVinci: 461 829 363 bytes in 728 s and 317 s with 2.0, 462 121 006 in
654 s and 327 s with 2.1 — no faster, because about nine workers of
320 MiB were all that a machine with 6 GiB to spare let through, with
either shard size. Mode `modell` makes 448 911 722 bytes of the same file
in 13 s. A lower DaVinci level for the shards would halve a worker's
table and is the obvious next thing to measure; it has not been.

**The format.** The shard size is written in the container, whose magic
gained a version (`NVCMP2`, `DVZP2`, `AGZP2`): magic, shard count, raw
length, shard size, the streams' lengths, the streams. The reader refuses
a shard size outside 64 KiB to 256 MiB and a count that does not follow
from length and size. Version 1 containers are still read, and the test
suite writes one with `HZ_SHARD_V1` to prove it; a 2.0 binary does not
read version 2. The corpus tables of section 3 carry mode `liten` as
2.1 measured it on 2026-12-21 (section 3.9 says what moved); the thread
sweep of 3.10 is still 2.0's.

### 4.11 hz 2.3: four modes, each a promise about time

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

On text `normal` packs more slowly than `smal`: its xz is one thread
with a dictionary covering the whole block, where the shards of `smal`
take every core. What `normal` buys is the other direction — enwik8 back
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

### 4.12 hz 2.4: LZMA2 on every core, the x86 filter, 7-Zip on the same corpora, and a Windows build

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
| enwik8, 95 MiB | 24 766 756 | 139 s | 25 077 081 | 10 s | +1.25 % |
| source code as a tar, 72 MiB | 9 671 372 | 75 s | 9 787 335 | 9 s | +1.20 % |
| Silesia as a tar, 202 MiB | 48 368 412 | 202 s | 48 613 499 | 19 s | +0.51 % |
| mozilla, 49 MiB | 13 376 240 | 40 s | 13 395 410 | 4 s | +0.14 % |
| dickens, 10 MiB | 2 831 212 | 12 s | 2 868 480 | 1 s | +1.32 % |
| x-ray, 8 MiB | 4 491 264 | 6 s | 4 460 538 | 1 s | −0.68 % |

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
| hz 2.3.2 `normal` | 94 990 519 | 184 s |
| hz 2.4 `normal`, without the filter | 95 627 483 | 20 s |
| hz 2.4 `normal` | 92 249 803 | 25 s |

2.9 % under 2.3.2 in a seventh of the time. Where code and data share a
block the filter loses and is left off — Silesia's `mozilla` is a percent
larger with it, and Silesia's blocks stay as they were.

`normal`, before and after (the harness's rows, `results/*.json`; 2.3.2
under `results/fore-2.4-20261223/`):

| corpus | 2.3.2 bytes | pack | unpack | 2.4 bytes | pack | unpack | bytes |
|:--|--:|--:|--:|--:|--:|--:|--:|
| Source code | 9 624 447 | 47 s | 4.6 s | 9 735 995 | 8.0 s | 5.3 s | +1.16 % |
| enwik8 | 24 735 442 | 126 s | 2.0 s | 25 035 314 | 11 s | 1.6 s | +1.21 % |
| Silesia | 48 380 400 | 92 s | 2.5 s | 48 640 688 | 13 s | 2.5 s | +0.54 % |
| PNG | 235 235 738 | 130 s | 8.2 s | 234 028 534 | 121 s | 11 s | −0.51 % |
| Archives | 1 218 897 992 | 11 s | 6.4 s | 1 135 433 683 | 107 s | 50 s | −6.85 % |
| Logs | 42 638 251 | 5684 s | 11 s | 43 511 255 | 122 s | 7.3 s | +2.05 % |

The log corpus is the far end: its two blocks of half a gigabyte each
took liblzma an hour and a half, and take the radix sort two minutes.
The archive corpus pays for its 6.9 % on the way back — xz restores its
1.2 GiB in 50 s where zstd took 6 — which is the trade the one-percent
rule is there to judge, block by block.

The three corpora without a row — gif, photos, film — hold no xz block
and are the same bytes as before.

**Every corpus and six language models against zstd −19.**
`zstd -19 --long` is the reference, the black rule in the figure; a
mark to the left of it is a smaller archive, a quicker pack or a quicker
unpack.

![xz, 7-Zip and hz against zstd -19: archive size, pack time and unpack time for nine corpora and six model files](img/against-zstd.png)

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

**Six language models, by the byte.** Six model files, each through hz in `fast`, `normal` and `smal` and
through three packers everybody has (`python3 benchmark/models.py`,
`results/models.json`, hz 2.4.0, 2026-12-23). Archive size as a share of
the file:

| model | bytes | gzip −6 | zstd −19 | xz −9e | hz `fast` | hz `normal` | hz `smal` | `normal` against the best of the three |
|:--|--:|--:|--:|--:|--:|--:|--:|--:|
| Qwen2.5 0.5B, Q4_K_M (GGUF) | 491 400 032 | 97.1 % | 97.0 % | 97.2 % | 94.3 % | 91.4 % | 91.4 % | −5.8 % |
| SmolLM2 360M, 16-bit floats (safetensors) | 723 674 912 | 79.2 % | 76.1 % | 70.3 % | 65.9 % | 65.9 % | 65.9 % | −6.3 % |
| Qwen2.5 0.5B, bf16 (safetensors) | 988 097 824 | 79.2 % | 75.7 % | 70.1 % | 66.0 % | 66.0 % | 66.0 % | −5.9 % |
| bge-m3, fp16 (GGUF) | 1 157 671 200 | 90.5 % | 90.0 % | 87.6 % | 81.7 % | 81.7 % | 81.7 % | −6.8 % |
| Whisper large-v3, fp16 (ggml) | 3 095 033 483 | 92.1 % | 91.5 % | 88.7 % | 83.6 % | 83.6 % | 83.6 % | −5.7 % |
| Qwen3 8B, Q5_K_M (GGUF) | 5 851 112 224 | 99.6 % | 99.2 % | 99.1 % | 97.5 % | 95.0 % | 95.0 % | −4.1 % |
| **all six** | 12 306 989 675 | 93.9 % | 93.1 % | 91.3 % | 88.0 % | 86.7 % | 86.7 % | −5.0 % |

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

**7-Zip, row by row.** On the nine corpora (`results/*.json`, row
`7z -mx=9`; every archive unpacked and compared with its source):

| corpus | 7-Zip MiB | pack | unpack | hz `normal` MiB | pack | unpack | `normal` against 7-Zip |
|:--|--:|--:|--:|--:|--:|--:|--:|
| Source code | 9.22 | 23 s | 0.9 s | 9.28 | 8.0 s | 5.3 s | +0.7 % |
| Images (PNG) | 249.01 | 31 s | 6.3 s | 223.19 | 121 s | 11 s | −10.4 % |
| Photos (JPEG) | 24.95 | 2.5 s | 0.5 s | 22.36 | 3.0 s | 1.0 s | −10.4 % |
| Images (GIF) | 3.55 | 1.2 s | 0.1 s | 3.55 | 0.7 s | 0.2 s | −0.0 % |
| Video | 514.51 | 37 s | 4.4 s | 513.62 | 57 s | 1.1 s | −0.2 % |
| Archives | 1,084.51 | 57 s | 12 s | 1,082.83 | 107 s | 50 s | −0.2 % |
| Log files | 54.39 | 115 s | 2.2 s | 41.50 | 122 s | 7.3 s | −23.7 % |
| Silesia | 46.43 | 78 s | 3.1 s | 46.39 | 13 s | 2.5 s | −0.1 % |
| enwik8 | 23.65 | 83 s | 1.4 s | 23.88 | 11 s | 1.6 s | +0.9 % |

The model files were decoded by 7-Zip to nowhere, which checks its CRC
and is not a byte comparison. RAR and zip have not been measured.

**A native Windows binary.** `hz.exe` is the same C++ program built for
64-bit Windows: one statically linked file with zstd, liblzma and zlib
inside, cross-compiled on Linux with zig. Archives are the same bytes in
the same format in both directions; all that knows which system it is on
is `src/cpp/os.hpp` and its two implementations. An unpack on Windows
refuses the names only Windows can be led astray by — `\` and `:`,
trailing dots and spaces, devices such as `CON` and `NUL`, two names
that differ only in case, and short names where the archive creates
links. It has been tested under Wine 10 (`tests/windows.sh`, 27 checks:
both directions in all four modes, pipes, names that are not ASCII,
twenty hostile archives). **It has not been run on a real Windows
machine**: links on NTFS, junctions, a real console and a file system
that itself folds case are untested.

**Licence.** The tree is GPL-2.0-only; Fast LZMA2 is
vendored under its BSD/GPLv2 dual licence.

## 5. Correctness

### 5.1 Restoration

Recursive diff answers a weaker question than H2 requires: it compares
contents of files that exist on both sides, but is blind to permissions,
timestamps, empty directories, and entries silently dropped.
`tests/restore.py` therefore computes a complete fingerprint —
SHA-256, mode, mtime in nanoseconds, link target, entry type — before
packing and after unpacking, requires identity, and verifies that the
archive register's entry count matches the tree's.

<!-- ÅTERSKAPNING -->

| corpus | files | register entries | SHA-256 equal | mode and times equal | hard links left | deviations |
|:--|--:|--:|:-:|:-:|:-:|:--|
| gif | 105 | yes | yes | yes | no | none |
| arkiv | 133 | yes | yes | yes | no | none |
| logg | 76 | yes | yes | yes | no | none |
| film | 67 | yes | yes | yes | no | none |
| png | 4,618 | yes | yes | yes | no | none |
| foto | 1,143 | yes | yes | yes | no | none |
| kod | 5,974 | yes | yes | yes | no | none |

Damage tests on the archive from corpus **gif**:

| damage | outcome | passed |
|:--|:--|:-:|
| magin bytt | rejected | yes |
| byte i blockkropp | rejected | yes |
| sista kilobyten bort | rejected | yes |
| registerpekaren noll | rejected | yes |
| en byte i registret | rejected | yes |

<!-- SLUT ÅTERSKAPNING -->

In addition, `tests/test-all.sh` exercises edge cases — empty files,
duplicates, relative, broken, and directory-targeting symlinks, filenames
with newlines and non-ASCII, permissions 400–755, timestamps in 1985 and
2031 — in every mode, requiring full metadata identity. The suite
comprises 44 tests and passes without exception.

The edge-case suite, however, only exercises the cases someone thought of.
`tests/random-trees.py` exercises combinations nobody thought of: randomised file
sizes, file types, duplicate patterns, permissions, times, names and
symlinks, with real PNGs and JPEGs from the corpus mixed in, each round being
a full round trip in every mode plus the archive's own check. **400 rounds
(seeds 5,000–5,399) came back bit-exact, zero deviations.** A failing round
prints its seed so the fault can be reproduced exactly — and that mechanism
is what caught the build fault in section 6, item 4, on its first round.

### 5.2 Damage tolerance

An archiver that returns incorrect data without a failure indication is
worse than one that refuses: the former is discovered only at use. Five
damage classes were injected into a healthy archive; the requirement is
rejection or provably intact output, never silent corruption.

| damage class | outcome |
|:--|:--|
| replaced magic | rejected |
| bit flip in block body | rejected |
| truncation (final 1,024 bytes) | rejected |
| zeroed register pointer | rejected |
| bit flip in register | rejected |

### 5.3 Version compatibility

The C++ implementation (section 6) reads the Python implementation's
archives (JSON register, 8-byte hash prefix) bit-exactly, including PNG-
and JPEG-transformed objects; this is part of the test suite. The reverse
is unsupported: the v2 register is binary, and the Python implementation
is retired.

**Register version 3 (2026-11-18).** The register now carries three changes,
all made so that the archive would come out smaller than the best
established tool's on file-rich trees:

| change | why | gain on the code corpus |
|:--|:--|--:|
| object hash 16 → 4 bytes | the hash is used by `-t` to detect mis-assembled content, and 32 bits suffice for that; bit errors are already caught by the blocks' CRC64/xxhash. Hashes are random and therefore incompressible | 70,776 bytes |
| time as epoch seconds instead of an ISO string | 5 bytes instead of 20 | 15 bytes |
| the register is compressed with whichever of xz and zstd is smaller | the register is text and numbers; xz handles it better, but its container is ~60 bytes against zstd's ~13 and therefore loses on small archives | 12,005 bytes |

The register went from 239,049 to 153,596 bytes — from 2.76 % of the archive
to 1.79 % — and the whole archive from 8,675,609 to 8,578,823 bytes. **Reading is backward compatible:** v1 (JSON), v2 (16-byte
hash, zstd) and v3 are all read by the same binary, and which compressor the
register used is decided by the stream's own magic rather than by the version
field, which sits inside the compressed register. The reverse does not hold:
an hz built before 2026-11-18 cannot read a v3 archive. The test suite
covers all three versions.

**2.4 (2026-12-24).** The format is unchanged: an xz block written by
the fast encoder is an ordinary `.xz` stream under the old codec name,
and an x86-filtered block (`xz9e-x86`) names its filter in the stream,
so liblzma undoes it in every version that reads xz. Archives written
by 2.4 unpack identically with 2.0 and 2.3.2, the portable Python tool
reads their xz blocks, and archives written by 2.0 to 2.3.2 unpack
identically with 2.4 (the suite, 134 checks).

### 5.4 The evaluation's own error source: a living corpus

During the re-measurement on 2026-11-18, two rows reported "SKILJER" on the
`kod` corpus — the recursive comparison found three files that did not come
back identical. The fault was not in hz.

`corpus/build-corpus.py` **hard-links** rather than copies, to save disk. The
file in `corpus/kod` is therefore the same inode as the file in the live
working tree, and that holds for nearly everything:

| corpus | files with more than one link |
|:--|--:|
| kod | 5,971 of 5,974 |
| png | 4,618 of 4,618 |
| foto | 1,143 of 1,143 |
| gif | 105 of 105 |
| film | 67 of 67 |
| arkiv | 131 of 133 |
| logg | 0 of 76 |

The three files sat in `corpus/kod/ullabella/`, and their mtimes fell between
the compression and the comparison: someone saved in another window while
the measurement was running. Fifteen files in the corpus had changed during
the preceding two hours. The archive was therefore flawless; it was the
corpus that had moved.

The log corpus has always been copied for exactly this reason — it says so in
`build-corpus.py`'s own header: *"unpacking makes every comparison
meaningless"*. The conclusion applies to every corpus, not only to logs. Two
remedies:

1. `benchmark/measure.py` now takes a cheap fingerprint of the corpus (path,
   size and mtime per file, no content read) before and after each
   measurement, and writes the field `korpus_stabil` into the result. A
   measurement during which the corpus moved is invalid and must be repeated
   — not interpreted.
2. `corpus/build-corpus.py --kopiera` builds the corpus from real copies
   instead of hard links. It costs roughly 2.3 GiB of disk and makes the
   corpus hold still.

The two rows were re-measured on a stable corpus and are bit-exact. But the
consequence is broader than two rows: **every figure in this report measured
before that day rests on a corpus that could move.** That the fault has
surfaced only once, in a comparison that caught it, is an argument that the
test suite is correctly built — not that the corpus was.

## 6. Implementation

During the evaluation, hz was rewritten from Python into a standalone
C++17 binary (367 kB, 318 kB stripped): hzcm and hzjpg are linked in and executed as worker
processes via `/proc/self/exe`, zstd/xz/zlib are called as in-process
libraries, and `liten` is the default mode (it was until 2.3; see 4.11). Compression results are
equivalent within sampling noise (the codecs are the same libraries); the
difference is the time profile wherever Python participated per file:

| data point | Python | C++ |
|:--|--:|--:|
| code, mode `snabb` (5,974 files) | 2.7 s | 0.8 s |
| gif, mode `snabb` | 0.6 s | 0.1 s |
| 516 JPEG transforms | ≈8 s | 2.8 s |
| photo, unpack (1,143 transformed) | 7.8 s | 17.4 s |

The remaining regression on photo unpacking stems from worker-process
startup cost per image and is the single point where the Python
implementation's process pool was faster.

The port exposed four defects of the kind that only manifest under
concurrency or format migration, documented here for their generality:

1. **Allocation between `fork` and `exec` in a threaded process.** The
   child inherits lock state from threads that do not survive the fork; an
   allocation in the child can then block permanently. Symptom: workers at
   0 % CPU for 84 minutes. Remedy: the argument vector is built before
   `fork`; between `fork` and `exec` only async-signal-safe calls occur.
2. **File-descriptor inheritance between parallel workers.** A child
   forked while another thread's pipes are open inherits them too; the
   peer's read end then never sees EOF. Remedy: `pipe2(O_CLOEXEC)`.
3. **Hash length in the v1 register.** The Python register stores the
   first 16 hex characters of the object hash — 8 bytes. A reader
   comparing 16 bytes rejects healthy archives.
4. **Incomplete header dependencies in the build.** The object-file rule read
   `%.o: %.cpp src/cpp/hz.hpp` and therefore tracked a single header. A
   field added to `struct Val` (arkiv.hpp) rebuilt `huvud.o` and `arkiv.o`
   but not `yta.o`, and the binary was linked from object files that
   disagreed about the struct's layout. The result was a binary where
   `hz packa` worked flawlessly while `hz -t` crashed with SIGSEGV — no
   compiler warning, no link error. The fault was found by
   `tests/random-trees.py` (section 5) on its first round and is the clearest
   illustration of why the randomized test exists: it exercises the whole
   surface, not the path one happens to use by hand. Remedy: dependencies
   are generated by the compiler (`-MMD -MP`) and included in the Makefile.


**The codec layer, 2026-11-18.** Six changes, all with measurements in 4.2,
4.5 and 5.3: LZMA's dictionary is scaled to the block instead of being
`preset 9e`'s fixed 64 MiB; the dictionary never exceeds the block and is
further shrunk until it fits free memory divided by the number of concurrent
encoders; `pb = 0` is tried as a variant for data without a word length; the
codec probe is run per content class instead of per block; the cheap step of
the opaque two-step rule is `zstd -3` instead of `zstd -19`; and in mode
`liten` the choice is re-tested on the whole block when the sample's margin
was thin. The register is version 3 (5.3). All changes are backward
compatible for READING — v1, v2 and v3 are read by the same binary — but a v3
archive cannot be read by an hz built before that day.

5. **The boundary of the self-check, and three faults that lived outside
   it.** A code review by Ted Lyngmo on 2026-11-18 found three flaws that
   neither the test suite, the reconstruction tests nor the randomised test
   could see, and they shared one cause: those tests pack and unpack ON THE
   SAME MACHINE, in a successful flow, with readable files and free disk.

   *The PNG recipe is not portable.* The recipe is four zlib parameters, and
   the assumption that they determine the output stream does not hold — the
   output depends on the implementation, and zlib-ng produces different
   bytes than zlib. An archive packed against one could not be unpacked
   against the other. Fixing it revealed something worse: `png_aterskapa`
   copied the skeleton's CRC straight into the output, so a stream of the
   right LENGTH but the wrong bytes would have produced a PNG with wrong
   image data and a correct-looking CRC — silent corruption. Each IDAT chunk
   is now verified against its CRC, the recipe carries a behavioural
   fingerprint of the deflate engine (fixed probe string, crc32 of the
   output), and on a miss the level, memory level and strategy are searched
   again; the window is not varied, as it is stated in the file's own zlib
   header. If the stream still cannot be reproduced, hz refuses with both
   fingerprints in the message. What remains is that a PNG-heavy archive may
   need a machine with the same engine — that is the format's price and it
   belongs where it can be seen.

   *Write failures caused silent data loss.* No write in the archive path
   was checked, and the gzip surface deletes the source after a successful
   pack. A full disk therefore produced a truncated archive, exit status 0
   and a deleted original. Every `fwrite`, `fflush` and `fclose` is now
   checked, the file is `fsync`ed before closing, and an archive that did
   not finish is removed. SIGXFSZ is deliberately ignored: gzip dies at 153
   and never cleans up, while hz gets EFBIG and returns 1.

   *An unreadable file killed the process.* `hz a b c` with b unreadable
   escaped through `main` and died in `std::terminate` — SIGABRT, exit 134,
   with a's original already deleted and c never processed. Each operand is
   now caught on its own: warning, the rest are packed, exit status 1. That
   is gzip's contract, measured on the same case.

   All three are regression tests in `tests/flaws.sh`.

**The file names in `src/cpp/` changed language on 2026-11-19.** The text
in this section was written against the Swedish names; the mapping is
huvud→main, yta→cli, arkiv→archive, kodek→codec, omvandla→transform,
trad→tree, sjalv→worker, verktyg→util. The code, the command line and the
README are now English, with the Swedish command names kept as permanent
aliases — so every command in this report still works unchanged.

## 7. Related work

One objection raised in the public discussion of this work belongs in the
report rather than in a comment thread: *every individual method hz uses is
known and has been published for years.* That is correct. The table below
credits each part, and the last column states where hz sits relative to it.

| hz component | known prior art | hz vs. the prior art |
|:--|:--|:--|
| similarity sorting before compression | *Sort Before Compression* (<https://gwern.net/sort>); solid archives in RAR and 7-Zip; lrzip | same idea. hz sorts on content class and extension, and measures the effect separately (7.1) |
| deduplication of identical files | borg, restic, ZFS; content-defined chunking since LBFS (2001) | weaker: hz deduplicates whole files, not chunks |
| deflate stream back to raw data plus a recipe | precomp (Christian Schneider), preflate, reflate | narrower: hz only handles streams zlib itself wrote |
| lossless JPEG recompression | packJPG (Matthias Stirner), Lepton (Dropbox, 2016), brunsli -> JPEG XL | **worse**: hzjpg achieves -15.1 %, published figures for the others are around -20 to -22 % |
| context mixing, logistic mixer, APM/SSE | the PAQ family (Matt Mahoney), lpaq, zpaq, cmix | smaller model: paq8px beats hzcm on enwik8, 15.8 vs. 20.4 MB (3.4) |
| content-aware filter selection per data type | FreeArc (Bulat Ziganshin), zpaq method strings | same thought, different mechanism: hz decides by probing the data rather than by a rule on file type |
| transform verified in both directions before use | precomp and Lepton do the same | same |
| rANS entropy coding | Jarek Duda's ANS; Fabian Giesen's rans_byte (ryg_rans, public domain); zstd's FSE is tANS | tried, measured, removed (see below) |

The figures for packJPG, Lepton, brunsli and paq8px are **published values,
not measured here**; the exception is paq8px on enwik8, which is part of 3.4.

One further candidate was added on request, settled by measurement, and
removed: an order-0, 4-way interleaved **rANS** coder (Duda's ANS in
Giesen's rans_byte construction) was implemented as `--codec rans`,
round-tripped bit-exact, and measured on 100 MB of enwik8 at 63.7 %
against zstd -3's 35.4 % (raw codec speed: 98/97 MiB/s encode/decode
against zstd's 62/238). A pure entropy stage has no match finding, so it
cannot beat candidates that do — the probe already carries ANS inside
zstd, whose FSE stage is tabled ANS behind an LZ front end. Keeping a
codec no probe will ever choose is weight, not capability, so the code
was deleted the same day; it remains in the git history, and this
measurement remains as the answer to "why not rANS?". The one place the
construction could still earn its keep is as a wide interleaved entropy
stage after the GPU LZ77 (section 8) — future work, should the GPU track
ever reopen.

What remains as this project's own is therefore not an algorithm but three
things: that the parts sit in one tool with one archive format and one
reconstruction guarantee; that the choice between codecs is settled by
probing the data rather than by following the file extension; and the
evaluation in this report, including the counter-instance it found and fixed
(4.2). hz does not beat information theory, and does nothing nobody has
done: it packages known technique and reports what the packaging is worth.

### 7.1 How much comes from the sorting?

The question cannot be answered one archive at a time, because the tricks are
measured together. `experiment/ablation.sh` therefore holds the **compressor
constant** — the same `xz -9e`, the same 64 MiB dictionary — and enables one
trick at a time via the flags `--utan-sortering`, `--utan-klassning`,
`--utan-dedup` and `--utan-omvandling`. The `kod` corpus is 55 MiB and fits
entirely inside the dictionary on every row, so window size is not a free
variable: what differs between rows is the ordering and nothing else.

This ablation was run against the 55 MiB `kod` corpus of November, not the
66 MiB one measured elsewhere in this report, and it has not been repeated.
That is deliberate rather than overlooked: the experiment holds the
compressor constant to isolate the ordering, so it says nothing about the
context mixers and nothing the ladder could change. Its figures should be
read against each other, not against section 3.

<!-- ABLATION -->

**Ablation, corpus `kod` (55 MiB), codec `xz -9e` throughout.** The whole
corpus fits inside the dictionary (64 MiB), so the compressor sees every file
from every other file on every row:

| step | bytes | vs. tar | the step itself |
|:--|--:|--:|--:|
| tar in directory order (no hz) | 8,611,308 | ±0 | — |
| hz, all tricks off | 8,673,944 | +0.73 % | +0.73 % |
| + one block per content class | 8,673,942 | +0.73 % | -0.00 % |
| + sorting within the class | 8,676,765 | +0.76 % | +0.03 % |
| + deduplication | 8,675,644 | +0.75 % | -0.01 % |
| + transforms | 8,675,644 | +0.75 % | ±0 |

**Ablation, corpus `png` (431 MiB), codec `zstd -19 --long=27` throughout:**

| step | bytes | vs. tar | the step itself |
|:--|--:|--:|--:|
| tar in directory order (no hz) | 264,771,708 | ±0 | — |
| hz, all tricks off | 268,949,955 | +1.58 % | +1.58 % |
| + one block per content class | 268,949,973 | +1.58 % | ±0 |
| + sorting within the class | 268,949,972 | +1.58 % | -0.00 % |
| + deduplication | 258,596,586 | -2.33 % | **-3.85 %** |
| + transforms (png/jpeg) | 227,591,646 | **-14.04 %** | **-11.99 %** |

The result is clear and partly uncomfortable. **Sorting measures ±0 on both
corpora**, and so does class blocking. What does measure is the transforms
(-12.0 % on png) and deduplication where duplicates exist (-3.9 % on png,
where 28.7 % of the bytes are duplicates; ±0 on kod, where 0.7 % are).
hz's own archive layer also costs +0.7 to +1.6 % on the rows where nothing
is enabled — register, block headers, and the fact that blocks are
compressed separately.

Zero is not the same as useless, however, and the cause of the zero is not
the sorting but the corpora: `png` has a single file type, so sorting on
(class, extension, path) yields the order directory order already had, and
`kod` fits entirely inside the dictionary. A real project tree also has its
similarity already grouped per directory — `.py` sits with `.py` in the same
package — so there is no scatter to fix. With `zstd -3` (2 MiB window) on the
same code corpus, sorting even measures slightly negative, +0.14 %: it breaks
up a locality directory order already provided.

`experiment/sorting.sh` therefore constructs the case sorting exists for,
out of exactly the same data: the same 5,974 files from `corpus/kod`, copied
into 200 directories with randomised names (fixed seed), so that directory
order loses all locality while the content is unchanged.

| ordering | `zstd -3` (2 MiB window) | `xz -9e` (64 MiB dictionary) |
|:--|--:|--:|
| tar in directory order | 13,926,644 | 8,977,616 |
| hz without sorting | 13,945,434 | 9,066,545 |
| hz **with** sorting | **12,833,126** | **8,869,852** |
| value of the sorting | **-8.0 %** | **-2.2 %** |

That is the answer, and it concedes the objection: the value of the sorting is
a function of the window and of how scattered the similarity was to begin
with. With a small window and scattered similarity it is worth 8 %; with a
dictionary covering the whole corpus, 2.2 %; on corpora that are already
ordered, zero. hz's measurable gains on the material in this report
therefore come from the transforms, from deduplication where duplicates
exist, and from hzcm in mode `liten` — **not** from the sorting.

```
bash experiment/ablation.sh kod xz9e
bash experiment/ablation.sh png zstd19
bash experiment/sorting.sh
```

<!-- SLUT ABLATION -->

## 8. Limitations and future work

Ordered by estimated return. Items 1–3 and 8–10 come from measurements made
on 2026-11-18 prompted by questions in the public discussion of this work;
they carry a measured value rather than a guess.

1. **Memory scales with the whole tree, not with the block.** Measured on
   Linux kernel 6.12 (1.48 GiB in 86,618 files): peak memory 2.1 GiB in mode
   `normal` and 3.3 GiB in `liten` — 1.4 and 2.2 times the raw data. The
   Python implementation streamed each block to a temporary file; the C++
   rewrite instead holds each block's raw bytes in `Bygge::ra` until the
   block is compressed. The largest tree hz can pack is therefore roughly
   available RAM divided by 1.4, and less for PNG-heavy trees, since an
   unfolded PNG is allowed to be up to 150 times its file size
   (`PNG_UPPBLASNING_TAK`). Remedy: keep `Bygge::ra` in a write-through
   temporary file and stream it back in step 5. This removes the tool's
   hardest limit and is the only item on this list that changes what hz can
   handle at all.

2. **The default mode is the most extreme one.** `liten` is the default.
   Measured (3.2): where `liten` wins on size it costs 50–100 times longer
   unpacking — code 68 s vs. 1 s for a 12 % smaller archive, logs 203 s vs.
   2 s for 17 %, enwik8 135 s vs. 2 s for 14 %, Silesia 101 s vs. 2 s for
   6 %. Where it wins nothing it also costs nothing: on png, foto, gif, film
   and arkiv, `liten` and `normal` are equal in both size and time, because
   the codec probe rejects hzcm on its own. The trade-off is therefore real
   and works as intended; the objection is only that the default makes the
   choice for the user. Worth considering: `normal` as the default, with
   `liten` as an explicit choice. **Done in 2.3 (2026-12-22):** `normal`
   is the default, `smal` and the new `ultra` are asked for by name, and
   each mode is a promise about both directions (4.11).

3. **The small-file floor — and it is the register, not the compression.**
   An empty archive is 175 bytes (gzip: 25), and below roughly 30 kB of
   input hz is larger than `xz -9e`: +14.2 % at 1 kB, +2.9 % at 10 kB,
   -11.8 % at 100 kB, -14.6 % at 1 MiB (the same text file, growing
   prefix). Breaking down a 1 kB case shows where the bytes are:

   | | bytes |
   |:--|--:|
   | hz, whole archive | 791 |
   | &nbsp;&nbsp;of which compressed payload | 616 |
   | &nbsp;&nbsp;of which register and tail | 175 |
   | `xz -9e`, whole file | 696 |
   | &nbsp;&nbsp;of which xz's container (header, block header, index, footer) | ~60 |

   hz's **payload is 80 bytes smaller than xz's entire file** — it is the
   register that loses the race, at three times xz's container. The fat
   entries are the object hash (16 raw bytes, and with a single object there
   is nothing to deduplicate against), the timestamp as an ISO string
   (~20 bytes), class and codec names as strings rather than numbers (~17),
   and the 16-byte tail holding two 64-bit values. Remedy: a compact
   register for single-file archives. That requires a v3 format, making it a
   format decision rather than a code fix: beating xz at 1 kB needs the
   register down to about 60 bytes, and the items listed give roughly half.

4. **The sample's blind spot — measured 2026-11-18, partly remedied.** The
   probe takes 4 MiB as eight disjoint pieces of the block. The
   construction is right for seeing what the data *is* (2.2), but it tears
   apart the long-range structure that distinguishes the codecs: eight
   pieces from separate parts of the block hold no repeats between them. On
   a 120 MiB block from the archive corpus the probe chose `zstd19` and got
   100.13 MiB, while xz with a covering dictionary gave 91.97 — **the probe
   missed 8.2 %**.

   A cheap predictive signal was tried and rejected: `zstd -3`'s ratio on
   the sample against the same ratio on the whole block does differ (1.016
   and 1.025 on two blocks) but ranks them wrongly, so it cannot replace a
   measurement. The remedy was therefore to recompress the whole block with
   xz in mode `liten` when the probe chose something else — but only when
   the probe's margin was thin (below 8 %), since unconditional verification
   took enwik8 from 131 to 259 seconds without saving a byte.

   What remains: `normal` still trusts the probe, and the 8 % threshold rests
   on two data points. A sample that grows with block size is still
   unmeasured.

5. **hzjpg sits below known technique.** -15.1 % against published figures
   of -20 to -22 % for packJPG, Lepton and brunsli (7). The gap is a
   modelling gap: Lepton models neighbouring coefficients in two dimensions
   and across block boundaries, hzjpg in one. Progressive JPEG is also left
   raw.

6. **PNG coverage stops at zlib.** Streams written by zlib-ng, libdeflate or
   Chrome cannot be reconstructed by hz's recipe search. preflate solves
   the general case (7); linking it in widens coverage without touching the
   format.

7. **GIF recompression** (4.4): the same construction as hzjpg, applied to
   the LZW layer.

8. **Chunk-level instead of file-level deduplication.** File level finds
   nothing in rotated logs, disk images and successive versions of the same
   file, where content is shifted. Content-defined chunking has been known
   since LBFS (2001) and is used by borg and restic.

9. **Block size was a compile-time constant** (`BLOCKTAK`, 192 MiB) and is
   now the flag `--blocktak MiB`. The number of blocks governs both
   parallelism (one block is compressed by one thread, and on 24 threads
   half the machine idles when a tree yields eleven blocks) and the ratio (a
   block is the compressor's window). Measured on the PNG corpus in mode
   `normal`:

   | block cap | pack time | archive | vs. 192 MiB |
   |--:|--:|--:|--:|
   | 192 MiB (default) | 261 s | 218,956,236 | ±0 |
   | 64 MiB | 201 s | 221,495,996 | **1.30x faster, +1.16 %** |
   | 32 MiB | 137 s | 231,569,236 | **1.90x faster, +5.76 %** |

   The trade-off is therefore real and mildly convex: the first steps down
   buy a lot of time for almost no size, after which size gets expensive.
   The exception rule for opaque blocks (4.2) remains and is unaffected by
   the flag. Whether the default should change is unmeasured — it depends on
   what one optimises for — but the choice can now be made without a
   rebuild.

10. **Portability.** POSIX dependencies in the C++ part: `fork`, `pipe2`,
    `/proc/self/exe` (four sites), `lstat` (seven), `utimensat`, `dirent`,
    `symlink`. macOS requires `_NSGetExecutablePath` plus `pipe` with
    `fcntl`; Windows additionally requires the worker model to trade
    `fork`/`exec` for `CreateProcess` or threads, and a decision about
    symlinks and permissions. Today: Linux, or WSL2 on Windows.

11. **hzcm on opaque blocks:** mode `liten` sends only text classes to hzcm;
    whether opaque data pays off is unmeasured.

12. **AVX-512 is present in the machine but unused.** hzcm's inner loop is a
    dot product over ten int16 weights per bit plus ten table lookups. VNNI
    could take the dot product, but the lookups are scattered and are likely
    what dominates; this item is last because the gain is unmeasured and may
    be zero.

13. **The corpus is hard-linked to live working trees** (5.4). The
    fingerprint in `benchmark/measure.py` now detects when it moves, but the
    right remedy is to freeze it: `python3 corpus/build-corpus.py --kopiera`,
    followed by a re-measurement of the whole matrix. Until then every
    figure measured before 2026-11-18 carries that uncertainty.
14. **The memory budget is not deterministic.** The dictionary size — and
    with it both ratio and pack time — depends on how much memory the machine
    has free when hz starts (4.5). That makes measurements dependent on
    other load. Remedy: set the budget to a share of the machine's TOTAL
    memory rather than its free memory, and state the share in the report.

15. **The Windows build has only met Wine** (4.12). Links on NTFS,
    junctions, a real console and a case-folding file system are
    untested; nothing here says `hz.exe` is wrong on them, and nothing
    says it is right.

16. **Not every row is a 2.4 row.** `normal` was measured again with
    2.4 on all nine corpora and `liten` on source code and Silesia; the
    remaining `liten` rows are 2.1's and the `snabb` rows 2.0's to
    2.3's, on unchanged corpora. The context mixers did not change in
    2.4, so the sizes stand; the times were taken on other days.

17. **Against 7-Zip the time axis is lost on four corpora** (3.9).
    `normal` answers it on text by being a third to an eighth of the
    time for under 1 % more bytes, but on PNG and archives hz is both
    the smaller and the slower: the PNG transform's recipe search and
    the whole-block xz pass cost 121 s and 107 s where 7-Zip takes 31
    and 57. RAR and zip are not measured at all.

Outside the evaluation: git packfiles (the same recipe approach as PNG,
untested) and the GPU mode — measured separately, with the conclusion that
LZ77 matching is accelerated 2.5 times but that serial entropy coding bounds
the whole (Amdahl; see README).

## Appendix A: Reproduction

Source code and all measurement data are published at
<https://github.com/hugowikstrom/hz>. Dependencies: g++ (C++17),
libzstd-dev, liblzma-dev, zlib1g-dev; for the reference measurements also
gzip, pigz, bzip2, zstd, and xz.

```bash
git clone https://github.com/hugowikstrom/hz && cd hz
make                                                  # builds hz, hzcm, hzjpg
python3 corpus/build-corpus.py gif film arkiv logg     # local corpora
export NVPACK_SCRATCH=$PWD/.scratch
python3 benchmark/measure.py <corpus>                   # archive level, per corpus
python3 benchmark/standard-corpus.py silesia enwik8      # codec level, one thread
python3 tests/restore.py gif arkiv logg film png foto kod
bash tests/test-all.sh                               # edge cases, 44 tests
python3 tests/random-trees.py 400                         # randomised trees, 400 rounds
bash experiment/kernel-test.sh                           # Linux kernel, md5 before/after (3.7)
bash experiment/corpora.sh                            # zlib-ng/corpora, eight corpora (3.8)
bash experiment/ablation.sh kod xz9e                  # one trick at a time (7.1)
bash experiment/ablation.sh png zstd19
bash experiment/sorting.sh                          # sorting vs. window size (7.1)
bash experiment/archive-window.sh                      # hypothesis test of 4.2
python3 experiment/duplicates.py
python3 benchmark/measure.py <corpus> '7z -mx=9'      # 7-Zip, one row (2.1)
python3 experiment/dominance.py [--with-7z]           # the verdicts of 3.9
python3 benchmark/overview.py                         # the table against zstd (4.12)
python3 report/evaluation.py                      # fills the tables here
```
