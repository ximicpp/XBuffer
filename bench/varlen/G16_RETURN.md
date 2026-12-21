# G16 · Keeping the return path small

Measured on Windows x64 with MSVC 19.44, candidate `3c0e51fe4`. G14 slots
are `b47043cb6`, G15 Stable is `562a88fa8`, the previous single-limit
cache is `a0144822d`, and the first [mixed-limit cache](G16_MIXED.md)
is `df76ff323`. The default is still one Stable mechanism with a 4 MiB
range including the 64 B header, one initially enabled 4 KiB page on
this machine and a 4,194,240 B payload ceiling. This work changes only
idle storage. Automatic growth cannot relocate a buffer or silently
compact it.

## Result

The repeat destruction regression from the first mixed-limit cache has
been removed in the paired runs. The default still misses the old slot
performance target for 65,536 and 131,072 live owners. In particular,
do not extrapolate from a single hot owner to a saturated cache.

[Three-way measurements](results/g16f/mass_comparison.csv), ns per
owner for creation plus destruction. Full includes an integer write,
string assignment and verification. Columns have separate medians.
Private growth is in MiB including dynamic lookup and excluding the
preallocated host array, measurement buffers and static image.

| Live | Maximum | Version | Cold | Repeat | Full repeat | Private |
|---:|---:|---|---:|---:|---:|---:|
| 2,048 | default | G14 | 796 | 105 | 134 | 80 |
| 2,048 | default | G15 | 2,441 | 145 | 184 | 80 |
| 2,048 | default | G16 | 2,115 | 90 | 123 | 16 |
| 65,536 | default | G14 | 897 | 209 | 295 | 582 |
| 65,536 | default | G15 | 2,527 | 402 | 550 | 582 |
| 65,536 | default | G16 | 2,109 | 232 | 408 | 518 |
| 131,072 | default | G14 | 889 | 213 | 292 | 1,099 |
| 131,072 | default | G15 | 5,018 | 3,947 | 4,096 | 1,099 |
| 131,072 | default | G16 | 3,337 | 2,394 | 2,561 | 1,035 |
| 65,536 | 256 B | G14 | 236 | 141 | 205 | 133 |
| 65,536 | 256 B | G16 | 189 | 118 | 180 | 37 |
| 65,536 | 960 B | G14 | 234 | 142 | 203 | 133 |
| 65,536 | 960 B | G16 | 262 | 130 | 194 | 69 |

The default 65,536-owner [independent comparison](results/g16f/repeat_summary.csv)
won 24 of 24 pairs against G15 in each phase, with median paired time
reductions of 17.4% cold and 39.0% on the third pass. At 960 B G16 was
9.0% slower cold than G14 and 7.3% faster repeated. An explicit maximum
is a hard limit including the arena, alignment, containers and spare
capacity. The library never guesses this limit from current usage.

### What still costs time and memory

* At 65,536 defaults G16 spent 1,995 ns creating and 112 ns destroying
  cold. Repeat creation was 129 ns versus 140 for G14, while destruction
  was 104 versus 70. Full repeat throughput reached 2.45 million
  owners/s, against 1.82 on G15 and 3.39 on G14. The repeat creation
  [batch p99](results/g16f/mass_summary.csv) was 316–325 ns across
  exception modes. G15 measured 830–1,147 ns and G14 218–230 ns.
* The [spacing control](results/g16f/stride.csv) used 32,768 pages.
  At 4 MiB spacing a separate commitment took 995 ns per page and
  first touch took 869 ns. Dense pages committed in one call took 2.4
  and 401 ns respectively. These isolated component measurements
  explain much of the gap without proving a lower bound.
* At that spacing process private growth was 256.5 MiB for 128 MiB
  of touched data, consistent with sparse address-translation costs.
  At 65,536 owners the production allocator committed and touched
  256 MiB for 4.5 MiB of images (1.76% utilization). The 64 MiB
  reduction in total private growth comes mainly from the sparse index.
  The 256 GiB virtual reservation is distinct from both data commitment
  and residency. At 256 B the same 4.5 MiB used 32 MiB of data pages
  (14.06%). G14's default slots use 512 MiB committed and 256 resident,
  and can move during growth.
