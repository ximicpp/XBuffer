# G16 · Reusing empty Stable cache descriptors

Library `144c38427` on codex/g16-stable-density. Windows x64, Core i9-13900K,
MSVC 19.44, C++20 Release. Compare with [the 256 B owner](G16_HOST.md)
at `073b4a302` (evidence `a31a180cf`), G15 Stable `562a88fa8`, G14 slots
`b47043cb6` and main `a1a4bd1eb` for shared interfaces.

**Keep on-demand descriptor reuse.** With 65,536 live defaults,
warm destruction p99 fell 61.05% against the previous G16 across
24 paired processes. It improved in every pair. The measured
warm live memory tradeoff was 0.85 MiB. At the original G15 default,
the cumulative G16 changes cut cold and warm create + destroy time by
18.73% and 51.48% in preallocated host storage.

**Default cold parity with G14 slots remains open.** Cold creation
still pays for sparse page activation. The warm pair also cost 4.04%
more than G14, and the full warm workload cost 26.02% more. A real
256 B maximum beat G14 in both phases. At 960 B, cold performance
depends on the owner array. An exception-on skew regression remains
visible at the whole-batch level.

## Cause and change

During a wave of 65,536 default releases the thread's first owner fills
its hot entry. Saving the other owners takes 512 descriptors, at most
128 mappings per descriptor. Acquisition used to release all but one
descriptor. The next wave had to allocate 511 more. The
[controlled heap experiment](G16_HOST.md#why-the-destructor-has-a-long-tail)
found that repeated descriptor allocation affected the 99th percentile
of groups of 64 releases. Preallocating all 512 for the diagnostic
cut warm p99 by 48% at default limits and 65% at a 960 B limit.
The measured interval excluded setup of that diagnostic bank.

[StableCache](../../xbuffer_virtual_memory.hpp) now reuses descriptors
as they become empty during local acquisition. There is no initial
allocation. This does not change the mapping cache's hit test, limit,
page budget, spill behavior or the safe proxy contract.

* The empty list is local to a thread. Only a descriptor drained to
  zero is eligible. A descriptor transferred between threads goes back
  to the heap when drained. Detached descriptors have no live entries,
  hold no mapping charge and are excluded from cached mapping stats.
* Each library image admits at most 512 such detached descriptors
  across its threads. A single relaxed atomic compare-exchange controls
  admission. If it loses a race or reaches the cap, the thread frees
  the descriptor. Sharing the count never publishes a list pointer.
* The cap is 1,085,440 B on this build (512 × 2,120 B), excluding heap
  overhead and metadata for attached batches. This can raise memory
  during the next live wave. The cap is independent of the 256 MiB
  limit on enabled pages in spare mappings. The thread can retain
  unused descriptors until an explicit trim or its exit.
* Before reuse the caller must still obtain the ordinary mapping budget.
  The first saved owner sets all geometry, including the maximum and the
  reserved size. The batch ignores entries beyond its live count.
  Reuse never assumes the old stride or the same number of open pages.
  Process heap allocation remains the fallback on Windows. The path
  never invokes a C++ allocation handler while saving a mapping.

The [screen](results/g16r/metadata_screen.csv) rotated five builds,
five turns per mode and four waves per process. It paired the median
of the three warm waves per process. The prototypes included separate
pointer and 16-bit offset arrays (`split`), retaining drained local
descriptors (`pool`), both changes (`both`), and one VM allocation per
descriptor (`vm`). At default limits warm p99 of the destruction batches
changed by +7.9%, −38.9%, −23.2% and −11.3% respectively. A separate VM
allocation raised the mean create + destroy pair by 40.2%. The selected
design keeps full-width metadata. The final implementation uses a
single conditional claim and bypasses recycling during explicit trim.
All release measurements below use the final headers.

## Direct effect on release latency

[Matched pairs](results/g16r/descriptor_paired_summary.csv) compare
the uninstrumented executables with and without descriptor reuse.
Each row has 24 pairs across the two exception settings, alternating
which executable runs first. Each process executes four waves.
For the warm measures we take one median of waves 2–4 per process.
The final column includes all four complete waves and one explicit
trim. The earlier [three-wave series](results/g16r/revisions_summary.csv)
uses `grouped` and `range` as the old and new labels and reports each
wave separately.

Destruction p99 is in ns per owner **averaged over groups of 64**.
It is not the latency of a single destructor. Wins refer to warm p99.

| Owners and limit | Warm p99 prior → revised | Change | Wins | Warm create + destroy | Full time including trim |
|---|---:|---:|---:|---:|---:|
| 65,536 default | 310.2 → 121.9 | −61.05% | 24/24 | −2.15% | −2.15% |
| 65,536 at 256 B | 238.3 → 56.3 | −77.57% | 24/24 | −7.49% | −3.14% |
| 65,536 at 960 B | 251.6 → 60.2 | −76.25% | 24/24 | −6.44% | −4.04% |
| 2,048 default | 27.3 → 23.4 | −11.44% | 19/24 | −4.11% | +1.26% |

With no prior wave there is no reusable descriptor. Cold destruction
p99 changed by −1.16%, +3.46% and 0% at 65,536 default, 256 B and
960 B respectively. Cold pair time changed by −2.06%, +3.60% and
−0.28%. At 2,048 defaults the 99th percentile of 32 groups is the
maximum and the four-wave cost including trim increased slightly.
For 65,536 defaults mean warm destruction fell 6.43% with 22 wins.
In the separate three-wave comparison the third-wave pair was 4.65%
faster for defaults, 2.85% slower at 960 B and 6.22% faster at 4,033 B.
Use the improvement in the tail as the principal reason to keep reuse.

## Comparing complete and partial workloads

### Already allocated host array

The [direct G14 default and 256 B tests](results/g16r/slots/repeat_summary.csv)
and [G15 default and G14 960 B tests](results/g16r/repeat_summary.csv)
alternate serially, 12 pairs per exception mode. The cold wave starts
after index setup with no idle mappings. Warm means the third wave.
All 65,536 records are simultaneously live. The pair is create plus
destroy, excluding trim. Full time includes writing and verifying all
records. Changes use the median of within-pair ratios. Reference and
candidate times are separate medians. Each row is its own comparison.

| Reference | Cold pair ns, ref → G16 | Change, wins / 24 | Warm pair ns, ref → G16 | Change, wins / 24 | Warm full change |
|---|---:|---:|---:|---:|---:|
| G15 default | 2,422 → 1,974 | −18.73%, 24 | 380 → 186 | −51.48%, 24 | −40.81% |
| G14 default | 846 → 1,996 | +134.98%, 0 | 180 → 190 | +4.04%, 6 | +26.02% |
| G14, maximum 256 B | 215 → 162 | −25.30%, 24 | 137 → 86 | −34.51%, 24 | −28.95% |
| G14, maximum 960 B | 221 → 233 | +6.96%, 7 | 133 → 103 | −20.69%, 23 | −15.46% |

On default warm hits, creation alone beat G14 by 16.71% (21 wins),
but destruction still took 43.09% longer (zero wins). The middle
half of the pair changes ranged from −0.42% to +13.98%. G14 can move
its default arena. G16 holds its base fixed, reserves 4 MiB including
the 64 B prefix and opens one page initially. At 960 B the cold pair
still has a gap on this entry point.

### Include array allocation and release

The [vector comparison](results/g16r/owner_summary.csv) includes
moving each factory result into the vector and releasing the vector
storage. Each process contributes one cold wave and the mean of two
warm waves. There are 16 timing processes per setting and build.
Memory is observed separately once per mode, before any index or
array allocation. The tables show a vector reserved for 65,536 entries.
Each owner holds a 72 B used image. MiB are process deltas.

| Version and limit | Cold live private | Cold working set | Warm live private | Idle after cold | After final trim |
|---|---:|---:|---:|---:|---:|
| G14 default | 601.75 | 280.49 | 601.75 | 581.71 | 583.71 |
| G15 default | 601.77 | 280.57 | 602.46 | 588.54 | 69.57 |
| Prior G16 default | 533.82 | 276.70 | 534.33 | 519.15 | 5.18 |
| Revised G16 default | 533.82 | 276.71 | 535.18 | 519.14 | 5.40 |
| Revised G16, 256 B | 52.69 | 52.51 | 54.04 | 38.01 | 5.21 |
| Revised G16, 960 B | 84.75 | 84.51 | 86.11 | 70.08 | 5.22 |

Live defaults saved 67.95 MiB against G15 cold. The earlier sparse
index and the smaller host explain almost all that reduction. The
new empty descriptor list cost about 0.85 MiB during warm waves.
Returning all cached mappings does not guarantee that the process
heap immediately returns its own pages.

| G16 limit | Cold pair ns | Warm pair ns | Cold / warm change vs G14 | Cold / warm change vs G15 | Cold / warm change vs prior G16 |
|---|---:|---:|---:|---:|---:|
| Default | 2,066 | 434 | +118.76% / +56.58% | −18.31% / −0.85% | −1.80% / −0.27% |
| 256 B | 213 | 149 | −26.55% / −24.52% | −91.93% / −66.15% | −2.04% / −1.61% |
| 960 B | 281 | 158 | +0.17% / −17.19% | −88.96% / −63.26% | −0.90% / +0.86% |

For the default vector the warm pair beat prior G16 in 8 of 16
comparisons and full time increased 1.54%. With an automatically growing
vector, the default full change was +0.71%. At 960 B it was +4.42%.
The new mechanism targets tail latency. These timings do not show
a consistent gain in mean vector throughput.

If the vector is used for many waves, retaining its host capacity with
`clear()` can matter more than avoiding the factory transfer. See
[the four-way experiment on the prior build](G16_HOST.md#keep-the-array-destroy-its-elements).
A hard maximum is appropriate only if metadata, container slack and
future contents will fit. For example,
`XBuffer<Small>::create(256, stable(960))` permits packing. A small
initial size on its own never reduces the default maximum.

### Scaling and activation

In a [separate sweep](results/g16r/mass_comparison.csv) all six
process orders of the three versions run in both exception modes.
This test preallocates host memory. At 65,536 defaults the third-wave
[full throughput](results/g16r/mass_summary.csv) was 3.19–3.26 million
owners/s for G16, 1.78–2.06 for G15 and 3.84–3.92 for G14. The warm
destruction p99 per owner, from batches of 64, was 171–192 ns for G16,
524–526 ns for G15 and 93–107 ns for G14. At 256 B, G16 reached
7.92–8.30 million owners/s and 45 ns destruction p99.

For the same 4.5 MiB of used images the G16 default reserves 256 GiB
and has 256 MiB open. The 256 and 960 B limits need 32 and 64 MiB of
open data respectively. This corresponds to 1.76%, 14.06% and 7.03%
utilization. Private growth after address index setup, excluding the
host array, was 517.61 MiB on G15 and 517.73 MiB on G16 at default
limits. The main default memory saving comes from the address index
and host array, with essentially unchanged per-arena page costs.

The [isolation control](results/g16r/stride.csv) measured 978 ns to
commit and 819 ns to first-touch a 4 KiB page every 4 MiB. With 32,768
pages the process added about 256.5 MiB private commitment and 128 MiB
working set. This cost is present without any buffer code. A large
reservation alone does not open all pages. The isolated results and
the [earlier overlap experiment](G16_HOST.md#why-sparse-defaults-still-cost-more)
identify the cost of activating scattered pages. They do not prove
that a faster implementation is impossible.

At 131,072 concurrent defaults only 65,537 fit the local cache
including the hot entry. Each repeat has 65,535 misses. The third-wave
pair took 2,356 ns versus 3,884 on G15 and 189 on G14. The [snapshots](results/g16r/mass_mem.csv)
show zero remaining G16 mapped and enabled cache bytes after trim.
At 65,536 defaults G16 took 148 ms to trim against 320 ms for G15.
G14 took 37 ms while retaining 512 MiB of committed storage.
[Single fresh calls](results/g16r/first.csv) had median create times
of 31.95 µs on G16, 27.65 on G15 and 46.90 on G14. The associated
private increases were 28 KiB, 65,672 KiB and 69,768 KiB. This first
call is distinct from cold mass population after index setup.

## Ordinary access and growth tails

The [operation matrix](results/g16r/summary.csv) uses all six orders
of three revisions and four code placements per exception setting.
Median time improved over main in 68 of 68 cells. The reductions for
exceptions off / on were 51.12% / 49.19% for ordinary reads,
89.98% / 89.73% for writes, 62.87% / 62.09% for short strings,
46.27% / 75.61% for `reserve2048` and 22.03% / 20.67% for `lifetime`.
These microbenchmarks include compiler and layout effects.
Six cells were slower than G15. With exceptions off, `hot_edit`,
`reuse2048`, `reuse512` and `reuse64` rose 0.07%, 0.08%, 1.17% and
0.92%. With exceptions on, `reuse64` rose 0.69% and `wire` rose 1.56%.

In the [long-tail study](results/g16r/tail_long_summary.csv) each cell
uses 32 process pairs with 2,048 batches per process. At timer resolution,
median p99 for the individual growth events matched G15 under both
exception settings. Cold was 1.5 µs, warm balanced 0.2 µs and warm
skewed 0.3 µs. Whole-batch p99 changes against G15 for exceptions off /
on were −1.89% / +2.68% balanced cold, −6.64% / −3.65% skewed cold,
+0.68% / +1.38% balanced warm and −2.87% / +7.45% skewed warm.
The last cell had 13 wins in 32 pairs with placement medians ranging
from −15.19% to +12.12%.

An [independent repeat](results/g16r/triple_summary.csv) used both
G16 builds and G15 in all six orders, four placements and two blocks
with exceptions on. At 1,024 appends to nine fields, skewed warm
whole-batch p99 was **5.65% higher than G15** (16 wins in 48),
and 2.23% higher than prior G16 (21 wins). The changes against G15
were +9.40% and +3.06% in the two blocks. The growth event p99
remained 0.3 µs for all three. The regression is observable for the
whole batch and should not be dismissed as a single noisy sample.

This test has one owner live at a time. It uses the single hot mapping
and never needs a second batch descriptor. The [linked images](results/g16r/placement.csv)
have the same normalized instruction listings for `append` across
all three revisions and for `batch` across the two G16 revisions.
The unpadded G16 entry points moved by 32 B. The normalization drops
padding traps and replaces 16-digit addresses in dumpbin output.
This comparison does not prove byte identity or equality of callees.
Regrouping the two G16 builds by actual `batch` address modulo 64
instead of requested padding gave a median p50 change of 0% and p99
of +0.58%. These are secondary comparisons across nonadjacent processes.
The results show sensitivity to placement. They do not fully explain
or eliminate the difference against G15. No library padding was added.

## Verification

The [identity regression](../../tests/test_owner_identity.cpp) keeps a
proxy across trim while the owner lives, checks invalidation on release
and transfers live owners to the parent through worker teardown.
[Refusal tests](batch_failure.cpp) disable new descriptor allocations
and still require complete cache reuse on the second return. The same
test changes from 1 KiB slices to 4 MiB mappings with two open pages
and back. The first test draft assumed that 128 owners always fit.
With 8 KiB open the 512 KiB byte limit binds at 64. The corrected test
uses the two limits, checks exact mapped and accessible totals, then
checks live content after trim. Both exception modes passed the nine
refusal cases plus both geometry transitions under ASan.

[One-thread and eight-thread runs](batch_budget.cpp) used 66,000 and
70,400 live buffers. The test walks every thread's idle descriptor list,
compares the sum with the image-wide count, trims half the workers,
then lets live buffers outlive their creating threads. All ten runs
([exceptions off](results/g16r/budget_off.csv) and
[on](results/g16r/budget_on.csv)) reached 512 detached descriptors,
kept the transferred payloads intact and released the descriptor and
mapping charges after worker exit.

Release CTest passed 346/346. The amalgamation check, Clang-cl, disabled
thread caches, scrub-on-reset and ASan configurations passed. Under
both exception modes, the ASan mixed test covered 100,000 steps with
4,498 undos, 4,617 refusals and 298 reloads. Stress covered 80,000 steps
with 8,907 undos and 1,056 synchronizations. An additional 50,000
mixed replacements, 624,240 six-thread operations, 54 handoff waves
and the [control inventories](results/g16r/retention.csv) passed.

The [18 growth traces](results/g16r/growth.csv) agree with G15.
All [48 pressure cases per Stable revision](results/g16r/pressure.csv)
and [18 boundary cases](results/g16r/range_pages.csv) match prior G16.
At 48 KiB with nine interleaved fields, the balanced case completed
1,038 writes with 55 local moves copying 39,246 B. The 80% hot field
case completed 1,322 writes with 52 local moves copying 21,762 B.
The Stable cases recorded zero whole moves, whole bytes copied or
implicit full layouts. The standard maximum remains 4,194,240 B
and the first 4 KiB page holds 4,032 B after the host header.

All release timings ran serially on CPU 6 after the project builds
and tests stopped. The [machine activity log](results/g16r/activity.csv)
covers the main evaluation through the long-tail phase, excluding the
subsequent independent descriptor and skew comparisons. It measures utilization across
the machine. External processes were active. These results cannot
establish timing on a different toolchain or platform. This cycle
did not test non-Windows systems, 32-bit builds or privileged memory.

## Reproduction

In an x64 Developer PowerShell, start with empty output directories
and the source roots above. The [host study](G16_HOST.md#verification-and-replay)
and [batch study](G16_BATCH_SAFETY.md) give the commands for the other
shared comparisons. Set `$prior` to the 256 B owner revision and
`$candidate` to this revision. Use the same prior binaries for
`compare_ranges.py` and `descriptor_pairs.py`. The earlier heap-bank
diagnostic is specific to the prior revision.

```powershell
$b = "bench/varlen"
python -B "$b/batch_budget.py" budget
python -B "$b/batch_failure.py" refusal
python -B "$b/density.py" old_mass --prepare $g14 $g15 $prior
python -B "$b/density.py" mass --prepare $g14 $g15 $candidate
python -B "$b/host_storage.py" hosts --prepare $g14 $g15 $prior $candidate
python -B "$b/review_stable.py" old_fixed --prepare $g15 $prior
python -B "$b/review_stable.py" fixed --prepare $g15 $candidate
```

Run timed passes serially after building and testing.

```powershell
python -B "$b/host_storage.py" hosts --measure host_data
python -B "$b/descriptor_pairs.py" old_mass mass descriptor_data
python -B "$b/recheck_tails.py" old_fixed fixed skew_repeat
```

Check the archive from the source root with Python 3.11, assertions enabled.

```powershell
python -B "$b/check_metadata.py" "$b/results/g16r"
python -B "$b/check_ranges.py" "$b/results/g16r"
```
