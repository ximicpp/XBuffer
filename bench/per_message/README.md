# Per-message cost: instruction counts, bytes and times

What one message costs on each link of the game model ([`bench/slg`](../slg/README.md), demo cases),
for a Protocol Buffers pipeline, for XBuffer and for the other formats the model has adapters for,
and what one operation of the character benchmark
([`bench/cppcon2024/complexity_bench.cpp`](../cppcon2024/README.md)) costs for its eight libraries.

Three quantities, from two machines:

- **Instructions per message on x86-64**, counted by callgrind in a cloud container. Shared cloud
  hosts do not give stable times, so no wall-clock number is reported for x86-64.
- **Bytes per message**, raw and after zstd level 3 on each message.
- **Wall-clock time per message on Apple M4**, on a quiet desktop.

The scripts here build and run everything; [`results/2026-12-10`](results/2026-12-10/README.md) is
one complete run with its tables in `summary.md`.

## What is counted

A **stage** is one timed region of `bench/slg` (`timed()` in `bench/slg/bench/runner.hpp`): a
sender's write, a receiver's read or check, or applying a message to the receiver's state. In the
demo cases a stage holds only data reads and writes, encode and decode, send and receive; game logic
between them runs untimed.

A **link** is a message kind with every stage it passes through, for example a migration hop: the
old node writes the player (`B.out_encode`), the new node receives it (`B.in_decode`) and installs
it (`B.install`). A link's cost per message is the sum of its stages over the collected calls
divided by the number of collected messages. `tables.py` holds the stage keys of every link.

For the counts, `slg_bench` is built with `-DSLG_IR_COUNT=1 -DSLG_IR_PER_STAGE=1` and run under
`valgrind --tool=callgrind --collect-atstart=no`. Collection is on only inside a stage, and each
collected call writes one dump named by its stage key (`SLG_IR_DUMP=1`), so one run of a format
gives every stage of that format. `agg_slg_ir.py` adds the dumps up per key. The performance gate
(`docs/PERF_GATE.md`) builds with `-DSLG_IR_COUNT=1` alone and is not affected: without
`SLG_IR_PER_STAGE` the preprocessed source is the same as before this directory existed.

Settings of the published run (all are environment variables of `run_x86.sh`):

- Scale M (10,000 units on the map, 1,000 marches, 1,500 clients with a viewport, four 1-second
  ticks per cycle, 512 battles and 256 migrations per cycle), seed 20261021, `SLG_REUSE=1`
  (both ends reuse their buffers and objects), `SLG_CASES=demo`.
- 6 cycles, the last 2 counted; the first 4 warm the buffers up.
- Every 7th call of each stage is collected (`SLG_IR_STRIDE=7`), counted per stage key from the
  start of the run. The run is deterministic, so every format collects the same messages.
- One process per format. The record-level rows of every format, XBuffer included, come from
  processes with `SLG_NATIVE_OFF=1`; XBuffer's byte-level delta stages (`LN.*`, `NP.*`, `NC.*`)
  come from a second XBuffer process with them on (`<format>.native.json`), as in the formal runs
  of `bench/slg`.
