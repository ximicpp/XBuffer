# G16 · Grouped Stable reservations and subpage limits

Windows x64 measurements for `d3f13ae99`, following the [previous G16 study](G16.md) at `2dac02955`.
G14 slot reference `b47043cb6`, G15 `562a88fa8`, main `a1a4bd1eb`.

## Decision

Keep the fixed 4 MiB default and amortize reservations across bursts on
Windows x64. The new default reduced creation plus destruction time
against G15 in all 12 paired observations, cold and on the third cycle,
at both 65,536 and 131,072 live owners. It lost all 12 comparisons in
each of these cases against G14 slots. The default still carries a
substantial cost for a large set of tiny objects. It leaves each owner
room to grow to 4,194,240 bytes in place.

If the whole arena fits in a real small bound, the **same Stable policy**
can now beat both older versions while using less memory. For example,
the following includes the root, metadata, alignment and growth in a
256 B payload limit. The call must fail on a write that would exceed
it. Do not infer that bound from a small initial size.

```cpp
auto b = xbuffer::XBuffer<Small>::create(256, xbuffer::stable(256));
```

At 65,536 owners with this limit, G16 took 226 ns cold and 149 ns on
repeat, against 258 and 182 ns with G14. Including the write and check,
repeat throughput rose from 3.84 to 4.39 million owners/s. The 4.5 MiB
of used images occupied 32 MiB of committed data pages, 14.06% utilization
versus 7.03% on G14 and 1.76% on G15. Private process increases including
the index were 37, 133 and 582 MiB for G16, G14 and G15 respectively.
A tradeoff persists at the tail. G16's median third-cycle p99 of
destruction batch means was 316 ns against 124 ns for G14.

At 960 B, G16 took 279 ns cold against 251 ns on G14. Repeat time fell
from 176 to 160 ns, while full repeat time including the write and read
was 258 versus 253 ns. At 131,072 with this bound the cache held all
owners and full repeat time was 224 versus 246 ns. A smaller bound changes
the capacity guarantee. Never apply these numbers to unbounded writes.

### Unchanged default calls

At 65,536 owners, cold creation alone fell from 2,577 ns in G15 to 2,138 ns
and cold destruction from 198 to 121 ns. On repeat, creation dropped from
225 to 175 ns and destruction from 196 to 116 ns. Full repeat throughput
rose from 1.64 to 1.94 million owners/s, below G14's 3.07 million. A
third-cycle p99 of batch means for creation fell from 1,177 to 419 ns.
Explicit trim took 176 ms versus 351 ms on G15. G14 trim took 40 ms and
retained 512 MiB of committed mapping storage. The Stable versions
returned their mappings.

At 131,072 the cache holds 65,537 individual default ranges including
the single hot entry. Half the objects must be created again. The third
cycle measured 2,772 ns against 4,684 ns on G15. The p99 of destruction
batch means was 4.88 µs versus 10.64 µs. The second and third live
snapshots retained an additional 64 and 124 MiB of virtual reservations
in partly used groups. Committed storage stayed at 512 MiB. At this size
G14 repeated in 257 ns, with 1,024 MiB committed to data pages.

The [first no-argument call](results/g16b/first.csv), measured in separate
processes before index setup, cost 48.7 µs against 26.85 µs on G15
and 48.3 µs on G14. The respective private increases were 77,824,
67,248,128 and 71,442,432 bytes. G16 initializes the first leaf, while
G15 can charge the full directory without touching it. Six samples per
mode give only a coarse estimate of first-call latency.

## Many small live buffers

All times below are medians of 12 fresh-process observations, six
per exception setting. Each column has its own median. Pair means
create plus destroy on the same sample in ns per owner. Full includes
writing an integer and a short string and checking both. Cold is the first
batch after index initialization. Repeat is cycle 2, the third batch.
See the [combined table](results/g16b/mass_comparison.csv) for all
counts, creation and destruction separately, and explicit trim cost.

