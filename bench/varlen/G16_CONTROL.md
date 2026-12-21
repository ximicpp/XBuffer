# G16 · Reusing proxy controls and rotating Stable mappings

Windows x64, i9-13900K, MSVC 19.44 C++20, production headers
`bce853f07`. This is a measured checkpoint. A later callback test
exposed stale root selection when a host allocation handler changes
the root type. Do not use this checkpoint as the final revision.
The earlier [placement study](G16_PLACEMENT.md) at `84aafcd00`
is the adjacent control. All timings below are local to this machine.

**The large improvement is on concurrent proxy use.** At 32,768
default owners with four independent workers, the ordinary full repeat
fell by 59–67% against the previous build. At 65,536 on one thread,
the repeat pair improved by 4.95% against the previous build. Comparing
directly to G14 slots in an independent run, that pair was **6.54%
slower**. A 256-byte explicit maximum beat the slots on both cold
and repeat operations. The fixed 4 MiB default still pays the cost
of activating one sparse page per live buffer.

No limits, pool budgets, proxy versions or wire formats changed.
The ordinary typed default reserves 4 MiB including the 64-byte host
header and starts with one 4 KiB page. A real smaller maximum must be
known by the caller. No capacity guess is made from the first write.

## Why acquiring controls matters

Keep the public access model and the wire format. A first safe proxy
uses an aligned 64-byte control. A read of a live proxy checks its
version. Retiring an owner invalidates that lineage before reuse. The
same owner can also exist without a control. This makes it possible to
separate first acquisition, ordinary writes and retirement with the same
final values and 72 used bytes.

