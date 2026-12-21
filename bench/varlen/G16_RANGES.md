# G16 · Fixed ranges beyond the first page

Windows x64 revision `5f7b24c45`. Controls are G14 `b47043cb6`, G15 `562a88fa8`,
main `a1a4bd1eb` and the preceding grouped version `d3f13ae99`.

## What to use

Keep ordinary `create()` when a fixed 4 MiB range per owner is needed.
When the entire arena has a real smaller upper bound, pass it once.
The second option can reduce both memory and startup cost substantially.

```cpp
// 256 B is the initial logical length. The whole arena may grow to 4,033 B.
auto b = xbuffer::XBuffer<Small>::create(256, xbuffer::stable(4033));
```

At 65,536 live objects, crossing from a 4,032 B to a 4,033 B maximum
used to raise private memory from 261 to 518 MiB. This run measured
261.1 and 261.6 MiB. Both limits committed 256 MiB of data. Each 4,033 B
owner occupied an 8 KiB range and could enable its own second page.
At the same 4,033 B maximum, G16 cold creation plus destruction was
1.33 µs against 2.49 µs for G15 and 0.87 µs for G14. Repeat time was
176 ns against 387 and 202 ns.

At 16,384 objects with a 65,472 B maximum, G16 committed 64 MiB of data
and added 67 MiB of private commit. G14 slots committed 1,024 MiB of
data and G15 added 194 MiB of private commit. G16's repeat pair was
201 ns versus 290 ns for G14 and 417 ns for G15. G14 still won cold.
At a 256 B maximum with 65,536 owners, the same 4.5 MiB of used images
now occupied 32 MiB of data pages, 14.06% utilization, compared with
7.03% on G14 and 1.76% on G15. The 256 B bound has very little space
for additional fields. Writes past the bound fail until an explicit
increase succeeds.

### No-argument creation

At 65,536 live owners, default cold creation dropped from 2,318 ns
to 1,887 ns against G15 and destruction from 197 ns to 138 ns. Repeat
creation fell from 205 to 169 ns and destruction from 177 to 138 ns.
Repeat throughput including all work was 2.26 million owners/s versus
1.93 on G15 and 3.56 on G14. G16 beat G15 in all 12 cold and 12 repeat
pair comparisons, and lost all 24 against G14. The third-cycle median
p99 of 64-owner creation batch means fell from 1,034 ns to 373 ns,
above G14's 225 ns. The corresponding destruction values were 521, 366
and 135 ns. Trim took 150 ms against 319 ms on G15 and 37 ms on G14.
G14 retained 512 MiB committed after trim. Stable returned all storage
mappings.

The private saving at the standard maximum is about 64 MiB, primarily
the sparse directory. Excluding index initialization all three were
near 518 MiB. At 131,072 owners the calling thread can retain only
65,537 default mappings, so the third cycle includes 65,535 misses.
Pair time fell from 3.89 to 2.42 µs, far above G14's 0.21 µs. The cache
remained bounded rather than doubling its retained pages for this case.

Across twelve fresh processes per revision the median first creation was
29.35 µs versus 27.65 µs on G15 and 46.8 µs on G14. The respective
private increases were 28,672, 67,248,128 and 71,442,432 bytes.
This is a small sample and excludes static image costs. Each default
owner still opens a page on this host.

### Matching the initial size and maximum

The [four-way control](results/g16c/fixed_cost.csv) uses 65,536 owners,
4,032 B of logical length, a 4,194,240 B maximum and the same 72 B of
useful data in all programs. Legacy Explicit requests use movable slots.
The harness checks both the actual storage kind and the length and
maximum in the observation process. All four commit and touch 256 MiB
of data. Each timing is the median of 16 samples, eight orders with each
exception setting. The repeated cycle does not guarantee cache hits.

| Revision and request | Cold pair ns | Repeat pair ns | Repeat full ns | Live virtual GiB | Live private MiB |
|---|---:|---:|---:|---:|---:|
| G14 slot | 520.3 | 157.7 | 226.1 | 0.25 | 325.2 |
| G16 slot control | 509.0 | 159.4 | 223.5 | 0.25 | 261.1 |
| G14 Stable | 30,146.5 | 31,033.3 | 31,172.7 | 256 | 582.2 |
| G16 Stable | 2,065.2 | 282.8 | 430.1 | 256 | 517.7 |

