# G16 · Small buffers, stable addresses and proxy access

Production code `7181a58be` on `codex/g16-stable-density`. This
report covers the complete branch at that revision. All changes are
local to the G16 worktree. The [callback study](G16_CALLBACKS.md)
documents the safety issue and the reason for another iteration.

**Outcome.** At 65,536 default owners the sum of creation and
destruction fell 16.73% cold and 46.06% on the third pass versus
G15. Both won 24/24 pairs. Against movable G14 slots, the same
fixed-address default still took 139.90% longer cold and 4.50%
longer on the third pass. Faster repeat creation did not offset
destruction, and the repeat full cycle took 19.15% longer. The
256 B explicit ceiling beat G14 in both phases and the 960 B
ceiling beat it on repeat only. Changing a maximum changes which
writes the caller can make. These results do not support silently
lowering the default.

**Memory.** At 65,536 defaults the private increment including the
index fell from 581.74 MiB on G15 to 517.73 MiB. Excluding the index,
the two private deltas are within 0.12 MiB. A 256-byte explicit limit
reduced the total to 36.67 MiB. The addresses remain stable up to
the declared maximum. The gains with explicit small limits address a
different requirement from having every owner ready to grow to 4 MiB.

**Against earlier G16 code.** Comparing directly to the
[revision before control batching](results/g16n/baseline/controls_summary.csv),
regular full repeat time with 32,768 live defaults fell 14–16%,
36–37% and 70–71% with one, two and four workers. These are four
pairs per mode and worker count, including barriers.
[A separate single-thread comparison](results/g16n/baseline/revisions_summary.csv)
at 65,536 improved the repeat pair by 1.98% and full by 2.65%.
[With final trim](results/g16n/baseline/region_offsets_summary.csv)
at 69,632, including the first cold cycle, all four layouts
together improved by 0.81% off and 7.45% on. The control comparison
against the [callback checkpoint](results/g16n/controls_summary.csv)
had smaller differences with inconsistent signs for one and two
workers. These controls separate the benefit of batching from that
of faster access.

## 65,536 simultaneously live owners

Independent [G14 pairs](results/g16n/slots/repeat_summary.csv) and [G15 or 960 B pairs](results/g16n/repeat_summary.csv). Elapsed ns per owner. Each comparison uses 24 pairs of fresh processes, evenly split across both exception modes. Each process creates all owners before writing an integer and a short string in each, checks the results, then destroys all owners. Cold is the first population. Repeat is the third. Pair counts just creation and destruction, full includes writing and checking. Time columns are independent medians. Change is the median of the per-pair ratios minus one. Negative is faster. The last column counts pairs won by the candidate.

| Reference | Limit (B) | Phase | Ref ns | G16 ns | Change | Middle 50% | Wins |
|---|---:|---:|---:|---:|---:|---:|---:|
| G15 | Default | Cold pair | 2,257.0 | 1,893.3 | −16.73% | −17.99% to −15.05% | 24/24 |
| G15 | Default | Repeat pair | 351.1 | 189.3 | −46.06% | −48.38% to −41.20% | 24/24 |
| G15 | Default | Repeat full | 468.9 | 304.3 | −35.73% | −38.66% to −31.75% | 24/24 |
| G14 | Default | Cold pair | 813.0 | 1,929.6 | +139.90% | +130.87% to +144.80% | 0/24 |
| G14 | Default | Repeat pair | 193.8 | 202.6 | +4.50% | −4.75% to +7.63% | 10/24 |
| G14 | Default | Repeat full | 274.8 | 322.0 | +19.15% | +10.90% to +26.93% | 1/24 |
| G14 | 256 | Cold pair | 211.3 | 164.8 | −22.75% | −25.92% to −20.87% | 24/24 |
| G14 | 256 | Repeat pair | 127.1 | 100.6 | −19.73% | −27.69% to −16.14% | 24/24 |
| G14 | 256 | Repeat full | 179.9 | 155.4 | −17.64% | −22.74% to −9.40% | 24/24 |
| G14 | 960 | Cold pair | 205.5 | 224.8 | +10.29% | +7.72% to +12.99% | 0/24 |
| G14 | 960 | Repeat pair | 120.3 | 105.9 | −14.72% | −18.67% to −11.47% | 21/24 |
| G14 | 960 | Repeat full | 168.5 | 156.0 | −10.73% | −15.19% to −3.70% | 20/24 |

