# Schema evolution

A type changes over releases in one of two ways:

- A **compatible change** adds a field in bytes that the previous version reserved. Both versions keep one
  fingerprint and the same bytes: programs of every version exchange wires, deltas and stored images with no
  conversion, in both directions, and update in any order.
- Any other change starts a **new generation** with a new fingerprint. Programs of different generations do
  not talk: the handshake refuses the peer, and both ends update together.

The library never converts messages per peer. `XSpare` and `XBUFFER_SCHEMA_FAMILY` come with `xbuffer.hpp`,
the handshake with `xbuffer_handshake.hpp`.

## 1. The rule

| Change from the previous version | Kind |
| --- | --- |
| A new field of a plain type (scalar, enum, array or record of them) taken from an `XSpare<N>` member; the rest stays `XSpare` | Compatible |
| The element type of a reserved list, `XVector<XSpare<16>>`, becomes a plain record of 16 bytes | Compatible |
| A field removed, renamed, moved, or given another type | New generation |
| A new field in padding, after the end of the record, or that holds a container | New generation |

## 2. The first release: reserve and handshake

**Reserve bytes.** `XSpare<N>` is N zero bytes, alignment 1. Put one at the end of every record that may grow,
sized to fill the tail padding: 8 bytes in a repeated element and 16 or more in a root type are common. A type
released without spare bytes can only change by a new generation. Your program never writes or reads its own
spare members.

**Handshake on every connection**, before any other message; the framing is yours
([`examples/schema_handshake.cpp`](../examples/schema_handshake.cpp)). None of these calls throws.

```cpp
// Client
send(make_schema_hello<game::Player, game::Chat>("client-1.4.2"));
XSchemaAckResult r = read_schema_ack<game::Player, game::Chat>(receive());
if (!r) show_update_prompt(r.message);    // the server works in another generation

// Server
std::string ack;
XSchemaHelloResult peer = accept_schema_hello<game::Player, game::Chat>(hello, ack, "server-12");
if (!peer.valid) close();                 // not a handshake message; ack is empty
send(ack);
if (!peer.accepted()) close();            // the ack names the refused root types
```

The verdict per root type is `same` (this version or another of its family), `reject_unknown` (another
generation) or `reject_names` (the same layout under other field names). Between servers, the side that
connects passes `XSchemaRole::server` to `make_schema_hello`. Without a handshake, `peek_wire_fingerprint(wire)`
reads what a wire carries, and every load refuses another fingerprint.

## 3. Adding a field

Keep the released types in a snapshot header (section 7), take the new field from spare bytes, and declare the
new version after the field lists:

```cpp
namespace game_v1 {  // as released
struct Player { std::uint64_t uid{}; std::int32_t level{}; XSpare<20> spare{}; };
}
namespace game {     // vip at byte 16
struct Player { std::uint64_t uid{}; std::int32_t level{}; XSpare<4> spare0{}; std::int64_t vip{}; XSpare<8> spare{}; };
}
XBUFFER_RECORD(game_v1::Player, uid, level, spare)
XBUFFER_RECORD(game::Player, uid, level, spare0, vip, spare)
XBUFFER_REGISTER_SCHEMA_NAME(game_v1::Player, "game.Player")
XBUFFER_REGISTER_SCHEMA_NAME(game::Player, "game.Player")   // the same name
XBUFFER_SCHEMA_FAMILY(game::Player, game_v1::Player)
```

- Each version names the one before it, and every released version stays in the chain: dropping one changes the
  fingerprint. The check covers nested records and container elements.
- Declare it on root types and on every record that a shared delta sends as an entity.
- A version that breaks the rule does not compile, and the message names the rule and the field.
- An `XOptional<T>` without containers can be taken from spare bytes, and so can an `XVariant`: zero bytes
  read as absent and empty.
- A later version may append alternatives to an `XVariant` within its storage; reserve room with
  `XVariant<Damage, Heal, XVariantSpare<16>>`.

## 4. What follows from the declaration

The fingerprint of every version is that of the family's first version, and image headers, delta key frames
and the handshake carry it. In shared deltas, a spare region and the fields later taken from it are one member
on the wire; every mask a program passes or gets counts the members of its own type. The declaration costs
nothing at run time.

## 5. What the rule cannot check

1. **A new field must mean "unset" at zero** and have no other default initializer: earlier versions wrote
   zero there. Where 0 is an ordinary value, use an `XOptional<T>`.
2. **An earlier program that replaces a whole record resets the newer fields.** Editing fields, resending and
   compacting keep them; assigning a new record writes zeros.
3. **An earlier program must handle an `XVariant` alternative it does not know** (`unknown()`).

## 6. A new generation

On the network, update both ends together, or run the old and the new service side by side until the old clients
are gone. For stored data, keep the old types under the same schema name, load each image with them, write the
new types in your own code and save; keep a backup until then. `peek_wire_fingerprint` tells which types an
image needs.

## 7. Pinning a released version

`XBUFFER_PIN_SCHEMA` fixes a type's layout as text. When any compiler on any platform would lay the type out
differently, the build fails instead of the peer refusing its wires at run time.

```cpp
std::cout << xbuffer::schema_pin<game::Player>("game::Player");      // run once; prints the line to commit:
XBUFFER_PIN_SCHEMA(game::Player, "record[s:32,a:8]{@0:u64,...}");    // include it in every server and client build
```

Regenerate the line when you change the type on purpose; the diff shows the layout change. At release, copy
the released types into a snapshot header of their own namespace with field lists, schema names and pins. To
catch a root type that changed without a family declaration, compare it with the snapshot:

```cpp
static_assert(xbuffer::wire_schema_hash_v<game::Chat>() == xbuffer::wire_schema_hash_v<game_v1::Chat>() &&
              xbuffer::schema_name_digest_v<game::Chat> == xbuffer::schema_name_digest_v<game_v1::Chat>);
```

## 8. Field-name digest

The fingerprint covers the layout, not the field names: swapping two fields of one type keeps it. So the
handshake also compares `schema_name_digest_v<T>`, the FNV-1a hash of this text for every record reachable from
the root. It is part of the compatibility promise.

```
record          {name:offset<field>,name:offset<field>}
array           [element]   (also std::array)
vector, set     <element>
map             <key,value>
optional        ?value      (`hp:4?`, `stat:0?{hp:0,mp:4}`)
variant         (a|b|...)   (reserves not listed)
scalar, enum, string: empty
```
