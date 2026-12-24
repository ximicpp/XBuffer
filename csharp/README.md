# XBuffer for C# (experimental)

The guide for users is [docs/CSHARP.md](../docs/CSHARP.md). This page is for work on the C# version.

| Part | Where |
| --- | --- |
| The generator of the C# message types | [`xbuffer_csharp.hpp`](../xbuffer_csharp.hpp) |
| The C# library, NuGet package `XBuffer` (netstandard2.1, C# 9) | [`XBuffer`](XBuffer) |
| The native core: allocates, checks, moves, makes deltas, for all message types | [`native`](native) |
| An example | [`examples/world`](examples/world) |

The C# code reads and writes fields itself and calls the core for the rest. Both must come from one release: raise
`XC_INTERFACE` (`native/xbuffer_core.h`) and `Interface` (`XBuffer/Native.cs`) with every change of what they share.

## Tests

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --target xbuffer_peer
dotnet run --project csharp/tests/Tests.csproj -c Release      # against the C++ library
dotnet run --project csharp/tests/bench -c Release             # time, next to MemoryPack
```

The tests make the same random edits in C# and C++ and compare the results. CTest covers the generator
(`test_csharp_generator`, `test_csharp_corpus_types`; `--write` updates the committed files) and the core
(`test_native_core`, `test_native_corpus`).

For NativeAOT, publish a project of your own with `<PublishAot>true</PublishAot>` that compiles `tests/*.cs` and refers to
`tests/Messages/Messages.csproj`; `-p:PublishAot=true` on the command line does not work.

`.github/workflows/native.yml` builds and tests the core for every platform and makes the package, for pull requests that
change the core and by hand for a release ([RELEASING.md](../docs/RELEASING.md)).
