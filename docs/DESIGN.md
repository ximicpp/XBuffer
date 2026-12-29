# XBuffer with offsets: the design

This branch, `v3/handle`, builds a second version of XBuffer. It is for programs whose rules are written in C#, on top of
a C++ core, and for servers that spend most of their time on passing whole messages on. In it a string, a list or a map is a
**handle**: where its content starts, counted from the beginning of the message, and how long it is. The version on
`v3/native` stays as it is; the two are developed side by side and their messages are different.

The core, [FORMAT.md](FORMAT.md) and [FINGERPRINT.md](FINGERPRINT.md) are those of this version. Until its part of the
[plan](#13-the-plan) has replaced it, everything else in this branch, some tests, the demo and the other documents, is still
what `v3/native` has, and is not built. The prototype that this design was tried with, and all measurements behind it, are
in the history of this branch, `explore/offsets` in 5de0b1cb.

## 1. What it has to do

1. **C# changes the memory of a message as directly as C++ does.** `world.units[3].hp -= 5` is one instruction in the message,
   and what C# reads is what C++ has written a moment before. C# has the same rules as C++ and no scope to open.
2. **A message passes through a server with as few copied bytes as possible**: received into the memory in which it stays,
   changed there, sent from there.
3. Python can do the same with the same memory, for tools, tests and data analysis. It costs C++ and C# nothing: no byte of the
   format, no field of the control block and no instruction of a read exists for Python.
4. The same type declarations as on `v3/native`, so that a program can move from one version to the other by changing how it
   uses a message and not how it describes one.

The limits are those of the owner ([bench/core/limits.toml](../bench/core/limits.toml), against 2.x). A cell above its limit is
optimized first; what stays above is asked with the reason and the cost. Nobody else raises a limit.

**Not in this version**: reading messages of `v3/native` or 2.x, two processes that change the same memory, hosts with the
highest byte first, C# older than .NET 11, `XHashMap`, Unity. The format does not stand in the way of any of them.

## 2. What a program looks like

The declarations do not change:

```cpp
struct Unit {
    std::uint32_t id;
    std::int32_t hp = 100;
    XString name;
};
struct World {
    std::uint64_t tick;
    XVector<Unit> units;
    XMap<std::uint32_t, std::int32_t> stock;
    XSpare<16> spare;
};
XBUFFER_RECORD(Unit, id, hp, name)
XBUFFER_RECORD(World, tick, units, stock, spare)
XBUFFER_CLIENT_MESSAGE(World, "game.World")
```

**C++.** Numbers are plain fields. Everything else goes through the buffer, because only it knows where the memory is:

```cpp
XBuffer<World> world(256 << 10);

world->tick += 1;
Unit& unit = world[world->units].emplace_back();
unit.hp = 80;
world[unit.name] = "Archer";
world[world->stock][7] += 3;
for (Unit& u : world[world->units]) {
    u.hp += 1;
}

const XWire wire = world.borrow();            // the memory itself, for our own servers
world.pack(message);                          // the compact form, for players and storage
```

There is no `edit()` and no `read()`. `const XBuffer<World>&` gives constant content. A function that works on a record of any
message takes the message as `XSpace&`, the base class of every buffer: `void rename(XSpace& in, Unit& unit)`. One that only reads
takes an `XConstSpace` by value, to which buffers and views convert: `int count(XConstSpace in, const Unit& unit)`.

**C#** (.NET 11). The generator writes a view for each type:

```csharp
using var world = new XBuffer<World>(limit: 256 << 10);

World w = world.Root;
w.tick += 1;
Unit unit = w.units.Add();
unit.hp = 80;
unit.name.Set("Archer");
w.stock.GetOrAdd(7) += 3;
w.units[3].hp -= 5;                           // compiles: fields are references into the message
foreach (Unit u in w.units) u.hp += 1;

Send(world.Borrow());
```

**Python.** The same generator writes a module:

```python
world = messages.World()                      # an empty message; messages.World.attach(address) for one of the C++ side
world.root.tick += 1
unit = world.root.units.add()
unit.hp, unit.name = 80, "Archer"
world.root.units.numpy()["hp"] += 1           # all units at once, in the memory of the message
send(world.borrow())
```

**Both sides, one message.** The program in C++ owns it and passes its address; section [7](#7-c-and-c-one-message) has the
rules:

```cpp
XShared<World> world;                          // an XBuffer<World> in memory that is never given back to the system
extern "C" void* game_world() { return world.address(); }
extern "C" void game_tick() { (*world)->tick += 1; }
```

```csharp
using var world = XBuffer<World>.Attach(game_world());
```

## 3. The bytes

Little-endian. Offsets count from the first byte of the message. [FORMAT.md](FORMAT.md) defines every byte; this section has
what is new and why. Records, numbers, `bool`, `std::array`, `XSpare`, fixed messages, the hello and the frames of deltas are as
on `v3/native`, but for five special masks in a frame, which were for distances that change their sign.

**Header**, 32 bytes, with the fields of `v3/native`. The mark is `X` `O` and the version 1. The hash of the fingerprint
begins with the mark, so each version refuses the messages of the other one as `wrong_type`, also fixed messages and whole
frames, whose own marks are the same. `free` is always 0, and `dead` counts only what the sender knows of.

**Handle**, 8 bytes, alignment 4: `u32 at`, `u32 size`. It is the whole of an `XString`, `XVector` or `XMap` in a record. The
content lies in a block, which starts at a multiple of 8 and has a multiple of 8 bytes. That leaves the three lowest bits of
`at`:

| `at & 7` | Meaning |
| --- | --- |
| 0, `at` is 0 | empty, `size` is 0 |
| 0 | a block with room. In front of its content stands a `Room`: `u32 capacity`, `u32 free` |
| 1 | a block that is as long as its content, at `at - 1` |
| bit 1 set | a text of 1 to 7 bytes in the handle itself: byte 0 is `2 + 4 * length`, the text follows, and zeros behind it |
| anything else | not a handle |

A text is any bytes; no zero is behind it. A capacity counts elements. `free` is 0 except in maps.

"Has room" is 0 and not 1 for the sake of the push, by far the most frequent change: `rotate_right(at, 3)` gives a place in
units of 8 bytes, and an exact block, which has bit 0 set, becomes a number beyond every message. So one comparison with the
size of the memory finds both "no room" and "somewhere else". The 8 bytes in front of a message in memory hold a `Room` with
capacity 0, so that an empty list, at 0, needs no check of its own. Measured: a push costs the same as with no check at all.

**Map**: one block with the keys in ascending order and the values in an array of their own behind them.

| | Exact block | Block with room |
| --- | --- | --- |
| Values of up to 32 bytes without containers | keys, values | keys, values; both arrays have `capacity` places |
| Other values, which stay where they are | keys, values | keys, places (`u32`), values |

Each array starts at a multiple of 8. A *place* is the distance in bytes from the start of the values to the value of that key.
`free` says whether the places are in use:

- 0: they are not. The value of key i is value i. So it is as long as keys come in their order and only the last one goes.
- 1: they are, and every value below the highest one in use belongs to a key.
- `(slot + 1) * 2 + 1`: they are, and the value in this slot is not in use. Its first four bytes hold the number that `free` had
  before, which leads to the next one.

A search reads keys only. A key that comes or goes moves keys and places, never a value. The first key out of order writes the
places of all.

**The two forms**, as on `v3/native`. The *compact* form is what `pack()` writes: no `Room`, only exact blocks, every block
right behind the one before, in the order in which a walk through the content meets their handles: the root, then for each
handle its block and at once everything below that, field by field, element by element; for a map first all keys and what is
below them, then the values. All bytes that are not content are 0, except padding in records of messages that are not for
players. So a compact message has one form for each content, and **a check only has to follow the walk and compare each handle
with the place where the next block has to be**. Two handles with one block, a block outside, a gap, a loop: none of them can
pass. The *image* is the memory of a buffer as it is, with room, dead blocks and any order; receivers that trust the sender take
it.

**XOptional<T>** as on `v3/native`: the value, one byte, zeros. `pack()` writes the value of an absent one as zeros itself,
whatever the memory has there.

## 4. The memory of a message

`XSpace` is the part of a buffer that does not know the type of the root. It is also the **control block** that C# and Python
read, so its first fields are fixed, in this order (offsets for 64-bit hosts):

| Offset | Field | |
| --- | --- | --- |
| 0 | `first` | address of the first piece of memory, that is, of byte 0 of the message |
| 8 | `last` | address of the last piece, or null while there is only one |
| 16 | `first_bytes` | bytes of the first piece |
| 20 | `last_from`, `last_bytes` | the offset at which the last piece begins, and its bytes |
| 28 | `room_first`, `room_last` | `first_bytes / 8` and `last_bytes / 8`, or 0 while somebody [watches](#watching) |
| 36 | `stamp` | what a view compares, see [section 6](#6-c-sharp), or 0 while somebody watches |
| 40 | `current` | the number of the views that are valid. It counts on when the object is used for another message, and is never 0 |
| 44 | `enter` | 0, or the reason why the next one who wants to change something has to [come in](#coming-in) first |
| 48 | `version` | `u64`: the version of what the languages share, the size of the whole object, and whether AddressSanitizer is on |

A 32-bit host has the same fields, with 4 bytes for each address.

`XBuffer<T>` adds no member to `XSpace`, which `tests/api` checks, and the object has the same layout with every setting
of a build: `version` stands for all of it, for both sides change the ends, chains and limits behind the fields above as well.

**Pieces.** The first piece holds the message. When it is full, a new piece continues the offsets; no block is moved and no
reference ends. A new piece is as large as twice the message so far, as four times a message below 16 KB plus twice the block,
or as the block plus 1 KB, whichever is most. `borrow()` puts all pieces into one memory, for which no handle changes, and
leaves an eighth of room, at least 256 bytes; the next round of the same message then stays in one piece. If the last piece is
large enough for all, it becomes this memory, and the heap takes back what is too much of it: a new object then needs no third
memory for its first message. Not if it is the reserve of the program, which has to be free again.

A list of 64 KB or more that lies alone in the last piece grows with `realloc()`, which moves pages and copies nothing; without
it `small.grow_100k` takes 1.4 of 2.x, with it 0.1. A shorter one is copied, and its old piece stays until all references end.
Debug builds and `XChecks` copy always.

**From an offset to an address** in two steps before the list of the pieces between is asked:

```cpp
if (at < first_bytes) return first + (at & ~7);                 // the lowest three bits do not disturb the comparison
const u32 there = at - last_from;
if (there < last_bytes) return last + (there & ~7);             // a fifth more than the first window
return far(at);
```

A push turns `at` to the right by three bits and compares with `room_first`: one comparison says that the block has room, whose
bits are 0 then, and that it lies in the first piece.

The second window is there because a new message is filled exactly in its last piece. Without it a new small character took 1.37
of 2.x to fill and send, with it 0.97.

**Blocks.** A block comes from the chain of dead blocks of its size, or from the end. Chains: one for each size up to 256 bytes,
then one for each factor of 4, of which the first 8 blocks are looked at. Their heads live in the buffer object and the links in the dead blocks, neither is in
the format; a message that arrives has no chains, and its dead bytes come back with the next tidying. The last block goes back
to the end. A list or a map that is the last block grows where it is. In messages for players a dead block is filled with zeros,
so that no form contains old content. What lies behind the end can hold anything in every message: whoever takes it clears it,
and a block at the end that is given back is not cleared, only the end moves. What is below a record or a list is given back from
the last block to the first, so a program that fills it again gets the same block for the same field, and a delta has less to say.

**Tidying** lays the content out again without dead blocks. Blocks of 64 bytes or more that had room keep some: an eighth of
their content at least, half of it at most, from 4 KB on all of it.

| Call | Tidies when |
| --- | --- |
| `borrow()` | more than a quarter is dead, or an eighth that is at least 1 KB; or the message is over its limit and anything is dead |
| `next()` | more than three quarters are dead, because deltas do not want the bytes to move; or it is over its limit. Before a whole frame, the first one for example, as `borrow()` |
| `tidy()` | more than three quarters are dead, or as `borrow()` if the message is in pieces, which it joins. If there is nothing to do it is two comparisons |
| each of them, in the buffer of a receiver | never. Content that came from `apply()` stays as its sender has laid it out, dense or not, until another call brings new content. Tidying gives a new `base`, so a server that receives deltas and calls `borrow()` between them would need the whole message each time: `borrow()` tidies earlier than the `next()` of the sender |

`pack()` changes nothing, so a program that only packs has to call `tidy()` at the end of each round. Without it 17 KB of
content took 15.8 MB after a million changes, because dead blocks wait by size and are not merged; with it the bound is that of
`edit()` on `v3/native`. Debug builds say once when `pack()` writes less than a quarter of the message.

**Records that are dropped.** `unit = Unit{}` and a record that goes out of scope take their blocks with them, and nobody counts
these as dead. So the destructor of a handle that still has a block adds one to an atomic counter of the program; whoever
reaches a message from C++, `from()` included, puts the address of this counter into the control block, for the calls of C#. If
two shared libraries have a counter each and both change a message, it is counted from then on as if a record had been dropped
every time. That is noticed when a library comes in after a `borrow()` or `next()`, and in messages for players always.
`borrow()`, `next()` and `tidy()` walk through the content and count what is alive if the counter has changed and one of these
holds: the bytes in use, `end - dead`, are more than 1 KB above 5/4 of the last count; the message is over its
limit; it is for players. The last count is made when a message arrives or is tidied. Without the second condition one dropped
record made every message of the program count itself, and `rich.hop` took 2.2 times as long; with it nothing, and a message
with 552 bytes of content, whose record is dropped in every round, stays at 680 bytes instead of growing to 2.4 MB. Filling,
sorting, erasing and taking out make no false marks.

**Room for a round.** New memory for an arriving message is an eighth larger than the message, at least 256 bytes, so that small
changes stay in the first piece. Without it renaming a tenth of 1,000 units cost a second piece and a copy of all. Measured: no
time, and the memory of a received object is 0.90 of 2.x, of a small one 0.71, of a small character that has grown 1.03.

**Zeros.** In messages for players everything that is no longer content is zeroed at once, as
[API.md](API.md#messages-exchanged-with-players) says: dead blocks, removed elements, the tail of a shortened text and the value
that a map has given up. Room is zeroed when it is taken, up to 128 bytes with a few stores. A message with dropped records is tidied before its bytes go anywhere; if
there is no memory for that, it is not given out, also not by the next call.

In all other messages nobody clears new room, unlike on `v3/native`: it would cost 4 to 7% where messages are filled
(`rich.new_fill_send`, GCC, 1.11 instead of 1.04 of 2.x). **So what `borrow()` and the frames of deltas give for a type without
the mark for players can contain any bytes that the process had in this memory before.** They are for programs of your own. What
goes to anybody else goes through `pack()`, which writes nothing but the content and its padding, or has a type with the mark.
Debug builds fill new room with the pattern of dead blocks, so that images do not differ from run to run and Valgrind has
nothing to report.

**Who gives the memory.** The buffer carries a pointer to a table of three functions (take, grow, give back), set by the side
that made it. Whoever changes the message uses them, so the two sides can have different C++ runtimes. Behind them is
[memory.hpp](../include/xbuffer/memory.hpp) with its memory handler, unchanged: without memory a change ends the program, and
calls that can fail return `no_memory`. The 64 KB that each program has in reserve go to one piece as a whole.

### Rules for the code of this part

All of them were measured, and none is obvious from the source:

- Do not read a handle with one load of 8 bytes shortly after `size` was written with 4: the processor waits for the store, 12
  times as slow. The same for a `Room`.
- The slow way of a push must be a call that finishes the push. If it comes back into the fast way, the compiler keeps `size`
  and the address in memory instead of registers.
- Fields of the buffer have types that no field of a program has (the class `Own` and enums), or every write
  into the message makes the compiler read them again.
- What is rare goes into one function that is not inlined, and the usual way ends with a jump into it, so that it saves no
  registers. That function too ends with its `memset`: one that comes back costs six registers.
- What is not usual is one number in the buffer, `careful`: a transaction is open, somebody is told of blocks, the message is for
  players. The usual way asks once. Messages for players take it too and only clear what they give back.
- GCC makes `rep stos`, 10 ns, of a short `memset` in a branch that it takes for rare. Two overlapping stores of 16 bytes are 0.2.
- Two fields of 8 bytes that are read together must not stand side by side if one was written a moment before: GCC reads both
  with one load of 16.
- What lies between the first and the last piece takes 4 times as long to change, so a small message gets a second piece that is
  large for it.

## 5. C++

`buffer[field]` returns an *access*: two addresses, that of the space and that of the field. It is meant for one expression or
one loop. Accesses have the member functions that the containers have on `v3/native`, with the same names and the same
meaning ([API.md](API.md#containers)), also when an argument is an element or a part of the container itself: the old block is
given back after the last read. `buffer[text]` of a constant one is a `std::string_view`, `buffer[list]` a `std::span`, and
`buffer[map]` an `XMapView`. These results are `const`, or `constant[text] = "Ada"` would compile and change nothing.

| Instead of | |
| --- | --- |
| `buffer.edit(f)`, `buffer.read(f)` | nothing: write `buffer->...` and `buffer[...]` |
| what the end of `edit()` did | `borrow()` and `next()` do it; a program that only calls `pack()` calls `tidy()` at the end of a round |
| `over_limit` of `edit()` | `borrow()`, `pack()` and `next()` return it, after tidying, and the bytes are there all the same: whoever stores an object can store one that is over its limit |
| `to = from` for records with containers | `buffer.copy(to, source, from)`; the same buffer, another one or a view |
| `XString` with methods in a record | a handle, 8 bytes, that can only be moved |
| `text.c_str()` | `std::string(buffer[text])`: no zero stands behind a text |

- `XOptional<T>` with containers in `T` is changed through the buffer (`buffer[optional].emplace()`, `.reset()`), one without
  directly.
- `XStatus`, `XWire`, `XReceiver`, `XLink`, `XView`, `prepare()`, `commit()`, `load()`, `view()`, `pack_into()`, `reserve()`,
  `copy_from()`, `clear()`, `set_limit()`: as on `v3/native`. `prepare(reuse, bytes)` takes the memory of `reuse` into the
  `XIncoming`, so nobody sees a message that is half there. `XView<T>` has `operator->` and `operator[]` like a constant buffer.
  For an untrusted sender it checks what it checks there: every block inside the message, and all blocks together not larger
  than the message, so that a walk ends in a time that depends on its size.

### Records outside of a message

A record of a message can be sorted, swapped and moved within its message: its handles stay right, because offsets count from
the message. `extract()` of a record with containers returns an `XTaken<T>`, which holds the record and knows the message it
came from:

- `push_back()` and `insert()` of the same message move it in, those of another message copy its content and give the blocks
  back where they came from. So `bob[bob->units].push_back(alice[alice->units].extract(it))` is a trade between two players.
- If it is dropped, its blocks go back to its message.
- A call of rule 1 ends it like a reference. It remembers `current`: if that has changed, putting it into a list ends the
  program, and dropping it only counts one dropped record and does not touch its blocks, which can be in other hands by then.
- It must not live longer than its buffer, because its destructor looks at it.
- There is no `push_back(T&&)` for records with containers: `emplace_back()` makes one in its place.

### When references end

This is the whole rule, for C++, C# and Python:

1. All references into a message end with `borrow()`, `next()`, `tidy()`, `load()`, `commit()`, `prepare()`, `apply()`,
   `clear()`, `copy_from()`, `reserve()`, with moving and swapping it, for both buffers, with the beginning and the end of a
   transaction, and with the buffer.
2. A reference to an element ends when its own list gets or loses elements in front of it or has to grow; a reference to a value
   of a map with [values that stay](#3-the-bytes) when its own key goes or the map has to grow. The first key that goes from a map
   without room, as messages from elsewhere have them, also counts as growing: the map gets its places then.
3. Nothing else ends one. Memory of a message is not given back before a call of rule 1, so breaking rule 2 does not touch
   memory of somebody else. One exception: the list of 64 KB or more in [section 4](#4-the-memory-of-a-message).

### Coming in

Whoever wants to change something starts at the root: `buffer->`, `*buffer`, in C# `Root`. References do not outlive a call of
rule 1, so this is the one place where a change can be noticed before it happens. The way to a root that is not constant looks
at `enter`, one comparison, and if it is not 0 a function runs first:

| Reason | What it does |
| --- | --- |
| The buffer is empty | takes memory and starts from `T{}`. Until then `first` leads to a constant message `T{}` of the program, so that reading an empty buffer needs no check and no memory |
| Nobody has come in since `next()` or `apply()` | takes this note away. It is one atomic store of 0, so threads of C# that only read may all take `Root` |
| A transaction is open | saves the whole message, once, and takes the reason away. C++ writes numbers with plain stores that nobody sees; after this they may do so. `Root` of C# saves nothing here, because each access of a view is [seen](#watching) |

Measured, against the same without it: at most 0.2 ns, in `one.numbers_1k` and `small.edit_scalar`; nothing in whole messages.
Constant access does not look and stays free for any number of threads.

`enter` is read and written as a relaxed atomic.

**Two change numbers.** A buffer has two, both unique in the process, for two questions. They are given in
[ext/changes.hpp](../include/xbuffer/ext/changes.hpp), when a sender or a receiver of deltas asks for them; until then a buffer
has 0, and a program without deltas pays nothing:

| | Whose question | A new one comes from |
| --- | --- | --- |
| `change` | a sender: are these the bytes that I have sent? | `next()`, if somebody has come in since the last one; and everything in the next row, but see `copy_from()` below |
| `base` | a receiver: is this still the image that my frames change? | every call that writes the content or lays it out anew: `load()`, `commit()`, `clear()`, `copy_from()`, `apply()`, a tidying, a transaction that is committed. Not joining pieces, which changes no byte of the image |

- `change` means what the number of [`v3/native`](API.md#change-numbers) means, the same number, the same bytes, as long as
  the note "nobody has come in" is there. `copy_from()` copies the number and the note if there is one. Otherwise the copy gets
  a number of its own. It copies `base` and that the content is a receiver's whenever it copies the image as it is, so an
  `XDeltaReceiver` can be copied together with its buffer. Moving a buffer takes everything along.
- `next()` of an object that nobody has touched takes 20 ns and not the microsecond of comparing 6.5 KB. Taking a root that is
  not constant counts, whether something is written or not, so what only reads should do it through a constant buffer.
- Coming in is no reason for `apply()` to ask for the whole message, or a client in C# that reads between two frames would never
  get a delta. So **a program that writes into the buffer of a receiver makes a mistake that a release build does not notice**.
  Debug builds and `XChecks` compare a hash of the image and end the program.
- A transaction that is refused puts back both numbers and `enter`. One that is committed gives new ones; the note is there
  afterwards if it was there before and nobody has come in from C++.

### States

`busy` changes nothing. `load()` inspects the message first, so it reports a damaged one also in a buffer that is busy.

| State | Root to change, `buffer[...]` | Constant root, `view` | `borrow`, `next`, `tidy` | `pack` | `transact` | `load` `commit` `prepare` `apply` `copy_from` `clear` `reserve` | Moved, swapped | Destroyed |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Empty, or moved from | takes memory, `T{}` | `T{}` | sends `T{}` | writes `T{}` | takes memory first | works | works | works |
| With content | works | works | works | works | works | works | works | works |
| Inside its own `transact()` | works, see above | sees the content as it is now | `busy` | `busy` | `busy` | `busy` | ends the program | ends the program |
| Over its limit | works | works | works, says `over_limit` | works, says `over_limit` | commits if not larger than before | works | works | works |

In C# `busy` is an `XError` or, where a call returns none, an exception; and so is what ends the program in C++.

### Mistakes

`other[hero.name]` compiles, and so does moving a record by hand from one message into another. With `XBUFFER_DEBUG`, on in
debug builds, the program ends at that line:

- Every buffer has a *ledger*, which knows its memory and its blocks. Whoever names a field with `message[...]` goes by there: a
  field that lies in the memory of another buffer is a mistake, and so is a container whose block this message does not know.
- A record outside of every message, one that a program has moved to its stack, is known by its blocks: it can go back into its
  own message, and into no other.
- All calls of rule 1 move the memory, and look whether each container has a block of its own. What dies, a block or a whole
  memory, is filled with a pattern and kept for a while; when it is given back, blocks at the next call of rule 1, the pattern is
  looked at. So a write through a reference that had ended is reported, without AddressSanitizer. With it, the exact line is.
- An image from a trusted link in which a block, a flag or the order of the keys is wrong is `damaged`.

Up to 256 KB of blocks are kept between two calls of rule 1, and of each buffer the last two memories. Inside a transaction
nothing is kept, because the old bytes can be needed again. So the blocks of a message can lie elsewhere than in a release build;
the compact form is the same.

The ledger lies outside of the object, behind one pointer to a table of functions. Every build of the library calls it when it
takes or gives back a block and the pointer is not null, release builds too. So a debug build of the C++ program works on one
message with the released native library, which is what everybody has on their desk.

A release build ends the program when an offset lies outside of the message, and else gives wrong content.

**Code for each type.** Only what runs in a round is made for each type: reading, pushes, `pack()`, the check. Tidying,
`copy()`, giving back what is below an element, counting and debug checks go through the table of the type (`image::Type`, as on
`v3/native`). One more message type may add 16 KB of code (`limits.toml`), and 12 KB is the aim; the prototype, which had no
tables, needs 19.6 KB, `v3/native` 9.9 KB.

## 6. C sharp

C# does by itself what is a few instructions: find a view, read, write numbers, find a key, add to a list that has room. For
everything that takes or gives up memory it calls the core, one native library for all message types, through a C interface
([csharp/native/xbuffer_core.h](../csharp/native/xbuffer_core.h)), with tables of the types made at start. This is the division
of `v3/native`, and nearly all of its interface stays; `xc_begin`, `xc_end`, `quiet`, `untold` and `sendable` go. A plain
call costs 1.3 to 1.6 ns. Texts were no faster when C# set them itself, so they are a call. `SuppressGCTransition` saves 0.3 ns
and is not used: a call can take memory.

**A view** is `{control block, address, stamp}`, a `readonly struct`. Every access compares its stamp with that of the control
block, one load and one comparison. The slow way gets the place and the length of what is asked for:

```csharp
// At: if (c->stamp != v) Slow(c, p + offset, v, bytes); return p + offset;
public ref int hp => ref *(int*)XCtl.At(c, p, v, offset: 4, bytes: 4);
```

- **Fields are `ref`.** `units[3].hp = 7`, `hero.pos.x += 1` and `Interlocked` work; with get and set they are the error CS1612.
  The time is the same. A `bool` is an `XBool`, which converts by itself and is never anything but 0 or 1.
- A record is a plain C# struct behind a `ref` if it has no containers, no `XOptional` and no padding. Any other record, and
  every optional (`u.price.Value`, `.Set(5)`, `.Reset()`), is a view. So C# cannot write bytes that a message may not have.
- Lists of plain values: `ref T this[int]`, `Span`. Maps: `ref V this[K]` for a key that is there, else `KeyNotFoundException`;
  `ref V GetOrAdd(K)`; `Set`, `TryGetValue`, `Remove`.
- `Prepare()` and `Borrow()` also come as `Memory<byte>`, for `Socket.ReceiveAsync()` and `SendAsync()`, which take no `Span`.
  The buffer keeps one `MemoryManager` for them. It ends like a reference by rule 1, and throws when it is asked for its bytes
  afterwards.
- No garbage: views are values, and nothing is captured because no function is passed.

**What is noticed.** Every call of rule 1 changes the stamp, also if nothing had to move, so a *view* that is kept too long
throws every time and not only when the message has grown. `Root` costs one comparison. Control blocks are never given back to
the system, so a view of a disposed buffer throws too. Rule 2 is found for views with `XChecks.Enabled`, on in debug builds.

**A `ref` or a `Span` that was already taken is like a reference of C++: nothing looks at it again.** C# takes the left side of
an assignment before it works out the right one:

```csharp
units[0].hp -= Spawn(world);                  // wrong if Spawn() adds a unit: hp is written to the old place
int damage = Spawn(world);                    // right
units[0].hp -= damage;
```

This is the price of `ref`, and the guide says it next to the first example. `XChecks` finds it by the pattern in dead memory,
as in section 5.

Taking `Root` counts as coming in, because a `ref` can be written to. An object that C# only reads between two frames is
compared as a whole by `next()`; a receiver goes on taking [deltas](#coming-in).

### Watching

A transaction and `XChecks` have to see each access of a view. They set `stamp` to 0, which no view has, and `room_first` and
`room_last` to 0. Now every access of a view and every push goes its slow way, in C#, C++ and Python alike, and the slow way
does what is asked for and then the access. In all other times this costs nothing, because the comparisons are the same ones;
measured, also with place and length. What gives back or shortens a block, or writes a text into the block it has, looks at
`stamp` itself; none of it is in the way of a push or a read.

While a transaction is open, the slow way saves the lines of 64 bytes that the asked bytes lie in, each the first time and no
further than its piece of memory: the field, the whole element for a `ref T`, all elements for a `Span`. After that C# sees in a
map of these lines that it need not call: 3 ns for such an access, 10 ns and more for the first one. So **C# has
transactions without declaring anything**, which `v3/native` does not have:

```csharp
bool bought = player.Transact(p => {
    p.gold -= price;
    p.items.GetOrAdd(item) += 1;
    return p.gold >= 0;                       // false, or an exception: all is as before
});
```

`Transact(state, static (p, state) => ...)` captures nothing and makes no garbage. What is only read is saved as well. So search
first and open the transaction then: one that looks through 1,000 units copies them all. A call of C++ inside it that changes
something saves the whole message once; its changes are undone with those of C#.

## 7. C++ and C#: one message

`XShared<T>` is an `XBuffer<T>` whose object lies in memory that is never given back to the system; `address()` is that of its
control block. `XBuffer<T>.Attach(address)` compares `version` and the fingerprint and throws if they differ. The other way
round, `XBuffer<World>::from(control)` reaches in C++ a message that C# owns, or returns null.

There is no copy, no message between the two and nothing to synchronize: both use the same object, and no state is kept twice.
That is the difference to `v3/native`, where the two sides have to tell each other when a scope opens and ends.

- **One thread at a time**, C# and C++ together; if threads differ, a lock or anything else that orders them hands the message
  over. While nobody changes it, any number of threads on both sides read it, C# through `Root` as well, unless the buffer is
  empty. `borrow()`, `next()` and `tidy()` count as changes.
- **One side can call the other in the middle of a change**, also inside a transaction. Section 5 has the only rule: what C++
  does in that call ends views of C# exactly when it would end references of C++. After a call of rule 1 on the other side the
  old views throw.
- The side that made the message gives it back. When it does, views and the attached `XBuffer<T>` of the other side throw.
- `XChecks` in C# also sees what a release build of C++ adds or removes, and a debug build of C++ what the released native
  library does: watching and the ledger are in every build. The versions of both have to be the same, their compilers and
  settings not, except AddressSanitizer: both or none.
- A call from C# into C++ costs more than a field. One call does the work for many units.

## 8. Python

Python uses the C interface of section 6 as it is, with `ctypes`, and the native library of the C# package. The generator that
writes C# views writes a module with one class for each type.

- Views, stamps and the rules for references are those of C#. A view that has ended raises an exception.
- A view is a `ctypes.Structure` that lies on the bytes of the message, with the control block and its number beside it. So a
  field is read by `ctypes` itself, and Python only compares the two numbers.
- Records, lists and maps are views; numbers, enums, texts and what is in an optional are Python values. A dict or a list can be
  assigned to a view, and replaces its content. What comes from the same message is copied out first, since its memory moves.
- **NumPy** sees a list of records, or of numbers, as an array with named fields, without a copy: `units.numpy()["hp"] += 1`. It
  is optional. While such an array is alive, calls of rule 1 from Python raise `BufferError`, as `bytearray` does, and so do
  calls that add to this list, remove from it, or give up something that holds it. A list with containers cannot be sorted or
  copied by NumPy, which would copy handles: whole records are refused, fields are not.
- Measured: 0.45 µs to take a unit and read a number, 0.8 µs for a name; a dictionary of Python takes 0.03 µs. With NumPy a pass
  through 1,000 units takes 4 µs, a loop 440 µs. `pack()` of these units takes 12 µs and a checked `load()` 18 µs, `json` 480
  and 560 µs. So Python goes through arrays for much data and through views for the rest. An extension module in C would make
  views faster; it is not part of this version.
- **What it may not cost**: the part that adds Python changes no file that a C++ or C# program compiles, except the generator.

## 9. Messages that are passed on

What a server does with a message that it receives, changes a little and sends on:

| Step | Copies |
| --- | --- |
| `prepare()` gives the memory of the last message, with [room](#4-the-memory-of-a-message), and the network writes into it | the one of the network |
| `commit()` on a trusted link looks at the header and takes the memory; the content is an object now | none |
| Changes in place; what grows takes dead blocks or the room at the end | what changes |
| `borrow()` returns the same memory | none, unless the message grew out of its room |

- To decide where a message goes, `view<T>(bytes)` on a trusted link reads fields of the root without receiving it; then the
  same bytes go on.
- `rich.hop`, a character of 16 KB received, changed at a dozen places and sent on, takes 0.65 / 0.62 of 2.x (GCC / Clang),
  against 0.83 / 0.79 on `v3/native`. Most of that comes from 9% fewer bytes while three copies of the message just fit into
  the first cache.

### In a server

Little of that is left in a server. [bench/forward](../bench/forward) passes messages on over TCP, each changed at a few places,
the way this section describes. Against 2.x / against `v3/native`, GCC, x86-64 in the cloud, where a run can be off by a
tenth:

| | unit, 0.3 KB | player, 9 KB | region, 86 KB |
| --- | --- | --- | --- |
| Bytes on the wire | 0.97 / 0.97 | 0.99 / 0.90 | 1.01 / 0.97 |
| CPU: pass the bytes on | 1.05 / 1.03 | 0.93 / 0.93 | 1.04 / 0.99 |
| CPU: receive, change, send | 0.93 / 0.91 | 0.99 / 0.93 | 0.90 / 0.89 |
| CPU: the same, received with `prepare()` and sent from the memory of the message | 0.88 / 0.93 | 1.04 / 0.89 | 0.98 / 0.90 |
| CPU: the same in a server full of objects | 0.83 / 1.10 | 1.09 / 1.00 | 1.12 / 1.01 |
| Memory of an object that is held | 0.43 / 1.38 | 0.93 / 0.93 | 1.04 / 0.98 |

- The library has 2 to 16% of the CPU with players and regions, up to 43% where each message is for another object that lies in
  no cache, and 3 to 71% with units. The rest is the sockets, which cost what the bytes cost.
- An image has more bytes than `pack()` of the same message, 1.2 to 1.3 times as many for the players: lists and maps that grow
  where they are leave no dead block, so `borrow()` rarely lays the message out anew, and their room travels with it. When they
  still moved to grow, it was 1.15. A message that several servers pass on and few change is cheaper packed where it comes from.
- A small object takes more memory than on `v3/native`: the control block has 328 bytes, against 128 there.

The [game server](../demo/gameserver), which gets commands and sends deltas, two nodes with 20,000 commands per second:

| | to 2.x | to `v3/native` |
| --- | --- | --- |
| CPU of a node per command | 0.85 | 0.98 |
| of it the rules, the change and the delta | 0.60 | 0.95 |
| CPU of a gateway per command, which only passes on | 1.00 | 1.01 |
| Memory of a node | 0.53 | 0.93 |
| Memory per player with 40,000 of them | 3.25 KiB, 11.26 with 2.x | 3.95 KiB |

The strategy game server of [bench/slg](../bench/slg), whose 15 cells may take 1.05 of 2.x (1.10 what a client receives for a
view) and 0.95 of the faster of zpp::bits and cista. Medians of 7 batches, GCC / Clang; another run can be off by a tenth. All
cells are within both limits but these, for which the owner has raised the limit to 2.x on 2026-12-29:

| | to 2.x | Limit | to `v3/native` | to the faster rival | Why |
| --- | --- | --- | --- | --- | --- |
| `A`, a battle on another server | 1.19 / 1.17 | 1.25 | 1.27 / 1.32 | 0.56 / 0.51 | `borrow()` tidies what the battle has left. The others tidy at the end of the `edit()` in which the armies fight, and no clock runs there. With the fight in the time: 1.08 / 0.85 of 2.x |
| `B`, a player moves to another server | 1.14 / 1.11 | 1.25 | 1.40 / 1.29 | 0.25 / 0.26 | the same. With the changes that are made there in the time: 0.89 / 0.83 |
| `S`, a player is saved and loaded | 1.06 / 1.07 | 1.15 | 1.21 / 1.16 | 0.24 / 0.23 | the same |
| `SD`, the changed parts of a player are saved | 0.97 / 1.13 | 1.15 | 1.14 / 1.20 | 0.28 / 0.25 | `buffer.copy` out of a message that has grown, one small block after another |
| `LD.send`, `UP.send`, changes for players | 1.02, 0.98 / 1.07, 1.07 | 1.15 | 1.22, 1.10 / 1.06, 0.97 | 0.60, 0.81 / 0.48, 0.78 | many short texts and lists, each a call that looks at the bounds of the memory: 14% more instructions for a unit |
| `UL.recv`, the order of a player is checked and read | 1.12 / 1.15 | 1.20 | 1.22 / 1.14 | 1.16 / 0.92 | some 5 ns of 40, for a message with one list. It does not have to win against the rivals |

The whole server as one process takes 1.05 of 2.x with glibc and 1.14 with jemalloc, 0.98 and 0.96 of `v3/native`, and 0.91
and 1.00 of the most frugal rival, which may be 1.10. It holds 4,500 views of clients, which only change and never send:
`tidy()` after each change saves a fifth of all memory.

**So for servers that mostly pass messages on, this version alone is no reason to change**: their CPU goes to the sockets, and
most rows above are within a tenth of both others. What speaks for this version is the first use of section 1, and that such
servers lose nothing by it.

## 10. Extensions

| | |
| --- | --- |
| Handshake, evolution, fixed messages, reflection | taken over; they work on types and not on content |
| `transact(buffer, f)` | the function gets `const T&` and an `XWriter`. Numbers are named first, as on `v3/native`: `w.write(p.gold) -= price`. `w[...]` saves by itself what it changes, and an element before it gives a reference to it, with everything below it saved: `w[p.items][item] += 1`; a walk gives constants |
| How it puts back | It saves old bytes with their addresses. While it is open no old block dies for good, none is extended where it is, dead blocks are not taken, and the end does not come back below where it was. So putting back is: the saved bytes in reverse order, the old end, the new pieces gone. The [change numbers](#coming-in) are the old ones again. What lies behind the old end is new and is not saved |
| Without memory | for the saved bytes: the program's handler is asked, and what it throws leaves `transact()` like any other exception, with everything put back. If the function catches it and goes on, `transact()` puts everything back and returns `no_memory`, for a change may have ended in the middle. That holds for all functions of an `XWriter`. Those of `buffer[...]` that are `noexcept` end the program if the handler throws inside a transaction. No memory to note down a dead block: `no_memory`, and everything is put back |
| `XDeltaSender<T>`, `XDeltaReceiver<T>` | as on `v3/native`, with [nearly the same frames](#3-the-bytes), by the two [change numbers](#coming-in): `next()` skips an object that nobody has touched; compares only the named places after `XDeltaSender::transact()`, if nobody has come in before, meanwhile or since; and the whole message after any other change. `apply()` returns `need_whole` if `base` is another one. An `XDeltaSender` counts a frame of a message over its limit: it was written, and the status says `over_limit` |

## 11. Speed

`python3 bench/core/compare.py` compares each cell of `bench/core` with 2.x. This version is ahead with whole messages (0.65
to 1.0), with single changes (`small.edit*`, `one.*`: 0.2 to 0.85, because no scope opens), with finding a key and with
everything that moves records (0.05 to 0.8). All of about 300 times, for messages between servers and for those of players, are
within the limits but these. On 2026-12-29 the owner has decided that a small operation that stays above its limit after all
that was tried may take up to 1.25 of 2.x; whole messages keep their limits. Each cell gets the lowest limit that it needs.
`buffer.copy` was to get 1.40 and `crowd.walk_items` 1.18, but neither needs it since `tidy()` lays out a message in pieces
anew: 1.36 became 0.57, because a copy no longer takes dead blocks along, and 1.17 became 0.95. `flat.rw` changes a whole
message, if a small one, so it is not covered: it keeps 1.05 until the owner has decided about it. x86-64 in the cloud,
medians of 9 and of 25 pairs of runs, the higher one:

| | GCC / Clang | the same for players | Limit before | Limit | Why |
| --- | --- | --- | --- | --- | --- |
| `map.walk_texts` | 0.95 / 1.21 | 0.95 / 1.21 | 1.05 | 1.23 | short texts, each of which can lie in its handle or elsewhere |
| `map.change_record` | 1.14 / 0.67 | 1.17 / 0.68 | 1.05 | 1.18 | 1 ns: when the key is found, its place says where the value is, and only then can the value be read |
| `string.compare` | 1.14 / 1.07 | 1.12 / 1.06 | 1.10 | 1.15 | 0.3 ns: a text can lie in its handle |
| `records.walk_ordered_20` | 1.13 / 1.07 | 1.13 / 1.07 | 1.05 | 1.15 | keys and values are apart: one more instruction for each record |
| `records.walk_ordered_100`, `_1000` | 1.09, 1.07 / 1.03, 1.00 | 1.08, 1.04 / 1.03, 1.01 | 1.05 | 1.10, 1.08 | the same |
| `flat.rw` | 1.08 / 1.06 | 1.12 / 1.02 | 1.05 | open | 32 numbers appended one by one to lists of 8, each of which looks at the two bounds of a handle |
| `vector.erase_number` | 1.02 / 1.03 | 1.11 / 1.14 | 1.10 | 1.15 | for players the number that is no longer there is zeroed |

A cell where a loop does nothing but follow handles stays above 2.x, because each one costs a comparison and an addition
that a distance does not need, some tenths of a nanosecond.

C# has to be at least as fast as C# on `v3/native` in every cell of [Bench.cs](../csharp/tests/bench/Bench.cs). So far, with
20 / 1,000 units, the best of ten runs on the cloud machine:

| C#, against C# on `v3/native` | 20 units | 1,000 units |
| --- | --- | --- |
| receive, read all | 0.98 | 0.95 |
| receive with the full check, read all | 1.00 | 0.94 |
| receive, change one number, send | 1.00 | 0.97 |
| receive, rename every tenth, send | 0.63 | 0.94 |
| fill, send | 0.59 | 0.70 |
| pack | 0.64 | 0.66 |
| remove a unit, add one with a long name | 1.05 | 1.04 |
| add a number to a list | 0.70 | |
| find a key in a map of 1,000 | 1.02 | |
| change one number, make and apply the delta | 0.89 | 0.92 |
| change 3% of the units, make and apply the delta | 0.92 | 0.94 |

A transaction that changes one number takes 75 ns with 20 units and with 1,000. If it is one of the sender, making and applying the
delta of 1,000 units takes 250 ns with it, and 1,500 ns without.

Judge a change by its instructions first and by its time in many places second: this machine has minutes in which everything
takes 1.3 times as long. Public numbers come from an Apple M4 only.

## 12. Tests

| What | How |
| --- | --- |
| What a program can do | `tests/public`, moved to the new way of writing. The model in containers of `std` and the random changes stay |
| The format | the reader in `tests/format` that shares no code with the library, new samples, and one test for each rule of the check |
| Damaged messages | every bit of a message turned, random bytes, all under AddressSanitizer and UndefinedBehaviorSanitizer |
| Every call in every state | the table in section 5, for C++ and C# |
| Mistakes of a program | each one that section 5 names ends a debug build; with AddressSanitizer at its line |
| What the review found | its small programs, now as tests: dropped records, a server that only packs, a trade between two messages, moved buffers, a write after its list grew, a transaction over a field behind the first 64 bytes, C++ called inside a transaction of C#, a receiver whose content is read between two frames, one that borrows between two frames, an `XTaken` that outlives a tidying |
| Transactions | a random one that is refused leaves every byte as it was; with content, pieces and chains in every state |
| C# and Python | the random changes of the C++ tests with the same numbers give the same compact message |
| One message, two languages | C# and C++ take turns at random changes, also in the middle of each other's, against one model. The tests of `v3/native-shared` (`test_share.cpp`, `Shared.cs`) are the start |
| Speed, memory, code size | `bench/core` and `bench/slg` with both compilers, and one more cell: `next()` of an object that nobody has changed |
| Platforms | once at the end: MSVC, macOS on ARM, Windows and Linux with 32 bits, the NuGet package |

One pass of each. No run of hours, no repetition of what has passed.

## 13. The plan

Each part is one thread, with its own branch and pull requests into `v3/handle`. A part is done when its tests pass, its
cells are within the limits or the owner has decided, and its section here says what was built. If something here turns out
wrong, change it here in the same pull request and tell the design thread.

```
1 core ──┬── 2 tests and benchmarks ─────────┐
         ├── 3 C# and sharing ── 5 Python ───┤
         ├── 4 transactions, deltas, rest ───┼── 7 review, documents, platforms
         └── 6 forwarding in the servers ────┘
```

**Part 1, the core.** Sections 3, 4, 5. `include/xbuffer/` without `ext/`, from the prototype and from what does not depend on
containers on this branch (`type`, `config`, `status`, `memory`, `layout`, `keys`, `receiver`).
- *First pull request, before anything else*: the interface, all headers with their declarations, `static_assert`s on the
  layouts, the control block, FORMAT.md, and a program that uses every call and compiles. Extensions, examples, the demo, the C#
  version and their tests are taken out of the build here and come back with their parts. **Parts 2, 3 and 4 start when it is
  merged.**
- *Then* memory and containers, then the forms (`pack`, check, tidying, copy, receiving), then the debug checks, then the cells
  of section 11. It moves the tests that it needs itself.
- Done: `tests/public` for buffers, containers, maps, receiving and damaged messages passes; every cell within its limit or
  decided; at most 7,000 lines, 800 in a file. The prototype is removed.
- Built: all of it, in 7,000 lines. The cells above their limits are decided, see section 11. `space.hpp` has the control
  block, `blocks.hpp` the pieces and the chains. `content.hpp`, `entries.hpp`, `values.hpp` and `message.hpp` are what C# and
  Python call too, with `walk.hpp` for the walks along the tables, `search.hpp` for keys and `check.hpp` for messages that are
  not trusted. `pack.hpp` is the same walk made for each type. `debug.hpp` is the ledger: only debug builds of the C++
  interface start one, and every build works with it. [ext/changes.hpp](../include/xbuffer/ext/changes.hpp) is what only
  transactions and deltas need of a message: the change numbers, a state to go back to, and the image to write. `string`,
  `vector`, `map`, `optional`, `buffer` and `receiver.hpp` are the interface; [calls.cpp](../tests/api/calls.cpp) uses all of
  it.

**Part 2, tests and benchmarks.** Section 12 without C#, Python and platforms; `bench/core` and its limits; the reader of the
format and its samples. Starts after the declarations and writes against them; what cannot run yet waits for part 1.
- Done: every rule of FORMAT.md and every row of API.md that this version keeps has a test; 15 mistakes put into the library on
  purpose are all found.
- Built so far: `tests/format`, the second reader of the format, what writes images that the library would not write, and
  [samples](../tests/format/samples) of every kind of message, which C++ and C# read and write again. `tests/public` has a program
  for each subject; most share one message and its random changes. `test_damaged_messages` breaks the rules of a packed message
  one at a time, `test_format` those of the frames.
- 34 mistakes were put into the library, one at a time: in blocks, lists, maps, tidying, the check, `pack()`, receiving, change
  numbers, frames and transactions. Three were not found at first and have tests now: two equal keys in a message from outside,
  two threads that give the same change numbers, and the values of a map that are not given back with it.
- `bench/core` measures messages between servers and, with `--marked`, those of players. Its limits and what has more than before:
  [section 11](#11-speed). Memory, bytes and code of `cost.py` are within the limits.

**Part 3, C# and sharing.** Sections 6 and 7. `csharp/`, the generator, `XShared`, `from()`. The C interface comes first and
early, since part 5 needs it.
- Done: the C# tests, the two-language test, a debug build of C++ with the released library, the example in which C++ and C#
  change one world, no cell slower than C# on `v3/native` ("rename every tenth" and "add an int" are the close ones).
- Built so far: the C interface, [xbuffer_core.h](../csharp/native/xbuffer_core.h), with `ext/untyped.hpp`, which makes the tables
  of types that a program describes at run time; `ext/share.hpp` and `from()`. `test_native_core` makes the same random changes
  through it and through `XBuffer<T>`. The C# library, its generator and `docs/CSHARP.md`. The tests make the same changes in C#,
  in C++ and in turn from both on one message, also in transactions of either side, and each side follows the deltas of the other;
  checks.yml also runs them with C++ code from a debug build. A buffer with `XChecks` has a ledger too, which finds what a `ref`
  writes after its end. The example is [examples/shared](../csharp/examples/shared). Section 11 has the numbers. For them the
  walks along the tables that pack and check a message, which C++ uses too, got a loop of their own for texts and for records with
  a name. Transactions and deltas are those of part 4 behind the C interface. `tests/Samples.cs` reads the samples of part 2 and
  writes them again.

**Part 4, transactions, deltas and the other extensions.** Section 10, C++ first, then in C# together with part 3. Handshake,
evolution, fixed messages and reflection are a first small pull request.
- Done: their tests, the cells `transact.*` and `delta.*`.
- Built so far: [handshake](../include/xbuffer/ext/handshake.hpp), evolution, reflection and
  [fixed messages](../include/xbuffer/ext/fixed.hpp), which needed almost no change.
  [transact.hpp](../include/xbuffer/ext/transact.hpp) and [delta.hpp](../include/xbuffer/ext/delta.hpp) for C++; below the
  templates both work with `image::Space` alone, for the C interface. The examples are back in the build.
- Tests, in `tests/extensions`: random transactions of every kind of end, also with each allocation failing in turn, against a
  model and against the bytes from before; deltas between two or more buffers, in which readers of C++ come in between two frames
  and the receivers pass the message on; what ends the program.
- Speed: all cells of `transact.*` and `delta.*` are at most 1.05 of 2.x, with GCC and with Clang, with the mark for players and
  without. Most transactions take 0.35 to 0.85 of it, most deltas 0.3 to 0.9; `next()` of an object that nobody has touched takes
  11 ns whatever its size (`delta.send_nothing_*`, 31 to 1,220 ns with 2.x).

**Part 5, Python.** Section 8. `python/`, the second output of the generator, a test of the same random changes, the example.
- Done: its tests; no file changed that C++ or C# programs compile, except the generator.
- Built: the package [`python/xbuffer`](../python/README.md), which needs nothing but Python 3.11 and the native library of C#;
  the generator, [python.hpp](../include/xbuffer/ext/python.hpp), a file of its own on top of that for C#, which did not have to
  change; two examples, one of them on the C++ library of the C# example. The tests make the same random changes in Python, in
  C++ and in turn from both on one message; CTest runs them. Deltas and transactions are not in Python yet; the C
  interface has the calls for them.

**Part 6, forwarding.** Section 9. `demo/` and `bench/slg` on this version, `prepare()` and `borrow()` in a real loop with
sockets.
- Done: numbers for the servers against 2.x and `v3/native`: CPU, memory, bytes. They say whether this version is worth it
  for the second use of section 1, and that goes to the owner.
- Built: [bench/forward](../bench/forward) and `forward.py`, one program for the three versions that passes messages on over TCP
  and checks each of them; `demo/gameserver` and `bench/slg` on this version, with `v3/native` as a further column. The numbers
  are in [section 9](#in-a-server). For them a copy over existing content keeps the blocks that are there, nothing is measured
  before it is copied, maps for players grow where they are, `tidy()` of a message in pieces joins them, and `clear()` of an empty
  list is one comparison. `tests/public/test_copies.cpp` tests the copies.

**Part 7, review, documents, platforms.** An independent review of the whole, GUIDE, API, CSHARP, PERFORMANCE and README, one
pass on every platform.

## 14. What was decided against

| | Why not |
| --- | --- |
| Handles without the message, by a table of slots | one more load for each access: filling 1.6, checking 1.7 to 2.1 times as slow |
| Messages at addresses from which every handle finds the start of its message | a find in cold memory 2.5 times as slow: all starts share the same places in the cache |
| Views in C++ too, instead of `buffer[...]` | plain references to plain structs are why C++ programs use this library |
| get and set in C# | no `units[3].hp = 7`. It would write to the right place when the right side changes the list; the rule in section 6 has to do that |
| No change numbers, and types that own a buffer with its sender or receiver | nothing could tell that an object was not touched: a microsecond instead of 20 ns for each of 10,000 objects in every round |
| Ending the program when C++ changes something inside a transaction of C# | calling C++ from the rules of a game is what this version is for; saving the message once is cheaper than the bug |
| Bump allocation in C# | no faster than a call, and a second copy of the rules for blocks |
| An adapter that shares the memory of `v3/native` | that is the other version, on `v3/native-shared` |
| Checking bounds at every access in every language | the check at the border is one piece of code that has to be right once |
