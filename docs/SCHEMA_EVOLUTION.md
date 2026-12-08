# Schema evolution

A type changes over releases in one of two ways, and the library treats them differently:

- A **compatible change** adds a field in bytes the previous version reserved. The versions keep one
  fingerprint and the same bytes, so programs of every version read and write each other's data with no
  run-time step, in both directions, on every path (whole wires, image deltas, shared deltas, stored
  images). Servers and clients update in any order.
- Any other change starts a **new generation** with a new fingerprint. Programs of different generations
  do not talk: the handshake refuses the peer, and both ends update together. Stored data of an older
  generation is converted by the application (section 6).

Nothing converts messages per peer. The wire format (3.0) is the same for every version: an old version's
wire is simply the wire written by the old program.

| Header | Which end | Contents |
| --- | --- | --- |
| `xbuffer_schema_family.hpp` (in `xbuffer.hpp`) | Both | `XSpare<N>`, `XBUFFER_SCHEMA_FAMILY` (sections 2 to 5) |
| `xbuffer_handshake.hpp` | Both | Handshake messages `XSchemaHello` / `XSchemaHelloAck`, `make_schema_hello`, `accept_schema_hello`, `read_schema_ack`, `peek_wire_fingerprint` |

Both compile in the C++20 field-list build (`XBUFFER_RECORD`) and the reflection build, with and without
exceptions; the field-name digest and every check are the same under both backends. The stored-data
converter (`xbuffer_evolution.hpp`: `XBUFFER_SCHEMA_LINEAGE`, `evolve_load_verified`, `evolve`) and the
freeze tool (`xbuffer_schema_freeze.hpp`) were removed on 2026-12-08; the last commit that has them is
`1af2bfa` ([ARCHIVED_EVIDENCE.md](ARCHIVED_EVIDENCE.md)).

## 1. The rule

A later version only adds fields, and only inside bytes the previous version reserved with `XSpare<N>`.

| Change from the previous version | Kind |
| --- | --- |
| A new field of a plain type (scalar, enum, array or record of them) inside an `XSpare<N>` member; the rest of the spare bytes stay `XSpare` | Compatible |
| The element type `XSpare<N>` of a container (for example `XVector<XSpare<16>>`) becomes a plain record of N bytes | Compatible: this is how a list is reserved |
| Two later versions that each add other fields to one version (branches) | Each is compatible with that version; the two refuse each other at the handshake |
| A field removed, renamed, moved to another offset, retyped (also `int32` to `uint32`, another enum underlying type, another container kind or element size) | New generation |
| A new field in padding, after the end of the record, or overlapping a field | New generation: the record's size and every offset stay in a compatible change |
| A new field that holds a container (string, vector, set, map), even inside a record | New generation: an older program's compact walk would drop its block |
| Spare bytes that become padding | New generation: they stay a field or `XSpare` |

A compatible change needs one declaration and nothing else (section 3). A new generation needs both ends
updated together on the network, and a conversion of stored data by the application (section 6).

## 2. The first release: reserve and handshake

Two things in the first release decide how cheaply later releases go.

**Reserve bytes.** `XSpare<N>` is N bytes, alignment 1, zero by default. A program never writes anything
but zero into its own spare members and never reads them; every check treats them as opaque bytes, so a
newer peer may keep fields there. It has its own token in the wire signature (`spare[N]`), so `XSpare<8>`
and `std::uint8_t[8]` are different layouts.

Put the spare member last, where it also fills the tail padding of the record, and size it for the fields
you expect: 8 bytes per frequently repeated element record and 16 at the root are a common choice. The
bytes cost in every image and on the wire: in the SLG example (8 bytes per hero, 16 at the root) the image
grows by 6.3%, by 3.0% after zstd level 3: zero bytes compress well. A list a later version will need
is reserved as `XVector<XSpare<16>>` (an empty vector costs its 12-byte head). A type without spare
bytes can only change by a new generation.

**Handshake on every connection.** Each side first says which version of each root type it works in;
only then come ordinary messages. The frame format is up to the application;
`examples/schema_handshake.cpp` is the simplest length-prefixed version.

Client (never throws; builds without exceptions):

```cpp
send(make_schema_hello<game::Player, game::Chat>("client-1.4.2"));
XSchemaAckResult r = read_schema_ack<game::Player, game::Chat>(receive());
if (!r) show_update_prompt(r.message);   // the server works in another generation
```