| Live | Limit B | Revision | Cold pair | Repeat pair | Cold full | Repeat full |
|---|---|---|---:|---:|---:|---:|
| 65,536 | default | G14 | 951.1 | 232.8 | 1,060.5 | 325.4 |
| 65,536 | default | G15 | 2,777.3 | 426.0 | 3,011.4 | 609.5 |
| 65,536 | default | G16 | 2,249.2 | 295.2 | 2,482.4 | 515.9 |
| 131,072 | default | G14 | 1,059.6 | 256.8 | 1,193.0 | 350.4 |
| 131,072 | default | G15 | 5,715.5 | 4,683.6 | 5,961.3 | 4,909.0 |
| 131,072 | default | G16 | 3,867.1 | 2,771.6 | 4,140.3 | 2,993.0 |
| 65,536 | 256 | G14 | 257.6 | 181.9 | 359.2 | 260.3 |
| 65,536 | 256 | G15 | 2,741.3 | 443.2 | 2,943.4 | 598.8 |
| 65,536 | 256 | G16 | 226.3 | 148.6 | 326.7 | 227.6 |
| 65,536 | 960 | G14 | 250.9 | 176.3 | 346.0 | 253.2 |
| 65,536 | 960 | G15 | 2,795.5 | 436.4 | 2,975.9 | 606.4 |
| 65,536 | 960 | G16 | 279.1 | 160.0 | 383.9 | 257.6 |
| 65,536 | 1984 | G14 | 386.6 | 183.9 | 484.9 | 262.5 |
| 65,536 | 1984 | G15 | 2,644.0 | 448.0 | 2,841.4 | 607.6 |
| 65,536 | 1984 | G16 | 382.4 | 182.9 | 481.2 | 258.0 |
| 65,536 | 4032 | G14 | 561.6 | 195.8 | 667.0 | 280.4 |
| 65,536 | 4032 | G15 | 2,692.6 | 444.5 | 2,875.1 | 606.1 |
| 65,536 | 4032 | G16 | 652.2 | 171.8 | 752.4 | 253.1 |
| 65,536 | 4033 | G14 | 900.5 | 221.1 | 1,008.2 | 299.1 |
| 65,536 | 4033 | G15 | 2,585.0 | 427.2 | 2,771.2 | 601.8 |
| 65,536 | 4033 | G16 | 2,533.6 | 283.8 | 2,744.9 | 438.5 |
| 131,072 | 960 | G14 | 258.9 | 169.8 | 357.5 | 246.3 |
| 131,072 | 960 | G15 | 5,435.4 | 4,310.4 | 5,654.8 | 4,500.3 |
| 131,072 | 960 | G16 | 283.9 | 149.5 | 379.3 | 224.0 |

### Memory in MiB

Virtual bytes are OS mapping sizes. Private includes the owner index and
excludes the preallocated host array. Idle is committed mapping storage
after the first destruction wave. Trim private is the remaining process
increase after the last wave and explicit trim. The OS measurements were
taken separately from timing, once per exception mode.

