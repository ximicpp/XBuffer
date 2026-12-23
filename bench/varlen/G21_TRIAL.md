# G21 second candidate · vfast

[Main report](G21.md). All G21 columns in this note refer to the
superseded second implementation. It passed functional checks and
improved hot proxy access. The population benchmark ruled it out.

## What changed on the measured paths

The [linked instructions](results/g21/trial/loops.csv) explain why comparing
the distance to the backedge is insufficient. With exceptions enabled
the [rejected version](results/g21/first/loops.csv) placed the initial
string assignment between two hot blocks. Its 573 B backedge span
included instructions skipped by the steady-state increment. The
[replay](proxy_repeat.py) follows the observed live-control, matching-key,
plain-version and valid-base branches through the integer addition,
then back to the start. These are static counts of the selected path.

| Unpadded hot_proxy, exceptions enabled | G20 | G21 |
|---|---:|---:|
| Backedge span including cold blocks, B | 219 | 135 |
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

[All 144 pressure records](results/g21/trial/pressure.csv) match across
G19, G20 and G21 after removing the version label. Under a 49,152 B
limit with nine strings incremented by 31 B, Stable accepts 1,038
uniform or 1,322 skewed writes (80% to the first string). Local moves /
bytes copied remain 55 / 39,246 and 52 / 21,762 respectively. Stable
shows zero whole-buffer copies and zero implicit layout changes.
The explicit legacy policy in this comparison still allows relayout.

The [normalized listing](results/g21/trial/shape/shape.csv) of `nested`
shrinks from 659 to 640 entries, 35 to 33 call sites and 105 to 98
jumps. The unpadded span to the next function drops from 2,736 to
2,640 B. On this build the start shifts from 115,744 to 115,152 in
the code section. The [screen-to-release hashes](results/g21/trial/shape/agreement.csv)
match for both builds at every shared placement. This also motivated
a second sweep with 592 B added only to the candidate before the
caller. There are no identical-code assumptions about the separate
ordinary, population and tail suites. All of their pairs differ in
the final code section.

## Full-program access results

The independent [40-triplet repeat](results/g21/trial/proxy.csv) again
detects the original issue with the same compiler, CPU and order
rotation for all three builds. G19, G20 and G21 medians are 1.3614,
1.4082 and 1.1822 ns per increment.

| Exceptions on, lower is better | Median paired time change | Faster pairs | Range of pad medians |
|---|---:|---:|---:|
| G20 vs G19 | +3.68% | 6/40 | +1.93% to +4.67% |
| G21 vs G19 | −12.67% | 38/40 | −13.69% to −10.86% |
| G21 vs G20 | −15.98% | 38/40 | −16.11% to −14.16% |

Medians of paired differences and ratios of independent medians
can differ. A −15.98% change in cost corresponds to about 19.0%
more increments per second. The separate [24-triplet operation
suite](results/g21/trial/ordinary/summary.csv) gives −15.52% vs G20 and
−11.97% vs G19 with exceptions on, 24 wins in each comparison.
With exceptions disabled it gives −15.74% and −16.76%. These results
apply to reconstructing the proxy on every update. A previously
cached proxy avoids constructing the root and uses the same checks
as before.

## Placement sensitivity

The first schedule of each grid overlapped with a large change in
machine-wide load. The later 17-position and 33-position schedules
also saw spikes. Keep the original protocol as primary. Rerun the
first schedule of each grid with the same executable hashes,
seed, duration and order after waiting for two consecutive 10 s
intervals below 35% machine-wide CPU utilization. This start gate
does not bound activity during a run. The replacement analysis shares
two schedules with the original. It is a sensitivity check, not an
independent replication.

| Grid / case | G20 min / median / max ns | G21 min / median / max ns | Spread G20 → G21 | SD ns | Paired change across sites |
|---|---:|---:|---:|---:|---:|
| 17 default | 251.86 / 262.02 / 266.43 | 242.57 / 262.59 / 268.95 | 5.78 → 10.88% | 4.29 → 7.76 | +0.40% |
| 17 at 32 KiB | 243.16 / 250.49 / 258.12 | 232.15 / 252.92 / 261.38 | 6.15 → 12.59% | 3.88 → 7.79 | +0.66% |
| 33 default | 248.55 / 263.85 / 271.19 | 245.99 / 262.58 / 270.70 | 9.11 → 10.05% | 4.90 → 5.59 | −0.57% |
| 33 at 32 KiB | 236.13 / 252.32 / 261.63 | 240.98 / 252.70 / 261.31 | 10.80 → 8.44% | 5.04 → 4.99 | −0.50% |
| 33 at 256 B | 321.65 / 333.48 / 343.65 | 314.68 / 325.34 / 334.84 | 6.84 → 6.40% | 5.42 → 4.51 | −2.30% |

