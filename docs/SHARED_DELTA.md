# Shared deltas (XS 2.0)

For a server that sends every client its own view of a shared world: the units, marches and tiles that client sees.
Each changed entity is encoded once per tick, and every message whose client holds it carries a copy of the same
bytes. The client keeps its own layout and finds the record by the id in the message.

Use [delta sync](DELTA_SYNC.md) instead for a player's own state and for servers that keep a replica.

Headers: `experimental/xbuffer_shared_publisher.hpp` (the server side) and `xbuffer_shared_delta.hpp` (records and
messages); the client calls `XReceiver::apply_sync`. The complete program is
[`examples/shared_delta.cpp`](../examples/shared_delta.cpp).

## 1. Use

### Sender: the publisher

The program keeps its world and says, per connection and tick, which entities leave, stay and enter. The publisher
keeps the encoded bodies and, per connection, the version and the client's free slots.

```cpp
#include "experimental/xbuffer_shared_publisher.hpp"
namespace xs = xbuffer::xsync;

using Conn = xs::XSyncConn<xs::XSyncFreeSlots<kUnit, 48>, xs::XSyncFreeSlots<kMarch, 64>>;
xs::XSyncPublisher pub;
xs::XSyncDirtyTable<kUnit, Unit> units;                // you mark the changed members
xs::XSyncImageTable<kMarch, March, xs::XSyncRing<&March::id>, true> marches;   // compared with a kept image
xs::XSyncImageTable<kTile, Tile, xs::XSyncDense, false> tiles;                 // a fixed set of ids
std::vector<Conn> conns;  std::vector<Conn::cold_type> colds;  xs::XSyncOut out;

pub.begin_tick(tick);                                  // once per tick
units.publish(pub, changed_units, src);

xs::XSyncMessage<Conn> m(pub, conns[c], colds[c], out, head);   // per connection; a key message: (..., head, stream)
units.leaves(m, left_index, left_slot);
marches.leaves(m, left_march_slot);
units.changes(m, kept_index, kept_slot);
marches.changes(m, src, kept_march, kept_march_slot);
tiles.changes(m, src, tiles_in_view);
units.enters(m, src, new_index, [&](std::size_t r, std::uint32_t slot) { held_slot[r] = slot; });
marches.enters(m, src, new_march, [&](std::size_t r, std::uint32_t slot) { march_slot[r] = slot; });
m.finish();
send(c, out.view());
```

`src` is a small, trivially copyable view of your world; the header lists the methods each table needs.

**Rules.** `XBUFFER_SYNC_CHECKS`, on by default without `NDEBUG`, checks all of them:

1. Call `begin_tick`, then every `publish`, before the tick's first message.
2. Pass every changed entity that stays in a connection's view to `changes`. Passing the whole view is also
   right.
3. Before a connection closes or gets a key message, call `units.release(pub, cold, i, slot)` for each entity it
   holds. Image tables need no release.
4. Store the slot that `enters` reports, and pass it back to `changes` and `leaves`.

**Tables**

- Per message, sections go in the order leaves, changes, enters.
- `grow(n)` adds entities at any time of a tick. `resize(n)` starts the table over and needs every holder gone.
- `XSyncTrackedDirtyTable` also gives `published_changes(pub)`, the entities that changed this tick, so that an
  interest manager visits only their subscribers.
- A view with only fixed tables uses `XSyncConn<>`, 12 bytes per connection.

**When `publish` throws**, keep the range and look at `pub.interrupted()` (experimental). `false`: nothing of the
range was taken; pass it again. `true`: call `publish` again with the same source, or give up with
`abandon_publication(pub)`, after which the entities that were not encoded go out with the table's next
`publish`. Passing a range twice is always allowed. An error while a message is built means closing the
connection or sending it a key message. A broken rule throws `XException(invalid_state)`, or terminates in builds
without exceptions.

### Sender by hand

Without the publisher, encode each changed entity once per tick into an `XSyncOut`, then write one message per
client that copies the bodies it needs:

```cpp
enum : unsigned { kHead = 0, kUnit = 1 };          // table numbers, fixed by the protocol
xs::XSyncOut store, msg;
for (Unit& u : changed) {                          // once per tick
    const std::size_t at = store.size();
    remember(u, at, xs::put_change_op(store, u.id, u, dirty_members(u)));   // bit i: member i
}
xs::XSyncWriter m(msg, head, ++client.version);    // per client; a key message: (msg, head, ++client.version, stream)
m.leaves(kUnit, client.left_slots.data(), client.left_slots.size());
m.begin(kUnit, xs::enter);
for (Unit* u : client.entered) m.whole(client.slot_of(*u), *u);
m.end();
m.begin(kUnit, xs::change);
for (Unit* u : client.kept_and_changed) m.op(store.data() + at_of(*u), len_of(*u), client.slot_of(*u));
m.end();
m.finish();
send(client, msg.view());
```

**Ids.** An op's id is what the client's `find` takes. Fastest are slots: the server gives each entity a free slot
of that client's storage when it enters, and the client indexes directly. A slot that leaves is reused from the
next message on. With entity ids, the client looks them up in an `xs::XSyncSlots`.

### Receiver

The target maps ids to the client's records. Apply each message inside `edit()`, where the view can grow:

