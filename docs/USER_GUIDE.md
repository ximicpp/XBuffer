# XBuffer User Guide (2.5.0, wire format 3.0)

How to define types, change them in place, send and receive them, and the rules to follow. New here?
Start with [GETTING_STARTED.md](GETTING_STARTED.md). Running it between servers and clients is in
[DEPLOYMENT.md](DEPLOYMENT.md), the bytes in [WIRE_FORMAT.md](WIRE_FORMAT.md).

## 1. Basic model

- An `XBuffer<T>` owns one contiguous arena whose root object is a `T`. The root and every string, array,
  set and map it holds live in that arena and refer to each other by relative offsets, so the bytes work at
  any address.
- The arena bytes are the message. Sending copies them out once, receiving checks them and copies them in
  once; there is no encoding or decoding, and either copy can be avoided (sections 4.6 and 4.7).
- A received buffer is an ordinary buffer: read it, change it, send it again.

### 1.1 Choose by what you want to do

`limit` is `maximum_capacity(bytes)`. Everything not in this table is tuning or a special case.

| I want to | Write | Section |
| --- | --- | --- |
| **Change** a few fields, add an element | `b.root().units()[0].hp() -= 3`; check `b.ok()` after the batch | 3 |
| Loop over much data, or call code that takes `T&` | `b.edit([&](World& w) { ... })`; `false` means something inside failed | 3 |
| Several changes, all of them or none | `b.transact([&](auto w) { ...; return true; })` (experimental) | 3.7 |
| Read | `b.read([](const World& w) { return ...; })`; from several threads, through a `const XBuffer<World>&` | 3.6 |
| **Send** the whole object | `b.save_verified_into(out)` | 4 |
| Send data that came from a client, or state with nested containers | `b.save_compact_into(out)`; for an archive add `XCompactOptions{.slack_div = 0}`, the smallest wire | 4 |
| Send again to a peer that has the last version | `b.save_delta_into(out, baseline)`, one `XDeltaBaseline` per stream | 4.3 |
| Send at once from the buffer's own memory | `b.borrow_wire(scratch)`; do not change `b` until the send is over | 4.6 |
| **Receive** a request from a client, read only | `XReceiver<XLink::from_client> up(limit);` `up.view<Order>(wire)`; the client sends with `save_verified_into(out, XSaveOptions{XWireEmission::dense})` | 4 |
| Receive an object you keep and change | `rx.reload(held, wire)`, into the same `held` each time | 4 |
| Receive changes | `rx.apply_delta(held, delta, cursor)`; when it fails, ask for the whole object | 4.3 |
| Learn which elements a delta changed | `changes.read(held, delta, cursor)`, then `changes.each(v.units, f)` (experimental) | 4.3 |
| Let the socket write into the buffer | `rx.prepare(held, size)`, `recv`, `rx.commit(held, size)` | 4.7 |
| Load one file | `XBuffer<World>::load(bytes, limit)` | 4 |

`rx` is `XReceiver<XLink::from_server>` in a client and `XReceiver<XLink::server_peer>` between servers.

## 2. Defining types

```cpp
#include "xbuffer.hpp"
using namespace xbuffer;

struct Profile {
    std::int32_t           id{0};
    XString                name;     // up to 10 bytes inside the 12-byte head
    XString                bio;      // longer strings take one arena block
    XVector<std::int32_t>  scores;
    XSet<std::int32_t>     tags;
    XMap<XString, std::int32_t> stats;
};
XBUFFER_RECORD(Profile, id, name, bio, scores, tags, stats)   // the field list, at global scope
XBUFFER_REGISTER_SCHEMA_NAME(Profile, "example.Profile")      // a unique, stable name for each root type
```

Members may be scalars, enums, the containers `XString`, `XVector`, `XSet`, `XMap`, `XOptional`
(section 2.4), `XVariant` (section 2.5), records that follow the same rules, and fixed-size arrays of any
of these. Raw pointers, references, `union`, virtual functions and `std::string` / `std::vector` do not
compile.

### 2.1 Field lists: `XBUFFER_RECORD`

```cpp
struct Troop { std::int32_t type{}; std::int32_t count{}; };
struct March { std::int64_t id{}; std::int32_t eta{}; XVector<Troop> troops; };
XBUFFER_RECORD(Troop, type, count)              // global scope; contained records first
XBUFFER_RECORD(March, id, eta, troops)
```

- List every data member in declaration order. A missing, repeated or misordered member does not compile.
  C++26 builds check the list against reflection and may omit it; both builds write the same bytes.
- Records are aggregates: no constructors, private members or virtual functions.
  `XBUFFER_RECORD_DERIVED(Player, (Entity), level, items)` lists bases, for local buffers only: a type that
  is sent has none.
- The list also declares the record *ordinary*: no destructor, copy or move operation of its own. That lets
  `XVector` move such elements with one `memmove`. A C++26 record without a list is declared with
  `XBUFFER_ORDINARY_RECORDS(A, B)` instead (never both). A wrong promise is undefined behavior; list a record
  with a destructor or copy operation of its own as `XBUFFER_RECORD_DERIVED(T, (), members...)`.
- Each listed field gets an accessor of the same name on the record's proxy (section 3.5).
- `tools/describe_dump` prints the lines for every record reachable from a root type.

### 2.2 Portable scalars

