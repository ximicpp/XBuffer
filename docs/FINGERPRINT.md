# The fingerprint

A message carries a 64-bit number that says which record it holds. Two programs exchange a message if their fingerprints are
equal, whichever compiler, language or C++ version computed them. `xbuffer::fingerprint<T>()` in
[type.hpp](../include/xbuffer/type.hpp) computes it at compile time.

It is the 64-bit FNV-1a hash of the bytes described here:

```text
hash = 0xcbf29ce484222325
for each byte: hash = (hash xor byte) * 0x100000001b3, modulo 2^64
```

## The bytes

Numbers are written with their lowest byte first: `u8` 1 byte, `u16` 2 bytes, `u32` 4 bytes. A *name* is its length as `u16`,
then its characters.

```text
input(message)   = 58 4f, name of the message, fields(record)
fields(record)   = for each field that takes part, in the order of the record:
                       name of the field, kind u8, offset u32, size u32, detail(type)
                   then 0 as u8, size of the record u32
element(type)    = kind u8, size u32, detail(type)

detail(vector)   = element(its element)
detail(optional) = element(its value)
detail(map)      = element(key), element(value)
detail(array)    = number of elements u32, element(its element)
detail(record)   = fields(record)
detail(others)   = nothing
```

- The first two bytes are the mark of this [format](FORMAT.md#the-header), `X` `O`. The version of XBuffer on `rewrite/core` begins
  with the name, so the same record never has the same fingerprint in both.
- Offsets and sizes are those of the C++ type in bytes: 8 for a string, a vector and a map; for an optional the size of its
  value plus its alignment.
- A field without a name of its own, an element or a key, has neither a name nor an offset.
- The C++ names of records do not take part: a nested record can be renamed. The name of the message, the names of the fields
  and their order do.
- The mark of `XBUFFER_CLIENT_MESSAGE` does not take part.

| Kind | Number | |
| --- | --- | --- |
| unsigned integer | 1 | `long` and `long long` of the same size are the same |
| signed integer | 2 | `signed char` is one |
| floating point | 3 | `float`, `double` |
| `bool` | 4 | |
| `char` | 5 | signed or not |
| unsigned enum | 6 | by the underlying type |
| signed enum | 7 | |
| `XString` | 8 | |
| `XVector` | 9 | |
| `XMap` | 10 | |
| `XOptional` | 11 | |
| record | 12 | |
| `std::array` | 13 | |

The description of a type in `type.hpp` uses the number 0 for `XSpare`, which is never written.

## What does not take part

- **`XSpare` fields are left out.** The size of the record, which is written at its end, includes them.
- **A record that evolves is written as its first version.** Wherever a record appears that says `XBUFFER_EVOLVES(New, Old)`, as
  the message or anywhere inside it, `fields(Old)` is written in its place, and so on back to the version that says nothing. So
  all versions of a record have one fingerprint.

## What a record may contain

- integers of 1 to 8 bytes, `bool`, `char`, `float`, `double`, and enums that name their underlying type, which is one of these
  integers. Not `long double`, `wchar_t` and the character types `char8_t`, `char16_t`, `char32_t`, and no enum of `bool` or
  `char`: whether `char` has a sign depends on the platform;
- `XString`, `XVector`, `XMap`, `XOptional`, `std::array` with at least one element, and other records. They can contain each
  other, but no record can contain itself;
- `XSpare`, as a field of the record itself, not as an element, a key or a value.

A record has at least one field and is a plain struct with the natural layout of C++: no base class, bit-field, packing or
`alignas`, and no `const` or `volatile` field. Names of messages and fields are 1 to 255 characters from `!` to `~`.

## Examples

[fingerprints.cpp](../tests/format/fingerprints.cpp) has 20 records, and
[fingerprints.inc](../tests/format/fingerprints.inc) their sizes and fingerprints.
[fingerprints.py](../tests/format/fingerprints.py) computes them from this page alone, without a compiler; an implementation in
another language can use it to compare, with `--bytes NAME` byte by byte. The build compares its results with those of the compiler.

One of them in full, the record `struct Spare3 { std::uint64_t id; std::int32_t level; std::uint16_t wins; std::uint16_t losses;
XSpare<8> spare; }`. It is the third version of `struct Spare1 { std::uint64_t id; XSpare<16> spare; }` with the message name
`example.Spare`, so these are the bytes of all three:

```text
58 4f                                           the mark
0d 00 65 78 61 6d 70 6c 65 2e 53 70 61 72 65    name of the message, 13 characters
02 00 69 64                                     name of the field: id
01 00 00 00 00 08 00 00 00                      unsigned integer, offset 0, size 8
00 18 00 00 00                                  end of the fields, size of the record: 24
```

Fingerprint: `0x0a81f2d6ffd4621e`.
