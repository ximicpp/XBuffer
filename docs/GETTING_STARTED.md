# Getting started

XBuffer moves state between C++ programs that share the same types: server to server, and between Linux servers and
Windows, macOS, iOS and Android clients. An object lives in one block of memory, is read and changed in place, and that
block is the message. The full API is in the [user guide](USER_GUIDE.md).

## 1. Does it fit?

It fits when both ends are built from the same C++ types and the receiver changes the data or passes it on. Choose
something else when

| Your situation | Consider |
| --- | --- |
| A peer is written in a language other than C++ or C# ([experimental](CSHARP.md)) | FlatBuffers, Cap'n Proto, Protocol Buffers |
| Fields are renamed, removed or reordered between versions that talk to each other. XBuffer types only gain fields, in bytes reserved for them | Protocol Buffers |
| Data is built once and only read | FlatBuffers, Cap'n Proto, cista |
| The smallest message matters most: XBuffer's carry spare capacity, 1.1 to 1.45 times the size of zpp::bits, 1.00 to 1.12 after zstd | zpp::bits |

No library's structure check proves who sent a message or that a value is right: use TLS or signatures, and check values.

## 2. Run the examples

```sh
git clone --depth 1 --branch v2.5.0 https://github.com/ximicpp/XBuffer.git   # the whole history is 460 MB
cd XBuffer
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DXBUFFER_CXX_STANDARD=20
cmake --build build --config Release --target helloworld server_to_client client_uplink server_to_server
./build/bin/Release/server_to_client
```

| Use case | The receiver calls | Check | Example |
| --- | --- | --- | --- |
| Whole state: join, reconnect | `XReceiver<XLink::from_server>::reload` | Trusted | [`server_to_client.cpp`](../examples/server_to_client.cpp) |
| Changes to state the client holds | `apply_delta` | Trusted | [`delta_sync.cpp`](../examples/delta_sync.cpp) |
| Each client's view of a shared world | `apply_sync` | Trusted | [`shared_delta.cpp`](../examples/shared_delta.cpp) |
| Client commands | `XReceiver<XLink::from_client>::view` | Bounds, read only | [`client_uplink.cpp`](../examples/client_uplink.cpp) |
| Client data that is kept or forwarded | `XReceiver<XLink::from_client>::reload` | Full | [`client_uplink.cpp`](../examples/client_uplink.cpp) |
| State that moves between servers | `XReceiver<XLink::server_peer>::reload` | Trusted | [`server_to_server.cpp`](../examples/server_to_server.cpp) |
| Straight from the socket into the buffer | `prepare`, `commit` | The link's | [`inplace_receive.cpp`](../examples/inplace_receive.cpp) |
| Saved files | `XBuffer<T>::try_load`, after a checksum | Full | [`save_file.cpp`](../examples/save_file.cpp) |

The **trusted** check looks at the header only and assumes that your own program sent the bytes over a protected link. The
**bounds** check keeps every read inside the message. The **full** check validates everything, so that the object can be
changed. None of them checks what the values mean.

## 3. One header for both ends

```cpp
#include "xbuffer.hpp"
using namespace xbuffer;

struct Unit {
    std::uint32_t id;
    std::int32_t x, y, hp;
    XString name;
    XSpare<8> spare{};                                      // room for fields of a later version
};
XBUFFER_RECORD(Unit, id, x, y, hp, name, spare)             // at global scope, right after the type

struct WorldView {
    std::uint64_t tick;
    XVector<Unit> units;
    XSpare<20> spare{};                                     // no padding: 8 + 12 + 20 bytes, a multiple of 8
};
XBUFFER_RECORD(WorldView, tick, units, spare)
XBUFFER_REGISTER_SCHEMA_NAME(WorldView, "game.WorldView")   // one stable name per root type
XBUFFER_CLIENT_VISIBLE(WorldView)                           // clients receive it
```

- Types are plain structs of fixed-width scalars, `XString`, `XVector`, `XSet`, `XMap` and other such structs.
- **Reserve `XSpare` bytes in the first release.** Versions that only add fields there keep talking to each other. Any other
  change means updating servers and clients together ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md)).
- `XBUFFER_CLIENT_VISIBLE` marks a root type that clients receive. A server then compiles only if removed data cannot be
  sent along: build it with `-DXBUFFER_SCRUB=ON` ([DEPLOYMENT.md](DEPLOYMENT.md#41-no-stale-data-in-the-wires-you-send)).
- Pin the layout with `XBUFFER_PIN_SCHEMA`, and start every connection with the schema handshake
  ([`schema_handshake.cpp`](../examples/schema_handshake.cpp)).

## 4. Server to client

```cpp
// Server
auto world = XBuffer<WorldView>::create(4096, maximum_capacity(1 << 20));
auto u = world.root().units().emplace_back();        // outside a scope: proxies, valid when the buffer moves
u.id() = 1; u.hp() = 100; u.name() = "Archer Captain";
if (!world.edit([](WorldView& v) {                   // loops: plain references, valid inside the scope
        v.tick += 1;
        for (Unit& unit : v.units) unit.y += 1;
    })) {
    log(world.error_message());                      // what failed; it is not sent until clear_error()
    world.clear_error();
}
std::string wire;                                    // reused for every message
world.save_verified_into(wire);
send(wire);

// Client, with xbuffer_receiver.hpp
XReceiver<XLink::from_server> rx{maximum_capacity(1 << 20)};
XBuffer<WorldView> held;                             // kept, reloaded with every message
if (XStatus s = rx.reload(held, wire); !s) ask_for_whole_state();
held.read([](const WorldView& v) { draw(v); });
```

Once the client has a copy, send only what changed: `save_delta_into` and `apply_delta` ([DELTA_SYNC.md](DELTA_SYNC.md)),
or shared deltas for the view of a map ([SHARED_DELTA.md](SHARED_DELTA.md)).

## 5. Client to server

```cpp
// Client
auto o = out.reset();                                // one send buffer, reused
o.unit_id() = unit; o.to_x() = x; o.to_y() = y;
if (!out.try_save_verified_into(wire, XSaveOptions{.emission = XWireEmission::dense})) return;

// Server: read in place, then check the values against the game's rules
XReceiver<XLink::from_client> up{maximum_capacity(4096)};
if (auto v = up.view<MoveOrder>(wire)) {
    const MoveOrder& o = v->root();
    if (owns(conn_player, o.unit_id) && in_map(o.to_x, o.to_y)) move(o);
}
```

Set a small limit and drop longer frames first. To keep client data use `up.reload(kept, wire)`; before forwarding it, rebuild
it with `save_compact`.

## 6. Server to server

```cpp
XReceiver<XLink::server_peer> rx{maximum_capacity(1 << 20)};
if (XStatus s = rx.reload(player, wire); !s) refuse();
player.root().gold() += 250;                         // change it in place
player.save_verified_into(out);                      // and send it on
```

Use `server_peer` only for servers you control.

## 7. Clients without exceptions

Clients build as C++20 with their platform's compiler, without exceptions and RTTI if the engine wants that. Use the entries that
return `XStatus` or `XResult` (`XReceiver`, `try_load`, `try_save_*`), and check `ok()` after changes
([user guide 6.1](USER_GUIDE.md#61-builds-without-exceptions)).

## 8. Next

- [User guide](USER_GUIDE.md): a table with the call for each task, then every rule.
- [Deployment guide](DEPLOYMENT.md): the checklist before production, and the design of a game server.
- [Trading systems](TRADING.md): order books, replicas and snapshots.
