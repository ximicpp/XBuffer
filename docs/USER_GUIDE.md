# XBuffer User Guide (2.4.0, wire format 3.0)

This guide is for users of the library. It explains how to define types, build,
modify, save and load them, and the constraints you must follow.
If this is your first time, start with [GETTING_STARTED.md](GETTING_STARTED.md): it has one runnable
example of the recommended pattern per use case (server to client, client uplink, server to server).
Deployment requirements and untrusted input are in [DEPLOYMENT.md](DEPLOYMENT.md), format details in
[WIRE_FORMAT.md](WIRE_FORMAT.md), versions and toolchains in [ALPHA_COMPATIBILITY.md](ALPHA_COMPATIBILITY.md).

## 1. Basic model

- An `XBuffer<T>` owns one contiguous arena whose root object is a `T`. The root and every string,
  array and set it references live in that arena and point at each other with relative offsets, so
  the arena works at any address (storage: section 3.4).
- The arena bytes are the serialized form; reading and writing fields needs no encoding or decoding.
- `save_verified` copies the arena into a wire (`std::string`) owned by the caller; the sender
  can keep modifying the original buffer afterwards.
- `XBuffer<T>::load` first validates the whole wire, then copies the bytes into a new arena (a
  receiver that reuses its buffer, or that trusts the link, uses `XReceiver`, section 4). Once
  validation passes, reading is plain member access.
- So sending needs no encode or decode, but it is not zero-copy: the sender copies once when
  saving and the receiver copies once when loading (the receive entry point that reads straight
  into the final arena is that same single copy).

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
| Send at once from the buffer's own memory, when the copy shows in a profile | `b.borrow_wire(scratch)`; do not change `b` until the send is over | 4.6 |
| **Receive** a request from a client, read only | `XReceiver<XLink::from_client> up(limit);` `up.view<Order>(wire)`; the client sends with `save_verified_into(out, XSaveOptions{XWireEmission::dense})` | 4 |
| Receive an object you keep and change | `rx.reload(held, wire)`, into the same `held` each time | 4 |
| Receive changes | `rx.apply_delta(held, delta, cursor)`; when it fails, ask for the whole object | 4.3 |
| Learn which elements a delta changed | `changes.read(held, delta, cursor)`, then `changes.each(v.units, f)` (experimental) | 4.3 |
| Let the socket write into the buffer | `rx.prepare(held, size)`, `recv`, `rx.commit(held, size)` | 4.7 |
| Load one file | `XBuffer<World>::load(bytes, limit)` | 4 |

`rx` is `XReceiver<XLink::from_server>` in a client and `XReceiver<XLink::server_peer>` between
servers. Use `plain_root()` only on a buffer created with `XStorage::Pinned`.

## 2. Defining types

```cpp
#include "xbuffer.hpp"
using namespace xbuffer;

struct Profile {
    std::int32_t           id{0};
    XString                name;     // strings of <= 10 bytes are stored inline in the 12-byte header
    XString                bio;      // longer strings take one arena block
    XVector<std::int32_t>  scores;
    XSet<std::int32_t>     tags;
    XMap<XString, std::int32_t> stats;
};
XBUFFER_RECORD(Profile, id, name, bio, scores, tags, stats)   // field list (section 2.1)
XBUFFER_REGISTER_SCHEMA_NAME(Profile, "example.Profile")
```

- Plain aggregates are enough; there is no IDL. Write one `XBUFFER_RECORD` line at global scope
  for every record (section 2.1): C++20/C++23 builds (clients) learn the record's shape from it,
  and C++26 builds check it entry by entry against reflection, so the same source compiles in both
  builds with identical wire bytes, and every field gets an accessor of the same name (section 3.5).
  Code compiled only as C++26 may omit it; layout and schema identity then come from P2996 reflection.
- Members may only be scalars, enums, library containers (`XString`, `XVector`, `XSet`, `XMap`),
  optional values (`XOptional`, section 2.4), one-of values (`XVariant`, section 2.5), structs that
  recursively satisfy these rules, and fixed-size arrays of any of these (`std::array<XString, 4>`,
  `std::array<Unit, 8>`; C arrays too). Raw pointers, references, `union`, polymorphic types,
  `std::string`/`std::vector` and the like are rejected at compile time.
- Register a unique and stable name for each root type with `XBUFFER_REGISTER_SCHEMA_NAME`.

### 2.1 Field lists: `XBUFFER_RECORD`

In builds without reflection (C++20/C++23, or `XBUFFER_SCHEMA_BACKEND_DESCRIBE=1`) the library
learns a record's shape from a one-line field list. C++26 builds may omit it; if it is written,
the macro checks it against reflection entry by entry (members, order, offsets, types, bases) and
fails to compile on any mismatch, so the same source describes the same schema in both builds and
the wire bytes are identical.

```cpp
struct Troop { std::int32_t type{}; std::int32_t count{}; };
struct March { std::int64_t id{}; std::int32_t eta{}; XVector<Troop> troops; };
struct Entity { std::int64_t id{}; };
struct Player : Entity { std::int32_t level{}; XVector<std::int32_t> items; };

// Global scope, after the type definitions and before first use; contained records come first.
XBUFFER_RECORD(Troop, type, count)
XBUFFER_RECORD(March, id, eta, troops)
XBUFFER_RECORD(Entity, id)
XBUFFER_RECORD_DERIVED(Player, (Entity), level, items)   // bases in parentheses, in declaration order
```

- List **all** non-static data members in declaration order. A misspelled name does not compile;
  a missing, duplicated or misordered member is caught by a compile-time completeness proof:
  offsets strictly increasing and non-overlapping, plus the aggregate initialization count
  (`T{x1..xE}` is valid and `T{x1..xE+1}` is not). `sizeof` alone is not enough: leaving out a
  1-byte member that looks like padding does not change the size.
- Records must therefore be aggregates (no user-declared constructors, private or protected
  members, or virtual functions). Use an alias when a type name contains a comma.
- `XBUFFER_RECORD` also declares the record ordinary (section 3.1); do not write both. Without
  reflection that is a promise that the record has no user-declared destructor, copy/move constructor
  or assignment, which the library can only partly check; C++26 builds check it fully. A record that
  cannot make the promise uses `XBUFFER_RECORD_DERIVED(T, (), members...)` (field list only), and then
  middle inserts, erases and growth of an `XVector` of it move elements one by one instead of one
  `memmove`.
- Enums on the wire must have a fixed underlying type (`enum class`, or
  `enum E : std::uint8_t {...}`); otherwise compilation fails with a suggested fix (section 2.2).
- `XString`, `XVector`, `XSet`, `XMap`, `XKeyValue`, `XOptional`, `XVariant` and `std::array` come
  with library field lists.
- Unions and non-aggregate classes (`std::string`, classes with virtual functions or constructors)
  cannot have a field list. Without reflection the library treats them as opaque: not admitted
  (`is_byte_copy_safe_v` is false), and no "missing field list" error.
- `tools/describe_dump` (built with GCC 16 or P2996) prints these lines for every record reachable
  from a root type, in dependency order.
- Before release, compile the schema at least once with a C++26 compiler so reflection checks the
  field lists and the promises.
- The field list also generates by-name accessors on the record's proxy (section 3.5): `u.hp()` is
  `u.field<&Unit::hp>()`. Records described only by reflection, with no field list, have no
  accessors; use `field<&T::m>()`.

### 2.2 Portable scalars

