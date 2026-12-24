# XBuffer for C# (experimental)

[docs/CSHARP.md](../docs/CSHARP.md) is the guide for users. This page is for work on the C# version.

| Part | Where |
| --- | --- |
| The generator: a C++ header that writes the C# code of the message types | [`xbuffer_csharp.hpp`](../xbuffer_csharp.hpp), at the repository root with the other headers |
| The C# library, the NuGet package `XBuffer`: `XBuffer<R>` and the views of the content (netstandard2.1, C# 9, no other packages) | [`XBuffer`](XBuffer) |
| The native core under it: grows containers, checks messages, makes and applies deltas. One library for all message types, built from the C++ headers | [`native`](native) |
| A server and a client in C# | [`examples/world`](examples/world) |
| Tests and a benchmark | [`tests`](tests) |

The C# code knows the memory layout of a message and reads and writes fields itself. Whatever allocates,
moves or checks is a call into the core, which uses the C++ library's own storage, allocator, receive and
delta code. The core learns about a type from a table that the generated code builds. Both sides must come
from one release: raise `XC_INTERFACE` (`native/xbuffer_core.h`) and `Interface` (`XBuffer/Native.cs`) with
every change of what they share.

## Tests

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --target xbuffer_peer
dotnet run --project csharp/tests/Tests.csproj -c Release      # against the C++ library
dotnet run --project csharp/tests/bench -c Release             # time, and MemoryPack's for the same work
```

The C# tests make the same random edits in C# and in C++ and compare the bytes, the content read, the
deltas both ways, what each delta changed and the verdict on every damaged message; they read, change
and send again the messages of [earlier releases](../tests/compat/corpus). CTest has the tests without
C#: `test_csharp_generator` and `test_csharp_corpus_types` compare the output of every compiler with the
committed files (with `--write` they write them), `test_native_core` and `test_native_corpus` test the
native core.

For NativeAOT, publish a project of your own that has `<PublishAot>true</PublishAot>`, compiles
`tests/*.cs` and refers to `tests/Messages/Messages.csproj`; `-p:PublishAot=true` on the command line also
reaches the netstandard2.1 projects, which refuse it.

## The package

`.github/workflows/native.yml` builds the core for every platform, tests it there, makes the package from
the libraries it built, and runs the example with it. It runs for pull requests that change the core, and by
hand for a release. The package is its artifact `package`; a release attaches it
([RELEASING.md](../docs/RELEASING.md)).
