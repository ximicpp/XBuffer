# Delta sync

A receiver that already holds a copy of a buffer gets only the bytes that changed. A delta carries raw image
bytes at image offsets, nothing is encoded per field, and after it applies, the receiver's image equals the
sender's byte for byte. The header is `xbuffer_delta.hpp`, part of `xbuffer.hpp`.

For views of a shared world, where many clients see the same entities, use [shared deltas](SHARED_DELTA.md).

## 1. Use

The sender keeps one `XDeltaBaseline` per receiver, or per group of receivers that always get the same deltas:

```cpp
XDeltaBaseline base;                     // what this client holds: nothing yet
std::string d;
buf.save_delta_into(d, base);            // the first call writes a key delta: the full state
send(d);
buf.root().units()[i].hp() -= 3;
if (buf.save_delta_into(d, base); !d.empty()) send(d);   // only what changed
base.reset();                            // the client lost its state: the next delta is a key delta
```

The receiver keeps one `XDeltaCursor` per copy:

```cpp
XReceiver<XLink::from_server> rx(maximum_capacity(1 << 20));
XBuffer<View> view;                      // empty until the first key delta
XDeltaCursor cursor;                     // which state `view` holds
if (XStatus r = rx.apply_delta(view, d, cursor); !r) {
    ask_sender_for_key_delta();          // r.code(), r.error().message say why
}
view.read([](const View& v) { use(v); });
```

`apply_delta` does not throw. On trusted links it checks the framing only; `apply_delta<XCheck::full>` checks
the result as `load` would, which is the only choice on `from_client` (section 3).

A receiver that joins a group later starts from the group's recorded state:

```cpp
std::string k;
block_base.key_delta_into(k);            // needs a baseline that has written a delta
send_to_new_subscriber(k);               // then the same deltas as everyone else
```

`save_delta_into(std::span<char>, baseline, options)` writes into your memory and returns the size. A delta
larger than the span is not written; the baseline keeps it for the next call.

### Options

| `XDeltaOptions` | Effect (all default to false) |
| --- | --- |
| `touched_only` | Compare only what was touched, below |
| `digest` | The delta carries a hash of the result, so the receiver notices a copy that was changed locally and a change the sender did not touch. One hash pass on each side |
| `whole_blocks` | Send changed 64-byte blocks whole: larger, faster to apply |

`save_delta_into` returns `XDeltaStats` (`key`, `empty`, `blocks`, `changed_bytes`, `compared_bytes`,
`delta_bytes`). `XDeltaCursor::last_check()` says what was checked for the last delta.

### Touched changes only

By default the whole image is compared with the baseline. A sender that knows what it changed can have only that
compared, so the cost follows the change and not the size of the buffer:

```cpp
const bool ok = buf.edit([&](Player& p) {
    p.armies[a].troops[t].count += 5;
    buf.touch(p.armies[a].troops[t]);    // this object
    p.items[k] += 1;                     // may insert and move entries
    buf.touch(p.items);                  // the map: its head and its block
});
XDeltaOptions o;
o.touched_only = true;
buf.save_delta_into(d, base, o);
```

- **Touch everything you change, after you change it.** A change that is not touched is not sent. While
  developing, send with `digest = true`: the receiver then reports `digest_mismatch`.
- `touch(value)` marks the object and everything it reaches; `touch(p, bytes)` marks raw bytes;
  `touch_set(field, value)` assigns and touches only when the value differs. Proxies and `transact()` touch what
  they write.
- To add or remove an element whose type owns strings or containers, write through a proxy: a touch of the
  container marks every string in it.
- The library touches its own writes (freed blocks, the free directory). After a reload, `reset`, `swap`,
  `relayout()` or a move of the storage, the next delta compares everything.
- One buffer can feed any number of baselines, on the thread that uses the buffer.

## 2. Format 2.0

**Stability.** The format is frozen: every sender and receiver of a 2.x release reads and writes these bytes.
An addition would get a new format byte, which a 2.0 receiver rejects. `tests/test_delta_format.cpp` pins the
bytes. Where the library places data inside the image is not frozen.

