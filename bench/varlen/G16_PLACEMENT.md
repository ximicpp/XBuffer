# G16 · Relative placement and repeated Stable acquisition

Production headers at `84aafcd00`. At 69,632 live owners with
exceptions enabled the total time including trim fell by 12.70%
versus the handoff build across four relinks. This still left
a 3.49% gap to the pre-handoff build. At 65,536 defaults on a
single thread G16 beat G15 on every independent cold and repeat
pair. Relative to G14, default repeat creation plus destruction
still took 3.30% longer and cold took 2.33 times as long. A true
hard maximum of 256 B allowed G16 to beat the slots in both phases.

Windows x64 on the same i9-13900K, MSVC 19.44 with C++20. The
[handoff revision](G16_HANDOFF.md) at `c07b44692` eliminated most
cross-thread misses but exposed a large regression in one integer
workload with exceptions. This follow-up keeps the exchange, the exact
maximum check, the local hot entry and both spare budgets. No storage
or lifetime rules change. As before the default is 4 MiB including the
64 B header, one system page open, and at most 4,194,240 B of payload.
Only an explicit successful increase can move the buffer on growth.

## Separating placement from the work performed

Creating and filling 69,632 owners and then checking and destroying
them for 48 cycles used exactly 3,080,239 hits and 262,097 misses
both before and after handoff. Moving the **whole** executable code
by changing link offsets failed to remove a 16.8% paired regression.
The creation and integer write phase alone rose by 32%. Reducing
the population to 65,536 and discarding the cold cycle reproduced
the problem with zero misses. In a [screen](results/g16k/screen14.csv)
on that case, changing the counter in the return path changed
creation and write time from 227 to 126 ns. The MSVC listings of
the cache acquisition function and its spare helper had the same
instructions. The helper's position relative to its caller changed.
The return-counter change was left out of production.

The [relative placement control](relative_layout.py) compiles **one**
object per source variant. It contains the actual integer benchmark
plus independent, never called functions in separate COMDATs.
By retaining a single one at link time, the diagnostic moves a suffix
of the code by 16, 32, 64, 128 or 256 bytes. A control retains none.
There are nine insertion sites, identified by the symbol names in the
source. No padding or diagnostic code is present in the library.

The replay checks the positions of seven landmarks from each linker
map and every cycle's cache counters. Absolute addresses can change
between processes. The recorded positions are offsets modulo 65,536.
The experiment treats the indicated suffix as a group. Moving an
entire suffix does not isolate a single instruction or identify a
particular hardware mechanism.

| Position of an unused 16 B function | Create and write | Verify and destroy |
|---|---:|---:|
| None | 226 | 171 |
| Before the typed create, `creatd` | 227 | 112 |
| Between the typed and cache create, `create_u` | 229 | 110 |
| Before the save helper, `savd` | 138 | 114 |
| Before the spare take, `take_sma` | 132 | 116 |
| After the spare take, `take_spb` | 226 | 109 |
| After the library functions, `zz` | 232 | 115 |

[Raw cycles](results/g16k/before/relative.csv), [map offsets](results/g16k/before/positions.csv).
Times in ns per owner are medians across 22 warm cycles per position,
two fresh processes with 12 cycles each. Every cycle creates all
65,536 owners, checks the initial integer, writes the same values and
verifies them before destruction. Timings exclude trim and sampling.
A [finer screen](results/g16k/fine/relative.csv) with 15 sites and
three processes each reproduced 123 ns before and 232 ns after the
spare take. The slow creation path required neither a cache miss nor
a successful exchange.

### Implementation and selection

* Let MSVC inline `take_spare` at its two callers. The existing reads
  of idle host words ahead of reuse stay inside the exclusive batch
  and in the same order. The generated integer binaries no longer
  have a separate spare take. The replay uses `take_slot` as a nearby
  landmark in this configuration. Other compilers can choose whether
  to inline.
* Keep `offer_surplus` out of line. It can run when another descriptor
  is requested and the previous batch is full. It holds the exchange
  lock only after proving enough surplus. The ordinary acquisition
  and return logic, including the existing accounting, stays intact.

