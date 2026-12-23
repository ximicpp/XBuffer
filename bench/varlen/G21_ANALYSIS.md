# G21 · Hot root proxies and nested writes through candidate 3

See [the final implementation and results](G21.md). This note records
the investigation and the first three candidates through `21da25b90`.
Here “final” and unqualified G21 results refer to candidate 3, which
predates the last change to the vector length check.

Local branch `codex/g21-proxy-layout`. The controls are G19
`23d63b996fb510c60ed3def93b60b1d6a901f7a9` and G20
`0e8cbf92598a7255cd3d666b933362195dfd1958`.
See [G20](G20.md) for the earlier measurement and [replay](check_g21.py)
for the definitions used here.

## Reproducing and separating the two effects

The [original G20 images](results/g21/original.csv) reproduced the
exception-enabled hot_proxy slowdown of 3.41% at **3.37%**, 31 slower
pairs out of 40, CPU 6, 12 ms per case. Each call creates an owner,
assigns a 64-byte string, runs 8,192 increments via
`b.root().id() += i + 1`, checks the result and destroys the owner.
Time per increment includes its share of that surrounding work. The
G19 and G20 inner loops have identical section offsets, lengths and
SHA-256 within each pad. G20's small-record initializer does no work
in that loop.

* [Predecessor test](proxy_context.py) used the same executable per
  build and pad, selecting a prefix at runtime. G20 vs G19 was +7.34%
  with the proxy first, +1.50% with non-nested predecessors, +1.46%
  after the original prefix and +7.95% after the nested cases alone
  ([24 pairs per prefix](results/g21/context.csv)). Executing nested
  writes beforehand is unnecessary to reproduce the effect.
* [Whole-program shifts](proxy_shift.py) relinked each of the two
  original objects 14 ways. The prefix moved the loop and the driver.
  Each G19/G20 pair still matched in loop address and bytes. The paired
  effect ranged from −1.10% to +6.45% across placements
  ([maps](results/g21/shift/positions.csv), [times](results/g21/shift/shift.csv)).
