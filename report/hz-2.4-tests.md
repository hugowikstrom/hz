# hyperZip 2.4.0 — test report

*23 December 2026. Machine: Ryzen AI 9 HX 470, 24 threads, 28 GiB of
memory, about 2 GHz, Linux. Every hz archive in this report was unpacked
and compared with its source bit for bit.*

## 1. Summary

| what | result |
|:--|:--|
| the suite, `tests/test-all.sh` | 134 of 134 checks |
| the Windows build under Wine, `tests/windows.sh` | 27 of 27 checks |
| `normal` in 2.4 against 2.3.2 | packs 6 to 47 times faster where xz does the work on text, for 0.5 to 2.1 % more bytes; PNG 0.5 % and the archive corpus 6.9 % smaller |
| six language models, 12.3 GB, `fast`, `normal` and `smal` | `normal` 5.0 % under the best of gzip, zstd and xz, packed in 3 to 43 s a model where they take 23 to 926 |
| programs, 270 files from `/usr/bin` | 2.9 % under 2.3.2 with the x86 filter, in 25 s against 184 |
| smaller and faster than the best of gzip, bzip2, zstd and xz | on six corpora of nine; on three of nine when 7-Zip joins the field |
| archives written by 2.4 | unpack identically with 2.0 and 2.3.2, and the portable tool reads their xz blocks |
| the three review flaws, `tests/flaws.sh` | remain fixed |
| random trees, `tests/random-trees.py 30`, all four modes drawn | 30 of 30 bit-exact |
| the default mode | `normal`: a slow pack, a fast unpack |
| thirteen language models, four modes | the weight coder in every mode; `normal` = `smal` = `ultra` in bytes, 6.0 % under zstd −19 and 4.7 % under xz −9e |
| training data, five files, against `normal` | `fast` +53.6 %, `smal` −6.9 %, `ultra` −16.6 % |
| `ultra` against `smal` | source code −5.7 %, enwik8 −11.0 %, Silesia −2.9 %; unpacks as slowly as it packs |
| 2.2 against 2.1, mode `smal` | the same bytes on eight corpora of nine, packed 1.0 to 1.6 times faster |
| archives written by 2.0, 2.1 and 2.2 | unpack identically with 2.3 |
| archives written by 2.3 in `normal`, `smal` and `ultra` | unpack identically with 2.1 and 2.2 |

## 2. Correctness

* `tests/test-all.sh`: 134 checks — symlinks, åäö and newlines in
  names, timestamps from 1985 and 2031, damaged archives, every codec's
  round trip, the sharded containers of all three context mixers, and
  each of the four modes over one tree. New in 2.3: a GGUF beside other
  files goes to the weight coder in `fast`, `normal`, `smal` and
  `ultra`; the default is `normal` and takes no context mixer; `smal`
  cuts a mixer's block into shards where `ultra` codes it as one stream
  and comes out smaller; JSON lines in `normal` come back. New in 2.2:
  an input on which two of a context mixer's models share a table
  bucket, which the vectorised counter update has to notice.
* `tests/flaws.sh`: the three flaws of the first review, as regressions.
* `tests/random-trees.py 30 --seed 20261231`: thirty random trees in modes
  drawn from all four, packed, unpacked and compared.
* The codec streams of 2.2 against 2.1: all twelve Silesia files through
  DaVinci and through Argus, in the base build and the AVX2 build — 26 of
  26 streams byte-identical. Argus' own matrix: 2 274 of 2 274. DaVinci's:
  396 passed; the one that did not is a 32-bit build this machine has no
  headers for.
* Compatibility: archives written by 2.0, 2.1 and 2.2 unpack identically
  with 2.3. Archives written by 2.3 in `normal` and in `smal` unpack
  identically with 2.1 and 2.2. An `ultra` archive holds a stream at
  level 7 or 8 wherever a block is over 12 MiB; older binaries read the
  level from the stream as 2.3 does.
* New in 2.3.1: the mode is named `smal` (`small` is refused, the
  Swedish `liten` still means it), and tar's way of typing works:
  `hz cf`, `hz xf -C` and `hz tf`, with and without the dash; an archive
  through a pipe, `hz cf - dir | hz xf - -C target`; one file through
  `czf`; and hz as a filter between two tars.
