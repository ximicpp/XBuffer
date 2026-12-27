# Why the designs are as fast as they are

The programs of `explore/` say which design is faster. The ones here say why: what one step costs the processor, how many
such steps an operation takes, and how much memory it touches. They also try three ideas that came out of it, as patches for
the library of the rewrite. Measured on a cloud machine (Xeon at 2.3 GHz nominal, 48 KB and 2 MB of cache for each core,
pages of 4 KB), for comparison only. Not measured on Apple M4.

## The three rules

**1. A record that moves costs what has to be written again.** This depends only on what a reference counts from.

| A reference holds | A record moves inside its message | The message moves, or arrives somewhere | One step costs |
| --- | --- | --- | --- |
| an address | nothing | every reference in the message | 0 |
| the distance from itself | every reference in the record | nothing | 2 cycles |
| the distance from the start of the message | nothing | nothing | 0 to 1 cycle, but someone has to know the start |
| the number of a slot | one entry of the directory | nothing | a second load: 5 cycles in the first cache, 11 in the second, 150 and more behind it |

There is no row with nothing in the middle columns and nothing in the last one. The third row is the best one, and its price
is the way to the start: a handle that the program carries along (no native syntax), or a rule for where messages may lie.

**2. Behind the second cache, instructions hardly count. Lines do, and even more which of them wait for each other.** Finding
an item takes 149 to 197 instructions in every design, and 25 to 80 ns.

**3. What is left is copying.** Receiving and sending copy the whole message, whatever its design.

## What one step costs

`references.cpp`, cycles for one step in a chain (GCC / Clang):

| | first cache | second cache |
| --- | --- | --- |
| address | 4.9 / 4.7 | 17.4 / 17.3 |
| distance from itself, 64 bits | 6.8 / 6.6 | 19.3 / 19.4 |
| offset, base in a register | 5.9 / 4.8 | 19.4 / 18.3 |
| offset, base from the own address | 5.9 / 4.8 | 18.3 / 17.4 |
| offset, base from the thread | 6.0 / 5.7 | 18.4 / 18.4 |
| slot in a directory | 10.9 / 9.8 | 28.1 / 29.3 |

When the references lie side by side, as in a list of records, all but the last take about one cycle: the processor overlaps
them. So a dereference is not where the designs differ.

`moving.cpp`, one record of 64 bytes with three containers taken out of a list and put back, GCC, ns:

| records | bytes are enough | each reference changes | the same, eight fields at once | records stay, index | records stay, index and keys |
| --- | --- | --- | --- | --- | --- |
| 8 | 6 | 15 | 12 | 12 | 13 |
| 20 | 19 | 36 | 30 | 20 | 25 |
| 100 | 40 | 144 | 98 | 33 | 36 |
| 400 | 115 | 541 | 364 | 76 | 87 |
| 20, in one of 20,000 lists | 83 | 128 | 93 | 15 | |

`memory.cpp`, ns:

| | |
| --- | --- |
| copy 16 KB: in the first cache, in the second, behind it | 84, 324, 2,000 |
| first touch of a page of 4 KB | 630 to 690 |
| 1 MB grows to 2 MB: copy, copy into new memory, new page tables (`mremap`) | 22,000 to 36,000, 240,000 to 270,000, 640 |
| a branch that goes the wrong way | 7 |
| 8 bytes read right after they were written as 4 and 4 | 6, against 0.3 |
| compare 16 KB with the copy sent last | 135 |
| let the processor report the pages that were written: one page, four pages | 3,100, 9,000 |
| 16 KB through a local socket: one piece, 8 pieces, 128 pieces | 940, 1,040, 2,940 |

So for messages of this size: growing by a new block and one copy is right, comparing beats page protection by 20 times, and
a message in many pieces costs more in the system call than putting it together.

## Where the time of a hop goes

`hop.py time BASE NEW`: receive, change, send, for a rich character of 17 KB, GCC, ns. Each line is what this step adds.

| | 2.x | rewrite | indexed | stable | aligned |
| --- | --- | --- | --- | --- | --- |
| copy in, open and close the scope | 192 | 203 | 200 | 185 | 205 |
| numbers, two texts, a point of the path | 10 | 19 | 21 | 22 | 24 |
| a new item | 106 | 88 | 55 | 44 | 36 |
| the old item goes | 126 | 110 | 58 | 44 | 63 |
| copy out | 176 | 152 | 166 | 171 | 151 |
| all | 610 | 572 | 500 | 466 | 479 |
| instructions | 7,971 | 7,915 | 5,743 | 5,613 | 5,898 |

