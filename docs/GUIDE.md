# Guide

XBuffer moves state between programs that share the same types: server to server, and between Linux servers and Windows, macOS,
iOS and Android clients. A message is a C++ struct whose strings, lists and maps lie with it in one block of memory. The program
reads and changes the struct, and that block is what it sends. C# and Python programs work on the same memory, without a copy, and
can share one message with C++ in the same process.

This page shows how to use the library from C++, one task at a time. What every call does in every case is in [API.md](API.md).
[CSHARP.md](CSHARP.md) and [the page for Python](../python/README.md) show the same for these languages.

## Does it fit?

It fits when both ends are built from the same types and the receiver changes the data or passes it on. Take something else when

| Your situation | Consider |
| --- | --- |
| A program at the other end is written in a language other than C++, [C#](CSHARP.md) or [Python](../python/README.md) (both experimental) | FlatBuffers, Cap'n Proto, Protocol Buffers |
| A host has the highest byte first | the version of XBuffer on the branch [`v3/native`](https://github.com/ximicpp/XBuffer/tree/v3/native) |
| Fields are renamed, removed or reordered between versions that talk to each other. XBuffer types only get new fields, in bytes that were kept for them | Protocol Buffers |
| Data is made once and then only read | FlatBuffers, Cap'n Proto, cista |
| Nothing matters more than the smallest message ([sizes](PERFORMANCE.md#a-character)) | zpp::bits |

## Start

```sh
git clone --depth 1 --branch v3/handle https://github.com/ximicpp/XBuffer.git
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
    XSpare<16> spare;                   // room for fields of a later version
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
  frames, and whatever the server had in its memory before.
- **End every message that is stored, or that programs of different ages exchange, with an `XSpare`**, in the first version.
  Without it any new field makes a new message, which older programs refuse.
- Everything alive in a buffer is sent. What a player may see is an object of its own, apart from what only the server knows.

## Change and read

Numbers are plain fields. Strings, lists and maps go through the buffer, `view[field]`, because only the buffer knows where in the
message their content lies:

```cpp
XBuffer<View> view(256 << 10);                    // at most this large; keep it, it keeps its memory

view->tick += 1;                                  // the root, like a pointer to a View
Unit& archer = view[view->units][7];              // a new unit, unless there is one
archer.x = 40;                                    // a plain reference to a plain struct
view[archer.name] = "Archer";
for (auto [id, unit] : view[view->units]) {
    unit.health -= 1;
}
```

What changes nothing takes a constant buffer. A function that works on a part of a message takes the part and the message:

```cpp
std::int32_t health_of(const XBuffer<View>& view, std::uint32_t id) {
    const auto units = view[view->units];
    const auto at = units.find(id);
    return at != units.end() ? at->second.health : 0;
}
void rename(XSpace& in, Unit& unit, std::string_view name) {       // of any message that has units
    in[unit.name] = name;
}
std::size_t letters(XConstSpace in, const Unit& unit) {            // and one that only reads
    return in[unit.name].size();
}
```

- **Know when references end.** A reference to an element ends when its own list grows, or loses something in front of it, as with
  `std::vector`; other lists do not matter. All references end when the message is sent, received, or changed as a whole.
  [The rule](API.md#when-references-end) has three sentences.
- A change never fails: a message that has become larger than its limit is found when it is sent. A change that must be given up
  then is a [transaction](#change-everything-or-nothing).
- Containers live inside a buffer. Make a new element in its place, `emplace_back()`, and fill it there. A record with containers
  is copied with `buffer.copy(to, source, from)`, also from another message, and taken from one list to another with
  [`extract()`](API.md#containers).
- For a count that came from outside call `try_resize()`, which can say no. `resize()` always succeeds: without memory
  [it ends the program](API.md#memory).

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

Both report `over_limit` if the content is larger than the limit of the buffer. The bytes are there all the same: what is too
large for a client can still be stored.

**A program that only calls `pack()` calls `view.tidy()` once after each round of changes.** `borrow()` takes out what is no
longer in use when there is much of it; `pack()` changes nothing, and without `tidy()` the message in memory grows on and on.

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
| `load(buffer, bytes)` | copies the message into a buffer; it is an object at once | what is kept, changed, copied from or passed on |
| `view<T>(bytes)` | reads the message where it lies | an order that is carried out and forgotten |
| `prepare<T>(size)`, `commit(buffer)` | lets the network write into the memory in which the message stays | large objects ([example](../examples/server_to_server.cpp)) |

```cpp
void on_order(std::uint32_t players_unit, std::string_view packet) {
    const XView<Move> order = from_players.view<Move>(packet);
    if (!order) {
        return refuse(order.status().message());
    }
    const std::span<const std::int32_t> path = order[order->path];
    if (order->unit != players_unit || path.size() % 2 != 0) {             // nobody has looked at the values yet
        return refuse("not an order of this player");
    }
    move(order->unit, path);
}
```

- A message that is refused changes nothing: the buffer is as before.
- **The check says that the message can be read safely. It says nothing about its values**: check them like those of any request.
- Every message carries the fingerprint of its type: `wrong_type` means that the two programs were built with different fields.
- A server that passes messages on receives with `prepare()`, changes a few fields and sends with `borrow()`: the message is
  never copied, and the content below a field that nobody asks for is never looked at.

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
- The sender keeps a copy of the object and compares all of it, unless nobody has changed it. For a large object with small
  changes use `sender.transact()`, which compares only the places that the change names. What only reads the object does so
  through a constant reference, or it counts as a change.
- **The program only reads the buffer of a receiver.** What it writes there is lost or worse, and only a debug build notices.
- Frames contain bytes of both messages, so mark the type with `XBUFFER_CLIENT_MESSAGE` if players get them.

## Change everything or nothing

```cpp
#include <xbuffer/ext/transact.hpp>

struct Player {
    std::int64_t gold;
    std::uint32_t unit;
    XMap<std::uint32_t, std::int32_t> items;
    XSpare<12> spare;
};
XBUFFER_RECORD(Player, gold, unit, items, spare)
XBUFFER_MESSAGE(Player, "game.Player")

XStatus buy(XBuffer<Player>& player, std::uint32_t item, std::int64_t price) {
    return transact(player, [&](const Player& p, XWriter& w) {
        w.write(p.gold) -= price;                 // the content is constant: every place that is written is named
        w[p.items][item] += 1;
        return p.gold >= 0;                       // false: all is as before
    });
}
```

Everything is put back as well when the function throws, when the message would be over its limit, and when there is no memory.
The writer has all functions of the buffer: `w[p.name] = "Ada"`, `w[p.heroes].emplace_back()`. Functions that change the buffer
itself can be called too; if they begin at its root, the whole message is saved first.

## Versions

A later version takes its new fields from the `XSpare`, and says which type it follows:

```cpp
#include <xbuffer/ext/evolution.hpp>

struct Player2 {
    std::int64_t gold;
    std::uint32_t unit;
    XMap<std::uint32_t, std::int32_t> items;
    std::uint32_t guild;                          // 0 in a message from version 1
    XSpare<8> spare;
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

## C# and Python

Both work on the memory of the message, as C++ does, and send the same bytes. A small program that includes your header writes the
C# or Python code of the types.

```csharp
using var view = new XBuffer<View>(limit: 256 << 10);
View v = view.Root;
v.tick += 1;                                      // fields are references into the message
Unit archer = v.units.GetOrAdd(7);
archer.x = 40;
archer.name.Set("Archer");
socket.Send(view.Pack());
```

```python
view = messages.View(limit=256 << 10)
view.root.tick += 1
archer = view.root.units.add(7)
archer.x, archer.name = 40, "Archer"
socket.send(view.pack())
```

In one process they can work on a message of C++, and C++ on one of theirs, in turn, without a copy: game rules in C# on top of
a C++ server, for example. All of them have the same rule for [when references end](API.md#when-references-end).
[CSHARP.md](CSHARP.md#9-one-message-with-c) and [the page for Python](../python/README.md#7-one-message-with-c) show how.

| | C++ | C# | Python |
| --- | --- | --- | --- |
| Read, change, send, receive, handshake | yes | yes | yes |
| Transactions, deltas | yes | yes | no |
| Fixed messages, `try_resize()` | yes | no | no |

## Threads

One thread at a time uses a buffer. Any number may read a constant one and `pack()` it at the same time while nobody changes it.
Give each object that one thread owns, a player, a city, a view, a buffer of its own: it can then be sent, saved and moved to
another server without the others.

## Errors

- Calls that can fail return an [`XStatus`](API.md#results), or an object that has one; the compiler warns when it is ignored. The
  library throws nothing and works without exceptions and RTTI.
- **Mistakes of the program end it** with a line that begins with `XBuffer: `, some of them in release builds too: a buffer that
  is destroyed inside its own transaction, a field of another message that leads out of this one.
- Debug builds look for more: [the list](API.md#settings). Run your tests once with AddressSanitizer: it then reports a
  reference that is used after it has ended, in the line that uses it.

## Speed

- **Keep buffers, strings and receivers.** A buffer that has been filled once needs no memory for the next message. Assign and
  `clear()` instead of making new ones.
- `reserve(bytes)` on a new buffer whose size is known saves the growing. Very many small objects need it: an empty buffer takes
  1 KB with its first change.
- Between servers use `borrow()` at one end and `prepare()` at the other: no copy but that of the network, whatever is in the
  message.
- In a loop take the access once, `const auto units = view[view->units];`. Finding the content costs little, but not nothing.
- Lists of numbers, and of records without containers, are arrays: `data()`, `append()` and `assign()` take them as a whole.
- State that is used together lies in one buffer. A thread that goes through thousands of small buffers waits for memory more
  often than one that goes through one large list.

What this gives in numbers: [PERFORMANCE.md](PERFORMANCE.md).