The G16 slot remains close to the G14 slot. Within G16, replacing the
slot with Stable adds about 257 MiB of process commit at fixed data
commitment. This matches the spacing probe. Stable also changes
allocation, cache and release behaviour. These measurements cannot
assign the entire timing difference to one instruction. The slot control
is a diagnostic. Using it as the default would break the fixed-address
guarantee. G14 Stable is distinct from G14's default.

A separate [AB/BA run](results/g16c/repeat_summary.csv) used 12 turns
per mode with 65,536 owners. Relative to G15 the G16 default pair changed
−16.58% cold and −19.75% on repeat. All 24 pairs in each phase improved.
The full repeat changed −18.56% (21 of 24 faster). Against G14 with a
960 B cap, the cold pair was 16.88% slower with 0 wins. Repeat creation
improved by 14.85% but destruction took 28.53% longer. The repeat pair
was essentially tied (−0.54%, 12 of 24 wins), with a middle half of
−10.28% to +15.66%. The primary matrix put G16 behind on repeat.
There is no reliable repeat win at this limit.

### Direct comparison with the preceding G16 build

[Alternating the original binaries](results/g16c/revisions.csv)
with 65,536 owners gave a consistent gain at 4,033 B. All 24 cold
pairs improved, median −44.57%, and 24 repeat pairs improved, median
−34.63%. [Other paired changes](results/g16c/revisions_summary.csv)
were less favourable. At the default limit the cold pair changed
+1.89% and repeat pair +17.16%. Repeat full time changed +2.80%.
The 960 B repeat pair changed +8.36%. Splitting the 12 default repeat
pairs by exception setting shows −4.7% with exceptions and +35.2%
without. Destruction alone changed −0.5% and +53.5% respectively.
The cross-page memory improvement does not establish a general win
over the previous G16 implementation.

To repeat the additional controls after the main sweep, use the
original grouped build from `d3f13ae99` and current build as
`$grouped` and `$current`. Each is the output directory from
`density.py --prepare` on the corresponding source tree.

```powershell
python -B bench/varlen/fixed_cost.py "$d/control" $g14 .
python -B bench/varlen/compare_ranges.py $grouped $current "$d/matched"
```

## Many small live buffers

All times below are medians of 12 fresh-process observations, six
per exception setting. Each column has its own median. Pair means
create plus destroy on the same sample in ns per owner. Full includes
writing an integer and a short string and checking both. Cold is the first
batch after index initialization. Repeat is cycle 2, the third batch.
See the [combined table](results/g16c/mass_comparison.csv) for all
counts, creation and destruction separately, and explicit trim cost.

