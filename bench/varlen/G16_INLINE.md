# G16 · Small Stable buffers on Windows x64

Library revision `fd6996c88` on `codex/g16-stable-density`. Compared
with G15 Stable `562a88fa8`, G14 slots `b47043cb6` and, for operations
in common, main `a1a4bd1eb`. All results below are from this revision
unless a different build is named. See the [original design](G16.md),
[batched reservations](G16_BATCH.md), [cache policy](G16_CACHE.md)
and [control lifetime fix](G16_CALLBACKS.md).

## Decision

Keep one Stable growth path. Default creation reserves 4 MiB including
64 B of host metadata and opens one page. On this host that gives
4,032 B initially and a hard capacity of 4,194,240 B. Growth below the
limit keeps the address fixed. Only an explicit successful limit increase
can relocate the image during growth. It invalidates all old handles.
A failed increase leaves them usable. The existing [lifetime rules](../../docs/USER_GUIDE.md#35-choosing-an-access-method)
also apply to local container changes and transaction rollback.

At 65,536 live defaults, both paired runs improved on G15 for cold
and repeated creation plus destruction. The first population still took
**2.38 to 2.47 times** as long as G14 slots. Repeat creation improved
but destruction and traversal remained expensive. This leaves a gap
to slots for the default workload. It grows further on exceeding the
idle pool budget. Retain the default contract and report that gap.

* For 65,536 owners, process private growth including the address index
  dropped from 581.74 to 517.72 MiB. The increase **after** initial
  index setup went from 517.62 to 517.72 MiB. Nearly all the default
  saving is fixed. The sparse first pages still cost about 8 KiB each
  in process private growth even though only 4 KiB of payload storage
  including the header is committed per owner.
* When 256 B really suffices for the whole arena, including internal
  overhead, `XBuffer<Small>::create(256, stable(256))` took 36.67 MiB
  of private growth at the same population. Both runs beat G14 on
  creation plus destruction. The 960 B maximum was also more compact
  but gave mixed timing results. These are **different capacity
  contracts**. Keep the default if future growth needs the full range.
* The 72 B used per owner in this benchmark includes arena metadata.
  Host-side owner arrays were allocated and faulted in before measurement.
  [The mass driver](mass.cpp) initializes the address index before
  timing each first population. We measure the initial setup cost separately
  with [first creation](results/g16o/first.csv). All mass workloads
  perform and validate the writes, including when the reported metric
  excludes their duration.

## Independent repeat with the same executables

The [G14 slot comparisons](results/g16o/confirm/slots/repeat_summary.csv)
and [G15 default and G14 960 B comparisons](results/g16o/confirm/repeats/repeat_summary.csv)
reuse the same images in new processes. Each entry is the median paired
change in elapsed time, followed by wins out of 24. Cold starts with
an empty mapping cache. Repeat uses the third population in the process.
Full also counts the writes and subsequent checks. The two runs below
are kept separate so that timing variation remains visible.

| Reference | Limit | Cold pair, first | Cold pair, repeat study | Warm pair, first | Warm pair, repeat study | Warm full, repeat study |
|---|---|---:|---:|---:|---:|---:|
| G15 | Default | −15.73%, 21 | −17.56%, 24 | −39.50%, 24 | −44.79%, 24 | −37.18%, 24 |
| G14 | Default | +146.94%, 0 | +137.59%, 0 | +4.16%, 8 | +12.98%, 7 | +29.30%, 2 |
| G14 | 256 B | −22.80%, 22 | −20.29%, 20 | −23.09%, 22 | −8.83%, 16 | −7.24%, 18 |
| G14 | 960 B | +3.86%, 10 | +8.87%, 2 | −11.78%, 16 | −7.64%, 19 | −2.65%, 14 |

G16 warm creation beat G14 at the default by 10.30% and 4.45%.
Destruction took 22.68% and 21.54% longer. The repeat study's
interquartile range for their sum was −2.41% to +24.89%. Even when
the two versions were close on that sum, the full cycle cost more
on G16. The default cold creation gap alone was +155.95% and +146.80%.
The full numbers for the first series are below.

### Ordinary workloads at twice the duration

The [second ordinary run](results/g16o/confirm/hot/summary.csv) used
24 ms per group instead of 12 ms, again 24 triples per mode. Changes
below are relative to G15. Large improvements persisted in obtaining
a new proxy and accessing the field. The cached case already has a
proxy and has a different cost profile.

| Operation | Off, first | Off, second | On, first | On, second |
|---|---:|---:|---:|---:|
| Read through root | −50.62% | −50.48% | −49.45% | −49.57% |
| Write through root | −56.86% | −58.00% | −59.45% | −56.59% |
| Cached write | −1.54% | +4.42% | +0.44% | −0.64% |
| Literal 3/5 | −0.11% | +0.63% | −10.49% | −7.69% |
| 16 records | −20.66% | −20.19% | −27.35% | −26.15% |
| 200 records | −25.08% | −23.91% | −25.60% | −24.71% |
| 2,048 reserved integers | −1.97% | −2.39% | −0.91% | −4.31% |
| 512 reused integers | +2.18% | +1.89% | +0.66% | +1.47% |
| Wire | −4.17% | +0.28% | +2.57% | +2.72% |

An off-mode cached write was 0.404 ns on G15 and 0.425 ns on G16
in the second run. Against main, that case cost 3.84% and 5.14% more
in the two runs. The on-mode wire and reused 512-integer cases also
remain small losses against G15. The data do not support claiming
that every workload improved.

### Growth tails with more samples

The [2,048-batch run](results/g16o/confirm/tails/tail_long_summary.csv)
uses a second set of 32 process pairs per mode and pattern. The
[1,024-batch run](results/g16o/tail_long_summary.csv) is reported
in full below. Paired p99 changes are against G15. Columns in µs
are the second run's G16 medians. The effective granularity here
is 0.1 µs, large relative to an individual warm event.

| Exceptions | Pattern | Event µs | Event change | Batch µs | Batch change | Batch wins |
|---|---|---:|---:|---:|---:|---:|
| Off | Balanced cold | 2.00 | +5.57% | 58.95 | −5.16% | 19/32 |
| Off | Skewed cold | 1.80 | 0.00% | 54.30 | −6.49% | 17/32 |
| Off | Balanced warm | 0.30 | 0.00% | 15.90 | −2.34% | 16/32 |
| Off | Skewed warm | 0.30 | 0.00% | 18.30 | +1.93% | 15/32 |
| On | Balanced cold | 1.80 | −5.01% | 67.00 | +9.89% | 11/32 |
| On | Skewed cold | 1.80 | 0.00% | 59.15 | +2.62% | 15/32 |
| On | Balanced warm | 0.25 | 0.00% | 17.15 | +1.55% | 15/32 |
| On | Skewed warm | 0.30 | 0.00% | 21.35 | −2.77% | 16/32 |

The on-mode balanced cold **batch** was slower in both studies
(+16.15% and +9.89%). The second run ranged from −6.75% to +39.00%
over the four placements. Its individual growth events were level or
faster in the paired medians. Off-mode balanced cold events changed
sign from −5.56% to +5.57%. All warm event changes rounded to zero
in both runs. The batch includes creation and retirement in addition
to string operations. The runs do not isolate the cause of its tail
or demonstrate an improvement on every workload.

## 65,536 simultaneously live owners

Independent [G14 pairs](results/g16o/slots/repeat_summary.csv) and [G15 or 960 B pairs](results/g16o/repeat_summary.csv). Elapsed ns per owner. Each comparison uses 24 pairs of fresh processes, evenly split across both exception modes. Each process creates all owners before writing an integer and a short string in each, checks the results, then destroys all owners. Cold is the first population. Repeat is the third. Pair counts just creation and destruction, full includes writing and checking. Time columns are independent medians. Change is the median of the per-pair ratios minus one. Negative is faster. The last column counts pairs won by the candidate.

| Reference | Limit (B) | Phase | Ref ns | G16 ns | Change | Middle 50% | Wins |
|---|---:|---:|---:|---:|---:|---:|---:|
| G15 | Default | Cold pair | 3,234.2 | 2,767.6 | −15.73% | −22.09% to −9.18% | 21/24 |
| G15 | Default | Repeat pair | 520.0 | 305.9 | −39.50% | −51.93% to −27.81% | 24/24 |
| G15 | Default | Repeat full | 789.9 | 484.8 | −34.97% | −42.14% to −31.07% | 24/24 |
| G14 | Default | Cold pair | 1,003.0 | 2,404.2 | +146.94% | +137.00% to +173.25% | 0/24 |
| G14 | Default | Repeat pair | 253.3 | 258.7 | +4.16% | −7.13% to +12.87% | 8/24 |
| G14 | Default | Repeat full | 357.2 | 409.3 | +17.27% | +10.83% to +31.01% | 2/24 |
| G14 | 256 | Cold pair | 286.3 | 218.3 | −22.80% | −28.80% to −17.11% | 22/24 |
| G14 | 256 | Repeat pair | 183.8 | 147.6 | −23.09% | −28.19% to −17.54% | 22/24 |
| G14 | 256 | Repeat full | 261.3 | 224.4 | −18.68% | −23.25% to −10.12% | 21/24 |
| G14 | 960 | Cold pair | 326.2 | 342.2 | +3.86% | −8.50% to +21.46% | 10/24 |
| G14 | 960 | Repeat pair | 207.9 | 195.0 | −11.78% | −29.48% to +9.40% | 16/24 |
| G14 | 960 | Repeat full | 317.5 | 299.1 | −8.85% | −29.58% to +6.65% | 18/24 |

### Where the time goes

| Default reference | Phase | Ref ns | G16 ns | Change | Wins |
|---|---:|---:|---:|---:|---:|
| G14 | Cold create | 909.3 | 2,292.3 | +155.95% | 0/24 |
| G14 | Cold destroy | 89.5 | 112.7 | +30.43% | 2/24 |
| G14 | Repeat create | 152.4 | 143.1 | −10.30% | 16/24 |
| G14 | Repeat destroy | 93.4 | 113.5 | +22.68% | 4/24 |
| G15 | Cold create | 2,896.8 | 2,642.4 | −13.07% | 20/24 |
| G15 | Cold destroy | 265.5 | 122.5 | −48.86% | 24/24 |
| G15 | Repeat create | 260.7 | 163.9 | −38.68% | 24/24 |
| G15 | Repeat destroy | 265.9 | 128.1 | −43.78% | 23/24 |

### Memory and population size

The [population series](results/g16o/mass_comparison.csv) is a separate sample. The host array is allocated before sampling. Measurements of address ranges, enabled pages and resident data pages exclude the host array and address index. The private delta includes the index, controls and other process allocations. Trim is timed after the repeat loop. A single slot and a single Stable range have different upper bounds. G14 can move and starts with 8,128 payload bytes on this default workload. A G15 or G16 default range has 4,032 payload bytes initially and a maximum of 4,194,240 bytes. Explicit limits describe the Stable runs. G14 uses the same initial request for those cases.

| Version | Owners | Limit (B) | Repeat pair ns | Address GiB | Enabled MiB | Resident MiB | Private MiB | After trim MiB | Trim ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| G14 | 65,536 | Default | 222.8 | 0.500 | 512.0 | 256.0 | 581.7 | 583.4 | 38.6 |
| G15 | 65,536 | Default | 396.6 | 256.000 | 256.0 | 256.0 | 581.7 | 70.0 | 339.3 |
| G16 | 65,536 | Default | 210.5 | 256.000 | 256.0 | 256.0 | 517.7 | 5.3 | 156.4 |
| G14 | 65,536 | 256 | 128.4 | 0.062 | 64.0 | 64.0 | 132.8 | 133.0 | 1.0 |
| G15 | 65,536 | 256 | 376.7 | 256.000 | 256.0 | 256.0 | 581.7 | 70.0 | 323.2 |
| G16 | 65,536 | 256 | 106.3 | 0.031 | 32.0 | 32.0 | 36.7 | 5.2 | 6.9 |
| G14 | 65,536 | 960 | 146.1 | 0.062 | 64.0 | 64.0 | 132.8 | 133.0 | 1.2 |
| G15 | 65,536 | 960 | 401.5 | 256.000 | 256.0 | 256.0 | 581.7 | 70.0 | 345.0 |
| G16 | 65,536 | 960 | 123.1 | 0.062 | 64.0 | 64.0 | 68.7 | 5.2 | 13.6 |
| G14 | 131,072 | Default | 210.1 | 1.000 | 1,024.0 | 512.0 | 1,099.2 | 1,108.7 | 77.7 |
| G15 | 131,072 | Default | 4,189.1 | 512.000 | 512.0 | 512.0 | 1,099.2 | 75.7 | 341.4 |
| G16 | 131,072 | Default | 2,437.8 | 512.000 | 512.0 | 512.0 | 1,035.3 | 11.3 | 166.0 |

### Repeat throughput and batch tails

[Per mode](results/g16o/mass_summary.csv), 65,536 defaults. Throughput includes access and validation. Each p99 is over the average cost per owner in a group of 64. It does not describe single-operation p99.

| Version | Exceptions | Full M owners per s | Create p99 ns | Destroy p99 ns |
|---|---:|---:|---:|---:|
| G14 | on | 3.32 | 267.2 | 173.4 |
| G15 | on | 1.78 | 967.2 | 528.9 |
| G16 | on | 2.68 | 393.0 | 397.7 |
| G14 | off | 3.48 | 247.7 | 164.1 |
| G15 | off | 1.74 | 1,042.2 | 627.3 |
| G16 | off | 3.00 | 311.7 | 317.2 |

## Independent workers and ownership transfer

The [worker comparison](results/g16o/workers_summary.csv) uses 32,768 owners for the third wave on 1, 2 or 4 independent workers. The final group shows wave five of a producer and consumer sharing 65,536 owners. The first worker creates the owners and the second retires them under exclusive access. The G14 slot driver does not count Stable hits.

| Version | Workers | Pair ns | Full ns | Hits | Private MiB |
|---|---:|---:|---:|---:|---:|
| G14 | 1 | 254.7 | 395.4 | — | 323.1 |
| G15 | 1 | 510.8 | 854.7 | 32,768 | 323.5 |
| G16 | 1 | 399.1 | 661.6 | 32,768 | 259.7 |
| G14 | 2 | 242.3 | 397.2 | — | 327.1 |
| G15 | 2 | 362.3 | 663.2 | 32,768 | 323.6 |
| G16 | 2 | 228.5 | 386.1 | 32,768 | 259.4 |
| G14 | 4 | 305.2 | 473.4 | — | 327.1 |
| G15 | 4 | 250.5 | 502.7 | 32,768 | 323.7 |
| G16 | 4 | 163.7 | 310.9 | 32,768 | 259.5 |
| G14 | Transfer | 235.1 | 377.9 | — | 585.7 |
| G15 | Transfer | 8,182.3 | 8,421.4 | 0 | 1,101.6 |
| G16 | Transfer | 283.6 | 472.3 | 65,536 | 519.3 |

## Ordinary access and growth

[All matched measurements](results/g16o/summary.csv) used six turns at four link offsets per mode, 24 paired comparisons for each baseline. Each cell shows exceptions off and on, in that order. ns per operation or per complete batch where a count is given.

| Case | G15 ns | G16 ns | vs G15 | vs main |
|---|---:|---:|---:|---:|
| `read` | 1.747 / 1.660 | 0.872 / 0.843 | −50.62% / −49.45% | −51.35% / −49.25% |
| `write` | 1.777 / 1.847 | 0.736 / 0.712 | −56.86% / −59.45% | −89.54% / −89.61% |
| `read_write` | 2.331 / 2.269 | 1.385 / 1.426 | −37.54% / −37.89% | −81.66% / −81.86% |
| `cached_read` | 0.432 / 0.420 | 0.430 / 0.424 | +0.72% / +0.73% | −4.66% / −0.83% |
| `cached_write` | 0.433 / 0.425 | 0.442 / 0.414 | −1.54% / +0.44% | +3.84% / −2.04% |
| `short` | 4.233 / 4.497 | 4.178 / 4.114 | −0.11% / −10.49% | −56.10% / −60.09% |
| `lifetime` | 39.4 / 40.4 | 35.5 / 38.4 | −7.35% / −4.56% | −24.47% / −18.99% |
| `one_write` | 68.2 / 72.1 | 40.2 / 45.5 | −39.59% / −36.16% | −53.02% / −45.55% |
| `hot_proxy` | 4.550 / 4.452 | 1.449 / 1.526 | −68.21% / −65.87% | −73.16% / −72.49% |
| `hot_edit` | 6.376 / 5.891 | 6.211 / 5.754 | −1.62% / +0.29% | −5.62% / −7.13% |
| `hot_str64` | 10.3 / 10.4 | 3.478 / 3.738 | −65.35% / −64.61% | −66.83% / −71.45% |
| `append16` | 557.2 / 531.6 | 457.5 / 427.2 | −21.25% / −20.33% | −51.97% / −98.73% |
| `default16` | 500.1 / 492.2 | 400.4 / 357.8 | −20.66% / −27.35% | −32.98% / −34.94% |
| `default200` | 5,106.9 / 4,960.3 | 3,751.3 / 3,644.9 | −25.08% / −25.60% | −54.49% / −98.43% |
| `reserve2048` | 1,241.5 / 1,200.1 | 1,176.4 / 1,232.2 | −1.97% / −0.91% | −46.50% / −74.98% |
| `reuse64` | 60.9 / 57.9 | 60.0 / 56.4 | −0.31% / −4.00% | −17.33% / −65.67% |
| `wire` | 2,257.3 / 2,173.1 | 2,160.7 / 2,269.2 | −4.17% / +2.57% | −12.66% / −90.22% |

### Tail latency of interleaved growth

The [longer growth test](results/g16o/tail_long_summary.csv) measured event and full-batch tails separately across 32 process pairs per row. Values are medians of p99 in µs. Individual expansion events have 100 ns timer granularity on this machine.

| Exceptions | Pattern | G15 event | G16 event | Change | G15 batch | G16 batch | Change |
|---|---:|---:|---:|---:|---:|---:|---:|
| off | even_cold | 1.90 | 1.75 | −5.56% | 52.10 | 47.35 | −10.44% |
| off | skew_cold | 1.90 | 1.90 | +0.00% | 45.60 | 43.50 | −5.93% |
| off | even_warm | 0.30 | 0.30 | +0.00% | 16.35 | 13.00 | −10.66% |
| off | skew_warm | 0.30 | 0.30 | +0.00% | 16.60 | 14.45 | −4.27% |
| on | even_cold | 1.80 | 1.80 | +0.00% | 46.65 | 52.25 | +16.15% |
| on | skew_cold | 1.80 | 1.90 | +0.00% | 46.85 | 48.05 | −0.78% |
| on | even_warm | 0.20 | 0.20 | +0.00% | 13.35 | 14.10 | +0.78% |
| on | skew_warm | 0.30 | 0.30 | +0.00% | 14.75 | 14.75 | +1.39% |

## Reading the tradeoffs

* At 65,536, a dedicated [population run](results/g16o/mass_comparison.csv)
  put repeat creation plus destruction at 210.5 ns on G16, 222.8 ns
  on G14 and 396.6 ns on G15. The **independent paired** comparison
  above put G16 behind G14 by 4.16% with 8/24 wins. The middle 50%
  spanned −7.13% to +12.87%. G16 did better on creation and worse on
  destruction. The repeat full cycle lost to G14 by 17.27% with only
  two wins. The evidence does not support a general default win.
* A repeat with [131,072 live defaults](results/g16o/mass_mem.csv)
  records 65,537 hits and 65,535 misses per pass. The additional
  owners exceed the 256 MiB spare budget and require decommit and
  new activation even in subsequent passes. The 2,438 ns repeat
  pair on G16 was substantially less than G15's 4,189 ns, still
  far from the 210 ns on G14. Increasing the cache would increase
  idle memory and leave the first population unchanged.
* At [69,632 over 48 cycles](results/g16o/region_reuse_summary.csv)
  both G16 revisions recorded 3,080,239 hits and 262,097 misses.
  Counting final trim, the [four placements](results/g16o/region_offsets_summary.csv)
  yielded median paired changes of +0.30% and +0.002% off and on.
  In the [default mass test with strings](results/g16o/before_revisions_summary.csv)
  the current revision improved the repeat pair 3.33% and the
  full cycle 1.32%, with 14 and 13 wins in 24 pairs. These small
  differences from the preceding code are inconclusive.
* [Mixed limits](results/g16o/mixed_summary.csv) exercise the shared
  idle budget. Alternating defaults and 960 B yielded 296 ns for
  the repeat pair here, versus 7,992 on G15 and 196 on G14.
  Alternating 960 and 961 B took 223, 8,462 and 224 ns respectively.
  With four limits G16 took 475 ns against G15's 12,925 and G14's
  307 ns. [Paired changes against the preceding revision](results/g16o/mixed_offsets_summary.csv)
  for the default/960 B alternation, 960/961 B, four limits and
  grouped requests were −2.16%, −6.08%, −2.83% and −4.24%.
  These were 17, 21, 20 and 19 wins in 32 pairs.
* [After a burst](results/g16o/after_peak_summary.csv) and a million
  single-owner operations, 252 MiB of enabled pages and 511 MiB of
  private charge remained at the host sample. The explicit trim
  cost 276 ms in this case. This is an intentional memory tradeoff
  for reuse. Trimming each time leaves the sparse activation cost
  to the next burst. [Thread transfer](results/g16o/workers_summary.csv)
  removed the G15 misses in the fifth producer-consumer wave of
  65,536 owners. G16 needed about 284 ns per pair, G15 8,182 ns
  and G14 235 ns.

## Which changes pay for themselves

The earlier [control allocation revision](G16_CONTROL.md) addresses
contention that was independent of VM. To avoid attributing all
improvement to the last small string change, a separate
[direct control comparison](results/g16o/baseline/controls_summary.csv)
uses the revision before control batching, `84aafcd00`. These are
four pairs per mode with the ordinary proxy route, thread barriers
and 32,768 live defaults. Warm full time fell by 6.92–12.33% with
one worker, 22.90–47.19% with two and 46.65–54.47% with four. The
[65,536 single-thread mass workload](results/g16o/baseline/revisions_summary.csv)
against the same reference improved the repeat pair 4.87% and the
full cycle 7.55%. At [69,632 owners including trim](results/g16o/baseline/region_offsets_summary.csv)
the changes were −2.93% off and −4.48% on.

[Direct worker control trials](results/g16o/controls_summary.csv)
against the immediately preceding `7181a58be`, which already batches
controls, had large variation. The 1-worker off case regressed 20.02%
with two wins out of four. With four workers the off case improved
8.03% but the on case regressed 18.58%, with one win out of four.
The measurements do not establish a thread scaling benefit for the
scalar length change. Keep that change for ordinary string writes.
The larger gains are from reducing the number of VM operations and
transferring idle controls and mappings in batches.

On Windows x64, the process can have the same private commitment with
different resident working sets, or the same resident data and different
private commitment. The first population, a warm cache after a burst
and explicit trim are three distinct operating points. The tables
report them separately.

## Why a first page costs so much

[The Windows test](stride.cpp) commits 32,768 distinct pages in a
shared reservation. It has no XBuffer owners, safe proxies, string
fields, control pool or cache. It commits the pages, samples process
counters, touches them, then repeatedly writes offsets 56, 64 and
128 of every page. [Raw phase data](results/g16o/stride.csv).
The first two columns of time come from a single sweep. The final
time is the median over seven sweeps. This is a mechanism check,
separate from the paired process measurements.

| First-page spacing | Commit ns/page | First touch ns/page | Hot writes ns/page | Private at commit MiB | Working set after touch MiB |
|---|---:|---:|---:|---:|---:|
| 4 KiB, one call per page | 336 | 528 | 26.6 | 128.25 | 128.03 |
| 4 KiB, one call in total | 4 | 461 | 24.2 | 128.25 | 128.02 |
| 4 MiB, one call per page | 938 | 811 | 40.1 | 256.51 | 128.03 |

The extra private charge already appears at commit, while the additional
working set is below 0.04 MiB. The spacing is consistent with an
extra 4 KiB of sparse address translation costs per owner. Windows
[process counters](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex)
measure the aggregate. They cannot establish which individual kernel
allocations account for every byte. At 4 MiB spacing the two cold
phases alone took 1,749 ns per owner. That exceeds the measured G14
default pair. Seven repeated sweeps also show why a fully populated
pool can still cost more during traversal.

There is a constraint on packing. Every default payload can grow
forward in its own continuous range to its maximum without disturbing
another owner. If two such ranges overlap, valid simultaneous writes
near the maximum can target the same address. The default first pages
therefore cannot be placed at 4 KiB intervals in this model. Reserving
a group at once saves reservation calls. It does not allow one dense
commit of just the separated first pages. The experiments establish the
cost on this host. They cannot bound the cost of every VM technique.
See the [section trial](G16_MIXED.md#testing-another-windows-allocation-mechanism),
[prefetch experiments](G16_HANDOFF.md#other-experiments-before-changing-the-cache)
and [assessment of locked pages](G16_CALLBACKS.md#what-consumes-the-memory).
There is no hidden prewarming, background allocation or timing exclusion
for the first population.

### What the branch changes

* The [Win64 owner index](../../xbuffer_slot_storage.hpp) allocates
  sparse leaves on demand. In [12 fresh processes per version](results/g16o/first.csv)
  first creation added a median 28 KiB of private charge here,
  65,672 KiB on G15 and 69,768 KiB on G14. Median first creation
  times were 31.35, 26.75 and 50.8 µs respectively. This is largely a
  one-time memory saving. Dividing it by a small population can be
  misleading.
* [Stable](../../xbuffer_virtual_memory.hpp) amortizes default
  reservation calls over groups of 16 ranges on eligible Windows x64
  hosts. An explicit small maximum allows several fixed nonoverlapping
  slices on the same page. Both use the same growth and invalidation
  rules. A grouped reservation may be held by a single survivor.
  [Scattered retirement](results/g16o/scattered.csv) and [reservation
  groups](results/g16o/groups.csv) measure the effect.
* The idle mapping cache retains one local hot entry and has a shared
  budget of up to 256 MiB enabled and 256 GiB mapped for additional
  batches on this host. Mixed requests can reuse other matching heads.
  [Surplus transfer](G16_HANDOFF.md) allows another thread to claim
  batches. [The control pool](G16_CONTROL.md) amortizes synchronization
  over up to 64 aligned controls while keeping old lineage storage safe.
  [Inventory tests](results/g16o/retention.csv) include explicit trim.
  Trimming mappings still leaves reusable controls and index storage.
* The [usage guide](../../docs/USER_GUIDE.md) distinguishes initial
  capacity from a maximum. For example, `XBuffer<Small>::create(256)`
  keeps the full default. Use `XBuffer<Small>::create(256, stable(960))`
  only when 960 B is an acceptable hard limit including arena and
  expansion overhead. The 72-byte test images use 4.5 MiB in 65,536
  owners. Their share of enabled pages is 1.76% for default, 7.03%
  with a 960 B limit and 14.06% with a 256 B limit. An automatic write
  never raises the maximum or silently moves the payload.

## Why the 3/5-byte overwrite is different

The [previous revision](G16_ACCESS.md) at `7181a58be` brought
repeated root acquisition below G15. In [the ordinary driver](ordinary.cpp)
the conditional choice between two compile-time literals remained
slower. With exceptions off and on, respectively, the older G15 code
took 3.87 and 4.02 ns per write, while that revision took 4.25 and
4.28 ns. The measured excess was below 0.4 ns but repeated across
placements. This loop immediately reads the first overwritten byte.

[An additional driver](inline_replace.cpp) prepares runtime views
before timing. It uses a shared function, a varying source offset and
a checksum from the final byte and length of every result. It validates
every byte separately outside the timed loop. A 2,048-write run uses a
fixed length between one and ten, a reproducible random mixture of all
ten lengths or a mixture of one to three. These numbers describe a
second workload. They are not a decomposition of the time for the
original loop. The new driver matched output across all builds.

### Byte loads and control flow

An unpadded x64 MSVC listing of the [first screen](results/g16o/lengths.csv)
shows a call to the root wrapper at `0x140002e05` inside the old
G15 loop. In the candidate at `0x1400030d2` the type check and proxy
construction are inlined. The first-allocation checks and calls also
occupy the loop body, though a short overwrite skips them. Both
binaries have the same shape of shifts to assemble a 1–3 byte value.
The character loads alone cannot account for the whole difference.

The ten-source screen tested narrower shifts and combinations of
one-byte and two-byte loads. The stored head must still contain zero
padding and a length byte. It must read only available characters and
finish reading an aliased source before rewriting the destination.
Several variants took 4.14 ns for the literal pair compared with 4.23 ns
for the existing code off. However the random 1–3 byte case rose from
2.74 ns to 3.99–5.94 ns for those variants. The existing assembly
worked better across lengths. It was retained.

### First allocation versus overwriting

[Separating the first allocation](results/g16o/branches.csv)
brought the literal pair from 4.29 to 3.20 ns off and 4.25 to
3.17 ns on. The helper is never needed by that pair. The timing
is sensitive to how much surrounding code the compiler inlines.
The same change pushed [16 records with their first 64-byte strings](results/g16o/branch_common.csv)
from 368 to 437 ns off and 353 to 442 ns on, giving back most of
the earlier improvement. Moving the remaining logic to the general
path made these batches take 580 and 478 ns. It also moved validation
relative to the growth checks. Neither alternative was adopted.
[The mass comparison](results/g16o/branch_layout.csv) and
[integer driver](results/g16o/branch_scan.csv) also covered ordinary
owners that never use that string allocation path. This matters because
the earlier [relative placement test](G16_PLACEMENT.md) showed that
changing a related function can affect a different phase.

### A single scalar length

The [argument screen](results/g16o/fields.csv) takes one copy of
`value.size()` before the proxy write check. In the selected `len`
variant, this same size governs first external allocation, empty
input and heap growth. [Assignment](../../xbuffer_proxy.hpp) keeps
the original view, first-allocation helper, type checks, hook order,
alias handling and the original in-place character writer. No pointer
is read from another owner and no new cache state is required.

* The unpadded exceptions-off executable has the same start address
  for the original and revised literal loop function, `0x140002e80`.
  Before, the compiler reloaded a 16-byte view at `0x140003110`,
  shifted out the length at `0x140003180` in the fallback, checked
  the first-block range and emitted the allocation path. After, the
  first-block range test, its inlined allocation and the shift are
  absent from that function. The compiler can see that 3 and 5
  cannot need an external block. The next symbol is 208 bytes
  closer at `0x1400033d0`. Both images still have the character
  packing shifts. There was never a runtime allocation on this hot
  path. The evidence supports a code generation and layout effect.
  It cannot identify a single hardware stall.
* Passing the pointer and size separately and rebuilding two views
  (`explicit`) achieved faster literal-only results in the screen.
  It complicates the helper signature and the off-mode reserved
  2,048-integer case rose from 1,048 to 1,128 ns in the
  [common run](results/g16o/field_common.csv). The simpler `len`
  variant took 1,062 ns there. The [owner screen](results/g16o/field_layout.csv)
  and [saturation screen](results/g16o/field_scan.csv) covered all
  four layouts. Those short runs had significant variation and
  are kept separate from the formal comparisons.
* Added [tests](../../tests/test_proxy_limit.cpp) cover suffixes of
  every length from 0 to 10 sourced from the same string, embedded
  zero and high bytes, exact self-assignment, a default empty view,
  11-byte first allocation and lengths immediately around the
  4,096-byte small-block boundary. They check data, stable address
  and verified export. Separate tests keep the first-control
  callback, stale proxy, capacity failure and transaction guards.

### Independent length comparison

[Raw data](results/g16o/inline_final.csv) and [paired results](results/g16o/inline_summary.csv).
Every mode and workload has 24 pairs. Each size group was checked
against both G15 and the previous G16. Independent medians and
median paired changes can differ, including in sign. In particular
only 12 of 24 off-mode literal comparisons beat G15, so this run
alone gives limited evidence of a lead over G15 in that mode.

| Workload | Exceptions | G15 ns | Prior G16 ns | G16 ns | vs G15 | vs prior |
|---|---|---:|---:|---:|---:|---:|
| Literal 3/5 | Off | 3.45 | 4.18 | 3.29 | −5.20% | −21.63% |
| Literal 3/5 | On | 3.79 | 4.15 | 3.46 | −6.81% | −17.46% |
| Random 1–10 | Off | 4.18 | 3.09 | 2.98 | −30.54% | +2.12% |
| Random 1–10 | On | 4.39 | 3.57 | 3.68 | −19.47% | −0.23% |
| Random 1–3 | Off | 3.53 | 2.68 | 2.65 | −24.82% | −0.86% |
| Random 1–3 | On | 3.53 | 2.82 | 2.81 | −20.35% | −0.32% |

## Reliability

The [proxy lookup and version copy](G16_ACCESS.md#reliability)
from the preceding revision remain in place. There is no change to
pinning, control lifetimes, transaction tracking or cache admission.
The stale-root mutation check was run when introducing that copy in
the preceding revision. The normal regression suite including its
stale-root assertion ran against this revision as well.

* [Ownership tests](../../tests/test_owner_identity.cpp) exercise
  allocation failure, same-address root replacement during allocation,
  nested acquisition and scoped access. The [proxy test](../../tests/test_proxy_limit.cpp)
  now copies a stale root **after** reset and selects scalar, string
  and vector members.
* MSVC C++20 Release passed 346/346 CTest cases. Additional runs
  exercised the single header, cache disabled, Clang-cl, hardened
  configurations and MSVC ASan. With both exception settings, the
  ASan comparison covered 100,000 mixed steps including 4,498 aborts
  and 298 reloads, plus 80,000 stress operations with 8,907 undo
  operations and 1,056 syncs. Six-worker tests checked 624,240 operations
  over 18 waves per mode. Additional checks ran 50,000 mixed limit
  replacements per mode. No spare budget remained charged on exit.
* [18 growth traces](results/g16o/growth.csv) matched G15. Across
  [48 pressure cases](results/g16o/pressure.csv) the only difference
  was rounded reserved capacity in 12 bounded cases, 65,472 instead
  of 53,184 B. At a 48 KiB logical boundary with nine interleaved
  fields the balanced workload completed 1,038 writes and the
  80% hotspot workload 1,322 writes. The two did 55 and 52 local
  moves and copied 39,246 and 21,762 bytes. Both had zero whole
  relocations, zero whole-buffer copy bytes and zero implicit layouts.
  Five logical increases and four accessible prefix increases were
  counted separately.
* These are Windows x64 results. There was no TSan, ARM64, 32-bit,
  non-Windows, C++26 or privileged AWE validation.

## Reproduction and screening safeguards

Use the [G16 build and measurement procedure](G16_ACCESS.md#replay)
on Windows x64 with MSVC 19.44. The current comparison uses
`7181a58be` as the adjacent control. Keep `84aafcd00` as the separate
pre-batching reference. Do not combine earlier and current independent
process series. The raw CSVs include the compared images' results in the
same run. Formal timings alternate builds serially on the local i9-13900K.
There is no compile job running alongside them. The benchmark uses
24 pairs over four placements per mode for ordinary operations,
separate 24-pair repeats across both modes at 65,536 owners,
and 32 pairs per mode and load for long growth tails. Negative change
means less elapsed time.

For inline replacements, compile [the original](ordinary.cpp) and [the
runtime inputs](inline_replace.cpp) separately with the ordinary suite
flags and link padding. Use the current source for all builds. Each
process runs each operation group for 8 ms in the screens or 15 ms in
the final comparison. The two screens for each workload group use
opposite orders. Final measurement uses six turns, reversing each
previous order on odd turns. [The checker](check_lengths.py) encodes
the seeds and schedules. Its length and checksum generator is independent
of the C++ implementation. It checks all rows of both programs.

* [Word screen](results/g16o/lengths.csv). `narrow` uses 32-bit shifts,
  `high` reads two bytes and optionally a third, `pair` overlaps two
  16-bit reads. `half` and `tail` combine a 16-bit read with one
  byte at opposite ends. `three` separates lengths 1, 2 and 3.
  `one` conditionally reads each byte and `walk` iterates.
* [Branch screen](results/g16o/branches.csv). `first` outlines first
  string allocation, `block` outlines the lower first-block helper.
  `noforce` allows compiler choice for assignment. `growth` and
  `larger` outline all or part of the growth checks, `other` moves them
  to the slow proxy path. `head` and `early` check the head or size
  first. `firsthead` and `growhead` combine the indicated changes.
  `words` handles lengths 4–7 before 8–10.
* [Argument screen](results/g16o/fields.csv). `relax` and `bump` remove
  the forced inline on the first string or block helper. `len` holds
  the length in a scalar. `plain` also passes a pointer and count
  to the first-allocation helper. `twice` reconstructs views for the
  overwrite and fallback, `explicit` combines that with `plain`.
  `bounded`, `seal` and `span` use a single unsigned range comparison
  in the length, plain and explicit variants. `clear` and `clean`
  check empty input earlier and vary the order of the heap checks.
  `headfirst` and `headroom` separate fresh and existing blocks.
* [Common](results/g16o/field_common.csv), [owner](results/g16o/field_layout.csv)
  and [saturation](results/g16o/field_scan.csv) controls use the
  same flags and counts as the previous selection rounds. The two
  timing screens and all placement summaries are diagnostic.
  Decisions use the full independent comparisons.

```powershell
$b = "bench/varlen"
$r = "$b/results/g16o"
python -B "$b/check_lengths.py" $r
python -B "$b/check_ranges.py" $r
python -B "$b/check_mixed.py" $r
python -B "$b/after_peak.py" $r --check
python -B "$b/control_pool.py" "$r/baseline" --check
python -B "$b/region_offsets.py" "$r/baseline" --check
```

The checks above validate archived evidence. Rebuilding and running
the C++ tests exercises the library itself.

### Running the second series

Use the prepared `density.py` directory for `$mass`, the `review_g14.py`
directory built with `--g16 --prepare MAIN G15 G16` for `$images`, and
the `review_stable.py` directory built with `--prepare G15 G16` for
`$fixed`. That last builder uses its historical filenames `g9` and
`next` for the two input trees. Verify the header hashes and order
in the manifest. Use new, nonexistent destination directories.

```powershell
python -B "$b/repeat_density.py" $mass slots2 --slots
python -B "$b/repeat_density.py" $mass repeats2
python -B "$b/review_g14.py" $images --g16 --measure hot2 --ms 24
python -B "$b/review_g14.py" hot2 --g16 --replay replay2
python -B "$b/measure_tails.py" $fixed tails2 --batches 2048
```

For the original series use 12 ms and 1,024 batches. The [tail
driver](measure_tails.py) alternates process order and checks the
digest of each timed executable. [The C++ program](skew.cpp) trims
the cache before each cold sample, outside the measured interval.
It primes warm runs with three batches. Each process collects the
whole-batch distribution first, then the expansion-event distribution
in a separate pass. A batch p99 cannot be derived by adding individual
event p99 values.