Server (never throws):

```cpp
std::string ack;
XSchemaHelloResult peer = accept_schema_hello<game::Player, game::Chat>(hello, ack, "server-12");
if (!peer.valid) close();                 // not a handshake message; ack is empty
send(ack);
if (!peer.accepted()) close();            // the ack names the refused root types
// from here on: the same load / save calls as between two programs of one version
```

- For each root type the hello carries the root type id, the fingerprint (`schema_hash`) and the field-name
  digest (`name_digest`, section 8); `make_schema_hello` also lists the earlier versions of the type's
  family as `known` entries. The ack has one verdict per root type: `same` (the peer works in this
  program's version or another version of its family, earlier or later), `reject_unknown` (another
  generation: no version of the family has that fingerprint) or `reject_names` (the fingerprint of the
  family under field names no version has: a rename, or a branch).
- Between servers, the side that connects uses `make_schema_hello<Roots...>(label, XSchemaRole::server)`;
  the verdicts are the same.
- Verdict 1, `convert`, is retired: no program writes it, and `read_schema_ack` reads an ack that has it
  (from 4.2 or earlier) as a rejection.
- Without a handshake, `peek_wire_fingerprint(wire)` gives the root type id and fingerprint a wire
  carries, and the load (`XBuffer<T>::load`, `XReceiver`) refuses a wire of another fingerprint.

## 3. Adding a field

1. At release, keep the released version's types in the code as a pinned snapshot header (section 7), for
   example `game_v1::Player`.
2. In the working version, take the new field from spare bytes.
3. Declare the working version the next version of the released one, at global scope, after the field
   lists:

```cpp
using namespace xbuffer;
namespace game_v1 {  // as released: 24 and 40 bytes
struct Hero { std::int32_t id{}; XString name; XSpare<8> spare{}; };
struct Player { std::uint64_t uid{}; XVector<Hero> heroes; std::int32_t level{}; XSpare<16> spare{}; };
}
namespace game {     // the new version: star at byte 16 of Hero, vip at byte 24 of Player
struct Hero { std::int32_t id{}; XString name; std::int32_t star{}; XSpare<4> spare{}; };
struct Player { std::uint64_t uid{}; XVector<Hero> heroes; std::int32_t level{}; std::int64_t vip{}; XSpare<8> spare{}; };
}
XBUFFER_RECORD(game_v1::Hero, id, name, spare)
XBUFFER_RECORD(game_v1::Player, uid, heroes, level, spare)
XBUFFER_RECORD(game::Hero, id, name, star, spare)
XBUFFER_RECORD(game::Player, uid, heroes, level, vip, spare)
XBUFFER_REGISTER_SCHEMA_NAME(game_v1::Player, "game.Player")
XBUFFER_REGISTER_SCHEMA_NAME(game::Player, "game.Player")   // the same name: the fingerprint covers it

XBUFFER_SCHEMA_FAMILY(game::Player, game_v1::Player)
```

- A family is a chain: each version names the one before it (`XBUFFER_SCHEMA_FAMILY(v3, v2)`,
  `XBUFFER_SCHEMA_FAMILY(v2, v1)`). The check recurses through nested records and container elements, so
  one declaration on the root covers the tree; the nested records need none for whole wires and image
  deltas.
- Declare it on every type whose numbering travels: the root (its fingerprint) and every record a shared
  delta (XS) sends as an entity or as the root record (its change bodies).
- A version that breaks the rule does not compile. The message names the rule and the field, for example
  `XBUFFER_SCHEMA_FAMILY: a field of the previous version moved to another offset; fields keep their place
  (at stats.def)` (C++26; C++20 and MSVC report each rule in its own `static_assert`).
  `schema_family_successor_v<New, Prev>` asks the same question without failing.
- **An optional field from spare.** A field taken from spare bytes may be an `XOptional<T>` whose `T`
  holds no container (`XOptional<std::int32_t> star;` from `XSpare<8>`). Zero bytes are an absent
  optional, so data written by an earlier version reads absent, not 0 (section 5, item 1). An
  `XOptional<XString>` or another container from spare is refused like any container
  (`a new field taken from XSpare bytes holds a container`). In the signature it is
  `xoptional[s:<sizeof>,a:<alignof>]<signature of T>`.
