# G16 · Sustained small owners and in-place appends

Windows x64, MSVC 19.44 Release, C++20, local branch
`codex/g16-stable-density`. The library is `429aadd43`.
References are [prior G16](G16_METADATA.md) at `a7e04be48`,
G15 Stable `562a88fa8`, G14 slots `b47043cb6`, and main
`a1a4bd1eb` for common interfaces. All measurements are local.
Negative paired changes mean less time. Separate column medians
need not have the same ratio as the median of paired changes.

## Large populations

Use [preallocated host storage](mass.cpp) to isolate buffer creation
and destruction. Each process writes an integer and a short string,
checks both and uses 72 bytes per arena. In this table cold is the
first wave after initializing the index and warm is the third wave.
Each cell uses 24 alternating pairs across both exception configurations.
Full includes writing and verification. Times are ns per owner.

| Limit | Phase | Reference | Reference pair | G16 pair | Paired change | Wins |
|---|---|---|---:|---:|---:|---:|
| Default | Cold | G14 | 809 | 1,894 | +130.83% | 0 |
| Default | Warm | G14 | 191 | 183 | −4.39% | 21 |
| Default | Cold | G15 | 2,261 | 1,856 | −17.72% | 24 |
| Default | Warm | G15 | 362 | 181 | −48.08% | 24 |
| 256 B | Cold | G14 | 210 | 162 | −23.40% | 24 |
| 256 B | Warm | G14 | 122 | 85 | −32.39% | 24 |
| 960 B | Cold | G14 | 211 | 231 | +8.36% | 1 |
| 960 B | Warm | G14 | 128 | 94 | −22.43% | 24 |

[Slots and 256 B](results/g16s/slots/repeat_summary.csv) and
[G15 and 960 B](results/g16s/repeat_summary.csv) used independent
processes. All rows have 65,536 simultaneous owners.
In the warm default slot comparison, creation improved 25.30%
but destruction took 44.46% longer. Full time still rose 14.88%.
The prior revision trailed slots by 4.04% on the warm pair. Do
not treat the sign change on this run as a general win. The
mass test never calls string append. The [PE section hashes](results/g16s/code_sections.csv)
match prior G14 and G15 exactly. Both G16 images have a changed
`.text` section despite equal lengths. Link layout and background
activity can affect comparisons, even on unchanged call paths.

### Including the array

[The vector workload](host_storage.cpp) measures the cost of allocating
the array, moving factory results into it, and freeing the array too.
For 65,536 default objects with vector capacity reserved up front,
cold live process private growth was 601.75 MiB for G14, 601.76 MiB
for G15, 533.80 MiB for prior G16 and 533.76 MiB here. This includes
the index and the array. The approximately 68 MiB saved against G15
mostly comes from [sparse lookup](G16_INDEX.md) and the
[smaller host array](G16_HOST.md). The append change leaves the
allocation geometry intact.

With this array released each wave the warm pair took 276 ns on G14,
423 on G15, 418 on prior G16 and 429 here. Against G14 the warm pair
rose 56.96% and full time rose 61.79%. Growing the vector on demand
raised this version's pair to 866 ns. At 256 and 960 B hard maxima,
with capacity reserved for the vector, private growth was 52.69 and
84.75 MiB. See [all 16-pair comparisons](results/g16s/owner_summary.csv).

A default owner has an independent 4 MiB range including 64 bytes
of host data and a single 4 KiB page enabled initially. It can grow
to 4,194,240 payload bytes in place. The G14 default starts with
8,128 accessible bytes and can move. To use the denser layout, pass
a **real upper bound** on the whole arena, including metadata and slack.
For example, `B::create(256, xbuffer::stable(960))` allows up to
960 bytes. `B::create(256)` changes only the initial size.
No bound is inferred from observed data. For all these Stable calls
automatic growth stays in place and never compacts the whole image.
An explicit successful limit increase invalidates every prior handle.

### Population and cache boundaries

An [independent run](results/g16s/mass_comparison.csv) had 12 fresh
processes per revision and size. The 65,536-owner default warm pair
was 197 ns on G16 and 194 ns on G14. This second result is why the
small lead in the 24-pair run should be treated as close performance.

At 131,072 defaults the warm pair took 2,248 ns against 3,803 ns
on G15 and 198 ns on G14. [Snapshots](results/g16s/mass_mem.csv)
show that each following wave reuses 65,537 owners and must create
another 65,535. The local hot entry adds one to the 65,536 that fit
in the 256 MiB shared budget. Those misses incur both sparse page
activation and the decommit cost when returning to a full cache.
Raising that limit unconditionally would retain more memory after a
burst. The limit and eviction policy remain unchanged.