| Use | Do not use |
| --- | --- |
| `std::int8_t` … `std::int64_t`, `std::uint8_t` … `std::uint64_t` | `long`, `std::size_t`, `std::ptrdiff_t`, `std::time_t`: their width or type differs between platforms. They compile where they happen to be a fixed-width type (Linux) and fail elsewhere |
| `float`, `double`, `bool`, `std::byte` | `long double`, `wchar_t`, `char8_t`, `char16_t`, `char32_t` (compile error) |
| `std::int8_t`, `std::uint8_t` or `XString` as set and map keys | Keys ordered by plain `char`: its sign differs between platforms (compile error) |
| `enum class E`, `enum E : std::uint32_t` | An `enum` without an underlying type (compile error) |

### 2.3 The same bytes everywhere

Peers built from the same schema source exchange every wire type byte for byte on every supported platform,
whichever compiler each side uses and whether it builds with field lists or reflection. A type that could
break this does not compile: a record that is sent has no bases, no bit-fields, alignment at most 8 and the
natural layout (no `#pragma pack`, `[[no_unique_address]]`, or `alignas` on a member). At run time every
wire carries the root type's fingerprint (name and layout), and a mismatch is refused with
`XErrc::schema_mismatch` before anything is read. Big-endian hosts convert at the boundary through an
[opt-in extension](../contrib/portable/README.md).

### 2.4 Optional fields: `XOptional<T>`

```cpp
struct Unit {
    std::int32_t            id{};
    XOptional<std::int32_t> hp;     // 8 bytes: the state, 3 zero bytes, the value
    XOptional<XString>      nick;
};
u.hp = 100;                         // present
u.nick.emplace() = "a nickname longer than ten bytes";
if (u.hp) total += *u.hp;
u.nick.reset();                     // absent; frees the string's block. Also: = std::nullopt
```

- `T` may be any wire type except built-in arrays (use `std::array`). An absent optional takes the same
  space and holds a `T{}`.
- Make a value present with `emplace()`, `emplace(v)` or `opt = v`. `*opt` on an absent optional reads the
  `T{}`, and writing through it does not make it present. `value()` of an absent one fails with
  `out_of_range`; `value_or(x)` needs a trivially copyable `T` (or `XString`).
- The proxy has `has_value()`, `value()`, `emplace()`, `set(v)`, `= v`, `reset()` and `= std::nullopt`.
- An optional without containers can be taken from `XSpare` bytes: zero bytes are an absent one.

### 2.5 One-of values: `XVariant<Ts...>`

```cpp
struct Event {
    std::uint64_t              seq{};
    XVariant<Damage, Heal>     what;       // storage of the largest alternative, then the index
};
e.what = Heal{25};
e.what.emplace<Damage>(40, 7);
if (auto* d = e.what.get_if<Damage>()) total += d->amount;
e.what.visit([&](auto& v) { /* the alternative held */ });
e.what.reset();                            // empty
```

- An alternative is a type every byte pattern of which is valid and that owns no block: scalars, enums,
  arrays and records of those. `bool` and containers do not compile; use a `std::uint8_t` flag, or a
  record of `XOptional` fields for values with containers. At most 255 alternatives, all distinct.
- No receive check looks at it. An index from a later version reads as `unknown()`: `holds`, `get_if` and
  `visit` miss, and a relay passes the bytes on. Give code that switches on the alternatives a branch for it.
- `XVariantSpare<N>` in the list reserves storage for alternatives that a later version appends
  ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md)).

## 3. Building and modifying

```cpp
auto buf = XBuffer<Profile>::create(4096, maximum_capacity(32u << 20));   // start size, hard limit
auto p = buf.root();                    // outside a scope: a proxy
p.id() = 7;
p.name() = "Alice";
p.scores().push_back(90);
p.stats().insert_or_assign("hp", 100);

if (!buf.edit([](Profile& r) {          // inside a scope: plain references, as fast as a plain struct
        for (std::int32_t& s : r.scores) s += 1;
        r.scores.resize(100000);        // grows as it needs; r stays valid until the scope ends
    })) {
    log(buf.error_message());           // the first failure, of the proxy writes above too; nothing throws
    buf.clear_error();                  // buf goes on without the change that failed (section 6)
}
```

**One rule for references.** Where the code stands decides, not the size of the buffer:

- **Inside `edit(f)` or `read(f)`, use the plain references `f` gets.** The payload does not move while the
  scope runs. Only the containers' own rules apply, as for `std::vector` (section 3.2). Keep nothing past
  the scope.
- **Outside a scope, use the proxies `root()` gives.** They follow the buffer when it moves (section 3.5).

**Growth is automatic in both places.** Nothing has to be sized in advance. An operation fails when the
content would pass `maximum_capacity` (`capacity_exceeded`) or the system has no memory
(`out_of_storage`); it then has no effect and the buffer records the first failure, so one look at `ok()`
after a batch is enough.

**What you cannot do.** Change the schema of existing data (section 7). Use one buffer from two threads at
a time (section 3.6). Share a block between two containers, or build cycles: ownership is a tree, so store
indices or ids to express a graph. Do not move-assign a container into one inside its own subtree
(undefined behavior in release builds).

### 3.1 Container operations

The containers have the names of the standard ones. On plain references:

