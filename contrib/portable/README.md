# Big-endian hosts (contrib/portable)

XBuffer's own platform is little-endian, 64-bit or 32-bit: Linux, Windows, macOS, iOS and Android on
x86-64, arm64, ARMv7 and x86 ([32-bit hosts](../../docs/BUILD_AND_PLATFORMS.md#32-bit-hosts) need no
switch). This page covers the big-endian hosts (IBM Z s390x, POWER ppc64 big-endian), an opt-in
extension: the wire stays little-endian; a big-endian host keeps its images in host order and
converts at the boundary with `xbuffer_portable.hpp`, which also gives it delta sync, shared deltas
and the publisher. Build with `XBUFFER_PORTABLE=1`.

**A big-endian host in a deployment** ([DEPLOYMENT.md section 3.1](../../docs/DEPLOYMENT.md#31-a-big-endian-host-in-the-deployment)):

- It interoperates: it sends and receives the same little-endian wires, image deltas, key deltas and
  shared delta messages as every other host, byte for byte for the same edits (a raw
  `touch(p, bytes)` can make a big-endian image delta a few bytes longer, and `free_runs` emission is
  sent dense; both give the same image).
- Nothing changes for the little-endian hosts: the same code, bytes and speed.
- The cost stays on the big-endian host: no zero-copy, one conversion per send and per receive. A
  trusted receive or send of a 1 MiB game state takes about 5 times as long as on a little-endian host
  (4.8-5.6x; measured on Apple M4 by running the same conversion walk, no big-endian hardware timed);
  each image delta copies and converts the whole image on both sides.
- Mistakes fail closed: a big-endian build without `XBUFFER_PORTABLE=1` does not compile, nor does
  delta sync without this header first; an image sent in host order by mistake is refused by the
  receiver's magic check (`bad_magic`).
- Fixed-size messages (`contrib/trading/xbuffer_fixed_message.hpp`) fail to compile on a big-endian
  host: they are host-order bytes with nothing to convert them by.

The header is not part of the library: `xbuffer.hpp` does not include it and the CMake package does
not install it. It uses library internals, so take it from the same XBuffer version as the library,
with the XBuffer source root on the include path:

```cpp
#include "contrib/portable/xbuffer_portable.hpp"
```

On a big-endian host this header comes before any XBuffer header in every translation unit that uses
delta sync, shared deltas or the publisher (it includes the library itself). If an XBuffer header
came first, the header stops the build with `#error`; without the header, those calls fail to compile
with a message that names this page.

## The switch

Without `XBUFFER_PORTABLE=1` the library refuses a big-endian target at compile time (the message
names this page). On a little-endian target the switch changes nothing. In CMake:
`-DXBUFFER_PORTABLE=ON` (the toolchain file `cmake/toolchains/linux-s390x.cmake` turns it on), or
`target_compile_definitions(app PRIVATE XBUFFER_PORTABLE=1)`. With the vcpkg port in
`packaging/vcpkg`: install `xbuffer[big-endian]`, which puts `XBUFFER_PORTABLE=1` on
`XBuffer::xbuffer` and installs this header as `xbuffer_portable.hpp` (`#include <xbuffer_portable.hpp>`);
without the feature a big-endian triplet fails to build the port at the same check.

## Support

| Host | Image in memory | Zero-copy | Delta sync, shared deltas | Checked by |
| --- | --- | --- | --- | --- |
| little-endian, 64-bit or 32-bit | the wire | yes | yes | every validation tier; 32-bit: [32-bit hosts](../../docs/BUILD_AND_PLATFORMS.md#32-bit-hosts) |
| big-endian | host order | no: one reversal per send and per receive | yes, with this header first (below) | `s390x-c++20` (qemu-s390x) column |

The `s390x-c++20` column of `tools/local_validate.sh` runs the full CTest and reads the corpus the
little-endian reference build writes through this header ([CLIENT_TARGETS.md](../../docs/CLIENT_TARGETS.md)):
every wire is accepted and saves back to the same bytes, and the edits are the same bytes as the
reference's.

## Converting at the boundary

A big-endian host converts each wire it receives to host order and each wire it sends to
little-endian. Received bytes are not trusted: the conversion checks every range it follows, refuses a
block reached twice, and leaves what it lets through to the receive check that follows.

```cpp
namespace portable = xbuffer::portable;

// Receive: convert in place, then any core receive.
std::span<std::byte> wire = ...;                     // a dense wire from the network
if (auto s = portable::to_host<State>(wire); !s) return s;
auto loaded = receiver.load<State>(wire);            // or reload, view, XBuffer<State>::try_load

// Send: any core save, then convert in place.
std::string out;
if (auto s = buffer.try_save_verified_into(out); !s) return s;
if (auto s = portable::to_wire<State>(out); !s) return s;
```

Or in one call each:

| Call | Does |
| --- | --- |
| `portable::try_load<T>(wire, cap)` | copies a wire (dense or sparse), converts it, `XBuffer<T>::try_load` |
| `portable::try_save_verified(buffer, options)` / `_into(buffer, out, options)` | core save, then `to_wire` |
| `portable::try_save_compact(buffer, options)` / `_into(buffer, out, options)` | core compact save, then `to_wire` |
| `portable::to_host<T>(span)`, `portable::to_wire<T>(span or string)` | the conversion in place |
| `portable::densify(wire)` | a sparse wire (an extent table) as the dense image |
| `portable::peek_wire_fingerprint(wire)` | the little-endian header's fingerprint |
| `portable::make_schema_hello`, `accept_schema_hello`, `read_schema_ack` | the handshake, little-endian on the wire |

On a little-endian host every call forwards to the core and the conversions do nothing, so code
written once against `xbuffer::portable` costs nothing there.

What converts:

- The header's fields, the free directory and the first two words of each free block.
- Every scalar and enum of 2, 4 or 8 bytes, array elements, the heads of strings and containers and
  the elements of containers, the alternative an `XVariant` holds, the value of an `XOptional`
  whatever its state.
- A container's capacity slack, as elements: `erase` and `pop_back` leave the old elements' bytes
  there, and both byte orders must send the same wire. Their heads are reversed but not followed.
- Nothing else: characters, one-byte values, `std::byte`, `XSpare` and `XVariantSpare` room,
  padding, the bodies of free blocks, and an `XVariant` whose index this program does not know (a
  later version's alternative, kept as the sender wrote it). An `XString`'s capacity word is
  little-endian on every host, so an inline string is the same 12 bytes everywhere.

Limits of big-endian hosts:

- A big-endian sender emits dense or compact wires; `XWireEmission::free_runs` is sent dense (it
  loads as the same image).
- A receive costs a copy and a walk of the image more than on a little-endian host, a send a walk.
- `to_host` takes dense wires; `try_load` also takes sparse ones (it densifies them first).

## Delta sync, shared deltas and the publisher on big-endian hosts

With this header first, a big-endian host has the same calls as a little-endian one
([DELTA_SYNC.md](../../docs/DELTA_SYNC.md), [SHARED_DELTA.md](../../docs/SHARED_DELTA.md)), and they
write and read the same bytes: image deltas, key deltas and shared delta messages are little-endian,
and for the same edits a big-endian sender's delta is the little-endian sender's delta byte for byte
(except after `touch(p, bytes)`, below).
The conversions are inside the calls; there is nothing to convert by hand. What differs:

- Image delta, sender: the baseline keeps a little-endian copy of the image, so each delta copies and
  converts the whole image before it compares (a cost proportional to the used bytes, on top of the
  comparison). `touched_only` still sends only the touched blocks; it saves bytes, not this walk.
- Image delta, receiver: each delta converts the replica to little-endian in scratch, patches it,
  checks the digest, converts it back and verifies the result in full (or admits it, on the trusted
  tier); a rejected delta leaves the replica as it leaves a little-endian one. So `last_check()` is
  `key`, `full` or `admit`, never `none` or `in_place`, and each delta costs a copy and two walks of
  the image and a full verification. The walk back to host order checks every range it follows, so
  admit there also refuses a result whose heads point outside the image, which admit on a
  little-endian host does not look at.
- `touch(p, bytes)` widens to the 8-byte words it meets (a scalar's changed bytes sit elsewhere in its
  little-endian form), so its delta may carry a few more bytes; `touch_set` and `touch(value)` touch
  what a little-endian host touches.
- Shared deltas and the publisher: the framing is read and written little-endian, and each record's
  bytes are converted as they are written or applied (an `XVariant`'s held alternative included). The
  cost is a copy and a reversal per changed record.

The tests: `tests/test_portable.cpp` (the conversion on every host), the `--portable` mode of
`tests/test_cross_compiler_wire.cpp` (the corpus that x86-64 writes, read, edited and written on
s390x; delta streams that x86-64 writes give s390x the same replica images, and s390x writes the
same delta bytes) and the fuzz target `tests/fuzz/fuzz_portable_reverse.cpp`. The s390x column runs
the whole delta and shared delta suite, the format tests that pin their bytes included, and every
big-endian test program compares each received image delta's result with the sender's little-endian
image byte for byte (`XBUFFER_TEST_DELTA_SNAPSHOTS`). The fuzz target
`tests/fuzz/fuzz_delta_sync.cpp` built as `fuzz_delta_wire_path` runs the big-endian receive path on a
little-endian host next to the usual one and requires the same verdict, error, payload and cursor (the
conversions do nothing there; `fuzz_portable_reverse` fuzzes them).