* At 131,072 default owners the 256 MiB extra cache budget plus the hot
  entry permits 65,537 hits on repeat. The remainder incur VM calls
  again. Explicit trim for 65,536 defaults took 154 ms on G16, versus
  326 ms on G15. Both returned all mapped data. G14 took 38 ms but kept
  512 MiB committed. [Sparse survivors](results/g16f/groups.csv) can
  still pin virtual ranges after their peers are released.
* A separate [first-call experiment](results/g16f/first.csv) before
  index setup measured 33.4 µs and 28 KiB private growth versus 28.7 µs
  and about 64 MiB on G15. This startup sample differs from a cold batch
  after initialization.

## Why the first mixed cache regressed

On a standard exception-off build the first mixed cache raised repeat
destruction to 165 ns. Its return path evaluated a Boolean for equal
maxima on every occupied idle entry. The value only mattered on a
mismatch with all other heads occupied. MSVC generated a compare and
`sete` before the call to `save_spare`. It also generated a separate
call from the destructor to `put`. Offset tests reproduced a large
difference with identical operations. The cost cannot be attributed to
the compare alone.

The fix passes the incoming maximum by value and tests equality only
on that rare admission path. The existing MSVC-specific inline hint
keeps `put` inside the destructor. The batch helper remains out of line.
In the MSVC listing the destructor calls `save_spare` directly. In the
exception-off driver this changed the parsed destructor body from
127 to 198 instructions, including cold paths. There is a code-size
tradeoff. No wire layout, public type, cache budget or lifetime change
is involved.

[Screen](results/g16f/screen.csv), 65,536 owners, three fresh processes
per exception mode and offset. Range is over eight medians of warm pair
time in ns. Measurements use cycles 1–3. Inlining alone mattered more
than changing the argument alone. The combined variant gave the
narrowest default spread without slowing the bounded case.

| Tag | Admission argument | Inline put | Default pair | Range | 960 B pair |
|---|---|---|---:|---:|---:|
| ref | Boolean | no | 240 | 217–293 | 131 |
| a | maximum | no | 233 | 222–285 | 143 |
| i | Boolean | yes | 230 | 221–248 | 124 |
| ai | maximum | yes | 227 | 221–235 | 127 |
| r | owner reference | no | 237 | 220–279 | 145 |
| ri | owner reference | yes | 231 | 221–244 | 126 |

On independent [paired trials against the mixed cache](results/g16f/mixed_cache_revisions_summary.csv),
repeat destruction improved 23.2%, the pair 13.1% and full time 3.2%.
[Against the single-limit cache](results/g16f/before_revisions_summary.csv)
repeat creation improved 19.4% and the pair improved 16.9% with 23 wins
in 24 pairs. Full repeat time improved 7.3%. Cold pair change was +0.005%,
12 of 24 wins. Cold destruction alone was 4.2% slower. The two
comparison files use the original driver column names `grouped` for
the reference and `range` for the candidate.

An [independent rebuild at four offsets](results/g16f/layout.csv)
narrowed the range from 217–288 to 220–235 ns. Destruction ranged
from 98 to 107 ns versus 97 to 165 ns on the first mixed cache. There
are still offsets where the old binary is faster.

## Mixed populations and retention

[Third-cycle medians](results/g16f/mixed_summary.csv) in ns per owner,
32,768 owners. The reference for the percentage column is G16 before
the miss fix, `a0144822d`. The new build won all 16 within-mode and
within-turn pairs per row against that reference. G14 remains faster
on three of these four mixes.

