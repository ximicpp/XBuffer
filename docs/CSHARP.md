# XBuffer in C# (experimental)

.NET programs read, change and send the same messages as C++ programs, in place: no serialization step,
no copies of the content as objects, no garbage. The bytes are the C++ ones; a C++ server needs no change
for a C# client.

Experimental: the API may change in a minor release. Receiving a world of 1000 units and reading all of it
is several times as fast as with MemoryPack ([measure it](../csharp/README.md#tests)).

```csharp
using var buffer = new XBuffer<WorldView>(XLink.FromServer);   // keep it, use it for every message

if (buffer.Load(bytes) != XError.Ok) return;                   // checked; nothing is decoded
foreach (Unit unit in buffer.Root.units)
    if (unit.hp < 10) unit.hp += 5;                            // writes into the message
Unit mine = buffer.Root.units.Add();                           // a view: it follows its unit
mine.name.Set("Archer");
socket.Send(buffer.Wire);                                      // ready to send as it lies there
```

## 1. How it works

- Your C++ headers stay the only definition of the messages. A small C++ program writes their C# code
  (section 3).
- That code reads and writes fields directly in the message. What changes the structure (a list grows,
  an element goes, a string gets longer) and what checks or makes messages is done by the C++ library
  itself, in one native library of about half a megabyte that serves all message types. A new or changed
  message needs new C# code, not a new native library.

## 2. Installing

A release whose notes name the C# version has the package `XBuffer.VERSION.nupkg` among its files. Put it
into a folder that is a package source, then `dotnet add package XBuffer`. Projects need
`<AllowUnsafeBlocks>true</AllowUnsafeBlocks>`, for the generated code. The package is built for
netstandard2.1 and tested on .NET 11, with the just-in-time compiler and as NativeAOT. It has the native
library for

- Windows x64 and x86 (no Visual C++ redistributable needed),
- macOS 12 or later, Apple silicon and Intel,
- Linux x64 and arm64 with glibc 2.28 or later (not Alpine, which has musl).

For other platforms build [csharp/native](../csharp/native) with CMake and put the library beside the
program. It is built and tested for Android and iOS too, but no .NET app has been tried there. No
WebAssembly and no big-endian hosts.

## 3. Generating the C# code

One small C++ program for each project, built with any compiler the library supports
([example](../csharp/examples/world/generate.cpp)):

```cpp
#include "messages.hpp"        // your types, with their XBUFFER_RECORD lines
#include "xbuffer_csharp.hpp"

int main(int, char** argv) {
    return xbuffer::csharp::generate<WorldView, PlayerState>(argv[1], {.name_space = "Game"});
}
```

It writes one file with these root types and every type they use, the same text with every compiler,
and leaves a file that is up to date alone. Commit the file and let the build of the C++ side run the
program, so that a changed type and its C# code arrive together. Field names stay as they are in C++.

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

## 4. Using it

### 4.1 Receiving

`Load(bytes)` copies a message in. Without that copy, let the network write into the buffer:

```csharp
int length = ReadLength(socket);
if (length > limit) return;                      // a client names this number: compare it first
ReadExactly(socket, buffer.Prepare(length));
if (buffer.Commit(length) != XError.Ok) return;
```

Both return an `XError`, the C++ `XErrc` by name and number; a message that is refused leaves no `Root`.
The constructor's `XLink` says who sends: a message from a client gets the full check, one from your own
server the header check, as in C++ ([DEPLOYMENT.md](DEPLOYMENT.md)). Read a file with `XLink.FromClient`
too, although your own program wrote it, and keep a checksum beside it: the check sees a damaged structure,
not a changed number.

A type whose fields differ from the sender's is refused with `XError.SchemaMismatch`; to find out at login,
send `XBuffer<WorldView>.SchemaHash` and compare it with `wire_schema_hash_v<WorldView>()` on the server.
Fields added in reserved bytes work as in C++ ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md)).

### 4.2 Reading and changing

`Root` and everything in it that is a record, a string or a list is a *view*: 16 bytes that name a place
in the buffer, not an object.

- A view follows its element when the buffer grows and when other elements come and go. Once its element
  is removed, the content is replaced (another message, `Reset`) or the buffer is disposed, it throws
  `InvalidOperationException`. After a delta the views of the root's own fields stay valid, and views of
  elements end.
- `Root` and the views of its own fields can be kept as long as the content stays. A view of an element is
  for the work at hand: after other elements have moved, each use of it looks up where its element lies now,
  which takes the longer the more has moved, and it may end after 32,768 moves. Take it from `Root` again
  rather than keep it for long.
- A `foreach` may change the buffer, and also the list it goes through. Over records, strings and lists it
  visits the elements that were there when it began, wherever they lie by then; one that was removed before
  its turn throws when you read it. Over a list of plain values, a set, a map or an array it goes by
  position and looks at the container again at each step.
