# XBuffer Deployment Guide (2.5.0)

This guide is for engineers integrating XBuffer into servers and clients. It covers the
prerequisites for releases, security and networking. API usage is in [USER_GUIDE.md](USER_GUIDE.md).

## 1. Scope

XBuffer moves mutable state **between C++ programs that share the same schema**: between servers,
and between servers and clients. Compilers and platforms may differ; the schema must be the same.
.NET programs can take part with C# code generated from the C++ types ([CSHARP.md](CSHARP.md),
experimental). It is not a protocol for other languages and not a long-term storage format.

Server to client is a core use case, next to server to server ([README](../README.md)). Client status
in 2.5.0 (details in [CLIENT_TARGETS.md](CLIENT_TARGETS.md)):

- Clients build with the C++20/C++23 field lists (`XBUFFER_RECORD`, each platform's native
  compiler, zero submodules) and servers with C++26 reflection; the wire is byte-identical.
- For 2.5.0 the full CTest passed on these targets, and each of them read the Wire 3.0 reference corpus
  written by the server and wrote the same bytes: Windows x64 (MSVC 19.44 C++23, clang-cl 19,
  MinGW-w64 GCC) and Windows x86 (MSVC 19.44, MinGW-w64 GCC) under Wine; Android arm64-v8a (NDK r29 and
  r30) and armeabi-v7a (NDK r29) under QEMU. The full CTest also passed natively with MSVC C++20 on
  Windows x64 and with Apple clang 21 on macOS arm64.
- Dated results on Apple systems and phones: on 2026-11-24, before 2.0.0, a physical Android 11 phone
  (arm64-v8a, NDK 27) and an iPhone 15 Pro Max (`XBUFFER_USE_PMR=0`), and the iOS simulator on
  internal-4.2.0, passed the full CTest and the same corpus check.
- End-to-end demo (`demo/mapstate`): a Linux server to Windows, Android emulator, iOS simulator and
  macOS clients all run. Real devices: internal-3.2.0-rc.1 passed every functional check on one Android 11
  phone (record in [validation/2026-10-28-rc1-platform](validation/2026-10-28-rc1-platform/README.md)),
  and on an iPhone 15 Pro Max (iOS 26.6.2) CTest, the reference corpus and both demo clients all
  passed; steps in [DEVICE_TESTING.md](DEVICE_TESTING.md).
- Client performance data exists only for slg on one iPhone 15 Pro Max ([DEVICE_TESTING.md](DEVICE_TESTING.md)
  section 9: in scenarios A, B and C xbuffer takes 0.18 to 0.31 of FlatBuffers' time, D read-only
  battle report 0.86); all other timing comes from Apple M4.

## 2. Same-version releases

- The schema fingerprint in the wire header must match the receiver's type exactly (core guarantee
  K6); otherwise the wire is rejected. Section 2.1 describes the one kind of change that keeps the
  fingerprint.
- All programs that exchange data (every server, every platform's clients) must be built from **the
  same schema definitions** and released together.
- **Any server update that changes the schema must ship together with the clients.** Mobile game
  clients go through app store review, so plan release cycles around the clients.
- When a client version is behind, reject it by version number at login or handshake instead of
  waiting for the load to fail. `wire_schema_hash_v<T>()` can be part of the handshake and
  compared when the session is set up.
- During rolling upgrades between servers, old and new versions must not mix the same kind of data.
  Switch in batches (only servers of the same version talk to each other at any time), or export with
  the old program and import with the new one during the switch.
- Old and new versions can talk without releasing together when the new one only adds fields in
  reserved bytes; see section 2.1.

### 2.1 Add-only versions and generations

[SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md) has the rule. In short:

1. **Reserve bytes in every release** (`XSpare<N>` at the end of the records that will grow). A later
   version that only takes new fields from them and declares `XBUFFER_SCHEMA_FAMILY` keeps the
   fingerprint and the bytes: servers and clients of every version of the family talk with no
   conversion, deltas included, and update in any order. "Server and clients release together" above
   does not apply to such a change.
2. **Any other change is a new generation**: the handshake (`XSchemaHello` on connect,
   `accept_schema_hello` on the server) refuses a peer of another generation with `reject_unknown`, the
   client prompts for an update, and the connection closes. Release such a change with the clients, or
   run the old and the new service side by side until the old clients are gone. Nothing converts
   messages per peer.
3. **Stored data of an older generation** is converted by the application: load it with the old
   generation's types, write the new ones, save; keep a backup of the old images until then
   ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md) section 6).

At release, pin the current version in a snapshot header and compare the working root types with it at
compile time ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md) section 7), to catch renaming fields without a
layout change, or a fingerprint change declared neither as an added field nor as a new generation.

## 3. Build consistency

