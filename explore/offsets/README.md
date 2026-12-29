# Handles with offsets: the starting point

The prototype from which the version of XBuffer with offsets is built. The design is [docs/DESIGN.md](../../docs/DESIGN.md);
this directory goes when the library has taken over what is good in it. The names here (`off::Text`, `m[...]` of an
`off::Message`) are not those of the library.

It is the prototype of 2026-12-29 (`37d19fcf`, branch `claude/project-thread-fn6p7b`) with four changes, which the design
relies on:

| Change | Where | Effect |
| --- | --- | --- |
| The state bits of a handle: `00` means "has room". Rotated by three bits, `at` is a place in units of 8 bytes, and one comparison finds both blocks without room and blocks in another piece of memory | `types.hpp`, `Space::room_near()` | 1,000 pushes: 637 to 565 ns, as fast as with no check at all |
| Two windows, the first piece of memory and the last one, before the list of pieces is asked | `Space::at()` | a new message, filled and sent: 1.37 to 0.97 of 2.x (GCC), 1.14 to 0.82 (Clang) |
| The slow way of a push does not come back into the fast one | `ListOf::push_slow()` | a loop keeps size and place in registers |
| The values of a map lie in the order of the keys, and the places are not used, until a key comes or goes out of order | `Room::free`, `Entries::Iterator` | walks in order: 1.8 to 1.4 of 2.x |

Never tried: MSVC, ARM, big-endian machines.

## What is different, and why

| | XBuffer | here |
| --- | --- | --- |
| A container is | 12 bytes that find their content by the distance from themselves | 8 bytes: offset from the start of the message, size |
| A record that moves | every distance in it is written anew | its bytes are copied, nothing else |
| Outside of a message | a mistake that the library refuses | a record can be sorted, extracted, kept on the stack and put somewhere else |
| Changes happen | in `edit()`, a scope, so that a container finds its buffer | anywhere, because the program says which message it means |
| A container finds its buffer | through the scope | it does not: the wrong message is a new mistake |
| A read of a message from anyone | all bounds are checked first | the header is checked, and each access checks itself |

**A handle** (`types.hpp`): `at` and `size`, 4 bytes each. Blocks start at multiples of 8, so three bits of `at` are free. They
say whether the block has room to grow, and then its capacity stands in front of it, or whether a text of up to 7 characters is
in the handle itself. Handles can be moved and not copied: two handles of one block would be two owners.

**A map** is one block: the keys in ascending order, then the values in the same order. While it can grow, values with
containers or of more than 32 bytes stay where they are, and once a key comes or goes out of order their places stand between
keys and values. A search reads only keys, and a new key moves keys and places. `pack()` puts the values in order and leaves the places out.

**Growing** (`space.hpp`): the memory of a message is one piece. When it is full, the message goes on in another piece, which
continues the offsets. So no reference ends because something else grows. `bytes()` puts the pieces one behind the other, for
which no handle changes, and lays the content out again when a quarter of it is dead. All references end there.

**Checking** (`walk.hpp`): `load<From::anyone>` walks through the message once and accepts it only if every block lies exactly
where `pack()` would have put it. So no block can overlap another one or be named twice, and nothing has to be checked later.

**The wrong message.** `other[hero.name]` compiles. In a release build it ends the program if the offset is beyond the memory of
`other`, and gives wrong content if not. With `OFF_DEBUG=1` (always on with AddressSanitizer) the program knows the memory of
all messages and the blocks of each, and ends at that line. With AddressSanitizer a reference that is used after `bytes()` is
found as well.

## Run it

```sh
cd explore/offsets
g++ -std=c++20 -O2 test.cpp -o /tmp/test && /tmp/test
g++ -std=c++20 -O1 -g -fsanitize=address,undefined test.cpp -o /tmp/test && /tmp/test 1 300

g++ -std=c++20 -O3 -DNDEBUG demo/offsets.cpp -o /tmp/demo && /tmp/demo
g++ -std=c++20 -O3 -DNDEBUG -I../../include demo/native.cpp -o /tmp/demo && /tmp/demo     # the same with XBuffer

python3 compare.py BASE time             # BASE: a checkout of 2.x, afee66e2; --cxx clang++, count, CELL ...
python3 cost.py BASE                     # memory, code size, compile time

csharp/run.sh /tmp/csharp                # C# next to the C# version of the library; needs .NET 11
python3 python/trial.py /tmp/csharp/lib/liboffsets_native.so
```

