# Stable string write throughput

G9 keeps the G8 allocator, VM policy, checked proxy API and wire format.
Existing calls to `assign` and `append` need no changes. Stable owners keep
their base and never relayout implicitly. Growth may still invalidate the
affected string's character storage. See [G8](FRAGMENTATION.md) for the
space policy and its limits.

## Where the time went

**8,192 records.** Each 16-byte record has an integer and a string head.
A 64-byte note needs 72 bytes with its terminator and alignment. On the
third local-cache pass, inserting record 4,097 doubles the vector capacity
and releases the old 65,536-byte array. The used end and logical size both
equal 492,168 bytes. The free list holds 65,944 bytes in total.

G8's cheap proxy check only sees the tail. It sends the next 910 notes
through `assign_slow`. Each time the path is resolved again and the
allocator checks the free directory for a whole block. It reports zero
additional bytes needed, so the logical tail stays full. The string then
looks up its owner and the allocator searches again to take the block.
The instrumented run verified one continuous streak starting at index
4,096. Every credited write consumed 72 free bytes and preserved both
the used end and logical size. This is a warm-pool effect. The first
two passes enter the slow path eight times each, with no zero-byte
credits.

| Warm records, exceptions off | G5 | G8 | G9 |
| --- | ---: | ---: | ---: |
| Proxy slow assignments | 12 | 922 | 12 |
| String general assignments | 8,192 | 8,192 | 12 |
| Stable space queries | n/a | 950 | 40 |
| Free block splits | 1,812 | 1,812 | 1,812 |
| Local moves / old bytes copied | 11 / 131,008 | 11 / 131,008 | 11 / 131,008 |

In a diagnostic build, withholding the whole-hole credit for first
strings alone changed 212.95 µs to 201.10 µs (G5 201.55 µs in that
experiment). This shortcut could reject valid writes at the limit.
G9 instead asks the already resolved owner to try one small allocation
inside the current image. The existing allocator takes an exact hole,
splits the smallest suitable hole or bumps the tail. A miss preserves
the normal growth path. The new path only applies to first heap storage
on a live unhooked Stable proxy with a clear error state and 11–4,095
input bytes. Both callers publish through one nonthrowing function,
copying the source before rewriting the head. Transactions and tracked
writes keep the original logging path. Keeping this allocator helper
out of line avoids replicating the directory code in the caller.

**128 short appends.** The G7 row has four strings and a 64-byte chunk.
A warmed G5 run made 24 capacity changes, moved character storage 20
times and copied 7,936 old bytes. G8 and G9 made 18 changes, 11 moves
and copied 3,840 bytes. Their used end was 10,424 bytes versus 16,424
on G5. All these measurements use the G7 row itself.

G8 plans 25 targets for 18 changes. Seven slow preflights precede the
actual growth. Available logical room may change during preparation,
so blindly reusing an earlier target could change placement. In a
separate diagnostic we recorded decisions from a warmed run, substituted
them in the same executable and checked the resulting payload byte for
byte. Median paired savings over 16 rounds were as follows.

| Work replaced with recorded answers | Exceptions off | Exceptions on |
| --- | ---: | ---: |
| Target selection only | 97 ns | 48 ns |
| Required growth bytes only | 69 ns | 66 ns |
| Both | 141 ns | 120 ns |
| Both and the three unsuccessful adjacent lookups | 160 ns | 127 ns |

These are overlapping estimates. The diagnostic includes dispatch and
table reads, so it cannot attribute every remaining cycle. Simply
disabling early extra headroom worsened G8 from 3.40 to 4.19 µs in a
separate no-exception run.

In the MSVC disassembly both G5 and G8 call an out-of-line
`XString::append` from the loop even when the copy fits. Forcing just
the proxy inline left G8 at 3.44 µs. Inlining the string's spare-capacity
copy alone took 3.44 to 2.89 µs in another six-round test. G9 keeps
`append_general` out of line. The loop can now go directly to the copy
on the 110 calls with spare capacity. This offsets the cost of the G8
planning rules while preserving all decisions and safety checks.

## Matched measurements

| Workload | Exceptions | G5 | G8 | G9 | G9 vs G5 | G9 vs G8 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 128 appends | off | 3.303 | 3.470 | 2.870 | -12.52% | -17.32% |
| 128 appends | on | 3.224 | 3.425 | 2.948 | -9.32% | -14.84% |
| 8,192 records | off | 201.950 | 213.150 | 166.250 | -17.65% | -22.02% |
| 8,192 records | on | 208.750 | 221.600 | 167.250 | -20.25% | -24.88% |
| 4,096 appends | off | 29.700 | 26.950 | 25.600 | -13.24% | -5.52% |
| 4,096 appends | on | 28.650 | 26.950 | 25.800 | -9.98% | -4.31% |
| 612 at 64 KiB | off | 137.614 | 15.181 | 12.434 | -90.99% | -18.37% |
| 612 at 64 KiB | on | 319.293 | 15.459 | 13.038 | -95.87% | -15.42% |

