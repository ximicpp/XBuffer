# G16 · Transfers through the thread cache

Windows x64, MSVC 19.44, C++20. Production headers at `18154a168`.
Compare with the [preceding G16](G16_INDEX.md) at `bc455c039`,
G15 Stable at `562a88fa8`, G14 slots at `b47043cb6` and main at
`a1a4bd1eb`. All timing comparisons in this report use serial runs
on the same machine, pinned to CPU 6, with both exception settings.
A negative paired change means less time. Each table gives separate
medians. Ratios of those medians can differ from paired changes.

The change removes unnecessary work in transfers between an owner
and the single hot entry. It improves the original mixed-limit binaries,
but a placement-dependent regression remains in the default destructor.
At 65,536 default owners the new version still beats G15 on cold and
repeated creation plus destruction and uses about 64 MiB less private
memory. It still trails the G14 slots in both phases. A known 256 B
hard maximum allows the same Stable mechanism to beat the slots in
both phases. This is a different capacity contract.

## Why fewer instructions are safe

The thread cache has a single hot mapping and a bounded stack of spare
batches. A hot hit used to exchange the entire storage object, including
its shared pool handle. A return did the same. Explicit pools bypass
the thread cache on entry and exit. A destination starts empty, just
as it must for an acquisition from a spare batch. The idle entry starts
empty and can only get another pool-free owner. Consequently the two
handles being exchanged are always empty.

Both sites now call the existing `swap_storage` helper. The general
swap still exchanges the pool. A return can still evict an idle mapping
if saving a spare fails. An acquisition can still release the mapping
if growth fails. Neither operation needs new state. There is no change
to the default 4 MiB range including its 64 B header, the one-page
initial commitment, the 4,194,240 B payload ceiling or the cache budget.
The [new test](../../tests/test_proxy_limit.cpp) gives a shared and
a local owner the same maximum, verifies separate address reuse, moves
the shared owner over the local one and trims the local cache. It checks
the shared hit and idle counts and rejects reuse of the old proxy.

In MSVC `/FAcs` listings for the mixed benchmark, both the hot hit and
return lost four loads and four stores for the two words at offsets
80 and 88. Counting the whole function including cold paths, the untyped
destructor went from 205 to 197 instructions with exceptions off and
207 to 199 with them on. Cache creation went from 245 to 237 and
226 to 218. The spare save stayed at 98. A burst of equal limits can
take almost all hits from spare batches. The saving on acquisition
therefore applies to very few of those hits. The timings also depend
on where the compiler and linker place the instructions.

### Screening and independent pairing

The [screen](results/g16i/screen.csv) used two trials of three cycles
per configuration. Only the last two cycles enter the following
comparison. Take the median within each of eight mode and offset
combinations. The table shows the **slowest** such median of creation
plus destruction, rounded to ns per owner. Default used 65,536 owners,
the other two cases used 32,768. All used the same 72 B image.

| Version | Default | Default and 960 B | Four limits |
|---|---:|---:|---:|
| Previous (`old`) | 290 | 370 | 305 |
| Return only (`put`) | 293 | 368 | 311 |
| Acquire only (`get`) | 316 | 367 | 308 |
| Both (`both`) | 282 | 312 | 283 |
| Both, force inline helper (`fast`) | 288 | 337 | 277 |
| Both, force out of line (`flat`) | 272 | 365 | 312 |

Keeping ordinary inlining avoided a global change and the worst
mixed cases of the out-of-line option. The [separate pilot](results/g16i/swap_summary.csv)
compared only `old` and `both` in four turns, alternating the order
within adjacent pairs. Across 32 pairs the third-cycle default pair
fell by 4.05% with 23 wins. Full time fell by 4.14%. The unpadded
subset alone measured +0.55% for the pair and +9.36% for destruction.
The four mixed cases changed by −0.04%, −0.43%, −3.10% and −3.26%.
The fresh production runs below take precedence over this pilot.

## Default and bounded owners

[Three-way comparison](results/g16i/mass_comparison.csv), ns per owner.
A pair is creation plus destruction. Full repeat includes an integer
write, string assignment and verification. Repeat refers to the third
cycle. The private delta includes dynamic lookup and excludes the static
image and preallocated host array. The G14 default can change address
and had a 64 MiB payload ceiling here. The two Stable defaults each
reserve 4 MiB including the header. Explicit limits use the same initial
256 B request and maximum on every revision.