### Where the time goes

| Default reference | Phase | Ref ns | G16 ns | Change | Wins |
|---|---:|---:|---:|---:|---:|
| G14 | Cold create | 753.8 | 1,836.0 | +146.60% | 0/24 |
| G14 | Cold destroy | 57.8 | 86.1 | +47.67% | 0/24 |
| G14 | Repeat create | 132.4 | 113.8 | −15.42% | 22/24 |
| G14 | Repeat destroy | 62.0 | 86.1 | +37.09% | 0/24 |
| G15 | Cold create | 2,113.4 | 1,812.4 | −14.15% | 24/24 |
| G15 | Cold destroy | 163.5 | 81.4 | −48.46% | 24/24 |
| G15 | Repeat create | 183.5 | 108.3 | −41.50% | 24/24 |
| G15 | Repeat destroy | 168.6 | 80.8 | −49.76% | 24/24 |

### Memory and population size

The [population series](results/g16n/mass_comparison.csv) is a separate sample. The host array is allocated before sampling. Measurements of address ranges, enabled pages and resident data pages exclude the host array and address index. The private delta includes the index, controls and other process allocations. Trim is timed after the repeat loop. A single slot and a single Stable range have different upper bounds. G14 can move and starts with 8,128 payload bytes on this default workload. A G15 or G16 default range has 4,032 payload bytes initially and a maximum of 4,194,240 bytes. Explicit limits describe the Stable runs. G14 uses the same initial request for those cases.

| Version | Owners | Limit (B) | Repeat pair ns | Address GiB | Enabled MiB | Resident MiB | Private MiB | After trim MiB | Trim ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| G14 | 65,536 | Default | 182.2 | 0.500 | 512.0 | 256.0 | 581.7 | 583.4 | 35.1 |
| G15 | 65,536 | Default | 347.1 | 256.000 | 256.0 | 256.0 | 581.7 | 70.0 | 301.9 |
| G16 | 65,536 | Default | 184.2 | 256.000 | 256.0 | 256.0 | 517.7 | 5.3 | 134.1 |
| G14 | 65,536 | 256 | 111.5 | 0.062 | 64.0 | 64.0 | 132.8 | 133.0 | 0.9 |
| G15 | 65,536 | 256 | 343.7 | 256.000 | 256.0 | 256.0 | 581.7 | 70.0 | 302.0 |
| G16 | 65,536 | 256 | 88.1 | 0.031 | 32.0 | 32.0 | 36.7 | 5.2 | 6.6 |
| G14 | 65,536 | 960 | 111.9 | 0.062 | 64.0 | 64.0 | 132.8 | 133.0 | 0.9 |
| G15 | 65,536 | 960 | 346.5 | 256.000 | 256.0 | 256.0 | 581.7 | 70.0 | 304.2 |
| G16 | 65,536 | 960 | 96.1 | 0.062 | 64.0 | 64.0 | 68.7 | 5.2 | 12.7 |
| G14 | 131,072 | Default | 188.0 | 1.000 | 1,024.0 | 512.0 | 1,099.2 | 1,108.7 | 72.7 |
| G15 | 131,072 | Default | 3,620.5 | 512.000 | 512.0 | 512.0 | 1,099.2 | 75.6 | 314.5 |
| G16 | 131,072 | Default | 2,107.6 | 512.000 | 512.0 | 512.0 | 1,035.3 | 10.9 | 140.0 |

