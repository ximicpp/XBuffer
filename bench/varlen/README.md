# Variable-length field growth

This benchmark measures the cost of creating and filling one buffer with proxy writes.
It also covers repeated edits, verified save/load and publishing deltas. It requires
the C++20 field-list API. The two executables must use the same benchmark source,
compiler, flags and exception mode.

## Windows x64 results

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
