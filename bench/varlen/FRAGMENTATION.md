# Interleaved growth on stable storage

Use the existing `stable(maximum)` constructor. The root proxy, container
representations, VM reservation, page policy and cache budgets stay the
same. A successful field write never implicitly packs the image. If
lengths are known, reserving each field before filling it is cheaper.

```cpp
auto b = XBuffer<Row>::create(256, stable(64 * 1024));
auto a = b.root().a();
auto c = b.root().c();
if (!a.append(fragment) || !c.append(fragment)) {
    // Each earlier successful write still stands. Check b.error().
}
```

Use `transact` with proxies for an atomic group. References and views of
the mutated container must follow the [stable lifetime rules](STABLE.md).
An address can stay the same through an array lifetime change. Reacquire
views of mutated strings. A refusal leaves the caller in control of an
explicit `relayout()`. A successful relayout that installs an image
invalidates all plain handles.

## Where the space went

On the G7 row (64 KiB, four strings, 64 characters per append), G5
stopped after 259 appends. Its last 8,096 bytes could not satisfy an
8,200-byte replacement. The free directory contained 28,560 bytes,
but the largest single entry was 4,104 bytes. Many entries described
consecutive retired blocks. Separate issues were the allocator's lack of
coalescing, an in-place path limited to the tail, and preflight requiring
tail room even for a viable single hole.

## Policy in this branch

* Retirement combines touching free blocks. Check only the heads of the
  largest 32 size classes, once each. Never link through a live block or
  reuse a quarantined block. A missed merge leaves independent holes.
  The directory itself is a barrier. No per-field metadata or host index
  is added. Taking a neighbouring head clears its link, debits the old
  amount, then credits the merged block once. Save and touch the links,
  the retired bytes and the directory with the existing allocator hooks.
* First try to grow a block at the tail, in unused alignment bytes or
  into an adjacent free head on the right. An extension takes the prefix
  via the existing split operation. Replacement still uses the smallest
  suitable size class before bumping the tail. The single-block preflight
  for strings and eligible vectors accounts for both paths. The 32-head
  limit applies to adjacency. If all those classes are empty, skip empty
  entries to find the largest occupied size for replacement, just as
  allocation skips empty classes. Compound operations remain conservative.
* For automatic string growth, estimate occupied bytes as `used_end -
  free_bytes`. This includes the root, the free directory and spare
  capacities. Below one quarter of the limit, a blocked heap string of
  at most 512 block bytes can skip one doubling step, bounded by 1/256 of
  the maximum, using already committed space. A feasible adjacent doubling
  is retained. This trades some early slack for fewer small relocations.
  The logical room available after a VM growth can differ between a cold
  owner and a pool hit. Even identical field values can therefore end up
  with different capacities and payload extents.
* Under pressure, prefer viable adjacent space. For a blocked string
  smaller than 1/32 of the limit, allow a smaller replacement that fits
  a hole to preserve the tail. Above half occupancy, scale the old block
  by `limit / occupied`, rounded down to eight-byte blocks. Always request
  at least the actual new length and terminator. These thresholds are
  heuristics. No capacity estimate can guarantee the next request fits.
  Explicit `reserve` requests are never reduced.
* Growth planning does not consume a hole. A proxy can still refuse a
  write before mutation. VM preparation of a tail extension has priority
  even when a hole would hold the replacement. VM failure cannot silently
  trigger relocation. Neither policy changes automatic compaction on
  non-stable owners.

[G9 string write throughput](THROUGHPUT.md) explains and addresses the
G8 short-append and record-building regressions while retaining this
allocation policy.

## Measurements

The [grouped results](results/fragmentation.csv) and
[selected individual cases](results/fragmentation_cases.csv) compare
G5 `3b3119b03` and G8 `d65a21ca` on local x64 Windows with MSVC
19.44.35230, C++20 Release. The initial sweep contains 384 cases and
the extension 1,098. Both informed the final iteration. They are
diagnostic workloads, with no claim about production traffic.

| Multiple fields only, 1,430 cases | G5 off | G8 off | G5 on | G8 on |
| --- | ---: | ---: | ---: | ---: |
| Mean useful bytes / limit at first refusal | 38.62% | 69.03% | 39.04% | 69.03% |
| Local moves on the common prefix | 66,648 | 48,112 | 66,790 | 48,216 |
| Old bytes copied on that prefix | 48,294,741 | 42,206,524 | 48,667,992 | 42,500,512 |
| Sum of used ends on that prefix | 141,934,976 | 82,818,672 | 141,935,736 | 82,847,192 |

For the no-exception build, 1,356 multiple-field cases went further,
73 tied and one stopped earlier. With exceptions the counts were
1,348, 81 and one. G8 had byte-identical traces across the two modes.
The 52 single-field controls are included only in the combined totals.
A move counts a changed address of previously populated data. Only
append and vector growth copy a previous live prefix. Replacing a string
with `assign` always writes its input and contributes zero old bytes.
Used end is a payload extent, distinct from committed or resident memory.

For the G7 row the first 259 writes now consume 38,928 bytes of extent
instead of 57,440. Local moves fall from 27 to 21 and old bytes copied
from 28,416 to 24,832. The first refusal comes after 817 writes, with
52,288 character bytes. All 612 benchmark writes finish with no full
reorganization, 26 local moves and 61,696 old bytes copied.

