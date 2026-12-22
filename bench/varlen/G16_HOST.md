# G16 · Fewer bytes per live owner

MSVC x64 19.44, C++20, Windows, Core i9-13900K. G14 slots
`b47043cb6`, G15 Stable `562a88fa8`, [prior G16](G16_BATCH_SAFETY.md)
`379c587f9` (library `64095589f`), revised G16 `073b4a302`.
Common operations also use main `a1a4bd1eb`. These are local comparisons.

The owner shrank from 320 to 256 B. At 65,536 live defaults,
including the vector and address index, private commitment fell from
601.77 MiB on G15 to 533.78 MiB. In already allocated host storage the
default create + destroy pair improved 17.10% cold and 47.58% warm
against G15. **Default G14 slot parity is still open.** An explicit
256 B arena maximum beat those slots in both tests. At 960 B the
result depends on the workload. The vector and batch retirement
experiments below isolate two costs hidden by average throughput.

## Where the memory went

The existing [mass driver](mass.cpp) makes the array resident
before measuring process growth. This is useful for separating the
mapping costs, but misses changes to the size of the C++ object.
The [owner driver](host_storage.cpp) samples before initializing
the address index or allocating the array. It runs three waves of
`std::vector<XBuffer<Small>>` in each process, including the host
allocation, insertion of each factory result and release of the vector.
Each live arena uses 72 bytes. It writes and checks the id and the
short string, keeps the first proxy through all vector reallocations,
checks that its base and value survived, then checks invalidation after
destruction. Reserving array elements does not preallocate any arena.

The measurements below are MiB above the process reading taken before
the index and the array. Live and idle refer to the first wave.
Trim is sampled once after all three waves. Each entry is the midpoint
of two observations, one per exception mode. See [raw samples](results/g16q/owners.csv)
and [summaries](results/g16q/owner_summary.csv).

| Reserved vector, 65,536 owners | Live private | Live working set | Idle private | After trim |
|---|---:|---:|---:|---:|
| G14 slots, default | 601.74 | 280.49 | 581.70 | 583.70 |
| G15 Stable, default | 601.77 | 280.57 | 588.54 | 69.57 |
| Prior G16, default | 537.76 | 280.64 | 519.08 | 5.12 |
| Revised G16, default | 533.78 | 276.65 | 519.10 | 5.14 |
| Revised G16, 256 B limit | 52.68 | 52.51 | 38.01 | 4.99 |
| Revised G16, 960 B limit | 84.75 | 84.51 | 70.08 | 4.99 |

The default reduction against G15 is 67.99 MiB or 11.30%. About
64 MiB comes from G16's earlier sparse address index. The array
accounts for the remaining 4 MiB, including the 3.98 MiB measured
difference against prior G16. Destruction frees the array, which
explains why the new layout barely changes idle memory. Trimming
the default cache is a separate operation that loses the warm hits.
The after-trim figures include other process allocations, for example
proxy control blocks. A trim does not return the process to its startup
state.

The array has 65,536 entries when reserved. With automatic vector
growth MSVC allocates space for 92,170 entries at the last step and
relocates 184,351 **host objects** in total. This count excludes the
factory results and never counts a host move as moving an arena.
The last allocation alone is 5.63 MiB smaller in that case. Untouched
array capacity, transient arrays, retained heap blocks and the address
index can change process measurements. The observed peak is a process
high-water mark through the sample, including any earlier waves.
[Windows process counters](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex)
distinguish private commitment, peak commitment and the working set.
Neither VM reservation size nor private commitment measures resident
payload data.

### Why sparse defaults still cost more

The default reserves 4 MiB **including** the 64 B host header.
The first 4 KiB page provides 4,032 B of accessible arena and the
maximum is 4,194,240 B. At 65,536 owners that is 256 GiB of address
space, 256 MiB of open pages and 4.5 MiB of used images, or 1.76%
of open bytes. Reducing host metadata leaves those three numbers
unchanged. For a true 256 B maximum the disjoint slices use 32 MiB
of pages, or 14.06% utilization. A 960 B limit uses 64 MiB, or 7.03%.
A small initial length alone cannot authorize a smaller maximum.