Little-endian. A delta writes image bytes `[32, used_end)`: the header's free state and the payload. Offsets 0
to 31 never change, and the root is always at 40. Integers marked varint are unsigned LEB128 of at most 5 bytes
with a value below 2^32.

A **block frame** is a key delta or a delta found by comparing with a copy:

| Offset | Field | Type | Value |
| ---: | --- | --- | --- |
| 0 | magic | 2 bytes | `'X' 'D'` |
| 2 | format | u8 | `0x20` |
| 3 | flags | u8 | bit 0 KEY, bit 1 RUNS (clear), bit 2 DIGEST, bit 3 EXTENT; others 0 |
| 4 | stream | u64 | The sender's stream id, nonzero |
| 12 | version | varint | The version after this delta, at least 1 |
| | used | varint | EXTENT only: (`used_end` after this delta − 40) / 8 |
| | block count | varint | |

A **run frame** comes from a baseline without a copy, or carries a single changed run: the same first four fields
with RUNS set and KEY clear, then `version` as u32 at offset 12, then `used` as above at 16. Without EXTENT,
`used_end` stays.

Then, in this order:

- **KEY**: `schema_hash` (u64), `root_type_id` (u64). A key delta always has EXTENT.
- **DIGEST**: xxHash64 (seed 0) of image bytes `[32, used_end)` after this delta.
- **Blocks** (block frames): `block count` × { varint `skip`, u8 `selector`, mask bytes, data bytes }. The image
  is cut into 64-byte blocks from its start. A block's index is the previous one + 1 + `skip` (the first:
  `skip`). `selector` 0: the 64 bytes of the block follow. Otherwise bit `w` of `selector` says that a nonzero
  mask byte for the block's 8-byte word `w` follows, and bit `j` of that mask stands for byte `8 w + j`; then
  come the bytes the masks name. Block 0 never goes whole and has no mask bits below offset 32.
- **Runs** (run frames): to the end of the delta, { varint `gap`, varint `length`, `length` bytes }. A run starts
  `gap` bytes after the previous one ends (the first: after offset 32); `length` is nonzero.

Every byte written lies below `used_end`, and nothing may follow the last section.

**Applying.** A key delta applies to an all-zero image of `used_end` bytes. Any other delta applies to version
`version - 1` of the same stream; bytes past a smaller `used_end` are zeroed. The receiver checks the frame,
then patches, then checks the digest and the result (section 3).

**Errors** are those of wires, plus `delta_base_mismatch` (the delta is for another state than the copy holds)
and `digest_mismatch`. A block or run out of bounds is `invalid_extent_table`.

## 3. What the receiver checks

**Full check.** The result must pass exactly what `XBuffer<T>::load` checks of the same image, with the same
errors. A key delta is verified whole. For later deltas the receiver keeps a map of the bytes that the check
reads, so most deltas need little work (`last_check()`):

| | When |
| --- | --- |
| `none` | The delta wrote only values that no check reads: numbers, map values, characters |
| `in_place` | It wrote bools, string or container heads, keys or free blocks: those are checked one by one |
| `full` | Anything else, or an in-place check failed: the whole image is verified |

A copy that was moved, reloaded, grown or edited since the last delta gets the next one verified in full.

**Trusted links.** `server_peer` and `from_server` use `admit` by default: the framing, the stream and version, the
fingerprint of a key delta, and that every byte written and the root lie inside the image. What the bytes mean
is the sender's promise. `from_client` always uses the full check, and `XBUFFER_FORCE_FULL_CHECK=1` (the default
without `NDEBUG` and under sanitizers) makes every link do so.

## 4. Guarantees

- **Byte identity.** The receiver's image `[0, used_end)` equals the sender's, free blocks included.
- **All or nothing.** A delta that is rejected leaves the buffer and the cursor as they were. A key delta that
  fails after its header checks leaves both empty.