| G16 | Mapped MiB | Committed MiB | Resident data MiB | Live private MiB | Idle data MiB | Private after trim MiB |
|---|---:|---:|---:|---:|---:|---:|
| 65,536 default | 262,144 | 256 | 256 | 517.76 | 256 | 6.30 |
| 65,536 at 256 B | 32 | 32 | 32 | 36.67 | 32 | 6.15 |
| 65,536 at 960 B | 64 | 64 | 64 | 68.73 | 64 | 6.15 |
| 131,072 default | 524,288 | 512 | 512 | 1,035.34 | 256.004 | 10.96 |

These private deltas include the index and exclude preallocated host
storage. After trim every observed Stable mapping was released.
At 65,536 live owners the 4.5 MiB of used images occupied 1.76%,
14.06% and 7.03% of committed data respectively. Those figures
include the arena's metadata among the used bytes.

### Where the cold cost comes from

The [VM control](results/g16s/stride.csv) activates 32,768 one-page
prefixes. There are no XBuffer objects, control blocks or strings.
The dense and sparse rows below both call the system once per page.
These are separate sweeps within one process per geometry.

| Stride | Commit ns | First write ns | Private at commit MiB | Resident increase after write MiB |
|---|---:|---:|---:|---:|
| 4 KiB | 295 | 388 | 128.25 | 128.03 |
| 4 MiB | 940 | 774 | 256.51 | 128.04 |

