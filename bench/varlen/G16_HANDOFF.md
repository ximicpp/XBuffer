# G16 · Small Stable owners returned on a different thread

Windows x64, C++20, MSVC 19.44. Compare G14 slots at `b47043cb6`,
G15 Stable at `562a88fa8`, the [previous G16](G16_HOT.md) at
`5184d601e` and the headers at `c07b44692`. The previous code revision is
`18154a168`. All timings below run one process at a time.

With 65,536 default owners created on one thread and destroyed on
another, reusing full idle batches cut the fifth creation and destruction
pair from 4,299 to 255 ns per owner. Private growth while live fell
from 1,032 to 519 MiB. The first wave still needs its sparse pages.
The single-thread default still trails the G14 slots cold and warm.
An integer-only workload above the spare budget also exposed an
exception-enabled regression against the previous G16.

## Reproducing the ownership problem

The process already limited the total of spare batches across threads.
Only the thread destroying the owner could reuse a mapping in its
cache. A producer and consumer can both live indefinitely. Let one
thread create 2,048 owners, write an integer and a string in each, and
hand over exclusive use. Have another verify and destroy all of them.
Repeat eight times. Previously the producer missed on every request
and the consumer held 16,384 mappings. The actual working set was
2,048. The 65,536-owner case filled the budget on the first wave.
Every subsequent wave paid for new pages and released almost all of
them while the previous generation sat idle.

### Design

A thread can now make a full 128-owner batch available to a matching
miss when it needs another batch. The heuristic counts eligible returns
relative to acquisitions since trim. Each transfer offer discounts 128
returns. This protects locally used batches even when a small burst
repeatedly consumes and refills the same spare or a full cache refuses
to allocate a second descriptor. Counting attempts to extend a batch
gave false positives in both situations.

* The global list holds batches of one exact maximum at a time.
  A relaxed atomic reports that maximum as a hint. A mutex protects
  the list itself. Every claim rechecks under the lock. Both endpoints
  transfer only a list link. An owner, page or proxy is never copied.
* A batch keeps its original budget charge until it is drained or
  discarded. The single hot mapping and partially filled batches
  remain private. The existing 256 MiB open and 256 GiB mapped spare
  limits apply. No background threads or additional page commitments
  are required by the exchange.
* The sender records its identity as an integer in the batch. No other
  thread dereferences the sender. Under the lock, either a claim detaches
  a batch or sender trim or exit detaches it for local destruction.
  Statistics use the same lock when counting open offers. VM calls,
  allocation, deletion and payload access take place outside that lock.
* Reserve failure leaves the offer with its sender. Preparation failure
  after a claim drops the failed mapping. The remaining entries are
  available to the new thread. Their previous owners have already
  cleared the host pointers and invalidated the old controls.
* The new mechanism transfers idle storage only. It changes no live
  owner, exposure of native references, proxy validation, growth
  policy or wire layout. Explicit pools retain independent ownership.
  A fresh default still reserves 4 MiB including a 64 B header and
  opens one page. Automatic growth keeps the fixed base.
* This is opportunistic. A short stream may never fill a batch, an
  unrelated maximum can occupy the exchange and an active local stack
  can prevent a claim. A single hot entry and the final batch can stay
  local. An application requiring its own sharing policy can still use
  a dedicated `XBufferPool`.

[Regression tests](../../tests/test_proxy_limit.cpp) exercise partial
refills, a one-descriptor budget, exact maximum matching, rejected
reserve, failed preparation, clearing stale contents, proxy validity,
survival of a claimed mapping after the sender trims and charge release.
Both exception configurations rejected the old implementation on the
new handoff test and rejected each erroneous accounting prototype on
the local retention test.

## Two workers sharing exclusive use

