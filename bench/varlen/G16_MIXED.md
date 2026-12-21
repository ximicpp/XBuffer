# G16 · Interleaved owner limits and default reuse

Windows x64, MSVC 19.44. Candidate `df76ff323`, previous G16
`a0144822d`. This is an intermediate measurement. The mixed-limit
cache fixes a repeatable miss pattern. Default destruction still needs
work, especially with exceptions off.

## Mixed small owners

With 4,096 owners alternating between the default and a 960 B maximum,
every cycle after the first had **one hit** on the previous build.
Alternating 960 and 961 B reproduced it without any default owners.
The revised build hit all 4,096 times. The larger experiment below
also measured the cost of keeping those mappings.

Third-cycle creation plus destruction, ns/owner, 32,768 live owners.
Each entry is the median of 16 fresh processes. The last column is the
median of within-mode, within-turn changes from the preceding G16.
[Timing summary](results/g16e/mixed_summary.csv)

| Pattern | G14 slots | G15 | Previous G16 | Candidate | Paired change |
|---|---:|---:|---:|---:|---:|
| Alternate default and 960 B | 188 | 7,454 | 2,499 | 290 | −88.4% |
| Alternate 960 and 961 B | 175 | 7,404 | 599 | 168 | −71.9% |
| Cycle default, 960, 4,032 and 448 B | 186 | 7,380 | 1,683 | 247 | −85.4% |
| First 960 B then default in equal halves | 177 | 1,471 | 262 | 176 | −33.4% |

The candidate won every pairing against the previous G16 on each
pattern, including the full write and verification cycle. Full time in
the first pattern fell from 2,659 to 394 ns. G14 took 256 ns. For the
grouped pattern G14 still had faster full time at 240 versus 268 ns.
G14 slots can move on growth. All explicit limits in this experiment
start at 256 B, while default construction keeps each version's own
settings.

These savings include a tradeoff. For the first pattern both G16 builds
had 80 MiB committed and about 147 MiB of private growth at first peak.
The new build retained those 80 MiB between cycles. The earlier one
released nearly all pages during destruction. The new final trim cost
41.1 ms for the whole set, versus 0.017 ms after the earlier releases.
Even charging the entire final trim to the last cycle adds about
1,254 ns per owner. Both trimmed to zero mapped data. With the grouped
order, the old cache missed half the requests and accumulated inaccessible
idle batches. Third-cycle idle commit fell from 112 to 80 MiB.
The other two patterns retained 48 and 76 MiB respectively.

## Single limits

At 65,536 live default owners, the [three-way run](results/g16e/mass_comparison.csv)
measured cold and third-cycle pair times of 879 and 207 ns on G14,
2,496 and 390 on G15, and 2,105 and 283 on this candidate. Private growth
including lookup was 582, 582 and 518 MiB. G16 still used 256 MiB of data
pages for 4.5 MiB of images and 256 GiB of address space. Each 320-byte
owner also occupies space in the caller's array, 20 MiB here, outside
those process deltas. At 131,072 owners the extra cache budget saturates.
The repeat pairs were 208, 4,029 and 2,389 ns.

An [independent alternating run](results/g16e/repeat_summary.csv)
confirmed a 16.35% cold and 31.85% repeat reduction against G15,
24 wins each. At an explicit 960 B maximum, G16 still trailed G14 by
12.65% cold but led by 6.94% on repeat. At 256 B the three-way run
measured G16 at 184 and 124 ns versus G14 at 228 and 139, with 37 versus
133 MiB private growth.

[Against the preceding G16](results/g16e/before_revisions_summary.csv)
the default repeat creation improved by 23.9%, but destruction regressed
by 41.0% and the combined improvement was only 2.47%. The cold pair was
1.42% slower. With exceptions off the [standard binary](results/g16e/mass_summary.csv)
spent 165 ns on repeat destruction. Four [code offsets](results/g16e/layout.csv)
showed different magnitudes. Gains from one link placement alone should
not be generalized.

The [ordinary workload](results/g16e/summary.csv) was faster on 64 of 68
comparisons against main. Against G15, 33 were faster and the median
paired change was +0.07%. The largest slowdown was 2.76% for the hot proxy
with exceptions. Reserved 2,048-integer writes improved by 1.8% and
6.4% with exceptions off and on. [Individual growth p99](results/g16e/tails.csv)
was 0.2–0.3 µs warm. Balanced cold growth reached 3.35–3.40 µs versus
3.10–3.25 on G15. The [48 pressure cases](results/g16e/pressure.csv)
and [18 growth traces](results/g16e/growth.csv) preserve the earlier
fixed-range results. The 48 KiB nine-field cases still support 1,038
balanced or 1,322 skewed writes without whole moves or implicit relayout.

## Testing another Windows allocation mechanism

The [OS-only control](results/g16e/vm_sparse.csv) compares 32,768 touched
pages spaced 4 MiB apart in groups of 16. Nine fresh processes per mode
ran in randomized serial order. Neither placement requires additional
application alignment. The two allocation types get the same page writes.
Numbers are per-owner medians in ns, except the last two columns in MiB.

