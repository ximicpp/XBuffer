# G16 · Independent lifetimes above the thread cache budget

Windows x64, MSVC 19.44, library `793eb1269`. Controls are G14 slots at `b47043cb6`,
G15 Stable at `562a88fa8` and the [preceding G16](G16_MEDIUM.md)
at `dfc1e5126`. The experiment keeps the regular safe access model.
Ordinary `create()` still reserves a 4 MiB range including the host
header, initially enables one page and never moves the image during
ordinary growth. This change addresses the existing explicit
`XBufferPool` for applications with a known reuse budget.

## Why a hit could be expensive

The default cache has room for 65,536 additional full-page owners
shared by all threads plus a hot entry per thread. On a single thread
cycling 131,072 default owners, 65,535 misses remain per repeated wave.
Raising that limit for everyone would leave more idle memory after
a single burst. An application can already set its own retention
budget with [an explicit pool](../../docs/USER_GUIDE.md#sizing-an-explicit-pool).
This gives each new owner a new lifetime, even on a cache hit.

The earlier explicit pool searched an array from the beginning for
the exact maximum and filled the gap with the last element. Return
half the owners with maximum A, then half with B. Request B first.
Every B hit has to skip the entire A prefix, even after replacing the
matched element. There are at least n²/4 unsuccessful comparisons in
one wave. A different maximum with the same rounded size cannot be
substituted. In this test A and B differ by just one byte.

An idle mapping needs its base, exact maximum, reserved and mapped
extents, open prefix and dirty watermark. A new owner already has
the system page geometry. One preallocated array holds these fields
and two links per entry. A bucket links distinct maxima. Each maximum
has a stack of matching entries. Only the top of a stack links to
other maxima. Vacant entries form a free list. The number of comparisons
depends on distinct colliding keys in one bucket, independent of the
number of owners with each key. Deliberately chosen distinct limits
can still cause long chains. A single mutex protects the pool.

Clearing a pool releases the remaining mappings through the normal
storage destructor. Taking a mapping clears its cached base before
unlocking. Only initialized entries with a non-null base can be used
for the two lookaheads, which read the idle owner word under the lock.
The ready-to-use dirty watermark still controls zeroing. No old proxy
can follow a cached mapping to another owner.

## What changed in the measurements

[Wave timings and counters](results/g16u/pool_waves.csv) ·
[Paired summary](results/g16u/pool_summary.csv)

The table measures independent lifetimes. Each wave creates every
owner before returning any of them. The application writes an integer
and a string and verifies both. The pair columns count creation plus
destruction, excluding that work. The last column reports the p99 of
**64-creation batch means**, calculated per wave. Units are ns per
owner. For explicit pools the size and all budgets cover the full
population. Every repeated acquisition hits. The maximum falls by
one byte per key starting at 4,194,240 B. All these maxima still
require one independent 4 MiB mapping each.

| Owners | Exact maxima | Previous warm pair | Indexed warm pair | Paired change | Previous → indexed creation p99 |
|---:|---:|---:|---:|---:|---:|
| 2,048 | 2 | 324 | 117 | −63.84% | 520 → 195 |
| 8,192 | 2 | 906 | 174 | −80.74% | 1,703 → 269 |
| 32,768 | 1 | 360 | 203 | −44.06% | 390 → 310 |
| 32,768 | 2 | 2,465 | 199 | −91.81% | 6,112 → 298 |
| 32,768 | 8 | 5,315 | 203 | −96.25% | 19,102 → 305 |
| 32,768 | 32,768 | 7,267 | 340 | −95.31% | 35,218 → 396 |
| 131,072 | 1 | 354 | 200 | −42.32% | 404 → 308 |

Each row improved in 16/16 warm pairs from eight process pairs.
The two waves within one process are correlated. Cold pair changes
ranged from −3.58% to +1.18%. Empty-pool acquisition still needs
an independent reservation and an enabled page.

An intermediate implementation reserved vector capacity and appended
entries individually. In the 32,768-owner single-limit pilot it took
151 ns per warm return versus 118 ns before the change. A fixed array
with lazy entry initialization avoids both the append and initializing
all slots at startup. Two early owner-word reads reduced creation cost
further. The [first](results/g16u/index_pilot.csv) and
[second](results/g16u/array_pilot.csv) exploratory screens used exception-on
builds, with memory samples between phases. The second screen compares
`raw` (lazy entries), `rpre` (one early read), `rone` (two early reads
and one payload hint) and `rold` (also keep the original return order).
The shipping implementation retains the original return order.
Both pilot files start with tag and turn, followed by the wave output
from `off` through `idle` in the formal CSV. These are diagnostic
samples, separate from the final measurements.

## Choosing a budget for 131,072 small owners

| Configuration | Cold pair ns | Warm pair ns | Warm with work ns | Warm hits | Live private MiB | Idle private MiB | After trim MiB | Three waves with setup and trim ns/owner |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| G14 ordinary slots | 886 | 193 | 290 | — | 1,099 | 1,103 | 1,103 | 527 |
| G15 ordinary Stable | 5,008 | 3,948 | 4,154 | 65,537 | 1,099 | 593 | 74 | 5,350 |
| G16 ordinary Stable | 3,292 | 2,341 | 2,495 | 65,537 | 1,035 | 524 | 11 | 3,214 |
| Previous G16 explicit pool | 2,578 | 354 | 517 | 131,072 | 1,048 | 1,048 | 22 | 2,945 |
| G16 indexed explicit pool | 2,554 | 200 | 362 | 131,072 | 1,044 | 1,044 | 18 | 2,827 |

Live private is sampled at the first live peak. Idle private is sampled
after a repeated wave. The host array and timing buffers are allocated
and touched before taking the baseline. The private deltas include
the owner index, pool metadata and Windows VM charges. The 72 B images
occupy 9 MiB. At full explicit retention the process keeps 512 GiB
of virtual ranges, 512 MiB of open storage including headers, and
about 530 MiB of additional working set at the repeated live sample.
Open space utilization remains 1.76%. The new explicit pool reduces
mapping metadata from 12.03 to 8.27 MiB at this count. Per slot on
Win64 the old owner used 96 B and the new record uses 64 B plus about
2 B for bucket heads.

The [separate page check](results/g16u/pool_pages.csv) calls
`VirtualQuery` for every address in both exception modes. It checks
the first open page and reserved remainder, grows one owner to
4,194,240 B, verifies rejection of one additional byte, and checks
the other owners. Returning the enlarged owner restores the one-page
idle prefix. A full second wave sees zeroed data and a stale proxy
remains invalid. Clearing the pool while all owners are live retains
512 GiB of private mappings and 512 MiB of open storage. Clearing it
again after destruction leaves all 131,072 original addresses free.

An application that keeps the whole set idle pays about **520 MiB**
more private commit than the ordinary cache. At the observed medians
the explicit pool recoups the additional final cleanup cost by the
third wave. That crossover depends on the machine and reuse order.
Clearing the explicit pool cost about 648 ms versus 155 ms to trim
the ordinary cache. After the explicit pool's final handle went away,
private growth fell from 18.45 to 10.44 MiB. The total column
includes building the pool once, all three waves with verified work
and the final Stable cleanup. It excludes host array allocation,
measurement, dropping the empty pool and process exit. This driver
calls `pool.clear()` and `trim_stable_cache()`. The G14 slot control
has no Stable mappings to release. Its row excludes slot cleanup,
so the last column compares different retention outcomes. The
[separate mass driver](mass.cpp) also calls `trim_slot_storage()`.

On this host the larger explicit pool comes close to G14 in warm
pair time. The full warm workload and first wave still cost more.
The ordinary cache retains its previous budget. Do not size a pool
for a transient peak without accounting for idle retention.
For a strict smaller arena maximum, [shared smaller ranges](G16_RANGES.md)
address the cost of live pages as well. Explicit pools use independent
mappings and give up that packing.

## Ordinary creation and growth controls

At 65,536 live owners the [G15 repeat control](results/g16u/repeat_summary.csv)
measured ordinary pair time 16.65% lower cold and 49.21% and 46.24%
lower in the two warm waves. The [G14 control](results/g16u/slots/repeat_summary.csv)
measured a 135.44% cold penalty and small warm differences of −2.59%
and −1.34%, each with 12 wins in 24 pairs. Including the writes and
checks, the first warm wave still trailed slots by 18.91%.
Each control uses the same preallocated host array within a process.
G14 slots permit relocation and have different initial and maximum
capacities. This comparison matches the useful work and leaves each
version's default storage contract intact.

[Including the host array](results/g16u/owner_summary.csv) changes the
answer. With one vector reservation per wave the new G16 used
533.74 MiB private at the first peak versus 601.77 for G15. The
64 MiB directory difference and 64 B smaller host per owner account
for most of that saving. The warm pair including host allocation
and release was still 55.05% slower than G14 and only 1.12% faster
than G15. Without vector reservation it was 38.66% slower than G14
and 5.52% faster than G15. With a proven **256 B maximum** and one
vector reservation the first peak fell to 52.68 MiB. Pair time beat
equally bounded G14 by 27.15% cold and 25.94% warm. Setting an initial
length of 256 B alone does not give this result.

The [mass comparison](results/g16u/mass_comparison.csv) separately
confirms 256 MiB of enabled storage and about 517.8 MiB private growth
excluding the host array for 65,536 defaults. Excluding directory
startup too, G15 needed 517.6 MiB. Default per-owner private charge
has hardly changed. Contiguous in-place growth up to the default
ceiling needs distinct nonoverlapping ranges. Each begins on its own
page, and the [stride experiment](results/g16u/stride.csv) found
256.5 MiB of private charge for 32,768 isolated pages before first
touch. Physical data pages alone do not explain this. The extra
charge is consistent with sparse page tables. The counters do not
identify every kernel allocation. See the [earlier component
experiments](G16_MEDIUM.md#cost-of-the-first-page) for additional
controls. Pool indexing cannot remove the first-touch cost.

### Repeatability

The explicit pool index does not run on ordinary acquisitions. The
[first comparison](results/g16u/revisions_summary.csv) against
`dfc1e5126` found +7.30% and +5.00% on ordinary warm pairs. Running
the same images [again](results/g16u/again/revisions_summary.csv)
gave +1.13% and +1.46%, then a [third series](results/g16u/third/revisions_summary.csv)
gave −1.22% and −1.31%. Each wave has 24 alternating pairs. Cold
differences were +3.44%, +2.05% and +0.40%. The columns `grouped` and
`range` in these historical drivers denote the preceding and current
G16. Median [system CPU use](results/g16u/activity.csv) was 60.67%
during the first series and [21.49% during replication](results/g16u/repeat_activity.csv).
This is an uncontrolled difference. These runs establish neither
equivalence nor a repeatable 5% slowdown. The dedicated pool driver,
which also includes ordinary creation, has a different binary layout.

The [four-layout tests](results/g16u/summary.csv) produced lower
paired times than main in 68/68 comparisons and lower times than G15
in 61/68. The remaining seven were up to 2.44% higher. Each row uses
24 pairs. The [48 KiB pressure trace](results/g16u/pressure.csv)
still accepted 1,038 balanced or 1,322 skewed writes across nine
fields, copying 39,246 or 21,762 local bytes. The pressure and
[growth traces](results/g16u/growth.csv) agree with the preceding G16.
Ordinary Stable growth recorded zero whole moves and zero implicit
layouts.

The [2,048-batch test](results/g16u/tail_long_summary.csv) and
[4,096-batch repeat](results/g16u/repeat/tail_long_summary.csv)
each use 32 pairs per workload and exception mode. Paired changes
against G15 for warm batch p99 were between −9.01% and −4.67%.
For skewed cold batches without exceptions the change went from
+14.87% to −5.18%. Balanced cold batches without exceptions remained
slower at +5.42% and +2.83%. The p99 of the individual growth events
in those balanced batches changed by +3.33% and +6.91%. The other
three cold growth comparisons had a zero median paired change in
both runs. Per-layout variation was substantial. The cold tail and
default first-wave gap remain open.

## Checks and replay

The collision test mixes four limits in the same bucket, drains and
refills holes under allocation refusal, clears with live mappings
and exercises concurrent returns. An early pilot returned the mapping
on initialization failure but left a null destination reporting a
131,072 B maximum and 4,032 or 69,568 B accessible. The failed
acquisition now resets the owner before reporting the error.
Both exception modes cover empty geometry and retry after failure.
The original constructor and pooled load failure tests remain.

The final headers passed 346/346 CTest cases, standalone C++17
pool checks under MSVC, ASan and clang-cl, single-header, cache-disabled
and scrub tests. Extra runs in each exception mode covered 100,000
ASan differential steps, 80,000 ASan stress steps, 624,240 threaded
checks and 50,000 mixed replacements. The benchmark header digests
matched the final checkout. No other operating system was tested.

The driver runs in fresh serial processes on logical CPU 6. Four
timing rounds per exception mode rotate the order of revisions. A
fifth round per mode observes memory. The first wave is cold and the
next two reverse the preceding order of the requested maxima. The
summary uses medians of observations and paired percentage changes
against the previous G16 within the same count, keys, wave, mode and
round. In the CSV, `keys=0` selects the ordinary API of each revision.
With positive keys even the `slot` binary uses an explicit Stable
pool. The setup and trim columns divide one-time costs by the
population. The total divides by three times that population.

From the source root in a Visual Studio x64 developer shell, pass
the four source trees and fresh build and output directories.

```powershell
$b = "bench/varlen"
python -B "$b/pool_waves.py" pool_build --prepare $g14 $g15 $before $after
python -B "$b/pool_waves.py" pool_build --measure pool_results
python -B "$b/pool_waves.py" "$b/results/g16u" --check
python -B "$b/check_ranges.py" "$b/results/g16u"
python -B "$b/host_storage.py" "$b/results/g16u" --check
cl /nologo /std:c++20 /O2 /MT /EHsc /Zc:preprocessor /permissive- /I. "$b/pool_pages.cpp"
.\pool_pages.exe
```

For the second page run replace `/EHsc` with
`/EHs-c- /D_HAS_EXCEPTIONS=0 /DXBUFFER_NO_EXCEPTIONS=1`. Use distinct
output paths for the object file and executable.