| Live | Limit B | Revision | Virtual | Commit | Resident | Private | Idle | Trim private |
|---|---|---|---:|---:|---:|---:|---:|---:|
| 65,536 | default | G14 | 512.0 | 512.0 | 256.0 | 581.7 | 512.0 | 583.4 |
| 65,536 | default | G15 | 262,144.0 | 256.0 | 256.0 | 581.7 | 256.0 | 70.0 |
| 65,536 | default | G16 | 262,144.0 | 256.0 | 256.0 | 517.7 | 256.0 | 5.2 |
| 131,072 | default | G14 | 1,024.0 | 1,024.0 | 512.0 | 1,099.2 | 1,024.0 | 1,108.7 |
| 131,072 | default | G15 | 524,288.0 | 512.0 | 512.0 | 1,099.2 | 256.0 | 75.7 |
| 131,072 | default | G16 | 524,288.0 | 512.0 | 512.0 | 1,035.3 | 256.0 | 10.6 |
| 65,536 | 256 | G14 | 64.0 | 64.0 | 64.0 | 132.8 | 64.0 | 133.0 |
| 65,536 | 256 | G15 | 262,144.0 | 256.0 | 256.0 | 581.7 | 256.0 | 70.0 |
| 65,536 | 256 | G16 | 32.0 | 32.0 | 32.0 | 36.7 | 32.0 | 5.1 |
| 65,536 | 960 | G14 | 64.0 | 64.0 | 64.0 | 132.8 | 64.0 | 133.0 |
| 65,536 | 960 | G15 | 262,144.0 | 256.0 | 256.0 | 581.7 | 256.0 | 70.0 |
| 65,536 | 960 | G16 | 64.0 | 64.0 | 64.0 | 68.8 | 64.0 | 5.1 |
| 131,072 | 960 | G14 | 128.0 | 128.0 | 128.0 | 201.4 | 128.0 | 205.9 |
| 131,072 | 960 | G15 | 524,288.0 | 512.0 | 512.0 | 1,099.2 | 256.0 | 75.7 |
| 131,072 | 960 | G16 | 128.0 | 128.0 | 128.0 | 137.4 | 128.0 | 10.9 |

### Independent checks

A fresh [AB/BA run](results/g16b/repeat_summary.csv) used the same
binaries and 65,536 owners for another 12 rounds per exception mode.
Against G15 the median paired change in the default cold pair was
−17.08% (middle half −20.39% to −14.45%, 24 of 24 faster). Creation
alone changed −15.90%, destruction −39.98%. Repeat pairs changed
−29.14% (23 of 24 faster), and full repeat time changed −18.45%.
At the same 960 B maximum as G14, cold pairs changed +11.21% (0 of
24 faster) and repeat pairs −6.48% (18 of 24 faster). See the
[raw pairs](results/g16b/repeat.csv). Absolute times varied across
runs. These are separate checks of direction, excluded from the
three-way medians.

An explicit limit of 4,032 bytes fits with its prefix in one page.
At 4,033 bytes the independent mapping needs a dedicated address
range. Private memory went from 261 to 518 MiB at 65,536 owners,
although both committed 256 MiB of data. This is a remaining
allocation boundary in the tested revision.

## Cost breakdown and design

For a fresh 4 MiB owner the first page must be available at the start
of a range that can grow forward without overlapping its neighbours.
The short initial length and a 72 B used arena do not remove that promise.
The old slot control can move to another size class. Comparing identical
writes therefore measures the cost of different guarantees. Explicitly
bounded rows use the same maximum on all three revisions.

On this machine 32,768 first pages at 4 MiB spacing cost about 128 MiB
of data commitment and another 128 MiB in process commit. The increase
appears at commit before the root is initialized. It is consistent with
a page of translation data per populated 2 MiB range. The experiment
cannot identify individual kernel allocations. See [stride sweep](results/g16b/stride.csv),
[VirtualAlloc](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc)
and [PrivateUsage](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex).
The 64 MiB reduction in directory cost from the [previous G16 revision](G16.md)
persists. Grouping default addresses leaves the spacing and first-page
cost in place. Charging these pages to a different backing store would
not establish a reduction in total memory demand.

A [separate microbenchmark](results/g16b/vm_groups.csv) pinned 32,768
4 MiB placements to CPU 6, with four shuffled trials. Individual
reservations cost 295 ns each. Grouping 16 reduced this to 18 ns.
Commit plus first touch still cost about 1.71 µs. Releasing a whole
group with all pages committed took 5.24 µs **per placement** versus
4.85 µs for individual releases. In the control that decommitted all
but the last member, decommit and final release took 2.01 and 0.41 µs
respectively. These are medians of components in a VM-only probe.
[VirtualFree](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualfree)
requires the original allocation base for MEM_RELEASE. MEM_DECOMMIT
can operate on an individual owner's prefix.
An [independent replay](results/g16b/vm_replay.csv) via the checked-in
probe measured 315 versus 22 ns for reservation, with 2.02 and 0.43 µs
for decommit and final release in groups of 16.

