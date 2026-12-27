# The message format

This page defines every byte that programs exchange: messages, and the four smaller things around them, which are fixed
messages, the hello of the handshake, the frames of deltas, and the [fingerprint](FINGERPRINT.md), which has its own page. An
implementation in another language can be written from these two pages. What the library does with the bytes, and which code it
returns, is in [API.md](API.md).

The version of the message format is **1**. With the messages in [tests/format/samples](../../tests/format/samples) it is
frozen: see [Changes](#changes) for what may still change without another version. The rules have names such as **C4**, so that
a test or a report can say which one it means.

- All integers have their lowest byte first, all floating-point numbers are IEEE 754 in the same byte order.
- *Offsets* count bytes from the start of the message, *distances* bytes from the place that holds them.
- `u8`, `u16`, `u32`, `u64` are unsigned integers of 1, 2, 4 and 8 bytes. *Bit 0* is the lowest one.
- `up8(n)` is `n` rounded up to a multiple of 8.

## Records

A message is one record, the *root*, and everything below it. The fields of a record lie as in a C++ struct: each at the next
multiple of its alignment, in the order of their declaration. The size of a record is rounded up to its alignment, which is the
largest one of its fields.

| Type | Size | Alignment | Bytes |
| --- | --- | --- | --- |
| integer, enum, `float`, `double` | 1, 2, 4 or 8 | its size | the number; signed ones in two's complement |
| `bool` | 1 | 1 | 0 or 1 |
| `char` | 1 | 1 | the character |
| `XString`, `XVector<T>`, `XMap<K, V>` | 12 | 4 | a [head](#heads) |
| `XOptional<T>` | that of `T` + its alignment | that of `T` | the value, one byte that says whether there is one, zeros: see C5 |
| `std::array<T, N>` | N times that of `T` | that of `T` | the elements |
| `XSpare<N>` | N | 1 | any; kept for fields of a later version, see [Versions of a record](#versions-of-a-record) |
| record | see above | see above | its fields |

Bytes between two fields and behind the last one are *padding*. In a record of the program padding can have any value: a sender
copies what is there, and no receiver looks at it. The entries of a map are records `{K first; V second;}` which the library
makes itself; between their two parts and behind them all bytes are 0 (**R1**, in every form). The types that a record can
contain are listed in [FINGERPRINT.md](FINGERPRINT.md#what-a-record-may-contain). A message exchanged with players has no
padding in its records.

## The header

| Offset | Size | Name | |
| --- | --- | --- | --- |
| 0 | 2 | mark | `X` `B` |
| 2 | 1 | version | 1 |
| 3 | 1 | flags | bit 0 is `CLEAN`, the others are 0 |
| 4 | 4 | used | the bytes of the whole message, with the header |
| 8 | 8 | type | the fingerprint of the message |
| 16 | 4 | dead | the bytes in blocks that are not in use, see [Free blocks](#free-blocks) |
| 20 | 4 | free | the first free block that can be used again, as its offset / 8, or 0 |
| 24 | 8 | reserved | 0 |

The root starts at offset 32 and takes `up8(size of the root)` bytes; the bytes behind it are 0 in a message with `CLEAN`. The
rest of the message consists of *blocks*. Every block starts at a multiple of 8 and has a multiple of 8 bytes. A block has no
header of its own: what it is follows from the head that points to it.

For every message holds:

- **M1** It has at least 32 bytes and starts with `X`, `B` and the version.
- **M2** `type` is the fingerprint of the type that the receiver expects.
- **M3** `used` is the number of bytes received, a multiple of 8, at least `32 + up8(size of the root)`, and at most
  2^31 - 8.

`CLEAN` says that every byte that is not part of the content is 0, except the padding in records of the program, the header, and
in an image what describes its blocks: rooms, signposts in use and the first word of a free block in a chain. It is set in every
compact message and in every image of a type that is marked for players, and clear in all other images.

## Heads

A string, a vector or a map is a head of 12 bytes in its record: a `u64`, the *word*, and a `u32`, the *size*. The two lowest
bits of the word are the *state*. For the states 1 and 3 the rest of the word is the distance from the head to the first
element, a signed number that is a multiple of 4.

| State | Meaning | Word | Size |
| --- | --- | --- | --- |
| 0 | empty | 0 | 0 |
| 1 | *exact*: a block with exactly these elements | distance + 1 | the number of elements |
| 2 | *inline*: a string of 1 to 10 characters in the head | see below | see below |
| 3 | *roomy*: a block with space for more elements | distance + 3 | the number of elements |

An inline string uses all 12 bytes as bytes: byte 0 is `2 + 4 * length`, the characters start at byte 1, and all bytes behind
them are 0. So the last characters of a long one lie where other heads have their size, and the last byte is always 0.

The elements of a string are its characters, of which the size does not count the 0 that always follows them. Characters can
have any value, also 0. The elements of a map are its entries.

| Block of | Bytes, in this order |
| --- | --- |
| an exact string | characters, one 0, filled up to a multiple of 8 |
| any other exact container | elements, filled up to a multiple of 8 |
| a roomy container | `front` bytes that only [maps](#maps) have; a *room*, which is a `u32` capacity and a `u32` that is 0 for all but maps; then capacity times the size of an element, filled up to a multiple of 8 |

The capacity counts elements. For a string it counts bytes, is a multiple of 8, and includes the final 0. The head points to the
first element, so in a roomy block to the place behind the room. A 32-bit host writes the whole 64 bits of the word too.

- **B1** A head has one of the four forms. State 2 is only for strings, its length is 1 to 10, and what is behind the characters
  is 0. In state 0 all 12 bytes are 0.
- **B2** Every block lies behind the root and inside the message, starts at a multiple of 8, and shares no byte with another
  block.
- **B3** An exact block of a vector or a map has at least one element.
- **B4** The capacity of a roomy block is not less than the size; for a string not less than the size + 1.
- **B5** The character behind the last one of a string is 0.

## Maps

The keys of a map are all different. Their order is:

- integers and enums by their value, so negative ones come first;
- strings by their first different character, as an unsigned number; if one is the beginning of the other, the shorter one comes
  first;
- records by their first different field, in the order of the fields.

**In an exact block the entries stand in ascending order of their keys.** The same holds for a roomy block whose room does not
say otherwise.

A map whose *values* contain a string, a vector or a map can have its entries in any order. Then *signposts* in front of the
room say which one comes first. A signpost is a copy of the key and a `u32`, the distance from the first entry to this one in
bytes. The copy is

- for a string its first 8 characters, with zeros behind a shorter one,
- for any other key its bytes, with zeros up to a multiple of 4.

So a signpost has `S = 4 + 8` or `S = 4 + (size of the key rounded up to a multiple of 4)` bytes. Signpost 0, that of the
smallest key, ends where the room starts; signpost `i` starts `(i + 1) * S` bytes in front of the room.

The second number of the room of a map is `front + in_use`. `front` is 0, or `up8(capacity * S)`: the bytes in front of the room
that belong to the block. If `in_use` is 0, the entries are in order, and nothing is said about the bytes in `front`. If it is
1, the signposts give the order.

- **S1** Only a map whose values contain a string, a vector or a map has a second number that is not 0, and then `front` is
  `up8(capacity * S)`.
- **S2** With `in_use` the first `size` signposts lead to `size` different entries, each at a multiple of the entry size
  and among the first `size` ones, and each copy is that of the key of its entry.
- **S3** The keys ascend: from entry to entry, or with `in_use` from signpost to signpost.

A block of an `XMap<std::uint16_t, XString>` with place for 4 entries and the keys 7, 3 and 5, in the order in which they came.
The entries have 16 bytes, the signposts 8:

```text
 0   00 00 00 00 00 00 00 00                            place for signpost 3
 8   07 00 00 00 00 00 00 00                            signpost 2: key 7, entry at 0
16   05 00 00 00 20 00 00 00                            signpost 1: key 5, entry at 32
24   03 00 00 00 10 00 00 00                            signpost 0: key 3, entry at 16
32   04 00 00 00 21 00 00 00                            room: capacity 4, front 32, in use
40   07 00 00 00 16 73 65 76 65 6e 00 00 00 00 00 00    entry 7: "seven". The head of the map points here
56   03 00 00 00 16 74 68 72 65 65 00 00 00 00 00 00    entry 3: "three"
72   05 00 00 00 12 66 69 76 65 00 00 00 00 00 00 00    entry 5: "five"
88   00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00    place for entry 3
```

## Free blocks

An image can contain blocks that nothing points to any more. `dead` is the number of their bytes:

- **F1** 32, `up8(size of the root)`, the bytes of all blocks in use, and `dead` add up to `used`.

Those of up to 512 bytes can stand in *chains*, one chain for each size, so that whoever changes the image next finds them. Not
every free block has to be in a chain. The first 8 bytes of a block in a chain are a `u64`:

| Bits | |
| --- | --- |
| 0 to 27 | the next block of this chain, as its offset / 8, or 0 |
| 28 to 55 | only in the first block of a chain: the first block of the next chain, as its offset / 8, or 0 |
| 56 to 63 | only in the first block of a chain: the size of its blocks / 8, minus 1 |

`free` in the header leads to the first block of the first chain.

- **F2** From chain to chain the size of the blocks grows. In every block but the first one of a chain the bits from 28 on are 0.
- **F3** The blocks of the chains lie behind the root and inside the message, are not in use, share no byte, and each stands in
  one chain only once.

## The two forms

An **image** is the memory of a buffer, as `borrow()` gives it. All rules above hold. Its blocks stand in any order, roomy or
exact, with free blocks between them, and a string of up to 10 characters, also an empty one, can lie in a block. The same
content has many images, and a receiver must not expect a certain one.

A **compact message** is what `pack()` writes. For one content there is exactly one, except for the padding in records of the
program and the bytes of an `XSpare`, which are copied. So compact messages without padding can be compared, hashed and
signed as bytes. In addition to M1 to M3 and B1 to S3 holds:

- **C1** The flags are `CLEAN` alone; `dead`, `free` and `reserved` are 0.
- **C2** Every byte that is not content is 0: behind the root, behind the last element of each block, behind the characters of a
  string.
- **C3** All blocks are exact. A string has a block only if it has more than 10 characters.
- **C4** The blocks stand one behind the other without a gap, in the order of this walk, and the last one ends the message:

```text
place(record):    for each field in order, elements of a std::array one by one, the value of an XOptional that has one:
                      a record:                  place(it)
                      a container with a block:  put the block at the end of what was written
                                                 for each element in order, for an entry its key and then its value:
                                                     place(it)
```

  So the blocks below the first element of a list come before those below its second one, and all of them before the block of
  the next field.
- **C5** Every `bool` and the byte of every `XOptional` that says whether there is a value is 0 or 1. An `XOptional` without a
  value is 0 as a whole. The bytes behind that byte are 0 in every one.

C5 holds in images too. In a compact message every head has only one right value, so a receiver can check the place of a block
with one comparison.

### What a receiver has to check

From a sender that is not trusted a receiver takes compact messages only, and refuses every message that breaks one of the rules
M1 to M3, R1, B1 to B5, S3 or C1 to C5. It may take a message that it only reads after a smaller check: that all blocks are
exact and lie inside the message, that together they have no more bytes than it, and M1 to M3, B1, B5 and the first sentence of
C5. Then nothing outside the message is read and no walk takes long, but blocks can overlap and keys can be out of order.

From a trusted sender a receiver takes both forms, and has to check no more than M1 to M3. It takes every image that follows the
rules, whichever sizes, places and orders the sender has chosen. A receiver of a type that is marked for players lays out an
image without `CLEAN` again before it sends it on.

Nobody checks the value of an enum, the bytes of an `XSpare`, padding in the records of a program, or whether text is UTF-8.

### An example

```cpp
struct Unit {
    std::uint32_t id;                                    // at 0
    xbuffer::XString name;                               // at 4
    xbuffer::XVector<std::uint16_t> path;                // at 16
    xbuffer::XMap<std::uint8_t, xbuffer::XString> notes; // at 28, entries of 16 bytes
    xbuffer::XOptional<std::uint32_t> target;            // at 40, 8 bytes
};                                                       // 48 bytes
XBUFFER_MESSAGE(Unit, "example.Unit")                    // fingerprint 0xaefb138b3023c1ca
```

The compact message for the id 7, the name "Ada", the path 1, 2, 768, the notes 1: "short" and 2: "a note that is long", and the
target 9:

```text
  0  58 42 01 01                                        X B, version 1, CLEAN
  4  90 00 00 00                                        144 bytes
  8  ca c1 23 30 8b 13 fb ae                            the fingerprint
 16  00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00    dead, free, reserved
 32  07 00 00 00                                        id
 36  0e 41 64 61 00 00 00 00 00 00 00 00                name: 2 + 4 * 3, "Ada"
 48  21 00 00 00 00 00 00 00 03 00 00 00                path: 32 bytes on, exact; 3 elements
 60  1d 00 00 00 00 00 00 00 02 00 00 00                notes: 28 bytes on, exact; 2 entries
 72  09 00 00 00 01 00 00 00                            target: 9, there is a value
 80  01 00 02 00 00 03 00 00                            block of path
 88  01 00 00 00 16 73 68 6f 72 74 00 00 00 00 00 00    block of notes: 1, "short"
104  02 00 00 00 0d 00 00 00 00 00 00 00 13 00 00 00    2, 12 bytes on, exact; 19 characters
120  61 20 6e 6f 74 65 20 74 68 61 74 20 69 73 20 6c    block of the second note: "a note that is l"
136  6f 6e 67 00 00 00 00 00                            "ong", 0
```

## Versions of a record

A later version of a record may turn bytes of an `XSpare` into fields. All versions have the fingerprint of the first one, and
the same size, so they read each other's messages. Therefore a program that knows an `XSpare` neither changes nor refuses what
is in it, and in a new message it writes zeros there. A field that a later version added is 0 as long as nobody has written it.
If an older program has passed a message on, a `bool` or an `XOptional` among these fields can break C5, because that program did
not know that there is one.

## Fixed messages

A record without strings, vectors and maps can be sent without a buffer:

| Offset | Size | |
| --- | --- | --- |
| 0 | 2 | `X` `F` |
| 2 | 1 | the version of the message format |
| 3 | 1 | 0 |
| 4 | 4 | the size of the record |
| 8 | 8 | the fingerprint |
| 16 | the size of the record | the record |

- **X1** The message has exactly these bytes, and the header is that of the type.
- **X2** Padding in the record is 0, unlike in other messages, and C5 holds. From a sender that is not trusted a receiver checks
  this.

The record `{x i32, y i32, safe bool, level u8, rest XSpare<2>}` with the message name `example.Place`, whose `level` was
added by its second version, and the values -1, 2, true and 4:

```text
 0  58 46 01 00 0c 00 00 00 fc 07 1f d0 4e de ee 29
16  ff ff ff ff 02 00 00 00 01 04 00 00
```

## The hello

Both ends of a connection can send a hello before the first message:

| Size | |
| --- | --- |
| 2 | `X` `H` |
| 1 | the version of the hello: 1 |
| 1 | the version of the message format |
| 4 | the number of messages |
| for each message: 1, n | the length of its name, and the name |
| 8 | its fingerprint |
| 4 | the number of *added fields* |
| 8 for each | their hashes, ascending |

An added field is one that an evolved record has and its first version has not, wherever the record stands in the message, also
as an element, a key or a value, and also inside an added field. Its hash is the FNV-1a of [FINGERPRINT.md](FINGERPRINT.md) over
the way to it and its type, in the notation of that page:

```text
hash     = FNV-1a of  way to the record, name of the field, kind u8, offset u32, size u32, detail(type)
way      = for each field from the message to the record:
               name of the field, kind u8, offset u32, size u32
               then 0 as u8 each time the record stands in the value of a map
```

An element of a vector, an array or an optional, and a key of a map, add nothing to the way.

The fields on the way are those of the version of each record that the program uses, while `detail(type)` describes every record
by its first version, as in the fingerprint. An `XSpare` that only a later version has is not an added field.

- **H1** Nothing is missing and nothing follows. Names are 1 to 255 characters from `!` to `~` (0x21 to 0x7e). The hashes of a
  message are all different.
- **H2** Both ends can exchange a message if the versions of the format are equal, the fingerprints are equal, and the added
  fields of one end are all among those of the other. A message that only one end names does not matter. The messages can have any
  order; if a name occurs twice, this has to hold for each of the two.

The hello of a program with the message above and the one before it:

```text
 0  58 48 01 01 02 00 00 00                                   X H, versions 1 and 1, two messages
 8  0d 65 78 61 6d 70 6c 65 2e 50 6c 61 63 65                 example.Place
22  fc 07 1f d0 4e de ee 29                                   its fingerprint
30  01 00 00 00 5d c5 e0 46 84 e7 03 e8                       one added field: level
42  0c 65 78 61 6d 70 6c 65 2e 55 6e 69 74                    example.Unit
55  ca c1 23 30 8b 13 fb ae                                   its fingerprint
63  00 00 00 00                                               no added field
```

## Delta frames

A frame has the bytes in which an image differs from the one before it. The two images are cut into *blocks* of 64 bytes, which
have nothing to do with the blocks of the message, and each of these into eight *words* of 8 bytes; the last block can be
shorter, but always consists of whole words. Frames are for trusted links.

A *number* is a `u32` with 7 bits in each byte, the lowest first; the highest bit of a byte says that another one follows. A
sender writes the shortest form; a receiver takes longer ones too, up to 5 bytes, but no number over 2^32 - 1.

| Size | When | |
| --- | --- | --- |
| 2 | always | `X` `D` |
| 1 | always | the version of the frame: 1 |
| 1 | always | flags: 1 `WHOLE`, 2 `SIZE`, 4 `BLOCKS`, 8 `CLEAN` |
| 8 | always | the stream |
| number | always | the number of the frame in its stream |
| 8 | `WHOLE` | the fingerprint of the message |
| number | `SIZE` | the new `used` of the image / 8 |
| the rest | `BLOCKS` | the blocks that changed |

- The *stream* is a random number that a sender chooses for its first frame and whenever it starts again. The first frame has
  the number 0, each one after it the next, modulo 2^32.
- A `WHOLE` frame has `SIZE` too, and changes an image of that size that is all 0. A receiver takes it at any time, and goes on
  with its stream and the number after it. One that a sender writes for a receiver that joins later repeats the number of the last
  frame. All other frames change the image that the receiver has, and it takes only the
  next number of its stream.
- A frame with none of the first three flags changes nothing. It has the number of the next frame and is not counted.
- With `SIZE` the image first gets the new size. Bytes that come to it are 0.
- `CLEAN` is that flag of the image. It is only looked at together with `SIZE`.
- The first 16 bytes of the image are never in a frame. The receiver knows them: mark, version, flags, `used` and `type`. The
  other half of the header is compared like the rest.

Each block that changed is

```text
number   2 * (blocks that did not change since the last one in the frame, or since the start) + 1 if another block follows
u8       words: bit i says that word i follows
u8 each  a mask for each of these words, in their order: bit k is byte k of the word
bytes    those that the masks name, of the first word, then of the second one, and so on
```

- If `words` is 0, no masks follow but all 64 bytes of the block. A sender writes it so when masks and bytes would take 64 bytes
  or more.
- The bytes are those of the new image. A mask of 0 changes nothing; no sender writes it.
- Five masks have another meaning. Many heads can change the sign of their distance at once, which inverts most of its
  bytes. So these masks say which bytes follow, always as many as they have bits, and which others are inverted:

| Mask | Bytes that follow | Bytes that are inverted |
| --- | --- | --- |
| `0x81` | `0x03` | `0xfc` |
| `0x83` | `0x07` | `0xf8` |
| `0x90` | `0x30` | `0xc0` |
| `0x91` | `0x31` | `0xc0` |
| `0x82` | `0x30` | `0x0f` |

  If exactly the bytes of one of these masks changed, the sender sets bit 6 in addition, so a byte follows that did not change.

- **D1** The mark and the version are right, no other flag is set, `WHOLE` comes with `SIZE`, and with the fingerprint of the
  type.
- **D2** The new size fulfills M3.
- **D3** Every word that a block names lies inside the new image. In the first block the words 0 and 1 are not named. So a block
  with `words` 0 is neither the first one nor one that is shorter than 64 bytes.
- **D4** Nothing is missing, and nothing follows the last block; without `BLOCKS` nothing follows the header.

A receiver checks a frame completely before it changes anything.

A receiver has the message of the example above, and the second number of the path becomes `0x0405`:

```text
 0  58 44 01 04                    X D, version 1, BLOCKS
 4  a1 31 40 3f 59 2a 29 b6        the stream
12  01                             frame 1
13  02                             one block did not change, none follows
14  04                             word 2, bytes 80 to 87 of the image
15  0c                             its bytes 2 and 3
16  05 04
```

## Changes

These can change without another version, because every reader of version 1 already takes the result:

- where a sender puts its blocks, when it leaves room and how much, which free blocks it chains, when a map gets signposts;
- which blocks of an image a delta names, as long as the image is right afterwards;
- new kinds of fields with new numbers in the fingerprint: no older program has a type with this fingerprint.

Everything else gets another version: of the message format for messages and fixed messages, of the hello or of the frame for
these. A frame contains bytes of an image, so a new version of the message format always goes with a new version of the frame.
The flags and the 8 bytes that are reserved get a meaning only with a new version, too. A receiver refuses a version that it
does not know, and never tries to read it.

The compact message of a content is part of the format. A program that packs the same content into other bytes is wrong, even if
every receiver can read them. In [tests/format/samples](../../tests/format/samples) are messages, images, frames and hellos that
every later version of the library has to read, and compact messages that it has to write again byte for byte.