```cpp
struct ViewTarget {
    using tables = std::tuple<Head, Unit>;           // table K's record type; table 0 is the root record
    template <unsigned K> static constexpr bool keyed = K == kUnit;   // units enter and leave
    XBuffer<View>* buf;
    std::vector<bool> held;                          // slot held

    View& v() { return buf->plain_root(); }
    template <unsigned K> std::int64_t find(std::uint32_t id) {
        if constexpr (K == kHead) return id == 0 ? 0 : -1;
        else return id < held.size() && held[id] ? std::int64_t(id) : -1;
    }
    template <unsigned K> auto& record(std::int64_t h) {
        if constexpr (K == kHead) return v().head;
        else return v().units[std::size_t(h)];
    }
    template <unsigned K> std::int64_t enter(std::uint32_t slot) {
        auto& units = v().units;
        while (units.size() <= slot) {
            const std::size_t before = units.size();
            units.emplace_back();
            if (units.size() == before) return -1;       // no room, in a build without exceptions
        }
        held.resize(units.size());
        held[slot] = true;
        return slot;
    }
    template <unsigned K> void leave(std::uint32_t slot, std::int64_t h) {
        xs::XRecordBody<Unit>::clear(v().units[std::size_t(h)]);
        held[slot] = false;
    }
};

XReceiver<XLink::from_server> rx(maximum_capacity(1 << 20));
auto view = XBuffer<View>::create();
xs::XSyncCursor cursor;                              // which stream and version the view holds
ViewTarget t{&view, {}};

XStatus st;
const bool written = view.edit([&](View&) {
    if (xs::is_key(msg)) empty_units(t);             // a key message enters every entry
    st = rx.apply_sync(msg, cursor, t);
});
if (!written) {                                      // the view found no room
    view.clear_error();
    cursor.clear();                                  // only a key message applies next
}
if (!written || !st) ask_for_key();
```

`apply_sync` exists on `server_peer` and `from_server` only.

### The target

| Member | Contract |
| --- | --- |
| `tables` | `std::tuple` of 1 to 64 record types; the index is the table number of the protocol. Table 0 is the root record: no containers, whole in every message |
| `keyed<K>` | Whether entries of table K enter and leave. A fixed table holds whatever ids `find` accepts |
| `find<K>(id)` | The entry's handle, or below 0 when the target does not hold it |
| `record<K>(h)` | The record; used for one op only, so records may move between ops |
| `enter<K>(id)` | Adds the entry and returns its handle, below 0 if it cannot. All its values are set afterwards |
| `leave<K>(id, h)` | Drops the entry without moving others. Clear the record here if free ones must read as empty |
| `applied<K>(id, h)` | Optional: called after a record was written |

### Streams and versions

A stream is the sequence of messages from one server to one client. Versions go up by one with each message, key
messages included. A message that is not the next one is rejected with `delta_base_mismatch` and changes nothing:
ask for a key message. When the numbers start again (a new connection, a server restart), call `cursor.clear()`
first.

## 2. Format XS 2.0

The format is frozen, and `tests/test_shared_delta_format.cpp` pins its bytes. A change gets a new format byte. All
integers are little-endian.

```
message  := 'X' 'S' u8 format (0x02) u8 flags u32 version
            [u64 stream; only with KEY]
            root
            section*                                  -- until the end of the message
flags    := KEY (0x01): a key message; no other bit is defined
root     := the whole body of table 0's record
section  := u32 (count << 8 | table << 2 | kind)  count x op
kind     := enter 0, change 1, leave 2 (keyed tables only); tables 1 to 63
op       := leave:  u32 id
            enter:  u32 id  whole(R)
            change: u32 id  change(R)
whole(R) := R's plain bytes, in order          -- scalars, enums, bools; no padding, no container heads
            [cmask  per set bit: container]     -- only when R has containers
change(R):= mmask  per set bit, plain members first: member bytes (sizeof)
                    then members with containers: container, or whole(member type) for a nested record
cmask    := one bit per container of R (schema order, nested records and arrays walked in place);
            u8, u16, u32 or u64 by count; a container whose bit is clear is empty
mmask    := one bit per member of R (declaration order); u8, u16, u32 or u64 by count
container:= XString: u32 length, bytes | XVector<E>: u32 count, count * sizeof(E) bytes
```

- A change replaces whole members: a string or vector goes whole, and so does a nested record with containers.
- An entry appears at most once per message. A table and kind may have several sections, in any order.
- Records may hold scalars, bools, enums, nested ordinary records, arrays of them, `XString`, and `XVector` of
  elements without containers: at most 64 members and 64 containers. Other containers do not compile.

## 3. What the receiver checks

| Check | Covers | A rejected message |
| --- | --- | --- |
| `admit` (default) | The head, stream and version, every section and id. The bodies are the sender's promise | May be partly applied; the cursor is then empty, so only a key message applies next |
| `apply_sync<XCheck::full>` | Also every body against its record type, and that no entry appears twice | Changes nothing, except when the target refuses an enter |

`XBUFFER_FORCE_FULL_CHECK=1` (the default without `NDEBUG` and under sanitizers) makes `admit` the full check.
What `full` accepts leaves a buffer that `XBuffer<T>::load` accepts. Neither proves that a value is right.

The full check keeps its working memory in the cursor, at most 14 times the largest message;
`cursor.release_scratch()` frees it.