One counterexample remains. In 48 KiB with nine strings, 31-byte appends
and four out of five appends targeting one string, G5 completed 1,280
writes and G8 completed 1,076. At refusal the tail is exhausted and
13,472 free bytes include no hole larger than 8,832 bytes. The hot
string already exceeds 26 KiB. Reserving just 31,744 characters for that
field before writing permits 1,288 writes. The planned case is separate
from the automatic results. No growth rule can use disjoint holes as a
contiguous string while preserving all unrelated addresses.

## Buffer counters

In `stable.cpp` with 4,096 interleaved appends, the third pass on a warm
thread cache changed as follows. The count build is separate from timing.
Neither build moved the whole buffer. The independent 8,192-record case
kept 18 logical growths, 11 local moves and 131,008 old bytes copied.

| Four strings, warm cache | G5 | G8 |
| --- | ---: | ---: |
| Logical growths | 16 | 13 |
| VM page enable operations | 0 | 0 |
| Local moves | 40 | 29 |
| Old bytes copied | 261,888 | 217,536 |
| Used end | 524,504 | 395,400 |
| Accessible bytes including host header | 786,432 | 524,288 |

On a cold mapping the same appends needed 9 and 8 page enables respectively.
G8 used 327,288 payload bytes and copied 252,352 old bytes on that pass.
The page counts measure enabled VM ranges. OS resident-set size was
not sampled.

## Latency and tradeoffs

The [timing CSV](results/fragmentation_timings.csv) reports G5 and G8
medians and the median paired change. Negative percentages mean lower
elapsed time. Timing used one logical CPU (6), serial alternating builds
and the same workload, batch size and checksum.

| Case | Exceptions off | Exceptions on |
| --- | ---: | ---: |
| G7 complete, 612 appends | 141.34 to 15.99 µs (−88.69%) | 317.88 to 15.47 µs (−95.16%) |
| G7 short, 128 appends | 3.29 to 3.49 µs (+5.93%) | 3.25 to 3.43 µs (+5.01%) |
| G5 four fields, 4,096 appends | 28.95 to 26.95 µs (−7.49%) | 28.70 to 26.95 µs (−6.13%) |
| G5 8,192 records | 205.00 to 216.80 µs (+5.75%) | 212.35 to 225.05 µs (+6.08%) |

The pressure win includes the cost G5 pays for 77 explicit recoveries.
The short run and the record-building case still regress. A sensitivity
check relinked identical objects at four code placements, five pairs per
placement. [Placement results](results/fragmentation_placement.csv) show
a 3–5% short-run cost and about 6% for records. The exception-enabled
2,048-integer growth case changed from +7.60% in the primary run to
−1.43% across placements, so its timing is sensitive to code placement.

In an extra no-exception diagnostic, runtime switches in the same test
binary disabled coalescing and extension into adjacent holes, separately
and together. The 8,192-record medians stayed within 216.55–216.85 µs
across all four settings. Disabling both operations did not recover the
earlier record throughput. Its exact cause remains open. Reassess that
tradeoff for record-heavy workloads before deployment.

## Reproduce

In an x64 MSVC developer shell, use Python 3.10 or newer. Set `$g5` and
`$g8` to the absolute header directories for each build. Create a fresh
directory outside the source tree for objects, executables and CSVs.
Obtain the G5 headers with `git archive --format=tar --output=g5.tar
3b3119b03 -- "xbuffer*.hpp"` and extract into a separate include
directory. Use the same G8 benchmark source for both.

```powershell
$flags = '/nologo','/std:c++20','/utf-8','/Zc:preprocessor','/permissive-','/bigobj','/O2','/MT','/DNDEBUG'
$mode = '/EHs-c-','/D_HAS_EXCEPTIONS=0','/DXBUFFER_NO_EXCEPTIONS=1'
foreach ($tag in 'g5','g8') {
    $inc = if ($tag -eq 'g5') { $g5 } else { $g8 }
    cl @flags @mode "/I$inc" "/Fe:$tag.exe" "/Fo:$tag.obj" "$g8/bench/varlen/fragmentation.cpp"
    if ($LASTEXITCODE) { throw 'compile failed' }
    foreach ($case in 'initial','extra','planned') {
        $options = if ($case -eq 'initial') { @() } else { @($case) }
        & ".\$tag.exe" @options | Set-Content -Encoding ascii "$tag-$case.csv"
        if ($LASTEXITCODE) { throw 'probe failed' }
    }
}
foreach ($case in 'initial','extra') {
    python "$g8/bench/varlen/compare_fragmentation.py" "g5-$case.csv" "g8-$case.csv" "paired-$case"
}
```

Repeat in a new directory with `$mode = '/EHsc'`. The trace uses 256
initial bytes. G7's timing case starts with 65,536 committed logical
bytes. Both produce the same refusal count on the four-string row.

For timings, extract `bench/growth_eval/workload.cpp` and `escape.cpp`
from G7 `3ade0336e`. Compile the latter into a separate object with
the same exception switch. Build the workload as above with
`/DEVAL_STABLE` and link that object for each variant. Run
`python compare.py g5.exe g8.exe paired --cpu 6 --pairs 20 --ms 25`
using the script in this directory. The paired runner verifies exception
mode, iteration batch and checksum. G5 retries with explicit compaction
when necessary for the complete case. Both versions must finish the
same 612 writes. Use [stable.cpp](stable.cpp) and
[run_stable.py](run_stable.py) for separate allocator counts and latency.