**The demo** is three processes connected by sockets. A character goes 20,000 times back and forth between two servers. Each
receives it into the memory in which it stays, changes it and sends this memory on. Then a player gets the compact form and
sends four orders: a good one, a damaged one, one that is cut off, and one for the character of somebody else. At the end the
player's copy is compared with the same game played in containers of the standard library.

**The test** makes random changes in a message and in containers of the standard library and compares all content, also after
every way to send and receive it; breaks each rule of the check alone; turns every bit of a message; and makes the mistakes
above on purpose. 64 seeds with GCC and Clang, with AddressSanitizer, UndefinedBehaviorSanitizer and, once, valgrind. Fifteen
defects put into the prototype on purpose were all found.

## Results

x86-64 in the cloud (4 cores, shared), for comparison only, 2026-12-29. Time divided by that of 2.x (`afee66e2`), GCC 13 / Clang 18;
the library is `rewrite/core` at `b7d94798`. The cells are those of `bench/core`; two runs of one differ by up to 0.05, and more
for single operations.

| | library | first version | now |
| --- | --- | --- | --- |
| rich character (16 KB): receive, change, send on (`rich.hop`) | 0.83 / 0.79 | 0.65 / 0.61 | 0.65 / 0.62 |
| receive and send (`rich.send_recv`) | 0.94 / 0.97 | 0.82 / 0.81 | 0.82 / 0.81 |
| compact form (`rich.pack`) | 0.81 / 0.69 | 0.73 / 0.62 | 0.72 / 0.59 |
| receive checked and read everything (`rich.recv_full`) | 0.77 / 0.65 | 0.65 / 0.61 | 0.66 / 0.60 |
| new, fill, send (`rich.new_fill_send`) | 0.92 / 0.74 | 1.01 / 1.00 | 1.03 / 1.03 |
| change values and texts in place, and back (`rich.rw`) | 0.43 / 0.45 | 0.48 / 0.44 | 0.40 / 0.39 |
| small character (3 KB): new, fill, send | 0.96 / 0.80 | 1.37 / 1.14 | 0.97 / 0.82 |
| only the filling (`flat.fill`) | 0.99 / 0.79 | 1.24 / 1.11 | **1.44 / 1.21** |
| the same without `reserve()` (`flat.fill_grow`) | 0.80 / 0.62 | 1.34 / 1.12 | **1.58 / 1.21** |
| change in place, and back (`flat.rw`) | 0.98 / 0.90 | 1.05 / 1.12 | **1.23 / 1.14** |
| append four numbers to a list (`vector.append`) | 1.06 / 1.07 | 1.45 / 0.99 | **1.39** / 1.03 |
| clear a list and push 1,000 numbers (`vector.refill`) | 1.03 / 1.03 | 1.23 / 1.23 | **1.16 / 1.18** |
| a text of up to 7 characters (`string.assign_short`) | 0.83 / 0.63 | 1.16 / 1.08 | **1.16 / 1.21** |
| find a number in a map of 1,024 (`keys.find_1024`) | 0.16 / 0.79 | 0.23 / 1.85 | 0.23 / **1.86** |
| find in a map of 1,000 records | 0.18 / 0.66 | 0.24 / 1.73 | 0.24 / **1.69** |
| walk through 1,000 records in order | 1.00 / 1.00 | 1.81 / 1.75 | **1.38 / 1.58** |
| the same after changes out of order | 1.44 / 1.33 | 1.81 / 1.76 | **1.62 / 1.70** |
| walk through 10,000 records in order | 1.00 / 1.00 | 1.19 / 1.16 | 1.06 / 1.04 |
| add and remove a record in a map of 1,000 | 0.13 / 0.12 | 0.15 / 0.11 | 0.14 / 0.11 |

Bold: over the limits of `bench/core/limits.toml`. `flat.fill` executes 7% fewer instructions than in the first version and takes
longer; the reason is not found.

