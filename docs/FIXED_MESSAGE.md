# Fixed-size messages: sent as their own bytes, without a buffer

Header: `xbuffer_fixed_message.hpp`, installed with the library; `xbuffer.hpp` does not include it.
Since 2.2.0 it is part of the stable interface ([USER_GUIDE.md](USER_GUIDE.md) section 8, K11), the
bytes on the wire included. In 2.1 it was an experimental header at
`contrib/trading/xbuffer_fixed_message.hpp`; that path still works and forwards to this one.

A type that contains only scalars, enums, arrays and records made of them, with no arena container
inside (`XString`, `XVector`, `XSet`, `XMap`, `XBlob`) and no implicit padding, is a fixed-size
message (`is_fixed_message_v<T>`): small messages such as quote updates, orders and execution
reports. Its bytes contain no offsets, so it needs no arena, root or wire header, and
`xbuffer_fixed_message.hpp` sends and receives it directly as its own bytes:

```cpp
#include "xbuffer_fixed_message.hpp"

struct alignas(8) Quote { std::uint64_t ts; std::int64_t price; std::uint32_t qty, instrument;
                          Side side; std::uint8_t flags; std::uint8_t reserved[6]; };
XBUFFER_RECORD(Quote, ts, price, qty, instrument, side, flags, reserved)
XBUFFER_REGISTER_SCHEMA_NAME(Quote, "mkt.Quote")

// On connect: list it in the handshake like any other root type (xbuffer_handshake.hpp); after that messages carry no header.
std::string hello = make_schema_hello<Quote, Ack>("feed-1");

// Send: one message is sizeof(Quote) bytes; a batch is an 8-byte header {count, type tag} plus the records.
std::size_t n = write_fixed_batch<Quote>(send_buf, quotes);      // or place_fixed_batch to fill in place
// Receive: read directly on the received bytes, no copy.
if (auto v = view_fixed_batch<Quote>(recv_bytes))
    for (const Quote& q : v.records) on_quote(q);
```

- The view checks the length (exactly `sizeof(T)` for one message, consistent with the count for a
  batch), the alignment of `T`, the batch type tag, and that every `bool` byte is 0 or 1 (as the
  full check of a buffer does; enum ranges are not checked). That is all the structural validation a fixed-size
  message has: with no offsets there is nothing to bound-check. For types without `bool` the value
  check disappears at compile time; with `bool` a single message costs about 5 more instructions,
  and a batch about 4 more per record plus about 10 fixed. Use `std::uint8_t` for flags to avoid the
  check. On failure `status` gives the reason (`wrong_size`, `misaligned`, `wrong_tag`,
  `invalid_value`).
- A single message carries no tag; send single messages only on a connection that carries one type.
  When a connection carries several fixed-size types, send batches and dispatch on
  `peek_fixed_batch_tag(bytes)` against `fixed_message_tag_v<T>`. The tag is 32 bits: when two of the
  connection's types share one (use the tags as `case` labels, and the compiler reports it), register
  one of them under another schema name.
- The view reads in place; the received bytes must not be changed or freed until you are done, and
  they must start on a multiple of `alignof(T)` (at most 8): copy bytes that arrive elsewhere
  (`misaligned`) to an aligned buffer first. The bytes must be written by an operation that
  implicitly creates objects: `memcpy`, reading a socket into a byte buffer, or the write functions
  here.
- The same type can also be an element in an ordinary root (for example `XVector<Quote>` in a
  snapshot); the record bytes are the same in both.
- No exceptions, no allocation.
- Little-endian hosts only (64-bit or 32-bit). A fixed message is the record's bytes as the host
  holds them, with no header or walk to convert them, so a big-endian host (the opt-in extension,
  [contrib/portable](../contrib/portable/README.md)) could neither send the little-endian bytes the
  others expect nor tell a wrong one apart: every function here that writes or reads a message
  fails to compile there, with a message that says why. A big-endian host exchanges the same
  records in an `XBuffer` image instead, which contrib/portable converts at the boundary.

## The bytes

| Message | Bytes |
| --- | --- |
| One record | The `sizeof(T)` bytes of the record |
| A batch | `count` (u32), `tag` (u32), then `count` records of `sizeof(T)` bytes each: `fixed_batch_bytes<T>(count)` bytes in all |

Integers are little-endian and a record has its natural layout (USER_GUIDE section 2.1), the same on
every supported compiler. The tag comes from the two values that name a root type in a wire header
([WIRE_FORMAT.md](WIRE_FORMAT.md)): with `h = schema_hash ^ root_type_id`, it is the low 32 bits of
`h ^ (h >> 32)`, or 1 when those are 0. So a batch of another type, or of another layout of the same
type, is refused with `wrong_tag`, and the versions of one add-only family
([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md)) share a tag and read each other's messages. Every 2.x
release writes these bytes and reads the others' ([tests/compat](../tests/compat/README.md)).

## Cost

A few instructions more than a hand-written struct, several times fewer than the same record
in an `XBuffer<T>` root (`bench/fixedmsg/README.md`).