Toolchains the project checks. Section 1 says which of them ran for 2.5.0; Linux arm64 and real devices ran
at the dates in [CLIENT_TARGETS.md](CLIENT_TARGETS.md):

| Use | Platform | Compiler and standard library |
| --- | --- | --- |
| Server | Linux x86-64, Linux arm64 | GCC 16.2 (libstdc++), or clang-p2996 `d77eff1` (with its libc++). Both produce byte-identical wires and can be mixed |
| Client | Windows x64 | MinGW-w64 GCC 16.2 (`tools/build_mingw_toolchain.sh`, `cmake/toolchains/mingw-w64-x86_64.cmake`). GCC's MinGW TLS is emulated, so per-thread caches are off on this target (`XBUFFER_THREAD_CACHES=0`) |
| Client | Android, iOS, macOS, Windows (MSVC, clang-cl) | The C++20/C++23 field-list build: MSVC 19.44 (C++20 and C++23), clang-cl 19 and MinGW-w64 GCC; Apple clang 21 (deployment targets macOS 12.0 and iOS 15.0 or later); Android NDK r29 and r30. What ran for this release is in section 1; every target is in [CLIENT_TARGETS.md](CLIENT_TARGETS.md) |
| Client, 32-bit | Windows x86, Android armeabi-v7a, Linux armhf | The same compilers' 32-bit targets: MSVC 19.44 x86 and MinGW-w64 i686 (under wine), NDK r29 armeabi-v7a and GCC armhf (under qemu-arm), each a column of `tools/local_validate.sh`; see [BUILD_AND_PLATFORMS.md](BUILD_AND_PLATFORMS.md#32-bit-hosts) |

- Pinned compiler sources: clang-p2996 in `toolchains/README.md`, the GCC 16 image digest in
  `tools/local_validate.sh`, and the MinGW toolchain recipe in `tools/build_mingw_toolchain.sh`.
  MSVC and clang-cl have no reflection and can only use the C++20 field-list build.
- MinGW and MSVC have different C++ ABIs: an XBuffer module built with MinGW can only be used by an
  MSVC-built engine through a C interface.
- Within one executable, all translation units must use the same header version, compile options
  and dependencies. The same applies to the hardening switches (`XBUFFER_HARDENED`,
  `XBUFFER_SCRUB_*` and others, V2_THREAT_MODEL section 4.1): they change the behavior of inline
  functions. Sender and receiver need not use the same switches; the wire format does not depend on
  them.
- Type signatures (K7): pin every root type you send or receive with `XBUFFER_PIN_SCHEMA`
  ([SCHEMA_PINS.md](SCHEMA_PINS.md)) and put the pin file in the server's and every client's build.
  If any build computes a different layout, compilation fails right away instead of the load
  rejecting at run time. When changing the schema on purpose, regenerate the pin file and review its
  diff. Pins only detect layout changes; version mismatches are still handled per section 2.