* New in 2.3.2: `hz cf a.hz dir1 dir2 file` puts several members in
  one archive and they unpack side by side into a target that keeps its
  own mode; `hz xf a.hz dir1/x` picks members out by the names `tf`
  prints, from a file and from a pipe, decoding only the blocks they lie
  in.
* New in 2.3.2: three more of tar's flags — `--exclude` with `cf`, and
  `-O` and `--strip-components` with `xf`; two members that would land
  on one name with the components taken off are refused.
* New in 2.3.2, the portable Python tool: it is in the suite for the
  first time. Its archives unpack with hz and `hz --portable` archives
  with it; and it has tar's `cf`, `xf` and `tf`.
* New in 2.3.2, hostile archives: seven archives made to write outside
  their target are refused by hz and by the portable tool with nothing
  written — a `..` in a path, a `..` in the root, a file below a link
  the archive itself creates, the same file spelled `./link/x` and
  `link//x`, a link and a file of one name, and `.` as an entry. **The
  portable tool of 2.3.1 and before unpacked the first three**, having
  no check; **the Linux binary of 2.3.1 and before unpacked `./link/x`
  and the link-and-file pair.** The last four were found by an outside
  review (Codex, GPT-6) of the 2.3.2 changes.
* New in 2.3.2, from the same review: a member keeps the mode and time
  of its directory (they were the scratch link's); `hz -d` asks before
  writing over a member that is there; `tf` and `xvf` name what was
  picked and a name not in the archive is an error; scratch space is
  cleared by system calls, not through a shell.
* New in 2.4, the fast xz encoder: a block of 6 MiB comes back from
  liblzma's encoder, from Fast LZMA2 and from both side by side; the fast
  stream is within 5 % of the slow one and `both` keeps the smaller; the
  portable tool, which knows only Python's `lzma`, reads the block; and
  the same pack twice writes the same bytes.
* New in 2.4, the x86 filter: three programs go out as `xz9e-x86` from
  both encoders, smaller than without the filter, and come back from hz
  and from the portable tool. Every filtered block is decoded once by
  liblzma at pack time before it is kept.
* New in 2.4, the Windows names: backslash, colon, a trailing dot or
  space, the device names and names that differ only in case are refused
  on Windows, and on Linux with `HZ_WIN_NAMES=1`.
* New in 2.4, `hz.exe`: `tests/windows.sh` runs the Windows build under
  Wine 10 against the Linux hz — both directions in all four modes, the
  three command surfaces, pipes, names that are not ASCII, a path of 352
  characters, and twenty hostile archives refused with nothing written.
  **It has not been run on Windows itself**, and Wine cannot show
  symbolic links, junctions, a real console or NTFS's own case folding.
* An archive is the same bytes run to run. Since 2.4 an xz block of
  4 MiB and up depends on `-j` below eight, because the fast encoder cuts
  a block once per thread.
* Compatibility of 2.4: an archive packed by 2.4 in `normal` — its xz
  blocks from the fast encoder, some with the x86 filter — passes
  `hz -t` in 2.0 and in 2.3.2. enwik8 packed by `hz.exe` under Wine is
  the same block, byte for byte, as the Linux build writes, and unpacks
  there.

## 3. The four modes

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

## 4. 2.4: xz on every core

Until 2.4 `normal`'s pack time was liblzma's match finder, one thread.
2.4 writes the same LZMA2 with Fast LZMA2 on every core and wraps it in
an `.xz` container by hand, so the block is an ordinary xz stream under
the old codec name and the format does not change. `smal` and `ultra`
run both encoders and keep the smaller stream. `normal`, measured with
the harness on a machine at load 4 or under (`results/*.json`; 2.3.2 in
`results/fore-2.4-20261223/`):

| corpus | 2.3.2 bytes | pack | unpack | 2.4 bytes | pack | unpack | bytes |
|:--|--:|--:|--:|--:|--:|--:|--:|
| Source code | 9 624 447 | 47 s | 4.6 s | 9 735 995 | 8.0 s | 5.3 s | +1.16 % |
| enwik8 | 24 735 442 | 126 s | 2.0 s | 25 035 314 | 11 s | 1.6 s | +1.21 % |
| Silesia | 48 380 400 | 92 s | 2.5 s | 48 640 688 | 13 s | 2.5 s | +0.54 % |
| PNG | 235 235 738 | 130 s | 8.2 s | 234 028 534 | 121 s | 11 s | −0.51 % |
| Archives | 1 218 897 992 | 11 s | 6.4 s | 1 135 433 683 | 107 s | 50 s | −6.85 % |
| Logs | 42 638 251 | 5684 s | 11 s | 43 511 255 | 122 s | 7.3 s | +2.05 % |

gif, photos and film hold no xz block and are the same bytes as before.
The archive corpus is smaller because `normal` now tries xz over the
whole block where the sample could not rank it, and keeps it where it
wins a percent; it pays on the way back, 50 s against 6. The PNG corpus
is smaller because the dictionary is sized against the blocks that are
in the encoder at once, not against one block a core.

A block of machine code is written with xz's x86 filter where the
sample says it pays: 270 programs from `/usr/bin`, 420 MB, are
92 249 803 bytes in 25 s, against 94 990 519 in 184 s with 2.3.2.

One block through each encoder, eight threads, a covering dictionary:

| input | xz −9e | | Fast LZMA2 | | bytes |
|:--|--:|--:|--:|--:|--:|
| enwik8, 95 MiB | 24 766 756 | 139 s | 25 077 081 | 10 s | +1.25 % |
| source code as a tar, 72 MiB | 9 671 372 | 75 s | 9 787 335 | 9 s | +1.20 % |
| Silesia as a tar, 202 MiB | 48 368 412 | 202 s | 48 613 499 | 19 s | +0.51 % |
| mozilla, 49 MiB | 13 376 240 | 40 s | 13 395 410 | 4 s | +0.14 % |
| dickens, 10 MiB | 2 831 212 | 12 s | 2 868 480 | 1 s | +1.32 % |
| x-ray, 8 MiB | 4 491 264 | 6 s | 4 460 538 | 1 s | −0.68 % |

## 5. Every corpus and model in one table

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

## 6. Language models: fast, normal and smal against gzip, zstd and xz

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

## 7. 2.2: the same bytes in less time

Every codec stream is what 2.1 wrote; what changed is how it is computed
and how the work is spread. Mode `smal`, 2.1 against 2.2 in turn on one
machine, every archive unpacked and compared with its tree (the first
three are means of two rounds, the rest one round each):

| corpus | 2.1 bytes | 2.2 bytes | 2.1 pack / unpack | 2.2 pack / unpack |
|:--|--:|--:|--:|--:|
| `corpus/kod` | 7 529 283 | 7 529 283 | 81 s / 63 s | **52 s / 50 s** |
| enwik8 | 21 508 503 | 21 508 503 | 85 s / 68 s | **56 s / 46 s** |
| Silesia | 40 068 122 | 40 068 122 | 132 s / 108 s | **100 s / 97 s** |
| `corpus/logg`, 1.1 GB | 16 790 577 | **16 037 193** | 516 s / 502 s | **452 s / 407 s** |
| `corpus/png` | 222 103 734 | 222 103 734 | 266 s / 10 s | 266 s / 11 s |
| `corpus/arkiv` | 1 135 031 099 | 1 135 031 099 | 1 068 s / 46 s | 1 058 s / 49 s |

DaVinci and Argus read and train a bit's counters eight at a time and
fetch the next nibble's table rows early; the probe asks four pieces of
its sample at once; all blocks share the cores through one limit; the
shard grows with the archive, from 8 MiB to 32.

## 8. Limits

* `ultra` needs its table again when unpacking: up to 2.4 GiB a block,
  and as many blocks at once as memory lets through.
* A context mixer's stream is one core. `ultra` is parallel across
  blocks only; one 100 MB file is one core for nine minutes each way.
* The times of the model files are one run each and mostly disk: a
  3.5 GB model is written out again in the seconds shown.
* The weight coder is the same in `normal`, `smal` and `ultra`. Nothing
  measured so far finds structure between neighbouring weights that a
  slower mode could use.
* The portable Python tool reads `normal` archives only where the probe
  chose zstd or xz; `hz pack --portable` writes one it reads whole.
* `hz.exe` has been run under Wine only. Symbolic links, junctions, a
  real console and NTFS's own case folding are untested.
* `normal` on source code is 0.7 % larger than `xz -9e` since 2.4, where
  2.3.2 was 0.5 % smaller: the fast encoder's percent, paid for a pack of
  8 s instead of 47. `HZ_XZ=both` buys the bytes back at the old time.
* The timings of 2.4 were taken on a machine other sessions were using;
  each row waited for a load of 4 or under, and the older rows of the
  same tables were not re-measured.