```cpp
const bool ok = buf.edit([&](World& w) {
    w.scores = std::vector<int>{3, 1, 2};                           // any range, nested ranges too
    w.lines.append_range(names);                                    // std::vector<std::string> into XVector<XString>
    w.scores.erase(w.scores.begin(), w.scores.begin() + 2);
    erase_if(w.units, [](const Unit& u) { return u.hp <= 0; });     // returns the count
    w.units.stable_erase_if([](const Unit& u) { return u.dead; });  // one pass, for bulk erasure
    w.ids = {7, 7, 3};                                              // XSet, XMap: any order, first of equal keys stays
    w.stats.at("hp") += 1;                                          // out_of_range when the key is missing
    w.units.sort({}, &Unit::hp);                                    // stable; allocates nothing in the buffer
    w.units.swap(0, 3);                                             // also reverse(), rotate(n)
    xbuffer::swap(w.units[0].items, w.units[1].items);              // two strings, containers or records
});
```

- `XSet` and `XMap` are sorted flat arrays with the rules of `std::flat_set` and `std::flat_map`, not of
  `std::set` and `std::map`: lookups are O(log n), an insert or erase moves the elements after it. Give a
  large input to `=`, or to `assign_sorted(range)` when it is already sorted and unique. For a large map
  that changes often there is `XHashMap` (section 3.8).
- `reserve(n)` on an `XVector` or `XString` whose final size is known saves the doublings.
- A lookup by an integer key compares the number as it is; use the key's own type.
- `sort`, `swap` and `stable_erase_if` need elements declared with `XBUFFER_RECORD` or `XBUFFER_ORDINARY_RECORDS`
  (section 2.1).

**Strings and containers stay in their buffer.** `XString`, `XVector`, `XSet`, `XMap`, `XHashMap` and every
record with one of them have no copy or move constructor: a local variable or an element of a
`std::vector` has no buffer around it to hold the content.

| Does not compile | Write |
| --- | --- |
| `Unit u = w.units[0];`, `for (auto u : w.units)` | `const Unit& u = w.units[0];`, `for (auto& u : w.units)` |
| `int cost(Unit u)` | `int cost(const Unit& u)` |
| `Unit make() { ... }` | `void fill(Unit& u)`, called as `fill(w.units.emplace_back())` |
| `XString s = u.name;` | `std::string s = u.name;`, or a `std::string_view` inside the scope |
| `std::vector<Unit>` to keep some for later | Their ids, a struct of your own, or another buffer |
| `std::sort`, `std::swap`, `std::reverse`, `std::rotate` | The members of `XVector` above, `xbuffer::swap(a, b)` |

Assignment and `push_back(record)` copy deeply, also from another buffer. A local record compiles, but the
first long string or element put into it fails with `invalid_state`: add the element first
(`auto& x = v.emplace_back()`) and fill it there.

### 3.2 When references and iterators are invalidated

An operation affects only its own container; elements and strings of other containers never move inside a
scope.

| Operation | References, pointers, iterators to this container's elements |
| --- | --- |
| `push_back`, `emplace_back`, `reserve`, growing `resize` | All, when the capacity grows |
| `insert`, a new key in `XSet` or `XMap` | From the position on; all, when the capacity grows |
| `erase`, `pop_back`, `stable_erase_if`, shrinking `resize` | From the first erased element on |
| `clear`, `assign`, `= range`, `XString` assignment | All |
| `sort`, `swap`, `reverse`, `rotate` | None as positions; they name the element that is there now |
| Changing element values | None |
| `a = std::move(b)` in one buffer | Those into the old `a`; `b`'s elements now belong to `a` |

What changes the whole buffer ends every plain reference into it. Proxies survive a move and a
`relayout()`; after the content is replaced they are stale, so take `root()` again.

| Operation | Plain references | Proxies |
| --- | --- | --- |
| A proxy write that needs more room, the end of an `edit()` that grew, `grow()`, now and then a save | Invalid when the buffer moved | Valid |
| `relayout()` | Invalid | Valid |
| A delta that is not a key delta | Invalid | Valid |
| `reload`, `prepare`, `reset()`, `clone_into` with this buffer as the destination, a key delta | Invalid | Stale |
| Moving or swapping the `XBuffer` object | Valid; they belong to the other object | Valid |

### 3.3 Checking references in tests

Build your tests with `-fsanitize=address` (MSVC `/fsanitize=address`): a reference to an element whose
vector has grown, into an erased element, or to the characters of a string that got longer is reported at
the line that uses it, as `use-after-poison`. Nothing has to be switched on. Growth that happens in place
and references kept past the scope are not reported.

### 3.4 Storage: VM, pinned slot, movable slot

You can write correct code without this section. It has the cases with other rules.

- **An address that must never change**: create or load the buffer with
  `maximum_capacity(n).with_storage(XStorage::Pinned)`. `plain_root()` gives a plain reference outside a
  scope; use it on such a buffer only. The library never lays a pinned buffer out again by itself, so when an
  operation finds no room, call `relayout()`, take the references again and retry.
- **`borrowed` from a scope that grew very far.** One scope can take a buffer to about 1 GiB (32 MiB on iOS,
  16 MiB on 32-bit hosts), less when many scopes grow at once. Past that the operation has no effect and the
  buffer records `borrowed`; after `clear_error()` the same scope works when it is run again.
  `edit(f, expected_growth)` makes the room before the scope opens.
- **Growth policies.** `maximum_capacity(n).with_growth(XGrowPolicy::Explicit)` never grows the payload by
  itself; `XGrowPolicy::Automatic` reserves the whole limit at once, so the address is fixed;
  `relocating(maximum)` starts in a small reservation and moves to larger ones.
- **Do not copy the image yourself** inside a scope: use `save*` or `clone()`.

