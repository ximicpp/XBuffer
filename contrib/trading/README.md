# Trading add-ons (contrib)

Two headers that the trading example, demo and benchmarks use. They are not part of the library:
`xbuffer.hpp` does not include them, the CMake package does not install them, and they carry no
stability promise ([USER_GUIDE.md](../../docs/USER_GUIDE.md) section 8). They use library internals,
so take them from the same XBuffer version as the library. Include them with the XBuffer source root
on the include path:

```cpp
#include "contrib/trading/xbuffer_id_index.hpp"      // XIdIndex
#include "contrib/trading/xbuffer_shm_publish.hpp"   // XShmPublisher, XShmReader (Linux, Apple)
```

| Header | What | Page |
| --- | --- | --- |
| `xbuffer_id_index.hpp` | `XIdIndex`: 64-bit ids to pool positions, in the buffer | below |
| `xbuffer_shm_publish.hpp` | `XShmPublisher`, `XShmReader`: one writer process, readers on the same machine | below |

Fixed-size messages, a third header here in 2.1, are part of the library since 2.2.0: include
`xbuffer_fixed_message.hpp` ([USER_GUIDE.md](../../docs/USER_GUIDE.md) section 4.5).
`contrib/trading/xbuffer_fixed_message.hpp` forwards to it.

Their tests stay with the library's (`tests/test_id_index.cpp`, `tests/test_shm_publish.cpp`,
`tests/fuzz/fuzz_id_index.cpp`) and run in every validation build.
How they fit a trading service: [TRADING.md](../../docs/TRADING.md).

## Id index

`XIdIndex` maps 64-bit ids (an exchange's order numbers) to positions in a pool
the record keeps (an `XVector` of orders, or positions the program packs itself, such as
`book << 24 | slot`). It lives in the buffer next to the pool, so a replica, a late joiner and a
clone have it as they arrive, with no rebuild:

```cpp
struct Order { std::uint64_t id; std::int64_t price; std::uint32_t qty; std::uint32_t flags; };
struct Book  { XVector<Order> pool; XIdIndex index; };
XBUFFER_RECORD(Order, id, price, qty, flags)
XBUFFER_RECORD(Book, pool, index)

const bool ok = buf.edit([&](Book& b) {
    // The id stored at a position; any position must be safe (see below).
    auto key_of = [&](std::uint32_t pos) { return pos < b.pool.size() ? b.pool[pos].id : XIdIndex::no_id; };
    b.index.reserve(300'000, key_of);                // before the open: no growth during the day
    b.index.insert(id, pos, key_of);                 // the id must be absent
    std::uint32_t at = b.index.find(id, key_of);     // XIdIndex::npos when absent
    std::uint32_t was = b.index.erase(id, key_of);   // its position, or npos
});
```

Several books can share one index, with positions the program packs (`book << 24 | slot`). A
lookup that knows its book filters the others out: find's `key_of` returns `XIdIndex::no_id` (an
id the index never holds) for another book's position, and erase searches through `holds(pos, id)`.
Erase's own `key_of` still reads every book, since the entries it moves back can be any book's:

```cpp
struct Shelf { XVector<Order> pool; /* the book's levels */ };
struct Market { XVector<Shelf> books; XIdIndex index; };

const bool ok = buf.edit([&](Market& m) {
    auto key_of = [&](std::uint32_t r) {                 // any book (erase moves entries of all)
        return m.books[r >> 24].pool[r & 0xffffff].id;   // checks of r left out: see below
    };
    auto key_in = [&](std::uint32_t book) {              // one book: one comparison for the others
        return [&, book](std::uint32_t r) { return (r >> 24) == book ? key_of(r) : XIdIndex::no_id; };
    };
    std::uint32_t at = m.index.find(id, key_in(book));
    std::uint32_t was = m.index.erase(id, key_of, [&](std::uint32_t r, std::uint64_t x) {
        return (r >> 24) == book && key_of(r) == x;
    });
});
```

- **What it holds.** Positions only (4 bytes an entry): a probe compares the id through
  `key_of(pos)`, which reads it from the pool record. Open addressing with linear probing and
  backward-shift deletion (no tombstones): an insert writes one entry, an erase a run of them.
  `size()` is the ids held, `capacity()` the table length.