- `xbuffer_trusted` is the row for servers that trust each other, storage and the downlink (the
  receiver admits a peer's buffer after the header checks) with the bounds check on the client
  uplink; `xbuffer` checks every message in full. `flatbuffers_noverify` and `cista_unchecked` are
  the trusting variants of those two libraries.

**Copies and `rep movsb`.** callgrind counts one instruction per byte that `rep movsb` or
`rep stosb` moves, and glibc uses them for large copies. A format whose messages are copied whole
would be charged per byte, a format that encodes field by field per field. The main runs therefore
set `GLIBC_TUNABLES` so that glibc copies with its vector loops (the same setting as the performance
gate), and the step `slg-ir-default-glibc` repeats the Protocol Buffers and XBuffer runs with
glibc's own thresholds. Both are in the results; the gains of whole-entity links are smaller under
the default setting.

**The character benchmark.** `complexity_bench.cpp` built with `-DCC_IR_COUNT=1` and run with
`CC_IR=256` executes every measured operation 64 times to warm up and then 256 times with
collection on; `agg_character_ir.py` divides the dump of each operation by 256.

Instruction counts are not times. They leave out cache misses and the cost of memory traffic, which
is why the same links are also timed on Apple M4; the two do not give the same ratios (see the
results).

## Running it on x86-64

```sh
bench/per_message/run_x86.sh <out-dir>            # every step; about an hour on 4 cores
bench/per_message/run_x86.sh <out-dir> build slg-ir tables
```

Needs git, python3 and docker (network for the first build). It builds the image of
`bench/cppcon2024` (GCC 16.2, Debian's Protocol Buffers 3.21.12, FlatBuffers 23.5.26, Cap'n Proto
1.1.0, msgpack-cxx 7.0.0, zstd 1.5.7) plus valgrind, fetches zpp_bits v4.7.6, cista v0.16 and cereal
v1.3.2 at pinned commits, and builds with `-std=c++26 -freflection -O3 -DNDEBUG`. The header of the
script lists the steps and variables. Output:

| path under `<out-dir>` | content |
|---|---|
| `x86-64/slg-ir/<scale>/<format>[.native].json` | `ir`: instructions per stage key summed over the collected calls; `regions`: collected calls; `bytes`: the bench's byte and count rows of the counted cycles |
| `x86-64/slg-ir/<scale>-default-glibc/` | the same with glibc's own copy thresholds |
| `x86-64/slg-bytes/<scale>/<format>.jsonl` | byte and count rows per cycle, raw and zstd-3 (`slg_bench` with `SLG_WITH_COMPRESSION`; the time rows of that run are dropped) |
| `x86-64/character-ir/seed<n>[_default_glibc].json` | instructions per operation, by workload and library |
| `x86-64/toolchain.txt` | compiler, valgrind, package versions, commits |
| `summary.md` | the tables (`tables.py`) |
| `work/` | binaries, the other libraries, run directories; not a result |

With the same binaries the game model's counts repeat exactly for every format but Protocol Buffers
(up to 0.6% per stage); the character benchmark varies by up to 0.4% per cell on its 12 KB
workloads and up to 3% on a few cells of the 3 KB ones. A build from changed benchmark sources can
move a format's counts by a few percent, so small ratios between formats are ties (see the results).

## Running it on Apple silicon

```sh
brew install protobuf capnp flatbuffers msgpack-cxx zstd pkgconf
bench/per_message/build_m4.sh <out-dir>           # Apple clang, -std=c++23 -O3 -DNDEBUG
bench/per_message/run_m4.sh <out-dir>             # character benchmark, then the game model; about 40 minutes
```

`run_m4.sh` starts a process only when the 1-minute load average is at most 2 and logs what it
waited for. The character benchmark runs in 9 processes and `summarize_complexity.py` takes the
median per value. The game model runs 5 batches; a batch is one process per format (21 cycles each,
the first dropped), the order of the formats rotated per batch, plus one XBuffer process with the
byte-level delta stages on. `stage_medians.py` takes, per stage, the median over the 20 cycles of a
process and then the median over the 5 batches. A link's time per message is the sum of its stages
per cycle divided by the messages per cycle.

Homebrew ships newer versions of the other libraries than Debian does, so the two machines do not
compare the same Protocol Buffers; `toolchain.txt` records what a run used. The step `gameserver`
of `run_m4.sh` runs [`demo/gameserver`](../../demo/gameserver/README.md) end to end at two loads
(build it as that README says and pass its binary directory as `GS_BIN`).

## Files

| file | purpose |
|---|---|
| `run_x86.sh`, `Dockerfile` | build and run the x86-64 counts and bytes |
| `agg_slg_ir.py`, `agg_character_ir.py` | callgrind dumps to JSON |
| `build_m4.sh`, `run_m4.sh`, `stage_medians.py` | build and run the Apple silicon timings |
| `tables.py` | `summary.md` from a results directory |
| `results/<date>/` | a published run: `x86-64/`, `apple-m4/`, `summary.md`, and a README with the environment |
