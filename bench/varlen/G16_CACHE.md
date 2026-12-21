# G16 · Stable small-owner cost and cache layout

Windows x64 at `90daeb36b` on `codex/g16-stable-density`. The references are
G14 `b47043cb6`, G15 `562a88fa8`, main `a1a4bd1eb` and the two preceding
G16 revisions `d3f13ae99` and `5f7b24c45`.

## Decision

Keep the cache reordering and the [fixed-range allocation changes](G16_RANGES.md).
Use ordinary `create()` for a 4 MiB default range. If the entire arena
has a proven smaller maximum, pass that bound once. Small initial data
alone gives no permission to reduce the growth limit.

```cpp
auto b = xbuffer::XBuffer<Small>::create(256, xbuffer::stable(960));
```

The 960 B limit includes arena metadata, alignment, all containers and
spare room. A later write that would exceed it fails. The buffer never
silently promotes to a larger range.

**Default creation still trails G14 slots.** At 65,536 owners G16 reduced
cold and repeat pair time against G15 in all 12 primary comparisons
for each phase. It lost all 12 in each phase against G14. Cold creation
alone fell from 2,332 to 1,987 ns and destruction from 184 to 102 ns.
Repeat creation changed from 208 to 173 ns, destruction from 184 to
106 ns. Including the write and read, repeat throughput was 2.32 million
owners/s versus 1.82 for G15 and 3.47 for G14. The repeat creation
batch p99 fell from 1,099 to 381 ns, still above G14's 222 ns. The
cold creation batch p99 had mixed results. Its median was 4.13 µs
versus 4.65 µs on G15 but the paired percentage median was +3.5%.
Explicit trim took 154 ms versus 320 ms on G15. G14 took 38 ms
and retained 512 MiB committed.

The sparse directory saved about 64 MiB against G15 at this count,
including the index in private commit. Excluding directory initialization,
all three versions used about 518 MiB. G16 committed 256 MiB of data and
the used arenas occupied 4.5 MiB. Data page utilization is still only
1.76% on this workload. In the separate 32,768-page control, committing
one page every 4 MiB cost 1,047 ns per page and touching each cost
911 ns, before constructing a single object. Contiguously committing
the same data in one call and touching it took 2.5 and 394 ns per page.
These component measurements help explain the cold gap. An absolute
lower bound remains unknown.

At 131,072 ordinary owners, repeat cost includes 65,535 misses.
The earlier cache budget of 256 MiB of extra enabled storage and
256 GiB charged to extra mappings stays in effect. The single hot entry
per thread and partially used groups are additional. Repeat destruction
fell from 2,676 ns to 1,368 ns against G15. Its batch p99 fell from
6.46 µs to 3.27 µs. At this size the repeat pair still takes 2.43 µs
against 0.21 µs on G14, whose slots can move.

### When a smaller bound helps

* At 65,536 owners with a 256 B hard limit, the G16 pair took 186 ns
  cold and 121 ns on repeat, faster than the G14 control's 229 and 150 ns.
  The same 4.5 MiB of images fit in 32 MiB of data pages for 14.06%
  utilization. Private commit was 37 MiB versus 133 MiB on G14 and
  582 MiB on G15.
* At 960 B the G16 pair was faster on repeat (130 versus 146 ns)
  but slower cold (254 versus 230 ns). At 131,072 with the same bound
  all owners fit in cache and the repeat pair was still about 130 ns.
* Crossing from 4,032 to 4,033 B at 65,536 owners moved private commit
  from 261.1 to 261.6 MiB. The 4,033 B repeat pair took 151 ns versus
  202 on G14 and 397 on G15. Separate initial commitments still make
  the cold pair more expensive than G14's contiguous slots.
* At 16,384 owners with a 65,472 B cap, G16 private commit was 67 MiB
  versus 1,091 MiB on G14 and 194 MiB on G15. G14 committed 1,024 MiB
  of data but touched only 64 MiB. Both Stable versions committed and
  touched 64 MiB.

The [first process call](results/g16d/first.csv) had a median of 31.3 µs
for G16, 30.95 µs for G15 and 50.4 µs for G14 across 12 fresh processes
per version. The G16 private increase was 28,672 B versus 67,248,128 B
for G15. These measurements exclude the statically allocated directory.

## Many small live buffers