Batching the contiguous commit brought that component to 2.6 ns per
page. A 4 MiB Stable range must leave room for each independent forward
growth. Committing across the intervening gaps would charge the whole
range. [VirtualAlloc](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc)
separates commitment from the first access. The extra private charge
appears before touching the data and is consistent with sparse page
tables. The [process counter](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex)
does not identify each internal allocation. The two sparse phases
alone took 1.71 µs per owner in this experiment. This exceeds G14's
0.81 µs pair. The experiment does not establish a universal
lower bound. See also [whole-span decommit and section alternatives](G16_MIXED.md#testing-another-windows-allocation-mechanism).

## What changed in the library

In the prior [exception-on skew repeat](results/g16r/triple_summary.csv),
median warm whole-batch p99 was 5.65% above G15. In that build the
normalized standalone proxy append bodies had the same 231 instructions
in G15 and both G16 versions. The preceding two G16 versions also had
identical normalized batch bodies. Grouping those versions by actual
batch offset modulo 64 reduced the p99 difference between them to
0.58%. A single owner cannot consume the previous change's second
descriptor. Treat that result as evidence of layout sensitivity.

The former proxy resolved a path, tested hooks and computed a total
to test capacity. The plain append checked remaining capacity again.
For short inline strings a separate slow call copied the prefix into
a temporary array before rebuilding the complete head.

* [The string proxy](../../xbuffer_proxy.hpp) now uses the existing
  plain-version write check. A matching version guarantees a live
  base and no transaction or touch hook. A resolved head can attempt
  the append immediately. On a miss the outlined path resolves again,
  dispatches hooks, handles empty input, preflights growth and keeps
  the existing rebasing and failure handling. A sticky allocation
  failure still allows writes fitting already owned storage.
* [The shared string operation](../../xbuffer_containers.hpp) returns
  false without effects for an empty input or insufficient room.
  A null or inline head already has a zero tail. Move just the new
  bytes with [overlap-safe memmove](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/memmove-wmemmove?view=msvc-170)
  and update the length byte last. The
  terminator and unused bytes remain zero. The existing 1–16 byte
  overlap-safe heap copy and ordinary growth rules are unchanged.
  The caller's old length is read before a self-view can overwrite
  any of the three words of the head.
* The [new regression](../../tests/test_proxy_limit.cpp) exercises
  null, inline self-append through byte ten, inline-to-heap growth,
  in-place rollback, refusal followed by a fitting write, tracked
  heap and inline updates, and stale nested proxies after reset.

### Alternatives screened

These runs selected experiments. They do not estimate shipping throughput.
They include periods of high system activity.

* [Whole skew batches](results/g16s/pilot/skew.csv) use 512 samples,
  two exception modes, four placements and four turns. `fast` separates
  the checked fast path for existing heap space, `copy` extends the
  short copy to 32 bytes, `both` combines them, `auto` leaves the
  proxy inlining decision to MSVC and `local` tests the expanded copy
  after the earlier explicit hook check. The 31-byte skew input alone
  favored several expanded copies.
* [Varying lengths](results/g16s/pilot/widths.csv) exposed losses for
  1–16 byte plain appends with the 32-byte copy. The heap-only fast
  split also slowed one-byte unreserved proxy appends. `short` keeps
  the old 16-byte copy with the local test. In a [second screen](results/g16s/pilot/inline.csv),
  `inline` changes only the inline copy in the general fallback,
  `shorter` uses the small move helper there, `direct` keeps the
  room check inline too, and `inhead` handles an existing inline head
  in the shared fast path. The shipped operation also covers a null head.
* [Destruction lookahead](results/g16s/pilot/lookahead.csv) tries
  prefetching the owner and first payload line of a later live buffer
  (kind 0), reading its used length (1) or owner word (2) first.
  In the prior headers the reference median warm drop was 85.5 ns.
  A hint four positions ahead took 81.4 ns, twelve ahead took 83.1 ns.
  Forced reads took 99–126 ns. This needs access to a live range
  that a standalone destructor does not own. No such access was added.
* A [control pool pilot](results/g16s/pilot/links.csv) transfers full
  lists using a remembered tail (`chain`), sets that tail earlier
  (`heads`) or stores a size for all shared groups (`simple`). The
  [initial worker runs](results/g16s/pilot/controls_summary.csv) included
  the append changes too. Even the plain comparison varied markedly.
  The experiment is kept separate from the library.

## Access and growth checks

In the [operation matrix](results/g16s/summary.csv) 67 of 68 cells
beat main. Each has 24 paired processes with four placements. The
exception-on cached read took 0.395 vs 0.394 ns per loop iteration
(+0.56%, 10 wins). Against G15, eight cells were slower. The largest
was exception-on wire processing (+2.78%, 2 wins). The others
were below 0.5%. These are different compiled images. A ratio with
G15 does not isolate this iteration's changes.

| Operation | vs main, exceptions off | vs main, exceptions on |
|---|---:|---:|
| Read | −53.24% | −49.82% |
| Write | −89.94% | −89.81% |
| Short string | −58.44% | −61.20% |
| Reserved 2,048 integers | −46.09% | −76.52% |
| Single-owner lifetime | −21.63% | −19.62% |
| Hot proxy | −72.55% | −72.26% |
| Hot edit | −5.99% | −6.16% |

The [48 KiB counterexample](results/g16s/pressure.csv) still admits
1,038 balanced and 1,322 skewed 31-byte appends to nine fields.
The cold probes copied 39,246 and 21,762 bytes locally. The 18
[growth traces](results/g16s/growth.csv) match G15 exactly. There
are zero whole-image moves, zero bytes copied by whole-image moves
and zero implicit layouts in those traces.

The [tail comparison](results/g16s/tail_long_summary.csv) runs the
same successful 1,024 operations per sample. Each process contributes
2,048 batches per case. The table uses median paired changes across
32 pairs against G15. Individual growth events and complete batches
are timed in distinct passes.

| Batch | Off p50 | Off p99 | On p50 | On p99 |
|---|---:|---:|---:|---:|
| Balanced cold | −0.92% | −2.06% | −0.98% | −9.64% |
| Skew cold | −3.22% | −3.42% | −3.90% | −1.42% |
| Balanced warm | −5.71% | −3.27% | −8.70% | −4.52% |
| Skew warm | −10.84% | −6.69% | −12.82% | −7.69% |

On warm skew, p99 improved in 31/32 pairs off and 32/32 on. Cold
skew was less consistent (19/32 and 18/32). The growth-event p99
matched in all eight cells at the available 100 ns resolution.
It was 1.5 µs balanced cold, 1.6 µs skew cold, 0.2 µs balanced warm
and 0.3 µs skew warm.

The [three-way repeat](results/g16s/triple_summary.csv) used 48
exception-on triples. Warm skew p99 improved 8.37% against G15
(47 wins) and 10.79% against prior G16 (45 wins). The latter p50
improved 14.92%. Matching actual batch offsets modulo 64 gave
the same two paired changes against the prior build. In the
[disassembly inventory](results/g16s/placement.csv) the proxy fast
path is now in the batch. The standalone fallback is labelled
`append_other`. Its instruction count is not a measure of fast-path cost.

### Lengths, controls and layout

[128 appends per string](string_growth.cpp) cover 12 fixed lengths
and one mixture. Each size runs against the prior G16 headers, in
four placements and both modes. The timer excludes buffer creation,
preallocation and byte verification. Length 0 in the data denotes the
mixture. The reserved case calls `reserve` on each fresh string. No
reservation call occurs in the other case. Each cell has 16 pairs.

| API | Space | [512 rounds](results/g16s/strings_summary.csv) | [1,536 rounds](results/g16s/repeat_strings_summary.csv) |
|---|---|---:|---:|
| Proxy | Grow | −13.0% | −13.9% |
| Proxy | Reserved | −28.2% | −28.4% |
| Plain | Grow | −5.6% | −6.2% |
| Plain | Reserved | −0.5% | −2.0% |

Values are medians of the 26 cell changes in each row. In the repeat,
the same executables ran with changed order. Every proxy cell improved
both times. A **63-byte plain append after reserve** with exceptions
regressed in both runs (+13.33%, +11.69%). The longer repeat took
2.84 vs 2.57 ns per append. The 33-byte case improved. The old and
new 63-byte paths both call the CRT move routine. Identical source
operations can still have different machine-code layout.

The [separate control experiment](results/g16s/links_summary.csv)
only changes [full-list handoff](results/g16s/handoff.patch) on the
previous headers. Two turns, four placements and both exception
modes give 16 comparisons for each worker count and access type.
For proxy writes, the paired changes were −7.70% with one worker
and −4.82% with four. The plain full-cycle controls also changed
by −14.45% and −48.66% without acquiring any control blocks.
These unstable results do not justify extra shared state and a
second free list. The shipping control pool is unchanged.

In a [paired prior-build comparison](results/g16s/descriptor_paired_summary.csv)
the default 65,536-owner pair changed by +1.27% cold and −5.40%
warm. The 960-byte case changed by +2.78% and +2.35%. In a
[separate repeat](results/g16s/revisions_summary.csv) the warm
default change was −1.82% and the 960-byte change was +4.65%.
This is further evidence against attributing a small change in
the array tests to a specific code path without isolating it.

## Reusing the same population

If the application **keeps the same number of owners** and can keep
their pages committed between messages, the existing `reset()` is
useful. It invalidates old proxies and constructs a fresh root with
the same mapping. Always reacquire views and references. If the
owners should go away, destroy them. Clearing the vector releases
the owners and retains its array capacity.

```cpp
struct Entry { xbuffer::XBuffer<Small> owner = xbuffer::XBuffer<Small>::create(); };
std::vector<Entry> entries(count);
for (auto& e : entries) e.owner.root().id() = 1;
// Start the next wave after all users of the previous one are done.
for (auto& e : entries) e.owner.reset().id() = 2;
```

The [population test](live_reset.cpp) keeps the vector allocation in
both cases. It writes and verifies every id and name, checks stale
proxies, and destroys all owners at the end. The intermediate wave
time includes either creation and destruction or reset. The four-wave
mean includes the initial allocation and final destruction. The last
time column also includes explicit trim. Times are ns per owner per
wave. Idle private growth is observed after the second wave, in MiB.

| Live | Action | Intermediate | Four waves | With trim | Idle private |
|---:|---|---:|---:|---:|---:|
| 65,536 | Clear | 352 | 805 | 1,347 | 535 |
| 65,536 | Reset | 183 | 693 | 1,252 | 534 |
| 131,072 | Clear | 2,589 | 2,820 | 3,113 | 556 |
| 131,072 | Reset | 178 | 951 | 1,237 | 1,067 |

[Eight pairs per cell](results/g16s/live_reset_summary.csv) showed
45.37% and 92.67% less time on intermediate waves. Counting every
wave and trim reduced the savings to 6.41% and 58.40%. With 131,072
owners the reset case retained an extra 511 MiB between waves.
The same technique works with G14, whose intermediate reset waves
took 94 and 99 ns. Resetting a fixed population is an application
choice and cannot establish parity for independent owner lifetimes.

## Validation and replay

The x64 Release suite passed 346/346. The single-header build,
clang-cl probes, cache-disabled and scrub configurations passed.
Each exception setting completed 100,000 mixed ASan differential
steps and 80,000 ASan stress steps, nine descriptor refusal and
recovery cases, 50,000 mixed replacements and 624,240 threaded
checks. The 80 control inventory runs and ten ASan descriptor
budget runs passed. The [timing log](results/g16s/activity.csv)
and [later samples](results/g16s/late_activity.csv) cover system
load through the reset measurements. The timed programs ran
serially after the builds and tests. Other desktop activity was
uncontrolled. No new results for other machines, big-endian systems
or non-Windows kernels are claimed.

Use the commands from [the descriptor study](G16_METADATA.md)
with prior `a7e04be48` and candidate `429aadd43`. Give each run
a fresh output directory. Also run the following from the source
root in a Visual Studio x64 developer shell with Python 3.11.
For the independent control experiment, apply the archived patch
only to a disposable copy of the prior headers at `$links`.

```powershell
$b = "bench/varlen"
python -B "$b/compare_text.py" old_mass mass code_sections.csv
python -B "$b/string_growth.py" lengths "ref=$prior" "current=$candidate"
python -B "$b/repeat_strings.py" lengths repeat_lengths
python -B "$b/live_reset.py" population $g14 $g15 $candidate
python -B "$b/control_links.py" controls $prior $links
python -B "$b/check_ranges.py" "$b/results/g16s"
python -B "$b/check_growth_work.py" "$b/results/g16s"
```
