# Choosing XBuffer, or something else

XBuffer fits when both ends are C++ programs built from the same type definitions (or .NET programs with
the C# code generated from them, experimental: [CSHARP.md](CSHARP.md)), and the receiver needs to change
the data and pass it on. When either of those is not true, another library is usually the better choice,
and this page says which.

## When XBuffer fits

- **Both ends share the same C++ types.** Server to server, server to client, client to server:
  Linux servers and Windows, macOS, iOS and Android clients, compiled by different compilers.
- **The receiver edits what it received.** It changes values, appends to vectors, rewrites strings
  and inserts into maps directly in the received buffer, then sends the same bytes on. Nothing is
  decoded into separate objects first.
- **State that keeps changing and is sent again and again.** Freed space is reused inside the buffer,
  so repeated edits reuse space instead of growing the buffer. When the peer already has a copy, a delta
  carries only the changed bytes ([DELTA_SYNC.md](DELTA_SYNC.md), [SHARED_DELTA.md](SHARED_DELTA.md)).
- **Input you do not trust.** The receiver checks every offset, size and ownership record, and the
  schema hash, before it touches the data ([V2_THREAT_MODEL.md](V2_THREAT_MODEL.md)).

## When to pick something else

| Your situation | Why XBuffer does not fit | Consider |
| --- | --- | --- |
| A peer is written in a language other than C++ and C# | The C++ types are the schema, and only C# code is generated from them | FlatBuffers, Cap'n Proto, Protocol Buffers |
| Peers run different schema versions that evolve freely (rename, remove, reorder fields) | Types evolve add-only, into reserved spare space; both ends share one schema family ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md)) | Protocol Buffers |
| Data is built once and then only read | Reading in place is fast, but the in-buffer allocator and free-space reuse are machinery you would not use | FlatBuffers, Cap'n Proto, cista |
| The smallest possible message matters most | Uncompressed messages are 1.1x to 1.45x the size of zpp::bits (1.00x to 1.12x after zstd level 3), because containers carry spare capacity | zpp::bits |
| The values must be proven authentic | Validation guarantees memory safety and a schema match; it does not detect a changed field value | Sign or authenticate the bytes at the transport layer, with any format |
| The host has no virtual memory (no MMU) | Buffers are backed by reserved virtual memory | A serialization library such as zpp::bits |

Once you have chosen XBuffer, the table
[Choose by what you want to do](USER_GUIDE.md#11-choose-by-what-you-want-to-do) gives the call for each task.

## How the alternatives compare

Each column is one property of the full round trip: receive the bytes, change them (including
growing strings and containers), and send them on.

| Library | Edit after receiving, including growth | Send without an encode step | Freed space reused in the buffer | Same bytes across compilers and platforms | Receiver validates untrusted bytes | Built-in deltas | Languages |
| --- | --- | --- | --- | --- | --- | --- | --- |
| **XBuffer** | Yes | Yes | Yes | Yes (little-endian; big-endian as an [extension](../contrib/portable/README.md)) | Yes | Yes | C++, C# (experimental) |
| [Boost.Interprocess managed buffer][bip] | Yes | Only to processes with the same ABI | Yes | No | No | No | C++ |
| [cista][cista] | Partly: its security notes say modified data from an untrusted source is not safe to access | Yes | No | Partly | Yes | No | C++ |
| [Cap'n Proto][capnp] | No: readers are read-only; copy into a builder to change | Yes | No: discarded objects stay in the message | Yes | Yes | No | Many |
| [FlatBuffers][fb] | Only existing scalar fields | Yes | No | Yes | Yes | No | Many |
| Protocol Buffers | No: parse into objects, then encode again | No | Not applicable | Yes | Yes (parsing) | No | Many |

**Prior art.** Boost.Interprocess has long put an allocator and containers inside one buffer with
relative pointers, and its documentation allows sending such a buffer to another process with the
same ABI. XBuffer builds on that idea. What it adds is a byte layout fixed across compilers and
platforms, validation of bytes from an untrusted sender, and deltas.

Performance numbers for these libraries, and the command that reproduces them, are in the
[README](../README.md#performance) and [PERFORMANCE.md](PERFORMANCE.md).

## Limits to know before you start

- One thread uses a buffer at a time; the library does not lock. Several threads may read one buffer
  through a `const XBuffer<T>&` while none changes it ([USER_GUIDE.md](USER_GUIDE.md) section 3.6).
- Both ends must use the same schema family; types only gain fields.
- Compilers: GCC 13+, Clang 18+, Apple Clang 21+, MSVC 19.44+ for C++20 and C++23; C++26 reflection
  needs GCC 16+ or P2996 Clang ([BUILD_AND_PLATFORMS.md](BUILD_AND_PLATFORMS.md)).

[bip]: https://www.boost.org/latest/doc/html/interprocess/managed_heap_memory_external_buffer.html
[cista]: https://github.com/felixguendling/cista/wiki/Security
[capnp]: https://capnproto.org/cxx.html
[fb]: https://flatbuffers.dev/
