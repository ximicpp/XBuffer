# XBuffer in C# (experimental)

.NET programs read, change and send the messages of C++ programs in place: no serialization step, no objects for the
content, no garbage. The bytes are the C++ ones, so the server needs no change.

```csharp
static readonly XReceiver FromServer = new XReceiver(XLink.Trusted, limit: 1 << 20);

using var buffer = new XBuffer<WorldView>();                    // keep it, use it for every message

if (FromServer.Load(buffer, bytes) != XError.Ok) return;        // nothing is decoded
foreach (Unit unit in buffer.Root.units) Show(unit);

buffer.Edit(world => {                                          // the only place where the content changes
    world.tick += 1;
    Unit mine = world.units.Add();
    mine.name.Set("Archer");
});
socket.Send(buffer.Borrow());                                   // the message as it lies there
```

## 1. Install

`dotnet pack csharp/XBuffer` makes the package `XBuffer`; `.github/workflows/native.yml` makes one with the native library for
Windows x64 and x86, macOS 12+, and Linux x64 and arm64 with glibc 2.28+. The project that uses it needs
`<AllowUnsafeBlocks>true</AllowUnsafeBlocks>`. It is built for netstandard2.1 and tested on .NET 11. For another platform build
[csharp/native](../csharp/native) with CMake; it is tested on Android and iOS, but no .NET app has been tried there.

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
| `bool` | `bool`, or `XBool` in structs and lists |
| Record without strings and containers | A struct: read it, change the copy, assign it back. `Item.Default` has the values that a new one has in C++ |
| Record with strings or containers, and every root | A view: its properties read and write the buffer |
| `XString`, `XVector`, `XMap`, `XOptional` | The same names; `XVectorOf`, `XMapOf` and `XOptionalOf` hold views, `XStringMap` and `XStringMapOf` have string keys |
| `std::array` | `XArray<T>` or `XArrayOf<V>`; a struct of its own inside a struct |
| `XSpare<N>` | Nothing; the bytes are kept |

`XBUFFER_CSHARP_NAME(game::Pair<int>, "IntPair")` renames a type, which templates need. `XBUFFER_CSHARP_ENUM(Region, east, west)`
lists enum values that the generator does not find: those outside -128 to 127, or 0 to 255 without a sign. The keys of a map
are integers, enums or strings.

## 3. Read

`buffer.Root` and every string, list, map and record with containers in it is a **view**: a small value that names a place in
the buffer. **It is valid until the buffer changes: until the next `Edit`, message or delta.** After that it throws
`InvalidOperationException`; take it from `Root` again.

- `list[i]` and `map[key]` of plain values are copies. `list.Span` is the fastest loop.
- A string has `Utf8`, which makes no garbage, and `ToString()`. The keys of string maps can be either.
- A `foreach` over a map comes in the order of the keys.
- `map[key]` throws if the key is not there; `TryGetValue` asks.

## 4. Change

`buffer.Edit(root => ...)` is the only place where the content changes, as `edit()` in C++. Take views from the root that it
passes: those from before the `Edit` are invalid, and those from inside end with it. Put changes that belong together into one
`Edit`: the message is tidied up once, at its end.

- **When a list or map gets or loses elements, the views of its elements end**; take them from it again. `Add`, `Insert`,
  `GetOrAdd` and `Emplace` return the new element. In a development build a view that has ended throws. Otherwise it is not
  noticed, and reads and writes what lies there now, as a reference in C++ does.
- `world.units[3].hp = 7` does not compile (CS1612). Write `var unit = world.units[3]; unit.hp = 7;`.
- Write plain values of a list with `list.Set(i, value)`, or many with `Assign`, `AddRange` and `EditSpan`.
- New elements have the values that C++ gives them, also where these are not 0.
- `to.CopyFrom(from)` copies the content of a view, also from another buffer.
- `Edit(state, static (root, state) => ...)` makes no garbage; a lambda that captures variables makes some.
- `Edit` returns `XError.OverLimit` if the message is larger than the limit of the buffer. The change is done all the same. If
  the function throws, what it has changed until then stays: C# has no transactions.

## 5. Send and receive

| Call | What it gives | For |
| --- | --- | --- |
| `buffer.Pack()`, `TryPack(span, out n)` | the compact form: the smallest, without anything that was removed | players, storage, everybody who does not trust the sender |
| `buffer.Borrow()` | the message as it lies in memory, without a copy | receivers that trust the sender |

Both spans are valid until the buffer changes, the first one also only until the next `Pack`.

An `XReceiver` says who sends and how large a message may be. `XLink.Untrusted` checks every byte and takes only the compact
form; `XLink.Trusted` looks at the header, for your own servers. Read files as `Untrusted`. A message that is refused changes
nothing. To save the copy, let the network write into a buffer:

