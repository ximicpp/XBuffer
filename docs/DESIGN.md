# XBuffer with offsets: the design

This branch, `rewrite/offsets`, builds a second version of XBuffer. It is for programs whose rules are written in C#, on top of
a C++ core, and for servers that spend most of their time on passing whole messages on. In it a string, a list or a map is a
**handle**: where its content starts, counted from the beginning of the message, and how long it is. The version on
`rewrite/core` stays as it is; the two are developed side by side and their messages are different.

Until a part of the [plan](#13-the-plan) has replaced it, everything else in this branch, the library, its tests and the other
documents, is still the version of `rewrite/core`. [explore/offsets](../explore/offsets/README.md) has the prototype that this
design was tried with, and all measurements behind it.

## 1. What it has to do

1. **C# changes the memory of a message as directly as C++ does.** `world.units[3].hp -= 5` is one instruction in the message,
   and what C# reads is what C++ has written a moment before. C# has the same rules as C++ and no scope to open.
2. **A message passes through a server with as few copied bytes as possible**: received into the memory in which it stays,
   changed there, sent from there.
3. Python can do the same with the same memory, for tools, tests and data analysis. It costs C++ and C# nothing: no byte of the
   format, no field of the control block and no instruction of a read exists for Python.
4. The same type declarations as on `rewrite/core`, so that a program can move from one version to the other by changing how it
   uses a message and not how it describes one.

The limits are those of the owner ([bench/core/limits.toml](../bench/core/limits.toml), against 2.x). A cell above its limit is
optimized first; what stays above is asked with the reason and the cost. Nobody else raises a limit.

**Not in this version**: reading messages of `rewrite/core` or 2.x, two processes that change the same memory, hosts with the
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
message takes the message as `XSpace&`, the base class of every buffer: `void rename(XSpace& in, Unit& unit)`.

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

Little-endian. Offsets count from the first byte of the message. Everything that this section does not mention is as in
[FORMAT.md](FORMAT.md): records and padding (R1), numbers, `bool`, `std::array`, `XSpare`, fixed messages, the hello. Part 1
rewrites that document for this version.

**Header**, 32 bytes, with the fields of `rewrite/core`. The mark is `X` `O`, the version 1, and the fingerprint starts from
another number, so each version refuses the messages of the other one as `wrong_type`. `free` is always 0.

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

**The two forms**, as on `rewrite/core`. The *compact* form is what `pack()` writes: no `Room`, only exact blocks, every block
right behind the one before, in the order in which a walk through the content meets their handles: the root, then for each
handle its block and at once everything below that, field by field, element by element; for a map first all keys and what is
below them, then the values. All bytes that are not content are 0, except padding in records of messages that are not for
players. So a compact message has one form for each content, and **a check only has to follow the walk and compare each handle
with the place where the next block has to be**. Two handles with one block, a block outside, a gap, a loop: none of them can
pass. The *image* is the memory of a buffer as it is, with room, dead blocks and any order; receivers that trust the sender take
it.

**XOptional<T>** as on `rewrite/core`: the value, one byte, zeros. `pack()` writes the value of an absent one as zeros itself,
whatever the memory has there.

## 4. The memory of a message

`XSpace` is the part of a buffer that does not know the type of the root. It is also the **control block** that C# and Python
read, so its first fields are fixed, in this order (offsets for 64-bit hosts):

| Offset | Field | |
| --- | --- | --- |
| 0 | `first` | address of the first piece of memory, that is, of byte 0 of the message |
| 8 | `last` | address of the last piece, or null while there is only one |
| 16 | `first_units` | bytes of the first piece / 8 |
| 20 | `last_from`, `last_units` | the offset at which the last piece begins, and its bytes, both / 8 |
| 28 | `room_first`, `room_last` | `first_units` and `last_units`, or 0 while somebody [watches](#watching) |
| 36 | `stamp` | what a view compares, see [section 6](#6-c-sharp), or 0 while somebody watches |
| 40 | `current` | the number of the views that are valid |
| 44 | `interface` | raised with every change of what the languages share |

**Pieces.** The first piece holds the message. When it is full, a new piece continues the offsets; no block is moved and no
reference ends. A new piece is as large as twice the message so far, or as the block that needs it plus 1 KB. `borrow()` puts
all pieces into one memory, for which no handle changes, and leaves a quarter of room; the next round of the same message then
stays in one piece. A list that lies alone in the last piece grows with `realloc()`, which for a long one moves pages and copies
nothing.

**From an offset to an address** in two steps before the list of the pieces between is asked:

```cpp
const u32 n = at >> 3;
if (n < first_units) return first + n * 8;                      // free of cost: measured 565 against 564 ns per 1,000
const u32 there = n - last_from;
if (there < last_units) return last + there * 8;                // a fifth more than the first window
return far(at);
```

The second window is there because a new message is filled exactly in its last piece. Without it a new small character took 1.37
of 2.x to fill and send, with it 0.97.

**Blocks.** A block comes from the chain of dead blocks of its size, or from the end. Chains: one for each size up to 256 bytes,
then for sizes from 2^n and 1.5 * 2^n on. Their heads live in the buffer object and the links in the dead blocks, neither is in
the format; a message that arrives has no chains, and its dead bytes come back with the next tidying. The last block goes back
to the end. The end of a list that is the last block grows where it is. In messages for players a block with room is filled with
zeros when it is taken, and a dead one as soon as it is dead, so that no form contains old content.

**Tidying.** `borrow()` lays the content out again when more than a quarter of it is dead, or an eighth that is at least 1 KB.
Blocks of 64 bytes or more that had room keep some: an eighth of their content at least, half of it at most, from 4 KB on all of
it. Deltas do not want the bytes to move: `next()` tidies above three quarters only.

**Room for a round.** New memory for an arriving message is an eighth larger than the message, at least 256 bytes, so that small
changes stay in the first piece. Without it renaming a tenth of 1,000 units cost a second piece and a copy of all. This is not
measured yet: if it costs more memory than the limits of `cost.py` allow, only `prepare()` does it. (The prototype is already at
1.13 of 2.x for a small character that has grown, with a limit of 1.05.)

**Who gives the memory.** The buffer carries a pointer to a table of three functions (take, grow, give back), set by the side
that made it. Whoever changes the message uses them, so the two sides can have different C++ runtimes. Behind them is
[memory.hpp](../include/xbuffer/memory.hpp) with its memory handler and limits, unchanged: without memory a change ends the
program, and calls that can fail return `no_memory`.

### Rules for the code of this part

All of them were measured, and none is obvious from the source:

- Do not read a handle with one load of 8 bytes shortly after `size` was written with 4: the processor waits for the store, 12
  times as slow. The same for a `Room`.
- The slow way of a push must be a call that finishes the push. If it comes back into the fast way, the compiler keeps `size`
  and the address in memory instead of registers.
- Fields of the buffer have types that no field of a program has (the prototype uses `char32_t` and an enum), or every write
  into the message makes the compiler read them again.
- What is rare goes into one function that is not inlined.

## 5. C++

`buffer[field]` returns an *access*: two addresses, that of the space and that of the field. It is meant for one expression or
one loop. Accesses have the member functions that the containers have on `rewrite/core`, with the same names and the same
meaning ([API.md](API.md#containers)); `buffer[text]` of a constant one is a `std::string_view`, `buffer[list]` a `std::span`.

| Instead of | |
| --- | --- |
| `buffer.edit(f)`, `buffer.read(f)` | nothing: write `buffer->...` and `buffer[...]` |
| `over_limit` of `edit()` | `borrow()`, `pack()` and `next()` return it |
| `to = from` for records with containers | `buffer.copy(to, source, from)`; the same buffer or another one |
| `XString` with methods in a record | a handle, 8 bytes, that can only be moved |

- Records can be taken out of a message and put back: `Unit u = world[world->units].extract(it)`, sorted, swapped, moved into
  another list of the same message. Their handles stay right, because offsets count from the message. A record that is dropped
  outside leaves its blocks dead without counting them, until the next tidying.
- `XOptional<T>` with containers in `T` is changed through the buffer (`buffer[optional].emplace()`, `.reset()`), one without
  directly.
- `XStatus`, `XWire`, `XReceiver`, `XLink`, `XView`, `prepare()`, `commit()`, `load()`, `view()`, `pack_into()`, `reserve()`,
  `copy_from()`, `clear()`, `set_limit()`: as on `rewrite/core`. `XView<T>` has `operator->` and `operator[]` like a constant
  buffer. Its checks for an untrusted sender are those that the owner chose there: bounds only.
- Moving a buffer moves its memory. That is also how a message goes to a thread that sends it: no function is needed for it.

**When references end.** This is the whole rule, for C++, C# and Python:

1. All references into a message end with `borrow()`, `next()`, `load()`, `commit()`, `prepare()`, `apply()`, `clear()`,
   `copy_from()`, the beginning and the end of a transaction, and with the buffer.
2. A reference to an element ends when its own list gets or loses elements in front of it or has to grow; a reference to a value
   of a map with [values that stay](#3-the-bytes) when its own key goes or the map has to grow.
3. Nothing else ends one. Memory of a message is not given back before a call of rule 1, so breaking rule 2 never touches memory
   of somebody else.

**The new mistake: the wrong message.** `other[hero.name]` compiles. A release build ends the program if the offset lies outside
of `other`, and gives wrong content if not. With `XBUFFER_DEBUG_CHECKS`, on in debug builds, every buffer registers its memory
and its blocks, and the program ends at that line. Those builds also move the memory in every call of rule 1, so that a
reference that is kept too long shows at once, with AddressSanitizer at the exact line.

**Code for each type.** Only what runs in a round is made for each type: reading, pushes, `pack()`, the check. Tidying,
`copy()`, giving back what is below an element, and debug checks go through the table of the type (`image::Type`, as on
`rewrite/core`). One more message type may add 16 KB of code (`limits.toml`), and 12 KB is the aim; the prototype, which has no
tables, needs 19.6 KB, `rewrite/core` 9.9 KB.

## 6. C sharp

C# does by itself what is a few instructions: find a view, read, write numbers, find a key, add to a list that has room. For
everything that takes or gives up memory it calls the core, one native library for all message types, through a C interface
([csharp/native/xbuffer_core.h](../csharp/native/xbuffer_core.h)), with tables of the types made at start. This is the division
of `rewrite/core`, and nearly all of its interface stays; `xc_begin`, `xc_end`, `quiet`, `untold` and `sendable` go. A plain
call costs 1.3 to 1.6 ns. Texts were no faster when C# set them itself, so they are a call. `SuppressGCTransition` saves 0.3 ns
and is not used: a call can take memory.

**A view** is `{control block, address, stamp}`, a `readonly struct`. Every access compares its stamp with that of the control
block, one load and one comparison:

```csharp
public ref int hp => ref *(int*)(XCtl.At(c, p, v) + 4);         // At: if (c->stamp != v) p = Slow(c, p, v); return p;
```

- **Fields are `ref`.** `units[3].hp = 7`, `hero.pos.x += 1` and `Interlocked` work; with get and set they are the error CS1612.
  The time is the same. A `bool` is an `XBool`, which converts by itself and is never anything but 0 or 1.
- A record is a plain C# struct behind a `ref` if it has no containers, no `XOptional` and no padding. Any other record, and
  every optional (`u.price.Value`, `.Set(5)`, `.Reset()`), is a view. So C# cannot write bytes that a message may not have.
- Lists of plain values: `ref T this[int]`, `Span`. Maps: `ref V this[K]` for a key that is there, else `KeyNotFoundException`;
  `ref V GetOrAdd(K)`; `Set`, `TryGetValue`, `Remove`.
- **Rule 1 always throws.** Every call of it changes the stamp, also if nothing had to move, so a view that is kept too long
  fails every time and not only when the message has grown. `world.Root` costs nothing.
- Rule 2 is found with `XChecks.Enabled`, on in debug builds.
- Control blocks are never given back to the system, so a view of a disposed buffer finds another stamp and throws.
- No garbage: views are values, and nothing is captured because no function is passed.

### Watching

A transaction and `XChecks` have to see each access. They set `stamp` to 0, which no view has, and `room_first` and `room_last`
to 0. Now every access of a view and every push goes its slow way, in C#, C++ and Python alike, and the slow way does what is
asked for and then the access. In all other times this costs nothing, because the comparisons are the same ones. While a
transaction is open, the slow way of an access saves the 64 bytes around its place the first time. What gives back or shortens a
block, or writes a text into the block it has, looks at `stamp` itself; none of it is in the way of a push or a read. So **C#
has transactions without declaring anything**, which `rewrite/core` does not have:

```csharp
bool bought = player.Transact(p => {
    p.gold -= price;
    p.items.GetOrAdd(item) += 1;
    return p.gold >= 0;                       // false, or an exception: all is as before
});
```

## 7. C++ and C#: one message

`XShared<T>` is an `XBuffer<T>` whose object lies in memory that is never given back to the system; `address()` is that of its
control block. `XBuffer<T>.Attach(address)` compares `interface` and the fingerprint and throws if they differ. The other way
round, `XBuffer<World>::from(control)` reaches in C++ a message that C# owns, or returns null.

There is no copy, no message between the two and nothing to synchronize: both use the same object, and no state is kept twice.
That is the difference to `rewrite/core`, where the two sides have to tell each other when a scope opens and ends.

- **One thread at a time**, C# and C++ together; if threads differ, a lock or anything else that orders them hands the message
  over. While nobody changes it, any number of threads on both sides read it. `borrow()` and `next()` count as changes.
- **One side can call the other in the middle of a change.** Section 5 has the only rule: what C++ does in that call ends views
  of C# exactly when it would end references of C++. After a call of rule 1 on the other side the old views throw.
- The side that made the message gives it back. When it does, views and the attached `XBuffer<T>` of the other side throw.
- `XChecks` in C# also sees what a release build of C++ adds or removes, because the slow ways that watching leads to are in
  every build.
- A call from C# into C++ costs more than a field. One call does the work for many units.

## 8. Python

Python uses the C interface of section 6 as it is, with `ctypes`, and the native library of the C# package. The generator that
writes C# views writes a module with one class for each type.

- Views, stamps and the rules for references are those of C#. A view that has ended raises an exception.
- **NumPy** sees a list of records, or of numbers, as an array with named fields, without a copy: `units.numpy()["hp"] += 1`. It
  is optional. The array is a reference by rule 1, which nothing can check.
- Measured with a hand-written class: 0.5 µs to take a unit and read a number, 1.1 µs for a name; a dictionary of Python takes
  0.03 µs. With NumPy a pass through 1,000 units takes 11 µs, most of it for making the array. So Python goes through arrays for
  much data and through views for the rest. An extension module in C would make views faster; it is not part of this version.
- **What it may not cost**: the part that adds Python changes no file that a C++ or C# program compiles, except the generator.

## 9. Messages that are passed on

What a server does with a message that it receives, changes a little and sends on:

| Step | Copies |
| --- | --- |
| `prepare()` gives memory with [room](#4-the-memory-of-a-message), the network writes into it | the one of the network |
| `commit()` on a trusted link looks at the header; the content is an object now | none |
| Changes in place; what grows takes dead blocks or the room at the end | what changes |
| `borrow()` returns the same memory | none, unless the message grew out of its room |

- To decide where a message goes, `view<T>(bytes)` on a trusted link reads fields of the root without receiving it; then the
  same bytes go on.
- `rich.hop`, a character of 16 KB received, changed at a dozen places and sent on, takes 0.65 / 0.62 of 2.x (GCC / Clang),
  against 0.83 / 0.79 on `rewrite/core`. Most of that comes from 9% fewer bytes while three copies of the message just fit into
  the first cache. Over a real socket the difference was 3 to 10%. **Part 6 measures it in the game server before anybody relies
  on it.**

## 10. Extensions

| | |
| --- | --- |
| Handshake, evolution, fixed messages, reflection | taken over; they work on types and not on content |
| `transact(buffer, f)` | the function gets `const T&` and an `XWriter`. Numbers are named first, as on `rewrite/core`: `w.write(p.gold) -= price`. `w[...]` saves by itself what it changes, and an element before it gives a reference to it: `w[p.items][item] += 1`; a walk gives constants |
| How it puts back | It saves old bytes with their addresses. While it is open no old block dies for good, none is extended where it is, dead blocks are not taken, and the end does not come back below where it was. So putting back is: the saved bytes in reverse order, the old end, the new pieces gone |
| `XDeltaSender<T>::next(buffer, frame)` | compares the whole message with the copy of the last one. Frames as on `rewrite/core` |
| `XTracked<T>` | a buffer with its sender, which can only be changed by `transact()`: then `next()` compares the places that were named. There is no change number any more that could tell whether something else was changed, so the type has to |
| `XDeltaReceiver<T>` | owns the buffer that it applies frames to and shows it as constant, for the same reason. In C# the views could write; `XChecks` compares a hash before each frame |

## 11. Speed

The cells of `bench/core` that the prototype has above their limits, which is where the work is. GCC / Clang, against 2.x,
x86-64 in the cloud:

| | Limit | Prototype | `rewrite/core` | What is known |
| --- | --- | --- | --- | --- |
| Find a key, Clang (`keys.find*`, `records.find*`) | 1.05 | 1.4 to 2.0 | 0.5 to 0.8 | as many instructions as `rewrite/core`; its search steps in bytes ([keys.hpp](../include/xbuffer/keys.hpp)), so take over that one |
| Walk through records in order | 1.05 | 1.3 to 1.6; 1.05 with 10,000 | 1.0 | the walk carries key, value and step; for records it can go along the values alone |
| Walk after changes out of order | 1.50 | 1.5 to 1.7 | 1.0 to 1.5 | the place of each value has to be looked up |
| `flat.fill`, `flat.fill_grow` | 1.10 | 1.2 to 1.6 | 0.6 to 1.0 | fewer instructions than before the last change, but slower; not explained |
| `flat.rw` | 1.05 | 1.1 to 1.2 | 0.9 to 1.0 | lists of 1 to 5 elements that grow: look at the first growth, 0 to 4 elements |
| `vector.append`, `vector.refill` | 1.10 | 1.0 to 1.4 | 1.0 to 1.1 | append is a loop over few numbers through `memcpy()`; push loads two bounds |
| `string.assign_short`, `map.walk_texts` | 1.10, 1.05 | 1.0 to 1.3 | 0.6 to 0.9 | a text in the handle is found by bit 1, one branch more than a distance |

| `map.change_record`, GCC; `rich.new_fill_send` | 1.05, 1.02 | 1.11; 1.03 | 0.95; 0.9 | |

The other 60 cells are within their limits; `transact.*`, `delta.*` and `memory.cpp` were not run. This version is ahead with
whole messages (0.6 to 0.8), with single changes (`small.edit*`, `one.*`: 0.2 to 0.5, because no scope opens) and with
everything that moves records. It is behind where a loop does nothing but follow handles: each one costs a comparison and an
addition that a distance does not need, some tenths of a nanosecond. A cell where that is all of the difference will stay above
its limit and is for the owner to decide, with the number.

C# has to be at least as fast as C# on `rewrite/core` in every cell of [Bench.cs](../csharp/tests/bench/Bench.cs), and as this
branch's numbers of the prototype say: 0.75 to 0.85 for receiving and reading, 0.65 to 0.75 for filling and sending 20 units.

Judge a change by its instructions first and by its time in many places second: this machine has minutes in which everything
takes 1.3 times as long. Public numbers come from an Apple M4 only.

## 12. Tests

| What | How |
| --- | --- |
| Every call in every state | `tests/public`, moved to the new way of writing. The model in containers of `std` and the random changes stay |
| The format | the reader in `tests/format` that shares no code with the library, new samples, and one test for each rule of the check |
| Damaged messages | every bit of a message turned, random bytes, all under AddressSanitizer and UndefinedBehaviorSanitizer |
| Mistakes of a program | each one that section 5 names ends a debug build at its line |
| Transactions | a random one that is refused leaves every byte as it was; with content, pieces and chains in every state |
| C# and Python | the random changes of the C++ tests with the same numbers give the same compact message |
| One message, two languages | C# and C++ take turns at random changes, also in the middle of each other's, against one model. The tests of `feature/csharp-shared-memory` (`test_share.cpp`, `Shared.cs`) are the start |
| Speed, memory, code size | `bench/core` and `bench/slg` with both compilers |
| Platforms | once at the end: MSVC, macOS on ARM, Windows and Linux with 32 bits, the NuGet package |

One pass of each. No run of hours, no repetition of what has passed.

## 13. The plan

Each part is one thread, with its own branch and pull requests into `rewrite/offsets`. A part is done when its tests pass, its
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
  decided; at most 7,000 lines, 800 in a file (5,000 should do). The prototype is removed.

**Part 2, tests and benchmarks.** Section 12, first two rows and the last but one; `bench/core` and its limits; the reader of
the format and its samples. Starts after the declarations and writes against them; what cannot run yet waits for part 1.
- Done: every rule of FORMAT.md and every row of API.md that this version keeps has a test; 15 mistakes put into the library on
  purpose are all found.

**Part 3, C# and sharing.** Sections 6 and 7. `csharp/`, the generator, `XShared`, `from()`. The C interface comes first and
early, since part 5 needs it.
- Done: the C# tests, the two-language test, the example in which C++ and C# change one world, no cell slower than C# on
  `rewrite/core`.

**Part 4, transactions, deltas and the other extensions.** Section 10, C++ first, then in C# together with part 3. Handshake,
evolution, fixed messages and reflection are a first small pull request.
- Done: their tests, the cells `transact.*` and `delta.*`.

**Part 5, Python.** Section 8. `python/`, the second output of the generator, a test of the same random changes, the example.
- Done: its tests; no file changed that C++ or C# programs compile, except the generator.

**Part 6, forwarding.** Section 9. `demo/` and `bench/slg` on this version, `prepare()` and `borrow()` in a real loop with
sockets.
- Done: numbers for the servers against 2.x and `rewrite/core`: CPU, memory, bytes. They say whether this version is worth it
  for the second use of section 1, and that goes to the owner.

**Part 7, review, documents, platforms.** An independent review of the whole, GUIDE, API, CSHARP, PERFORMANCE and README, one
pass on every platform.

## 14. What was decided against

| | Why not |
| --- | --- |
| Handles without the message, by a table of slots | one more load for each access: filling 1.6, checking 1.7 to 2.1 times as slow |
| Messages at addresses from which every handle finds the start of its message | a find in cold memory 2.5 times as slow: all starts share the same places in the cache |
| Views in C++ too, instead of `buffer[...]` | plain references to plain structs are why C++ programs use this library |
| get and set in C# | no `units[3].hp = 7`; what it would allow, seeing each write, watching does as well |
| Bump allocation in C# | no faster than a call, and a second copy of the rules for blocks |
| An adapter that shares the memory of `rewrite/core` | that is the other version, on `feature/csharp-shared-memory` |
| Checking bounds at every access in every language | the check at the border is one piece of code that has to be right once |