Times are microseconds per complete workload. Percentages are medians
of paired elapsed-time changes. [All timings](results/throughput.csv)
include the G8 comparison and win counts. [Code placement](results/throughput_placement.csv)
relinks each G5/G9 object at four positions, five pairs per position.
Both target workloads beat G5 at each placement. Pooled paired changes
(off / on) were -12.12% / -10.86% for short appends and
-17.94% / -20.73% for records. A separate
2,048-integer growth control with exceptions enabled took 3.68% longer
than G5 in the primary run (-0.02% pooled), and 3.44% less time than
G8 in that run. Across placements the integer growth changes ranged
from −5.60% to +8.22%. Reserved integer writes improved in both modes.

An additional eight paired runs on the default slot policy compared
G9 to G8. Record construction (8,192 items) changed by −0.22% / −1.89%.
The 200-record control varied by +2.47% / −5.05%. The direct small-block
allocation optimization applies only to Stable owners.

All 384 initial and 1,098 extended fragmentation cases, plus the planned
case, produced byte-identical CSV traces to G8 in both exception modes.
The 1,430 multi-field cases retain 69.03% mean useful bytes at first
refusal. The known nine-field skew case remains at 1,076 writes
(1,288 with an explicit reserve). For the four-string 64 KiB example,
817 appends fit. The first 612 take 26 local moves, 61,696 old bytes
copied and no compactions. G5 needs 77 explicit recoveries in the
complete timing case. In all 18 stable traces per mode (six workloads,
three pool states) the counts for whole moves, whole bytes copied and
implicit layouts were zero.

## Reproduction

Use x64 MSVC 19.44 with C++20, `/O2 /MT /DNDEBUG /utf-8`
and `/permissive- /Zc:preprocessor /bigobj`. Compile once with `/EHsc` and again with
`/EHs-c- /D_HAS_EXCEPTIONS=0 /DXBUFFER_NO_EXCEPTIONS=1`. Use isolated
header snapshots of G5 `3b3119b03`, G8 `127a1073a` and G9 `32b24c9c`.
Extract `bench/growth_eval/workload.cpp` and `escape.cpp` from G7
`3ade0336e` and compile the latter separately. Use the same
[stable.cpp](stable.cpp) against every snapshot. On logical CPU 6
rotate three builds, reversing each second round (18 rounds). Run
`stable.exe local 101` and `work.exe 25` separately. The latter uses
`/DEVAL_STABLE` and the matching escape object. Verify checksums,
batch sizes, exception modes and workload names. The existing
[comparison runner](compare.py) also supports two-build checks.

For event counts use [trace_throughput.py](trace_throughput.py) on
G8 and G9. From a fresh directory with the above flags and G7 files
in PowerShell, set `$bench` and `$headers` to absolute paths.

```powershell
python "$bench/trace_throughput.py" $headers ./workload.cpp ./count
cl @flags @mode /Icount count/trace.cpp /Fe:cross.exe
cl @flags @mode /Icount /DEVAL_STABLE count/short.cpp escape.obj /Fe:short.exe
./cross.exe
./short.exe
```

The record columns are pass, used end, logical size, slow assignments,
zero-byte credits, general assignments, space queries and splits.
A credit run reports its first zero-based index, free bytes, used end
and logical size. The short case reports pass, used end, logical size,
moves, copied bytes, capacity changes, plans, space queries and splits.
Use the original headers for timing. The separate
[stable trace](trace_stable.py) counts VM and whole-buffer events.

For the optional timing diagnostic, generate a **separate** scratch
directory using [replay_short.py](replay_short.py) with the same three
arguments, using only the G8 snapshot. Compile its `diagnostic.cpp`
like `short.cpp`. Do not use the generated headers for any other
purpose. Run `diagnostic.exe 24 MASK` for masks 0 through 7, rotating
and reversing the order as above for 16 rounds. Bit values 1, 2 and 4
replace target selection, required bytes and unsuccessful adjacent
lookups respectively. Mask 0 is the control. Each process learns one
warm trace, checks four complete images against it and verifies the
timed result. This diagnostic estimates costs within a single binary.
The primary measurements use the original uninstrumented programs.
