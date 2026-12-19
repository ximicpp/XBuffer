# Growth across the slot boundary

Use the existing proxy API. Reserve the element count once if it is known.
The buffer manages space for each note. A reservation for the vector covers
its element array, so the notes can still require more space.

```cpp
auto b = XBuffer<Player>::create();
auto items = b.root().items();
if (items.reserve(count)) {
    for (const auto& note : notes) {
        auto item = items.emplace_back();
        if (!b.ok() || !item.note().assign(note)) break;
    }
}
// Check b.ok() before publishing. Use transact() for all-or-nothing updates.
```

## Where the time went

Three quantities change independently. A string or vector chooses a block
capacity. The arena maintains a logical extent, reported by `get_size()`.
Storage provides a writable prefix, reported by `accessible_bytes()`. An
increase in logical size can require no new pages. Even then, requesting it
for every note repeatedly enters the allocation slow path.

At `d124fa43d`, the default policy amortized growth inside slots. Above the
default 262,080-byte slot payload limit, it switched to VM and grew the
logical extent by the exact request. Reserving 16,384 entries crosses that
boundary before the first 64-byte note. Each note then adds a 72-byte block.
The old trace records 16,385 logical grows and 289 increases in the writable
prefix, including the initial move. The new trace records 578 grows and the
same 289 increases. Both use 1,507,416 bytes, reserve 67,112,896 bytes and end
with 1,511,360 accessible bytes. Logical size rises by 3,944 bytes. The
verified message still occupies 1,507,416 bytes.

## Decision

For an Explicit proxy outside a pin scope, after the usual limit and
reservation checks, use the following rule on the growth slow path.

```text
cap    = min(reservation_limit, accessible_bytes)
step   = (VM and need < zero_from) ? next_dirty_step() : min(current, 4096)
target = max(need, min(cap, current + step))
```

- Normally `step` is at most 4 KiB. If the request crosses the writable prefix,
  `target == need`. The next short write can use the rest of the page.
  For a slot the cap already equals the reservation limit.
- Below the VM zero-fill watermark, newly exposed bytes must be cleared.
  Reuse the existing 256, 512, 1024, 2048, 4096 byte progression per epoch.
  The first small write after reloading a 4 KiB name needs 152 bytes in
  this test. It exposes 256 bytes, leaving 104 bytes of zeroed slack.
  A smaller prototype capped this step at the current size. After reloading
  an 88-byte root it grew to 176 bytes for the array and then to 352 bytes
  for the note. The full first step reaches 344 bytes in one operation.
- The exact-size retry remains available if preparation fails. The hard
  maximum, relocation path, pin scopes and explicit growth hints keep
  their rules. No new API, per-buffer counter or wire field is required.
  Raw views of the full logical extent include the additional zeroed bytes.
  Callers should still supply explicit hints when a later plain-reference
  edit needs a known amount of space.

A fixed 4 KiB step without a writable-prefix cap increased the accessible
extent for 200 VM records from 20,416 to 24,512 bytes on this machine.
Rounding the request to the final page boundary reduced some growth counts
further but duplicated page geometry in the arena and showed mixed timing
results. A cap alone still cleared up to 3,944 unnecessary bytes on the
first small edit after a reload. The [boundary test](../../tests/test_proxy_limit.cpp)
distinguishes all three failure modes. It compares page usage after every
string assignment with an exact `make_room` reference, checks rollback at a
partial final page and reads every exposed slack byte after shrink.

## Windows x64 measurements

MSVC 19.44.35230, C++20, Core i9-13900K, logical CPU 6. The table gives
the median paired change in elapsed time for `308fc7524` against `d124fa43d`. Each
comparison ran 12 alternating process pairs at 25 ms per case. Negative
values mean less time. See [all timing pairs summarized by case](results/vm.csv)
and [operation traces](results/vm_traces.csv). The two exception modes
produced identical traces. Across the 20 cases the two versions agreed on
used bytes, message length, accessible and reserved bytes, storage moves
and the number of increases in the accessible prefix.

| Case | Exceptions off | Exceptions on |
| --- | ---: | ---: |
| Default owner, 200 records | -0.10% | -0.63% |
| Default owner, 4,096 records | -11.32% | -10.92% |
| Default owner, 16,384 records | -20.40% | -15.57% |
| Reserve 16,384 entries, then write 64-byte notes | -31.96% | -26.31% |
| VM, reserve 4,096 entries, 11-byte notes | -40.71% | -35.89% |
| VM, reserve 4,096 entries, mixed notes | -20.91% | -16.00% |
| VM, 4 KiB notes | +1.95% | +3.92% |
| VM, 16 KiB notes | +1.36% | +4.78% |
| Reload an inline name, add one record | -18.66% | -15.46% |
| Reload a 4 KiB name, add one record | -16.92% | -13.55% |
| Reload a 4 KiB name, add 4,096 records | -34.73% | -29.72% |

With 16,384 entries reserved, the per-buffer median without exceptions
fell from 1.152 ms to 0.783 ms. Most short notes reuse the writable prefix.
With 4 KiB or larger notes, most writes still cross a page. Both versions
made the same number of logical grows in those two cases.