| Live | Maximum | Build | Cold pair | Repeat pair | Full repeat | Private MiB |
|---:|---|---|---:|---:|---:|---:|
| 2,048 | Default | G14 | 776 | 107 | 133 | 80 |
| 2,048 | Default | G15 | 2,399 | 149 | 190 | 80 |
| 2,048 | Default | G16 | 2,029 | 88 | 123 | 16 |
| 65,536 | Default | G14 | 889 | 207 | 285 | 582 |
| 65,536 | Default | G15 | 2,482 | 391 | 534 | 582 |
| 65,536 | Default | G16 | 2,064 | 231 | 373 | 518 |
| 131,072 | Default | G14 | 876 | 205 | 280 | 1,099 |
| 131,072 | Default | G15 | 4,929 | 3,873 | 4,017 | 1,099 |
| 131,072 | Default | G16 | 3,289 | 2,335 | 2,474 | 1,035 |
| 65,536 | 256 B | G14 | 236 | 142 | 204 | 133 |
| 65,536 | 256 B | G15 | 2,466 | 393 | 546 | 582 |
| 65,536 | 256 B | G16 | 180 | 114 | 174 | 37 |
| 65,536 | 960 B | G14 | 248 | 156 | 221 | 133 |
| 65,536 | 960 B | G15 | 2,633 | 418 | 595 | 582 |
| 65,536 | 960 B | G16 | 270 | 139 | 209 | 69 |

### Where the gap remains