- **An appended alternative.** A later version may append alternatives to an `XVariant` field. Its size,
  alignment and storage size stay the same, so reserve the room a later alternative needs with
  `XVariantSpare<N>` (N bytes of storage, no index):

  ```cpp
  XVariant<Damage, Heal, XVariantSpare<16>> ev;      // released: room for 16 bytes
  XVariant<Damage, Heal, Teleport> ev;               // the next version: Teleport is 16 bytes
  ```

  The earlier alternatives stay in their places, in their order, and each is the same type or a later
  version of it under the rules of this section. Reordering, removing or replacing an alternative, or a
  changed storage size, does not compile (`XVariant alternatives can only be appended, and the storage
  size and alignment must stay the same; reserve room with XVariantSpare<N>`). The signature lists the
  alternatives (`xvariant[s:<sizeof>,a:<alignof>,n:<storage>]<a|b|...>`, reserves not listed), so an
  appended alternative needs the family declaration, as a field from spare does. An `XVariant` can also be
  taken from spare bytes: zero bytes are an empty variant. A program of an earlier version reads the
  index of an appended alternative as unknown (`unknown()`, section 5, item 4).

## 4. What follows from the declaration

- **Fingerprint.** `wire_schema_hash<New>()` is the hash of the family's first version; a type that
  declares no family keeps its own hash and its own code. Image headers, delta key frames and the
  handshake carry it.
