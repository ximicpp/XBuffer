# G16 · Index growth across repeated releases

Windows x64, MSVC 19.44. Compare `84ff37cb3` with the
[preceding G16](G16_AFTER_PEAK.md) at `5d2c7adce`. G14 slots are
`b47043cb6`, G15 Stable is `562a88fa8` and main is `a1a4bd1eb`.

## Why trim could leave more private memory on every run

When an aligned reservation succeeds, the Win32 allocator remembers
the aligned address after it. Trying that address first usually avoids
searching earlier gaps. Releasing all the mappings did not stop the
next generation from continuing the walk. On Win64 each 64 GiB of
address space visited can create a permanent leaf in the owner index.
The leaf contains 16 KiB of entries and 1 KiB of group counts. It costs
20 KiB of commit on this machine. Readers can probe the published leaf
without acquiring a lease. Reclaiming it on the last mapping release
would introduce a lifetime race.

The allocator now checks the **last byte** of the proposed reservation
on Win64 after validating its range. If this would reach an unindexed
leaf, try the beginning of the leaf containing the byte immediately
before the proposed start. Use that address only when its index exists,
its alignment is sufficient and it is nonzero. A collision still permits
the original aligned successor. If that fails, use the normal aligned
allocator. The extra attempt only runs at a boundary. No free lists,
new thread state or additional metadata are needed. Fragmented workloads
can still populate many leaves.

On a batch hit, keep one reference to the current batch across the two
lookaheads and the take. The batch cannot change under those accesses.
Only the final pop can remove it. The owner words read ahead belong to
the current thread and are live null pointers. Neither change adds work
to field access, growth within a reservation or the cache return path.

The hint confers no ownership. Only a successful reservation can be
used. An incompatible range causes [VirtualAlloc](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc)
to fail without allocating any of the requested pages. The normal aligned
allocator chooses another address on a collision. Owner registration
still prepares the entire actual span before publication. No release
path, cache budget, address stability rule or error contract changed.
[DiscardVirtualMemory](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-discardvirtualmemory)
would keep the commitment and discard data on which other readers rely.

### Why checking only the first address failed

A 64 MiB payload plus the 64 B host header requires a 68 MiB mapping
rounded to 4 MiB. Its start is 64 MiB aligned. Successive suggestions
are 128 MiB apart. If a proposed mapping starts 64 MiB before a leaf
boundary, its start is covered but the last granule creates another leaf.
The next suggestion then appears covered again. The other alignment can
land right on the boundary. In the [start-only experiment](results/g16h/start_only.csv),
five of eight processes reached 65 leaves after 256 rounds. The other
three ended with one or two. A median alone would hide the dependence
on initial placement.

The new `stable_occupied_hint` test in
[test_proxy_limit.cpp](../../tests/test_proxy_limit.cpp) finds an
actual index boundary and checks an exact fit, a span across the
boundary, a start at the boundary and an incompatible alignment.
Rebuilding with a start-only check failed in both exception modes.
The test also tries to occupy the aligned successor with an unrelated
page. It verifies a second allocation, write and trim with the first
owner still alive. The external sentinel must survive. In a separate
driver repeating this test, the guard actually occupied the successor
128 times out of 128 in each mode.

## Long-running populations

[Raw cycles](results/g16h/region_reuse.csv) ·
[Per-population results](results/g16h/region_reuse_summary.csv)

Each row uses eight independent processes per build, four per exception
mode. Each binary runs first twice per mode. One CPU runs all processes
serially. Each cycle creates all owners, checks the zero value, writes
and verifies one integer, and destroys them. The first and last groups
trim on every cycle. The middle group exceeds the warm cache budget and
trims only at the end. Counts are cumulative. Time divides each process's
total including trims by all its operations, excluding memory queries.
The preallocated host array is touched before taking the baseline.
Columns are separate medians.

| Live × rounds | Maximum | Version | Last leaves | Live KiB | After trim KiB | Create ns | Destroy ns | With trim ns |
|---|---|---|---:|---:|---:|---:|---:|---:|
| 8,192 × 40 | Default | Previous | 21 | 66,842 | 1,170 | 1,921 | 118 | 4,370 |
| 8,192 × 40 | Default | Current | 1 | 66,352 | 688 | 1,932 | 140 | 4,382 |
| 69,632 × 48 | Default | Previous | 17 | 563,752 | 5,796 | 282 | 257 | 585 |
| 69,632 × 48 | Default | Current | 6 | 563,570 | 5,618 | 267 | 281 | 592 |
| 128 × 256 | 64 MiB | Previous | 65 | 2,660 | 1,564 | 2,522 | 4,891 | 7,487 |
| 128 × 256 | 64 MiB | Current | 1 | 1,108 | 20 | 2,441 | 4,850 | 7,336 |