In a [VM-only control](activation.cpp) the same 32,768 individual
commits and touches at 4 KiB or 4 MiB intervals increased the working
set by about 128 MiB in either case. Private commitment rose by
128.25 and 256.50 MiB respectively. The corresponding fault counts
were 32,836 and 65,669. This is consistent with extra page-table
backing for isolated pages. The counters do not attribute individual
kernel allocations. The [separate phases](results/g16q/stride.csv)
also distinguish commit from first touch.
[VirtualAlloc](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc)
separates reservation, charge and physical demand.

We tested overlapping commits with first touch. One thread commits
a group and release-publishes its end. A second thread waits with
acquire semantics and writes the same three bytes per page. The
[200-process experiment](results/g16q/activation_summary.csv)
includes creating and joining the worker, checks each page separately
after timing, then measures decommit and release. CPU 6 ran the caller,
CPU 4 the helper. Cycles are [process-wide](https://learn.microsoft.com/en-us/windows/win32/api/realtimeapiset/nf-realtimeapiset-queryprocesscycletime)
including both threads. Each row uses ten fresh processes.

| 4 MiB spacing | ns per page | Paired change | Wins | Cycles per page | Private MiB |
|---|---:|---:|---:|---:|---:|
| Serial, one at a time | 1,738 | — | — | 5,139 | 256.50 |
| Serial, groups of 128 | 1,660 | −2.52% | 6 | 4,907 | 256.50 |
| Helper commits 128 | 1,391 | −15.30% | 9 | 7,154 | 256.66 |
| Helper touches 128 | 1,412 | −15.43% | 8 | 7,190 | 256.66 |

The helper used about 40% more cycles and saved no private memory.
This benchmark also knows the next 127 requests in advance. Ordinary
`create()` has no such guarantee. We kept synchronous activation and
the existing pool. Windows offers [scatter mapping](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-mapuserphysicalpagesscatter)
for AWE, but [physical page allocation](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-allocateuserphysicalpages)
requires a privilege and locks the pages. This experiment did not use AWE.

## Layout and lifetime

The aligned core already occupied four 64 B cache lines. The derived
owner carried an eight-byte pointer to a heap-allocated validation
descriptor. This fifth line cost 64 B per owner even for a program
that never reloads. On this compiler both typed and untyped owners
now fit in four lines. The core remains 256 B. The pointer and capacity
live inline at offset 192. The actual bitmap words stay lazy.

| Core field | Old offset | New offset |
|---|---:|---:|
| Flags | 0 | 0 |
| Root key | 16 | 16 |
| VM storage | 24 | 24 |
| Policy and pin flags | 192 | 120 |
| Proxy control | 200 | 128 |
| Owner registration | 120 | 136 |
| Pin quarantine | 208 | 208 |

These are observations from MSVC Release class layout reports, not
portable offsets. **Rebuild all translation units sharing C++ owners.**
The host object layout changes. Neither arena nor wire layout changes.
Automatic growth still preserves the base and never repacks the arena.
Explicit limit increases, local invalidation and the safe proxy contract
are unchanged. The descriptor travels in both core swap and empty-target
move. A populated assignment uses the same core swaps. No additional
version check or allocation is required on an ordinary access.

A [regression test](../../tests/test_validation_granules.cpp) failed
on the old headers at the first cursor reload. Counting calls to
replacement global new in the same fixtures yielded the following.

| Large verified wire | Prior allocations | Revised allocations |
|---|---:|---:|
| First canonical reload | 1 | 0 |
| First reversed reload | 2 | 1 |
| Two reloads after move construction, assignment, untyped owner swap and core swap | 2 | 0 |

The test releases retained words, refuses the next word allocation,
retries, checks exact wire recovery and checks live allocation counts.
See the [reuse guide](../../docs/BUFFER_REUSE.md#memory).

### Layout selection

[First screen](results/g16q/host_screen.csv) and [second screen](results/g16q/line_screen.csv)
each use three turns, both exception modes, four link placements and
five waves in a process. `ref` is the previous G16. In the first screen
`p` puts the owning pointer at the end of the core, `g` before the
aligned policy, `i` embeds both words there. The suffix `r` shortens
destructor bookkeeping. In the second screen `f` places the policy and
control before VM storage, `w` before the root key, `c` moves the control
alone and `a` puts the pair just after VM storage. All shrink the host.
The warm figures below pool four correlated warm waves per process for
screening only. We used independent fresh runs on the shipping headers
for decisions about the released behavior.

| Second screen, warm create + destroy against ref | 65,536 default | 65,536 at 960 B | 2,048 default |
|---|---:|---:|---:|
| Inline before VM storage, if | +10.19% | −8.53% | +9.11% |
| Inline after VM storage, ia | −0.46% | −9.81% | −4.45% |

We chose the latter ordering and kept the existing destructor.

## What is being timed

### Placement in already allocated host storage

Two alternating executables, 12 turns per exception mode, 24 pairs per
cell. The cold process has initialized the index but has no idle arenas.
Warm means its third wave. Time is the sum of creation and destruction
per owner. Each phase excludes `trim`. Full time also includes the
same proxy writes and plain verification of 65,536 live records.
Changes are medians of per-pair ratios. Negative values are faster.
Individual time medians should not be used to reconstruct these ratios.

| Reference and limit | Cold ns old → revised | Cold change, wins | Warm ns old → revised | Warm change, wins | Warm full change |
|---|---:|---:|---:|---:|---:|
| G15 default | 2,336 → 1,936 | −17.10%, 24 | 358 → 186 | −47.58%, 24 | −38.61% |
| G14 default | 809 → 1,914 | +136.96%, 0 | 166 → 183 | +10.12%, 0 | +30.90% |
| G14 at 256 B | 202 → 155 | −24.12%, 24 | 118 → 86 | −29.88%, 24 | −22.77% |
| G14 at 960 B | 208 → 226 | +8.05%, 3 | 122 → 98 | −21.87%, 23 | −12.01% |

[Slot comparisons](results/g16q/slots/repeat_summary.csv) and
[G15 plus 960 B](results/g16q/repeat_summary.csv) use independent
processes. G14 default slots can move and start with 8,128 accessible
bytes. Their repeated creation was 111 ns against 96 ns for G16, but
destruction took 55 ns against 86 ns. The extra retirement cost exceeded
the creation saving. Even the isolated sparse commit and first touch
in the VM control took 944 and 794 ns per page, respectively. This
identifies a cold bottleneck without claiming an OS lower bound.

[Direct comparison to prior G16](results/g16q/revisions_summary.csv)
uses the historical labels `grouped` for prior and `range` for revised.
The default cold and warm pair changed by −0.15% and −0.12%, both
13 wins out of 24. Warm full time increased 1.19% with 11 wins.
There is little evidence of a speed change for this default placement
test. The 960 B pair improved 4.59% cold and 12.72% warm, with 21 and
22 wins. At 4,033 B the corresponding improvements were 1.36% and
8.02% with 17 and 23 wins.

### Creating and releasing the vector too

The [vector test](results/g16q/owner_summary.csv) rotates all four
builds through every position. It has 16 matched timing processes per
build and condition. Each process contributes one cold time and the
mean of its two warm waves. The observer processes used for memory are
excluded. This is a distinct application workload. It includes allocating
the host array and moving factory results into the vector.

| Host capacity | Limit | Cold ns | Warm ns | Cold / warm change vs G14 | Cold / warm change vs G15 | Cold / warm change vs prior G16 |
|---|---|---:|---:|---:|---:|---:|
| Reserved | Default | 2,067 | 437 | +124.53% / +61.05% | −17.64% / +1.15% | −0.23% / −2.61% |
| Reserved | 256 B | 205 | 147 | −24.38% / −21.75% | −91.70% / −65.51% | −7.29% / −9.82% |
| Reserved | 960 B | 271 | 153 | −1.07% / −18.77% | −89.08% / −64.22% | −5.67% / −11.35% |
| Grows | Default | 2,490 | 874 | +95.51% / +39.85% | −15.88% / −4.98% | −3.17% / −4.99% |
| Grows | 256 B | 459 | 405 | −20.91% / −19.37% | −84.19% / −54.24% | −10.01% / −12.70% |
| Grows | 960 B | 544 | 420 | −5.92% / −15.52% | −81.27% / −52.12% | −11.01% / −14.59% |

A caller with a real small maximum can use
`XBuffer<Small>::create(256, stable(960))` if the **entire** arena,
including its metadata and future growth, fits. Setting that maximum
for an unknown workload would change failure behavior. The 960 B
cold result varies with how the owner is constructed. Keep the two
experiments separate.

### Keep the array, destroy its elements

The [separate vector experiment](vector_entry.cpp) varies two things.
A single-member `Entry` either moves in the factory result or constructs
its member directly with the factory. Between waves it either drops the
vector allocation or keeps it with `clear()`. Every variant destroys
every owner after every wave. Array capacity is reserved before filling.
The table reports medians of eight process observations per setting,
with three warm waves summarized once per process. Four-wave full time
includes the cold wave, all writes and checks, and the last array release.
[Raw data](results/g16q/entries.csv) and [pairing](results/g16q/entry_summary.csv).

| G16 default | Warm create + destroy ns | Paired change | Full ns per owner across four waves | Paired change |
|---|---:|---:|---:|---:|
| Move in, release array | 417 | — | 953 | — |
| Direct, release array | 385 | −6.40% | 913 | −4.67% |
| Move in, keep array | 231 | −44.89% | 819 | −15.25% |
| Direct, keep array | 203 | −51.31% | 783 | −18.86% |

All three alternatives won all eight warm and four-wave comparisons.
Retaining the 16 MiB array helped more than avoiding the factory
transfer. When direct construction and reuse were applied to G14 too,
its warm pair was 187 ns. Array reuse alone does not close that gap.
At 960 B the combined change on G16 reduced warm pair time from 145 to
94 ns. For workloads with a stable population, keep the vector outside
the loop and call `clear()` after processing. This retains the host array
until the vector is released. No new public constructor is necessary.

### Why the destructor has a long tail

In [the three-build study](results/g16q/mass_summary.csv), the G16 warm
default completed 3.18–3.32 million verified lifecycles/s versus
1.84–2.19 for G15 and 4.07–4.21 for G14. Destruction p99, measured
as **ns per owner averaged over each 64-owner batch**, was 309 ns
for G16, 470–534 for G15, 75–91 for G14. This is not a percentile of
individual owners.

[An instrumented copy](descriptor_cost.py) counts descriptor allocations
in each of the 1,024 destruction batches. It switches at runtime between
the process heap and a test bank of 512 already touched descriptors,
1,085,440 B. That bank is set up outside the timed interval, so this
is a diagnostic only. The [48 processes](results/g16q/descriptors.csv)
cover 147,456 destruction batches. Each cold pass requested 512
descriptors and each subsequent pass 511. Each warm value in the
[summary](results/g16q/descriptor_summary.csv) first averages the two
warm passes of the process.

* With default limits, batches requesting a descriptor had warm p99
  of 365 ns versus 121 ns otherwise. Replacing the heap calls with
  ready storage reduced overall p99 from 251 to 119 ns (−48.26% paired,
  12/12 wins). Mean destruction fell 4.89%.
* At 960 B warm p99 fell from 161 to 61 ns (−65.16%, 12/12).
  Mean destruction rose 3.76% in this test. The experiment identifies
  a contributor to the tail, not a general speedup for the mean.

The library at this revision keeps on-demand process heap allocation
and the callback protections of the prior G16. It never requires that
test bank.

## Other loads

The [multi-size study](results/g16q/mass_comparison.csv) balances all
six process orders for G14, G15 and G16, across both exception modes.
It excludes the host array. At 65,536 defaults, G15 and G16 private
growth after address index setup was 517.62 and 517.82 MiB. Counting
the index, this became 581.74 and 517.82 MiB. The VM cost per live
default therefore remains close to G15. Trimming took 307 ms on G15
and 141 ms on G16. G14 trimmed in 35 ms and kept 512 MiB committed.
In [fresh processes](results/g16q/first.csv) the median first creation
took 45.2 µs for G14, 25.2 for G15 and 29.55 for G16. The corresponding
private increases were 69,768, 65,672 and 28 KiB. A single first call
on G16 was slower than on G15.

At 131,072 simultaneous defaults, the cache held 65,537 mappings on
one thread including its hot entry. Each repeated wave had 65,535 misses.
The third-wave create + destroy times were 172 ns for G14, 3,677 for G15
and 2,218 for G16. G16 reserved 512 GiB and opened 512 MiB. Private
commitment including the index rose 1,035 MiB. This is a partial-hit
case and the [snapshots](results/g16q/mass_mem.csv) confirm that the
final trim returned all cached mappings.

The [operation matrix](results/g16q/summary.csv) uses all six orders of
three builds at four link offsets per mode. It checks the work against
the reference for every comparison. The revised medians beat main in
68 of 68 cells, and G15 in 65 of 68. Regressions against G15 were
`alternate` (+0.45%, 7 wins of 24) and `reuse64` (+1.59%, 9 wins)
with exceptions off, and `wire` (+1.64%, 4 wins) with exceptions on.
These are microbenchmarks, including compiler and placement effects.

| Paired time change against main | Exceptions off | Exceptions on |
|---|---:|---:|
| Ordinary read | −51.93% | −49.71% |
| Ordinary write | −90.04% | −89.74% |
| Short string | −62.44% | −62.50% |
| Hot proxy | −72.43% | −72.61% |
| Hot edit | −6.41% | −6.09% |
| Reserve 2,048 | −47.51% | −75.23% |
| Reuse 64 | −17.54% | −64.20% |
| Append 200 | −60.22% | −98.78% |

In the [long tail test](results/g16q/tail_long.csv) each cell uses 32
paired processes with 2,048 batches per process. The median growth p99
was unchanged against G15 under both exception settings. Cold was
1.5 µs, warm balanced 0.2 µs and warm skewed 0.3 µs. Equal measured
quantiles at this resolution do not establish equal latency distributions.
For p99 of the **whole batch**, the paired changes with exceptions
off / on were −1.59% / −0.48% cold balanced, −1.38% / −2.67% warm
balanced, +1.25% / −0.04% cold skewed and −2.31% / +3.47% warm
skewed. The last result had 13 of 32 wins.

## Verification and replay

* MSVC C++20 Release passed 346 of 346 CTest cases. Additional checks
  covered Clang-cl, the amalgamated header, address sanitizer, disabled
  caches, scrub on reset and both exception settings.
* In each mode, the ASan mixed workload ran 100,000 steps including
  4,498 rollbacks, 4,617 refusals and 298 reloads. The stress workload
  ran 80,000 steps with 8,907 undos and 1,056 synchronizations. A further
  50,000 mixed replacements, 624,240 six-thread operations and 54 handoff
  waves passed in each mode. Batch descriptor refusal and recovery passed
  in [nine cases with exceptions](results/g16q/refusal_on.csv) and
  [nine without](results/g16q/refusal_off.csv).
* The [18 traces](results/g16q/growth.csv) agree with G15. The
  [pressure matrix](results/g16q/pressure.csv) with 48 cases per Stable
  revision and [18 boundary cases](results/g16q/range_pages.csv) match
  the previous G16. At 48 KiB with nine fields, the balanced case
  completed 1,038 writes with 55 local moves copying 39,246 B. An 80%
  hot field completed 1,322 writes with 52 moves copying 21,762 B.
  The Stable cases recorded zero whole-buffer moves, zero bytes
  copied by such moves and zero implicit full layouts.
* CPU 6 for timed owner and growth runs, one program at a time after the
  builds and tests. [Machine utilization](results/g16q/activity.csv)
  is sampled across all logical processors. Other workloads can affect
  timing. Absolute times from different series cannot be paired.
  The timing of a single process includes its own allocator state.
  These numbers do not establish behavior on other operating systems,
  Windows configurations or compilers.

Use distinct output directories in an x64 Developer PowerShell. Set
`$g14`, `$g15`, `$prior`, `$candidate` and `$main` to source roots at the
listed revisions. The common setup and timing commands from the
[previous measurement](G16_BATCH_SAFETY.md) still apply, with the new
values for the prior and candidate revisions. Use the first direct
revision comparison. The previous extra repeats are separate studies.
For the additional drivers, run from the source root and build
before starting timed passes.

```powershell
$b = "bench/varlen"
python -B "$b/host_storage.py" hosts --prepare $g14 $g15 $prior $candidate
python -B "$b/vector_entry.py" entries --prepare $g14 $g15 $candidate
python -B "$b/descriptor_cost.py" metadata --prepare
cl /nologo /std:c++20 /O2 /EHsc /MT /permissive- /utf-8 "$b/activation.cpp"
python -B "$b/activation.py" vm_data --measure ./activation.exe
python -B "$b/host_storage.py" hosts --measure host_data
python -B "$b/vector_entry.py" entries --measure entry_data
python -B "$b/descriptor_cost.py" metadata --measure metadata_data
```

To check the archived schedules, phase arithmetic, medians, wins, pressure,
mappings, growth and tails without timing again, use Python 3.11 with
assertions enabled.

```powershell
python -B "$b/check_ranges.py" "$b/results/g16q"
python -B "$b/check_host.py" "$b/results/g16q"
```