The bytes alone, in and out without any library, take 335 to 365 ns. No design can win more than the rest, and
most of the rest is one item for another. `indexed` and `stable` do not move records; `aligned` moves them as bytes.

## A server that holds many

2,048 characters, 35 MB, one of them at random. ns with GCC / Clang, and the cache lines an operation touches:

| | 2.x | rewrite | indexed | stable | aligned | coloured |
| --- | --- | --- | --- | --- | --- | --- |
| change two numbers | 6 / 6 | 5 / 6 | 5 / 6 | 5 / 6 | 11 / 13 | 7 / 7 |
| find an item, change it | 39 / 45 | 26 / 28 | 58 / 65 | 27 / 32 | 79 / 76 | 36 / 40 |
| lines | 8 | 9 | 10 | 8 | 8 | 8 |
| one item for another | 396 / 423 | 515 / 503 | 296 / 312 | 222 / 222 | 420 / 435 | 431 / 451 |
| lines | 43 | 37 | 21 | 17 | 39 | 39 |
| walk over the items | 175 / 165 | 179 / 168 | 195 / 194 | 193 / 198 | 173 / 166 | 184 / 180 |

- **An index alone makes a search slower.** Every step of the search reads a place and then the record that it names: two
  loads that wait for each other, and records in no order. `stable` searches in the keys alone, which lie side by side in 3
  lines.
- **`rewrite` is 1.2 to 1.3 times as slow as 2.x at exchanging an item here**, with fewer instructions and fewer lines,
  although it is faster when everything is in the cache. All of it comes from moving records: with a key behind all others
  the two take the same time (238 and 233 ns). 2.x copies the records in one go and changes the references afterwards; the
  rewrite handles one record after the other. Probably the longer loop fills the window in which the processor can wait for
  several lines at once. That part is a guess; there are no hardware counters on this machine.
- **`aligned` finds an item with the same instructions and lines as the rewrite in three times the time.** See below.

## Three ideas, as patches for the rewrite

**`patches/aligned.patch`: native syntax and offsets from the start.** Every message starts at a multiple of 1 MB. A
container finds the start of its message by clearing the low bits of its own address, as V8 can find the base of its heap. A
record then moves as bytes. `rich.hop` 0.79 / 0.78 of 2.x (rewrite 0.93 / 0.91), `rich.rw` 0.60 / 0.59 (rewrite 0.91 / 0.84).
Six programs of `tests/public` pass. **Not adopted**, because of what the alignment does to everything else:

- All messages begin at the same place of a page, so the same few sets of the caches and of the page table cache serve all of
  them. `patches/coloured.patch` is the proof: it shifts the start by one of 32 steps, and most of the loss is gone, with the
  same instructions but for the shift.
- Memory: an object of 144 bytes takes 4.2 KB and 2 KB of page tables, against 1.1 KB (`many.cpp`), and changing a number in
  one of 4,000 takes 15 ns against 3.5, 9 with the shift.
- A message can only be read where it lies if it was received to such an address, and none can be larger than the region.

**Addresses, set on arrival.** A rich character has 359 references that lead to a block. Giving each one a new value takes
400 ns (GCC) to 500 (Clang), nearly a whole hop. It saves 2 cycles in each step, so it pays after some 750 steps that wait
for each other, and no server takes so many between two hops. Buffer managers of databases do this, because their pages stay
in memory for long.

**`patches/slide.patch`: change the references of moved records four fields at once.** No new format: inside one block of
memory the high half of a distance cannot change, so the low half is a field like the others. `rich.hop` 0.91 / 0.87,
`rich.rw` 0.80 / 0.78, one item for another among many 0.93 / 1.00 of the rewrite. Three programs of `tests/public` pass.
Worth having for vectors and small maps, which go on moving their records.

## What follows for the decision

The approach stays: one block, native records, distances from the container itself. So does the change of the map, with a
correction. **The index needs a copy of the keys beside it.** With places alone, a search among many characters takes twice
as long as today; with the keys it takes about the same time, and exchanging an item takes less than half. `stable` has this
layout but no whole entries; the map for the library keeps whole entries and has both, which no prototype has measured yet.

## Running it

BASE is a checkout of 2.x at `afee66e2`, NEW one of the rewrite at `f999ccd`.

    hop.py time|count BASE NEW [--cells 'server.*'] [--cxx clang++]
    g++ -std=c++20 -O3 -falign-loops=64 moving.cpp        and references.cpp, memory.cpp
    g++ -std=c++20 -O3 -falign-loops=64 -I../../bench/core -INEW/include -DBENCH_SUBJECT='"subject_new.hpp"' many.cpp
