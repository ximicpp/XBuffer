# Writing strings near a hard limit

Use `b.append_fit(field, fragment)` to append or `b.assign_fit(field, text)`
to replace a value. The argument is a string proxy from the same typed
buffer. The existing operations still use their original capacity rules.
This opt-in is useful when it matters that the final values fit, even
though the next doubled block or a second copy would exceed the maximum.

## Strategy

1. Keep the in-capacity path and ordinary proxy allocation when they fit.
   Transactions and touch tracking retain their hooks. A foreign proxy,
   stale path, missing element or outstanding error cannot write.
2. A live tail can grow in place. When doubling is too large, take half
   the remaining character capacity or enough for this append, whichever
   is larger. Include the final zero and eight-byte rounding. The preflight
   and the reservation use the same capacity. Rebase a source view if
   making room moves the payload.
3. Otherwise measure the compact graph with no spare, subtract the old
   string block and add the final one. Refuse true exhaustion before
   mutating the payload. Allocate a temporary image and emit the new text
   directly during the compact write. All source bytes, including aliases
   inside the buffer, remain readable until the image is complete.
4. Share spare space equally across out-of-line strings. The total budget
   is bounded by a quarter of the dense size and the unused space in the
   current reservation. Round each share down to eight bytes. Reuse
   alignment padding for characters up to the final zero. The temporary
   image is at most 1.25 times the dense size and never exceeds the limit.
   A transaction can additionally need its own undo image.
5. Install the image through the existing relayout path, keeping proxies
   and invalidating plain references. It resets the free directory and
   restarts delta tracking. A pin scope or a delta replica cannot take
   this path. Growth for live bytes can still require a larger owner.

This strategy favors more successful writes and fewer full rewrites at
high occupancy. It does not minimize the final used extent at every step.
A rebuilt image can change the capacities of unrelated fields, including
removing vector reservations. Applications with a known final size and
no pressure can continue to use ordinary operations.

## Capacity and space

The [trace data](results/fit_traces.csv) start each owner at its maximum.
This isolates field growth from page activation and whole-owner moves.
Each row records the last successful write. A refused write is excluded
from relayout counts, even if the ordinary proxy attempted a relayout.
The following rows use MSVC without exceptions.

| Limit and workload | Ordinary text bytes | Fit text bytes | Ordinary relayouts | Fit relayouts |
| --- | ---: | ---: | ---: | ---: |
| 4 KiB, one string, 64-byte appends | 2,048 | 3,968 | 0 | 0 |
| 4 KiB, four strings, 64-byte appends | 2,752 | 3,968 | 10 | 4 |
| 64 KiB, two strings, 64-byte appends | 32,832 | 65,408 | 1 | 5 |
| 64 KiB, four strings, 64-byte appends | 43,712 | 65,408 | 148 | 7 |
| 64 KiB, four strings, 16-byte appends | 43,632 | 65,408 | 602 | 4 |
| 64 KiB, four growing replacements | 52,352 | 65,408 | 221 | 13 |
| 256 KiB, four strings, 256-byte appends | 175,104 | 261,888 | 154 | 5 |

The 64 KiB four-string case holds 65,408 text bytes out of 65,536
(99.80%). The initial root occupies 88 bytes. Four terminators and block
rounding take another 32 bytes. Eight bytes remain, too little for the
next fragment. The ordinary two-string case stops much earlier, so its
smaller relayout count is for a different amount of work.

For the **same** 612 appends across four fields, both produced 39,168 text
bytes. Ordinary writes rebuilt the image 77 times and fit writes once.
The corresponding sums of used bytes after those relayouts were 3,961,920
and 20,920. These sums describe the installed images, excluding scratch
writes and individual block copies. Peak used extent fell from 65,408 to
62,584 bytes, while final used extent rose from 48,952 to 62,584. At half
occupancy, peak extent also rose, from 57,424 to 62,584 bytes.

## Why share equally

In the prototype sweep, four equal strings at 64 KiB required 337 rewrites
with exact allocations, 14 with half the spare dedicated to the requesting
string and the other half distributed by size, and 7 with either
proportional or equal shares. When two small fields alternated while two
unchanged fields already held 55,296 bytes, proportional sharing required
30 rewrites and equal sharing required 8. With 16-byte fragments the
counts were 38 and 10. Equal shares use the string count collected during
the mandatory measurement pass. There is no write history to maintain.

## Timing the same completed work

The same six cases ran to completion on the ordinary API at `8d3b35035`
and the fit API at `8847154d8`. MSVC 19.44.35230, x64 Release, C++20,
Core i9-13900K, logical CPU 6. Medians below cover one full buffer
lifecycle. The two time columns use exceptions off. Changes are medians
of 12 paired ratios, with alternating process order and 25 ms per case.
Negative values mean lower time.

| Workload at 64 KiB | Ordinary us | Fit us | Change off | Change on |
| --- | ---: | ---: | ---: | ---: |
| One string, 511 appends | 5.13 | 4.91 | -4.42% | -1.95% |
| Four strings, 128 appends | 1.64 | 1.65 | +0.67% | -0.31% |
| Four strings, 511 appends | 7.68 | 7.48 | -3.11% | -0.80% |
| Four strings, 612 appends | 147.46 | 8.61 | -94.13% | -94.13% |
| Four strings, 768 replacements | 430.39 | 81.75 | -80.77% | -80.59% |
| Two active, two cold, 76 appends | 31.23 | 5.05 | -83.89% | -83.73% |

[All cases and quartiles](results/fit_timings.csv) include the unmodified
`varlen` and `extent` controls using the same APIs on both revisions.
For example, the reserved integer loop changed by -2.07% / -0.57%
with exceptions off / on. The 16,384 pre-reserved records changed by
+5.95% / -2.61%. Treat the fit cases as comparisons of two APIs.
The advantage depends on how often subsequent writes would force
a full relayout.

## Reproduction

Use the [Windows build steps](README.md#reproduce-on-windows) with baseline
`8d3b35035` and [interleaved.cpp](interleaved.cpp). For equal-work timing,
add `/DFIT_BENCH_MODE=1` to the baseline compile and
`/DFIT_BENCH_MODE=2` to the candidate compile. Both run the same six
workloads. The default mode on the candidate traces both APIs, then times
only adaptive writes. Pass argument `0` to check all contents after a
verified round trip. Trace columns are case index, fit flag, successful
writes, total characters, minimum dense size, last and peak used extent,
relayout count and summed installed bytes.

The [proxy limit tests](../../tests/test_proxy_limit.cpp) cover exact fits,
failure injection, aliased inputs, stale proxies, retained nested paths,
skewed writes, rollback, pin scopes, delta replicas and touched-only deltas.
