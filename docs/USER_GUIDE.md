# XBuffer User Guide (2.2.0, wire format 3.0)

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
  receiver that reuses its buffer, or that trusts the link, uses `XReceiver`, section 8). Once
  validation passes, reading is plain member access.
- So sending needs no encode or decode, but it is not zero-copy: the sender copies once when
  saving and the receiver copies once when loading (the receive entry point that reads straight
  into the final arena is that same single copy).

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
- Members may only be scalars, enums, fixed-size arrays, library containers (`XString`, `XVector`,
  `XSet`, `XMap`), optional values (`XOptional`, section 2.4), one-of values (`XVariant`, section
  2.5) and structs that recursively satisfy these rules. Raw pointers,
  references, `union`, polymorphic types, `std::string`/`std::vector` and the like are rejected at
  compile time.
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
  (the value's proxy; it never changes the state; also `*p` and `p->`), `emplace()` and `emplace(v)`
  (they return the value's proxy), `set(v)`, `= v`, `reset()` and `= std::nullopt`. A proxy that names
  nothing reads absent and records its writes as misses, as other proxies do.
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

buf.edit([](Profile& r) {               // inside a scope: plain references, as fast as a plain struct
    for (std::int32_t& s : r.scores) s += 1;
    r.scores.resize(100000);            // grows as it needs; r stays valid until the scope ends
});
if (!buf.ok()) { /* buf.error(): reason for the first failure; failures do not throw */ }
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

Containers double, and near `maximum_capacity` they take less: a block at the end of
the payload grows by half of what is left, another one takes what the write needs.
When that does not fit either, a proxy write lays the content out once more, without
free blocks and spare capacity but with room for the container that grows. Below the
maximum the library does so too, once half of the used bytes are free (section 3.4). A
write fails with `capacity_exceeded` only when the content itself does not fit, and the
earlier writes stay. That relayout needs a temporary image. A pin scope, a delta replica
and a buffer created with `XStorage::Pinned` do without it: there, blocks freed by growth
can stay unused.

What growth costs in instructions and bytes is measured in `bench/varlen` of the repository
(`README.md`, `VM_GROWTH.md` and `LIMIT.md`).

### Limits and container rules

- One payload is at most 2 GiB - 8 bytes (offsets inside a payload are 32-bit). If
  `maximum_capacity` exceeds it, creating the buffer fails immediately with `XBadAlloc`, error
  code `capacity_exceeded`, and a message stating the limit. Split larger data across several
  buffers. All limits are in section 5.1.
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
buf.edit([&](World& w) {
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
buf.edit([](World& w) {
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
  `XBUFFER_ORDINARY_RECORDS`), as for `stable_erase_if`. A `std::array` of numbers in it is fine; an
  element with a `std::array` of strings or containers cannot be sorted or swapped.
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
| `clear()`, `assign(…)`, `= range` | All invalidated | Same as `std::vector`; `clear()` keeps capacity. The old elements' bytes stay in the slack by default; `XBUFFER_SCRUB_ERASED=1` zeroes them (DEPLOYMENT section 4.1) |
| `XString` assignment, `clear()`, `reserve()` | Previously obtained `view()`, `data()`, `c_str()` invalidated | Same as `std::string` |
| `XSet` `insert`, `emplace`; `XMap` `try_emplace`, `emplace`, and `insert_or_assign` / `operator[]` inserting a new key | Insert position and later invalidated; all on growth | Same as `std::flat_set`, `std::flat_map`; **unlike `std::set`, `std::map`** (where inserts do not affect other elements) |
| `XMap` `insert_or_assign` on an existing key | Other elements unaffected | Same as std |
| `XSet`, `XMap` `erase(key)`, `erase(pos)`, `erase(first, last)` | The first erased element and later invalidated | Same as `std::flat_map`; unlike `std::map` |
| Reading or changing existing element values (container length unchanged) | All valid | Same as std |
| Move assignment within one buffer, `a = std::move(b)` | `b`'s elements do not move; they now belong to `a`, and `b` becomes empty; `a`'s old elements are invalidated. Across buffers it is a copy and `b` is unchanged | Same as `std::vector` move assignment |

- Growth can sometimes happen in place (when the container's block is at the end of the region),
  and then addresses do not change. That is not promised; write code as if "growth invalidates
  everything".
- When an element moves, the child data it owns usually stays put: the container header is rebuilt
  at the new position and still points at the original block. This is also an implementation detail,
  like small-string optimization in `std::vector<std::string>`; do not rely on it.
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
| `save_verified`, `save_verified_into`, `save_compact` | Unchanged (only shrinks the logical length) | Valid | Unchanged |
| `XReceiver::reload`, `XReceiver::prepare` (section 4.7), `reset()` | Unchanged (mapping reused); a movable slot that cannot hold the new content switches storage (section 3.4) | All invalidated; proxies are stale (take `root()` again) | +1 |
| `XReceiver::commit` | Unchanged | The span `prepare()` gave is invalid | +1 |
| `relayout()` (section 4.4), and the one the library makes when the storage would get longer or pass the maximum (section 3.4) | Unchanged (rewritten in place); a movable slot it leaves under a quarter full is exchanged for a smaller one | All invalidated; proxies (`XRef`, nested ones too) stay valid and re-resolve | +1 (unchanged when nothing is shed or the call is refused) |
| `src.clone_into(dst)` | dst unchanged (mapping reused); a movable-slot dst that cannot hold it switches storage (section 3.4) | Everything previously in dst invalidated, dst's proxies are stale (take `root()` again); `src` unaffected | dst +1 (unchanged when a self-copy is rejected) |
| `clone()` | The result is a new buffer with the source's limit, growth policy, pool and `XStorage::Pinned`; its storage is chosen as at creation (section 3.4) | Source unaffected | New buffer starts at 0 |
| `XBuffer<T>::load`, `XReceiver::load` | The result is a new buffer | Other buffers unaffected | New buffer starts at 0 |
| `XBuffer<T>` move construction, move assignment, `swap` | Unchanged; storage moves with the object | Still valid, but now belong to the other object | Both +1 |
| Destruction | Released | All invalidated | n/a |

- A proxy compares the version on every access and re-resolves only when it changed. When
  handling several events from one packet, **pin once per packet**: one `edit()` scope around the
  packet, with plain references inside it, instead of a proxy access per event (the buffer may grow
  in the scope; do not reload it there).
- The payload contains no absolute addresses, so between any two operations the region's bytes can
  be copied elsewhere as a whole and used there (that is what save and load do); but the copy is a
  new buffer and references at the old address do not point into it.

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
proxies outside, and automatic growth hold for a buffer of any size on any storage. This section
lists the cases with other rules, then says where buffers live and when they move, for tuning.

**Cases with other rules**

- **An address that must never change**: a plain reference kept outside a scope, a pointer handed to
  other code. Create or load the buffer with `with_storage(XStorage::Pinned)`; a small limit does not
  give a fixed address, and `address_stable()` tells which buffers have one. Such a buffer (its
  `clone()` too) is never laid out again by the library either, so plain references into it stay valid
  across proxy operations on other fields. An operation that finds no room records
  `capacity_exceeded`: call `relayout()` yourself, take the references again and retry.
- **`plain_root()` outside a scope.** Operations on it never move the payload: they grow it up to the
  end of its storage and then throw `XBadAlloc`. The reference itself dangles after the next move, so
  use it on `Pinned` storage only.
- **Very large growth in one scope, or in many scopes at once.** While a scope runs, content that
  outgrows its slot goes into addresses shared by the process. One scope can take a buffer to about
  1 GiB this way (32 MiB on iOS, 16 MiB on 32-bit hosts), and 26 buffers whose scopes are open at the
  same moment can each grow to 64 MiB (measured on Linux x86-64), many more while they stay under
  4 MiB. Past that the operation has no effect and the buffer records `borrowed`; the end of that
  scope moves the buffer to storage with the room it asked for, so the same scope works when it is
  run again (after `clear_error()`). `edit(f, expected_growth)` avoids this: it moves the buffer to
  storage of its own before the scope opens. Several scopes or proxies do as well. A buffer that is
  on VM storage already reaches its whole limit inside a scope and needs none of these addresses. A
  root type that contains itself (a tree of nodes, for local use only) cannot use them: a scope that
  needs more than its slot records `borrowed` and works when it is run again.
- **Replacing the content inside a scope** (a reload, a key delta, `clone_into` with this buffer as
  the destination) works as long as the storage the scope started with holds the new content;
  otherwise the call is refused with `borrowed` and nothing changes.
- **The image inside a scope**: read it with `bytes()`, not from the address of the root with
  `get_size()`. A buffer that grew past its slot is in more than one piece until the scope ends, and
  `bytes()`, the `save*` calls and `clone()` read it as one (they copy it first). What `bytes()`
  returned there stays valid until the next call that reads the image, or the end of the scope.
- **Growth policies other than the default** (`maximum_capacity(bytes).with_growth(...)`).
  `XGrowPolicy::Explicit` never grows the payload under plain references (inside a scope the buffer
  records `out_of_storage` when the current size is used up); it is for programs that must see every
  growth. `XGrowPolicy::Automatic` takes storage of the whole limit at once, so its address is fixed
  (its content can still be laid out again, below).
  `relocating(maximum)` starts in a reservation sized from the first content: twice the initial size
  (or the loaded payload) rounded up to a power of two, from 64 KiB to 1 MiB
  (`relocating_first_reserve`; `with_reserve(bytes)` chooses it). It moves to a larger one when that
  is used up; a scope does not grow past the reservation (`borrowed`, and the same scope works when
  it is run again), and `edit(f)` moves it first when more than half is used.
- **Host callbacks.** Do not call `grow()` from a host callback of the same buffer (`new_handler`,
  the predicate of `stable_erase_if`).

**How the storage is chosen.** When a buffer is created (`create`, `load`, a receiver's `load`) the
storage follows from the parameters (the low-level `storage_kind()`, section 11, reports it):

| Storage | Chosen when | Address |
| --- | --- | --- |
| VM (`XStorageKind::Vm`) | With an `XBufferPool`; `with_storage(XStorage::Pinned)`; Automatic with a limit above `SLOT_MAX`; initial size above `SLOT_MAX` | Fixed for the whole lifetime |
| Pinned slot (`PinnedSlot`) | Automatic or Explicit with a limit of at most `SLOT_MAX`: one slot of the whole limit | Fixed for the whole lifetime |
| Movable slot (`MovableSlot`) | Everything else, the default: the smallest slot that holds the initial size or the loaded content, whatever the limit | Changes at the points below |

- `SLOT_MAX` defaults to 256 KiB − 64 B and can be changed at compile time with
  `XBUFFER_SLOT_MAX_BYTES` (a power of two; 0 disables slots). Slots come from a slab inside the
  library, in power-of-two classes, so small messages no longer reserve a range of virtual address
  space per buffer; creating and destroying a slot takes no system call. The slab reserves its
  addresses in large ranges (DEPLOYMENT.md section 5).
- So a limit costs no memory: a default buffer with 1 KB of content sits in a 1 or 2 KiB slot whether
  its limit is 8 KiB, 256 KiB or 64 MiB.
- A default-constructed (or moved-from) `XBuffer<T>` has no storage and can go straight to
  `XReceiver::reload`, or to a key delta in `XReceiver::apply_delta`: it gets its storage as the
  receiver's `load` would, from the receiver's `MaximumCapacity` (limit, growth policy, pool,
  storage kind), and a wire or key delta above that limit is refused with `capacity_exceeded`. From
  then on the buffer has its own limit, which later reloads keep.

**When a buffer moves.** Proxies re-resolve after a move; plain references, element pointers and
borrowed spans from before it are invalid. No move happens while a scope runs. A movable slot moves at
these points, each time to a larger slot (about twice the size; past `SLOT_MAX` it moves to VM and is
address-stable from then on):

- a container operation through a proxy (`root()`, field accessors) that needs more room than the
  slot has. A default `create(4096)` buffer that receives 20,000 `int64` `push_back` calls through
  a proxy moves 6 times and ends in VM storage;
- the end of an `edit()` whose content outgrew the slot: the scope wrote later blocks into a second
  range of addresses, and its end copies the content once into storage that holds it (the smallest
  slot that does, or VM above `SLOT_MAX`). The same at the end of a scope in which an operation was
  refused with `borrowed`;
- the entry of `edit(f, expected_growth)` when `expected_growth` bytes do not fit. The hint is for
  speed: it saves the copy at the end when a batch will outgrow the slot;
- `grow()` past the current slot;
- a send (`save_verified`, `save_delta`, their `_into` and `try_` forms) after a free that could not
  be recorded: a small block freed when the free directory had no room. The send recomputes the
  free blocks and first makes room for the directory, as a proxy's growth would. Inside a `read()`
  or `edit()` scope the buffer stays where it is, and the send takes the image from a copy that has
  the room;
- a reload (`XReceiver::reload`) whose content does not fit (without copying the old content);
- `set_growth_policy(XGrowPolicy::Automatic)`, which moves to storage of the whole limit.

`read()`, `shrink_to_fit` and `reset()` never move.

**When the content is laid out again.** Freed blocks are reused but not joined, so before the storage
gets longer the library looks at them. When they are at least half of the used bytes, it does a
`relayout()` (section 4.4) instead, which sheds them and the spare capacity and leaves room for the
container that grows. It also does one for a proxy operation that would pass the maximum. So an object
of steady size stays at about two to three times its content however long it is edited. The spare
capacity of containers does not count as free: an object whose containers are appended to or reserved
again and again can hold more, and your own `relayout()` drops it.

- It happens in a proxy operation, at the entry of `edit(f, expected_growth)` and of a proxy `batch`,
  at the end of a scope that grew and at the commit of a transaction that grew: never inside a scope
  or transaction, except for a proxy operation of a transaction at the maximum.
- Plain references dangle and proxies re-resolve, as after a move, but on every storage. Under the one
  rule of section 3 nothing changes for your code. When the content is left under a quarter of its
  slot, the buffer moves to a smaller one (after the commit, inside a transaction).
- It never happens to a buffer with `XStorage::Pinned`, to a replica that applies deltas, or to a root
  that `relayout()` does not take (one without a schema name, for local use).

**Slots in the process.** Released slots stay in the process for the next buffer to reuse (zeroed
before being exposed again) and count toward resident memory like a pool; `trim_slot_storage()` drops
the pages of free slots and `slot_storage_stats()` reports usage (storage tuning, section 9). The
pages of free slots are kept up to `XBUFFER_SLOT_RETAIN_BYTES` (64 MiB by default) and discarded above
it: a free slot of a page or more counts with every page it used, and then keeps no page at all (its
list entry lives outside the slot); a smaller one shares its page with other slots and keeps it. A
process that builds and destroys more buffers than the budget holds, again and again, gets those pages
from the system each time; a larger budget avoids that. Each thread keeps some free slots, idle
windows and up to 64 free control blocks (4 KiB; a buffer takes one with its first proxy) for its own
next buffers, so threads that build and destroy buffers do not wait for each other;
`trim_slot_storage()` gives back those of the calling thread. When GCC targets MinGW/Cygwin, TLS is
emulated (emutls) and caches may be freed before destructors run at thread exit, so on those targets
the caches are off and everything uses the global structures (`XBUFFER_THREAD_CACHES` defaults to 0
there and to 1 elsewhere; Clang targeting MinGW uses native TLS and keeps the caches).

**Limits on a trusted link (experimental, since 2.3.0).** On `from_server` and
`server_peer` with the `admit` check, a reload, load or delta whose content the sender grew past the
destination's limit (or the receiver's, for a buffer without storage) raises that limit and runs once
more: to what the content needs or twice the old limit, whichever is larger, up to the payload limit.
Only the value changes; the storage is chosen by content as for any growth, and if the second attempt
fails the old limit is put back. The full check (`XCheck::full`, and `admit` in builds where
`XBUFFER_FORCE_FULL_CHECK` turns it into full) and `from_client` keep refusing with
`capacity_exceeded`.

**Changing the limit (experimental, since 2.3.0).** `set_maximum_capacity(bytes)` makes `bytes` the
buffer's limit. Storage that cannot reach the new limit by itself (a pinned slot, a VM reservation without
`Relocating`) moves now, to the storage a buffer created with the new limit and this content gets. It
is refused (nothing changes) inside a pin scope, below the storage's current size, past the payload
limit and for a pooled buffer. The library never raises a sender's limit by itself: when a proxy
operation or a transaction fails with `capacity_exceeded`, the business code refuses the change, moves
the content elsewhere, or raises the limit with this call and runs the change again.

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

world.edit([&](View& w) {                  // pinned scope: plain references, as fast as a plain struct
    for (Unit& x : w.units) x.hp -= dmg;
    w.units.emplace_back().id = 8;         // growth is fine here too; w does not move
});
```

- **Proxy (`XRef<T>`)**: returned by `root()` and `reset()`.
  It remembers the buffer's control block and a path (root offset; container + index; map + key),
  compares a version number on every access, and stays valid when the buffer moves (including when
  the `XBuffer<T>` object itself is moved), after `relayout()` and after a delta that is not a key delta;
  after the buffer is destroyed or its content is replaced (`reset`, a reload, `clone_into` with this
  buffer as the destination, a key delta) it becomes stale: reads give value-initialized results and
  writes return false.
  A write through a stale proxy of a buffer that still exists also records `stale` in that buffer,
  which then refuses to send until `clear_error()`. Take `root()` again after the content is replaced.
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
- **A proxy that names nothing** reads as an empty value. A write through it does nothing and records
  why: `out_of_range` for an index past the end, for `find(key)` of a missing key (also when the key is
  inserted later: like `end()`, take `find` again) and for `get<A>()` while the variant does not hold
  `A`; `no_root` for the root of a default-constructed or moved-from buffer.
- **Field accessors**: `XBUFFER_RECORD` / `XBUFFER_RECORD_DERIVED` generate a member function of the
  same name for each listed field that returns the field's proxy; when the bases also have field
  lists, derived records get accessors for the base fields too. When a field name equals one of
  the proxy's own functions (`get`, `set`, `rebind`, `field`, `member`, `valid`, `error`) the proxy's function
  wins; use `field<&T::m>()` for that field. Proxies of C array fields have `size()`, subscripts and
  iterators; out of range gives an empty proxy. Accessors are ordinary member functions with no
  reflection or exceptions, and work on MSVC and in no-exception builds.
- **Failures do not throw or crash**: an allocating operation that cannot be done has no effect,
  returns false (or an empty proxy), and records the first error in the buffer (`error()`:
  `capacity_exceeded`, `out_of_storage`, `borrowed`, `stale`, `out_of_range`, `no_root`,
  `invalid_argument`); later allocating operations fail immediately and the buffer refuses to send until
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
  recorded failure (f does not run then). An `XException` or `std::bad_alloc` that leaves f is recorded
  like a failed operation; any other exception passes through `edit()`, and what f wrote before it stays.
  Use a scope on hot paths and to hand data to existing code that takes `T&`.
  `edit(f, expected_growth)` is an optional hint for speed (section 3.4).
- **Hardened builds**: when compiled with `XBUFFER_PIN_QUARANTINE=1`
  (the default with `XBUFFER_HARDENED=1`), reclaimed blocks are reused only after the scope ends, so
  invalidated references still read the old content; in those builds the save, delta and clone calls
  refuse inside any pin scope with `borrowed`: save, send and clone after the scope returns
  (section 3.6).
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
- With `XBUFFER_HARDENED=1` or `XBUFFER_PIN_QUARANTINE=1`, save, send and clone outside pin scopes.
  Blocks freed inside a scope rejoin the free directory only when it ends, so an image, delta or clone
  made inside one would not be exactly covered by live blocks and holes, and full-tier receivers would
  reject it. These builds therefore refuse `save_verified`, `save_verified_into`, `save_delta`,
  `save_delta_into` (both overloads), `clone`, `clone_into` and their `try_*` forms inside any
  `edit()` or `read()` scope, whether or not a block was freed: the call throws `XException` with
  `XErrc::borrowed` (without exceptions the fatal handler runs; the `try_*` forms return the
  error), the buffer is not changed, no failure is recorded on it and an output string is left
  empty. The exception is recorded by `edit()` when it leaves `f` (section 3.5), so save after the
  scope returns; a delta stream simply continues with the next call. `save_compact` writes a new
  layout and works inside a scope. Default builds are not affected.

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
  which start on an 8-byte boundary: `XReceiver::view<T>(wire)` (section 8). The bytes stay in place,
  unchanged, while any thread uses the view; a memory-mapped file works too.

Two threads that make the first proxy of one buffer at the same time break this rule too, but
since 2.2.0 they no longer leave a proxy on a released control block: the block is published with
a compare-and-swap, so both threads get the same one. Overlapping scopes on one buffer are still
not safe in any build.

**Checking the rule in debug and test builds.** Define `XBUFFER_USE_CHECK=1` in every unit of a
debug or test build. It checks this rule and the one for borrowed wires (section 4.6). While one
thread runs an `edit()` or `read()` scope, `transact()`, a proxy batch, a proxy write that
allocates, `save_delta_into`, `apply_delta_verified` or `touch()` on a buffer, another thread that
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

It is off by default in every build, `NDEBUG` or not. The member changes the buffer's layout, so
`XBUFFER_USE_CHECK` is part of the configuration check (section 5) and units built with and
without it do not link together. Tying it to `NDEBUG` would make every program that links a debug
unit with a release unit fail to link; and without that refusal, a hold taken by code from one
unit could be released by code from the other that never saw it, so the check would stop a
correct program later. The repository's own tests turn it on in Debug.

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
zone.edit([](Zone& z) {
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

- A wire is the buffer's image: a 40-byte header, then the payload with its free blocks (a sparse
  wire has an extent table after the header; see [WIRE_FORMAT.md](WIRE_FORMAT.md) section 3). By
  default (`XWireEmission::automatic`) a buffer whose free blocks are at least 512 bytes and an
  eighth of the image (after many edits) is sent as its compact wire (`save_compact`, below):
  the same contents, laid out afresh, faster to send and receive than the churned image. Spare
  capacity counts too: a vector that grew to at least 1 KiB of capacity and then shrank to a
  quarter of it or less (`pop_back`, `erase`, `resize`, `clear`, `stable_erase_if`, a shorter
  assign) is remembered by its buffer (up to 8 of them, on the host only), and its spare is
  added to the free bytes for this choice. From 16 KiB of image the choice also reads the
  containers held directly in the root object (its members and the records it holds by value,
  not the containers inside container elements): `push_back` doubles capacity, so a freshly built
  message can be up to half spare, and the spare beyond the slack the compact wire keeps (an
  eighth of each vector plus one element) counts as well. Below 16 KiB the image copy stays in
  L1 and is faster than the compact walk, so a small message is sent as its image whatever its
  spare. Any other buffer is sent as its image; only the
  bodies of free blocks in runs that are "at least 4 KiB long and made of free blocks of at least
  1 KiB" are skipped (for example the hole left by deleting many records at once), and the rest
  is copied in one go.
  `XSaveOptions{.emission = XWireEmission::free_runs}` always sends the image, and
  `XSaveOptions{.emission = XWireEmission::dense}` forces a full copy of it.
- A buffer at its maximum whose only free blocks are smaller than 24 bytes has no room to list them:
  every emission then writes the compact wire. A delta patches the image and cannot do that: it
  fails with `capacity_exceeded` until `relayout()` or a larger free makes room.
- The receiver needs no setting and accepts every wire kind, also the zero-run wires a 2.0.0 sender
  can emit (`XWireEmission::zero_runs`, removed in 2.1.0).
- To make the wire smaller, use `save_compact()` (or `save_compact_into(out)`): it walks the object
  graph in validation order and writes a compact wire (no holes) directly, without a temporary
  buffer, and leaves the source buffer unchanged. By default containers (except strings) with at
  least 8 elements get size/8+1 elements of slack, so the receiver does not have to move them as
  soon as it modifies them. Read-only or archiving receivers pass `XCompactOptions{.slack_div = 0}`:
  capacity equals length and the wire is smallest, but the receiver must move any container the
  first time it grows it. When only the slack would take the wire past the buffer's
  `maximum_capacity()` (a buffer more than about 8/9 full), it is written without slack, so a
  receiver with the same maximum accepts it.
- **Snapshots of state with nested containers: use `save_compact_into`.** The automatic emission
  counts the spare capacity of the containers held directly in the root object and of the vectors
  it remembers shrinking, not of containers inside container elements. In a state such as order
  books (an `XVector<Book>`, each book an `XVector<Level>` per side, each level an
  `XVector<Order>` queue) the dead bytes are mostly that uncounted spare, so `save_verified` and
  `save_verified_into` send the whole image: 20.9 MB in `bench/hft`, against 13.5 MB for
  `save_compact_into` with the default slack. Write late-join snapshots and checkpoints of such
  state with `save_compact_into`; a receiver on a trusted link reloads it with
  `XReceiver<XLink::from_server>::reload` (section 8). Measured on 2.0.0 (2026-12-03), a cold late
  join was ready in 16.4 ms with the compact wire against 37.1 ms with the image on a cloud Xeon
  VM. On Apple M4 memory bandwidth hides most of the difference (cold 2.78 against 2.93 ms; into
  a warm buffer the image was faster, 0.84 against 1.12 ms), which leaves the compact wire as the
  default that holds up on both machines.
- When forwarding received data to a third party (for example a server forwarding client A's uplink
  message to client B), rebuild it with `save_compact` before sending; do not `load` and then
  `save_verified` directly: the latter carries whatever bytes A wrote into holes and container
  slack to B unchanged. The rules and what `save_compact` does not cover are in
  [DEPLOYMENT.md](DEPLOYMENT.md) section 4.2.
- **A program that sends to clients should turn on three zeroing switches:**
  `XBUFFER_SCRUB_PADDING=1`, `XBUFFER_SCRUB_POPPED=1` and `XBUFFER_SCRUB_ERASED=1`, in every unit of
  the program (section 5), and `XBUFFER_SCRUB_RESET=1` as well when it calls `reset()` on one send buffer
  for different clients in turn. In the default build, elements removed by `pop_back` or `erase`, the
  padding of records and what the buffer held before `reset()` can go out in the image, and a client can
  read that old data. Cost, coverage and what to do without the switches:
  [DEPLOYMENT.md section 4.1](DEPLOYMENT.md#41-no-stale-data-in-the-wires-you-send).
- To assemble one message from several pieces of existing state without assigning them into a
  draft first, `save_compact_into` has a composing overload (experimental, section 9).
- Validation on load covers: header and version, schema identity, the free directory and its free
  blocks, a full graph walk from the root, and "live blocks + free blocks exactly tile the used area". If any check fails it throws
  `XException` and the root is never published. To avoid exceptions call `try_load`; see
  section 6.1.
- A loaded buffer can be modified and saved again; free space from before the save comes along in the
  image (the free blocks and their directory) and keeps being reused.
- `load` makes a new buffer each time and always runs the full check. A receiver that reuses one
  buffer per connection, or that serves a trusted link, uses `XReceiver` (section 8): it picks the
  check for the link and reloads in place. A transport that can write to an address you give it
  receives straight into that buffer (section 4.7).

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

### 4.2 Design conventions: which costs come from the contract

Two conventions are prerequisites for whole-region relocation (K0) and "what is sent is the arena
bytes" (K3, K5). Their cost falls on a few kinds of operations, and the contract will not change to
remove it. Below are the causes and what users can do.

**Convention one: one arena per buffer, with its own free blocks.** Free space is recorded in the
buffer's own payload (a directory block and the free blocks themselves) and travels with the image, so
after a whole-region move or send, further edits do not degrade (K5) and nothing depends on
process-global allocator state. The cost is that metadata is spread per buffer: the first edit of a
buffer that has gone cold reads its header and directory from memory.

- Remedies: keep buffers long-lived and reuse them message by message (`XReceiver::reload` /
  `reset()`, see [BUFFER_REUSE.md](BUFFER_REUSE.md)), so the mapping stays in place; concentrate
  mergeable edits on a few buffers.
- When you know which buffers are about to be edited while the data for the edit is still on its way
  (for example a battle result is being received and decoded), call `prefetch_for_update()` on those
  buffers first. It only issues non-blocking cache prefetches (owner map entry, owner word, arena
  header) and changes no content or
  allocation decision; the cold-metadata misses then overlap with receiving instead of being waited
  for one by one during the edit.
- **Many hot structures on one thread: one buffer per shard, not one per structure.** When one
  thread updates many small structures at a high rate (an order book per instrument, updated on
  every market data event), keep them in one buffer that the thread owns, with containers or an
  index-linked pool inside it. VM-backed buffers start on aligned reservations, so the root object
  and arena header of every buffer sit at the same offset modulo 2 MiB and compete for the same
  cache sets. With the 64 books of the `bench/hft` window in 64 buffers all 64 roots did, and
  callgrind's cache simulation counted 2.1 last-level misses per event, against none with all books
  in one buffer. Measured on 2.0.0 (2026-12-03) against a hand-written pool, one buffer per book
  took 1.74x (pool layout in each buffer) and 2.19x (nested containers) the pool's time on a cloud
  Xeon VM, and 1.69x and 1.77x on Apple M4; the same layouts with all books in one buffer took 1.00x
  and 1.39x (cloud), 0.84x and 1.29x (M4). Per-entity buffers ([GAME_SERVER_ARCHITECTURE.md](GAME_SERVER_ARCHITECTURE.md)
  section 2) remain the choice for entities that are saved, migrated or synced on their own and
  edited a few times per tick.

**Convention two: container slack is part of the payload.** Slack is sent with the wire like any
other bytes, and bytes newly exposed by growth must be zeroed first (uninitialized bytes must never
be sent). So the library does not reserve extra on your behalf: the first `assign` or copy
assignment into an empty container allocates only the length (later growth is usually geometric), and
`save_compact` with `slack_div = 0` also makes capacity equal length. The cost is that when a
received message is edited on the receiver, the first growth of a container must allocate, move the
elements and zero the newly exposed part; every new message starts over.

- When the final size is known, call `reserve` on the `XVector` / `XString` first to allocate once
  instead of doubling several times.
- When sending to a receiver that edits, use the default slack of `save_compact` (`slack_div = 8`:
  containers (except strings) with at least 8 elements get size/8+1), so the receiver's first insert
  does not move; read-only or archiving receivers use `slack_div = 0` for the smallest wire.
- When sending state across machines, keep the default emission (section 4): a churned buffer goes
  out compact with slack kept for the receiver's edits.
- When the receiver reuses buffers, after a reload growth within the previously used range is
  4 KiB at a time, so only the bytes it needs are zeroed.

Neither convention affects correctness or the wire format; the remedies above change only
performance, not semantics or the set of accepted wires.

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
- Both ends work in one generation (the handshake answered `same` for the root type): the same
  version, or versions of one add-only family, which take the same deltas (section 7).
- A buffer that sent `touched_only` deltas and will send none again (a replica's handed to a new
  primary) calls `stop_delta_tracking()` (experimental, section 9): its touch log goes, so its
  updates record no touches again; a later delta from it is one after a lost touch (a copy baseline
  compares the whole payload, a `touches` baseline sends a key delta).
- For a viewport onto a shared world, shared deltas (format XS 2.0) are written per record: the
  server encodes each changed entity once per tick, every connection that sees it gets the same
  bytes, and the client writes each record in place through `XReceiver<L>::apply_sync`. The
  receiving side is part of the stable scope; the library's sender (the viewport publisher) is an
  add-on (section 9). Usage, format and checks: [SHARED_DELTA.md](SHARED_DELTA.md); a complete loop:
  `examples/shared_delta.cpp`.

### 4.4 A sender that edits in place for a long time: `relayout()`

Nothing here is needed for correctness. Later writes reuse freed blocks, and the automatic emission
(section 4) sends the compact image when that pays. The library also lays the content out by itself,
in a write that needs longer storage while half of the used bytes are free, and in one that would pass
the maximum (section 3.4): a pause of one copy of the content. Calling `relayout()` yourself chooses
the moment of that copy, and keeps `used_end` lower.

It pays for a buffer that is edited in place tick after tick: freed blocks become holes
and grown vectors keep their doubled capacity, so `used_end` drifts to two or more times the size of
its compact image, and every path that pays per used byte keeps paying: a delta's comparison, key
deltas, a `touches` baseline's runs over whole containers, `clone()`, and the memory of every
replica, which holds the sender's layout. `relayout()` rewrites the content in place as the image
`save_compact` writes (the same values, preorder blocks, no holes, short strings inline, vectors with
the slack of `XCompactOptions{}`); `relayout_advised()` says when it pays. Call them between ticks,
after the tick's sends:

```cpp
// The sender's tick: edit, send to every receiver, then
if (world.relayout_advised()) (void)world.relayout();   // XBuffer<World>
```

When to leave the call out:

- **On a replica that applies deltas.** Only content this process edits may be laid out again: the
  next delta assumes the replica's bytes are the sender's (section 4.3). A replica takes the
  compact layout when its sender relayouts.
- **When spare capacity is kept on purpose, or the content is replaced every tick.** The hint counts
  spare capacity as waste: a buffer laid out once with `reserve()` so that its containers never
  move is advised at once, and the relayout gives the reserve back, after which the containers
  move again as they grow (with `touched_only`, touch a container that moved where it is now,
  docs/DELTA_SYNC.md section 1). A buffer whose content is replaced before each send (a load or
  `swap` of a received wire) is compact already: the hint measures each new content once (about
  2,000 instructions for the SLG demo's player) and never fires.

What it does:

- `relayout_advised()` is true when `used_end` is at least twice the used size of the last
  relayout of this content (or of the image a relayout would write, measured with one walk on the
  first call after the content changed hands: `create`, `reset`, a load, reload or `clone_into`, a
  move or `swap`). Afterwards it is a compare and a few loads. Under steady churn it fires a few
  times early on and then rarely; content that grows to twice its size triggers one relayout
  (which also drops the doubled capacity). After a known large shrink (a cleared inventory) call
  `relayout()` directly.
- After a relayout every plain reference, pointer, `span` and `string_view` into the payload is
  invalid and the epoch advances. `root()` (as a proxy) and proxies of fields and elements stay
  valid and re-resolve. The growth policy and the root's type and fingerprint stay, and so do the
  address, logical length and committed pages, unless the content now fills under a quarter of a
  movable slot: then it moves to a smaller one (section 3.4).
- Each delta stream from the buffer sends one larger delta next: a copy baseline compares the
  whole payload (about the size of a key delta), a `touches` baseline sends a key delta.
- It returns `XStatus`: ok also when the image would not be smaller (nothing changes then). It is
  refused, with nothing changed and nothing recorded, inside a pin scope (`borrowed`), on a buffer
  with a recorded failure (that `error()`), without a verified root of `T` (`no_root`), when the
  storage fails (`out_of_storage`) or the image's scratch cannot be allocated
  (`host_allocation_failed`; in no-exception builds, a failing host allocation for the `std::string`
  scratch terminates as the standard library does, see section 6.2). The scratch is the thread's and
  is kept up to 256 KiB.
- Cost (Character fixture, GCC 16): 0.5 us for 8 KB of used bytes, 9.7 us for 129 KB. Under
  steady churn with relayouts as advised, the instructions per tick of a delta compare fall 13-26%
  and of a `touches` delta up to 35% (more for larger content), and the sender's and the replicas'
  `used_end` by 28-42%.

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
| The free state is incomplete (section 3.4) | `nullopt`; it is not rebuilt | Rebuilds it, then saves |
| No root, or a recorded failure | `nullopt` | The error `save_verified` gives |
| Big-endian host | `nullopt` | Converts and saves |
| Inside an `edit()` that grew past the buffer's slot (section 3.4): the image lies in parts until the scope ends | `nullopt` | Saves it in one piece |
| Inside a scope in `XBUFFER_HARDENED` and `XBUFFER_PIN_QUARANTINE` builds | `nullopt` | `borrowed`, as `save_verified` |

`XWireEmission::dense` removes the first two rows: the image is borrowed with its free blocks, which are
then sent too. `nullopt` is a normal result and a later version may give it in other states, so never
assume that a state can be borrowed; an object that is edited often is refused often with the default
options. The form without a string never allocates, moves, writes or reports anything.

What `save_verified` may send, `borrow_wire` may send: the switches that zero old data
(`XBUFFER_SCRUB_*`) act when data is written, so they cover both, and data received from a client is
still rebuilt with `save_compact` before it is forwarded.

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
  `reload()` does (section 3.4).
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
  that is only read uses `view` (section 8), which copies nothing at all.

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
| All translation units of one executable or shared library set the `XBUFFER_` hardening switches, `XBUFFER_CHECK_UPLINK`, `XBUFFER_USE_PMR`, `XBUFFER_NO_EXCEPTIONS`, `XBUFFER_THREAD_CACHES`, `XBUFFER_USE_CHECK` and the storage sizes (`XBUFFER_SLOT_MAX_BYTES` and the others in `xbuffer_config.hpp`) the same way (the CMake option `XBUFFER_HARDENED` does this for every target that links XBuffer), and include the same XBuffer version (`xbuffer_version.hpp`: major, minor, patch and prerelease) | The program does not link: a duplicate symbol `XBUFFER_CONFIG_MISMATCH__...` (GCC, Clang on Linux and Android; with LTO the assembler reports it already defined) or `LNK2038` (MSVC, clang-cl, which compare the macro text; a version mismatch names `XBUFFER_VERSION`). On Apple it aborts before `main` with "XBuffer configuration mismatch" (the message also names different XBuffer versions). The `NDEBUG`-dependent checks are exempt, so debug and release units may link together; `-DXBUFFER_NO_CONFIG_CHECK=1` turns the check off |
| Before receiving untrusted input, limit the wire length, `maximum_capacity` and the number of concurrent buffers | Even a single valid wire can use a lot of memory |
| Little-endian platforms, 64-bit or 32-bit (i386 System V with `-malign-double`), with 8-bit bytes and IEEE 754 `float` and `double`; big-endian hosts only through the opt-in `XBUFFER_PORTABLE=1` extension ([contrib/portable](../contrib/portable/README.md)) | `static_assert` at compile time on other platforms (section 2.3) |
| On Apple deployment targets below macOS 14 / iOS 17 (tvOS 17, watchOS 10), `XBUFFER_USE_PMR` automatically defaults to `0` (header-only `XMemoryResource` without `<memory_resource>`); forcing `-DXBUFFER_USE_PMR=1` on those older targets requires `std::pmr` symbols absent from the older system libc++ | `#error` at compile time if `-DXBUFFER_USE_PMR=1` is forced on older Apple deployment targets |

### 5.1 Limits

| Limit | Value | When it is exceeded |
| --- | --- | --- |
| One payload (one buffer) | 2 GiB - 8 bytes (offsets are 32-bit) | `XBadAlloc` with `capacity_exceeded` when the buffer is created or an allocation would pass it. Split larger data across several buffers |
| `maximum_capacity` | Default 64 MiB (`XBUFFER_DEFAULT_MAXIMUM_CAPACITY`) or the initial length if larger; at most the payload limit; `set_maximum_capacity(bytes)` changes it (experimental, section 3.4) | An allocation past it fails with `capacity_exceeded` (plain references throw `XBadAlloc`; proxies return false and record the code). A received wire that declares more is rejected before anything is reserved, except on a trusted link with the `admit` check, which raises the limit (section 3.4) |
| Elements in one `XVector`, `XSet` or `XMap` | `max_size()` = (2 GiB - 16 bytes) / `sizeof(T)`, and what fits in `maximum_capacity` | `capacity_exceeded` |
| Growth by `push_back` / `insert` / `append` | Capacity doubles; when the doubled block does not fit, the container takes a smaller one, so one growing container fills `maximum_capacity`. Several that grow in turn leave freed blocks behind: a proxy write sheds them with a relayout, a write through a plain reference cannot | `capacity_exceeded` |
| `XString` length | Less than 2 GiB - 8 bytes; up to 10 bytes are stored inside the 12-byte header | `capacity_exceeded` |
| `XString` contents | Any bytes: there is no UTF-8 check and NUL bytes are allowed. Strings compare as unsigned bytes, so UTF-8 text sorts by code point | Not checked |
| Floating-point keys (`XSet<float>`, `XMap<double, V>`, ...) | NaN is refused: it compares false with every key, so it has no place in the sorted order. -0.0 and +0.0 are the same key, as in `std::set`. Infinities are ordinary keys | Inserting NaN inserts nothing: plain references throw `XException` with `invalid_argument`; proxies return false (batch `insert`: 0) and record `invalid_argument` |
| Alignment | Wire types and the root of every buffer: at most 8. Elements of containers in a local root that is never sent may be over-aligned | Compile error that names the rule (`alignas(16)` and SIMD vector members: use `alignas(8)` or a `float v[4]` array) |
| Members in one field list | `XBUFFER_RECORD` / `XBUFFER_RECORD_DERIVED` list at most 256 members (Clang's fold-expression nesting limit; GCC accepts up to 342) | Compile error. Group members into nested records |
| Recursive types | Not supported: a record cannot hold a container of itself, directly or through other records | Compile error when the record is used in a buffer |
| VM-backed buffers alive at once, Linux | About 32,700 per process: each takes 2 of the default `vm.max_map_count` of 65,530 mappings | Creating one more fails with `out_of_storage`. Buffers on slots do not count (small Explicit buffers and small `relocating(max)` buffers, section 3.4); or raise `vm.max_map_count` |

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
- Host memory: when the process heap is exhausted, the `try_*` entries return
  `host_allocation_failed`, or the code of what failed without its text. A proxy that copies its
  argument first (a string key or value that lies in the buffer itself) is `noexcept`: without memory
  for that copy the program ends.

### 6.1 Non-throwing receive entry points

Every receive entry point has a non-throwing version that returns `XResult<T>` (a value or
`XError{code, message}`) or `XStatus`. Validation is exactly the same as in the throwing version; on
failure the error code and text are what the throwing version would throw, and the buffer is left
in the same state (empty, without a root, after a failed reload).

```cpp
auto in = XBuffer<Profile>::try_load(wire, cap);         // XResult<XBuffer<Profile>>
if (!in) { log(to_string(in.code()), in.error().message); return; }
in->read([](const Profile& r) { print(r.name.view()); });

if (XStatus s = rx.reload(held, wire); !s) drop(s.error());   // XReceiver (section 8): never throws
```

`XBuffer<T>::load`, `try_load` and every receive function of `XReceiver` take a wire or delta as a
`std::string`, a `std::string_view`, any contiguous range of single bytes such as
`std::vector<std::uint8_t>`, `{pointer, size}` or `{first, last}` (`XByteView`; `view` takes the last two
with `std::byte` pointers only). The message of a failed receive starts with the function you called and
the check it ran, such as
`XReceiver::reload<T, full>(): not an XBuffer wire (bad magic)`.

Every `XReceiver` entry returns `XStatus` or `XResult`. There are also non-throwing lifecycle entries `try_create`, `try_clone` and `try_clone_into`, and non-throwing emit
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
| K4 | Receive checks in three tiers (below), the same for `reload` and `commit`; the full tier rejects truncation, out-of-bounds, overlap, incomplete tiling, invalid values and schema mismatch, deltas included; receive code that changed is fuzzed with ASan before the release, with no findings | `XReceiver`, `XBuffer<T>::load`, `apply_delta` |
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
| `XBUFFER_VERSION_STRING` | String literal: the content of the `XBUFFER_VERSION` file (for example `"2.2.0-rc.1"`) |
| `XBUFFER_VERSION_AT_LEAST(major, minor, patch)` | `1` when the headers are at least that version; compares major, minor and patch only, so a prerelease of X.Y.Z answers like X.Y.Z |

```cpp
#include "xbuffer.hpp"
#if XBUFFER_VERSION_AT_LEAST(2, 1, 0)
// use an interface added in 2.1.0
#endif
```

The unit that moves is the whole region (container heads cannot be copied on their own). A buffer moves
at receive, reload, `clone_into` and `relayout()`, and a buffer on a movable slot also moves when it
needs more room than the slot has: a container operation through a proxy, the end of an `edit()` that
grew past the slot, `grow()`, or a send that makes room for the free directory (section 3.4). Proxies follow it; plain references do not.

Receive checks have three tiers, chosen by the link a `XReceiver` serves (`xbuffer_receiver.hpp`):

| Tier | Default for | What it checks | What you can do after receiving |
| --- | --- | --- | --- |
| Trusted | Server to server, server to client, your own saved files | Wire header admission (fingerprint, limit, root offset) and the image bounds (extent table, total length); skips the graph walk and delta check-table maintenance | Read and write directly |
| Bounds | Client to server (`view`) | Wire header admission as above; one walk of the container headers from the root: every block inside the payload and aligned, size not above capacity, heap strings NUL-terminated, inline strings at most 10 bytes, bools only 0 or 1, total element bytes walked not above the payload size. Does not check block overlap, tiling, set/map key order or padding bytes | Read-only in place (`XView<T>`, const access only), no copy |
| Full | When modifying data sent by clients in place; can be turned on explicitly on any link | Full graph structure validation | Read and write in place, send again |

The trusted tier assumes the sender is your own service from the same build and the link has TLS or
mTLS or is on an internal network; it is not an entry point for untrusted input. Debug and sanitizer
builds still run full validation in the trusted tier. Data sent by clients is untrusted input: the
bounds tier only guarantees that reads stay in bounds, and the data is used read-only; to modify it
in place, use the full tier. A deployment whose clients are also its own code over a protected link
can build with `-DXBUFFER_CHECK_UPLINK=0`, so that the client link defaults to the trusted tier too
(receiving an SLG uplink order takes 9.6% fewer instructions); do not build a server that faces
outside clients that way.

```cpp
#include "xbuffer_receiver.hpp"

// Receivers are built per connection type, and the type decides the tier; there is no global switch and no trusted member on the buffer.
XReceiver<XLink::from_server> rx(maximum_capacity(16 << 20));   // client receiving from the server
XBuffer<Profile> held;                              // empty until the first reload
XStatus st = rx.reload(held, wire);                 // trusted tier: check the header, copy (the free directory comes along), no graph walk
XStatus full = rx.reload<XCheck::full>(held, wire); // explicit full validation on the same link
auto fresh = rx.load<Profile>(wire);                // XResult<XBuffer<Profile>>: a new buffer (a new mapping each time; use reload on hot paths)
XDeltaCursor cur;                                   // which delta stream held follows
XStatus d = rx.apply_delta(held, delta, cur);       // trusted-tier delta: checks only format, stream and version, block and hole bounds

XReceiver<XLink::from_client> up(maximum_capacity(64 << 10));   // server receiving from a client
if (auto v = up.view<Order>(wire)) {                // bounds tier: read-only in place, no copy
    const Order& o = v->root();                     // const access only; writes do not compile
    apply_order(world, o);                          // read the fields you need and write them into the server's own state
}
(void)up.reload(state, wire);                       // keeping and modifying a client's whole data (state: XBuffer<Profile>): full tier only; XCheck::admit does not compile
```

Preconditions of `view`: the wire is dense (no extent table; wires under 4 KiB are always dense, send
larger ones with `XSaveOptions{XWireEmission::dense}`), the bytes start on an 8-byte boundary, and
they are not changed or freed until you are done with the view. Sparse wires and misaligned bytes
return `XErrc::invalid_argument`. Bounds-tier results may be garbage (for example when two containers
share a block, or set keys are out of order and lookups miss), but no const access reads outside the
wire; since blocks may overlap, the walk is capped in total by the payload size, so a small message
cannot make the walk revisit the same large block over and over. On trusted links `view` defaults to
the trusted tier (only the wire header and that the root is inside the payload are checked); you can
also write `view<T, XCheck::bounds>` explicitly. With `XBUFFER_FORCE_FULL_CHECK=1`, `view` also runs
full validation on a copy and rejects whatever the full tier rejects.

The trusted tier accepts any V2 wire (every `save_verified` emission, `save_compact`), and as with the
full tier the result can be read and written in place and sent again. The trusted tier for deltas does
not build or maintain a check table (docs/DELTA_SYNC.md section 3); if the same cursor later switches
to the full tier, the first full delta validates the whole buffer once and rebuilds the check table.
`XBUFFER_FORCE_FULL_CHECK=1` makes the trusted tier run full validation: this is the default in builds
without `NDEBUG` and in ASan and TSan builds, and release builds can turn it on by hand for stress
tests or staged rollouts.

Preconditions: the receiver sets `maximum_capacity` (limits in [DEPLOYMENT.md](DEPLOYMENT.md)
section 5). No tier checks content: a well-formed message with changed field values is accepted.
K7 covers only toolchains that ran the checks ([CLIENT_TARGETS.md](CLIENT_TARGETS.md)).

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
| Viewport publisher additions | `xsync::XSyncTrackedDirtyTable` (`published_changes`), `xsync::XSyncConn<>`, the slot-aware `release(pub, cold, i, slot)`, a publication's retry and `abandon_publication(pub)`, `XSyncPublisher::interrupted()` | [SHARED_DELTA.md](SHARED_DELTA.md) |
| Ending delta tracking of a buffer | `stop_delta_tracking()` on `XBuffer<T>` | section 4.3 |
| Changing the limit (since 2.3.0) | `set_maximum_capacity(bytes)` | section 3.4 |
| Proxy transactions (since 2.3.0) | `transact(f)` on `XBuffer<T>` (and `transact<T>(f)` on `XUntypedBuffer`), `XErrc::aborted` | section 3.7 |
| Hash map for large maps that change often (since 2.3.0) | `XHashMap<K, V>` in `xbuffer_hash_map.hpp` | section 3.8 |

The trading add-ons (the id index `XIdIndex` and shared memory publication) are not part of the
library: they are in [contrib/trading](../contrib/trading/README.md).

**Viewport publisher.** The server encodes each changed entity once per tick and every connection
that sees it gets the same bytes; receiving them (`XReceiver::apply_sync`, section 4.3) is stable.
Usage and the target interface: [SHARED_DELTA.md](SHARED_DELTA.md); a complete loop:
`examples/shared_delta.cpp`.

**Viewport publisher additions.** `XSyncConn<>` serves root-only and fixed-table subscriptions; `XSyncTrackedDirtyTable` lists the
entities that produced a change body this tick for an interest manager. A dirty table's publication
that throws is retried, or given up with `abandon_publication(pub)`: the entities not yet sent go
out with the table's next publish, and an entity whose source keeps failing holds back no other.
`XSyncPublisher::interrupted()` says whether a publish that threw left such a publication; when it
did not (the copy of the range threw), the range is passed again. Keep a range until `publish`
returns: a retry that threw may not have taken it.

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

The pool only reuses mappings (zeroed before being exposed again); it skips no validation and does
not change the wire. It matches on the exact `maximum_capacity`, so use the same limit for the same
kind of message. Free mappings still hold address space and touched pages: the three `Limits`
(block count, reserved bytes, accessible bytes) cap how much is kept, and `pool.clear()` releases
everything. A mapping reserves its maximum capacity rounded up to whole pages (`reserved_bytes()`),
so a reserved-bytes limit of exactly n x `cap_bytes` keeps only n - 1 mappings.
`trim_slot_storage()` and `slot_storage_stats()` manage the slots of section 3.4;
`with_storage(XStorage::Pinned)` asks for an address that never changes; `accessible_bytes()` and
`reclaim_tail_pages()` report and give back the committed pages of one buffer.

**Prefault before a latency-critical period.** The OS supplies a page of a buffer's storage on its
first write: a minor page fault. A long-running state service (an order book replica, a game world)
pays those faults during the session, on the updates that first write fresh pages (new pool records,
a pool or level array growing into unused space), and a takeover's copy pays one per page of its new
buffer. `buf.prefault()` makes every page of the buffer's current storage resident and writable
beforehand, without changing a byte, the size, the limit or the address. It covers the size `create`
and `grow()` gave (with the containers' reservations inside it), not the growth limit. On Linux it is
one `madvise(MADV_POPULATE_WRITE)` (kernel 5.14 and later); elsewhere, or when that call fails, an
atomic "or 0" on one byte of each page (one write fault each). It works on VM and slot storage (a
small slot buffer gains little) and can be called again (after a `grow()`, say); it takes
milliseconds and is not for a hot path. For a state service:

1. Before the open, create the buffer and reserve its containers to the sizes of the worst day (pools,
   level arrays, `XIdIndex::reserve` from contrib/trading), then call `prefault()`.
2. On Linux, build the service with `XBUFFER_RETIRE_DISCARD_BYTES=0`. By default the library gives the
   whole pages of a retired block of 16 KiB or more (a vector that outgrew its block) back to the OS,
   and they fault again when the block is reused. The switch is part of the configuration check
   (section 5), so the whole program uses one value; its default does not change.
3. To promote a replica, create a standby buffer with the replica's size and limit before the open,
   `prefault()` it, and at the takeover call `replica.clone_into(standby)` instead of
   `replica.clone()`. [`examples/trading`](../examples/trading/trading_state.cpp) does all three but
   the build switch; [`demo/trading`](../demo/trading/README.md) does all three between processes.

What it saves depends on what a page fault costs on the platform. In the trading bench
(`bench/hft/README.md`, `--l6`: ten minutes of Nasdaq ITCH into a 64 MiB state), on a cloud x86_64
VM (4 KiB pages, about 2 us a fault) `prefault()` took the window's faults from 5,825 to 429 (0 with
the switch of item 2 at 0), 15 to 16 ms of faulted updates, and the takeover copy from 24.9 ms
(`clone()`) to 7.2 ms. On an Apple M4 (16 KiB pages; record only) it took the faults from 1,339 to 0,
about 2 ms over the ten minutes, and the takeover from 2.6 to 1.4 ms. Instructions per update are
unchanged. The price is the whole storage resident from the open (28 to 39 MiB more peak RSS there)
and the call itself (2 to 19 ms there). The longest stall left, up to about 0.1 ms on the M4, is a
pool's copy when it outgrows its reservation, which only a larger reservation per book removes.

**Composing sender option.** The composing overload of `save_compact_into` writes one message from
several pieces of existing state without assigning them into the draft first:

```cpp
auto& msg = req.plain_root();               // req: XBuffer<BattleMsg> on storage that never moves; the draft
msg.battle_id = id;                         // scalars are set directly as usual
req.save_compact_into(out, {}, xassign(msg.attacker, att), xassign(msg.defender, def));
```

The wire equals the result of `msg.attacker = att; msg.defender = def;` followed by
`save_compact_into` (both tight and default slack), but the draft, `att` and `def` are unchanged and
nothing is allocated in the draft. Each target is a member subobject or array element of the root
object (any depth, scalars allowed), not an element inside a container; targets must not overlap; a
source has the same type as its target and may live in any buffer, or be another part of the draft
(all sources are read with their values from before the call); a source containing containers must
be a valid object in some buffer, which the sender does not validate. Implicit padding bytes of a
target are written as 0. An assignment needs both a source and a target. Breaking a rule or
exceeding the wire limit throws `XException` (`invalid_argument` for a rule) and leaves `out` empty.
The string object and its characters must not meet the draft, an assignment descriptor or a source;
builds with `XBUFFER_SAVE_SELF_CHECK` (part of `XBUFFER_HARDENED`) refuse such an output with
`invalid_state` and leave it as it was, other builds check it against the draft only.

**Compact wires into caller storage.** `save_compact_into(std::span<char>, options, assignments...)`
writes the compact wire into a caller's packet slot and returns its length: a wire longer than the
span leaves the span as it was and returns the length it needs (an empty span asks for it).
`save_compact_at(out, offset, options, assignments...)` writes it at `offset` of a string, after the
bytes already there (`offset == out.size()` appends), reads its inputs before the string grows,
and returns its length. Both write the bytes the string form writes after the same assignments,
under the same rules; an output that meets the draft, an assignment descriptor or a source is
refused (`invalid_state`) and left as it was, and a failed offset form keeps the bytes before
`offset` and leaves no partial wire after it. The `try_` forms return the error in every build. An
untyped buffer names the root (`save_compact_at<Msg>`). Usage: [BUFFER_REUSE.md](BUFFER_REUSE.md).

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