- **Order.** Versions count up per stream, so a lost, repeated or reordered delta is rejected with
  `delta_base_mismatch`, also across `XDeltaBaseline::reset()`.
- **Empty deltas.** When nothing changed, nothing is written and the version stays.
- **References.** After any delta, take plain references into the copy again; after a key delta also proxies.

## 5. Rules for senders and receivers

- **The copy is read-only.** A receiver that edits it no longer holds the state the next delta expects, and only
  `digest` notices. `clone()` it to edit.
- **Same schema on both ends**, or versions of one add-only family. The handshake
  ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md)) checks that first; asking for another key delta does not help
  against `schema_mismatch`.
- **Keep positions stable.** An erase from the middle of an `XVector`, or an insert into an `XSet` or `XMap`,
  moves the later elements and sends them. For a changing set of entities use slots: a unit that enters takes a
  free one, a unit that leaves clears its own.
- **Reserve capacity** for the expected size: a container that outgrows its block is sent whole.
- **`relayout()` belongs to the sender**, never to a copy. The delta after it is about the size of a key delta.
- With `XBUFFER_HARDENED=1` a delta inside an open scope is refused with `borrowed`: send after the scope.

## 6. A baseline without a copy

A normal baseline holds one copy of the used bytes per receiver. `XDeltaBaseline(XDeltaRecord::touches)` holds
none: each delta carries the bytes touched since the last one, changed or not. Touch exactly what changes
(`touch_set`). When the touches do not say what changed, such as after a reload or when the baseline missed too
many deltas, it sends a key delta. `key_delta_into` is not available. Writing the delta of one changed scalar takes
about 120 instructions.

## 7. Cost

- **Sender**: a comparison of the image, or of the touched blocks, with the baseline.
- **Receiver**: the bytes written, then the check of section 3. The full check keeps a map of 29 bytes per
  64 bytes of image. Working memory is shared by all cursors, or baselines, of a thread;
  `XDeltaCursor::release_scratch()` and `XDeltaBaseline::release()` free it.
- **Size**: in the viewport model of `tests/test_delta_sync.cpp` (120 units; per tick 30% move, 5% lose hp, 2 leave
  and 2 enter) a delta is about 260 bytes, a `save_compact` 5,946.
- A big-endian host converts the whole image for every delta ([contrib/portable](../contrib/portable/README.md)).

## 8. Which elements changed

`XDeltaChanges` (experimental) tells a client which elements the last delta changed, so it refreshes 30 units
instead of comparing 1,000. It has its own header:

```cpp
#include "xbuffer_delta_changes.hpp"

XDeltaChanges changes;                               // one beside each XDeltaCursor
if (rx.apply_delta(held, d, cursor)) {
    (void)changes.read(held, d, cursor);             // every delta, right after it was applied
    held.read([&](const View& v) {
        if (v.units.size() < shown.size()) remove_from(v.units.size());
        changes.each(v.units, [&](std::size_t i) { refresh(i, v.units[i]); });
        if (changes.touches(v.tick)) show_tick(v.tick);
    });
}
```

- `each(container, f)` calls `f(i)` for each element of an `XVector`, `XSet` or `XMap` that is new or has
  another value, in ascending order. `touches(value)` answers for one field, element, record or container. What
  an element owns is part of it.
- **Nothing is missed; more may be reported**: elements that moved because of an erase or insert before them,
  a container that moved to another block, bytes that were sent unchanged.
- `everything()` is true when nothing more exact is known: after a key delta, after the first `read()`, after a
  delta that was not read, and when `read()` returned false (damaged bytes, another delta, no memory).
- Removed elements are not reported: compare `size()`. Ask an `XOptional`, an `XVariant`, each element of a fixed
  array and each entry of an `XHashMap` with `touches()`.
- Pass references into the buffer, not copies.

For 30 changed units of 1,000 it takes about a fifth of the time of comparing them all, for 300 a little under
half. It holds an eighth of the size of the object.