All times below are medians of 12 fresh-process observations, six
per exception setting. Each column has its own median. Pair means
create plus destroy on the same sample in ns per owner. Full includes
writing an integer and a short string and checking both. Cold is the first
batch after index initialization. Repeat is cycle 2, the third batch.
See the [combined table](results/g16d/mass_comparison.csv) for all
counts, creation and destruction separately, and explicit trim cost.

| Live | Limit B | Revision | Cold pair | Repeat pair | Cold full | Repeat full |
|---|---|---|---:|---:|---:|---:|
| 16,384 | default | G14 | 873.7 | 190.5 | 977.1 | 268.8 |
| 16,384 | default | G15 | 2,482.1 | 397.5 | 2,658.6 | 531.3 |
| 16,384 | default | G16 | 2,060.1 | 275.8 | 2,252.6 | 419.5 |
| 65,536 | default | G14 | 884.1 | 210.0 | 990.5 | 288.1 |
| 65,536 | default | G15 | 2,517.5 | 397.8 | 2,685.3 | 548.0 |
| 65,536 | default | G16 | 2,082.8 | 282.4 | 2,253.7 | 431.6 |
| 131,072 | default | G14 | 895.5 | 213.1 | 1,003.2 | 293.8 |
| 131,072 | default | G15 | 4,982.4 | 3,898.1 | 5,167.6 | 4,046.2 |
| 131,072 | default | G16 | 3,295.8 | 2,430.9 | 3,486.4 | 2,567.3 |
| 65,536 | 256 | G14 | 229.1 | 149.6 | 309.2 | 210.8 |
| 65,536 | 256 | G15 | 2,511.1 | 403.2 | 2,681.3 | 553.7 |
| 65,536 | 256 | G16 | 186.0 | 121.0 | 267.4 | 184.4 |
| 65,536 | 960 | G14 | 230.2 | 146.0 | 312.2 | 208.5 |
| 65,536 | 960 | G15 | 2,512.8 | 385.7 | 2,688.7 | 538.2 |
| 65,536 | 960 | G16 | 254.0 | 130.5 | 336.6 | 192.0 |
| 65,536 | 1984 | G14 | 333.1 | 157.2 | 414.7 | 217.7 |
| 65,536 | 1984 | G15 | 2,510.5 | 398.4 | 2,680.0 | 543.3 |
| 65,536 | 1984 | G16 | 344.9 | 142.0 | 427.9 | 204.8 |
| 65,536 | 4032 | G14 | 519.7 | 169.6 | 608.1 | 236.5 |
| 65,536 | 4032 | G15 | 2,482.3 | 387.1 | 2,651.5 | 530.7 |
| 65,536 | 4032 | G16 | 564.4 | 133.3 | 650.6 | 197.2 |
| 65,536 | 4033 | G14 | 876.7 | 201.6 | 978.4 | 282.4 |
| 65,536 | 4033 | G15 | 2,483.9 | 396.6 | 2,659.5 | 550.8 |
| 65,536 | 4033 | G16 | 1,311.5 | 150.7 | 1,418.4 | 227.7 |
| 131,072 | 960 | G14 | 225.0 | 143.3 | 305.5 | 210.3 |
| 131,072 | 960 | G15 | 4,970.1 | 3,868.2 | 5,139.7 | 4,016.8 |
| 131,072 | 960 | G16 | 255.7 | 130.2 | 338.1 | 193.3 |
| 16,384 | 65472 | G14 | 948.6 | 262.9 | 1,095.2 | 377.7 |
| 16,384 | 65472 | G15 | 2,497.7 | 386.9 | 2,671.7 | 547.4 |
| 16,384 | 65472 | G16 | 1,364.6 | 174.5 | 1,485.7 | 264.2 |

### Memory in MiB

Virtual bytes are OS mapping sizes. Private includes the owner index and
excludes the preallocated host array. Idle is committed mapping storage
after the first destruction wave. Trim private is the remaining process
increase after the last wave and explicit trim. The OS measurements were
taken separately from timing, once per exception mode.