* At 32 KiB the three dense spreads were 8.49 / 11.87 / 15.45%
  on G20 and 12.56 / 10.98 / 10.85% on G21. In the aggregate the
  absolute range fell by 5.17 ns. The higher minimum accounts for
  4.85 ns of that contraction. The maximum improved just 0.32 ns.
  Deleting a turn and recomputing the primary statistic gives
  −4.79 to −0.47 percentage points over all 20 deletions.
  Normalizing each turn by its median gives 10.60 → 8.35%. Giving
  all 20 turns equal weight instead of three schedule medians gives
  **8.09 → 10.72%**. The P90/P10 measure widened from 4.79 to 5.69%.
  The shared 33 sites and the leave-one-out results are correlated.
* The default +96 position was 265.46 → 266.72 ns on the dense grid
  and 262.02 → 268.95 ns on the regular grid. The pilot's 290.9 ns
  did not persist. The unpadded dense images measured 260.51 → 247.41
  ns default and 255.39 → 240.96 ns at 32 KiB. The regular grid
  selects just two residues modulo 64. Mean times at the two residues
  differed by 4.16 ns on G20 and 8.19 ns on G21 at 32 KiB. Its
  deterioration survived all 20 deletions.
* With [matched addresses](results/g21/trial/matched/medians.csv), 32 KiB
  wins 22/33, median 258.66 → 253.99 and maximum 272.68 → 271.37 ns.
  The minimum fell faster (243.55 → 238.53 ns), widening spread
  11.96 → 13.77%. At default, median 267.26 → 264.77 ns, spread
  10.74 → 14.82%. When [moving the caller with its helpers](results/g21/trial/group/medians.csv),
  the 32 KiB maximum falls 277.23 → 270.54 ns while spread widens
  12.00 → 16.20%. The default maximum falls 285.86 → 281.69 ns
  with 11.11 → 14.09% spread.
* [Crossing the batch and capacity](results/g21/trial/factor/samples.csv)
  gives 10.09–11.86% with just the candidate caller moving across
  the six combinations and 1.06–2.59% moving just the helper.
  At 32 KiB, batch 64, these are 10.23% and 2.05%. This isolates
  a repeatable layout effect even at zero growth. The change in
  batch size, the initial payload and the number of directory calls
  cannot by themselves account for it. The answer depends on the
  surrounding link and the address residues sampled.

Replacing the first dense schedule with the [repeat](results/g21/trial/repeat/medians.csv)
gives 14.04 → 7.38% at 32 KiB, median 253.65 → 253.54 ns.
The default spread is 10.17 → 10.28%. The repeated full-program
test confirms −15.52% with exceptions on and −15.64% off for the
proxy. The 2,048 pre-reserved integer writes cost +4.11% then
+1.69% off. Reusing 512 integers cost +4.95% then +2.54% off.

## Reason for rejection

[Forward](results/g21/trial/population/comparison.csv) and
[reverse](results/g21/trial/population/reverse/comparison.csv) schedules
both found a warm-cache regression. The table shows the median
paired cost change in 32 pairs. Each run has three waves. The first
starts with an empty pool and the third uses the retained owners.

| Count | Capacity | Cold create + destroy | Warm create + destroy | Warm including access and checks |
|---|---|---:|---:|---:|
| 65,536 | Default | −0.07% | +17.13% | +10.91% |
| 65,536 | 960 B | +0.99% | +3.29% | +0.02% |
| 65,536 | 4,032 B | +1.24% | +9.14% | +5.86% |
| 131,072 | Default | −0.62% | +12.89% | +7.26% |
| 131,072 | 960 B | +1.98% | +3.36% | +2.57% |
| 131,072 | 4,032 B | +0.12% | +9.19% | +7.42% |

At 131,072 default owners warm creation alone increased by 29.29%
and destruction decreased by 0.98%. At 65,536 creation took 37.01%
longer. The [workload](mass.cpp) stops the creation timer before
the first call to root(). The access changes affect the code generated
for the surrounding program. On this build, both exception modes
shift the factory and StableCache::create_v by +176 bytes and
make_ctl and main by +80. Disassembly with instruction addresses
and relocations normalized retains the same sequences for the two
creation functions. The calling main changes stack slots, register
allocation and instruction ordering. This prompted a separate relink
experiment. See [G21](G21.md) for the follow-up.
