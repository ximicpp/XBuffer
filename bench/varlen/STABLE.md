# Stable growth with local invalidation

Use `XBuffer<T>::create(initial, xbuffer::stable(maximum))` for repeated
small creates that may grow into large objects. The public root is still
a checked proxy. A caller with a known live batch can use `edit` or `read`.
The usual slot policy and the existing wire format are unchanged.

## Address and lifetime contract

The entire maximum must fit one contiguous VM reservation at acquisition.
A movable request is rejected. An existing stable owner cannot change its
policy or maximum. A guard at storage replacement also prevents later
growth paths from moving this owner. Explicit moves and swaps of C++
owners, content replacement, and obtaining another owner by cloning or
loading are separate operations.

| Event | Plain references, pointers, iterators, views | Proxy |
| --- | --- | --- |
| Logical growth, opening pages | Root and live objects keep their addresses | Unchanged |
| Tail or adjacent-hole expansion | The block may keep its address. Reacquire views of the mutated string | Path still resolves |
| Local reallocation | Reacquire references into that container, descendants and views. Unrelated objects stay put | Resolves the current index/key |
| Erase or insert | Follow the container rules for shifted elements and the past-the-end iterator | An index names a position, which can now have another value |
| Exhaustion or VM failure during a proxy allocation | No automatic relayout. Rejected allocation preserves the live value. A prepare failure can leave extra pages open | Check the first error, clear it before retry |
| Explicit `relayout()` installing an image | Reacquire all plain handles even at the same base | Version advances, paths re-resolve |
| Transaction rollback | Reacquire plain references to modified objects. Logical capacity can stay larger | Reads restored values, an appended index can be absent again |
| Reset, reload, key replacement | All old handles expire | Old content is stale |
| Destruction, cache reuse | All old handles expire irrespective of address equality | Old writes cannot affect a new owner |

The failure boundary is one allocation. Use a proxy transaction for
multi-write atomicity. The `stable` policy never compacts on behalf of
a proxy, even for `append_fit`. Ordinary string appends and fit writes
share the [local growth policy](FRAGMENTATION.md). In a fragmented
arena the new block and the old block can both
be needed for a local move. If that fails the caller chooses whether
to clear the error, explicitly compact, reacquire views and retry. The
[fit API on ordinary storage](FIT.md) makes a different tradeoff.

## Policy

* Fresh storage begins at the requested logical size with a prefix of
  whole pages. The first small allocation past it can publish all clean
  bytes of the open page. Across a boundary the open prefix doubles up
  to a 256 KiB increment. Larger jumps open only enough whole pages to
  cover the jump. The logical length is clamped at the maximum.
  An explicit `grow(extra)` still grows by exactly the requested amount.
* Reused bytes must be zero before exposure. Starting at 256 B per epoch,
  double the speculative clearing step up to 64 KiB. Clamp it to pages
  already open. Without that clamp, 200 records on the second use
  reused eight open pages and then committed
  an unnecessary ninth page for a 64-byte header boundary.
* No shared pool was needed for the common single-threaded hit. Cache
  one exact-maximum mapping per destroying thread, up to 68 MiB of
  actual virtual span on 64-bit hosts or 20 MiB on 32-bit hosts.
  Fresh creates can take it directly. The first large return keeps
  at most 64 KiB on Windows. Two consecutive returns above 64 KiB of
  logical size including the header with the same maximum raise that
  ceiling to 1 MiB. A small return lowers it. `trim_stable_cache()`
  clears the idle mapping and history. Thread teardown disables later
  reuse. `XBUFFER_THREAD_CACHES=0` bypasses the cache.
* An explicit `XBufferPool` overrides the thread cache. Its first three
  limits still cap the count, payload reservations and accessible
  payload. The optional fourth caps idle pages per mapping, the fifth
  the total virtual span including granule padding. The OS trim happens
  outside the pool mutex. Failure drops the mapping. Use `clear()` for
  immediate eviction. Idle limits do not bound live owners.
