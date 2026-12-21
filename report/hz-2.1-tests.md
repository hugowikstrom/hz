# hyperZip 2.1 — test report

*20 December 2026. Machine: Ryzen AI 9 HX 470, 24 threads, 28 GiB of
memory, about 2 GHz, Linux. Every hz archive in this report was unpacked
and compared with its source bit for bit.*

## 1. Summary

| what | result |
|:--|:--|
| the suite, `tests/test-all.sh` | 104 of 104 checks |
| the three review flaws, `tests/flaws.sh` | remain fixed |
| random trees, `tests/random-trees.py 30` | 30 of 30 bit-exact |
| thirteen model files not seen before | hz `modell` the smallest on all thirteen |
| Llama 3.3 70B, 42.5 GB | −5.32 % in 280 s; zstd −19: −1.86 % in 41 min; xz −9e: −1.64 % in 116 min |
| mode `small`, 2.1 against 2.0 | unpacks 1.9 to 3.7 times faster for +0.4 to +4.2 % size |
| archives written by 2.0 | unpack identically with 2.1 |

## 2. Correctness

* `tests/test-all.sh`: 104 checks — symlinks, åäö and newlines in names,
  timestamps from 1985 and 2031, modes, damaged archives, every codec's
  round trip, the sharded containers of all three context mixers, a
  version 1 container written and read back, a shard size that does not
  match its container refused.
* `tests/flaws.sh`: the three flaws of the first review, as regressions.
* `tests/random-trees.py 30 --seed 20261233`: thirty random trees, packed,
  unpacked and compared.
* Compatibility: archives written by 2.0 with hzcm, DaVinci, Argus and in
  mode `small` unpack identically with 2.1. A sharded archive in the old
  container (33 MiB, version 1) is read by 2.1 and by 2.0. A 2.0 binary
  does not read a sharded block written by 2.1.
* Security: an archive naming `../../x` or an absolute path is refused
  and nothing is written outside the target (fixed on 20 December; builds
  from before that date do write there). 600 damaged archives: no crash,
  no hang, no wrong file.
* The table generators for the README and the report leave both files
  unchanged when run again.

## 3. Model files: thirteen the coder had not seen

Qwen 2.5, SmolLM2, TinyLlama, Llama 3.2, DeepSeek R1, Phi-3 and
Mistral 7B, as GGUF and safetensors, in six quantisations and two
unquantised float types, packed with `hz pack --mode modell` as the coder
stood. zstd is `-19 --long=27 -T0`, xz is `-9e -T0`.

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

"Restores" is the whole unpack: decode, checksum, write. On the ten
quantised files hz removes 4.8 to 8.9 % where the better of zstd and xz
removes 0.3 to 4.5 %; on the three unquantised ones 34 to 35 % against
30 %.

## 4. One model larger than the machine's memory

`llama-3.3-70b-Q4_K_M.gguf`, 42 520 398 816 bytes.

| packer | bytes | saves | pack time | peak memory |
|:--|--:|--:|--:|--:|
| hz `modell` | 40 259 789 526 | 5.32 % | 280 s | 2.4 GiB |
| zstd −19 −−long | 41 729 279 849 | 1.86 % | 2 483 s | |
| xz −9e | 41 821 459 220 | 1.64 % | 6 932 s | |

hz unpacked it in 412 s with 1.1 GiB of memory, and `cmp` found the
result identical. That is 98 MiB/s where files that fit in memory restore
at around 900: the likely reason is the disk taking 42 GB on a machine
deep in swap, but the decoder was not timed apart from the write on this
file. The zstd time was partly taken with the test suite running beside
it.

## 5. Speed of mode `small`: 2.0 against 2.1

2.1 cuts every block larger than 8 MiB into independent 8 MiB shards
(2.0: 32 MiB, and only from 64 MiB up) and probes its three context
mixers at the same time. Machine otherwise idle.

| corpus | 2.0 bytes | 2.1 bytes | | 2.0 pack / unpack | 2.1 pack / unpack | pack | unpack |
|:--|--:|--:|--:|--:|--:|--:|--:|
| enwik8, 100 MB | 20 637 405 | 21 508 503 | +4.22 % | 189.7 s / 141.7 s | 66.3 s / 42.8 s | 2.9× | 3.3× |
| Silesia, 212 MB | 39 898 459 | 40 068 122 | +0.43 % | 259.3 s / 213.4 s | 138.6 s / 109.9 s | 1.9× | 1.9× |
| source code, 69 MB | 7 371 979 | 7 529 283 | +2.13 % | 253.0 s / 202.9 s | 81.2 s / 55.4 s | 3.1× | 3.7× |

What a shard costs against one stream over the same bytes:

| shard | wikitext, DaVinci | wikitext, hzcm | four kinds of file, DaVinci / hzcm | x86 binary, hzcm |
|:--|--:|--:|--:|--:|
| 16 MiB | +1.77 % | +1.52 % | +0.07 % / +0.11 % | +0.12 % |
| **8 MiB** | +4.32 % | +3.70 % | −1.44 % / +0.63 % | +0.88 % |
| 4 MiB | +7.28 % | +6.22 % | −1.26 % / +1.19 % | +1.88 % |

A block so large that memory was already the limit gains nothing. A
DaVinci worker reserves 320 MiB for an 8 MiB shard and 368 for one of
32, so the gate admits about as many either way: the 491 MB model
`qwen2.5-0.5b-q4_k_m.gguf` in mode `small` took 728 s to pack and 317 s
to unpack with 2.0 (461 829 363 bytes), 654 s and 327 s with 2.1
(462 121 006 bytes). Mode `modell` packs the same file to 448 911 722
bytes in 13 s.

## 5b. The models again: 2.0 against 2.1

The thirteen files packed with both binaries on the same clock, unpacked
and compared. The weight coder was not changed by the speed work, and it
shows: the sizes differ by a timestamp, the times by the machine's load
(it was nearly out of swap during this run). `zstd -3 -T0` is the fast
reference; zstd −19 and xz are from the first run.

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

All thirteen: hz removes 13.77 % in 191 s, `zstd -3` 7.64 % in 19 s,
`zstd -19 --long` 8.26 % in 28 minutes, `xz -9e` 9.51 % in 79 minutes.

## 6. Tried and not kept

* hzcm built with `-march=x86-64-v3`, `-march=native`, `-O2`: no
  difference. The loop waits on memory.
* Prefetching all of a byte's buckets in DaVinci: 33–35 s against
  34–36 s, inside the noise.
* A lower DaVinci level per shard: 33.9 s against 35.0 s.
* Priming each shard with the block's first megabytes: halves the cost
  on wikitext, makes an x86 binary and a mixed block worse, a quarter to
  a half more CPU.

## 7. Limits

* Modes `fast` and `normal`, the weight coder and a single core of a
  context mixer are as fast as they were.
* Mode `small` was measured again with 2.1 on all nine corpora of the
  main report on 2026-12-21, every archive restored exactly: smaller and
  faster than the best established packer on six of nine (five with
  2.0). The log corpus is 7.5 % larger with 2.1 and no faster, PNG
  1.35 % larger and no faster — the large-block case of section 5. The
  thread sweep of the main report is still 2.0's.
* No comparison with weight-specific packers such as ZipNN.
* The machine was 32 to 36 GiB into swap during the measurements; times
  are noisier than sizes.

The full report is `report/broad-evaluation.md` (section 4.10 for this
release); the raw numbers are in `results/weights.json`.