To exchange data between Linux, Windows, Android, iOS and macOS (little-endian, 64-bit or 32-bit),
use only the types in the left column in a schema. Big-endian hosts take part through the opt-in
`XBUFFER_PORTABLE` build ([contrib/portable](../contrib/portable/README.md)): a big-endian host
converts each wire at the boundary, and its deltas through the same header
([DEPLOYMENT.md section 3.1](DEPLOYMENT.md#31-a-big-endian-host-in-the-deployment)).

| Use | Do not use | Why |
| --- | --- | --- |
| `std::int8_t` … `std::int64_t`, `std::uint8_t` … `std::uint64_t` | `long`, `unsigned long`, `std::size_t`, `std::ptrdiff_t`, `std::intptr_t`, `std::time_t` | Width or underlying type varies by platform: `long` is 32-bit on Windows; `std::size_t` is `unsigned long` on Linux and `unsigned long long` on Windows. On a platform where they happen to be `std::int64_t` or `std::uint64_t` they compile; on another platform compilation fails (for example `long` on Windows and Apple platforms, `std::size_t` on Apple platforms). The library cannot catch this on Linux, where they are the same types as the fixed-width integers |
| `float`, `double` | `long double` | 16 bytes on Linux x86-64 and MinGW, 8 bytes on MSVC and Apple platforms; rejected at compile time |
| `bool`, `std::byte` | `wchar_t`, `char16_t`, `char32_t` | `wchar_t` is 2 bytes on Windows and 4 bytes elsewhere; all of these are rejected at compile time |
| `char` for plain fields; `std::int8_t`, `std::uint8_t` or `XString` for set and map keys | Keys ordered by `char`: `XSet<char>`, `XMap<char, V>`, and arrays or record members containing `char` in a key, enums whose underlying type is `char` | `char` is signed on x86-64, Apple and Windows and unsigned on Linux and Android arm64, so the two sides order keys differently and reject each other's wire, while the schema hash is the same and the handshake cannot notice; rejected at compile time. `XString` compares as unsigned bytes on every platform and can be a key |
| Enums with an explicit underlying type: `enum class E { ... }`, `enum E : std::uint32_t { ... }` | `enum E { ... }` without an underlying type | The compiler picks the underlying type: `int` on MSVC, `unsigned int` on GCC and Clang when there are no negative values, so the schemas differ; rejected at compile time |

### 2.3 Same-version interoperability

Two peers built from the same library version and the same schema source exchange any wire type
byte for byte on every supported platform (little-endian, 64-bit: Linux x86-64 and arm64,
Windows x64, Android arm64, iOS and macOS arm64; 32-bit: Windows x86, Android armeabi-v7a, Linux
armhf), whichever compiler and flags each side uses and whether it builds with C++26 reflection or
C++20/C++23 field lists. A big-endian host built with the opt-in extension converts at the boundary
and interoperates with all of them ([contrib/portable](../contrib/portable/README.md)). A schema that could break this
does not compile; a peer whose layout still differs is rejected before its bytes are read.

Checked at compile time, on both backends:

- The platform: 64-bit or 32-bit pointers, 8-bit bytes, a one-byte `bool`, IEEE 754 `float` and
  `double`, each fixed-width scalar aligned to its size (i386 System V needs `-malign-double`,
  [BUILD_AND_PLATFORMS.md](BUILD_AND_PLATFORMS.md#32-bit-hosts)); no switch turns these checks off.
  `std::endian::native == std::endian::little`, unless the opt-in `XBUFFER_PORTABLE=1` big-endian
  extension is on.
- The scalars: the left column of section 2.2 only. `long double`, `wchar_t`, `char8_t`,
  `char16_t`, `char32_t`, pointers, references and unions are rejected; `long`, `long long` and
  `std::size_t` compile only where they are the fixed-width type of the same width.
- Keys and enums: no key ordered by plain `char`, no enum without a fixed underlying type.
- The record layout: no base classes, no bit-fields, alignment at most 8, and the natural layout:
  each member at the next offset its type's alignment allows, the size rounded up to the record's
  alignment. `#pragma pack`, MSVC `/Zp`, GCC `-fpack-struct`, `alignas` on a member,
  `[[no_unique_address]]` and unnamed bit-fields move members away from it, and compilers and
  flags disagree about them, so such a record does not compile even when both sides would agree.
  `alignas` on the record itself (up to 8) is standard and allowed. `std::array<E, 0>` (an empty
  class in libstdc++ and libc++, one element in MSVC's library) is rejected.
- These checks run for every type that reaches the wire: a root type with a schema name
  (`XBUFFER_REGISTER_SCHEMA_NAME`, which every sending and receiving call requires) and everything
  it contains.

Checked when a wire arrives: the wire header holds the root type's fingerprint (schema name and
the ABI signature: every record's size, alignment and member offsets and types, recursively).
`XBuffer<T>::load`, every `XReceiver` tier, delta apply and the schema handshake compare it with
the receiver's and reject a mismatch (`XErrc::schema_mismatch`).

Outside the guarantee: a root type without a schema name (a local buffer; it may use base classes,
and its image carries no fingerprint; recursive types, such as a record holding an `XVector` of
itself, are not supported in any buffer), and the unverified load of the low-level interface
(section 11), which reads raw bytes without the fingerprint check.

### 2.4 Optional fields: `XOptional<T>`

`std::optional` is not a wire type (its layout is the standard library's). `XOptional<T>` is a value
that is present or absent, with one layout on every platform:

```cpp
struct Stat { std::int32_t hp{}; std::int32_t mp{}; };
struct Unit {
    std::int32_t            id{};
    XOptional<std::int32_t> hp;     // 8 bytes: the state, 3 zero bytes, the value
    XOptional<XString>      nick;   // 16 bytes
    XOptional<Stat>         stat;   // 12 bytes
};
XBUFFER_RECORD(Stat, hp, mp)
XBUFFER_RECORD(Unit, id, hp, nick, stat)

Unit& u = buf.plain_root();
u.hp = 100;                        // present
u.stat.emplace().mp = 5;           // present, Stat{0, 5}
u.nick = "a nickname longer than ten bytes";
if (u.hp) total += *u.hp;
const std::int32_t hp = u.hp.value_or(0);
if (u.nick == "bob" || u.hp == std::nullopt) { /* an absent optional equals only nullopt */ }
u.nick.reset();                    // absent; the string's block is freed. Also: u.nick = std::nullopt
```

- **Layout.** `alignof(T)` state bytes, then the `T`: `sizeof` is `alignof(T) + sizeof(T)`, the
  alignment is `alignof(T)`, and there is no padding (`std::uint8_t` 2 bytes, `std::int32_t` 8,
  `std::int64_t` and `double` 16, `XString` and `XVector` 16). An absent optional takes the same bytes
  as a present one and still holds a `T`: `T{}` after `reset()`, zero bytes in a new object.
- **State.** The first byte is 1 when present. Every other value reads as absent, so no receive tier
  checks it. The value is checked as a `T` whether present or absent: a corrupted `bool` or container
  inside an absent optional is rejected like any other.
- **T** may be any wire type: scalars, enums, `std::array`, records and containers. Built-in arrays
  (use `std::array<E, N>`), references, const or volatile types and `XSpare` do not compile.
- **Writes go through `emplace()`, `emplace(v)` or assignment (`opt = v`).** `*opt` and `opt->` are
  defined when absent (they read the `T{}`, and never throw), but writing through them does not change
  the state: `u.hp.emplace() = 5`, not `*u.hp = 5`. `u.hp.value()` is `*u.hp` that fails with
  `out_of_range` when absent. `reset()` makes the value a new `T{}` (a string or
  container frees its block) and the optional absent; `emplace()` does the same and marks it present.
  `v` may be part of the old value. When a write of `v` fails, the state stays as it was; so does the
  value (inside `edit()`, a record is assigned member by member, up to the one that failed).
- **Initialization.** The state is a library enum no value converts to, so `XOptional<int>{5}` and
  brace elision into a record (`Unit{1, 100}`) do not compile. Use `{}`, assignment, or
  `XOptional<int>::of(5)`. `of` needs a trivially copyable `T`; so does `value_or`, except that an
  `XOptional<XString>` takes and returns a `std::string_view`.
- **Proxies** (section 3.5): the field's proxy (`u.hp()`, `field<&Unit::hp>()`) has `has_value()`,
  `explicit operator bool` (which means `has_value()`, not "the proxy names an object"), `value()`
  (the value's proxy; also `*p` and `p->`), `emplace()` and `emplace(v)`
  (they return the value's proxy), `set(v)`, `= v`, `reset()` and `= std::nullopt`. The value's proxy
  never changes the state: while the optional is absent it reads the `T{}`, and a write through it
  changes nothing and records `out_of_range`. A proxy that names nothing reads absent and records its
  writes as misses, as other proxies do.
- **Schema evolution.** An `XOptional` of a type without containers can be taken from `XSpare`
  bytes: zero bytes are an absent optional ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md), section 3).

### 2.5 One-of values: `XVariant<Ts...>`

`std::variant` is not a wire type either. `XVariant<Ts...>` holds one of its alternatives or nothing,
with one layout on every platform:

```cpp
struct Damage { std::int32_t amount{}; std::int32_t source{}; };
struct Heal   { std::int32_t amount{}; };
enum class Mode : std::uint8_t { idle, run };
struct Event {
    std::uint64_t                   seq{};
    XVariant<Damage, Heal, Mode>    what;   // 12 bytes: 8 of storage, the index, 3 zero bytes
    XVector<XVariant<Heal, Mode>>   log;
};
XBUFFER_RECORD(Damage, amount, source)
XBUFFER_RECORD(Heal, amount)
XBUFFER_RECORD(Event, seq, what, log)

Event& e = buf.plain_root();
e.what = Heal{25};                       // holds Heal
e.what.emplace<Damage>(40, 7);           // holds Damage{40, 7}
if (auto* d = e.what.get_if<Damage>()) total += d->amount;
e.what.visit([&](auto& v) { /* v is the alternative held */ });
e.what.reset();                          // empty
```

- **Scope.** An alternative is a type every byte pattern of which is valid and that owns no block:
  scalars and enums, `std::array`, records of those, an `XOptional` of such a type and a nested
  `XVariant`. `bool` and the containers (`XString`, `XVector`, `XSet`, `XMap`) at any depth do not
  compile ("an XVariant alternative must be a type every byte pattern of which is valid and that owns no
  block"): use `std::uint8_t` or an enum for a flag, and for values with containers a record of
  `XOptional` fields, at most one of them present. Alternatives are distinct, at most 255, and aligned
  to at most 8; built-in arrays (use `std::array<E, N>`), references, const or volatile types do not
  compile.
- **Layout.** The storage is as large as the largest alternative, the index byte follows it (0 empty,
  i + 1 the i-th alternative), and the size is rounded up to the largest alignment. Unused bytes are 0:
  `emplace` and assignment zero the storage behind a smaller alternative. `XVariantSpare<N>` in the list
  reserves N bytes of storage and takes no index, for alternatives a later version appends
  ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md), section 3).
- **No receive tier checks it.** Every byte pattern is valid, so neither the index nor the storage is
  validated, and no copy, compact, relayout or delta needs to know which alternative is held.
- **Unknown index.** An index above `alternative_count` is an alternative that a later version appended.
  It is accepted as opaque bytes: `unknown()` is true, `holds`, `get_if` and `visit` miss, and a relay
  sends the bytes on unchanged. Code that switches on the alternatives has a branch for it.
- **Members.** `index()`, `empty()`, `unknown()`, `holds<T>()`, `get_if<T>()` (null when T is not held;
  there is no throwing `get`), `emplace<T>(args...)` (holds `T{args...}`; the arguments may refer to the
  value held now), `= value` for an alternative, `reset()` (every byte 0), and `visit(f)`, which calls
  `f(alternative&)` and returns true, or returns false when empty or unknown. `index_of<T>`,
  `alternative_count` and `storage_size` are constants.
- **Initialization.** The bytes are the only member, so `XVariant<int, Mode>{7}` does not compile. Use
  `{}`, assignment or `emplace`.
- **Proxies** (section 3.5): the field's proxy has `index()`, `empty()`, `holds<T>()`, `get<T>()` (the
  alternative's proxy; it checks on each access that T is held and names nothing while it is not),
  `emplace<T>(args...)` (returns the alternative's proxy), `reset()` and `= proxy` (copies the whole
  variant).
- **Schema evolution.** Alternatives can be appended in a later version of a family, and an `XVariant`
  can be taken from `XSpare` bytes (zero bytes are empty); a pinned snapshot of a released version
  lists its alternatives and reserves ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md), sections 3 and 7).

## 3. Building and modifying

The recommended pattern (also used by [HOW_IT_WORKS.md](HOW_IT_WORKS.md) and `examples/helloworld.cpp`):

```cpp
auto cap = maximum_capacity(32u << 20);   // hard limit
auto buf = XBuffer<Profile>::create(4096, cap);
auto p = buf.root();                    // outside a scope: a proxy (XRef<Profile>)
p.id() = 7;
p.name() = "Alice";
p.bio() = "a much longer biography text";
p.scores().push_back(90);
p.tags().insert(3);
p.stats().insert_or_assign("hp", 100);

if (!buf.edit([](Profile& r) {          // inside a scope: plain references, as fast as a plain struct
        for (std::int32_t& s : r.scores) s += 1;
        r.scores.resize(100000);        // grows as it needs; r stays valid until the scope ends
    })) {
    log(buf.error_message());           // the first failure, of the proxy writes above too; nothing throws
    buf.clear_error();                  // buf goes on without the change that failed (section 6)
}
```

**One rule for references.** Where the code stands decides, not the size of the buffer or where it is
stored:

- **Inside `edit(f)` or `read(f)`, use the plain references `f` gets.** No byte of the payload moves
  while the scope runs, so they, and pointers and iterators taken from them, stay valid until it
  ends. Only the containers' own rules apply, the same as for `std::vector` (section 3.2): growing a
  vector invalidates the references to its elements. Do not keep any of them past the scope.
- **Outside a scope, use the proxies `root()` gives.** They work at any time and follow the buffer
  when it moves (section 3.5).

**Growth is automatic in both places.** Nothing has to be sized in advance: not the buffer, not the
room a scope will need, not the bytes of a string. An operation fails when the content would pass
`maximum_capacity` (`capacity_exceeded`) or the system has no memory (`out_of_storage`). It then has
no effect, and the buffer records the first failure, so one look at `ok()` after a batch is enough.
The few cases with other rules, such as an address that must never change, are listed in section 3.4.

### Growing strings and nested records

For a `World` with an `XVector<Unit> units` and an `XString name` on each unit, write the values:

```cpp
auto world = XBuffer<World>::create();
auto units = world.root().units();
for (std::string_view name : names) {
    auto unit = units.emplace_back();
    if (!world.ok() || !unit.name().assign(name)) break;
}
if (!world.ok()) { /* inspect world.error() before publishing */ }
```

Earlier writes survive a later failure. Use `world.transact(...)` (section 3.7) when the whole batch
must succeed or roll back. When the item count is known, `units.reserve(count)` saves element moves;
it is a matter of speed only.

Containers double, and take less near `maximum_capacity`. When a proxy write still does not fit, the
library lays the content out once more, without free blocks and spare capacity (section 3.4). The write
fails with `capacity_exceeded` only when the content itself does not fit. A scope, a delta replica and a
buffer created with `XStorage::Pinned` do without that step: there, blocks freed by growth can stay
unused.

What growth costs in instructions and bytes is measured in `bench/varlen` of the repository
(`README.md`, `VM_GROWTH.md` and `LIMIT.md`).

### Limits and container rules

- One payload is at most 2 GiB - 8 bytes; split larger data across several buffers. All limits are in
  section 5.1.
- `get_size()` is the logical length, which growth extends in steps ahead of the content; it is not
  the size of the message.
- Container headers must live inside their arena. Pass native values such as `std::string_view`
  or `std::string` to insert functions; do not build arena-bound `XString` temporaries on the stack.
- Growth, insertion and erasure move elements under the same rules as `std::vector`; `XSet` and
  `XMap` are sorted flat arrays with the same rules as `std::flat_set` and `std::flat_map`,
  **not like `std::set` and `std::map`**. Per-operation rules are in section 3.2.
- List record types used as `XVector` elements with `XBUFFER_RECORD` (section 3.1); otherwise middle
  insert/erase and growth move elements one by one.
- What you can and cannot change (schema, writers, ownership) is in section 3.3.
- `XBuffer<T>` is the one buffer class: `create`, `root()`, `edit` / `read`, `plain_root()`,
  `save_verified()`, `save_compact()`, `load()` (the validating path), deltas, `clone()` and
  `relayout()`. Its complete member list is the stable scope of section 8.

### 3.1 Erase and insert performance

Erasing or inserting in the middle of an `XVector` shifts all following elements, so erasing one by
one in a loop is O(n·k). For bulk erasure use `stable_erase_if`: one pass, original order kept, each
kept element moved at most once.

```cpp
struct Troop { std::int32_t type{}; std::int32_t count{}; };
struct March { std::int64_t id{}; std::int32_t eta{}; XVector<Troop> troops; };
XBUFFER_RECORD(Troop, type, count)
XBUFFER_RECORD(March, id, eta, troops)

marches.stable_erase_if([](const March& m) { return m.eta <= 0; });   // marches: XVector<March>&, inside edit()
```

- `stable_erase_if` needs an element record that is declared ordinary, and so do `sort` and `swap` when
  the record owns strings or containers. The declaration also makes middle `erase` and `insert`, growth
  and `reserve` move the whole range with one `memmove` instead of one move per element.
- `XBUFFER_RECORD` declares it (section 2.1). A C++26 record without a field list is declared with
  `XBUFFER_ORDINARY_RECORDS(Troop, March)`, at global scope after the definitions. Using both macros on
  one record does not compile.
- The declaration is a promise about the source: only ordinary non-static members, no bases, `union`,
  bit-fields or `[[no_unique_address]]`. The macros check what the compiler can see; a wrong declaration
  is undefined behavior.
- The results and the wire bytes are the same with and without it.

### Whole ranges, and the calls known from the standard containers

On plain references the containers take whole ranges and have the usual names:

```cpp
const bool ok = buf.edit([&](World& w) {
    w.scores = std::vector<int>{3, 1, 2};                           // any range, also {3, 1, 2}
    w.scores.insert(w.scores.begin() + 1, more.begin(), more.end());
    w.lines.append_range(names);                                    // std::vector<std::string> into XVector<XString>
    w.scores.erase(w.scores.begin(), w.scores.begin() + 2);
    erase_if(w.units, [](const Unit& u) { return u.hp <= 0; });     // found by argument lookup; returns the count
    w.ids = {7, 7, 3};                                              // XSet and XMap: any order, the first of equal keys stays
    w.stats = std::map<std::string, int>{{"hp", 1}, {"mp", 2}};
    w.stats.insert({{"xp", 3}});                                    // keys that are there keep their values
    w.stats.at("hp") += 1;                                          // out_of_range when the key is missing
    w.stats.erase(w.stats.lower_bound("m"), w.stats.end());
});
```

- `XVector`: `= range`, `assign(range)`, `insert(pos, first, last)`, `insert(pos, {…})`,
  `append_range(range)`, `erase(first, last)`, `at(i)`. `XSet` and `XMap`: `= range`,
  `insert(first, last)`, `insert({…})`, `count(key)`, `lower_bound(key)`, `erase(pos)`,
  `erase(first, last)`; `XMap` also `at(key)` and `insert({key, value})` of one entry. The elements of
  the range are converted one by one, so nested ranges work too: a `std::vector<std::vector<int>>`
  fills an `XVector<XVector<int>>`.
- Each `=`, `assign`, `append_range` and `XVector::insert` asks for one block of the final size before
  anything old is given up. The range may be the container itself or a part of it, and a failure
  leaves the container as it was. `insert` of a range into an `XSet` or `XMap` adds one value after the
  other: those before a failure stay, and into the middle of a large one it costs O(n) for each, so
  give a large input to `=`.
- A range `insert` and `erase` move the elements behind them once, whatever the number of elements.
- An insertion into an `XMap` converts a key of another arithmetic type to `K` first, as `std::map`
  does, and so do lookups by a floating-point key (`map[0.1]`, then `find(0.1)` in an `XMap<float, V>`).
  Lookups by an integer key compare the number as it is: `find(1LL << 32)` finds nothing in an
  `XMap<int, V>`, and neither does `find(-1)` in an `XMap<std::uint32_t, V>` after `map[-1]`, which
  stored 4294967295. Use the key's own type.

### Sorting and swapping elements

```cpp
const bool ok = buf.edit([](World& w) {
    w.units.sort({}, &Unit::hp);                                    // by a member
    w.units.sort([](const Unit& a, const Unit& b) { return b.name < a.name; });
    w.units.swap(0, 3);                                             // by position
    w.units.reverse();
    w.units.rotate(2);                                              // element 2 becomes the first
    xbuffer::swap(w.units[0].items, w.units[1].items);              // two strings, containers or records of one buffer
});
```

- The elements' bytes change places and what they own stays where it is, so nothing is allocated in
  the buffer. `sort` is stable, and a comparison that throws leaves the order unchanged. While it
  runs it uses up to 6 bytes of ordinary memory per element.
- An element type that owns strings or containers must be listed with `XBUFFER_RECORD` (or
  `XBUFFER_ORDINARY_RECORDS`), as for `stable_erase_if`.
- `std::sort`, `std::swap`, `std::reverse` and `std::rotate` do not compile on such elements; the next
  section says why.

### Strings and containers stay in their buffer

`XString`, `XVector`, `XSet`, `XMap` and `XHashMap` keep their content in the buffer around them. A local
variable, a by-value parameter or an element of a `std::vector` has no buffer around it, so since 2.3.0
these types, and every record with one of them, have no copy or move constructor. Code that takes one
out does not compile; before 2.3.0 it compiled, worked for strings of up to 10 bytes and empty
containers, and failed at run time for anything longer. Write instead:

| Does not compile | Write |
| --- | --- |
| `Unit u = w.units[0];` | `const Unit& u = w.units[0];`, or `w.units.push_back(w.units[0])` for a second one in the buffer |
| `for (auto u : w.units)`, `for (auto [k, v] : w.stats)` | `for (auto& u : w.units)`, `for (auto& [k, v] : w.stats)` |
| `int cost(Unit u)` | `int cost(const Unit& u)` |
| `Unit make() { Unit u; …; return u; }` | `void fill(Unit& u)`, called as `fill(w.units.emplace_back())` |
| `XString s = u.name;` | `std::string s = u.name;`, or `std::string_view s = u.name;` inside the scope |
| `std::vector<Unit>`, `std::optional<Unit>` to keep some for later | Their positions or ids, a struct of your own with `std::string` and `std::vector` members, or another buffer: `other.edit([&](World& o) { o.units.push_back(w.units[0]); })` |
| `std::sort`, `std::swap`, `std::reverse`, `std::rotate` on such records | `sort`, `swap(i, j)`, `reverse`, `rotate` of `XVector`, `xbuffer::swap(a, b)` |
| `std::shuffle`, `std::partition`, `std::nth_element` | A loop with `swap(i, j)`, or `sort` |
| `std::ranges::remove_if`, `std::ranges::unique` | `erase_if(w.units, pred)`, `std::remove_if`, `std::unique` |
| Move an element out, erase it, put it back | `rotate` or `swap(i, j)` |

- GCC and Clang quote the deleted constructor, and the comment beside it says what to write. The
  algorithms that swap (`std::swap`, `std::reverse`, `std::shuffle`, `std::partition`) report only
  "no matching function for call to 'swap'", and `std::ranges::sort` and `std::optional` that nothing
  matches. MSVC reports C2280, "attempting to reference a deleted function".
- Assignment, `push_back(record)`, references, and records of plain members only are as before.
- A record declared as a local variable still compiles, but it cannot own a block: the first string
  longer than 10 bytes or container element put into it fails with `invalid_state`.

### 3.2 When references and iterators are invalidated

The library does not track references to elements for you; as with std containers you reason per
operation. Addresses come in three levels:

| Level | What | Example |
| --- | --- | --- |
| Element | Element objects in a container, including container headers nested in elements | `p.scores[0]`, `marches[3]`, the header `marches[3].troops` itself |
| Child data | Blocks owned by an element | The characters `p.bio.view()` points at, the element array of `marches[3].troops` |
| Region | The whole payload: the root object and everything reachable from it | `buf.plain_root()` |

**Container operations only affect that container.** Allocation takes new blocks only from free
blocks or the end of the region, and freeing only records blocks in the free directory; elements and
child data of other containers never move.

| Operation | References, pointers, iterators to this container's elements | Compare |
| --- | --- | --- |
| `push_back`, `emplace_back` | All valid without growth; all invalidated on growth | Same as `std::vector` |
| `insert(pos, …)`, `append_range` | `pos` (the old end) and later invalidated; all on growth | Same as `std::vector` |
| `erase(pos)`, `erase(first, last)`, `pop_back()` | The first erased element and later invalidated | Same as `std::vector` |
| `stable_erase_if(pred)` | From the first erased position on | Same as `std::erase_if` |
| `sort`, `swap(i, j)`, `reverse`, `rotate` | All valid as positions; they name the element that is there now | Same as `std::sort`, `std::swap` |
| `reserve(n)`, `resize(n)` beyond capacity | All invalidated | Same as `std::vector` |
| `resize(n)` within capacity | Shrinking invalidates element n and later; growing keeps all valid | Same as `std::vector` |
| `clear()`, `assign(…)`, `= range` | All invalidated | Same as `std::vector`; `clear()` keeps capacity. The old elements' bytes stay in the slack by default; `XBUFFER_SCRUB=1` zeroes them (DEPLOYMENT section 4.1) |
| `XString` assignment, `clear()`, `reserve()` | Previously obtained `view()`, `data()`, `c_str()` invalidated | Same as `std::string` |
| `XSet` `insert`, `emplace`; `XMap` `try_emplace`, `emplace`, and `insert_or_assign` / `operator[]` inserting a new key | Insert position and later invalidated; all on growth | Same as `std::flat_set`, `std::flat_map`; **unlike `std::set`, `std::map`** (where inserts do not affect other elements) |
| `XMap` `insert_or_assign` on an existing key | Other elements unaffected | Same as std |
| `XSet`, `XMap` `erase(key)`, `erase(pos)`, `erase(first, last)` | The first erased element and later invalidated | Same as `std::flat_map`; unlike `std::map` |
| Reading or changing existing element values (container length unchanged) | All valid | Same as std |
| Move assignment within one buffer, `a = std::move(b)` | `b`'s elements do not move; they now belong to `a`, and `b` becomes empty; `a`'s old elements are invalidated. Across buffers it is a copy and `b` is unchanged | Same as `std::vector` move assignment |

- Write code as if every growth invalidated everything, also where an address happened to stay the same.
- `XSet`/`XMap` lookups are O(log n) and inserts and erases O(n); compare them with
  `std::flat_set`/`std::flat_map`, not the node-based `std::set`/`std::map`. For a large map that changes
  often there is `XHashMap` (section 3.8, experimental).
- To build an `XSet`/`XMap` from input that is already sorted by key with no duplicates (a
  `std::map`, a sorted `std::vector`, a range or iterator pair), call `assign_sorted(range)`: it
  replaces the content with one exact-size block and no lookups, and a contiguous range of the
  container's own element type is copied in one go. Input out of order is checked only when
  `XBUFFER_CHECK_SORTED` is 1 (the default in builds without `NDEBUG` and with `XBUFFER_HARDENED=1`),
  which throws `XErrc::invalid_argument` and leaves the container unchanged; otherwise lookups on
  the result miss.

**Buffer operations affect the whole region.** The epoch is a counter on the buffer object;
proxies (`XRef`) compare it on access. After the storage or the `XBuffer<T>` object moves, or
`relayout()`, they re-resolve; after the content is replaced (a reload, `reset()`, `clone_into` with
the buffer as the destination, a key delta, a `prepare()`) they are stale: take `root()` again
(section 3.5).

| Operation | Root and region address | References, spans, iterators into the payload | Epoch |
| --- | --- | --- | --- |
| Automatic growth triggered by container operations; explicit `grow()` within current storage | Unchanged (extends within the reservation or slot) | Invalidated only per the table above | Unchanged |
| On a movable slot (section 3.4): a proxy operation that needs more room than the slot has; the end of an `edit()` that grew past the slot; `edit(f, expected_growth)` for more than the slot has; explicit `grow()` past the slot | Changes: moves to new storage | All invalidated; proxies re-resolve | +1 |
| `save_verified`, `save_verified_into`, `save_compact` | Unchanged (only shrinks the logical length); on a movable slot a send can now and then move the content (section 3.4) | Valid, unless it moved | Unchanged; +1 when it moved |
| `XReceiver::reload`, `XReceiver::prepare` (section 4.7), `reset()` | Unchanged (mapping reused); a movable slot that cannot hold the new content switches storage (section 3.4) | All invalidated; proxies are stale (take `root()` again) | +1 |
| `XReceiver::commit` | Unchanged | The span `prepare()` gave is invalid | +1 |
| `relayout()` (section 4.4), and the one the library makes when the storage would get longer or pass the maximum (section 3.4) | Unchanged (rewritten in place); a movable slot it leaves under a quarter full is exchanged for a smaller one | All invalidated; proxies (`XRef`, nested ones too) stay valid and re-resolve | +1 (unchanged when nothing is shed or the call is refused) |
| `src.clone_into(dst)` | dst unchanged (mapping reused); a movable-slot dst that cannot hold it switches storage (section 3.4) | Everything previously in dst invalidated, dst's proxies are stale (take `root()` again); `src` unaffected | dst +1 (unchanged when a self-copy is rejected) |
| `clone()` | The result is a new buffer with the source's limit, growth policy, pool and `XStorage::Pinned`; its storage is chosen as at creation (section 3.4) | Source unaffected | New buffer starts at 0 |
| `XBuffer<T>::load`, `XReceiver::load` | The result is a new buffer | Other buffers unaffected | New buffer starts at 0 |
| `XBuffer<T>` move construction, move assignment, `swap` | Unchanged; storage moves with the object | Still valid, but now belong to the other object | Both +1 |
| Destruction | Released | All invalidated | n/a |

When handling several events from one packet, **pin once per packet**: one `edit()` scope around the
packet, with plain references inside it, instead of a proxy access per event. Do not reload the buffer
in the scope.

### 3.3 What you can and cannot change

You can: write any field; make variable-length changes, that is, add, remove and change strings,
arrays, sets and maps; reuse free blocks; keep modifying after receiving (`load`, `XReceiver`) and send
again.

Three things you cannot do; they are limits of this kind of data structure:

1. **You cannot change the schema.** Adding, removing, reordering or changing any field makes old
   wires rejected (section 7). Update the type definition on both ends together.
2. **One buffer is used by one thread at a time.** The library does not lock, and reading also
   updates the buffer's own bookkeeping, so all use of one buffer, reads included, happens on one
   thread at a time (section 3.6, which also says how several threads can read one). Several
   processes reading and writing one buffer through shared memory at the same time is not supported.
3. **Ownership is a tree.** Each block belongs to exactly one container header: two containers
   cannot share child data, objects cannot reference each other, and there are no cycles. Raw
   pointers and references are rejected at compile time (section 2); to express a graph, store
   element indices or IDs (for example a `std::uint32_t` index, or an `XMap` key). Copy assignment
   is a deep copy; move assignment within one buffer transfers ownership. **Do not move-assign a
   container into a container in its own subtree, or the other way round**: Release builds do not
   check this, and the result is undefined behavior.

### 3.4 Storage: VM, pinned slot, movable slot

**You can write correct code without this section.** Plain references inside `edit()` and `read()`,
proxies outside, and automatic growth hold for a buffer of any size on any storage. This section has
the cases with other rules, and says where a buffer lives and when its content moves.

**Cases with other rules**

- **An address that must never change**: a plain reference kept outside a scope, a pointer handed to
  other code. Create or load the buffer with `with_storage(XStorage::Pinned)`; a small limit does not
  give a fixed address, and `address_stable()` tells which buffers have one. The library never lays such
  a buffer (or its `clone()`) out again, so an operation that finds no room records
  `capacity_exceeded`: call `relayout()` yourself, take the references again and retry.
- **`plain_root()` outside a scope.** Operations on it never move the payload: they grow it up to the
  end of its storage and then throw `XBadAlloc`. The reference itself dangles after the next move, so
  use it on `Pinned` storage only.
- **`borrowed` from a scope that grew very far.** One scope can take a buffer to about 1 GiB (32 MiB on
  iOS, 16 MiB on 32-bit hosts), less when many scopes grow at the same moment
  ([DEPLOYMENT.md section 5.1](DEPLOYMENT.md#51-where-buffers-live-and-when-they-move)). Past that the
  operation has no effect and the buffer records `borrowed`; the end of the scope makes the room, so the
  same scope works when it is run again (after `clear_error()`). `edit(f, expected_growth)` avoids this:
  it makes the room before the scope opens. A root type that contains itself (a tree of nodes, for local
  use only) records `borrowed` in the same way as soon as a scope needs more than its slot.
- **Replacing the content inside a scope** (a reload, a key delta, `clone_into` with this buffer as
  the destination) works as long as the storage the scope started with holds the new content;
  otherwise the call is refused with `borrowed` and nothing changes.
- **The image inside a scope**: take it with `save*` or `clone()`, never by copying `get_size()` bytes from
  the address of the root. A buffer that grew past its slot lies in more than one piece until the scope
  ends.
- **Growth policies other than the default.** `maximum_capacity(bytes).with_growth(...)`:
  `XGrowPolicy::Explicit` never grows the payload under plain references (inside a scope the buffer
  records `out_of_storage` when the current size is used up); it is for programs that must see every
  growth. `XGrowPolicy::Automatic` takes storage of the whole limit at once, so its address is fixed
  (its content can still be laid out again, below). `relocating(maximum)` starts in a reservation of
  64 KiB to 1 MiB, by the first content (`with_reserve(bytes)` chooses it), and moves to a larger one
  when that is used up; a scope does not grow past the reservation (`borrowed`, and the same scope works
  when it is run again).
- **Host callbacks.** Do not call `grow()` from a host callback of the same buffer (`new_handler`,
  the predicate of `stable_erase_if`).

**Where a buffer lives.** The storage is chosen when the buffer is created (`create`, `load`, a
receiver's `load`):

| Storage | Chosen when | Address |
| --- | --- | --- |
| VM | With an `XBufferPool`; `with_storage(XStorage::Pinned)`; Automatic with a limit above `SLOT_MAX`; initial size above `SLOT_MAX` | Fixed for the whole lifetime |
| Pinned slot | Automatic or Explicit with a limit of at most `SLOT_MAX`: one slot of the whole limit | Fixed for the whole lifetime |
| Movable slot | Everything else, the default: the smallest slot that holds the initial size or the loaded content, whatever the limit | Changes, see below |

`SLOT_MAX` is 256 KiB − 64 B (compile time: `XBUFFER_SLOT_MAX_BYTES`, a power of two; 0 disables slots).
A limit costs no memory: a default buffer with 1 KB of content sits in a 1 or 2 KiB slot whether its
limit is 8 KiB or 64 MiB.

**When the content moves.** Never while a scope runs. Proxies follow a move; plain references, element
pointers and borrowed spans from before it are invalid.

- A movable slot moves to a larger one, or to VM above `SLOT_MAX` where its address is fixed from then on,
  when an operation outside a scope needs more room than it has (a write through a proxy, `grow()`, a
  reload, now and then a send), and at the end of an `edit()` that outgrew it. `read()`,
  `shrink_to_fit()` and `reset()` never move.
- Freed blocks are reused but not joined. When a proxy operation, the end of a scope that grew or the
  commit of a transaction that grew needs longer storage and at least half of the used bytes are free, or
  when a proxy write would pass the maximum, the library lays the content out again, as `relayout()` does
  (section 4.4), on every kind of storage. So an object of steady size stays at about two to three times
  its content however long it is edited. Spare capacity does not count as free: your own `relayout()`
  drops it. This never happens to a buffer with `XStorage::Pinned`, to a replica that applies deltas, or
  to a root without a schema name.

**Changing the limit (experimental, since 2.3.0).** `set_maximum_capacity(bytes)` makes `bytes` the
buffer's limit, and moves the content now when its storage cannot reach that limit. It is refused
(nothing changes) inside a scope, below the storage's current size, past the payload limit and for a
pooled buffer. The library never raises a sender's limit by itself: when a proxy operation or a
transaction fails with `capacity_exceeded`, the business code refuses the change, moves the content
elsewhere, or raises the limit with this call and runs the change again. A receiver on a trusted link
does raise the limit of its buffer when the sender's content outgrew it
([DEPLOYMENT.md section 5.1](DEPLOYMENT.md#51-where-buffers-live-and-when-they-move)).

### 3.5 Buffers that move: proxies, field accessors, pinned scopes

A buffer can move between any two operations outside a scope, so there are two ways to its content:
proxies, which follow it, and scopes, which hold it still.

```cpp
struct Unit { std::uint32_t id; std::int32_t hp; XString name; XVector<std::int32_t> items; };
XBUFFER_RECORD(Unit, id, hp, name, items)
struct View { std::uint64_t tick; XVector<Unit> units; };
XBUFFER_RECORD(View, tick, units)

auto world = XBuffer<View>::create();
auto v = world.root();                     // XRef<View>
auto u = v.units().emplace_back();         // XRef<Unit>; the buffer may move, u stays valid
u.id() = 7;
u.hp() -= 3;
u.name() = "unit-7";
u.items().push_back(42);
std::int32_t hp = u.hp();                  // read: converts to a value
for (auto x : v.units()) total += x.hp();  // iterators are proxies too
if (!world.ok()) { /* world.error(), world.error_message(): the first failure (section 6) */ }

const bool ok = world.edit([&](View& w) {  // pinned scope: plain references, as fast as a plain struct
    for (Unit& x : w.units) x.hp -= dmg;
    w.units.emplace_back().id = 8;         // growth is fine here too; w does not move
});                                        // false: a change failed (section 6)
```

- **Proxy (`XRef<T>`)**: returned by `root()` and `reset()`.
  It remembers the buffer's control block and a path (root offset; container + index; map + key),
  compares a version number on every access, and stays valid when the buffer moves (including when
  the `XBuffer<T>` object itself is moved), after `relayout()` and after a delta that is not a key delta;
  after the buffer is destroyed or its content is replaced (`reset`, a reload, `clone_into` with this
  buffer as the destination, a key delta) it becomes stale: reads give value-initialized results and
  writes return false.
  A write or a removal (`pop_back()`, `erase()`, `clear()`) through a stale proxy of a buffer that still
  exists also records `stale` in that buffer, which then refuses to send until `clear_error()`. Take `root()` again after the content is replaced.
  The argument of a write may lie in the same buffer (a string, a key, a record).
- **`=` writes data**, and `rebind()` makes a proxy name another object:

  ```cpp
  v.units()[0] = v.units()[1];                 // copies the record with its strings and containers
  v.units()[0].items() = other.root().items(); // a container of another buffer
  v.units()[0].pos() = Pos{1, 2};              // a whole record of plain values
  if (!u.set(v.units()[1])) { /* error() */ }  // the same with a result
  u.rebind(v.units()[1]);                      // now u names units()[1]; nothing is written
  ```

  A copy is complete or has no effect; a source that names nothing records `out_of_range`. On a named
  proxy of anything but a scalar or a string, `u = v.units()[1]` keeps its meaning of 2.x, which is
  `rebind`, and the compiler warns; 3.0 removes it. So does the implicit assignment of a struct that
  holds such a proxy.
- **Containers through proxies** take whole ranges and have `XVector`'s own operations (section 3, "Whole
  ranges" and "Sorting"):

  ```cpp
  v.scores() = std::vector<int>{3, 1, 2};      // also {3, 1, 2}, and on XSet and XMap
  v.units().sort({}, &Unit::hp);               // swap(i, j), reverse(), rotate(n), erase(first, last), append_range(r)
  erase_if(v.units(), [](const Unit& u) { return u.hp <= 0; });
  std::vector<int> copy = v.scores().copy();   // XString as std::string, map entries as std::pair
  for (auto id : v.ids()) { /* XSet: read-only */ }
  for (auto [key, value] : v.stats()) value += 1;   // XMap: key read-only
  ```

  Each write among these runs in a pin scope of its own (below). A function returns false, or 0 where it
  counts, when nothing was done; `error()` has the reason.
- **A proxy that names nothing** reads as an empty value. A write or a removal through it does nothing
  and records why: `out_of_range` for an index past the end, for `find(key)` of a missing key (also when the key is
  inserted later: like `end()`, take `find` again), for `get<A>()` while the variant does not hold
  `A` and for the value of an absent `XOptional`; `no_root` for the root of a default-constructed or
  moved-from buffer.
- **Field accessors**: `XBUFFER_RECORD` / `XBUFFER_RECORD_DERIVED` generate a member function of the
  same name for each listed field that returns the field's proxy; when the bases also have field
  lists, derived records get accessors for the base fields too. When a field name equals one of
  the proxy's own functions (`get`, `set`, `rebind`, `field`, `member`, `valid`, `error`) the proxy's function
  wins; use `field<&T::m>()` for that field. Proxies of `std::array` and C array fields have
  `size()`, subscripts and iterators (`u.slots()[1].id() = 5`); out of range gives an empty proxy. Accessors are ordinary member functions with no
  reflection or exceptions, and work on MSVC and in no-exception builds.
- **Failures do not throw or crash**: an allocating operation that cannot be done has no effect,
  returns false (or an empty proxy), and records the first error in the buffer (`error()`:
  `capacity_exceeded`, `out_of_storage`, `borrowed`, `stale`, `out_of_range`, `no_root`,
  `invalid_argument`, `host_allocation_failed`); later allocating operations fail immediately and the
  buffer refuses to send until `clear_error()`. A buffer that cannot allocate the control block its first
  proxy needs records `host_allocation_failed`: that proxy names nothing, so take `root()` again after
  `clear_error()`. To make several operations take effect together or not at all, run them in
  `transact()` (section 3.7, experimental).
- **Pinned scope** `edit(f)` / `read(f)`: f gets plain references and runs as fast as a plain
  struct. The buffer grows inside the scope and does not move while it runs; its end may move it.
  So take plain references inside the scope, not before it, and do not keep them past
  it. Containers keep their own invalidation rules (section 3.2, same as
  `std::vector`): after growth or erasure, earlier references must not be used, and reclaimed blocks
  may be reused by another container right away. The f of `edit(f)` returns nothing; the f of `read(f)`
  returns a value, but not a pointer, reference, `string_view` or `span` (both checked at compile time).
  `edit()` returns false when an operation inside failed, and also when the buffer already had a
  recorded failure (f does not run then); check it every time (section 6). An `XException` or
  `std::bad_alloc` that leaves f is recorded like a failed operation; any other exception passes through
  `edit()`, and what f wrote before it stays.
  Use a scope on hot paths and to hand data to existing code that takes `T&`.
  `edit(f, expected_growth)` is an optional hint for speed: it pays only when one scope outgrows the
  buffer's storage. Leave it out for small changes.
- **Hardened builds** (`XBUFFER_PIN_QUARANTINE=1`, part of `XBUFFER_HARDENED=1`): blocks freed in a scope
  are reused only after it ends, so invalidated references still read the old content (an
  AddressSanitizer build reports them). Save, send and clone after the scope returns (section 3.6).
- **AddressSanitizer builds** (`-fsanitize=address`, MSVC `/fsanitize=address`) report an invalidated
  reference at the line that uses it, as `use-after-poison`: a reference to an element whose vector or map
  has grown, into an element that was erased, to the characters of a string that got longer. Build your
  tests that way; there is nothing to switch on. It works inside a scope: a freed block waits, unreadable,
  until the scope ends. A scope keeps up to 64 KiB of them, and at most a quarter of the room left below
  the maximum, so an object can use that much more in these builds, and a larger freed block is not
  watched. After a save, clone or delta inside the scope the blocks freed before it are not watched any
  more. Not reported: growth that happens in place, references kept past the scope, and the move of the
  last block into new storage once the buffer uses more than 1/128 of its maximum.
- **`plain_root()`** is an unprotected plain reference that dangles when the buffer moves. Use it only
  on a buffer created or loaded with `with_storage(XStorage::Pinned)`, or not at all.

### 3.6 Threads: one thread per buffer

A buffer is used by one thread at a time. The library does not lock, and reading is not free of
side effects inside the buffer: a proxy creates the buffer's control block on first use, a
`read()` or `edit()` scope counts its borrows, and `save_delta_into` with `touched_only` updates the
touch log.

- One buffer, together with its proxies (`XRef`), delta baselines and `edit()` / `read()` scopes,
  is used by one thread at a time. Every call counts as use, reads included: `root()`,
  `plain_root()`, `read()`, `edit()`, the `save_*` calls and `save_delta_into`. The exception is
  reading through a const buffer, below.
- Another thread can take a buffer over when the hand-over synchronizes (a mutex, a queue, a thread
  join); after that the first thread no longer uses it.
- To send one state to many connections, save it once and share the bytes: `save_verified` and
  `save_verified_into` write a copy the caller owns, which any number of threads can read and send.
  A shared-delta publisher (`xsync::XSyncPublisher`) and its tables are also used from one thread.
- Reading the bytes of an `XBorrowedWire` (section 4.6) is using the buffer they belong to. The buffer
  can go to a sending thread together with its borrowed wire and come back when the send is over;
  the first thread does not use it meanwhile.
- Different buffers can be used on different threads at the same time; the process-wide structures
  behind them (slot storage, the owner lookup, the control-block pool) lock internally. One
  `XBufferPool` and one `XReceiver` can be shared by several threads, each loading into its own
  buffer.
- With `XBUFFER_HARDENED=1` or `XBUFFER_PIN_QUARANTINE=1`, save, send and clone outside pin scopes: inside
  any `edit()` or `read()` these builds refuse the save, delta and clone calls with `borrowed` (without
  exceptions the forms without `try_` call the fatal handler). The buffer is unchanged, nothing is recorded
  and an output string is left empty. `save_compact` works inside a scope too.

**Several threads that read the same state.** Two ways, both while no thread changes the buffer:

- Read it through a const buffer (since 2.3.0). `read(f)`, `plain_root()` and `has_root()` of a
  `const XBuffer<T>&` write nothing in the buffer, so any number of threads may call them on one
  buffer at the same time. As with a standard container, no thread may call anything else on that
  buffer meanwhile, and the hand-over from the thread that wrote it synchronizes.

  ```cpp
  int price(const XBuffer<Config>& cfg, int id) {
      return cfg.read([&](const Config& c) { return c.items[id].price; });
  }
  std::as_const(cfg).read(f);   // cfg is not const here: cfg.read(f) would be the other read()
  ```

  On a buffer that is not const, `cfg.read(f)` opens a pin scope, which counts in the buffer: two
  threads must not do that at once. A const `read(f)` pins nothing, so `f` must not change the buffer
  another way either (a `push_back` through a proxy could move what `f` is reading); no build but one
  with `XBUFFER_USE_CHECK=1` reports it.
- Save it once with `XSaveOptions{XWireEmission::dense}` and give every thread a view of the bytes,
  which start on an 8-byte boundary: `XReceiver::view<T>(wire)` (section 4). The bytes stay in place,
  unchanged, while any thread uses the view; a memory-mapped file works too.

**Checking the rule in debug and test builds.** Define `XBUFFER_USE_CHECK=1` in every unit of a
debug or test build. It checks this rule and the one for borrowed wires (section 4.6). While one
thread runs an `edit()` or `read()` scope, `transact()`, a proxy batch, a proxy write that
allocates, `save_delta_into`, a delta that is applied or `touch()` on a buffer, another thread that
starts one of these on it, makes a proxy (`root()`, `ref()`), saves it (`save_verified`,
`save_compact`, `borrow_wire`, `clone` and their `try_*` and `_into` forms), grows it, moves it or
destroys it stops the program: the fatal handler runs with `XErrc::borrowed` and a message that names
what the second thread did, then the process aborts. The same thread may nest these operations, and a
buffer handed to another thread between them passes. `read(f)` through a const buffer runs beside
others of its kind; while one runs, any other of these operations on another thread stops the program,
and so does one that changes the buffer on the same thread.

The check does not see everything. Proxy reads and writes that do not allocate, plain references
from `root<T>()` or `plain_root()`, and two threads that use a buffer one after the other without
synchronizing the hand-over are not reported; run ThreadSanitizer for those. The check adds a
member to every buffer, an atomic operation to each checked call and two passes over the content to
each borrowed wire, so release builds leave it off.

It is off by default in every build, `NDEBUG` or not. It changes the buffer's layout, so it is part of
the configuration check (section 5): units built with and without it do not link together.

### 3.7 Several changes as one: `transact()` (experimental)

Since 2.3.0. It may change or go in any 2.x release (section 8).

Proxies (`root()`) and `edit()` apply a change one operation at a time. If one operation fails
halfway (the storage or the maximum runs out), the operations before it stay. `transact(f)` keeps
every write `f` makes through proxies, or none of them.
[`examples/transact.cpp`](../examples/transact.cpp) runs the cases below, with and without
exceptions.

```cpp
XStatus st = player.transact([&](XRef<Player> p) {
    if (p.gold().get() < price) return false;      // false rolls back
    p.gold() -= price;
    auto item = p.bag().emplace_back();            // may grow the buffer, or fail at the maximum
    item.id() = id;
    item.note().assign(note);
    return true;                                   // or return nothing: f may return void
});
if (!st) {
    // st.code(): aborted, capacity_exceeded, out_of_storage, ...; the player is as it was
}
```

`f` runs once with the root's proxy. Before the first write to each 64-byte block of the image, the
block is saved once. That covers proxy writes and the allocator's own blocks, so a rollback puts
the image back byte for byte, holes included. A commit touches the written blocks, so a delta
stream sends them without `touch()` calls; a rollback sends nothing. The storage may grow or move
inside `f` as with any proxy write, and a relayout at the maximum works too (the rollback restores
the image from before it). A commit after the storage grew may relayout the content (section 3.4).
The storage does not grow for a `batch(f)` of your own: inside a transaction it has only what is there
when it opens, so pass `expected_growth` when it adds much. Without it the write fails with `borrowed`
and the transaction rolls back. The library's own writes of whole ranges (`= range`, `append_range`,
`insert(range)`) make that room themselves, unless the range consists of records of the same buffer.

**Results** (`XStatus`, `[[nodiscard]]`):

| Code | Meaning | The buffer |
| --- | --- | --- |
| `ok` | `f` returned (or returned true) and no operation inside failed | The writes stay |
| `aborted` | `f` returned false | As it was |
| The failing operation's code (`capacity_exceeded`, `out_of_storage`, ...) | An operation inside `f` failed; the recorded failure is cleared | As it was |
| An exception from `f` | Rethrown after the rollback | As it was |
| The recorded failure's code, `borrowed`, `no_root`, `invalid_state`, `host_allocation_failed` | Refused before `f`: a recorded failure (`clear_error()` first), a pin scope open, no root, a replica that follows deltas or a transaction already open on this buffer, no memory for the undo log | Unchanged |
| `invalid_state`, writes kept | `reset`, a reload, `clone_into`, or a move or swap of the buffer object inside `f` ended the transaction | The new content |

**Inside `f`.** Write through proxies only: a plain reference taken from a proxy writes without
saving, and a rollback would not undo it. On this buffer, these calls are refused with
`invalid_state`, and the transaction rolls back:
- `edit()`, `relayout()`, a delta (`save_delta*`) and a nested `transact()`;
- `shrink_to_fit()`, `reclaim_tail_pages()`, `set_maximum_capacity()` and `set_growth_policy()`.
  They change nothing; the storage must not shrink under the rollback.

`f` should not do anything that cannot be undone, such as sending or logging, because the
transaction can still roll back.

A transaction on another buffer inside `f` has its own log. The two are not atomic together.
Each thread keeps one undo log between transactions, released past 64 MiB.

**Which path.** Each path fits a kind of change, and one program uses all three. Costs are for
modifying an object and publishing its delta. W1 is two scalars; W2 adds a string and a push or
pop; W3 is eight appends of a 40-byte item, then eight pops. Objects are 0.25 KiB to 1 MiB, and the
ratios do not grow with the size.

| Path | When the storage runs out | At the maximum | Cost | Use for |
| --- | --- | --- | --- | --- |
| `edit(f)` + `touch()` | The buffer grows inside `f` | An operation that does not fit fails (recorded); no relayout inside `f`; earlier ones stay | Baseline | Scalar changes and bulk changes that need not be whole |
| Proxies (`root()`) | Each operation makes room (the buffer may move) | Relayout once; an operation whose content does not fit fails (recorded); earlier ones stay | W3: 1.5x to 1.6x the transaction on cloud Ir | One or two variable-length operations that need not be whole |
| `transact(f)` | As proxies | The failing operation rolls back the whole change | 1.2x to 1.5x `edit()` + `touch()` on cloud Ir (W1 to W3), 1.2x to 1.5x hot on Apple M4 | Several changes that must take effect together |

A buffer without an open transaction pays one test per write path: at most +0.8% Ir, and within
noise on Apple M4.

**Content over the maximum.** The maximum is a guard: the library never raises it by itself on the
sender. When `transact` returns `capacity_exceeded`, the object is as it was, and business code
picks an answer:
1. Refuse: the bag is full, and the player keeps what they had.
2. Overflow into another object. Two buffers are two transactions, so run the one that can fail
   first (the mailbox grows), then the other's changes that cannot fail (the player's scalars).
3. Raise this object's guard (an explicit choice) with `set_maximum_capacity(bytes)` outside `f`,
   then run the change again.

### 3.8 Large maps that change often: `XHashMap` (experimental)

Since 2.3.0. It may change or go in any 2.x release (section 8).

`XMap` keeps its entries sorted in one array, so an insert or erase moves the entries after it, and a
delta sends them. `XHashMap<K, V>` (`xbuffer_hash_map.hpp`, which `xbuffer.hpp` does not include) adds
an index: an insert or erase costs the same at any size, and a delta carries the entries that changed.

```cpp
#include "xbuffer.hpp"
#include "xbuffer_hash_map.hpp"

struct Unit { std::int32_t hp{}; XString name; };
XBUFFER_RECORD(Unit, hp, name)
struct Zone { std::uint64_t tick{}; XHashMap<std::uint32_t, Unit> units; };
XBUFFER_RECORD(Zone, tick, units)

auto zone = XBuffer<Zone>::create(4096);
zone.root().units()[7u].hp() = 100;               // through proxies, as XMap
const bool ok = zone.edit([](Zone& z) {
    z.units.at(7u).hp -= 5;
    z.units.try_emplace(8u);
    for (auto it = z.units.begin(); it != z.units.end();)
        it = it->second.hp <= 0 ? z.units.erase(it) : it + 1;
});
```

| Use | For |
| --- | --- |
| `XHashMap` | About a thousand entries or more, entries added and removed all the time, no need for an order |
| `XMap` | Key order or ranges (`lower_bound`), small maps, maps that are built once and read |

10,000 entries of a record with a string, 50 erases, 50 inserts and 100 updates per batch: changing,
sending and receiving is 6 times as fast as with `XMap` for full states and 12 times for deltas (cloud
x86-64, GCC 13; compare the ratios only), and the delta has 6 KB instead of 270 KB.

- **Keys** are integers, enums and `XString` (pass a `std::string_view`). `size`, `find`, `contains`,
  `count`, `at`, `[]`, `try_emplace`, `insert_or_assign`, `erase` (a key or an iterator), `clear`,
  `reserve` and iteration work as in `std::unordered_map`, except for what follows. There are no
  buckets and no `lower_bound`. A proxy has `entry(i)` with `key()` and `value()` instead of iterators,
  and no `get(key, fallback)`.
- **Order.** Entries are iterated in the order of insertion, but an erase moves the last entry into the
  hole. `erase(it)` returns the same position, where the entry not yet visited is now.
- **References.** An insert that does not grow the map moves nothing (`reserve(n)` before a batch);
  one that grows it invalidates every reference and iterator. An erase invalidates those to the
  erased entry and to the last one. Do not change the key of an entry through an iterator.
- **In the records of an `XVector`.** `sort`, `swap`, `reverse`, `rotate`, `erase_if` and `stable_erase_if`
  do not compile for records that hold an `XHashMap`, nor does `xbuffer::swap` of two of them. To visit
  them in an order, sort a `std::vector` of positions or pointers inside one `read()` or `edit()`; to erase
  several, use `erase(std::remove_if(v.begin(), v.end(), pred), v.end())`. `push_back`, `insert`, `erase`
  and assignment work as usual.
- **Failures** leave the map as it was, with and without exceptions. Arguments may lie in the map. Only
  an assignment of a whole map that fails may leave either content; every entry of it is found.
- **Deltas with `touched_only`.** The map marks its own inserts, assignments and erases, inside `edit()`
  too. What you write through a reference (`at(k).hp -= 5`) you mark with `touch()`, as everywhere.
- **Keys from clients.** The hash function is fixed, since it is part of the wire. Whoever chooses the
  keys can choose keys that collide, and then each lookup reads many slots, as in `std::unordered_map`
  with a known hash. Do not let untrusted clients choose the keys of a large map; assign ids yourself.
- **Content from an untrusted sender.** The full check (section 4) reads the index as plain numbers: it
  does not find a wrong index or a key that is there twice. Neither reads or writes out of bounds, but a
  wrong index hides entries. Call `rebuild()` on such a map before you use it: it makes the index again
  from the entries and returns false when a key is there twice; drop that message.
- **Size.** The index takes 5 to 11 bytes per entry. A full message of 10,000 entries is 7% larger than
  with `XMap` for records with a string (17% after zstd) and 41% for 8-byte values (50%). The index does
  not get shorter by erasing: after a map has shrunk for good, `rebuild()` makes it as short as it can
  be (its block keeps its size until the next `save_compact()` or `relayout()`).

## 4. Saving and loading

```cpp
std::string wire = buf.save_verified();

auto in = XBuffer<Profile>::load(wire, cap);            // full validation first
std::int32_t id = in.root().id();                       // a proxy read gives a value
in.read([](const Profile& r) { print(r.name.view()); });   // read plain members inside a pinned scope
```

- A wire is the buffer's image: a 40-byte header, then the payload with its free blocks. When the
  free blocks, with the spare capacity that the sender can count cheaply, are at least 512 bytes and an
  eighth of the image, the default (`XWireEmission::automatic`) sends the compact wire (`save_compact`,
  below) instead: the same contents in fewer bytes ([WIRE_FORMAT.md section 3](WIRE_FORMAT.md#3-wire) has the exact rule).
  `XSaveOptions{.emission = XWireEmission::free_runs}` always sends the image without its long runs of
  free blocks, and `XWireEmission::dense` a full copy of it. The receiver needs no setting and accepts
  every form.
- `save_compact()` (or `save_compact_into(out)`) writes a compact wire (no holes) and leaves the
  buffer unchanged. Containers (except strings) with at least 8 elements get size/8+1 elements of slack,
  so the receiver does not have to move them as soon as it modifies them. A receiver that only reads
  or archives does not need it: `XCompactOptions{.slack_div = 0}` gives the smallest wire. When only the
  slack would take the wire past the buffer's `maximum_capacity()`, it is written without slack. An
  overload builds one message from several pieces of existing state (experimental, section 9).
- **Snapshots of state with nested containers: use `save_compact_into`.** The automatic choice does not
  count the spare capacity of containers inside container elements, such as the levels of an order book
  ([DEPLOYMENT.md section 6](DEPLOYMENT.md#6-network-transport)).
- **Forwarding data that a client sent: `save_compact` too**, never `load` and then `save_verified`,
  which carries whatever bytes the client wrote into holes and slack to the next receiver
  ([DEPLOYMENT.md section 4.2](DEPLOYMENT.md#42-forwarding-client-uplink-data-rebuild-with-save_compact)).
- **A type that clients receive** is marked with `XBUFFER_CLIENT_VISIBLE(T)`, at global scope in the
  header that declares it. The default build can send bytes of record padding, of removed elements and of
  earlier content; for a marked type such a send does not compile. A server then builds every unit with
  `XBUFFER_SCRUB=1` (CMake: `-DXBUFFER_SCRUB=ON`), or sends that type with `save_compact`; a client that
  only receives it changes nothing. Keep the part of an object that clients may see as an object of its
  own ([DEPLOYMENT.md section 4.1](DEPLOYMENT.md#41-no-stale-data-in-the-wires-you-send)).
- A buffer filled to its maximum can have no room to list its free blocks. A save then writes the
  compact wire; a delta fails with `capacity_exceeded` until `relayout()` or a larger free makes room.
- `load` always runs the full check. When it fails it throws `XException` and the root is never
  published; `try_load` returns the error (section 6.1). A loaded buffer can be modified and saved
  again, and the free space that came with the image keeps being reused.

### Receiving: one `XReceiver` per link

`load` makes a new buffer each time. A receiver that keeps one buffer per connection, or that serves a
trusted link, uses `XReceiver`: it reloads in place, and the type of the link picks the check.

```cpp
#include "xbuffer_receiver.hpp"

XReceiver<XLink::from_server> rx(maximum_capacity(16 << 20));   // client receiving from the server
XBuffer<Profile> held;                              // empty until the first reload
XStatus st = rx.reload(held, wire);                 // trusted tier: check the header, copy
XStatus full = rx.reload<XCheck::full>(held, wire); // the full check on the same link
auto fresh = rx.load<Profile>(wire);                // XResult<XBuffer<Profile>>: a new buffer; use reload on hot paths
XDeltaCursor cur;                                   // which delta stream held follows
XStatus d = rx.apply_delta(held, delta, cur);

XReceiver<XLink::from_client> up(maximum_capacity(64 << 10));   // server receiving from a client
if (auto v = up.view<Order>(wire)) {                // bounds tier: read-only in place, no copy
    const Order& o = v->root();                     // const access only; writes do not compile
    apply_order(world, o);                          // copy the fields you need into the server's own state
}
(void)up.reload(state, wire);                       // to keep and modify a client's data: full tier only
```

| Tier | Default for | What it checks | What you can do after receiving |
| --- | --- | --- | --- |
| Trusted (`XCheck::admit`) | Server to server, server to client | Wire header (fingerprint, limit, root offset) and the image bounds (extent table, total length); no graph walk | Read and write in place, send again |
| Bounds (`XCheck::bounds`) | Client to server, `view` | The wire header, and one walk of the container headers from the root: every block inside the payload and aligned, size not above capacity, heap strings NUL-terminated, inline strings at most 10 bytes, bools only 0 or 1. Not block overlap, tiling, set/map key order or padding bytes | Read-only in place (`XView<T>`), no copy |
| Full (`XCheck::full`) | Client to server, `reload` and the others; `XBuffer<T>::load` and `try_load`; saved files | The wire header, the schema, the free directory and its blocks, a full graph walk from the root, and that live and free blocks exactly tile the used area | Read and write in place, send again |

- **No tier checks content**: a well-formed message with changed field values is accepted.
- **Saved files**, and rows of a database, are read with `XBuffer<T>::try_load`, not with the trusted
  tier, although your own program wrote them: a disk or a copy can damage them. The full check keeps every
  access inside the buffer; whether a number is still the one that was saved it cannot see, so keep a
  checksum beside the bytes and compare it first. Of 4,000 damaged 9 KB saves the full check alone accepted
  1,350, with a CRC-32 none. The check takes 0.7 µs for such a save and a simple CRC-32 25 µs, little beside
  reading a file. Write to a second file, flush it to the disk, then rename it over the old one.
  [`examples/save_file.cpp`](../examples/save_file.cpp) does all of it.
- **The trusted tier** assumes that the sender is your own service from the same build and that the link
  has TLS or mTLS or is on an internal network. It is not for untrusted input, and `XCheck::admit` does
  not compile on `from_client`. In builds without `NDEBUG` and under ASan and TSan it runs the full
  validation (`XBUFFER_FORCE_FULL_CHECK=1`, which a release build can set for a staged rollout).
- **`-DXBUFFER_CHECK_UPLINK=0`** gives the client link the trusted tier too. It is only for deployments
  whose clients are their own code over a protected link; do not build a server that faces outside
  clients that way.
- **`view` needs** a dense wire (always so under 4 KiB; send larger ones with
  `XSaveOptions{XWireEmission::dense}`) that starts on an 8-byte boundary, else it returns
  `XErrc::invalid_argument`, and the bytes must not change or go away until you are done with the view. On
  the bounds tier the values can be garbage (two containers that share a block, lookups that miss because
  keys are out of order), but no const access reads outside the wire. On a trusted link `view` checks only
  the header; `view<T, XCheck::bounds>` asks for the walk. Where `XBUFFER_FORCE_FULL_CHECK` is on (builds
  without `NDEBUG` by default), every `view` also runs the full check, on a copy, and refuses what that
  check refuses.
- A failed `reload` leaves `held` without a root. A buffer without storage takes the receiver's maximum
  at its first reload and keeps it.
- Set the receiver's `maximum_capacity` ([DEPLOYMENT.md](DEPLOYMENT.md) section 5). When the transport
  can write to an address you give it, it can receive straight into the held buffer (section 4.7).

### 4.1 Whole-buffer copies in one process: `clone()` / `clone_into()`

When you need an independent copy in the same process (forking state, rollback, continuing to edit
after a snapshot), there is no need to go through a wire:

```cpp
auto snapshot = buf.clone();        // a new XBuffer<Profile>: size, maximum_capacity, growth policy, pool and storage kind same as buf
buf.clone_into(scratch);            // reuses scratch's mapping and address, like a reload
```

- Copies the used area once (free blocks included) and carries typed root access and schema binding along;
  no wire is produced and nothing is validated (the source is a buffer this process is using). The
  copy is fully independent of the source; the same edits afterwards give the same bytes, and
  `save_verified` output is identical too.
- After `clone_into(dst)`, root references, element pointers, `string_view`s and spans into dst's
  old content are all invalid and dst's epoch is incremented; proxies of dst taken before are stale
  (take `root()` again). dst's address, `maximum_capacity` and growth policy are unchanged, and its size becomes
  the source's (not above dst's limit).
- Failures: `clone_into(dst)` with dst as its own source throws `XException` and changes nothing;
  a source whose used area exceeds dst's `maximum_capacity` throws `XBadAlloc`; any failure other
  than self-copy leaves dst as an empty arena without a root, as when a reload fails, after which
  you can `clone_into` or `reset()` again. A failed `clone()` never changes the source.
- Detailed semantics are in [BUFFER_REUSE.md](BUFFER_REUSE.md).

### 4.2 Saving work: `reserve()` and `prefetch_for_update()`

- **`reserve(n)`** on an `XVector` or `XString` when the final size is known: one allocation instead of
  several doublings. The first assignment into an empty container takes only what it
  needs, because spare capacity is sent with the wire.
- **`prefetch_for_update()`** on the buffers that are about to be edited while the data for the edit is
  still on its way (for example a battle result that is being received and decoded). It only issues
  cache prefetches and changes nothing.
- Keep buffers and reuse them message by message ([BUFFER_REUSE.md](BUFFER_REUSE.md)). Many small
  structures that one thread updates at a high rate belong in one buffer, unless each of them is saved,
  migrated or synced on its own, as a player or a city is
  ([DEPLOYMENT.md section 5](DEPLOYMENT.md#5-capacity-and-resource-limits)).

### 4.3 Delta sync: send only the changed bytes

When the receiver already holds a copy, `xbuffer_delta.hpp` (included by the main header) sends only the
changed payload bytes and the receiver patches its copy in place; afterwards both payloads are
byte-identical. Usage, format, checks and guarantees: [DELTA_SYNC.md](DELTA_SYNC.md); a complete loop:
`examples/delta_sync.cpp`.

```cpp
XDeltaBaseline base;                                   // sender: one per receiver; the first delta is a key delta
if (world.save_delta_into(d, base); !d.empty()) send(d);

XReceiver<XLink::from_server> rx(maximum_capacity(1 << 20));   // receiver; held is an XBuffer<View>
XDeltaCursor cursor;
if (XStatus r = rx.apply_delta(held, d, cursor); !r) ask_for_key_delta();
```

- A delta that does not match the copy's version (loss, reordering, restart) returns
  `delta_base_mismatch` and changes nothing; the sender calls `base.reset()` and sends a key delta.
- The copy is read-only; to send changes back, use deltas in the other direction.
- A receiver that refreshes only what changed keeps an `XDeltaChanges` (experimental, since 2.5.0,
  `xbuffer_delta_changes.hpp`) beside the cursor: `changes.read(held, d, cursor)` after each delta, then
  `changes.each(v.units, f)` calls `f(i)` for each element that is new or changed, and
  `changes.touches(v.tick)` answers for one field. No old values to keep and compare:
  [DELTA_SYNC.md](DELTA_SYNC.md) section 8.
- Both ends work in one generation (the handshake answered `same` for the root type): the same
  version, or versions of one add-only family, which take the same deltas (section 7).
- A buffer that sent `touched_only` deltas and will send none again (a replica's handed to a new
  primary) calls `stop_delta_tracking()` (experimental, section 9): its touch log goes, so its
  updates record no touches again; a later delta from it is one after a lost touch (a copy baseline
  compares the whole payload, a `touches` baseline sends a key delta).
- For a viewport onto a shared world, shared deltas (format XS 2.0) are written per record: the
  server encodes each changed entity once per tick, every connection that sees it gets the same
  bytes, and the client writes each record in place through `XReceiver<L>::apply_sync`, called inside
  `edit()` of its buffer so that the buffer can grow. The receiving side is part of the stable scope;
  the library's sender (the viewport publisher) is an add-on (section 9). Usage, format and checks:
  [SHARED_DELTA.md](SHARED_DELTA.md); a complete loop: `examples/shared_delta.cpp`.

### 4.4 A sender that edits in place for a long time: `relayout()`

**Call `relayout()` once on an object that was built element by element and is then sent many times or
kept for long.** Growth left holes in it, and `relayout_advised()` is still false at that point. An object
built to known sizes (`resize`, `assign`, `reserve`) does not need it.

Nothing here is needed for correctness. Writes reuse freed blocks, the default emission sends the
compact wire when that pays (section 4), and the library lays the content out by itself before the
storage would get longer (section 3.4): a pause of one copy of the content. Calling `relayout()` yourself
chooses the moment of that pause and keeps the buffer smaller. It pays for a buffer that is edited in
place tick after tick and sent as deltas, since each delta compares, and each replica holds, all of the
used bytes, holes and spare capacity included. Call it between ticks, after the tick's sends:

```cpp
// The sender's tick: edit, send to every receiver, then
if (world.relayout_advised()) (void)world.relayout();   // XBuffer<World>
```

`relayout()` rewrites the content in place as `save_compact` would: the same values, no holes, vectors
with the default slack. `relayout_advised()` is true when the used bytes are at least twice those of the
last relayout, or of the image a relayout would write when there was none yet. After a known large shrink
(a cleared inventory) call `relayout()` directly.

Leave the call out:

- **On a replica that applies deltas.** The next delta assumes that the replica's bytes are the
  sender's (section 4.3). The replica gets the new layout when its sender relayouts.
- **When spare capacity is kept on purpose** with `reserve()`: the relayout gives it back, and the
  containers move again as they grow.
- **When the content is replaced before each send** (a reload or `swap`): it is compact already.

What changes:

- Plain references, pointers, `span`s and `string_view`s into the payload are invalid; proxies stay
  valid. The address stays, unless the content now fills less than a quarter of a movable slot.
- Each delta stream from the buffer sends one larger delta next, about the size of a key delta.
- It returns `XStatus`: ok also when nothing could be gained. It is refused, with nothing changed and
  nothing recorded, inside a scope (`borrowed`), on a buffer with a recorded failure (that `error()`),
  without a root (`no_root`), and without memory (`out_of_storage`, `host_allocation_failed`).

### 4.5 Fixed-size messages: records sent as their own bytes

A type with only scalars, enums, arrays and records made of them, no arena container and no implicit
padding needs no arena, root or wire header. `xbuffer_fixed_message.hpp` (include it by itself:
`xbuffer.hpp` does not) sends and receives it as its own bytes, one record or a batch with an 8-byte
header, with no copy on the receiving side: small, frequent patches and events, quotes, orders.

```cpp
#include "xbuffer_fixed_message.hpp"

struct Move { std::uint32_t unit; std::int32_t x, y; };
XBUFFER_RECORD(Move, unit, x, y)
XBUFFER_REGISTER_SCHEMA_NAME(Move, "game.Move")

std::size_t n = write_fixed_batch<Move>(send_buf, moves);   // 0: send_buf is too small or misaligned
if (auto v = view_fixed_batch<Move>(received))              // the size, the alignment, the type, every bool
    for (const Move& m : v.records) apply(m);
```

Rules and the byte layout: [FIXED_MESSAGE.md](FIXED_MESSAGE.md).

### 4.6 Sending without the copy: `borrow_wire()`

`save_verified` writes a copy that the caller owns. A program that sends the bytes at once does not
need one: `borrow_wire()` gives the buffer's own memory, with exactly the bytes `save_verified` would
write at that moment. `examples/borrowed_send.cpp` is a complete program.

```cpp
std::string scratch;                              // reused for every send
{
    auto wire = unit.borrow_wire(scratch);        // XBorrowedWire: a pointer and a length
    send_all(socket, wire.data(), wire.size());
}                                                 // the borrow ends; now unit may change
```

This form always has a wire to send. Some buffers cannot be sent as they stand (a save would write
something else than the image, see the table); `borrow_wire(scratch)` then saves into `scratch`, as
`save_verified_into` does, and gives those bytes. To send many objects in one call, use the form
without a string, which gives a `std::optional`, and save only the objects it refuses:

```cpp
std::vector<XBorrowedWire> rows;
std::deque<std::string> saved;                    // a deque: earlier strings do not move
for (auto* unit : changed) {
    if (auto wire = unit->borrow_wire()) rows.push_back(*wire);
    else rows.push_back(unit->borrow_wire(saved.emplace_back()));
}
send_gather(socket, rows);                        // writev, or one buffer per row
```

An `XBorrowedWire` converts to `std::string_view` and `std::span<const std::byte>`; every receive
entry takes it. Both forms take the `XSaveOptions` of `save_verified`. `try_borrow_wire(scratch)`
returns an `XResult` instead of throwing.

**The rule: while an `XBorrowedWire` exists, neither the buffer nor `scratch` may change.** A pointer
or a view taken from it is valid only as long. The left column is the whole list of what the buffer
can be used for meanwhile; anything else counts as a change, whether or not it would move or write
anything:

| Allowed while borrowed | First end the borrow (examples) |
| --- | --- |
| `read()` and proxy reads | `edit()` and `transact()`, even when they write nothing |
| `save_*`, `save_delta*`, `borrow_wire` again | Writes through proxies or plain references, `touch()` |
| `clone()`, and `clone_into(dst)` as the source | `reset`, `grow`, `shrink_to_fit`, `relayout`, `set_growth_policy` |
| `ok()`, `error()`, `has_root()`, `get_size()` and the other queries | As the destination: `reload`, `prepare`, `apply_delta`, `clone_into` |
| | Moving, swapping or destroying the buffer |

- **Asynchronous sends.** When the system still reads the memory after the call returns (io_uring,
  zero-copy sends, IOCP), keep the `XBorrowedWire` and do not change the buffer until the completion
  arrives.
- **Threads.** Reading borrowed bytes is using the buffer (section 3.6).
- **Inside `edit()` or `transact()`** a wire can be borrowed too: it is the state at that point, and it
  ends before the next write and before the scope ends.
- Keep the `XBorrowedWire` itself for as long as the bytes are used, not only a `string_view` of it:
  the check below sees only the object. After a move only the target holds the wire.

When a buffer cannot be borrowed, and what each form does then:

| State | Without a string | With one |
| --- | --- | --- |
| A save would send it compact (many free blocks or much spare capacity) | `nullopt` | Saves the compact wire |
| 4 KiB or more of free blocks: a save may skip some | `nullopt` | Saves the wire without the skipped blocks |
| The free state is incomplete (a freed block that the free directory had no room to list) | `nullopt`; it is not rebuilt | Rebuilds it, then saves |
| No root, or a recorded failure | `nullopt` | The error `save_verified` gives |
| Big-endian host | `nullopt` | Converts and saves |
| Inside an `edit()` that grew past the buffer's slot (section 3.4): the image lies in parts until the scope ends | `nullopt` | Saves it in one piece |
| Inside a scope in `XBUFFER_HARDENED` and `XBUFFER_PIN_QUARANTINE` builds | `nullopt` | `borrowed`, as `save_verified` |

`XWireEmission::dense` removes the first two rows: the image is borrowed with its free blocks, which are
then sent too. `nullopt` is a normal result and a later version may give it in other states, so never
assume that a state can be borrowed; an object that is edited often is refused often with the default
options. The form without a string never allocates, moves, writes or reports anything.

What `save_verified` may send, `borrow_wire` may send: `XBUFFER_SCRUB=1` zeroes old data when the
object is changed, so it covers both (a type marked `XBUFFER_CLIENT_VISIBLE` needs it for both), and data
received from a client is still rebuilt with `save_compact` before it is forwarded.

**Checking the rule.** Release builds check nothing, as with a `std::string_view`: breaking the rule is
undefined behavior. With `XBUFFER_USE_CHECK=1` (section 3.6) the fatal handler runs with
`XErrc::borrowed`, then the process aborts:

| What broke the rule | Stops | The message names |
| --- | --- | --- |
| An operation outside the list, a proxy write that allocates included | At the call | The operation |
| A write through a plain reference, or a proxy write that allocates nothing | When the `XBorrowedWire` ends (the content has another digest) | The borrowed content changed |
| A wire borrowed inside an `edit()` scope or a batch outlives it | When the scope ends | The scope ended first |
| Only a `string_view` was kept, or `scratch` was changed | Not found | |

### 4.7 Receive in place: `XReceiver::prepare()` / `commit()`

A receive usually collects a whole message in a packet buffer, and `reload()` copies it into the held
buffer. `prepare()` gives the held buffer's own bytes to receive into, and `commit()` checks them where
they lie: the same receive without the packet buffer and without that copy
([`examples/inplace_receive.cpp`](../examples/inplace_receive.cpp)).

```cpp
XReceiver<XLink::server_peer> rx(cap);
XBuffer<Player> player;                              // one held buffer per peer

if (size > max_message) return drop();               // size: from your own framing
auto room = rx.prepare(player, size);                // XResult<std::span<std::byte>>
if (!room) return drop();
if (!recv_all(socket, room->data(), size)) return drop();   // in as many parts as it arrives
if (XStatus s = rx.commit(player, size); !s) log(s.error()); // the result of reload(player, wire)
```

- `prepare(dst, bytes)` drops dst's content, as `reload()` does, and gives `bytes` bytes of its storage,
  aligned to 8. It clears nothing: the bytes there are old content until you write them. A dst without
  storage gets it from the receiver's capacity; one whose storage is too small grows, up to its own
  maximum. On a trusted link with the `admit` check both calls raise a maximum the sender outgrew, as
  `reload()` does ([DEPLOYMENT.md section 5.1](DEPLOYMENT.md#51-where-buffers-live-and-when-they-move)).
- `commit(dst, bytes)` takes the first `bytes` bytes of that room as the wire (at most what was
  prepared): the checks of the link's tier, the error codes and the resulting buffer are those of
  `reload(dst, wire)`, and so is a failure (dst is empty, without a root). `prepare<XCheck::full>` and
  `commit<XCheck::full>` ask for the full check on a trusted link. A client uplink cannot commit with
  `XCheck::admit`. With the full check a length above dst's maximum is refused by `prepare()` with
  `capacity_exceeded`, before any byte has arrived.
- **Every write into the room must have ended before `commit()`**: an async read or a DMA still running
  would change the content after its check. The span is invalid from `commit()` on, and after any other
  call that changes dst.
- **Between the two calls dst has no content.** `has_root()` is false, `get_size()` is 0, proxies are
  stale or report `no_root`, and `save_verified()` and `clone()` refuse. Nothing in the library reads the
  received bytes before `commit()`.
- A receive that will not finish (the connection closed) needs no clean-up: `prepare()` or `reload()` into
  dst again, `reset()` it, or let it go. `reload()`, `reset()`, `clone_into(dst)` and a key delta end the
  receive, and so may `set_growth_policy()` and `reclaim_tail_pages()`, which can take the bytes away; a
  `commit()` after that returns `invalid_state` and changes nothing. Moving the `XBuffer` object does not
  end it: the bytes stay where they are, and the object moved to commits.
- `prepare()` inside an `edit()` or `read()` of dst is refused with `borrowed` and changes nothing.
- A wire with an extent table (what a sender with long free runs emits, section 4) cannot lie in the
  buffer as it was sent: `commit()` copies it once and reloads it. A malformed wire takes that way too. Both
  give the result of `reload()`.
- `commit()` updates the `XBuffer` object itself, not only its storage. A program that receives into
  many buffers in turn often finds that object out of the cache: prefetch it (its `sizeof(XBuffer<T>)`
  bytes) while the message arrives.
- Use it where the transport can write to an address you give it. When the message already lies in a
  packet buffer or in a library's string, `reload()` from there is the cheaper call. A client's uplink
  that is only read uses `view` (section 4), which copies nothing at all.

## 5. Constraints you must follow

| Constraint | Consequence if broken |
| --- | --- |
| Memory allocated by hand through the low-level interface (section 11) that is not reachable from the root must be freed before `save_verified` | The saved wire fails validation on load (the tiling check fails) |
| One buffer, with its proxies, baselines and scopes, is used by one thread at a time, reads included unless every thread reads through a const buffer (section 3.6) | Data race, undefined behavior: a buffer can stay pinned for good (later growth fails with `borrowed`). With `XBUFFER_USE_CHECK=1` most overlaps stop the program instead |
| With `XBUFFER_HARDENED=1` or `XBUFFER_PIN_QUARANTINE=1`, nothing is saved, sent or cloned inside a pin scope (`edit`, `read`; section 3.6); `save_compact` is allowed | The call is refused with `borrowed` (the buffer is unchanged, nothing is recorded on it) |
| While an `XBorrowedWire` exists, neither its buffer nor the string given to `borrow_wire` changes (section 4.6) | Undefined behavior: the bytes being sent change or go away. With `XBUFFER_USE_CHECK=1` a change of the buffer stops the program instead |
| Never move-assign a container into a container in its own subtree (or the other way round, section 3.3) | Undefined behavior in Release builds |
| Do not use `std::sort`, `std::swap`, `std::reverse` or `std::rotate`, or a local copy, on records that hold an `XString`, `XVector`, `XSet` or `XMap`: they move elements through an object on the stack, which cannot own arena blocks. Use `XVector::sort`, `swap(i, j)`, `reverse` and `rotate`, and `xbuffer::swap` (section 3) | The write fails with `invalid_state`; without exceptions the strings of the elements already moved are lost |
| The buffer outlives the plain references and borrowed spans taken from it | Dangling access |
| All translation units in one executable use the same header version, compile options and toolchain | Inconsistent layout or schema identity; two XBuffer versions in one linked image are refused by the configuration check (next row) |
| All translation units of one executable or shared library set the `XBUFFER_` hardening switches, `XBUFFER_CHECK_UPLINK`, `XBUFFER_USE_PMR`, `XBUFFER_NO_EXCEPTIONS`, `XBUFFER_THREAD_CACHES`, `XBUFFER_USE_CHECK` and the storage sizes (`XBUFFER_SLOT_MAX_BYTES` and the others in `xbuffer_config.hpp`) the same way (the CMake options `XBUFFER_HARDENED` and `XBUFFER_SCRUB` do this for every target that links XBuffer), and include the same XBuffer version (`xbuffer_version.hpp`: major, minor, patch and prerelease) | The program does not link: a duplicate symbol `XBUFFER_CONFIG_MISMATCH__...` (GCC, Clang on Linux and Android; with LTO the assembler reports it already defined) or `LNK2038` (MSVC, clang-cl, which compare the macro text; a version mismatch names `XBUFFER_VERSION`). On Apple it aborts before `main` with "XBuffer configuration mismatch" (the message also names different XBuffer versions). The `NDEBUG`-dependent checks are exempt, so debug and release units may link together; `-DXBUFFER_NO_CONFIG_CHECK=1` turns the check off |
| Before receiving untrusted input, limit the wire length, `maximum_capacity` and the number of concurrent buffers | Even a single valid wire can use a lot of memory |
| Little-endian platforms, 64-bit or 32-bit (i386 System V with `-malign-double`), with 8-bit bytes and IEEE 754 `float` and `double`; big-endian hosts only through the opt-in `XBUFFER_PORTABLE=1` extension ([contrib/portable](../contrib/portable/README.md)) | `static_assert` at compile time on other platforms (section 2.3) |
| On Apple deployment targets below macOS 14 / iOS 17 (tvOS 17, watchOS 10), `XBUFFER_USE_PMR` automatically defaults to `0` (header-only `XMemoryResource` without `<memory_resource>`); forcing `-DXBUFFER_USE_PMR=1` on those older targets requires `std::pmr` symbols absent from the older system libc++ | `#error` at compile time if `-DXBUFFER_USE_PMR=1` is forced on older Apple deployment targets |

### 5.1 Limits

| Limit | Value | When it is exceeded |
| --- | --- | --- |
| One payload (one buffer) | 2 GiB - 8 bytes (offsets are 32-bit) | `XBadAlloc` with `capacity_exceeded` when the buffer is created or an allocation would pass it. Split larger data across several buffers |
| `maximum_capacity` | Default 64 MiB (`XBUFFER_DEFAULT_MAXIMUM_CAPACITY`) or the initial length if larger; at most the payload limit; `set_maximum_capacity(bytes)` changes it (experimental, section 3.4) | An allocation past it fails with `capacity_exceeded` (plain references throw `XBadAlloc`; proxies return false and record the code). A received wire that declares more is rejected before anything is reserved, except on a trusted link with the `admit` check, which raises the limit ([DEPLOYMENT.md section 5.1](DEPLOYMENT.md#51-where-buffers-live-and-when-they-move)) |
| Elements in one `XVector`, `XSet` or `XMap` | `max_size()` = (2 GiB - 16 bytes) / `sizeof(T)`, and what fits in `maximum_capacity` | `capacity_exceeded` |
| Growth by `push_back` / `insert` / `append`, and by `resize(n)` to less than 1.125 times the capacity | Capacity doubles (a `resize(n)` further than that takes exactly `n`, as `reserve(n)` does); when the doubled block does not fit, the container takes a smaller one, so one growing container fills `maximum_capacity`. Several that grow in turn leave freed blocks behind: a proxy write sheds them with a relayout, a write through a plain reference cannot | `capacity_exceeded` |
| `XString` length | Less than 2 GiB - 8 bytes; up to 10 bytes are stored inside the 12-byte header | `capacity_exceeded` |
| `XString` contents | Any bytes: there is no UTF-8 check and NUL bytes are allowed. Strings compare as unsigned bytes, so UTF-8 text sorts by code point | Not checked |
| Floating-point keys (`XSet<float>`, `XMap<double, V>`, ...) | NaN is refused: it compares false with every key, so it has no place in the sorted order. -0.0 and +0.0 are the same key, as in `std::set`. Infinities are ordinary keys | Inserting NaN inserts nothing: plain references throw `XException` with `invalid_argument`; proxies return false (batch `insert`: 0) and record `invalid_argument` |
| Alignment | Wire types and the root of every buffer: at most 8. Elements of containers in a local root that is never sent may be over-aligned | Compile error that names the rule (`alignas(16)` and SIMD vector members: use `alignas(8)` or a `float v[4]` array) |
| Members in one field list | `XBUFFER_RECORD` / `XBUFFER_RECORD_DERIVED` list at most 256 members (Clang's fold-expression nesting limit; GCC accepts up to 342) | Compile error. Group members into nested records |
| Recursive types | Not supported: a record cannot hold a container of itself, directly or through other records | Compile error when the record is used in a buffer |
| VM-backed buffers alive at once, Linux | About 32,700 per process: each takes 2 of the default `vm.max_map_count` of 65,530 mappings | Creating one more fails with `out_of_storage`. Raise `vm.max_map_count`, or keep the buffers on slots, which do not count (small buffers with the default growth, section 3.4) |

## 6. Error handling

- All library errors are `XException` (derived from `std::runtime_error`); running out of space is
  its subclass `XBadAlloc`. Every `XException` carries an error code: `e.code()` returns an `XErrc`
  (`xbuffer_error.hpp`, for example `bad_magic`, `schema_mismatch`, `invalid_payload`,
  `capacity_exceeded`; `to_string(code)` gives the name).
- Space: `capacity_exceeded` means the request passes `maximum_capacity`, the payload limit or a
  container's `max_size()`, and growing the buffer cannot help (section 5.1). `out_of_storage` means
  the space is below those limits but was not available: the operating system refused the memory, an
  Explicit buffer is full, or an operation on a `plain_root()` reference outside a scope reached the
  end of the buffer's storage (do it inside `edit()` or through a proxy).
- A buffer that recorded a failure (`!buf.ok()`, after a failed `edit()` or proxy write) says in one
  sentence what cannot be done and what to do instead: `error_message()`, in builds with and without
  exceptions.

```cpp
bool done = buf.edit([](World& w) {
    Item x;                                   // a local record, outside the buffer
    x.name = "a name of more than 10 bytes";  // no place for the bytes
    w.items.push_back(x);
});
if (!done) log(to_string(buf.error()), buf.error_message());
// invalid_state: a container, or a string of more than 10 bytes, cannot hold content outside a
// buffer; add the element first (auto& x = v.emplace_back()) and fill it there
```

  Each thread keeps the operation's own sentence for its last failure only (at most 199 bytes; an
  `XException` that `f` throws gives its `what()`), so copy it to keep it. After another failure on
  the thread, or on another thread, `error_message()` is usually the general sentence of the code. A
  refused save and a rolled-back `transact()` repeat the sentence in their message. The wording can
  change in any release: programs decide by `error()`.
- **Check the result of every `edit()`**; the compiler warns when it is ignored. A failure stays recorded:
  until `clear_error()`, every later `edit()` returns false without running its function, and the buffer
  refuses to send. So one write to an entry that is not there, unnoticed, stops an object from
  changing at all. Where the object may go on without the change:

```cpp
if (!world.edit([&](World& w) { /* ... */ })) {
    log(world.error_message());      // which operation, and why
    world.clear_error();             // world takes changes and is sent again
}
```

  After `clear_error()` the operation that failed has had no effect and what the function did before it
  stays; with exceptions nothing after it ran, without them the rest did. The object is valid either way.
  Where half of a change is worse than none, use `transact()`
  ([section 3.7](#37-several-changes-as-one-transact-experimental)), or load the object again. A
  `(void)` before `edit()` is for code that checks `ok()` itself.
- Host memory: when the process heap is exhausted, the `try_*` entries return
  `host_allocation_failed`, or the code of what failed without its text. A write through a proxy records it
  like any other failure. Few of them allocate: a proxy of a map's value keeps its key, one of more than 31
  characters in a block of its own (without memory for it, `map[key]` and `find(key)` give a proxy that names
  nothing), and a batch whose source lies in the buffer itself is copied first. What uses a standard container
  fails as that container does: `copy()` and `str()`, and a range of strings that needs room made for it inside
  a transaction or at the maximum size (the strings are copied to a `std::vector` first).

### 6.1 Non-throwing receive entry points

Every receive entry point has a non-throwing version that returns `XResult<T>` (a value or
`XError{code, message}`) or `XStatus`. Validation is exactly the same as in the throwing version; on
failure the error code and text are what the throwing version would throw, and the buffer is left
in the same state (empty, without a root, after a failed reload).

```cpp
auto in = XBuffer<Profile>::try_load(wire, cap);         // XResult<XBuffer<Profile>>
if (!in) { log(to_string(in.code()), in.error().message); return; }
in->read([](const Profile& r) { print(r.name.view()); });

if (XStatus s = rx.reload(held, wire); !s) drop(s.error());   // XReceiver (section 4): never throws
```

`XBuffer<T>::load`, `try_load` and every receive function of `XReceiver` take a wire or delta as a
`std::string`, a `std::string_view`, any contiguous range of single bytes such as
`std::vector<std::uint8_t>`, `{pointer, size}` or `{first, last}` (`XByteView`; `view` takes the last two
with `std::byte` pointers only). The message of a failed receive starts with the function you called and
the check it ran, such as
`XReceiver::reload<T, full>(): not an XBuffer wire (bad magic)`. When the bytes are another kind of
message, a delta given to `load` or a whole message given to `apply_delta`, it adds which function
takes them.

Every `XReceiver` entry returns `XStatus` or `XResult`. There are also non-throwing lifecycle entries
`try_create`, `try_clone` and `try_clone_into`, and non-throwing emit
entries `try_save_verified*`, `try_borrow_wire`, `try_save_compact*`, `try_save_delta*` and
`XDeltaBaseline::try_key_delta*`. `XResult::value()` throws when there is no value (in no-exception builds it calls the
fatal handler). `*r` / `r->` do not check in release builds; builds without `NDEBUG` (and
`XBUFFER_HARDENED=1` builds) call the fatal handler when there is no value. `r.error()` on a result
with a value is an empty `XError` (code `ok`, no message), so logging it unconditionally is safe.

### 6.2 No-exception builds (`-fno-exceptions`, MSVC `/EHs-c-`)

The whole library can be used with exceptions disabled, for client engines that do not enable them.
It detects `__cpp_exceptions` / `_CPPUNWIND`; `-DXBUFFER_NO_EXCEPTIONS=1` forces it. RTTI is not
required.

- The lifecycle, receive and emit paths (`try_create`, `try_load`, `try_clone`, `try_clone_into`,
  `try_save_verified*`, `try_borrow_wire`, `try_save_compact*`, `try_save_delta*`,
  `XDeltaBaseline::try_key_delta*`, `relayout`, every `XReceiver` entry, `grow`) return the first
  failure up the call chain without throwing or calling the fatal handler. The same wire gives the
  same result and the same error text in builds with and without exceptions
  (`tools/no_exceptions_differential.sh` compares 200,000 mutated wires one by one).
- Mutations inside `buf.edit(...)` and `buf.root()` proxies run under `SoftFailScope`: arena
  allocation failures leave the failing operation without effect and record the code in `buf.error()`
  (`buf.ok() == false`) instead of aborting. The code after the failing operation still runs. Inside
  `edit()` the check that an operation has room is for some operations slightly stricter than with
  exceptions: within a few dozen bytes of the maximum it can refuse one that would just fit.
- Other failures (bare `plain_root()` writes that run out of space, `plain_root()` with no root,
  calling throwing `save_*` entries on invalid state, ...) have no caller to return to; they call
  the fatal handler and then `abort()`. That includes `save_verified_into`, `borrow_wire(scratch)`,
  `save_compact_into` and `save_delta_into` on a buffer with a recorded failure (`!buf.ok()`): with
  exceptions they throw, without them they call the fatal handler instead of writing an empty wire;
  clients send with the `try_save_*` entries or `try_borrow_wire` and check the `XStatus`. Engines
  plug in their own crash reporting with `set_fatal_handler(fn)`; `fn(XErrc, const char*)` must not
  return. Without a handler the code and the message are written to `stderr` before the abort.
- A failing host `operator new` terminates as the standard library does without exceptions.
- When an allocation fails during a library container modification, the original logical content is
  kept, but capacity and allocator accounting are not necessarily rolled back. Multi-step business
  operations are not transactions, except inside `transact()` (section 3.7, experimental).
- `edit(f)` runs `f` to its end after a failure; `buf.ok()` reports it once the scope has ended. From
  then on assigning a string or container from another one has no effect, so that a source the
  failure left empty does not replace live contents. Everything else goes on. In a loop, count the
  elements (`for (i = 0; i < n; ++i) v.push_back(x);`) instead of waiting for the size
  (`while (v.size() < n) v.push_back(x);`): a push that finds no room leaves the size as it is.
- `at()` of a missing element or key and `value()` of an absent optional record `out_of_range` inside
  `edit()` and return an empty object outside the buffer; what is written to it is lost.

### 6.3 Values in a debugger

A container is an offset, a size and a capacity, and a debugger shows just that unless it is told more.
[contrib/debugger](../contrib/debugger/README.md) (installed as `share/XBuffer/debugger`) has the
scripts that make it show the text of an `XString`, the elements of a container, the value of an
`XOptional` or `XVariant`, and the root of an `XBuffer<T>` with its error:

- gdb: `source <path>/xbuffer_gdb.py`, or the same line in `~/.gdbinit`;
- lldb and Xcode: `command script import <path>/xbuffer_lldb.py`, or the same line in `~/.lldbinit`;
- Visual Studio: add `xbuffer.natvis` to the project; WinDbg and cdb: `.nvload <path>\xbuffer.natvis`.

They read memory and run nothing in the program, so they work on a core dump. A damaged size or
offset is shown as `corrupt` and not followed.

## 7. Schema changes

The wire header carries the schema identity, and a reader rejects a wire whose identity differs from
its type. One change keeps the identity: a field added in bytes the previous version reserved with
`XSpare<N>`, declared with `XBUFFER_SCHEMA_FAMILY`; old and new programs then read each other's data as
it is, in both directions. Any other change (removing, reordering, renaming or retyping a field, a
field outside reserved bytes) is a new generation and needs both ends updated together: the handshake
refuses a peer of another generation, and the application converts stored data of an older one
([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md) section 6). Pin shared types with
`XBUFFER_PIN_SCHEMA` ([SCHEMA_PINS.md](SCHEMA_PINS.md)) so a compiler that lays one out differently
fails to compile.

## 8. Core guarantees and API stability

From **2.0.0**, the first public stable release of XBuffer V2, incompatible wire or API changes come
only in a new major version, and every release of one major version reads the wires of every other
release of it ([RELEASING.md section 1.1](RELEASING.md#11-compatibility-policy)); the pre-public internal
iterations (`internal-3.x` and `internal-4.x`) and the 2.0.0 previews before it promised no cross-version
source API or wire compatibility. ABI stability (mixing versions in
one executable) is never promised: a program whose translation units include two XBuffer versions is
refused by the configuration check (section 5). K0–K11 are the core guarantees; later versions must not regress
them, and CHANGELOG names any renamed interface with its replacement. The
tests behind each are in [STABILITY_TESTS.md](STABILITY_TESTS.md).

The stable interface is what the guarantees name: `XBuffer<T>` with the member list below, the
containers (`XString`, `XVector`, `XSet`, `XMap`), `XOptional`, `XVariant`, the `XRef` proxies and
their field accessors, the record, schema-name and pin macros, `XReceiver<XLink>`, `XView`, `XCheck`,
`XStatus`, `XResult`, `XErrc` and the exceptions, `maximum_capacity`, `relocating`, `XGrowPolicy`,
`XSaveOptions` (automatic, dense, free_runs), `XBorrowedWire`, `XCompactOptions`, the deltas (`XDeltaBaseline`,
`XDeltaCursor`), `apply_sync` and the shared-delta wire, `XSpare`, `XBUFFER_SCHEMA_FAMILY`, the
handshake functions, the fixed-size messages (every name `xbuffer_fixed_message.hpp` declares in
`xbuffer`, section 4.5) and the version macros. Add-ons (section 9) are experimental; the low-level
interface (section 11) carries no promise.

`XBuffer<T>` members:

| Group | Members |
| --- | --- |
| Create | `create(initial = 4096)`, `create(initial, cap)`, `try_create(...)` (both forms); default construction (an empty buffer for `XReceiver::reload`), move, `swap` |
| Limits | `maximum_capacity()`, `growth_policy()`, `set_growth_policy(p)`, `grow(extra)`, `shrink_to_fit()`, `get_size()`, `address_stable()`, `prefetch_for_update()`; at namespace scope `maximum_capacity(bytes)` and `relocating(maximum)` (with `.with_growth`; `.with_pool` and `.with_storage` are storage tuning, section 9), type `MaximumCapacity` |
| Access | `root()`, `edit(f, expected_growth = 0)`, `read(f)`, `plain_root()`, `reset()`, `has_root()`; on a `const XBuffer<T>` `read(f)`, `plain_root()` and `has_root()` (section 3.6) |
| Errors | `ok()`, `error()`, `error_message()`, `clear_error()` |
| Send | `save_verified(options)`, `save_verified_into(out, options)`, `try_save_verified`, `try_save_verified_into`; `borrow_wire(scratch, options)`, `try_borrow_wire(scratch, options)`, `borrow_wire(options)` (`std::optional<XBorrowedWire>`; section 4.6); `save_compact(options)`, `save_compact_into(out, options)`, `try_save_compact`, `try_save_compact_into` |
| Receive into a new buffer | static `load(data, cap)` (throws) and `try_load(data, cap)` (`XResult<XBuffer<T>>`), both with the full check |
| Deltas | `save_delta_into` (string and span), `save_delta`, their `try_` forms, `touch`, `touch_set` |
| Copies and layout | `clone()`, `clone_into(dst)`, `try_clone()`, `try_clone_into(dst)`, `relayout()`, `relayout_advised()` |

`XReceiver<L>`: the constructor from a capacity, `maximum_capacity()`, `reload(XBuffer<T>&, wire)`,
`prepare(XBuffer<T>&, bytes)` and `commit(XBuffer<T>&, bytes)` (section 4.7, since 2.2.0),
`load<T>(wire)` (`XResult<XBuffer<T>>`), `view<T>(wire)`, `apply_delta(XBuffer<T>&, delta, cursor)`
and `apply_sync(...)`. The receiver's capacity describes every buffer it gives storage to: `load`,
and a `reload`, `prepare` or key delta into a buffer without storage (default constructed or moved from); a
buffer that has storage is bounded by its own limit.

| # | Guarantee | Interface / mechanism |
| --- | --- | --- |
| K0 | Relocatable: the payload has no absolute addresses, so after any modification the whole region can be copied to any address, process or machine and used there | Compile-time admission (`is_byte_copy_safe_v`) rejects raw pointers, member pointers, references and vtables; container heads hold relative offsets |
| K1 | Schemas are plain C++ aggregates, no IDL; C++26 reflection or a C++20 field list, with identical wire bytes | `XBUFFER_RECORD`, `XBUFFER_RECORD_DERIVED`, `XBUFFER_REGISTER_SCHEMA_NAME`, the containers |
| K2 | Objects are built and modified in place in the arena, including variable-length changes, with free-block reuse | `XBuffer<T>::create`, `root()`, `edit` / `read`, the containers, `maximum_capacity`, `XGrowPolicy` |
| K3 | By default what is sent is a copy owned by the caller, and the sender keeps modifying. `borrow_wire` sends the buffer's own memory instead: the same bytes, and the buffer must not change while they are borrowed (section 4.6) | `save_verified`, `save_compact`; `borrow_wire` |
| K4 | Receive checks in three tiers (section 4), the same for `reload` and `commit`; the full tier rejects truncation, out-of-bounds, overlap, incomplete tiling, invalid values and schema mismatch, deltas included; receive code that changed is fuzzed with ASan before the release, with no findings | `XReceiver`, `XBuffer<T>::load`, `apply_delta` |
| K5 | A received buffer is modified and sent again; free space travels in the image (the free directory and the free blocks) | Same as K3, K4 |
| K6 | Schema fingerprints must match exactly; versions of one add-only family share one fingerprint (K10) | Wire header `schema_hash` |
| K7 | The same object representation on every verified compiler and platform | `XBUFFER_PIN_SCHEMA`; library signature baselines in `tools/sigs/`; the cross-compiler wire corpus |
| K8 | Clients (Windows, iOS, Android) build as C++20 with their native compilers and use the same library and wire as servers ([CLIENT_TARGETS.md](CLIENT_TARGETS.md)) | Field-list backend; `tools/native_targets.sh` |
| K9 | Native delta sync: whole-state deltas (format 2.0) and shared viewport deltas (XS 2.0), checked at the link's tier and fuzzed when their code changes | `save_delta_into`, `apply_delta`, `apply_sync` ([DELTA_SYNC.md](DELTA_SYNC.md), [SHARED_DELTA.md](SHARED_DELTA.md)) |
| K10 | Versions of one add-only family interoperate without conversion, in both directions; a peer of another generation is refused at connect time | `XSpare`, `XBUFFER_SCHEMA_FAMILY`, `make_schema_hello`, `accept_schema_hello`, `read_schema_ack` ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md)) |
| K11 | Records with no container are sent as their own bytes and read in place, one or a batch; the view refuses bytes of the wrong size, alignment, batch type or `bool` value. Little-endian hosts only: a big-endian build refuses at compile time. Since 2.2.0 | `xbuffer_fixed_message.hpp` ([FIXED_MESSAGE.md](FIXED_MESSAGE.md)) |

**Version macros** (`xbuffer_version.hpp`, included by every library header; no CMake needed): the
version of the headers a translation unit sees, for code that has to work with more than one release.

| Macro | Value |
| --- | --- |
| `XBUFFER_VERSION_MAJOR`, `XBUFFER_VERSION_MINOR`, `XBUFFER_VERSION_PATCH` | Integers, usable in `#if` |
| `XBUFFER_VERSION_PRERELEASE` | String literal: the prerelease (for example `"rc.1"`), `""` for a stable release |
| `XBUFFER_VERSION_STRING` | String literal: the content of the `XBUFFER_VERSION` file (for example `"2.4.0-rc.1"`) |
| `XBUFFER_VERSION_AT_LEAST(major, minor, patch)` | `1` when the headers are at least that version; compares major, minor and patch only, so a prerelease of X.Y.Z answers like X.Y.Z |

```cpp
#include "xbuffer.hpp"
#if XBUFFER_VERSION_AT_LEAST(2, 1, 0)
// use an interface added in 2.1.0
#endif
```

Receive checks have three tiers, chosen by the link an `XReceiver` serves: section 4, "Receiving". K7
covers only toolchains that ran the checks ([CLIENT_TARGETS.md](CLIENT_TARGETS.md)).

The add-ons of section 9 are experimental: they may change or go in any 2.x release, and the
guarantees above do not cover them.

The low-level interface (section 11) carries no promise: `XUntypedBuffer`, `XBufferCore` and
everything reached through `raw()` (the members that take the root type as a template argument,
the unverified load, `unsafe_*`, the allocator, free-table, diagnostic and statistics members) may
change in any release, including a patch release.

## 9. Add-ons (experimental)

Each add-on has its own header or option and its own page; none of them is needed by the main line
above. They are experimental: they may change or go in any 2.x release (section 8).

| Add-on | Header or interface | Page |
| --- | --- | --- |
| Viewport publisher: the sender side of shared deltas | `xbuffer_shared_publisher.hpp` (the `xsync` classes) | [SHARED_DELTA.md](SHARED_DELTA.md) |
| Storage tuning | `XBufferPool`, `XStorage`, `SLOT_MAX`, `trim_slot_storage()`, `slot_storage_stats()`, and on `XBuffer<T>`: `reserved_bytes()`, `accessible_bytes()`, `reclaim_tail_pages()`, `prefault()` | below, section 3.4 |
| Composing sender option | the composing `save_compact_into(out, options, xassign(...)...)` | below |
| Compact wires into caller storage | `save_compact_into(std::span<char>, options, xassign(...)...)`, `save_compact_at(out, offset, options, xassign(...)...)` and their `try_` forms | below, [BUFFER_REUSE.md](BUFFER_REUSE.md) |
| Viewport publisher additions | `xsync::XSyncTrackedDirtyTable` (`published_changes`), `xsync::XSyncConn<>`, the slot-aware `release(pub, cold, i, slot)`, a publication's retry and `abandon_publication(pub)`, `XSyncPublisher::interrupted()`, the tables' `grow(n)` (since 2.3.1) | [SHARED_DELTA.md](SHARED_DELTA.md) |
| Ending delta tracking of a buffer | `stop_delta_tracking()` on `XBuffer<T>` | section 4.3 |
| Changing the limit (since 2.3.0) | `set_maximum_capacity(bytes)` | section 3.4 |
| Proxy transactions (since 2.3.0) | `transact(f)` on `XBuffer<T>` (and `transact<T>(f)` on `XUntypedBuffer`), `XErrc::aborted` | section 3.7 |
| Hash map for large maps that change often (since 2.3.0) | `XHashMap<K, V>` in `xbuffer_hash_map.hpp` | section 3.8 |
| Which elements a delta changed (since 2.5.0) | `XDeltaChanges` in `xbuffer_delta_changes.hpp` | [DELTA_SYNC.md](DELTA_SYNC.md) section 8 |

The trading add-ons (the id index `XIdIndex` and shared memory publication) are not part of the
library: they are in [contrib/trading](../contrib/trading/README.md).

**Storage tuning.** Small messages with the default growth land on slots (section 3.4)
and need no system call per buffer. A VM-backed buffer (Automatic growth with a large limit)
reserves and releases its own mapping, which costs microseconds per message; such senders and
receivers share an `XBufferPool` so a destroyed mapping is reused by the next message:

```cpp
// At most 16 free mappings; each reserves cap_bytes rounded up to whole pages.
XBufferPool pool({16, 16 * (cap_bytes + (64u << 10)), 64u << 20});
const auto cap = maximum_capacity(cap_bytes).with_pool(pool);

auto in = XBuffer<Msg>::load(wire, cap);   // still fully validated
// ... use in; when it goes out of scope the mapping returns to the pool instead of the OS
```

The pool zeroes a mapping before it is used again. It matches on the exact `maximum_capacity`, so use the
same limit for the same kind of message. The three `Limits` (block count, reserved bytes, accessible
bytes) cap how much it keeps, and `pool.clear()` releases everything. A mapping reserves its maximum
capacity rounded up to whole pages (`reserved_bytes()`), so a reserved-bytes limit of exactly
n x `cap_bytes` keeps only n - 1 mappings. `trim_slot_storage()` and `slot_storage_stats()` manage the
slots ([DEPLOYMENT.md section 5.1](DEPLOYMENT.md#51-where-buffers-live-and-when-they-move));
`accessible_bytes()` and `reclaim_tail_pages()` report and give back the committed pages of one buffer.

**Prefault before a latency-critical period.** The OS supplies a page of a buffer's storage on its
first write: a minor page fault. `buf.prefault()` makes every page of the buffer's current storage
resident and writable beforehand, without changing a byte, the size, the limit or the address. It covers
the size `create` and `grow()` gave, not the growth limit, takes milliseconds, and can be called again
after a `grow()`. The steps for a long-running service, with `XBUFFER_RETIRE_DISCARD_BYTES=0` and a standby
buffer for a takeover, are in [TRADING.md section 4](TRADING.md#4-sizing-before-the-open); what it saved is in
[`bench/hft`](../bench/hft/README.md) (`--l6`).

**Composing sender option.** The composing overload of `save_compact_into` writes one message from
several pieces of existing state without assigning them into the draft first:

```cpp
auto& msg = req.plain_root();               // req: XBuffer<BattleMsg> on storage that never moves; the draft
msg.battle_id = id;                         // scalars are set directly as usual
req.save_compact_into(out, {}, xassign(msg.attacker, att), xassign(msg.defender, def));
```

The wire equals the result of `msg.attacker = att; msg.defender = def;` followed by
`save_compact_into`, but the draft, `att` and `def` are unchanged and nothing is allocated in the draft.

- Each target is a member subobject or array element of the root object (any depth, scalars allowed),
  not an element inside a container. Targets must not overlap.
- A source has the same type as its target and may live in any buffer, or be another part of the draft
  (all sources are read with their values from before the call). A source with containers must be a
  valid object in some buffer, which the sender does not validate.
- Implicit padding bytes of a target are written as 0.
- Breaking a rule or exceeding the wire limit throws `XException` (`invalid_argument` for a rule) and
  leaves `out` empty.
- The string object and its characters must not meet the draft, an assignment descriptor or a source.
  Builds with `XBUFFER_SAVE_SELF_CHECK` (part of `XBUFFER_HARDENED`) refuse such an output with
  `invalid_state` and leave it as it was; other builds check it against the draft only.

**Compact wires into caller storage.** `save_compact_into(std::span<char>, options, assignments...)`
writes the compact wire into a caller's packet slot, and `save_compact_at(out, offset, options,
assignments...)` writes it into a string after the bytes already there. Both return the wire's length; a
wire longer than the span leaves the span as it was, so compare the length with the span's size. Rules
and examples: [BUFFER_REUSE.md](BUFFER_REUSE.md).

## 10. Performance numbers

Numbers, methods and limits are in [PERFORMANCE.md](PERFORMANCE.md). When quoting one, also state the
machine, the workload and the adapter style.

## 11. Low-level interface

`XBuffer<T>` is a typed layer over the untyped class `XUntypedBuffer` (which derives from
`XBufferCore`), with the same object layout and no data of its own. The library's own tests,
benchmarks and tools use the untyped class directly: `b.raw()` returns it (`XUntypedBuffer&`, const
and non-const), and `XBuffer<T>(std::move(u))` wraps one again (an explicit constructor). An
`XBuffer<T>` does not convert to either class otherwise.

Nothing reached this way is covered by section 8. Names, signatures and behaviour may change in any
release, including a patch release, and the documents other than this section do not describe it
except where they say so. What it holds, for orientation:

- Members that take the root type as a template argument: `make<T>()`, `root<T>()` (a plain
  reference), `ref<T>()` (a proxy), `save_verified<T>()`, `load_verified<T>()` /
  `try_load_verified<T>()`, `reload_verified<T>()` / `try_reload_verified<T>()`,
  `apply_delta_verified<T>()`, `relayout<T>()` and `build<T>(f)` (a pin scope for a root under
  construction).
- The allocator, free-table, statistics and diagnostic members (`allocator<T>()`, `arena()`,
  `epoch()`, `storage_kind()`, `get_address()`, `free_block_count()`, ...).
- The `XReceiver` overloads that take an `XUntypedBuffer&`, and `XReceiver::load_untyped<T>`.

Application code uses `XBuffer<T>` and `XReceiver`.
