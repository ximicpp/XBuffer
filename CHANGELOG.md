# Changelog

What each release changed and what to do when upgrading. The entries of 2.x and before are in the
[CHANGELOG of 2.5.0](https://github.com/ximicpp/XBuffer/blob/v2.5.0/CHANGELOG.md).

## Unreleased

This will be 3.0.0, a new library under the old name. **It does not read the messages of 2.x, and its interface is another one.**
What stays is the idea: the program changes C++ structs in one block of memory, and that block is the message. 2.x stays
available under its tags.

What is different for a program:

- Numbers are plain fields: `buffer->tick += 1`. Strings, lists and maps are reached through the buffer: `buffer[unit.name] =
  "Ada"`. There are no proxies, and no scope to open.
- References stay valid while other parts of the message grow. They end when the message is sent, received or changed as a whole
  ([the rule](docs/API.md#when-references-end)).
- `pack()` always writes the same bytes for the same content. Untrusted receivers take only this form, and accept nothing in it
  that is not content.
- A change is always done, also one that makes the message larger than its limit: then the call that sends it says so. What must
  fail as a whole is a `transact()`.
- A message that is refused leaves the buffer as it was.
- A type for players is marked with `XBUFFER_CLIENT_MESSAGE`, and is then clean in every build. There is no build switch.
- The headers are in `include/`, a small core and one header and one CMake target for each extension.
- There is one format for 64-bit and 32-bit hosts. Big-endian hosts are not supported.
- C# and Python change a message in place too, and can share one with C++ in the same process.

Coming from 2.x:

| 2.x | Now |
| --- | --- |
| `#include "xbuffer.hpp"`, `XBuffer::xbuffer` | `#include <xbuffer/xbuffer.hpp>`, `XBuffer::core` and a target for each extension |
| `XBUFFER_REGISTER_SCHEMA_NAME(T, "name")` | `XBUFFER_MESSAGE(T, "name")` |
| `XBUFFER_CLIENT_VISIBLE(T)`, `XBUFFER_SCRUB=1` | `XBUFFER_CLIENT_MESSAGE(T, "name")` in place of `XBUFFER_MESSAGE` |
| `XBUFFER_SCHEMA_FAMILY`, `XBUFFER_PIN_SCHEMA` | `XBUFFER_EVOLVES(New, Old)` |
| `XBuffer<T>::create(capacity)`, `maximum_capacity(n)` | `XBuffer<T> buffer(limit)`, `reserve(bytes)` |
| `buffer.root().hp() = 1` | `buffer->hp = 1` |
| `buffer.root().name() = "Ada"`, `buffer.root().units().emplace_back()` | `buffer[buffer->name] = "Ada"`, `buffer[buffer->units].emplace_back()` |
| `buffer.edit([](T& t) { ... })`, `buffer.read(...)` | the same lines without the function |
| `save_compact()` | `pack(out)`, `pack_into(span)`; a program that only packs calls `tidy()` after each round of changes |
| `save_verified()`, `borrow_wire()` | `borrow()` |
| `XReceiver<XLink::from_client>` | `XReceiver<XLink::untrusted>(limit)` |
| `XReceiver<XLink::from_server>`, `<XLink::server_peer>` | `XReceiver<XLink::trusted>(limit)` |
| `load()`, `reload()` | `receiver.load(buffer, bytes)` |
| `save_delta_into`, `apply_delta`, `XDeltaBaseline`, `XDeltaCursor` | `XDeltaSender`, `XDeltaReceiver` |
| `transact()` with proxies | `transact(buffer, [](const T& t, XWriter& w) { w.write(t.hp) = 1; w[t.name] = "Ada"; return true; })` |
| `encode_schema_hello`, `accept_schema_hello` | `handshake_hello<...>()`, `handshake_check<...>()` |
| `xbuffer_fixed_message.hpp` | `<xbuffer/ext/fixed.hpp>` |
| `XBUFFER_CXX_STANDARD=26` | `<xbuffer/ext/reflection.hpp>`, `XBuffer::reflection` |
| `XSet<T>`, `XHashMap<K, V>` | `XMap<K, V>` |

Stored messages: a program with 2.x writes their fields in a form that both sides can read, and one with this library fills its
types from it. Both libraries use the same names, so they cannot be in one program.
