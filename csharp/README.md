# XBuffer for C#

Reads and changes XBuffer messages in place from C#: Unity clients and .NET programs exchange the
same wires with C++ servers, with no serialization step and no garbage.

**Status: in development.** Everything is here except ready-made native libraries and packages, which
follow; until then you build the core with CMake. The API may change until then. The speed in Unity
players (IL2CPP) has not been measured yet.

```csharp
using var buffer = new XBuffer<WorldView>(XLink.FromServer);   // keep it, use it for every message

if (buffer.Load(bytes) != XError.Ok) return;                   // checked; nothing is decoded
foreach (Unit unit in buffer.Root.units)
    if (unit.hp < 10) unit.hp += 5;                            // writes into the message
Unit mine = buffer.Root.units.Add();                           // a view: it follows its element
mine.name.Set("Archer");
socket.Send(buffer.Wire);                                      // ready to send as it lies there
```

## How it fits together

| Part | Where |
| --- | --- |
| The C++ message types: the only source | your own headers |
| The generator: writes their C# code | [`xbuffer_csharp.hpp`](../xbuffer_csharp.hpp), at the repository root with the other headers |
| `XBuffer<R>`: receives, changes and sends; views (`XString`, `XVector<T>`, `XMap<K, T>`, ...) read and write fields in it | [`com.ximicpp.xbuffer/Runtime`](com.ximicpp.xbuffer/Runtime) |
| The native core: grows containers, checks messages, makes and applies deltas. One library for all message types, built from the C++ headers | [`native`](native) |
| The same sources as a .NET library (netstandard2.1, C# 9) | [`nuget/XBuffer.csproj`](nuget/XBuffer.csproj) |

## Generating the C# code

One small C++ program per project, built with any supported compiler:

```cpp
#include "messages.hpp"        // your types, with their XBUFFER_RECORD lines
#include "xbuffer_csharp.hpp"

int main(int, char** argv) {
    return xbuffer::csharp::generate<WorldView, PlayerState>(argv[1], {.name_space = "Game"});
}
```

It writes one file with these root types and every type they use, the same text with every compiler,
and leaves a file that is up to date alone. Field names stay as they are in C++.
[`tests/messages.hpp`](tests/messages.hpp) has every kind of field;
[`tests/Messages/Messages.g.cs`](tests/Messages/Messages.g.cs) is what comes out.

| C++ | C# |
| --- | --- |
| Integers, `float`, `double`, enums | the C# type of the same size; `char` and `std::byte` are `byte` |
| `bool` | `bool` in a record that is read in place, `XBool` (converts to and from `bool`) in structs and lists |
| Record without containers | a struct: read it, change the copy, assign it back |
| Record with strings or containers, and every root | a view: its properties read and write the buffer |
| `XString`, `XVector<T>`, `XSet<K>`, `XMap<K, T>` | `XString`, `XVector` / `XVectorOf`, `XSet` / `XStringSet`, `XMap` / `XMapOf` / `XStringMap` / `XStringMapOf`; the `Of` types hold views |
| `XOptional<T>` | `XOptional<T>`, or `XOptionalOf<V>` for a view |
| `XVariant<Ts...>` | a struct with `IsHeal` and `AsHeal` for an alternative `Heal`, and a conversion from it |
| Array of `N` | `XArray<T>` / `XArrayOf<V>` in a view, a struct with an indexer (`int_x4`) in a struct |
| `XSpare<N>` | nothing; the bytes are kept |

A C# type has the last part of its C++ name. `XBUFFER_CSHARP_NAME(game::Pair<int>, "IntPair")` gives
it another one, which templates and two types with the same last part need. The generator finds
the names of enum values from -128 to 127 (0 to 255 when unsigned); `XBUFFER_CSHARP_ENUM(Region, east, west)`
lists the values of an enum that has others.

What C# cannot have is reported with the type and the field, and no file is written: `XHashMap`, a
`bool` or a record as a key, an enum of plain `char`, an array of strings inside another container.

## Using it

- **Receive** with `Load` (copies the bytes) or with `Prepare` and `Commit` (the network writes into the
  buffer itself). Both return an `XError`, the C++ `XErrc` by name and number. The constructor's `XLink` says
  who sends: a message from a client gets the full check, one from your own server the header check.
- **Read and change** through `Root`. Records, strings and lists are views of 16 bytes, not objects. A view
  follows its element when the buffer grows or other elements come and go; it throws
  `InvalidOperationException` once its element is removed, the content is replaced or the buffer is disposed.
  Assign fields of a variable: `var world = buffer.Root; world.tick = 7;` (C# refuses
  `buffer.Root.tick = 7` with CS1612; nothing would be lost, it only looks like a copy).
  Elements that are plain values are copies: `list.Set(i, value)` writes one, `list.Span` reads and writes
  many, but only until the buffer changes next.
- **Send** `Wire`, or `SaveDelta(baseline)` for what changed since the last delta; `ApplyDelta` takes it in.
- **Dispose** the buffer. There is no finalizer. One thread at a time, as in C++.
- **`XChecks.Enabled`** is on in the Unity editor, in development players and in .NET debug builds: every
  message gets the full check, so does what you are about to send, and buffers that were never disposed are
  reported. It costs time: measure without it.
- A change that exceeds the maximum capacity throws `XBufferException` and leaves the buffer usable. The
  maximum is 64 MiB unless you name another, 16 MiB in a 32-bit process.

New elements start as zero bytes: default member initializers of the C++ type do not apply. C# has no
transactions, `XHashMap`, shared deltas, fixed or handshake messages, and no big-endian hosts or WebGL.

## Tests

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --target xbuffer_peer
dotnet run --project csharp/tests/Tests.csproj -c Release      # against the C++ library
dotnet run --project csharp/tests/bench -c Release             # time, and MemoryPack's for the same work
```

The C# tests make the same random edits in C# and in C++ and compare the bytes, the content read, the
deltas both ways and the verdict on every damaged message; they read, change and send again the messages
of [earlier releases](../tests/compat/corpus). CTest has the tests without C#: `test_csharp_generator`
and `test_csharp_corpus_types` compare the output of every compiler with the committed files (with
`--write` they write them), `test_native_core` and `test_native_corpus` test the native core.
[`tests/unity`](tests/unity) runs the C# tests and the benchmark in a Unity player: see its `prepare.py`.
