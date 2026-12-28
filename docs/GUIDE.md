# Guide

XBuffer moves state between C++ programs that share the same types: server to server, and between Linux servers and Windows,
macOS, iOS and Android clients. A message is a C++ struct whose strings, lists and maps lie with it in one block of memory. The
program reads and changes the struct, and that block is what it sends.

This page shows how to use the library, one task at a time. What every call does in every case is in [API.md](API.md).

## Does it fit?

It fits when both ends are built from the same C++ types and the receiver changes the data or passes it on. Take something else
when

| Your situation | Consider |
| --- | --- |
| A program at the other end is written in a language other than C++ or C# ([experimental](CSHARP.md)) | FlatBuffers, Cap'n Proto, Protocol Buffers |
| Fields are renamed, removed or reordered between versions that talk to each other. XBuffer types only get new fields, in bytes that were kept for them | Protocol Buffers |
| Data is made once and then only read | FlatBuffers, Cap'n Proto, cista |
| Nothing matters more than the smallest message ([sizes](PERFORMANCE.md#a-character)) | zpp::bits |

## Start

```sh
git clone --depth 1 https://github.com/ximicpp/XBuffer.git
cd XBuffer
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release -R example          # or run them: build/examples/example_hello
```

| Example | What it shows |
| --- | --- |
| [`hello.cpp`](../examples/hello.cpp) | a message from beginning to end |
| [`server_to_client.cpp`](../examples/server_to_client.cpp) | the handshake, and sending only what changed |
| [`client_to_server.cpp`](../examples/client_to_server.cpp) | orders of players, who can send anything |
| [`server_to_server.cpp`](../examples/server_to_server.cpp) | an object that moves to another server, without a copy at the sender |
| [`buy_item.cpp`](../examples/buy_item.cpp) | a change that is done completely or not at all |
| [`save_file.cpp`](../examples/save_file.cpp) | storage, and a later version of the type |

How to get the library into your own build is in [BUILD.md](BUILD.md).

## Describe the messages

One header for all programs that talk to each other:

```cpp
#include <xbuffer/xbuffer.hpp>
using namespace xbuffer;

struct Unit {
    std::uint32_t id;
    std::int32_t x, y;
    std::int32_t health = 100;          // what a new unit has
    XString name;
};
struct View {                           // what one client sees of the map
    std::uint64_t tick;
    XMap<std::uint32_t, Unit> units;
    XSpare<12> spare;                   // room for fields of a later version
};
struct Move {
    std::uint32_t unit;
    XVector<std::int32_t> path;
};
XBUFFER_RECORD(Unit, id, x, y, health, name)      // every field, in the order of the struct
XBUFFER_RECORD(View, tick, units, spare)
XBUFFER_RECORD(Move, unit, path)
XBUFFER_CLIENT_MESSAGE(View, "game.View")         // the name by which both ends know the message
XBUFFER_CLIENT_MESSAGE(Move, "game.Move")
```

- A field is a number, `bool`, an enum, `std::array`, `XString`, `XVector`, `XMap`, `XOptional` or another record. A field that
  cannot be sent, or an `XBUFFER_RECORD` line that does not fit the struct, does not compile. With a C++26 compiler that has
  reflection, `<xbuffer/ext/reflection.hpp>` makes these lines unnecessary.
- `XBUFFER_CLIENT_MESSAGE` is for what is **exchanged with players**: no byte of it is anything but its content. Everything
  between your own programs is an `XBUFFER_MESSAGE`. Nothing reports a missing mark: players could then find deleted content in
  frames, and what was in memory before in the padding of records.
- **End every message that is stored, or that programs of different ages exchange, with an `XSpare`**, in the first version.
  Without it any new field makes a new message, which older programs refuse.
- Everything alive in a buffer is sent. What a player may see is an object of its own, apart from what only the server knows.

## Change and read

```cpp
XBuffer<View> view(256 << 10);                    // at most this large; keep it, it keeps its memory

XStatus status = view.edit([&](View& v) {         // plain references to plain structs
    v.tick += 1;
    v.units[7].name = "Archer";                   // a new unit, unless there is one
    for (auto&& [id, unit] : v.units) {
        unit.x += 1;
    }
});
if (!status) {
    std::fprintf(stderr, "%s\n", status.message());
}

const std::int32_t health = view.read([](const View& v) {
    const auto unit = v.units.find(7);
    return unit != v.units.end() ? unit->second.health : 0;
});
```

- **All changes of the content happen in `edit()`.** Its references end with it. Inside it, a reference to an element of a
  container ends when that container grows, as with `std::vector`, and all references to entries of a map end when a key comes to
  it or goes.
- `edit()` does not fail in the middle. It returns `over_limit` when the message is now larger than the limit of the buffer; the
  changes are there all the same. For a change that must be given up then, use a [transaction](#change-everything-or-nothing).
- Containers live inside a buffer. An `XString` on the stack, or a record with containers copied out of its buffer, is a mistake
  that the compiler or the first run finds. Make a new element in its place, `v.path.emplace_back()`, and fill it there.
- For a count that came from outside call `try_resize()`, which can say no. `resize()` always succeeds: without memory
  [it ends the program](API.md#memory).
- Many changes that belong together go into one `edit()`: opening one costs as much as a few writes, and the message is tidied up
  once, at its end.

## Send

| Call | What it gives | For |
| --- | --- | --- |
| `view.pack(out)` | the compact form: the smallest, and always the same bytes for the same content | players, storage, and whoever does not trust you |
| `view.borrow()` | the memory of the buffer as it is, without a copy | your own servers, which go on changing the object |

```cpp
std::string message;                              // keep it as well
if (view.pack(message)) {
    send(message.data(), message.size());
}
if (const XWire wire = view.borrow()) {           // valid until the buffer changes
    send(wire.data(), wire.size());
}
```

An image, what `borrow()` gives, has room in it for changes to come, so it is larger than a compact message. To make the
compact one `pack()` walks through the content, which takes several times as long as copying the bytes of an image.

The library sends bytes and nothing else. Their length, encryption, a checksum and compression are the business of the program:
[DEPLOYMENT.md](DEPLOYMENT.md#network-and-storage).

## Receive

Say once who sends and how large a message may be, and keep the receiver:

```cpp
static const XReceiver<XLink::untrusted> from_players(4 << 10);
static const XReceiver<XLink::trusted> from_servers(1 << 20);
```

`XLink::trusted` is for bytes that your own programs wrote and nobody could change on the way: from your servers over a protected
connection, or from your storage. It looks at the header only. `XLink::untrusted` is for everything else. It checks the whole
message, and takes the compact form only.

| Call | What it does | For |
| --- | --- | --- |
| `load(buffer, bytes)` | copies the message into a buffer; it is an object at once | what is kept, changed or passed on |
| `view<T>(bytes)` | reads the message where it lies | an order that is carried out and forgotten |
| `prepare<T>(size)`, `commit(buffer)` | lets the network write into the memory in which the message stays | large objects ([example](../examples/server_to_server.cpp)) |

```cpp
void on_order(std::uint32_t players_unit, std::string_view packet) {
    const XView<Move> order = from_players.view<Move>(packet);
    if (!order) {
        return refuse(order.status().message());
    }
    if (order->unit != players_unit || order->path.size() % 2 != 0) {      // nobody has looked at the values yet
        return refuse("not an order of this player");
    }
    move(order->unit, order->path);
}
```

- A message that is refused changes nothing: the buffer is as before.
- **The check says that the message can be read safely. It says nothing about its values**: check them like those of any request.
- Every message carries the fingerprint of its type: `wrong_type` means that the two programs were built with different fields.

## Send only what changed

When the receiver has the object already, `XDeltaSender` finds the bytes that differ from the last frame:

```cpp
#include <xbuffer/ext/delta.hpp>

struct ServerSide {                               // for every client
    XBuffer<View> view{256 << 10};
    XDeltaSender<View> sender;

    void send_changes() {
        std::string frame;
        const XDeltaFrame sent = sender.next(view, frame);   // the first one is the whole message
        if (sent && !sent.empty()) {
            send(frame.data(), frame.size());
        }
    }
};
struct ClientSide {
    XBuffer<View> view;
    XDeltaReceiver<View> receiver;

    void on_frame(std::string_view frame) {
        if (!receiver.apply(view, frame, 1 << 20)) {
            ask_for_whole_view();                 // the server calls sender.restart()
        }
    }
};
```

- Frames arrive in order, and none may be missing: a TCP connection, or a numbered channel of your own.
- Frames are for receivers that trust the sender: server to client, server to server. A client sends whole messages.
- The sender keeps a copy of the object, and compares all of it after an `edit()`. For a large object with small changes use
  `sender.transact()`, which compares only the places that the change names.
- Frames contain bytes of both messages, so mark the type with `XBUFFER_CLIENT_MESSAGE` if players get them.

## Change everything or nothing

```cpp
#include <xbuffer/ext/transact.hpp>

struct Player {
    std::int64_t gold;
    std::uint32_t unit;
    XMap<std::uint32_t, std::int32_t> items;
    XSpare<8> spare;
};
XBUFFER_RECORD(Player, gold, unit, items, spare)
XBUFFER_MESSAGE(Player, "game.Player")

XStatus buy(XBuffer<Player>& player, std::uint32_t item, std::int64_t price) {
    return transact(player, [&](const Player& p, XWriter& w) {
        w.write(p.gold) -= price;                 // every place that is written is named first
        w.entry(p.items, item) += 1;
        return p.gold >= 0;                       // false: all is as before
    });
}
```

Everything is put back as well when the function throws, when the message would be over its limit, and when there is no memory.
The content is `const`, so a write that was not named does not compile.

## Versions

A later version takes its new fields from the `XSpare`, and says which type it follows:

```cpp
#include <xbuffer/ext/evolution.hpp>

struct Player2 {
    std::int64_t gold;
    std::uint32_t unit;
    XMap<std::uint32_t, std::int32_t> items;
    std::uint32_t guild;                          // 0 in a message from version 1
    XSpare<4> spare;
};
XBUFFER_RECORD(Player2, gold, unit, items, guild, spare)
XBUFFER_EVOLVES(Player2, Player)                  // does not compile if version 1 could not read it
XBUFFER_MESSAGE(Player2, "game.Player")
```

Both versions read each other's messages, frames and files, and the old one keeps the new field of an object that it changes and
sends on. The old type stays in the source, for this check. The rules are in [API.md](API.md#evolution). Every other change of a
type makes a new message, which the old programs refuse.

So at the beginning of a connection both ends compare what they know:

```cpp
#include <xbuffer/ext/handshake.hpp>

bool greet(std::string_view hello_of_client) {
    send_text(handshake_hello<View, Move>());
    std::vector<std::string_view> different;
    return bool(handshake_check<View, Move>(hello_of_client, &different));   // false: ask for an update
}
```

## Small messages without a buffer

A record of numbers only, sent thousands of times a second:

```cpp
#include <xbuffer/ext/fixed.hpp>

struct Position {
    std::uint32_t unit;
    float x, y, angle;
};
XBUFFER_RECORD(Position, unit, x, y, angle)
XBUFFER_CLIENT_MESSAGE(Position, "game.Position")

std::size_t write_position(std::span<std::byte> out, const Position& position) {
    return write_fixed(out, position);            // fixed_size<Position> bytes: 16 more than the record
}
const Position* read_position(std::span<const std::byte> message) {
    return view_fixed<XLink::untrusted, Position>(message);   // null if it is something else
}
```

## Threads

One thread at a time uses a buffer. Any number may call `read()` and `pack()` at the same time while nobody changes it. Give
each object that one thread owns, a player, a city, a view, a buffer of its own: it can then be sent, saved and moved to another
server without the others. Nothing in the library is shared between two buffers.

## Errors

- Calls that can fail return an [`XStatus`](API.md#results), or an object that has one; the compiler warns when it is ignored. The
  library throws nothing and works without exceptions and RTTI.
- **Mistakes of the program end it** with a line that begins with `XBuffer: `, in release builds too: a container that grows
  outside its buffer, a buffer that is destroyed inside its own `edit()`.
- Debug builds look for more: [the list](API.md#settings). Run your tests once with AddressSanitizer: it then reports a
  reference that is used after its container has changed.
- [contrib/debugger](../contrib/debugger/README.md) shows the content in gdb, lldb and Visual Studio.

## Speed

- **Keep buffers, strings and receivers.** A buffer that has been filled once needs no memory for the next message. Assign and
  `clear()` instead of making new ones.
- `reserve(bytes)` on a new buffer whose size is known saves the growing. Very many small objects need it: an empty buffer takes
  1 KB with the first `edit()`.
- Between servers use `borrow()` at one end and `load()` or `prepare()` at the other: two copies of memory, whatever is in it.
- In a loop over many objects, one `edit()` around the changes of an object, not one for each field.
- State that is used together lies in one buffer. A thread that goes through thousands of small buffers waits for memory more
  often than one that goes through one large list.

What this gives in numbers: [PERFORMANCE.md](PERFORMANCE.md).