Final leaf counts held in all eight processes for each new case.
The saturated control had 3,080,239 hits and 262,097 misses on both
versions. Destruction was 21–24 ns slower in the first two cases.
Whole cycles including trim changed by +0.3%, +1.3% and −2.0%.
These figures include integer write and readback. The single-burst
benchmarks below use a separate string workload.

### Why asking Windows to pick a new address every time was costly

The [intermediate build](results/g16h/reselect.csv) went straight
to OS selection at an unindexed endpoint. After 48 saturated rounds
it had only five leaves, but process private growth after trim rose from
5,796 to 6,050 KiB. A [memory-only control](results/g16h/private_walk.csv) walked the process with
[VirtualQuery](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualquery).
Committed `MEM_PRIVATE` ranges fell by 220–240 KiB. The difference
between that sum and [PrivateUsage](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex)
rose by 476–500 KiB. Those counters have different scopes. For
example, the range type of an image can stay unchanged after a private
copy is made. The difference cannot be assigned to one kernel structure.

[VM-only probe](results/g16h/vm_search.csv), 4,096 groups of 64 MiB
each, no owner, cache or directory. The allocation addresses formed one
run in the rows below. With no data commit or page access the private
delta after release was 4–8 KiB when only the first group used OS address
selection, 388–392 KiB when every 1,024th group used it and 508 KiB
when every 64th group used it. Committing and touching 16 first pages
per group gave 20 KiB, 404–408 KiB and 524 KiB. The two readings
use opposite release orders. This reproduces the effect in the absence
of any live data. The production design keeps the sequential fallback
when the one reuse probe fails, reducing the need to ask for a new
aligned address during a sustained burst.

### Screening the extra probe

The [short release screen](results/g16h/screen_destroy.csv) ran four
8,192-owner cycles per image with trim. The [larger screen](results/g16h/screen.csv)
ran four 65,536-owner cycles with an integer, a short string and
readback. Both use two exception modes and four linker offsets. For
the larger screen take the median of three repeats within each image,
then the median across eight images. These are exploratory numbers.

`old` is the preceding G16. All other variants bind the current batch
once. `znu` checks the last byte out of line, skipping the sequential
hint at a new leaf. `b` tries an address 64 GiB back and `f` probes the
start of the previous indexed range. Both then permit the sequential
hint. Suffix `h` moves the arithmetic into a separate helper, with a
no-inline annotation unless followed by `i`. The selected `fhi` uses
ordinary inlining and avoids a redundant reachability check. Its
repeat pair was 219 ns, with a 210–237 ns range. The previous version
measured 236 ns, 231–274 ns. The smaller trim workload regressed on
destruction, 159 versus 125 ns. Choosing on one program alone would
give an incomplete picture.

An earlier control compiled with `/FAcs` showed identical instruction
sequences in the untyped destructor and batch save after normalizing
labels and relocation operands. Moving the reservation code changed
their relative addresses. Relinking a single object at four offsets
changed destruction time substantially. This is evidence of sensitivity
to code placement. The measurements cannot assign a specific hardware
cause or guarantee the results on other linkers and CPUs.

## Broader comparison

[Three-way results](results/g16h/mass_comparison.csv), ns per
owner and MiB of private growth. The pair adds creation and destruction.
Full repeat includes the string, integer and verification. The reported
private delta includes dynamic lookup and excludes the preallocated
host array and static image. Repeats use the third cycle. Explicit limits
use an initial 256 B. A smaller limit must fit the whole arena and is a
different promise to the caller.

| Live | Maximum | Build | Cold pair | Repeat pair | Full repeat | Private MiB |
|---:|---|---|---:|---:|---:|---:|
| 2,048 | Default | G14 | 772 | 102 | 129 | 80 |
| 2,048 | Default | G15 | 2,437 | 149 | 184 | 80 |
| 2,048 | Default | G16 | 2,034 | 89 | 126 | 16 |
| 65,536 | Default | G14 | 875 | 208 | 288 | 582 |
| 65,536 | Default | G15 | 2,486 | 401 | 536 | 582 |
| 65,536 | Default | G16 | 2,050 | 222 | 353 | 518 |
| 131,072 | Default | G14 | 849 | 206 | 281 | 1,099 |
| 131,072 | Default | G15 | 4,937 | 3,892 | 4,035 | 1,099 |
| 131,072 | Default | G16 | 3,222 | 2,329 | 2,479 | 1,035 |
| 65,536 | 256 B | G14 | 226 | 139 | 200 | 133 |
| 65,536 | 256 B | G16 | 179 | 115 | 171 | 37 |
| 65,536 | 960 B | G14 | 228 | 141 | 202 | 133 |
| 65,536 | 960 B | G16 | 257 | 135 | 201 | 69 |

