# Benchmarks

| Directory | What it is for |
| --- | --- |
| `cppcon2024/` | One game character against six libraries: the numbers of the README and of [PERFORMANCE.md](../docs/PERFORMANCE.md) section 1 |
| `slg/` | A strategy game server against five formats: the scorecard of [PERFORMANCE.md](../docs/PERFORMANCE.md) section 3 |
| `reloc/` | Container operations against `std` containers, one by one |
| `formal/` | The life of one snapshot: load, query, mutate, emit, reload, destroy |
| `ir/` | Small programs for paths that the others do not reach; instruction counts only |
| `perf/` | `ANCHOR` and `ledger.json` of the instruction-count gate |

The gate ([PERF_GATE.md](../docs/PERF_GATE.md)) runs `slg`, `formal`, `reloc` and `ir` on every change of the library.
Compression is never inside a timed region.

## cppcon2024

```sh
bench/cppcon2024/run_complexity.sh OUT    # RichCharacter, the realistic character
bench/cppcon2024/run.sh OUT               # Character, the flat one of the CppCon 2024 talk
```

Both need git, docker and python3. They build an image with GCC 16.2 and the rivals (`Dockerfile`), run `RUNS` processes
pinned to core `CPU`, and write the medians to `OUT/summary.md`; `QUICK=1` only checks that everything works. The
published tables are in `results/2026-11-26-realistic/`.

The rules, the same for every library:

- **Send** is live state to bytes that another process can use, **receive** is bytes to state that the receiver can read
  and change. Encoders and decoders of plain objects (zpp::bits, MessagePack, FlatBuffers, Cap'n Proto) work on `std`
  containers. cista copies the message into its own buffer and deserializes in place. Protocol Buffers keeps its messages
  as the state.
- "Trusted" uses no check where a library lets one leave it out; "checked" runs its check: the full check of XBuffer, the
  Verifier of FlatBuffers, cista's checked mode. zpp::bits, MessagePack, Cap'n Proto and Protocol Buffers always check.
- "Reused" keeps buffers and objects between messages, "new" makes them for every message. `varied` uses 16 shapes, so
  that a decoder cannot keep all its containers.
- The read and write loop changes scalars, adds and removes equipment, path points and attributes, and inserts and erases
  a map item. Random values are drawn before the clock starts. Item keys never repeat, because a branch predictor learns
  repeated ones. What is removed is freed: Protocol Buffers uses `DeleteSubrange`.
- Every map is a sorted vector, except that of Protocol Buffers. "Tuned" rows store short attribute lists inside the
  record and add in bulk, in every library that can.
- Every decoded state is compared with the one that was sent before anything is timed.

`cppcon2024_bench.cpp` has rows that are not judged as well: `sr_reuse_after_rw` sends the buffer after the read and write
loop has run on it, with its spare capacity and freed blocks.

## slg

```sh
cmake -S bench/slg -B build/slg -DCMAKE_BUILD_TYPE=Release -DSLG_WITH_XBUFFER=ON -DCEREAL_INCLUDE=<cereal>/include
cmake --build build/slg --target slg_bench
build/slg/slg_bench --mode verify --scale S                                  # every format ends in the same state
SLG_REUSE=1 SLG_CASES=demo build/slg/slg_bench --mode bench --scale M --cycles 41 --out raw.jsonl
python3 bench/slg/tools/analyze.py raw.jsonl
```

`tools/perf_gate/repro_scorecard.sh` does all of it for the scorecard, with pinned rivals. CMake uses the formats it finds
and names those it leaves out. `XBUFFER_ROOT` measures another checkout.

A key is `<case>.<stage>`, timed over all messages of a cycle. The game's own logic is not timed, except in the default
set without `SLG_CASES`, which the gate uses. The cases of `SLG_CASES=demo`, at scale M with 10,000 units, 1,500 clients
and 4 ticks per cycle:

| Case | What happens |
| --- | --- |
| `A`, `B` | Between servers: a battle is sent and its result comes back; a player moves on to the next server |
| `S`, `SD` | Saving a player to storage and loading it; saving only what changed |
| `L`, `LD` | A client logs in; then gets the changes of its own player |
| `EB` | Clients drag their view over the map and get everything in it |
| `UP`, `UC`, `US` | Clients stand still and get what changed in their view: peace, combat, stress |
| `UL` | Clients send orders to the server |
| `N*`, `NB`, `LK`, `LN`, `SN` | The same as `U*`, `EB`, `L`, `LD` and `SD` with XBuffer's own deltas (`save_delta_into`) |
| `D*` | The same as `U*` with one encoding shared by all clients (`xbuffer_shared_delta.hpp`), against the same scheme written with zpp::bits |

`send` encodes, `recv` receives with the format's checks and reads, `apply` puts a change into the client's view, `diff`
and `pub` make a delta. A `W` before the dot is one client with a warm cache, a `Z` is zstd of what was sent, a `T` in `D*`
the receive without the full check. The formats `xbuffer_trusted`, `cista_unchecked` and `flatbuffers_noverify` leave the
checks out and are the ones judged, because the links between servers and from server to client are trusted.

| Variable | Effect |
| --- | --- |
| `SLG_REUSE=1` | Every format keeps its buffers and objects between messages |
| `SLG_NATIVE_OFF=1`, `SLG_NB_OFF=1`, `SLG_UL_OFF=1` | Without XBuffer's deltas, without `NB`, without `UL`. Rows of XBuffer that are compared with a rival come from a process without XBuffer's deltas |
| `SLG_D3=1`, `=2` | Only the `D*` cases, or those and `N*` |
| `SLG_XPORT=1` | Adds a copy to and from a transport buffer (`tools/perf_gate/xport_columns.py`) |
| `SLG_XBUFFER_CAP_MIB=16` | Smaller address space per buffer, for valgrind |

`--mode proc --formats <one>` reports the memory of the process, `--mode mem` in a build with `-DSLG_MEMCOUNT=ON` the live
bytes per player and client. Do not time either.

## reloc

```sh
cmake -S bench/reloc -B build/reloc -DCMAKE_BUILD_TYPE=Release && cmake --build build/reloc
build/reloc/reloc_bench --mode verify
build/reloc/reloc_bench --rounds 201 --out raw.jsonl && python3 bench/reloc/tools/analyze.py raw.jsonl
```

Needs GCC 16 or the P2996 Clang. Both sides run in one process and take turns, set up their data outside the clock, and
must end with the same contents. `analyze.py` gives the geometric mean of the ratios per round and an upper bound (95%,
Bonferroni); the goal is a bound of at most 1.05. Rows with `.ord` use records declared with
`XBUFFER_ORDINARY_RECORDS`, rows with `.plain` the same records without it, and rows with `.reused` the same keys in every
round, which flatters `std::flat_map`.

## formal and ir

The gate builds and runs both. `formal/model/reference.py` generates the snapshot; the driver checks every stage against
its digests. A program in `ir/` takes `--list`, `--check` (compares results, no counting) and `--row <row> N`, and shares
`ir/rows.hpp`.