| Live | Limit B | Revision | Virtual | Commit | Resident | Private | Idle | Trim private |
|---|---|---|---:|---:|---:|---:|---:|---:|
| 16,384 | default | G14 | 128.0 | 128.0 | 64.0 | 193.5 | 128.0 | 198.5 |
| 16,384 | default | G15 | 65,536.0 | 64.0 | 64.0 | 193.5 | 64.0 | 65.6 |
| 16,384 | default | G16 | 65,536.0 | 64.0 | 64.0 | 129.5 | 64.0 | 1.4 |
| 65,536 | default | G14 | 512.0 | 512.0 | 256.0 | 581.7 | 512.0 | 583.4 |
| 65,536 | default | G15 | 262,144.0 | 256.0 | 256.0 | 581.7 | 256.0 | 70.0 |
| 65,536 | default | G16 | 262,144.0 | 256.0 | 256.0 | 517.7 | 256.0 | 5.3 |
| 131,072 | default | G14 | 1,024.0 | 1,024.0 | 512.0 | 1,099.2 | 1,024.0 | 1,108.7 |
| 131,072 | default | G15 | 524,288.0 | 512.0 | 512.0 | 1,099.2 | 256.0 | 75.7 |
| 131,072 | default | G16 | 524,288.0 | 512.0 | 512.0 | 1,035.3 | 256.0 | 10.5 |
| 65,536 | 256 | G14 | 64.0 | 64.0 | 64.0 | 132.8 | 64.0 | 133.0 |
| 65,536 | 256 | G15 | 262,144.0 | 256.0 | 256.0 | 581.7 | 256.0 | 70.0 |
| 65,536 | 256 | G16 | 32.0 | 32.0 | 32.0 | 36.7 | 32.0 | 5.2 |
| 65,536 | 960 | G14 | 64.0 | 64.0 | 64.0 | 132.8 | 64.0 | 133.0 |
| 65,536 | 960 | G15 | 262,144.0 | 256.0 | 256.0 | 581.7 | 256.0 | 70.0 |
| 65,536 | 960 | G16 | 64.0 | 64.0 | 64.0 | 68.7 | 64.0 | 5.2 |
| 65,536 | 4032 | G14 | 256.0 | 256.0 | 256.0 | 325.2 | 256.0 | 326.9 |
| 65,536 | 4032 | G15 | 262,144.0 | 256.0 | 256.0 | 581.7 | 256.0 | 70.0 |
| 65,536 | 4032 | G16 | 256.0 | 256.0 | 256.0 | 261.1 | 256.0 | 5.2 |
| 65,536 | 4033 | G14 | 512.0 | 512.0 | 256.0 | 581.7 | 512.0 | 583.4 |
| 65,536 | 4033 | G15 | 262,144.0 | 256.0 | 256.0 | 581.7 | 256.0 | 70.0 |
| 65,536 | 4033 | G16 | 512.0 | 256.0 | 256.0 | 261.6 | 256.0 | 5.2 |
| 131,072 | 960 | G14 | 128.0 | 128.0 | 128.0 | 201.4 | 128.0 | 205.9 |
| 131,072 | 960 | G15 | 524,288.0 | 512.0 | 512.0 | 1,099.2 | 256.0 | 75.7 |
| 131,072 | 960 | G16 | 128.0 | 128.0 | 128.0 | 137.3 | 128.0 | 10.8 |
| 16,384 | 65472 | G14 | 1,024.0 | 1,024.0 | 64.0 | 1,091.3 | 1,024.0 | 1,096.3 |
| 16,384 | 65472 | G15 | 65,536.0 | 64.0 | 64.0 | 193.5 | 64.0 | 65.6 |
| 16,384 | 65472 | G16 | 1,024.0 | 64.0 | 64.0 | 67.2 | 64.0 | 1.4 |

### Same initial size, limit and data pages

The [four-way control](results/g16d/fixed_cost.csv) gave 65,536
owners 4,032 B each at a 4,194,240 B maximum. Both builds ran the
legacy Explicit policy and Stable in separate binaries. All four
committed and touched 256 MiB of data. The observer checks actual
storage kind, length and limit. Each timing below is a median across
16 observations. A repeated cycle can miss the cache.

| Build and request | Cold pair ns | Repeat pair ns | Repeat full ns | Virtual GiB | Live private MiB |
|---|---:|---:|---:|---:|---:|
| g14 slot | 503.79 | 150.44 | 213.37 | 0.25 | 325.22 |
| g16 slot | 502.74 | 157.16 | 222.54 | 0.25 | 261.11 |
| g14 stable | 30,000.42 | 30,700.22 | 30,859.86 | 256.00 | 582.23 |
| g16 stable | 2,033.30 | 305.59 | 443.70 | 256.00 | 517.71 |

