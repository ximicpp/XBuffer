# 2.4.0 version and toolchain compatibility

(The file name dates from the alpha period and is kept for link stability.) 2.0.0 is the first
public stable release of XBuffer V2: versions follow Semantic Versioning, with the wire format part of
the contract, so incompatible wire, delta or public API changes come only in a new major version
(`docs/RELEASING.md` section 1.1; the 2.0.0 previews and the pre-public `internal-3.x` and
`internal-4.x` iterations before it promised no compatibility). Teams pin their compiler,
schemas and wire format 3.0 (`docs/WIRE_FORMAT.md`) and run release acceptance tests for their
target platforms. The core guarantees K0–K11 are in `docs/USER_GUIDE.md` section 8. ABI
compatibility between versions is never promised.

## Version and toolchain

`XBUFFER_VERSION` at the source root (`share/XBuffer/VERSION` after install) is the single
text source of the full version `2.4.0`; the CMake project's numeric version is `2.4.0`.
Installed consumers request any compatible version of the same major version:

```cmake
find_package(XBuffer 2.0 CONFIG REQUIRED COMPONENTS full)
```

A prerelease accepts only unversioned discovery; assert its exact identifier (here a release
candidate `2.4.0-rc.1`):

```cmake
find_package(XBuffer CONFIG REQUIRED COMPONENTS full)
if(NOT XBuffer_VERSION STREQUAL "2.4.0-rc.1")
    message(FATAL_ERROR "This consumer requires XBuffer 2.4.0-rc.1")
endif()
```

Storage consumers use `COMPONENTS storage` and `XBuffer::storage` instead. Stable releases use
`SameMajorVersion` compatibility; prereleases (`-(alpha|beta|preview|rc).N`) reject numeric, `EXACT` and
version-range lookups so a prerelease is never taken for a stable version. In source builds the full
version variable is `XBUFFER_VERSION_FULL`.

All full-library targets are little-endian, 64-bit or 32-bit (big-endian hosts only through the opt-in
`XBUFFER_PORTABLE` extension, `contrib/portable`), and provide two build paths that write
byte-identical wire format 3.0 outputs (`docs/CLIENT_TARGETS.md`):

- **C++20 / C++23 field-list builds** (`-DXBUFFER_CXX_STANDARD=20|23`): require only a standard
  C++20/C++23 native compiler (Windows MSVC 19.44+ with `/Zc:preprocessor`, clang-cl, MinGW-w64 GCC,
  Android NDK Clang 18+, Apple clang 21+ for macOS 12+ / iOS 15+, Linux GCC 13+ / Clang 18+) and **zero
  external submodules or third-party headers**. Each record declares one `XBUFFER_RECORD` field list.
- **C++26 reflection builds** (`-DXBUFFER_CXX_STANDARD=26`): require GCC 16+ (`-freflection`,
  `<meta>`) or the pinned P2996 Clang toolchain (`<experimental/meta>` and matching libc++). Ordinary
  C++26 compilers without P2996 reflection are not substitutes for the reflection path.

The pinned recipes and dependency sources (needed only for the C++26 reflection/signature tools) are
in `docs/PACKAGING.md`, `toolchains/README.md` and `toolchains/vm-validation.json`; these recipes are
not copied into the install prefix. Support verdicts are given per concrete profile; full compiler
support cannot be inferred from an OS API being present. Results from WSL, QEMU, simulator and Docker
must keep their actual virtualization/emulation category.

Within one executable, use consistent production headers, toolchain and compile options. Macros such
as `XBUFFER_DEFAULT_MAXIMUM_CAPACITY` and `XBUFFER_USE_PMR` must be consistent across all translation
units. The validated multi-translation-unit install and source consumption does not extend to ABI
guarantees for shared libraries, dynamic plugins, crossing CRTs, mixed standard libraries or mixed
header versions.

## Wires and input

This version reads and writes wire format 3.0 and rejects older formats by name (`docs/WIRE_FORMAT.md`
section 3). Which types a wire can hold is in the user guide (`docs/USER_GUIDE.md` section 2), how a
type changes between versions in `docs/SCHEMA_EVOLUTION.md`.

A checked load proves that a message is well formed, not who sent it or that its values make sense: use
TLS or signatures, set a `maximum_capacity`, and check the values (`docs/DEPLOYMENT.md` sections 4 and
5).
