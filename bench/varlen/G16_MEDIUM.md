# G16 · Small-owner results and overlapping string appends

Windows x64, MSVC 19.44, C++20 Release. Library `12992047e` on
`codex/g16-stable-density` follows [the in-place split](G16_APPEND.md)
at `429aadd43` (evidence `4347cff2f`). G14 slots are `b47043cb6`,
G15 Stable is `562a88fa8` and main is `a1a4bd1eb`. Negative
percentages mean less time. Columns have separate medians.
Percentages are median changes within pairs.

**The default still pays for sparse first pages.** With 65,536 live
owners, default creation plus destruction in preallocated host storage
took 16.48% less time cold and 45.34% less warm than G15. It remained
132.95% slower cold than G14. Warm performance was close on this metric
and the complete workload still trailed. For a real 256-byte maximum,
the same Stable engine beat the corresponding slots both cold and warm.

The default keeps the 4 MiB range, including a 64-byte host header.
The first page leaves 4,032 payload bytes accessible on this host.
The maximum is 4,194,240 bytes. Explicitly raising that maximum may
move the image and invalidates all existing handles on success.
Failure leaves existing handles usable. Normal growth cannot move the
image or compact unrelated containers. See the
[access and lifetime rules](../../docs/USER_GUIDE.md#35-choosing-an-access-method).

## What to use

* Use `B::create()` for a growing buffer with the default ceiling.
* When 256 bytes is a valid maximum for the **whole arena** including
  metadata and slack, `B::create(256, xbuffer::stable(256))` lets
  the allocator place independent ranges on a shared page.
  `B::create(256)` alone leaves the default ceiling intact.
* With a fixed population, keep owners and call `reset()` between
  messages only if retaining their mappings is acceptable. Reacquire
  handles. Clear the vector to destroy the owners while retaining its
  host allocation. Trim the thread cache if idle memory must be returned.
  See the [worked example](G16_APPEND.md#reusing-the-same-population).

## Measured cost at 65,536 live owners

Each [process](mass.cpp) writes one integer and one short string, reads
them back, and checks 72 used bytes per image. The first wave follows
index initialization and the third measures reuse. Each comparison has
24 alternating pairs across both exception configurations. The G14
and G15 reference runs have independent observations of G16.

| Maximum | Reference | Phase | Reference ns | G16 ns | Paired change | Faster pairs |
|---|---|---|---:|---:|---:|---:|
| Default | G15 | Cold | 2,464 | 2,098 | −16.48% | 22 |
| Default | G15 | Warm | 388 | 207 | −45.34% | 24 |
| Default | G14 | Cold | 834 | 1,910 | +132.95% | 0 |
| Default | G14 | Warm | 197 | 190 | −3.59% | 18 |
| 256 B | G14 | Cold | 220 | 169 | −23.09% | 24 |
| 256 B | G14 | Warm | 137 | 89 | −36.06% | 24 |
| 960 B | G14 | Cold | 239 | 251 | +6.08% | 7 |
| 960 B | G14 | Warm | 148 | 112 | −24.09% | 22 |

[Default and 256 B against G14](results/g16t/slots/repeat_summary.csv)
and [G15 and 960 B comparisons](results/g16t/repeat_summary.csv).
Warm default creation beat G14 by 23.52% and destruction took 43.14%
longer. Including writing and checking, warm time was 17.27% above
G14 and 37.76% below G15. The storage contracts differ. A G14 default
has an 8,128-byte initial slot and can move.

When [allocating and freeing the vector too](results/g16t/owner_summary.csv),
the warm default pair took 470 ns against G14's 294 and G15's 467.
This includes moving each factory result into a vector reserved for
65,536 elements. The paired change against G14 was +58.19%.
Private commitment while live on the first wave was 601.75 MiB on
G14, 601.76 on G15 and 533.77 on G16. The reduction is mainly from
the [sparse index](G16_INDEX.md) and [host object](G16_HOST.md).
At 256 B and 960 B maximum, G16 used 52.69 and 84.75 MiB respectively.

The current library change does not alter storage allocation. In a
[direct repeat against the prior build](results/g16t/revisions_summary.csv)
the 65,536-owner default pair changed −0.50% cold and −3.11% warm.
The owner test calls assignment. It does not call string append.
The [code section hashes](results/g16t/code_sections.csv) show that
layout can change when the library is rebuilt.

An [independent set of 24 pairs](results/g16t/descriptor_paired_summary.csv)
against the same prior headers gave +2.25% cold and +2.36% warm.
Neither sign was stable. G16 cold creation and destruction p99
changed −3.60% and −5.91% in that sample. Warm p99 changed −1.70%
and −5.34%. These are percentiles of mean cost within 64-owner
groups. No improvement on the owner loop is attributed to changing
the string copy.

### Budget saturation and memory

In the [twelve-process population sweep](results/g16t/mass_comparison.csv)
65,536 defaults measured 250 ns per warm pair against G14's 248 ns.
Only 65,537 of 131,072 default owners fit the spare budget and
single hot entry. At that size G16 took 2,488 ns warm versus
4,124 ns on G15 and 210 ns on G14. The repeated misses force
fresh commits and more returns to the OS. [Live and idle snapshots](results/g16t/mass_mem.csv)
separate committed data from the process counters.

| Population | Mapped GiB | Committed and resident data MiB | Live private MiB | Private after trim MiB |
|---|---:|---:|---:|---:|
| 65,536 defaults | 256 | 256 | 517.78 | 6.32 |
| 131,072 defaults | 512 | 512 | 1,035.34 | 11.30 |
| 65,536 at 256 B | 0.03125 | 32 | 36.67 | 6.15 |
| 65,536 at 960 B | 0.0625 | 64 | 68.73 | 6.15 |

This sweep excludes the preallocated array and includes lookup.
After trim the Stable data mappings were all gone. The 4.5 MiB of
used images at 65,536 owners account for 1.76% of enabled data
with default ranges, 14.06% at 256 B and 7.03% at 960 B.
With lookup excluded the default private increases are 517.61 MiB
on G15 and 517.78 MiB here. The data does not support claiming a
per-default-owner private memory saving from the sparse allocator.

### Cost of the first page

The [replicated VM-only control](results/g16t/repeat_stride_summary.csv)
uses 72 fresh processes, rotating and reversing six cases. Each
process reserves a single range and touches 32,768 pages. The first
case commits them together and the others issue one commit per
page. No XBuffer, string, proxy or free list participates. Activation
is the median of paired commit plus first touch. Times are ns per
page. Private growth is measured before the first application store.

| Spacing | Commit | First touch | Activation | Private MiB | Working set after touch MiB |
|---|---:|---:|---:|---:|---:|
| 4 KiB, bulk | 3 | 391 | 394 | 128.25 | 128.02 |
| 4 KiB | 296 | 395 | 693 | 128.25 | 128.02 |
| 64 KiB | 319 | 678 | 999 | 132.01 | 128.03 |
| 1 MiB | 643 | 736 | 1,383 | 192.13 | 128.03 |
| 2 MiB | 939 | 803 | 1,745 | 256.25 | 128.03 |
| 4 MiB | 950 | 796 | 1,744 | 256.51 | 128.03 |

At 4 MiB spacing the interquartile range for activation was
1,629–1,825 ns. The first [single sweep](results/g16t/stride.csv)
was slower at 2,557 ns, so the table uses all twelve fresh runs
for each geometry. The private increment tracks the count of
distinct 2 MiB spans up to one per live owner. This is consistent
with sparse page table costs. The [process counters](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex)
cannot attribute individual kernel allocations.
[VirtualAlloc](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc)
distinguishes reserving a range, committing pages and accessing them.
To allow arbitrary forward growth a live owner's full range has to
remain disjoint from every other owner's. Dense first pages would
overlap the guaranteed growth ranges. Committing the gaps would
cost 256 GiB for 65,536 defaults. Prior experiments also examined
[sections and spanning decommit](G16_MIXED.md#testing-another-windows-allocation-mechanism)
and [prefetch](G16_HANDOFF.md#other-experiments-before-changing-the-cache).
This is evidence for a specific bottleneck on this host. It does
not establish a lower bound for all implementations.

### Repeated messages

In the [fixed-population run](results/g16t/live_reset_summary.csv)
both cases retain the vector's allocation. One clears and rebuilds
the owners, the other resets each live root. Every message writes
and checks the same fields and invalidates old handles. Intermediate
time averages waves two and three. The complete lifetime column
averages all four waves including array allocation, final destruction
and explicit trim. Idle private memory is measured after wave two.

| Owners | Action | Intermediate ns | Complete ns | Idle private MiB |
|---|---|---:|---:|---:|
| 65,536 | Clear | 379 | 1,429 | 535 |
| 65,536 | Reset | 195 | 1,272 | 534 |
| 131,072 | Clear | 2,494 | 3,048 | 556 |
| 131,072 | Reset | 187 | 1,266 | 1,067 |

Reset reduced intermediate time by 48.42% and 92.33% across eight
pairs, and complete time by 8.88% and 57.17%. At 131,072 owners
this commits an additional 511 MiB between waves. G14 can also reset.
Its intermediate costs were 94 and 101 ns. Reuse cannot replace
destruction for applications which must return the idle memory.

## Why the additional copy operation

A [63-byte regression](G16_APPEND.md#lengths-controls-and-layout)
remained after sharing append checks between proxies and raw strings.
The first and longer follow-up runs both showed it for exception-on
plain strings after reservation. In the MSVC disassembly the fast
heap branch in both images called the CRT move routine. Register choices,
the jump back to the loop and relative code positions differed. Moving
the inline check back out of the plain fast path did not consistently
restore performance. The measurements do not isolate a specific CPU event.

The [width experiment](results/g16t/probe_summary.csv) held the
128-append loop constant and varied input from 1 to 64 bytes, with
additional samples near 32 and 64 and one mixed-length input. Each
cell uses 16 comparisons (four turns and four placements). `ref`
is the version before the in-place split, `a7e04be48`. The other
variants are `now` for the split, `flat` for testing the inline
head first, `split` for keeping the inline case away from plain
heap appends, `wide` for the new copy on the in-place split, and
`shared` for applying it to the split between plain and proxy paths.
For reserved plain strings at 63 bytes, `wide` reduced the time
by 39.24% off and 43.13% on against `ref`. The
[three-way screen](results/g16t/screen23_strings_summary.csv)
on the actual headers reproduced the direction in both modes.

For length N in [32, 64], [the new helper](../../xbuffer_containers.hpp)
reads [0, 32) and [N−32, N) before writing either. These ranges cover
the input exactly, with any overlap writing the same bytes to the
overlapping output. All reads and writes stay within N bytes. Inputs
of 1–16 bytes still use the original small move. Lengths 17–31 and
above 64 use the CRT. The earlier attempt to enlarge the 1–16 byte
helper slowed many shorter copies. This version keeps it unchanged.

[The raw test](../../tests/test_string_append.cpp) compares 139,425
length and offset combinations against `std::memmove`, including
identical pointers, both overlap directions, zero and final offsets
and disjoint ranges. Both exception configurations passed under
AddressSanitizer with assertions enabled, including 112,623 random
appends and 34,261 self-views. [The proxy test](../../tests/test_proxy_limit.cpp)
also exercises binary self-appends of 31 through 65 bytes with a
retained block, including the two boundaries and the adjacent
fallbacks. No lifetime rule or write barrier was relaxed.

### Shipped length results

Against `a7e04be48`, the [512-round run](results/g16t/strings_summary.csv)
and the [1,536-round repeat](results/g16t/repeat_strings_summary.csv)
use the same binaries with changed order. Each round builds a
fresh string and times 128 appends. Each row below is the median
of 26 paired changes (12 fixed input lengths plus a mixture,
exceptions off and on). Every proxy cell improved on both runs.

| Path | 512 rounds | 1,536 rounds |
|---|---:|---:|
| Proxy with growth | −14.8% | −14.4% |
| Proxy after reserve | −29.6% | −29.7% |
| Plain with growth | −7.3% | −6.7% |
| Plain after reserve | −5.5% | −7.6% |

The 63-byte plain reserved case fell from 2.55 to 1.45 ns per append
with exceptions in the longer run (−40.99%, 15/16 wins) and from
2.49 to 1.47 ns without (−38.89%, 16/16 wins). The largest slower
cell for the plain reserved case was +2.2% in the first run and
+1.1% in the repeat.

## Regression coverage

The [common operations](results/g16t/summary.csv) use all six
orders of main, G15 and G16 and four placements per exception
setting. All 68 median paired changes against main were favorable.
Ten against G15 were slower, including `reuse512` off (+4.52%,
eight wins in 24) and wire processing off (+2.84%, nine wins).

| Operation vs main | Exceptions off | Exceptions on |
|---|---:|---:|
| Read | −50.97% | −49.48% |
| Write | −90.07% | −89.56% |
| Short string | −55.79% | −61.06% |
| Reserved 2,048 integers | −46.11% | −76.22% |
| Hot proxy | −72.38% | −72.95% |
| Single-owner lifetime | −21.22% | −19.35% |

All 18 [counter traces](results/g16t/growth.csv) matched G15.
The 48 KiB, nine-field [pressure test](results/g16t/pressure.csv)
still completed 1,038 balanced and 1,322 skewed writes at exhaustion.
It copied 39,246 and 21,762 bytes locally in the cold probes.
Whole-image moves, whole-image copied bytes and implicit layouts
remained zero. Automatic growth and deliberate limit increases retain
their different invalidation contracts.

### Whole-batch p99 vs G15

The [first pass](results/g16t/tail_long_summary.csv) uses 2,048
batches per case in each process. The [repeat](results/g16t/repeat/tail_long_summary.csv)
keeps the same executables and doubles the sample count. Each pair
processes the same 1,024 appends per batch. Each cell has 32 pairs.

| Load | Off, first | Off, repeat | On, first | On, repeat |
|---|---:|---:|---:|---:|
| Balanced cold | −8.28% | −0.89% | +0.61% | +1.21% |
| Skew cold | +6.87% | +2.37% | −0.52% | −2.86% |
| Balanced warm | −4.38% | −3.32% | −4.86% | −5.00% |
| Skew warm | −5.51% | −6.34% | −7.50% | −5.74% |

Cold skew with exceptions disabled won only 12 and 14 pairs.
The repeat gave slower p99 in three of four link positions.
The median paired change for individual growth p99 was zero in every
cell at 100 ns measurement resolution. This does not imply identical
distributions. In the [three-way exception-on check](results/g16t/triple_summary.csv)
warm skew p99 improved 6.67% over G15 but cost 2.01% more than
the preceding G16, with 16 wins out of 48 against that build.
The skew workload appends 31 bytes, just below this change's copy range.

## Reproduction and limits

The final headers passed 346/346 CTest cases, the generated single
header, cache-disabled and scrub builds, and clang-cl probes. Each
exception mode passed an additional 100,000 mixed differential steps
and 80,000 stress steps with ASan, 624,240 threaded checks, 50,000
mixed replacements and nine descriptor refusal and recovery cases.
All 80 controller inventory cases and ten descriptor budget checks
passed. No new platform or compiler beyond these Windows x64 runs
was validated.

The measured executables ran serially after the validation builds.
The [main timing activity](results/g16t/activity.csv) shows median
system CPU usage of 40.2%, ranging from 20.46% to 70.12% across the
timed interval. The [later samples](results/g16t/late_activity.csv)
cover descriptor, skew, append and reset runs. Other desktop work
was uncontrolled. Small differences and timing tails need independent
replication. The single-host results do not establish a general cold
advantage over movable slots.

Use the [preceding study](G16_APPEND.md#validation-and-replay) for
the individual drivers. The prior mass, host and fixed image comparison
uses `4347cff2f`. The length reference is `a7e04be48` to include the
original proxy path. For the width screen use 768 rounds and the
length sequence in [check_medium.py](check_medium.py). Use fresh
output directories. With Python 3.11 in a Visual Studio x64 developer
shell, these checks run from the source root.

```powershell
$b = "bench/varlen"
python -B "$b/stride.py" stride
python -B "$b/repeat_stride.py" stride repeat_stride
python -B "$b/measure_tails.py" fixed extra_tails --batches 4096
python -B "$b/check_ranges.py" "$b/results/g16t"
python -B "$b/check_medium.py" "$b/results/g16t"
```