The following range covers the control and all 45 displaced positions,
with the median of the 46 per-position medians in the middle. Combined
time is computed before taking medians. In ns per warm owner.

| Variant | Create and write | Verify and destroy | Combined |
|---|---:|---:|---:|
| [Handoff](results/g16k/before/relative.csv) | 130–228–238 | 101–116–176 | 242–340–412 |
| [Inline take](results/g16k/inline/relative.csv) | 124–132–140 | 106–119–183 | 233–255–326 |
| [Also separate offer](results/g16k/candidate/relative.csv) | 123–135–145 | 106–130–179 | 229–262–315 |

The fast take still leaves placement sensitivity during destruction.
Its median cost rose in the combined variant. The improvement in
creation and the lower worst combined time carried more weight here.
The choice also considered the [mixed screen](results/g16k/hot14.csv).
The figures below are the median of eight configuration medians
(two modes and four pads, cycles 1 and 2 in two turns). The single
maximum uses 65,536 defaults. The other two use 32,768 owners.
All include a separate string and integer workload between creation
and destruction. Only creation plus destruction is timed in this table.

| Variant | Default | Default / 960 B | Four limits |
|---|---:|---:|---:|
| Handoff | 215 | 287 | 245 |
| Inline take | 210 | 320 | 278 |
| Also separate offer | 214 | 291 | 247 |

An [additional screen](results/g16k/fusedhot14.csv) tested forcing
the general storage swap inline, reducing the batch counters and
directly resetting logical length. A single observation of the swap
variant was extremely slow (9,269 ns per pair with two limits).
The unsmoothed results are preserved. This single turn cannot
establish its cause. We kept the two local inlining choices and
left the storage swap, fields and logical reset alone. The following
independent comparisons use the production headers.

## Rechecking the saturation regression

The [original binaries](results/g16k/region_reuse_summary.csv)
ran in alternating order in eight fresh processes per revision, four
per mode. All times in ns per owner include trim. The 69,632 case
trims once at the end. Other cases trim after every cycle.

| Population × cycles | Maximum | Handoff | Revised | Last leaves | Private KiB after trim, revised |
|---|---|---:|---:|---:|---:|
| 8,192 × 40 | Default | 4,317 | 4,347 | 1 | 688 |
| 69,632 × 48 | Default | 636 | 594 | 6 | 5,602 |
| 128 × 256 | 64 MiB | 7,338 | 7,370 | 1 | 20 |

At 69,632 all four original pairs with exceptions improved by
11.78–15.12%. Without exceptions all four regressed by 0.92–4.93%.
[Separate relinks](results/g16k/region_offsets_summary.csv) of these
two revisions used four placements and 16 pairs per exception mode.
The count of hits, misses and the six final leaves remained unchanged.
Negative paired changes mean faster. Individual medians are computed
separately from paired changes.

| Mode | Phase | Handoff ns | Revised ns | Paired change | Wins |
|---|---|---:|---:|---:|---:|
| Off | Create and write | 267.5 | 266.7 | −0.20% | 9/16 |
| Off | Check and destroy | 259.3 | 258.0 | +0.38% | 5/16 |
| Off | Including trim | 572.3 | 572.0 | +0.16% | 7/16 |
| On | Create and write | 369.0 | 277.5 | −24.76% | 16/16 |
| On | Check and destroy | 316.3 | 314.5 | −0.30% | 9/16 |
| On | Including trim | 730.6 | 637.7 | −12.70% | 16/16 |

A [second direct run](results/g16k/prior/region_reuse_summary.csv)
uses the revision **before handoff** at `5184d601e` against the
revised build. The original binaries gave 607 versus 598 ns across
both modes. The [four relinks](results/g16k/prior/region_offsets_summary.csv)
show a split. With exceptions off the total fell by 1.55% (13 wins
in 16). With exceptions on it rose by 3.49% (two wins in 16). Creation
including the write was up 0.99%. Check and destroy rose by 5.51%
and won one pair. The largest per-placement median increase in total
time was 8.98%. Thus the previous 16.8% regression was substantially
reduced, with a remaining exception-enabled return cost. This comparison
uses the same work as the adjacent test and does not multiply ratios
from different runs.

## Default and explicitly bounded populations