* **Cold.** A fresh default owner can use 4,194,240 payload bytes at
  a fixed base. Its first 4 KiB page includes the 64 B host header.
  At 65,536 live owners G16 reserved 256 GiB and committed and touched
  256 MiB for 4.5 MiB of used images. In the [spacing control](results/g16h/stride.csv)
  32,768 pages at 4 MiB spacing cost 1,016 ns per separate commitment
  and 895 ns per first touch. A contiguous batch cost 2.4 ns per
  commitment and 413 ns per first touch. The private growth was 256.5
  versus 128.25 MiB for 128 MiB of data in both cases. One sample per
  case isolates the costs. These figures do not prove a lower bound.
  The default still trails the movable slot control.
* **Repeat.** At 65,536, creation was 119 versus 140 ns on G14.
  Destruction was 100 versus 69 ns. The [64-owner batch p99](results/g16h/mass_summary.csv)
  for repeat creation ranged from 273 to 313 ns across modes, versus
  1,020–1,116 on G15 and 216–234 on G14. G16 full repeat throughput
  was 2.64–2.85 million owners/s. At 131,072 the shared 256 MiB
  batch budget and hot entry can give 65,537 hits. The other 65,535
  misses and releases dominate. More spare pages would increase idle
  commitment.
* **One-off startup.** In the [first-call test](results/g16h/first.csv),
  12 processes per build, G16 took 31.55 µs and 28 KiB private growth,
  G15 took 27.85 µs and about 64 MiB, G14 took 44.25 µs and about
  68 MiB. The dense 64 MiB directory was already eliminated by earlier
  G16 work. The additional change here targets growth over time.
* [Independent pairing](results/g16h/repeat_summary.csv) gave −17.49%
  cold and −42.47% repeated at 65,536 defaults against G15. Both won
  24 of 24 pairs. At a 960 B limit G16 trailed G14 by 9.15% cold
  and led by 4.64% on repeat. [Compared to the preceding G16](results/g16h/before_revisions_summary.csv)
  the default pair changed by +0.80% and −1.87%. Full repeat changed
  by +1.53%. The main gain in this revision is reduced long-term
  private growth.
* [Ordinary operations](results/g16h/summary.csv) improved on 65 of
  68 rows versus main. The largest paired regression was 1.38% for
  a read with exceptions on. G16 improved on 40 of 68 rows versus G15.
  The three 16-record writes without exceptions trailed G15 by
  0.89–1.46%. Reserved writes of 2,048 integers improved by 1.62%
  off and 8.29% on. Short-string replacement improved by 35.75% and
  25.38%. These pair medians differ from ratios of separate medians.
* The [48 pressure cases](results/g16h/pressure.csv) matched G15 except
  for reserved-byte accounting on 12 bounded cases. The 48 KiB nine-field
  Stable case accepted 1,038 balanced writes or 1,322
  writes with one 80% hot field. Local copies were 39,246 and 21,762 B.
  All 18 growth traces matched. No implicit whole move or relayout
  occurred. Explicit limit increases keep their invalidation and
  failure guarantees.