* A stable base alone cannot justify removing the control check. Reset
  and reuse can put different objects at the same numeric address.
  Ordinary proxy writes also have to honor touch and undo hooks.
  A stale string write after reload exposed a missing error on a slow
  path. The new write sync records it only on the surviving owner.
  On MSVC x64 the proxy kernels compare the saved version with the
  plain version at control-block offset 8. The `read` sum loop resolves
  once and uses a load, pointer increment, add, compare and branch.
  Batch operations are appropriate when code can obey the scope lifetime
  and does not need per-write tracking. Do not mix untracked plain
  mutations with a touched-only sender or a proxy transaction.

## Measurement

The Windows x64 MSVC 19.44.35230 benchmarks use a Core i9-13900K,
logical processor 6, Release C++20, /O2 /MT, both exception modes.
Each process starts with one mode. The order rotates and reverses.
Times are medians of nine per-process p50 and p95 estimates. Each
workload sample is a complete lifecycle averaged over the stated batch.
Small batch means are useful for throughput, not single-request tail
latency. The separate first create excludes pool configuration and process
startup. Split create and destroy use serialized timestamp counters
calibrated against the steady clock with median timestamp overhead removed.
The full cycle has its own steady-clock measurement.

The counting binary instruments successful logical publication after
initialization, successful VM page openings and new Windows slab chunks,
storage moves with used bytes copied, and image installations. The
result counts storage commits including acquisition, excluding global
owner-map metadata. A slot chunk is shared, so its first allocation
charges the whole chunk and later creates can reuse it. A zero count
does not imply zero page faults. Local copy bytes count previous live
element or character bytes whose offset changed. They exclude terminators,
padding, newly supplied data and allocator metadata. Opening a page
does not measure RSS. Accessible and reserved bytes exclude the 64-byte
host header. Mapped bytes include granule padding, with zero individual
mapping charge on slots. Pass 0 clears the two VM caches, pass 1 reuses
the first return, pass 2 sees repeated demand.

Modes use a payload maximum of 4 MiB minus 64 bytes. `slot` is default
storage, `direct` explicitly pinned VM, `auto` the previous automatic
policy, `shared` the previous explicit VM policy with a pool. `miss`
has zero cache slots. `one`, `trim` and `keep` use stable growth with
a shared pool keeping up to 1, 16 and 1,024 pages respectively.
`local` uses the adaptive per-thread cache. The record cases insert an
id and 64-byte note 16, 200 or 8,192 times. Strings grow by 64 bytes
per append. The reserved integer kernel pushes 2,048 values. Separate
access kernels reuse a populated vector.

## Results

Windows with exceptions off. Cross denotes 8,192 nested records. Split creation and destruction are medians over all individual cycles.
Cold creation is reported separately.

| Mode | First create us | Create ns | Destroy ns | Cycle ns | 16 records ns | 200 records us | Cross us | Cross p95 us |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| slot | 39.09 | 30.7 | 8.7 | 38.3 | 562.5 | 5.65 | 422.40 | 542.70 |
| direct | 27.56 | 2862.7 | 4344.6 | 7400.0 | 7800.0 | 18.40 | 444.10 | 659.20 |
| auto | 37.35 | 2861.5 | 4336.8 | 7400.0 | 7800.0 | 18.20 | 364.50 | 494.00 |
| shared | 29.25 | 73.5 | 30.1 | 100.8 | 600.0 | 5.15 | 208.70 | 222.80 |
| miss | 27.02 | 2891.5 | 4341.9 | 8600.0 | 8000.0 | 18.20 | 359.80 | 420.70 |
| one | 27.30 | 74.1 | 29.4 | 99.2 | 606.2 | 11.40 | 357.40 | 419.10 |
| trim | 28.50 | 74.1 | 30.7 | 100.8 | 606.2 | 5.15 | 338.20 | 429.40 |
| keep | 28.45 | 74.1 | 30.7 | 100.4 | 606.2 | 5.15 | 205.00 | 214.10 |
| local | 35.13 | 28.7 | 9.4 | 41.8 | 537.5 | 5.10 | 205.40 | 221.20 |