* **First page.** Cold creation alone cost 1,946 ns for 65,536 defaults
  versus 818 ns on G14. In the [VM control](results/g16i/stride.csv)
  32,768 pages spaced 4 MiB apart cost 1,016 ns each for individual
  commit and 851 ns for first touch. Dense pages committed together
  cost 2.6 and 387 ns per page respectively. This isolates the size
  of the two costs in a single sample per case. It does not establish
  a lower bound. [Other Windows mappings](G16_MIXED.md#testing-another-windows-allocation-mechanism)
  also carried significant costs.
* **Private memory.** With the same 128 MiB of data, the VM control
  charged 256.5 MiB at the sparse stride and 128.25 MiB densely.
  That difference was already present before touching the pages.
  It is consistent with address translation costs. The experiment
  cannot attribute individual kernel allocations. The live default
  G16 workload reserved 256 GiB and committed and touched 256 MiB for
  4.5 MiB used (1.76%). G14 committed 512 MiB with 256 MiB resident.
  Removing the 64 MiB dense index accounts for most of G16's private
  saving versus G15. Trim took 150 ms versus 323 ms on G15, leaving
  5.3 versus 70.0 MiB of private growth. G14 took 38 ms and retained
  512 MiB of committed storage.
* **Reuse.** Third-cycle creation at 65,536 defaults took 115 ns
  versus 141 on G14. Destruction took 114 versus 67 ns. Full throughput
  ranged from 2.53 to 2.83 million owners/s across modes, versus
  3.42–3.63 on G14 and 1.77–1.99 on G15. The [64-owner batch
  p99](results/g16i/mass_summary.csv) for repeat creation was 270–300 ns
  per owner versus 219–232 and 802–1,057 respectively. This statistic
  describes batch averages. Individual-owner tail latency can differ.
  At 131,072 owners the 256 MiB global spare budget plus one hot entry
  yields 65,537 hits and 65,535 misses. Raising the idle budget would
  leave more memory committed between bursts.
* **Known small bounds.** A real 256 B ceiling makes a 512 B fixed
  slice sufficient including the header and rounding. This lifts data
  page utilization to 14.06%. A 960 B ceiling uses a 1 KiB slice and
  still trails G14 cold. The caller must budget the entire arena and
  growth slack. A 72 B image alone cannot tell the allocator that its
  future writes will fit. Automatic growth never reduces the ceiling
  or relocates an owner.

[First call](results/g16i/first.csv) in 12 fresh processes per version
took 32.95 µs with 28 KiB private growth on G16. G15 took 27.85 µs and
about 64 MiB, G14 took 45.1 µs and about 68 MiB. This includes index
setup and is separate from the cold burst after initialization.

The [independent 65,536-owner comparison](results/g16i/repeat_summary.csv)
gave −17.54% cold and −36.59% on repeat against G15. Both won all 24
pairs. With the same explicit 960 B limit G16 trailed G14 cold by 11.57%
and led on repeat by 10.92%.

### Which results depend on layout

[Direct pairing with the preceding G16](results/g16i/before_revisions_summary.csv)
at 65,536 defaults gave +1.27% cold and +1.11% repeat, with just 11
repeat wins in 24 pairs. Creation on repeat improved by 2.33% but
destruction regressed 8.89%. Full repeat time regressed 3.18%. At 960 B
the pair improved by 1.56% cold and 3.33% on repeat.

[Independent relinks](results/g16i/layout.csv) used four turns and
three warm cycles per process. For each mode and pad take the median
across the 12 observations. The median over those eight configurations
was 221 ns previously and 216 ns now. The range went from 211–233
to 212–243 ns. With exceptions on, the new unpadded binary took 130 ns
to destroy an owner versus 100 ns for the other three placements of
the same object file. Fewer load and store instructions do not guarantee
a faster return. The unpadded default destruction regression remains.

[Four mixed populations](results/g16i/mixed_summary.csv) used 32,768
owners. Every owner was reusable on the third cycle. Times in the
first three columns are ns per creation plus destruction. The last
two columns use a [separate paired comparison](results/g16i/mixed_offsets_summary.csv)
with the previous G16. The original executables have eight pairs
per pattern. Four relinks have 32 pairs in total per pattern.

| Limits | G14 | G15 | G16 | Change, original | Change, relinks |
|---|---:|---:|---:|---:|---:|
| Default and 960 B alternating | 194 | 7,387 | 289 | −16.61% | −1.03% |
| 960 and 961 B alternating | 180 | 7,340 | 163 | −5.74% | −0.38% |
| Four alternating | 189 | 7,429 | 251 | −5.73% | −1.65% |
| Half 960 B then half default | 176 | 1,479 | 166 | −8.17% | −4.74% |

The original mixed binaries improved on all four paired medians.
The four-limit result had only four wins in eight pairs. The 960 and
961 B relinks had 16 wins in 32. These comparisons do not demonstrate
a universal gain. The two patterns alternating full-size ranges and
small slices still trail G14.

### Can the transfer skip more fields?

A [follow-up screen](results/g16i/post_screen.csv) used the same
drivers as the pilot, with three turns and shuffle seed 828 plus the
turn. Use the variants in table order and the remaining screen order
above. For each mode and pad take the median of the six warm cycles,
then take the median of those eight numbers. Units are ns per owner.

| Transfer | Default pair | Default full | Default and 960 B pair | Four-limit pair |
|---|---:|---:|---:|---:|
| Current (`old`) | 216.2 | 359.0 | 291.7 | 252.5 |
| Skip slot state (`geom`) | 223.7 | 376.7 | 293.0 | 259.1 |
| Also exchange length second (`ordered`) | 215.4 | 380.9 | 289.7 | 252.9 |
| Skip slot state and length (`idle`) | 235.5 | 395.9 | 306.0 | 260.8 |
| Exchange skipped fields first in general swap (`idlefirst`) | 266.7 | 430.4 | 329.3 | 279.0 |

The prototypes moved the exchanges of slot class, movability and stay
bound into the general swap after the call to the storage helper.
`ordered` exchanged logical length immediately after the base in that
helper. The last two variants moved length to the general swap too,
with the last placing the moved exchanges before the helper call.
The small reduction in pair time for `ordered` came with a larger
full-time regression. None of these changes were adopted.

## Retention and regression checks

[Long-running memory control](results/g16i/region_reuse_summary.csv)
against G16 before the address reuse fix. Eight processes per case
and revision. The 8,192 and 128 cases trim after every cycle. The other
case trims after the last cycle. Time includes the integer write,
readback and trim, excluding memory queries. Every process in the new
build reached the final leaf count shown.

| Live × rounds | Maximum | Last index leaves | Private KiB after trim | Total ns per owner |
|---|---|---|---|---|
| 8,192 × 40 | Default | 21 → 1 | 1,172 → 688 | 4,398 → 4,433 |
| 69,632 × 48 | Default | 17 → 6 | 5,796 → 5,600 | 588 → 595 |
| 128 × 256 | 64 MiB | 65 → 1 | 1,564 → 20 | 7,662 → 7,731 |

The reduction in retained private memory persisted. Total time rose
0.8–1.2% on these three workloads. This comparison includes the earlier
[allocator change](G16_INDEX.md) as well as the cache transfer change.

[Post-peak handoff](results/g16i/after_peak_summary.csv) against the
pre-recovery G16. After shrinking a 65,536-owner burst to eight at
a time for 8,388,608 operations, the first thread held 224 MiB idle
instead of 256 MiB. Its process private delta fell from 519 to 455 MiB.
The second thread got 8,192 third-cycle hits instead of one. Combined
time including trim fell from 1,013 to 926 ms, versus 719 ms on G14
and 1,339 ms on G15. Sustained full demand on the first thread still
left only one hit for the second.

* [Ordinary operations](results/g16i/summary.csv) took less time in
  66 of 68 mode and workload combinations versus main. The two slower
  rows were reads (+0.68%) and cached writes (+0.04%) with exceptions.
  Against G15, 42 of 68 were faster. The three 16-record writes
  without exceptions regressed 1.71–3.26%, and the hot proxy with
  exceptions regressed 2.08%. Reserved writes of 2,048 integers
  improved 0.30% off and 2.79% on. Short string replacement improved
  34.70% and 25.25%. Each figure is a median of 24 paired changes.
* The [48 pressure cases](results/g16i/pressure.csv) matched G15
  except for reserved-byte accounting on 12 bounded cases. At 48 KiB
  with nine fields the results remained 1,038 balanced writes or
  1,322 writes with an 80% hot field. There were 55 and 52 local moves,
  copying 39,246 and 21,762 B. The [18 growth traces](results/g16i/growth.csv)
  matched. There was no whole-buffer move or implicit layout change in
  automatic Stable growth. An explicit increase remains a separate
  invalidation point.
* [Standard tails](results/g16i/tails.csv) used 24 pairs and 151 batches
  per image. Balanced cold event p99 measured 3.4 µs off and 3.3 µs on.
  Whole-batch p99 was 3.19% and 11.19% slower than G15. The
  [long control](results/g16i/tail_long_summary.csv) used 32 pairs and
  1,024 batches per image. The balanced cold whole-batch differences
  were −1.53% and +2.32%. Skewed cases changed by −1.02% and +3.87%.
  In the longer run both versions had median cold growth-event p99
  of 1.8 µs balanced and 1.6 µs skewed in both modes. Warm events
  remained 0.2 and 0.3 µs in both experiments. Events and whole batches
  are timed in separate passes. The cold results depend on the number
  of samples and placement. No uniform tail improvement was shown.
* All 346 Release tests passed, including the new shared-pool check.
  The [stress and packaging suite](G16_RETURN.md#regression-checks)
  passed again with both exception settings, including 100,000
  differential operations, 80,000 fragmentation and sync steps,
  50,000 mixed replacements, 54 handoff waves, 3,746 successful
  raises and 4,393 injected failures in each mode. The checks included
  ASan, 18 page boundaries, 168 single-limit and 224 mixed memory
  samples. Other operating systems, 32-bit processes, C++26 and
  other CPUs were not verified.

## Reproduction

Use the [build and measurement instructions](G16_INDEX.md#reproduction)
with new directories. Use `bc455c039` as the previous revision for
`owner_layout.py`, `compare_ranges.py` and the mixed relinks. Keep
`a0144822d` for the four-way mixed control, `2db73473d` for the
two-thread control and `5d2c7adce` for repeated region reuse. Bootstrapping
the pre-fix control with the current headers would hide its failure.

For the screen use the compiler and pad objects from `owner_layout.py`
and add `/FAcs`. Use `/DMIXED_LIMITS` for nonzero patterns only.
Use the six variants in table order on the preceding headers. Both forced
variants change the annotation on `VirtualMemoryStorage::swap_storage`.
Shuffle the product of variants, modes (off then on), pads (0, 1, 16, 32)
and patterns (0, 1, 3) with Python seed 218 plus the zero-based turn.
Use three cycles and no memory sampling. For the pilot shuffle modes
(on then off), pads and patterns (0 to 4) with seed 700 plus the turn.
Run the previous image first on even turns with exceptions on and
odd turns with exceptions off. Pilot pad −1 in the summary pools all
pads. In the fresh mixed **raw** data −1 denotes an original executable.

Check the saved results in a shell at the repository root.

```powershell
$b = "bench/varlen"
$r = "$b/results/g16i"
python -B "$b/check_ranges.py" $r
python -B "$b/check_mixed.py" $r
python -B "$b/after_peak.py" $r --check
python -B "$b/region_reuse.py" $r --check
python -B "$b/check_hot.py" $r
```

The [paired replay](check_hot.py) checks adjacent trial identities,
order, counts, absolute medians, win counts and paired percentages.
It also recomputes the per-offset long-tail results and checks growth
event counts. Temporary copies with a mismatched turn, an inverted
percentage and one missing growth event were rejected.
