# Image and wire format

Wire format 3.0. A buffer's memory and its wire are the same bytes, the image. A dense wire is the image as it is;
a sparse wire leaves out ranges that load as zero. Readers reject every other format.

## 1. Image

The image starts with a 40-byte header (`XWireHeader`). All fields are little-endian:

| Offset | Field | Type | Value |
| ---: | --- | --- | --- |
| 0 | `magic` | u32 | `0x00034F58`: bytes `'X' 'O' 3 0` |
| 4 | `header_bytes` | u32 | 40 |
| 8 | `schema_hash` | u64 | The root type's schema hash |
| 16 | `root_type_id` | u64 | The root type's id |
| 24 | `used_bytes` | u32 | Bytes in use, header included; a multiple of 8 |
| 28 | `extent_count` | u32 | 0 in memory and on a dense wire |
| 32 | `free_dir` | u32 | Offset of the free directory, 0 for none |
| 36 | `free_bytes` | u32 | Bytes in free blocks, without the directory |

A big-endian host keeps its images in host order in memory and converts what it sends and receives
([contrib/portable](../contrib/portable/README.md)); the wire is the same.

**Blocks.** The root object is the first block, at offset 40. Every block is 8-byte aligned, a multiple of 8 long,
and has no header; its length follows from its owner:

- string: `round8(capacity_ + 1)`
- vector, set, map: `round8(capacity_ * sizeof(T))`
- root: `round8(sizeof(T))`

**Exact coverage.** The header, every block reachable from the root, the free directory and the free blocks tile
`[0, used_bytes)` without overlap.

## 2. Container heads

Every head is 12 bytes with 4-byte alignment: `data_delta` (i32), `size_` (u32), `capacity_` (u32). `data_delta` is
the distance from the head to its block.

**Inline strings.** A string of at most 10 bytes may be stored in the head's bytes 0 to 10. Bit 31 of `capacity_`
(head byte 11) marks this form, bits 24 to 30 hold the length, and every unused byte is 0.

**Optional values.** `XOptional<T>` is `alignof(T)` state bytes, then T's bytes. State byte 0 is 1 when the value is
present; any other value reads as absent. The other state bytes are 0. An absent optional holds a valid T, so
zero bytes are an absent optional.

**One-of values.** `XVariant<Ts...>` is S bytes of storage, one index byte, then zeros up to a multiple of A: S and
A are the largest size and alignment of the alternatives and of the `XVariantSpare<N, A>` reserves. Index 0 is
empty, i + 1 the i-th alternative; reserves take no index. An index above the known alternatives is one a later
version added. Zero bytes are an empty variant.

**Owner by address.** A head does not name its image. The library finds the image from the head's address, through a
table with one byte per 4 MiB of address space, and only to allocate, grow or free a block. A head outside every
image, such as a temporary on the stack, holds empty and inline values only.

## 3. Wire

```
dense:   image bytes [0, used_bytes)                        (extent_count 0)
sparse:  header (40 bytes, extent_count n > 0)
         extent table: n x {u32 offset, u32 bytes}
         the extents' bytes, concatenated
```

The extents of a sparse wire are ascending, disjoint, 8-aligned and multiples of 8 bytes long, and the first
starts at 40. Gaps load as zeros, and the receiver writes `extent_count` 0. A trusted receiver that raises its
limit accepts only gaps that senders make: at most `free_bytes` in all, or zero runs as 2.0.0 sent them.

**Emission.** `XSaveOptions{.emission}` selects the form:

| Emission | Wire |
| --- | --- |
| `automatic` (default) | The compact wire when the free blocks are at least 512 bytes and at least 1/8 of `used_bytes`, otherwise as `free_runs`. Containers that shrank far below their capacity count as free and, from 16 KiB, the spare capacity of those in the root object |
| `free_runs` | Dense, or without the bodies of free blocks when `free_bytes` is at least 4 KiB and runs of at least 4 KiB exist |
| `dense` | The image |

`free_runs` and `dense` load as the sender's image, byte for byte. The **compact wire** (`save_compact`) holds the same
contents in a new layout: the blocks in member order from the root, short strings inline, no free block. With the
default `XCompactOptions{.slack_div = 8}` a vector of at least 8 elements gets size / 8 + 1 spare ones; with 0 every
capacity equals its size, which is the smallest wire.

## 4. Allocator

The free blocks and their directory live in the image:

- **Free block**: `{u32 next, u32 0}`, then zeros. The blocks of one size form a stack; 0 ends it.
- **Directory**: `{u32 n, u32 cap}`, then `cap` entries `{u32 size, u32 head}`: `n` used ones with ascending sizes,
  then `{0xFFFFFFFF, 0}`. It has at least two entries (`cap >= 2`), and a size with no block may keep its
  entry with head 0.
- **Allocation** takes a block of the exact size, else splits the next larger one, else extends `used_bytes`.
  Freeing a block zeroes it and never lowers `used_bytes`.
- When an image at its maximum has no room for a directory, a freed block is lost until the next save, which
  recomputes the free blocks.

## 5. Validation

- **admit** (trusted links): the header (magic, version, size, fingerprint, `used_bytes`), the extent table, the
  total length, and that the image holds the root. The rest is the sender's promise.
- **bounds** (`view` of client data): the same, and a walk that keeps every read in bounds.
- **full** (`load`, `XCheck::full`): the admit checks, then
  - the free directory: aligned, in bounds, at least two entries, ascending sizes; every free block in bounds and
    their sizes add up to `free_bytes`. Of a free block only the first 8 bytes are read, so the rest may hold
    other bytes, which no value depends on;
  - a walk from the root in member order: every block in bounds, aligned and overlapping nothing;
  - heap strings end with NUL, inline strings are at most 10 bytes with zeros behind, a `bool` is 0 or 1, the keys
    of sets and maps ascend strictly;
  - coverage: header, live and free bytes equal `used_bytes`.