The previous pool took one process-wide mutex on every acquisition and
every release. Every thread sent each block back individually. Even an
owner used only through its proxy for an identity check paid both costs.
A linked batch can be transferred under the same mutex. As in the
[TCMalloc overview](https://google.github.io/tcmalloc/design.html), a
small local supply trades less shared synchronization for retention by
idle workers. These controls are special because old proxies can still
refer to them after destruction. Their storage must remain type-stable.

[The initial diagnostic](results/g16l/access_screen.csv) used a single
executable per exception mode. On four independent workers and 32,768
defaults, the warm write phase rose from 22 to 184 ns per owner after
adding just a successful `root().valid()` to the same plain writes.
Destruction rose from 44 to 158 ns. These are wall-clock costs divided
by population and include barriers. They establish the cost of acquiring,
initializing and returning controls together. They cannot assign the
entire difference to the mutex. This pilot pools the five repeat cycles
from three processes per mode. See below for the independent paired test.

### A second problem during allocation

The [allocation functions](https://eel.is/c++draft/new.delete.single)
can invoke an allocation handler. The previous pool held a
[non-recursive mutex](https://eel.is/c++draft/thread.mutex.class) across
that call. In the Windows reproducer, a nested acquisition of the same
owner returned null. After simply moving allocation outside the lock,
the nested acquisition succeeded but the outer one overwrote the new
control with another pointer, or null on failure. A proxy could outlive
the wrong lineage.

Allocate without holding the shared lock or relying on the contents of
the local list across the callback. Retain a control published during
reentry. Return a redundant fresh control to the pool and do not modify
the winner, including its borrow count and hooks. If neither allocation
succeeded, leave the original failure semantics in place.
[test_owner_identity.cpp](../../tests/test_owner_identity.cpp) forces
an initial failure, a nested acquisition followed by outer allocation
failure, and a nested acquisition followed by outer success. The test
also acquires a proxy during late global destruction. This addresses
reentrant acquisition on a still-live owner. An allocation callback
cannot destroy the C++ object being operated on and expect that
operation to continue safely.

### Bounded transfer

* On the first local miss take one block. If an owner is destroyed and
  recreated in a loop, that control can simply alternate between live
  and local. Further misses let the caller take up to 64 including the
  block being returned. Detach the prefix under the shared lock. A miss
  on an empty shared list still obtains a 4 KiB slab. Publish its 63
  spare controls together.
* Retirement clears the base, core and hooks, makes the version odd and
  invalidates the fast-write version **before** publication. A full
  list is spliced back using its two end pointers. No new node allocation
  is required. The new owner initializes birth, acquired version, borrow,
  sticky error and hooks. The layout of a control and the valid-proxy
  read and write checks are unchanged.
* The controller keeps at most 64 free controls per worker. Thread exit
  and `trim_stable_cache()` give them back to the shared list. Later
  destructors and builds with `XBUFFER_THREAD_CACHES=0` use the shared
  list directly. A transfer of a live buffer and its proxies still needs
  external synchronization. The cache is not synchronization for
  concurrent application access.
* [test_proxy_limit.cpp](../../tests/test_proxy_limit.cpp) transfers 193
  owners, retires them in a second worker, then reacquires every control
  in a third. It checks late thread-local destruction, old proxies,
  rejected writes and all fresh values. The same test runs with the
  thread cache disabled in the additional matrix.

The [inventory test](control_retention.cpp) seeds 2,048 known controls
and holds 32 inactive workers alive. A controller takes 2,048 again.
A first request on each worker hides only 32 controls in total (2 KiB).
After warming the workers and having each return a full batch, 2,048
controls (128 KiB) are local. Explicit trim on the live workers or
disabling thread caches gives the controller every original address
back. [All 80 runs](results/g16l/retention.csv) checked the exact address
count and uniqueness, both exception modes and five fresh processes per
configuration. These are unavailable control bytes. Allocation occurs
in slabs and the allocator can keep additional pages. Concurrent cold
misses can allocate separate slabs. Their high-water cost remains even
after trim and is included in process private memory.

### Why batching alone was insufficient

At 32,768 defaults with four workers the [batch pilot](results/g16l/batch_screen.csv)
improved the warm full median from 425 to 161 ns per owner at 64 controls.
With one worker at a 960-byte maximum it rose from 222 to 259 ns. In
the [65,536-owner relinks](results/g16l/batch_layout.csv), single-thread
default repeat creation plus destruction with exceptions went from 223
to 236 ns. The time increase was mostly in destruction. Changing just
[helper inlining, prefetch and batch size](results/g16l/inline_layout.csv)
did not give a consistent improvement.

A return to an already occupied hot entry used to save its mapping,
then exchange a complete storage descriptor. Adjacent owners with the
same geometry share the maximum, mapping width, reservation, page and
allocation granularity. The cache excludes slots and explicit pools.
Both logical lengths are zero by the time of transfer. The
[revised path](../../xbuffer_virtual_memory.hpp) pushes the old hot
mapping to its existing nonempty batch when admission succeeds, then
transfers only the base, open prefix and dirty watermark of the
incoming owner. The emptied owner cannot release the same mapping again.
The order of reuse is unchanged. Mismatched maxima or widths, the first
return, insufficient batch room and larger mappings still take the
general path. The same store routine records each batch entry. Existing
trim, handoff, reserve and byte budgets apply. No mapping moves.

In the [return screen](results/g16l/rotate_layout.csv), the chosen
candidate took 201 and 203 ns for the repeat pair with exceptions off
and on. The previous code took 215 and 214 ns. These pilot medians
over four links only guided selection. They are kept separate from
the independent production tests.

## Independent comparisons

### Concurrent owners and controlled proxy use

[Raw process data](results/g16l/controls.csv) and [per-mode pairs](results/g16l/controls_summary.csv).
32,768 owners, persistent workers pinned to distinct cores. Each
phase includes the barriers. There are four pairs of fresh processes
per row and mode, in alternating order. Take the mean of the four
warm cycles inside each process before pairing. Table entries are
median wall ns per owner for the full cycle with the regular,
uninstrumented proxy path, followed by median paired change.
The before and after times are independent medians.

| Workers | Hard limit | Exceptions off, before → after | Change | Exceptions on, before → after | Change |
|---|---|---:|---:|---:|---:|
| 1 | Default | 529 → 459 | −14.36% | 549 → 467 | −19.35% |
| 2 | Default | 380 → 238 | −39.91% | 403 → 219 | −45.15% |
| 4 | Default | 428 → 150 | −66.70% | 484 → 197 | −59.17% |
| 2, handoff | Default | 572 → 520 | −8.90% | 503 → 458 | −15.46% |
| 1 | 960 B | 237 → 230 | −5.71% | 292 → 347 | +5.02% |
| 4 | 960 B | 338 → 115 | −63.35% | 237 → 127 | −59.72% |

All 24 independent default-worker pairs improved across the first
three rows. The 960 B exception-on single-thread increase had two
wins in four trials. A handoff has a creator and a different destroyer
operating in sequence. A split workload has concurrent workers in
each phase. These comparisons do not support simultaneous access to
one object by different threads.

A second executable selects three paths at runtime. With four workers,
exceptions on and the default maximum, plain write time moved from
29.5 to 27.8 ns. Acquiring a proxy before those same writes moved
from 189.9 to 46.8 ns. The instrumented proxy setters moved from
188.8 to 52.9 ns. Destruction after plain writes fell from 48.7 to
29.1 ns. After proxy acquisition it fell from 161.4 to 41.0 ns.
The improvement on plain destruction is consistent with less work
on mapping return. Times vary with code layout, so the regular
executable above is the main comparison.

[Separate placement and handoff tests](results/g16l/workers_summary.csv)
cover G14, G15, the pre-handoff revision `5184d601e`, this revision and
a VM-only control. With 32,768 defaults and 1, 2 and 4 independent
workers, G16 third-cycle creation plus destruction took respectively
223, 134 and 95 ns, versus 225, 184 and 305 ns on G14. At 65,536,
one thread creating and a second retiring owners, fifth-cycle G16 cost
235 ns against 4,460 ns before handoff and 205 ns for G14. G16 had
65,536 hits and 519.3 MiB of private growth at the live sample. Before
handoff it had no hits and 1,032.5 MiB. Most of this handoff gain
predates this revision.

### Ordinary one-thread workload

[Same-process-size comparison](results/g16l/mass_comparison.csv) of
G14 slots `b47043cb6`, G15 Stable `562a88fa8` and G16. The first two
timings exclude the writes and verification. The full repeat includes
them. All three are ns per owner, 12 independent processes per cell
covering both modes and all orders. The repeat is cycle 2 (third wave).
Time and memory use separate runs. Each buffer holds the verified
integer and "alice", 72 used bytes. Process private growth in MiB
includes the address index and excludes the preallocated owner array.

| Live | Limit | Revision | Cold pair | Repeat pair | Full repeat | Live private | After trim |
|---:|---|---|---:|---:|---:|---:|---:|
| 2,048 | Default | G14 | 815 | 105 | 133 | 80.4 | 84.6 |
| | | G15 | 2,442 | 143 | 182 | 80.4 | 64.6 |
| | | G16 | 2,098 | 82 | 108 | 16.3 | 0.3 |
| 65,536 | Default | G14 | 892 | 210 | 293 | 581.7 | 583.4 |
| | | G15 | 2,537 | 392 | 535 | 581.7 | 70.0 |
| | | G16 | 2,078 | 210 | 350 | 517.8 | 5.3 |
| 131,072 | Default | G14 | 888 | 213 | 288 | 1,099.2 | 1,108.7 |
| | | G15 | 4,946 | 3,895 | 4,035 | 1,099.2 | 75.7 |
| | | G16 | 3,294 | 2,349 | 2,485 | 1,035.3 | 10.9 |
| 65,536 | 256 B | G14 | 226 | 141 | 203 | 132.8 | 133.0 |
| | | G15 | 2,489 | 402 | 546 | 581.7 | 70.0 |
| | | G16 | 183 | 115 | 181 | 36.7 | 5.2 |
| 65,536 | 960 B | G14 | 228 | 139 | 203 | 132.8 | 133.0 |
| | | G15 | 2,475 | 394 | 536 | 581.7 | 70.0 |
| | | G16 | 257 | 127 | 192 | 68.7 | 5.2 |

At 65,536 defaults G16 achieved [2.83–2.94 million full repeat
owners/s](results/g16l/mass_summary.csv) across modes. The p99 for
averages of 64 creations was 261–263 ns and for destruction 353–375 ns.
These are batch means. Caching is bounded. With 131,072 defaults
65,535 exceed the available 65,537 hot and spare entries. Their
mappings must be activated and released again. With competition for
the global budget other threads can have even fewer hits. The
[post-peak cases](results/g16l/after_peak_summary.csv) include a
65,536-wide host retaining 256 MiB where its 8,192-owner peer gets
only one hit.

**Rechecking the apparent tie.** A second series used fresh,
alternating AB/BA pairs, 12 per exception mode and 24 in total.
Median time changes on G16, with wins in parentheses. The two
summaries compare to [G15 and bounded G14](results/g16l/repeat_summary.csv)
and [G14 slots directly](results/g16l/slots/repeat_summary.csv).

| Reference | Maximum | Cold pair | Repeat pair | Full repeat |
|---|---|---:|---:|---:|
| G15 | Default | −17.63% (24) | −46.02% (24) | −35.05% (24) |
| G14 | Default | +131.55% (0) | +6.54% (6) | +23.30% (2) |
| G14 | 256 B | −18.51% (24) | −19.48% (24) | −12.15% (23) |
| G14 | 960 B | +12.68% (0) | −11.07% (23) | −6.08% (20) |

Against G14 default repeat creation improved 3.69%, destruction
regressed 29.23%. The repeat pair's interquartile interval for the
paired change was +0.60 to +9.39%. The smaller gap on the three-way
run did not reproduce. Against the [preceding G16](results/g16l/before_revisions_summary.csv)
the pair fell 4.95% (20/24), destruction fell 11.48% (24/24) and full
time fell 5.79% (22/24). A [four-link check](results/g16l/layout.csv)
of the same two G16 builds confirms lower repeat pair time on all
eight mode/offset combinations, with the median of the configuration
medians moving from 228.6 to 214.0 ns.

### Memory and cold activation

The [first process sample](results/g16l/first.csv) measured 28 KiB
of private growth on G16 versus about 64 MiB on G15. Creation took
33.55 versus 27.15 µs. The sparse owner index saves a largely fixed
amount as populations grow. At 65,536 defaults the mapped, committed
and resident amounts were 256 GiB, 256 MiB and 256 MiB. G14's default
had 512 MiB, 512 MiB and 256 MiB. Its initial payload was 8,128 bytes
and it could relocate towards a 64 MiB maximum. The G16 used-to-committed
ratio for 4.5 MiB of images is 1.76%. An explicit 256 B maximum brings
commitment to 32 MiB and the ratio to 14.06%.

A [VM-only control](results/g16l/stride.csv) with 32,768 pages
showed the same 128 MiB of touched data charging 128.25 MiB of
process private bytes densely and 256.51 MiB with 4 MiB spacing.
This difference was already visible before touching the pages.
In a shared reservation the sparse commit took 990 ns and first
touch 836 ns per placement. The dense per-page figures were 287 and
400 ns. The outcome is consistent with address translation overhead.
The counters do not identify individual kernel allocations. The
fixed default cannot use the denser spacing of a much smaller hard
maximum. No pages were moved out of the timed interval to claim a
faster cold creation.

### Regression checks and remaining costs

* At 69,632 simultaneous owners over 48 integer-write cycles there
  were exactly 3,080,239 hits and 262,097 misses in both versions.
  [Four relinks](results/g16l/region_offsets_summary.csv), including
  final trim, 16 pairs per mode. With exceptions off total time rose
  3.75% (one win), driven by check and destruction at +6.37% (no
  wins). With exceptions on total time fell 5.53% (16 wins), with
  check and destruction at −14.83% and creation and write at +4.67%.
  [Original binaries](results/g16l/region_reuse_summary.csv) also
  show the opposite directions when separated by mode.
* Across [mixed-limit relinks](results/g16l/mixed_offsets_summary.csv)
  the strict default/960 alternation took 0.21% more pair time and
  5.25% more full time (7/32 wins). The four-limit full time fell
  0.76%. Grouping defaults and 960 B owners reduced pair time 3.51%
  and increased full time 1.14%.
* [Ordinary operations](results/g16l/summary.csv) were faster in 67
  of 68 comparisons to main and 55 of 68 to G15 by paired median.
  The largest increase against G15 was a short-string operation with
  exceptions off (+4.37%). Replacing a string 32 times fell by 38.41%
  off and 27.82% on. Reserved integer writes fell 1.99% and 5.02%.
* [Long tail](results/g16l/tail_long_summary.csv), 1,024 batches per
  run. Both modes kept warm growth p99 at 0.2 µs balanced and 0.3 µs
  skewed. Cold skewed growth p99 was 1.6 µs. The cold skewed whole
  batch with exceptions on rose 5.11% by paired median against G15,
  while the cold balanced batch fell 2.18%.
* The [pressure matrix](results/g16l/pressure.csv) preserved 1,038
  balanced and 1,322 skewed writes before exhaustion at the 48 KiB
  logical boundary with nine fields. The two cases moved 55 and 52
  local blocks, copying 39,246 and 21,762 bytes. All 18 [growth
  traces](results/g16l/growth.csv) agree with G15. The 48 pressure
  cases agree apart from the recorded reservation of 65,472 instead
  of 53,184 bytes in 12 bounded Stable rows. There were no whole
  payload moves or implicit layouts in Stable.

### Verification and replay

The 346-test CMake Release suite passed on Windows, along with the
single-include, no-cache and ASan checks. The ASan handoff stress test
ran 18 waves with six workers and 624,240 checks per exception mode,
ending with zero charged batches. The mixed replacement differential
test covered 50,000 operations per mode. No ThreadSanitizer, C++26,
32-bit, non-Windows or second hardware family was tested.

Use the [preceding build instructions](G16_PLACEMENT.md#reproduction)
with fresh directories, `84aafcd00` as the adjacent control and the
historical controls for the handoff, mixed and post-peak comparisons.
Compile and stress before starting serial timing. The new commands
below assume an x64 MSVC environment with Python 3.10+, an unused
output root `$d`, the mass executables from `density.py` under
`$d/mass`, and the adjacent headers at `$before`.

```powershell
$b = "bench/varlen"
python -B "$b/control_pool.py" "$d/control-build" --prepare $before .
python -B "$b/control_pool.py" "$d/control-build" --measure "$d/controls"
python -B "$b/repeat_density.py" "$d/mass" "$d/slots" --slots
$r = "$b/results/g16l"
python -B "$b/check_controls.py" $r
python -B "$b/check_ranges.py" $r
python -B "$b/check_mixed.py" $r
python -B "$b/after_peak.py" $r --check
```

Compile [control_retention.cpp](control_retention.cpp) with the same
C++20 Release flags as the control driver. Cross exception modes
with `/DXBUFFER_THREAD_CACHES=0` and `=1`. Run five fresh processes
per executable and argument pair, using demand 1 or 64 and trim 0 or 1.

The screens in this archive describe exploratory variants, not shipping
options. The access and batch pilots used 6 cycles. The batch-size
variants (8, 32, 64) precede the single-block first miss. The layout
pilots use the flags and pad objects for `owner_layout.py` plus
`/FAcs`, 65,536 owners for four cycles, using cycle 2 and 3 separately
when inspecting variation. Reported layout-screen values use cycle 3.
`b` adds the single initial miss. In the inlining screen, `i` forces
MSVC inlining of retirement, `n` outlines release, `p` prefetches
payload, `a` and `r` inline control acquire and release, `l` outlines
local list access and `s` uses 16 controls. The rotation screen adds
the reentry guard. `f` inlines the original spare save, `x` inlines
the existing-batch store, `w` saves the incoming mapping directly,
`d` rotates the previous hot entry, `m` uses minimum updates for dirty
marks and `u` directly resets the logical length. The selected `du`
also gained explicit control trim for the production measurements.