| Live | Limit B | Revision | Cold pair | Repeat pair | Cold full | Repeat full |
|---|---|---|---:|---:|---:|---:|
| 16,384 | default | G14 | 872.2 | 189.9 | 979.3 | 272.0 |
| 16,384 | default | G15 | 2,481.7 | 388.0 | 2,659.1 | 563.7 |
| 16,384 | default | G16 | 2,069.1 | 319.2 | 2,267.9 | 446.2 |
| 65,536 | default | G14 | 875.4 | 204.4 | 972.6 | 281.1 |
| 65,536 | default | G15 | 2,496.8 | 380.2 | 2,661.9 | 517.9 |
| 65,536 | default | G16 | 2,049.8 | 309.8 | 2,250.9 | 441.9 |
| 131,072 | default | G14 | 883.6 | 210.0 | 988.4 | 288.9 |
| 131,072 | default | G15 | 4,930.4 | 3,887.6 | 5,096.7 | 4,028.3 |
| 131,072 | default | G16 | 3,310.5 | 2,417.2 | 3,520.0 | 2,570.4 |
| 65,536 | 256 | G14 | 226.7 | 138.2 | 307.0 | 199.2 |
| 65,536 | 256 | G15 | 2,485.9 | 383.8 | 2,660.8 | 528.1 |
| 65,536 | 256 | G16 | 199.1 | 129.8 | 273.0 | 187.5 |
| 65,536 | 960 | G14 | 218.4 | 133.0 | 297.4 | 191.7 |
| 65,536 | 960 | G15 | 2,459.4 | 378.5 | 2,621.9 | 533.9 |
| 65,536 | 960 | G16 | 266.9 | 147.7 | 349.9 | 210.9 |
| 65,536 | 1984 | G14 | 334.6 | 158.3 | 416.5 | 221.2 |
| 65,536 | 1984 | G15 | 2,520.3 | 395.6 | 2,703.3 | 545.1 |
| 65,536 | 1984 | G16 | 360.8 | 154.8 | 440.4 | 218.4 |
| 65,536 | 4032 | G14 | 514.4 | 168.4 | 601.1 | 233.7 |
| 65,536 | 4032 | G15 | 2,466.2 | 399.8 | 2,628.5 | 544.5 |
| 65,536 | 4032 | G16 | 587.5 | 150.4 | 670.9 | 214.3 |
| 65,536 | 4033 | G14 | 867.1 | 201.5 | 966.0 | 277.6 |
| 65,536 | 4033 | G15 | 2,485.4 | 386.6 | 2,646.2 | 529.5 |
| 65,536 | 4033 | G16 | 1,333.0 | 176.1 | 1,431.1 | 245.7 |
| 131,072 | 960 | G14 | 227.7 | 141.3 | 310.1 | 199.4 |
| 131,072 | 960 | G15 | 4,932.7 | 3,878.8 | 5,094.8 | 4,016.7 |
| 131,072 | 960 | G16 | 269.8 | 146.0 | 354.5 | 209.5 |
| 16,384 | 65472 | G14 | 1,026.6 | 290.3 | 1,177.7 | 392.9 |
| 16,384 | 65472 | G15 | 2,632.4 | 416.6 | 2,830.8 | 584.7 |
| 16,384 | 65472 | G16 | 1,470.0 | 200.8 | 1,600.9 | 294.1 |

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
| 65,536 | 4033 | G14 | 512.0 | 512.0 | 256.0 | 581.7 | 512.0 | 583.5 |
| 65,536 | 4033 | G15 | 262,144.0 | 256.0 | 256.0 | 581.7 | 256.0 | 70.0 |
| 65,536 | 4033 | G16 | 512.0 | 256.0 | 256.0 | 261.6 | 256.0 | 5.2 |
| 131,072 | 960 | G14 | 128.0 | 128.0 | 128.0 | 201.4 | 128.0 | 205.9 |
| 131,072 | 960 | G15 | 524,288.0 | 512.0 | 512.0 | 1,099.2 | 256.0 | 75.7 |
| 131,072 | 960 | G16 | 128.0 | 128.0 | 128.0 | 137.3 | 128.0 | 10.8 |
| 16,384 | 65472 | G14 | 1,024.0 | 1,024.0 | 64.0 | 1,091.3 | 1,024.0 | 1,096.3 |
| 16,384 | 65472 | G15 | 65,536.0 | 64.0 | 64.0 | 193.5 | 64.0 | 65.6 |
| 16,384 | 65472 | G16 | 1,024.0 | 64.0 | 64.0 | 67.2 | 64.0 | 1.4 |

## Changes since the grouped revision

* For Win64 Stable buffers with 4 KiB pages, thread caching and no
  explicit pool, round a small hard maximum plus the 64 B host header
  up to a power of two. The 256 B to 4 KiB widths already shared a
  reservation. The same cursor and address lookup now support widths
  from 8 KiB to 2 MiB. Each owner receives its full fixed range.
  Enable one page when issuing a wider range and let the ordinary
  Stable grow operation commit additional pages. There is no change
  in width during automatic growth. A small initial length never
  authorizes a smaller maximum.
* On release, decommit the open prefix and drop references for **all**
  pages in the range, including those never opened. The region's first
  page contains a count. It stays open while a peer or allocation cursor
  still owns part of the region. A single survivor can retain 4 MiB
  virtual and one extra page of commit. Subpage slices still share
  pages and have no hardware guard between neighbours. The nine new
  cursors cost 288 B per Win64 thread. A thread that used every width
  can retain one unfinished reservation per width until trim or exit.
