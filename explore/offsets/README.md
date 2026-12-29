# Handles with offsets: a prototype

What a message could look like if the native way of writing containers is given up. In XBuffer a string, a list or a map is an
object that finds its own content (`hero.name = "Ada"`). Here it is a **handle**, 8 bytes that say where the content lies from
the start of the message, and everything that is not a number goes through the message: `m[hero.name] = "Ada"`.

This is an experiment. The library (`include/xbuffer`) does not use it, and its messages have another format. Nothing here has
been tried with MSVC, on ARM or on a big-endian machine.

```cpp
struct Item {
    std::int32_t count;
    off::Text name;
    off::List<float> affixes;
};
struct Hero {
    std::uint32_t level;
    off::Text name;
    off::Map<std::uint32_t, Item> bag;
};
OFF_RECORD(Item, count, name, affixes)
OFF_RECORD(Hero, level, name, bag)

off::Message<Hero> m;
m->level += 1;                               // numbers as in any struct
m[m->name] = "Ada";                          // the rest through the message
Item& potion = m[m->bag][7];
m[potion.name] = "Potion";
for (auto [id, item] : m[m->bag]) { item.count += 1; }

send(m.bytes());                             // the memory itself, for our own servers
m.pack(out);                                 // the compact form, for players and storage

m.load<off::From::our_servers>(message);     // a copy, and it can be changed at once
m.load<off::From::anyone>(message);          // accepts exactly what pack() writes
auto order = off::View<Order>::open<off::From::anyone>(packet);   // reads in place, every access stays in the packet
```

## What is different, and why

| | XBuffer | here |
| --- | --- | --- |
| A container is | 12 bytes that find their content by the distance from themselves | 8 bytes: offset from the start of the message, size |
| A record that moves | every distance in it is written anew | its bytes are copied, nothing else |
| Outside of a message | a mistake that the library refuses | a record can be sorted, extracted, kept on the stack and put somewhere else |
| Changes happen | in `edit()`, a scope, so that a container finds its buffer | anywhere, because the program says which message it means |
| A container finds its buffer | through the scope | it does not: the wrong message is a new mistake |
| A read of a message from anyone | all bounds are checked first | the header is checked, and each access checks itself |

**A handle** (`types.hpp`): `at` and `size`, 4 bytes each. Blocks start at multiples of 8, so two bits of `at` are free. One says
that the block has room to grow, and then its capacity stands in front of it. The other says that the text, up to 7 characters,
is in the handle itself. Handles can be moved and not copied: two handles of one block would be two owners.

**A map** is one block: the keys in ascending order, then the values in the same order. While it can grow, values with
containers or of more than 32 bytes stay where they are, and their places stand between keys and values. A search reads only
keys, and a new key moves keys and places. `pack()` puts the values in order and leaves the places out.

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
for single operations. `edit()` costs 2 to 3 ns more than no scope at all, which is most of the difference in single changes.

| | library | offsets |
| --- | --- | --- |
| rich character (16 KB): receive, change, send on (`rich.hop`) | 0.82 / 0.81 | **0.63 / 0.67** |
| receive and send (`rich.send_recv`) | 0.96 / 0.92 | 0.89 / 0.77 |
| compact form (`rich.pack`) | 0.79 / 0.73 | 0.69 / 0.63 |
| receive checked and read everything (`rich.recv_full`) | 0.79 / 0.65 | 0.68 / 0.62 |
| new, fill, send (`rich.new_fill_send`) | 0.87 / 0.73 | 0.99 / 1.04 |
| change values and texts in place, and back (`rich.rw`) | 0.48 / 0.47 | **0.59 / 0.50** |
| small character (3 KB): receive and send | 0.99 / 0.91 | 1.02 / 0.95 |
| small character: new, fill, send | 1.02 / 0.86 | **1.27 / 1.16** |
| the same without `reserve()` (`flat.fill_grow`), only the filling | 0.81 / 0.66 | **1.29 / 1.26** |
| small character: change in place, and back (`flat.rw`) | 0.97 / 0.90 | **1.06 / 1.08** |
| 2,048 characters held: exchange an item of one | 0.55 / 0.51 | **0.39 / 0.37** |
| walk through a map of 1,000 records with a text | 1.54 / 1.01 | **1.98 / 1.40** |
| the same with 10,000 records | 1.50 / 1.54 | 1.22 / 1.18 |
| find in a map of 1,000 | 0.18 / 0.69 | 0.26 / 1.56 |
| a list of 100,000 that grows one by one | 0.35 / 0.51 | 0.14 / 0.22 |
| the demo, a turn of a server, ns | 508 / 508 | 457 / 495 |

| | 2.x | library | offsets |
| --- | --- | --- | --- |
| packed rich character, bytes | 16,350 | 16,342 | 14,790 |
| the same after zstd -3 | | 11,310 | 11,325 |
| memory of a small object after 50 changes, bytes | 4,713 | 2,804 | 2,641 |
| memory of a small character that has grown, bytes | 4,367 | 4,190 | 4,919 |
| code of one more message type, KB (GCC -O2) | 39.3 | 9.9 | **19.6** |
| compile time of it, seconds | 1.65 | 0.45 | 0.77 |
| lines of code | | 6,997 | 2,100 |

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
  Changes that only write are dearer: `rich.rw` and `flat.rw` above. The library's lists of free blocks are not the reason: with
  them taken out the round executes 6% fewer instructions and takes as long as before.
- In the demo the socket has emptied the caches, and the difference is 10% and 3%.
- Walks are slower because the place of every value has to be looked up while the map can grow. A packed map has no places.
- The search with Clang executes as many instructions as that of the library (0.75 against 0.70 of 2.x). The same loop with other
  registers took 14 or 29 ns on this machine, so that cell says little.
- The code is larger because most of it is generated for every type. The library has tables of types for that, which could be
  done here as well.
- The 2,100 lines have no deltas, transactions, fixed messages, evolution, handshake, big-endian machines or C#.
- One idea works for the library as it is: a block that lies alone in the last piece of memory grows with `realloc()`, which for
  a long list moves pages and copies nothing.

## Files

`types.hpp` handles, records and their fields. `space.hpp` memory and blocks. `containers.hpp` what `m[field]` gives. `walk.hpp`
pack, check, free, copy. `message.hpp` `Message` and `View`.