The [driver](owner_workers.cpp) rotates the four builds, reversing
order with exception mode. Each handoff row has eight fresh processes.
The controller on logical CPU 8 measures barrier-to-barrier times with
workers on CPUs 6 and 4. Creation and the two writes run on one worker.
Verification and destruction run on the other. No owner has concurrent
readers or writers. Total includes **all** cycles and final trim and
excludes thread startup and memory queries. Each phase includes
synchronization. Pair is creation plus destruction. Each column is
its own median. Private growth includes the dynamic lookup and excludes
the host array.

[Summary](results/g16j/workers_summary.csv) from [all phases](results/g16j/workers.csv).
Times per owner are ns. Private is MiB at the last live sample. Total
is ms per run. The G14 allocator has no Stable hit counter.

| Owners × cycles | Build | First pair | Last pair | Last full | Last hits | Private | Total |
|---|---|---:|---:|---:|---:|---:|---:|
| 2,048 × 8 | G14 | 959 | 128 | 248 | — | 84.4 | 8.5 |
| | G15 | 2,474 | 2,766 | 3,597 | 0 | 194.3 | 151.3 |
| | Previous G16 | 2,213 | 2,231 | 2,626 | 0 | 128.8 | 86.4 |
| | G16 | 2,873 | 165 | 237 | 2,048 | 17.4 | 26.8 |
| 32,768 × 4 | G14 | 908 | 223 | 376 | — | 327.1 | 99.6 |
| | G15 | 2,521 | 7,465 | 7,679 | 0 | 843.0 | 1,015.5 |
| | Previous G16 | 2,135 | 4,443 | 4,679 | 0 | 773.6 | 615.1 |
| | G16 | 2,142 | 289 | 512 | 32,768 | 260.3 | 214.6 |
| 65,536 × 5 | G14 | 851 | 203 | 317 | — | 585.7 | 188.8 |
| | G15 | 2,498 | 7,150 | 7,365 | 0 | 1,101.6 | 2,434.1 |
| | Previous G16 | 2,100 | 4,299 | 4,509 | 0 | 1,032.5 | 1,501.9 |
| | G16 | 2,106 | 255 | 513 | 65,536 | 519.3 | 442.1 |
| 32,768 × 4, 960 B | G14 | 247 | 136 | 225 | — | 102.7 | 43.7 |
| | G15 | 2,454 | 7,599 | 7,841 | 0 | 843.0 | 1,003.5 |
| | Previous G16 | 266 | 240 | 322 | 0 | 132.6 | 77.8 |
| | G16 | 244 | 137 | 204 | 32,768 | 34.9 | 42.9 |

At 65,536 defaults the previous consumer held a complete working
set while the producer built another. Reusing the same committed
storage removed about 513 MiB at the last live observation. After
destruction, the two G16 versions retained similar amounts (519.5 and
519.3 MiB private). The new build took 157 ms to trim and retained
6.1 MiB. After the first wave there were 65,408, 65,536, 65,408 and
65,536 hits. The alternating shortfall is the locally retained tail.
At 2,048 owners the new build kept 2,176 idle after eight waves.
The first wave there regressed against both Stable controls, with
substantial synchronization variance. The new build still trails
G14 in default total cost at all three scales.

### Independent workers

A separate run splits 32,768 owners evenly across persistent workers.
Each worker writes, checks and destroys its own group. For four workers
add CPUs 2 and 0. Ten fresh processes per configuration. Each column
is time divided by total owners, in ns. The last column isolates the
first commit and touch of sparse pages, omitting reservation. It runs
without any buffer objects or pooling.

| Workers | G14 cold pair | G15 cold pair | G16 cold pair | G14 third pair | G15 third pair | Previous third pair | G16 third pair | VM first activation |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 906 | 2,538 | 2,150 | 281 | 400 | 269 | 268 | 1,762 |
| 2 | 921 | 5,402 | 2,039 | 297 | 281 | 199 | 222 | 1,786 |
| 4 | 980 | 7,892 | 2,511 | 270 | 224 | 190 | 196 | 2,187 |