[Single-thread comparison](results/g16k/mass_comparison.csv)
of G14 slots (`b47043cb6`), G15 Stable (`562a88fa8`) and the revised
G16. Each timing column is a separate median of 12 processes. Each
mode runs the six possible orders. Time in ns per owner for creation
plus destruction, cold after lookup initialization and on cycle 3.
Full repeat also writes and checks one integer and one string.
Process private growth in MiB includes dynamic lookup and excludes
the preallocated host array and static image. The memory observations
ran separately from timing. G14's default starts with 8,128 accessible
bytes, can move and supports a 64 MiB payload limit. Explicit rows
use the same hard maximum and 256 B initial request across revisions.

| Live | Maximum | Build | Cold | Repeat | Full repeat | Private MiB |
|---:|---|---|---:|---:|---:|---:|
| 2,048 | Default | G14 | 770 | 109 | 138 | 80 |
| | | G15 | 2,436 | 153 | 200 | 80 |
| | | G16 | 2,147 | 94 | 125 | 16 |
| 65,536 | Default | G14 | 887 | 209 | 286 | 582 |
| | | G15 | 2,483 | 406 | 543 | 582 |
| | | G16 | 2,065 | 216 | 359 | 518 |
| 131,072 | Default | G14 | 875 | 205 | 282 | 1,099 |
| | | G15 | 4,904 | 3,884 | 4,028 | 1,099 |
| | | G16 | 3,248 | 2,377 | 2,531 | 1,035 |
| 65,536 | 256 B | G14 | 223 | 136 | 199 | 133 |
| | | G15 | 2,462 | 380 | 530 | 582 |
| | | G16 | 176 | 109 | 166 | 37 |
| 65,536 | 960 B | G14 | 223 | 140 | 200 | 133 |
| | | G15 | 2,463 | 387 | 531 | 582 |
| | | G16 | 249 | 120 | 181 | 69 |

* **Why cold differs.** With 65,536 defaults, creation alone took
  1,959 ns versus 810 ns on G14. A [VM-only sweep](results/g16k/stride.csv)
  of 32,768 first pages spaced 4 MiB apart took 1,010 ns per commit
  and 870 ns per first touch. Dense pages committed together took
  2.8 and 401 ns. Individual dense commits took 297 ns. These are
  isolated component measurements. They do not establish a lower bound.
  [First creation](results/g16k/first.csv) including setup took
  32 µs with 28 KiB of private growth versus 26.25 µs and about
  64 MiB on G15 and 46.4 µs and about 68 MiB on G14.
* **Why private usage exceeds data.** At 4 MiB spacing, 128 MiB of
  committed data added 256.5 MiB to process private commit before
  the first write. Contiguous data added 128.26 MiB. The results
  are consistent with sparse address-translation overhead. The counters
  do not identify the individual kernel allocations. The default G16
  workload with 65,536 owners reserves 256 GiB and has 256 MiB of
  committed and resident data for 4.5 MiB of used images. Utilization
  is 1.76% of data commitment. The sparse index saves about 64 MiB
  versus G15. Explicit trim takes 151 ms and leaves 5.33 MiB private
  growth, against 319 ms and 69.98 MiB on G15. G14 trims in 38 ms
  and keeps 512 MiB committed. A genuine 256 B maximum allows 512 B
  fixed slices and 14.06% utilization. It must cover all metadata and
  future growth. Ordinary creation never infers a lower limit.
* **Repeat gap.** At 65,536 defaults G16 created faster than G14
  (118 versus 142 ns), with slower destruction (97 versus 68 ns).
  Combined repeat time was 3.30% higher and full repeat time 25.52%
  higher. [Throughput across modes](results/g16k/mass_summary.csv)
  measured 2.68–2.90 million full owners/s versus 3.49–3.53 on G14
  and 1.82–1.93 on G15. Repeat creation p99 was 258–272 ns per
  owner versus 221–227 and 1,015–1,119 respectively. These are
  averages over batches of 64 owners. The tail of single requests
  can differ. At 131,072 defaults only 65,537 previous mappings fit
  the spare budget including the single hot entry. The 65,535
  misses require new commitments. Return also releases that many
  mappings. The fixed-capacity budget bounds memory held for reuse.

