# XBuffer for C# (experimental)

The guide for users is [docs/CSHARP.md](../docs/CSHARP.md). This page is for work on the C# version.

| Part | Where |
| --- | --- |
| The generator of the C# message types | [`include/xbuffer/ext/csharp.hpp`](../include/xbuffer/ext/csharp.hpp) |
| The C# library, NuGet package `XBuffer` (.NET 11) | [`XBuffer`](XBuffer) |
| The native library: one for all message types | [`native`](native) |
| Examples: messages between programs, one message with C++ | [`examples/world`](examples/world), [`examples/shared`](examples/shared) |

The generated code says how each type lies in memory. From that the C# library describes the types to the native one when they
are first used, which makes their tables ([`untyped.hpp`](../include/xbuffer/ext/untyped.hpp)), and compares the fingerprint.
C# reads and writes fields, finds keys, and adds to a list that has room; the C++ core does everything else, with the same code
as for C++ programs. Both libraries must come from one release: raise `XC_INTERFACE` (`native/xbuffer_core.h`) and `Interface`
(`XBuffer/Native.cs`) with every change of what they share.

A view is `{control block, place, number}`. The control block (`XCtl`) is the `XBuffer<T>` of C++ itself, so nothing is kept
twice. Each access compares the number of the view with `stamp` there: a call that ends all views makes another one, and while
`XChecks` or a transaction has to see each access, it is 0 and every access goes through `XCtl.Look()`. Control blocks are never
given back to the system, so a view of a disposed buffer still finds its own.

In a transaction `xc_look()` saves the lines of 64 bytes that a view gives out, each of them once, and `XSaved` tells C# which
ones, so that only the first access to a line calls it. The containers save what they change by themselves.

## Tests

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --target xbuffer_peer
dotnet run --project csharp/tests/Tests.csproj -c Release      # against the C++ library
dotnet run --project csharp/tests/bench -c Release             # time and garbage, beside MemoryPack
```

The tests make the same random changes in C#, in C++, and in turn from both sides on one message, some of them in transactions,
and compare the images, the messages and the deltas byte by byte; `Tests SEEDS DAMAGED` says how many. CTest covers the generator (`test_csharp_generator`; `--write` updates
the committed files) and the native library (`test_native_core`).

Not back yet on this branch: the frozen messages of the format (`tests/Samples.cs`).

For NativeAOT, publish a project of your own with `<PublishAot>true</PublishAot>` and the items of `tests/Tests.csproj`;
`-p:PublishAot=true` on the command line does not work.

`.github/workflows/native.yml` builds and tests the native library for every platform and makes the package, for pull requests
that change it and by hand for a release ([CONTRIBUTING.md](../CONTRIBUTING.md#a-release)).
