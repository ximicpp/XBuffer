# XBuffer for C# (experimental)

The guide for users is [docs/CSHARP.md](../docs/CSHARP.md). This page is for work on the C# version.

| Part | Where |
| --- | --- |
| The generator of the C# message types | [`include/xbuffer/ext/csharp.hpp`](../include/xbuffer/ext/csharp.hpp) |
| The C# library, NuGet package `XBuffer` (netstandard2.1, C# 9) | [`XBuffer`](XBuffer) |
| The native library: one for all message types | [`native`](native) |
| A buffer that C++ and C# both change | [`include/xbuffer/ext/share.hpp`](../include/xbuffer/ext/share.hpp) |
| Examples | [`examples/world`](examples/world), [`examples/shared`](examples/shared) |

The generated code says how each type lies in memory. From that the C# library describes the types to the native one when they
are first used, which makes their tables ([`untyped.hpp`](../include/xbuffer/ext/untyped.hpp)), and compares the fingerprint.
C# reads and writes fields, finds keys, and adds to a list that has room; the C++ core does everything else, with the same code
as for C++ programs. Both libraries must come from one release: raise `XC_INTERFACE` (`native/xbuffer_core.h`) and `Interface`
(`XBuffer/Native.cs`) with every change of what they share.

A view is `{control block, place, version}`. The control block (`XCtl`) is shared with the native library and never freed, so a
view of a disposed buffer still finds it. Each change of a buffer raises the version; inside an `Edit` views keep the version
with which it began, and the native library writes down which places have ended if `XChecks` is on.

An `Edit` that only writes values makes no native call, and neither does `Borrow` after it. The native library says in the
control block when that is possible (`look_at_state()` in `xbuffer_core.cpp`, which has to follow `finish_scope()` and `borrow()`
of the core), and hears of the `Edit` with the next call (`told()`), in the middle of it or later.

## A buffer of the C++ program

`Attach` makes a control block for a buffer that an `XShared<T>` owns. All calls take the buffer from `buffer_in()`, so they are the
same for both kinds. Two things are more:

- **Who has what open.** Every library has a list of its own of the scopes that are open in a thread. The side that is at work puts
  the address of its list into `image::Shared`; the other side, called in the middle of that, joins the two lists for as long as it
  works (`Visit`). So containers find their scope whichever library opened it, an edit inside an edit is a part of it, and what
  needs a closed buffer is `busy`.
- **What C# does not see.** C++ calls `owner_enters()` before it could change something and `owner_leaves()` after that. The first
  tells the core of an `Edit` that made no call and ends the views; meanwhile `ask` is set in the control block, so C# asks
  `xc_look()` for the root each time, and calls that need a closed buffer go through `during_cpp()`.

## Tests

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --target xbuffer_peer
dotnet run --project csharp/tests/Tests.csproj -c Release      # against the C++ library
dotnet run --project csharp/tests/bench -c Release             # time, next to MemoryPack
```

The tests make the same random changes in C# and C++ and compare the images, the messages and the deltas byte by byte;
`Tests SEEDS DAMAGED` says how many. `tests/Shared.cs` does it with one buffer that both sides change, in turn and inside each
other. They also read the [frozen messages](../tests/format/samples) of the format, without C++ (`tests/Samples.cs`). CTest covers
the generator (`test_csharp_generator`; `--write` updates the committed files), the native library (`test_native_core`), and the
shared buffer without .NET (`test_share`), so also with AddressSanitizer.

For NativeAOT, publish a project of your own with `<PublishAot>true</PublishAot>` and the items of `tests/Tests.csproj`;
`-p:PublishAot=true` on the command line does not work.

`.github/workflows/native.yml` builds and tests the native library for every platform and makes the package, for pull requests
that change it and by hand for a release ([CONTRIBUTING.md](../CONTRIBUTING.md#a-release)).