[24 independent pairs](results/g16k/repeat_summary.csv) at 65,536
default owners gave 17.20% lower cold pair cost and 45.05% lower
repeat pair cost against G15, with 24 wins each. With the same
explicit 960 B limit, G16 trailed G14 cold by 13.38% (two wins)
and led by 11.75% on repeat (21 wins). Percentages are medians of
paired changes. They can differ from a ratio of independent medians.

[Direct pairs with the handoff build](results/g16k/before_revisions_summary.csv)
gave +0.42% cold and −2.18% repeat on default owners. On repeat,
creation changed by −2.39%, destruction by −4.17% and full time
by −1.90%. There were 16 wins for the repeat pair in 24 observations.
At 960 B the pair changed by +0.75% cold and −4.19% repeat.
The driver labels the handoff build `grouped` and the revised build
`range`. In the [four relinks](results/g16k/layout.csv), take the
median of 12 warm observations per mode and placement. Across the
eight medians the default pair went from 223.2 to 222.0 ns and its
range from 211–239 to 211–236. The 960 B pair went from 125.6 to
122.3 ns. These are modest changes next to the correction of the
integer-only regression.

### Mixed populations

[32,768 owners](results/g16k/mixed_summary.csv), creation plus
destruction in ns per owner on cycle 3. Every mapping hit on the
revised build. The two right-hand columns are [paired changes](results/g16k/mixed_offsets_summary.csv)
against the handoff revision in a separate experiment. Each pattern
uses eight original pairs and 32 relinked pairs.

| Order of maxima | G14 | G15 | G16 | Original | Four layouts |
|---|---:|---:|---:|---:|---:|
| Default and 960 B alternating | 189 | 7,326 | 290 | −1.66% | −1.56% |
| 960 B and 961 B alternating | 177 | 7,326 | 167 | +2.34% | −1.01% |
| Four alternating | 181 | 7,327 | 244 | +1.30% | −0.64% |
| Half 960 B then half default | 170 | 1,447 | 161 | +0.06% | −0.56% |

The relinks won 17 or 18 pairs of 32 per pattern. Original binaries
regressed on some mixtures. Alternating between large ranges and
small fixed slices remains slower than G14. The primary gain versus
G15 is keeping both sizes available for reuse.

## Transfer and retention

[Persistent-worker results](results/g16k/workers_summary.csv) from
[1,122 phases](results/g16k/workers.csv) with both exception settings.
One worker creates and writes. The other verifies the integer, string
and 72 B image and destroys each owner. As in the [handoff study](G16_HANDOFF.md),
each phase includes barrier costs. The baseline before handoff here
is `5184d601e`. Medians over eight processes per row, ns per owner.
Private is MiB above baseline while live in the final cycle. Total
is ms including every cycle and final trim.

| 65,536 defaults × 5 | First pair | Fifth pair | Fifth full | Fifth hits | Private | Total |
|---|---:|---:|---:|---:|---:|---:|
| G14 | 873 | 202 | 321 | — | 585.7 | 189 |
| G15 | 2,519 | 7,284 | 7,496 | 0 | 1,101.6 | 2,476 |
| Before handoff | 2,103 | 4,426 | 4,637 | 0 | 1,032.5 | 1,523 |
| G16 | 2,116 | 252 | 493 | 65,536 | 519.3 | 442 |

Every G16 process recorded 0, 65,408, 65,536, 65,408 and 65,536
hits across the five cycles. The consumer keeps the single hot entry
and may retain an incomplete batch. Live private growth dropped by
about 513 MiB against the pre-handoff build. After destruction the
two retained similar private growth (519.3 versus 519.5 MiB). Trimming
took 154 ms and left 6.0 MiB on the new build. G14 is still faster
for this default population. For 2,048 owners after eight cycles
G16 held 2,176 idle entries versus 16,384 previously. With 32,768
owners and an explicit 960 B limit the fourth pair took 111 ns on
G16 versus 151 on G14, with 34.9 versus 102.7 MiB of private growth.
The G16 total of 42.7 ms still exceeded G14's 40.9 ms.