On the third use, the same record work ended at 721,560 used bytes.
The vector itself moved 11 times and copied 131,008 live element bytes
under every policy. The other copies below are whole payload moves.
Open counts accessible payload, excluding the header.

| Mode | Grows | Commits | Committed bytes | Owner moves | Copy bytes | Open | Idle open | Idle mapped |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| slot | 217 | 84 | 724,992 | 9 | 521,128 | 724,928 | 0 | 0 |
| direct | 242 | 120 | 724,992 | 0 | 0 | 724,928 | 0 | 0 |
| auto | 12 | 10 | 1,052,672 | 0 | 0 | 1,052,608 | 0 | 0 |
| shared | 127 | 0 | 0 | 0 | 0 | 724,928 | 724,928 | 4,194,304 |
| miss | 9 | 9 | 786,432 | 0 | 0 | 786,368 | 0 | 0 |
| one | 12 | 8 | 782,336 | 0 | 0 | 786,368 | 4,032 | 4,194,304 |
| trim | 12 | 4 | 720,896 | 0 | 0 | 786,368 | 65,472 | 4,194,304 |
| keep | 18 | 0 | 0 | 0 | 0 | 786,368 | 786,368 | 4,194,304 |
| local | 18 | 0 | 0 | 0 | 0 | 786,368 | 786,368 | 4,194,304 |

Relative lifecycle time with the local stable policy vs default slots.

| Case | Slot off ns | Stable off ns | Change off | Change on |
| --- | ---: | ---: | ---: | ---: |
| lifetime | 38.28 | 41.80 | +9.2% | +6.6% |
| small | 562.50 | 537.50 | -4.4% | -5.5% |
| records | 5650.00 | 5100.00 | -9.7% | -8.6% |
| cross | 422400.00 | 205400.00 | -51.4% | -50.5% |
| tail | 183300.00 | 46800.00 | -74.5% | -74.5% |
| interleave | 178800.00 | 28400.00 | -84.1% | -84.0% |
| reserved | 1287.50 | 1287.50 | +0.0% | +0.0% |

Stable owner, 2,048 integers per access batch, ns per element.

| Kernel | Exceptions off | Exceptions on |
| --- | ---: | ---: |
| proxy_read | 0.491 | 0.494 |
| batch_read | 0.183 | 0.183 |
| proxy_write | 0.552 | 0.552 |
| batch_write | 0.092 | 0.092 |

[All timings and throughput](results/stable_timings.csv), [cold starts](results/stable_cold.csv),
[allocation and copying counters](results/stable_traces.csv).

## Tradeoffs and iteration

The default slot owner wins the smallest empty lifecycle here. The
3.5 ns extra for thread-local stable reuse is visible. At 16 records
the stable version is already faster. Sharing a VM pool costs extra
bookkeeping and synchronization at each boundary. An unsuccessful
match also pays for the OS reservation and release. Direct VM is a
poor choice for a stream of small, short-lived messages.

The 8,192-record case illustrates two independent improvements. A full
reservation avoids nine moves. Reusing pages accounts for much of the
time saved. In particular the earlier shared pool is already competitive
on repeated large messages even though it grows logically 127 times.
With stable growth the first, second and third uses open pages 9, 4 and
0 times, including acquisition. Logical growth counts are 9, 12 and 18.
The third run zeroes 721,560 bytes, trading extra logical steps for
bounded speculative clearing. Keeping only 16 pages every time costs
338.2 us on this workload. Keeping the larger working set conditionally
costs 205.4 us and leaves 786,368 accessible payload bytes. A strict
budget can be more important than throughput. Use a shared pool with an
explicit page ceiling for that case.

The batch-size pilot compared 64, 256 and 1,024 KiB maximum increments.
Larger increments helped long sequences of small allocations, but the
1,024 KiB policy could round a request just over 512 KiB to 1 MiB.
256 KiB limits speculation while retaining most of the amortization.
A single growing tail in the study never copied its old characters.
The four interleaved strings still moved 40 local blocks and copied
261,888 bytes. Unrelated objects never moved. This is why stable growth
cannot promise that any dense image below the maximum can be built
without an explicit compaction step.