- **Size it before the busy hours.** `reserve(n, key_of)` makes the table at least
  `bit_ceil(ceil(n / 0.6))` entries, so n ids stay at or below 0.6 load (283,000 ids take 2^19
  entries, 2 MiB); the ids it holds are placed again (`key_of` is not called on an empty index).
  Past 7/8 load an `insert` doubles the table and places every id again, a stall of milliseconds
  for a large table; `try_insert` never grows and returns false instead.
- **`key_of` takes any position.** The index trusts nothing of its bytes: the table length comes
  from the vector (a length that is not a power of two uses the largest power of two below it, and
  a table of fewer than 2 entries holds nothing), a probe takes at most that many steps, and the
  counter is never used as an index. So any received bytes are safe to use, but an entry may name
  any position, and `key_of` must answer for it (`pos < b.pool.size() ? ... : XIdIndex::no_id`; a
  program whose content is its own may leave the checks out). Content from a link that is not
  trusted is rebuilt locally: `rebuild(pool_size, key_of, live)` places every position for which
  `live(pos)` holds.
- **`no_id`.** The id `~0ull` (`XIdIndex::no_id`) cannot be an id of yours (an order number): the
  index never holds it, `find` of it returns `npos`, and `insert` asserts (in debug builds) that the
  id is not it. That makes it the filter's answer for a position that cannot hold the id. Only
  `find`'s `key_of` and erase's `holds` may filter; erase's `key_of` must not, since it places the
  entries that move back by their ids (a filtered one corrupts the table).