When workers instead divide 32,768 owners evenly and each retains
exclusive use, the results below cover ten processes per row.
Time is wall time in ns divided by total owners. VM activation
is an independent commit and first-touch control, with addresses
already reserved. There are no buffer objects in that control.

| Workers | VM activation | G16 cold pair | G14 third pair | G15 third pair | Before handoff third pair | G16 third pair |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 1,745 | 2,159 | 208 | 412 | 302 | 268 |
| 2 | 1,724 | 2,058 | 177 | 260 | 176 | 206 |
| 4 | 2,212 | 2,456 | 353 | 254 | 207 | 196 |

The new build trailed the pre-handoff control with two independent
workers, including a full repeat increase from 344 to 422 ns.
Third-cycle hits were complete in all Stable builds. Synchronization
and multiple workers affect these numbers. Cold activation did not
scale with worker count. The cross-thread benefit requires the
specific ownership transfer described above.

[After the initial peak](results/g16k/after_peak_summary.csv),
reducing a burst of 65,536 owners to eight at a time over 8,388,608
operations lowered idle data in the first worker from 256 to 224 MiB
and its private delta from 519 to 455 MiB relative to `2db73473d`.
The second worker got 8,192 third-cycle hits against one. Total time
including trim was 941 ms, versus 1,036 before idle retirement,
1,348 on G15 and 727 on G14. With the first worker maintaining the
entire peak, the second worker still got only one hit.

## Ordinary use, growth and validation

* [Ordinary comparison](results/g16k/summary.csv) against main at
  `a1a4bd1eb` was faster in 66 of 68 mode and workload combinations.
  With exceptions, reads were 1.13% slower and cached writes 0.36%
  slower. Against G15, 41 of 68 were faster. Without exceptions the
  three 16-record writes trailed by 2.10–3.90%. With exceptions they
  led by 1.92–2.22%. The `short` case was slower by 2.60–2.65%
  against G15. Reserved writes of 2,048 integers improved by 1.45%
  off and 5.31% on. Replacement of a short string improved by 35.34%
  and 25.45%. Each comparison uses 24 paired observations.
* All [48 pressure cases](results/g16k/pressure.csv) matched G15
  except for reserved-byte accounting on 12 bounded cases. With
  48 KiB and nine fields there were 1,038 balanced writes and 1,322
  with an 80% hot field. The two runs made 55 and 52 local moves
  copying 39,246 and 21,762 B. The [18 growth traces](results/g16k/growth.csv)
  matched exactly. Automatic Stable growth made zero whole-buffer
  moves and zero implicit layout changes. The existing explicit
  raise and its success and failure guarantees are unchanged.
* In [151 batches per run](results/g16k/tails.csv), cold growth
  event p99 measured 3.3–3.4 µs balanced and 1.5–1.6 µs skewed.
  Warm medians were 0.2 and 0.3 µs respectively. The balanced cold
  whole-batch p99 changed by +16.37% off and −20.12% on versus
  G15. Skewed cold changes were −1.07% and −3.80%.
  The [longer control](results/g16k/tail_long_summary.csv) used
  32 pairs and 1,024 batches per run. Balanced cold whole-batch p99
  changed by +0.44% off and −3.92% on. Skewed cold changes were
  +2.72% and −2.55%. Median balanced cold event p99 changed from
  2.05 to 1.95 µs off and from 2.80 to 1.80 µs on. Skewed cold
  event p99 was 1.6 µs on both builds, warm 0.2–0.3 µs. Events and
  full batches are timed in separate passes. The two sample sizes
  do not support a claim of uniform tail gains.