The same G16 code on a movable slot can place initial pages side
by side. That control separates the cost of spacing and storage
management from changes shared by all buffers. Moving to a slot
on the default path would sacrifice fixed-address growth.

### Confirmation against earlier binaries

The [AB/BA comparison](results/g16d/repeat_summary.csv) ran 12 extra
turns per mode. Against G15, G16's default create plus destroy time
changed −18.09% cold (middle half −20.07% to −16.63%) and −30.46%
on repeat (−34.76% to −27.66%), each faster in 24 of 24 pairs.
Including writing and checking changed −17.03% and −23.35%.
At the same 960 B bound as G14, cold time was 11.13% higher (2 of
24 faster) and repeat time 8.19% lower (21 of 24 faster). See the
[raw pairs](results/g16d/repeat.csv).

At 65,536 objects, the [direct comparison](results/g16d/ranges_revisions_summary.csv)
against the first cross-page revision showed an 8.84% lower default
repeat pair median across both modes (20 of 24 faster). At 960 and
4,033 B the repeat pair changes were −11.65% and −11.73%.
In the [exception-off split](results/g16d/ranges_split.csv), default
destruction fell from 171 to 105 ns (paired median −40.0%). The full
pair changed −18.7%. With exceptions on the pair changed −2.6%.

Relative to the [earlier grouped revision](results/g16d/grouped_revisions_summary.csv),
the 4,033 B case retained a clear advantage. Cold and repeat pair changes
were −45.27% and −44.30% with 24 of 24 faster in each. The 960 B repeat
pair was within 0.6%. The default cold pair was within 0.4%, while
the repeat pair was **4.63% slower** (11 of 24 faster). Including
writing and checking improved the repeat by 1.73%.
[By mode](results/g16d/grouped_split.csv), the default repeat pair
remained 13.0% slower off and was 4.7% faster on. With exceptions off,
destruction was 4.2% faster and full repeat time was 1.3% slower.
The reordering addressed the previous destruction regression. It
did not eliminate all timing differences.

## Why the last change is small

The [fixed-range revision](G16_RANGES.md) uses 14 allocation cursors for
256 B through 2 MiB ranges. They let independent neighbours grow without
moving. Putting the nine additional cursors between the idle owner and
the active batch metadata changed performance even on a cache hit.
Against the preceding grouped build, the repeat pair improved 4.7%
with exceptions on but regressed 35.2% with them off. Destruction alone
regressed 53.5% off. This test alternated the original binaries in one run.

The MSVC /FAcs listings for the two exception-off builds showed the
same destruction loop and calls from the untyped destructor. In the
ordinary return path the store that resets demand moved from
`[rax+300]` to `[rax+588]`. The batch pointer moved from offset 304 to
592. Group lookup and decommit only run on release of the backing
storage. They do not execute for an ordinary return that fits the cache.

The implementation moves the cursor array behind the frequently used
state. It keeps all 14 widths. The [actual field offsets](results/g16d/offsets.csv)
on the tested Win64 build are as follows.

| Layout | Thread cache bytes | Demand offset | Batch pointer offset | Cursor array offset |
|---|---:|---:|---:|---:|
| Grouped, five widths | 312 | 300 | 304 | 128 |
| First cross-page build | 600 | 588 | 592 | 128 |
| Current | 600 | 140 | 144 | 152 |

There is no added branch, capacity class, manual hint, lifetime change or
larger pool. These observations identify a sensitivity to the arrangement
of the cache object and the resulting compiled code. They cannot assign
the cycle difference to a specific hardware event. Function placement
also changes. See the [linker map offsets](results/g16d/starts.csv),
which report bytes modulo 64.

### Choosing the layout

The [screen](results/g16d/layout_screen_summary.csv) compared both
exception modes, four linker offsets and two limits at 65,536 owners.
Each table entry in the summary is the median of nine repeat cycles
from three independent processes. The tags have the following meaning.

| Tag | Change | Minimum to maximum repeat pair for the default, ns |
|---|---|---:|
| prev | Grouped build before the cross-page extension | 253–324 |
| ref | Cross-page build before reordering | 269–369 |
| c | Separate the miss path into a non-inlined function | 254–343 |
| tc | Reorder plus separate miss path | 261–345 |
| t | Put the cursor array last | 278–298 |
| p | Force inline the cache return | 267–328 |

