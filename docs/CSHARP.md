# XBuffer in C# (experimental)

.NET programs read, change and send the messages of C++ programs in place: no serialization step, no objects for the
content, no garbage. The bytes are the C++ ones, so the server needs no change. C# and C++ in one process can also work on
[one message](#9-one-message-with-c).

```csharp
static readonly XReceiver FromServer = new XReceiver(XLink.Trusted, limit: 1 << 20);

using var buffer = new XBuffer<WorldView>();                    // keep it, use it for every message

if (FromServer.Load(buffer, bytes) != XError.Ok) return;        // nothing is decoded
WorldView world = buffer.Root;
foreach (Unit unit in world.units) Show(unit);

world.tick += 1;                                                // fields are references into the message
world.units[3].hp -= 5;
Unit mine = world.units.Add();
mine.name.Set("Archer");
socket.Send(buffer.Borrow());                                   // the message as it lies there
```

## 1. Install

`dotnet pack csharp/XBuffer` makes the package `XBuffer`; `.github/workflows/native.yml` makes one with the native library for
Windows x64 and x86, macOS 12+, and Linux x64 and arm64 with glibc 2.28+. It needs .NET 11, and the project that uses it
`<AllowUnsafeBlocks>true</AllowUnsafeBlocks>`. For another platform build [csharp/native](../csharp/native) with CMake; it is
tested on Android and iOS, but no .NET app has been tried there.

## 2. Generate the C# types

Your C++ headers stay the only definition of the messages. A small program writes their C# code
([example](../csharp/examples/world/generate.cpp)):

```cpp
#include "messages.hpp"             // your types, with their XBUFFER_RECORD lines
#include <xbuffer/ext/csharp.hpp>

int main(int, char** argv) {
    return xbuffer::csharp::generate<WorldView, PlayerState>(argv[1], {.name_space = "Game"});
}
```

Commit the file it writes, and run the program in the C++ build, so that a type and its C# code change together. What it cannot
write it reports by name.

| C++ | C# |
| --- | --- |
| Integers, `float`, `double`, enums | The C# type of the same size; `char` and `std::byte` are `byte` |
| `bool` | `XBool`, which converts to and from `bool` |
| Record without strings, containers, `XOptional` and padding | A struct. `Item.Default` has the values that a new one has in C++ |
| Any other record, and every root | A view |
| `XString`, `XVector`, `XMap`, `XOptional` | Views of the same names; `XVectorOf`, `XMapOf` and `XOptionalOf` hold views, `XStringMap` and `XStringMapOf` have string keys |
| `std::array` | A struct `int_x4` with an index, `Length` and a conversion to `Span<int>`; `XArrayOf<V>` if its elements are views |
| `XSpare<N>` | Nothing; the bytes are kept |

`XBUFFER_CSHARP_NAME(game::Pair<int>, "IntPair")` renames a type, which templates need. `XBUFFER_CSHARP_ENUM(Region, east, west)`
lists enum values that the generator does not find: those outside -128 to 127, or 0 to 255 without a sign.

## 3. Read and change

`buffer.Root` and every string, list, map, optional and record with one of them in it is a **view**: a small value that names a
place in the message. Pass it by value; what it changes is in the message. A field of a plain type is a `ref` to that place:

```csharp
hero.hp = 7;  hero.pos.x += 1;  world.units[3].hp -= 5;         // all of them change the message
hero.name.Set("Ada");  hero.price.Set(5);  hero.price.Value += 1;  hero.price.Reset();
world.scores[2] += 1;  foreach (ref int score in world.scores) score = 0;
world.gold.GetOrAdd(id) += 10;                                  // a new entry if there is none
```

- `list.Span` is the fastest loop, `AddRange`, `InsertRange` and `Assign` the fastest way to write many plain values.
- `Add`, `Insert`, `GetOrAdd` and `Emplace` return the new element of a list, map or optional of views. New elements have the
  values that C++ gives them, also where these are not 0.
- `map[key]` throws `KeyNotFoundException` if there is no such key; `TryGetValue` asks. A `foreach` comes in the order of the
  keys, which can be integers, enums, strings, or records of integers and enums.
- A string has `Utf8`, which makes no garbage, and `ToString()`. Keys can be given either way.
- `to.CopyFrom(from)` copies the content of a view, also from another buffer.

## 4. When views and references end

As in C++ ([docs/DESIGN.md](DESIGN.md#when-references-end)):

1. **A call for the whole message ends all of them**: `Borrow`, `Tidy`, `Clear`, `Reserve`, `CopyFrom`, `Load`, `Prepare`,
   `Commit`, `Next`, `Apply` and `Dispose`, and `Transact` when it begins and when it ends. `Pack` and `SizeBytes` do not. Take
   the views from `Root` again.
2. **An element ends when its own list or map takes it away or has to move it**: when elements in front of it come or go, or the
   list has to grow. Views and references of everything else stay valid.

A view that has ended by rule 1 always throws `InvalidOperationException`. One that has ended by rule 2 throws in a development
build ([`XChecks`](#10-memory-errors-and-checks)); otherwise it reads and writes what lies there now.

**A `ref` or a `Span` that you hold is not looked at again.** C# takes the left side of an assignment before it works out the
right one:

```csharp
units[0].hp -= Spawn(world);                  // wrong if Spawn() adds a unit: hp is written to the old place
int damage = Spawn(world);                    // right
units[0].hp -= damage;
```

In a development build the next call of rule 1 looks whether something was written to a place that nobody uses any more, and
ends the program with a message.

## 5. Send and receive

| Call | What it gives | For |
| --- | --- | --- |
| `buffer.Pack()`, `TryPack(span, out n)` | the compact form: the smallest, without anything that was removed | players, storage, everybody who does not trust the sender |
| `buffer.Borrow()` | the message as it lies in memory, without a copy | receivers that trust the sender |

The first span is valid until the next `Pack`, the second until the next change. `BorrowMemory()` is for `Socket.SendAsync()`,
which takes no span. A program that only packs calls `Tidy()` once after each round of changes: it takes out what was removed.

`new XBuffer<R>(limit)` limits what is sent, not what is changed: a message above it throws `XBufferException`, and `TryBorrow`
and `TryPack` return `XError.OverLimit` together with the bytes.

An `XReceiver` says who sends and how large a message may be. `XLink.Untrusted` checks every byte and takes only the compact
form; `XLink.Trusted` looks at the header, for your own servers. Read files as `Untrusted`. A message that is refused changes
nothing. To save the copy, let the network write into a buffer; `PrepareMemory` is for `Socket.ReceiveAsync()`:

```csharp
if (receiver.Prepare(buffer, length, out Span<byte> room) != XError.Ok) return;    // compares with the limit first
ReadExactly(socket, room);
if (receiver.Commit(buffer, length) != XError.Ok) return;
```

## 6. Transactions

`Transact` keeps all that a function changes, or nothing: if it returns false or throws, or if the message has become larger than
its limit, everything is as before. Nothing has to be named, and C++ code that the function calls belongs to it too.

```csharp
bool bought = player.Transact((item, price), static (p, order) => {
    p.gold -= order.price;
    p.items.GetOrAdd(order.item) += 1;
    return p.gold >= 0;
});
```

- `Transact(state, static (p, state) => ...)` makes no garbage; the state can be a tuple or a span. `Transact(p => ...)` makes an
  object for what it captures.
- False says that the function did not want it. An exception of the function goes on to the caller, and a message above its limit
  throws `XBufferException`. `TryTransact` returns an `XError` for all but the first: `Ok`, `Refused`, `OverLimit`, `NoMemory` or
  `Busy`.
- The function gets the root. Inside it, all calls that end views are `Busy`, and so are `Pack`, `Dispose` and another `Transact`
  of this buffer. Other buffers can have their own.
- A small one takes some tens of nanoseconds, whatever the size of the message. What the function looks at is saved, also if it
  only reads it, and each access takes some nanoseconds. So search first, and then change in the transaction what you have found.
  Only one thread may use the buffer meanwhile.

## 7. Deltas

`XDeltaSender<R>` sends the bytes that have changed since its last frame, and `XDeltaReceiver<R>` applies the frames in their
order. The frames are those of C++. They are for **trusted links only**, such as those between your servers:

```csharp
using var sender = new XDeltaSender<WorldView>();               // one per buffer and audience
socket.Send(sender.Next(world).Bytes);                          // the first frame is the whole message

var receiver = new XDeltaReceiver<WorldView>();                 // one per buffer
if (receiver.Apply(view, frame, Limit) != XError.Ok) AskForWhole();
```

- `sender.Whole()` is for a receiver that joins. If one returns `NeedWhole`, it has missed a frame, or its buffer was changed: the
  sender calls `Restart()`, and the next frame is whole.
- **Only read the buffer of a receiver.** With `XChecks` a program that has written into it ends with a message.
- `Next` of a buffer that was not touched since the last one takes some nanoseconds. Otherwise it compares the whole message,
  about a microsecond for 48 KB. After `sender.Transact(world, ...)` it compares only what that has looked at, if nobody has used
  `Root`.
- `Next` throws for a message above its limit, and the next frame is whole then. `TryNext` returns `XError.OverLimit` together with
  the frame, which counts.

## 8. Handshake

`XHandshake` finds out at login whether both ends know the same messages, with the same bytes as `handshake_hello()` in C++:

```csharp
static readonly XHandshake Handshake = new XHandshake().Add<WorldView>().Add<PlayerState>();

socket.Send(Handshake.Hello());
if (Handshake.Check(theirHello, out string[] different) != XError.Ok) return;
```

## 9. One message with C++

C++ code in the same process can read and change the same message: no copy, and nothing to synchronize
([example](../csharp/examples/shared)). The side that makes the message owns it:

| Made by | The other side |
| --- | --- |
| C++: `xbuffer::XShared<WorldView> world;`, used like `XBuffer<WorldView>` with `(*world)->tick` | `XBuffer<WorldView>.Attach(address)` with `world.address()` |
| C#: `new XBuffer<WorldView>()` | `xbuffer::XBuffer<WorldView>::from(address)` with `buffer.Address`; null if it is not that message |

- **One thread at a time changes it**, C# and C++ together. A lock, a queue, or a call from one side into the other hands it over.
- **Section 4 is the only rule**, whichever side does it: C++ may add units in a function that C# calls, and the views of C# end
  exactly when references of C++ would. After `borrow()` in C++ the views of C# throw.
- When the owner gives the message back, everything on the other side throws. Dispose an attached buffer too; it ends only that
  object.
- Both sides need the same version of XBuffer. Their compilers and settings can differ, except AddressSanitizer: both or none.
- A call into C++ costs more than a field. Let one call do the work for many units.

## 10. Memory, errors and checks

- `Dispose` buffers; there is no finalizer. A buffer belongs to one thread at a time; while nobody changes it, any number of
  threads may read it. A new buffer takes its memory with the first `Root`, which is a change.
- Receiving returns an `XError`, with the names and numbers of `XErrc` in C++. A call that is not expected to fail, as for lack
  of memory, throws `XBufferException`, and wrong use throws `InvalidOperationException`.
- `XChecks.Enabled`, on in debug builds, finds views that have ended by rule 2, also when C++ has ended them, and reports buffers
  that were not disposed. If a `ref` that has ended was written to, the next call of rule 1 finds that and ends the program. Set it
  before the first buffer. Do not measure with it.

C# has no fixed messages, and no arrays of strings or containers directly inside another container.
