# G16 · Reentrant control allocation and mapping reuse

Revision `85df9b433` fixes a same-address type hazard and removes a
duplicated spare admission check. This is an **intermediate checkpoint**.
Repeatedly obtaining a root proxy slowed down substantially. Keep
the correctness fix and investigate code generation before adoption.
Measurements used local Windows x64, MSVC 19.44 and the G14 and G15
references in the [previous study](G16_CONTROL.md).

## Control allocation is a callback boundary

The [control-pool change](G16_CONTROL.md) removed the pool lock from
the aligned allocation and kept any lineage published during reentry.
That was necessary but insufficient. An allocation handler may also
replace the root **at the same address**. The prior build checked the
type before the allocation, then used its old pointer with a control
for the new root. This could give a proxy for the wrong schema or
supply an expired reference to a callback.

A fresh process forced the first control allocation for a Stable
`OwnerRoot`. The handler ran `reset<OtherOwnerRoot>()` on that owner.
The tests never dereference a stale root. They record whether the
callback was invoked or the old-typed proxy was accepted. The new tests
also check that the payload address did not change, the new schema
is usable and the borrow count is balanced.

| Operation after same-address replacement | Previous G16 | Revised |
|---|---|---|
| `ref<OwnerRoot>()` | Valid proxy for the old type | Empty proxy |
| `edit<OwnerRoot>(f, 16)` | Invoked and returned true | Refused before invocation |
| Nested `read<OwnerRoot>(f)` | Invoked | Type check failed before invocation |

The [allocation test](../../tests/test_owner_identity.cpp) drains spare
controls with a bounded loop. It verifies that requesting the wrong type
does not attempt allocation. After a real callback the replacement is
still usable. For `read` the mismatch test runs with exceptions so the
normal schema error can be caught. An application must still keep the
owner object alive throughout the enclosing call.

* When a control already exists, `ref()` does a single root lookup.
  On first use it checks for a matching type before allocating, then
  resolves the current root after the potential callback. No pre-callback
  pointer participates in computing the offset of the new proxy.
* Complete control acquisition before the slow edit path resolves and
  pins the root. On read, resolve inside the scope so a nested read
  cannot retain the old reference across the allocation. The scope guard
  closes during exception unwinding. Ordinary reads and edits on a bare
  scope still need no control. See [scope entry](../../xbuffer_buffer.hpp).
* Control storage, versioning, hooks and cache bounds are unchanged.
  In particular 32 idle one-control workers hide 2 KiB, compared with
  at most 128 KiB of free controls after all 32 workers return full
  batches. All 80 [inventory runs](results/g16m/retention.csv) passed.
  Thread exit or explicit trim makes free controls available to other
  threads. The process retains type-stable slabs.

## A single admission check for returned mappings

Two optimizations gave different results in combination. We tested
a pool change alone, a mapping-return change alone, both together and
neither. The [factorial screen](results/g16m/control_scan.csv) covers
65,536 and 69,632 defaults, four linker offsets and both exception
modes. For 69,632 with exceptions disabled, median check and destroy
time was about 257 ns per owner before either change, 255 with only
control batching, 247 with only rotation and 271 with both. These are
medians across the four placement medians, using cycles 1–11 in two
opposite orders. A larger instruction sequence and relative code
placement both matter. The screen cannot identify one hardware event
as the cause.

The previous rotation fast path repeated checks of batch capacity,
matching geometry and open-byte budget ahead of the general save.
[The revised return](../../xbuffer_virtual_memory.hpp) always calls
`save_spare` for an occupied hot entry. That helper remains the only
place that admits a mapping to a batch. A successful save leaves the
hot base null. If maximum and mapped width also match, transfer just
the base, accessible prefix and dirty watermark. Otherwise use the
existing storage exchange. This preserves reuse order, ownership on
failed admission, explicit-pool exclusion and the zeroing boundary.

A [second screen](results/g16m/save_scan.csv) showed the merit of
removing the duplicate checks. Yet a [separate mass driver](results/g16m/save_layout.csv)
found an exceptions-off repeat pair around 251 ns against 211 ns on
the prior checkpoint. Most of the difference appeared in creation,
before destruction. The [access screen](results/g16m/root_layout.csv)
compared first-control checks and inlining in the same two workloads.
The selected shape checks the type before first allocation using a
short-circuit condition. It resolves the final pointer in one common
path. It took 217 and 213 ns for the default repeat pair and 402 and
405 ns for the full alternating workload, exceptions off and on.
The decision uses the independent production tests below. No padding,
per-mode implementation switch or change of access semantics is used.

