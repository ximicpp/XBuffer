# XBuffer in C# (experimental)

.NET programs read, change and send the messages of C++ programs in place: no serialization step, no objects for the
content, no garbage. The bytes are the C++ ones, so the server needs no change. The API may change in a minor release.

```csharp
using var buffer = new XBuffer<WorldView>(XLink.FromServer);   // keep it, use it for every message

if (buffer.Load(bytes) != XError.Ok) return;                   // checked; nothing is decoded
foreach (Unit unit in buffer.Root.units)
    if (unit.hp < 10) unit.hp += 5;                            // writes into the message
Unit mine = buffer.Root.units.Add();                           // a view: it follows its unit
mine.name.Set("Archer");
socket.Send(buffer.Wire);                                      // ready to send as it lies there
```

## 1. Install

Take `XBuffer.VERSION.nupkg` from the files of a [release](https://github.com/ximicpp/XBuffer/releases), put it into a
folder that is a package source, and run `dotnet add package XBuffer`. The project needs
`<AllowUnsafeBlocks>true</AllowUnsafeBlocks>`.

It is built for netstandard2.1, tested on .NET 11 with the just-in-time compiler and NativeAOT, and has the native library for
Windows x64 and x86, macOS 12+, and Linux x64 and arm64 with glibc 2.28+. For another platform build
[csharp/native](../csharp/native) with CMake; it is tested on Android and iOS, but no .NET app has been tried there.

## 2. Generate the C# types

Your C++ headers stay the only definition of the messages. A small program writes their C# code
([example](../csharp/examples/world/generate.cpp)):

```cpp
#include "messages.hpp"        // your types, with their XBUFFER_RECORD lines
#include "xbuffer_csharp.hpp"  // csharp/ in a checkout, beside xbuffer.hpp when installed

int main(int, char** argv) {
    return xbuffer::csharp::generate<WorldView, PlayerState>(argv[1], {.name_space = "Game"});
}
```

Commit the file it writes, and run the program in the C++ build, so that a type and its C# code change together.

| C++ | C# |
| --- | --- |
| Integers, `float`, `double`, enums | The C# type of the same size; `char` and `std::byte` are `byte` |
| `bool` | `bool`, or `XBool` in structs and lists |
| Record without containers | A struct: read it, change the copy, assign it back |
| Record with strings or containers, and every root | A view: its properties read and write the buffer |
| `XString`, `XVector`, `XSet`, `XMap`, `XOptional` | The same names; `XVectorOf`, `XMapOf` and `XOptionalOf` hold views, `XStringSet` and `XStringMap` have string keys |
| `XVariant<Ts...>` | A struct with `IsHeal` and `AsHeal` for an alternative `Heal` |
| Array of `N` | `XArray<T>` or `XArrayOf<V>`; `int_x4` in a struct |
| `XSpare<N>` | Nothing; the bytes are kept |

`XBUFFER_CSHARP_NAME(game::Pair<int>, "IntPair")` renames a type, which templates need.
`XBUFFER_CSHARP_ENUM(Region, east, west)` lists enum values outside -128 to 127. Not supported, and reported by name:
`XHashMap`, a `bool` or a record as a key, an array of strings inside another container.

## 3. Receive

`Load(bytes)` copies a message in. To save the copy, let the network write into the buffer:

```csharp
int length = ReadLength(socket);
if (length > limit) return;                      // a client names this number: compare it first
ReadExactly(socket, buffer.Prepare(length));
if (buffer.Commit(length) != XError.Ok) return;
```

The constructor's `XLink` says who sends: `FromClient` gets the full check, your own server the header check. Read files with
`XLink.FromClient`, and keep a checksum beside them. A message of another schema gives `XError.SchemaMismatch`. To
find out at login, compare `XBuffer<WorldView>.SchemaHash` with `wire_schema_hash_v<WorldView>()` on the server.

## 4. Read and change

`Root` and every record, string and list in it is a *view* that names a place in the buffer.

- A view follows its element while others come and go. When its element is removed, the content is replaced or the buffer
  is disposed, it throws `InvalidOperationException`. Take views of elements from `Root` again instead of keeping them for long.
- `buffer.Root.tick = 7` does not compile (CS1612). Write `var world = buffer.Root; world.tick = 7;`.
- A `foreach` may change the buffer. Over records, strings and lists it visits the elements that were there when it began.
- `list[i]` of a plain value is a copy; write with `list.Set(i, value)`. `list.Span` is the fastest loop, valid until
  something is added or removed anywhere in the buffer.
- **What C# creates is all zero bytes**, also where the C++ type has another default. The generated code marks such fields.
- A string has `Utf8` and `ToString()`; keys of string maps can be either.

## 5. Send, and follow what changed

`Wire` is the message, valid until the buffer changes. `SaveDelta(baseline)` gives what changed since the last call with that
baseline, and the receiver calls `ApplyDelta`. After `XError.DeltaBaseMismatch` the sender calls `baseline.Reset()`. C# and
C++ use the same deltas ([DELTA_SYNC.md](DELTA_SYNC.md)). They come from a server: a buffer made with `XLink.FromClient`,
or with `Create()`, throws.

A message can carry bytes of removed elements and of earlier messages. Call `Relayout()` before sending to a receiver that
must not see them; `XBUFFER_CLIENT_VISIBLE` has no effect in C#.

A client can ask which elements the deltas changed:

```csharp
while (NextDelta(out var bytes))                               // all that arrived since the last frame
    if (client.ApplyDelta(bytes) != XError.Ok) return AskForNewStream();
var world = client.Root;
foreach (int i in client.Changed(world.units))                 // positions, ascending
    Refresh(i, world.units[i]);
if (client.HasChanged(world.title)) ShowTitle(world.title);
client.ClearChanges();                                         // all shown: start again from here
```

Whatever has another value than at the last `ClearChanges()` is reported, and sometimes a little more. Everything counts as
changed before the first `ClearChanges()` and after a whole message. Compare `Count` to notice removed elements. A
plain field is no view: compare its value.

## 6. Memory and errors

- `Dispose` buffers and baselines; there is no finalizer. A buffer belongs to one thread at a time, also for reading.
- A change beyond the maximum capacity throws `XBufferException` and leaves the buffer usable. The maximum is 64 MiB, or 16 MiB
  in a 32-bit process, unless the constructor gets another.
- `Relayout()` removes free space, `ShrinkToFit()` gives memory back.
- `XChecks.Enabled`, on in debug builds, checks every message fully and reports buffers that were not disposed. Do not
  measure with it.

C# has no transactions, `XHashMap`, shared deltas, fixed-size messages or handshake: send C# clients ordinary messages
or deltas.