All the Stable builds hit on every subsequent request here. Third
pair time increased against the previous G16 with two and four workers.
Corresponding full times fell from 442 to 417 and 451 to 442 ns.
The VM-only decommit median rose from 2,200 to 3,764 ns going from
one to four workers. Concurrent cold activation did not recover the
gap with the slots on this host. No internal worker pool was added.

## One thread owning all the buffers

[Matched work](results/g16j/mass_comparison.csv) in ns per owner,
after initializing the lookup. Cold is the first cycle. Repeat is the
third. A pair is creation plus destruction. Full adds writing an integer
and a short string and checking them. Each column is a separate median
of 12 timing runs, six per exception setting. Process private deltas
in MiB include dynamic lookup and exclude the preallocated host array.
Memory was sampled separately, once per mode. G14 defaults may move
and have a 64 MiB payload limit. The explicit controls use the same
256 B initial request and hard maximum on all three revisions.

| Live | Maximum | Build | Cold pair | Repeat pair | Full repeat | Private MiB |
|---:|---|---|---:|---:|---:|---:|
| 2,048 | Default | G14 | 760 | 104 | 130 | 80 |
| 2,048 | Default | G15 | 2,431 | 143 | 184 | 80 |
| 2,048 | Default | G16 | 2,106 | 89 | 128 | 16 |
| 65,536 | Default | G14 | 865 | 202 | 279 | 582 |
| 65,536 | Default | G15 | 2,480 | 395 | 530 | 582 |
| 65,536 | Default | G16 | 2,000 | 215 | 364 | 518 |
| 131,072 | Default | G14 | 880 | 213 | 295 | 1,099 |
| 131,072 | Default | G15 | 5,168 | 4,002 | 4,169 | 1,099 |
| 131,072 | Default | G16 | 3,368 | 2,480 | 2,635 | 1,035 |
| 65,536 | 256 B | G14 | 230 | 138 | 197 | 133 |
| 65,536 | 256 B | G15 | 2,494 | 394 | 529 | 582 |
| 65,536 | 256 B | G16 | 178 | 111 | 170 | 37 |
| 65,536 | 960 B | G14 | 228 | 140 | 200 | 133 |
| 65,536 | 960 B | G15 | 2,489 | 400 | 539 | 582 |
| 65,536 | 960 B | G16 | 253 | 127 | 192 | 69 |

* **Cold.** At 65,536 defaults creation alone took 1,904 ns against
  800 ns on G14. In the [VM spacing sweep](results/g16j/stride.csv)
  32,768 pages spaced 4 MiB apart in one reservation took 992 ns each
  to commit and 857 ns to touch. Dense pages committed in one call
  took 2.3 and 386 ns. Individual commitments of the dense pages
  cost 287 ns. These are component samples and do not establish
  an absolute lower bound. The [first creation](results/g16j/first.csv)
  in a new process including lookup setup took 33 µs and added 28 KiB
  of private commit here. G15 took 27.1 µs and about 64 MiB, G14
  46.35 µs and about 68 MiB. Each had 12 fresh processes.
* **Memory.** The spacing sweep's 128 MiB of data cost 256.5 MiB
  in process private commit at the default spacing and 128.25 MiB
  densely. The difference was present before writing. That is consistent
  with sparse translation overhead. The process counters cannot identify
  individual kernel allocations. At 65,536 defaults G16 reserves 256 GiB,
  commits 256 MiB and has 256 MiB resident for 4.5 MiB of used images
  (1.76% of data commitment). The sparse index saves about 64 MiB
  versus G15. Trimming takes 150 ms and leaves 5.35 MiB private growth
  versus 319 ms and 69.98 MiB on G15. G14 trims in 37 ms and keeps
  512 MiB committed. A guaranteed maximum of 256 B lets the same
  mechanism use 512 B fixed slices and reach 14.06% utilization. The
  maximum must cover all metadata and growth slack. The allocator
  cannot infer it from a 72 B image.
