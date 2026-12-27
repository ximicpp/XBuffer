# The interface of the rewritten XBuffer

The headers in [include/xbuffer](../../include/xbuffer) are the interface; this page has what a declaration cannot say: what
every call does in every state, what every code means, and the rules that hold across types. The bytes of messages, frames and
hellos are in [FORMAT.md](FORMAT.md), the fingerprint in [FINGERPRINT.md](FINGERPRINT.md). Programs written against the
interface are in [tests/api/samples](../../tests/api/samples).

The library is being written on the branch `rewrite/core`. It shares neither the message format nor the interface with the
headers in the root of the repository. The core works: everything that `<xbuffer/xbuffer.hpp>` includes. So do transactions,
deltas, the handshake, type evolution, fixed messages, messages without a C++ type, big-endian hosts and the
[C# library](../CSHARP.md).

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
| `xbuffer/ext/big_endian.hpp` | `XBuffer::big_endian` | `to_little_endian()`, `to_host_order()` for [hosts with the highest byte first](#big-endian-hosts) | core |
| `xbuffer/ext/csharp.hpp` | `XBuffer::csharp` | for a small program of the build: it writes the C# code of the messages ([C#](../CSHARP.md)) | core |
| `xbuffer/ext/untyped.hpp`, `xbuffer/ext/untyped_content.hpp` | `XBuffer::untyped` | nothing for a program: C# is built on it | core |
| `xbuffer/ext/reflection.hpp` | `XBuffer::reflection` | records without `XBUFFER_RECORD` lines | core, C++26 |

`XBuffer::core` includes the other headers of `include/xbuffer/` except `image.hpp`, which holds the [hooks](#hooks) and which
no application includes.

## Results

A call that can fail returns an `XStatus`, or an object with a `status()`; the compiler warns if it is ignored. The library never
throws. What throws is the program's own: its functions, its memory handler, and the `std::string` or `std::vector` it passes
to `pack()` when it cannot grow.

Where this page says that a call **ends the program**, it writes one line to `stderr` that begins with `XBuffer: ` and calls
`std::abort()`, in release builds too. Where debug builds **say something once**, they write such a line and go on.

| Code | Returned by | What is in the buffer |
| --- | --- | --- |
| `ok` | all | the change |
| `over_limit` | `edit()` | **the change**, although the message is larger than the limit. It can be sent; the limit of the receiver decides |
| | `transact()` | what was there before |
| | `load()`, `view()`, `commit()`, `prepare()`, `apply()`: the message is over the receiver's limit | what was there before |
| | `reserve()`: more than the limit of the buffer | what was there before |
| `no_memory` | `edit()`, only when an empty buffer gets no memory at all; the function did not run | what was there before |
| | `transact()`, `borrow()`, receiving, `copy_from()`, `reserve()`, `next()` | what was there before |
| `busy` | see [States](#states) | what was there before |
| `refused` | `transact()`: the function returned `false` | what was there before |
| `no_space` | `pack_into()`, `next_into()`, `whole_into()`; `size()` is what to provide | what was there before |
| `wrong_type`, `damaged`, `not_compact`, `misaligned` | receiving | what was there before |
| `need_whole` | `XDeltaReceiver::apply()`, `XDeltaSender::whole()` | what was there before |

`XStatus::applied()` says whether the work of the call is in the buffer: yes for `ok`, and for `over_limit` of `edit()`.

**A change that may not fit and then has to be refused as a whole is a `transact()`. An `edit()` is for changes that are never
refused.** With two buffers, the one that can fail goes first, as a transaction, and the other follows with an `edit()`. If
receivers get deltas of both, nest two transactions instead, so that `next()` compares only what was named in each:

```cpp
player_sender.transact(player, [&](const Player& p, XWriter& w) {
    w.write(p.gold) -= cost;  // put back if the inner one fails
    return bool(city_sender.transact(city, build));
});
```

Put the one that only writes numbers outside. It cannot fail at its end while its message is within the limit, for this takes no
memory and the content stays as large as it was. So both are changed or none.

### Limits

- The limit is compared with the size of the image after the content was tidied up. `edit()` returns `ok` whenever the compact
  size of the content is within the limit, no matter which changes led there.
- Without a limit a message can have 2 GiB - 8 bytes, the most that the format allows. A larger limit counts as this one, for
  buffers and for receivers.
- The limit of a buffer belongs to its content when it is moved: the buffer that takes the content takes the limit with it. The
  one it was taken from keeps its own.
- A receiver looks at its own limit only. The limit of the target stays and counts from its next `edit()` on. The limit of a
  trusted receiver protects against broken data and has to be clearly larger than that of the objects, or an object that is
  over its limit can be stored but not loaded again.
- A buffer over its limit can be made smaller with `transact()`: it commits if the compact size is within the limit, or not
  larger than before. The result is `ok` then, although the content may still be over the limit. `edit()` returns `over_limit`
  as long as it is.

## States

What a call does in every state of the buffer it is called on. `busy` changes nothing and does not run the program's function.

| State | `edit` | `read` | `borrow`, `next` | `pack`, `pack_into` | `transact` | as a target: `load` `commit` `prepare` `apply` `copy_from` `clear` `reserve` | moved away | destroyed or replaced |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Empty, or moved from | takes memory, starts from `T{}` | reads `T{}` | sends `T{}` | writes `T{}` | as `edit` | works | works | works |
| With content | works | works | works | works | works | works | works | works |
| Inside its own `edit()` | joins it: returns `ok`, and the outer call reports the result | sees the content as it is now | `busy` | `busy` | `busy` | `busy` | **works**: the open `edit()` goes along | ends the program |
| Inside its own `transact()` | `busy` | sees the content as it is now | `busy` | `busy` | `busy` | `busy` | works: the transaction goes along | ends the program |
| In pieces, after a lack of memory | tries again to join them | works | joins them first, or `no_memory` | works | joins them first, or `no_memory` | works | works | works |
| Over its limit | works | works | works | works | commits if not larger than before | works | works | works |

"Empty" takes no memory from the heap, and reading it writes nothing. "In pieces" needs no action by the program: everything
but `borrow()`, `next()` and `transact()` works, and these try again. `reserve()` ahead of time avoids it.

The other calls work in every state:

| Call | Result |
| --- | --- |
| `size_bytes()` | the bytes of the image. Inside an open `edit()` or `transact()`, and in pieces, an upper bound |
| `pack_room()` | `size_bytes() + 32`: always enough for `pack_into()` |
| `memory_bytes()` | the size of a message that fits without new memory, 0 when empty: `prepare()` for so many bytes takes nothing from the heap. In pieces, the room of all of them together. The heap gives about 100 bytes more for each buffer |
| `limit()`, `set_limit()` | inside an open `edit()` or `transact()` the new limit counts at its end |

And the calls that take a second object:

- `copy_from(other)` returns `busy` if `other` is inside its own `edit()` or `transact()`. `copy_from()` of the buffer itself
  does nothing and returns `ok`, or `busy` as in the table. The copy has the bytes and the [change number](#change-numbers) of
  its source, so an `XDeltaReceiver` can be copied along with it. Only a source in pieces is packed instead, and the copy gets a
  number of its own.
- `load(target, bytes)` must not get bytes that lie inside the target. Debug builds end the program.
- `prepare(reuse, bytes)` takes the memory of `reuse`, or new memory if that is not enough. `reuse` is an empty buffer from then
  on, so no call can see a message that is half written; if the result is not `ok`, it is as before. `commit()` checks the
  message, gives the memory to the target and clears the bytes behind the message. After a `commit()` that is not `ok` the bytes
  are still there. After one that is `ok` the `XIncoming` holds nothing, and another `commit()` returns `wrong_type`. An `actual`
  larger than `size()` is `damaged`, and no byte is read.

### Change numbers

Every buffer with content has a number that stands for its bytes: the same number, the same bytes. `XDeltaSender` and
`XDeltaReceiver` compare it to find out whether something else changed the buffer.

| The number | Calls |
| --- | --- |
| is new | `edit()` that ran its function, also if the function wrote nothing or threw; `transact()` that returns `ok`; `load()`, `commit()`, `apply()` and `clear()` that return `ok`; `borrow()`, `next()`, `transact()` and `reserve()` that joined pieces or laid the content out again |
| is that of the source | `copy_from()`, see above |
| goes along | moving the buffer |
| stays | everything else: `busy`, a transaction that was put back, `reserve()`, `set_limit()`, `read()`, `pack()`, `borrow()` |

## Using a buffer

- One thread at a time changes a buffer. `read()` and `pack()` never change it, so any number of threads may call them at the
  same time. `borrow()` and `next()` may have to join pieces first and are not for a const buffer: one thread borrows and hands
  the `XWire` to the others.
- References into the content are valid until `edit()` returns, except those into a container that was moved to a larger block.
  A key that comes to an `XMap`, or goes, ends all references to entries of that map and its iterators; references to what the
  containers in the other entries hold stay valid.
- The function of `edit()` returns nothing. The function of `read()` returns a value, not something that points into the buffer.
- Inside `read()` there is no `edit()` of the same buffer: it ends the references. Debug builds end the program.
- `edit()` calls on different buffers can nest. When the function throws, the scope is closed as usual, and what was changed
  so far stays. `transact()` puts everything back instead.
- A coroutine or thread switch, and `longjmp`, must not leave an open `edit()`.

## Containers

Four rules for `XString`, `XVector`, `XMap` and `XOptional`:

1. They live inside a buffer. Growing or filling one anywhere else ends the program with a message, no matter how short its
   content is. A new element is made in place, `emplace_back()`, and then filled.
2. They are not copied out of their buffer: that does not compile, for them and for every record that contains one. An
   `XOptional` without containers can be copied. Assignment copies the content, also from another buffer.
3. An argument may be an element, or a part, of the container itself: `v.push_back(v[0])`, `v.append(v)`,
   `s.assign(s.view().substr(1))`.
4. `resize()`, `reserve()` and everything else that grows always succeeds; without memory it asks the
   [memory handler](#memory). For a count that came from outside use `try_resize()`, which returns `false` and does nothing if
   the elements cannot fit under the limit of the buffer or the heap has no memory for them. It does not ask the handler.

New elements and values are `T{}`, with the default values of the C++ type, which have to be constants. The bytes of a missing `XOptional` are 0.

Keys of an `XMap` are integers (not `bool`, `char` or the character types), enums, `XString`, and records of integers, enums and
such records without padding. Integers and enums are ordered by their number, negative ones first; strings by their unsigned
bytes and then their length; records field by field.

A walk through an `XMap` goes in the order of the keys. The iterators have random access, but they are not pointers, and the
next entry need not be the next one in memory: when the values contain containers, the entries stay where they are while keys
come and go between them, and a list in front of them holds the order. So a change moves a few bytes for each entry behind the
key, not the entry with all its containers. A walk through such a map takes up to half as long again as through one whose
entries lie in order, if all of it is in the cache. `pack()` writes the entries in order.

`erase()`, `insert()` and `emplace()` take positions. `v.erase(0)` does not compile; `m.erase(0)` erases the key 0.

### Memory

When a growing container gets no memory, the library asks for twice the size, for the size it needs, then for its reserve of
64 KB, and then calls the handler of `set_memory_handler()`. The handler can free memory and return `true` to try again, or
throw. It must not touch a buffer that is inside its own `edit()`. Without a handler, or when it returns `false`, this ends the
program. One block over 2 GiB, or blocks of one `edit()` that together exceed 2 GiB - 8, end the program without asking.

What the content gives up is used again by what comes later, so most changes leave the message as large as it was. The content
is laid out again when more than three quarters of the message are not in use at the end of an `edit()`. `borrow()` and `next()`
do it when more than a quarter is not in use, or an eighth that is at least 1 KB, because these bytes would be sent. A buffer
that has grown gets a little more than it needs; `reserve(bytes)` gives a message exactly this room. A list that is emptied keeps
a small block, and one that is full gets no extra room when the content is laid out again.

The first `edit()` of an empty buffer takes about 1 KB, or what the record needs if that is more. A program with very many
smaller objects calls `reserve()` before it, with their usual size.

In the image each list that an `edit()` made has 8 bytes in front of it, for the number of elements that it has room for. An
object with many small lists that is sent often as an image is smaller after `pack()` and `load()`, once, when it is complete.

Only containers that grow inside the function of an `edit()` or `transact()`, and what `XWriter` saves, ask the handler. All
other calls report `no_memory`: the first block of an empty buffer, before the function runs; `borrow()`, `next()`, receiving,
`copy_from()`, `reserve()`. An `edit()` that gets no memory at its end leaves the content in pieces and returns `ok`.

### Messages exchanged with players

`XBUFFER_CLIENT_MESSAGE` marks a type for which all bytes that the content gives up are zeroed at once: freed blocks, removed
elements, shortened tails. No form of such a message contains anything but its content. Its records have no padding, which is
checked at compile time; between the key and the value of an `XMap` entry there can be some, which the library keeps at 0.
Types that come from players are marked too, because they may be sent on.

In the records of other messages padding goes along as the program left it, in every form. Two messages with the same content can
differ there.

Two programs understand each other when only one of them has the mark, so a type can get it later. An image from a program
without the mark can still contain removed content. A program with the mark therefore lays the content out again in `load()` and
`commit()`: `size_bytes()` can then be smaller than the message, and `no_memory` is possible. After an `apply()` it is `borrow()` or
`next()` that does so. `view()` only reads.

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
| 6 | only untrusted: in the header the bit `CLEAN` is set, and `dead` and `free` are 0 | `not_compact` |
| 7 | only untrusted: the content, by walking through it | `damaged`, or `not_compact` for a block with room to spare. With several faults either is right |
| 8 | there is memory for the content | `no_memory` |

`load()` copies, so its bytes can start anywhere. An untrusted message is checked as a whole before the target changes.

A `view()` on an untrusted link takes messages that `load()` refuses. It checks that every block lies in the message, that all
blocks together are not larger than the message, that texts end with a zero, and that `bool` and the flag of an `XOptional` are 0
or 1. So whatever it takes can be read completely, in a time that depends on the size of the message alone. But two lists can
share their bytes, and in a map whose keys do not ascend `find()` can miss a key that is there. Use `load()` for a message that is
kept or passed on.

Not checked are the values of enums, the bytes in an `XSpare`, and whether text is UTF-8 or contains zeros.

## Transactions

`transact(buffer, f)` calls `f(const T&, XWriter&)`. The content is const, so a write that was not named does not compile.

| Call of `XWriter` | Saves | Returns |
| --- | --- | --- |
| `write(value)` | the value and everything below it | the value, to write to |
| `append(vector)`, `insert(vector, at)` | the elements, without what is below them | the new element, `X{}` |
| `erase(vector, at)`, `erase_if(vector, predicate)` | the elements that move or go | |
| `entry(map, key)` | the entry and everything below it, or the entries that move for a new one | the value |
| `erase(map, key)` | the entries that move or go | was there an entry? |

- Every call checks the address, in release builds too: old content is saved, content that this transaction added is not, and a
  value of another buffer ends the program.
- `write(root)` is always right and saves everything.
- If the result is not `ok`, or the function throws, the image is byte for byte the one before.
- Transactions on different buffers can nest. The result of the inner one stands, whatever becomes of the outer one.
- Without memory inside the function, for new content or for what is saved, the [memory handler](#memory) is asked.

## Deltas

`XDeltaSender` keeps a copy of the content its receivers have. `next()` compares it with the image and writes the bytes that
changed; if only `XDeltaSender::transact()` changed the buffer since the last frame, it compares only the places that were
named. `XDeltaReceiver` applies the frames in order.

- One sender for one buffer and one audience. Receivers that join get `whole()`; the others do not notice.
- After `need_whole` the receiver asks the sender for `restart()` or `whole()`.
- `whole()` is the content as of the last `next()`, so before the first one, and between `restart()` and the next one, it returns
  `need_whole` itself.
- `next()` for a buffer without changes writes a frame that is `empty()`. It is not counted at either end, so it can be sent or
  not. A receiver that is up to date returns `ok` for it and changes nothing; one that missed a frame returns `need_whole`.
- The two ends may have different [versions](#evolution) of the type.
- An `XDeltaReceiver` belongs to one buffer. Anything else that gives this buffer a new [change number](#change-numbers) makes
  the next `apply()` return `need_whole`, unless the frame is whole.
- A frame has 13 to 17 bytes besides the changes, and for each block of 64 bytes with a change 2 or more besides the bytes that
  changed. Elements that move in a list or a map count as changed.

The receiver trusts the sender, but writes nothing before the whole frame was checked, in this order:

| Step | Check | Otherwise |
| --- | --- | --- |
| 1 | the frame has a complete header, and a whole one says its size | `damaged` |
| 2 | its mark, version and flags are those of a delta; in a whole frame the fingerprint is that of the type | `wrong_type` |
| 3 | not in a whole frame: stream, number and the change number of the buffer are the expected ones | `need_whole` |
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
struct PlayerV1 { std::uint64_t id; xbuffer::XString name; std::uint32_t level; xbuffer::XSpare<16> rest; };
struct PlayerV2 { std::uint64_t id; xbuffer::XString name; std::uint32_t level; std::uint32_t guild; xbuffer::XSpare<12> rest; };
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
`view_fixed<Link, T>(message)` returns the value where it lies in the message. [FORMAT.md](FORMAT.md#fixed-messages) has the bytes.

`view_fixed()` returns null if the message does not have `fixed_size<T>` bytes, does not start at a multiple of 8, or has another
header. On an untrusted link it also returns null if a `bool` is neither 0 nor 1, an `XOptional` without a value is not all 0, or
there is something in the padding: it takes only what `write_fixed()` can write. Versions of a record read each other's messages
by the rules of [Evolution](#evolution). There is no conversion for big-endian hosts; both functions do not compile there.

## Big-endian hosts

The numbers of a message have their lowest byte first. A host with the highest byte first, such as IBM Z, keeps the numbers in
its buffers in its own order, so a program reads and writes them as anywhere, and what `pack()` and `borrow()` give it has that
order too. Such a program links `XBuffer::big_endian`, without which nothing compiles there, and converts on the way:

```cpp
std::string message;
if (buffer.pack(message) && xbuffer::to_little_endian<Unit>(message)) {
    send(message);
}

const xbuffer::XReceiver<xbuffer::XLink::untrusted> receiver(limit);
xbuffer::XStatus status = xbuffer::to_host_order<Unit>(receiver, message);
if (status) {
    status = receiver.load(buffer, message);
}
```

- Both calls convert the bytes where they are, at any address and without memory. On all other hosts they do nothing and return
  `ok`, so one source serves both.
- What `borrow()` gives lies in the buffer. It is copied, and the copy is converted.
- `to_host_order()` comes before `load()`, `view()` and `commit()`, with the same receiver. It writes nothing outside the message,
  whatever has arrived. If it does not return `ok`, the message is refused with the code that `load()` has for it on other hosts,
  and its bytes are of no use any more; otherwise the receiver goes on with its checks. On a trusted link it returns `damaged` for
  an image in which a block or a free block is not inside the message.
- A message that was not converted is one of another type: `wrong_type` from the receiver, and from the conversion if it is
  called twice.
- Converted are the numbers of the content and what the library needs to find it. The bytes of an `XSpare`, of padding and of free
  blocks stay as they are. So an older version of a type hands on fields that it does not know, and two programs on such hosts
  that exchange messages without the conversion need the same version. Messages are stored after `to_little_endian()`.
- [Deltas](#deltas) take no call: the frames are the same on every host, and `XDeltaSender` and `XDeltaReceiver` convert a copy
  of the content by themselves. So on such a host `apply()` needs memory too, where the content has its old size, and `next()`
  compares all of it after a transaction. A frame from there has a few more bytes: numbers in blocks that became free count as
  changed. A frame after which a block would not be inside the message is `damaged`.
- Fingerprints and the [handshake](#handshake) are the same on all hosts. [Fixed messages](#fixed-messages) are not converted.

## Platforms

GCC 13, Clang 18, Apple clang 21 and MSVC 19.44 or newer, clang-cl, MinGW-w64 GCC and the NDK's Clang, as C++20 or later; 64-bit
and 32-bit hosts with the lowest byte first, and [others](#big-endian-hosts) with GCC or Clang (tested on s390x); with or
without exceptions and RTTI. `pack()` writes the same bytes on all of them, there after the conversion, and each takes what
`borrow()` sends on any other.

- 32-bit x86 on Linux needs `-malign-double`; `-msse2 -mfpmath=sse` keeps the results of floating-point sums the same as
  elsewhere.
- MSVC needs `/Zc:preprocessor`. The CMake targets set it.
- C++26 reflection needs GCC 16 with `-std=c++26 -freflection`, or the P2996 Clang. The target `XBuffer::reflection` exists in
  builds with `XBUFFER_CXX_STANDARD=26`. The description, the fingerprint and the messages are those of the `XBUFFER_RECORD`
  lines, so the two ends of a link choose for themselves.
- MinGW-w64 GCC before 16 frees the `thread_local` variables of a thread before it runs their destructors
  ([GCC bug 80816](https://gcc.gnu.org/bugzilla/show_bug.cgi?id=80816)): clear such a buffer before its thread ends.

## Settings

| Macro | Values | |
| --- | --- | --- |
| `XBUFFER_DEBUG` | 0, 1 | wrong use is reported where it happens. 1 by default without `NDEBUG` or with AddressSanitizer |
| `XBUFFER_SHARED_SCOPES` | 0, 1, 2 | for an `edit()` that is opened in one shared library and grows containers in another: 2 in the library that exports the list of open scopes and has `XBUFFER_DEFINE_SHARED_SCOPES` in one source file, 1 in the others |
| `XBUFFER_BIG_ENDIAN` | defined by `XBuffer::big_endian` | the program converts its messages, so the headers compile on a [big-endian host](#big-endian-hosts) |

All files of a program or library use the same values. Different ones do not link, except with Apple's linker, which does not
notice.

With `XBUFFER_DEBUG` the program ends with a message on:

- a buffer that is changed inside its own `read()`, and `load()` of bytes that lie in the target;
- `edit()` calls that end in another order than they began: `longjmp()` out of one, or a coroutine that went on in another thread;
- a `transact()` that leaves a map out of order, or a list that a write to an element that is gone has damaged.

An image from a trusted link in which a block, a flag, a final zero or the order of the keys is wrong is `damaged`: otherwise
nobody looks at that. And three things are said once, on stderr, because they need not be a mistake: a container that takes 16
times the limit of its buffer, for which `try_resize()` is the better call if the count came from outside, `pack()` of records with
padding, and a call of `XWriter::write()` that saves more than 16 KB.

With AddressSanitizer in addition, references that a change has ended are reported in the line that uses them: into what a
container gave up, to entries of a map after a key has come or gone, and all references after the `edit()` and the bytes of
`borrow()` after the next one. For that the memory of a scope is not used again before its end (up to 64 MB), and after each
`edit()` the message moves to another block. This takes time and memory.

## What does not compile

The cases of [tests/api/refused.cpp](../../tests/api/refused.cpp) show it, each with the error it gives. For a message type: an
`XBUFFER_RECORD` line that leaves out, repeats or reorders fields; records with base classes, bit-fields, packing or fields with
their own `alignas`; records that contain themselves; `std::array<T, 0>`; padding in the records of a marked type; keys with
padding or with fields that are no keys; an `XSpare` that is not a direct field of a record; default values that are not
constants; a version of a record that breaks a rule of [Evolution](#evolution); a fixed message with containers.

## Hooks

What the core offers to extensions, in `image.hpp`, `type.hpp`, `format.hpp` and `walk.hpp`, all in the namespace
`xbuffer::image`:

| Hook | Used by |
| --- | --- |
| `Type`, `Field`, `Message` and `type_of<T>()`: the description, a constant in C++ | reflection fills it; big endian, C#, fixed messages, the handshake, evolution, debuggers read it |
| `EVOLVES_FROM<T>`: which fields the fingerprint covers | evolution |
| `buffer_of()`, `bytes_of()`, `lay_out()`, `open_image()`, `open_same_image()`, `image_written()`: the image, to read and to write | delta, big endian |
| `message_of()`, `fingerprint_of()`: which message a buffer holds | delta, C# |
| `change_of()`: the same number means the same bytes; every change gives a new one, unique in the process | delta |
| `load()`, `prepare()`, `commit()`, `clear()`, `reserve()`, `copy()`, `pack_into()` without a C++ type | C#; `copy()` also big endian |
| `begin()`, `end()`, `give_up()`: a scope without a C++ function around it, with a `Held` for one that can be put back. `EndReport` says which old bytes the core wrote at the end, and whether it laid the content out again | transactions, delta, C# |
| `place_of()`, `compact_size()` | transactions |
| `Head`, `State`, `Room`, `Header`, signposts and free blocks in `format.hpp`; `inspect_header()`, `inspect_head()` in `walk.hpp` | big endian |
| `inspect_flag()`, `inspect_gap()` in `walk.hpp` | fixed messages |
| `Edit`, `Transaction`, `DeltaSender`, `DeltaReceiver`: the calls without the type of the message | the headers themselves, C# |

The containers have no hook that runs on a write.

A program whose types the C++ compiler never sees, as a client in C#, describes them at run time. `ext/untyped.hpp` makes from
a `Type` the tables that the compiler makes from a C++ type: `make_type()` for each type, `make_message()` for a message. With
such a table a `Buffer` is packed, copied, laid out and compared by the same functions as any other; `load()` and `commit()` with
a `Care` say how much of a message is looked at. `ext/untyped_content.hpp` changes the containers. It follows the templates in
`content.hpp`, `vector.hpp` and `map.hpp` step by step, and `tests/public/test_untyped.cpp` holds the two against each other:
**whoever changes when a container grows, gives back or gets signposts changes it in both places**.

A scope with a `Held` can be put back:

- Until `end()` the core writes no byte that was in the message before, except in the containers that the caller changes: their
  heads, their elements, and the 8 bytes with the capacity in front of the elements. The caller keeps a copy of what it is going
  to change, puts it back, and calls `give_up()`: then every byte, the free blocks and the number of the last change are as they
  were.
- What the scope gives up stays as it is until `end()`. So such a scope needs more memory than an `edit()`.
- If the content is in pieces at the end, it is laid out in another block. Without memory for that `end()` returns `no_memory`,
  the scope stays open, and the caller has to put it back.
- `edit()`, `borrow()`, `load()` and all other calls that change the buffer return `busy` as long as it is open.

`open_image()` gives the memory for a message of a known size. Whoever writes it, the header too, calls `image_written()`, and
says there whether the header has the flag `CLEAN`: a marked type without it is laid out again before it is sent. For a message
that keeps its size `open_same_image()` does it without a check, and `image_written()` is only needed if the header changed.
