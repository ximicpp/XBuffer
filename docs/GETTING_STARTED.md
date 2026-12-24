# Getting started: core use cases and recommended patterns (2.5.0)

This document walks new users through the use cases: server to server, server to client, and client
uplink. Each use case has a runnable example, and the example is the recommended pattern. For CMake
integration see [README](../README.md#use-it) and [BUILD_AND_PLATFORMS.md](BUILD_AND_PLATFORMS.md);
the full API description is in the [user guide](USER_GUIDE.md).

## 1. What problem this library solves

Servers (Linux) and clients (Windows, iOS, Android; little-endian, 64-bit or 32-bit) exchange data
using the same C++ type definitions:

- Objects are built directly in one contiguous arena and read and modified in place (including
  variable-length changes).
- The arena bytes are the message: sending copies the whole block, receiving validates and then copies,
  with no field-by-field encoding or decoding. By default each end copies once; a sender can send the
  arena itself instead (`borrow_wire`).
- The receiver keeps modifying in place and sends again; free space travels with the message, and
  further edits do not degrade.
- When the peer already has a copy, only the changed bytes are sent: deltas for whole state, shared
  deltas for viewports (the library includes a publisher).

## 2. Run the examples first

Clone the release without its history (about 5 MB to download; the full history is about 460 MB),
configure a C++20 build (a C++26 reflection build works as well) and build the examples:

```sh
git clone --depth 1 --branch v2.5.0 https://github.com/ximicpp/XBuffer.git
cd XBuffer
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DXBUFFER_CXX_STANDARD=20
cmake --build build --config Release --target helloworld server_to_client client_uplink server_to_server inplace_receive save_file
./build/bin/Release/helloworld
./build/bin/Release/server_to_client
./build/bin/Release/client_uplink
./build/bin/Release/server_to_server
./build/bin/Release/inplace_receive
./build/bin/Release/save_file
```

The last five examples also have no-exception builds (`server_to_client_noexc` and so on); after a full
build, `ctest --test-dir build -C Release -L examples` runs them with the others.

| Use case | Sender → receiver | Receiver (link) | Default check tier | Example |
| --- | --- | --- | --- | --- |
| Whole state: join, reconnect | Server → client | `XReceiver<XLink::from_server>` | Trusted | [`server_to_client.cpp`](../examples/server_to_client.cpp) |
| Deltas: the client holds its own player and unit data | Server → client | `XReceiver<XLink::from_server>::apply_delta` | Trusted | [`delta_sync.cpp`](../examples/delta_sync.cpp) |
| Viewport: each client sees part of a shared world | Server → client | `XReceiver<XLink::from_server>::apply_sync` | Trusted | [`shared_delta.cpp`](../examples/shared_delta.cpp) |
| Uplink commands | Client → server | `XReceiver<XLink::from_client>::view` | Bounds (read-only) | [`client_uplink.cpp`](../examples/client_uplink.cpp) |
| Keeping, modifying or forwarding client data | Client → server | `XReceiver<XLink::from_client>::reload` | Full | [`client_uplink.cpp`](../examples/client_uplink.cpp) |
| Player migration, state handed to a storage server | Server ↔ server | `XReceiver<XLink::server_peer>` | Trusted | [`server_to_server.cpp`](../examples/server_to_server.cpp) |
| Receiving straight from the socket into the held buffer | Any receive that keeps the data | `prepare` / `commit` of the same receivers | The link's | [`inplace_receive.cpp`](../examples/inplace_receive.cpp) |
| Saved files, database rows | Program → a later run of it | `XBuffer<T>::try_load`, after a checksum | Full | [`save_file.cpp`](../examples/save_file.cpp) |
| Matching schema versions on connect | Both directions | `xbuffer_handshake.hpp` | — | [`schema_handshake.cpp`](../examples/schema_handshake.cpp) |

The check tier follows the link and is decided by the receiver's type; there is no global switch
([user guide section 4](USER_GUIDE.md#receiving-one-xreceiver-per-link)):

- **Trusted tier**: the default for server to server and server to client. It checks only the wire header
  (schema fingerprint, limit, sizes) and that the root fits, without walking the object graph. It
  assumes the sender is your own service from the same build and the link has TLS or mTLS or is on an
  internal network. Debug and sanitizer builds still validate fully.
- **Bounds tier**: the default for client uplink. It guarantees that no read goes outside the message,
  and the data is used read-only.
- **Full tier**: for keeping, modifying in place or forwarding data sent by clients.

Every tier checks structure only, not content: a message with a valid structure and arbitrary field
values is accepted. Field values sent by clients are checked by the server against its own state and the
game rules (`on_order` in `client_uplink.cpp`).

## 3. First step: one protocol header shared by both ends

[`examples/game_protocol.hpp`](../examples/game_protocol.hpp) holds the message types shared by the three
examples. The server build (C++26 reflection) and every client build (C++20) include the same header:

```cpp
struct Unit {
    std::uint32_t id;
    std::uint32_t owner;
    std::int32_t x, y, hp;          // written separately in the example, one field per line
    XString name;
    XSpare<8> spare{};              // reserved for later versions, see below
};
XBUFFER_RECORD(Unit, id, owner, x, y, hp, name, spare) // global scope, right after the type

struct WorldView {
    std::uint64_t tick;
    XVector<Unit> units;
    XSpare<20> spare{};
};
XBUFFER_RECORD(WorldView, tick, units, spare)
XBUFFER_REGISTER_SCHEMA_NAME(WorldView, "game.WorldView")   // one stable name per root type
XBUFFER_CLIENT_VISIBLE(WorldView)                           // clients receive it, see below

XBUFFER_PIN_SCHEMA(WorldView, "record[s:40,a:8]{...}");     // pinned layout, see below
```

- Plain aggregates, with the library's containers `XString`, `XVector`, `XSet`, `XMap`; no pointers or
  `std::` containers, and fixed-width scalar types
  ([user guide section 2.2](USER_GUIDE.md#22-portable-scalars)).
- One `XBUFFER_RECORD` line per record, at global scope (it cannot go inside a namespace; for a type
  declared in a namespace write the qualified name, `XBUFFER_RECORD(game::Unit, ...)`). C++20 builds
  get the fields from it and C++26 builds check it with reflection; both builds write the same bytes.
- Register a schema name for each root type (the root of a message), then pin its layout with
  `XBUFFER_PIN_SCHEMA`: when any compiler computes a layout different from the pinned text, compilation
  fails, so differences between client toolchains show up at build time instead of as rejections at run
  time. `schema_pin<game::Player>("game::Player")` returns the whole line; its argument is the C++ name of
  the type, not the registered schema name. Regenerate and commit the line when the type changes
  ([SCHEMA_PINS.md](SCHEMA_PINS.md)).
- **Mark each root type that a server sends to clients** with `XBUFFER_CLIENT_VISIBLE`. By default the
  bytes of removed elements and of earlier messages stay in a buffer and are sent with it. For a marked
  type such a send does not compile until the server is built with `XBUFFER_SCRUB=1` (CMake:
  `-DXBUFFER_SCRUB=ON`) or sends with `save_compact`; a client build needs no change. The library cannot
  tell that a type without the mark goes to clients, so make the line part of declaring such a type
  ([DEPLOYMENT.md section 4.1](DEPLOYMENT.md#41-no-stale-data-in-the-wires-you-send)).
- **Reserve bytes in the first release.** End every record with an `XSpare<N>` member (N zero bytes; 8
  in a repeated element and at least 16 in a root type are common choices, rounded up so the record keeps
  no tail padding). A later version takes new fields from these bytes and keeps the fingerprint, so
  servers and clients of the old and the new version keep exchanging wires and deltas with no conversion
  and update in any order. Only the first release can reserve them: a type released without spare bytes
  changes only by a new generation, with servers and clients updated together
  ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md) sections 1 to 3).
- **Handshake on every connection.** The first frame each way is the schema handshake: the client (or the
  connecting server, with `XSchemaRole::server`) sends `make_schema_hello<Roots...>(label)`, the server
  answers with `accept_schema_hello`, and the client checks the answer with `read_schema_ack` before it
  sends anything else. A peer of another generation is refused at connect time instead of having its
  wires rejected one by one. None of the three calls throws; the three use-case examples start this way
  ([`schema_handshake.cpp`](../examples/schema_handshake.cpp) adds the framing).

## 4. Server to client

### 4.1 Whole state (`server_to_client.cpp`)

When a client has just joined or reconnected, the server sends the whole state.

```cpp
// Server: modify in place, write into a reused string.
if (!world.edit([&](WorldView& v) { v.tick = t; for (Unit& u : v.units) u.y += 1; })) {
    log(world.error_message());         // what failed; the world goes on without that change
    world.clear_error();
}
world.save_verified_into(wire);

// Client: one receiver per link, one long-lived buffer reloaded again and again.
XReceiver<XLink::from_server> rx{maximum_capacity(kViewLimit)};
if (XStatus s = rx.reload(held, wire); !s) ask_for_whole_state();
held.read([](const WorldView& v) { draw(v); });       // read plain members in place
```

- The server modifies data with one rule for references: inside `edit()` or `read()` use the plain
  references the scope gives (loops and bulk changes, as fast as a plain struct); outside use the
  `root()` proxy (scattered fields), which stays valid when the buffer moves. Growth is automatic in
  both, up to `maximum_capacity`: nothing has to be sized or estimated in advance
  ([user guide section 3](USER_GUIDE.md#3-building-and-modifying)).
- Check every `edit()`: the compiler warns when its result is ignored. False means that a change in it
  failed, or that an earlier failure kept it from running, and until `clear_error()` the buffer runs no
  `edit()` and refuses to send ([user guide section 6](USER_GUIDE.md#6-error-handling)).
- The example's server is built with `XBUFFER_SCRUB=1`, which its marked `WorldView` asks for
  (section 3): units that died or left the view are not in the bytes. Server-internal fields do not belong
  in `WorldView` at all: everything alive in a buffer is sent.
- Sending: `save_verified_into` reuses the same string and stops allocating once it is large enough.
  A program that sends the bytes at once can skip the copy with `borrow_wire`
  ([USER_GUIDE.md](USER_GUIDE.md) section 4.6).
  Keep the default emission: a buffer that churn has left with much free space or spare capacity goes
  out compact, any other buffer as its image.
- An object built with many `push_back` calls and then sent many times: call `relayout()` once when it is
  built ([user guide section 4.4](USER_GUIDE.md#44-a-sender-that-edits-in-place-for-a-long-time-relayout)).
- Each message gets its own length frame, and frames that are too long are rejected by the limit before
  copying (the library does not define a frame format).
- `XReceiver` is in `xbuffer_receiver.hpp`, which `xbuffer.hpp` does not include; the handshake is in
  `xbuffer_handshake.hpp`. Include them as well.
- Client: `reload` reuses `held`'s mapping, so no new mapping per message; on failure `held` becomes
  empty and the client asks the server for another copy. Client code uses only entry points that return
  `XStatus`, so no-exception builds work as well (section 7).

### 4.2 Sending only the changed bytes (`delta_sync.cpp`, `shared_delta.cpp`)

Once the client has a copy, the server stops sending the whole state:

- **The client's own state** (player, inventory, own units): deltas. The server has one
  `XDeltaBaseline` per client, and each tick `save_delta_into` writes only the changed bytes; the client
  patches its copy in place with `rx.apply_delta(held, delta, cursor)`. After loss or a restart it
  returns `delta_base_mismatch`; the server `reset()`s the baseline and sends a key delta to recover. See
  [DELTA_SYNC.md](DELTA_SYNC.md) and
  [user guide section 4.3](USER_GUIDE.md#43-delta-sync-send-only-the-changed-bytes).
- **Viewports of a shared world** (units and marches on the map): shared deltas. The server uses the
  library's publisher `XSyncPublisher` (an experimental add-on, [user guide section 9](USER_GUIDE.md#9-add-ons-experimental));
  each changed entity is encoded once per tick, and every client
  that can see it receives the same bytes; the client writes them into its own records with
  `rx.apply_sync(msg, cursor, target)`, called inside `edit()` of the buffer that holds them. See
  [SHARED_DELTA.md](SHARED_DELTA.md) and
  [user guide section 4.3](USER_GUIDE.md#43-delta-sync-send-only-the-changed-bytes).

Both kinds of delta require one generation on both ends: the handshake answers `same` (the same
version, or versions of one add-only family) before anything is sent, and refuses a client of another
generation. The copy the client receives is read-only; to send changes back, the client uses its own buffer and goes through uplink (section 5).

## 5. Client uplink (`client_uplink.cpp`)

Data sent by clients is untrusted input.

```cpp
// Client: one send buffer, reused.
auto o = out.reset();
o.unit_id() = unit; o.to_x() = x; o.to_y() = y;
if (!out.try_save_verified_into(wire, XSaveOptions{.emission = XWireEmission::dense})) return;  // out.error()

// Server: bounds tier, read-only in place, no copy; then check the content against the game rules.
XReceiver<XLink::from_client> up{maximum_capacity(4096)};
if (auto v = up.view<MoveOrder>(wire)) {
    const MoveOrder& o = v->root();                    // const access only
    if (owns(conn_player, o.unit_id) && in_map(o.to_x, o.to_y)) move(o);
}
```

- Uplink messages are small, so the server sets a small limit for this link (4 KiB in the example) and
  rejects by length before parsing.
- `view` needs a dense wire (always dense under 4 KiB; writing `dense` explicitly on the client is
  safer), bytes starting on an 8-byte boundary, and bytes not changed or freed until the view is done.
- Read the fields you need into the server's own state; structural checks say nothing about content, so
  the server checks player id, unit ownership and coordinate ranges.
- To keep and modify a client's data, or forward it to another server: `up.reload(kept, wire)`
  (only the full tier on this link), then rebuild with `save_compact` after modifying before sending, so
  the bytes the client wrote into holes and slack are not carried to the next hop
  ([DEPLOYMENT.md section 4.2](DEPLOYMENT.md#42-forwarding-client-uplink-data-rebuild-with-save_compact)).

## 6. Server to server (`server_to_server.cpp`)

A player migrates from zone server A to zone server B, and when leaving B the state is handed to the save
server. Every hop is the same three steps: save the arena bytes, receive into a long-lived buffer, modify
in place.

```cpp
XReceiver<XLink::server_peer> rx{player_cap()};       // trusted tier
if (XStatus s = rx.reload(player, wire); !s) refuse();
player.root().gold() += 250;                           // scattered fields: the proxy
const bool ok = player.edit([](PlayerState& p) {       // a batch of allocating changes: one pinned scope
    for (std::uint32_t item = 20; item < 40; ++item) p.items.push_back(item);
    p.quests[100u] = 4;
});                                                    // it grows as needed, up to maximum_capacity
if (!ok) refuse();                                     // player.error_message()
player.save_verified_into(out);
```

- `server_peer` is only for servers you control, never for client data.
- Give every buffer an explicit `maximum_capacity`. A limit costs no memory: the storage follows the
  content.
- Check the result of `edit()`: reaching `maximum_capacity` stops the changes midway. Take plain
  references inside `edit()`, not before it: its end may move the content.
- When your transport can write to an address you give it, `rx.prepare(player, size)` gives the held
  buffer's own bytes to receive into and `rx.commit(player, size)` runs the checks of `reload` on them:
  one copy and the packet buffer less (`inplace_receive.cpp`,
  [user guide section 4.7](USER_GUIDE.md#47-receive-in-place-xreceiverprepare--commit)).
- Do the schema handshake first on every server link (`make_schema_hello<...>(label,
  XSchemaRole::server)`): during a rolling update, servers of one add-only family keep exchanging
  state and servers of another generation are refused (`server_to_server.cpp`,
  [SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md)).

## 7. Client builds: C++20, native compilers, no exceptions

- Clients (Windows MSVC/clang-cl, Android NDK Clang, iOS Apple clang) use C++20 and the field-list
  build: the same library and the same wire as the server ([CLIENT_TARGETS.md](CLIENT_TARGETS.md)). The
  CMake target `XBuffer::xbuffer` adds `/Zc:preprocessor /Zc:__cplusplus /permissive-` for MSVC
  automatically.
- When the engine disables exceptions (`-fno-exceptions`, MSVC `/EHs-c-`) the whole library still works,
  with no RTTI needed. Receive with the entry points that return `XStatus` / `XResult` (the methods of
  `XReceiver`, `XBuffer<T>::try_load`), and send with the `try_save_*` ones. Changes in `edit()` and
  through `root()` that run out of space have no effect and are recorded: check `ok()`. Failures with
  nobody to report to, such as a write through `plain_root()` that finds no room or `save_verified` of a
  buffer with a recorded failure, call the handler set with `set_fatal_handler` and then terminate
  ([user guide section 6.2](USER_GUIDE.md#62-no-exception-builds--fno-exceptions-msvc-ehs-c-)). All three
  use-case examples are also compiled without exceptions as `*_noexc` and run in CTest.
- Little-endian platforms, 64-bit or 32-bit ([32-bit hosts](BUILD_AND_PLATFORMS.md#32-bit-hosts));
  a big-endian host joins only through the opt-in extension, which converts at the boundary and costs
  that host a conversion per send and per receive
  ([DEPLOYMENT.md section 3.1](DEPLOYMENT.md#31-a-big-endian-host-in-the-deployment)). Apple
  deployment targets below macOS 14 / iOS 17 automatically disable `std::pmr`
  (`XBUFFER_USE_PMR=0`) and use header-only `XMemoryResource`
  ([user guide section 5](USER_GUIDE.md#5-constraints-you-must-follow)).

## 8. Recommended pattern checklist

| Do | Don't |
| --- | --- |
| Share one protocol header between both ends, one `XBUFFER_RECORD` line per record, register a name for each root type and `XBUFFER_PIN_SCHEMA` it | Write separate type definitions on each end; put the record macros inside a namespace |
| End every record with `XSpare<N>` from the first release on, and start every connection with the schema handshake | Release a type without spare bytes (it then changes only with servers and clients updated together); send messages before the peer's ack |
| Build receivers per link: `server_peer`, `from_server`, `from_client` | Use the server-to-server trusted tier to receive client data |
| Set `maximum_capacity` on every buffer and receiver; reject overlong messages by length first | Receive without a limit (even a single valid wire can fill memory) |
| `reload` into a long-lived buffer again and again, `save_verified_into` the same send string again and again | `load` a new buffer for every message on hot paths |
| Receive a message you will keep straight into its held buffer: `prepare`, `recv`, `commit` | Let an async read still write after `commit` |
| Inside `edit()` / `read()` use plain references (loops, bulk changes); outside use the `root()` proxy (scattered fields) | Keep a plain reference past its scope, or hold `plain_root()` references (they dangle when the buffer moves) |
| Let buffers grow by themselves and check `ok()` after a batch | Estimate how many bytes a change will need |
| Once the peer has a copy, send deltas or shared deltas; send whole state only on join and reconnect | Send the whole state to every client every tick |
| Use `view` read-only for client uplink and check content against the server's state | Treat structural checks as content checks |
| Keeping or forwarding client data: full-tier `reload`, and `save_compact` before forwarding | `save_verified` received client data and pass it on unchanged |
| Clients use the `XStatus` / `XResult` entry points, so no-exception builds compile and run as well | Rely on exception handling for receive failures on clients |

## 9. What to read next

- [GAME_SERVER_ARCHITECTURE.md](GAME_SERVER_ARCHITECTURE.md): the use cases put together into an SLG / MMO
  back end (one buffer per entity, gateway, logic shards, storage, migration, schema evolution), with a
  runnable example ([`examples/game_server`](../examples/game_server/game_server.cpp)).
- [TRADING.md](TRADING.md): the state layer of a trading system (one buffer per shard with its order-id
  index, a replica that replays the feed, deltas to readers, late joiners, checkpoints, shared memory
  readers, failover), with a runnable example ([`examples/trading`](../examples/trading/trading_state.cpp)).
- [Choose by what you want to do](USER_GUIDE.md#11-choose-by-what-you-want-to-do): one table with the
  call for each task.
- [User guide](USER_GUIDE.md): all the rules for defining types, modifying, saving and loading, when
  references are invalidated, and error handling.
- [Deployment guide](DEPLOYMENT.md): same-version releases, untrusted input, capacity limits, networking
  and compression, and the integration checklist.
- [DELTA_SYNC.md](DELTA_SYNC.md), [SHARED_DELTA.md](SHARED_DELTA.md): format, checks and guarantees of
  the two kinds of delta.
- [SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md): the handshake, adding fields in reserved bytes so old and
  new versions keep talking, and pinning a released version.