* **Reuse.** At 65,536 defaults, third-cycle creation took 119 ns on
  G16 and 137 on G14. Destruction took 100 and 65 ns. [Full throughput](results/g16j/mass_summary.csv)
  reached 2.67–2.78 million per second across modes, versus 3.53–3.66
  for G14 and 1.83–1.99 for G15. Creation p99 was 269–298 ns versus
  213–220 and 1,026–1,088 respectively. These are 64-owner batch
  averages. Individual latency can differ. At 131,072 defaults only
  65,537 fit the budget including the single hot entry. Repeated
  commitment and decommit dominate that workload. No amount of
  exchanging existing batches adds capacity.

The [separate repeated test](results/g16j/repeat_summary.csv)
alternated adjacent processes for 24 pairs per phase at 65,536 owners.
Default creation plus destruction against G15 improved by 17.34% cold
and 41.10% on repeat, with 24 wins each. At 960 B the comparison
was with G14. G16 trailed by 11.48% cold (0 wins) and led by 8.72%
on repeat (23 wins). Each percentage is the median of paired changes.

[Paired directly with the previous G16](results/g16j/before_revisions_summary.csv),
the new default pair changed by −1.09% cold and −1.82% on repeat.
Only 14 out of 24 pairs were faster in each phase. Repeat creation
rose by 1.05%, destruction fell by 10.22% and full repeat time fell
by 1.19%. At 960 B the pair changed by −0.17% cold and +0.66% on
repeat. The raw comparison driver uses the older labels `grouped`
and `range` for previous and current respectively.

[Relinking the same objects](results/g16j/layout.csv) gave eight
configurations including the two exception settings. For each one
we took the median over 12 warm observations. Across those medians,
default pair time changed from 222.2 to 225.2 ns. The range narrowed
from 215–262 to 213–227 ns. The slowest destruction dropped from
137 to 106 ns, but median creation rose from 117.6 to 123.3 ns
and full time from 364.5 to 371.7 ns. At 960 B the pair moved from
124.0 to 127.3 ns. The adjacent production and relink results support
a smaller worst-case default return cost on this machine, with some
regressions in other layouts.

### Mixed populations

[32,768 owners](results/g16j/mixed_summary.csv), third cycle. The
first three timing columns are creation plus destruction in ns per owner.
The last two are [paired changes](results/g16j/mixed_offsets_summary.csv)
against the previous G16 in an independent run. Each pattern has
eight original pairs and 32 relinked pairs. Negative changes are faster.

| Limits | G14 | G15 | G16 | Original | Four layouts |
|---|---:|---:|---:|---:|---:|
| Default and 960 B alternating | 196 | 7,377 | 294 | −1.95% | −0.22% |
| 960 B and 961 B alternating | 182 | 7,357 | 169 | −5.14% | +3.26% |
| Four alternating | 192 | 7,477 | 259 | −5.10% | −0.59% |
| Half 960 B then half default | 174 | 1,474 | 169 | +6.64% | +1.46% |

The blocked pattern won only two original pairs and 15 relinked pairs.
The 960 and 961 B pattern won all original pairs and only 11 relinked
pairs. Alternating full-size and small reservations still costs more
than G14. These workloads retain the [earlier mixed-cache benefit](G16_MIXED.md)
over G15, with some local regressions versus the previous G16.

## Sustained use over the spare budget

The [index comparison](results/g16j/region_reuse_summary.csv)
uses `5d2c7adce` before improved address reuse. The [adjacent
comparison](results/g16j/direct/region_reuse_summary.csv) uses the
immediately previous G16. Both run eight processes per revision for
each case. The work includes an integer write, readback, destruction
and trim. The 69,632-owner case trims only at the end. The other
two trim on every cycle. Time is ns per owner including trim. The
two runs have separate controls.