- **A lookup handle (experimental).** `XIdIndex::Finder f = index.finder();` takes the table's
  address, length and mask once, for a run of lookups while the index does not change, such as a
  period's quote lookups in a table of contract ids the session does not add or remove:
  `f.find(id, key_of)` answers as `find` does, in fewer instructions (it checks no length and no
  `no_id`, and its probe does not count its steps). It has two preconditions that `find` does not:
  - The id is not `no_id`, as for `insert`. Only a `key_of` that answers `no_id` for some position
    (another book's, as above) could then return a wrong position. An id taken from an outside
    message is checked against its range before the lookup.
  - The table has an empty entry. Every table the index writes keeps one (inserts stop at 7/8 load,
    and a buffer out of room never takes the last one), and so does what a delta, a compact load or
    a clone brings from it. Content from a link that is not trusted is rebuilt first (`rebuild`), as
    above: a table without an empty entry would never end the probe.

  A handle is valid until the index changes (`insert`, `try_insert`, `erase`, `reserve`, `rebuild`,
  `clear`, a delta applied to the buffer) or the payload moves, which it never does inside one
  `edit()` (USER_GUIDE section 3.5); take a new one after. Debug builds
  assert both preconditions, a bound on the probe's steps, and that the table has not moved or
  changed length since `finder()`. A default-constructed `Finder` finds nothing.
- **Deltas.** The index touches what it writes (one entry and the counter for an insert, the run
  that moved for an erase, the whole table for a growth), so `touched_only` deltas
  ([DELTA_SYNC.md](../../docs/DELTA_SYNC.md)) carry it without touches of yours; the pool records you change
  are yours to touch as always. Compact saves keep the whole table (its length is the table size).
- **The hash is part of the wire.** The home entry of an id is the top bits of
  `id * 0x9e3779b97f4a7c15`; both ends must use the same function or every lookup misses. The
  wire signature names it (`xidindex[h:fib64]`), so a record of the same layout is another type,
  and a later hash function will be another type (`XIdIndex2`), which the handshake refuses.
- **Not included.** Ids other than 64-bit integers, stored keys or values, and access from more
  than one thread (the buffer's rule, USER_GUIDE section 3.6). Use it from `edit()` or `plain_root()`: a
  field proxy (USER_GUIDE section 3.5) reaches its fields, not its operations.

## Shared memory publication

`xbuffer_shm_publish.hpp` lets one
writer process publish a buffer's state to reader processes on the same machine, such as the
strategy, risk and monitoring processes that read the order book a replica keeps. The writer saves
the state's compact wire into one of K slots of a shared memory region and then points the
region's `latest` at it. A reader reads the latest complete publication in place, with no copy,
while it holds a lease on it, or copies it into a buffer of its own. Linux and Apple systems (POSIX
shared memory): `XBUFFER_SHM_PUBLISH` is 1 there, and 0 elsewhere (Windows, Android), where the
header declares nothing else. [`examples/trading`](../../examples/trading/trading_state.cpp) runs it
with `XIdIndex` in a trading state service: a primary, a replica that publishes, a strategy that
reads under a lease and a late joiner. [`demo/trading`](../../demo/trading/README.md) runs them as
processes, with the region's writer changing at each takeover.

```cpp
#include "contrib/trading/xbuffer_shm_publish.hpp"

// The writer, one per region: a replica, after the deltas of each period (10 ms or more).
auto pub = XShmPublisher<Book>::create("book", XShmOptions{.slots = 3, .readers = 64,
                                                           .slot_capacity = 32u << 20});
XResult<XShmPublication> p = pub->publish(buf);  // p->published is false when skipped
pub->reap();                                     // on a timer (100 ms): readers that died

// A reader, in another process.
auto rd = XShmReader<Book>::open("book");        // refused if Book's type or schema differs
rd->read([&](const XView<Book>& v) { use(v->pool.size()); });  // in place, under a lease
rd->copy_into(mine);                             // the latest into an XBuffer<Book> of its own
```

- **The writer never waits.** A publication takes a slot that is not the latest and whose
  generation no reader leases. When readers lease every other slot, it is skipped
  (`published` false, counted by `skipped()`) and the next one tries again. With K slots, K - 1
  leases on older publications held at once make a skip, so a lease read should read what it
  needs and return; a reader that keeps a state for long copies it.
- **What each side costs.** A publication is one compact save of the whole state into the slot
  (`save_compact_into`), so it suits periods of 10 ms or more: bench/shm/README.md has the numbers
  for a 17 MB order book. A lease read checks the wire's framing (`XCheck::admit`, no walk of the
  object graph) and reads the bytes where they are; a copy read copies the whole wire, and copies
  again when the writer took the slot meanwhile (the slot's generation changed).
- **Checks.** Opening compares the region's magic, layout version, root type id and schema hash
  with T's, as the handshake does: a reader, or a writer that takes over, of another type or
  another schema of the same root is refused. The members of one add-only family
  ([SCHEMA_EVOLUTION.md](../../docs/SCHEMA_EVOLUTION.md)) share the first version's schema hash, so they open
  each other's regions, as they pass each other's handshake; a newer field reads 0 in what an older
  writer published. Reads check the framing only, for the processes of one machine that trust the
  writer; the bytes a slot holds are clamped to its capacity.
- **Failures.** A writer that dies in the middle of a write leaves that slot's generation odd and
  `latest` on the previous complete publication, which readers go on reading. A new writer takes
  the region over with `XShmPublisher<T>::open(name)` once the old writer's process is gone
  (refused while it runs) and goes on from the publication count in the region; the state it
  publishes is its own (a replica's, or the latest publication copied with `copy_into`). A reader
  that dies holding a lease is cleared by `reap()`, which the writer also calls when it finds no
  slot; the next reader that opens reuses a dead reader's entry. A process is dead when
  `kill(pid, 0)` says so: a pid that another process takes within the check period counts as
  alive until that process exits. Only an entry's owner writes its lease, so a dead reader's
  lease keeps its slot until the entry is freed or taken.
- **One thread, one process, one PID namespace.** An `XShmReader` is used by one thread at a time,
  and only in the process that opened it: a child forked with it would write the parent's lease.
  The writer and its readers run in one PID namespace (one container), since a reader's life is
  judged by its pid.
- **Limits.** One writer per region; the slot capacity is fixed at `create` (a larger state is
  `capacity_exceeded`); a name is at most 30 characters on macOS; the region stays until
  `XShmPublisher<T>::remove(name)` (`shm_unlink`), and `create` refuses a name that exists.
  Each slot holds the whole state: a slot that takes only the deltas since its last publication
  is not done yet.