- Platforms: little-endian, 64-bit or 32-bit, with no switch; every one writes the same wire bytes
  ([BUILD_AND_PLATFORMS.md](BUILD_AND_PLATFORMS.md#32-bit-hosts): i386 System V needs
  `-malign-double`, 32-bit Windows links large-address-aware, 32-bit targets default to a 16 MiB
  maximum per buffer). Big-endian hosts are an opt-in extension (section 3.1).

### 3.1 A big-endian host in the deployment

Big-endian hosts (IBM Z s390x, POWER big-endian) are not part of the library but an opt-in
extension: they build with `XBUFFER_PORTABLE=1` and `contrib/portable/xbuffer_portable.hpp`
([contrib/portable](../contrib/portable/README.md)). If one joins a deployment:

- **It interoperates.** The wire is little-endian on every host. A big-endian host converts each
  image to host order when it receives it and back to little-endian when it sends it, so it
  exchanges the same wires, image deltas, key deltas and shared delta messages with every other
  host, byte for byte for the same edits, and the handshake and schema fingerprints are the same.
  Two sends may differ in length but not in the image they give: a raw `touch(p, bytes)` can make
  a big-endian image delta a few bytes longer (it widens to 8-byte words), and `free_runs` emission
  is sent dense.
- **Nothing changes for the little-endian hosts:** the same code, bytes and speed; they read a
  big-endian peer's wires and deltas as they read a little-endian peer's.
- **The cost stays on the big-endian host.** It has no zero-copy: each receive copies and converts
  the image, each send converts it. Measured on Apple M4 by running the same conversion walk (no
  big-endian hardware has been timed), a trusted receive or send of a 1 MiB game state takes about
  5 times as long as on a little-endian host (4.8-5.6x), a receive with full verification 1.3-3.8
  times, and a small state more (a 9 KiB player: 80 ns becomes about 1.07 µs). Each image delta
  copies and converts the whole image on both sides, and the receiver then verifies the result in
  full (or admits it on the trusted tier); each shared-delta record is copied and reversed. Budget
  that host's CPU accordingly.
- **Mistakes fail closed.** A big-endian build without `XBUFFER_PORTABLE=1` does not compile, nor
  does a translation unit that uses delta sync, shared deltas or the publisher without the contrib
  header included first. An image sent in host order by mistake (without the conversion) is refused
  by the receiver's magic check (`bad_magic`), never read as data.
- **No fixed-size messages there.** Fixed-size messages ([FIXED_MESSAGE.md](FIXED_MESSAGE.md)) are a record's host-order bytes with nothing to convert them by, so they fail to compile on a
  big-endian host; it sends those records in an XBuffer image.

The `s390x-c++20` column of `tools/local_validate.sh` (qemu-s390x, daily and release tiers) checks
this: the full CTest, the little-endian reference corpus read, re-saved and edited to the same bytes,
and delta streams applied to the same images ([CLIENT_TARGETS.md](CLIENT_TARGETS.md)).

## 4. Untrusted input

Data sent by clients to the server, and any data from the network, is untrusted input.

- **Always receive through `XBuffer<T>::load` / `try_load` or an `XReceiver`, and always
  set `maximum_capacity`** (section 5). Checking the actual wire length is not enough: a sparse wire
  can declare a size close to the payload limit (about 2 GiB) in a few hundred bytes and make the
  receiver reserve that size and validate the whole graph, exhausting resources. Without a limit,
  the library rejects larger wires before reserving, using the default limit (64 MiB, adjustable with
  `XBUFFER_DEFAULT_MAXIMUM_CAPACITY`), and the error names the declared size and the limit; but the
  default is a fallback, not a budget for each request, so set it explicitly per section 5 when
  receiving untrusted data. The structural safety guarantee (K4) assumes a limit is set.
- Receive client uplink with `XReceiver<XLink::from_client>`: it checks by default (`view` uses the
  bounds tier, `reload` and the others the full tier), and the trusted tier does not compile on it.
  `-DXBUFFER_CHECK_UPLINK=0` turns that default off (a switch since 2026-11-17, default 1): the client
  link then checks only the wire header, like the trusted links. **Do not build a server that faces
  outside clients with it**; any client could then send one crafted message that makes the server
  read or write out of bounds (V2_THREAT_MODEL section 4.1).
- Skipping the check (`XReceiver` on a trusted link, or the low-level unverified load of USER_GUIDE
  section 11) is only for in-process or already authenticated data.
- **What validation guarantees**: after validation passes, typed access to the root object graph does
  not go out of bounds, and the structure matches the schema (truncation, out-of-bounds, overlap,
  incomplete tiling, invalid bools, unordered sets and schema mismatch are all rejected).
- **What validation does not guarantee**: authenticity and integrity of the content. Data in which only
  an integer field value was changed is accepted. The wire header (format 3.0) has no checksum field,
  no signature and no MAC. Values are not checked either: an `XString` holds any bytes (no UTF-8
  check, NUL allowed), an enum field can hold a value that is none of its enumerators, and a
  floating-point field can hold NaN or an infinity.
- **So these must be done outside the library**:
  - Source authentication and integrity: TLS or message signatures;
  - Business validity checks: field value ranges, enum values, string encoding, permissions, rates,
    as for any business input;
  - Resource limits (section 5).

### 4.1 No stale data in the wires you send

A wire is the raw bytes of the arena, so before sending to clients make sure it contains nothing that
should not be sent. The default build does not zero what containers vacate, record padding, or what a
buffer held before a `reset()` (performance first, V2_THREAT_MODEL section 4.1): `save_verified`,
`borrow_wire` and delta sync may send elements already erased, and content of an earlier message.

**Mark every root type that clients receive**, in the header that declares it, at global scope:

```cpp
XBUFFER_RECORD(WorldView, tick, units, spare)
XBUFFER_REGISTER_SCHEMA_NAME(WorldView, "game.WorldView")
XBUFFER_CLIENT_VISIBLE(WorldView)
```

A send of a marked type that could carry such bytes does not compile, and the message says what to change:

| Use of a marked type | Default build | With `XBUFFER_SCRUB=1` |
| --- | --- | --- |
| `save_verified`, `borrow_wire`, `save_delta` | Does not compile | Compiles |
| `save_compact` | Compiles | Compiles |
| Only receives and reads (a client) | Compiles | Compiles |
| Any send, and a record in the type has implicit padding | Does not compile: make the padding a field (`XSpare<N>`) | Does not compile |
| Any send, and a map entry in the type has implicit padding (`XMap<std::int32_t, std::int64_t>`) | Does not compile | Compiles: the library zeroes it |

So a program that sends to clients does one of two things:

- **Turn zeroing on with `XBUFFER_SCRUB=1`** (CMake: `-DXBUFFER_SCRUB=ON`), in every unit of the program.
  It turns on the four switches `XBUFFER_SCRUB_POPPED`, `XBUFFER_SCRUB_ERASED`, `XBUFFER_SCRUB_PADDING` and
  `XBUFFER_SCRUB_RESET`. In a pilot-scale measurement of one game world they changed the bytes by at most
  0.1% and no path by more than the run-to-run noise of about 10%, except that receiving a migrated
  object into a buffer that is `reset()` first took about 17% longer, less than 1 µs per frame.
  V2_THREAT_MODEL section 4.1 has the instruction counts of each switch. `XBUFFER_HARDENED=1` turns on the
  same four, and also checks and restrictions that have nothing to do with stale data.
- **Send with `save_compact`** where the build cannot change: it writes no holes, and rewrites slack and
  string tails as 0. It takes two to three times as long as sending the image.

What the mark does not do:

- **It is on the type, not on the connection.** The old bytes come from the program that changes the
  object, often not the one the client is connected to: a gateway built with `XBUFFER_SCRUB=1` still
  forwards what a map server built without it left in the object. With the mark in the shared header, each
  of these programs is checked where it sends.
- **An unmarked type gives no hint.** Nothing in the library knows that a type goes to clients; the
  checklist in section 7 has a line for it.
- **Objects written without the switch keep their old bytes**: saves made before the switch was on, and
  images received from a program without it. Call `relayout()` once on such an object before it is sent
  to a client; it lays the content out anew and leaves the rest behind.
- **It says nothing about live data**, nor about bytes a client wrote (section 4.2). Shared deltas
  (`XSyncPublisher`, `XSyncWriter`) hold field values only and need neither the mark nor the switch.

**Split data by who may see it.** Everything alive in a buffer is sent, so server-internal fields and
other players' data do not belong in an object that goes to a client. Keep the part of an entity that
clients see as an object of its own and change it together with the server's part. Copying the visible
fields into a message at each send costs more: 0.50 µs for one send and one receive of a game unit,
against 0.33 µs when the visible part already was an object.

Where the bytes come from; the threat model (`docs/V2_THREAT_MODEL.md` section 3.2) measured each source:

| Source | Default build | With the switch | What you need to do |
| --- | --- | --- | --- |
| P1 freed blocks (holes): old blocks left after replacing a string with a longer value, erasing elements, or vector migration | Blocks are zeroed when freed, so holes in the arena are themselves 0 (not a switch) | Same | When forwarding received data, the bytes in the sender's wire holes are sent on unchanged (they are the sender's bytes, not this end's memory). Rebuild with `save_compact` before forwarding, see section 4.2 |
| P2 spare container capacity: old elements in `[size, capacity)` after `clear()`, shrinking `resize()`, `erase`, `pop_back`; old string tails after shortening | Old elements and characters stay in the slack and are sent with the wire until a later append overwrites them | Vacated bytes are zeroed on shrink (`XBUFFER_SCRUB_ERASED`, `XBUFFER_SCRUB_POPPED`; `clear()` is therefore O(n)) | `XBUFFER_SCRUB=1`, or send with `save_compact` |
| P3 implicit padding bytes in structs | Padding carries bytes from the value the element was built from (usually on the stack) or, after a reset, bytes of the previous content; wires with the same content may differ. Every path copies padding as it is, `save_compact` included. `XMap` entries are records too (`XMap<std::int32_t, std::int64_t>` has 4 padding bytes per entry) | Container elements built or moved by the library (including `XMap` key-value pairs) have their padding zeroed (`XBUFFER_SCRUB_PADDING`) | Give records no implicit padding: `XBUFFER_CLIENT_VISIBLE(T)` checks it where T is sent, `XBUFFER_REQUIRE_NO_PADDING(T)` where it is declared (put one on each record to find the padded one), `XBUFFER_REJECT_IMPLICIT_PADDING` for every type of the build. Types without implicit padding are not affected |
| P4 content from before a reset: after `reset()`, bytes of the previous content stay in the slack, string tails and padding of the new content's blocks | Not zeroed. **One send buffer that builds messages for different receivers in turn carries content of the previous receiver's message inside the next wire** | `reset` zeroes all used bytes (`XBUFFER_SCRUB_RESET`) | `XBUFFER_SCRUB=1`, or send with `save_compact` (only for types without implicit padding, P3), or give each receiver its own buffer |

Validation only guarantees structural safety and does not check content; see "What validation does not
guarantee" above.

### 4.2 Forwarding client uplink data: rebuild with `save_compact`

When the server forwards client A's uplink data to client B (chat, parties, trading, spectating), do
**not** load and then directly `save_verified`. Validation checks only
structure, not whether the bytes in holes and container slack are 0, so A can write anything there,
the full check still accepts it, and `save_verified` sends it to B unchanged. This is not a memory
safety problem; it is a side channel that bypasses business checks.

Rebuild with `save_compact` before forwarding:

```cpp
auto in = XBuffer<ChatMsg>::load(wire_from_a, maximum_capacity(1u << 20));
// ... business checks ...
std::string to_b = in.save_compact();   // not in.save_verified()
```

`save_compact` rewrites the wire from the object graph, and clears these places that A could write:

- Holes: not written;
- Container slack (`[size, capacity)`): reallocated at the new capacity, with the slack written as 0;
- Bytes after a string's length: zeroed (for inline strings validation already requires this part to
  be 0).

