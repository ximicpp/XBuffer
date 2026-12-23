# Variable-length field growth

[G21 hot root proxies and nested writes](G21.md) covers the complete
program, controlled link layouts, cold and warm owners, and the
[Windows reproduction driver](run_g21.py).

[G16 small-owner results](G16_MEDIUM.md) compares cold activation,
retained populations, cache saturation and the final string append paths.
[The preceding study](G16_APPEND.md) covers aliasing, control pool
alternatives and separating proxy checks from growth.

[G16 function placement](G16_PLACEMENT.md) isolates the exception-enabled
regression above the spare budget and tests the revised acquisition path.

[G16 cross-thread reuse](G16_HANDOFF.md) covers creation and destruction
on separate workers, VM activation, the shared idle budget and local costs.

[G16 thread-cache transfers](G16_HOT.md) covers the shared-pool guard,
paired mixed-limit results and the remaining default destruction cost.

[G16 address reuse](G16_INDEX.md) covers the current Win64 allocator,
long-lived memory growth after trim and a cross-boundary counterexample.

[G16 cache recovery](G16_AFTER_PEAK.md) measures how a smaller working
set releases budget for other threads after a large burst.

[G16 return path](G16_RETURN.md) covers the preceding implementation, the
MSVC destruction fix, measured limits and the remaining gap to old slots.

[G16 mixed limits](G16_MIXED.md) measures interleaved owner populations,
Windows sparse mapping controls and the default destruction regression.

[G16 cache layout](G16_CACHE.md) covers the preceding Windows implementation,
matched comparisons with the earlier builds and remaining default costs.

[G16 fixed ranges](G16_RANGES.md) covers the preceding Windows implementation,
including independent growth past one page and process startup.

[G16 grouped reservations](G16_BATCH.md) compares the revised default
and subpage limits down to 192 bytes. It includes OS allocation counts
and the address-space cost of sparse survivors.

[G16 many live owners](G16.md) isolates Windows page costs, index
initialization, thread-cache saturation and scattered release. Compare
the default mapping and known small limits separately.

[G15 default Stable storage](G15.md) compares the public defaults and the
same explicitly bounded Stable policy. It includes large batches of small
owners, memory after release, explicit increases and native access scopes.

This benchmark measures the cost of creating and filling one buffer with proxy writes.
It also covers repeated edits, verified save/load and publishing deltas. It requires
the C++20 field-list API. The two executables must use the same benchmark source,
compiler, flags and exception mode.

See [growth across the slot boundary](VM_GROWTH.md) for larger buffers, mixed
note lengths and writes after in-place reload. That study uses a separate
translation unit to keep these original timings comparable.

[Writing near a hard limit](FIT.md) covers optional string writes, interleaved
growth, capacity utilization and the cost of rebuilding the live image.

[Stable VM growth](STABLE.md) separates logical growth, page activation,
owner moves, local copies and reuse under several idle memory budgets.

[G9 string write throughput](THROUGHPUT.md) explains and addresses the
G8 short-append and record-building regressions while retaining this
allocation policy.

[The stable review](REVIEW_STABLE.md) revisits the nine-field skew case,
staged copies, error reporting and the cost of local growth.

[G10 cold growth](G10.md) isolates first-touch costs, the character
array lifetime change and the effect of deferred work on ordinary appends.

[G11 reserved integer writes](G11.md) examines MSVC code placement,
reuse of the checked vector header and regression tests for cold and warm growth.

[G12 code placement](G12.md) compares the default slot and fixed-base
write loops across layouts and investigates a concurrent Windows reservation failure.

[G13 push and refill](G13.md) tests the cost of returning a refreshed
proxy cache, including a 64-element refill after clear. It compares
G11, G12 and G13 across the same four placements and both exception modes.

[G14 ordinary operations](G14.md) compares the common API against main,
checks slot and fixed-address writes separately and measures the cost
of fragmentation at the first allocation refusal.

## Follow-up on reserved scalar pushes

The [three-way comparison](results/push.csv) uses the original `varlen.cpp`, the
same Windows x64 host and compiler below, and three header sets. Each round runs
the baseline (`6eb74d8d4`), previous version (`93d89b1e9`) and fix (`fa8bf78ef`).
Each of the six orders occurs twice. The times are per-buffer medians from 12
processes per build, with at least 25 ms per case. Changes use the paired times
within each round, so they can differ from ratios of column medians.