- **Handshake.** `accept_schema_hello` answers `same` to a peer on any version of the working type's
  family: an earlier one (its digest is in this program's family) or a later one (its hello lists this
  program's digest as `known`). Two branches of one version and another family under the same layout are
  `reject_names`. The hello and ack formats do not change.
- **Shared deltas.** A change body names the members of the family's first version: a spare region and
  every field later taken from it are one member, sent as its bytes. Every mask a program passes or gets
  (`changed()`, `put_change`, `XSyncWriter::change`, the publisher's dirty bits) counts the program's own
  members (bit i is member i of its type, in declaration order); `XRecordBody<T>::mask_bits` and
  `mask_all` give their number. Whole bodies need nothing: they are the same bytes.
- **Cost.** None: the same code and the same bytes. The Ir gate measures it (`family.*` rows of
  [PERF_GATE.md](PERF_GATE.md), `bench/evolution/family_ir.cpp`): a send to an older client, an older
  client's receive and a delta tick applied by an older replica cost exactly what they cost between two
  programs of one version.

## 5. What the rule cannot check

1. **A new field must mean "unset" at zero**, and must not have a non-zero default member initializer:
   data written by an earlier version holds zero there, and a later program reads that zero. A field
   that needs 0 as an ordinary value is an `XOptional<T>` (section 3): zero bytes read absent, and 0 is
   then a present value like any other.
2. **An earlier program that replaces a whole record resets the newer fields.** Editing fields of an
   existing record, resending, compacting and relayout keep every byte of the later version; but an
   earlier program that builds a record anew (assigns a default-constructed record, clears and refills a
   container of records) writes its own zeros into the spare bytes, and the later version reads its new
   fields as unset. When an earlier program may do that to data a later one owns, keep that data out of
   its reach or update both together.
3. **Every released version stays in the chain, the first one forever.** The fingerprint is the first
   version's, and the handshake knows earlier versions by their field names: dropping a declaration (or
   the first version's types) changes the fingerprint or refuses the peers still on that version, which
   is a new generation.
4. **An earlier program must handle an alternative it does not know.** An `XVariant` index above
   `alternative_count` is accepted on every tier as opaque bytes: `unknown()` is true, `holds`, `get_if`
   and `visit` miss, and resending, compacting and relayout keep the bytes. What the program does with
   such a value (skip it, ignore the record, ask for an update) is its own decision; a `switch` over the
   alternatives needs that branch. Assigning a known alternative over it replaces the later value.

## 6. A new generation

**Network.** Programs of different generations do not exchange messages: the handshake answers
`reject_unknown`, the client shows its update prompt, and the connection closes. Update both ends together,
or run the old and the new service side by side until the old clients are gone. The library keeps no
per-peer state and converts nothing.

**Stored data.** The library has no converter between generations. A program that must keep saved images
across a generation change keeps the old generation's types (a pinned snapshot header, section 7, under
the same registered schema name), loads each image with them (`XBuffer<game_g1::Player>::load`, the full
check), writes the new types field by field in its own code, saves the result, and keeps a backup of the
old image until then. `peek_wire_fingerprint` (in `xbuffer_handshake.hpp`) reads an image's root type id
and fingerprint without loading it, to pick the old or the new type. Images of the working generation, and
of earlier versions of its add-only family, need nothing: they load as they are.

## 7. Pinning a released version

At release, copy the released types into a snapshot header of their own namespace (for example
`game_v1`), with their `XBUFFER_RECORD` field lists, the same `XBUFFER_REGISTER_SCHEMA_NAME` and an
`XBUFFER_PIN_SCHEMA` line per root type from `schema_pin<T>()` ([SCHEMA_PINS.md](SCHEMA_PINS.md)). A
change to a frozen type then fails to compile, clients without reflection (the C++20 field-list build) can
include the snapshot and work in that version, and the working version declares itself the next version
(`XBUFFER_SCHEMA_FAMILY`, section 3). To catch a root type that changed without such a declaration,
compare its fingerprint with the snapshot's at compile time:

```cpp
static_assert(xbuffer::wire_schema_hash_v<game::Chat>() == xbuffer::wire_schema_hash_v<game_v1::Chat>() &&
              xbuffer::schema_name_digest_v<game::Chat> == xbuffer::schema_name_digest_v<game_v1::Chat>,
              "game::Chat is no longer version 1's");
```

`tests/schema_snapshot/` holds snapshots of this kind, and `tests/test_schema_snapshot.cpp` checks in every
build that a client computes the fingerprint and field-name digest a C++26 build recorded; `demo/mapstate`
pins its version 1 (`include/mapdemo/schema_v1.hpp`) and checks its root types at the end of
`include/mapdemo/schema.hpp`.

## 8. Field-name digest

`schema_hash` covers only the layout, not field names. When two versions only swap the names of two fields
of the same type, `schema_hash` is the same, and reading by bytes would read hp as mp. Two things stop
this:

- The handshake compares `name_digest` (`schema_name_digest_v<T>`) with the digests of every version of
  its family, and answers `reject_names` when none matches;
- A compile-time comparison with a pinned snapshot of the released version (section 7) includes the
  digest.

The digest is fnv1a of a name signature that lists, for every record reachable from the root in the order
`wire_abi_signature()` walks it, each member as `name:offset`. The text is part of the handshake
compatibility promise: two programs agree on a version only if they compute the same digest for it.

```
record          {name:offset<field>,name:offset<field>}
array           [element]   (also std::array)
vector, set     <element>
map             <key,value>
optional        ?value      (XOptional<T>: `hp:4?`, `stat:0?{hp:0,mp:4}`)
variant         (a|b|...)   (XVariant<Ts...>, reserves not listed: `ev:8({amount:0,source:4}|{amount:0})`)
scalar, enum, string: empty
```

The library's own member names (`head_` and `value_` of `XOptional`, `bytes_` of `XVariant`) never
appear.

## 9. Tests

| Test | Contents |
| --- | --- |
| `test_xspare` | `XSpare<N>`: layout, signature token, opaque on every tier, plain bytes in shared deltas |
| `test_schema_family` | Three versions of one type tree and a branch, every pair both ways: whole wires (full check and admit, every emission), an earlier program's edits and resends (compact, relayout), image deltas (byte-identical), stored images, handshake verdicts |
| `test_schema_family_xs` | Shared deltas between three versions: whole and change bodies byte-identical both ways, own-numbered masks, bool checks per version, diff ops, whole key and delta messages on clients of every version (full and admit) |
| `schema_family_<rule>_fail` | One declaration per rule that must not compile, and its message |
| `test_xvariant` | `XVariant` in a family: an appended alternative both ways, one appended into a reserve, one taken from spare, unknown indexes relayed; `xvariant_family_<rule>_fail` for reorder, remove, replace and a changed storage size |
| `test_schema_handshake` | Hello / ack encoding and decoding, every verdict (the retired `convert` read as a rejection), malformed input |
| `test_schema_snapshot` | Pinned snapshot headers of released versions (`tests/schema_snapshot/`) in every build: the field lists are complete, and the client computes the fingerprints and field-name digests a C++26 build recorded |
| `fuzz_schema_family` | libFuzzer, both backends: every input read by three versions of one family; a later version accepts nothing an earlier one rejects, and versions that accept an input hold the same bytes |
| `fuzz_schema_handshake` | libFuzzer, both backends: arbitrary bytes as a hello and as an ack for a program in the third version of a family (see `tests/fuzz/regressions/README.md`) |
