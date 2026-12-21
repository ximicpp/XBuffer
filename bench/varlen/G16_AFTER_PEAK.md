# G16 · Idle budget after a large burst

Windows x64, MSVC 19.44, code `943e39774`. References are the
[preceding return path](G16_RETURN.md) at `2db73473d`, G15 Stable
`562a88fa8`, G14 slots `b47043cb6` and main `a1a4bd1eb`.

## Why a smaller workload could keep the entire cache

After 65,536 live default owners, a thread held 256 MiB of enabled
pages in its extra cache and hot entry. Other threads share the batch
budget but cannot take entries directly from that thread. Previously
every take from a batch reset the consecutive hot-hit count. A working
set of just two owners could therefore pin the same 256 MiB indefinitely
despite millions of subsequent hits. A second thread could cache only
one of its own default owners.

The new rule uses the existing cumulative hit count. After 1,024 or
more hits the first eligible return into an empty hot entry checks
whether another mapping remains in a batch. If so, retire **one**
before putting the returning owner in the hot entry. If the working
set consumed the full cache, retire nothing. Each review records the
current hit count. There is no backlog to flush on one destructor.
Trim resets the interval. Hits and misses keep their original meanings.

This design takes a cue from [gperftools' thread-cache collection](https://gperftools.github.io/gperftools/tcmalloc.html),
which looks at the unused portion of a free list. A single bounded
check at a return boundary avoids tracking a minimum for each batch.
It does not predict the future or transfer objects across threads.
In particular, long bursts can have fewer reviews than hits divided
by 1,024. An inactive thread still needs explicit trim or thread exit
to release its remaining entries. An empty hot entry is required, so
an occupied entry for another limit can also delay review.

## End-to-end control

[Raw phases](results/g16g/after_peak.csv) ·
[Medians](results/g16g/after_peak_summary.csv)

Thread A fills, writes, validates and returns 65,536 default owners. It
repeats at the specified width. While A stays alive and idle, thread B
runs three waves of its own. B trims and exits, then A trims. The
preallocated host array is reused without overlapping lifetimes. The
two threads run in sequence on the same CPU. Each result is the median
of eight processes, four per exception mode. Each version occurs once
per ordinal position in each mode. Times per owner include the integer,
short string and readback. Total ms sums timed phases including both
explicit trims, excluding thread launch, statistics and memory queries.

| A width | A operations | B width | Idle MiB before → after | B third-wave hits before → after | B ns/owner before → after | Total ms before → after |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 1,048,576 | 1,024 | 252 → 252 | 1,024 → 1,024 | 101 → 95 | 385 → 386 |
| 2 | 1,048,576 | 1,024 | 256 → 252 | 1 → 1,024 | 4,986 → 101 | 391 → 375 |
| 8 | 8,388,608 | 8,192 | 256 → 224 | 1 → 8,192 | 4,508 → 334 | 1,018 → 948 |
| 128 | 2,097,152 | 2,048 | 256 → 248 | 1 → 2,048 | 4,574 → 126 | 498 → 480 |
| 2,048 | 1,048,576 | 512 | 256 → 254 | 1 → 512 | 4,373 → 92 | 432 → 425 |
| 65,536 | 196,608 | 8,192 | 256 → 256 | 1 → 1 | 4,555 → 4,551 | 508 → 483 |

For the eight-owner case A paid 74.5 versus 71.9 ns per owner, including
the cost of releases. A's process private delta fell from 519 to 455 MiB
before B began. With B's idle cache populated it returned to about 520 MiB
in both builds. A's trim dropped from 151 to 131 ms while B's rose from
under 0.01 to 19 ms. G15 took 1,347 ms overall and G14 took 716 ms.
The rate of release limits the number of new hits. B was sized to the
released headroom in the smaller cases. Full ongoing demand on A still
leaves almost no headroom on B. No improvement in B's hit count is
claimed for that control. Slot runs have no Stable counters.

## Performance and checks

* [Default 65,536](results/g16g/mass_comparison.csv) cold and third-cycle
  creation plus destruction took 2,028 and 226 ns. G15 took 2,471 and
  393 ns. G14 took 867 and 206 ns. At 131,072 the third-cycle pair
  still took 2,318 ns versus G14's 203 ns. This change targets unused
  capacity after a peak. It cannot make 131,072 default pages fit a
  256 MiB cache.
* [Independent trials](results/g16g/repeat_summary.csv) confirmed 17.4%
  cold and 39.0% repeat improvement relative to G15, 24 wins each.
  [Paired changes vs the preceding G16](results/g16g/before_revisions_summary.csv)
  were −0.81% and −0.11%. Absolute times from different runs can vary.
  The [screen](results/g16g/screen.csv) compared the prior build
  (`ref`), a separate review function (`base`), a precheck for a batch
  (`h`), resetting on full drain (`m`) and inlining the review (`g`).
  The separate helper preserved default repeat throughput. The inlined
  review reached 265 ns versus 228 ns for the selected variant.
* [Common operations](results/g16g/summary.csv) improved over main on 64
  of 68 rows. Against G15 the median change was −0.12%. Reserved writes
  of 2,048 integers were 2.9% faster without exceptions and 4.8% faster
  with exceptions. Without exceptions, the three 16-record cases trailed
  G15 by 4.6–5.6% in this run and were sensitive to offsets. Cold balanced
  [growth p99](results/g16g/tails.csv) was 3.3–3.4 µs, warm 0.2 µs.
* Release CTest passed 346 of 346. Both exception settings passed the
  lifetime, ASan, stress and differential checks described in the
  [previous report](G16_RETURN.md#regression-checks). New checks cover
  full drain, the exact two-owner interval, refilling after retirement
  and restarting after trim. Pressure matched 48 G15 cases apart from
  reserved-byte accounting. All 18 growth traces, 18 page boundaries,
  168 single-limit and 224 mixed memory observations were verified.
  Stable had no implicit relayout or whole-buffer copy. The 48 KiB tests
  still supported 1,038 balanced and 1,322 skewed writes.
* The [mixed-limit results](results/g16g/mixed_summary.csv) use
  `a0144822d` as the pre-fix comparator, while the new two-thread test
  uses `2db73473d`. Continue to distinguish these references. The earlier
  [reproduction steps](G16_RETURN.md#reproduction) apply to the shared
  suites. Use fresh output directories and these extra commands on
  an idle host with CPU 6 available.

```powershell
$b = "bench/varlen"
python -B "$b/after_peak.py" "$d/work" --prepare $g14 $g15 $before .
python -B "$b/after_peak.py" "$d/work" --measure "$d/results"
python -B "$b/after_peak.py" "$d/results" --check
python -B "$b/check_mixed.py" "$b/results/g16g"
python -B "$b/check_ranges.py" "$b/results/g16g"
```