| Maximum sequence | G14 | G15 | Before fix | Final pair | Paired change | Final full | Idle commit MiB |
|---|---:|---:|---:|---:|---:|---:|---:|
| Default and 960 B alternating | 186 | 7,391 | 2,468 | 296 | −88.0% | 420 | 80 |
| 960 and 961 B alternating | 187 | 7,448 | 610 | 178 | −71.2% | 243 | 48 |
| Default, 960, 4,032 and 448 B | 188 | 7,418 | 1,704 | 258 | −84.8% | 360 | 76 |
| Half 960 B followed by half default | 170 | 1,446 | 256 | 174 | −29.4% | 267 | 80 |

In the first three rows, hits rose from one to 32,768 per repeat.
The first row still used about 147 MiB of live private growth, but
retained 80 MiB of idle data compared with just one cached object in
the earlier implementation. [Final trim](results/g16f/mixed_time.csv)
took 40.8 ms for all owners compared with about 0.02 ms before.
Charging the entire trim to the third pass adds about 1,245 ns per
owner. On the last row the earlier stack hid 16,384 reusable owners.
Idle commit fell from 112 to 80 MiB. All four patterns returned to
zero data mappings after trim on the new build. See the
[observations](results/g16f/mixed_mem.csv) for each mode.

## Regression checks

* [Ordinary and growth workloads](results/g16f/summary.csv) were faster
  in 65 of 68 comparisons against main, with the remaining three
  regressions below 0.8%. Against G15 the median change was −0.007%,
  35 of 68 faster. The largest regression was 2.41% for `room16`
  without exceptions. Reserved writes of 2,048 integers improved 0.9%
  without exceptions and 2.5% with exceptions. Short-string replacement
  improved 36% and 26% respectively. Results are samples on this host.
* [Growth event p99](results/g16f/tails.csv) was 3.50–3.55 µs for cold
  balanced growth, 1.70–1.80 µs cold skewed and 0.20–0.30 µs warm.
  Per-mode medians and the median of paired ratios can differ.
* [Pressure](results/g16f/pressure.csv) matched all 48 G15 cases apart
  from reserved-byte accounting for 12 bounded cases. The 48 KiB,
  nine-field tests reached 1,038 balanced writes and 1,322 skewed
  writes. Local copies totalled 39,246 and 21,762 bytes respectively.
  No whole-buffer copy or implicit layout occurred in Stable. The
  [18 growth traces](results/g16f/growth.csv) matched. Explicit limit
  changes retain their separate invalidation and failure rules.
* All 346 Release tests passed. Both exception settings passed ASan
  runs for 100,000 differential operations, 80,000 fragmentation and
  synchronization steps, 50,000 mixed replacements, 54 cross-thread
  waves, 3,746 successful raises and 4,393 injected failures. Additional
  checks covered the packaged header, clang-cl, disabled caches and
  slots, scrub mode, receiver, scope constraints, 18 page boundaries,
  168 memory snapshots and 224 mixed snapshots. These runs did not
  exercise other operating systems, 32-bit targets or C++26.

## Reproduction

Use the [mixed cache instructions](G16_MIXED.md#verification-and-reproduction)
for the setup and the MSVC shell. Use fresh output directories for
each build. Use `a0144822d` for the mixed workload reference and
`df76ff323` for the offsets reference. Build the regular density drivers
at both earlier revisions and the candidate. With paths to those three
build directories the additional serial commands are

```powershell
$b = "bench/varlen"
python -B "$b/compare_ranges.py" $single $candidate "$d/before"
python -B "$b/compare_ranges.py" $mixed $candidate "$d/mixed-cache"
python -B "$b/check_ranges.py" "$b/results/g16f"
python -B "$b/check_mixed.py" "$b/results/g16f"
```

For the isolated screen, start with the first mixed cache and vary only
the argument to `save_spare` and the MSVC inline hint on `put`. For the
reference-argument variant, pass `const VirtualMemoryStorage&` and read
its maximum only inside the mismatch condition. Use the flags in
`owner_layout.py` plus `/FAcs` for the assembly listing. Link each object
at the four offsets in that driver. Shuffle the combinations with Python
seed 505 plus the zero-based turn. Run both limits, four cycles per
process, three turns. The offset and comparison drivers above test the
actual production headers independently of the screen.