### Repeat throughput and batch tails

[Per mode](results/g16n/mass_summary.csv), 65,536 defaults. Throughput includes access and validation. Each p99 is over the average cost per owner in a group of 64. It does not describe single-operation p99.

| Version | Exceptions | Full M owners per s | Create p99 ns | Destroy p99 ns |
|---|---:|---:|---:|---:|
| G14 | on | 3.94 | 190.6 | 121.1 |
| G15 | on | 2.12 | 607.0 | 495.3 |
| G16 | on | 3.25 | 237.5 | 339.8 |
| G14 | off | 4.20 | 182.8 | 118.8 |
| G15 | off | 2.05 | 585.2 | 528.9 |
| G16 | off | 3.42 | 239.8 | 296.1 |

## Independent workers and ownership transfer

The [worker comparison](results/g16n/workers_summary.csv) uses 32,768 owners for the third wave on 1, 2 or 4 independent workers. The final group shows wave five of a producer and consumer sharing 65,536 owners. The first worker creates the owners and the second retires them under exclusive access. The G14 slot driver does not count Stable hits.

| Version | Workers | Pair ns | Full ns | Hits | Private MiB |
|---|---:|---:|---:|---:|---:|
| G14 | 1 | 272.2 | 384.4 | — | 323.1 |
| G15 | 1 | 324.9 | 493.5 | 32,768 | 323.5 |
| G16 | 1 | 209.3 | 339.2 | 32,768 | 259.7 |
| G14 | 2 | 151.9 | 250.7 | — | 327.1 |
| G15 | 2 | 212.4 | 368.8 | 32,768 | 323.6 |
| G16 | 2 | 134.0 | 217.3 | 32,768 | 259.7 |
| G14 | 4 | 220.3 | 349.5 | — | 327.1 |
| G15 | 4 | 200.4 | 371.8 | 32,768 | 323.6 |
| G16 | 4 | 71.2 | 114.9 | 32,768 | 259.6 |
| G14 | Transfer | 185.6 | 317.6 | — | 585.7 |
| G15 | Transfer | 7,189.4 | 7,380.6 | 0 | 1,101.6 |
| G16 | Transfer | 234.0 | 393.3 | 65,536 | 519.3 |

## Ordinary access and growth

[All matched measurements](results/g16n/summary.csv) used six turns at four link offsets per mode, 24 paired comparisons for each baseline. Each cell shows exceptions off and on, in that order. ns per operation or per complete batch where a count is given.

| Case | G15 ns | G16 ns | vs G15 | vs main |
|---|---:|---:|---:|---:|
| `read` | 1.517 / 1.514 | 0.761 / 0.760 | −49.96% / −49.87% | −51.99% / −49.74% |
| `write` | 1.642 / 1.609 | 0.665 / 0.664 | −59.44% / −58.47% | −90.12% / −89.59% |
| `read_write` | 2.094 / 2.080 | 1.299 / 1.303 | −38.25% / −38.44% | −82.11% / −82.09% |
| `cached_read` | 0.385 / 0.385 | 0.384 / 0.388 | −0.51% / −0.15% | −0.91% / −0.20% |
| `cached_write` | 0.386 / 0.386 | 0.381 / 0.385 | −1.11% / −0.21% | −1.72% / −0.60% |
| `short` | 3.866 / 4.015 | 4.250 / 4.278 | +11.53% / +8.09% | −48.83% / −53.99% |
| `lifetime` | 35.5 / 37.7 | 33.0 / 36.0 | −7.20% / −4.97% | −24.16% / −19.74% |
| `one_write` | 62.2 / 64.6 | 37.9 / 41.9 | −39.96% / −35.57% | −54.37% / −45.80% |
| `hot_proxy` | 4.314 / 4.218 | 1.374 / 1.425 | −68.18% / −66.45% | −72.92% / −71.90% |
| `hot_edit` | 5.804 / 5.503 | 5.815 / 5.436 | +0.12% / −0.16% | −5.78% / −6.72% |
| `hot_str64` | 9.567 / 9.673 | 5.450 / 5.450 | −42.92% / −43.69% | −45.15% / −54.56% |
| `append16` | 505.4 / 478.6 | 410.4 / 379.7 | −18.96% / −20.28% | −51.00% / −98.67% |
| `default16` | 461.5 / 447.9 | 363.2 / 348.3 | −21.02% / −22.28% | −35.83% / −32.90% |
| `default200` | 4,647.0 / 4,469.1 | 3,658.3 / 3,463.8 | −21.66% / −22.33% | −51.92% / −98.37% |
| `reserve2048` | 1,094.0 / 1,137.9 | 1,063.3 / 1,069.7 | −2.62% / −6.20% | −45.80% / −76.35% |
| `reuse64` | 55.9 / 50.8 | 56.4 / 50.6 | +0.93% / −2.74% | −16.02% / −64.79% |
| `wire` | 2,069.6 / 2,006.3 | 2,005.5 / 2,041.9 | −1.16% / +1.81% | −7.46% / −89.91% |

