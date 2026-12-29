# The data in memory is the message: approaches compared

An exploration from first principles, independent of 2.x (`main`) and of the rewrite (`rewrite/core`): which ways are there to
keep an object in memory such that its bytes can be sent as they are, and which one is best for servers that change objects in
place and pass them on? This directory has the prototypes and the programs that compare them. Nothing here is part of the
library.

## The decision

**Keep the approach of the rewrite**: one contiguous image, plain C++ records with their containers in them, offsets relative
to the container itself, plain references inside `edit()`. **Change one thing**: a map whose values have containers in them
inserts and erases without moving the entries behind (`native/indexed_map.hpp`).

- The records of today's `XMap` lie in the order of their keys. Every insertion and removal moves half of them, and each
  container in a moved record needs a new offset. That is 57% of the instructions of an in-place edit of the rich character.
- With an index of 4-byte places beside the entries, that work is gone, the syntax stays as it is, and an increment (the bytes
  that a delta has to carry) after exchanging one of 100 items is a fifth.
- A map in the order of its keys, as in every packed message, needs no index. So the packed form does not change, and neither
  does its check. In the library the index can lie behind the entries in the same block, and the free word in front of a block
  with room can say that it is there. Both states are valid at any time, so a small map can go on moving its entries: with 20
  of them that is faster.
- **Corrected by `principles/`:** the index needs a copy of the keys beside it. With places alone a search takes twice as long
  as today when the character is not in a cache. And with data that is not in a cache, 20 entries are already too many to move.
- `stable` keeps the keys in an array of their own. It is the faster one of the two, but its iterators cannot give a reference
  to an entry (`for (auto& [key, item] : map)` does not compile), its increments are longer, and the packed form would change.

## The candidates

| | How a record names its content | What a change moves | What the program writes |
| --- | --- | --- | --- |
| 2.x, rewrite | distance from the container to its block | what grows gets a new block | `hero.name = "Ada"` |
| `offsets` | offset from the start of the message | same | `m.set(hero.name, "Ada")` |
| `slots` | number of a slot in a directory, as in a database page | same | same |
| `packed` | same; the message is always compact | everything behind the change | same, and no reference survives a change |
| `stable`, `indexed` | as the rewrite | same, but maps do not move records | as the rewrite |
| tables | first and count in a table for each type | a whole table | not prototyped, only its bytes |

## Results

x86-64 in the cloud (4 cores, shared), one pass, for comparison only. Time divided by that of 2.x at `afee66e2`; the rewrite
is that of pull request 616 at `5262be1`. The rich character has 11 to 19 KB, `hop` is receive, change and send on, `rw` a
change in place. Instructions are those of GCC.

| GCC 13 / Clang 18 | rewrite | stable | indexed | offsets | slots | packed |
| --- | --- | --- | --- | --- | --- | --- |
| rich.hop | 0.97 / 0.91 | 0.79 / 0.76 | **0.77 / 0.78** | 0.82 / 0.63 | 0.76 / 0.73 | 3.03 / 3.52 |
| rich.rw | 0.66 / 0.81 | 0.30 / 0.42 | **0.43 / 0.48** | 0.36 / 0.42 | 0.45 / 0.56 | 6.68 / 9.47 |
| rich.send_recv | 1.12 / 0.95 | 0.90 / 0.88 | 0.92 / 0.93 | 0.80 / 0.78 | 0.91 / 0.92 | 0.78 / 0.90 |
| rich.fill | 0.97 / 0.86 | 0.95 / 0.90 | 1.07 / 0.90 | 0.90 / 0.93 | 1.60 / 1.60 | 18.0 / 22.2 |
| rich.pack | 0.88 / 0.75 | 0.89 / 0.77 | 0.86 / 0.76 | 0.78 / 0.80 | 0.50 / 0.53 | 0.50 / 0.46 |
| rich.recv_full | 0.78 / 0.65 | 0.74 / 0.65 | 0.75 / 0.63 | 0.99 / 0.94 | 1.70 / 2.07 | 1.86 / 2.09 |
| instructions of rich.hop (2.x 7,952) | 7,810 | 5,576 | 5,658 | 4,737 | 5,239 | |
| instructions of rich.rw (2.x 4,034) | 3,804 | 1,884 | 1,753 | 1,622 | 1,931 | |

