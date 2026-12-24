# Performance numbers (2.0.0)

Current published numbers, how they were measured, and their limits. Ratios are XBuffer ÷ rival:
**below 1 means XBuffer is faster**. Compression is never timed; sizes are after zstd level 3.

Names that begin with `internal-` are builds from before the first public release, 2.0.0; internal-4.3.0 is the
last of them. They only say which build a number was measured on ([RELEASING.md](RELEASING.md) section 1). Older
per-release tables (internal-3.0.0 to internal-3.6.0) are in the Git history of this file. The tables were measured on
internal-4.3.0; in the benchmark programs 2.0.0-preview.1 changes machine code only in growth paths that can report a
capacity error, and instruction counts stay within 0.1% of internal-4.3.0 per run and 0.5% per stage
([PERF_GATE.md](PERF_GATE.md)). The trading scorecard (section 5) was measured on 2.0.0, and its cell 6 again on a later main.

| Comparison | Where |
| --- | --- |
| CppCon 2024 `Character`: send + receive, read/write loop, modified buffers | [bench/cppcon2024](../bench/cppcon2024/README.md); summary at the end of section 2 |
| SLG game-server scorecard (release verdict) | Section 1 below |
| Where the lead holds: message size, receiver checks, churned buffers, five rivals | Section 2 |
| Memory, relocation tax, phone | Sections 3 and 4 |
| Trading scorecard: state updates, replay, late join, checkpoints, shared memory, hot path (two report-only rounds) | Section 5 |
| Proxy transactions and growth (2.3.0): cost on existing paths, development record | Section 7 |
| Instruction-count regression gate (not a speed claim) | [PERF_GATE.md](PERF_GATE.md) |

## 1. SLG scorecard (internal-4.3.0)

`bench/slg` (frozen tree, see its `MANIFEST`) models a strategy game server: whole state on login,
per-client deltas, a shared map viewport, client orders going up, and players moving between servers.
Each cell times only data writing, sending and receiving.