### Tail latency of interleaved growth

The [longer growth test](results/g16n/tail_long_summary.csv) measured event and full-batch tails separately across 32 process pairs per row. Values are medians of p99 in µs. Individual expansion events have 100 ns timer granularity on this machine.

| Exceptions | Pattern | G15 event | G16 event | Change | G15 batch | G16 batch | Change |
|---|---:|---:|---:|---:|---:|---:|---:|
| off | even_cold | 1.50 | 1.50 | +0.00% | 36.55 | 36.15 | −0.69% |
| off | skew_cold | 1.50 | 1.50 | +0.00% | 28.40 | 25.05 | −3.67% |
| off | even_warm | 0.20 | 0.20 | +0.00% | 10.20 | 10.10 | −1.94% |
| off | skew_warm | 0.30 | 0.30 | +0.00% | 11.50 | 11.15 | −2.19% |
| on | even_cold | 1.40 | 1.40 | +0.00% | 33.85 | 33.25 | −8.30% |
| on | skew_cold | 1.50 | 1.50 | +0.00% | 25.60 | 25.35 | +0.21% |
| on | even_warm | 0.20 | 0.20 | +0.00% | 10.20 | 10.10 | −1.95% |
| on | skew_warm | 0.30 | 0.30 | +0.00% | 11.20 | 11.30 | +1.38% |

## Other populations and limits

* [Against the callback checkpoint](results/g16n/before_revisions_summary.csv)
  the default repeat pair improved by 1.80% and full by 4.81% in
  this independent series. At 69,632 live owners over 48 cycles,
  [including the final trim](results/g16n/region_offsets_summary.csv),
  median paired changes were +0.19% off and +0.54% on. Both versions
  had 3,080,239 hits and 262,097 misses in the [unshifted test](results/g16n/region_reuse_summary.csv).
  At 131,072 live defaults, the [cache counters](results/g16n/mass_mem.csv)
  imply 65,535 misses per repeat. This saturation cost matters even
  when the smaller warm workload fits.
* [Mixed workloads](results/g16n/mixed_summary.csv) show the effect of
  finding a cached maximum even when it is not the last one returned.
  Alternating default and 960 B cost 7,017 ns on G15, 248 ns on G16
  and 156 ns on G14 per repeat pair. Grouping the same limits cost
  1,337, 133 and 145 ns respectively. With 960 and 961 B alternating
  the costs were 6,983, 129 and 143 ns.
  [Against the callback revision](results/g16n/mixed_offsets_summary.csv)
  across four placements the grouped pair improved 11.39% and the
  alternating default and 960 B pair regressed 2.30%. Alternating
  960 and 961 B regressed 4.83%. The four-limit pair changed by +0.46%.
  Changing root acquisition can affect layout in a driver where
  measured creation and destruction themselves never select a member.
