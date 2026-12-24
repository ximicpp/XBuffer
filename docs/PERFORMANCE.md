# Performance

Published numbers, how they were measured, and their limits. In a ratio of XBuffer to a rival, below 1 means XBuffer
is faster. Compression is never timed; "zstd" sizes are after zstd level 3.

## 1. A realistic character

[`bench/cppcon2024`](../bench/cppcon2024/README.md) (`complexity_bench.cpp`): `RichCharacter`, about 12 KB, 4 levels deep,
373 strings and containers, 16 different shapes. Cloud Xeon (Skylake, 2.19 GHz), GCC 16.2 `-O3`, one core, medians of 9
processes in random library order. Times in ns:

| Library | Send + receive, trusted | New object each time, trusted | Receive, edit, send | Every receiver checks: reused / new | Read and write in place | Wire, raw / zstd (B) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | **1,027** | **1,328** | **1,818** | **3,201** / **3,418** | **509** | 17,224 / 10,969 |
| XBuffer, exactly reserved | 942 | 1,157 | 6,325 | 4,668 / 4,715 | 509 | 16,256 / 10,850 |
| XBuffer, grown without `reserve` | 1,559 | 1,642 | 2,227 | 5,369 / 5,419 | 509 | 20,872 / 11,407 |
| cista offset | 11,250 | 11,223 | 13,451 | 46,404 / 44,202 | 836 | 18,450 / 11,218 |
| cista raw | 12,045 | 11,610 | 13,790 | 41,808 / 38,627 | 721 | 18,450 / 11,190 |
| zpp::bits | 14,143 | 36,971 | 15,429 | 14,143 / 36,971 | 657\* | 11,860 / 9,834 |
| Cap'n Proto | 33,191 | 62,310 | 35,113 | 33,191 / 62,310 | 657\* | 16,384 / 10,777 |
| FlatBuffers | 36,135 | 57,780 | 37,633 | 45,277 / 66,847 | 657\* | 16,416 / 11,544 |
| MessagePack | 55,891 | 76,421 | 60,636 | 55,891 / 76,421 | 657\* | 12,515 / 11,036 |
| Protocol Buffers | 108,441 | 150,721 | 103,785 | 108,441 / 150,721 | 606 | 13,889 / 12,247 |

\* Measured on `std` containers, which these libraries decode into. The first XBuffer row is the layout that
`save_compact()` and `relayout()` write.

- **Read-only `view`**: 249 ns trusted, 1,591 ns with the bounds check; Cap'n Proto, cista and FlatBuffers 10,017 to
  43,395 ns.
- **Time follows bytes, not objects.** From a flat to a nested object of the same size (about 3 KB) XBuffer goes from
  124 to 165 ns and zpp::bits from 5.8 to 12 times XBuffer's time.

The flat `Character` of the CppCon 2024 talk (about 3 KB, same host):

| Library | Send + receive, reused / new (ns) | Read and write, 2024 / tuned (ns) | Wire, raw / zstd (B) |
| --- | ---: | ---: | ---: |
| XBuffer | **121** / **231** | **310** / **123** | 3,160 / 3,023 |
| zpp::bits | 775 / 2,166 | 675\* / 171\* | 2,916 / 2,926 |
| FlatBuffers | 1,311 / 2,518 | 675\* / — | 3,680 / 3,128 |
| cista offset | 1,377 / 1,647 | 597 / 136 | 3,216 / 2,992 |
| cista raw | 1,392 / 1,672 | 541 / 122 | 3,216 / 2,992 |
| Cap'n Proto | 5,202 / 6,007 | 675\* / — | 3,656 / 3,131 |
| MessagePack | 12,335 / 13,374 | 675\* / — | 3,542 / 3,391 |
| Protocol Buffers | 18,840 / 29,132 | 1,100 / 697 | 4,095 / 3,805 |

With the full check XBuffer takes 386 ns reused and 508 ns new. All tables:
[summary](../bench/cppcon2024/results/2026-11-26-realistic/summary.md),
[classic summary](../bench/cppcon2024/results/2026-11-26-realistic/classic_summary.md).

## 2. Message size and long use