| Item | Setting |
| --- | --- |
| Host | Cloud Intel Xeon @ 2.10 GHz, 4 cores, pinned to CPU 2, GCC 16.2 `-O3`, libstdc++; quiet machine (load average ~1.0) |
| Tree | `c210e09e` (release candidate; the release commit changes only the version and documentation) |
| Command | `tools/perf_gate/repro_scorecard.sh` (`ZSTD=1`, [RELEASING.md](RELEASING.md) section 2b) |
| Samples | M scale, one process per format, 8 interleaved batches × 21 cycles, seed 20261021, geometric mean over batches |
| Trust model | XBuffer `xbuffer_trusted` row; rivals zpp_bits (`v4.7.6`) and `cista_unchecked` (`v0.16`, plus zpp_bits's shared-encoding approach for the D cells); no rival runs a separate verification pass |
| Verdict | Against the strongest rival of each cell: win < 0.95, tie 0.95–1.05, loss > 1.05 |

**19 main cells: 17 wins, 2 ties, 0 losses.** The ties are DP (1.001 [0.92–1.11]) and DC (0.965
[0.90–1.08]), both against `zpp_bits_dirty shared`. Of the 9 report-only cells, 8 win and UL.send is
0.964 [0.89–1.07]. The benchmark programs run the same machine code as in internal-4.2.0 (asm gate); against
the internal-4.2.0 run on a Skylake host, DC moved from win to tie (0.839) and UPW.recv from tie to win
(0.966), within the host and run variation described below.

| Group | Main cell ratios (÷ strongest rival, batch min–max) |
| --- | --- |
| Server to server | A 0.396 [0.37–0.41], B 0.272 [0.27–0.29], S 0.251 [0.23–0.27], SD 0.270 [0.26–0.29] |
| Server send | L.send 0.353 [0.33–0.41], EB.send 0.607 [0.58–0.65], LD.send 0.504 [0.47–0.54], UP.send 0.752 [0.72–0.79], UC.send 0.477 [0.45–0.50], DP **1.001** [0.92–1.11] (tie), DC **0.965** [0.90–1.08] (tie) |
| Client receive | L.recv 0.369 [0.34–0.45], EBW.recv 0.782 [0.76–0.80], LDW.recv 0.658 [0.61–0.69], UPW.recv 0.913 [0.83–1.01], UCW.recv 0.715 [0.69–0.76], DPTW.recv 0.744 [0.67–0.83], DCTW.recv 0.596 [0.55–0.64] |
| Uplink | UL.recv 0.842 [0.80–0.89]; report-only UL.send 0.964 [0.89–1.07] |

Shared-delta borderline rule ([RELEASING.md](RELEASING.md) section 2c): cells landing in 1.02–1.08 are
re-judged across three `-falign-functions` layouts. In internal-4.3.0 no D cell landed in 1.02–1.08 (DP 1.001,
DC 0.965, DPTW.recv 0.744, DCTW.recv 0.596), so no alignment re-judge was required.

### Reading the scorecard (review of 2026-11-17, updated for internal-4.3.0)

The directions hold: XBuffer leads where encoding and decoding are skipped and pays about 1.0–1.4x
where containers are read and written through relative offsets. How far it leads depends on message
size and on the checks the receiver runs (section 2): the lead is largest at 1–12 KB, not for the
largest messages, and only full validation of messages below about 80 bytes loses, narrowly. Since
internal-4.2.0 a churned sender buffer no longer costs the lead (it goes out compact). These notes change no
verdict.

- **S and SD against zpp_bits include a decode the trusted tier does not need.** The storage process's
  `store_check` (`bench/slg/bench/runner.hpp`) decodes the whole player for a format without a
  stand-alone check, while trusted XBuffer only copies the bytes. On the same basis the ratios against
  zpp_bits (S 0.099, SD 0.184 in internal-4.3.0) are about 1.4–1.5x higher (review of internal-4.0.0: 0.24 instead of
  0.171, 0.41 instead of 0.276). Their strongest rival is cista_unchecked (0.251 and 0.270), so both
  stay wins.
- **UL.recv and UL.send mostly time the clock.** Two `steady_clock` reads per message cost about 30 ns
  on cloud Xeon hosts, which pulls small-order ratios toward 1. In internal-4.3.0 UL.recv is 0.842 [0.80–0.89]
  (win) and UL.send is 0.964 [0.89–1.07] (report only; 0.681 on the internal-4.2.0 Skylake host).
- **The Mac run is against zpp_bits only.** After PR #290 (d13ef15b) the Mac mini scored 18 wins,
  1 tie, 0 losses with zpp_bits as the only rival. cista_unchecked, the strongest cloud rival of six
  cells (B, S, SD, EBW.recv, UPW.recv, UCW.recv), was not run there, so it is not the same measure.
- **zpp_bits always checks bounds.** Receive cells against it compare a checked decoder with XBuffer's
  unchecked trusted tier, as the trust model intends. Equal-check figures: UL.recv (bounds tier), the
  full-validation rows of [bench/cppcon2024](../bench/cppcon2024/README.md) and section 2.
- **UPW.recv depends on the host.** On internal-4.1.0 it scored 0.900 on a 2.3 GHz cloud Xeon and 0.976
  [0.941, 1.012] (tie) on a 2.1 GHz Xeon with 48 KiB L1d; on the internal-4.2.0 Skylake host it scored 0.966
  [0.87–1.08] (tie) and on the internal-4.3.0 host (2.1 GHz Xeon, 4 cores) 0.913 [0.83–1.01] (win).
- **Bytes.** XBuffer's wire carries spare capacity and free blocks: 1.11–1.37x zpp_bits after zstd-3
  (shared deltas DP 0.68x / 1.04x vs `zpp_bits_dirty shared`, DC 0.38x / 1.01x vs
  `zpp_bits_dirty shared`), 1.34–1.54x uncompressed between servers (`A`/`B`/`S`/`SD`). Bytes are report
  only; the wire format is not tuned for them.
- **Defaults.** Measured with the internal-4.3.0 defaults (the same as internal-4.2.0): Wire 3.0 one-image format, `XWireEmission::automatic`
  for churned buffers, hardening switches off, client uplink bounds check on.

## 2. Where the lead holds

[`bench/premises`](../bench/premises/README.md) (2026-11-25, library internal-4.3.0, tree `5a54d9d1`) sends the
2024 `Character` with every container count scaled, from 68 bytes to 729 KB in zpp::bits, on both
receive tiers, from clean and churned sender buffers, against zpp::bits, cista, FlatBuffers, Protocol
Buffers and cereal with the published adapters. Cloud Xeon 2.1 GHz (48 KiB L1d, 2 MiB L2 per core),
GCC 16.2 `-O3`, 31 processes pinned to one core, each cell paired within a process; ratios against the
strongest rival of the tier, medians; [results](../bench/premises/results/2026-11-25/summary.md) with
every interval. XBuffer runs with its defaults (`XWireEmission::automatic`).

Buffer as filled:

| zpp::bits bytes | 68 | 100 | 276 | 780 | 2,916 | 11,460 | 45,636 | 729,156 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Trusted tier | 0.74 | 0.39 | 0.26 | 0.19 | 0.21 | 0.16 | 0.44 | 0.57 |
| Full validation (full-check reload) | **1.07** | 0.72 | 0.55 | 0.42 | 0.57 | 0.47 | 0.67 | 0.81 |

Churned sender buffer (a read/write pass leaves the state unchanged; after random edits every rival
is measured on the same final state; the strongest rival is zpp::bits in every cell):

| zpp::bits bytes | 780 | 2,916 | 5,764 | 11,460 | 45,636 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Wire sent, filled → after one read/write pass | 1,000 → 992 | 3,160 → 3,552 | 6,136 → 6,872 | 11,896 → 13,488 | 46,840 → 53,184 |
| Trusted tier, after one read/write pass | 0.44 | 0.40 | 0.34 | 0.34 | 0.59 |
| Trusted tier, after 100,000 random edits | 0.46 | 0.43 | 0.35 | 0.35 | 0.59 |
| Full validation, after one read/write pass | 0.70 | 0.63 | 0.58 | 0.54 | 0.73 |
| Full validation, after 100,000 random edits | 0.71 | 0.63 | 0.58 | 0.57 | 0.75 |
| Trusted tier, after 100,000 random edits and one `relayout()` | 0.18 | 0.21 | 0.17 | 0.17 | 0.48 |

- **Trusted tier, buffer as filled: a win at every size against every rival**, 0.74 at 68 bytes
  (cista with offsets; 0.70 of zpp::bits) and 0.16–0.21 from 780 bytes to 11 KB. The other rivals are
  further behind (FlatBuffers 0.08–0.32, cista 0.07–0.70, Protocol Buffers and cereal below 0.2).
- **The lead does not grow with size.** Sending and receiving on the trusted tier is two copies of the
  wire plus a few hundred instructions, whatever the fields (cachegrind: 157 instructions per message
  at 68 bytes and 755 at 2.9 KB, against zpp::bits's 680 and 6,264;
  [cachegrind.md](../bench/premises/results/2026-11-25/cachegrind.md)). Up to about 12 KB of wire the
  sender's buffer, the wire and the receiver's buffer fit the 48 KiB L1 data cache and the copies run
  at 36–65 bytes per ns; past 16 KB they slow down, and from about 47 KB every line misses L1 (2,958
  simulated misses per 47 KB message) and they run at 13–21. The rivals spend most of their time per field, so the misses slow
  them proportionally less.
- **Only full validation of very small messages loses, narrowly.** At 68 bytes full validation takes
  1.07 [1.03–1.12] of zpp::bits's time (489 instructions against 680) and crosses 0.95 at 78 bytes
  [75–80] (123 bytes in internal-4.1.0). UL.recv (bounds tier) receives orders of about 76 bytes in zpp::bits
  and wins in the internal-4.3.0 scorecard (0.842).
- **Churn no longer costs the lead.** The default emission sends a buffer that churn has left with
  much free space or spare capacity as its compact wire, with spare kept (a vector of at least 8
  elements keeps size / 8 + 1). After one read/write pass, 100,000 passes, 100,000 random edits or
  containers grown by 0.25 to 8 times their size and shrunk back, the wire is 1.13–1.16x
  `save_compact` without slack, so from 2.9 KB up every churned cell wins on both tiers: trusted
  0.32–0.60 and full validation 0.51–0.76 of zpp::bits (internal-4.1.0 sent the churned image, 1.7–2.2 times
  as many bytes, and scored up to 1.39 trusted and 1.77 full). The compact walk costs time: a churned
  sender takes about twice as long as the same state sent clean (138 ns against 71 ns at 2.9 KB), and
  an in-place `relayout()` ([USER_GUIDE.md 4.4](USER_GUIDE.md#44-a-sender-that-edits-in-place-for-a-long-time-relayout))
  gives a long-lived sender its clean time back (0.17–0.50 of zpp::bits).
- **One small churned case ties with full validation.** Below 16 KiB the image copy is faster than the
  compact walk, so a small buffer goes compact only when its free bytes (and remembered shrinks) pass
  the default's threshold ([USER_GUIDE.md section 4](USER_GUIDE.md#4-saving-and-loading)). At 780
  bytes, containers grown by 0.25 to 1 times their size and shrunk back leave a 2.2 KB image
  (2.45–2.48x compact) that is sent as it is: full validation ties there (0.94–1.00), the trusted
  tier wins (0.40–0.42).
- **A zero-run sender was the slow choice on churned buffers.** `XWireEmission::zero_runs` (removed
  in 2.1.0) always sent the image and scanned it for zero runs, so from 2.9 KB up a churned sender
  took 0.99–9.5 times zpp::bits's time on the trusted tier, where the default took 0.32–0.60 (6,727
  instructions against the default's 2,119 at 2.9 KB after one pass), and after growth and shrinking
  its wire was up to 8 times the default's.
- **Bytes after zstd-3** (report only): 1.45x zpp::bits at 68 bytes (the 40-byte header weighs most
  there), 1.09x at 780 bytes, 1.00–1.03x from 2.9 KB up. A churned buffer goes out compact,
  so after zstd it is the same size as the state sent clean (1.02–1.06x zpp::bits after random edits
  from 2.9 KB up).
- **SLG demo cases with all five rivals**
  ([slg_summary.md](../bench/premises/results/2026-11-25/slg_summary.md); 8 batches, M scale, the
  scorecard's seed, D cells not run, the same host): trusted tier 15 wins, 0 ties, 0 losses (closest
  UL.recv 0.859 against FlatBuffers without the Verifier and UPW.recv 0.894); FlatBuffers, Protocol
  Buffers and cereal are never the strongest rival except FlatBuffers in UL.recv, and in SD on the
  checked tier. With every receiver checking (XBuffer's full-check reload, cista `DEEP_CHECK`, the
  FlatBuffers Verifier): 14 wins, 1 loss (UL.recv 1.26 against zpp::bits: small orders, see above).

### Realistic nested RPG character and the CppCon 2024 `Character` (all 8 libraries)

The original CppCon 2024 `Character` ([bench/cppcon2024](../bench/cppcon2024/README.md)) is
unusually flat: ~80% of its 2,916 `zpp::bits` bytes live in four POD vectors (`items`,
`path`, `attributes`, `skills`), there are only 14 dynamic containers/strings in total
(`name` is an 8-byte SSO string), and the schema has depth 2. Repeating an identical flat
object into pre-warmed `std` containers lets `zpp::bits`, FlatBuffers and cista approximate
bulk `memcpy` with zero heap allocations.

`bench/cppcon2024/complexity_bench.cpp` pairs that baseline with a realistic depth-4 RPG
`RichCharacter` across all 8 original libraries (strings > SSO everywhere, items with
name + affixes + flags, equips with name + creator + attributes + gems + bonuses, skills
with name + effects + tags, quests with title + objectives + descriptions), adding an
L1d-resident iso-byte control (`Flat-3KB` vs `Rich-3KB`), 16-shape `varied_reuse` (fits in
L2), fresh session allocation (`fresh_trusted` and equal-check `fresh_checked`), a
cross-server handoff (`Receive -> Gameplay Mutate -> Send` over 16 varied players), an
in-place nested gameplay tick (`rw_rich`), and read-only zero-copy views.

Host: cloud x86-64 Linux (Intel Xeon Skylake @ 2.19 GHz, 32 KiB L1d / 4 MiB L2 per core),
GCC 16.2 `-std=c++26 -freflection -O3 -DNDEBUG`, pinned to CPU 2, medians over 9
independent processes with randomized library order, compression not timed; includes the
`2.0.0-preview.3` fast paths for `save_verified`, `XReceiver::load` (`try_v_emplace`
NRVO + direct `SlotSlab` copy), the full-check load (`XBuffer<T>::load`), and inline
single-word granule validation. Full tables:
[`bench/cppcon2024/results/2026-11-26-realistic/summary.md`](../bench/cppcon2024/results/2026-11-26-realistic/summary.md)
and [`classic_summary.md`](../bench/cppcon2024/results/2026-11-26-realistic/classic_summary.md).

**Realistic commercial character (`Rich-12KB`, 373 containers/strings, depth 4, ns):**

| Library | Varied RPC (trusted) | Fresh session (trusted) | Hop: recv→edit→send (trusted) | Equal-check varied / fresh | Hop (equal-check) | In-place `rw_rich` | Wire, raw / zstd-3 (B) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer (reserved) | **942** | **1,157** | 6,325 | 4,668 / 4,715 | 10,385 | **509** | 16,256 / 10,850 |
| XBuffer (compacted†) | 1,027 | 1,328 | **1,818** | **3,201** / **3,418** | **3,923** | 509 | 17,224 / 10,969 |
| XBuffer (unreserved) | 1,559 | 1,642 | 2,227 | 5,369 / 5,419 | 6,041 | 509 | 20,872 / 11,407 |
| cista offset | 11,250 | 11,223 | 13,451 | 46,404 / 44,202 | 49,372 | 836 | 18,450 / 11,218 |
| cista raw | 12,045 | 11,610 | 13,790 | 41,808 / 38,627 | 43,045 | 721 | 18,450 / 11,190 |
| zpp::bits | 14,143 | 36,971 | 15,429 | 14,143 / 36,971 | 15,429 | 657\* | 11,860 / 9,834 |
| Cap'n Proto | 33,191 | 62,310 | 35,113 | 33,191 / 62,310 | 35,113 | 657\* | 16,384 / 10,777 |
| FlatBuffers | 36,135 | 57,780 | 37,633 | 45,277 / 66,847 | 46,594 | 657\* | 16,416 / 11,544 |
| MessagePack | 55,891 | 76,421 | 60,636 | 55,891 / 76,421 | 60,636 | 657\* | 12,515 / 11,036 |
| Protocol Buffers | 108,441 | 150,721 | 103,785 | 108,441 / 150,721 | 103,785 | 606 | 13,889 / 12,247 |

† `XBuffer (compacted)` is the default `save_compact()` / `relayout()` layout (`slack_div = 8`,
keeping `size / 8 + 1` spare slots per vector >= 8 elements and canonical preorder blocks).
Exact `reserve(size)` leaves zero headroom in `items`, so inserting a looted item during `Hop`
doubles the 48-element item map and triggers `XWireEmission::automatic` compaction (`6,325` ns
vs `1,818` ns with `slack_div = 8` and `2,227` ns on an organic unreserved buffer). \* Shared
`std` container model.

- **Iso-byte L1d-resident control (`Flat-3KB` → `Rich-3KB`, both fit in 32 KiB L1d)**: XBuffer
  scales only with wire bytes (`124 → 165` ns, 1.34x for 3,160 → 4,384 B). `zpp::bits` widens
  from 5.8x to **12.0x** same-shape (`1,986` ns), **16.9x** on 16 varied shapes (`3,290` ns),
  and **39.3x** fresh (`11,343` ns); `cista raw/offset` from 10.8–10.9x to **18.2–18.4x**;
  `FlatBuffers` from 11.3x to **45.7x** (`50.5x` varied, `57.0x` fresh).
- **Strict equal-check tier (`Rich-12KB`, every receiver validates)**: XBuffer's full-check reload
  / load leads `zpp::bits` by **3.0–4.4x** on varied reuse (`4,668` / `3,201` ns vs
  `14,143` ns) and **7.8–10.8x** on fresh loads (`4,715` / `3,418` ns vs `36,971` ns),
  `cista DEEP_CHECK` by **8.2–14.5x**, `FlatBuffers + Verifier` by **9.7–19.6x**, and
  `Protocol Buffers` by **23.2–44.1x**.
- **Read-only zero-copy `view` (`Rich-12KB`, send + view without unpack)**: XBuffer **249 ns**
  (`view_admit`) / **1,591 ns** (`view_bounds`) vs `Cap'n Proto` 10,178 ns, `cista`
  10,017–10,143 ns / 38,280–43,395 ns, and `FlatBuffers` 22,654 ns / 33,640 ns (nested table
  construction dominates the sender).
- **`2.0.0-preview.3` fast-path A/B** (same Skylake host, 7 interleaved pairs vs `v2.0.0-preview.2`, the parent of these changes):
  `sr_fresh` improved **1.69x** on `Flat-3KB` (`369 → 218` ns; `rx.load` **2.03x**, `212 → 104`
  ns) and **1.59x** on `Rich-3KB` (`416 → 262` ns); the full-check load improved **1.42–1.55x** on
  `Flat-3KB` and **1.20–1.39x** on `Rich-3KB/12KB`; `verify_only` improved **1.17–1.26x** across
  compact and non-canonical graphs.

**Classic CppCon 2024 `Character` (~3 KB flat baseline, same host and 9 processes):**

| Library | Send + receive, reuse / fresh (ns) | Read/write, 2024 / tuned (ns) | Wire, raw / zstd-3 (B) |
| --- | ---: | ---: | ---: |
| XBuffer | **121** / **231** | **310** / **123** | 3,160 / 3,023 |
| zpp::bits | 775 / 2,166 | 675\* / 171\* | 2,916 / 2,926 |
| FlatBuffers | 1,311 / 2,518 | 675\* / — | 3,680 / 3,128 |
| cista offset | 1,377 / 1,647 | 597 / 136 | 3,216 / 2,992 |
| cista raw | 1,392 / 1,672 | 541 / 122 | 3,216 / 2,992 |
| Cap'n Proto | 5,202 / 6,007 | 675\* / — | 3,656 / 3,131 |
| MessagePack | 12,335 / 13,374 | 675\* / — | 3,542 / 3,391 |
| Protocol Buffers | 18,840 / 29,132 | 1,100 / 697 | 4,095 / 3,805 |

\* Shared `std` container model (`—`: fixed IDL or 2024 layout only). Full validation on the
2024 shape: 386 ns reuse (0.50 of `zpp::bits`) and 508 ns fresh (0.23 of `zpp::bits`). After
the read/write churn loop, `XWireEmission::automatic` emits a 3,552-byte compact wire in
333 ns trusted (0.43 of `zpp::bits`) and 476 ns full validation (0.62 of `zpp::bits`).
On the earlier 2026-11-17 Xeon host (48 KiB L1d, 15 processes,
[`results/2026-11-17-first-block/summary.md`](../bench/cppcon2024/results/2026-11-17-first-block/summary.md)),
the same 2024 benchmark measured 83 ns vs `zpp::bits` 340 ns, `FlatBuffers` 614 ns, `cista`
637–639 ns, and `Protocol Buffers` 8,789 ns; read/write was 144 / 60 ns vs `std` 343 / 83 ns
and `cista` 236–259 / 66–67 ns. Protocol Buffers' default `RemoveLast` reuse takes 157 ns on
the Skylake host (77 ns on the 2026-11-17 host), report only; the scored row frees removed
messages with `DeleteSubrange` like every other library. The 40-byte wire header and container
heads make the smallest `Character` 84 bytes larger than `zpp::bits` (29 after zstd-3); this
is by design.

## 3. Memory and relocation tax

- **Memory** (internal-4.3.0, tree `5a54d9d1`, SLG demo cases at M scale, one process per format,
  `slg_bench --mode proc`, built with every rival as in section 2): xbuffer_trusted RSS 538.3 MiB
  (peak the same), 0.92x the most frugal rival (Protocol Buffers 583.9 MiB; zpp::bits 595.8,
  FlatBuffers 595.9, cereal 597.6, cista 698.5); page tables 2.25 MiB, 0.42% of RSS. Both memory gates
  hold (RSS at most 1.10x the best rival, page tables at most 1% of RSS);
  [memory.md](../bench/premises/results/2026-11-25/memory.md). internal-4.3.0 and internal-3.6.0 built the same way
  on one host measured 536.3 and 542.8 MiB; the 663.5 MiB published for internal-3.6.0 came from another host
  and build, so compare RSS within one host only.
- **Relocation tax** (`bench/reloc`, XBuffer container ÷ the std container with the same function,
  Mac M4, last measured for internal-3.3.0): 17 of 19 items within 1.05. The two above are `vec.push_back`
  (each stored element recomputes the data pointer) and `set.erase.fresh` against `flat_set` (bounds
  re-check and slot clearing), both about 1.09–1.12.

## 4. Phone

iPhone 15 Pro Max, SLG M scale, 3.2.x, against FlatBuffers 25.12.19 on the same phone: A 0.305,
B 0.179, C 0.252, D 0.858. Not comparable with any desktop number; Android has no timing.
Method: [DEVICE_TESTING.md](DEVICE_TESTING.md).

## 5. Trading scorecard (two report-only rounds, cell 6 again after the fast path)

[`bench/hft`](../bench/hft/README.md) models the state layer of a trading system on ten minutes of
the Nasdaq TotalView-ITCH feed of 2019-01-30 (09:30 to 09:40, 15.9 million updates), the 64 busiest
books in one shard. XBuffer runs the layout that [TRADING.md](TRADING.md) recommends
(`xo_pool_x19`): one buffer per shard with slot pools and the order-id index `XIdIndex`, reserved
before the open. Replication is replay (TRADING.md section 6): the gateway sends one sequenced stream
to the primary and the replica, and the primary only applies it. The card is judged on instruction
counts on a cloud VM; times are reported only. These are its first two rounds on 2.0.0, which only
report (the lines are what later rounds are judged against), and a third run on main `2fb0f74`,
after the library's fast path for fixed-size messages, which cell 6 needed.

| Item | Setting |
| --- | --- |
| Hosts | Instruction counts (judged): cloud Intel Xeon @ 2.10 GHz, 4 vCPU, callgrind (valgrind 3.22). Times (report only): the same VM, and an Apple M4 (16 GB, macOS 27.2.1) |
| Build | Clang P2996 `d77eff1` `-O2`, libc++; XBuffer 2.0.0 with its defaults |
| Tree | `d2033a6` for round 2 on both hosts. Round 1 ran the same cases from the bench code before `--replay-only`; on the cloud VM its replay rows were run afterwards with it, and the M4's round 1 timed the replay only beside the primary (not shown). Round 3, the cloud VM only: main `2fb0f74` |
| Command | `bench/hft/scorecard.sh --feed L_0930_0940.itch --out OUT --ir`; on the M4 without `--ir` |
| Floor and rivals | The same pool layout in plain memory, written by hand (the floor of cells 1 and 3); zpp_bits v4.7.6, SBE 1.41.0, FlatBuffers v25.12.19 and cista v0.16, each rebuilding its order-id index to be ready (cells 2 and 4); raw structs with a type tag and a byte count that the reader checks (cell 6) |
| Verdict | Against the strongest rival: win < 0.95, tie 0.95 to 1.05, loss above. Against the floor (cells 1 and 3) the line is 1.25x, and against raw structs (cell 6) 1.05x |

| Cell | Judged on | Cloud Ir (judged) | Cloud time, rounds 1 and 2 | M4 time, rounds 1 and 2 | Reading |
| --- | --- | ---: | ---: | ---: | --- |
| 1 State update | per update, no touches, over the pool | 1.227x | 1.126x, 1.125x | 1.079x, 1.071x | within 1.25x; headroom 1.9% (6 Ir per update) |
| 2 Late join | snapshot and ready, warm, over the strongest rival (the pool) | 0.277x | 0.360x, 0.368x | 0.334x, 0.332x | win |
| 3 Replica keeps up | the replay per update, over the pool | 1.241x, 1.242x | 1.081x, 1.256x | -, 1.157x | within 1.25x; headroom 0.6% (2 Ir per update) |
| 4 Checkpoint | save and checked load, warm, over the strongest rival (zpp_bits) | 0.102x | 0.305x, 0.263x | 0.216x, 0.217x | win |
| 5 Shared memory | report only: a lease reader's first field, p50 | - | 40 ns, 38 ns | under 1 µs | report |
| 6 Hot path, feed packets | encode and read per update, over raw | 1.030x (1.060x) | 0.974x, 1.041x | 1.016x, 1.028x | within 1.05x since the fast path; headroom 2.0% (2 Ir per update) |
| 6 Hot path, 1 update per packet | as above | 1.042x (1.075x) | 1.189x, 1.094x | 0.992x, 0.994x | within 1.05x since the fast path; headroom 0.8% (1 Ir per update) |
| 6 Hot path, 48 updates per packet | as above | 1.003x (1.005x) | 0.895x, 0.980x | 1.010x, 1.008x | within 1.05x; headroom 4.7% (2 Ir per update) |
| 7 Correctness | digests, handshake, shared memory, takeover | 7/7 | 7/7, 7/7 | 7/7, 7/7 | pass |

Instruction counts were the same in both rounds (one value where they agree to three places). Cell
6's rows give round 3's instruction counts, with the two rounds' in brackets, and the times of rounds
1 and 2; in round 3 every other cell's instruction counts were those of the two rounds.

- **Cells 1 and 3 are what the buffer costs.** The floor keeps the same records in plain memory
  with its own index; `xo_pool_x19` reads through the buffer's offsets and keeps the index in the
  buffer: 323 instructions per update against the floor's 263. In time the gap is
  smaller (1.13x on the cloud VM, 1.07x to 1.08x on the M4). The replica replays at the primary's
  cost (327 per update), so it needs no more than the primary's update. Both cells sit close to
  their line: XBuffer's instructions may rise 1.9% (6 per update) in cell 1 and 0.6% (2 per update)
  in cell 3 before they cross it, so the card prints this headroom and a regression shows at once.
- **The row with touches decided replay.** The same updates touching what they change cost 823
  instructions (2.55 times the update), and the delta path adds the primary's encode and the
  replica's apply: 7.46 times the replay's instructions in all (report only, in the card's cell 3).
  An order book's updates are cheap and deterministic, so replay is the default and deltas serve the
  cases replay does not fit (TRADING.md section 6). The deltas were 0.51 times the bytes of the event
  stream, and 1.21 times after zstd.
- **Late join and checkpoints win by not rebuilding.** The rivals decode the snapshot and rebuild
  the order-id index; `xo_pool_x19` reloads it (with `admit`, which checks the framing of the bytes,
  and for a checkpoint with the full check) and finds the index in the buffer. Its snapshot is the
  largest: 18.38 MB against 10.44 to 14.24 MB. A checkpoint every 10 s of feed time made 60
  checkpoints, 1,060.6 MB (283.3 MB after zstd); a jump to a random moment (load the checkpoint
  before it and replay) took 10.7 and 14.2 ms at the median, 28.5 and 32.0 ms at most.
- **Shared memory** has no rival library. One writer publishes the state every 10 ms; publishing
  took 2.0 to 2.5 ms at the median on the cloud VM and 0.6 to 1.8 ms on the M4, alone or with
  readers. The M4's clock in this bench counts whole microseconds.
- **Cell 6 passes since the library's fast path for fixed-size messages.** In both rounds on 2.0.0
  fixed-size messages cost 1.075 times the instructions of raw structs at one update per packet and
  1.060 times at the feed's packets, over the 1.05x line, and were level at 48 per packet (1.005).
  The line stayed; the batch checks now decide with one branch and work out a failure's status in a
  cold function (`CHANGELOG.md`), and round 3 measured 1.042x, 1.030x and 1.003x: headroom 0.8% (1
  instruction per update) at one update per packet, 2.0% at the feed's packets and 4.7% at 48. In
  time the M4 measured 0.99x to 1.03x in the two rounds, and the cloud VM 0.90x to 1.19x there and
  1.02x to 1.30x in round 3, whose raw structs alone ranged from 25 to 39 ns per packet across its
  three runs. SBE costs 1.62 to 2.07 times raw.
- **Correctness** in every run: one final digest across every form and case, the handshake refuses
  swapped and renamed fields by name and a widened field as unknown, no torn or stale shared memory
  read, and the replica that takes over equals the primary.

## 6. Limits

- Two game workloads (SLG and RPG `Character` / `RichCharacter`, scaled from 68 bytes to 729 KB in
  section 2) and one trading workload (one shard of one ten-minute feed window, section 5), with one
  adapter style per rival; a different workload or adapter changes the numbers.
- Times on the cloud VM drift between runs minutes apart (the trading replay took 46 to 65 ns per
  update across runs), which is why the trading scorecard is judged on instruction counts and its
  time ratios pair runs that ran next to each other.
- x86-64 numbers come from non-quiet cloud hosts (and absolute ns vary across Xeon SKUs, e.g., 32 KiB
  vs 48 KiB L1d); Mac numbers come from one M4. Compare numbers measured on the same host.
- `bench/premises` and the SLG scorecard measure reused buffers with warm caches; `bench/cppcon2024`
  (`complexity_bench.cpp`) adds 16-shape varied reuse (L2-resident), fresh per-message allocations,
  and mutating server-to-server hops, but does not model multi-GB cold-RAM server working sets. The
  L1 effects of section 2 move with the core's cache sizes.
- A ratio far below 1 says XBuffer leads on this workload, not that the margin holds elsewhere.

## 7. Proxy transactions: cost on existing paths (development record of 2.3.0)

This branch adds proxy transactions (`buf.transact(f)`) and `set_maximum_capacity`, and fixes proxies
that did not touch what they wrote. The new features are opt-in, but a few checks sit on paths that every program takes. This section records what those checks cost and what the
changes fix, as measured when each pull request was merged into the branch. Instruction counts (Ir)
come from callgrind on a cloud x86-64 VM: the `ir` (GCC 16) and `p2996-ir` (P2996 Clang) steps of
`tools/local_validate.sh` ([PERF_GATE.md](PERF_GATE.md)), and GCC 13.3 for the transaction rows.
Times come from one Apple M4.

**Decision (2026-12-18).** The cost below is accepted as measured. There is no compile switch that
removes the checks: transactions and proxy touches work in every build.

**Opt-in: nothing changes until a program uses them.**

| Feature | Chosen by | Without it |
| --- | --- | --- |
| `buf.transact(f)` (experimental, [USER_GUIDE](USER_GUIDE.md) section 3.7) | Calling it | Proxy writes and allocator paths check one pointer (the transaction row below) |
| `set_maximum_capacity(bytes)` (experimental) | Calling it | The maximum stays as created |

**On every program: what it costs and what it buys.**

| Change (pull request) | Cost | What it buys |
| --- | --- | --- |
| Proxies touch what they write when the buffer keeps a touch log (#505) | Without a touch log: one load and one branch per proxy write (until the default-path work below). `XCtl` is `alignas(64)` with a hooks byte (+8 B per control block). Largest stage ratio against its parent: GCC 16 1.0034 (`reloc.hero.mid_insert.ord`), P2996 1.0113 (`formal.retire`) | A `touched_only` sender that wrote through proxies sent nothing, since proxy writes never reached the touch log. Now every proxy write is in the next delta, and a growth move keeps the log |
| Transaction checks with no transaction open (#506) | At most +0.8% Ir against #505 (`edit()`, proxies, proxies with a touch log); on the Apple M4 within run noise (3%). Largest stage ratio against its parent: GCC 16 1.0088, P2996 1.0168 (`reloc.hero.push_back_grow.ord`) | `transact(f)`: several proxy changes commit together or not at all |
| Proxy growth in exception builds checks the room first (#500) | One append: 1,184 to 1,323 Ir (+11.7%) | No throw and catch inside the library on growth: 4 appends 55,384 to 2,588 Ir, 16 appends 348,021 to 9,915, 200 appends 2,836,905 to 118,213. No-exception builds: 1,369 to 1,394 (one append), 11,204 to 11,365 (16) |
| A proxy at the maximum relayouts once before it fails (#500) | Only on a path that used to fail | Map churn through proxies at a 64 KiB maximum, 200,000 steps: 146,650 failures to 0 (21 relayouts) |
| Trusted receivers raise a destination's maximum (#504) | Out of line, only on a path that used to fail with `capacity_exceeded`. Largest stage ratio against its parent: `family.delta.in_family` GCC 16 1.0091, P2996 1.0054 | A trusted receiver whose sender outgrew the maximum keeps up instead of refusing |
| A send makes room for the free directory (#507, also on `main`) | Only when a recomputed free directory finds no room. Every library function: 0 Ir change. The gate's one warning (`slg.B` 1.0052) is in the benchmark's own `std::to_string` and `std::string::reserve` | A buffer could become impossible to send after one small free: a `create(256)` buffer filled by proxies lost its free state for 113 of 118 sizes, and none of them could be sent |

**Cumulative: the branch (`52f8126`) against `main` (`04231cc`).** Both are before #507. Most metrics
are within 1%; these are above it, or the largest of their kind:

| Metric | GCC 16 | P2996 | Where the extra instructions are |
| --- | --- | --- | --- |
| `family.delta.in_family` | 1.0278 (4,320 to 4,440 Ir) | 1.0163 | All in the benchmark's one function (`delta_row`), where the library calls are inlined; not split further |
| `slg.C.replace` | 1.0310 (2,196 to 2,264 Ir) | 1.0189 | `XBufferCore::move_from` checks whether either side has a transaction open (+60 Ir) |
| `slg.B.writeback` | 1.0255 | 1.0190 | `XBufferCore::move_from` (+1,542 Ir) |
| `reloc.hero.push_back_grow.ord` | 1.0088 | 1.0168 | The allocator's block split and size-class insert, which now check for an open transaction (+21,420 of 2,458,962 Ir) |
| `reloc.nested.build` | 1.0071 | 1.0083 | |
| `slg.A.apply` | 1.0054 | 1.0066 | |

**Using a transaction** (modification plus delta publish; W1 two scalars, W2 also a string and a push
or pop, W3 eight appends of a 40-byte item then eight pops; objects of 0.25 KiB to 1 MiB):

| | Cloud Ir (GCC 13.3) | Apple M4 hot | Apple M4 cold |
| --- | --- | --- | --- |
| `transact` / `edit()` + hand touches, W1 | 1.23-1.30 | 1.29-1.34 | 1.01-1.32 |
| `transact` / `edit()` + hand touches, W2 | 1.17-1.25 | 1.22-1.29 | 1.06-1.27 |
| `transact` / `edit()` + hand touches, W3 | 1.44-1.51 | 1.47-1.53 | 1.12-1.56 |
| `transact` / proxies with touches (#505), W3 | 0.64-0.67 | 0.71-0.75 | 0.75-0.97 |

**Default paths after a three-machine test (2026-12-18).** A test of `main` (`a1a4bd1`) against this
branch (`a0133ce`) on two Windows x86-64 machines and a Linux x86-64 VM confirmed the large wins on
growth (8.9 to 45 times with exceptions on: `main` throws and catches inside the library on every
proxy growth) and found three problems. All three are fixed, together with work that brings the
branch's default paths back to `main`'s instruction counts:

1. A proxy append near the maximum was refused although it fit. The room check asked for twice the
   new length plus 24 bytes (5,024 bytes for 2,500 appended to an empty string under a 4 KiB
   maximum), while `XString` grows to the new length or twice its capacity (2,560 bytes). It now asks
   for what the string grows to; with exceptions on, at the maximum the operation is tried as it is,
   as on `main`. Appends of 2,500 to 3,600 bytes under a 4 KiB maximum now succeed in every build
   (on `main` only with exceptions on and a 4,096-byte start).
2. Integer writes through a proxy were slower. Every write loaded the control block's hooks byte
   (#505), and with the hooked path joining the write, GCC could no longer keep the version check out
   of a loop. Control blocks now carry a plain version (the version while no hook is on): a proxy
   write compares only that, as a read does, and every other case (moved payload, touch log,
   transaction, nothing named) goes out of line.
3. Sixteen records appended with enough room were slower with exceptions on: the room check of #500
   replaced `main`'s plain attempt, and #505 added its test. The plain write path and a one-compare
   room check bring it back to `main`.

| Through proxies | Cloud Ir, branch before / `main` | Cloud Ir, now / `main` | Apple M4, branch before / `main` | Apple M4, now / `main` |
| --- | --- | --- | --- | --- |
| 2,048 indexed int writes `v[i] = x` | 1.22-1.57 | 0.88-1.14 | 0.96-1.05 | 0.70-0.76 |
| 2,048 `push_back` | 1.09-1.12 | 0.87-1.12 | 1.06-1.09 | 0.78-0.81 |
| 2,048 `push_back` after `reserve` | 1.10-1.12 | 0.86-1.12 | 1.07 | 0.73 |
| 16 records appended with room, exceptions on | 1.20-1.36 | 0.92-1.06 | 1.10-1.14 | 1.00-1.08 |
| 16 records appended with room, exceptions off | 1.05-1.21 | 0.79-0.93 | 1.02-1.05 | 0.91-0.95 |

Cloud Ir: GCC 16 `-O3` and `-O2`, GCC 13.3 and Clang 18 `-O2`, ranges over the compilers (the
highest "now" values are GCC 16: `-O3` for indexed writes, where `main`'s loop has no version check
at all, and `-O2` for `push_back`). Apple M4: Apple clang 21, `-O2` and `-O3`, exceptions on and
off; the median over five rounds of each run's minimum time (records: 256 buffers timed at once).
A record is `{int64, int32, XString}`, its string 31 bytes.

Writes in a buffer that keeps a touch log or has a transaction open now take their out-of-line path:
2 to 3% more instructions than before this work (step benchmark W1 to W3). A touch list that fills
(25 runs) now joins runs that meet or nearly meet and stays usable instead of comparing the whole
object: eight appends and eight pops per step cost 5.5 to 9.3% fewer instructions with `edit()` and
hand touches or with proxies.

`ir` and `p2996-ir` against `main` (`a1a4bd1`): every metric within 1.4% (GCC 16) and 0.9%
(P2996); the largest is `family.delta.in_family` (4,320 to 4,380 Ir on GCC 16). Against the branch
before (`a0133ce`): `slg.C.replace` and `slg.B.writeback` 0.961, `reloc.hero.push_back_grow` 0.97
(P2996), nothing above 1.0008.

**GCC 16 follow-up (2026-12-18).** Linux servers build with GCC, and two of the cases above still
cost more than `main` under GCC 16: indexed writes at `-O3` (16 against 14 instructions per write:
`main`'s loop has no version check) and `push_back` at `-O2` (19.6 against 17.6; 19.2 against 16.7
with exceptions on). Three changes bring them back:

1. An element path says its element is never at null. GCC could not prove `elements + i` non-null
   and kept a test and a branch in every element write; clang already dropped them.
2. `push_back`'s other path is one out-of-line call that takes the proxy's fields by value and
   returns them. Inline, GCC kept values of the plain path alive for it (two more instructions per
   iteration at `-O2`). After a growth it finds the vector again, so the next push is plain.
3. A push past the capacity whose growth fits in the committed payload grows the vector there (no
   move, no failure possible), as string appends already do. Only a growth that needs room goes out
   of line to make it.

| Instructions per write (cloud Ir) | `main` | after #510 | now |
| --- | --- | --- | --- |
| `v[i] = x`, GCC 16 `-O3` / `-O2` / GCC 13 / Clang 18 | 14 / 17 / 18 / 16 | 16 / 16 / 16 / 14 | 13 / 13 / 13 / 14 |
| `push_back`, exceptions off | 17.6 / 17.6 / 21.6 / 22.1 | 16.7 / 19.6 / 18.8 / 20.2 | 17.2 / 17.1 / 18.2 / 18.5 |
| `push_back`, exceptions on | 18.7 / 16.7 / 20.8 / 21.0 | 19.3 / 19.2 / 18.5 / 19.8 | 17.1 / 17.1 / 18.2 / 18.5 |
| `push_back` after `reserve`, exceptions off | 16.2 / 16.2 / 20.3 / 20.3 | 15.3 / 18.3 / 17.3 / 18.4 | 16.3 / 16.3 / 17.4 / 17.4 |

`push_back` starts from an empty vector (eleven growths in 2,048 pushes). The one case above `main`
is GCC 16 `-O2` with exceptions on from empty (2.4%): `main` grows inline in that build. Sixteen
records appended with room are now 0.91 to 1.03 of `main` with exceptions on and 0.79 to 0.90 with
exceptions off. The arm64 loops (clang) have #510's instruction counts (15 for `v[i] = x`, 18 for
`push_back`, against `main`'s 18 and 22); Apple M4 was not timed again.

**Windows follow-up (2026-12-21).** A test of the branch with MSVC 19.44 (`/O2`) found two things.

1. The headers did not compile on Windows: the touch-list helper `near` (from #510) met the `near`
   macro of `<windows.h>` (minwindef.h, which the library's own lean include brings in). It is now
   `nearby`, and `test_engine_macros` defines the object-like macros of `<windows.h>` as the SDK
   does, so every build catches such a name, Linux included. The `pr` tier's C++20 client column
   had run NDK r29 on a host without MSVC; its report now names the columns it could not run.
2. Sixteen records appended with enough room were still slower than `main` with exceptions on
   (Windows; Apple M4 1.04 to 1.12 in median) and faster with them off, although the instruction
   count was already below `main`'s (MSVC 6,053 against 6,367). With exceptions on, `main` assigns
   the string with no test before it (a failure throws); the branch tests the room first (#500), a
   cost `main` pays only without exceptions. Now a long string assigned to a head without a block
   (an element `emplace_back()` just built, or an inline value) takes a block bumped at the end of
   the payload in the proxy itself: the bump's own test is the room test, and the allocator's owner
   lookup goes (the proxy knows its buffer). The bytes are those of the same assignment through
   `edit()`. A head with a block, a payload with a free block, and a recorded failure take the
   earlier path.

| 16 records appended with room (instructions per call) | `main` | before | now |
| --- | --- | --- | --- |
| MSVC 19.44 `/O2`, exceptions on (single-stepped under wine) | 6,367 | 6,053 | 4,569 |
| Exceptions on: GCC 16 `-O3` / `-O2` / GCC 13 / Clang 18 (cloud Ir) | 2,645 / 2,680 / 2,943 / 3,307 | 2,715 / 2,633 / 2,941 / 3,014 | 2,206 / 2,204 / 2,349 / 2,294 |
| Exceptions off: the same | 3,126 / 3,045 / 3,289 / 3,853 | 2,795 / 2,713 / 2,953 / 3,046 | 2,188 / 2,204 / 2,345 / 2,278 |

On Apple M4 (Apple clang 21; 256 buffers timed at once; the median over six rounds of each run's
median) sixteen records appended with room are now 0.84 (`-O2`) and 0.85 (`-O3`) of `main` with
exceptions on, where they were 1.05 and 1.08, and 0.73 with them off; 0.79 to 0.81 of the branch
before. The 2,048 integer writes are unchanged against the branch before (0.98 to 1.00), 0.66 to
0.79 of `main`.
