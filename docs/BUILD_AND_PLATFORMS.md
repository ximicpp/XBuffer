# Build and platforms

## Requirements

| Use | Requirements |
| --- | --- |
| Field-list build, C++20 or C++23 | GCC 13+, Clang 18+, Apple clang 21+, MSVC 19.44+, clang-cl, MinGW-w64 GCC or the Android NDK's Clang; CMake 3.20+; no dependencies |
| Reflection build, C++26 | GCC 16+ or the P2996 Clang; CMake 3.30+; the bundled Boost and TypeLayout headers |
| OS storage only, `XBuffer::storage` | C++17; CMake 3.13+ |
| C# (experimental) | [CSHARP.md](CSHARP.md) |

Hosts are little-endian, 64-bit or [32-bit](#32-bit-hosts), on Linux, Windows, macOS, iOS, Android, FreeBSD or
OpenBSD (compiled, not run). [Big-endian hosts](#big-endian-hosts) need an extension. A host without virtual
memory is not supported, and neither is wasm.

Both builds are the same library and write the same bytes. A type has one `XBUFFER_RECORD` line; the reflection
build checks it. Without `-DXBUFFER_CXX_STANDARD`, configure picks C++26 when the toolchain has reflection and
C++20 otherwise.

## Consume it with CMake

```cmake
include(FetchContent)
FetchContent_Declare(xbuffer
    URL https://github.com/ximicpp/XBuffer/archive/refs/tags/v2.5.0.tar.gz)   # not GIT_REPOSITORY: it fetches 2 GB of submodules
set(XBUFFER_CXX_STANDARD 20 CACHE STRING "" FORCE)
FetchContent_MakeAvailable(xbuffer)
target_link_libraries(my_app PRIVATE XBuffer::xbuffer)
```

`add_subdirectory(path/to/XBuffer)` works the same way; tests, tools, examples and install rules are off in a
subproject. To install and use a package:

```sh
cmake -S . -B build/install -DXBUFFER_CXX_STANDARD=20 -DCMAKE_INSTALL_PREFIX=/path/to/prefix \
  -DXBUFFER_BUILD_TESTS=OFF -DXBUFFER_BUILD_TOOLS=OFF -DXBUFFER_BUILD_EXAMPLES=OFF
cmake --install build/install
```

```cmake
find_package(XBuffer 2.0 CONFIG REQUIRED)   # any later 2.x; CMAKE_PREFIX_PATH=/path/to/prefix
target_link_libraries(my_app PRIVATE XBuffer::xbuffer)
```

A prerelease accepts only `find_package(XBuffer CONFIG REQUIRED)`; compare `XBuffer_VERSION` with `STREQUAL`.
For the storage part alone, set `XBUFFER_STORAGE_ONLY=ON` and link `XBuffer::storage`.

A C++26 build from a Git checkout needs the pinned submodules (the release's `xbuffer-2.5.0.tar.gz` has them):

```sh
git -c core.autocrlf=false -c core.eol=lf submodule update --init -- external/boost external/typelayout
git -c core.autocrlf=false -c core.eol=lf -C external/boost submodule update --init -- libs/container libs/core libs/config libs/throw_exception libs/static_assert libs/container_hash libs/type_traits libs/winapi libs/intrusive libs/predef
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=/path/to/gcc16-or-p2996
```

## Without CMake

The library is header-only. An engine's own build needs:

- the repository root, or an install's `include/`, on the include path, and C++20 or C++23. There is also a
  [single header](../single_include/xbuffer_single.hpp);
- with MSVC `/Zc:preprocessor /Zc:__cplusplus /permissive-`, with clang-cl `/Zc:__cplusplus /permissive-`;
- the same `XBUFFER_*` settings in every translation unit of one executable, and one version of the headers;
- no RTTI and no exceptions ([user guide 6.1](USER_GUIDE.md#61-builds-without-exceptions)).

The headers use none of the common macro names of Unreal Engine, `<windows.h>` and Apple's `AssertMacros.h`.
In an Unreal module include them between `THIRD_PARTY_INCLUDES_START` and `THIRD_PARTY_INCLUDES_END`, on
Windows also between `AllowWindowsPlatformTypes.h` and `HideWindowsPlatformTypes.h`.

## Notes per platform

- **macOS and iOS**: below macOS 14 / iOS 17 the system library has no `std::pmr`; the library then uses its own
  `XMemoryResource` (`XBUFFER_USE_PMR=0`, set automatically). Checked from macOS 12 and iOS 15 on.
- **MSVC**: do not use `[[no_unique_address]]` in shared types; MSVC ignores it.
- **MinGW GCC**: per-thread caches are off (`XBUFFER_THREAD_CACHES=0`). A MinGW module meets an MSVC program only
  through a C interface.
- **Client size**: a stripped `-Os` client grows by about 65 KB on Android and 57 KB on iOS, and by 7 to 12 KB
  for each root type.

## 32-bit hosts

A 32-bit little-endian host uses the library as it is and writes the same bytes. What differs:

- Every 8-byte scalar must be 8-byte aligned in a struct. ARMv7 and Windows x86 are; i386 Linux and Android need
  `-malign-double -msse2 -mfpmath=sse` for the whole program, and do not compile without it. With vcpkg use a
  custom triplet that sets these in `VCPKG_C_FLAGS` and `VCPKG_CXX_FLAGS`, and `--allow-unsupported`; compile
  the application with the same flags.
- The default maximum of a buffer is 16 MiB. A larger one is a request like any other.
- Link 32-bit Windows programs large-address-aware (`/LARGEADDRESSAWARE`).
- A target without lock-free 64-bit atomics links with `-latomic`.

## Big-endian hosts

IBM Z and big-endian POWER are an opt-in extension: build with `XBUFFER_PORTABLE=1` and include
`contrib/portable/xbuffer_portable.hpp` ([contrib/portable](../contrib/portable/README.md)); the vcpkg port has
the feature `big-endian`. The wire stays little-endian: the big-endian host converts each image when it
receives and when it sends, deltas included, and nothing changes for its peers. A trusted send or receive of
1 MiB takes it about 5 times as long. Fixed-size messages do not compile there.

## What is checked

A platform counts as supported when it passes the full CTest and reads and writes the reference wires byte for
byte. On every pull request GitHub runs GCC 13, Clang 18 (also with ASan and UBSan), MSVC and Apple clang.
Before a release, `tools/local_validate.sh --release` adds:

| Target | Compiler | Runs on |
| --- | --- | --- |
| Linux x86-64 | GCC 16 and P2996 Clang, C++26 | Native |
| Windows x64 | MSVC 19.44 (C++20, C++23), clang-cl 19, MinGW-w64 GCC | Wine |
| Windows x86 | MSVC 19.44, MinGW-w64 GCC | Wine |
| Android arm64-v8a, armeabi-v7a | NDK r29, r30 | QEMU |
| Linux armhf, s390x (big-endian) | GCC 13 | QEMU |
| FreeBSD 15 x86-64 | Clang 18 | Virtual machine |

Checked by hand: an Android 11 phone and an iPhone 15 Pro Max (2026-11-24); Linux arm64, riscv64, ppc64le,
LoongArch64 and i386, and arm64 kernels with 16 and 64 KiB pages (2026-12-09). Not checked: Android with 16 KB
pages on a device, consoles, a build inside an Unreal project.

[`tools/native_targets.sh`](../tools/native_targets.sh) runs the same check for one target, also from the source
archive: `host --std 26 --build DIR` writes the reference corpus, and `<target> --std 20 --build DIR --ref
CORPUS` compares a client with it. The phones are in [RELEASING.md](RELEASING.md#8-phones).