| Mode | Reserve | Commit and touch | Decommit | Release | Peak process private delta | System commit delta at live sample |
|---|---:|---:|---:|---:|---:|---:|
| 0 Private, direct release | 28 | 1,700 | — | 5,233 | 257 | 256 |
| 1 Private, decommit each prefix | 28 | 1,697 | 2,174 | 49 | 257 | 257 |
| 2 Private, decommit entire span | 28 | 1,719 | 3,194 | 51 | 257 | 257 |
| 3 Page-file section with SEC_RESERVE | 262 | 3,128 | — | 7,074 | 257 | 643 |

All four live working-set deltas were about 128 MiB. Sections already
charged 257 MiB private at reservation. Their system commitment is higher
and Microsoft documents that [committed pages in these sections cannot
be individually decommitted with VirtualFree](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-createfilemappingw).
An entire private span can be [decommitted across gaps](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualfree)
only when all relevant owners are done. It was slower here. Keep individual
prefix decommit. [PrivateUsage](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex)
and [system CommitTotal](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-performance_information)
measure different populations. The latter includes unrelated activity.
These deltas do not identify individual kernel allocations.

## What changed

The prior cache could keep thousands of identical owners but only one
owner from a strictly alternating stream. On each return it saved the
previous idle mapping only when both maxima matched. On each request
it checked the idle owner and the top batch alone. Even with two grouped
populations, a later group could hide earlier returns.

The new cache keeps the single-owner path and the LIFO for matching
limits. It can set aside three other heads under the **same** process-wide
budget. A mismatch tries at most three additional heads. The exact limit
has to match, even when two limits would fit the same slice. Each batch
still records its own mapping geometry and per-owner open and dirty
prefixes. The cache never copies, repartitions or moves live payloads.

On a fifth unrelated return the cache can decline an extra batch. Repeated
same-limit returns can still push onto the primary stack. Deeper entries
may stay hidden until that stack drains. There is no unbounded search.
A different geometry first retires the empty last descriptor to avoid
hiding a live stack behind an empty one. A failed batch allocation leaves
the other heads in place. Draining, explicit trim and thread exit visit
every stack. Thread-local metadata grows by three pointers and a count
plus any padding. Unused capacity in partially filled batches is charged.

The second change is independent of capacity selection. On reuse, touch
the live null host word 16 entries ahead, revisit it eight entries ahead
and give the compiler a write-prefetch hint for the first payload line.
These are entries actually present in this thread's batch. There is no
read of expired user objects. No changes to clearing, dirty accounting,
proxy retirement, object lifetime or wire format were necessary. Earlier
disposable builds deferred reading the arena's used length or zeroed the
first 128 bytes early. Neither justified a second lifetime protocol.
Hints are architecture dependent. A change in access timing is measurable,
but this experiment cannot attribute it to any one hardware counter.

## Verification and reproduction

The mixed-limit test in `tests/test_proxy_limit.cpp` puts back 548 dirty
owners at four limits and takes them in grouped order. It checks injected
failure on each class, exact maxima, zeros, stale handles, the last byte,
an overrun refusal and release of every budget charge. The stress test
also inserts 80 one-off limits with 0, 1, 3, 4 or 16 spare units.
The budget cap, cross-thread handoff and final zero charge are checked
under ASan. Disabled thread caches continue to bypass these paths.

Use the [earlier Windows commands](G16_CACHE.md#verification-and-reproduction)
for the existing suites. G14 is `b47043cb6`, G15 is `562a88fa8`, main is
`a1a4bd1eb` and the previous G16 is `a0144822d`. For the additional
experiments use an x64 MSVC developer shell, Python 3.10 or newer, new
directories and a quiet host with CPU 6 available. Here `$before` is the
previous G16, `$g14` and `$g15` are source trees, and `$d` already exists.
The control runs on this machine used 4 KiB pages.

```powershell
$b = "bench/varlen"
python -B "$b/mixed_limits.py" "$d/mix" --prepare $g14 $g15 $before .
python -B "$b/owner_layout.py" "$d/layout" --prepare $before .
cl /nologo /W4 /std:c++20 /O2 /EHsc /MT /utf-8 "$b/vm_sparse.cpp" "/Fo:$d/vm_sparse.obj" "/Fe:$d/vm_sparse.exe"
python -B "$b/owner_layout.py" "$d/layout" --measure "$d/offsets"
python -B "$b/vm_sparse.py" "$d/vm_sparse.exe" "$d/vm_sparse.csv"
python -B "$b/mixed_limits.py" "$d/mix" --measure "$d/measured"
python -B "$b/check_mixed.py" "$d/measured"
python -B "$b/check_ranges.py" "$b/results/g16e"
```

The mixed timing rotates four binaries and their reversals. The two
exception modes run in alternating order. Each of the four binaries
occupies each position twice per mode. Observation uses separate
processes. The [raw timings](results/g16e/mixed_time.csv) include the
64-owner batch p99 and total explicit trim ns for the process. The latter
is repeated for each cycle, so count it once per process. All cycles
write and verify an integer and a string, checking a 72-byte used image.
The host array and measurement vectors are allocated before the baseline.
Private memory includes the dynamic lookup cost and excludes the static
image. The [raw memory observations](results/g16e/mixed_mem.csv) separate
mapped, committed and resident storage, process private and working-set
deltas, and the subset charged to idle cache entries.