* The default 4 MiB range includes the prefix and allows 4,194,240 B of
  payload. Ordinary growth and reference rules are unchanged. During
  bursts the default can use [groups of 16](G16_BATCH.md#lifetime-and-failure-handling)
  after 32 misses. The 65,536-owner [OS probe](results/g16c/groups.csv)
  observed 4,126 reservations. Keeping every sixteenth owner and trimming
  left 16 MiB committed and 255.88 GiB virtual. G15 kept only 16 GiB
  virtual. After the last release and trim, both returned all storage
  mappings. Sparse retention still matters. See also the
  [960 B probe](results/g16c/scattered.csv).
* As before, a caller can use `root()`, scoped `read()` and `edit()`,
  or the advanced `plain_root()` interface. Only an explicit
  `set_maximum_capacity()` increase can move a live Stable buffer on
  growth. Reacquire all handles after success. Failure preserves the
  limit, data, base and handles. Container reallocation can invalidate
  local views regardless of buffer address. See the
  [reference rules](../../docs/USER_GUIDE.md#35-choosing-an-access-method).

### Why the default still costs more

The individual ranges must stay disjoint and grow forward. Default
roots are at least 4 MiB apart. Windows charges for the first data page
and extra process commitment at this spacing. The
[stride sweep](results/g16c/stride.csv) compares 32,768 placements using
the same 128 MiB of data. At 4 KiB spacing private commit is about 128 MiB.
At 4 MiB spacing it is about 256.5 MiB, even in one reservation. This is
consistent with translation overhead per populated 2 MiB interval. These
measurements cannot attribute individual kernel allocations. Dense pages
can share a commit operation. Widely spaced first pages still require
separate commitments and touches. G14's default slots have different
limits and can move.

[VirtualAlloc2](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc2)
can replace a matching placeholder. That still requires setting up the
individual ranges. Committing every gap would charge the entire virtual
reservation. [AllocateUserPhysicalPages](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-allocateuserphysicalpages)
requires a lock-memory privilege. Neither option provided a simple,
ordinary-process path to densely pack these live default roots.
Background page preparation would add scheduling and retention costs.
These alternatives were assessed by contract, without a timing claim.

### Experiments behind the change

The [leaf screen](results/g16c/leaves.csv) used 15 fresh processes per
setting with exceptions off. The first creation initializes an index
leaf. Reducing the entry array from 64 KiB to 16 KiB cut the median
from 46.1 to 31.6 µs. A 4 KiB array took 26.9 µs but needed a 128 KiB
top-level directory. The chosen design has a 32 KiB static directory
and 17 KiB leaves (20 KiB page-rounded), each covering 64 GiB.
The previous directory used 8 KiB and each leaf used 68 KiB.
A process-delta measurement starting after image load can omit the
static directory, so include it separately when budgeting.

A disposable prototype delayed the read of the used length until
reuse. Destruction of 65,536 default owners became slightly cheaper,
but median repeat creation rose from 179 to 311 ns. Keeping the first
hot mapping instead of swapping it on return did not solve the problem.
Both changes were discarded. The [default](results/g16c/retire_0.csv)
and [bounded](results/g16c/retire_960.csv) screens used three repeat
cycles in four trials. `late` delays the read, `near` adds a hint,
`direct` keeps the hot mapping, `split` separates counter initialization
and `both` combines the split with delayed reads.

The independent range prototype ran 16,384 owners per case against
the preceding grouped version in three trials with exceptions off.
The [4,033 B](results/g16c/screen_4033.csv),
[65,472 B](results/g16c/screen_65472.csv) and
[262,080 B](results/g16c/screen_262080.csv) screens compare `range` to
`ref`. They guided selection only. The final version uses a common
commit step for issuing densely packed pages and wider ranges.

## Ordinary operations and growth

In the [common sweep](results/g16c/summary.csv) G16 was faster in
66 of 68 case/mode comparisons against main, with a median paired
time change of −21.59%. Against G15, 33 of 68 were faster and the
median change was +0.09%. These statistics weight cases equally.
The [pairs](results/g16c/pairs.csv) and summary replayed byte-for-byte.

Compared with G15, 32 string replacements changed −35.4% off and
−25.4% on. Appending 200 records changed −0.8% and +0.1%, and
pre-reserved integer writes changed +2.25% and −7.36%. With exceptions
off, `short` was 5.97% slower and `vec2048` was 4.33% slower. The
four layout medians for `short` ranged from −5.06% to +10.23% and
for `vec2048` from −6.03% to +8.10%. Individual regressions and
placement sensitivity remain.

The [explicit Stable driver](results/g16c/tails.csv) measured balanced
growth p99 at 3.35/3.40 µs cold and 0.20/0.20 µs warm, off/on.
Skewed growth was 1.70/1.60 µs cold and 0.30/0.30 µs warm. The small
number of timing ticks in warm samples limits relative comparisons.
The explicit driver's reserved integer p50 changed 0% off and +2.42%
on. One layout was 19.44% slower in each mode.

All 18 [allocation traces](results/g16c/growth.csv) matched the preceding
version and G15. Among 48 [pressure cases](results/g16c/pressure.csv),
the 12 explicitly bounded Stable cases now report a reserved payload
charge of 65,472 B rather than 53,184 B. The older charge counted the
page-rounded request inside a separate 4 MiB mapping. The new charge
counts the owner's 64 KiB range less its header. **The maximum remains
49,152 B.** Every other recorded field matched. At exhaustion the
nine-field test admitted 1,038 balanced and 1,322 skewed appends.
The 8,192-append traces still copied 285,138 and 94,953 bytes locally.
Whole-buffer copies, moves and implicit repacks in Stable were zero.

Run `python -B bench/varlen/check_ranges.py` to check the archived
pressure, growth, per-page and mass-memory results. This also checks
the exact differences in reserved charges.

## Verification and reproduction

Windows x64, i9-13900K, MSVC 19.44, C++20, /O2 /MT. Use the same
[build and measurement commands](G16.md#verification-and-reproduction)
with this revision and new output directories. Run the two additional
[VM and sparse probes](G16_BATCH.md#verification-and-reproduction) as
needed. The checked-in [grouped VM replay](results/g16b/vm_replay.csv)
and the earlier size screens are historical controls. To check
commitment and release on each side of the new power-of-two boundaries
run the following from an x64 Developer PowerShell. Use an empty
directory for `$d`.

```powershell
$cpp = "bench/varlen/range_pages.cpp"
cl /nologo /std:c++20 /utf-8 /permissive- /Zc:preprocessor /O2 /MT /EHsc /I. "/Fo:$d/on.obj" "/Fe:$d/on.exe" $cpp
& "$d/on.exe"
cl /nologo /std:c++20 /utf-8 /permissive- /Zc:preprocessor /O2 /MT /EHs-c- /D_HAS_EXCEPTIONS=0 /DXBUFFER_NO_EXCEPTIONS=1 /I. "/Fo:$d/off.obj" "/Fe:$d/off.exe" $cpp
& "$d/off.exe"
```

The [18 page checks](results/g16c/range_pages.csv) matched across both
modes. Two neighbouring 2 MiB ranges start with two committed pages.
At a payload limit of 2,097,088 B, filling both gives 1,024 pages.
Releasing the first and trimming retains 513 pages including the page
holding the region count. Final release and trim return all pages.
Tests also covered retry after an injected failure to open a second
page, successful and failed limit increases, aliasing, transactions,
save/load and stale handles. A separate copy of the single header was
tested with group reservation forced to fail before admission.

The C++20 Release build passed all 346 CTest cases. Both exception
modes, the packaged header, clang-cl probes, disabled slots, disabled
thread caches, scrubbing and negative scope checks ran. ASan tests
included 100,000 differential operations, 80,000 fragmentation and
synchronization steps and 50,000 randomized replacements per mode.
One replacement run used a 960 B build-time default. Each owner stress
run included 54 cross-thread handoff waves, 3,746 explicit increases
and 4,393 injected errors. Threads never mutate the same owner at once.
Other operating systems, 32-bit and C++26 remain unverified here.

### Reading the data

Use [mass summary](results/g16c/mass_summary.csv) for separate exception
modes, cycles and batch tails. The main run used six orders per mode,
fresh processes, CPU 6, one at a time after builds and tests.
[Time](results/g16c/mass_time.csv) covers creation and destruction.
[Work](results/g16c/mass_work.csv) adds an integer write, an assignment
of the string `alice` and a check of both. The arena uses 72 B.
The 99th percentile is over **means of 64 owners**. Explicit
[trim](results/g16c/mass_trim.csv) is separate. Cycle 0 starts after
owner directory setup. Cycles 1 and 2 repeat the same operations.
Use only rows with `observe=0` for timing.

The observation processes use VirtualQuery and QueryWorkingSetEx on
all distinct backing reservations. The private increase is the sum
of the [start charge](results/g16c/mass_start.csv) and the
[process delta](results/g16c/mass_mem.csv). It excludes the host array
(320 B per owner) and already allocated measurement buffers. These are
phase snapshots, not peak memory or total system resource counts.
The [first call](results/g16c/first.csv) is a separate experiment before
index setup. Use the [AB/BA pairs](results/g16c/repeat.csv) as a
second check, separate from the primary matrix.