* [Restoring addresses](proxy_restore.py) isolated three cumulative
  shifts. The shorter emplace_hooked, nested and trace spans moved later
  symbols by 64, a further 80 and a further 128 B. The last difference
  originates in trace, which only runs at duration zero. The experiment
  linked one G20 object with all eight combinations of uncalled functions
  placed after these spans. The 219 loop bytes, start offset 43,872 and
  total number of non-padding symbols remain constant. The
  [fully restored link](results/g21/restore/positions.csv) matches
  all 1,356 G19 symbol offsets. MSVC supports selecting individual
  functions at link time via
  [function-level linking](https://learn.microsoft.com/en-us/cpp/build/reference/gy-enable-function-level-linking?view=msvc-170).

| Restored 64 / 80 / 128 B | Median ns per increment | Paired vs G19 |
|---|---:|---:|
| G19 control | 1.3202 | — |
| 0 / 0 / 0 | 1.3899 | +4.43% |
| 1 / 0 / 0 | 1.3890 | +5.26% |
| 0 / 1 / 0 | 1.3457 | +1.23% |
| 1 / 1 / 0 | 1.3231 | +0.44% |
| 0 / 0 / 1 | 1.3368 | +0.57% |
| 1 / 0 / 1 | 1.3922 | +5.51% |
| 0 / 1 / 1 | 1.2942 | −2.32% |
| 1 / 1 / 1 | 1.3114 | −1.67% |

[Fourteen shuffled turns](results/g21/restore/samples.csv) give direct
evidence of sensitivity to the surrounding image. The two main
versions also differ elsewhere in the linked program. These experiments
cannot attribute the difference to a particular predictor, cache or
pipeline event. The code change reduces the amount of work exposed to
placement. No dummy instructions, alignment directives or benchmark
types enter the library.

For 16 nested records with exceptions disabled, rerunning the
[33-position G20 binaries](results/g21/original/medians.csv) gave
**13.37%** at 32 KiB (234.90–266.31 ns) in a single schedule. The
previous three-schedule result was 11.49%. Both this case and the
default use 1,656 bytes with 24 free, a hot pool hit, zero growth and
the same verified image. Capacity also changes the timed batch from
16 to 64 owners. [G20's crossed diagnostic](results/g20/factor/samples.csv)
put 32 KiB spread at 6.52% when moving the caller alone in 32-byte
steps and 1.27% when moving only the allocation helper. These are
different links and a coarser grid than the primary 16-byte sweep.
The caller's repeated work and its placement are the main targets.

## Implementation and rejected alternatives

The [root proxy](../../xbuffer_buffer.hpp) now constructs one anchor
at the image's fixed first block. A matching bound key implies typed
access. Direct roots live at that offset. For reflected roots the
standard-layout wrapper starts with its sole aligned byte array
([C++ layout](https://eel.is/c++draft/class.mem.general),
[construction and lookup](../../xbuffer_schema_hash.hpp)).
A live control and matching key avoid dynamic lookup and pointer
subtraction. On a first request, reject a mismatch before allocating.
Recheck after control acquisition because the allocation handler can
replace the root. Other types still use the existing schema and image
checks. The helper returns a control pointer. The caller always
captures the current version. Old proxies retain their old versions.
There is no new lifetime cache, extra owner field or opt-out from
tracking. The helper uses the project's
[noinline](https://learn.microsoft.com/en-us/cpp/cpp/noinline?view=msvc-170)
boundary.

The [first-block allocator](../../xbuffer_proxy.hpp) now checks the
free total against the aligned request on its first bump attempt.
A smaller sum excludes every individual hole. Equality still goes
through the directory, as does any larger sum. If the tail lacks space,
keep the previous policy, capacity checks and fallback. The test simply
moves the existing exact exclusion before the call to first_block_slow.
This preserves which block is selected.

Development screens ran separately from validation. Each dense screen
used five turns at 3 ms per case, 33 positions and an unpadded control.
Use them to select ideas, not as final estimates.

* [Hot screen 1](results/g21/pilot/h1.csv) exposed the cost of keeping
  the first acquisition in the loop. Computing the offset differently
  alone was insufficient. Returning an entire proxy from an outlined
  helper sped up hot access but [raised](results/g21/pilot/d1/medians.csv)
  the 32 KiB median from 251.5 to 268.2 ns.
* [Hot screen 2](results/g21/pilot/h2.csv) compared pointer returns,
  different type-check orderings and changes to compound operators.
  The pointer result kept the hot gain. Compound operators stayed
  unchanged, including their argument and aliasing semantics.
  [Testing the pointer change alone](results/g21/pilot/d2/medians.csv)
  gave 259.7 vs 251.2 ns. Moving the bump check forward recovered most
  of the difference. Checking a fresh string before attempting an
  overwrite was promising in combination.
* [Screen 3](results/g21/pilot/d3/medians.csv) showed why median alone
  is unsafe for selection. The single variant took 241.9 vs 251.8 ns
  but increased spread from 11.1% to 14.8%. Passing the anchor by
  reference to an outlined growth helper cost 300.5 ns.

* [Screen 4](results/g21/pilot/d4/medians.csv) tried taking the
  payload from the validated control. The plain variant got down to
  238.8 ns at 32 KiB, but spread grew from 8.3% to 11.3%, standard
  deviation from 5.1 to 7.0 ns. It also widened the default sweep.
* [Screen 5](results/g21/pilot/d5/medians.csv) compared outlining
  the first allocation to outlining only the growth of an existing
  external block. With the latter and a control pointer (`delta`),
  32 KiB spread dropped from 9.9% to 8.1%, standard deviation from
  5.2 to 3.7 ns and P90/P10 minus one from 5.4% to 3.4%. Its default
  spread increased from 8.5% to 10.2%. This selected the first
  implementation for independent validation.

### Rejected implementation

The [first implementation](results/g21/first/iteration1.diff.txt)
checked the first external allocation before trying an overwrite and
outlined growth of a bound string. The
[complete operation suite](results/g21/first/ordinary/summary.csv)
rejected it. Labels g21 **inside first/** refer to this version only.
It sped up the proxy by 14.53% in the [extra 40 pairs](results/g21/first/proxy.csv)
but slowed repeated 64 B overwrites by 65.84% off and 60.04% on.
Writing 200 records after reserving the vector slowed by 19.44%
and 21.91%. A shorter caller and fewer allocation calls did not
protect the other common paths.

The [first dense run](results/g21/first/fine/medians.csv) also
coincided with a [machine load spike](results/g21/first/activity.csv)
above 75%. Both versions showed unusually large extremes. Stopped
the schedule after the operation failure, preserved completed runs
and kept these measurements separate from final validation. The
activity logger stopped during fine2. No timing from that build is
pooled with the final version.

The [next screen](results/g21/pilot/h3.csv) restored overwrite-first
assignment and the original live tail preflight. It compared all 21
common cases in both modes before the [sixth dense screen](results/g21/pilot/d6/medians.csv).
Reordering the key and control tests and using the control's current base
were competitive. The [last operation screen](results/g21/pilot/h4.csv)
also tried outlining every first allocation. That increased the cost
of 200 pre-reserved records by 6–8%. Keep the bump inline. First
character storage retains the existing lifetime start, alias-safe copy,
terminator and publication order. Hooked, stale, failed first allocation
and general growth paths keep the existing fallback.

The [seventh sweep](results/g21/pilot/d7/medians.csv) selected
`vfast`. On 32 KiB its worst position fell from 269.8 to 258.7 ns
and spread from 13.2% to 10.8%. Its 290.9 ns default maximum at
+96 was a concern. The validation grids below retain that position.
This version checks the verified type key first and passes the live
control's base to the bounded bump. The string overwrite runs first.
Only after a miss does it need the scalar length for the first block
and larger allocation tests. Checking the null head before the inline
flag lets a newly appended string take the shorter branch. The
eligibility limits and placement decisions are unchanged.

### Second implementation and the owner control

The [second implementation](results/g21/trial/iteration2.diff.txt)
passed the complete functional checks and solved the original hot proxy
regression. See its [separate analysis](G21_TRIAL.md) for the two
access suites, absolute times, dispersion, repeated grids, leave-one-out
tests and population failures. Its default warm creation + destruction
took 17.13% longer at 65,536 live owners and 12.89% longer at 131,072
despite leaving the pool unchanged. This ruled it out.

[Screen 8](results/g21/pilot/d8/medians.csv) tested removing
duplicate string checks by dispatching once on the head state after
a failed overwrite. The 32 KiB median was 259.5 ns on G20. With
`bound` the spread fell from 10.8 to 10.6%, but median cost rose
to 270.3 ns. Using just a specialized block round-up (`short`)
gave 22.7% spread. These alternatives were discarded.

The [owner workload](mass.cpp) builds the whole population,
times the writes and validation separately and then times destruction.
A root lookup is absent from the creation interval. The [linked
instructions](results/g21/shape/factory.csv) in the two creation
functions agreed between G20 and the second candidate after normalizing
linked addresses. Their offsets differed by 176 B in each exception
mode. The call site in main changed register allocation and stack
positions. Its entry and that of make_ctl shifted 80 B. These are
effects of code generation for the surrounding program.

* The [first relink](results/g21/relink/positions.csv) put unused
  functions in a separate object. The linker put that whole object first.
  This matched the starts of main and make_ctl. The creation functions
  still differed by 96 B. The original check expecting equal starts
  for all four correctly failed. Keep it as a partial control and check
  both observed displacements in the [replay](proxy_population.py).
  In eight turns of 65,536 owners, the warm creation difference
  without exceptions was +36.84% as linked, +37.36% with matched main
  and +37.74% another 256 B later. With exceptions the figures were
  −1.09%, +34.10% and −1.70%. Changing the placement alone can be
  enough to bring back a large penalty on this machine.
* The [second relink](results/g21/aligned/positions.csv) included
  both gaps in the original translation unit. Unpadded code sections
  matched the old executables before timing. This lets the linker
  move the two ranges separately and match all four starts. Compare
  [samples](results/g21/aligned/samples.csv) within this build.

| Exceptions | Positions | Warm create, paired | Warm create + destroy, paired |
|---|---|---:|---:|
| Off | Original | +38.08% | +15.52% |
| Off | Four aligned | −0.64% | −1.42% |
| Off | Four aligned, +256 B | −0.81% | +10.00% |
| On | Original | −1.26% | +0.66% |
| On | Four aligned | −0.74% | −2.76% |
| On | Four aligned, +256 B | +0.98% | +2.92% |

Factory placement relative to the caller is sufficient to remove the
large creation penalty here, even with the different caller bodies.
The remaining +10.00% pair cost includes destruction. Neither the
four entry addresses nor the new proxy fast path fully determine it.

### Factory and final selection

The first [combined screen](results/g21/pilot/s1/mass.csv) compared
root validation and construction across both exception modes. It
ran the original mass binary at 65,536 owners, four pads and two
orders per mode as well as [21 common operations](results/g21/pilot/s1/hot.csv).
The version with the simple inline key check (`simple`) lost the
hot gain. Moving root construction into the constructor but keeping
the default factory forwarding through the two-argument factory
(`direct`) still cost +15.9% off and +11.3% on for warm owners.
Making both factories return a newly constructed object (`single`)
gave −0.6% off and +2.8% on. The forced out-of-line constructor
had a small warm cost but weaker nested writes.

The final [owner](results/g21/pilot/s2/mass.csv),
[operation](results/g21/pilot/s2/hot.csv) and [dense](results/g21/pilot/d9/medians.csv)
screens compared six combinations plus G20 and `vfast`. The
selected `both` variant uses a boolean key-or-schema check both
before an initial allocation and after acquiring the control.
It returns a typed object directly from each factory, using the
existing private constructor to initialize the root. This removes
a named return object and the forwarding step. The C++ rules for
[returning an object](https://eel.is/c++draft/stmt.return) and
[optional named return optimization](https://eel.is/c++draft/class.copy.elision)
explain the language difference. The compiler can already optimize
the named return. The [benchmark](mass.cpp) has its own conditional
return and may still move a temporary. No pool budget, control
lifetime or layout of an owner changes.

* In this screen, `both` changed warm pair cost +0.6% off and +1.4%
  on. It improved proxy access 16.6% and 15.4%. Letting the compiler
  choose constructor inlining (`natural`) cost +35.2% on for the
  warm pair. Moving just the in-place bump back to the owner's base
  (`owner`) gave a smaller 32 KiB spread but raised unpadded time
  from 248.42 to 251.24 ns and the standard deviation from 6.0 to
  6.2 ns.
* `both` improved unpadded default / 32 KiB times to 245.66 / 242.27
  ns vs 258.33 / 248.42 ns and maxima to 268.89 / 260.43 ns vs
  274.59 / 262.73 ns. Its 32 KiB spread was 11.93% vs 12.06%,
  with default spread 10.91% vs 9.96%. Default SD rose from 5.6 to
  7.2 ns. The validation below tests sensitivity independently.

## Validation protocol

Windows 11 x64 build 26300, i9-13900K, 4 KiB pages, MSVC 19.44.35230,
C++20, `/O2 /MT /DNDEBUG`. The operation controls compare both
`/EHsc` and `/EHs-c- /D_HAS_EXCEPTIONS=0 /DXBUFFER_NO_EXCEPTIONS=1`.
The nested placement sweeps use exceptions disabled, matching the
original 11.49% question. Formal runs use one executable at a time
on logical CPU 6, after regression work. [Activity](results/g21/activity.csv)
is machine-wide and does not measure competing work on that CPU.

* [Ordinary calls](results/g21/ordinary/raw.json) rotate all six
  orders of three builds per pad, mode and suite with 18 ms per case.
  The independent [hot proxy repeat](results/g21/proxy.csv) runs
  the entire 21-case program, ten turns × four pads × three builds,
  12 ms per case. Ratios are medians of paired cost ratios.
* [Regular](results/g21/main/medians.csv) and
  [dense](results/g21/fine/medians.csv) links shift only `nested`
  by 0 through 512 B in 32 or 16 B steps. One object per build and
  grid. Link maps check all other named positions at each step.
  Each grid has three independently shuffled schedules of 8, 6 and
  6 turns at 6, 5 and 5 ms. Compute median ns/owner at each position
  per schedule, then its median across schedules. Report
  `100 × (max / min − 1)` across the positions. The unpadded image
  (−1) runs separately. All observations are retained.
* [Matched offsets](results/g21/matched/medians.csv) align the
  candidate caller with the baseline at all 33 section offsets using
  a fixed extra prefix. This holds the caller start fixed across
  versions while its internal instructions and other functions
  can still differ. [Group shifts](results/g21/group/medians.csv)
  move the caller with helpers. Both are separate controls.
* The [factor diagnostic](results/g21/factor/points.csv) crosses
  batch size and initial capacity, varying either caller or helper
  placement in a separate program. The [trace](results/g21/trace.csv)
  also runs outside timing and compares complete payload hashes across
  all three builds and exception settings.

## What changed on the measured paths

The [linked instructions](results/g21/loops.csv) explain why comparing
the distance to the backedge is insufficient. With exceptions enabled
the [rejected version](results/g21/first/loops.csv) placed the initial
string assignment between two hot blocks. Its 573 B backedge span
included instructions skipped by the steady-state increment. The
[replay](proxy_repeat.py) follows the observed live-control, matching-key,
plain-version and valid-base branches through the integer addition,
then back to the start. These are static counts of the selected path.

| Unpadded hot_proxy, exceptions enabled | G20 | G21 |
|---|---:|---:|
| Backedge span including cold blocks, B | 219 | 138 |
| Instructions on a successful increment | 31 | 21 |
| Sum of those instruction lengths, B | 107 | 70 |
| Helper calls taken by that increment | 0 | 0 |

The key-first path skips a redundant null test when the control is
already present. The recheck on a first allocation has moved out of
the common sequence. A constant 40-byte
offset replaces the add/subtract through the image pointer. The anchor
version test and null checks are still present.

| Records and initial payload | First allocations | Slow entries G20 → G21 | Directory searches | Used / free B |
|---|---:|---:|---:|---:|
| 16, default | 17 | 12 → 2 | 3 | 1,656 / 24 |
| 16, 32 KiB | 17 | 12 → 2 | 3 | 1,656 / 24 |
| 200, default | 201 | 196 → 174 | 182 | 19,968 / 224 |
| 8,192, default | 8,193 | 8,188 → 8,166 | 8,176 | 754,288 / 400 |

The reduced helper traffic is concentrated at small counts. Identical
directory searches are expected. The original helper could already
skip them when fragments were too small. A failed bump can still lead
to a directory check. The first two rows keep one such futile lookup.

[All 144 pressure records](results/g21/pressure.csv) match across
G19, G20 and G21 after removing the version label. Under a 49,152 B
limit with nine strings incremented by 31 B, Stable accepts 1,038
uniform or 1,322 skewed writes (80% to the first string). Local moves /
bytes copied remain 55 / 39,246 and 52 / 21,762 respectively. Stable
shows zero whole-buffer copies and zero implicit layout changes.
The explicit legacy policy in this comparison still allows relayout.

The [normalized listing](results/g21/shape/shape.csv) and
[screen-to-release hashes](results/g21/shape/agreement.csv) check
independent rebuilds of both variants. The [matched-address control](results/g21/matched/medians.csv)
adds a 656 B prefix to the candidate. No alignment or padding appears
in the production headers.

## Reliability

[Verification index](results/g21/verification.csv) and
[record initialization](results/g21/init.csv). Release C++20 CTest
passed 346/346, including the handler replacing the root during
first acquisition. The 22 C++26-only targets do not participate.
The extended [regression test](../../tests/test_proxy_limit.cpp)
also passes against unmodified G20. It checks wrong-type access before
and after acquisition, repeated integer updates, transaction rollback
through a newly acquired proxy, same-address type replacement and
switching back. Null, zero-prefix and nonzero inline strings cross the
inline and small-block boundaries. Existing cases cover aliases, exact
holes, exhaustion, failure atomicity, stale paths, reload and delta
tracking.

Both exception modes passed the proxy ASan tests, 100,000-step
differential and 80,000-step stress runs, 50,000 mixed replacements,
thread handoff (692,832 checks, none left at teardown), cache-disabled
proxy suite, MSVC single header and clang-cl checks. Scrub and no-slot
checks also passed with exceptions off. The 252, 256 and 260 B record
test compared the serialized output byte for byte across the four
MSVC ASan builds. These are local Windows observations.

A further factory test alternates 32 default and 960 B creations,
checks exactly one construction per reflected member and writes via
a fresh proxy. Testing a default expression on the root's scalar
field originally failed in both G20 and G21. A reflected root
initializes its members individually, so the counter belongs in a
member type that actually gets constructed. Both exception settings
passed this revised test in both builds.

## Full-program access results

The independent [40-triplet repeat](results/g21/proxy.csv) reproduced
the original regression at +3.65%, with all four pad medians positive.
G19, G20 and G21 took 1.3200, 1.3685 and 1.1530 ns per increment.

| Exceptions enabled | Median paired time change | Faster pairs | Range of pad medians |
|---|---:|---:|---:|
| G20 vs G19 | +3.65% | 4/40 | +2.45% to +5.22% |
| G21 vs G19 | −12.83% | 40/40 | −13.62% to −10.23% |
| G21 vs G20 | −15.39% | 40/40 | −17.48% to −14.60% |

A −15.39% cost change corresponds to approximately 18.2% higher
throughput. A median paired ratio can differ from a ratio of medians.
The separate [24-triplet operation suite](results/g21/ordinary/summary.csv)
also found −15.51% vs G20 and −13.31% vs G19 with exceptions enabled,
24 wins each. With exceptions disabled it gives −16.68% and −16.95%.
These cases include reconstructing the root proxy on every update.
A stored proxy avoids that step.

The [factory disassembly](results/g21/shape/factory.csv) still
contains calls to the untyped move constructor and destructor in
the outer conditional factory. With exceptions disabled, main calls
the core constructor and make directly instead of going through the
two-argument create. With exceptions enabled main calls make_owner
and that function calls the untyped constructor and make. The code
changes affect surrounding loops even when the allocation code
itself is unchanged.

## Sensitivity across placements

The [load log](results/g21/activity.csv) shows substantial changes in
machine-wide activity, including 94% during the end of the first
dense schedule. Retain the full results below. Neither these
experiments nor single-site timings are estimates of timings on
an otherwise idle machine.

| Three schedules | G20 min / median / max ns | G21 min / median / max ns | Relative spread G20 → G21 | SD ns | Paired change across sites |
|---|---:|---:|---:|---:|---:|
| 33 default | 247.61 / 264.69 / 278.95 | 246.29 / 262.16 / 273.12 | 12.66 → 10.89% | 6.12 → 6.87 | −1.83% |
| 33 at 32 KiB | 235.95 / 254.03 / 268.33 | 234.27 / 250.57 / 263.18 | 13.72 → 12.34% | 6.77 → 7.17 | −0.23% |
| 33 at 256 B | 319.46 / 333.31 / 340.87 | 318.94 / 325.18 / 341.11 | 6.70 → 6.95% | 4.93 → 5.00 | −2.01% |
| 17 default | 259.39 / 273.97 / 280.59 | 252.79 / 272.66 / 278.95 | 8.17 → 10.35% | 5.45 → 7.85 | −0.91% |
| 17 at 32 KiB | 256.17 / 264.93 / 272.02 | 244.24 / 262.84 / 266.56 | 6.19 → 9.14% | 4.38 → 6.54 | −1.27% |
| 17 at 256 B | 330.58 / 344.55 / 352.93 | 328.48 / 338.41 / 344.94 | 6.76 → 5.01% | 5.21 → 3.76 | −1.41% |

The dense 32 KiB maximum dropped by 5.15 ns. The minimum fell by
1.68 ns, leaving a 3.48 ns narrower range before rounding. This
accounts for −1.47 percentage points, partly offset by +0.09 points
from the lower denominator. The unpadded dense images took 261.13 →
253.40 ns at default and 250.88 → 243.91 ns at 32 KiB. The default
+96 B position was 263.26 → 267.43 ns. The 290.9 ns peak of the
earlier screen did not recur there.

* The three dense spreads at 32 KiB were 10.36 / 14.10 / 9.42%
  for G20 and 11.15 / 12.34 / 10.33% for G21. Removing a turn
  and recomputing all medians favored G21 in 18/20 deletions
  (−2.63 to +0.49 percentage points). At default this was 20/20.
  Both regular grids favored G20 in all 20 deletions. These are
  correlated samples of sensitivity to the choice of turns.
* At 32 KiB, giving all 20 dense turns equal weight instead of
  aggregating three schedule medians gives **11.49 → 12.31%**.
  Dividing each turn by its median before the same schedule
  aggregation gives **9.67 → 11.45%**. P90/P10 minus one grows
  from 6.28 to 7.70%. At default equal weighting gives 10.63 →
  10.05%, centering gives 8.47 → 8.80%. The reduction in the
  primary spread does not establish a general reduction in cost
  variation. In particular, the old 11.49% from G20 cannot be
  used as a control measured simultaneously with G21.
* The regular grid samples just two start residues modulo 64.
  The G20 means at 0 and 32 were 266.60 and 261.09 ns at 32 KiB.
  The G21 means at 16 and 48 were 257.13 and 263.67 ns. The dense
  grid samples all four residues. Changes in the grid and absolute
  addresses change which extremes contribute to the range.
* With [matched caller addresses](results/g21/matched/medians.csv),
  G21 won 22/33 sites at 32 KiB. Median 267.43 → 262.52 ns,
  maximum 283.97 → 277.06 ns, SD 7.92 → 7.09 ns and spread
  13.28 → 13.30%. Default median 277.36 → 274.12 ns, spread
  8.61 → 13.87%. When [moving the caller with helpers](results/g21/group/medians.csv),
  32 KiB median 263.84 → 258.68 ns, spread 10.41 → 12.70%.
  Default median 275.34 → 270.51 ns, spread 8.51 → 14.30%.
* [Capacity × batch diagnostic](results/g21/factor/samples.csv).
  At 32 KiB, batch 64, moving the G21 caller yielded 13.95%
  vs 4.75% for moving only the helper. Across the six combinations
  the ranges were 13.94–22.27% and 4.75–13.03%. These runs were
  heavily affected by machine load. The [previous candidate](G21_TRIAL.md)
  saw 10.23% and 2.05% at 32 KiB. Caller placement matters even
  with no growth. No hardware performance counters were collected.

## Owner and memory checks

[Forward](results/g21/population/times.csv) and
[reverse](results/g21/population/reverse/times.csv) order, 32 pairs
per row and wave, both exception settings and four pads. Independent
medians of creation + destruction are in ns/owner. Percentages are
median paired time changes, with full including writes and checks.
Wave 0 starts cold and wave 2 reuses the pool.

| Owners | Limit | Cold G20 → G21 | Pair / full | Warm G20 → G21 | Pair / full |
|---|---|---:|---:|---:|---:|
| 65,536 | Default | 1,959.05 → 1,966.26 | +0.87 / +1.04% | 162.43 → 162.97 | −0.79 / −0.80% |
| 65,536 | 960 B | 225.44 → 229.64 | +0.67 / +0.72% | 95.08 → 97.08 | +0.58 / +0.94% |
| 65,536 | 4,032 B | 525.87 → 527.18 | +0.22 / +0.28% | 101.96 → 101.49 | −1.35 / −0.87% |
| 131,072 | Default | 3,293.18 → 3,215.58 | −0.66 / −0.82% | 169.34 → 165.71 | −0.95 / −0.83% |
| 131,072 | 960 B | 230.14 → 230.70 | +1.73 / +1.38% | 95.76 → 95.80 | +1.22 / +1.87% |
| 131,072 | 4,032 B | 707.75 → 710.84 | −0.74 / −0.83% | 106.37 → 104.35 | −0.65 / +0.08% |

Default warm pair differences in the two schedules separately were
−0.68 / −1.19% at 65,536 and −0.95 / −1.04% at 131,072. The latter
paired warm creation alone changed −0.35%, destruction −1.59%.
These comparisons rule out a repeat of the large second-candidate
warm penalty under the same protocol. Small changes have mixed signs.

[Memory snapshots](results/g21/population/memory.csv) are taken
separately, with the host array and owner index already acquired,
131,072 live buffers, 72 B used each. The table gives median bytes
per owner over three waves, both modes and both runs. Mappings
include spare ranges and counters. The private column is a process
delta and includes additional system and allocator charges.

| Limit | Logical | Mapped average | Committed / resident | Private G20 → G21 | G21 working set |
|---|---:|---:|---:|---:|---:|
| Default | 4,032 | 4,194,816 | 4,096 / 4,096 | 8,298.91 → 8,298.03 | 4,181.19 |
| 960 B | 960 | 1,024 | 1,024 / 1,024 | 1,113.53 → 1,113.50 | 1,105.81 |
| 4,032 B | 4,032 | 4,128 | 4,096.03 / 4,096.03 | 4,191.33 → 4,191.33 | 4,177.72 |

The default limit remains 4,194,240 B of payload in a 4 MiB region
including the 64 B header. Committed-byte utilization is about 1.76%
for this tiny message vs 7.03% at the explicitly smaller 960 B
limit. The respective idle caches retain 4,096 / 1,024 B per owner.
Explicit trim left zero mapped and committed Stable bytes for every
size and limit. In the [host vector control](results/g21/population/host.csv)
with 65,536 owners, the 256 B host objects are charged to the process.
The measured index delta was zero. Default live private bytes per
owner were 8,561.34 → 8,562.25, idle 8,305.12 → 8,305.97 and after
trim 83.66 → 84.50. The change leaves the tradeoff between maximum
capacity and memory density intact.

## Tail latency

[32 paired runs per row](results/g21/tails/tail_long_summary.csv).
The [workload](skew.cpp) times 2,048 batches of 1,024 appends of
31 B to nine strings at a 48 KiB limit. A separate pass times just
the appends exceeding the string's capacity (70 or 68 per batch),
including any allocator work. The event can be local to one string.
Trimming before a cold batch is outside timing. Times below are
medians of run p99s in µs. Percentages compare matching runs.

| Exceptions | Distribution / pool | Growth G20 → G21 | Change | Batch G20 → G21 | Change |
|---|---|---:|---:|---:|---:|
| Off | Even cold | 1.50 → 1.45 | −3.13% | 39.25 → 38.65 | +6.67% |
| Off | Skew cold | 1.50 → 1.50 | 0% | 34.15 → 35.05 | +5.83% |
| Off | Even warm | 0.20 → 0.20 | 0% | 11.75 → 11.80 | 0% |
| Off | Skew warm | 0.30 → 0.30 | 0% | 12.70 → 12.40 | −1.27% |
| On | Even cold | 1.50 → 1.45 | −3.33% | 39.95 → 38.35 | −3.17% |
| On | Skew cold | 1.50 → 1.50 | 0% | 35.90 → 34.55 | −3.47% |
| On | Even warm | 0.20 → 0.20 | 0% | 11.40 → 11.40 | 0% |
| On | Skew warm | 0.30 → 0.30 | 0% | 12.25 → 12.10 | −1.99% |

The growth-specific percentiles were maintained at this timer
resolution. The two exceptions-off cold batch paired increases require
separate attention. Batch p99 includes the rest of the workload and
varies more than the per-growth samples.

## Additional checks

### Replacing only the first schedule

After two consecutive 10 s intervals below 35% machine-wide activity,
the original first schedules were [repeated](results/g21/repeat/activity.csv)
with identical images, duration, seed and order. Machine load peaked
at 30.51% during the dense repeat and 28.92% during the regular one.
The replacement analysis shares the other two schedules with the
primary analysis and checks the effect of the initial load spike.

| Grid and case | Median ns G20 → G21 | Maximum ns G20 → G21 | Spread G20 → G21 | SD ns |
|---|---:|---:|---:|---:|
| [33](results/g21/repeat/medians.csv) default | 271.91 → 270.15 | 279.19 → 277.70 | 7.47 → 9.19% | 5.04 → 5.86 |
| 33 at 32 KiB | 261.25 → 260.21 | 272.00 → 266.29 | 9.55 → 9.23% | 5.18 → 5.62 |
| [17](results/g21/regular/medians.csv) default | 273.97 → 272.66 | 280.59 → 278.95 | 7.20 → 9.78% | 5.11 → 7.79 |
| 17 at 32 KiB | 264.93 → 262.84 | 272.61 → 267.15 | 6.42 → 9.38% | 4.47 → 6.40 |

The isolated dense repeat at 32 KiB gave 9.61 → 9.86%. The
replacement aggregate at 32 KiB wins 21/33 sites. Its spread shrinks
under 13 of 20 turn deletions. Turn centering gives 9.78 → 9.64%.
Equal weighting gives 9.08 → 9.59%. The faster maximum is a more
consistent benefit than lower dispersion.

### Independent 33-site comparison

A [new order](results/g21/holdout/medians.csv), seven turns, 6 ms per
case, seed 5381, compares the original pilot links (`g20`, `owner` and
`both`). Here `both` is the selected implementation. At 32 KiB the
unpadded times were 259.76, 248.17 and 242.26 ns. Medians were
254.34, 255.37 and 252.77 ns. Spreads were 12.67%, 14.36% and
13.81%, with maxima 265.69, 269.18 and 267.90 ns. At default they
were 11.08%, 13.23% and 12.59%. The selected implementation won
20/33 sites in both cases. The maximum and spread at 32 KiB still
have counterexamples. Switching to `owner` would not address them.

### Full workloads

Each column gives the paired percent change vs G20 in the original
suite and the [identical-image repeat](results/g21/repeat/ordinary/summary.csv).
A positive value costs more. No selection of the most favorable pad.

| Operation | Off, first / repeat | On, first / repeat |
|---|---:|---:|
| Read field | −12.48 / −12.27 | −12.37 / −12.66 |
| Write field | −14.39 / −14.36 | −13.95 / −14.42 |
| Short string | −25.73 / −29.97 | −18.06 / −15.56 |
| Hot proxy | −16.68 / −15.99 | −15.51 / −16.21 |
| Overwrite 64 B | −1.39 / −2.86 | −4.48 / −5.21 |
| Assign 12 KiB | +0.74 / +1.16 | +3.45 / +3.61 |
| One record, 256 B | +5.56 / +2.57 | −0.98 / −0.52 |
| 16 records, 256 B | −5.90 / −4.48 | −4.71 / −5.22 |
| 16 records, default | −7.08 / −6.64 | −4.67 / −3.54 |
| 16 records, 32 KiB | −6.70 / −6.50 | −4.28 / −4.73 |
| 200 records, 256 B | −1.60 / −0.35 | −2.19 / −2.78 |
| 200 records, vector reserved | +0.54 / +0.39 | −2.39 / −3.53 |
| Reserve and write 2,048 integers | +3.57 / +1.74 | −1.89 / −0.41 |
| Two writers alternating | +0.19 / −1.00 | +10.63 / +11.02 |

The [tail repeat](results/g21/repeat/tails/tail_long_summary.csv) used
the same 32 paired runs of 2,048 batches. All eight paired growth p99
differences rounded to zero. Cold batch p99 changed +2.77% even and
−3.80% skewed with exceptions disabled, −1.67% and +0.64% enabled.
Changes of a few percent in batch tails are not stable enough to
promise a general gain. The exceptions-off even cold increase has
the same sign in both runs.

### Two writers

In [alternate](integers.cpp), v and its copy w take turns pushing
into the same reserved vector. After the first push, the other proxy
has an outdated length. Each mismatch normally calls reload_size.
The new root and factory logic runs before the loop. The
[matched-start experiment](proxy_alternate.py) verified that both
unpadded code sections matched the corresponding operation binaries.
It then held all other symbols still within each series and paired
the caller starts across builds by adding 336 B before the G20
caller. In six turns at each of [33 starts](results/g21/alternate/positions.csv)
the exception-enabled penalty ranged from +3.35 to +18.14%, median
+11.34%, with zero faster sites. The [unpadded control](results/g21/alternate/samples.csv)
alone gave +0.40%. Moving the caller does not remove the problem.
The compiler reordered stores, changed stack locations and separated
the final compare from its backward branch by a load. The mismatch
calls still exist. These observations do not isolate a single
instruction as the cause.
