# Build and platforms

## Requirements

| | |
| --- | --- |
| Compiler, C++20 or later | GCC 13, Clang 18, Apple clang 21, MSVC 19.44 or newer; clang-cl, MinGW-w64 GCC, the Android NDK's Clang |
| For C++26 [reflection](API.md#headers-and-targets) | GCC 16, or the P2996 Clang |
| CMake | 3.20; or no CMake at all, see [below](#without-cmake) |
| Other libraries | none |
| Hosts | 64-bit and [32-bit](#32-bit-hosts); lowest byte first, or [highest](#hosts-with-the-highest-byte-first) |

The library is header-only and works with or without exceptions and RTTI. `pack()` writes the same bytes on all platforms, and
each reads what the others send.

## With CMake

```cmake
include(FetchContent)
FetchContent_Declare(xbuffer
    URL https://github.com/ximicpp/XBuffer/archive/refs/heads/main.tar.gz)   # or refs/tags/vX.Y.Z.tar.gz
FetchContent_MakeAvailable(xbuffer)
target_link_libraries(my_app PRIVATE XBuffer::core XBuffer::delta)
```

`XBuffer::core` is `<xbuffer/xbuffer.hpp>`. Every extension has a target of its own ([list](API.md#headers-and-targets)), which
brings the core along. The targets set the include directory, C++20 as the least, and the compiler options that the platform
needs. `add_subdirectory()` works the same way; in a subproject the tests, the examples and the install rules are off.

To install the library and use it as a package:

```sh
cmake -S . -B build/install -DXBUFFER_BUILD_TESTS=OFF -DXBUFFER_BUILD_EXAMPLES=OFF -DCMAKE_INSTALL_PREFIX=/path/to/prefix
cmake --install build/install
```

```cmake
find_package(XBuffer 3.0 CONFIG REQUIRED)      # any later 3.x; needs CMAKE_PREFIX_PATH=/path/to/prefix
target_link_libraries(my_app PRIVATE XBuffer::core)
```

A prerelease is only found without a version: `find_package(XBuffer CONFIG REQUIRED)`.

| Option | Default | |
| --- | --- | --- |
| `XBUFFER_BUILD_TESTS`, `XBUFFER_BUILD_EXAMPLES`, `XBUFFER_INSTALL` | on, off in a subproject | |
| `XBUFFER_BUILD_GAMESERVER_DEMO` | off | [demo/gameserver](../demo/gameserver/README.md): the servers on Linux and macOS, the client also on Windows |
| `XBUFFER_TEST_2X` | off | the tests run on 2.x as well ([CONTRIBUTING.md](../CONTRIBUTING.md#tests)) |

## Without CMake

Put `include/` on the include path and compile as C++20 or later. In addition:

- MSVC needs `/Zc:preprocessor /Zc:__cplusplus /permissive-`, clang-cl `/Zc:__cplusplus /permissive-`.
- All files of one program use the same version of the headers and the same [settings](API.md#settings).
- The headers use none of the macro names of Unreal Engine, `<windows.h>` and Apple's `AssertMacros.h`. In an Unreal module
  include them between `THIRD_PARTY_INCLUDES_START` and `THIRD_PARTY_INCLUDES_END`, on Windows also between
  `AllowWindowsPlatformTypes.h` and `HideWindowsPlatformTypes.h`.

## 32-bit hosts

They need nothing but this:

- 32-bit x86 on Linux and Android: `-malign-double -msse2 -mfpmath=sse` for the whole program. Without the first one the headers
  do not compile, because a field of 8 bytes would lie elsewhere than on other hosts; the other two make floating-point results
  the same as elsewhere. The CMake targets do not set them, because they change every struct of the program.
- 32-bit Windows programs are linked with `/LARGEADDRESSAWARE`, if they hold much.

## Hosts with the highest byte first

IBM Z and big-endian POWER, with GCC or Clang. The program links `XBuffer::big_endian` and converts each message with one call
after `pack()` and one before `load()` ([API.md](API.md#big-endian-hosts)); deltas do it by themselves. For the programs at the
other end nothing changes. Fixed messages do not compile there.

## Notes for single compilers

- **MSVC**: do not use `[[no_unique_address]]` in shared types; MSVC ignores it.
- **MinGW-w64 GCC before 16** frees the `thread_local` variables of a thread before it runs their destructors
  ([GCC bug 80816](https://gcc.gnu.org/bugzilla/show_bug.cgi?id=80816)): clear such a buffer before its thread ends. Each
  `edit()` takes memory from the heap there. A MinGW library meets an MSVC program only through a C interface.
- **Reflection**: `-std=c++26 -freflection` with GCC 16. CMake makes the target `XBuffer::reflection` when the compiler has it.
  The messages are the same as with `XBUFFER_RECORD` lines, so each end of a link chooses for itself.
- **Shared libraries**: an `edit()` in one library may call code of another that grows containers, if both share the list of open
  scopes: `XBUFFER_SHARED_SCOPES` in the [settings](API.md#settings).

## What is checked

A platform counts as supported when it has passed all tests, and reads and writes the messages of the
[samples](../tests/format/samples) byte for byte.

| When | Where |
| --- | --- |
| Every pull request to `main`, on GitHub | Linux x86-64: GCC 13; Clang 18, also with AddressSanitizer and UndefinedBehaviorSanitizer. Windows x64: MSVC. macOS arm64: Apple clang. C# on Linux and Windows |
| Before a release, with [`tools/native_targets.sh`](../tools/native_targets.sh) | Linux x86-64: GCC 16 and P2996 Clang with reflection. Windows x64 and x86: MSVC, clang-cl, MinGW-w64 GCC. Android arm64-v8a and armeabi-v7a. Linux i386, armhf and s390x. iOS simulator |

Not checked: consoles, a build inside an Unreal project.
