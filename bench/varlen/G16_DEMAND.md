# G16 · Repeated demand beyond 65,537 default owners

Win64, MSVC 19.44, C++20. The controls are G14 slots `b47043cb6`,
G15 Stable `562a88fa8` and the [preceding G16](G16_POOL.md) at
`97cc4fee7`. All use the ordinary `B::create()` entry point. The
workload holds the entire population live, writes and verifies an
integer and a short string, and destroys every owner. Host storage
is reused without reusing owner lifetimes. There is no explicit pool,
reset, reduced maximum or manual page preparation.

## The cache ceiling

With 4 KiB pages a full 512 KiB batch can hold 128 default mappings.
A single thread using the base budget can cache 512 such batches plus
one hot owner. A repeated wave of 131,072 owners therefore used to
miss 65,535 times, despite constant demand. Each excess return had
to release its storage. Each subsequent miss paid for another first
page. The [prior explicit-pool experiment](G16_POOL.md) confirmed that
retaining the whole set greatly reduces this cost, at a substantial
price in idle private commit.

The new policy leaves the first wave's allowance unchanged. A review
on return observes the number of hits since the last review. If a
thread drained its batches, ended on the default maximum and had at
least 32,768 hits, the next refusal for a default mapping can use a
second budget. The threshold is half a full working set, so a thread
sharing the ordinary budget with a peer can also qualify. The hot
entry and the first budget have priority. Only default-size
reservations on Win64 with 4 KiB pages qualify for the extra charge.
Other storage still uses the same Stable allocation and release paths.

The first excess admission after qualification requests one
[Windows memory snapshot](https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/nf-sysinfoapi-globalmemorystatusex).
It checks available physical memory, process commit and available
user virtual space using the [documented counters](https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/ns-sysinfoapi-memorystatusex).
The thresholds are 2 GiB, 2 GiB and 1 TiB. They allow four times the
observed extra sparse private charge and virtual range. These are
policy choices. This check grants no guarantee about later memory
availability and does not subscribe to memory pressure events. On
query failure or insufficient headroom the thread keeps the original
limit. A newly depleted working set must qualify and sample again.

Two independent atomic counters each cap the charge at 256 MiB of
open storage and 256 GiB of mappings across the library image.
One bit of information on the batch records which counter to refund.
The charge follows the batch across worker transfer. The Win64
descriptor still occupies 2,120 B. A failed descriptor allocation
refunds its charge. Clearing a thread cache resets its demand history.
The cached entries have no live proxy control and newly exposed bytes
are still zeroed before use.

## Returning unused pages

A return into an empty hot entry periodically checks for unused
mappings. With an extended cache the check counts at most eight
successive default batches. It keeps the existing single retirement,
then allows at most one more per 128 recent hits, capped by the
remaining observed surplus. The extra retirements run only on full
batch boundaries. While there is a surplus to shed the next review
can run after 128 hits instead of 1,024. A wave using every mapping
does no extra retirement. A wave leaving just one spare cannot trigger
a second retirement. Each release goes through the existing VM
destructor. The policy is local and approximate. Infrequent or mixed
traffic may hold idle pages until trim. An inactive thread has no
timer. Call `trim_stable_cache()` on each returning thread if idle
memory must be released immediately.

### Designs rejected in the pilot

* [Fixed doubling](results/g16v/policy_pilot.csv) (`high`) kept about
  1,038 MiB idle private commit after the very first peak of 131,072
  owners. The fixed-budget reference (`ref`) kept about 524 MiB.
  Cutting the allowance immediately when the workload shrank
  (`reuse`) made the first 16 smaller waves of 4,096 owners cost
  about 2.5 µs per owner with work instead of about 0.13 µs.
* [Rate limits](results/g16v/policy_cool.csv) smoothed the small-wave
  cost, but dropping the allowance based on the remaining **global**
  charge could force the entire excess out during a single half-sized
  wave. [Keeping the previous allowance](results/g16v/policy_variant.csv)
  helped. [Bounding retirement](results/g16v/policy_bound.csv) also
  checks the available surplus for a near-peak wave.
