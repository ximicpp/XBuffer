# Fixed base review after G9

This compares G9 `65f3dcd7a` with `36433ce9b` on Windows x64.
`f1ff5c498` changes the tail decision, vector planning and stale errors.
The second commit fixes staging when a record must copy its nested data.
Stable remains opt-in, with the same checked proxies and wire format.

## Lost contents at the limit

The highest-impact failure involved `resize` of records that cannot be
relocated by rebasing the heads. A 4,096-byte owner already uses 176
bytes. A record holds a string of 100 characters, requiring a second
104-byte block while copying the prefix. The old string must stay alive
until the new array is ready. Before the repair a failed nested copy
could finish its constructor in soft-failure mode and the outer loop
could still publish the new array. Even a returned failure could leave
the first string empty. Crediting the exact array size alone exposed
additional failures that conservative padding had previously masked.

The planner now counts the staged prefix, rounding actual owned blocks
and excluding spare capacity and inline strings. Copying a plain vector
into an empty head needs one array whether it is constructed directly or
assigned after default construction. The fallback checks soft failure
before publication. In the exception-enabled path, an edit can bypass
proxy preflight. For the ordinary supported alignment and construction
case it checks impossible growth before staging, even giving credit for
the entire free list. This last test cannot guarantee that fragmented
free space is usable.

| Elements | Array bytes | With copied data | Result in both modes |
| ---: | ---: | ---: | --- |
| 318 | 3,816 | 3,920 | Fits exactly |
| 319 | 3,832 | 3,936 | Rejected, original image intact |
| 322 | 3,864 | 3,968 | Rejected, original image intact |

[Tests](../../tests/test_proxy_limit.cpp) exercise both `edit` and proxy
access, a second shape with a nested vector of 25 integers, recovery and
verified save. Exact-fit credit is intentionally limited. Complicated
nested copies, custom constructors, over-alignment and combinations of
holes can still encounter conservative refusal. Use a proxy transaction
for atomicity across multiple writes.

Eight scalar batch cases at the 4 KiB maximum had been refused with
exceptions disabled. Single allocations now distinguish possible
in-place extension from a staged replacement. The latter cannot spend
the old extent before the copy. All eight now fit, including a 1,004-int
reservation and an aliased range. A cached head miss on reset or reload
now records the surviving owner's stale error on the affected vector
and map writes. The plain version check remains necessary. See the
[existing lifetime rules](STABLE.md) for explicit compaction, rollback,
reset and pool reuse. A path may resolve to another element after a
structural edit. Never infer object lifetime from base equality.

## Why 1,076 writes stopped early

In the [G8 counterexample](FRAGMENTATION.md), one of nine strings gets
four of every five 31-byte appends. In 48 KiB, G5 reached 1,280 and
G9 stopped at 1,076 on a warm mapping. At that point 13,472 free bytes
were spread over holes no larger than 8,832 bytes. The old hot string
had to remain readable during a local move. There was no tail space.

A cold trace illustrates the sequence. Write 322 doubles the tail from
7,936 to 15,872 characters. A secondary field claims the tail on write
336. At write 642 the hot string moves to a new block consuming the rest
of the tail. The solution uses the earlier opportunity to grow in place.
It skips one doubling only for a fragmented tail in the first quarter
of the arena, when other live allocations occupy at least a quarter of
the old block. The remaining tail would be too small for an extension
by one old block followed by a fresh four-block replacement. The old
block is capped at 128 KiB, limiting extra speculation beyond doubling
to one 256 KiB batch. The room check protects an already approved
ordinary allocation. No per-field counter, owner scan or automatic
relayout is added to a write with spare capacity.

Growing every dominant tail aggressively raised the original mean but
lost capacity on 74 of 1,430 cases, up to 61.4%. A weaker space guard
still lost 11. A quarter-extent guard alone lost two cases on the
extended grid. Both grids informed the final condition. The third grid
was chosen after freezing the revision. No finite grid proves monotonic
improvement. Planning the hot field explicitly still reached 1,288 on
both revisions.

| 48 KiB shape | G9 | Revised |
| --- | ---: | ---: |
| Hot, cold mapping, writes before refusal | 1,064 | 1,322 |
| Hot, warm mapping, writes before refusal | 1,076 | 1,282 |
| Even, cold / warm | 1,038 / 1,150 | 1,038 / 1,150 |
| Warm, hot, local moves at 1,076 | 42 | 43 |
| Warm, hot, old bytes copied at 1,076 | 29,667 | 13,268 |
| Cold, hot, open bytes including header at 400 | 32,768 | 36,864 |
| Cold, hot, open bytes including header at 1,024 | 53,248 | 53,248 |

The [4,722 multi-field cases](results/review/grid.csv) gained capacity
in 33 cases and tied in the others. Mean live bytes at refusal rose
from 71.676% to 71.770% of each limit. On equal prefixes, moves rose by
61 and copied bytes fell by 469,399. These aggregates weight every case
once for utilization and sum the actual event counts for traffic.
The [per-case differences](results/review/different.csv) and
[fixed prefixes](results/review/skew.csv) distinguish them. Round robin
and jitter did not require a change. The largest benefits were skewed.

## Mapping and failure checks

