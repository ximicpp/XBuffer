# G16 · Many live small buffers on Windows

## Decision

Keep one Stable growth path. No-argument `create()` still reserves
4 MiB **including** the 64 B host header. On this Windows x64 machine
one 4 KiB page opens initially, with 4,032 B available and a payload
ceiling of 4,194,240 B. In-limit growth keeps the base and never
silently repacks the image. A field can still reallocate locally.
An explicit successful increase of the maximum invalidates all old
handles. A failed increase preserves them. Ordinary access continues
to use safe proxies.

The controls are G14 movable slots `b47043cb6`, G15 Stable
`562a88fa8` and the previously measured G16 `7b3f55d74`. The common
operation suite also uses the historical main snapshot `a1a4bd1eb`.
All controls here refer to those exact snapshots. The G14 control
can switch slots and move an arena during growth.

G16 closes with the measured cost of the default address guarantee
documented below. The stop rule ends a line of tuning after three
comparable rounds below 3% improvement, using existing trials when
they already establish the decision. Full parity with the movable
slots is outside the closing criterion. No additional storage policy
or mandatory preallocation was introduced.

## Implementation review

* The [sparse index](G16_INDEX.md) avoids initializing the full
  process directory. The [owner layout](G16_HOST.md) keeps the C++
  object at 256 B on this build. Proxy controls remain type-stable
  so destroying and reusing a mapping cannot revive an old handle.
* [Grouped reservations](G16_BATCH.md) amortize reserve calls and
  give each live default owner an independent forward extent. A
  [genuine smaller ceiling](G16_RANGES.md) can instead fit narrower
  extents in the same allocator. The caller must know that ceiling.
  An initially short string supplies no such guarantee.
* The [thread cache](G16_DEMAND.md) limits retention, transfers
  complete spare batches and checks available memory before allowing
  a second budget on repeated demand. The [explicit shared pool](G16_POOL.md)
  separates maxima. Cache hits still clear the dirty prefix. The
  [grouped lookahead](G16_HOST_PAGES.md) operates on owned idle
  mappings. It changes neither capacity nor the lifetime of a buffer.
* [Descriptor allocation](G16_BATCH_SAFETY.md) avoids reentrant
  C++ allocation hooks. [Callback checks](G16_CALLBACKS.md),
  transaction handling and error paths remain in place. The final
  change enables the existing public cache hint for x64 MSVC. It adds
  no calls to application code and no field or strategy to a buffer.

## Default creation, destruction and checked work

The final library revision is `de25a94af`. Windows x64, MSVC 19.44,
C++20, one pinned benchmark process at a time. The [G14
comparison](results/g16x/slots/repeat_summary.csv) and [G15
comparison](results/g16x/repeat_summary.csv) ran separately. Each uses
12 alternating process pairs per exception mode, with 65,536 live
owners at the peak. The driver pre-touches host storage and initializes
the lookup directory before timing. Cold is the first wave in a new
process. Warm is wave three in that process. One pair measures creation
plus destruction. Full adds checks for clean initial state, writes an
integer and "alice" through proxies, counts the image size and reads
back both fields. No explicit prefetch calls occur in these runs.

Times are medians in ns per owner. Changes are medians of the individual
matched ratios, so dividing two columns need not reproduce the change.
Negative means less time. Wins count pairs with a lower time for G16.

| Control | Wave | Measure | Control ns | G16 ns | Paired change | Wins |
|---|---|---|---:|---:|---:|---:|
| G15 | Cold | Pair | 2,489.5 | 2,112.6 | −16.15% | 24/24 |
| G15 | Cold | Full | 2,628.3 | 2,251.2 | −14.87% | 24/24 |
| G15 | Warm | Pair | 338.3 | 145.9 | −55.72% | 24/24 |
| G15 | Warm | Full | 448.2 | 254.2 | −43.35% | 24/24 |
| G14 | Cold | Pair | 806.4 | 1,944.5 | +134.12% | 0/24 |
| G14 | Cold | Full | 890.7 | 2,090.4 | +128.86% | 0/24 |
| G14 | Warm | Pair | 162.5 | 150.8 | −9.55% | 18/24 |
| G14 | Warm | Full | 220.1 | 263.8 | +17.14% | 0/24 |

