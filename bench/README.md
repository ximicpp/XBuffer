# Benchmarks

| Directory | What it is for |
| --- | --- |
| `cppcon2024/` | One character against six libraries, for now only with `v3/native`: [PERFORMANCE.md](../docs/PERFORMANCE.md#a-character) |
| `slg/` | A strategy game server against five formats: [PERFORMANCE.md](../docs/PERFORMANCE.md#a-strategy-game-server) |
| `forward/` | A server that passes whole messages on over TCP, against 2.x and `v3/native` |
| `core/` | The library against 2.x, operation by operation, with the limits for every change ([CONTRIBUTING.md](../CONTRIBUTING.md#speed)) |

Compression is never inside a timed region.

## core

```sh
git worktree add ../xbuffer-2x afee66e2                       # the 2.x that limits.toml names
bench/core/compare.py ../xbuffer-2x time 'flat.*'             # --cxx g++ for one compiler, --cores 3 for three cells at a time
bench/core/compare.py ../xbuffer-2x time --marked             # messages exchanged with players, against XBUFFER_SCRUB=1
bench/core/compare.py ../xbuffer-2x count                     # instructions, with valgrind
bench/core/cost.py ../xbuffer-2x memory bytes code shared     # what it costs besides time
bench/core/server.py ../xbuffer-2x verify score memory        # the strategy game server, against 2.x and other libraries
bench/core/forward.py ../xbuffer-2x ../xbuffer-core verify time memory   # a server that passes whole messages on over TCP
```

`characters.cpp` has whole messages, `small.cpp` small ones, lookups and single changes, `operations.cpp` the
operations of the containers one by one, `crowd.cpp` a server with more characters than its caches hold, `changes.cpp`
transactions and deltas. All are compiled twice, with `subject_new.hpp` and `subject_2x.hpp`, so that both libraries run the same
source: `m[unit.name]` is the field itself with 2.x. A container has 12 bytes there and 8 here, so a record that needs a
`reserved` field to be without padding has it for one of the two only: `ONLY_2X` and `ONLY_NEW` in `frame.hpp`. `new` is what
`limits.toml` holds against 2.x; the script ends with an error when a cell is over its limit. It needs Python 3.11.

- `time` runs 9 pairs of processes per cell, one of each library right after the other. Of a process the fastest of its 25
  measurements counts, of a cell the median of the ratios of its pairs. Machines in the cloud are up to 1.5 times faster or
  slower for seconds: that mostly meets both of a pair, while the medians of the two libraries can come from different times.
  Two runs of a cell differ by 0.02 at most as a rule. Each pair has its data at another place: a bare `memmove` of 2 KB
  takes 22 ns, but 30 where its last bytes cross the border of a page. Where the quartiles of the ratios are more than 10%
  of the median apart it runs up to 18 more pairs. Use as many cores as the machine has to itself, less one.
- Functions and loops start at multiples of 64 bytes in both programs: otherwise the time of a short loop depends on the
  place that the linker finds for it. A cell over its limit is measured two more times, with two other alignments, and the
  middle one of the three counts; if the cell stays unsteady, only when all three are over. These cells come last in the
  table.
- Each run of a cell is one call of a function that is not inlined, as in a server that handles an event. When the runs were
  inlined into the loop that measures them, GCC prepared a part of the work before the loop, or did not, depending on the other
  cells of the program. That made small changes up to 3 ns faster than one call is.
- `count` switches `rep movsb` off, which callgrind would count as one instruction per byte.
- The cells `one.*` make one change at a time, in 2.x with an `edit()` around each. For them glibc keeps the heap it has: a
  program that has nothing else on its heap otherwise measures the page faults of returning its end to the system.
- `cost.py memory` runs `memory.cpp`: 60,000 objects that all grow for the first time, and 40,000 with 50 random changes each,
  in a process that holds nothing else, with glibc and with jemalloc. `code` compiles files with one and with six message
  types: the difference is what one more type adds. `shared` runs two cells in a shared library and in a program.
- `server.py` builds and runs `slg`, that of 2.x too, and fetches zpp::bits and cista into `--deps`. `score` wants a win in all of
  the 15 cells but `UL.recv`, a ratio below 0.95 to the faster of zpp::bits and unchecked cista, and at most 1.05 of 2.x, in seven
  of them 1.15 to 1.25. That is built with `XBUFFER_SCRUB=1`, as a server that sends players its buffers needs it, except for the
  cells A and B, whose messages stay between servers. One batch can be off by a half, so the medians of nine count; that takes
  three minutes. macOS cannot pin a process to a core: use `--cores 1 --cxx clang++` there. Players get marked messages as they
  lie in their buffer; the format `xbuffer_packed` packs them. `memory` runs the whole server as one process, which may take 1.10
  of the most frugal library. `--core TREE`, a checkout of `v3/native`, adds that version to all of it, without a limit.
- `forward.py` builds and runs `forward`: three processes on three cores, of which the middle one is measured. It gets units of
  300 bytes, players of 9 KB and regions of 86 KB over 8 connections, passes them on, reads the field that says where they go, or
  makes a few changes first. `cpu` is the processor time per message, the sockets included; the clock around the calls of the
  library splits the rest into `receive`, `change` and `image`, which is `borrow()`. "In place" reads each message into the
  memory of its object with `prepare()` and sends up to 32 of them from there at once; otherwise the server reads as much as
  there is, `load()` copies, and what goes out is copied together. A full server holds 100,000 units, 20,000 players or 1,000
  regions, and each message is for another one. It needs Linux and a third checkout, that of `v3/native`.
- `rich.hop` receives, changes and sends images of characters that have come through eight servers, `*.new_fill_send` starts
  with a buffer that does not know how large it gets.

## cppcon2024

```sh
bench/cppcon2024/run.sh OUT               # about 10 minutes; QUICK=1 only checks that everything works
```

It needs git, python3 and docker: it builds an image with GCC 16.2 and the rivals (`Dockerfile`) and runs pinned to core `CPU`. On
macOS, or with `NATIVE=1`, it builds the same versions of the rivals from source instead, with cmake and `clang++`. It runs `RUNS`
processes and writes the medians to `OUT/rich.md`, for `RichCharacter`, the realistic character (`complexity_bench.cpp`), and
`OUT/flat.md`, for `Character`, the flat one of the CppCon 2024 talk (`cppcon2024_bench.cpp`). The published tables are in
`results/`, with the machine and the compiler.

**The program and the published tables are those of `v3/native`.** Its part for XBuffer has not been ported to the interface of
this branch yet, so run it there.

The rules, the same for every library:

- **Send** is live state to bytes that another process can use, **receive** is bytes to state that the receiver can read
  and change. Filling the state is not timed. The state of XBuffer is its message, so it sends by copying the bytes. Encoders and
  decoders of plain objects (zpp::bits, MessagePack, FlatBuffers, Cap'n Proto) work on `std` containers. cista encodes from its
  own containers and receives by copying the message, which it then uses in place. Protocol Buffers keeps its messages as the
  state. Everyone writes into one buffer and receives from it into another.
- "Trusted" uses no check where a library lets one leave it out; "checked" runs its check: `XLink::untrusted` of XBuffer with the
  compact form that it takes, the Verifier of FlatBuffers, cista's checked mode. zpp::bits, MessagePack, Cap'n Proto and Protocol
  Buffers always check.
- "Reused" keeps buffers and objects between messages, "new" makes them for every message. `varied` uses 16 shapes, so
  that a decoder cannot keep all its containers.
- The characters of the row `XBuffer` were changed once and back before they are sent, as state is that a server keeps. Those of
  `XBuffer (as filled)` were filled and never changed, those of `XBuffer (compact)` are sent with `pack()`.
- The read and write loop changes scalars, adds and removes equipment, path points and attributes, and inserts and erases
  a map item. Random values are drawn before the clock starts. Item keys never repeat, because a branch predictor learns
  repeated ones. What is removed is freed: Protocol Buffers uses `DeleteSubrange`.
- Every map is a sorted vector, except that of Protocol Buffers. "Tuned" rows store short attribute lists inside the
  record and add in bulk, in every library that can.
- Every decoded state is compared with the one that was sent before anything is timed.

## slg

[`core/server.py`](core/server.py) does everything for the published table. By hand:

```sh
cmake -S bench/slg -B build/slg -DCMAKE_BUILD_TYPE=Release && cmake --build build/slg
build/slg/slg_bench --mode verify --scale S                      # every format ends in the same state
build/slg/slg_bench --mode bench --scale M --out raw.jsonl       # one line per stage and cycle
build/slg/slg_bench --mode proc --formats xbuffer --out proc.jsonl       # the memory of the process
```

CMake uses the formats that it finds and names them; `-DZPP_BITS_INCLUDE=`, `-DCISTA_INCLUDE=` and `-DCEREAL_INCLUDE=` say where
they are. `XBUFFER_ROOT` measures another checkout.

A key is `<case>.<stage>`, timed over all messages of a cycle. The game's own logic is not timed. At scale M there are 10,000
units, 1,500 clients and 4 ticks per cycle:

| Case | What happens |
| --- | --- |
| `A`, `B` | Between servers: a battle is sent and its result comes back; a player moves on to the next server |
| `S`, `SD` | Saving a player to storage and loading it; saving only what changed |
| `L`, `LD` | A client logs in; then gets the changes of its own player |
| `EB` | Clients move their view over the map and get everything in it |
| `UP`, `UC`, `US` | Clients stand still and get what changed in their view: peace, combat, stress |
| `UL` | Clients send orders to the server |

`send` encodes, `recv` receives with the format's checks and reads, `apply` puts a change into the client's view. A `W` before the
dot is one client with a warm cache. Every format keeps its buffers and objects between messages. `cista_unchecked` and
`flatbuffers_noverify` leave their checks out: these are the ones that count, because the links between servers and from a server
to its clients are trusted.

The game is written once for all formats. The memory that the containers lie in comes first and containers are reached through it,
`in[player.items][key] += 1`. For XBuffer that is the buffer; where containers stand for themselves, `slg::direct` returns them.