* All 346 Release tests passed on this revision. The earlier [stress
  and packaging checks](G16_RETURN.md#regression-checks) passed again,
  including 100,000 differential operations, 80,000 fragmentation and
  sync steps, 50,000 mixed replacements, 54 thread handoff waves, 3,746
  raises and 4,393 injected failures in each exception mode. The new
  placement policy is specific to Win64. Other platforms, 32-bit
  processes, C++26 and other CPUs were not exercised.

### Offsets, interleaved limits and tail checks

[Four-offset default build](results/g16h/layout.csv). At each offset
and exception setting take the median of the three repeats in each of
four processes pooled together. The default pair ranged from 224 to
252 ns versus 234 to 248 ns previously. The median across those eight
configurations fell from 244 to 230 ns. The slowest offset still trailed.

The [32,768-owner mixed test](results/g16h/mixed_summary.csv)
measured 350, 180, 281 and 187 ns on the third pass in the four cases
below. Every return remained reusable. G15 took 7,684, 7,441, 7,407 and
1,444 ns, G14 took 198, 182, 188 and 170 ns. The mixed test uses an
older pre-fix control. The following [direct comparison](results/g16h/mixed_offsets_summary.csv)
is against the immediate predecessor.

| Limits | Original pair change | Relinked pair change | Original destruction change |
|---|---:|---:|---:|
| Default and 960 B alternating | +10.7% | −6.6% | +27.6% |
| 960 and 961 B alternating | +7.8% | −0.3% | +11.1% |
| Four limits alternating | +20.0% | −3.9% | +60.9% |
| Half 960 B then half default | +17.3% | −5.6% | +22.6% |

Positive changes indicate longer elapsed time. The regression in the
original mixed binaries remains open. With exceptions on, destruction
in the four-limit case took 135 ns on the original current binary and
71–76 ns at its three nonzero offsets. The earlier binary took 79 ns
as built and 129–134 ns at those offsets. With exceptions off, the
two originals took 81 and 84 ns. The initial binary and the zero-offset
relink had identical PE code sections per version and mode. This rules
out a uniform slowdown and does not make the original timing irrelevant.

The [post-peak control](results/g16h/after_peak_summary.csv) verified
that the shared budget still recovers. After shrinking from 65,536 to
eight owners for 8,388,608 operations, a second thread had 8,192 hits
instead of one. Against the pre-recovery build total time including
trim fell from 1,013 to 943 ms. Continuous full demand still leaves
only one hit.

The [standard tail test](results/g16h/tails.csv) used 24 pairs with
151 batches per image. Balanced cold growth events took 3.3–3.4 µs
at p99. Balanced whole-batch p99 trailed G15 by 8.9% off and 10.6%
on. The [longer control](results/g16h/tail_long_summary.csv)
used 32 pairs with 1,024 batches per image. Whole-batch differences
reversed to −3.1% and −4.7%. Cold balanced growth-event p99 without
exceptions rose from 1.7 to 1.9 µs, +8.8% paired. With exceptions
both were 1.8 µs. Warm balanced and skewed events stayed at 0.2 and
0.3 µs in both runs. The whole and event distributions come from
separate passes. The cold results remain sensitive to sample duration
and layout.

## Reproduction

Follow the [previous instructions](G16_AFTER_PEAK.md) in an x64 MSVC
developer shell. Use fresh directories on an idle host. For mixed limits
use `a0144822d` as the pre-fix control. For the two-thread benchmark use
`2db73473d`. For the new benchmark, the layout tests and paired revision
comparisons use `5d2c7adce` as `$before`. The long-running test assumes
Win64, 4 KiB system pages and enabled thread caches.

```powershell
$b = "bench/varlen"
python -B "$b/region_reuse.py" "$d/work" --prepare $before .
python -B "$b/region_reuse.py" "$d/work" --measure "$d/results"
python -B "$b/region_reuse.py" "$d/results" --check
python -B "$b/check_ranges.py" "$b/results/g16h"
python -B "$b/check_mixed.py" "$b/results/g16h"
python -B "$b/after_peak.py" "$b/results/g16h" --check
```

The extra memory-only observations require no timings. Build
[vm_search.cpp](vm_search.cpp) with `/std:c++20 /O2 /MT /DNDEBUG /EHsc`
and the same include path as the benchmark. Run the executable once per
row with the first four CSV columns as arguments. Mode 0 reserves only,
1 commits the first page per owner, and 2 also writes to it. Period 0
keeps trying the successor. Other periods force the aligned address
selector at group indices divisible by that period. The last two
columns are KiB above the process baseline before reservations and
refer to the live and released states respectively.

For the intermediate reselect control, keep the batch reference and
skip the whole hinted allocation if the endpoint has no index.
For the private walk, sum the sizes of committed private regions
before the first wave and after the last trim. Compare allocation
bases with published leaf pointers to identify index commitment.
The host array stays allocated throughout. Report KiB deltas separately
from the owning process's private commit. Reproduce the screen using
the four offsets from `owner_layout.py`. Shuffle the mode, offset and
variant tuples with Python seeds 813 for the small and 505 for the
larger case, using the order old, znu, b, f, bh, fh, bhi, fhi.

For the [longer tails](results/g16h/tail_long.csv) use the skew
executables from `review_stable.py` in its 32-round order, skipping
the other suite and passing 1024 as the sample count. Check equal growth
counts for each pair. For [mixed offsets](results/g16h/mixed_offsets.csv),
use the `after` binaries and objects from `mixed_limits.py` built at both
revisions. Use the original executable (pad −1) and relink the objects
as in `owner_layout.py`. Run four turns on CPU 6. Shuffle patterns,
modes and pads using seed 454 plus the turn, keeping the two revisions
adjacent. The preceding revision runs first on even turns without
exceptions and odd turns with exceptions. Record the third cycle.