It **does not cover** two places, which need separate handling:

- **Implicit padding in structs**: the root object and container elements are copied as whole bytes,
  so padding bytes are carried along, and validation does not check padding. Forwarded types must
  have no implicit padding: add `XBUFFER_REQUIRE_NO_PADDING(T)` to the forwarded root type (it also
  checks the records and container elements it contains), or define `XBUFFER_REJECT_IMPLICIT_PADDING`
  globally, so padding fails to compile; add explicit fields per the error.
- **The field values themselves**: scalars and string contents are what A sent, and `save_compact`
  forwards them as they are. Check them as ordinary business input (length, range, banned words and
  so on).

Read-only forwarding can pass `XCompactOptions{.slack_div = 0}` for the smallest wire; use the default
slack when B will keep modifying.

### 4.3 Receive, modify, send again: rules for passing data along

Between little-endian machines (64-bit or 32-bit) the wire is the buffer itself: after a checked load
the receiver reads and writes directly in the buffer, with no field-by-field decoding; when done it
sends with `save_verified`, and the next hop runs the checked load again. (A big-endian host converts
once per receive and once per send, section 3.1.) The `demo/mapstate` client's
`--edits` runs exactly this chain: after receiving a snapshot the client deletes a unit in its own
buffer, changes hp and behavior, adds a unit and makes a short name longer, then sends it up with
`save_verified`; server A accepts and checks it, rebuilds it with `save_compact` and forwards it to
another client, which validates it again. There are four rules.