| Case | Exceptions | Baseline (ns) | Previous (ns) | Fixed (ns) | Fixed vs. baseline | Fixed vs. previous |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Reserve and push 2048 integers | off | 1482 | 1736 | 1236 | -16.66% | -28.55% |
| Reserve and push 2048 integers | on | 1762 | 1796 | 1406 | -21.48% | -20.00% |
| Push 2048 integers without reserve | off | 1659 | 1749 | 1492 | -9.95% | -14.10% |
| Default size, 200 nested records | off | 7333 | 5882 | 5930 | -19.48% | +1.03% |
| Reserve 200 elements, fill 200 records | off | 7252 | 4365 | 4325 | -40.06% | +0.57% |
| 32 successively longer assignments | off | 1248 | 1086 | 1071 | -14.01% | -1.48% |

The original regression was sensitive to code placement. The two original
no-exception builds had identical instructions on the in-capacity path, but the
loop moved by 16 bytes relative to a 64-byte boundary. MSVC tested the cached
pointer for null even after a successful version comparison. This extra test
was present in **both** builds. Returning the version match separately from the
address removes a test and a conditional jump. The ordinary path takes 18
instructions including loop control, down from 20. No padding or special
linker options are needed in the library.

For a [layout control](results/push_layout.csv), relink each no-exception
object file with a separate unused function ahead of it. Check the disassembled
loop entry modulo 64 and its hot instruction bytes after linking. Compare all
three revisions at each matching offset, six rounds per offset (each order
once), 12 ms per case. The table gives median paired changes for `reserve2048`.

| Loop offset | Previous vs. baseline | Fixed vs. baseline | Fixed vs. previous |
| ---: | ---: | ---: | ---: |
| 0 | -1.89% | -14.46% | -9.89% |
| 16 | +9.59% | -9.08% | -16.97% |
| 32 | +0.43% | -4.49% | -6.81% |
| 48 | +6.04% | -6.27% | -10.45% |

Pooling the 24 matched comparisons, the previous version was 0.88% slower
than baseline. The fix was 8.65% faster by median paired change. Layout still
matters. The ordinary build's 28.55% reduction relative to the previous build
includes the change in placement. Relinking shifts other code as well.

The fixed-path cache gets a nonzero live version only when it has an address.
Writes check it against the control block's plain version, so a move or a hook
still forces the slow path. A nested vector can disappear without a move, so it
still resolves its path. Keep the size check and the cheap reload when another
proxy writes. Sending every size mismatch through full proxy resolution makes
alternating writers much slower.

To separate setup from the loop, build [integers.cpp](integers.cpp) with the
same commands below in a new directory, substituting that filename for
`varlen.cpp`. The original benchmark stays in a separate translation unit so
the diagnostic code cannot change its layout. `reserve_only` includes buffer
creation and destruction. `reuse64`, `reuse512` and `reuse2048` clear and refill
the same reserved vector, checking that the epoch and used extent remain
constant. `alternate` checks the cost of two proxies taking turns.

In the [isolated cases](results/integers.csv) without exceptions, creation,
reserve and destruction took 152, 156 and 154 ns respectively. This small
difference cannot account for the 254 ns gap between the first two builds
in the combined case. Reusing the same reserved vector for 2048 pushes was
4.36% faster than baseline. Alternating writers were 4.00% faster without
exceptions and 2.31% slower with exceptions. These tests have their own
code layout, so their times cannot be added to predict the combined case.

## Original Windows x64 results

MSVC 19.44.35230 on a Core i9-13900K, logical CPU 6. The baseline is `6eb74d8d4`
and the implementation is `c1707c297`. Each column compares 12 alternating process
pairs at 25 ms per case. The table reports the median paired change in time. See
[exceptions on](results/on.csv) and [exceptions off](results/off.csv) for all 23 cases,
including quartiles and the number of faster pairs.

| Workload | Exceptions on | Exceptions off |
| --- | ---: | ---: |
| Default size, 200 nested records | -18.94% | -19.84% |
| 256 B initial size, 200 nested records | -20.33% | -21.09% |
| Default size, reserve 200 elements, fill 200 records | -38.88% | -39.84% |
| 32 KiB initial size, 200 nested records | +0.01% | +0.58% |
| 32 successively longer string assignments | -11.01% | -13.69% |
| 16 string appends | +0.25% | -2.43% |
| One 12,000-byte assignment | +1.16% | -0.66% |
| Verified round trip | -11.60% | -12.23% |
| 2048 scalar pushes after reserve | -0.55% | +16.38% |

