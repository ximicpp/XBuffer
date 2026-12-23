# G21 · Fourth candidate and alternating writers

This note preserves the fourth implementation at `4e6120655`. Its
`results/g21/final` directory and references to “final” apply to that
revision. Use [the current report](G21.md) for the later nested
append change, its measurements and the final decision.

Local branch `codex/g21-proxy-layout`, based on G20
`0e8cbf92598a7255cd3d666b933362195dfd1958`.
The additional control is G19 `23d63b996fb510c60ed3def93b60b1d6a901f7a9`.
[Final measurements](results/g21/final) use the fourth implementation.
[Investigation and first three implementations](G21_ANALYSIS.md)
preserves the earlier results through `21da25b90` and links to the
[second candidate](G21_TRIAL.md). Those results have their own G21
columns. Keep each comparison within its run.

## What explains the G20 results?

* The original, exception-enabled, full-program hot proxy regression
  reproduced at **+3.37%** against G19 (previously +3.41%). It persisted
  when run first. In each matched pair, the 219-byte inner loops were
  identical at identical addresses. Relinking **one G20 object** with
  uncalled functions restoring three downstream displacements changed
  the result from +4.43% to −1.67%. The restored link matched all
  1,356 G19 symbol offsets. One displacement came from a trace function
  absent from the timed workload. Surrounding code placement can cause
  the regression even if the loop stays put. The measurements do not
  identify a particular processor event.
  [Original pairs](results/g21/original.csv) ·
  [context](results/g21/context.csv) ·
  [link experiment](results/g21/restore/positions.csv)
* The earlier 11.49% is a ratio of extremes across 33 placements with
  exceptions disabled. One new schedule on the original G20 binaries
  gave 13.37%. At 32 KiB the 16 records occupy 1,656 B, leave 24 B
  free and trigger zero buffer growth. Default capacity has the same
  counts but uses batches of 16 owners instead of 64. Moving the
  caller alone in G20 exposed more variation than moving the first
  allocation helper alone. A 32-byte sweep samples just two residues
  modulo 64, a 16-byte sweep samples four. Addresses, implementation,
  batch size and measurement noise all affect the extremes.
  [Original sweep](results/g21/original/medians.csv) ·
  [G20 crossed controls](results/g20/factor/samples.csv)
* An additional [same-code control](results/g21/pilot/d10/code.csv)
  is useful for interpreting small differences. Letting MSVC decide
  whether to inline `emplace_back` produced identical code section
  hashes for all 34 links of `autoappend` and `both`. On the same five
  shuffled turns the two [32 KiB spreads](results/g21/pilot/d10/medians.csv)
  were 10.38% and 11.31%. Median absolute per-site difference was
  0.44%. Default spread was 9.80% vs 19.23% with a 304 ns maximum
  at +96 B in just one series. This is a short development control,
  not a bound on the noise of longer runs. Forcing the entire append
  or just the first string allocation out of line made the 32 KiB
  median 353 or 338 ns vs 261 ns. A smaller spread alone would have
  selected much slower code.

## Changes and safeguards