| Live × cycles | Limit | Index control → G16 | Last leaves | Trimmed private KiB | Adjacent control → G16 |
|---|---|---:|---:|---:|---:|
| 8,192 × 40 | Default | 4,599 → 4,566 | 21 → 1 | 1,172 → 688 | 4,416 → 4,375 |
| 69,632 × 48 | Default | 587 → 649 | 17 → 6 | 5,796 → 5,584 | 589 → 688 |
| 128 × 256 | 64 MiB | 7,345 → 7,329 | 65 → 1 | 1,564 → 20 | 7,289 → 7,298 |

At 69,632 the adjacent comparison with exceptions enabled regressed
16.78–18.91% across four pairs. Without exceptions three pairs were
within 1.4% and one was 18.15% slower. Both builds recorded exactly
3,080,239 hits and 262,097 misses. The first cycle is cold. The next
47 each need 4,095 fresh activations. There is no net surplus to
publish. Every run ended with six leaves in the adjacent comparison.
Cache misses and additional idle storage do not explain this
regression.

[Four relinks](results/g16j/region_offsets_summary.csv) also regressed
in all 16 exception-enabled pairs, by 16.80% overall. Creation
including the integer write rose by 32.02% and destruction including
verification by 4.92%. With exceptions disabled, total time fell by
0.93% with 12 wins out of 16. Changing the link offset alone did not
remove the problem. The [raw cycles](results/g16j/region_offsets.csv)
record the actual main offsets, equal cache demand and phase costs.
This counterexample remains open on the code revision in this report.

[After a large peak](results/g16j/after_peak_summary.csv), reducing
the first worker's 65,536-owner burst to eight per cycle for 8,388,608
operations left 224 MiB open and 455 MiB of private growth versus
256 MiB and 519 MiB before idle retirement (`2db73473d`). A second
thread got 8,192 third-cycle hits against one. Including all phases
and trim, the total was 927 ms versus 1,007 ms previously, 1,347 ms
on G15 and 720 ms on G14. With the first thread still using the whole
budget, the second had only one hit. This tests different workers
using their own owners. The cross-thread handoff test moves exclusive
use between workers.

## Other experiments before changing the cache

The [VM probe](vm_open.cpp) sampled 32,768 disjoint first pages in
groups of 16 on one logical processor. The [raw results](results/g16j/vm_open.csv)
come from 12 fresh processes per case, shuffled serially. The second
pass commits each page again after a per-page decommit. Times exclude
reservation, verification and release. The only data touched on every
page are the bytes at offsets 56, 64 and 128. The touch-ahead cases
are diagnostic and do not enable pages for future users in production.

| Experiment | First commit and touch ns | Repeated commit and touch ns | First decommit ns |
|---|---:|---:|---:|
| Immediate touch | 1,758 | 1,684 | 2,267 |
| Reserve with read/write protection | 1,753 | 1,679 | 2,278 |
| Commit 4 then touch | 1,732 | 1,665 | 2,258 |
| Commit 16 then touch | 1,725 | 1,676 | 2,252 |
| Prefetch 4 | 1,908 | 1,856 | 2,267 |
| Prefetch 16 | 1,854 | 1,815 | 2,266 |
| Touch the owner word early, 16 | 1,744 | 1,672 | 2,273 |
| Read first, 16 | 1,872 | 1,812 | 2,271 |

Every configuration had about 256.5 MiB of additional private commit
and 128 MiB of additional working set with the pages live. The prefetch
calls all returned success. The [Windows prefetch contract](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-prefetchvirtualmemory)
describes a hint which can bring paged-out memory into physical memory.
It does not install the pages in the process working set. The same
number of [separate commitments](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc)
remained necessary in these tests. Waiting for the next 15 requests
was unnecessary for a single-owner API and did little for mean cost.
No background prefetch or early commitment was added.

[Changing destructor order](results/g16j/return_screen.csv) also
failed to give a broad win. A read prefetch of the first payload line
moved the warm pair from 223.5 to 222.5 ns but increased full time
from 374.6 to 382.6 ns. Moving the used-length load ahead of control
retirement raised the pair to 255.5 ns. [Deferring the length](results/g16j/defer_screen.csv)
by eight returns cost 243.6 ns versus 224.2 ns in the same run. Waiting
until reuse cost 229.5 ns. No deferred use of the old payload was adopted.