With the default size, time fell from 7.06 to 5.71 microseconds with exceptions
and from 7.13 to 5.72 without them. All 12 pairs improved in both modes. The
200-record trace made 5 logical grows instead of 112. Both versions moved twice,
used 19,968 bytes and reserved 32,768 bytes. Logical size rose from 19,984 to
21,400 bytes. With 256 bytes initially the count fell from 140 grows to 12,
with five moves on each side. The benefit comes mainly from avoiding repeated
growth checks and calls to expose small regions. The roomier control already has
space for the entire payload.

The scalar reserve result is layout-sensitive on this host. The original
no-exception binaries placed the push loop at offsets 48 and 32 modulo 64.
Relinking the same two object files with padding before the code put the loop
at matched offsets 0, 16, 32 and 48. The 44-byte fast path and 20-byte loop
tail were identical. In [eight pairs at each offset](results/layout.csv), 12 ms
per case, the reserve result ranged from -4.04% to +4.62%. The default nested
case stayed between -20.23% and -19.43%. Relinking also shifts other code, so
these checks do not isolate every cause of the original regression.

## Reproduce on Windows

Run from the repository root in x64 Developer PowerShell with MSVC 19.44 and Python 3.
The baseline commit `6eb74d8d4` is `feature/txn-update` at `b12bf9723` with the internal
`near` identifier renamed for the Windows SDK. The name change is shared by both sides.
Use an empty output directory for each run.

```powershell
$out = New-Item -ItemType Directory -Path "varlen-results"
$base = New-Item -ItemType Directory -Path "$out/base"
git archive --format=tar --output="$out/base.tar" 6eb74d8d4 -- 'xbuffer*.hpp'
tar -xf "$out/base.tar" -C $base
$root = (Get-Location).Path
$common = '/std:c++20','/utf-8','/Zc:preprocessor','/permissive-','/bigobj','/O2','/MT','/DNDEBUG'
foreach ($mode in 'on','off') {
    $flags = @('/EHsc')
    if ($mode -eq 'off') { $flags = '/EHs-c-','/D_HAS_EXCEPTIONS=0','/DXBUFFER_NO_EXCEPTIONS=1' }
    foreach ($side in 'base','dev') {
        $headers = if ($side -eq 'base') { $base.FullName } else { $root }
        $file = "$out/${side}_$mode"
        cl @common @flags "/I$headers" "/Fe:$file.exe" "/Fo:$file.obj" bench/varlen/varlen.cpp
        if ($LASTEXITCODE) { throw "compile failed" }
    }
    python bench/varlen/compare.py "$out/base_$mode.exe" "$out/dev_$mode.exe" "$out/$mode" --cpu 6
    if ($LASTEXITCODE) { throw "benchmark failed" }
}
```

Select a logical CPU available on the host or omit `--cpu`. The default is 12 process
pairs in alternating AB/BA order with a minimum of 25 ms per case. Each case warms up
one batch and checks its checksum on every batch. The runner rejects mismatched modes,
case names, batch sizes and checksums. It writes raw timings, binary hashes and traces
to JSON and per-case medians to CSV. The paired change is the median of
`100 * (candidate / baseline - 1)` across pairs. Negative values mean less time.

## What to compare

- `default200` uses `create()`, a retained vector proxy and 200 records with an integer
  ID and a 64-byte note. `append200` starts at 256 bytes. `preres200` uses the default
  and reserves only the element count. `room200` starts with 32 KiB. Counts 1, 4 and
  16 expose the costs for short sequences.
- `str_replace32` assigns successively longer prefixes, from 64 through 2048 bytes.
  `str_append16` appends sixteen 64-byte fragments. Both start at 256 bytes.
  `assign5k` and `assign12k` write one string into a fresh 4096-byte buffer.
- `vec2048` and `reserve2048` build scalar vectors. `wire` builds a string and a
  vector, saves a verified message and reloads it. `hot_*` and `publish_*` measure
  one operation including its share of batch setup.
- Running either executable with argument `0` checks every element and prints two
  passes of the untimed 200-record traces. Columns are initial size (0 for default),
  logical grows, epoch changes, used bytes, final logical size and reserved bytes.
  These append-only traces stay below the maximum, so epoch changes are storage moves.

See [the guide](../../docs/USER_GUIDE.md#growing-strings-and-nested-records) for the
usage pattern and [the boundary tests](../../tests/test_proxy_limit.cpp) for exact
fits, rollback and replica checks.