- Assign fields of a variable: `var world = buffer.Root; world.tick = 7;`. C# refuses
  `buffer.Root.tick = 7` (CS1612), because it cannot know that the view is not a copy.
- Elements that are plain values are copies: `list[i]` reads one, `list.Set(i, value)` writes one.
  `list.Span` reads and writes many at once, but only until something is added or removed anywhere in the
  buffer; until then `foreach (var x in list.Span)` is the fastest loop. Sets of numbers and arrays have a
  `Span` too. `Assign` replaces the whole list.
- A string has `Utf8` (the bytes, no garbage) and `ToString()` (a new C# string). Keys of string maps can
  be UTF-8 bytes or C# strings.
- **What C# creates is all zero bytes**, also where C++ has another default: after `int hp = 100;` in the C++
  type, a unit that C# adds has 0 hp until you assign it. This holds for the root of a new or `Reset` buffer,
  for the views that `Add`, `Insert`, `GetOrAdd` and `Emplace` return, and for `new Item()` of a struct. The
  generated code has a comment at every number, `bool` and enum with such a default.
- A map or set of floating-point keys refuses NaN.

### 4.3 Sending, and what a delta changed

`Wire` is the message, ready to send, valid until the buffer changes. For state that changes a little at
a time, `SaveDelta(baseline)` gives what changed since the last call with that baseline, the first time
everything; the receiver calls `ApplyDelta`. All receivers of one baseline must get every delta of it, in
order. When `ApplyDelta` returns `XError.DeltaBaseMismatch`, ask for a new stream: the sender calls
`baseline.Reset()`. ([DELTA_SYNC.md](DELTA_SYNC.md) has the rules; C# and C++ use the same deltas.)

A message can still hold bytes of removed elements and, in a buffer that was `Reset`, of earlier messages.
Where the receiver must not see them, call `Relayout()` before sending: it leaves them behind. The mark
`XBUFFER_CLIENT_VISIBLE` of a C++ type ([DEPLOYMENT.md](DEPLOYMENT.md) section 4.1) has no effect in C#.

A client that shows a thousand units and refreshes those that changed need not keep a copy and compare
(since 2.5.0):

```csharp
while (NextDelta(out var bytes))                               // all that arrived since the last frame
    if (client.ApplyDelta(bytes) != XError.Ok) return AskForNewStream();
var world = client.Root;
foreach (int i in client.Changed(world.units))                 // positions, ascending, no garbage
    Refresh(i, world.units[i]);
if (client.HasChanged(world.title)) ShowTitle(world.title);
client.ClearChanges();                                         // all shown: start again from here
```

- `Changed(list)` takes a list, set, map or array, `HasChanged(view)` a record, string or container.
  A changed string, or a changed element of a list inside a unit, counts for the unit too. A field that is a
  plain value is no view: compare it with what you show, or ask for the record it lies in.
- Both answer for all deltas since the last `ClearChanges()`. Whatever has another value than then, or is
  new, is reported; a little more may be, such as units that an insertion before them moved to another
  position. Ask before you call `ClearChanges()`, and call it only when everything is shown.
- Everything counts as changed until the first `ClearChanges()`, and after a whole message or a delta that
  starts a stream. Until then `ApplyDelta` does not keep track, so a program that never asks pays nothing.
- Units that were removed are not reported: compare `Count`.

For 1,000 units of which 30 changed, keeping track and asking take about a quarter of the time that comparing
all of them with a copy takes. It saves less when a delta changes what the lists inside the units hold (up to
0.8 of that time), and nothing for 20 units. [DELTA_SYNC.md](DELTA_SYNC.md) section 8 has the rules of the C++
interface, which answers for one delta at a time.

### 4.4 Memory and errors

- `Dispose` buffers and baselines. There is no finalizer, because views might still be in use.
- A buffer belongs to one thread at a time, also for reading: a view that looks up its element may write to the
  memory of the native library.
- A change that exceeds the maximum capacity throws `XBufferException` and leaves the buffer usable. The
  maximum is 64 MiB unless the constructor gets another, 16 MiB in a 32-bit process.
- Space that changes left behind is used again; a buffer that is half empty is laid out anew before it
  grows. `Relayout()` does it now, `ShrinkToFit()` gives memory back to the system.

### 4.5 Development builds

`XChecks.Enabled` is on in debug builds of the program. Then every message gets the full check, so does
what you are about to send (this finds writes through a `Span` that the buffer had outgrown), and buffers
that were never disposed are reported. It costs time: do not measure with it.

## 5. What C# does not have

Transactions, `XHashMap`, shared deltas (`XSyncPublisher`), fixed-size messages and the schema handshake.
A C++ server can use the first two for messages that C# never sees, and must send C# clients ordinary
messages or image deltas.
