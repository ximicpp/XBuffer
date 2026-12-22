# G16 · Acquiring Stable buffers into a fresh owner array

Windows x64, MSVC 19.44, C++20. Production revision `1091c1b41`
compared with the [preceding G16](G16_DEMAND.md) at `6199eb50b`,
G15 Stable `562a88fa8`, G14 movable slots `b47043cb6` and the common
API on main `a1a4bd1eb`. No interface, object layout or arena limit
changes. Default `create()` continues to reserve 4 MiB including the
64-byte header and initially opens one page. The library does not
require any change to the caller's allocator.

## Two sources of first access cost

In the preceding G16, acquiring and destroying 65,536 default
buffers in already allocated storage was faster on repeat than G14
slots. [Allocating a vector each wave](results/g16v/owner_summary.csv)
gave a different result. The pair cost 402 ns per owner against 252
for the slots. Creation alone took 315 ns. In the earlier [factorial
test](G16_HOST.md#keep-the-array-destroy-its-elements), avoiding
the move into the vector helped far less than keeping the array.

These tests involve two sets of pages. A 256-byte C++ host object
lives in the array. Its first 4 KiB of arena storage lives in a
separate virtual range. A repeat hit can reuse the arena while the
first write to a new host page still incurs a fault. Windows separates
[commitment and first physical access](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc).
The [process counters](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex)
report total faults. They do not identify the faulting instruction,
the page, a translation-cache miss or a disk operation.

The [first experiment](results/g16w/pilot/host_summary.csv) varied
when the host pages were touched, while keeping owner lifetimes and
checked writes the same. With a move from the factory, the old G16
had a warm median of 4,103 faults during construction. Touching one
byte per page ahead of time moved the 4,103 faults into the touch
phase. Construction went from 336 to 127 ns. The touch phase cost
24 ns. Including touch, creation, destruction, allocation and release,
the paired saving was 42.67% in six wins out of six. Direct factory
construction showed a similar saving. Fully zeroing the array was
more expensive than touching one byte per page. This was a diagnostic
with raw storage. Never write through a vector's unused capacity.

## How the cache changed

On a spare hit the old code performed volatile loads of idle host
words 16 and eight entries ahead. The next entry to be reused is
at the end of the batch. Win64 now issues hints for the host word
and first payload line of the next 32 entries whenever the nonempty
batch count is divisible by 32. It makes one volatile read four
entries ahead when there are at least five entries. These hints
can overlap work without making each of those 32 reads mandatory.
The previous schedule remains on other targets.

The precondition is the same as for taking an entry. The batch is
nonempty, exclusively held and cannot be trimmed by another worker.
Only initialized entries in the current batch are addressed. Each
still has its first page open and a live null owner pointer in the
header. No caller data is read by a volatile load. No live mapping
is prefetched on behalf of a different owner. The code does not touch
the next element of the caller's array. It makes no new allocation,
issues no VM call and adds no state or field access checks.

In the MSVC host test, `dumpbin /disasm:nobytes` shows a low-five-bit
test followed by a jump around 32 unrolled pairs of `prefetcht0` and
`prefetchw`. A comparison with four guards the remaining host-word
load. The linked executable's `.text` virtual size increased by
1,232 bytes with exceptions both on and off. The experiment identifies
an interaction between host first writes and spare acquisition. It
does not isolate a particular CPU stall or assume all prefetch hints
are honored.

### Screening the alternatives

The [first screen](results/g16w/pilot/look.csv) compared 12 load
schedules and the [second](results/g16w/pilot/stage.csv) compared
24. Each used three fresh processes per condition and three warm
waves per process. We screened on the exception-enabled build with
fresh and retained storage. Removing lookahead entirely reduced fresh
creation but roughly doubled retained-array creation time. Increasing
the distance of the individual reads had little benefit on fresh
storage. The next two screens used both exception settings and the
actual mass and vector drivers.

* [Eight pairs per case](results/g16w/pilot/contest_summary.csv).
  Reading eight header words together (`burst`) saved 38.25% on fresh
  vectors but cost 6.11% on reused arrays and 20.72% on reused arrays
  at the 960 B maximum. Grouped reads of 16 words starting eight
  entries ahead (`b16`) also helped fresh vectors but cost 5.13% on
  reuse at the default limit. Hints for 16 followed by a single read
  four ahead (`packed`) improved both default cases.
* [Six pairs per case](results/g16w/pilot/variants_summary.csv).
  The eight-entry hint group (`four`) cost 13.89% on reused arrays.
  Sixteen hints and a two-entry read distance (`two`) gave the fastest
  paired change on default reuse but regressed 4.46% at 960 B.
  The selected 32-entry group (`wide`) improved default fresh and
  reused pair times by 39.39% and 7.69% with six wins in each. At
  960 B the pair increased by less than 1% and full time decreased
  by less than 1%. The formal runs below use independent processes.

## New vector on every wave

The [four-placement comparison](results/g16w/host_positions_summary.csv)
relinks the actual [vector driver](host_storage.cpp) at four distinct
entry offsets modulo 64, confirmed from linker maps. Each process
reserves an array for 65,536 elements, moves in the factory results,
writes and verifies all records and frees the vector. Each of its
three waves has an independent host allocation. The warm observation
is the mean of the last two waves. Within each exception mode, each
revision runs once in each position per placement. The table shows
median changes across 16 paired processes. Negative means faster.

| Control | Exceptions | Cold pair | Warm creation | Warm pair | Warm full | Warm pair wins |
|---|---|---:|---:|---:|---:|---:|
| Previous G16 | Off | +1.60% | −48.44% | −37.93% | −28.18% | 15/16 |
| Previous G16 | On | −0.12% | −41.11% | −33.60% | −26.11% | 15/16 |
| G15 | Off | −15.56% | −32.18% | −37.64% | −30.19% | 16/16 |
| G15 | On | −13.11% | −29.38% | −34.43% | −29.63% | 15/16 |
| G14 | Off | +117.53% | −3.81% | +6.04% | +23.33% | 6/16 |
| G14 | On | +123.40% | −10.44% | −0.54% | +17.30% | 8/16 |

The previous G16 lost the warm pair in all eight placement and
exception medians. The advantage ranged from 18.21% to 44.85%.
Against G14 the changes ranged from −5.93% to +35.46%. This does
not establish parity with the slots. The [individual observations](results/g16w/host_positions.csv)
show substantial variation even within a placement.

### Independent check of host page faults

The [raw array control](host_faults.cpp) allocates aligned storage
for 65,536 owners. Only the benchmark writes to the unused byte array,
before starting any owner lifetimes. Mode 0 first touches pages
during construction. Mode 1 touches one byte on each page first.
Mode 2 zeros every byte first. Mode 3 retains the array across four
waves. All modes destroy every owner after each wave. The pair
includes allocation, any separate touch pass, construction,
destruction and any array release. Full time adds checked writes.
Each process contributes the median of its three warm waves to
each metric. Pair time is summed within a wave before taking
medians, so component medians need not add up to it.

| Warm, move factory result | Touch faults | Construction faults | Previous pair ns | Revised pair ns | Paired change | Wins |
|---|---:|---:|---:|---:|---:|---:|
| Lazy | 0 | 4,103 | 458 | 313 | −38.67% | 8/8 |
| One byte per page | 4,103 | 0 | 203 | 188 | −9.06% | 7/8 |
| Zero all bytes | 4,103 | 0 | 236 | 237 | −8.01% | 6/8 |
| Retain host allocation | 0 | 0 | 264 | 199 | −19.36% | 5/8 |

The [measured faults](results/g16w/host_faults_summary.csv) were
the same on both G16 versions in these warm cases. The new schedule
saved time with the same fault count. With direct construction
and lazy first access, the pair improved by 42.02% in eight wins.
With a move and lazy access, cold pair time went up 2.39% in this
control, with two wins. It still incurred 135,488 construction
faults. The grouped lookahead has no spare to use on first creation.
The [raw runs](results/g16w/host_faults.csv) show material variation.
For example, the revised lazy warm pairs ranged from 218 to 379 ns
between processes. Use the vector comparison for application cost.

### Process memory and vector growth

The [separate owner experiment](results/g16w/owner_summary.csv)
samples process changes from before address indexing and vector
allocation. These are MiB for a reserved vector of 65,536 owners.
Live and idle use the first wave. Trim follows all three waves.
The values are the midpoint of two instrumented runs, one per
exception setting. Timings use a separate 16 pairs per comparison.

| Revision and ceiling | Live private | Live working set | Idle private | After trim |
|---|---:|---:|---:|---:|
| G14 slots | 601.75 | 280.49 | 581.71 | 583.71 |
| G15 | 601.76 | 280.57 | 588.54 | 69.57 |
| Previous G16 | 533.78 | 276.66 | 519.10 | 5.36 |
| Current G16 | 533.79 | 276.67 | 519.11 | 5.37 |
| Current G16, 960 B | 84.75 | 84.51 | 70.07 | 5.16 |
| Current G16, 256 B | 52.69 | 52.51 | 38.02 | 5.17 |

The current and previous G16 have effectively the same private
charge. The 11.30% saving over G15 comes largely from the earlier
[address index](G16_INDEX.md) change (64 MiB) and the
[smaller owner](G16_HOST.md) (4 MiB). This does little for the
marginal cost of another default buffer. Its maximum payload is
4,194,240 B and its initially open payload is 4,032 B. Together
the buffers reserve 256 GiB and open 256 MiB for 4.5 MiB of used
images, or 1.76% occupancy. Genuine 960 B and 256 B ceilings use
64 and 32 MiB of open pages for 7.03% and 14.06% occupancy. The
caller must be able to meet the smaller bound. Short initial
contents do not change a default owner's ceiling.

Here a fresh reserved vector improved warm pair time over previous
G16 by 34.88%. Compared with G14 it took 8.60% longer, or 25.31%
longer including checked writes. With automatic vector growth MSVC
moved 184,351 host objects while growing capacity to 92,170.
The warm pair improved by 18.19% over the previous G16 and
remained 14.98% slower than G14. The driver checks that the first
arena's address and proxy survive every vector growth sequence,
and that the proxy is invalid after destruction. A host move
does not count as an arena relocation.

## Already allocated storage

Direct comparisons at 65,536 live owners used 24 pairs of fresh
processes, twelve with exceptions and twelve without. Each process
reports a cold wave and two subsequent waves. Each column uses the
median of paired percentage differences, so the medians of the
times need not give the same percentages. Pair time includes
creation and destruction. Full time adds writes through safe proxies
and verification of the integer and short string in every owner.

| Comparator and maximum | Cold pair | Second pair | Third pair | Third wins |
|---|---:|---:|---:|---:|
| [Prior G16](results/g16w/revisions_summary.csv), default | −0.05% | −9.96% | −9.21% | 24/24 |
| [G15](results/g16w/repeat_summary.csv), default | −15.20% | −56.17% | −56.80% | 24/24 |
| [G14 slots](results/g16w/slots/repeat_summary.csv), default | +130.92% | −10.39% | −6.98% | 16/24 |
| G14, 960 B | +7.12% | −25.25% | −23.72% | 23/24 |
| G14, 256 B | −26.80% | −28.47% | −26.95% | 22/24 |

Against the prior G16 the third wave's creation fell from 95.4
to 79.0 ns, while destruction rose from 79.0 to 80.8 ns (+3.32%
paired). Full time improved by 5.51%. With genuine 960 B and
4,033 B ceilings, third-wave pair changes were +0.04% and +0.65%.
Comparing defaults with G14, the full third wave still took 344 ns
against 275 ns (+16.72% paired). The pair saving does not extend to
all application work. Time medians across these independent campaigns
vary. Use the paired results within each campaign.

In a [second 24-pair run](results/g16w/again/revisions_summary.csv)
against the previous G16, default cold pair time changed by +0.49%.
Warm improvements were 5.49% and 3.59% with 13 and 16 wins.
Third-wave creation improved 17.34% and destruction took 7.21%
longer. With a 960 B ceiling the third pair was 3.78% slower. With
4,033 B, the second pair took 7.00% longer and the third improved
1.23%. A faster acquisition does not guarantee a faster release.

The [population sweep](results/g16w/mass_time.csv) uses six
permutations of the three builds per exception setting. These are
additional 12-pair comparisons of defaults. The columns at right
refer to the third wave. The checker matches runs by build order
round and exception mode before computing percentage changes.

| Owners | Control | Cold pair | Warm pair | Warm wins |
|---:|---|---:|---:|---:|
| 65,536 | G14 | +134.30% | −2.28% | 6/12 |
| 65,536 | G15 | −18.46% | −50.44% | 11/12 |
| 131,072 | G14 | +244.39% | −5.58% | 10/12 |
| 131,072 | G15 | −31.07% | −94.94% | 12/12 |

The [separate time medians](results/g16w/mass_comparison.csv)
for the 65,536 warm pair were **199 ns on G16 and 176 ns on G14**.
This ordering reverses the sign of the paired result. Wins split
evenly. Pooling the exception settings also hides variation.
At 131,072 with exceptions enabled, third-wave creation and
destruction p99 were 134 and 213 ns per owner. The G14 values were
171 and 249 ns. With exceptions disabled G16 gave 162 and 144 ns
versus 180 and 85 ns. These are medians of the p99 of 64-owner
batch means. [Complete throughput](results/g16w/mass_summary.csv)
was 2.98 versus 3.17 million records/s with exceptions and 3.19
versus 4.17 without. The first page activation and checked record
work remain material.

The mass driver preallocates host storage and measures indexing
separately. Excluding both, 65,536 default owners used 517.78 MiB
of private commit versus 517.62 on G15, despite opening 256 MiB
of data pages. At 131,072 the corresponding readings were 1,035.34
and 1,035.09 MiB. This explains why a lower process startup cost
does not translate into proportional steady-state savings.

## Sustained peak, saturation and shrinkage

The [same cache budget](G16_DEMAND.md) is in effect on both G16
revisions. The [131,072-owner experiment](results/g16w/demand_summary.csv)
uses eight matched groups and makes all owners live before writing
or destroying any of them.

| ns per owner | G14 slots | G15 | Previous G16 | Current G16 |
|---|---:|---:|---:|---:|
| Cold pair | 913 | 4,730 | 3,164 | 3,175 |
| Third pair | 166 | 3,722 | 189 | 159 |
| Third full | 248 | 3,908 | 333 | 302 |
| Fifth pair | 168 | 3,664 | 188 | 150 |
| Fifth full | 252 | 3,847 | 345 | 291 |

On the third wave both G16 revisions hit 131,072 times. Creation
dropped from 104 to 75 ns. Destruction was 82 and 83 ns. The new
pair won all eight comparisons against the prior G16 on the third
and fifth waves. Including all five waves and trim, [total time](results/g16w/demand_total.csv)
improved by 3.06% paired, six wins out of eight. Medians were
982 ms versus 1,005 ms previously, 3,034 ms on G15 and 335 ms on
G14. G14 retained 1,108 MiB private after trim. G16 returned to
10 MiB from 1,038 MiB idle. The new prefetches did not change the
512 MiB of open storage or the 512 GiB charged to cached mappings.

At 147,456 the fourth wave recorded 131,073 hits, 16,383 misses
and a pair time of 627 ns. Its four-wave total was **1.20% slower**
than the prior G16, zero wins in four. At 69,632 the total was
2.08% slower with one win in four. After three peaks, switching
to 4,096 and then 1,024 brought idle private memory down to
510 MiB. Returning to 65,536 required 1,948 misses on both
revisions. The complete sequence improved by 3.94% with two wins
in four. The two-owner recovery sequence improved by 1.20% with
three wins. This is weak evidence about small timing differences.
The additional cost of giving idle pages back remains.

### Short waves and partial groups

The [width sweep](results/g16w/widths/demand_summary.csv) primes
each population, then constructs and destroys roughly 262,144
owners at that width. All 15 widths had zero misses after priming.
At 32, 33 and 34 live owners the paired change against the preceding
G16 was −5.65%, −3.56% and −5.12%. One owner is in the hot entry,
so 33 is the first complete group. The change was −5.80% at 129
owners, the first complete descriptor plus the hot entry. At two
owners the difference was −0.11%, with five wins in eight. The
largest improvement was 31.65% at 4,096. Full time increased
slightly at widths two, five and 130, by at most 0.93%. Each
comparison uses eight pairs. The repeated operations inside each
process are a single observation.

## Where the cold gap remains

In the [VM-only probe](results/g16w/stride.csv), Windows committed
32,768 separate pages 4 MiB apart inside one reservation. Each
commit took 1,133 ns and first touch took 882 ns. The same calls
at 4 KiB spacing took 279 and 502 ns. Dense bulk commit took
2.7 ns per page. Live private charge was 256.51 MiB for sparse
placement against 128.25 MiB for dense placement. Both working
sets grew by about 128 MiB. Fault counts after touch were 65,673
and 32,838. See the [replicated control](G16_MEDIUM.md#cost-of-the-first-page).
These measurements are consistent with additional backing for
sparse address translation. Process counters cannot attribute each
kernel allocation.

The first page of each new default arena must be writable and its
remaining forward growth range must stay disjoint from every other
live arena's range. Even the isolated sparse activation in this run
cost more than the G14 cold pair. This does not prove an OS lower
bound. The grouped prefetch only runs when taking spare mappings
and cannot remove the cost of activating new ones.

### Changing the distance between first pages

[Six spacings](results/g16w/spacing/repeat_stride_summary.csv)
each kept a disjoint 4 MiB forward range per owner. Each of twelve
rounds used a fresh process per spacing, rotating and reversing
order. Each process committed and touched 32,768 first pages and
then made seven passes writing offsets 56, 64 and 128. The hot
result uses the median pass. The last column pairs the sum of
reserve, commit, first touch, decommit and release against the
4 MiB spacing within each round. This sum excludes the repeated
writes and the separate all-pages touch.

| Additional gap | Activation ns | Hot ns | Private MiB | Paired start through release |
|---|---:|---:|---:|---:|
| None | 1,904 | 44.65 | 256.508 | Reference |
| 4 KiB | 2,034 | 27.15 | 256.512 | +1.23% |
| 12 KiB | 2,054 | 23.52 | 256.512 | +1.66% |
| 64 KiB | 2,063 | 28.22 | 256.518 | +1.77% |
| 256 KiB | 2,076 | 30.43 | 256.539 | +6.61% |
| 4 MiB | 2,090 | 40.89 | 257.018 | +2.83% |

With a 4 KiB gap the [paired hot pass](results/g16w/spacing/repeat_stride.csv)
improved 46.24% with ten wins. Activation took 4.83% longer with
six wins. Each 4 KiB gap also costs another 128 MiB of virtual
space across the test set. The effect depends on the address
pattern. These writes alone cannot identify the cache or translation
mechanism. The [owner lookup](../../xbuffer_slot_storage.hpp)
uses alignment to recover a base and test whether two addresses
belong to the same owner. Inserting a page between 4 MiB ranges
breaks both assumptions. We did not change the production layout.

### Matching the protection passed at reservation

The [earlier study](G16_HANDOFF.md#other-experiments-before-changing-the-cache)
found little change to first activation for grouped reservations.
A [new comparison](results/g16w/protection/protection_summary.csv)
also measures independent reservations and includes teardown.
The two variants pass `PAGE_NOACCESS` or `PAGE_READWRITE` at reserve
time. Both then commit only one page per range with read/write
protection. The [VM driver](vm_groups.cpp) samples the first,
middle and last ranges outside the timer. It checks the allocation
base, original protection, 4 KiB committed prefix and reserved
state at both ends of the tail. For reserved pages the
[protection field is undefined](https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-memory_basic_information).
The last live prefix of each group is released with its reservation.
All other prefixes are [decommitted](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualfree)
individually first.

Across [16 alternating pairs](results/g16w/protection/protection.csv)
for groups of 16, matching protection improved commitment plus touch
by 3.84% but increased teardown by 3.87%. Total time changed by
+0.13% with eight wins. For independent ranges total time changed
by −0.60% with twelve wins. All four cases had median private charge
of 256.51 MiB. These results give little reason to change reservation
protection.

## Other operations and growth

The [ordinary operations](results/g16w/summary.csv) use 24 matched
triples for each of 34 workloads per exception mode. All six process
orders run at each of four placements. Each case has at least 12 ms
of work per image. All 68 paired medians improved over main and 61
over G15. Compared with G15, read and write together improved by
37.27% with exceptions off and 39.82% with exceptions on. The
2,048-integer reserved append improved by 1.06% and 7.84%. The
largest increase was 1.65% for reusing space for 512 integers
with exceptions off. Rewriting 64 integers increased by 1.11%
and 0.22%. The [raw triplets](results/g16w/pairs.csv) distinguish
the link layout from the execution order.

A [separate three-way run](results/g16w/direct/summary.csv)
used G15 and both G16 versions. It reproduced 61 of 68 improvements
by count relative to G15. Compared with the previous G16, 38 of
68 medians improved. The median change across cases was −0.04%,
ranging from −2.91% to +2.87%. The largest regression was
`str_append16` with exceptions, with only three wins in 24 pairs
and placement medians between +0.97% and +5.81%. Without exceptions
it improved by 0.48%. The reserved integer append improved by 0.47%
and 1.58% against the previous G16. The cache change has no role in
a single hot-entry hit. Similar timings on average do not rule out
code placement effects or losses on individual operations.

The [Stable comparison](results/g16w/tails.csv) against G15
uses an explicit initial 256 B and the standard maximum. The
8,192-record batch p50 decreased 31.03% off and 31.97% on over
24 pairs. Interleaving 4,096 writes improved 21.26% and 22.03%.
One-owner lifetime p50 decreased 2.24% and 6.25%. In the separate
timestamp test, destruction alone took 10.12 ns instead of
9.36 ns with exceptions disabled (+7.13%, zero wins). With
exceptions enabled it stayed near 10 ns. Single-owner results
do not predict the cost of destroying a large set.

[Pressure tests](results/g16w/pressure.csv) at the 48 KiB logical
limit accepted 1,038 appends under even demand and 1,322 with an
80% hot field. Local relocations and bytes copied were 55 and
39,246 B, then 52 and 21,762 B. At 8,192 writes without the 48 KiB
limit the corresponding counts were 66 and 285,138 B under even
demand and 44 and 94,953 B under skew. Both cases had eight logical
growths and seven increases in open storage. The [18 growth
traces](results/g16w/growth.csv) matched G15. Automatic growth
made zero whole-buffer moves and zero implicit rearrangements.

### Tail latency

Each [first run](results/g16w/tail_long_summary.csv) and
[repeat](results/g16w/repeat/tail_long_summary.csv) uses 32 paired
processes per row against G15 over four placements. A timed batch
appends 1,024 strings of 31 bytes to nine fields. The cold cases
trim before starting the timer. A separate pass times only appends
that need more capacity. The table gives median paired changes for
batch p99 by number of batches per process and exception setting.

| Pattern | 2,048 off | 4,096 off | 2,048 on | 4,096 on |
|---|---:|---:|---:|---:|
| Balanced cold | −3.26% | −5.67% | −0.49% | +1.71% |
| Skew cold | +2.39% | −2.02% | +0.29% | −0.94% |
| Balanced warm | −3.39% | −5.56% | −8.39% | −10.38% |
| Skew warm | −7.91% | −9.34% | −9.41% | −11.43% |

Warm batches improved in both experiments. Cold changes varied
with placement and sample size. The paired median change for
individual growth p99 was zero in every cell at the observed
100 ns resolution. This workload uses one live owner at a time.

## Verification and reproduction

The release suite passed 346/346. The [partial batch test](../../tests/test_proxy_limit.cpp)
covers 1, 4, 5, 31, 32, 33, 63, 64, 65, 127, 128 and 129 spares
in addition to the hot entry. It checks hit counts, stale proxies,
initial values and cache drainage. Single-header, cache-disabled,
scrub and clang-cl tests passed. Both exception modes passed
100,000 ASan differential steps and 80,000 ASan stress steps each,
plus 50,000 mixed replacements, 624,240 threaded checks, nine
descriptor refusal cases and the twelve [budget and transfer
tests](demand_limits.py). The budget fault injections use a local
test copy with scaled limits. We did not exhaust system memory
or test a different OS. Temporary copies of three result sets
with a false warm miss, inconsistent code offset or negative
fault count were rejected by the replay checks.

Measurements ran serially on logical processor 6. The initial
[activity log](results/g16w/activity.csv) shows a median 34.4%
system CPU utilization over the completed trials from demand
through first-use measurement. A session interruption cut off
the following population run. Its partial output was excluded.
The [resumed measurements](results/g16w/resume_activity.csv)
started the population sweep from scratch in a new directory
and used the original verified images. Their median system CPU
utilization was 37.4%. At least 98,503 MiB remained available
at these readings. The two standalone VM probes ran afterwards.
Other desktop work was uncontrolled. Small differences are
particularly sensitive to this environment.

From a Visual Studio x64 developer shell with Python 3.11, set the
source paths to the five revisions above. The previous G16 is
`$before` and the current one is `$after`. Use fresh directories.
The measurement commands run serially. The [driver for placements](host_placements.py)
uses the padding objects from the ordinary benchmark. The two
probe drivers and the placement tool retain executable digests.
The ordinary and tail manifests were checked against the measured
header files. The [preceding report](G16_DEMAND.md#validation-and-reproduction)
describes the demand and limit controls. The [pool study](G16_POOL.md#checks-and-replay)
links to the other workload drivers.

```powershell
$b = "bench/varlen"
$r = "$b/results/g16w"
python -B "$b/host_faults.py" pages --prepare $g14 $g15 $before $after
python -B "$b/host_storage.py" host --prepare $g14 $g15 $before $after
python -B "$b/review_g14.py" images --g16 --prepare $main $g15 $after
python -B "$b/host_placements.py" links --link host images
python -B "$b/demand_waves.py" waves --prepare $g14 $g15 $before $after
python -B "$b/density.py" mass --prepare $g14 $g15 $after
python -B "$b/review_g14.py" triple --g16-pair --prepare $g15 $before $after
python -B "$b/review_stable.py" fixed --prepare $g15 $after
python -B "$b/demand_waves.py" waves --measure wave_data --adaptive-before
python -B "$b/demand_waves.py" waves --measure widths --adaptive-before --widths
python -B "$b/host_placements.py" links --measure link_data
python -B "$b/host_faults.py" pages --measure page_data
python -B "$b/host_storage.py" host --measure host_data
python -B "$b/density.py" mass --measure mass_data
python -B "$b/review_g14.py" images --g16 --measure ordinary --ms 12
python -B "$b/measure_tails.py" fixed tails --batches 2048
python -B "$b/review_g14.py" triple --g16-pair --measure matched --ms 12
python -B "$b/review_stable.py" fixed --out short --rounds 24
python -B "$b/measure_tails.py" fixed more_tails --batches 4096
python -B "$b/stride.py" stride
python -B "$b/repeat_stride.py" stride spacing --spacing
python -B "$b/reserve_protection.py" protection
python -B "$b/check_ranges.py" $r
python -B "$b/check_host_pages.py" $r
python -B tools/amalgamate.py --check single_include/xbuffer_single.hpp
```