The isolated miss path helped without exceptions but regressed with
them. Forced inlining had a lower median and a larger slow case.
Moving the array last had the smallest worst case across the eight
configurations in this screen. The [raw screen](results/g16d/layout_screen.csv)
is separate from the fresh validation run.

### Space and failure behaviour

Each ordinary owner retains a fixed 4 MiB range including its 64 B
host header. A small root on a fresh 4 KiB page starts with 4,032 B
available. The hard payload limit is 4,194,240 B. The initial page
has to be independently writable. With 32,768 pages the
[stride control](results/g16d/stride.csv) shows approximately 128 MiB
of private commitment at a 4 KiB stride and 256.5 MiB at 4 MiB spacing.
The extra charge is consistent with page translation costs. The process
counters cannot directly identify the kernel allocations. Grouping calls
reduces reservation overhead and allows earlier decommit, while each
first page still needs a commit and touch. The
[OS contracts and alternatives](G16_RANGES.md#why-the-default-still-costs-more)
and [reservation experiment](G16_BATCH.md#cost-breakdown-and-design)
explain the limits of this approach.

After 32 default misses without a return, a thread can reserve 16 ranges
at once. Each can decommit independently. A single survivor can hold a
64 MiB virtual reservation. Cache statistics charge the individual
ranges. The [OS probe](results/g16d/groups.csv) counts backing reservations
including unissued and retired members. Small explicit maxima permit
independent, power-of-two ranges in 4 MiB reservations, including
multiple owners per page for very small maxima. Adjacent slices have
no guard page between them. See [sparse peers](results/g16d/scattered.csv)
and the [page-by-page release checks](results/g16d/range_pages.csv).

All these owners use Stable. Ordinary growth leaves the base unchanged.
A local container move can still invalidate its own native references.
Only a successful explicit increase may move the whole buffer during
growth, invalidating all old handles including proxies. Failure leaves
them usable. The [lifetime rules](../../docs/USER_GUIDE.md#35-choosing-an-access-method)
also apply to rollback, reload and explicit reorganization.

### Fresh layout test

[Rebuilds](results/g16d/layout.csv) of the exact headers used four
independent turns at each combination. Both builds ran adjacent to
each other, alternating order. Each configuration uses the median of
the three repeat cycles in each of four processes pooled together.
The ranges below are minima and maxima across four placement medians.
The final column is the median across all eight combinations, in ns
per owner. See the [summary](results/g16d/layout_summary.csv) for
creation, destruction and full times.

| Maximum | Layout | Off | On | Median pair |
|---|---|---:|---:|---:|
| default | before | 344.3–354.3 | 254.7–311.8 | 328.06 |
| default | after | 267.5–280.9 | 257.9–311.7 | 269.79 |
| 960 B | before | 145.1–150.5 | 123.3–127.7 | 136.41 |
| 960 B | after | 119.0–124.3 | 123.0–127.8 | 123.67 |

All four placements improved with exceptions off. With exceptions on,
the default still has one slow placement (312 ns in both versions).
The change narrows the overall range of results and recovers time in
the exception-off cases. Placement sensitivity remains.

## Other workloads

The [common results](results/g16d/summary.csv) cover 34 workloads under
both exception settings. There were 24 observations per mode and case,
across four placements. Against main the paired median was lower in 66
of 68 comparisons. The median of the time changes across cases was
−21.13%. Against G15 30 of 68 were lower and the median was +0.10%.
These statistics give equal weight to each case. The [pairs](results/g16d/pairs.csv)
and summary replayed byte for byte.

Against G15, replacing a string 32 times changed −34.9% with exceptions
off and −25.8% on. Appending 200 records changed −1.1% and −0.9%.
Pre-reserved integer writes changed +2.66% and −5.2%. The largest
remaining common regression was `vec2048` without exceptions at +3.89%,
with the four placement changes ranging from −6.26% to +9.52%.
The separate explicit Stable driver also shows placement sensitivity.
Its reserved integer p50 rose about 1.2% in both modes. With exceptions
off, individual placement changes ran from −15.12% to +19.44%.

[Growth p99](results/g16d/tails.csv) with exceptions off/on was
3.45/3.40 µs cold and 0.20/0.20 µs warm for balanced input. Skewed
input took 1.70/1.60 µs cold and 0.30/0.30 µs warm. The maximum
paired change among those cold p99s against G15 was +2.9%. Warm
paired changes were zero. The timer resolution limits small differences.

The 18 [allocation traces](results/g16d/growth.csv) matched G15 and
both previous revisions exactly. Of the 48 [pressure cases](results/g16d/pressure.csv),
12 report the 65,472 B reserved payload slice in place of the 53,184 B
page-rounded reservation inside G15's 4 MiB allocation. At the same
49,152 B limit, every other field matched G15. In particular the test
accepted 1,038 balanced appends and 1,322 appends at 80% skew. The
8,192-append cases copied 285,138 and 94,953 B locally. Stable recorded
zero whole moves, whole-move bytes and implicit repacks.

## Verification and reproduction

Windows 10.0.26300 x64, Intel Core i9-13900K, MSVC 19.44, C++20, /O2 /MT.
The main data use separate fresh processes, six permutations of the
three versions per exception setting, serialized on CPU 6 after building
and testing. Each cycle writes the same integer and short string and
checks both. A used image is 72 B. Pair is creation plus destruction.
Full also includes writing and checking. Cycle 0 starts cold after
index setup, cycle 2 is the third pass. The host array of 320 B per
owner and preallocated measurement buffers are excluded from private
memory deltas. Virtual, committed and resident bytes are measured by
backing allocation in separate observation processes. Add
[lookup bytes](results/g16d/mass_start.csv) to
[process deltas](results/g16d/mass_mem.csv) to include the dynamic index.
The static directory occupies another 32 KiB in the image.

The [raw times](results/g16d/mass_time.csv), [full work](results/g16d/mass_work.csv),
[per-mode summary](results/g16d/mass_summary.csv) and [trim](results/g16d/mass_trim.csv)
separate the phases. Ignore times from processes marked `observe=1`.
Tail measurements in the mass runner are p99s of **64-owner batch
means**. The separate Stable driver times individual growth events.
Time and memory statistics are samples, without a guaranteed upper bound.
All comparisons concern this machine. Other operating systems, 32-bit
and C++26 were outside the run.

The Release CMake suite passed 346 of 346 cases. The packaged header,
both exception modes, clang-cl probes, disabled slots, disabled thread
caches, scrubbing, receiver and negative scope checks passed. The
[earlier test description](G16_RANGES.md#verification-and-reproduction)
also covers this run. Per exception mode the additional tests included
18 range boundaries, 54 cross-thread handoff waves, 3,746 successful
explicit increases, 4,393 injected failures, 50,000 mixed replacements,
100,000 differential steps and 80,000 fragmentation and synchronization
steps. ASan covered the stress, differential and mixed-replacement
programs. One replacement run used a 960 B build-time maximum. A disposable
single-header test forced the group reservation to fail in both modes.
The concurrency test hands buffers between threads without mutating one
owner concurrently.

Use the [original G16 build commands](G16.md#verification-and-reproduction)
and [extra range probes](G16_RANGES.md#verification-and-reproduction)
on the current tree. With source trees `$g14` and `$before` (the latter
at `5f7b24c45`), use fresh paths under `$d`. For comparison runs use
the original `density.py --prepare` build directories `$grouped` from
`d3f13ae99`, `$ranges` from `5f7b24c45` and `$current` from this revision.
Run each timing command separately on an idle machine.

```powershell
$b = "bench/varlen"
python -B "$b/check_ranges.py" "$b/results/g16d"
python -B "$b/owner_layout.py" "$d/layout-build" --prepare $before .
python -B "$b/owner_layout.py" "$d/layout-build" --measure "$d/layout"
python -B "$b/compare_ranges.py" $ranges $current "$d/vs-ranges"
python -B "$b/compare_ranges.py" $grouped $current "$d/vs-grouped"
python -B "$b/fixed_cost.py" "$d/control" $g14 .
```

The reusable comparison driver calls the first image `grouped` and
the second `range`. In [ranges_revisions](results/g16d/ranges_revisions.csv)
the first is the previous cross-page version. In
[grouped_revisions](results/g16d/grouped_revisions.csv) it is the earlier
grouped build. Both use the current implementation as the second image.
