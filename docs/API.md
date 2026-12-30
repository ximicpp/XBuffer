# The interface

The headers in [include/xbuffer](../include/xbuffer) are the interface; this page has what a declaration cannot say: what every
call does in every state, what every code means, and the rules that hold across types. [GUIDE.md](GUIDE.md) shows how to use it.
The bytes of messages, frames and hellos are in [FORMAT.md](FORMAT.md), the fingerprint in [FINGERPRINT.md](FINGERPRINT.md).

The rules are those of [C#](CSHARP.md) and [Python](../python/README.md) too, which change the same memory with the same code.
Their pages have what is different there.

## Headers and targets

A program includes `<xbuffer/xbuffer.hpp>` and, for each extension it uses, one header more. Everything is in the namespace
`xbuffer`. The core includes no extension.

| Header | CMake target | What it adds | Needs |
| --- | --- | --- | --- |
| `xbuffer/xbuffer.hpp` | `XBuffer::core` | `XBuffer`, the four containers, `XReceiver`, results | |
| `xbuffer/ext/transact.hpp` | `XBuffer::transact` | `transact()`, `XWriter` | core |
| `xbuffer/ext/delta.hpp` | `XBuffer::delta` | `XDeltaSender`, `XDeltaReceiver` | transact |
| `xbuffer/ext/handshake.hpp` | `XBuffer::handshake` | `handshake_hello()`, `handshake_check()` | core |
| `xbuffer/ext/evolution.hpp` | `XBuffer::evolution` | `XBUFFER_EVOLVES` | core |
| `xbuffer/ext/fixed.hpp` | `XBuffer::fixed` | `write_fixed()`, `view_fixed()` | core |
| `xbuffer/ext/share.hpp` | `XBuffer::share` | `XShared`: [a message that C# or Python changes too](CSHARP.md#9-one-message-with-c) | core |
| `xbuffer/ext/csharp.hpp` | `XBuffer::csharp` | for a small program of the build: it writes the C# code of the messages ([C#](CSHARP.md#2-generate-the-c-types)) | core |
| `xbuffer/ext/python.hpp` | `XBuffer::python` | the same for [Python](../python/README.md#2-generate-the-python-types) | csharp |
| `xbuffer/ext/reflection.hpp` | `XBuffer::reflection` | records without `XBUFFER_RECORD` lines | core, C++26 |

The other headers are the inside of the library, and so is everything in the namespace `xbuffer::image`
([below](#inside-the-library)).

## The content

A record of a message is a plain C++ struct. Its numbers are read and written as they are. A string, a list or a map in it is a
**handle** of 8 bytes, which says where in the message the content lies; so it is reached through the message, `buffer[field]`:

| Field | In a buffer that can be changed | In a constant one, and in an `XView` |
| --- | --- | --- |
| Number, `bool`, enum, `std::array`, a record or an `XOptional` without containers | the field itself | the field itself |
| `XString` | `XStringAccess` | `std::string_view` |
| `XVector<T>` | `XVectorAccess<T>` | `std::span<const T>` |
| `XMap<K, V>` | `XMapAccess<K, V>` | `XMapView<K, V>` |
| `XOptional<T>` with containers in `T` | `XOptionalAccess<T>` | the field itself, to read |

```cpp
world->tick += 1;                                          // a number of the root
Unit& unit = world[world->units].emplace_back();           // a list of the root, and a reference to its new element
unit.hp = 80;
world[unit.name] = "Archer";                               // a text of that element
world[world->stock][7] += 3;                               // a new entry if there is none
```

- **An access is two addresses**, of the message and of the field. It is meant for one expression or one loop. `auto name =
  world[unit.name]` is no text but a way to it; `const std::string name(world[unit.name])` is a copy.
- **A field belongs to one message.** `other[unit.name]` compiles. A release build ends the program if the text would lie outside
  of `other`, and otherwise gives wrong content; a [debug build](#settings) ends it in any case, at this line.
- **A function that changes a part of any message takes the message as `XSpace&`**, the base class of every buffer:
  `void rename(XSpace& in, Unit& unit)`. One that only reads takes an `XConstSpace` by value, to which buffers, views and the
  `XWriter` of a transaction convert: `int strength(XConstSpace in, const Unit& unit)`.
- **`buffer.copy(to, source, from)`** gives a record or a field the content of another one, with everything below it. `from`
  belongs to `source`: this buffer, another one or a view. It can be a part of what `to` has now.
- `buffer->` and `*buffer` of an empty buffer take its first memory. In a buffer that is not constant they count as a change
  ([deltas](#change-numbers)), so what only reads does it through a constant one: `std::as_const(world)->tick`. Reading an empty
  buffer that way gives `T{}` and takes no memory.

### When references end

This is the whole rule, for references, positions, iterators, texts and spans in C++, and for views in C# and Python:

1. **A call for the whole message ends all of them**: `borrow()`, `next()`, `tidy()`, `load()`, `commit()`, `prepare()`,
   `apply()`, `clear()`, `copy_from()` and `reserve()`, count on it also when one reports an error; moving or swapping the buffer,
   for both of them; the beginning and the end of a transaction; and the end of the buffer. `pack()` and what only asks do not.
2. **An element ends with changes of its own list or map**: a reference into a list when elements come or go in front of it, or
   the list has to grow; a reference to a value of a map when a key comes or goes. A value that has containers or more than 32
   bytes stays where it is: a reference to it ends only when its own key goes or the map has to grow. A map as it arrived has no
   room, so the first key that goes from it counts as growing. A `std::string_view` ends when its text changes, and one of up to 7
   bytes, which lies in the handle, also with the element that has the handle.
3. **Nothing else ends one.** While a message grows, no block of it moves, and its memory is not given back before a call of rule
   1. So a reference to one unit stays while other lists grow, and what is below an element stays when its list moves it. Breaking
   rule 2 gives old content and touches nobody else's memory, with one exception: a list of 64 KB or more can grow as `realloc()`
   does.

## Results

A call that can fail returns an `XStatus`, or an object with a `status()`; the compiler warns if it is ignored. The library never
throws. What throws is the program's own: its functions, its memory handler, and the `std::string` or `std::vector` it passes
to `pack()` when it cannot grow.

Changes of the content return no status: they succeed. Without memory they ask the [memory handler](#memory), and without help
from it they end the program.

Where this page says that a call **ends the program**, it writes one line to `stderr` that begins with `XBuffer: ` and calls
`std::abort()`, in release builds too.

| Code | Returned by | What is in the buffer |
| --- | --- | --- |
| `ok` | all | the change |
| `over_limit` | `borrow()`, `next()`, `pack()`, `pack_into()`, `tidy()`: the content is larger than the limit of the buffer | what was there. **The message, or the frame, is there all the same**: an object that is too large to be sent can still be stored |
| | `transact()` | what was there before |
| | `load()`, `view()`, `commit()`, `prepare()`, `apply()`: the message is over the receiver's limit | what was there before |
| | `reserve()`: more than the limit of the buffer | what was there before |
| `no_memory` | `borrow()`, `next()`, `tidy()`, `transact()`, receiving, `copy_from()`, `reserve()` | what was there before |
| `busy` | see [States](#states) | what was there before |
| `refused` | `transact()`: the function returned `false` | what was there before |
| `no_space` | `pack_into()`, `next_into()`, `whole_into()`; `size()` is what to provide | what was there before |
| `wrong_type`, `damaged`, `not_compact`, `misaligned` | receiving | what was there before |
| `need_whole` | `XDeltaReceiver::apply()`, `XDeltaSender::whole()` | what was there before |

**A change that may not fit and then has to be refused as a whole is a `transact()`.** Any other change is made, and the call that
sends the message says that it has become too large. With two buffers, the one that can fail goes first, as a transaction, and
the other is changed afterwards. If receivers get deltas of both, nest two transactions instead, so that `next()` compares only
what was named in each:

```cpp
player_sender.transact(player, [&](const Player& p, XWriter& w) {
    w.write(p.gold) -= cost;  // put back if the inner one fails
    return bool(city_sender.transact(city, build));
});
```

Put the one that only writes numbers outside. It cannot fail at its end while its message is within the limit, for this takes no
memory and the content stays as large as it was. So both are changed or none.

### Limits

- The limit is compared with the size of the message after it was tidied up. `borrow()` returns `ok` whenever the compact size of
  the content is within the limit, no matter which changes led there. Only the buffer of a receiver of deltas is never laid out
  anew.
- Without a limit a message can have 2 GiB - 8 bytes, the most that the format allows. A larger limit counts as this one, for
  buffers and for receivers.
- The limit of a buffer belongs to its content when it is moved: the buffer that takes the content takes the limit with it. The
  one it was taken from keeps its own.
- A receiver looks at its own limit only. The limit of the target stays and counts when it is sent. The limit of a trusted
  receiver protects against broken data and has to be clearly larger than that of the objects, or an object that is over its
  limit can be stored but not loaded again.
- `transact()` on a buffer over its limit commits if the compact size is within the limit, or not larger than before. The result
  is `ok` then, although the content may still be over the limit.

## States

What a call does in every state of the buffer it is called on. `busy` changes nothing. `load()` looks at the message first, so it
reports a damaged one also where the table says `busy`.

| State | Root to change, `buffer[...]` | Constant root | `borrow` `next` `tidy` | `pack` `pack_into` | `transact` | as a target: `load` `commit` `prepare` `apply` `copy_from` `clear` `reserve` | Moved, swapped | Destroyed |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Empty, or moved from | takes memory, starts from `T{}` | `T{}` | sends `T{}` | writes `T{}` | takes memory first | works | works | works |
| With content | works | works | works | works | works | works | works | works |
| In several pieces, after growing | works | works | joins them first, or `no_memory` | works | joins them first, or `no_memory` | works | works | works |
| Inside its own `transact()` | works, and is put back with the rest | sees the content as it is now | `busy` | `busy` | `busy` | `busy` | ends the program | ends the program |
| Over its limit | works | works | works, says `over_limit` | works, says `over_limit` | commits if not larger than before | works | works | works |

"Empty" takes no memory from the heap. "In several pieces" needs no action by the program: calls that report `no_memory` there
change nothing and can be tried again.

The other calls work in every state:

| Call | Result |
| --- | --- |
| `size_bytes()` | the bytes of the message so far, with what is no longer in use |
| `pack_room()` | `size_bytes() + 32`: always enough for `pack_into()` |
| `memory_bytes()` | the size of a message that fits without new memory, 0 when empty: `prepare()` for so many bytes takes nothing from the heap. In pieces, the room of all of them together. The heap gives about 100 bytes more for each buffer |
| `limit()`, `set_limit()` | inside an open `transact()` the new limit counts at its end |

And the calls that take a second object:

- `copy_from(other)` returns `busy` if `other` is inside its own `transact()`. `copy_from()` of the buffer itself does nothing and
  returns `ok`, or `busy` as in the table. The copy has the bytes of its source and, if nobody has changed that since the last
  `next()`, its [change number](#change-numbers). It can follow the same deltas: copy the `XDeltaReceiver` along with it. Only a
  source in pieces is laid out in the compact form instead.
- `load(target, bytes)` must not get bytes that lie inside the target. Debug builds end the program.
- `prepare(reuse, bytes)` takes the memory of `reuse`, or new memory if that is not enough. `reuse` is an empty buffer from then
  on, so no call can see a message that is half written; if the result is not `ok`, it is as before. `commit()` checks the
  message and gives the memory to the target, without a copy. After a `commit()` that is not `ok` the bytes are still there.
  After one that is `ok` the `XIncoming` holds nothing, and another `commit()` returns `wrong_type`. An `actual` larger than
  `size()` is `damaged`, and no byte is read.

### Change numbers

Two numbers tell a sender and a receiver of [deltas](#deltas) whether anybody has changed a buffer. A program does not see them,
only what follows:

- **`next()`** knows without a look at the content that nothing has changed if, since the last one, nobody has taken a root that
  is not constant and no call has given the buffer other content. Then it costs some nanoseconds. Otherwise it compares the
  content. That somebody took a root counts, whether anything was written or not.
- **`apply()`** returns `need_whole` if the content of the buffer comes from anything but the last frame: after `load()`,
  `commit()`, `clear()`, `copy_from()`, or a `transact()` that returned `ok`. Reading, `borrow()`, `pack()` and moving the buffer
  do not disturb it.
- **It cannot know that a program has written into the buffer of a receiver** with a plain reference, or by way of `buffer[...]`.
  That is a mistake: the content is wrong from then on, or a list leads anywhere. Debug builds find it with the next `apply()`
  and end the program. To change such a buffer use `transact()`, and ask for a whole frame.

## Threads

One thread at a time changes a buffer. Any number of threads may read a constant one, and `pack()` it, at the same time while
nobody changes it. `borrow()` and `next()` may have to lay the content out and are not for a const buffer: one thread borrows and
hands the `XWire` to the others. Different buffers have nothing to do with each other.

## Containers

Rules for `XString`, `XVector`, `XMap` and `XOptional` with containers:

1. They are not copied and have no functions of their own: `buffer.copy()` copies the content, `buffer[field]` gives the
   functions. Moving one takes the content along, within its message: records can be sorted, swapped and moved to another list of
   the same message. Moving a record by hand into another message is a mistake.
2. A new element is made in its place, `emplace_back()`, and then filled.
3. An argument may be an element, or a part, of the container itself: `v.push_back(v[0])`, `v.append(v)`,
   `s.assign(s.view().substr(1))`.
4. What grows always succeeds; without memory it asks the [memory handler](#memory). For a count that came from outside use
   `try_resize()`, which returns `false` and does nothing if the elements cannot fit under the limit of the buffer or the heap has
   no memory for them. It does not ask the handler.
5. Positions are pointers and iterators, not numbers. `v.erase(0)` does not compile; `m.erase(0)` erases the key 0.

| | Functions, besides those that only ask |
| --- | --- |
| `XStringAccess` | `=`, `assign()`, `append()`, `clear()`; `view()`, which also happens by itself where a `std::string_view` is wanted; comparisons |
| `XVectorAccess<T>` | `[]`, `front()`, `back()`, `data()`, `begin()`; `emplace_back()`, `emplace_back(value)`, `push_back()`, `emplace(at)`, `insert(at, value)`, `insert(at, first, last)`; `append(range)`, `assign(range)`; `erase(at)`, `erase(first, last)`, `pop_back()`, `extract(at)`, `clear()`; `resize()`, `try_resize()`, `reserve()`; `erase_if(list, predicate)` |
| `XMapAccess<K, V>` | `[key]`, which makes a new entry if there is none; `find()`, `contains()`, `begin()`; `erase(key)`, `erase(at)`, `clear()`, `reserve()` |
| `XOptionalAccess<T>` | `= value` for a text, `emplace()`, `reset()`, `*`, `->` |
| `XOptional<T>` without containers | the same as a plain value: `unit.price = 5`, `*unit.price += 1`, `unit.price.reset()`. It can be copied |

- New elements and values are `T{}`, with the default values of the C++ type, which have to be constants. The bytes of a missing
  `XOptional` are 0.
- A text is any bytes. **No zero stands behind it**: a C function gets `std::string(buffer[text]).c_str()`.
- `push_back()` and `insert()` of a value are for elements without containers, and for texts as `emplace_back("...")`.

**`extract(at)`** takes an element out of a list. Of a record with containers it returns an `XTaken<T>`, which holds the record
and belongs to its message until it goes into a list again:

```cpp
XTaken<Unit> unit = alice[alice->units].extract(alice[alice->units].begin());
bob[bob->units].push_back(std::move(unit));                // another player, another message: the content is copied
```

Within one message nothing is copied. If it goes nowhere, its content is given back. After a call of
[rule 1](#when-references-end) it can only be dropped: putting it into a list then ends the program, and so does putting it in
twice. It must not live longer than its buffer.

**Maps.** Keys are integers (not `bool`, `char` or the character types), enums, `XString`, and records of integers, enums and such
records without padding. Integers and enums are ordered by their number, negative ones first; strings by their unsigned bytes and
then their length; records field by field. `find()`, `contains()` and `erase()` take a key of a text as `std::string_view`.

A walk goes in the order of the keys: `for (auto [key, value] : world[world->stock])`. Keys and values lie in arrays of their own,
so an entry is made for the loop, with the key (a text as `std::string_view`) and a reference to the value. The iterators have
random access, but they are no pointers. A key that comes or goes moves the keys behind it, and the values too if they have no
containers and at most 32 bytes. Larger ones stay where they are, and the list of their places, 4 bytes for each, moves instead.

### Memory

An empty buffer has no memory from the heap; the object itself has 328 bytes on 64-bit hosts. Its first change takes about 1 KB,
or what the record needs if that is more. A program with very many smaller objects calls `reserve()` before it, with their usual
size: `reserve(bytes)` gives a message exactly this room.

A message that outgrows its memory goes on in another piece, about twice as large as the message so far. Nothing is moved, so no
reference ends. The next `borrow()`, `next()`, `tidy()` or `transact()` puts the pieces into one and leaves room for small
changes.

When a change gets no memory, the library asks the heap for less, only what is needed, then takes its reserve of 64 KB if that is
free and enough, and then calls the handler of `set_memory_handler()`. The handler can free memory and return `true` to try
again, or throw. It must not touch the buffer that grows. Without a handler, or when it returns `false`, this ends the program.
A message over 2 GiB - 8 bytes ends the program without asking. Asked are only changes of the content, among them the first one
of an empty buffer, and what `XWriter` saves. All other calls report `no_memory`.

What the content gives up is used again by what comes later, so most changes leave the message as large as it was. The rest goes
when the content is laid out again:

| Call | When |
| --- | --- |
| `borrow()` | more than a quarter of the message is not in use, or an eighth that is at least 1 KB, because these bytes would be sent. A whole frame of a delta does the same |
| `tidy()` | more than three quarters are not in use; or as `borrow()` if the message is in pieces |
| `next()` | more than three quarters are not in use, because every byte that moves is one that the frame has to contain |
| all three | whatever is not in use, if the message is over its limit |

**A program that only calls `pack()` has to call `tidy()` once after each round of changes.** `pack()` changes nothing, so without
`tidy()` such a message grows for as long as the program runs. If there is nothing to do it costs two comparisons.

In an image each list or map with room for more has 8 bytes in front of it, and the room. An object with many small lists that
is sent often as an image is smaller after `pack()` and `load()`, once, when it is complete.

### Messages exchanged with players

`XBUFFER_CLIENT_MESSAGE` marks a type for which all bytes that the content gives up are zeroed at once: freed blocks, removed
elements, shortened texts. No form of such a message contains anything but its content. Its records have no padding, which is
checked at compile time. Types that come from players are marked too, because they may be sent on.

**In all other messages nobody clears memory that is new or given up.** What `borrow()` and the frames of deltas give of them can
contain removed content, and any bytes that the process had in this memory before. They are for programs of your own. `pack()`
writes nothing but the content, and the padding of records as the program left it. So two messages with the same content can
differ there.

Two programs understand each other when only one of them has the mark, so a type can get it later. An image from a program
without the mark can still contain removed content. A program with the mark therefore lays the content out again in `load()` and
`commit()`: `size_bytes()` can then be smaller than the message, and `no_memory` is possible. After an `apply()` it is `borrow()`
or `next()` that does so. `view()` only reads.

## Receiving

| | `XLink::trusted` | `XLink::untrusted` |
| --- | --- | --- |
| Takes | images and compact messages | compact messages, what `pack()` writes |
| `load()` and `commit()` check | steps 2 to 5 below | everything: every block is where `pack()` puts it, every byte that is not content is 0 except padding in records, `bool` is 0 or 1, keys ascend |
| `view()` checks | steps 1 to 5 below | that everything a program can read is inside the message |
| An image | is accepted | `not_compact` |
| For | servers, storage, a server's messages at the client | what comes from players |

`load()` copies the message into a buffer. `view()` reads it where it lies: the bytes have to start at a multiple of 8 and must
not change as long as the view is used. `prepare()` provides the memory the message arrives in. The code that checks a type for
the untrusted link exists only in programs that receive the type that way.

The first check that fails decides the result:

| Step | Check | Otherwise |
| --- | --- | --- |
| 1 | only `view()`: the bytes start at a multiple of 8 | `misaligned` |
| 2 | there are at least 32 bytes, the header | `damaged` |
| 3 | mark, format version and fingerprint are those of the type | `wrong_type` |
| 4 | `used` is the number of bytes, a multiple of 8, and has room for the header and the root | `damaged` |
| 5 | `used` is within the limit of the receiver | `over_limit` |
| 6 | only untrusted: in the header the bit `CLEAN` is set, and `dead` is 0 | `not_compact` |
| 7 | only untrusted: the content, by walking through it | `damaged`, or `not_compact` for a block with room to spare. With several faults either is right |
| 8 | there is memory for the content | `no_memory` |

`load()` copies, so its bytes can start anywhere. An untrusted message is checked as a whole before the target changes.

A `view()` on an untrusted link takes messages that `load()` refuses. It checks that every block lies in the message, that all
blocks together are not larger than the message, and that `bool` and the flag of an `XOptional` are 0 or 1. So whatever it takes
can be read completely, in a time that depends on the size of the message alone. But two lists can share their bytes, in a map
whose keys do not ascend `find()` can miss a key that is there, and there can be bytes behind a text or in an empty `XOptional`.

**What is kept, passed on or copied into another message is received with `load()`; `view()` is for reading.** `buffer.copy()` out
of such a view takes what is wrong along, and then every receiver with the full check refuses the whole message it became a part
of.

Not checked are the values of enums, the bytes in an `XSpare`, and whether text is UTF-8 or contains zeros.

## Transactions

`transact(buffer, f)` calls `f(const T&, XWriter&)`, which returns `true` to keep the changes. The content is const, and the
writer `w` is the way to change it, so a write that was not named does not compile:

| | Saved for the case that all is put back | Returns |
| --- | --- | --- |
| `w.write(value)` | the value and everything below it | the value, to write to |
| `w[text]`, `w[list]`, `w[map]`, `w[optional]` | what each function changes, by itself | the functions of [the access](#containers) of this field |
| `w[list][i]`, `front()`, `back()`, `w[map][key]`, `*w[optional]` | the element and everything below it; for a new entry only what moves | the element, to write to |
| `emplace_back()` and other new elements | nothing: they are new | the new element, `T{}` |
| a walk, `find()`, `begin()`, `data()` | nothing | constants. What is to change is named then: `w.write(*at)` |
| `w.copy(to, source, from)` | what `to` has | |

- Every call checks the address, in release builds too: old content is saved, content that this transaction added is not, and a
  value of another buffer ends the program.
- `w.write(root)` is always right and saves everything.
- **Functions that the transaction calls can change the buffer itself**, and that is put back too. What `buffer[...]` does with
  containers is saved piece by piece. Taking the root, `buffer->`, saves the whole message, once, because nobody sees what is
  written to it.
- If the result is not `ok`, or the function throws, the message is byte for byte the one before.
- Transactions on different buffers can nest. The result of the inner one stands, whatever becomes of the outer one.
- Without memory inside the function, for new content or for what is saved, the [memory handler](#memory) is asked. What it throws
  leaves `transact()` like any other exception. If the function catches that and goes on, the result is `no_memory` and
  everything is put back, because a change may have ended in the middle. Use the functions of the writer if the handler throws:
  those of `buffer[...]` that are `noexcept` end the program then.

## Deltas

`XDeltaSender` keeps a copy of the content its receivers have. `next()` compares it with the image and writes the bytes that
changed; if only `XDeltaSender::transact()` changed the buffer since the last frame, it compares only the places that were
named, and if nobody changed it, [nothing](#change-numbers). `XDeltaReceiver` applies the frames in order.

- One sender for one buffer and one audience. Receivers that join get `whole()`; the others do not notice.
- After `need_whole` the receiver asks the sender for `restart()` or `whole()`.
- `whole()` is the content as of the last `next()`, so before the first one, and between `restart()` and the next one, it returns
  `need_whole` itself.
- `next()` for a buffer without changes writes a frame that is `empty()`. It is not counted at either end, so it can be sent or
  not. A receiver that is up to date returns `ok` for it and changes nothing; one that missed a frame returns `need_whole`.
- `next()` that returns `over_limit` has written the frame, and it counts: send it, or call `restart()`. With any other error
  nothing was written and nothing is lost.
- The two ends may have different [versions](#evolution) of the type.
- An `XDeltaReceiver` belongs to one buffer, which the program only reads: see [change numbers](#change-numbers). The buffer can
  be sent on, with `borrow()`, `pack()` or a sender of its own.
- A frame has 13 bytes or a few more besides the changes, and for each block of 64 bytes with a change 2 or more besides the
  bytes that changed. Elements that move in a list or a map count as changed.

The receiver trusts the sender, but writes nothing before the whole frame was checked, in this order:

| Step | Check | Otherwise |
| --- | --- | --- |
| 1 | the frame has a complete header, and a whole one says its size | `damaged` |
| 2 | its mark, version and flags are those of a delta; in a whole frame the fingerprint is that of the type | `wrong_type` |
| 3 | not in a whole frame: stream, number and the content of the buffer are the expected ones | `need_whole` |
| 4 | the new size of the message is within the limit | `over_limit` |
| 5 | the new size has room for the header and the root, every place lies inside it, and the frame ends where its last one does | `damaged` |
| 6 | there is memory for the content | `no_memory` |

## Handshake

Both ends send `handshake_hello<Messages...>()` first, with the messages they exchange on this connection in any order, and pass
what they get to `handshake_check<Messages...>()`:

| Code | Meaning |
| --- | --- |
| `ok` | every message that both ends know can be exchanged. One that only one end knows is not an error |
| `wrong_type` | some cannot, and `different` receives their names. They have other fields, or versions of them do not follow each other, see [Evolution](#evolution); if the message format differs, it is all that both ends know |
| `damaged` | this is not a hello |

Both ends come to the same result. The hello may come from anybody. Checking one takes time in proportion to its size, which the
program has to limit, as for everything that arrives. It has 8 bytes, and for each message 13 bytes, the name, and 8 bytes for
each field that a later version added. [FORMAT.md](FORMAT.md#the-hello) has the bytes.

## Evolution

Version 1 of a record keeps an `XSpare<N>` and declares nothing. Version 2 takes its new fields from these bytes and says so:

```cpp
struct PlayerV1 { std::uint64_t id; xbuffer::XString name; std::uint32_t level; xbuffer::XSpare<12> rest; };
struct PlayerV2 { std::uint64_t id; xbuffer::XString name; std::uint32_t level; std::uint32_t guild; xbuffer::XSpare<8> rest; };
XBUFFER_RECORD(PlayerV1, id, name, level, rest)
XBUFFER_RECORD(PlayerV2, id, name, level, guild, rest)
XBUFFER_EVOLVES(PlayerV2, PlayerV1)
XBUFFER_MESSAGE(PlayerV2, "game.Player")
```

Version 3 says `XBUFFER_EVOLVES(PlayerV3, PlayerV2)`. All versions have the fingerprint of version 1, so they stay in the source
even when no program runs with them any more. A message also keeps its name. Checked at compile time, with the name of the field
in the error:

- size and alignment stay; the old fields keep their name and offset, and what the [fingerprint](FINGERPRINT.md) contains of
  their type. A field may contain a record that evolved itself; the line of that record comes first;
- new fields lie in the old `XSpare` and have no containers except `XOptional`;
- every byte of the old `XSpare` belongs to a new field or to the new `XSpare`: no padding.

An `XSpare` does not raise the alignment of its record: one with fields of 4 bytes cannot get a field of 8 bytes later.

What the versions make of each other's messages:

- In a message from an older version the new fields are 0, not their C++ default. Choose them so that 0 means "not set".
- An older program keeps the new fields of a message that it changes and sends on. Where it writes a whole record, they are 0.
- An older version does not look into its `XSpare`. A program that takes the message from an untrusted link checks the fields of
  its own version; one that gets it over a trusted link from an older server checks nothing, except in
  [debug builds](#settings), and a new `bool` or `XOptional` that a player has written can then have any bytes.

**All versions of a record follow each other in one line, and bytes that were once a field are never given to another one.** Two
versions that take different fields from the same `XSpare` have the same fingerprint, and each would read the other's as its own.
The handshake finds this, and answers `wrong_type`. Nothing finds it in stored messages, or between programs that do not use the
handshake.

## Fixed messages

A record without containers (`XOptional` is allowed) can be sent without a buffer. `write_fixed(out, value)` writes exactly
`fixed_size<T>` bytes, 16 more than the record has, and returns their number, or returns 0 and writes nothing if `out` is smaller.
`view_fixed<Link, T>(message)` returns the value where it lies in the message. [FORMAT.md](FORMAT.md#fixed-messages) has the
bytes.

`view_fixed()` returns null if the message does not have `fixed_size<T>` bytes, does not start at a multiple of 8, or has another
header. On an untrusted link it also returns null if a `bool` is neither 0 nor 1, an `XOptional` without a value is not all 0, or
there is something in the padding: it takes only what `write_fixed()` can write. Versions of a record read each other's messages
by the rules of [Evolution](#evolution).

## Settings

There is one: `XBUFFER_DEBUG`, 0 or 1. With 1 wrong use is reported where it happens. It is 1 by default without `NDEBUG`, and
with AddressSanitizer.

All files of a program or library use the same value. Different ones do not link, except with Apple's linker, which does not
notice. The messages in memory are the same with both, so a debug build of a C++ program can share one with a release build of
the [native library](CSHARP.md#9-one-message-with-c) of C#.

With `XBUFFER_DEBUG` the program ends with a message on:

- a field of another buffer, `other[unit.name]`, and a record that was moved or copied by hand from one message into another;
- a reference that has ended: at once if `buffer[...]` gets a field from it, and at the next calls of
  [rule 1](#when-references-end), or when the buffer ends, if something was written through it;
- an index that is not below the size, a position of another container, `pop_back()` of an empty list, the value of an empty
  `XOptional`;
- a write into the buffer of a [receiver of deltas](#change-numbers), and `load()` of bytes that lie in the target.

An image from a trusted link in which a block, a flag or the order of the keys is wrong is `damaged`: otherwise nobody looks at
that. And one line is written to `stderr`, once, when `pack()` writes less than a quarter of a message: a [`tidy()`](#memory) is
missing.

With AddressSanitizer in addition, a reference that has ended is reported in the line that uses it, also if it only reads. For all
this every call of rule 1 moves the message to other memory, and what was given up is kept for a while: blocks up to 256 KB,
and the last two memories of each buffer. This takes time and memory.

## What does not compile

The cases of [tests/api/refused.cpp](../tests/api/refused.cpp) show it, each with the error it gives. For a message type: an
`XBUFFER_RECORD` line that leaves out, repeats or reorders fields; records with base classes, bit-fields, packing or fields with
their own `alignas`; records that contain themselves; `std::array<T, 0>`; padding in the records of a marked type; keys with
padding or with fields that are no keys; an `XSpare` that is not a direct field of a record; default values that are not
constants; a version of a record that breaks a rule of [Evolution](#evolution); a fixed message with containers.

For its use: a copy of a record with containers, of a buffer or of a sender; `push_back()` of a record with containers; a text or
an optional that is changed without its buffer; every change of a constant buffer, of a view, and of what `buffer[...]` gives
for them; an index as a position; a view of a temporary; a write in a transaction that was not named, and a function of a
transaction that does not return `bool`. The compiler warns about an `XStatus` or an `XTaken` that nobody looks at.

## Inside the library

Everything in `xbuffer::image` can change with any release. The extensions, C# and Python are built on these parts of it, which
[DESIGN.md](DESIGN.md) describes:

| Part | Where | Used by |
| --- | --- | --- |
| `Type`, `Field`, `Message` and `type_of<T>()`: the description of a type, a constant in C++ | `type.hpp` | reflection fills it; C#, Python, fixed messages, the handshake and evolution read it |
| `EVOLVES_FROM<T>`: which fields the fingerprint covers | `type.hpp` | evolution |
| `Table`: where the containers of a type are, for the functions that work without the C++ type | `layout.hpp`, `ext/untyped.hpp` | the core itself, C#, Python |
| `Space`: the object behind an `XBuffer`, which all languages in one process share | `space.hpp` | C#, Python, `XShared` |
| `Watcher`: who has to hear of changes | `space.hpp` | transactions, checks |
| `hold()`, `keep()`, `go_back()`: a state to go back to; `change_of()`, `base_of()`: the [change numbers](#change-numbers); `open_image()` | `ext/changes.hpp` | transactions, deltas |
| `Transaction`, `DeltaSender`, `DeltaReceiver`: the calls without the type of the message | the extensions | C# |