A [first screen](results/g16b/screen_regions.csv) tested independent
reservations, explicit decommit before individual release and groups
of 8, 16 and 32. The first grouped design stored a reference count in
the first page. A live neighbour could then keep an extra page committed.
The [second screen](results/g16b/screen_dir.csv) put the counts in the
address index. At 131,072 live owners, repeat destruction took 1,366 ns
for 16 and 1,390 ns for 32, against 2,836 ns for independent reservations.
Size 16 limits unused space to 60 MiB per partially retained group.
These short screens selected a candidate. They are separate from the
three-way measurements. The `base` in each is the preceding G16 revision,
`rN` uses an in-page count and `gN` uses the directory with N members.

### Lifetime and failure handling

* On Win64 with thread caches and no explicit pool, after 32 default-size
  misses without a return, reserve an aligned 64 MiB range. Each member
  receives its own 4 MiB including the 64 B prefix. Open a page when
  issued and grow using the ordinary Stable code. No unused range is
  precommitted. A failed large reservation can fall back to a new standalone
  4 MiB reservation before publication. A failed page commit cannot
  replace an existing owner's mapping.
* Each 256 GiB directory leaf gains 4 KiB of atomic counts. The reference
  count includes unissued ranges. When a member leaves all caches, clear
  its entry, decommit its accessible prefix and drop its reference. The last
  drop releases the reservation. A decommit failure can leave extra
  commitment until that point. Trim and thread exit return unissued ranges.
  The decode mask ignores the group flag. No additional table traversal
  occurs on proxy access.