Send plus receive of `Character` with its container counts scaled, as a ratio to the fastest of zpp::bits, cista,
FlatBuffers, Protocol Buffers and cereal
([method and data](https://github.com/ximicpp/XBuffer/tree/v2.5.0/bench/premises)):

| zpp::bits bytes | 68 | 100 | 276 | 780 | 2,916 | 11,460 | 45,636 | 729,156 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Trusted | 0.74 | 0.39 | 0.26 | 0.19 | 0.21 | 0.16 | 0.44 | 0.57 |
| Full check | **1.07** | 0.72 | 0.55 | 0.42 | 0.57 | 0.47 | 0.67 | 0.81 |
| Trusted, sender after 100,000 random edits | | | | 0.46 | 0.43 | 0.35 | 0.59 | |
| Full check, sender after 100,000 random edits | | | | 0.71 | 0.63 | 0.57 | 0.75 | |

- The lead is largest from 1 to 12 KB, where everything fits the L1 cache. Only the full check of messages below
  about 78 bytes is slower.
- A buffer edited for a long time is sent as its compact wire, which takes about twice as long as sending a clean one;
  `relayout()` gets the time back.
- The wire is larger than that of zpp::bits: 1.1 to 1.45 times raw, 1.00 to 1.12 times after zstd from 780 bytes on.

## 3. Strategy game server

[`bench/slg`](../bench/slg): login state, deltas per client, a shared map, client orders and players that move between
servers. XBuffer on its trusted links against the strongest of zpp::bits and unchecked cista per cell; a win is below
0.95, a loss above 1.05. **19 cells: 17 wins, 2 ties, 0 losses** (internal build 4.3.0, the last before 2.0.0; the release
check of 2.1.0 gave 18 wins and 1 tie):

| Group | Ratios |
| --- | --- |
| Server to server | Battle 0.396, player migration 0.272, save 0.251, save of changes 0.270 |
| Server sends | Login 0.353, map browsing 0.607, own changes 0.504, view changes 0.752 (peace) and 0.477 (battle), shared deltas 1.001 (tie) and 0.965 (tie) |
| Client receives | The same: 0.369, 0.782, 0.658, 0.913 and 0.715, 0.744 and 0.596 |
| Server receives orders, bounds check | 0.842 |

`tools/perf_gate/repro_scorecard.sh` repeats it ([RELEASING.md](RELEASING.md) section 2a).

**Memory**: the whole run as one process takes 538 MiB, 0.92 times the most frugal rival (Protocol Buffers), with page
tables at 0.42% of that.

**Phone**: on an iPhone 15 Pro Max four cells of the same benchmark against FlatBuffers gave 0.305, 0.179, 0.252 and
0.858 (2026-10, an internal build).

## 4. Trading scorecard

[`bench/hft`](../bench/hft/README.md): ten minutes of the Nasdaq ITCH feed of 2019-01-30, the 64 busiest books in one
shard, in the layout of [TRADING.md](TRADING.md). Judged on instruction counts on a cloud VM:

| Cell | Against | Instructions | Line |
| --- | --- | ---: | --- |
| State update | A hand-written pool in plain memory | 1.227x | 1.25x |
| Late join: snapshot until ready | The strongest library | 0.277x | 0.95x |
| Replica replays the stream | The hand-written pool | 1.242x | 1.25x |
| Checkpoint: save and checked load | The strongest library | 0.102x | 0.95x |
| Fixed-size messages, 1 to 48 per packet | Raw structs with a type tag | 1.003x to 1.042x | 1.05x |

A reader in shared memory reaches its first field in about 40 ns.

## 5. Limits of these numbers

- Two game workloads and one trading workload, with one adapter per rival. Another workload or adapter changes them.
- Times come from cloud machines that are not quiet, and ns differ between CPUs. Compare within one table only.
- `bench/slg` and section 2 reuse buffers with warm caches. Nothing here models a working set of many gigabytes.
- They were measured from 2026-10 to 2026-12 on builds up to 2.1.0. Every release since is compared with the one
  before by instruction counts ([PERF_GATE.md](PERF_GATE.md)).