The [first handoff screen](results/g16j/handoff_screen.csv) guided
where to offer a batch. The subsequent [counter screen](results/g16j/counter_screen.csv)
included partial refill and exhaustion fixes. The chosen `apb` checks
for a surplus when extending the stack, counts eligible returns in
`put` and places that counter beside the last review count. Across eight
mode and pad combinations its warm pair median was 220.0 ns versus 217.9
for the reference. Destruction ranged from 95 to 107 ns versus 94 to
139 ns. Full time was 374.7 versus 362.5 ns. These figures guided the
choice. The independent production comparisons below include the costs
of that choice.

## Ordinary operations, growth and reliability

* Against main, [ordinary timings](results/g16j/summary.csv) were
  faster in 66 of 68 mode and workload combinations. With exceptions
  enabled, reads rose 0.96% and cached writes rose 0.02%. Against
  G15, 46 of 68 improved. Without exceptions, three 16-record writes
  regressed 2.16–3.52%. The same three improved 0.66–2.24% with
  exceptions. Reserved writes of 2,048 integers improved 1.00% off
  and 6.21% on. Short-string replacement improved 36.16% and 25.23%.
  Each comparison uses the median of 24 paired changes.
* [48 pressure cases](results/g16j/pressure.csv) matched G15 apart
  from reservation accounting on 12 explicit limits. With 48 KiB and
  nine fields the balanced and 80% hotspot cases reached 1,038 and
  1,322 writes. They moved local allocations 55 and 52 times, copying
  39,246 and 21,762 B respectively. All [18 growth traces](results/g16j/growth.csv)
  matched. Automatic Stable growth made zero whole-buffer moves and
  zero implicit layout changes. A user-initiated limit increase still
  invalidates all previous references on success and leaves them
  valid on failure.
* The [151-batch test](results/g16j/tails.csv) reported median cold
  event p99 of 3.4 µs balanced and 1.60–1.65 µs skewed. Warm events
  took 0.2 µs and 0.3 µs respectively. The paired cold whole-batch
  p99 changes against G15 were −1.81% off and +0.26% on for balanced
  and +1.51% off and −3.21% on for skewed growth.
  In the [1,024-batch control](results/g16j/tail_long_summary.csv)
  with 32 pairs per mode, balanced cold event p99 moved from 1.95
  to 1.90 µs off and stayed at 1.8 µs on. Skewed cold event p99
  held at 1.6 µs and warm event medians were unchanged. Whole-batch
  cold p99 changed by +0.19% off and +2.42% on balanced, +1.59% off
  and −1.16% on skewed. Events and full batches use separate passes.
  Both sample count and placement affect the tails. These numbers
  do not establish a consistent tail improvement.