| | 2.x | library | first version |
| --- | --- | --- | --- |
| packed rich character, bytes | 16,350 | 16,342 | 14,790 |
| the same after zstd -3 | | 11,310 | 11,325 |
| memory of a small object after 50 changes, bytes | 4,713 | 2,804 | 2,641 |
| memory of a small character that has grown, bytes | 4,367 | 4,190 | 4,919 |
| code of one more message type, KB (GCC -O2) | 39.3 | 9.9 | 19.6 |
| compile time of it, seconds | 1.65 | 0.45 | 0.77 |

**C#** (`csharp/`, .NET 11.0.1, the same machine): views that change the memory of a message in place, against the C# version of
the library with the same content. ns, the best of 25 rounds; two runs differ by up to 5%, those with 1,000 units by more when
the memory of the message is new.

| | 20 units: library | offsets | 1,000 units: library | offsets |
| --- | --- | --- | --- | --- |
| receive, read all | 83 | 64 | 3,460 | 2,910 |
| receive with the full check, read all | 112 | 89 | 4,830 | 3,960 |
| receive, change one number, send | 27 | 21 | 1,180 | 920 |
| receive, rename every tenth, send | 55 | 40 | 1,680 | **1,820 to 2,790** |
| fill, send | 459 | 305 | 20,200 | 14,500 to 25,100 |
| compact form | 63 to 77 | 60 | 2,720 | 2,310 |
| remove a unit, add one with a long name | 21 | 10 | | |
| add a number to a list | 1.0 | **1.2** | | |
| find a key in a map of 1,000 | 33 to 38 | 29 | | |

- A call of a C++ function costs 1.3 to 1.6 ns, and 1.0 to 1.3 with `SuppressGCTransition`. Setting a text by a call is as fast
  as doing it in C#.
- Properties that return `ref int` are as fast as those with `get` and `set`, and `units[3].hp = 7` compiles.
- "Rename every tenth" is slower with 1,000 units because the memory of a received message has no room to spare: the new names
  go to a second piece, and sending copies everything together.

**Python** (`python/trial.py`, 3.13, the same calls with `ctypes`), 1,000 units, ns for each: take a unit and read a number 550, its
name 1,080, change a number 710, set its name 1,050; an entry of a dictionary 26. NumPy sees the list as an array with
named fields: 11 for the sum or a change of one number, most of it for making the array once.

What the first version showed:

- **Why a round is faster.** Most of it is fewer bytes to copy, and not records that move. Built up step by step, 48 items,
  best of 9 runs, ns (GCC; Clang differs by up to 11):

  | | library | offsets |
  | --- | --- | --- |
  | receive and send on, nothing changed | 435 | 342 |
  | numbers and two texts | + 13 | + 37 |
  | one more point of a path | + 32 | + 10 |
  | an item more, with its texts and lists | + 31 | + 16 |
  | an item less | + 46 | + 34 |

  A message in memory has 16,413 instead of 18,108 bytes, because a handle has 8 bytes and a container of the library 12. The
  message that arrives, the memory in which it stays and the one that is sent are 49 or 54 KB together, and the first cache of
  this machine has 48 KB. So 9% fewer bytes save 21% here. With 6 items (11 KB) the same step takes 238 and 218 ns, 8%
  for 5% fewer bytes. A processor with a larger first cache should show less of this at 16 KB; not measured.
- The changes themselves are about 25 ns cheaper with 48 items and 59 ns with 6, for the containers that grow or lose something.
  The library's lists of free blocks are not the reason: with
  them taken out the round executes 6% fewer instructions and takes as long as before.
- In the demo the socket has emptied the caches, and the difference is 10% and 3%.
- The search with Clang executes as many instructions as that of the library (0.75 against 0.70 of 2.x). The same loop with other
  registers took 14 or 29 ns on this machine, so that cell says little.
- The code is larger because most of it is generated for every type. The library has tables of types for that, which could be
  done here as well.
- The 2,200 lines have no deltas, transactions, fixed messages, evolution, handshake or big-endian machines.
- One idea works for the library as it is: a block that lies alone in the last piece of memory grows with `realloc()`, which for
  a long list moves pages and copies nothing.

## Files

`types.hpp` handles, records and their fields. `space.hpp` memory and blocks. `containers.hpp` what `m[field]` gives. `walk.hpp`
pack, check, free, copy. `message.hpp` `Message` and `View`. `csharp/`, `python/` views in
these languages, by hand for one type.
