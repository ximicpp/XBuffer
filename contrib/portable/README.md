# Portable hosts (contrib)

XBuffer's own platform is 64-bit little-endian: Linux, Windows, macOS, iOS and Android on x86-64 and
arm64. This page covers 32-bit little-endian hosts (Android armeabi-v7a, Linux armhf, Windows x86,
MinGW i686). The image does not depend on the pointer width, so these hosts use the library as it
is: the image in memory is the wire, zero-copy, delta sync and shared deltas included. They need no
code from this directory, only the switch below.

## The switch

Without `XBUFFER_PORTABLE=1` the library refuses a 32-bit target at compile time (the message names
this page). On a 64-bit little-endian target the switch changes nothing. In CMake:
`-DXBUFFER_PORTABLE=ON` (the toolchain files `cmake/toolchains/linux-armhf.cmake` and
`mingw-w64-i686.cmake` turn it on), or `target_compile_definitions(app PRIVATE XBUFFER_PORTABLE=1)`.

## Support

| Host | Image in memory | Zero-copy | Delta sync, shared deltas | Checked by |
| --- | --- | --- | --- | --- |
| 64-bit little-endian | the wire | yes | yes | every validation tier |
| 32-bit little-endian | the wire | yes | yes | `armhf-c++20` (qemu-arm), `mingw-i686-c++20` (wine) columns of `tools/local_validate.sh` |

Both 32-bit columns run the full CTest and read the corpus the 64-bit reference build writes: every
wire is accepted and saves back to the same bytes, the edits are the same bytes, and the corpus they
write is byte-identical to the reference ([CLIENT_TARGETS.md](../../docs/CLIENT_TARGETS.md)).

What 32-bit hosts need to know:

- Each 8-byte scalar must be 8-byte aligned in a struct. armv7, Windows x86 (MSVC, clang-cl) and
  MinGW i686 are; i386 System V (Linux x86-32, Android x86) is not without `-malign-double`, which
  the build refuses. Build i386 with `-malign-double -msse2 -mfpmath=sse`, and MinGW i686 with
  `-msse2 -mfpmath=sse` (its toolchain file does): x87 excess precision changes float results, not
  bytes.
- The address space is 4 GiB in all: the defaults for 32-bit targets are a 16 MiB maximum per buffer
  (`XBUFFER_DEFAULT_MAXIMUM_CAPACITY`) and 4 MiB first steps for relocating storage
  (`XBUFFER_RELOCATE_STEP_BYTES`, then doubling). A larger maximum is a request like any other:
  it fails cleanly (`capacity_exceeded` or `out_of_storage`) when the address space has no room.
  Virtual-memory storage aligns its reservation to the maximum's next power of two, so it briefly
  reserves about twice the maximum while it looks for an aligned range.
- A 32-bit Windows process has 2 GiB of address space unless it is linked large-address-aware
  (MSVC `/LARGEADDRESSAWARE`, MinGW `-Wl,--large-address-aware`), which gives it 4 GiB under 64-bit
  Windows. The MinGW i686 toolchain file links that way; the test suite needs it.
- wasm32 has the same bytes but no virtual memory reservations: not supported.