| Storage | Chosen when | Address |
| --- | --- | --- |
| Movable slot | The default: the smallest slot that holds the content, whatever the limit | Changes when it outgrows the slot; above `SLOT_MAX` (256 KiB − 64 B) it moves to VM and stays there |
| Pinned slot | `Automatic` or `Explicit` growth with a limit of at most `SLOT_MAX` | Fixed |
| VM | `XStorage::Pinned`, an `XBufferPool`, `Automatic` growth with a limit above `SLOT_MAX`, or an initial size above it | Fixed |

A limit costs no memory. The content never moves while a scope runs. Freed blocks are reused but not joined;
when longer storage is needed and at least half of the used bytes are free, or when a proxy write would pass
the maximum, the library lays the content out again (`relayout()`, section 4.4). So an object of steady size
stays at about two to three times its content however long it is edited.

`set_maximum_capacity(bytes)` changes the limit (experimental). It is refused inside a scope, below the
current size and for a pooled buffer.

### 3.5 Proxies, field accessors, pinned scopes

```cpp
auto v = world.root();                     // XRef<View>
auto u = v.units().emplace_back();         // XRef<Unit>; the buffer may move, u stays valid
u.id() = 7;
u.hp() -= 3;
u.items().push_back(42);
std::int32_t hp = u.hp();                  // a read converts to a value
for (auto x : v.units()) total += x.hp();
for (auto [key, value] : v.stats()) value += 1;   // XMap: key read-only
v.units()[0] = v.units()[1];               // copies the record with its strings and containers
std::vector<int> copy = v.scores().copy();
u.rebind(v.units()[1]);                    // now u names units()[1]; nothing is written
if (!world.ok()) { /* world.error(), world.error_message() */ }
```

- **A proxy** (`XRef<T>`) remembers the buffer and a path to the object, and stays valid when the buffer
  moves. After the content is replaced it is stale: reads give empty values, writes return false and record
  `stale`.
- **`=` writes data; `rebind()` changes what the proxy names.** On a named proxy of a record or container,
  `u = other` still means `rebind`, with a compiler warning; 3.0 removes it.
- **Field accessors** come from `XBUFFER_RECORD`. A field named like a function of the proxy (`get`, `set`,
  `rebind`, `field`, `member`, `valid`, `error`), or of a record without a list, is reached with
  `u.field<&Unit::hp>()`.
- **Containers through proxies** have the operations of section 3.1. A function returns false, or 0 where it
  counts, when nothing was done.