* No extra user option is required. The initial page on this host holds
  4,032 payload bytes, the standard maximum is 4,194,240 B. Only explicit
  limit increases may move a live Stable buffer during growth. Successful
  increases invalidate all handles. Failure preserves the old state.
  Local movement still invalidates affected native references. See
  [access rules](../../docs/USER_GUIDE.md#35-choosing-an-access-method).
* A small **hard maximum** can share pages on Windows x64 with 4 KiB
  pages. New 256 B and 512 B slices fit bounds up to 192 and 448 B.
  The previous 1, 2 and 4 KiB widths remain. All use the same Stable
  growth and limit rules. A 128-owner batch costs at least 128 KiB
  of cache budget to bound descriptor growth. A build with disabled
  thread caches or an explicit pool uses independent mappings.

### Memory after scattered release

[Allocation-base observations](results/g16b/groups.csv) found 4,126
reservations instead of 65,536 on default creation. All 65,504 grouped
owners were identified in the directory. Keeping every sixteenth owner
and trimming retained 255.88 GiB of reservations versus 16 GiB with G15,
with 16 MiB of committed data in either case. Keeping one in 4,096 left
1 GiB versus 64 MiB virtual and 64 KiB committed in both. This matters for
sparse long-lived sets and address-space fragmentation. A small explicit
pool or disabled thread caches avoid pinning unused group ranges.

For a separate 192 B limit with 128 B initial size, 65,536 verified
owners fit in four reservations and 16 MiB committed. The same number
with a 960 B limit used 64 MiB. Keeping one slice per page can retain
every page. See [960 B scattered releases](results/g16b/scattered.csv).
After releasing all owners and trimming, G16 returned all measured
storage in both probes. Heap and directory bytes can persist.
`mapped_bytes()` charges each owner its range. Use OS measurements
for backing reservations, including unused ranges and live peers.

## Other paths

The [common API comparison](results/g16b/summary.csv) measured 34 cases
with exceptions on and off, four layouts and 24 observations per case
and mode. Of 68 paired changes, 66 favoured G16 over main (median
−21.89%) and 36 favoured G16 over G15 (median −0.05%). These statistics
weight each case equally. The [pair data](results/g16b/pairs.csv) and
summary replayed byte-for-byte.

Compared with G15, appending 200 records took 1.1% less time with
exceptions off and 0.8% less with them on. Pre-reserved integer append
changed −2.2% and −6.5%, and 32 string replacements changed −35.2% and
−24.9%. Single-owner lifetime changed −0.2% and +1.5%. There are losses
with exceptions off. The 16-record cases `default16` and `room16` took
4.0% and 3.8% longer. The 5 KiB assignment took 3.1% longer.

The [separate Stable driver](results/g16b/tails.csv) still shows layout
sensitivity. Reserved integer p50 changed 0.0% off and +1.18% on, with
off layout medians between −16.28% and +19.44%. Balanced growth p99
medians were 3.3 µs cold and 0.2 µs warm, skewed 1.7 µs cold and
0.3 µs warm in both exception modes. The paired p99 changes against
G15 were zero for these four workloads. This does not bound individual
stalls. The single-owner and mass-lifetime tests measure different costs.

All 18 [growth traces](results/g16b/growth.csv) and 48 [pressure rows](results/g16b/pressure.csv)
matched G15. Stable used zero whole-image moves, zero copied bytes from
whole-image moves and zero implicit repacks. Nine 31-byte fields under
a 48 KiB limit still accepted 1,038 balanced appends and 1,322 at 80%
skew. The 8,192-append cases copied 285,138 and 94,953 bytes locally.

## Verification and reproduction

Windows 10.0.26300 x64, Core i9-13900K, MSVC 19.44, C++20, /O2 /MT.
The [earlier G16 run](G16.md#verification-and-reproduction) documents the
same commands and instrumentation. Use the scripts at this revision
and fresh output directories. The [timed mass sweep](density.py) adds
a 256 B maximum. Compile the [owner stress](owner_stress.cpp) and
[mixed limits](density_check.cpp) programs with the flags in that report.
For the new probes run these additional commands from the repository root
in an x64 Developer PowerShell with CPU 6 available. The variables follow
the same convention as the earlier commands.

```powershell
python -B bench/varlen/group_live.py "$d/groups" $g15 .
python -B bench/varlen/vm_groups.py "$d/vm"
```

The main sweep runs all six orders of G14, G15 and G16, separately for
both exception settings and each size. Each measurement process uses
an initially empty cache and three cycles. There are separate processes
for OS observations. Compare [creation and destruction](results/g16b/mass_time.csv)
with [full work](results/g16b/mass_work.csv) and exclude observation
processes. The [batch tails](results/g16b/mass_summary.csv) describe the
99th percentile of **64-object means**. Explicit [trim](results/g16b/mass_trim.csv)
is timed outside destruction. The active host array (320 B per owner)
and measurement buffers are allocated before the memory baseline.
Add [lookup bytes](results/g16b/mass_start.csv) to
[process private deltas](results/g16b/mass_mem.csv) for the total reported
in the table. These are snapshots. The measurement excludes kernel
resources that do not appear in private commit.

The release tests included the full CMake suite, exception on and off,
the generated single header, clang-cl, disabled thread caches, disabled
slots, scrubbing, compile-time scope misuse checks and the receiver.
ASan runs covered 100,000 differential steps and 80,000 fragmentation and
synchronization steps per mode. Eight-thread stress passed 36 handoff waves,
3,746 explicit increases and 4,393 injected errors per mode. Both ASan
mixed-limit runs performed 50,000 replacements around all five slice
boundaries. The exceptions-off mixed run used a 960 B build-time default.
Checked exact end, overrun, stale proxies, rollback, trim with live peers
and decommit of the first member. In a disposable copy of the single
header, forcing the new-group reservation to return null also passed the
proxy-limit suite in both modes. This simulates lack of an aligned group.
It does not establish behaviour under arbitrary OS resource exhaustion.

These results apply to this Windows x64 host. Other platforms, 32-bit,
C++26 and concurrent mutation of one owner were outside this run.