Against G15, creation and destruction separately improved 13.28%
and 45.33% cold, 59.23% and 50.07% warm. G16 sustained about
0.44 million checked lifetimes/s cold and 3.93 million/s warm in
that run. Against G14, warm creation saved 32.61% but destruction
took 46.80% longer. The remaining advantage on the pair disappeared
when touching and checking all the live records. This distinction
matters for applications that revisit a large, sparse working set.

For explicitly bounded owners the same trials measured −25.66% cold
and −31.39% warm pair time against G14 at 256 B. At 960 B the cold
pair cost 8.67% more and warm saved 24.99%. These maxima cannot
serve a record that still needs the default growth range.

A [fresh vector each wave](results/g16x/owner_summary.csv) changes
the result. With storage reserved for 65,536 owners, G16 warm pair
time was 241.2 ns and full time 376.3 ns. The 16 paired changes
were −42.71% and −36.79% against G15, −0.12% and +18.44% against
G14. The cold pair took 15.50% less time than G15 and 117.28% more
than G14. When the vector itself grew, moving 184,351 host objects,
the warm pair and full times rose to 640.3 and 774.8 ns. Those are
25.58% and 24.73% lower than G15 but 15.34% and 22.83% higher than
G14. The host vector can move while each arena stays fixed. Warm
vector timings combine waves two and three within each process.

## Memory at the peak and after release

At 65,536 default owners, the [vector driver](results/g16x/owner_summary.csv)
measures deltas from the process before directory initialization and
before allocating a fresh vector with room for all owners. The live
snapshot and working set below are from wave one. Idle follows the
first vector release. Trim follows three waves and explicit cache
drainage. The [population driver](results/g16x/mass_comparison.csv)
independently preallocates and touches the host array and initializes
the directory before taking its baseline. Its last column below thus
excludes the host array and initial index charge. It still includes
on-demand index leaves, allocator metadata and process noise.
All numbers are MiB. Each memory observation uses separate processes
from the timed trials, one per exception mode.

| Build | Live private | Working set | Idle private | Trimmed private | Private above host and initial index |
|---|---:|---:|---:|---:|---:|
| G14 | 601.74 | 280.49 | 581.71 | 583.70 | 517.60 |
| G15 | 601.77 | 280.57 | 588.54 | 69.57 | 517.62 |
| G16 | 533.79 | 276.67 | 519.11 | 5.37 | 517.74 |

G16 saved **67.98 MiB (11.30%)** of process private charge against
G15. The old upfront index accounted for 64.125 MiB and shrinking
the host from 320 to 256 B saved 4 MiB. Above those baselines G16
used 0.125 MiB more than G15, about 2 B extra per owner in this
sample. The remaining private charge is about **8.09 KiB per owner**.
The working set fell by only 3.90 MiB. The old directory did not
occupy 64 MiB of resident pages in this run.

G14 mapped and committed 512 MiB of slots. Both Stable builds
reserved **256 GiB** and committed **256 MiB** of first pages.
All three had 256 MiB of resident arena pages, counted separately
with `QueryWorkingSetEx`. At 72 B of used image per owner, 4.5 MiB
of images fill only 1.76% of G16's committed pages. This includes
image metadata. The [earlier capacity sweep](results/g16w/mass_comparison.csv)
measured 64 MiB committed for a real 960 B maximum and 32 MiB for
256 B, giving 7.03% and 14.06% utilization. Only choose such a bound
when the complete arena can fit. For example, use
`XBuffer<Small>::create(256, stable(960))` when 960 B is sufficient.

### Retaining a second wave

The independent [population sweep](results/g16x/mass_comparison.csv)
used six order permutations per exception mode. At **131,072**
live owners the G16 cold pair took 3,205 ns against 4,924 for G15
and 955 for G14. The third-wave pair took 154 ns against 3,766 and
168 respectively. Checked full time was 3,350 ns cold and 266 ns
warm for G16, versus 5,067 and 3,883 for G15 and 1,040 and 230
for G14. The [first reuse](results/g16x/mass_summary.csv) was still
1,136–1,171 ns per G16 pair depending on exception mode.

