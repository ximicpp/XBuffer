# G16 · Many live Stable buffers and safe cache retirement

Library `64095589f` on `codex/g16-stable-density`. Windows x64,
i9-13900K, MSVC 19.44. Reference builds are main `a1a4bd1eb` for
common operations, G14 slots `b47043cb6`, G15 Stable `562a88fa8`
and [the previous G16](G16_INLINE.md) at `fd6996c88`.
The latter report contains the earlier two independent trials,
assembly analysis and thread scaling experiments. Its descriptor
allocation was vulnerable to a trim during a host allocation callback.
Use the corrected revision above.

## Decision

Keep Stable and the ordinary safe proxy. Every default owner reserves
4 MiB including its 64-byte host header and initially commits one page.
This gives 4,032 accessible bytes and a 4,194,240 B payload limit on the
tested platform. Automatic growth never silently lowers that maximum,
relocates the whole buffer or compacts it. A successful explicit
increase of the maximum invalidates old handles. A failed one preserves
the original object, limit and handles.

For 65,536 simultaneous defaults, elapsed time to create and destroy
fell by **14.99% cold and 46.92% warm against G15**, both 24 wins
in 24 pairs. The gap to G14 slots is still material. Cold cost was
2.30 times as high, with no wins. Warm creation improved by 14.32%,
but destruction cost 39.85% more. Their sum cost 3.22% more with a
middle 50% from −6.28% to +7.30%. The full warm lifecycle was 20.29%
slower with just two wins. The G14 default can move and starts with
8,128 accessible payload bytes.

For a real small maximum, use the existing capacity parameter. It
enables packing without changing the growth contract. This smaller
bound must accommodate the complete arena, its metadata and future
growth.

```cpp
auto normal = xbuffer::XBuffer<Small>::create();
auto limited = xbuffer::XBuffer<Small>::create(256, xbuffer::stable(256));
```

Against G14 at the same 256 B initial request, the second call saved
21.53% cold and 19.73% warm on the pair. At a 960 B bound, the pair
cost 8.49% more cold and 5.59% less warm. Calling `create(256)`
alone retains the default maximum. Do not infer a smaller bound
from a short first write.

### What the memory numbers mean

At 65,536 live defaults the address index and arena changes together
saved **64.00 MiB** in process private growth against G15, down from
581.74 to 517.74 MiB. Excluding the initial index allocation, private
growth was 517.61 MiB on G15 and 517.74 MiB on G16. The saving is
essentially fixed. Data pages committed and resident stayed at 256 MiB
for both. Trimming the mapping cache reduced private growth to 5.29 MiB
on G16 and 69.98 MiB on G15. The explicit trim itself took 167.84 ms
on G16. It released all cached mappings. Controls and index storage
can remain. Keeping mappings hot after a burst trades retained memory
for reuse.

The data occupy 72 B per owner including arena metadata, or 4.5 MiB
total. That is 1.76% of the enabled data pages at the default, 7.03%
at a 960 B limit and 14.06% at a 256 B limit. The latter two cases
brought private growth down to 68.73 and 36.67 MiB respectively.

Once 131,072 defaults are live the spare budget of 256 MiB enabled
and 256 GiB reserved, plus one local hot entry, holds only 65,537
of them. The [memory series](results/g16p/mass_mem.csv) reports 65,535
misses on each repeat. In that separate population run, warm creation
and destruction took 2,641 ns on G16, 4,230 ns on G15 and 237 ns on
G14. The difference at this scale persists. A bigger cache would
increase idle commitment and would not help the first population.

## Separating VM costs from user code

In [the VM control](stride.cpp) there are no proxies, batch descriptors
or XBuffer objects. One shared reservation holds 32,768 pages. The
[recording](results/g16p/stride.csv) separates making memory accessible,
the first touch and repeated writes. Time is in ns per page. The first
two phases each use one sweep. Hot writes use the median of seven.

| Page spacing | Commit | First touch | Hot writes | Private at commit MiB | Resident increase after touch MiB |
|---|---:|---:|---:|---:|---:|
| 4 KiB, individual commit | 297.6 | 417.4 | 26.4 | 128.26 | 128.03 |
| 4 KiB, one dense commit | 2.5 | 407.1 | 27.1 | 128.25 | 128.02 |
| 4 MiB, individual commit | 1,072.3 | 832.5 | 44.1 | 256.51 | 128.03 |

