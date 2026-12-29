# The message format

This page defines every byte that programs exchange: messages, and the four smaller things around them, which are fixed
messages, the hello of the handshake, the frames of deltas, and the [fingerprint](FINGERPRINT.md), which has its own page. An
implementation in another language can be written from these two pages.

The version of the message format is **1**. It is frozen when the [plan](DESIGN.md#13-the-plan) of this branch is done; until then
the messages in `tests/format/samples` are those of `rewrite/core`. [Changes](#changes) says what may change after that without
another version. The rules have names such as **C4**, so that a test or a report can say which one it means.

- All integers have their lowest byte first, all floating-point numbers are IEEE 754 in the same byte order.
- *Offsets* count bytes from the start of the message.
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
| `XString`, `XVector<T>`, `XMap<K, V>` | 8 | 4 | a [handle](#handles) |
| `XOptional<T>` | that of `T` + its alignment | that of `T` | the value, one byte that says whether there is one, zeros: see C5 |
| `std::array<T, N>` | N times that of `T` | that of `T` | the elements |
| `XSpare<N>` | N | 1 | any; kept for fields of a later version, see [Versions of a record](#versions-of-a-record) |
| record | see above | see above | its fields |

Bytes between two fields and behind the last one are *padding*. Padding can have any value: a sender copies what is there, and
no receiver looks at it. The types that a record can contain are listed in
[FINGERPRINT.md](FINGERPRINT.md#what-a-record-may-contain). A message exchanged with players has no padding in its records.

## The header

| Offset | Size | Name | |
| --- | --- | --- | --- |
| 0 | 2 | mark | `X` `O` |
| 2 | 1 | version | 1 |
| 3 | 1 | flags | bit 0 is `CLEAN`, the others are 0 |
| 4 | 4 | used | the bytes of the whole message, with the header |
| 8 | 8 | type | the fingerprint of the message |
| 16 | 4 | dead | the bytes in blocks that the sender knows to be no longer in use, see [Dead blocks](#dead-blocks) |
| 20 | 4 | free | 0 |
| 24 | 8 | reserved | 0 |

The root starts at offset 32 and takes `up8(size of the root)` bytes; the bytes behind it are 0 in a message with `CLEAN`. The
rest of the message consists of *blocks*. Every block starts at a multiple of 8 and has a multiple of 8 bytes. A block has no
header of its own: what it is follows from the handle that leads to it.

For every message holds:

- **M1** It has at least 32 bytes and starts with `X`, `O` and the version.
- **M2** `type` is the fingerprint of the type that the receiver expects.
- **M3** `used` is the number of bytes received, a multiple of 8, at least `32 + up8(size of the root)`, and at most
  2^31 - 8.

`CLEAN` says that every byte that is not part of the content is 0, except the padding in records, the header, and in an image what
describes its blocks: rooms, the places of maps, the first 4 bytes of a hole and the first 8 of a dead block. It is set in every
compact message and in every image of a type that is marked for players, and clear in all other images. In an image without it
these bytes can be anything, also what the process of the sender had in this memory before: such an image is only for programs
that may see that.

## Handles

A string, a vector or a map is a *handle* of 8 bytes in its record: a `u32`, `at`, and a `u32`, the *size*. The three lowest bits
of `at` say which of these it is:

| `at` modulo 8 | Meaning | The content | Size |
| --- | --- | --- | --- |
| 0, and `at` is 0 | empty | none | 0 |
| 0 | *roomy*: a block with space for more elements | starts at the offset `at` | the number of elements |
| 1 | *exact*: a block with exactly these elements | starts at the offset `at - 1` | the number of elements |
| 2 or 6 | *in place*: a string of 1 to 7 characters | in the handle itself | see below |

A string in place uses all 8 bytes as bytes: byte 0 is `2 + 4 * length`, the characters start at byte 1, and all bytes behind
them are 0. So the last characters of a long one lie where other handles have their size.

The elements of a string are its characters. They can have any value, also 0, and nothing marks their end. The elements of a map
are its entries.

| Block of | Bytes, in this order |
| --- | --- |
| an exact string or vector | elements, filled up to a multiple of 8 |
| a roomy string or vector | a *room*: a `u32` capacity and a `u32` that is 0; then capacity times the size of an element, filled up to a multiple of 8 |
| a map | see [Maps](#maps) |

The capacity counts elements. For a string it is a multiple of 8. `at` leads to the first element, so in a roomy block to the
place behind the room.

- **B1** A handle has one of the four forms. Only a string can be in place, its length is then 1 to 7, and what is behind the
  characters is 0. In an empty one all 8 bytes are 0.
- **B2** Every block lies behind the root and inside the message, starts at a multiple of 8, and shares no byte with another
  block.
- **B3** An exact block has at least one element.
- **B4** The capacity of a roomy block is not less than the size, and not 0.

## Maps

The keys of a map are all different. Their order is:

- integers and enums by their value, so negative ones come first;
- strings by their first different character, as an unsigned number; if one is the beginning of the other, the shorter one comes
  first;
- records by their first different field, in the order of the fields.

The block of a map has an array with the keys, in ascending order, and behind it another one with the values. A value *stays* if
its type contains a string, a vector or a map, or has more than 32 bytes: when keys come or go, such a value keeps its place. For
that a roomy block has a third array between the two, with the *place* of the value of each key: a `u32`, the distance from the
first value to this one in bytes.

| Block | Bytes, in this order. Each array is filled up to a multiple of 8 |
| --- | --- |
| exact | keys, values: as many as there are entries |
| roomy, the values do not stay | room; keys, values: as many as the capacity says |
| roomy, the values stay | room; keys, places, values: as many as the capacity says |

`at` leads to the first key. The second number of the room, `free`, says whether the places are in use:

| `free` | |
| --- | --- |
| 0 | They are not: value `i` belongs to key `i`, and nothing is said about the bytes in the places. It is always so in a map whose values do not stay |
| 1 | They are, and the first `size` values all belong to a key |
| `2 * i + 3` | They are, and value `i` is a *hole*: it belongs to no key. Its first 4 bytes have a number like this one, for the next hole, or 1 if there is none |

- **P1** `free` is 0 in a map whose values do not stay.
- **P2** With places in use the first `size` of them lead to different values, each at a multiple of the size of a value. These
  values and the holes together are the first ones of the array, without a gap.
- **P3** The keys ascend.
- **P4** A string that is a key lies in its handle if it has up to 7 characters, and otherwise in an exact block, also in an image.
  So a search can compare the first 8 characters at once.

A block of an `XMap<std::uint16_t, XString>` with a capacity of 4, into which the keys 7, 3 and 5 came in this order:

```text
 0   04 00 00 00 01 00 00 00    room: capacity 4, places in use, no hole
 8   03 00 05 00 07 00 00 00    keys: 3, 5, 7, and space for one. The handle of the map leads here
16   08 00 00 00 10 00 00 00    places: of key 3 at 8, of key 5 at 16
24   00 00 00 00 00 00 00 00    of key 7 at 0, and space for one
32   16 73 65 76 65 6e 00 00    values: "seven"
40   16 74 68 72 65 65 00 00    "three"
48   12 66 69 76 65 00 00 00    "five"
56   00 00 00 00 00 00 00 00    space for one
```

When key 5 goes, value 2 becomes a hole: `free` is 7, the keys are 3, 7, the places 8, 0, and the bytes at 48 start with
`01 00 00 00`.

## Dead blocks

An image can contain blocks that nothing leads to any more. `dead` is the number of their bytes as far as the sender has counted
them, which does not have to be all.

- **F1** 32, `up8(size of the root)`, the bytes of all blocks in use, and `dead` add up to no more than `used`.

## The two forms

An **image** is the memory of a buffer, as `borrow()` gives it. All rules above hold. Its blocks stand in any order, roomy or
exact, with dead blocks between them, and a string of up to 7 characters, also an empty one, can lie in a roomy block if it is not
a key. The same content has many images, and a receiver must not expect a certain one.

A **compact message** is what `pack()` writes. For one content there is exactly one, except for the padding in records and the
bytes of an `XSpare`, which are copied. So compact messages without padding can be compared, hashed and signed as bytes. In
addition to M1 to M3, B1 to B3 and P3 holds:

- **C1** The flags are `CLEAN` alone; `dead`, `free` and `reserved` are 0.
- **C2** Every byte that is not content is 0: behind the root, and behind the elements, the keys and the values of each block.
- **C3** All blocks are exact. A string has a block only if it has more than 7 characters.
- **C4** The blocks stand one behind the other without a gap, in the order of this walk, and the last one ends the message:

```text
place(record):    for each field in order, elements of a std::array one by one, the value of an XOptional that has one:
                      a record:                  place(it)
                      a container with a block:  put the block at the end of what was written
                                                 for each element in order, of a map first all keys and then all values:
                                                     place(it)
```

  So the blocks below the first element of a list come before those below its second one, and all of them before the block of
  the next field.
- **C5** Every `bool` and the byte of every `XOptional` that says whether there is a value is 0 or 1. An `XOptional` without a
  value is 0 as a whole. The bytes behind that byte are 0 in every one.

In images the first and the last sentence of C5 hold too, and the value of an `XOptional` without a value has no handle but empty
ones. In a compact message every handle has only one right value, so a receiver can check the place of a block with one comparison.

### What a receiver has to check

From a sender that is not trusted a receiver takes compact messages only, and refuses every message that breaks one of the rules
M1 to M3, B1 to B3, P3 or C1 to C5. It may take a message that it only reads after a smaller check: that all blocks are exact and
lie inside the message, that together they have no more bytes than it, and M1 to M3, B1 and the first sentence of C5. Then nothing
outside the message is read and no walk takes long, but blocks can overlap and keys can be out of order.

From a trusted sender a receiver takes both forms, and has to check no more than M1 to M3. It takes every image that follows the
rules, whichever sizes, places and orders the sender has chosen. A receiver of a type that is marked for players lays out an
image without `CLEAN` again before it sends it on.

Nobody checks the value of an enum, the bytes of an `XSpare`, padding in records, or whether text is UTF-8.

### An example

```cpp
struct Unit {
    std::uint32_t id;                                    // at 0
    xbuffer::XString name;                               // at 4
    xbuffer::XVector<std::uint16_t> path;                // at 12
    xbuffer::XMap<std::uint8_t, xbuffer::XString> notes; // at 20
    xbuffer::XOptional<std::uint32_t> target;            // at 28, 8 bytes
};                                                       // 36 bytes
XBUFFER_MESSAGE(Unit, "example.Unit")                    // fingerprint 0xa6d75e8e5c4560fd
```

The compact message for the id 7, the name "Ada", the path 1, 2, 768, the notes 1: "short" and 2: "a note that is long", and the
target 9:

```text
  0  58 4f 01 01                                        X O, version 1, CLEAN
  4  80 00 00 00                                        128 bytes
  8  fd 60 45 5c 8e 5e d7 a6                            the fingerprint
 16  00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00    dead, free, reserved
 32  07 00 00 00                                        id
 36  0e 41 64 61 00 00 00 00                            name: 2 + 4 * 3, "Ada"
 44  49 00 00 00 03 00 00 00                            path: at 72, exact; 3 elements
 52  51 00 00 00 02 00 00 00                            notes: at 80, exact; 2 entries
 60  09 00 00 00 01 00 00 00                            target: 9, there is a value
 68  00 00 00 00                                        behind the root
 72  01 00 02 00 00 03 00 00                            block of path
 80  01 02 00 00 00 00 00 00                            block of notes: the keys 1, 2
 88  16 73 68 6f 72 74 00 00                            the values: "short"
 96  69 00 00 00 13 00 00 00                            at 104, exact; 19 characters
104  61 20 6e 6f 74 65 20 74 68 61 74 20 69 73 20 6c    block of the second note: "a note that is l"
120  6f 6e 67 00 00 00 00 00                            "ong"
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
 0  58 46 01 00 0c 00 00 00 13 3d 04 31 63 9b de 65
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
22  13 3d 04 31 63 9b de 65                                   its fingerprint
30  01 00 00 00 5d c5 e0 46 84 e7 03 e8                       one added field: level
42  0c 65 78 61 6d 70 6c 65 2e 55 6e 69 74                    example.Unit
55  fd 60 45 5c 8e 5e d7 a6                                   its fingerprint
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
14  02                             word 1, bytes 72 to 79 of the image
15  0c                             its bytes 2 and 3
16  05 04
```

## Changes

These can change without another version, because every reader of version 1 already takes the result:

- where a sender puts its blocks, when it leaves room and how much, when a map uses its places, which dead bytes it counts;
- which blocks of an image a delta names, as long as the image is right afterwards;
- new kinds of fields with new numbers in the fingerprint: no older program has a type with this fingerprint.

Everything else gets another version: of the message format for messages and fixed messages, of the hello or of the frame for
these. A frame contains bytes of an image, so a new version of the message format always goes with a new version of the frame.
The flags and the 8 bytes that are reserved get a meaning only with a new version, too. A receiver refuses a version that it
does not know, and never tries to read it.

The compact message of a content is part of the format. A program that packs the same content into other bytes is wrong, even if
every receiver can read them.