1. **Always fully validate what you receive from a peer, with a limit.** Uplink data uses
   `XBuffer<T>::load` or `XReceiver<XLink::from_client>` with `maximum_capacity` (the demo uses 1 MiB, see section 5). Validation only
   proves structural safety; the content was written by the peer and needs separate checks:
   - Check business fields as ordinary input. The demo's `checks::edit_sanity_of` checks that
     coordinates are in view, the ranges of hp and behavior, name length and that ids are unique.
   - To confirm that what arrived is what the peer meant to send, carry an application-level digest
     in the protocol. The demo's frame header carries a content digest computed by the client, and A
     recomputes and compares it on receipt. This only catches transport and implementation errors:
     the digest travels on the same channel as the data and a peer can change both, so **it does not
     stop tampering**. Source authentication and integrity are still left to TLS or signatures
     (section 4).
2. **Rebuild before forwarding.** Before the server forwards one client's data to others, rebuild it
   with `save_compact` (section 4.2). Do not forward the received wire as is, and do not
   load and then `save_verified` directly. The demo self-test (`writeback` in
   `mapdemo_selftest`) measured it: bytes a client wrote into container slack are accepted by
   the full check and gone after a `save_compact` rebuild.
3. **Links only within one generation.** Whether two clients exchange data directly or through a
   server, the handshake (`XSchemaHello`, section 2.1) must conclude `same`: the same version, or
   versions of one add-only family, which have the same bytes; otherwise reject. The demo forwards
   write-backs between clients of both versions of its family.