* The 346 Release tests all passed. Both exception settings passed the
  [reliability suite](G16_RETURN.md#regression-checks), including ASan,
  packaged-header and clang-cl checks, 100,000 differential operations,
  80,000 fragmentation and synchronization steps, 50,000 mixed
  replacements, 54 handoff waves, 3,746 successful raises and 4,393
  injected failures per mode. The [additional ASan run](handoff_stress.cpp)
  checked 624,240 owners in each mode. Six workers raced sender trim,
  thread exit and statistics with transfer and reuse across 18 waves.
  The run recorded 112,474 hits off and 115,578 on. The count depends
  on scheduling. All offers and charges were gone after each wave.
  ASan cannot exclude every race. ThreadSanitizer, 32-bit processes,
  other systems, other CPUs and C++26 were not exercised in this revision.
* The layout replay rejected temporary copies with an incorrect
  function position and an inconsistent hit count. The replay also
  checks the order of the screens and recomputes per-mode and
  per-offset changes for saturation. The 168 single-limit and 224
  mixed memory observations are separate from the timed runs.

## Reproduction

Use a Windows x64 MSVC developer shell. Start at the repository root
with separate source trees for G14 (`b47043cb6`), G15 (`562a88fa8`),
the previous G16 (`a54090dfc`) and G16 before handoff (`5184d601e`).
Use the [existing procedure](G16_HANDOFF.md#reproduction) with new
directories. For the worker benchmark keep the **pre-handoff** tree
as the third input. The regression check expects that tree to miss
on every cross-thread request. Use the immediately previous G16 for
the other adjacent comparisons. Keep the earlier mixed and post-peak
controls and the same 1,024-batch and mixed-layout procedures. Pin
single-worker measurements to CPU 6 and serialize timings on an idle
machine.

Set `$preHandoff` to the pre-handoff root, `$prev` to the handoff
root and `$d` to a new laboratory directory. Build both sides of the saturated test with the same
compiler. The offset driver relinks the second object from each build.

```powershell
$b = "bench/varlen"
python -B "$b/region_reuse.py" "$d/old" --prepare $preHandoff $prev
python -B "$b/region_reuse.py" "$d/current" --prepare $prev .
python -B "$b/owner_layout.py" "$d/pads" --prepare $prev .
python -B "$b/region_reuse.py" "$d/current" --measure "$d/original"
python -B "$b/region_offsets.py" "$d/offsets" --measure "$d/old" "$d/current" "$d/pads"
python -B "$b/relative_layout.py" "$d/before" --measure $prev
python -B "$b/relative_layout.py" "$d/fine" --measure $prev --fine
python -B "$b/relative_layout.py" "$d/candidate" --measure . --inlined
```

For the direct comparison to the pre-handoff control, use that root
for the `before` input to the current region build. For its relative
offsets pass the region build with the pre-handoff root as the
`after` input as the first folder. The second folder contains the
revised object.

For the inline-only control remove the no-inline annotation from
`offer_surplus` in a disposable copy of the candidate. Pass that
copy with `--inlined`. The relative-placement tool depends on the
tested linker retaining the nominated symbol in order. It verifies
the displacement and will fail on unsupported object layouts.
Only diagnostic binaries include the uncalled functions.

The [replay](check_placement.py) records the order and seeds of the
additional screening runs. In the integer screens, build
`region_reuse.cpp` with the flags from `region_reuse.py` and
`/FAcs`, then link the object with the default settings and `/MAP`.
Start with the previous G16 unless tagged `base` (pre-handoff).
`ref` is unchanged. The letters specify isolated experiments.

| Letter | Change |
|---|---|
| a | Keep the offer out of line |
| i / g | Force inline on MSVC / permit ordinary inlining of the take |
| f / w | Force inline on MSVC for save / storage swap |
| t / l | Place the return counter after publication state / sender identity after the block array |
| p | Use 32-bit count and byte fields in each batch |
| x / h | Move the hint into the claim / allow ordinary claim inlining |
| u / s | Count successful spare saves / count returns immediately before the storage exchange |
| r | Directly reset logical length to zero |

[First screen](results/g16k/screen14.csv), [both modes](results/g16k/probe14.csv)
and [combined variants](results/g16k/fusion14.csv) use two turns.
For the mixed screens use `mass.cpp` with the same flags as
`owner_layout.py` plus `/FAcs` and define `MIXED_LIMITS` only
for nonzero patterns. Use the original and three additional offsets,
patterns 0, 1 and 3, three cycles each. Retain all rows, including
slow trials. The named variant letters apply to these screens only.

Replay archived results without running any timed operation.

```powershell
$r = "$b/results/g16k"
python -B "$b/check_ranges.py" $r
python -B "$b/check_mixed.py" $r
python -B "$b/after_peak.py" $r --check
python -B "$b/check_placement.py" $r
```