Both large-note cases were slower by median in the first run. The
interquartile ranges for their paired changes included zero. A
[second run](results/vm_repeat.csv) used the same executables for 16 more
alternating pairs at 50 ms per case. With exceptions off / on, changes
were -3.26% / -4.81% for 4 KiB, +3.14% / -0.21% for 16 KiB
and -29.89% / -25.92% for 16,384 pre-reserved entries. The two
runs are reported separately.

In the original benchmark, reserving and pushing 2,048 integers changed by
-1.82% without exceptions and +2.77% with exceptions. Compared with the
original `6eb74d8d4` baseline, the cumulative changes were -18.32% and
-21.49%. The two no-exception builds immediately before and after this
change have identical loop fast paths at offset 0 modulo 64. Using the
[same layout control](README.md#follow-up-on-reserved-scalar-pushes) at
four offsets, their [pooled paired change](results/vm_layout.csv) was
+0.54% across 24 trials. The layout table labels `6eb74d8d4` as original,
`d124fa43d` as previous and `308fc7524` as candidate.

## Hard limits and append

String capacity is a separate decision. The current `append` can ask for
twice the old capacity. [The pressure experiment](pressure.cpp) starts with
one tail string and a fully sized owner. It replays four policies using
existing public operations. When doubling exceeds the ceiling, three
experimental policies call `reserve` through `edit` before appending.
For this isolated tail the ceiling is the remaining space rounded down
to eight bytes, less one byte for the terminator.

At a 4 KiB limit, with an 88-byte initial payload and 64-byte fragments,
the largest complete sequence is 3,968 bytes. The first fallback occurs at
2,112 bytes. A second owner with that same first reservation tests whether
the next field can reserve eight entries without a relayout.

| Policy | Appended bytes | Extra reserve calls | Free bytes at first fallback | Relayout for next field |
| --- | ---: | ---: | ---: | --- |
| Current doubling | 2,048 | 0 | n/a | n/a |
| Exact request | 3,968 | 30 | 1,888 | No |
| Half of remaining capacity | 3,968 | 6 | 976 | No |
| Entire tail | 3,968 | 1 | 0 | Yes |

Across [24 combinations](results/pressure.csv), 22 reached the fallback.
For those 22 the median extra reserve counts were 99, 8 and 1 for exact,
half and entire-tail reservations. The next field succeeded in all three
experiments. It forced a relayout in all 22 entire-tail trials and none of
the other trials. A value of -1 means the second field was never probed.
These counts measure reservation work and capacity utilization. They do
not establish the fastest policy.

Keep the current failure contract covered by `long_append`. If the final
text is already available, one `assign` avoids the doubling request.
For a future bounded append, test `max(required, old + (ceiling - old) / 2)`
only on the slow path, after verifying that the block is the live tail and
the required length fits. Recompute after any relayout. Use the same target
for proxy preflight, allocation and no-exception checks. Never credit the
old block for a non-tail replacement. Before adoption, require tests for a
second writer, aliased sources, rollback, replica layout, stale views,
true exhaustion and mixed-field timings. Changing an existing refusal
to success also requires a compatibility decision.

## Reproduction

Build the same [extent benchmark](extent.cpp) against both header sets.
Follow [the Windows steps](README.md#reproduce-on-windows) with a new
output directory, replacing the archive revision with `d124fa43d` and
`bench/varlen/varlen.cpp` with `bench/varlen/extent.cpp`. For the original
slot and scalar controls repeat with the original `varlen.cpp`. Use the
unmodified [paired runner](compare.py) for each pair. The earlier
`6eb74d8d4` baseline measures cumulative changes since the Windows build fix.

- `auto` and `slot` start at the default 4096 bytes. `pre16384` reserves
  16,384 records on the default owner. The `vm` cases start in VM storage
  with a 64 MiB limit. `vm_pre4096`, `vm_short`, `vm_mixed` and the numeric
  `vm_` cases reserve the record count. Short notes have 11 bytes. Mixed
  lengths cycle through 5, 11, 16, 32, 64, 64, 128 and 512 bytes. Each
  timing includes creation, writes and destruction.
- Each `reload` iteration reloads a trusted message into the same VM owner
  previously filled with a 1 MiB string. It then adds the indicated number
  of records. Initial setup and source message construction are untimed.
  Verify that the address stays fixed across reloads.
- Argument `0` validates every record before and after verified save/load.
  Trace fields in order are case index, starting logical extent, logical
  increases, increases ending in VM, accessible-prefix increases, epoch
  changes, used bytes, final logical extent, accessible bytes, reserved
  bytes and verified message length. Counters sample completed operations.
  OS call counts and resident memory are outside the scope of this measurement.
- Build [pressure.cpp](pressure.cpp) with the same flags and run it directly.
  Its standard output is CSV. Both exception modes produced identical rows.
  The probe starts at the hard limit to isolate block capacity from logical
  growth. It exercises a single tail string and one follow-up vector.