With default spacing, commit and first touch alone took about 1.90 µs
per owner, already above the 0.89 µs G14 cold pair in the paired study.
Both spacings reached about the same working set after the first touch.
The sparse case incurred about 128 MiB of additional private charge
**before** touching the pages. This is consistent with sparse page
tables. The [Windows counters](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex)
describe aggregate commitment and cannot attribute each kernel allocation.
Repeated traversal was also more expensive. These measurements do not
give a theoretical lower bound for every possible implementation.

For two simultaneously live buffers that can each grow forward to
4 MiB in place, the two ranges must not overlap. Packing their first
pages densely would break that guarantee. G16 reserves several ranges
in one request and keeps their first-page commits separate. When a
smaller explicit maximum permits several **disjoint** ranges to fit
on one page, they can share that page. The cache reuses the same
mapping geometry and the same dirty prefix tracking. The library never
assumes a small bound from the caller's initial capacity.

The previous studies tested [Windows section mappings and decommit](G16_MIXED.md#testing-another-windows-allocation-mechanism),
[preparation in groups, prefetch and deferred cleanup](G16_HANDOFF.md#other-experiments-before-changing-the-cache)
and examined [locked physical pages](G16_CALLBACKS.md#what-consumes-the-memory).
None provided a simple, unprivileged default solution to the cost of
sparse activation. Prewarming outside the measurement would shift that
cost to the caller's startup.

The [first call in 12 fresh processes](results/g16p/first.csv) per
version took 35.9 µs on G16, 29.5 µs on G15 and 54.65 µs on G14.
Median additional private commitment was 28 KiB, 65,672 KiB and
69,768 KiB respectively. The [address index](../../xbuffer_slot_storage.hpp)
avoids most of the initial 64 MiB allocation. First-call time did not
improve against G15. Distinguish this single call from both the first
mass population and a pool hit.

## Why the pool could lose capacity

Two live default buffers are enough to reproduce this error. Releasing
one fills the hot entry. Releasing the other tries to save the first
entry in a batch. This operation precharges four budget units for a
4 MiB mapping and holds a reference to the hot entry while asking for
a descriptor. In the previous revision the nonthrowing C++ allocation
could run a replacement allocator or a `new_handler`. Such a handler
can legitimately try to free memory by calling `trim_stable_cache()`.

[The new regression](../../tests/test_owner_identity.cpp) forces the
next C++ allocation through that handler. With the previous headers
the handler cleared the saved entry before allocation resumed. The
batch then recorded an empty mapping. The new entry had a mapped
width of zero, so reclaiming the batch credited only one of the four
units. The failure also means the count of spare mappings was wrong.

| Two default owners, then trim | Handler calls | Reported blocks before trim | Mapped bytes before trim | Outstanding units after trim |
|---|---:|---:|---:|---:|
| Previous G16 `fd6996c88` | 1 | 2 | 4,194,304 | 3 |
| Fixed G16 `64095589f` | 0 | 2 | 8,388,608 | 0 |

These are **accounting units**, not evidence that three physical pages
were leaked. The timing runs did not deliberately cause allocation
failure. This bug does not explain the usual cold or warm gap to slots.

### Decision

[Batch metadata](../../xbuffer_virtual_memory.hpp) is optional. Allocate
and free it without invoking replaceable C++ allocation functions.
On Windows, [the CRT can be configured to run the new handler for
malloc](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/set-new-mode?view=msvc-170).
Use [HeapAlloc with flags zero](https://learn.microsoft.com/en-us/windows/win32/api/heapapi/nf-heapapi-heapalloc)
on the process heap, check for null and pair it with `HeapFree`. Check
alignment at compile time. Other systems use `std::malloc` and
`std::free`. Both paths explicitly construct and destroy the descriptor.
If allocation fails, return the charge and skip the extra cached mapping.
The payload still follows the existing Stable path. The patch changes
no growth thresholds, user-visible allocation API, retry contract for
creating a buffer, proxy rules, thread transfer policy or cache budget.

This also removes the replaceable delete call when a descriptor is
retired. There is no guard on ordinary cache hits and no masking of a
user's handler on other allocations. The approach assumes normal OS
and C runtime allocation functions. It provides no general protection
against injected code that intercepts those functions themselves.

### Negative tests and recovery

A [diagnostic build](batch_failure.py) replaces only the descriptor
allocation in a fresh copy of the Win64 header. All attempts fail
during one wave. This exercises the failure branch without exhausting
the machine or changing the global heap settings. [The driver](batch_failure.cpp)
tests 2, 130 and 264 live owners with limits of 256 B, 960 B and
4,194,240 B under MSVC ASan. The first return can still populate the hot
entry. Each remaining return attempts and fails to acquire a descriptor.
At the end of that wave the charged count must be zero. The next wave
must read empty strings and refill the cache. An old proxy remains
invalid through reuse, and final trim releases the entire charge.
All nine cases passed [with exceptions](results/g16p/refusal_on.csv)
and [without exceptions](results/g16p/refusal_off.csv).

## 65,536 live owners on the corrected revision

[Default versus G15 and 960 B versus G14](results/g16p/repeat_summary.csv)
and [default and 256 B versus G14](results/g16p/slots/repeat_summary.csv).
Cold is the first population after index setup. Warm is the third.
The pair counts creation and destruction. Full includes writing and
checking an integer and a five-byte string. Each time column is an
independent median in ns per owner. Changes are medians of ratios
within matched process pairs. Negative means faster. Each row uses
24 pairs, 12 per exception setting. G14 uses its own default or the
same 256 B initial request for the two explicit limits.

| Baseline | Limit B | Phase | Ref ns | G16 ns | Change | Middle 50% | Wins |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| G15 | Default | Cold pair | 2,685.2 | 2,247.6 | −14.99% | −16.91% to −14.36% | 24/24 |
| G15 | Default | Warm pair | 377.5 | 207.1 | −46.92% | −49.69% to −41.85% | 24/24 |
| G15 | Default | Warm full | 523.6 | 334.1 | −37.62% | −40.22% to −35.62% | 24/24 |
| G14 | Default | Cold pair | 890.4 | 2,046.5 | +130.31% | +117.81% to +139.41% | 0/24 |
| G14 | Default | Warm pair | 198.0 | 201.5 | +3.22% | −6.28% to +7.30% | 10/24 |
| G14 | Default | Warm full | 272.4 | 321.7 | +20.29% | +14.08% to +26.57% | 2/24 |
| G14 | 256 | Cold pair | 219.3 | 174.1 | −21.53% | −24.16% to −18.37% | 24/24 |
| G14 | 256 | Warm pair | 131.6 | 102.9 | −19.73% | −26.89% to −11.53% | 24/24 |
| G14 | 256 | Warm full | 185.6 | 157.6 | −13.64% | −20.21% to −2.57% | 22/24 |
| G14 | 960 | Cold pair | 230.3 | 254.7 | +8.49% | +6.33% to +10.59% | 2/24 |
| G14 | 960 | Warm pair | 138.5 | 121.3 | −5.59% | −14.76% to −1.41% | 19/24 |
| G14 | 960 | Warm full | 200.2 | 185.2 | −2.35% | −8.97% to +4.43% | 15/24 |

### Default phases

| Baseline | Phase | Ref ns | G16 ns | Change | Wins |
| --- | ---: | ---: | ---: | ---: | ---: |
| G14 | Cold create | 818.1 | 1,944.7 | +137.08% | 0/24 |
| G14 | Cold destroy | 67.1 | 90.6 | +34.73% | 3/24 |
| G14 | Warm create | 133.7 | 112.4 | −14.32% | 23/24 |
| G14 | Warm destroy | 63.7 | 87.2 | +39.85% | 3/24 |
| G15 | Cold create | 2,516.3 | 2,151.7 | −13.22% | 24/24 |
| G15 | Cold destroy | 185.8 | 91.5 | −47.92% | 24/24 |
| G15 | Warm create | 195.5 | 113.5 | −42.21% | 24/24 |
| G15 | Warm destroy | 183.8 | 89.5 | −50.30% | 24/24 |

### Isolating the descriptor change

[Direct comparison](results/g16p/revisions_summary.csv) with the
previous G16 at 65,536, 24 pairs per row. The historical column names
`grouped_ns` and `range_ns` refer to the old and fixed headers here.
The 4,033 B limit crosses the first payload page by one byte.
The workload still uses only 72 B.

| Limit B | Phase | Before ns | Fixed ns | Change | Wins |
| --- | ---: | ---: | ---: | ---: | ---: |
| Default | Cold pair | 2,381.4 | 2,434.1 | +1.30% | 7/24 |
| Default | Warm pair | 216.2 | 215.1 | +0.52% | 11/24 |
| Default | Warm full | 345.7 | 342.0 | +0.14% | 12/24 |
| 960 | Cold pair | 257.6 | 263.1 | +0.44% | 12/24 |
| 960 | Warm pair | 126.7 | 133.8 | +5.89% | 10/24 |
| 960 | Warm full | 188.5 | 206.6 | +10.24% | 9/24 |
| 4033 | Cold pair | 1,355.5 | 1,370.5 | +0.10% | 11/24 |
| 4033 | Warm pair | 136.0 | 144.4 | +2.64% | 10/24 |
| 4033 | Warm full | 214.2 | 220.3 | +0.07% | 12/24 |

### Repeat of the direct before/after comparison

The [second run](results/g16p/repeat_fix/revisions_summary.csv) used
the same verified binaries in 24 new pairs per case, after the tail
study. The full warm cycle at a 960 B limit had cost 10.24% more in
the first run, with a middle 50% of −4.38% to +18.26%. The second
increase was 1.82%, with 11 wins. The default warm cycle increased
0.14% and 0.85%, with 12 wins in both cases. Its creation and
destruction sum increased 0.52% and 4.32%. At the 4,033 B limit the
warm pair increased 2.64% and 2.05%. The size of the increase varies.
Keep the fix for the reproducible accounting fault. The measurements leave a
possible small performance cost.

### Memory, retention and the spare limit

[Separate population run](results/g16p/mass_comparison.csv) with
12 timed processes per case and independent memory sampling. The
host array is prepared in advance. Enabled and resident refer to data
mappings. Private is the process increase after initial index setup.
With index adds setup. After trim includes the index and retained
control storage. All byte columns are in MiB except virtual address
space in GiB. The timing column is an independent median. Use the
paired runs above for change estimates.

| Build | Owners | Limit B | Warm pair ns | VA GiB | Enabled | Resident | Private | With index | After trim | Trim ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| G14 | 65,536 | Default | 237.4 | 0.500 | 512.00 | 256.00 | 517.59 | 581.72 | 583.44 | 39.25 |
| G15 | 65,536 | Default | 440.6 | 256.000 | 256.00 | 256.00 | 517.61 | 581.74 | 69.98 | 337.62 |
| G16 | 65,536 | Default | 249.4 | 256.000 | 256.00 | 256.00 | 517.74 | 517.74 | 5.29 | 167.84 |
| G14 | 65,536 | 256 | 147.1 | 0.062 | 64.00 | 64.00 | 68.72 | 132.84 | 133.03 | 1.13 |
| G15 | 65,536 | 256 | 387.8 | 256.000 | 256.00 | 256.00 | 517.61 | 581.73 | 69.97 | 326.87 |
| G16 | 65,536 | 256 | 120.9 | 0.031 | 32.00 | 32.00 | 36.67 | 36.67 | 5.16 | 7.15 |
| G14 | 65,536 | 960 | 212.4 | 0.062 | 64.00 | 64.00 | 68.72 | 132.85 | 133.04 | 1.82 |
| G15 | 65,536 | 960 | 516.9 | 256.000 | 256.00 | 256.00 | 517.61 | 581.73 | 69.97 | 406.89 |
| G16 | 65,536 | 960 | 232.2 | 0.062 | 64.00 | 64.00 | 68.73 | 68.73 | 5.16 | 15.02 |
| G14 | 131,072 | Default | 236.6 | 1.000 | 1,024.00 | 512.00 | 1,035.06 | 1,099.18 | 1,108.67 | 80.99 |
| G15 | 131,072 | Default | 4,230.4 | 512.000 | 512.00 | 512.00 | 1,035.09 | 1,099.22 | 75.66 | 342.52 |
| G16 | 131,072 | Default | 2,640.8 | 512.000 | 512.00 | 512.00 | 1,035.36 | 1,035.36 | 11.32 | 169.52 |

### Throughput of 65,536 warm defaults

[Throughput](results/g16p/mass_summary.csv) includes the writes
and checks. The p99 numbers measure time per owner averaged over
groups of 64. Individual call tails may differ.

| Build | Exceptions | Million owners/s | Create p99 ns | Destroy p99 ns |
| --- | ---: | ---: | ---: | ---: |
| G14 | off | 3.23 | 272.7 | 182.0 |
| G14 | on | 2.98 | 331.2 | 177.3 |
| G15 | off | 1.68 | 1,011.7 | 763.3 |
| G15 | on | 1.66 | 1,235.9 | 587.5 |
| G16 | off | 2.59 | 319.5 | 544.5 |
| G16 | on | 2.50 | 421.9 | 401.6 |

## Ordinary operations and growth

[Matched triples](results/g16p/summary.csv) across four layouts and
six orders, 24 triples per mode. Exceptions off / on. The time is
ns per operation or per whole batch for counted operations.

| Case | G15 ns | G16 ns | vs G15 | vs main |
| --- | ---: | ---: | ---: | ---: |
| `read` | 1.771 / 1.680 | 0.882 / 0.885 | −51.22% / −49.08% | −51.83% / −53.43% |
| `write` | 1.835 / 1.821 | 0.796 / 0.772 | −57.81% / −57.93% | −89.55% / −88.93% |
| `read_write` | 2.457 / 2.403 | 1.461 / 1.493 | −36.45% / −38.65% | −81.28% / −81.24% |
| `cached_read` | 0.433 / 0.461 | 0.457 / 0.426 | +5.44% / −2.88% | +1.95% / −5.48% |
| `cached_write` | 0.438 / 0.438 | 0.438 / 0.441 | +0.08% / +1.40% | +0.04% / −3.06% |
| `short` | 4.511 / 4.529 | 4.421 / 4.176 | +0.11% / −6.33% | −52.62% / −59.92% |
| `one_write` | 75.6 / 76.1 | 44.3 / 51.8 | −39.96% / −34.85% | −53.63% / −42.49% |
| `lifetime` | 40.7 / 41.4 | 38.9 / 42.1 | −2.17% / −1.20% | −22.66% / −20.05% |
| `hot_proxy` | 4.939 / 4.617 | 1.594 / 1.616 | −67.34% / −64.85% | −73.22% / −71.91% |
| `hot_edit` | 6.869 / 6.117 | 6.535 / 6.247 | −2.30% / +3.61% | −8.05% / −3.27% |
| `hot_str64` | 10.9 / 10.6 | 3.878 / 3.841 | −66.52% / −64.50% | −67.58% / −70.80% |
| `default16` | 504.6 / 538.0 | 428.5 / 407.1 | −15.04% / −27.95% | −36.87% / −34.01% |
| `default200` | 5,463.8 / 5,547.4 | 4,196.4 / 4,484.6 | −22.94% / −23.13% | −56.50% / −98.43% |
| `append16` | 627.2 / 583.4 | 526.2 / 436.4 | −16.81% / −22.74% | −49.54% / −98.69% |
| `vec2048` | 1,669.7 / 1,649.7 | 1,879.2 / 1,638.5 | +11.28% / −0.39% | −30.82% / −83.92% |
| `reserve2048` | 1,323.1 / 1,356.7 | 1,226.6 / 1,356.8 | −0.27% / −3.24% | −47.77% / −76.78% |
| `reuse64` | 61.0 / 59.3 | 63.2 / 56.5 | +2.11% / −1.02% | −22.37% / −66.05% |
| `reuse512` | 426.9 / 417.5 | 433.9 / 400.6 | +3.00% / −3.75% | −20.50% / −68.76% |
| `wire` | 2,423.0 / 2,614.8 | 2,397.4 / 2,475.4 | −3.33% / −9.93% | −14.78% / −90.08% |

### What reproduced at 24 ms

The [second common run](results/g16p/repeat_common/summary.csv)
uses the same 21 workloads for G15, the previous G16 and the corrected
G16, alternating all six orders at four placements. It doubled the
minimum time per group to 24 ms. Average host load in this series was
50.88%. The before/after owner repeat averaged 42.64%.

* With exceptions disabled, the first nonreserved 2,048-integer test
  was 11.28% slower than G15. The placement medians ranged from
  −14.55% to +51.69%. The longer run was 3.06% faster, with 13/24 wins
  and a range of −4.63% to +2.10%. The direct comparison with the
  previous G16 changed by −0.12%, with 12 wins. The larger initial
  loss did not reproduce.
* Reserved writes changed by +3.22% off and −9.54% on against G15 in
  the second run. Against the previous G16 they changed by −0.52% and
  −0.43%. The tests do not establish a general lead over G15 on
  reserved writes. Both 16 and 200 default records were consistently
  quicker than G15. In the second run the savings were 24.70–28.09%.
* Some small operations lost time in the first study. For instance,
  an off-mode cached proxy read rose from 0.433 to 0.457 ns against
  G15. The common-only repeat omits these cached proxy cases. It did
  include the on-mode edit scope, where the difference went from
  +3.61% to +0.07% against G15. The default root lookup and write
  gains must not be extrapolated to an already cached proxy.

### Interleaved fields

[32 process pairs](results/g16p/tail_long_summary.csv) per mode
and load over four placements. Each process measures 2,048 batches
of 1,024 appends and separately times the growth events. Cold samples
trim before the measured interval. Times are median p99 in µs and
the timer granularity is 0.1 µs. Values can tie after quantization.

| Exceptions | Pattern | G15 event | G16 event | Change | G15 batch | G16 batch | Change |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| off | even_cold | 1.80 | 1.75 | +0.00% | 46.60 | 48.25 | +0.36% |
| off | skew_cold | 1.80 | 1.80 | +0.00% | 43.80 | 41.35 | −5.23% |
| off | even_warm | 0.30 | 0.30 | +0.00% | 13.05 | 12.95 | +0.78% |
| off | skew_warm | 0.30 | 0.30 | +0.00% | 14.25 | 13.95 | −1.06% |
| on | even_cold | 1.70 | 1.70 | +0.00% | 49.95 | 50.75 | +3.45% |
| on | skew_cold | 1.80 | 1.80 | +0.00% | 44.10 | 42.65 | +6.01% |
| on | even_warm | 0.20 | 0.20 | +0.00% | 13.15 | 12.80 | −2.30% |
| on | skew_warm | 0.30 | 0.30 | +0.00% | 14.50 | 14.85 | +1.93% |

### Tail latency and timing conditions

In the corrected build, all eight **event** p99 comparisons had a
median paired change of zero at this resolution. Absolute event p99
medians were 1.70–1.80 µs cold and 0.20–0.30 µs warm. The **whole
batch** includes the rest of the lifecycle. With exceptions enabled,
the balanced cold batch still took 3.45% longer, with 15 wins out of 32,
and the skewed cold batch took 6.01% longer, with 13 wins. The largest
warm batch increase was 1.93%. These results give no basis for assuming
that fixed addresses remove all latency variation.

Timed processes were run serially on CPU 6 after completion of this
project's builds and tests. Other applications were active. The
[system load log](results/g16p/activity.csv) samples utilization over
all logical processors in approximately 10-second intervals. Some
intervals during CTest were near 100%. Among intervals entirely within
the two direct comparisons with G14 or G15, load varied between 30.52%
and 62.11%. It ranged from 43.51% to 62.79% in ordinary operation tests
and 30.83% to 72.68% in long tails. It does not measure contention on
CPU 6 alone. Timings across different series must not be divided by
each other. Use the paired comparisons in each series, and interpret
small differences with caution.

## Verification

Windows x64, i9-13900K, MSVC 19.44 Release C++20. This is the
[Stable growth design](G16.md) from G15 `562a88fa8` with G16's
[sparse address index](G16_INDEX.md), [shared reservations](G16_BATCH.md),
[bounded slices](G16_RANGES.md), [mixed-limit reuse](G16_MIXED.md),
[thread transfer](G16_HANDOFF.md), [proxy controls](G16_CONTROL.md)
and [access optimizations](G16_INLINE.md). The [usage guide](../../docs/USER_GUIDE.md#35-choosing-an-access-method)
continues to apply. The first allocation and the retirements of spare
batch descriptors are the only library changes since `fd6996c88`.

* The complete Release run passed 346/346 CTest cases. Additional
  tests included the amalgamated header, Clang-cl with exceptions
  enabled and disabled, no thread caches, ASan and hardening checks.
  The dedicated owner executable reported ten groups passed and
  completed the late global destructor. The [test](../../tests/test_owner_identity.cpp)
  also ran with caching disabled, where the new group skips its
  cache-specific checks.
* Under both exception settings the ASan mixed test ran 100,000
  operations including 4,498 rollbacks, 4,617 refused operations and
  298 reloads. Stress ran 80,000 operations with 8,907 undos and
  1,056 synchronizations. Another 50,000 mixed replacements per mode,
  624,240 six-thread operations per mode, 54 handoff waves per mode
  and [80 control inventories](results/g16p/retention.csv) passed.
* [18 growth traces](results/g16p/growth.csv) agree with G15.
  The [48 pressure cases per Stable revision](results/g16p/pressure.csv)
  and [18 page boundaries](results/g16p/range_pages.csv) match
  `fd6996c88` byte for byte. At 48 KiB and nine interleaved fields,
  balanced growth completed 1,038 writes and a single 80% hotspot
  completed 1,322. The container moves and copied bytes were 55 and
  39,246 B for balanced growth, 52 and 21,762 B for skewed growth.
  The two cases each had five logical increases, four increases to
  the accessible prefix, zero whole moves, zero whole copy bytes
  and zero implicit layouts.
* The descriptor regression forced a C++ allocation callback and
  the ASan refusal test injected a null descriptor. Neither test
  exhausted the real process heap. No non-Windows allocator, TSan,
  ARM64, 32-bit, C++26 or privileged locked-page run was performed.

## Reproduction

The [previous measurement guide](G16_INLINE.md#reproduction-and-screening-safeguards)
describes the machine, compilation, order and interpretation of the
four link placements. Use fresh build directories in an x64 MSVC
developer shell. Set `$main`, `$g14`, `$g15`, `$prior` and `$candidate`
to separate source roots at `a1a4bd1eb`, `b47043cb6`, `562a88fa8`,
`fd6996c88` and `64095589f`, respectively. Run the following from the
worktree with these benchmark scripts. The historical `g9` and `next`
image tags in `review_stable.py` refer to G15 and G16 for this run.

```powershell
$b = "bench/varlen"
python -B "$b/batch_failure.py" refusal
python -B "$b/density.py" old_mass --prepare $g14 $g15 $prior
python -B "$b/density.py" mass --prepare $g14 $g15 $candidate
python -B "$b/review_g14.py" images --g16 --prepare $main $g15 $candidate
python -B "$b/review_stable.py" fixed --prepare $g15 $candidate
python -B "$b/pressure.py" --g16 pressure $main $g15 $candidate
```

Once the build and correctness tests have ended, run each timed
command separately. Use the same machine, CPU and power settings.

```powershell
python -B "$b/repeat_density.py" mass slots --slots
python -B "$b/repeat_density.py" mass repeated
python -B "$b/compare_ranges.py" old_mass mass revisions
python -B "$b/stride.py" stride
python -B "$b/first.py" --g16 first $g14 $g15 $candidate
python -B "$b/density.py" mass --measure owners
python -B "$b/review_g14.py" images --g16 --measure hot --ms 12
python -B "$b/review_stable.py" fixed --out short_tails --rounds 24
python -B "$b/review_g14.py" hot --g16 --replay replay
python -B "$b/measure_tails.py" fixed tails --batches 2048
python -B "$b/compare_ranges.py" old_mass mass repeat_fix
```

The [independent common-operation repeat](results/g16p/repeat_common/summary.csv)
uses the same `common` executables and the 24 ms setting. The three
inputs in order are G15, prior G16 and corrected G16. Each executable
is checked against its source build manifest. To generate matching
builds from scratch, run this from `bench/varlen` with three source
paths in that order. Finish compiling before starting the timed step.

```python
from pathlib import Path
import review_g14 as bench

bench.SLOTS = ("g15", "prior", "g16")
bench.CASES = {"common": 21}
bench.GROUPS = {"default": bench.SLOTS}
build = Path("repeat_images").resolve()
bench.prepare(build, [Path(p) for p in (g15, prior, candidate)])
bench.run_timed(build, Path("repeat_common"), 6, 24)
```

Check the archived measurements independently. The [batch checker](check_batches.py)
checks the process order, cycle counts, time arithmetic and paired
summaries, including an independent reconstruction of the comparisons
with both baselines. The [range checker](check_ranges.py) also validates
168 candidate memory snapshots.

```powershell
python -B "$b/check_batches.py" "$b/results/g16p"
python -B "$b/check_ranges.py" "$b/results/g16p"
```