[Live and idle snapshots](results/g16x/mass_mem.csv) show why. After
the first wave the cache held 65,537 owners. Repeated demand and
available memory qualified this run for the [second budget](G16_DEMAND.md).
After the second wave it retained 131,072 entries, 512 MiB committed
and 1,038.61 MiB of idle private charge above the population baseline.
The final wave hit on every acquisition. Its mapping groups retained
64 MiB of extra address space beyond 512 GiB. Trimming took a median
262.6 ms separately from destruction. It left zero arena mappings
and 11.01 MiB private including the index, excluding the host array.
At 65,536 owners G16 trim took 133.1 ms against 314.2 for G15.
Use these timings when deciding where to release a large idle pool.
A cold start or a machine without the required headroom cannot assume
third-wave latency.

## What limits the cold result

The [Windows VM control](results/g16w/spacing/repeat_stride_summary.csv)
places 32,768 independent first pages in a single reservation.
At 4 MiB spacing, commitment and first access alone took 1,904 ns
per owner. The working set rose by 128.03 MiB and private charge
by 256.51 MiB. Another [dense control](results/g16w/stride.csv)
showed 128.25 MiB private charge for the same number of pages
placed next to each other. The extra private charge is consistent
with sparse address translation. Process counters cannot identify
every kernel allocation. The probe does not establish a universal
lower bound. Windows distinguishes [reservation, commitment and
first physical access](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc)
and reports [private commitment and working set](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex)
separately.