## What consumes the memory

[Live and trimmed populations](results/g16m/mass_comparison.csv),
Windows x64, MSVC 19.44 C++20. First activation and the third wave
are timed separately. Time is median ns per owner across 12 fresh
processes covering all three-way orders and both modes. A pair is
creation plus destruction. The full cycle also writes an integer
and the string "alice" and verifies both. The images use 72 bytes.
Memory is a separate live sample. Private growth includes the dynamic
address index and excludes the preallocated host object array. Each
cell is aggregated independently.

| Simultaneously live | Max | Revision | Cold pair | Repeat pair | Full repeat | Private MiB | After trim MiB |
|---:|---|---|---:|---:|---:|---:|---:|
| 2,048 | Default | G14 | 761 | 103 | 130 | 80.4 | 84.6 |
| | | G15 | 2,394 | 157 | 219 | 80.4 | 64.6 |
| | | G16 | 2,006 | 82 | 120 | 16.3 | 0.3 |
| 65,536 | Default | G14 | 872 | 202 | 274 | 581.7 | 583.4 |
| | | G15 | 2,458 | 395 | 534 | 581.7 | 70.0 |
| | | G16 | 2,010 | 209 | 346 | 517.8 | 5.3 |
| 131,072 | Default | G14 | 873 | 210 | 289 | 1,099.2 | 1,108.7 |
| | | G15 | 5,125 | 3,988 | 4,130 | 1,099.2 | 75.7 |
| | | G16 | 3,414 | 2,429 | 2,592 | 1,035.3 | 11.3 |
| 65,536 | 256 B | G14 | 231 | 147 | 210 | 132.8 | 133.0 |
| | | G15 | 2,504 | 397 | 541 | 581.7 | 70.0 |
| | | G16 | 185 | 119 | 184 | 36.7 | 5.2 |
| 65,536 | 960 B | G14 | 240 | 149 | 218 | 132.8 | 133.0 |
| | | G15 | 2,549 | 414 | 553 | 581.7 | 70.0 |
| | | G16 | 260 | 131 | 206 | 68.7 | 5.2 |

The first [fresh-process observation](results/g16m/first.csv) measured
28 KiB of private growth on G16, versus about 64 MiB on G15. Creation
took 33.05 and 25.95 µs respectively. G16 removed the fixed index
cost in earlier revisions. This explains why most of the private
memory reduction at 65,536 and 131,072 is the same 64 MiB.

At 65,536 defaults G16 reserved 256 GiB for independent 4 MiB lifetimes,
enabled 256 MiB and had 256 MiB of resident data. G14's movable
8,128-byte initial payloads with a 64 MiB growth limit used 512 MiB
of committed slot storage and 256 MiB of resident data. The 4.5 MiB
of images used 1.76% of G16's committed data pages. A genuine explicit
256 B ceiling enables 512 B fixed slices including header and rounding.
The same 4.5 MiB then use 14.06% of 32 MiB committed. A 960 B ceiling
uses 64 MiB of pages and reaches 7.03%. Default creation never infers
a smaller maximum from current usage.

The [VM-only control](results/g16m/stride.csv) eliminates both the
proxy and the storage cache. Committing 32,768 first pages before
writing any of them charged 128.25 MiB of process private memory at
4 KiB spacing and 256.51 MiB at 4 MiB spacing. The same shared sparse
reservation took 929 ns per commit and 813 ns per first touch, versus
290 and 395 ns for per-page dense operations. A dense batch committed
in a single call took 3.3 ns per page for that phase. The gap precedes
any control-block allocation. It is consistent with sparse translation
overhead. [Process private commitment](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex)
cannot attribute each kernel allocation. These samples are measurements
of these APIs and this machine, not a theoretical performance limit.