* [An initial candidate](results/g16v/initial_revisions_summary.csv)
  checked for retirement on each return and narrowed the batch count.
  At 65,536 defaults the first two warm pair medians rose by 15.32%
  and 12.34%. Destruction alone rose by 33.74% and 24.54%.
  The [placement screen](results/g16v/placement.csv) compared that
  version (`screennext`) with the old code (`screenref`). Moving
  retirement to batch allocation (`cold`) or to saving a spare
  (`saved`) was tested with both count widths. `full` restores the
  count width alone. The selected `cold64` keeps the original count
  width and records the account alongside the Win32 DWORD allocation
  granularity. The normal destructor has no added per-owner retirement
  check. The final comparison uses separate images.

## Sustained demand

Production revision `efb05055f`. [Per-wave medians](results/g16v/demand_summary.csv)
and [individual runs](results/g16v/demand.csv) for 131,072 simultaneous
owners. Each time is creation plus destruction in ns per owner. Each
column is an independent median. The last column is the median paired
percentage change against the preceding G16. Columns in the CSV refer
to waves starting at zero.

| Wave | G14 slots | G15 | Previous G16 | This G16 | Hits in this G16 | Change |
|---|---:|---:|---:|---:|---:|---:|
| 1 | 846.5 | 4,769.8 | 3,148.5 | 3,158.2 | 0 | −0.08% |
| 2 | 180.4 | 3,750.1 | 2,289.5 | 1,160.8 | 65,537 | −49.20% |
| 3 | 175.0 | 3,753.9 | 2,275.0 | 183.5 | 131,072 | −91.83% |
| 5 | 170.4 | 3,814.2 | 2,290.8 | 181.7 | 131,072 | −91.96% |

Wave 2 shows where the savings start. Both G16 revisions had the
same 65,535 misses. Destruction fell from 1,199 to 83 ns while
creation still took 1,078 ns. Wave 3 removed those misses. Creation
fell to 101 ns and destruction remained at 82 ns. The **full**
third wave including writes and verification took 325 ns versus
2,416 ns previously, 3,936 ns on G15 and 259 ns on G14. G14
allows movement on growth. Its default storage offers a different
maximum. It still led this test in both pair and full time.

[Five waves through trim](results/g16v/demand_total.csv) took
1,012.0 ms versus 1,845.5 ms previously, 3,022.7 ms on G15 and
333.6 ms on G14. The paired reduction against the previous G16 was
45.58% in eight wins out of eight. The total sums creation, checked
work, destruction and every explicit trim. It excludes host allocation,
statistics, memory sampling, printing and process exit.

In [independent shorter runs](results/g16v/prefixes/demand_total.csv)
we actually trimmed after two or three waves. Through two waves the
totals were 857.4 ms previously and 838.7 ms now (−2.72%, 5/8 wins).
The extra trim time of about 138 ms consumed most of the saving
from the second destruction. Through three waves the totals were
1,190.6 and 904.0 ms (−23.19%, 8/8 wins). The third wave is the
first with a clear net gain in this experiment.

### Memory paid for reuse

All numbers below are process deltas in MiB relative to a touched,
preallocated host array. The last sample follows explicit trim.
In these runs the peak Stable defaults used 9 MiB of images, 512 MiB of
data pages and 512 GiB of virtual ranges. That is 1.76% utilization
of enabled pages. None of those three sizes changed from G15.

| At 131,072 | First live private | First idle private | Fifth idle private | Fifth idle working set | Trim ms | Private after trim |
|---|---:|---:|---:|---:|---:|---:|
| G14 | 1,099.2 | 1,099.2 | 1,103.2 | 520.9 | 72.3 | 1,108.1 |
| G15 | 1,099.2 | 593.0 | 593.1 | 271.7 | 305.4 | 73.5 |
| Previous G16 | 1,035.3 | 523.6 | 524.5 | 267.3 | 139.4 | 10.8 |
| This G16 | 1,035.3 | 523.6 | 1,038.5 | 523.9 | 276.2 | 10.0 |

The extra 65,535 cached mappings cost about 514 MiB idle private
commit and 257 MiB of working set. Their open storage is just under
256 MiB. The private increment is consistent with the extra cost of
widely spaced pages observed independently below. G14 still had
its slabs after trim. A trim call does different work on each build.
No claim of lower idle memory at sustained peak follows from the
improved hit count.

### Saturation and declining demand

* A single wave through trim changed by +0.21% (two wins in four).
  The boundary profile of 65,537 then 65,538 changed by +0.26%.
  The step from 65,537 to 65,538 caused one miss on that request,
  then none. Some small differences went against the new code.
  The second wave pair at 65,537 took 184 ns versus 176 ns.