1. [Root acquisition](../../xbuffer_buffer.hpp) uses the matching type
   key and existing control, captures the version and uses the known
   first-block offset for both direct and reflected roots. The separate
   first-acquisition path rejects a mismatch before allocating and
   rechecks after a possible allocation handler. Both typed factories
   initialize their result directly in the same private constructor.
   The previous owner benchmark regression led to the
   [factory controls](G21_ANALYSIS.md#second-implementation-and-the-owner-control).
2. [Proxy allocation and assignment](../../xbuffer_proxy.hpp) try an
   in-place overwrite first. A first allocation can use the tail
   immediately when *all* free fragments together are smaller than
   the aligned request. Equality still checks the directory. The
   validated control supplies the live base. The existing slow path
   retains capacity and growth policy checks.
3. The third version passed the above checks but a second vector
   proxy exposed an additional regression. Alternating two writers
   makes the other cached length stale after each push. At
   [33 matched starts](results/g21/alternate/samples.csv), the median
   penalty was **+11.34%** with exceptions, 33/33 slower. The
   unpadded link alone gave +0.40%. Code generation for the mismatch
   and subsequent stores changed even though the new root path was
   outside the loop.
4. The final `push_back` compares the live and cached lengths as
   before, keeps the resolved index in a local, and publishes the
   next length only after writing the element. On a full vector the
   fallback resolves the live length itself. [Three-writer tests](../../tests/test_proxy_limit.cpp)
   cover clearing, refilling, missed updates and growth. No changes
   to proxy invalidation, journal hooks, wire representation, VM
   policy, object sizes or the public API. All padding is confined to
   diagnostic links.

The [integer screen](results/g21/pilot/integers/samples.csv) compared
eight builds, both exception modes, four link positions and five
turns. `g21` is the third implementation, `current` the fourth. The
latter changed the exception-enabled alternating result from +10.36%
to −2.71% vs G20. Always reading the live length improved this case
by 43%, but slowed the no-exception wire workload 9.65%. Adding a
special case for one missed increment cost 3.61–4.63% on reserved
writes. The selected change needs neither a new field nor a new
branch for a particular pattern of use.

## Measurement protocol

Windows 11 x64 build 26300, i9-13900K, logical CPU 6 for timing,
4 KiB pages, MSVC 19.44.35230, C++20 `/O2 /MT /DNDEBUG`, `/EHsc`
or `/EHs-c- /D_HAS_EXCEPTIONS=0 /DXBUFFER_NO_EXCEPTIONS=1`.
Executables ran serially in alternating or shuffled order after
regression testing. [Detailed method](G21_ANALYSIS.md#validation-protocol) ·
[main activity log](results/g21/final/activity.csv) ·
[repeat activity log](results/g21/final/repeat/activity.csv).
Load is machine-wide. Negative time changes favor G21.

## Reliability and code checks

Release CTest passed 346/346. The [27 verification entries](results/g21/final/verification.csv)
include both exception modes for ASan proxy tests, 100,000-step
differential runs, 80,000-step stress runs, 50,000 mixed replacements,
threaded handoffs with 692,832 hits and zero outstanding at teardown,
clang-cl, single-header and cache-disabled tests. Scrub and no-slot
tests also passed with exceptions disabled. The new tests passed
against unchanged G20 too. The matrix covers first acquisition during
root replacement, stale proxies, failure, aliases, rollback and
change tracking. No C++26-only targets or other platforms were tested.

* [Linked loops](results/g21/final/loops.csv) on the successful
  exception-enabled hot increment go from 31 to 21 instructions,
  107 to 70 executed instruction bytes, zero calls on each path.
  The whole backedge span including skipped blocks falls from 219
  to 138 B. These are static counts. Each 8,192-increment batch
  reacquires the root on every increment.
* [Nested traces](results/g21/final/trace.csv) at both initial sizes
  show 17 first allocations, 12 → 2 slow entries, three directory
  searches, identical payloads and identical growth counts. The
  [compiler listing](results/g21/final/shape/shape.csv) for `nested`
  has 659 → 640 lines and 35 → 33 static calls. At all 34 links the
  [caller bytes and address](results/g21/final/shape/linked.csv)
  match the third revision on each side. Outside the caller, changing
  the vector length path changes code sections in 16 of 24 candidate
  operation images. All 30 owner images retain their code sections.
* [144 pressure observations](results/g21/final/pressure.csv)
  match G20 by workload, including both exception modes. With nine
  strings, 31 B increments and a 48 KiB ceiling, Stable accepts
  1,038 uniform or 1,322 skewed writes (80% to the first string).
  Local moves and copied bytes stay at 55 / 39,246 and 52 / 21,762.
  Whole-buffer moves, whole-buffer bytes copied and implicit
  repacks remain zero under Stable. Explicit legacy policies have
  separate rows.

## Hot proxy results

The [full program](results/g21/final/proxy.csv) ran ten turns at each
of four placements, 12 ms per case, exceptions on. Median time per
increment including amortized setup and destruction was 1.3739 ns
for G19, 1.4076 ns for G20 and 1.1889 ns for G21. Ratios below are
medians of paired ratios and need not equal ratios of the medians.

| Comparison | Paired change | Faster pairs | Four placement medians |
|---|---:|---:|---:|
| G20 vs G19 | +2.24% | 8/40 | +2.53, +2.33, +2.40, +1.67% |
| G21 vs G19 | −13.95% | 35/40 | −14.27, −13.47, −14.05, −14.07% |
| G21 vs G20 | **−14.84%** | **39/40** | −15.65, −14.61, −15.15, −15.10% |

This represents approximately 17.4% more increments per second vs
G20. The loop reconstructs the proxy every time. A retained proxy
avoids this acquisition, so the improvement need not transfer to
every kind of field access.

## Placement sensitivity and the regression controls

The primary sweep moves only `nested`. For each site take the median
cost per owner in each shuffled schedule, then the median across the
three schedules (8, 6 and 6 turns). Spread is 100 × (maximum /
minimum − 1) over the sites. The unpadded executable is separate.
All data are retained. The largest machine-wide activity sample
during the primary suite was 54.96%.

| Exceptions off | G20 min / median / max ns | G21 min / median / max ns | Spread G20 → G21 | SD ns | Faster sites |
|---|---:|---:|---:|---:|---:|
| 33, default | 259.50 / 273.32 / 279.73 | 253.25 / 270.75 / 279.13 | 7.80 → 10.22% | 4.98 → 6.70 | 22 |
| 33, 32 KiB | 249.31 / 262.69 / 271.00 | 242.71 / 260.26 / 268.69 | 8.70 → 10.70% | 5.08 → 5.98 | 25 |
| 33, 256 B | 331.93 / 344.80 / 354.28 | 327.77 / 337.18 / 346.36 | 6.73 → 5.67% | 5.17 → 4.01 | 28 |
| 17, default | 253.67 / 266.58 / 274.16 | 249.58 / 264.57 / 272.53 | 8.08 → 9.19% | 5.46 → 7.10 | 11 |
| 17, 32 KiB | 248.22 / 254.72 / 266.83 | 240.14 / 254.80 / 262.55 | 7.50 → 9.33% | 5.69 → 6.83 | 10 |
| 17, 256 B | 322.57 / 335.96 / 342.34 | 321.14 / 327.77 / 333.93 | 6.13 → 3.98% | 5.41 → 3.24 | 14 |

At [32 KiB](results/g21/final/fine/medians.csv) the maximum dropped
2.31 ns and the minimum dropped 6.60 ns. Widening the absolute
range by 4.29 ns added 1.72 percentage points to the spread, the
lower denominator added 0.28 more. The median paired change was
−1.33%, with a worst pair of +3.73%. The unpadded links cost
260.24 → 248.66 ns. Comparing 10.70% to G20's historical 11.49%
would conceal a **2.00 point increase** against the concurrent
control. The absolute maxima improve on these grids, the relative
variation at 32 KiB does not.

* Removing any one of the 20 turns leaves a wider spread, by 0.91 to
  3.24 points. Weighting all turns equally gives 9.48 → 10.44%.
  Dividing by each turn's median before aggregation gives 9.42 →
  10.46%. Replacing only the first schedule with the
  [repeat](results/g21/final/repeat/medians.csv) gives 8.74 → 11.86%.
  Cross-schedule covariance of centered site times grew from 24.05
  to 33.12 ns² in the primary comparison. A repeatable placement
  effect remains.
* The [factor control](results/g21/final/factor/samples.csv) varied
  either the caller or allocation helper in the G21 executable.
  At 32 KiB with batch size 64, caller spread was 9.99%, helper
  spread 1.23%. With batches of 16, 9.87% and 1.69%. With default
  capacity and 16 owners, 9.87% and 1.98%. This separates sensitivity
  to code location from the payload or batch size.
* [Matching caller addresses](results/g21/final/matched/medians.csv)
  by adding a 656 B prefix to the candidate gave 14.65 → 13.52%,
  maximum 291.60 → 279.55 ns, 21/33 faster at 32 KiB and a worst
  pair of +5.70%. At default capacity the maximum rose from 291.67
  to 302.60 ns and spread from 10.89 to 18.90%. [Moving the group](results/g21/final/group/medians.csv)
  of caller and helpers at 32 KiB gave 10.70 → 12.76% with median
  264.63 → 259.64 ns and maximum 281.95 → 274.92 ns.

## Pool, memory and growth

The [forward](results/g21/final/population/times.csv) and
[reverse](results/g21/final/population/reverse/times.csv) runs include
both exception modes and four whole-program placements. Each row
uses 32 paired observations per wave. Times are independent medians
of creation plus destruction in ns/owner. Percentages are median
paired time changes. Full includes writes and checks. Wave 0 is cold,
wave 2 reuses the pool.

| Owners | Limit | Cold G20 → G21 | Pair / full | Warm G20 → G21 | Pair / full |
|---|---|---:|---:|---:|---:|
| 65,536 | Default | 2,023.83 → 2,042.39 | +1.83 / +1.82% | 164.64 → 170.09 | +3.38 / +3.59% |
| 65,536 | 960 B | 240.52 → 234.96 | −0.53 / +0.03% | 100.54 → 104.52 | +0.71 / −0.89% |
| 65,536 | 4,032 B | 530.66 → 545.94 | +2.06 / +2.67% | 106.06 → 108.38 | +1.46 / +0.28% |
| 131,072 | Default | 3,294.12 → 3,330.95 | +0.57 / +0.81% | 184.97 → 176.94 | −0.81 / −0.14% |
| 131,072 | 960 B | 251.04 → 245.43 | −3.32 / −2.18% | 107.06 → 108.53 | +0.17 / −1.12% |
| 131,072 | 4,032 B | 734.74 → 744.25 | +1.46 / +1.23% | 116.46 → 119.14 | +0.60 / +3.02% |

At 65,536, default warm creation alone changed +1.22% and destruction
+2.53%. The two schedules separately gave +3.38 and +4.20% for the
pair. At 131,072, creation changed −0.30% and destruction −3.16%.
The separate paired results varied from −5.91 to +3.21%. The
third version had identical owner code sections and improved warm
pair times by 0.79 and 0.95% respectively. These costs fluctuate
between runs.

To test that difference [adjacent pairs](results/g21/final/population/adjacent.csv)
omit all other capacity controls. Four turns shuffle the sizes,
modes and pads, balancing which build runs first, 32 pairs per
size. At 65,536 the pair / full changes were −1.18 / −0.76% cold,
+4.07 / +1.44% warm. At 131,072 they were −1.08 / −0.77% cold,
+1.47 / +0.66% warm. The smaller population's warm creation and
destruction penalty persisted in both experiments on this build.
Its magnitude varies with the timing context. The change in integer
append cannot explain it via changed owner instructions.

[Memory snapshots](results/g21/final/population/memory.csv) at
131,072 live buffers use 72 B each. Medians are bytes per owner
across three waves, both runs and modes, after acquiring the host
array and index. Mapped costs include spare ranges. Process private
deltas include additional allocator and system charges.

| Limit | Logical | Mapped | Committed / resident | Private G20 → G21 | G21 working set |
|---|---:|---:|---:|---:|---:|
| Default | 4,032 | 4,194,816 | 4,096 / 4,096 | 8,298.23 → 8,300.25 | 4,183.28 |
| 960 B | 960 | 1,024 | 1,024 / 1,024 | 1,113.53 → 1,113.52 | 1,105.78 |
| 4,032 B | 4,032 | 4,128 | 4,096.03 / 4,096.03 | 4,191.31 → 4,191.31 | 4,177.72 |

The default still reserves 4 MiB including the 64 B host prefix.
Committed utilization is 1.76% by default and 7.03% at 960 B.
The respective idle caches retain 4,096 and 1,024 committed bytes
per owner. Explicit trim releases the mappings.

[Growth tails](results/g21/final/tails/tail_long_summary.csv), 32
pairs of 2,048 batches each, gave 0% median paired growth p99 change
in all eight combinations of exception setting, load and pool state.
Cold growth medians of p99 were 1.4–1.5 µs, warm 0.2 µs under even
load and 0.3 µs under skew. Entire batch p99 changes ranged from
−2.55% to +4.45%. The latter occurred with exceptions on and cold,
even writes. Timing resolution limits discrimination of small
growth differences.

## Repeated full workloads

[First suite](results/g21/final/ordinary/summary.csv) and
[repeat using the same images](results/g21/final/repeat/ordinary/summary.csv).
Each entry gives two median paired time changes vs G20 in percent.
Each run uses all six orders on four links (24 triplets, 18 ms/case).

| Operation | Exceptions off, first / repeat | Exceptions on, first / repeat |
|---|---:|---:|
| Read field | −11.90 / −11.98 | −12.18 / −12.60 |
| Write field | −13.94 / −14.30 | −14.03 / −14.22 |
| Short string | −27.32 / −31.31 | −17.38 / −11.16 |
| Hot proxy | −16.45 / −16.62 | −16.59 / −15.76 |
| Overwrite 64 B | −3.17 / −2.94 | −4.64 / −3.83 |
| Assign 12 KiB | +1.18 / +1.65 | +3.87 / +3.94 |
| 1 record, 256 B | +3.34 / +3.15 | −0.81 / −0.24 |
| 16 records, 256 B | −5.75 / −6.06 | −6.84 / −4.96 |
| 16 records, default | −6.22 / −6.81 | −5.02 / −4.83 |
| 16 records, 32 KiB | −6.80 / −8.16 | −3.92 / −4.61 |
| 200 records, 256 B | −2.25 / −0.37 | −4.22 / +0.05 |
| 200 records, vector reserved | +0.48 / −0.69 | −3.01 / +1.47 |
| Reserve and write 2,048 integers | +0.69 / +5.16 | +0.21 / +0.02 |
| Reuse and write 2,048 integers | −5.12 / −3.79 | −9.81 / −10.29 |
| Two writers alternating | −1.40 / −2.88 | −2.96 / −1.81 |

The no-exception reserved integer case has a real remaining risk.
The unpadded links cost +10.87 and +8.24%, while the 16-pad pair
gave −4.21 and −9.71%. In the 33-site nested diagnostic, this case
was 8.01% slower across positions. The [function spans](results/g21/final/shape/vectors.csv)
show that **all 33 share one integer layout per build**. Only `nested`
moves. `vector_case` stays at 184,400 B in G20 and 183,216 B in G21,
512 B later than in the unpadded executable. Each set of 33 integer
spans has a single hash. Counting them as 33 independent placements
of the integer loop would overstate the evidence.

In the additional [alternating writer experiment](results/g21/final/alternate/positions.csv),
the unpadded result was −5.64%. Six turns per matched start gave
a median **−2.19%** (third version +11.34%), from −7.43 to +7.18%,
27/33 faster. This protects the common mismatch case without making
every possible link faster.

## Reproduction

Use Python 3.11+ with assertions enabled. For a replay of the committed
data, from this worktree run the following.

```powershell
python -B bench/varlen/check_g21.py bench/varlen/results/g21
python -B bench/varlen/check_g21_failures.py bench/varlen/results/g21 (Join-Path $env:TEMP ([guid]::NewGuid().ToString()))
python -B bench/varlen/check_g20.py bench/varlen/results/g20
python -B tools/amalgamate.py --check single_include/xbuffer_single.hpp
```

For new runs use an x64 MSVC developer shell with Ninja, CMake, ASan
runtime on PATH and Python `pefile`. Point `$g19` and `$g20` at
separate checkouts of the commits named above. Start in this G21
worktree, using a fresh working directory for all outputs. Driver
paths refer to the new G21 code. Code-shape and loop checks target
the measured MSVC build. A different compiler can require a fresh
disassembly and updated expectations.

```powershell
$g21 = (Get-Location).Path
$b = Join-Path $g21 'bench/varlen'
$scratch = Join-Path $env:TEMP ("xbuffer-g21-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $scratch | Out-Null
Set-Location -LiteralPath $scratch
cmake -S $g21 -B verify -G Ninja -DCMAKE_BUILD_TYPE=Release -DXBUFFER_CXX_STANDARD=20
cmake --build verify --parallel
ctest --test-dir verify -C Release --output-on-failure
python -B "$b/run_g21.py" builds --prepare $g19 $g20 $g21
python -B "$b/demand_limits.py" demand
python -B "$b/demand_limits.py" page --page
python -B "$b/batch_failure.py" refusal
python -B "$b/run_g21.py" builds --measure measured
python -B "$b/proxy_alternate.py" alternate builds/images $g20 $g21
python -B "$b/proxy_pair.py" builds/typed adjacent.csv
```

The integrated driver reproduces the measurement order with fresh
files. The follow-up commands run the two additional controls. During development preparation ran in parallel. The extra
dense repeat starts after the rest of the suite. The separate local repeat waited for
two consecutive 10-second machine activity samples at or below 35%.
The integrated driver omits this environment-specific wait. The timing driver produces the benchmark inputs to
the report. The archived background activity and verification index
are separate observations from this machine.

To rerun the earlier diagnostic links separately, `$old` must contain
the G19/G20 common images and their link maps, objects and pad objects
from a G20 build. The original recheck used the exact G20 archived
executables. A rebuild has different PE file hashes.

```powershell
python -B "$b/nested_proxy.py" $old original.csv
python -B "$b/proxy_context.py" context.csv context_build $old $g19 $g20
python -B "$b/proxy_shift.py" shift $old
python -B "$b/proxy_restore.py" restore $g19 $g20
```

For the [second implementation](G21_TRIAL.md), use a fresh G20
checkout at `$trial`. Both archived patches passed `git apply --check`
against G20. Rebuild the population images from the same driver.

```powershell
git -C $trial apply --unidiff-zero "$b/results/g21/trial/iteration2.diff.txt"
python -B "$b/typed_density.py" trial-images --prepare-g21 builds/images $g20 $trial
python -B "$b/proxy_population.py" relink trial-images
python -B "$b/proxy_population.py" aligned trial-images $g20 $trial
```

[Development scripts and timings](results/g21/pilot) document
experimental variants. The suffix `.txt` distinguishes historical
scratch scripts with lab-specific directory names from supported
drivers. Some variants deliberately tested different semantics or
compiler behavior. Only the final headers and their corresponding
validation results are intended for use.