* All 346 Release tests passed. The [existing validation](G16_RETURN.md#regression-checks)
  included ASan, both exception settings, the packaged header,
  fragmentation, synchronization, explicit raises, failure injection,
  18 page boundaries and 50,000 mixed replacements per mode.
  The [new ASan test](handoff_stress.cpp) ran 18 waves of six threads
  and 20 iterations per wave. It verified 624,240 owners per mode
  across changing maxima, reserve failures, growth, stale proxies,
  concurrent claims, sender trim, statistics and thread exit. Hits
  were 115,302 off and 114,786 on. Their exact count depends on
  scheduling. After every wave, all batch charges and offers were gone.
  ASan cannot exclude all data races. There was no ThreadSanitizer
  run. The results here are local to Windows x64 on an i9-13900K.
  Other processors, operating systems, 32-bit builds and C++26 were
  not tested in this revision.

## Reproduction

Use the [earlier build instructions](G16_HOT.md#reproduction) with
fresh directories and this revision for the candidate. Keep the same
older controls for the mixed populations, post-peak and index studies.
For the adjacent comparisons use the previous G16 at `5184d601e`.
Work in a developer PowerShell at the repository root. Set `$g14`,
`$g15` and `$before` to source roots and `$d` to an experiment directory.
Build before starting timings. Run one controller at a time.

```powershell
$b = "bench/varlen"
python -B "$b/owner_workers.py" "$d/workers" --prepare $g14 $g15 $before .
python -B "$b/region_reuse.py" "$d/regions" --prepare $before .
python -B "$b/region_reuse.py" "$d/old" --prepare $before $before
python -B "$b/owner_layout.py" "$d/pads" --prepare $before .
python -B "$b/owner_workers.py" "$d/workers" --measure "$d/workers-results"
python -B "$b/owner_workers.py" "$d/workers-results" --check
python -B "$b/region_reuse.py" "$d/regions" --measure "$d/direct"
python -B "$b/region_reuse.py" "$d/direct" --check
python -B "$b/region_offsets.py" "$d/layouts" --measure "$d/old" "$d/regions" "$d/pads"
python -B "$b/region_offsets.py" "$d/layouts" --check
```

The offset study uses only the `after` object of each region build.
Here the duplicated source argument for the old build lets it supply
that object independently of the older index control.

Build [handoff_stress.cpp](handoff_stress.cpp) with `/std:c++20 /utf-8
/Zc:preprocessor /permissive- /bigobj /fsanitize=address /MT /O1 /Zi`
and include the source root. Run with argument 18. Use `/EHsc` for
one build and `/EHs-c- /D_HAS_EXCEPTIONS=0 /DXBUFFER_NO_EXCEPTIONS=1`
for the other. The [VM-only probe](vm_open.cpp) takes the four integers
`n rw mode batch` from each even-indexed data row of the raw CSV.
Use an optimized x64 build on logical CPU 6, starting a new process for
each pair of rows. The two rows are the first and second activation
within that process.

The four diagnostic screens used the compiler settings and pad objects
from `owner_layout.py` plus `/FAcs`. Additional patterns 1 and 3 used
`/DMIXED_LIMITS`. The [replay](check_handoff.py) lists the variant order
and seeds. The first two screens used 65,536 defaults. The latter two
added 32,768 owners alternating default and 960 B or four maxima. For
each mode and pad take the median of cycles 1 and 2 across two turns.
Then take the median over the eight configurations. Variants are
diagnostics on the preceding G16 headers.

* Return screen. `p` and `w` hint a read or write at the first payload
  line. `h` reads the settled length before retiring the control.
  `e` also records the clean tail there. `r` directly resets logical
  length and `b` uses a minimum to update the zero watermark.
* Deferral screen. Only short settled Stable images with no shared
  pool qualify. Store the length offset and obtain the value by byte
  copy on reuse (`d0`), on the next save (`d1`) or on the fourth,
  eighth or sixteenth entry, falling back to reuse when necessary.
  `w` adds a read hint and `t` also defers on the first return.
* Handoff screen. Offer on extending a batch (`add`) or on filling it
  (`full`). `acut` and `cut` allow ordinary inlining of the offer,
  `asplit` and `split` move the hint into the out-of-line claim.
  `cold` allows ordinary claim inlining. These early variants discounted
  requests on each full-batch event. The accounting failed the new
  boundary tests and was replaced.
* Counter screen. `a` and `f` choose extension or fill. The next letter
  selects eligible returns (`p`) or actual saves (`f`). Suffix `b`
  places the counter next to the last review count. Suffix `s`
  separates publication into another out-of-line function.

Replay the saved data without running any timings.

```powershell
$r = "$b/results/g16j"
python -B "$b/check_ranges.py" $r
python -B "$b/check_mixed.py" $r
python -B "$b/after_peak.py" $r --check
python -B "$b/check_handoff.py" $r
```
