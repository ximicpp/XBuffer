# Build, platforms and storage rules

Requirements, building, installing and consuming the library, and the storage rules. The
[README](../README.md) has the quick start; the [user guide](USER_GUIDE.md) is the full reference.

## Requirements

| Use | Requirements |
| --- | --- |
| Full library, C++26 reflection build (servers), `XBuffer::xbuffer` | P2996 Clang with `<experimental/meta>` and matching libc++, or GCC 16+ (`-freflection`, `<meta>`, libstdc++); CMake 3.30+; little-endian target, 64-bit or [32-bit](#32-bit-hosts); Linux, macOS, Windows, FreeBSD or OpenBSD VM APIs |
| Client build, field-list backend | C++20 or C++23 with the platform's native compiler (Android NDK Clang, MSVC 19.44 with `/Zc:preprocessor`, clang-cl, MinGW GCC, Apple clang for iOS 15+ and macOS 12+); one `XBUFFER_RECORD` line per record; CMake 3.20+; little-endian target, 64-bit or [32-bit](#32-bit-hosts) |
| Big-endian hosts (opt-in extension) | The client build with `XBUFFER_PORTABLE=1` (CMake `-DXBUFFER_PORTABLE=ON`); a big-endian host converts at the boundary with `contrib/portable/xbuffer_portable.hpp`, which also gives it delta sync and shared deltas: [contrib/portable](../contrib/portable/README.md) |
| C# programs (experimental) | .NET with netstandard2.1, tested on .NET 11; the package has the native library for Windows, macOS and Linux: [CSHARP.md](CSHARP.md) |
| OS storage only, `XBuffer::storage` | C++17 compiler; CMake 3.13+; Linux, macOS, Windows, FreeBSD or OpenBSD VM APIs and threads |
| Maintained validation tools and their tests | Python 3.10+; CMake/CTest 3.21+ for storage, 3.30+ for full; the C++ library has no Python runtime dependency |

The oldest compilers that ran the full CTest and the wire corpus for C++20/C++23 builds are GCC 13,
Clang 18, Apple clang 21 (Xcode 26.4) and MSVC 19.44 (Visual Studio 2022 17.14). Without
`-DXBUFFER_CXX_STANDARD`, configure picks C++26 when the toolchain has reflection (CMake 3.30+, GCC 16+
or the P2996 Clang) and otherwise builds C++20 and says so.

Ordinary C++26 support does not imply P2996 support. Clients (Windows, Android, iOS) build the same
library with C++20/C++23 and a one-line field list per record
([user guide 2.1](USER_GUIDE.md#21-field-lists-xbuffer_record)); servers keep
C++26 reflection, which also checks each field list, and both builds write the
same wire bytes ([CLIENT_TARGETS.md](CLIENT_TARGETS.md)). The supported
reflection compilers are the Bloomberg clang-p2996
fork pinned in [toolchains/README.md](../toolchains/README.md) and GCC 16 (the
official `gcc:16` image, pinned by digest). Local validation checks that both
compilers produce byte-identical wires and accept each other's.
Native Windows (MSVC, clang-cl) runs the full library only through the
field-list backend; the reflection builds do not support it.

C++20 and C++23 field-list builds use only the C++ standard library and require
no external submodules or third-party headers. C++26 reflection builds and the
full source archive include the locked TypeLayout and ten Boost header modules
that its signature tools and reflection tests use. Neither package includes a
compiler, SDK or runtime. Fixed compiler/image, CMake and dependency recipes are
in [toolchains/README.md](../toolchains/README.md),
[toolchains/vm-validation.json](../toolchains/vm-validation.json), and the
[package guide](PACKAGING.md#fixed-inputs).

## Build and consume

C++20/C++23 builds can configure directly from a plain Git checkout with no
submodules initialized (`-DXBUFFER_CXX_STANDARD=20` or `23`); `git clone --depth 1`
fetches about 5 MB instead of the 460 MB of the full history. For C++26
reflection builds from Git, first initialize the exact submodules using the
[LF-preserving recipe](PACKAGING.md#fixed-inputs) (the versioned source archive
already contains them).

For a full source build with an already prepared P2996 toolchain:

```sh
cmake -S . -B build/alpha-full -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=/path/to/p2996/bin/clang++
cmake --build build/alpha-full --parallel 2
ctest --test-dir build/alpha-full --output-on-failure -C Release
```

For storage only, use your platform compiler:

```sh
cmake -S . -B build/alpha-storage -DXBUFFER_STORAGE_ONLY=ON
cmake --build build/alpha-storage --config Release --parallel 2
ctest --test-dir build/alpha-storage --output-on-failure -C Release
```

To install a full package (C++20/C++23 zero-dependency, or C++26 reflection with
`-DCMAKE_CXX_COMPILER=...` and `-DXBUFFER_CXX_STANDARD=26`), use a new build
directory and your chosen prefix:

```sh
cmake -S . -B build/xbuffer-install \
  -DXBUFFER_CXX_STANDARD=20 \
  -DCMAKE_INSTALL_PREFIX=/path/to/xbuffer-prefix \
  -DXBUFFER_BUILD_TESTS=OFF -DXBUFFER_BUILD_TOOLS=OFF -DXBUFFER_BUILD_EXAMPLES=OFF
cmake --build build/xbuffer-install --config Release
cmake --install build/xbuffer-install --config Release
```

An installed full-library consumer uses:

```cmake
cmake_minimum_required(VERSION 3.20)   # 3.30+ for C++26 reflection installs
project(MyConsumer LANGUAGES CXX)
# A stable release also accepts a version: find_package(XBuffer 2.0 ...).
find_package(XBuffer CONFIG REQUIRED COMPONENTS full)
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE XBuffer::xbuffer)
```

Configure the consumer with `-DCMAKE_PREFIX_PATH=/path/to/xbuffer-prefix` and a
matching C++20/C++23 compiler (or the matching P2996/GCC 16 toolchain for C++26
installs). For storage, request `COMPONENTS storage`, link `XBuffer::storage`,
and use CMake 3.13+. Stable packages (2.0.0 and later) accept any `find_package`
request for a compatible version of the same major version (`SameMajorVersion`,
[RELEASING.md](RELEASING.md) section 1.1); prereleases (`-(alpha|beta|preview|rc).N`) reject
numeric, `EXACT` and range requests (discover unversioned and compare
`XBuffer_VERSION` with `STREQUAL`).

For embedded source consumption, use `FetchContent` or
`add_subdirectory(path/to/XBuffer)` and link `XBuffer::xbuffer`:

```cmake
include(FetchContent)
FetchContent_Declare(
    xbuffer
    # The release's source archive (about 3 MB): no Git history, no submodules.
    URL https://github.com/ximicpp/XBuffer/archive/refs/tags/v2.5.0.tar.gz
)
set(XBUFFER_CXX_STANDARD 20 CACHE STRING "" FORCE)
FetchContent_MakeAvailable(xbuffer)

add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE XBuffer::xbuffer)
```

Subprojects default tests, tools, examples and install rules to OFF. Set
`XBUFFER_STORAGE_ONLY=ON` before adding the subdirectory when only storage is
needed.

Use the release archive (`URL`) rather than `GIT_REPOSITORY` for C++20/C++23
builds: a Git clone fetches every branch and the recursive Boost submodule, about
2 GB, and the field-list build needs none of it.

## Without CMake (engine build systems)

The library is header-only, so an engine's own build (Unreal Build Tool, Visual
Studio, Xcode or Gradle projects) can use the headers directly. A C++20/C++23
client build needs:

- the repository root, or an install's `include/`, on the include path; nothing
  to link except the platform's threads library;
- C++20 or C++23;
- with MSVC, `/Zc:preprocessor /Zc:__cplusplus /permissive-` (`XBUFFER_RECORD`
  needs the conforming preprocessor, and the headers stop with an `#error`
  without it); with clang-cl, `/Zc:__cplusplus /permissive-`;
- the same `XBUFFER_*` settings (for example `XBUFFER_DEFAULT_MAXIMUM_CAPACITY`,
  `XBUFFER_USE_PMR`, `XBUFFER_CHECK_UPLINK`, `XBUFFER_SCRUB`, `XBUFFER_HARDENED`) in every
  translation unit of one executable;
- no RTTI. Exceptions are optional: `-fno-exceptions`, or MSVC `/EHs-c-` with
  `_HAS_EXCEPTIONS=0` ([user guide 6.2](USER_GUIDE.md#62-no-exception-builds--fno-exceptions-msvc-ehs-c-)).

Engines define function-like macros with common names before any third-party
header: Unreal Engine's `check`, `checkf`, `verify`, `ensure`, `LIKELY`,
`UNLIKELY` and `TEXT`, and Apple's `AssertMacros.h` `check`, `verify` and
`require`. `<windows.h>` defines object-like macros with short common names:
`near`, `far`, `pascal`, `cdecl`, `small`, `hyper`, `interface`, `IN`, `OUT`,
`OPTIONAL`, `CONST`, `DELETE`, `ERROR`, `IGNORE`, `INFINITE`, `ABSOLUTE`,
`RELATIVE`, `OPAQUE` and `TRANSPARENT`. The library's client headers use none
of these names; the `test_engine_macros` test defines them (the Windows ones as
the SDK does) and then builds and runs the client headers in every CTest build,
with and without exceptions, so a Linux build fails as a Windows one would. In an Unreal Engine
module, include the headers between `THIRD_PARTY_INCLUDES_START` and
`THIRD_PARTY_INCLUDES_END`, and on Windows also between
`Windows/AllowWindowsPlatformTypes.h` and `Windows/HideWindowsPlatformTypes.h`,
because the library includes `<windows.h>` (with `WIN32_LEAN_AND_MEAN` and
`NOMINMAX`). No build inside an actual Unreal Engine project has been run yet.

## 32-bit hosts

The image does not depend on the pointer width, so a 32-bit little-endian host uses the library as it
is, with no switch: zero-copy receive and send, delta sync and shared deltas, and the same wire bytes
as a 64-bit host. Four columns of `tools/local_validate.sh` check them (daily and release tiers;
toolchain files in `cmake/toolchains/`): `msvc-x86-c++20` (Windows x86, MSVC 14.44 under wine,
`msvc-wine-x86.cmake`), `ndk-armv7-c++20` (Android armeabi-v7a, NDK r29 under qemu-arm,
`android-armv7.cmake`), `mingw-i686-c++20` (Windows x86, MinGW-w64 GCC under wine,
`mingw-w64-i686.cmake`) and `armhf-c++20` (Linux ARMv7, `linux-armhf.cmake`, qemu-arm). Each runs
the full CTest and reads the corpus the 64-bit reference build writes
([CLIENT_TARGETS.md](CLIENT_TARGETS.md)): every wire is accepted and saves back to the same bytes,
and the edits are the same bytes as the reference's. Windows x86 with clang-cl 19 (the same STL and
SDK as MSVC x86) was checked once by hand the same way.

What 32-bit hosts need to know:

- Each 8-byte scalar must be 8-byte aligned in a struct. ARMv7, Windows x86 (MSVC, clang-cl) and
  MinGW i686 are. i386 System V (Linux x86-32, Android x86) aligns `double` and 64-bit integers to
  4 bytes, and the build refuses it at compile time (the message names the flags): build i386 with
  `-malign-double -msse2 -mfpmath=sse`. `-malign-double` changes the layout of every struct with
  such a member, so the whole program (every object and library that shares those structs) needs
  it. Without it the records would hash to other fingerprints than on every other host, so no wire
  would interoperate.
- Floating point: build x86 with SSE2 (`-msse2 -mfpmath=sse`; MSVC x86 uses SSE2 by default; the
  MinGW i686 toolchain file sets it). x87 excess precision changes float results, not bytes.
- The address space is 4 GiB in all: the defaults for 32-bit targets are a 16 MiB maximum per buffer
  (`XBUFFER_DEFAULT_MAXIMUM_CAPACITY`) and 4 MiB first steps for relocating storage
  (`XBUFFER_RELOCATE_STEP_BYTES`, then doubling). A larger maximum is a request like any other:
  it fails cleanly (`capacity_exceeded` or `out_of_storage`) when the address space has no room.
  Virtual-memory storage aligns its reservation to the maximum's next power of two, so it briefly
  reserves about twice the maximum while it looks for an aligned range.
- A 32-bit Windows process has 2 GiB of address space unless it is linked large-address-aware
  (MSVC `/LARGEADDRESSAWARE`, MinGW `-Wl,--large-address-aware`), which gives it 4 GiB under 64-bit
  Windows. The MinGW i686 toolchain file links that way; the test suite needs it.
- A target without lock-free 64-bit atomics (32-bit PowerPC, MIPS32) links with `-latomic`: the
  library and the test support keep a few 64-bit atomic counters, and GCC turns them into
  libatomic calls there. The shared-memory publisher in `contrib/trading` needs lock-free 64-bit
  atomics and refuses such a target at compile time, so `test_shm_publish` and
  `test_public_headers_warnings` (which includes it) do not build there.
- vcpkg: the port leaves out x86 Linux and x86 Android (`supports`), because the stock triplets
  build i386 System V without `-malign-double`. A custom triplet carries the flags; `-msse2
  -mfpmath=sse` as above:

  ```cmake
  # my-triplets/x86-linux-aligned.cmake (Android: VCPKG_CMAKE_SYSTEM_NAME Android, plus the lines
  # of vcpkg's community x86-android.cmake: VCPKG_CMAKE_SYSTEM_VERSION, ANDROID_ABI=x86)
  set(VCPKG_TARGET_ARCHITECTURE x86)
  set(VCPKG_CRT_LINKAGE dynamic)
  set(VCPKG_LIBRARY_LINKAGE static)
  set(VCPKG_CMAKE_SYSTEM_NAME Linux)
  set(VCPKG_C_FLAGS "-malign-double -msse2 -mfpmath=sse")
  set(VCPKG_CXX_FLAGS "-malign-double -msse2 -mfpmath=sse")
  ```

  ```sh
  vcpkg install xbuffer --overlay-triplets=my-triplets --triplet x86-linux-aligned --allow-unsupported
  ```

  `--allow-unsupported` is needed because `supports` names the architecture and system, not the
  flags (in manifest mode: `VCPKG_OVERLAY_TRIPLETS`, `VCPKG_TARGET_TRIPLET` and
  `VCPKG_INSTALL_OPTIONS=--allow-unsupported`). A triplet's flags reach the ports vcpkg builds, not
  the application: the port is header-only, so the application and every library that shares its
  structs compile with the same flags (for example `CMAKE_CXX_FLAGS`); without them the build stops
  at the alignment check. Checked on Linux with GCC 13 (`-m32`): the package's test consumer
  (`packaging/test_consumer`) passes with the flags and is refused at compile time without
  `-malign-double`.
- Other 32-bit little-endian targets that meet the alignment rule (RISC-V 32, MIPS32 little-endian,
  x32, watchOS arm64_32) compile, but nothing has checked them.
- wasm32 has the same bytes but no virtual memory reservations: not supported.

## Big-endian hosts

Big-endian hosts (IBM Z s390x, POWER big-endian) are an opt-in extension, not part of the library:
build with `XBUFFER_PORTABLE=1` and use `contrib/portable/xbuffer_portable.hpp`
([contrib/portable](../contrib/portable/README.md)). A big-endian build without the switch does not
compile. If a big-endian host joins a deployment, it interoperates: the wire stays little-endian, the
host converts each image when it receives and when it sends, and it exchanges the same wires, deltas
and shared delta messages with every other host, byte for byte for the same edits (a raw
`touch(p, bytes)` delta can be a few bytes longer and `free_runs` emission is sent dense; both give
the same image). Nothing changes for the little-endian hosts. The cost stays on the big-endian host: no zero-copy, and a trusted receive or send of a 1 MiB
game state takes about 5 times as long as on a little-endian host (Apple M4 measurement of the
conversion walk). An image sent in host order by mistake is refused by the receiver's magic check;
fixed-size messages (`xbuffer_fixed_message.hpp`) fail to compile there. Details:
[DEPLOYMENT.md section 3.1](DEPLOYMENT.md#31-a-big-endian-host-in-the-deployment). The `s390x-c++20`
column checks it. The vcpkg port in `packaging/vcpkg` has the feature `big-endian`, off by default:
`xbuffer[big-endian]` turns the switch on for consumers and installs the conversion header as
`xbuffer_portable.hpp` (`packaging/README.md` in the repository).

## Validation scope

Results are per toolchain, not a promise for every compiler on an OS. GitHub's hosted runners build
C++20 and run the full CTest natively with GCC 13, Clang 18, MSVC and Apple clang, and with Clang 18
under ASan and UBSan, on every pull request and every push to `main` (`.github/workflows/checks.yml`). The record is
`tools/local_validate.sh` (Linux GCC 13/16, Clang 18, P2996, sanitizers, and the client columns) and the
platform runs in [CLIENT_TARGETS.md](CLIENT_TARGETS.md) (Android NDK, MSVC, clang-cl, MinGW, Apple
clang, Linux arm64, real devices). Every column runs the full CTest and checks the cross-compiler wire
corpus byte for byte; none of them is a timing result. Checked once by hand the same way (2026-12-09,
[CLIENT_TARGETS.md](CLIENT_TARGETS.md#one-time-all-architecture-run-2026-12-09)): Linux riscv64,
ppc64le, LoongArch64, i386, 32-bit PowerPC (big-endian), x86-64 GCC 14, and arm64 kernels with 4, 16
and 64 KiB pages.

FreeBSD and OpenBSD take the POSIX storage paths (mmap, mprotect, madvise): a reclaimed tail is
replaced by a fresh PROT_NONE mapping as on macOS, because their `MADV_DONTNEED` keeps page content,
and free slot pages go back with `MADV_FREE`. The `freebsd-c++20` column (daily and release tiers)
builds FreeBSD 15 x86-64 programs with Clang against the release's sysroot and runs the full CTest
and the corpus in a FreeBSD virtual machine (`tools/freebsd_vm.py`,
`cmake/toolchains/freebsd-x86_64.cmake`). OpenBSD 7.8 x86-64 was compiled and linked once (all 473
targets of the C++20 build, Clang against the release's sysroot) but has not run: OpenBSD has no
`mincore`, so the storage test skips its residency check there.

## Storage and ownership rules

- A strict per-buffer limit is `maximum_capacity(bytes)`. The default is
  64 MiB (16 MiB on [32-bit hosts](#32-bit-hosts)), or the initial length if
  larger; the payload ceiling is `0x7ffffff8`.
- A small buffer takes at least one page where it lives. RSS per small buffer (1,000 bytes of
  content) on arm64 kernels with 4, 16 and 64 KiB pages: the default 4.2, 8.2 and 8.2 KiB,
  `relocating()` 4.0, 16.1 and 64.5 KiB, VM storage 4.0, 16.0 and 64.3 KiB. Slot chunks and the
  owner table opt out of transparent huge pages (`MADV_NOHUGEPAGE`); VM storage keeps them, so with
  THP set to `always` a large VM buffer can be resident up to one huge page past its used bytes
  (2 MiB with 4 KiB pages, 32 MiB with 16 KiB pages).
- Growth defaults to `XGrowPolicy::InPlace` (in place up to the end of the
  storage); exhaustion throws `XBadAlloc`. `XGrowPolicy::Automatic` and
  `XBufferPool` are opt-in. Pool budgets bound idle cached reservations, not
  live owners or total process memory.
- Storage is chosen when a buffer is created (the low-level `storage_kind()` reports it,
  [user guide section 3.4](USER_GUIDE.md#34-storage-vm-pinned-slot-movable-slot)):
  - **VM** (a reserved virtual-memory range, address fixed for life): with an
    `XBufferPool`, with `with_storage(XStorage::Pinned)`, with Automatic growth
    and a maximum above `SLOT_MAX` (256 KiB − 64 B), or when the initial
    size is above `SLOT_MAX`.
  - **Pinned slot** (a slot of the library slab, address fixed for life):
    Automatic or Explicit growth with a maximum of at most `SLOT_MAX`.
  - **Movable slot** (by content, whatever the maximum): otherwise, which
    includes the default growth for small buffers and loads.
- Addresses stay fixed through Automatic growth, container mutation, save,
  `shrink_to_fit` and `reclaim_tail_pages`. On a movable slot, a proxy
  operation, the end of an `edit()` that outgrew the slot and `grow()` may move
  the payload to a larger slot (or to VM above `SLOT_MAX`, pinned from then on),
  and so may a reload (`XReceiver::reload`) and
  `set_growth_policy(XGrowPolicy::Automatic)`. A move invalidates plain root references,
  element pointers and borrowed spans; proxies (`root()`) re-resolve. `address_stable()` tells which case applies;
  use `with_storage(XStorage::Pinned)` for an address that never changes.
- `reserved_bytes()` counts page-rounded virtual address space (the slot size on
  a slot); `accessible_bytes()` counts enabled pages (the slot capacity on a
  slot), not RSS. Logical shrink retains enabled pages; `reclaim_tail_pages()`
  explicitly attempts page reclamation (a no-op on a slot). Freed slots stay in
  the process for reuse; `trim_slot_storage()` discards their pages.
- Container mutation can move or destroy elements. Borrowed spans and proxies do
  not own the buffer; a proxy of a destroyed buffer is stale. Use a
  buffer from one thread at a time, reads included; only reads through a const
  buffer may run on several threads, while none changes it
  ([user guide section 3.6](USER_GUIDE.md#36-threads-one-thread-per-buffer)).
- Library container mutations preserve logical contents on allocation failure;
  capacities and allocator bookkeeping need not roll back. User operation
  sequences and external constructor effects are not transactions.
- Arena memory allocated by hand (the low-level `allocator<T>()`, user guide section 11) and not
  reachable from the root must be released before `save_verified`; the exact
  coverage check rejects unreachable regions.
- Bound wire size, per-buffer capacity and aggregate in-flight work before
  accepting untrusted input. Verified validation is not cryptographic
  authentication; see [DEPLOYMENT.md section 4](DEPLOYMENT.md#4-untrusted-input).

All library headers installed by CMake (`xbuffer*.hpp`) are required for full
consumers. Keep header versions, compile-time options and toolchain settings
consistent across translation units.
Incompatible wire or source API changes come only in a new major version; ABI is
never promised. The core guarantees K0–K11 are in
[user guide section 8](USER_GUIDE.md#8-core-guarantees-and-api-stability), the three receive check tiers in
[section 4](USER_GUIDE.md#receiving-one-xreceiver-per-link).