These numbers describe one Windows machine and process-local reuse.
First-use setup, fragmentation, different thread affinity, memory
pressure and retention limits matter. No result is an OS residency
guarantee or a macOS, Linux or C++26 platform result.

## Regression checks

Compare the same existing entry points with G4. The 12-pair test of
reserved pushes measured +1.68% without exceptions and +6.68% with them.
MSVC moved the exception-enabled loop from byte 16 to 32 within a 64-byte
line. A separate unused object placed before each program shifted the
loop to each of 0, 16, 32 and 48. We checked the 18 in-capacity instructions
including the back edge against the linked binaries. Their bytes are
identical between G4 and G5 for each exception setting. Across 24 pairs
at matched positions the median paired changes were -1.77% and -6.99%.
The 32-replacement loop measured +6.17% in the original no-exception
comparison and +0.51% across the shifted binaries. The individual
positions still vary substantially. This control does not establish a
speedup or a unique cause. See [position controls](results/stable_layout.csv).

In the exception-enabled fit suite two short cases measured +7.15% and
+9.90%. A [longer repeat](results/stable_fit_repeat.csv) of all six cases
(16 pairs, 40 ms) reversed both signs, with noticeable variance. Keep
the original samples. A one-digit difference on this machine is poor
evidence for changing an API.

MSVC C++20 passed all 346 CTest cases in a fresh final build. Additional
checks covered both exception modes under MSVC ASan, clang-cl, the
single header and thread caches disabled. Slot-disabled and scrub builds
also passed. A separate randomized model checked 81,920 operations per
mode, including 10,012 aborted transactions and 27,075 aliased inputs.

## Reproduce on Windows

Use the [MSVC environment and exception flags](README.md#reproduce-on-windows).
Run in a fresh directory. Set `$src` to this checkout and use the same flags
for all builds. For either exception setting `$flags` holds the corresponding
array of compiler switches. The counting script expects unmodified source
headers and a new output path.

```powershell
$bench = "$src/bench/varlen"
python "$bench/trace_stable.py" count
foreach ($mode in @('on','off')) {
    $flags = @('/std:c++20','/O2','/MT','/bigobj','/DNDEBUG','/permissive-','/Zc:preprocessor','/utf-8')
    if ($mode -eq 'on') { $flags += '/EHsc' }
    else { $flags += @('/EHs-c-', '/D_HAS_EXCEPTIONS=0','/DXBUFFER_NO_EXCEPTIONS=1') }
    cl @flags "/I$src" "/Fe:stable.$mode.exe" "/Fo:stable.$mode.obj" "$bench/stable.cpp" /link "/MAP:stable.$mode.map"
    cl @flags /Icount "/Fe:trace.$mode.exe" "/Fo:trace.$mode.obj" "$bench/stable.cpp"
    dumpbin /DISASM "/OUT:stable.$mode.asm" "stable.$mode.exe"
}
python "$bench/run_stable.py" results off=stable.off.exe,trace.off.exe on=stable.on.exe,trace.on.exe --cpu 6
```

The counter patches check their insertion sites. The counting binaries
verify every record, integer and string. For assembly compare the addresses
of `proxy_read`, `proxy_write`, `batch_read` and `batch_write` in the link map
with the disassembly. The [integration tests](../../tests/test_proxy_limit.cpp)
exercise admission, injected failures, exact limits, nested objects,
aliases, explicit relayout, rollback, reload, cached mappings, idle
trimming and stale writes.

For the [unchanged API controls](results/stable_controls.csv) build the
three drivers `varlen.cpp`, `extent.cpp` and `interleaved.cpp` against
`d65a54cdb` and `68968f243` with the same flags. Define
`FIT_BENCH_MODE=2` for both interleaved builds. Run `compare.py` with
`--cpu 6 --pairs 12 --ms 25` for each pair. Positive changes are slower.