The [instrumented passes](results/review/events.csv) agree between
versions. With 8,192 records and a 4 MiB span, the three passes grew the
logical extent 9, 12 and 18 times, enabled pages 9, 4 and 0 times
(including cold acquisition), and moved 11 local runs totalling 131,008
bytes per pass. There were zero whole moves and no layout changes.
The VM peak was 786,432 open bytes including the header. Reuse takes
smaller steps while zeroing previously written storage.

The distinction between reserved, committed and touched pages follows
[VirtualAlloc](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc).
The [release API](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualfree)
also separates decommit from releasing the reservation. These measurements
do not give resident set size. An external allocator's
[in-place extension with optional extra capacity](https://jemalloc.net/jemalloc.3.html#xallocx)
is a useful comparison. It cannot guarantee the address of the entire
owner through arbitrary future growth. The VM reservation keeps that
contract. The existing page batching and bounded pool stay unchanged.

Injecting page enable and preparation failure at write 322, with the
source aliased to the hot string, preserved the image, base, epoch and
logical size. Enable failure kept 16,320 accessible payload bytes.
Preparation failure or transaction abort could leave 36,800 accessible.
A retry succeeded with capacity 31,775 in both modes. The ASan differential
runs per mode covered 81,920 mixed operations with both local and shared
pools, plus 80,000 steps across 33 to 257 fields with 8,907 rollbacks
and 1,056 verified syncs. The latter compared touched-only and full delta
output and preserved unrelated views. Scrubbing and disabled thread
caches also passed the mixed model.

## What the timings show

On the same Windows x64 MSVC 19.44 machine, 16 paired rounds on logical
CPU 6 used four placements per binary. [Times in nanoseconds and
per-placement changes](results/review/timing.csv) use the median of
within-round percentages. A positive number means a longer time.

| Per batch unless marked | G9 off | Revised off | Paired off | G9 on | Revised on | Paired on |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 8,192 records, µs | 165.85 | 167.05 | +0.57% | 166.70 | 166.75 | −0.24% |
| 4,096 interleaved, µs | 25.85 | 25.60 | −1.16% | 25.60 | 25.55 | −0.20% |
| Even cold, 1,024 appends, µs | 21.05 | 21.20 | +1.43% | 21.00 | 21.00 | −0.70% |
| Even warm, µs | 6.85 | 6.95 | +1.46% | 6.85 | 6.90 | +1.45% |
| Skew cold, µs | 22.40 | 21.50 | −2.45% | 22.15 | 21.40 | −3.18% |
| Skew warm, µs | 7.80 | 7.95 | +5.30% | 7.85 | 8.00 | +1.31% |
| Skew cold, p99 per growth, µs | 4.70 | 6.50 | +37.90% | 4.65 | 6.55 | +40.44% |
| Skew warm, p99 per growth, µs | 0.40 | 0.30 | −25% | 0.40 | 0.30 | −25% |

Cold growth moved the longest operation from step 642 to step 322. In a
separate off-mode instrumented run of 301 fresh buffers, the new step 322
took a median 6.9 µs. The Windows page enable took 0.3 µs and the
self-move in `rebuild_dynamic_array<char>` took 6.4 µs. G9 at step 322
spent 0.3 and 2.2 µs respectively. The local-copy counters measure old
bytes copied **to a different extent**. They cannot count traffic inside
a library self-move or page faults. The C++20 implementation uses
[memmove's implicit object creation](https://eel.is/c++draft/cstring.syn)
over the new capacity while preserving the live prefix. Removing it on
the strength of equal addresses would require a separate lifetime proof.

For strict cold latency budgets use a planned reservation before the
timed update, or keep G9 if its earlier refusal is acceptable. A warm
skew batch had a small but placement-sensitive cost. The full cold skew
batch p99 changed from 46.8 to 43.2 µs off and 43.3 to 37.8 µs on.
The highest individual growth quantile and whole-batch quantile answer
different questions. No claim of uniform speedup follows from these data.

On the separate 20-pair matched driver the 128-append change was +0.09%
off and +0.07% on versus G9. The same comparison against G5 was −12.34%
and −11.72%, winning all pairs in both modes. All 346 CTest cases passed
on the final isolated C++20 snapshot. The suite inventory separately
excludes the C++26-only tests. Single-header MSVC, clang-cl, ASan,
scrubbing and slot-disabled proxy limit checks also passed. These
results do not cover a production trace or another operating system.

## Reproduction

Use Python 3.10+ in an x64 MSVC developer shell with two directories
of headers from the indicated commits. Always use fresh output paths.

```powershell
python bench/varlen/review_stable.py layout --prepare $g9 $revision
python bench/varlen/review_stable.py layout --out formal --cpu 6 --rounds 16
```

The first step checks instrumented counts and four linker placements
per workload, revision and exception setting. The second verifies
executable hashes and alternates order on one logical CPU. The steady
workloads use 101 batch samples per process. The skew test runs 151
complete 1,024-write batches and then a separate pass sampling only
writes that grow a field. A cold pass discards the cache outside the
timer. Warm passes start after three full batches. The reported p99 is
the median of within-process p99 values. Timing one growth operation
includes clock cost. Read the per-placement columns before interpreting
small changes.

For capacity, compile [fragmentation.cpp](fragmentation.cpp) against
both snapshots as in [G8](FRAGMENTATION.md). Run without arguments,
then in fresh processes with `extra`, `skew`, `audit` and `planned`.
Compare each pair with [compare_fragmentation.py](compare_fragmentation.py).
The original multi-field subset excludes the 52 single-field controls.
The planned case is reported separately.