* [Under light use after a burst](results/g16n/after_peak_summary.csv),
  the single-owner loop took 47.8 ns per owner. The earlier burst
  still left 252 MiB enabled in the host cache and 511 MiB of private
  delta at the sample. A warm cache retains memory by design.
  Explicit trim releases idle mappings on the calling thread.
* [Repeated reads](results/g16n/summary.csv) improved ~50% against
  G15, writes 58–59%, proxy increments 66–68%, 64-byte overwrites
  43–44% and 16-record default batches 21–22%. Reserved integer
  batches improved 2.62% and 6.20% off and on. The 64-element
  reuse case changed by +0.93% and −2.74%. The most important
  remaining common regression is a 3/5-byte overwrite loop at
  +11.53% and +8.09% versus G15. This is 0.38 and 0.26 ns per
  write in independent medians. It still beat main by 49–54%.
  See [the variable length driver](inline_replace.cpp) for the
  additional single-length and randomized checks.

## Why a first page costs so much

[The Windows test](stride.cpp) commits 32,768 distinct pages in a
shared reservation. It has no XBuffer owners, safe proxies, string
fields, control pool or cache. It commits the pages, samples process
counters, touches them, then repeatedly writes offsets 56, 64 and
128 of every page. [Raw phase data](results/g16n/stride.csv).
The first two columns of time come from a single sweep. The final
time is the median over seven sweeps. This is a mechanism check,
separate from the paired process measurements.

| First-page spacing | Commit ns/page | First touch ns/page | Hot writes ns/page | Private at commit MiB | Working set after touch MiB |
|---|---:|---:|---:|---:|---:|
| 4 KiB, one call per page | 286 | 362 | 19.7 | 128.25 | 128.02 |
| 4 KiB, one call in total | 2 | 366 | 21.4 | 128.25 | 128.02 |
| 4 MiB, one call per page | 933 | 809 | 39.2 | 256.51 | 128.03 |

The extra private charge already appears at commit, while the additional
working set is below 0.04 MiB. The spacing is consistent with an
extra 4 KiB of sparse address translation costs per owner. Windows
[process counters](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex)
measure the aggregate. They do not establish which individual kernel
allocations account for every byte. At 4 MiB spacing the two cold
phases alone took 1,742 ns per owner. That exceeds the measured G14
default pair. Seven repeated sweeps also show why a fully populated
pool can still cost more during traversal.