```csharp
if (receiver.Prepare(buffer, length, out Span<byte> room) != XError.Ok) return;    // compares with the limit first
ReadExactly(socket, room);
if (receiver.Commit(buffer, length) != XError.Ok) return;
```

`XHandshake` finds out at login whether both ends know the same messages, with the same bytes as `handshake_hello()` in C++:

```csharp
static readonly XHandshake Handshake = new XHandshake().Add<WorldView>().Add<PlayerState>();

socket.Send(Handshake.Hello());
if (Handshake.Check(theirHello, out string[] different) != XError.Ok) return;
```

## 6. Deltas

`XDeltaSender<R>` sends the bytes that changed since its last frame, `XDeltaReceiver<R>` applies them, in order. C++ and C# use
the same frames, for links that trust the sender.

```csharp
using var sender = new XDeltaSender<WorldView>();               // one per buffer and audience
socket.Send(sender.Next(world).Bytes);                          // the first one is the whole message

var receiver = new XDeltaReceiver<WorldView>();                 // one per buffer
XError error = receiver.Apply(view, frame, limit);
```

`XError.NeedWhole`: a frame is missing, or something else has changed the buffer. The sender calls `Restart()`, and its next
frame is whole. `sender.Whole()` is for a receiver that joins, and the others do not notice.

## 7. Share a buffer with C++

If C# and C++ run in one process, as when the rules of a game are in C# on top of a C++ library, both can work on the same buffer
in the same memory: no copy, and no message between them. C++ owns the buffer, as an `XShared<T>` in place of an `XBuffer<T>`, and
C# attaches to it. [examples/shared](../csharp/examples/shared) is a whole program.

```cpp
#include <xbuffer/ext/share.hpp>                                // XBuffer::share

static xbuffer::XShared<WorldView> world;

extern "C" void* game_world() { return world.handle(); }
extern "C" void game_tick() {
    world.edit([](WorldView& w) { ++w.tick; });                 // edit() and read() as with an XBuffer<T>
}
void send() {                                                   // all else: use() passes the XBuffer<T>
    world.use([](xbuffer::XBuffer<WorldView>& buffer) { sender.next(buffer, frame); });
}
```

```csharp
using var world = XBuffer<WorldView>.Attach(game_world());      // Dispose lets go of it; the buffer stays with C++

world.Edit(w => w.units.Add().name.Set("Archer"));              // everything works as with a buffer of C#
game_tick();
Show(world.Root.tick);
```

- **A change of C++ ends the views of C#**, as an `Edit` does: after a call of C++ that changes the buffer take them from `Root`
  again. An old view throws. `read()` in C++ ends nothing.
- **One side can call the other in the middle of a change.** An `edit()` of C++ inside an `Edit` of C# is a part of it, and the
  other way round. The views of the `Edit` stay valid then, but when C++ adds or removes elements, take those of that list again:
  here `XChecks` does not notice it. Sending, `Clear` and receiving are `Busy` until the outer change ends, and so is an `Edit`
  inside a `transact()`.
- Both sides share the change number, so an `XDeltaSender` on either side sends what both have changed.
- **One thread at a time**, C++ and C# together. If they run in different threads, a lock hands the buffer over. While nobody
  changes it, any number of threads on both sides may read it.
- An `XShared<T>` stays where it is. For many of them use a `std::unique_ptr`, a `std::deque` or a node-based map. When C++
  destroys it, the views and the `XBuffer<T>` of C# throw; inside an `Edit` of C# the program ends with a message.
- C# can attach to one buffer more than once. Attaching and `Dispose` count as changes for the rule about threads.
- The C++ program and the native library `xbuffer_core` must be of the same version, or `Attach` throws. Their compilers and
  build settings can differ, except for AddressSanitizer: both or none.

An `Edit` that only writes values makes no native call here either. A call of C++ costs more than such a write: let one call do
the work for many units, or put many calls into one `Edit`.

## 8. Memory and errors

- `Dispose` buffers and senders; there is no finalizer. A buffer belongs to one thread at a time; while nobody changes it, any
  number of threads may read it.
- Receiving returns an `XError`, with the names and numbers of `XErrc` in C++. A call that is not expected to fail, as for lack
  of memory, throws `XBufferException`, and wrong use throws `InvalidOperationException`.
- `XChecks.Enabled`, on in debug builds, ends views inside an `Edit` as described above, looks through the messages of trusted
  senders, and reports buffers that were not disposed. Set it before the first buffer. Do not measure with it.

C# has no transactions, no fixed messages, and no maps with records, `float` or `bool` as keys.