* At 69,632 live owners the third wave fell from 408 to 187 ns.
  The five-wave total including trim improved by 10.37%. At 147,456,
  the fourth wave had 131,073 hits and 16,383 misses and took 652 ns.
  The four-wave total improved by 30.32%. The cache cannot cover
  arbitrary working sets.
* The step down from 131,072 to 131,071 and then 130,816 retained
  all required mappings. No subsequent misses appeared when halving
  the demand to 65,536 either. The totals improved by 50.53% and
  23.71% respectively. An explicit trim and return to peak started
  with all misses and the original allowance again.
* After three peaks, 16 waves of 4,096 took 123 ns per pair, another
  240 waves took 125 ns and 8,192 waves of 1,024 took 75 ns. The
  paired increases during these phases were **51%, 59% and 31%**.
  Idle private commit fell to 510 MiB with 63,588 mappings left.
  Returning to 65,536 incurred 1,948 misses. The entire sequence
  through trim still improved by 9.88%.
* With a width of just two, 8,388,608 subsequent owner lifetimes
  reduced the cache to 65,473 mappings and 525 MiB private. During
  recovery the pair cost about 68 ns, up 33%. The entire sequence
  improved by 14.38%. Each retirement still incurs real OS work.
  These totals depend on the mix of peaks and small waves.

## Cold activation and steady state at 65,536

[G14 comparisons](results/g16v/slots/repeat_summary.csv) and
[G15 comparisons](results/g16v/repeat_summary.csv) use 24 fresh
process pairs each, 12 per exception mode. These are independent
of the larger five-wave experiment. The entries give paired changes
in creation plus destruction for the indicated maxima.

| Control | Cold | Second wave | Third wave | Third wave wins |
|---|---:|---:|---:|---:|
| G15 default | −18.16% | −48.23% | −48.85% | 24/24 |
| G14 default | +135.79% | −7.69% | −5.79% | 22/24 |
| G14 at 960 B | +8.98% | −26.95% | −27.65% | 24/24 |
| G14 at 256 B | −24.88% | −30.32% | −33.00% | 24/24 |

Default repeat creation won 24/24 comparisons against G14 on wave 3
(95 versus 128 ns). Destruction lost all 24 (76 versus 55 ns).
With writes and verification the full wave took 286 versus 250 ns,
**14.82% slower**. A smaller declared limit changes which writes can
succeed. The library never infers such a limit from a small initial size.