There is a constraint on packing. Every default payload can grow
forward in its own continuous range to its maximum without disturbing
another owner. If two such ranges overlap, valid simultaneous writes
near the maximum can target the same address. The default first pages
therefore cannot be placed at 4 KiB intervals in this model. Reserving
a group at once saves reservation calls. It does not allow one dense
commit of just the separated first pages. The experiments establish a
cost on this host, not a universal lower bound for all VM techniques.
See the [section trial](G16_MIXED.md#testing-another-windows-allocation-mechanism),
[prefetch experiments](G16_HANDOFF.md#other-experiments-before-changing-the-cache)
and [assessment of locked pages](G16_CALLBACKS.md#what-consumes-the-memory).
There is no hidden prewarming, background allocation or timing exclusion
for the first population.

### What the branch changes

* The [Win64 owner index](../../xbuffer_slot_storage.hpp) allocates
  sparse leaves on demand. In [12 fresh processes per version](results/g16n/first.csv)
  first creation added a median 28 KiB of private charge here,
  65,672 KiB on G15 and 69,768 KiB on G14. Median first creation
  times were 30.4, 24.8 and 43.2 µs respectively. This is largely a
  one-time memory saving. Dividing it by a small population can be
  misleading.
* [Stable](../../xbuffer_virtual_memory.hpp) amortizes default
  reservation calls over groups of 16 ranges on eligible Windows x64
  hosts. An explicit small maximum allows several fixed nonoverlapping
  slices on the same page. Both use the same growth and invalidation
  rules. A grouped reservation may be held by a single survivor.
  [Scattered retirement](results/g16n/scattered.csv) and [reservation
  groups](results/g16n/groups.csv) measure the effect.
* The idle mapping cache retains one local hot entry and has a shared
  budget of up to 256 MiB enabled and 256 GiB mapped for additional
  batches on this host. Mixed requests can reuse other matching heads.
  [Surplus transfer](G16_HANDOFF.md) allows another thread to claim
  batches. [The control pool](G16_CONTROL.md) amortizes synchronization
  over up to 64 aligned controls while keeping old lineage storage safe.
  [Inventory tests](results/g16n/retention.csv) include explicit trim.
  Trimming mappings still leaves reusable controls and index storage.
* The [usage guide](../../docs/USER_GUIDE.md) distinguishes initial
  capacity from a maximum. For example, `XBuffer<Small>::create(256)`
  keeps the full default. Use `XBuffer<Small>::create(256, stable(960))`
  only when 960 B is an acceptable hard limit including arena and
  expansion overhead. The 72-byte test images use 4.5 MiB in 65,536
  owners. Their share of enabled pages is 1.76% for default, 7.03%
  with a 960 B limit and 14.06% with a 256 B limit. An automatic write
  never raises the maximum or silently moves the payload.

## Separating the compiler effects

The [previous experiment](G16_CALLBACKS.md) showed that allocating
the first proxy control is a callback boundary. A handler can replace a
typed root in situ. Any optimization has to check the current root after
that boundary. In particular it must never use an offset saved from
a different schema or create a control for an initial type mismatch.
This experiment retains the reentry tests. It changes neither reference
invalidation nor the wire format.

The [ordinary loop](ordinary.cpp) takes a fresh proxy each iteration
and uses a compiler barrier. Its cached variants acquire once. The
first lookup of the loop has already completed when timing repeated
access. The [first screen](results/g16n/lookup.csv) reproduced the
slowdown with identical work on 22 source variants. In the table the
numbers are median ns per operation, off / on. Four code placements
each run three times. All safe variants keep the post-callback check.

| Change from the callback checkpoint | Read | Write | Short overwrite |
|---|---:|---:|---:|
| Earlier code before callback fix | 1.62 / 1.52 | 1.55 / 1.61 | 4.12 / 3.97 |
| Callback checkpoint | 4.59 / 4.66 | 4.45 / 4.51 | 5.89 / 6.05 |
| Force inline the wrapper | 4.59 / 4.72 | 4.42 / 4.51 | 5.89 / 6.07 |
| Outline the wrapper | 1.69 / 1.69 | 1.71 / 1.70 | 4.22 / 4.19 |
| Outline wrapper and separate slow resolution | 1.13 / 1.14 | 1.15 / 1.14 | 3.48 / 3.41 |

The final row looked attractive on the ordinary loop. With defaults
and 960 B alternating, the [full cycle](results/g16n/lookup_layout.csv)
rose from 340 to 434 ns with exceptions enabled and from 358 to 393 ns
without them. This workload acquires the first proxy of every owner.
The [integer driver](results/g16n/lookup_scan.csv) separately tested
the repeat path with and without room for the entire population in
the cache. Comparing only the read loop would have missed the problem.

### Copying the anchor

An anchor is a pointer to the control and an observed version. Copying
it must preserve both, including an old version after invalidation.
The library already has `Anchor::copy()` for this purpose. In the
[second screen](results/g16n/copies.csv), using it in the base
constructor or selecting a member reduced reads to about 1.0 ns and
writes to 0.85–0.86 ns. Constructing an anchor explicitly at the root
alone still took 4.6 ns per read. Changing the point of the copy
mattered. The source of the type check and the conditions under which
it runs were identical in this comparison.

In the `cb` unpadded exceptions-off image, the disassembly of
`fields<0>` at `0x140003a9a` loads the version in a general register,
then compares it directly at `0x140003aca`. The two stack stores,
combined vector reload and shift from the callback checkpoint are
gone on that path. The fallback resolver call remains at
`0x140003a90`. The observation supports temporary materialization as
an explanation. The timings do not distinguish CPU stall types.

A [mass test](results/g16n/copies_layout.csv) also exposed a cost of
relying on this change alone. With exceptions off and 65,536 owners,
the same two variants took 145 and 138 ns per repeat creation, versus
107 ns at the callback checkpoint. In the [other driver](results/g16n/copies_scan.csv)
the integer workload at that population stayed close. In the mass test
the proxy work runs after creation. This is consistent with the
[relative placement experiments](G16_PLACEMENT.md). It does not
demonstrate that the copy executes while creating the owners.

### Keeping uncommon schema resolution separate

The [third screen](results/g16n/split.csv) isolates an ordinary
verified root from the complete dynamic validation path. With the
original aggregate copy, moving the dynamic logic out of line by itself
still took 4.35–4.48 ns per read. Combining it with the anchor copy
took 0.76–0.79 ns. All three screens used the same four placement
offsets with both exception modes. Only the independent production
runs below are used for conclusions on the chosen revision.

## Reliability

At the [proxy entry point](../../xbuffer_buffer.hpp), keep the
check for a bound type in the immediate path. Move only the fallback
that checks permission, named schema and storage into a separate
function. [RefBase](../../xbuffer_proxy.hpp) calls the existing
`anchor.copy()` so construction preserves the control address and the
version observed by the caller. The implementation is variant `za` in
the screens. It adds no cache state, architecture-specific proxy mode
or version exemption.

* [Ownership tests](../../tests/test_owner_identity.cpp) exercise
  allocation failure, same-address root replacement during allocation,
  nested acquisition and scoped access. The [proxy test](../../tests/test_proxy_limit.cpp)
  now copies a stale root **after** reset and selects scalar, string
  and vector members. Replacing the constructor copy in an isolated
  build with a fresh `Anchor(anchor.ctl)` failed this exact check.
  The selected build rejected all three stale members. Copying the
  current version would silently retarget an old proxy.
* MSVC C++20 Release passed 346/346 CTest cases. Additional runs
  exercised the single header, cache disabled, Clang-cl, hardened
  configurations and MSVC ASan. With both exception settings, the
  ASan comparison covered 100,000 mixed steps including 4,498 aborts
  and 298 reloads, plus 80,000 stress operations with 8,907 undo
  operations and 1,056 syncs. Six-worker tests checked 624,240 operations
  over 18 waves per mode. Additional checks ran 50,000 mixed limit
  replacements per mode. No spare budget remained charged on exit.
* [18 growth traces](results/g16n/growth.csv) matched G15. Across
  [48 pressure cases](results/g16n/pressure.csv) the only difference
  was rounded reserved capacity in 12 bounded cases, 65,472 instead
  of 53,184 B. At a 48 KiB logical boundary with nine interleaved
  fields the balanced workload completed 1,038 writes and the
  80% hotspot workload 1,322 writes. The two did 55 and 52 local
  moves and copied 39,246 and 21,762 bytes. Both had zero whole
  relocations, zero whole-buffer copy bytes and zero implicit layouts.
  Five logical increases and four accessible prefix increases were
  counted separately. Longer-run growth event p99 had zero median
  paired change in all eight configurations.
* These are Windows x64 results. There was no TSan, ARM64, 32-bit,
  non-Windows, C++26 or privileged AWE validation.

## Replay

Windows x64, i9-13900K, MSVC 19.44, C++20 Release, static runtime.
Use separate output directories for each experiment. Reproduce the
[control study](G16_CONTROL.md#verification-and-replay) with the
callback revision `85df9b433` as the adjacent reference and the
headers at the top of this document for the candidate. The direct
pre-batching comparison uses `84aafcd00`. Both builds use the same
current drivers. No earlier sample is pooled with a new timing.
G14 and G15 use `b47043cb6` and `562a88fa8`. Main is `a1a4bd1eb`.
The unpadded and three shifted link images are compared within the same
mode, workload and placement. Official timed processes run serially.
The executable checks the outputs before reporting times.

### Selection experiments

The diagnostic changes below were applied to copies of the callback
headers. Compile [ordinary.cpp](ordinary.cpp) and [common.cpp](common.cpp)
with `/O2 /MT /std:c++20 /DNDEBUG /Zc:preprocessor /permissive- /bigobj /utf-8 /FAcs`
and either `/EHsc` or `/EHs-c- /D_HAS_EXCEPTIONS=0 /DXBUFFER_NO_EXCEPTIONS=1`.
Use the same pad objects as [owner_layout.py](owner_layout.py) and
`/MAP`. The first ordinary screen uses 9 ms per operation group and
three turns. Subsequent ordinary screens and common use 7 ms and two
turns. The replay checks all eight or 21 batch sizes and checksums,
randomized order, reverse turns, elapsed time and repetitions. Timing
rows count entire batches. The median uses elapsed / reps / batch.

* `older` is `bce853f07`, `safe` is the callback checkpoint.
  For the first screen, `n` outlines `ref`, `i` forces it inline and
  `v` forces the verified lookup inline. Prefix `f` outlines the
  first control allocation and preflight. `s` and `r` outline the
  original resolution if the control is absent. `s` also takes the
  outlined path when the type key misses. `b` resolves first, then
  rechecks only when acquiring a control. `q` always preflights.
* In the second screen `ca` copies the anchor through `copy()` in
  the base constructor, `cb` at member selection, `cc` spells the
  constructor copy with `Anchor::make` and `cd` constructs a fresh
  anchor with it at the root. `e` handles a type-key miss out of
  line, testing the key again after first acquisition. `d` uses an
  early key check only before first acquisition. `p` checks control
  absence before preflight, `m` separates both null tests. `h` enters
  a conditional acquisition block for either a missing control or
  a key miss. Both `p` and `h` inline the lookup. Suffix `n`
  outlines the wrapper, `a` adds the constructor copy.
* In the third screen `z` separates dynamic validation from the typed
  check. `w` also separates the control and pointer null checks.
  `y` and `x` force inline the verified lookup in those two cases.
  `k` adds a key comparison on first use before preflight with the
  original lookup. Suffixes `a` and `b` use the corresponding anchor
  copy from the second screen. [Common results](results/g16n/common_screen.csv)
  include fresh owners, repeated proxy and scoped access, string
  operations, reserved writes, growth and serialization.
* Each [mass screen](results/g16n/split_layout.csv) uses the same
  flags with `/DDENSITY_STABLE`. Add `/DMIXED_LIMITS` for cases 1 and 4.
  Run three cycles with 65,536 defaults, 32,768 alternating or
  32,768 grouped 960 B and default limits. Medians exclude cycle 0.
  Each [integer screen](results/g16n/split_scan.csv) runs ten cycles
  with 65,536 and 69,632, then one trim. The selection measurements
  have limited repeats. Use formal results to judge the final code.

### Checking the saved data

```powershell
$b = "bench/varlen"
$r = "$b/results/g16n"
python -B "$b/check_access.py" $r
python -B "$b/check_ranges.py" $r
python -B "$b/check_mixed.py" $r
python -B "$b/after_peak.py" $r --check
python -B "$b/control_pool.py" "$r/baseline" --check
python -B "$b/region_offsets.py" "$r/baseline" --check
```

The [screen replay](check_access.py) contains the exact variant
sets and turn schedules. These commands check saved results and
do not replace compiling the headers and exercising the APIs.