Windows also offers [scatter mapping of physical pages](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-mapuserphysicalpagesscatter).
It needs [AWE reservations and the Lock Pages in Memory right](https://learn.microsoft.com/en-us/windows/win32/memory/address-windowing-extensions).
The [allocated pages are locked](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-allocateuserphysicalpages).
That changes the paging and deployment requirements of ordinary
`create()`. We ruled it out for the default path and did not run a
privileged AWE test. The previous [page-file and decommit trials](G16_MIXED.md)
also gave no reason to switch.

At 131,072 live defaults, 65,535 subsequent creations still miss the
256 MiB spare cache plus the single hot entry. The extra mappings also
have to be released each wave. Keeping all of them would approximately
double the idle data commitment of this full-population loop.
The cap remains unchanged.

The [throughput and batch tails](results/g16m/mass_summary.csv) for
65,536 defaults were 2.69–2.97 million full repeat owners/s on G16,
1.82–1.97 on G15 and 3.47–3.68 on G14. Repeat p99 of 64-owner batch
means was 284–302 ns for creation and 329–341 ns for destruction
on G16, versus 1,079–1,094 and 497–550 ns on G15, and 215–218 and
133–134 ns on G14. These are averages over groups of 64, distinct
from individual growth events.

## Independent paired comparisons

Each row gives median paired changes in elapsed time. Negative means
faster. [Slot comparisons](results/g16m/slots/repeat_summary.csv) and
[other references](results/g16m/repeat_summary.csv) used 65,536
concurrent owners in 24 pairs. Pair here means creation plus destruction,
excluding the separate access checks. Full includes accesses and validation.
Cold is the first population, repeat is the third.

| Limit and reference | Cold pair | Repeat pair | Repeat wins |
|---|---:|---:|---:|
| Default vs G15 | −17.69% | −44.79% | 24 |
| Default vs G14 | +126.06% | +0.83% | 11 |
| 256 B vs G14 | −23.62% | −22.72% | 24 |
| 960 B vs G14 | +10.41% | −12.11% | 22 |

The default repeat **full** time still trailed G14 by 23.02% with
zero wins. [Sampled private growth](results/g16m/mass_comparison.csv)
including the index was 581.72, 581.74 and 517.77 MiB for G14,
G15 and this checkpoint. Excluding the index the three results are
within 0.2 MiB. The index saving does not scale linearly with population.

* [Versus the preceding code](results/g16m/region_offsets_summary.csv)
  at 69,632 owners, counting final trim, the four-placement median
  improved by 3.42% off and 1.97% on. Directly against the
  [earlier code before control batching](results/g16m/baseline/region_offsets_summary.csv)
  this was −0.36% (8/16) off and −6.98% (16/16) on. The first of those
  two outcomes is inconclusive. That comparison uses an integer workload.
* [Warm full time](results/g16m/baseline/controls_summary.csv) with
  regular accesses to defaults vs the same earlier code fell by
  14.82–19.36%, 40.49–47.50% and 62.74–67.67% for 1, 2 and 4 workers.
  [Direct third-cycle pair](results/g16m/baseline/revisions_summary.csv)
  in the separate mass test improved 4.49% with 21/24 wins.
* [Worker trials](results/g16m/workers_summary.csv) with 32,768
  defaults took about 187, 96 and 56 ns per owner for creation plus
  destruction with 1, 2 and 4 workers. G14 took 164, 150 and 219 ns.
  Returning all 65,536 owners on another thread yielded 65,536 hits
  and 201 ns per owner in the fifth wave. G14 took 171 ns.
* [Mixed populations](results/g16m/mixed_offsets_summary.csv) vs
  the previous code varied with order. Strict alternation of defaults
  and 960 B yielded −0.10% for the repeat pair and −1.70% for full.
  The grouped pattern regressed 14.56% and 8.19%. Cover both orders
  when screening another version.

## Repeated root acquisition regressed

The [ordinary loop](ordinary.cpp) obtains `b.root()` on every iteration.
Against G15, [read](results/g16m/summary.csv) went from 1.537 to
4.633 ns off and 1.523 to 4.617 ns on. Writes slowed by 179–180%,
read plus write by 235–236% and short overwrites by 48–52%, with
no wins in 24 pairs per mode. Access through an already acquired
proxy stayed near 0.39 ns for reads. The separate common hot proxy
test regressed by 6.4–8.5%. These workload differences point to proxy
construction. The first-allocation callback never runs in steady state.

In the unpadded exceptions-off executable, the `fields<0>` loop
at `0x140003ccf` inlined the wrapper, called the verified lookup
at `0x140003e60`, stored two eight-byte values on the stack, then
loaded them together with `movups` and extracted the upper half
with `psrldq`. In the previous executable the loop at `0x1400030e9`
called an out-of-line `ref<Small>` at `0x140004930`, with a direct
type check and constant offset on the fast path. Disassembly shows a
change in inlining and temporary materialization. It cannot identify
a specific CPU stall by itself.

## Checks beyond throughput

[Forty-eight pressure cases](results/g16m/pressure.csv), both
exception modes. With nine variable-length fields and a 48 KiB logical
boundary the balanced and skewed cases completed 1,038 and 1,322
writes before exhaustion. They copied 39,246 and 21,762 bytes in
55 and 52 local moves. Stable showed zero whole-buffer moves, zero
whole-buffer copy bytes and zero implicit layouts. The explicit reserved
charge was 65,472 instead of 53,184 B in 12 bounded cases. Every other
reported field agreed with G15, as did all [18 growth traces](results/g16m/growth.csv).

[1,024-batch runs](results/g16m/tail_long_summary.csv) across four
layouts and two modes measured balanced and skewed event p99 of
1.5 and 1.6 µs cold and 0.2 and 0.3 µs warm. Median paired change
against G15 was zero for each event p99. Independent whole-batch p99
changes ranged from −2.17 to +2.35%. The briefer
[24-round series](results/g16m/tails.csv) had a 6.25% increase on
cold skewed events without exceptions. This did not persist in the
longer series. Event and batch timing use separate passes.

Local Windows validation included the built examples, 346/346 CTest
cases, no-cache, single-header, hardened, no-exception, Clang-cl and
MSVC ASan checks. The ASan owner handoff stress test ran 18 waves of
six workers and checked 624,240 operations in each exception mode. No
batch budget remained charged. Mixed-limit replacement tests checked
50,000 operations per mode. Test coverage does not include TSan,
non-Windows hosts, 32-bit targets or C++26.

## Replay

Use the [previous control study](G16_CONTROL.md#verification-and-replay)
for compiler flags and workloads, replacing the adjacent control with
`bce853f07` and the candidate with the headers stated above.
Build the control, region and density comparisons a second time with
`84aafcd00` as the earlier reference, using separate output directories.
The baseline subdirectory holds those direct raw trials and summaries.
All formal timed processes ran serially on the same host. Within each
comparison the competing builds alternate. Treat independent timing
series as separate samples, especially where their absolute medians
differ. No product code samples clocks or records benchmark counters.

```powershell
$b = "bench/varlen"
$r = "$b/results/g16m"
python -B "$b/check_callbacks.py" $r
python -B "$b/check_ranges.py" $r
python -B "$b/check_mixed.py" $r
python -B "$b/after_peak.py" $r --check
python -B "$b/control_pool.py" "$r/baseline" --check
python -B "$b/region_offsets.py" "$r/baseline" --check
```

[Screen replay](check_callbacks.py) verifies order, cycle counts,
cache effects and timing sums. Compile the region driver with the
same Release flags as `region_reuse.py` plus `/FAcs`. Use 12 cycles in
the first screen and ten in the second, trimming at the end. For the
other two screens use `mass.cpp` and `owner_layout.py` flags plus
`/FAcs`, and `/DMIXED_LIMITS` only for nonzero case numbers.
Case 0 uses 65,536 defaults, 1 uses 32,768 alternating defaults and
960 B, 3 uses 32,768 owners in four classes. Use three cycles, then
take the median over cycles 1 and 2 across placements. Screen tags
denote diagnostic variants only.

* In the region screens, `ref` precedes both optimizations, `control`
  and `rotate` isolate them. `both` is the previous checkpoint.
  `fixed` also rechecks the root after first allocation. `push` inlines
  control retirement on MSVC, `pull` inlines acquisition and `quiet`
  outlines release. `early` compares owner geometry first,
  `earlyfast` adds inline acquisition and `earlyowner` changes the
  order of empty/full checks.
* In the return screen, `solo` removes rotation. `simple` saves first
  then transfers matching geometry, `copy` spells out the pointer
  transfer, `share` inlines the save, `inner` performs the transfer
  inside the save. `lean` repeats the existing-batch checks in the
  caller, `leanp` also inlines retirement. `head` and `tail` change
  occupancy comparisons.
* In the last screen `f`, `s` and `c` as suffixes mean the fixed,
  simple and copy variants. Prefix `p` inlines retirement. Prefix
  `b` captures the pointer before first acquisition and looks it up
  again on that path. Prefix `c` outlines first control acquisition
  with type validation. Prefix `h` checks for a control before
  preflight, and `q` always preflights. The chosen `hs` uses a
  protected boolean query in the library. The screen did not exercise
  the repeated hot read loop. The separate ordinary suite caught the
  regression described above.