Default cold time was 1,906 versus 803 ns. In a separate
[VM-only sweep](results/g16v/stride.csv), placing 32,768 first
pages in a single reservation at 4 MiB intervals cost 906 ns per
commit and 780 ns per first write. Dense single-page commits and
touches cost 288 and 385 ns. Dense bulk commit cost 3 ns per page.
The sparse and dense placements increased private commitment by
256.51 and 128.25 MiB respectively. Each added about 128 MiB to
the working set. These process counters support a sparse translation
cost but cannot identify kernel allocations. The [replicated spacing
study](G16_MEDIUM.md#cost-of-the-first-page) found similar results.
First pages closer together would overlap independent forward growth
ranges. The new retention policy cannot remove cold activation or
reduce the live default page count.

The [independent population test](results/g16v/mass_comparison.csv)
separately accounts for the owner lookup index. With 65,536 defaults,
4.5 MiB of used images filled 1.76% of enabled storage. G16 private
growth was 517.76 MiB against 581.74 MiB on G15. Excluding index
initialization the deltas were 517.76 and 517.61 MiB. The saving
comes from the [sparse index](G16_INDEX.md). With actual maxima of
960 B or 256 B the same test used 64 or 32 MiB of data pages and
68.73 or 36.67 MiB private, giving 7.03% or 14.06% utilization of
enabled storage. These measurements exclude the host array.

For 131,072 defaults the [OS samples](results/g16v/mass_mem.csv)
distinguish capacity charged to entries from total reservation size.
The grouped allocator kept 64 MiB of address space beyond the
512 GiB assigned on the second and third waves. Its unused portions
did not increase the 512 MiB of committed data. The final trim left
zero live or cached storage mappings.

The [same test](results/g16v/mass_summary.csv) uses 64-owner timing
groups and a separate checked pass. With exceptions enabled, the
third wave at 131,072 had p99 group means of 222 ns per creation
and 156 ns per destruction against 3,045 and 5,345 ns for G15 and
191 and 123 ns for G14. The full pass ran at 3.35 million owners/s
against 0.26 and 3.88 respectively. At this width its pooled
third-wave pair median of 183 ns was slightly below G14's 188 ns.
The five-wave driver above had the opposite ordering. Neither test
shows a consistent lead over slots for this population.

### Reallocating the host array

The [vector test](results/g16v/owner_summary.csv) allocates and
releases a `std::vector<XBuffer<Small>>` each wave, including moves
of the factory results. Each timing uses 16 paired processes and
each process contributes the mean of two warm waves. Memory uses
separate observer processes. The first proxy must still see the
same value and arena address after all insertions and must fail
after destruction.

| 65,536 defaults | First live private MiB | Cold pair ns | Warm pair ns | Warm full ns |
|---|---:|---:|---:|---:|
| Reserved array, G14 | 601.75 | 880 | 252 | 331 |
| Reserved array, G15 | 601.77 | 2,410 | 402 | 584 |
| Reserved array, G16 | 533.80 | 1,958 | 402 | 548 |
| Growing array, G14 | 610.05 | 1,195 | 583 | 665 |
| Growing array, G15 | 610.06 | 2,867 | 869 | 1,055 |
| Growing array, G16 | 540.60 | 2,388 | 823 | 964 |

With vector capacity reserved, the warm pair cost 59.45% more
than G14 and 1.01% more than G15. Creation alone cost 315 ns
versus 188 and 252 ns. The warm pair improved 1.43% against
the previous G16. The vector's G16
elements occupy 256 B each against 320 B on G15. This saves
4 MiB plus roughly 64 MiB in index initialization. At the 256 B
arena maximum the G16 first peak was 52.68 MiB and warm pair
time fell by 24.71% against G14. When the vector grows on its
own MSVC moves 184,351 host objects to reach 92,170 slots.
This does not move their arenas. Reuse the array with `clear()`
when the application permits it. The [array study](G16_HOST.md#keep-the-array-destroy-its-elements)
separates the cost of the allocation from the factory move.

## Growth and ordinary use

The [48 KiB pressure cases](results/g16v/pressure.csv) accepted
1,038 balanced or 1,322 skewed writes across nine strings in each
exception mode. Local moves numbered 55 and 52 and copied 39,246
and 21,762 bytes respectively. These results match the preceding
G16. All [18 growth traces](results/g16v/growth.csv) match G15.
Automatic growth recorded zero whole moves and zero implicit layouts.
The default ceiling is still 4,194,240 bytes of payload. One 4 KiB
page initially provides 4,032 bytes after the 64-byte header.

The [ordinary comparisons](results/g16v/summary.csv) include 24
pairs per row with four code placements and both exception settings
reported separately. All 68 paired medians improved over main
`a1a4bd1eb` and 61 improved over G15. Against G15 the read/write
case improved by 39.32% off and 39.09% on. Pre-reserved integer
append (`reserve2048`) improved by 2.58% and 4.25%. The slowest
relative median was rewriting 64 integers with exceptions enabled,
up 3.94%. Its four placements ranged from −8.00% to +4.46%.
The wire case with exceptions enabled was consistently slower,
up 1.88% with zero wins in 24 pairs.

An [additional three-way comparison](results/g16v/direct/summary.csv)
alternated the same current images with G15 and the previous G16,
with 15 ms minimum per case. Checksums and workload signatures
were verified. Against G15, 62 of 68 paired medians improved.
Rewriting 64 integers with exceptions enabled took 2.28% more
time than G15 and 2.62% less than the previous G16. Wire time
again increased relative to G15 (+1.61%) and barely changed
against the previous G16 (−0.02%). Across the 68 comparisons
to the previous G16 the median paired change was −0.003%.
Individual results ranged from −3.38% to +3.12%. The latter was
unreserved `vec2048` with exceptions enabled. Without exceptions
`default16` was 2.45% slower in 24 losses. Single-owner tests
remain sensitive to code layout and have residual regressions.

### Repeatability and tails

Three separate comparisons at 65,536 defaults each used 24 pairs
against the previous G16. The historical CSV column names `grouped`
and `range` denote the previous and current builds. Changes below
refer to creation plus destruction. The large warm regression in
the initial candidate did not recur consistently after the change
at the batch boundary.

| Run | Cold | Second wave | Third wave |
|---|---:|---:|---:|
| [First](results/g16v/revisions_summary.csv) | −2.33% | −0.68% | +1.78% |
| [Second](results/g16v/again/revisions_summary.csv) | −1.61% | +0.33% | −0.48% |
| [Third](results/g16v/third/revisions_summary.csv) | −2.60% | −2.36% | −1.04% |

Each [tail experiment](results/g16v/tail_long_summary.csv) and
[independent repeat](results/g16v/repeat/tail_long_summary.csv)
used 32 pairs per cell against G15, rotating through four link
placements. A batch makes 1,024 appends of 31 bytes across nine
strings. The cold case trims before starting the clock. Growth
events are sampled in a separate pass.

| Batch p99 change | 2,048 off | 4,096 off | 2,048 on | 4,096 on |
|---|---:|---:|---:|---:|
| Balanced cold | −3.81% | +1.93% | −3.44% | −0.82% |
| Skew cold | −6.01% | +0.28% | −5.42% | −5.95% |
| Balanced warm | −3.92% | −3.88% | −5.83% | −4.95% |
| Skew warm | −6.93% | −6.06% | −8.89% | −8.07% |

The paired change in **individual** growth p99 was zero at the
observed 100 ns granularity throughout the first run. In the repeat
it was −6.46% off and +4.91% on for balanced cold and zero elsewhere.
The four layouts for balanced cold with exceptions ranged from
−17.22% to +50.89%. This does not establish a cold tail advantage.
None of these small single-owner workloads qualifies for the extra
retention budget.

## Validation and reproduction

The release suite passed 346/346, plus the single-header check,
clang-cl probes, cache-disabled and scrub builds. Each exception
mode passed 100,000 ASan differential steps, 80,000 ASan stress
steps, 50,000 mixed replacements, 624,240 threaded checks and nine
descriptor refusal and recovery scenarios. The timing header
digests matched the production headers. The [dedicated ASan
test](demand_limits.py) uses a disposable copy with both budgets
scaled from 2,048 units to 32. It injects memory query failure,
low physical memory, low commit, insufficient address space and
descriptor refusal. A successful retry and a later refusal must
both obey their limits. The test also forces eight competing
workers and a cross-thread transfer of 2,048 mappings. It checks
stale proxy rejection and release of both budgets. See the
[exception-on](results/g16v/demand_on.csv) and
[exception-off](results/g16v/demand_off.csv) observations. These
are controlled failures. No real system memory exhaustion or
non-Windows host was tested.

The [burst driver](demand_waves.cpp) runs serially on logical
CPU 6. The [schedule](demand_waves.py) rotates build order within
each matched group. Sustained demand uses eight observations per
build, four per exception mode. The smaller profiles have four
each and the separate two- and three-wave trials have eight each.
The checker requires enough headroom for the extra allowance.
It replays all 728 phases across 136 processes, verifies cache
counts, checks the return to the base budget and regenerates the
summaries. The [primary timing log](results/g16v/activity.csv)
has median system CPU utilization of 21.4% from the demand run
through the vector test and a minimum of 74,899 MiB available.
The [two subsequent mass repeats](results/g16v/repeat_activity.csv)
had a median of 28.5%. Other desktop activity was uncontrolled.

Run from the repository root with Python 3.11 and an MSVC x64
developer shell. Set the four source paths to the revisions at
the top of this report. Use new output directories. The direct
comparison below also works with the three corresponding sets of
already built images after checking their digests and workloads.

```powershell
$b = "bench/varlen"
$r = "$b/results/g16v"
python -B "$b/demand_limits.py" limits_build
python -B "$b/demand_waves.py" demand_build --prepare $g14 $g15 $before $after
python -B "$b/demand_waves.py" demand_build --measure demand_data
python -B "$b/demand_waves.py" demand_build --measure prefixes_data --prefixes
python -B "$b/review_g14.py" paired_build --g16-pair --prepare $g15 $before $after
python -B "$b/review_g14.py" paired_build --g16-pair --measure paired_data --ms 15
python -B "$b/demand_waves.py" $r --check
python -B "$b/demand_waves.py" "$r/prefixes" --prefixes --check
python -B "$b/check_ranges.py" $r
python -B "$b/host_storage.py" $r --check
```

See the [earlier pool](G16_POOL.md#checks-and-replay) and
[growth](G16_MEDIUM.md#reproduction-and-limits) reports for the
remaining drivers and controls.