- **A proxy that names nothing** (an index past the end, `find` of a missing key, an absent optional's value)
  reads as empty; a write through it does nothing and records `out_of_range`.
- **Failures do not throw.** An operation that cannot be done has no effect and records the first error.
  Later allocating operations then fail at once, and the buffer refuses to send until `clear_error()`.
- **A scope**, `edit(f)` or `read(f)`, is the way for hot loops and for existing code that takes `T&`. Take
  the references inside it. `read(f)` returns `f`'s value, but no pointer, reference, `string_view` or
  `span`. A library exception that leaves `f` is recorded like a failed operation; any other passes through
  `edit()`, and what `f` wrote before it stays.

### 3.6 Threads: one thread per buffer

One buffer, with its proxies, delta baselines and scopes, is used by one thread at a time, reads included:
the library does not lock, and reading updates the buffer's bookkeeping. Another thread may take it over
when the hand-over synchronizes. Different buffers can be used on different threads; an `XBufferPool` and an
`XReceiver` can be shared.

**Several threads that read the same state**, while none changes it:

- through a const buffer: `read(f)`, `plain_root()` and `has_root()` of a `const XBuffer<T>&` write nothing
  (`std::as_const(cfg).read(f)` when `cfg` is not const);
- or through the saved bytes: save once with `XSaveOptions{XWireEmission::dense}` and give every thread an
  `XReceiver::view<T>(wire)`.

To send one state to many connections, save it once and share the bytes.

**Checking the rule in test builds.** `XBUFFER_USE_CHECK=1`, set in every unit, stops the program with a
message when two threads overlap on one buffer, and when a borrowed wire's buffer changes (section 4.6). It
does not see everything; run ThreadSanitizer too. It costs time and changes the buffer's layout, so release
builds leave it off.

### 3.7 Several changes as one: `transact()` (experimental)

`transact(f)` keeps every write `f` makes through proxies, or none of them
([`examples/transact.cpp`](../examples/transact.cpp)):

```cpp
XStatus st = player.transact([&](XRef<Player> p) {
    if (p.gold().get() < price) return false;      // false rolls back
    p.gold() -= price;
    auto item = p.bag().emplace_back();            // may grow the buffer, or fail at the maximum
    item.id() = id;
    return true;                                   // f may also return void
});
if (!st) { /* st.code(): aborted, capacity_exceeded, ...; the player is as it was */ }
```

- Any failure inside, a `false` from `f`, or an exception (rethrown) restores the image byte for byte.
- Write through proxies only: a plain reference writes without saving. `edit()`, `relayout()`, deltas, a
  nested `transact()` on the same buffer and calls that change the storage are refused with `invalid_state`.
  Replacing the content or moving the buffer inside `f` ends the transaction and keeps the writes.
- It is refused before `f` runs when the buffer has a recorded failure, a scope is open, or the buffer
  follows deltas.
- Do nothing in `f` that cannot be undone, such as sending. Two buffers are two transactions.
- It costs 1.2x to 1.5x the same change made with `edit()` and `touch()`.

When it returns `capacity_exceeded`, the program decides: refuse the change, put the content elsewhere, or
raise the limit with `set_maximum_capacity()` and run it again.

### 3.8 Large maps that change often: `XHashMap` (experimental)

`XHashMap<K, V>` (`xbuffer_hash_map.hpp`, which `xbuffer.hpp` does not include) adds an index: an insert or
erase costs the same at any size, and a delta carries only the entries that changed. Use it for about a
thousand entries or more that come and go; use `XMap` for key order, ranges, small maps and maps that are
only read. With 10,000 entries a batch of changes is 6 times as fast as with `XMap` for full states and 12
times for deltas.

- Keys are integers, enums and `XString`. The interface is that of `std::unordered_map` without buckets.
  Its proxy has `entry(i)` with `key()` and `value()` instead of iterators.
- Entries are in the order of insertion, but an erase moves the last entry into the hole; `erase(it)`
  returns the same position. An insert that grows the map invalidates every reference; an erase, those to
  the erased and the last entry.
- An `XVector` of records that hold an `XHashMap` has no `sort`, `swap`, `reverse`, `rotate` or `erase_if`.
- The hash function is fixed, so an untrusted client that chooses the keys can make them collide: assign ids
  yourself. The receive checks do not find a wrong index: call `rebuild()` on a map from an untrusted sender
  before using it, and drop the message when it returns false.
- The index takes 5 to 11 bytes per entry; `rebuild()` also shortens it after a map has shrunk for good.

## 4. Saving and loading

```cpp
std::string wire;
buf.save_verified_into(wire);                           // reuses wire's memory
auto in = XBuffer<Profile>::load(wire, cap);            // full check, then a new buffer
in.read([](const Profile& r) { print(r.name.view()); });
```

- `save_verified` sends the buffer's image, or by itself the compact wire when free blocks and spare
  capacity make up an eighth of the image or more ([the exact rule](WIRE_FORMAT.md#3-wire)).
  `XSaveOptions{.emission = ...}` picks another form: `XWireEmission::dense`, a full copy of the image, or
  `free_runs`, the image without its long free runs. Every receiver accepts all of them.
- `save_compact` writes the content without holes and leaves the buffer as it is. Containers of 8 elements or
  more keep an eighth of spare room for a receiver that changes them; `XCompactOptions{.slack_div = 0}`
  leaves it out. Use it for:
  - **data that came from a client**, never `load` followed by `save_verified`, which passes on whatever the
    client wrote into holes ([DEPLOYMENT.md](DEPLOYMENT.md#42-forwarding-client-uplink-data-rebuild-with-save_compact));
  - **state with nested containers**, such as the levels of an order book: `save_verified` does not count
    their spare capacity when it chooses.
- **Mark every type that clients receive** with `XBUFFER_CLIENT_VISIBLE(T)` beside its declaration. By default
  a wire can carry bytes of removed elements and of earlier messages; a send of a marked type that could do
  so does not compile until the program is built with `XBUFFER_SCRUB=1` or sends with `save_compact`
  ([DEPLOYMENT.md](DEPLOYMENT.md#41-no-stale-data-in-the-wires-you-send)).

### Receiving: one `XReceiver` per link

`load` makes a new buffer each time. `XReceiver` reloads one buffer in place, and the type of the link picks
the check.

```cpp
#include "xbuffer_receiver.hpp"

XReceiver<XLink::from_server> rx(maximum_capacity(16 << 20));   // a client; between servers: XLink::server_peer
XBuffer<Profile> held;                              // empty until the first reload
XStatus st = rx.reload(held, wire);                 // trusted tier; rx.reload<XCheck::full>(...) checks all

XReceiver<XLink::from_client> up(maximum_capacity(64 << 10));   // a server, receiving from a client
if (auto v = up.view<Order>(wire)) {                // bounds tier: read-only in place, no copy
    const Order& o = v->root();
    apply_order(world, o);                          // check the values, copy what you need
}
(void)up.reload(state, wire);                       // to keep and change a client's data: full tier only
```

| Tier | Default for | What it checks | Afterwards |
| --- | --- | --- | --- |
| Trusted (`XCheck::admit`) | Server to server, server to client | The wire header (fingerprint, limit) and the image bounds | Read, change, send again |
| Bounds (`XCheck::bounds`) | `view` of client data | Also every container: inside the message, aligned, size not above capacity | Read-only |
| Full (`XCheck::full`) | Every other receive of client data; `load`, `try_load` | Also that live and free blocks exactly tile the used bytes, key order, valid values | Read, change, send again |

- **No tier checks content.** A well-formed message with changed field values is accepted: check values
  against your own rules.
- **The trusted tier** is for your own services over TLS or an internal network. Builds without `NDEBUG` and
  sanitizer builds run the full check instead (`XBUFFER_FORCE_FULL_CHECK=1` does so in a release build).
  `XBUFFER_CHECK_UPLINK=0` gives client links the trusted tier too: never on a server that faces outside
  clients.
- **`view` needs** a dense wire (always so under 4 KiB) that starts on an 8-byte boundary, and bytes that stay
  unchanged while it is used.
- **A failed `reload`** leaves the buffer empty, without a root. To keep the old content on a failure, use
  `load`, which makes a new buffer.
- A buffer without storage takes the receiver's limit at its first reload and keeps it.
- **Saved files and database rows** are read with `XBuffer<T>::try_load`, after comparing a checksum of your
  own: the full check keeps every access inside the buffer, but cannot see a changed number. Write to a
  second file, flush it, then rename it over the old one ([`examples/save_file.cpp`](../examples/save_file.cpp)).

**Reuse buffers.** A receiver keeps one buffer per connection and reloads it; a sender keeps one buffer and
one string, and calls `reset()` before each message. `reset()` does not zero the previous message: when
messages go to different clients, build with `XBUFFER_SCRUB=1` or send with `save_compact_into`. The pages
of one large message stay with the buffer until `reclaim_tail_pages()` or its end.

### 4.1 Copies in one process: `clone()` / `clone_into()`

`auto snapshot = buf.clone();` gives an independent buffer with the same content, limit and storage kind;
`buf.clone_into(scratch)` reuses `scratch`. Nothing is encoded or checked. After `clone_into(dst)` the
references into dst's old content are invalid and its proxies stale. When it fails, `dst` is left empty, as
after a failed reload.

### 4.2 Smaller savings

`reserve(n)` avoids repeated growth, but spare capacity is sent with the image. `prefetch_for_update()` on
buffers that are about to be changed, while the data for the change is still arriving, only issues cache
prefetches. Many small structures that one thread updates at a high rate belong in one buffer
([DEPLOYMENT.md](DEPLOYMENT.md#5-capacity-and-resource-limits)).

### 4.3 Delta sync: send only the changed bytes

```cpp
XDeltaBaseline base;                                   // sender: one per receiver; the first delta is a key delta
if (world.save_delta_into(d, base); !d.empty()) send(d);

XDeltaCursor cursor;                                   // receiver: one per held buffer
if (XStatus r = rx.apply_delta(held, d, cursor); !r) ask_for_key_delta();
```

- After an apply the receiver's payload is byte-identical to the sender's. The copy is read-only; changes
  back need deltas in the other direction.
- A delta that does not fit the copy's version (loss, a restart) returns `delta_base_mismatch` and changes
  nothing; the sender calls `base.reset()` and sends a key delta.
- `XDeltaChanges` (experimental) tells the receiver which elements changed.
- `stop_delta_tracking()` (experimental) ends the bookkeeping of a buffer that will send no more
  `touched_only` deltas.
- Clients that each see a part of a shared world use shared deltas: the server encodes each changed entity
  once per tick and every client that sees it gets the same bytes.

Details: [DELTA_SYNC.md](DELTA_SYNC.md), [SHARED_DELTA.md](SHARED_DELTA.md); programs:
[`delta_sync.cpp`](../examples/delta_sync.cpp), [`shared_delta.cpp`](../examples/shared_delta.cpp).

### 4.4 `relayout()`

`relayout()` rewrites the content in place without holes, as `save_compact` would. It is never needed for
correctness. Call it:

- once on an object that was built element by element and is then sent many times or kept for long;
- between ticks on a sender that is changed in place and sends deltas:
  `if (world.relayout_advised()) (void)world.relayout();`. The next delta of each stream is then about as
  large as a key delta.

Do not call it on a replica that applies deltas, or when you keep spare capacity on purpose. Plain
references become invalid, proxies stay valid. It returns `XStatus`, and is refused inside a scope and on a
buffer with a recorded failure.

### 4.5 Fixed-size messages

A record of scalars, enums and arrays, with no container and no padding, can be sent as its own bytes: no
buffer, no header, no copy on the receiving side. Little-endian hosts only.

```cpp
#include "xbuffer_fixed_message.hpp"                        // not part of xbuffer.hpp

struct Move { std::uint32_t unit; std::int32_t x, y; };
XBUFFER_RECORD(Move, unit, x, y)
XBUFFER_REGISTER_SCHEMA_NAME(Move, "game.Move")

std::size_t n = write_fixed_batch<Move>(send_buf, moves);   // 0: send_buf is too small or misaligned
if (auto v = view_fixed_batch<Move>(received))              // the size, the alignment, the type, every bool
    for (const Move& m : v.records) apply(m);
```

- A batch is `count` (u32), a type tag (u32), then the records. A single message is only the record: use it
  on a connection that carries one type. On others send batches and dispatch on
  `peek_fixed_batch_tag(bytes)` against `fixed_message_tag_v<T>`.
- With `h = schema_hash ^ root_type_id` ([WIRE_FORMAT.md](WIRE_FORMAT.md)) the tag is the low 32 bits of
  `h ^ (h >> 32)`, or 1 when those are 0. Versions of one add-only family share it.
- A failed view has its reason in `status`: `wrong_size`, `misaligned`, `wrong_tag` or `invalid_value` (a
  `bool` that is not 0 or 1). The bytes must stay unchanged while the view is used.
- List the type in the handshake like any other root type.

### 4.6 Sending without the copy: `borrow_wire()`

```cpp
std::string scratch;                              // reused for every send
{
    auto wire = unit.borrow_wire(scratch);        // XBorrowedWire: a pointer and a length
    send_all(socket, wire.data(), wire.size());
}                                                 // the borrow ends; now unit may change
```

The bytes are those `save_verified` would write. When the buffer cannot be sent as it stands (much free
space, among others), they are saved into `scratch`. `borrow_wire()` without a string returns a
`std::optional` that is empty then, for programs that gather many objects into one send
([`examples/borrowed_send.cpp`](../examples/borrowed_send.cpp)).

**While an `XBorrowedWire` exists, neither the buffer nor `scratch` may change.** Allowed are reads, the
`save_*` and `borrow_wire` calls, `clone()` and queries. Everything else ends the borrow first: `edit()`,
writes, `touch()`, `reset`, `relayout`, a reload, moving or destroying the buffer. With an asynchronous
send, keep it until the completion arrives. Breaking the rule is undefined behavior;
`XBUFFER_USE_CHECK=1` finds most cases in tests.

### 4.7 Receive in place: `XReceiver::prepare()` / `commit()`

```cpp
if (size > max_message) return drop();               // size: from your own framing
auto room = rx.prepare(player, size);                // XResult<std::span<std::byte>>
if (!room) return drop();
if (!recv_all(socket, room->data(), size)) return drop();
if (XStatus s = rx.commit(player, size); !s) log(s.error()); // the result of reload(player, wire)
```

- `prepare` drops the buffer's content and gives its own bytes to receive into; `commit` runs the checks of
  the link's tier where they lie. This saves the packet buffer and one copy
  ([`examples/inplace_receive.cpp`](../examples/inplace_receive.cpp)).
- Every write into the room must have ended before `commit()`. Between the two calls the buffer has no
  content.
- A receive that will not finish needs no clean-up: `prepare`, `reload` or `reset` the buffer again.
- When the message already lies in memory, `reload()` is the cheaper call; for client data that is only
  read, `view`.

## 5. Constraints you must follow

| Constraint | Consequence if broken |
| --- | --- |
| One buffer is used by one thread at a time (section 3.6) | Data race |
| Plain references stay inside their scope, and the buffer outlives them | Dangling access |
| A buffer with a live `XBorrowedWire` does not change (section 4.6) | The bytes being sent change or go away |
| No move-assignment between a container and one inside it | Undefined behavior |
| Untrusted input is received with a checked load or `XLink::from_client`, under a `maximum_capacity` | Out-of-bounds access; a small message can ask for much memory |
| With `XBUFFER_HARDENED=1`, saves, deltas and clones happen outside scopes (`save_compact` may be inside) | Refused with `borrowed` |
| All units of one program use the same XBuffer version and the same `XBUFFER_` switches | The program does not link (`XBUFFER_CONFIG_MISMATCH__...`, `LNK2038`); on Apple it aborts before `main` |

### 5.1 Limits

| Limit | Value |
| --- | --- |
| One payload | 2 GiB - 8 bytes; split larger data across buffers |
| `maximum_capacity` | Default 64 MiB (16 MiB on 32-bit hosts); `XBUFFER_DEFAULT_MAXIMUM_CAPACITY` changes the default |
| Elements in one container | (2 GiB - 16 bytes) / `sizeof(T)` |
| Growth of a container | Doubles; takes less when the doubled block does not fit |
| `XString` | Any bytes, no UTF-8 check; compares as unsigned bytes |
| Floating-point keys | NaN is refused (`invalid_argument`); -0.0 and +0.0 are the same key |
| Alignment | At most 8 |
| Fields of one record | 256; group more into nested records |
| Recursive types | Not supported |
| VM-backed buffers alive at once, Linux | About 32,700 (`vm.max_map_count`); buffers on slots do not count |

## 6. Error handling

- Functions that throw use `XException`, or its subclass `XBadAlloc` when there is no space; `e.code()` is
  an `XErrc`. Creating, loading, cloning and saving have a `try_` form that returns `XResult<T>` or `XStatus`
  with the same code and text. `XReceiver` and `relayout()` never throw.
- `capacity_exceeded` means the content would pass a limit; `out_of_storage`, that the memory below the limit
  was not available.
- **Check the result of every `edit()`**; the compiler warns when it is ignored. A failure stays recorded:
  until `clear_error()`, every later `edit()` returns false without running and the buffer refuses to send.
  After `clear_error()` the failed operation has had no effect, and what was done before it stays. Where half
  of a change is worse than none, use `transact()` (section 3.7).
- `error_message()` says in one sentence what cannot be done and what to do instead. Its wording can change;
  programs decide by `error()`.
- Receive functions take a `std::string`, a `std::string_view`, a contiguous range of bytes or
  `{pointer, size}`.

```cpp
if (!world.edit([&](World& w) { /* ... */ })) {
    log(world.error_message());
    world.clear_error();             // world takes changes and is sent again
}
auto in = XBuffer<Profile>::try_load(wire, cap);
if (!in) { log(to_string(in.code()), in.error().message); return; }
```

### 6.1 Builds without exceptions

The whole library works with `-fno-exceptions` (MSVC `/EHs-c-`), without RTTI.

- Receive with `XReceiver` and `try_load`, send with the `try_` forms, change data in `edit()` or through
  proxies, and check `ok()`. The code after a failed operation inside `edit()` still runs, so count
  elements in a loop instead of waiting for a size.
- What has no caller to report to (a write through `plain_root()` that finds no room, a throwing `save_*` on a
  buffer with a recorded failure) calls the handler set with `set_fatal_handler(fn)`, which must not
  return, and then aborts.

### 6.2 Values in a debugger

[contrib/debugger](../contrib/debugger/README.md) has the scripts for gdb, lldb and Visual Studio that show
strings, containers and the root of a buffer, also in a core dump.

## 7. Schema changes

A field added in bytes that the previous version reserved with `XSpare<N>` keeps the fingerprint: old and new
programs exchange data with no conversion, in both directions. Any other change is a new generation: both
ends are updated together, and the handshake refuses a peer of another generation.
[SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md) has the rules, the handshake and `XBUFFER_PIN_SCHEMA`, which makes
a compiler that would lay a type out differently fail to compile.

## 8. Core guarantees and API stability

Versions follow Semantic Versioning: incompatible wire or API changes come only in a new major version, and
every 2.x release reads the wires of every other ([RELEASING.md](RELEASING.md)). ABI compatibility between
versions is never promised.

| # | Guarantee |
| --- | --- |
| K0 | The payload has no absolute addresses: it can be copied to any address, process or machine and used there |
| K1 | Schemas are plain C++ aggregates; field lists and C++26 reflection give identical wire bytes |
| K2 | Objects are built and changed in place, variable-length changes included, and free blocks are reused |
| K3 | A save is a copy that the caller owns; `borrow_wire` gives the same bytes without the copy |
| K4 | The three receive tiers of section 4; the full tier rejects truncation, out-of-bounds, overlap, incomplete tiling, invalid values and schema mismatch, in deltas too |
| K5 | A received buffer can be changed and sent again; its free space travels with it |
| K6 | Schema fingerprints must match exactly |
| K7 | The same object representation on every verified compiler and platform |
| K8 | Clients build as C++20 with their native compilers and use the same wire as servers |
| K9 | Whole-state deltas (format 2.0) and shared deltas (XS 2.0) |
| K10 | Versions of one add-only family interoperate without conversion; other generations are refused at connect time |
| K11 | Records without containers are sent as their own bytes and read in place |

**The stable interface**: the containers, `XOptional`, `XVariant`, the `XRef` proxies and field accessors, the
record, schema-name and pin macros, `XReceiver`, `XView`, `XCheck`, `XStatus`, `XResult`, `XErrc`, the
exceptions, `maximum_capacity`, `relocating`, `XGrowPolicy`, `XSaveOptions`, `XCompactOptions`,
`XBorrowedWire`, `XDeltaBaseline`, `XDeltaCursor`, `apply_sync`, `XSpare`, `XBUFFER_SCHEMA_FAMILY`, the
handshake functions, the fixed-size messages, the version macros, and `XBuffer<T>` with these members:

| Group | Members |
| --- | --- |
| Create | `create`, `try_create`, default construction, move, `swap` |
| Limits | `maximum_capacity`, `growth_policy`, `set_growth_policy`, `grow`, `shrink_to_fit`, `get_size`, `address_stable`, `prefetch_for_update` |
| Access | `root`, `edit`, `read`, `plain_root`, `reset`, `has_root` |
| Errors | `ok`, `error`, `error_message`, `clear_error` |
| Send | `save_verified`, `save_verified_into`, `save_compact`, `save_compact_into`, `borrow_wire`, and their `try_` forms |
| Receive | static `load`, `try_load` |
| Deltas | `save_delta`, `save_delta_into`, their `try_` forms, `touch`, `touch_set` |
| Copies, layout | `clone`, `clone_into`, `try_clone`, `try_clone_into`, `relayout`, `relayout_advised` |

`xbuffer_version.hpp` has `XBUFFER_VERSION_MAJOR`, `_MINOR`, `_PATCH`, `_PRERELEASE`, `_STRING` and
`XBUFFER_VERSION_AT_LEAST(major, minor, patch)`.

## 9. Add-ons (experimental)

They may change or go in any 2.x release.

| Add-on | Interface |
| --- | --- |
| Viewport publisher, the sender of shared deltas | `xbuffer_shared_publisher.hpp`: [SHARED_DELTA.md](SHARED_DELTA.md) |
| Which elements a delta changed | `XDeltaChanges`: [DELTA_SYNC.md](DELTA_SYNC.md#8-which-elements-changed) |
| Transactions, `XHashMap` | Sections 3.7 and 3.8 |
| Limits and tracking | `set_maximum_capacity` (section 3.4), `stop_delta_tracking` (section 4.3) |
| C# | [CSHARP.md](CSHARP.md) |
| Storage tuning, composing, compact wires into caller storage | Below |

**Storage tuning.** Buffers with `Automatic` growth and a large limit map memory one by one; an
`XBufferPool`, given with `maximum_capacity(n).with_pool(pool)`, reuses those mappings between messages of
the same limit. `prefault()` makes the pages of the current storage resident before a latency-critical
period. `trim_slot_storage()`, `slot_storage_stats()`, `reserved_bytes()`, `accessible_bytes()` and
`reclaim_tail_pages()` report and give back memory.

**Composing a message from existing state.** The parts are read where they are, and the draft is not
changed:

```cpp
auto& msg = req.plain_root();               // req: a buffer with XStorage::Pinned
req.save_compact_into(out, {}, xassign(msg.attacker, att), xassign(msg.defender, def));
```

Each target is a member of the root object, not an element inside a container; targets do not overlap; a
source has its target's type and may live in any buffer.

**Compact wires into caller storage.** `save_compact_into(std::span<char>, options, ...)` writes into a packet
and returns the wire's length; a wire longer than the span leaves it unchanged, so compare the two.
`save_compact_at(queue, offset, options, ...)` writes behind the bytes a string already holds.

## 10. Low-level interface

`XBuffer<T>` is a typed layer over `XUntypedBuffer`, which `raw()` returns. The library's own tests and
benchmarks use it. Nothing reached that way is covered by section 8; it may change in any release.
