# Changelog

What each release changed and what to do when upgrading. Every 2.x release reads the messages and deltas of every other
2.x release. The full text of old entries is in the
[CHANGELOG of 2.5.0](https://github.com/ximicpp/XBuffer/blob/v2.5.0/CHANGELOG.md).

## Unreleased

This will be 3.0.0: the entries marked **Incompatible** change the stable interface. The wire format is the same.

- The documentation is much shorter: one document per subject, and no internal records. Links into removed pages find them
  under the tag `v2.5.0`.
- A C++26 build from a Git checkout needs no submodule: Boost is gone, and TypeLayout is only used by one test.
- CMake: configure is faster, and `XBUFFER_CXX_STANDARD=26` without reflection stops with one message. The build of the
  storage part alone is gone (`XBUFFER_STORAGE_ONLY`, `XBuffer::storage`): use the headers of the whole library.
- Removed, all under the tag `v2.5.0`: the single header; `contrib/trading` (`XIdIndex`, publication through shared memory;
  `xbuffer_fixed_message.hpp` stays at the repository root), `contrib/zstd_dict`, the trading and map demos, and the
  single-process game server example. `demo/gameserver` shows the game server design.
- Clearer compile errors for a record that contains itself, and for `buffer.root() = local` with a record that was made
  outside a buffer.
- C#: the exception for `XError.CapacityExceeded` says to pass a larger `maximumCapacity`.
- **Incompatible: `apply_delta` does not compile with an `XReceiver<XLink::from_client>` any more.** A client sends whole messages,
  and the server receives them with `view`, `reload` or `load`. In C#, `ApplyDelta` throws in a buffer made with
  `XLink.FromClient` or `Create()`.
- **Incompatible: the full check of deltas is gone.** `apply_delta` takes no `XCheck` any more, on every link
  and in every build: write `apply_delta(rx, view, d, cursor)`. It checks the framing, the stream and version and the bounds,
  as the default always did on links from a server. `XBUFFER_FORCE_FULL_CHECK` and `XChecks.Enabled` in C# check whole
  messages only: while developing, save with `digest = true`, which finds a change that was not touched. Also gone:
  `apply_delta_verified`, `try_apply_delta_verified`, `XDeltaCheck` and `XDeltaCursor::last_check()`.
- **Incompatible: shared deltas (XS 2.0) are gone**: `xbuffer_shared_delta.hpp`, `XReceiver::apply_sync`,
  `XBUFFER_SYNC_CHECKS` and the experimental publisher. Keep one view buffer per client and send its delta
  (`save_delta_into`, [DELTA_SYNC.md](docs/DELTA_SYNC.md)), or send change messages of your own. A 3.0 receiver refuses a
  shared delta with `bad_magic`.
- **Incompatible: `XVariant` and `XVariantSpare` are gone.** Use one `XOptional<T>` field per alternative. 3.0 cannot read
  stored messages of a root with an `XVariant`: load them with 2.5, move the values to a type with `XOptional` fields, and
  save that. All other messages stay readable.
- **Incompatible: a record cannot have a base class.** Before, one was allowed in a buffer that was never sent. Make the base
  a member. `XBUFFER_RECORD_DERIVED(T, (), ...)` still describes a record with a destructor or copy operation of its own.
- **Incompatible: `a = b` does not compile for a named proxy `a` of a record or container.** Since 2.3 it gave a warning and
  made `a` name another object. Write `a.rebind(b)` for that (`emplace(b)` for a proxy in a
  `std::optional`), or `a.set(b)` to copy the data.
- **Incompatible: deltas have their own header, and its calls are functions.** Write
  `#include "contrib/delta/xbuffer_delta.hpp"`, in a checkout and in an installed package, and put the buffer or the
  receiver first: `save_delta_into(world, out, baseline)` for `world.save_delta_into(out, baseline)`,
  `apply_delta(rx, held, delta, cursor)` for `rx.apply_delta(held, delta, cursor)`; the same for `save_delta` and the `try_`
  forms, and `save_delta_into<T>(untyped, out, baseline)` for an `XUntypedBuffer`. `touch` and `touch_set` stay members of
  the buffer, `XDeltaBaseline` and `XDeltaCursor` are the same. The bytes are the same.
- **Incompatible: the handshake header moved.** Write `#include "contrib/handshake/xbuffer_handshake.hpp"`, in a checkout and
  in an installed package. The functions and messages are the same.
- **Incompatible: small parts without a use are gone.** Write instead:
  - `XBufferPool` and `with_pool`: keep a buffer and `reload` into it, or use the default storage, which keeps freed slots.
  - `XDeltaOptions::whole_blocks`: leave it out. Deltas with whole blocks are still read.
  - `emplace_n(n)` of a vector proxy: `resize(size() + n)`.
  - `XBlob`: `XVector<std::byte>`, the same type.
  - `prefetch_for_update()`: leave it out.
  - `address_stable()` of `XBuffer<T>`: `b.raw().address_stable()`, without a compatibility promise.
- Moved: the headers of experimental add-ons are in `experimental/`. Write `#include "experimental/xbuffer_hash_map.hpp"` or
  `"experimental/xbuffer_delta_changes.hpp"`, in a checkout and in an installed package. `xbuffer_csharp.hpp` is in `csharp/`; an installed package has it beside `xbuffer.hpp`, as before.
- Changed: the storage part alone, `XBuffer::storage`, needs C++20. It was C++17.
- Fixed: a buffer that is moved inside its own `edit()`, `read()`, `build()` or `transact()` may now be destroyed there, as a
  `std::vector` of buffers does with its elements when it grows. The end of the scope used the freed object: `edit()` could
  return false for a change that worked, or change a byte of memory that was in use again. A failure after such a move is
  now recorded in the buffer that has the content.
- Fixed on a big-endian sender: a delta of a baseline with `XDeltaRecord::touches` missed leftover bytes in the padding of a
  container that then grew in place. The replica differed from the sender there, in unused capacity only, and with
  `digest = true` it refused a good delta.
- Fixed on a big-endian receiver: a delta that announces a large size and is refused no longer takes memory for that size.
- Removed, low-level: `XBUFFER_USE_CHECK` (ThreadSanitizer finds a buffer that two threads use, and AddressSanitizer builds
  report a reference kept too long); the build error for switches spelled `XOFFSET_*`; `max_capacity(bytes)` of
  `XUntypedBuffer` and its constructors that took it (use `maximum_capacity(bytes)`); `release_reload_scratch()`,
  `MemoryStats::usage_percent()`, `replace_free_blocks()`, `try_expand()` of the arena, `XAllocator`,
  `schema_name_signature<T>()`, the owner lookup and layout statistics, `XBUFFER_STRESS_RELOCATE` and
  `XBUFFER_STRESS_SPLIT`.
- Removed, low-level: the `std::pmr` hook of the full check, with the memory resource argument of `load_verified`,
  `reload_verified` and their `try_` forms, `XMemoryResource` and `XBUFFER_USE_PMR`. The check takes its working memory from
  `operator new`, so clients on old iOS and macOS versions need no switch. `XBUFFER_OWNER_MAP_SHARED` is gone too.
- Removed, experimental: `save_compact_at` and `try_save_compact_at` (write with `save_compact_into`),
  `trim_slot_storage()`, `slot_storage_stats()` with `XSlotStorageStats`, `reclaim_tail_pages()`, and `prefault()` and
  `stop_delta_tracking()`, which only the trading example used.

## 2.5.0

When upgrading:

- C#: generate the code of your messages again. A loop `foreach (ref readonly var x in ids)` over an `XSet` of numbers needs
  `ids.Span`.
- Lookups in maps whose string keys all begin with the same 8 characters or more take about 20% more instructions than in
  2.4.0. Put the part that differs first.

Changes:

- New: `XDeltaChanges` (experimental, `xbuffer_delta_changes.hpp`) and, in C#, `Changed` and `HasChanged` tell which elements a
  delta changed.
- Faster: lookups by a string key (about a third fewer instructions), proxy writes by a string key (about half), C# loops that
  change the buffer.
- Fixed: a proxy write with a long key ended the program when the host had no memory. `try_emplace` could store a wrong key
  that viewed a string of the same buffer. A delta after a rolled-back transaction on an `XHashMap` could be refused by
  receivers.

## 2.4.0

When upgrading:

- `edit()` and `build()` are `[[nodiscard]]`: check the result.
- Load your own saved files with the full check (`XBuffer<T>::try_load`), and keep a checksum beside them.

Changes:

- New: C# (experimental, [docs/CSHARP.md](docs/CSHARP.md)). `XBUFFER_CLIENT_VISIBLE(T)` refuses at compile time to send clients
  bytes of removed elements, and `XBUFFER_SCRUB=1` zeroes them. AddressSanitizer builds report plain references that were
  kept too long.
- Faster: appending records through a proxy, about 20% fewer instructions.

## 2.3.1

When upgrading:

- **Servers that send shared deltas over a link that can lose or reorder messages need this release.** A client could apply a
  delta to the wrong entries. Clients need no update. A server that numbers its messages itself gives a key message the next
  number, not 1.
- Add entities to a shared-delta table with the new `grow(n)`; `resize(n)` starts the table over.

Changes:

- Fixed: a damaged length could make a trusted receiver reserve up to 2 GiB. A proxy write was lost when its control block
  could not be allocated. Many small steps of `resize()` left large free blocks behind.

## 2.3.0

When upgrading, code that no longer compiles:

- Strings, containers and records that hold one cannot be copied or moved out of their buffer. Read through a reference, or
  copy into `std::string` or a struct of your own ([user guide 3.1](docs/USER_GUIDE.md#31-container-operations) has a table).
- Arguments of the receive calls that convert only to `std::string`, and `view({char*, size})`: pass a `std::string_view`.
- An `XString` passed to overloads for both `std::string_view` and `const std::string&`: pass `s.view()`.
- The headers no longer include `<chrono>`.

Code that compiles and may need a look:

- A buffer with a limit of at most 256 KiB can move, like any other. Code that keeps plain references outside `edit()` creates it
  with `XStorage::Pinned`.
- A write to the value of an absent `XOptional` through a proxy records `out_of_range`; assign the optional itself.
- `=` on a named proxy of a record or container is deprecated: write `rebind(proxy)` or `set(proxy)`.
- Trusted receivers raise the limit of a buffer that the sender outgrew. Use `XCheck::full` where the limit must hold.

Changes:

- New: buffers grow by themselves inside `edit()`. `transact()` and `XHashMap` (experimental). Whole ranges and the names of the
  standard containers; `sort`, `swap`, `reverse`, `rotate`. `error_message()`. Several threads can read a const buffer.
  Debugger scripts in `contrib/debugger`.
- Fixed: proxy writes that had nowhere to go were dropped without an error. Proxy writes were missing from `touched_only` deltas.
  Buffers edited for a long time grew to many times their content. Sends could fail with room to spare.

## 2.2.0

- New: `borrow_wire` sends the buffer's own memory; `XReceiver::prepare` and `commit` receive into it. Fixed-size messages
  (`xbuffer_fixed_message.hpp`) are part of the stable interface. `XBUFFER_USE_CHECK` finds buffers used by two threads.
  FreeBSD and OpenBSD.
- Fixed, in 2.0.0 to 2.1.1: assigning an optional a part of its own value lost it; proxy writes with arguments from the same
  buffer read them at an old address; inserts into full containers failed or ended the program; a buffer could become
  impossible to send after a small free; on 32-bit hosts a crafted batch of fixed-size messages could be read out of bounds.
- `=` on a temporary proxy of a record or container, which did nothing, no longer compiles.

## 2.1.1

- Fixed: the CMake target lowered the C++ standard of its users to C++20; Clang 18.1.0 and GCC 14 `-Werror` builds.
- New: a single header (removed after 2.5.0), and recipes for vcpkg and Conan.

## 2.1.0

- 32-bit little-endian hosts need no switch. Big-endian hosts are an opt-in extension
  ([contrib/portable](contrib/portable/README.md)).
- Removed, all experimental or low-level: the JSON dump, the converter of stored data, the freeze tool,
  `XWireEmission::zero_runs`, `load_unverified`, `unsafe_root`, `begin_verified_reload`. Receive with `XReceiver::reload`.
- New (experimental): `prefault()`, `stop_delta_tracking()`, `save_compact_into` a span.
- The cost of a `touched_only` delta follows what was touched, not the size of the buffer.
- Fixed: small buffers used far more memory on Linux with transparent huge pages set to `always`.

## 2.0.0

The first stable release. Coming from a preview or an internal version, use the new names:

### Renamed to XBuffer

| Before | Since 2.0.0 |
| --- | --- |
| Namespace `XOffsetDatastructure` | `xbuffer` |
| CMake package `XOffsetDatastructure`, targets `XOffset::xoffset` and `XOffset::storage` | `XBuffer`, `XBuffer::xbuffer`, `XBuffer::storage` |
| `xoffsetdatastructure.hpp`, `xoffset_*.hpp` | `xbuffer.hpp`, `xbuffer_*.hpp` |
| Macros and CMake options `XOFFSET_*` | `XBUFFER_*`, with the same suffix; an old one stops the build |
| `TypedXBuffer<T>`, `XBuffer` | `XBuffer<T>`, `XUntypedBuffer` |
| `load_verified`, `reload_verified`, `apply_delta_verified` | `XBuffer<T>::load`, and `reload` and `apply_delta` of an `XReceiver` |

The previews and the internal versions before it promised no compatibility; their entries are in the
[CHANGELOG of 2.5.0](https://github.com/ximicpp/XBuffer/blob/v2.5.0/CHANGELOG.md).