Two runs of the same cell differ by up to 0.15 on this machine (`rich.send_recv` of the rewrite: 0.78 to 1.32); the
instructions do not. The three programs with the library's layout execute the same 3,270 instructions for `rich.send_recv`, so
their differences there are noise.

| Bytes of the packed rich character | raw | after zstd-3 |
| --- | --- | --- |
| 2.x | 16,350 | 11,273 |
| rewrite | 16,342 | 11,309 |
| offsets | 14,846 | 11,310 |
| slots | 16,370 | 12,275 |
| tables (computed) | 13,644 | 10,817 |

One item for another in a map of N items with a text and a list each:

| N | ns: sorted / stable / indexed | ns of a search | bytes of the increment |
| --- | --- | --- | --- |
| 20 | 76 / 67 / 96 | 3.7 / 4.6 / 8.1 | 288 / 122 / 124 |
| 48 | 111 / 76 / 109 | 4.3 / 5.5 / 10.6 | 593 / 227 / 170 |
| 100 | 180 / 82 / 133 | 5.1 / 6.5 / 12.1 | 1,219 / 443 / 239 |
| 400 | 563 / 119 / 199 | 6.6 / 8.6 / 17.3 | 4,627 / 1,662 / 656 |
| 2,000 | 3,038 / 232 / 456 | 10.0 / 11.4 / 24.4 | 21,585 / 8,464 / 2,945 |

## Why not the others

- **Offsets and handles.** The fastest layout: 16% fewer instructions than `indexed` for a hop, 9% fewer raw bytes, no
  thread-local scope. But every access to a container goes through the message, a record alone cannot be read, and after
  compression the bytes are the same. Most of what it wins over the rewrite comes from not changing offsets in moved records,
  and `indexed` has that, too. It is the way back if native syntax were ever given up. **[`offsets/`](offsets/README.md) builds
  it**: a design, a prototype that is tested, a demo with servers and a player, and the comparison with the finished rewrite.
- **Slots.** Packing and joining need no types and take half the time, but filling in takes 1.6 times as long as in 2.x, the
  full check 1.7 to 2 times, and the directory adds 9% after compression.
- **Always packed.** Every change of a size moves what lies behind it: the time of a hop is 3 to 3.5 times that of 2.x, that
  of an edit in place 7 to 9 times.
- **Tables.** 4% fewer bytes after compression, but a list that grows moves a table, and the records are no longer C++
  objects.
- **Version stamps for many receivers** (`increments/stamps.hpp`). One copy instead of one per receiver, and lost frames do no
  harm. But the frames are 2 to 5 times as long as those of a delta. With stamps for every 8 bytes there is no gain in time
  even with 64 receivers; with one for every 64 bytes there is, from 4 receivers on for images of 3 and 13 KB and from 16 on
  for one of 65 KB, with the longest frames. A delta with one baseline for all receivers of the same rate stays the better way.

`principles/` explains these results from what the processor does, and tries aligned messages, addresses and faster moving.

## Limits of this comparison

- The prototypes with handles have no scope, no limits, no protection against misuse and no error returns. That flatters them
  in the cells with one change per edit (`one.*`, `small.*`).
- `indexed` and `stable` are made of two or three containers of the library. In the library it would be one block.
- Not measured on Apple M4, nor on phones.

A finding on the way: GCC 13 at `-O3` turns a loop over 20-byte records (a number, a number, a 12-byte string head) into
vector code that is 10 times slower than what it makes at `-O2`: 2,900 ns against 265 for 1,024 records. 2.x and the rewrite
both have such records; Clang has no such case.

## Running it

BASE is a checkout of 2.x at `afee66e2`, NEW one of the rewrite with its library.

    explore/compare.py BASE NEW 'rich.*' --runs 13 [--cxx clang++]     times
    explore/cost.py BASE NEW                                           code and compile time of one more type
    explore/principles/hop.py time BASE NEW                            where the time of a hop goes

`handles/test.cpp` and `native/test.cpp` compare random operations with std containers; the first lines of each program say
how to build it.