4. **No-exception clients: use `try_*`, `edit()` / proxies, and leave headroom in `maximum_capacity`.**
   Modifying a received buffer makes it grow. In builds without exceptions (`-fno-exceptions`,
   MSVC `/EHs-c- /D_HAS_EXCEPTIONS=0`), use `try_create` / `try_clone` / `try_clone_into` /
   `try_load` / `XReceiver` / `try_save_verified*` / `try_save_compact*` / `try_save_delta*` for
   buffer lifecycle, receive and send, and mutate only through `buf.edit(...)` or `buf.root()` proxies (not non-const
   `plain_root()`): mutations inside `edit()` and proxies fail softly via `SoftFailScope`, leave the
   failing operation without effect, and record the error in `buf.error()` instead of invoking the
   fatal handler. A buffer grows inside `edit()` up to its `maximum_capacity`; check `buf.ok()` after a
   multi-step edit, since a later step still runs after an earlier one failed, and register
   `set_fatal_handler(...)` for diagnostics. Leave headroom in `maximum_capacity` ("largest valid
   message + the most one edit can add") for buffers that will be modified. Read-only views
   (`XReceiver::view`) do not grow and are not affected.

## 5. Capacity and resource limits

`maximum_capacity` also determines the virtual address space a VM-backed buffer reserves. The default
is 64 MiB (or the initial length, whichever is larger); the hard payload limit is `0x7ffffff8` (about
2 GiB), which is not a recommended per-request budget. Small buffers created with the default growth
and initial size at most `SLOT_MAX` (256 KiB - 64 B) use slab slots rather than individual VM
reservations. The slab's 4 MiB chunks come from ranges of addresses reserved in one piece: 2 GiB each on
64-bit desktop, server and Android targets, 128 MiB on iOS, 64 MiB on 32-bit targets, and at most a
sixteenth of an address-space limit (`RLIMIT_AS`; `RLIMIT_DATA` on OpenBSD). The first 256 MiB of a
range, at most half of it, are for chunks: a program reserves one range per 256 MiB it keeps in slots.
The rest is for buffers that outgrow their slot inside an `edit()`: such a buffer uses a window of
4 MiB there until the scope ends, and past that one as large as its maximum (64 MiB first when the
maximum is larger). A thread keeps up to four 4 MiB windows for its next use, one in a program with
one range, each with at most 256 KiB of memory in it (`trim_slot_storage()` gives them back, and so
does a scope of any thread that finds no other window). A range is address space, not memory: it
shows in a process's virtual size and does not count toward resident memory or the commit limit.

| Scenario | Recommendation | Basis |
| --- | --- | --- |
| Server receiving client data | Default `maximum_capacity` of **1 MiB**; check the length before reading a wire and drop it if larger | Client uplink messages are mostly KB-sized; adjust upward to 2x the largest valid business message |
| Server to server | Set the limit to the largest valid size of that kind of state (one state block can reach hundreds of MB) | Data between servers counts as authenticated, but abnormal data must still not bring down the process |
| Client receiving or building | Set `maximum_capacity` to what the client needs instead of the 64 MiB default; small buffers sit in slots of their content whatever the limit, and use `relocating(max)` or `XBufferPool` for large long-lived ones. On iOS, Apple's Extended Virtual Addressing capability adds address space; it has not been run on a device by this project yet | Without the entitlement, an iPhone limits one process to ~3.4 GiB of virtual address space, shared with the rest of the app (~50 64 MiB VM buffers if nothing else used any) |

On an iPhone 15 Pro Max (iOS 26.6.2) **without** Extended Virtual Addressing, one process can
reserve about 3.4 GiB of address space (~50 buffers of the default 64 MiB VM reservation), and the
engine, its assets and other libraries use the same budget. The measures that need nothing from Apple
come first: limits sized to the data, slots for small messages, a pool or `relocating(max)` for large
long-lived buffers. iOS builds signed with a paid Apple Developer Program team can also add the
`com.apple.developer.kernel.extended-virtual-addressing` entitlement (Xcode: *Signing & Capabilities*
-> *Extended Virtual Addressing*; `tools/test_host/sign_ios_app.sh` supports `XO_IOS_EXTENDED_VA=1`);
it has not been run on a physical iPhone by this project yet ([CLIENT_TARGETS.md](CLIENT_TARGETS.md)
lists it as uncovered). Keep three details in mind when enabling it:

- It expands **virtual address space** (what uncommitted `PROT_NONE` reservations consume), not
  physical RAM: Jetsam still enforces the device's physical memory limit, so call
  `trim_slot_storage()` / `pool.clear()` on scene transitions or backgrounding.
- Check any third-party library in the same process that assumes pointers fit in low address ranges
  (e.g. legacy pointer-tagging runtimes); XBuffer uses 32-bit arena-relative offsets and full 64-bit
  host pointers and is unaffected.
- Even with Extended Virtual Addressing enabled, avoid creating thousands of simultaneous
  `Automatic + 64 MiB` VM buffers: use `XReceiver::view` for read-only receives, slots (`<= SLOT_MAX`)
  for small messages, or `relocating(max)` for variable-size long-lived buffers. A limit of
  a multiple of 4 MiB minus 64 bytes (such as `64 MiB - 64`) avoids mapping one extra 4 MiB granule
  per VM buffer. Android and desktop systems already provide much larger virtual address spaces.

On Linux, one process can keep about 32,700 VM-backed buffers alive at once (each takes 2 of the
default `vm.max_map_count` of 65,530 mappings); past that, creating a buffer fails with
`out_of_storage`. Buffers on slots (small default and small `relocating(max)` buffers) do
not count. All size limits are in USER_GUIDE section 5.1.

**Hot state on one thread: one buffer per shard.** A thread that updates many small structures at
a high rate (an order book per instrument, a matching engine's shard) keeps them in one buffer, not
one buffer per book. The root and arena header of every VM-backed buffer sit at the same offset
modulo 2 MiB, so many hot buffers evict each other from the same cache sets. On 2.0.0, one buffer
per book took 1.74x to 2.19x the time of a hand-written pool on a cloud Xeon VM (1.69x to 1.77x on
Apple M4), where the same layouts in one buffer took 1.00x to 1.39x (0.84x to 1.29x;
[bench/hft](../bench/hft/README.md)). Per-entity buffers suit state that is saved, migrated
or synced entity by entity ([GAME_SERVER_ARCHITECTURE.md](GAME_SERVER_ARCHITECTURE.md) section 2).

Also limit the number of concurrent buffers, queue lengths, total memory and per-request processing
time: one valid buffer does not bound total resources. The 1 MiB and "2x" above are starting points,
not measurements.

### 5.1 Where buffers live, and when they move

Which storage a buffer gets, and the one rule for references, are in
[USER_GUIDE.md section 3.4](USER_GUIDE.md#34-storage-vm-pinned-slot-movable-slot). This section is for
sizing and tuning a process.

**Moves.** A buffer on a movable slot moves to a slot of about twice the size, and past `SLOT_MAX` to VM
storage, where it stays. It moves at these points, never inside a scope:

- a container operation through a proxy that needs more room (a default `create(4096)` buffer that
  receives 20,000 `int64` `push_back` calls through a proxy moves 6 times and ends in VM storage);
- the end of an `edit()` whose content outgrew the slot: one copy of the content;
- the entry of `edit(f, expected_growth)` when that many bytes do not fit, which saves the copy at the end;
- `grow()` past the slot, and `set_growth_policy(XGrowPolicy::Automatic)`;
- a reload whose content does not fit (the old content is not copied);
- a send after a free that could not be recorded because the free directory had no room. Inside a
  scope the buffer stays where it is, and the send takes the image from a copy.

**Scopes that grow far.** Inside a scope, content that outgrows its slot goes into the windows described
above. On Linux x86-64, 26 buffers whose scopes are open at the same moment can each grow to 64 MiB, and
many more while they stay under 4 MiB. Past that an operation is refused with `borrowed`; run the scope
again. A buffer on VM storage reaches its whole limit inside a scope and needs no window.

**Free slots.** Released slots stay in the process for the next buffer (zeroed before use) and count
toward resident memory. Their pages are kept up to `XBUFFER_SLOT_RETAIN_BYTES` (64 MiB by default) and
discarded above it: a free slot of a page or more counts with every page it used, and then keeps no page
at all; a smaller one shares its page with other slots and keeps it. A process that builds and destroys
more buffers than the budget holds, again and again, gets those pages from the system each time; a larger
budget avoids that. `trim_slot_storage()` drops the pages of free slots and `slot_storage_stats()` reports
usage. Each thread keeps some free slots, idle windows and up to 64 free control blocks (4 KiB; a buffer
takes one with its first proxy) for its own next buffers, so threads that build and destroy buffers do not
wait for each other; `trim_slot_storage()` gives back those of the calling thread. Where GCC targets MinGW
or Cygwin there are no such caches (`XBUFFER_THREAD_CACHES` is 0: its emulated thread-local storage may be
freed before destructors run at thread exit).

**Limits on a trusted link (experimental, since 2.3.0).** On `from_server` and `server_peer` with the
`admit` check, a reload, load or delta whose content the sender grew past the destination's limit raises
that limit and runs once more: to what the content needs or twice the old limit, whichever is larger, up
to the payload limit. If the second attempt fails the old limit is put back. A sparse wire whose gaps are
larger than the free blocks its header counts is damaged and keeps being refused with `capacity_exceeded`:
its declared size cannot make the receiver reserve memory. The size a delta declares, and the size you
pass to `prepare()`, are taken as they are. The full check (also
`admit` where `XBUFFER_FORCE_FULL_CHECK` turns it into full) and `from_client` keep refusing with
`capacity_exceeded`. So a limit bounds what a client can make a server allocate, not what your own
servers send each other.

## 6. Network transport

- A wire is the raw memory layout plus container slack and holes, larger than varint formats. For
  read-only messages sent down, `save_compact` with `XCompactOptions{.slack_div = 0}` removes the slack
  and holes.
- Snapshots of state with nested containers (order books for a late join, checkpoints) go out with
  `save_compact_into`. The automatic emission does not count the spare capacity of containers inside
  container elements (a book's level queues), so `save_verified_into` sends the whole image: 20.9 MB
  against 13.5 MB compact in `bench/hft`, and a cold late join on a cloud VM was ready in 37.1 ms
  against 16.4 ms (measured on 2.0.0).
- Links inside a data center usually need no compression. **On client links add zstd (or lz4) outside
  the library**: compress after saving, decompress before receiving, and limit the decompressed length.
- For incremental updates use delta sync ([DELTA_SYNC.md](DELTA_SYNC.md),
  [SHARED_DELTA.md](SHARED_DELTA.md)).

### 6.1 Choosing compression

| Message | Choice | Basis (cloud x86-64) |
| --- | --- | --- |
| KB and above (snapshots, views) | **zstd level 3** | Demo scene 321 KB -> 123 KB, view 15.1 KB -> 6.4 KB |
| Tens to hundreds of bytes (events, reports, commands) | **zstd dictionary**, and batch messages sent together | A 197 B battle report: plain zstd 136 B, with a 16 KB dictionary 56 B, batches of 32 about 37 B per message |
| Tight CPU budget | **lz4** | Faster, lower ratio; not measured here |

Dictionaries use `contrib/zstd_dict` (separate C++17 component, zstd 1.5.x; see its README):

- Train from real server wires: `xbuffer_zstd_dict train --id N --binding auto INPUT...`
  (deterministic).
- The dictionary id is its version and is in every frame header; clients report it when subscribing,
  and frames with another id are rejected before decoding. Keep old dictionaries until old clients
  upgrade.
- `--binding auto` binds a dictionary to the schema fingerprint (a schema change means retraining) and
  saves the fixed 24 header bytes per frame.
- Frames are length-checked before decoding and carry no checksum; the output still goes through the
  normal receive check.

`demo/mapstate`'s event stream is a full example (`--events raw|zstd|zdict|batch`).

## 7. Integration checklist

- [ ] All senders and receivers work in one generation: the same schema, or versions of one add-only family (section 2.1); a change of generation releases server and clients together
- [ ] Versions or schema fingerprints are compared at handshake (`XSchemaHello`, `accept_schema_hello`, `read_schema_ack`)
- [ ] Every platform builds with a verified toolchain from the table in section 3, targeting little-endian platforms (64-bit or 32-bit; i386 with `-malign-double`), or a big-endian host through the opt-in extension with its costs in mind (section 3.1)
- [ ] Every root type sent or received is pinned with `XBUFFER_PIN_SCHEMA`, and the pin file is in the server's and every client's build
- [ ] Network input only goes through checked loads (`XBuffer<T>::load` / `try_load`, `XReceiver`), with `maximum_capacity` set
- [ ] A server that faces outside clients is not built with `XBUFFER_CHECK_UPLINK=0`, and the receiver of a client connection is `XReceiver<XLink::from_client>` (section 4)
- [ ] Every root type that clients receive is marked `XBUFFER_CLIENT_VISIBLE` in the shared header, and every program that changes or sends one is built with `XBUFFER_SCRUB=1`, or sends it with `save_compact` (section 4.1; the mark refuses the other sends and implicit padding, but nothing reports a missing mark)
- [ ] Buffers sent down contain only data visible to the client, and saves made before `XBUFFER_SCRUB=1` are relaid once with `relayout()` before their objects go to a client (section 4.1)
- [ ] The server has a wire length limit for client data (suggested starting point 1 MiB)
- [ ] Client uplink data is rebuilt with `save_compact` before forwarding, and forwarded types have no implicit padding (section 4.2)
- [ ] When received data is modified and sent again: the receiver fully validates and runs business checks (adding an application-level digest when needed), direct client links are same-version only, and no-exception clients leave limit headroom on buffers they modify (section 4.3)
- [ ] Clients use a smaller `maximum_capacity` or `XBufferPool`
- [ ] There is authentication outside the library (TLS or signatures) and business field checks
- [ ] The number of concurrent buffers and the total memory budget are limited
- [ ] Hot state that one thread updates at a high rate (order books) is kept in one buffer per shard, not one buffer per book (section 5)
- [ ] Snapshots and checkpoints of state with nested containers are written with `save_compact_into`, not the default emission of `save_verified_into` (section 6)
- [ ] Each buffer, with its proxies and delta baselines, is used by one thread at a time, reads included, except that several threads may read it through a const buffer while none changes it; one state goes to many connections as one saved copy, and builds with `XBUFFER_HARDENED=1` save, send and clone outside pin scopes (`edit`, `read`): inside one those calls are refused with `borrowed`, and `save_compact` is allowed ([user guide section 3.6](USER_GUIDE.md#36-threads-one-thread-per-buffer))
- [ ] Client links chose compression per section 6.1 (zstd-3 for large snapshots, dictionary or batching for small messages, lz4 when CPU is tight), with a limit on the decompressed length
- [ ] When using dictionaries: both ends compare the dictionary id, the dictionary is bound to the schema, and it is retrained with a new id when the schema changes