Grouping saves reservation calls. Each distinct writable first
page still needs activation. Consecutive 4 MiB ranges also leave
little flexibility to place the initial bytes close together.
Increasing the gap by one page sped up one hot memory loop but
increased activation time and changed owner lookup assumptions.
[Changing reservation protection](results/g16w/protection/protection_summary.csv)
changed total group cost by +0.13%. [Parallel activation](G16_HOST.md#why-sparse-defaults-still-cost-more)
spent about 40% more cycles and needed advance knowledge of the
batch. These changes were excluded.

## Retirement decision

The [screen](results/g16x/pilot/retirement.csv) uses 65,536 default
buffers, three randomized rounds, two exception modes and four
link offsets. The following values describe the screening runs.
They count one warm wave within a process as a sample. The
independent comparison below combines the waves per process.

* Keeping the whole logical prefix dirty (`full`) removed a read at
  destruction. Warm creation rose from 75 to 374 ns because the next
  owner cleared the whole 4,032 B prefix. Postponing the used-length
  read until reuse (`lazy`) increased warm pair time by 1.62%.
* Dropping the owner-word write hint (`only`) cost 20.44% on warm
  destruction. Reading the watermark before retiring the control
  (`prior`) cost 11.32%. An additional read hint (`pref`) increased
  warm pair time by 0.53%.
* A direct release clamp (`late`) improved the warm pair by 2.92%.
  A minimum-based variant (`min`) improved it by 1.83%. A
  [fresh four-layout comparison](results/g16x/pilot/layout.csv) of
  the direct clamp shared the settled-tail test with reload. It
  reduced warm destruction by 3.71% but saved only 1.20% on the pair
  and 0.54% on checked full time. At 960 B the pair was 0.44% slower.
  These are 32 paired observations using the median of the last
  three waves in each process. The shared original release and
  shrinking-load logic was retained. No deferred access to an old
  owner's bytes or new dirty-state encoding ships.

## Explicit prefetch on MSVC

The [matched test](results/g16x/owner_hints_summary.csv) creates
65,536 owners in increasing order, then writes, reads and destroys
them in index order or a fixed permutation. Each of those three
passes can issue a hint eight entries ahead. All targets are alive
at the call. A separate stale-proxy check runs outside timing.
After the first wave each process alternates lead 0 and 8 in ABBA
or BAAB order. We combine the two observations for each lead in
each process. Four link placements, four rotations and both exception
modes give 32 pairs per access order.

| Warm checked work | No hint ns | Hint ns | Within final build | Wins | Same API vs previous G16 with lead 8 |
|---|---:|---:|---:|---:|---:|
| Index order | 318.1 | 264.8 | −17.08% | 32/32 | −28.54% |
| Permuted | 467.2 | 393.3 | −17.34% | 32/32 | −7.03% |

Within the final build, writes saved 37.39% and 27.72% respectively.
Read verification took 0.43% and 7.90% longer. With lead eight on
both revisions the first-wave change against prior G16 was −4.81%
in order and +0.30% permuted. This is an opt-in benefit for known
future accesses. The indexed loop includes lookahead and indirect
indexing. Its times should only be compared within this experiment.
The driver does not establish a universal lead or a read-only gain.

The previous macro ignored the prefetch request on this compiler,
although evaluating the directory lookup still loaded the atomic
leaf pointer. The implementation now uses the same MSVC-enabled
macro as the cache. The [linked wrapper](results/g16x/hint_assembly.csv)
contains two read hints and a write hint in both exception builds.
The earlier build emitted none. The wrapper exists only in the
[benchmark](owner_hints.cpp). The application uses the existing
`prefetch_for_update()` API. The hint cannot make a page writable,
keep a buffer alive, synchronize threads or guarantee a cache hit.
See the [MSVC x64 intrinsic list](https://learn.microsoft.com/en-us/cpp/intrinsics/x64-amd64-intrinsics-list?view=msvc-170).

## Regression checks

[Final test outcomes](results/g16x/verification.csv) include a clean
Release build and **346/346 CTest passes**. Both exception settings
passed proxy tests with ASan, 100,000 differential steps, 80,000
stress steps, 50,000 mixed replacements, 624,240 threaded checks
and teardown. Single-header and clang-cl smoke tests passed. Separate
tests cover identity, a disabled cache and scrubbing. In the
[default owner regression](../../tests/test_proxy_limit.cpp), half
the owners reset after writing 1,000 bytes. The test checks data,
proxy liveness and cache counters across the hints, then stale
handles and clean bytes on reuse. Nine [allocation refusal
cases](batch_failure.py) and twelve [cache budget and transfer
cases](demand_limits.py) passed per mode. These use test copies for
fault injection and scaled budgets. The machine was never deliberately
run out of memory. Other OS and CPU families remain untested in
this closing pass.

[Header digests](results/g16x/headers.csv) matched the ordinary and
growth manifests. All 46 [linked code sections](results/g16x/code.csv)
for ordinary, Stable, population and vector tests without the public
hint matched the previous G16 byte for byte. Temporary copies with
a negative lead, bad link offset or negative destruction time were
rejected by the hint validator.

All 18 [growth traces](results/g16x/growth.csv) matched G15, including
logical extensions, commit counts and bytes, local moves and bytes.
Automatic growth relocated the full buffer zero times, copied zero
whole images and did no implicit layout changes. In the separate
[48 KiB exhaustion test](results/g16x/pressure.csv), nine strings
accepted 1,038 appends of 31 B in round robin and 1,322 when one
received 80% of writes. Local migration counts were 55 and 52, with
39,246 and 21,762 B copied. These match G15. The 48 KiB logical limit
remains enforced even when a reservation or page rounding leaves
extra mapped storage.

Across four placements and six execution orders per cell, the
[ordinary workload](results/g16x/summary.csv) showed lower median
paired time in 61 of 68 case and exception combinations versus G15.
All 68 were lower versus the historical main control. These are
counts of separate tests with different operations and semantics.
They cannot predict the speedup of an application. Against G15,
`read_write` improved 37.80% with exceptions off and 39.88% on,
`reserve2048` improved 3.65% and 8.17%, and `append200` improved
27.22% and 26.07%. Seven combinations took slightly longer, up to
1.10% for `wire` with exceptions enabled. These include `reuse64`
at +0.41% and +0.93%. The [raw matched trials](results/g16x/pairs.csv)
also retain link placement and order.

The [tail trial](results/g16x/tail_long_summary.csv) uses 32 matched
process pairs per row and exception setting over four placements.
Each process timed 2,048 batches per pattern, with one owner and
1,024 appends of 31 B to nine strings per batch. Cold runs trim
before timing. A separate pass timed individual growing appends.

| Batch p99 vs G15 | Exceptions off | Exceptions on |
|---|---:|---:|
| Balanced cold | −0.45% | −2.54% |
| 80% hot field, cold | −3.50% | −15.21% |
| Balanced warm | −4.52% | −9.74% |
| 80% hot field, warm | −9.14% | −11.44% |

Cold results varied substantially by placement. The largest change
ranged from −24.14% to +4.12% across offsets. Individual growth p99
had zero paired median change in seven of eight cells at 100 ns
resolution. The cold skew case with exceptions off rose from 1.5
to 1.6 µs, a +3.33% paired change. The [previous longer
trial](results/g16w/repeat/tail_long_summary.csv) on identical
unhinted code recorded zero paired median change there. Treat this
as a measured risk at the timer scale. No broad cold p99 improvement
is assumed.

[System activity](results/g16x/activity.csv) was sampled every ten
seconds. For 40 intervals beginning in the timed stages, median
system CPU utilization was 16.86% and at least 97,322 MiB remained
available. Benchmarks ran serially on logical processor 6. Desktop
activity was uncontrolled.

## Reproduction

Use a Windows x64 VS 2022 developer shell, Python 3.11 with assertions
enabled and fresh output directories. Run from the source root. Set
`$g14`, `$g15`, `$before` and `$main` to source directories at the
snapshots in the decision above. The four code placements use the
same padding objects as the ordinary workload. The first command
rechecks the published archive without rebuilding the benchmarks.

```powershell
$b = "bench/varlen"
$current = (Get-Location).Path
python -B "$b/check_g16_final.py" "$b/results/g16x"
python -B tools/amalgamate.py --check single_include/xbuffer_single.hpp
cmake -S . -B release -G Ninja -DCMAKE_BUILD_TYPE=Release -DXBUFFER_CXX_STANDARD=20
cmake --build release
ctest --test-dir release -C Release --output-on-failure
python -B "$b/review_g14.py" images --g16 --prepare $main $g15 $current
python -B "$b/density.py" mass --prepare $g14 $g15 $current
python -B "$b/host_storage.py" host --prepare $g14 $g15 $before $current
python -B "$b/owner_hints.py" hints --prepare images $g14 $g15 $before $current
python -B "$b/owner_hints.py" hints --assembly hints.csv
python -B "$b/review_stable.py" fixed --prepare $g15 $current
python -B "$b/pressure.py" --g16 pressure $main $g15 $current
python -B "$b/batch_failure.py" refusals
python -B "$b/demand_limits.py" budgets
python -B "$b/repeat_density.py" mass slots --slots
python -B "$b/repeat_density.py" mass repeat
python -B "$b/owner_hints.py" hints --measure hint_data
python -B -c "import sys; sys.path.insert(0,'bench/varlen'); import density as d; from pathlib import Path as P; d.CASES=[(65536,0),(131072,0)]; d.measure(P('mass'),P('mass_data'),6)"
python -B -c "import sys; sys.path.insert(0,'bench/varlen'); import host_storage as h; from pathlib import Path as P; h.LIMITS=[0]; h.measure(P('host'),P('vector_data'),6); h.check(P('vector_data'),True)"
python -B "$b/review_g14.py" images --g16 --measure ordinary --ms 12
python -B "$b/review_g14.py" ordinary --g16 --replay replay
python -B "$b/measure_tails.py" fixed tails --batches 2048
```

The two inline Python commands restrict the standard population and
host drivers to the default-capacity rows used here. For the full
capacity sweep and the VM controls see [G16 host pages](G16_HOST_PAGES.md#verification-and-reproduction).
The [archive checker](check_g16_final.py) replays the [ordinary
records](results/g16x/raw.json), recomputes the paired statistics
and checks the recorded trial order, growth traces and selected test
outcomes. The raw [screening runs](results/g16x/pilot/retirement.csv)
describe discarded prototypes. Replaying the final build does not
regenerate those prototypes or guarantee identical system load.

## Possible G17 research

A future decision could revisit the tradeoff between default capacity,
the fixed address promise and physical density. Examples include a
different explicit maximum distribution, or grouping multiple records
under one lifetime when an application can accept that ownership model.
They change assumptions and are outside G16. No G17 work is scheduled
by this report.
