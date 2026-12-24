# Deployment guide

What to check before XBuffer runs between your servers and clients. How to use the library is in the
[user guide](USER_GUIDE.md).

## 1. Checklist

- [ ] Servers and clients build one shared schema header; every root type is pinned with `XBUFFER_PIN_SCHEMA`
      and every record ends with `XSpare` ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md)).
- [ ] Every connection starts with the schema handshake.
- [ ] Links use TLS (or an internal network between servers): the library does not authenticate anything.
- [ ] Client connections are received with `XReceiver<XLink::from_client>`, never with a server built with
      `XBUFFER_CHECK_UPLINK=0`, and every receiver has a `maximum_capacity` (section 5).
- [ ] The program checks field values, permissions and rates itself (section 4).
- [ ] Every type that clients receive is marked `XBUFFER_CLIENT_VISIBLE`, and every program that changes or sends
      it is built with `XBUFFER_SCRUB=1` or sends it with `save_compact` (section 4.1). Nothing reports a
      missing mark.
- [ ] Data from one client is rebuilt with `save_compact` before it goes to another (section 4.2).
- [ ] State with nested containers is sent with `save_compact_into` (section 6).
- [ ] Each buffer is used by one thread at a time ([user guide 3.6](USER_GUIDE.md#36-threads-one-thread-per-buffer)).
- [ ] The number of buffers, the total memory and the decompressed length are limited.

## 2. Releases and versions

A change that only adds fields in `XSpare` bytes keeps old and new programs talking; update them in any order.
Every other schema change is a new generation: release servers and clients together, or run the old and the new
service side by side. The handshake refuses a client of another generation, which then shows its update prompt.

## 3. Build consistency

- Within one program, every unit uses the same XBuffer version, compiler options and `XBUFFER_` switches; a
  mismatch does not link. Sender and receiver may use different switches, compilers and 2.x versions.
- The platforms and compilers are in [BUILD_AND_PLATFORMS.md](BUILD_AND_PLATFORMS.md), big-endian hosts
  included.

## 4. Untrusted input

- **What a check guarantees**: access to the received object stays in bounds, and its structure matches the
  type.
- **What it does not**: who sent the message, that nobody changed a value on the way, or that values make sense.
  Strings may hold any bytes, an enum any number, a `float` a NaN. Authenticate with TLS or signatures, and
  check values like any other input.
- **Always set `maximum_capacity`.** A message of a few hundred bytes can declare a size of 2 GiB; the limit
  rejects it before anything is reserved.

### 4.1 No stale data in the wires you send

A wire is a copy of the arena's bytes. By default (speed first) it can carry elements already removed, record
padding, and content from before a `reset()`. So mark every root type that clients receive, in the header that
declares it, at global scope:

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
| Receiving and reading only (a client) | Compiles | Compiles |
| Any send of a type with implicit padding in a record | Does not compile: make the padding a field | Does not compile |

- **`XBUFFER_SCRUB=1`** (CMake `-DXBUFFER_SCRUB=ON`) zeroes what containers vacate, padding, and a buffer on
  `reset()`. It costs a few percent at most ([V2_THREAT_MODEL.md](V2_THREAT_MODEL.md#41-hardening-switches)).
- **`save_compact`** writes no old bytes in any build, and takes two to three times as long as sending the
  image.
- Old bytes come from the program that *changes* the object: build the map server with the switch, not only the
  gateway. Objects saved before the switch was on need one `relayout()`.
- Everything alive in a buffer is sent. Keep the part that clients may see as an object of its own, apart from
  server-internal fields.

### 4.2 Forwarding client uplink data: rebuild with `save_compact`

A client can write anything into the holes and spare capacity of its message, and the checks accept it. `load`
followed by `save_verified` would pass those bytes to the next client. `save_compact` writes the message anew
from its values:

```cpp
auto in = XBuffer<ChatMsg>::load(wire_from_a, maximum_capacity(1u << 20));
// ... check the values ...
std::string to_b = in.save_compact();   // not in.save_verified()
```

Record padding is still copied, so put `XBUFFER_REQUIRE_NO_PADDING(ChatMsg)` on a forwarded type.

## 5. Capacity and resource limits

| Receiver | Suggested `maximum_capacity` |
| --- | --- |
| A server, for client data | 4 KiB for commands; at most twice the largest valid message. Drop longer frames before reading them |
| A server, for server data | The largest valid state of that kind |
| A client | What it needs, instead of the 64 MiB default |

- **iOS** gives a process about 3.4 GiB of address space, which is about 50 VM-backed buffers of 64 MiB. Use
  limits sized to the data, small buffers (they sit in slots), an `XBufferPool` or `relocating(max)`. Call
  `trim_slot_storage()` when the app goes to the background.
- **Linux** allows about 32,700 VM-backed buffers per process (`vm.max_map_count`). Buffers on slots do not
  count.
- **Hot state of one thread belongs in one buffer**, such as all order books of a shard: many hot buffers
  evict each other from the cache and take 1.7 to 2.2 times as long. State that is saved, migrated or synced
  on its own, such as a player, has its own buffer.

### 5.1 Where buffers live, and when they move

The storage kinds are in [user guide 3.4](USER_GUIDE.md#34-storage-vm-pinned-slot-movable-slot). A buffer on a
movable slot moves when a proxy operation, the end of an `edit()`, `grow()` or a reload needs more room than
the slot has: to a slot of about twice the size, and above 256 KiB to VM storage, where it stays.

- **Slots** come from ranges of address space (2 GiB each; 128 MiB on iOS, 64 MiB on 32-bit hosts), which count
  as virtual size, not as memory. Freed slots stay in the process: up to `XBUFFER_SLOT_RETAIN_BYTES` (64 MiB)
  keep their pages, `trim_slot_storage()` gives them back, `slot_storage_stats()` reports them.
- **Growth inside a scope** past the slot uses windows of that range. Very many scopes that grow far at the
  same moment can run out of them: the operation is refused with `borrowed`, and the scope works when it is run
  again.
- **Trusted links raise limits.** On `from_server` and `server_peer` with the default check, a receive whose
  content outgrew the buffer's limit raises that limit (experimental). `from_client` and the full check refuse
  with `capacity_exceeded`: a limit bounds what a client can make a server allocate.

## 6. Network transport

- Frame every message with its length and refuse long ones before copying. The library defines no framing.
- An image carries spare capacity and holes. For data that is only read, `save_compact` with
  `XCompactOptions{.slack_div = 0}` is the smallest. State with nested containers (order books) goes out with
  `save_compact_into`, since `save_verified` does not count their spare capacity: 13.5 MB instead of 20.9 MB in
  one measurement.
- When the peer already holds a copy, send deltas ([DELTA_SYNC.md](DELTA_SYNC.md), [SHARED_DELTA.md](SHARED_DELTA.md)).

**Compression** happens outside the library, usually on client links only: zstd level 3 for messages of a KB and
more (321 KB to 123 KB for a game scene); for small ones a zstd dictionary
([contrib/zstd_dict](../contrib/zstd_dict/README.md): 197 bytes to 56) or batches; lz4 when CPU is tight. Limit
the decompressed length, then run the normal receive check.

## 7. A game server on XBuffer

[`examples/game_server`](../examples/game_server/game_server.cpp) is this design as one program,
[`demo/gameserver`](../demo/gameserver/README.md) as processes over TCP with Redis.

```
 clients                gateway                 logic shards (1 thread each)          storage
 hello  ------------->  handshake
 command frame ------>  cap size, route  --->   XReceiver<from_client>::view
                        by session              check the values, change buffers in place
 apply_delta  <-------  forward  <---------     save_delta_into (one baseline per client)
                                                save_verified_into  ------------->    put(key, bytes)
                                                reload(bytes)  <------------------    get(key)
                                                migrate: bytes ---> another shard or server
```

- **One buffer per entity** (a player, a city, an alliance), owned by one shard thread. Entities refer to each
  other by id, never by pointer or offset. A save writes the entities that changed, a migration moves one.
- **The gateway** does the handshake, caps the frame size and routes by the session's player id. The bytes stay
  client data: the shard reads them with `from_client`.
- **Login is a key delta** from a new baseline, so login, resync and migration use one path.
- **Requests across entities** are messages with ids between shards; each step changes only its own entities.
- **Storage** keeps the saved bytes with a checksum beside them, and reads them back with the full check. Call
  `relayout()` before saving when `relayout_advised()`.
- **A shared map** belongs to a scene service that sends each client its viewport with shared deltas.
