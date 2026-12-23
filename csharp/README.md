# XBuffer for C#

Reads and changes XBuffer messages in place from C#: Unity clients and .NET programs exchange the
same wires with C++ servers, with no serialization step and no garbage.

**Status: in development, not usable yet.** The generator, the C# types it names and the native core
are here; the buffer class that C# code creates, receives into and sends from follows. The API may
change until then.

## How it fits together

| Part | Where |
| --- | --- |
| The C++ message types: the only source | your own headers |
| The generator: writes their C# code | [`xbuffer_csharp.hpp`](../xbuffer_csharp.hpp), at the repository root with the other headers |
| Views (`XString`, `XVector<T>`, `XMap<K, T>`, ...) that read and write fields in the buffer | [`com.ximicpp.xbuffer/Runtime`](com.ximicpp.xbuffer/Runtime) |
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

## Tests

`test_csharp_generator` (CTest) compares the output of every compiler with the committed file.
`test_native_core` makes the same random edits through the native core and through `XBuffer<T>`: the
bytes, the deltas and the verdict on every damaged message must be the same. `test_native_corpus`
reads, changes and sends again the messages of [earlier releases](../tests/compat/corpus).
`dotnet run --project csharp/tests/Tests.csproj` compares every C# layout with the C++ one.
