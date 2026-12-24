# Changelog

Key changes per release. Measurement details and the long form of every entry are in the Git history
of this file and in the pull requests.

## Unreleased

New:

- **`XDeltaChanges` (experimental): which elements a delta changed.** A client that shows 1,000 units and
  wants to refresh the 30 that changed kept the old values and compared all of them after each delta. Now it
  reads them from the delta it just applied: `changes.read(held, delta, cursor)`, then
  `changes.each(v.units, f)` for the elements and `changes.touches(v.tick)` for a field. Whatever has
  another value is reported, with what its strings and containers hold; more may be reported when elements or
  blocks moved. It takes about a fifth of the time to compare 1,000 units of which 30 changed. Header
  `xbuffer_delta_changes.hpp`, which `xbuffer.hpp` does not include; messages, deltas and existing interfaces
  are unchanged. DELTA_SYNC.md section 8. `test_delta_changes`.
- **C#: `Changed` and `HasChanged` tell what the deltas changed.** `foreach (int i in client.Changed(world.units))`
  gives the positions of the units that have another value than at the last `client.ClearChanges()`, over all
  deltas applied since, without garbage; `HasChanged(view)` answers for a record, a string or a container. The
  same rules as `XDeltaChanges` in C++, and the same answers for the same delta. Nothing is kept track of
  before the first `ClearChanges()`. Generate the C# code of your messages again: the tables of `XOptionalOf`
  fields say more. CSHARP.md section 4.3. `test_native_core`.

Faster:

- **C#: `foreach` loops that change the buffer, and views kept over many changes.** Every element of such a
  loop was looked up through all moves since the loop had begun, so that its time grew with the square of the
  number of elements. A step now follows only what moved since the step before, and a loop costs as much as
  the changes in it. A view that is kept while many elements move finds its own faster: 10,000 moves later
  with 5,000 instructions instead of 120,000 (GCC, x86-64), as soon as such views are used repeatedly; the
  core keeps up to a few megabytes for that while they are. Which elements a loop visits and when a view
  ends is unchanged. The exception of a view that ended with its age says so, and no longer that its content
  may have been replaced. CSHARP.md section 4.2 has the rules for loops. `test_native_core`.
- **C#: a `foreach` over an `XSet` of numbers or an `XArray` of values may change the buffer** as one over an
  `XVector` may: it looks at the container again at each step. It went through a `Span` and could read the
  old place of the values. Where nothing changes in the loop, `foreach (var x in ids.Span)` is as fast as
  before. `GetEnumerator` returns another type, so `foreach (ref readonly var x in ids)` needs `.Span`.
- **Lookups in an `XMap` or `XSet` by a string.** The search compares the first 8 bytes of the keys as one
  number and reads the rest only where they are equal. A lookup of an 8-character key among 100 takes 38%
  fewer instructions (GCC 13; Clang 18: 32%), and one of a 12-character key among 1,000 takes 36% fewer when
  the keys differ early. The gain shrinks as the common beginning of the keys gets longer: with 7 characters
  in common the count is what it was, and keys that all begin with the same 8 characters or more, such as
  `inventory/item/17`, take about 20% more instructions and up to 10% more time than before. Put the part
  that differs first where that matters. Maps with number keys have the same code as before. New gate row
  `proxy.map.find_text`.
- **Writes by a string key through a proxy** (`root.items()[key].count() = 1`, and with `find(key)`). A proxy
  keeps a key of up to 31 characters in place, where 16 or more took two host allocations; a longer one takes
  one, which the copies of the proxy share. Together with the search above, a write to one of 100 entries
  takes half the instructions for 24-character keys (GCC 13: 1,096 to 545; Clang 18: 1,062 to 539) and about
  40% fewer for 8-character keys (856 to 490; 799 to 499). `name = other_name` between string proxies,
  `set.insert(text)` and `map.insert_or_assign(key, value)` copy nothing outside the buffer any more.

Fixed:

- **A proxy write without host memory no longer ends the program.** `map[key]` and `map.find(key)` with a key
  of 16 characters or more, a string proxy assigned to another, and `set.insert(text)` ended it when the
  process heap was exhausted; in builds without exceptions, so did a batch of numbers read from the same
  buffer. They now record `host_allocation_failed`, change nothing, and work again after `clear_error()`, as
  the guide says of every failure. `test_proxy_host_memory`.
- **`try_emplace` with a key of a type of your own that converts to `std::string_view`** stored wrong
  characters when the key viewed a string of the same buffer and the write moved it.
- **`XHashMap`: the delta after a transaction that was rolled back.** When the transaction had written such a
  map near the buffer's maximum size, a sender with a `touches` baseline could make a delta that receivers
  refuse (`delta run out of bounds`), so that they had to ask for the whole object.
- `assign` and `append` of a `std::span<const bool>` through the proxy of an `XVector<bool>` compile.
- Tools: a test that the kernel ends under wine (no memory) fails its CTest run in the 64-bit Windows columns.
  With wine32 installed it counted as passed: `wine` then starts a 64-bit program as another process and
  exits with 0. The toolchain files take the 64-bit loader.

## 2.4.0: C# programs, a mark for what clients receive, earlier reports of mistakes in `edit()`

Minor release after 2.3.1. .NET programs can read, change and send the messages of C++ programs in place
(experimental). Three mistakes that used to pass without a sign are now reported: a message type for clients
sent in a way that carries old values, an `edit()` whose failure nobody looked at, and a plain reference kept
too long inside a scope (in AddressSanitizer builds). Appending records through a proxy is faster. Wire 3.0,
Delta 2.0, shared delta 2.0 and every schema fingerprint are unchanged, and every 2.x release reads what the
others write.

When upgrading:

- `edit()` and `build()` are `[[nodiscard]]`. A program that ignores the result gets a warning, and one built
  with `-Werror` (MSVC: `/WX`) does not compile until it checks the result (USER_GUIDE.md section 6 has the
  pattern) or writes `(void)` before a call after which it checks `ok()`. Behavior is unchanged.
- A program that loads its own saved files on the trusted tier: change to `XBuffer<T>::try_load`, or to
  `reload<XCheck::full>` into a buffer it keeps, and keep a checksum beside the file (below).

New:

- **C# (experimental).** .NET programs read, change and send the same messages in place, without a
  serialization step and without garbage, and exchange deltas with C++ both ways. The new header
  `xbuffer_csharp.hpp` writes the C# code of your message types; one native library, built from the C++
  headers, serves all of them. The NuGet package `XBuffer.2.4.0.nupkg` is among the files of this release,
  with the library for Windows x64 and x86, macOS, and Linux x64 and arm64; it is tested on .NET 11. It may
  change in a minor release. [CSHARP.md](docs/CSHARP.md) is the guide, and says what C# does not have. Types
  that C++ programs use compile to the same code as before.
- **`XBUFFER_CLIENT_VISIBLE(T)`**, a mark for the root types that clients receive. By default the bytes of
  removed elements, of earlier messages and of record padding stay in a buffer, and `save_verified`,
  `borrow_wire` and `save_delta` send them; until now only the documentation said so. For a marked type a
  send that could carry them does not compile, and the message names what to change: build with the new
  `XBUFFER_SCRUB=1` (CMake: `-DXBUFFER_SCRUB=ON`), which turns on the four `XBUFFER_SCRUB_*` switches at once,
  or send with `save_compact`; a record with padding needs an explicit field. A client that only receives
  the type changes nothing. Defaults, the format and the code of types without the mark are unchanged.
  DEPLOYMENT.md section 4.1 also says how to split data by who may see it, and that an object saved without
  the switch needs one `relayout()` before it goes to a client. `test_client_visible`.
- **The compiler reports an ignored `edit()` or `build()`.** A failure in an `edit()`, such as a write to an
  index that is not there, stays recorded: every later `edit()` of the buffer then returns false without
  running its function, until `clear_error()`. A program that ignored the result kept an object that no
  longer changed, and heard of it only when the next save was refused. The warning names the functions that
  tell more. The examples and the documentation check the result now.
- **AddressSanitizer builds report a plain reference that was kept too long inside an `edit()`**: to an
  element whose vector or map has grown, into an element that was erased, to the characters of a string
  that got longer, or into an object that outgrew its storage. AddressSanitizer reported these for
  `std::vector` and said nothing for a buffer, where the write went into a freed block and the damaged
  image was sent. A block freed inside a scope now stays unreadable until the scope ends; a scope keeps at
  most 64 KiB of them, so an object close to its maximum can reach it a little earlier in these builds.
  There is nothing to switch on, and other builds have the same code as before. USER_GUIDE.md section 3.5.
  `test_dangling_reports`.

Faster:

- **Records appended through a proxy** (`emplace_back()`, then the fields). The proxy finds its vector once
  instead of twice, and a full vector grows where it is when its buffer has the room. A new object with
  16 records of an integer and 64 characters takes 20% fewer instructions with GCC 13 and 19% fewer with
  Clang 18, the same records in an `edit()` 8% and 9% fewer. Part of that is one test: a string's or
  vector's first block no longer searches the free blocks when all of them together are smaller than it.
  The bytes of a buffer are the same as before. `test_proxy_records`.

Fixes:

- Two threads that take the first proxy of one buffer at the same moment. The one-thread rule forbids it
  (USER_GUIDE.md section 3.6); the library still gives both the same control block. Since 2.3.1 the second
  thread also read a flag that the first was writing, a data race that ThreadSanitizer reports; both still
  got the same block. It reads nothing now. `test_thread_check`.
- `XBUFFER_REJECT_IMPLICIT_PADDING` did not check `save_delta_into` with a span as its output, nor did
  that call check that T is a wire type. Both do now, as in the other forms.
- **Documentation: a saved file is read with the full check, after a checksum that the application keeps
  beside it.** The user guide listed your own saved files under the trusted tier, which does not look inside
  the image: a file with one damaged offset could make the program read or write out of bounds. The full
  check alone is not enough either, because it sees the structure and not whether a value changed: of 4,000
  damaged saves it accepted 1,350, with a CRC-32 none got through. The new example `save_file.cpp` shows the
  whole path, with a write that leaves the old save in place until the new one is complete. No library
  change.

## 2.3.1: shared deltas on links that lose messages, and small fixes

Over a link that loses or reorders messages, a client could apply a shared delta to the wrong entries without
an error. Every release from 2.0.0 to 2.3.0 is affected; the defect is in the sender, so updating the sender
is enough. Links that deliver every message in order (TCP) are not affected.

This patch release fixes that. It also fixes an example that left clients without changes, a damaged length
that made a trusted receiver reserve too much memory, a proxy write lost when memory runs out, and vectors
that grow by small steps of `resize()`. Wire 3.0, Delta 2.0, shared delta 2.0 and every schema fingerprint
are unchanged, and every 2.x release reads what the others write.

When upgrading:

- A server that sends shared deltas through the library's publisher (`XSyncPublisher`) over a link that can
  lose or reorder messages: update the server. Its clients need no update.
- A server that numbers its messages itself (`XSyncWriter`): updating does not change your numbering. Give a
  key message the next number too, not 1 (SHARED_DELTA.md, "Streams, versions and key messages").
- Code that adds entities with `resize(n)` to a shared-delta table while connections hold entries: call
  `grow(n)`. It is the one new function of this release, part of the experimental publisher. The fix needs it:
  `resize(n)` starts the table over, and no other call added entries and kept the holders.

Fixes:

- **A key message continues the versions of its connection.** It started them again at 1, and a delta does
  not say which stream it belongs to. When the key was lost, or an old delta arrived late, a later delta could
  be the next one of what the client still held, where the slots belong to other entities, and the client
  applied it. A reliable, ordered link (TCP) is not affected. The format is unchanged: receivers of every 2.x
  release take a key message of any version. Cost: a few instructions per key message, none per delta.
  `test_shared_delta_publisher`.
- **Shared-delta tables have `grow(n)`.** `examples/shared_delta.cpp` added units with `units.resize(n)`, which
  starts the table over: the connections that held units were forgotten, and a release build never sent them
  another change of those units. `grow(n)` keeps the entries there, and the example calls it. `resize(n)` is
  for a table that no connection holds anything of; a dirty table in a checks build now reports
  `invalid_state` otherwise. `test_shared_delta_publisher`, `test_shared_delta_publisher_errors`.
- **The receiver in SHARED_DELTA.md and in the example** called `apply_sync` outside `edit()`, where a default
  buffer cannot grow, so the first larger message failed. Both now call it inside `edit()` of the client's
  buffer and add units with `emplace_back()`. `test_shared_delta_sync`.
- **A damaged length in a sparse message** no longer makes a trusted receiver (`from_server`, `server_peer`
  with `admit`) ask for up to 2 GiB, as it could since 2.3.0. The gaps of a sparse wire take no bytes, so a
  damaged `used_bytes` passes the size check, and the receiver raised its maximum to it. It now does so only
  when the gaps are no larger than the free blocks the header counts, which holds for every sparse wire of a
  sender since 2.0.0, or when they begin as the zero-run form of a 2.0.0 sender does. Any other wire above the
  maximum is refused with `capacity_exceeded`, as before 2.3.0, by `reload()`, `load()` and `prepare()` with
  `commit()` alike. Other messages take no new instruction. `test_receiver`.
- **A buffer that cannot allocate the control block of its proxies** (64 bytes, from the system 4 KiB at a
  time) no longer loses a proxy write in silence. `ok()` is false and `error()` is `host_allocation_failed`
  until `clear_error()`, and the buffer refuses to send, as after any other failed write; an `edit()` in which
  an operation failed returned true then and returns false now. `transact()` returns the failure and records
  nothing. Cost: two instructions per `save_compact()` of a buffer without a control block, none elsewhere.
  `test_control_blocks`.
- **A vector grown by many small steps of `resize()`** (`v.resize(v.size() + 1)` in a loop) took a new block of
  exactly the new size and moved all its elements at every step. The free blocks left behind added up: 10,000
  records with a string failed with `capacity_exceeded` at the default maximum of 64 MiB. Two scalar vectors
  that grew in turn did the same, and so did a proxy's `append()` of a few records with strings at a time. A
  `resize(n)` to less than 1.125 times the capacity now takes the block `push_back` takes, 18 blocks for those
  10,000 records, and leaves the spare capacity `push_back` leaves. A larger one, such as the one `resize(n)`
  of an empty vector, still takes exactly `n` elements and no more bytes on the wire, and so does
  `reserve(n)`. In `edit()` and through proxies alike. Cost: a `resize()` past the capacity first looks at
  the size of the step; the benchmark that does this most, `formal.mutate`, takes 0.4% more instructions with
  GCC 16 and 0.6% with P2996 Clang. `test_resize_steps`.
- **Clearer error texts**, with the same codes. Bytes given to the wrong function say which one takes them (a
  delta given to `load` or `reload`, a whole message given to `apply_delta`, a shared delta given to either),
  and empty input says that it is empty. `out_of_storage` first names the common cause, a plain reference
  outside `edit()`. `create()` with an initial size above the maximum says so. `test_receive_arguments`,
  `test_error_message`, `test_wire_validation`.

## 2.3.0: one rule for references, transactions, whole ranges

Minor release after 2.2.0. One rule for references is left: plain references inside `edit()` and
`read()`, proxies outside, and a buffer grows by itself up to its limit in both places. `transact()`
(experimental) applies several changes or none of them. Containers and their proxies take whole ranges
and have the names known from the standard containers. It also fixes proxy writes that were dropped
without an error, and objects that grew to many times their content when they were edited for a long
time. Wire 3.0, Delta 2.0, shared delta 2.0 and every schema fingerprint are unchanged, and every 2.x
release reads what the others write. Some code no longer compiles; "When upgrading" lists it.

When upgrading, code that no longer compiles:

- **Strings, containers and records that hold one stay in their buffer.** `XString`, `XVector`, `XSet`
  and `XMap`, and so every record with one, have no copy or move constructor: `Unit u = w.units[0]`,
  `for (auto u : w.units)`, a parameter or return by value, `std::vector<Unit>`, `std::sort` and
  `std::swap` on such records. Outside its buffer the content has no storage, so this worked for strings of
  up to 10 bytes and empty containers and failed at run time for anything longer. Read through a
  reference inside `edit()` or `read()` (`const auto& u = w.units[0]`, `for (auto& u : w.units)`), copy into
  `std::string` or a struct of your own, or `push_back` the record into another buffer; use
  `XVector::sort`, `swap`, `reverse` and `rotate` for the algorithms and `emplace_back()` for a new record.
  GCC and Clang quote this in the error. Assignment, references and records of plain members are as before.
  USER_GUIDE section 3, "Strings and containers stay in their buffer", has a table.
- An argument that converts only to `std::string` (a `std::reference_wrapper<std::string>`, a
  `std::filesystem::path`) for `load`, `reload`, `apply_delta`, `apply_sync` or `view`: pass the string.
  `view({char*, size})`, which gave a view of a temporary string that was already gone: pass a
  `std::string_view`.
- An `XString` passed to a function with overloads for both `std::string_view` and `const std::string&`
  is ambiguous, because it now converts to `std::string` too: pass `s.view()`.
- The library headers no longer include `<chrono>`. A file that used it through them adds the include.

When upgrading, code that compiles and may need a look:

- **A default buffer with a limit of at most 256 KiB no longer has a fixed address.** It sits in the slot
  its content needs, as buffers with a larger limit do, and moves when a proxy operation, `grow()`, a
  reload or the end of an `edit()` needs more; `address_stable()` is false. It used to take a slot of the
  whole limit: 20,000 objects of about 1 KB under a 64 KiB limit went from 4,354 to 2,306 bytes of memory
  each. Code that keeps plain references outside `edit()` and `read()` creates the buffer with
  `with_storage(XStorage::Pinned)`. Automatic and Explicit buffers are as before. USER_GUIDE section 3.4.
- Plain references kept across a proxy operation can dangle on every kind of storage except `Pinned`,
  below the limit too: the library now lays the content out again before the storage grows (see Fixes).
- The default growth policy is the new `XGrowPolicy::InPlace`: operations on plain references grow the
  payload where they used to fail as soon as the current size was used up. `XGrowPolicy::Explicit` keeps
  the old rule for programs that ask for it. The enumerators have new values; nothing on the wire does.
- **A write through a proxy to the value of an absent `XOptional` records `out_of_range`**
  (`u.hp().value() = 5`, `*u.hp() = 5`, `u.stat()->hp() = 5`): `ok()` is false afterwards and the buffer does
  not send until `clear_error()`. It used to change bytes that nobody reads, so the value was lost. Write
  `u.hp() = 5`, or `u.stat().emplace().hp() = 5` for a record; test `u.hp().has_value()` first where only a
  present value is meant. Reads, and plain references inside `edit()`, are as before. USER_GUIDE section 2.4.
- `=` on a named proxy of a record or a container still makes it name another object, and is deprecated
  (the compiler warns): write `rebind(proxy)`, or `set(proxy)` to copy the data.
- Trusted receivers (`from_server`, and `server_peer` with `admit`) raise the limit of a destination that
  the sender's content outgrew, up to the format limit, instead of refusing it; so do
  `XReceiver::prepare()` and `commit()`. A damaged size in the header of a trusted message can therefore
  take up to 2 GiB of memory where it used to be refused with `capacity_exceeded`. The full check and
  `from_client` still refuse: use `reload<XCheck::full>` or `prepare<XCheck::full>` where the limit has to
  hold on a trusted link too.
- Drop `expected_growth` from small edits: a 100-byte message received, edited and sent takes 465
  instructions without it, 714 with it. It pays only when one scope outgrows the storage.

New:

- Growth inside a scope. An `edit()` or `build()` on a default buffer grows past its slot, up to the limit,
  without moving a byte while it runs; the end of the scope copies the content once into storage that
  holds it. It used to fail with `out_of_storage`. Saves, deltas and clones inside such a scope copy the
  content into one piece first, and `borrow_wire()` gives nothing there (`borrow_wire(scratch)` saves). A
  reload, key delta, `clone_into` or `reset()` in a scope whose storage does not hold the new content is
  refused with `borrowed` and changes nothing; it used to fail after the old content was gone.
  USER_GUIDE section 3.4.
- Proxy transactions (experimental): `buf.transact(f)` runs `f` on the root proxy. When `f` returns false,
  throws, or a proxy operation fails, the buffer is as before. An undo log saves each 64-byte block once
  before its first write, and the commit touches the written blocks, so a `touches` or `touched_only`
  delta compares only those. With no transaction open the check costs at most 0.8% of the instructions
  of `edit()` and proxies. USER_GUIDE section 3.7, `examples/transact.cpp`.
- `XHashMap<K, V>` (experimental, `xbuffer_hash_map.hpp`): a map for thousands of entries that come and go.
  An insert or erase costs the same at any size (10,000 records with a string: about 1,000 instructions,
  141,000 for `XMap`), and a delta carries only the changed entries. A full message is 7% larger for such
  records and 41% for 8-byte values, and entries are not in key order. It is a record of two vectors, so
  there is no new wire kind. USER_GUIDE section 3.8.
- Whole ranges and the standard names on containers: `= range`, `= {…}`, `XVector::insert(pos, first, last)`,
  `append_range`, `erase(first, last)`, `at`; on `XSet` and `XMap` also `insert({…})`, `count`,
  `lower_bound`, `erase(pos)`; `XMap::at`; `erase_if(container, pred)`. `XOptional` gains `value()`,
  `= std::nullopt`, `==` with a value or `std::nullopt`, and `value_or` for strings. `XString` converts to
  `std::string`, takes `+= char` and has every order (`std::greater<>`).
- `XVector` gains `sort(comp, projection)` (stable), `swap(i, j)`, `reverse()` and `rotate(n)`, and
  `xbuffer::swap(a, b)` trades two strings, containers or records of one buffer. They move the elements'
  bytes and allocate nothing in the buffer.
- Proxies. `u.items()[0] = u.items()[1]` copies the record with its strings and containers, also between
  buffers (2.2.0 did not compile it, earlier releases did nothing). Container proxies take ranges and
  braced lists, give copies (`copy()`), erase by predicate, iterate over `XSet` and `XMap`
  (`for (auto [key, value] : p.stats())`, keys read-only), and have `sort`, `swap`, `reverse`, `rotate`,
  `erase(first, last)` and `append_range`. Optional proxies have `->`, `*` and `= std::nullopt`; string
  proxies convert to `std::string` and print; scalar proxies have `x++`. USER_GUIDE section 3.5.
- A record may hold a `std::array` or C array of strings, containers or records with them
  (`std::array<XString, 4>`); it did not compile. `test_array_fields`.
- Several threads can read one buffer: `read(f)`, `plain_root()` and `has_root()` of a `const XBuffer<T>`
  write nothing in it. `XBUFFER_USE_CHECK=1` stops the program when the buffer changes during such a read.
  USER_GUIDE section 3.6.
- `error_message()` on `XBuffer<T>`: one sentence for the recorded failure, what cannot be done and what to
  do instead, with and without exceptions. A refused save repeats it. Nothing is added to the buffer, the
  wire or the success path. The message of a failed receive starts with the function that was called, and
  the texts thrown at the limit and by a string outside a buffer name the way out. USER_GUIDE section 6.
- A wire or delta may lie in any contiguous range of single bytes: `load`, `reload`, `apply_delta`,
  `apply_sync` and `view` take `std::vector<char>`, `std::vector<std::uint8_t>`, `std::string_view`,
  `{pointer, size}` and `{first, last}`. `test_receive_arguments`.
- `set_maximum_capacity(bytes)` (experimental) changes the limit of a buffer. USER_GUIDE section 3.4.
- Debuggers show XBuffer values: `contrib/debugger` has scripts for gdb and lldb and a natvis file for
  Visual Studio and WinDbg, installed as `share/XBuffer/debugger`. USER_GUIDE section 6.3.
- A container of a standard type (`XVector<std::string>`) names the type to use instead in its compile
  error (`XString`), in C++20 and C++23 builds.

Fixes (2.0.0 to 2.2.0 have these defects unless an entry says otherwise):

- Proxy writes that had nowhere to go were dropped without a trace. They now record an error:
  `out_of_range` for `find(missing_key) = v`, an index past the end, an alternative that an `XVariant` does
  not hold and the value of an absent `XOptional`; `no_root` for a default-constructed or moved-from buffer;
  `stale` for a proxy from before the content was replaced. `pop_back()`, `erase()` and `clear()` do the
  same. A proxy of an alternative checks on each access that it is still held; it used to write into the new
  alternative's bytes.
- Proxies touch what they write when the buffer keeps a touch log. A `touched_only` sender that wrote
  through proxies without `touch()` sent nothing. A touch log that fills joins nearby runs instead of
  comparing the whole object.
- An object of steady size that was edited for a long time grew to 4 to 25 times its content, because
  freed blocks are never joined, and under a modest limit its writes failed (27 KB of content under
  128 KiB: after 28,752 writes). When a proxy operation, a scope or a transaction needs longer storage and
  free blocks are at least half of the used bytes, the content is laid out again instead, as `relayout()`
  does. 200,000 edits of 64 records with lists of up to 200 ids: used bytes from 14.9 to 2.6 times the
  content on average. Never inside a scope or a transaction, nor for `XStorage::Pinned`, a replica that
  applies deltas, or a root without a schema name. For a buffer above 256 KiB that is a pause for one
  copy of its content, once per as many freed bytes; `relayout_advised()` stays useful to choose the
  moment. USER_GUIDE sections 3.4 and 4.4, `test_layout_before_growth`.
- Writes fill a buffer up to `maximum_capacity`. One growing string or vector stopped at half of the
  limit, several at two thirds. Containers still double, take a smaller block when the doubled one does
  not fit, and a proxy operation at the limit lays the content out once and tries again before it records
  `capacity_exceeded`. `bench/varlen/LIMIT.md`.
- Sends that failed with room to spare. `test_free_directory_room`.
  - Inside a `read()` or `edit()` scope a save failed with `capacity_exceeded` ("no room for the free
    directory") when a small free before the scope could not be recorded: the known limit of 2.2.0. It now
    takes the image from a copy that has the room.
  - A buffer at its limit whose only free blocks are smaller than 24 bytes could not be sent at all.
    `save_verified` and `save_compact` now write the compact wire. A delta still needs `relayout()` first,
    and the message says so.
  - A delta from a `touches` baseline could go out with an incomplete free state, and a full-check receiver
    refused it (`invalid_payload`), so the stream had to start over.
  - `save_compact` of a buffer more than about 8/9 full wrote a wire longer than `maximum_capacity`, and a
    receiver with the same limit refused it. Such a wire is now written without slack; every other wire
    keeps its bytes.
- `XMap` insertion with a key of a wider or differently signed number (`map[-1]` on
  `XMap<std::uint32_t, V>`, `map[0.1]` on `XMap<float, V>`) could store the converted key out of order or
  twice, and later lookups missed it. Lookups in containers with `float` keys find what `map[0.1]` stored.
- Destroyed small buffers kept far more memory than `XBUFFER_SLOT_RETAIN_BYTES` (64 MiB): it counted the
  bytes a buffer had written, not the pages it held. 100,000 default buffers left 410 MB, now 77 MB. A
  program that builds and destroys more buffers than the budget holds, again and again, now gets those
  pages from the system each time; a larger budget avoids that. `test_slot_storage`.
- Builds without exceptions: `try_clone()` and `try_clone_into()` ended the program when the system refused
  the storage; they return `out_of_storage`. After the first failure of an `edit()` scope, assigning a
  string or container from another one has no effect; it used to replace live contents with a source that
  the failure had left empty.
- With exceptions a `try_*` entry no longer throws `std::bad_alloc` when its error text cannot be allocated.
  A delta applied with the full check ended the program when one of two small allocations failed; the whole
  payload is checked instead.

Memory, code size and instructions:

- Storage for small buffers comes from ranges of addresses reserved in one piece (2 GiB on 64-bit hosts,
  128 MiB on iOS, 64 MiB on 32-bit hosts) instead of one mapping each: the same memory, fewer mappings, a
  larger virtual size. `XSlotStorageStats` gains `ranges` and `range_bytes`. A `relayout()` that leaves the
  content under a quarter of its slot moves it to a smaller one. DEPLOYMENT.md section 5.
- Threads that build and destroy buffers with proxies no longer share one lock: each thread keeps up to 64
  free control blocks (4 KiB). An allocation handler may use buffers itself; it could hang.
  `test_control_blocks`. On Windows, threads that create buffers at the same time no longer race for one
  address (`VirtualAlloc2`, where the system has it).
- Proxy writes, instructions with GCC 13 against 2.2.0: `push_back` and `pop_back` through `root.items()`
  taken anew 56 to 40, `emplace_back(text)` with room 477 to 293, `insert_or_assign` of a string key and
  value 1,886 to 794, one character appended to a short string 143 to 28. Growth through proxies no longer
  throws and catches inside the library. `XReceiver::load()` of a 100-byte message 1,191 to 722.
- The send, receive and relayout paths outside the per-message fast ones are compiled once instead of once
  per message type, and the schema hash and its text are computed once per type. Each further small
  message type (created, edited through proxies, sent and received) adds about 25 KB of code instead of
  34 KB (GCC 13 `-O2`). The part compiled once is larger: a program with one such type went from 111 to
  197 KB, and from about eleven types on the total is smaller than with 2.2.0.
- What transactions and the new growth rule cost on existing paths is recorded in
  [PERFORMANCE.md](docs/PERFORMANCE.md) section 7.

Documentation:

- USER_GUIDE is about 15% shorter and has a table "Choose by what you want to do" (section 1.1). Section
  numbers are as before. Receiving with `XReceiver` moved from section 8 to section 4; when buffers move,
  the free slots a process keeps and the limits on a trusted link moved to DEPLOYMENT section 5.1.
- Corrected: BUFFER_REUSE said that no byte of earlier content reaches the next message of a reused buffer.
  After `reset()` it can, in the default build of every 2.x release. A program that sends one `reset()`
  buffer to different clients turns on `XBUFFER_SCRUB_RESET=1` or sends with `save_compact`. DEPLOYMENT
  section 4.1 has one recommendation for programs that send to clients.

## 2.2.0: send and receive without the extra copy, fixed-size messages

Minor release after 2.1.1. A sender can send the buffer's own memory (`borrow_wire`), a receiver can
receive straight into the buffer it keeps (`XReceiver::prepare` / `commit`), and fixed-size messages
join the stable interface. It also fixes writes that lost a value without an error, and writes and
sends that reported no room while there was some. The API only gains names; Wire 3.0, Delta 2.0, shared
delta 2.0 and every schema fingerprint are unchanged, and every 2.x release reads what the others write.

New:

- Borrowed send: `XBuffer<T>::borrow_wire(scratch, options)`, `try_borrow_wire(scratch, options)` and
  `borrow_wire(options)` (`std::optional`) give an `XBorrowedWire`, a pointer and a length: the bytes
  `save_verified(options)` would write now, in the buffer's own memory, without the copy. When a save
  would write something else than the image (a compact wire, skipped free runs, an incomplete free
  state) the forms with a string save into it. While an `XBorrowedWire` exists the buffer must not
  change; USER_GUIDE 4.6 lists what is allowed. K3 now reads: by default the caller's own copy. Wires
  and existing entries do not change. `test_borrowed_send`, `examples/borrowed_send.cpp`.
- Receive in place: `XReceiver::prepare(dst, bytes)` gives `bytes` bytes of the destination's own
  storage to write a wire into (a socket read, a ring, an async read), and `commit(dst, bytes)` checks
  the bytes where they lie and makes them the content: `reload()` without its copy and without a packet
  buffer, with the same checks per link, error codes and result. Between the two calls the destination
  has no content; a receive that will not finish needs no clean-up. A wire with an extent table is
  copied once and reloaded. Instruction counts next to `reload()` are in the perf gate
  (`bench/receive/inplace_ir.cpp`, `inplace.*`). USER_GUIDE 4.7, `examples/inplace_receive.cpp`,
  `test_inplace_receive`, `fuzz_inplace_receive`.
- Fixed-size messages (`xbuffer_fixed_message.hpp`: records with no container, sent as their own bytes,
  one or a batch) are part of the library and of the stable interface (USER_GUIDE sections 4.5 and 8,
  K11). The header moves from `contrib/trading/` to the library's headers, so CMake, vcpkg and Conan
  install it and `#include <xbuffer_fixed_message.hpp>` is all a program needs; `xbuffer.hpp` still does
  not include it. Names and bytes are unchanged since 2.0.0, and `contrib/trading/xbuffer_fixed_message.hpp`
  forwards to it. `XIdIndex` and shared memory publication stay in `contrib/trading`.
- Debug check `XBUFFER_USE_CHECK` (default 0 in every build; turn it on in every unit of debug and test
  builds). It stops the program with `XErrc::borrowed` and a message in two cases. A second thread uses a
  buffer while another thread is inside an `edit()`, `read()` or `build()` scope, a proxy batch, an
  allocating proxy write, `save_delta_into`, `apply_delta_verified` or `touch()` on it. Or the rule of
  `borrow_wire` is broken: an operation changes a buffer with borrowed bytes, the content has changed
  when an `XBorrowedWire` ends, or a scope ends before a wire borrowed inside it. Same-thread nesting and
  hand-overs between operations pass; non-allocating proxy reads and writes on another thread are left to
  ThreadSanitizer. The switch is part of the configuration check (it adds a member to every buffer);
  with it off, the layout is the same and the checks compile to nothing. `test_thread_check`,
  `test_thread_check_on`, `config_check_thread_fail`.
- Platforms: FreeBSD and OpenBSD. The storage layer takes the POSIX paths there; a reclaimed tail is
  replaced by a fresh PROT_NONE mapping (their `MADV_DONTNEED` keeps page content) and free slot pages go
  back with `MADV_FREE`. FreeBSD 15 x86-64 runs the full C++20 CTest and the corpus in a virtual machine
  (column `freebsd-c++20`, `tools/freebsd_vm.py`); OpenBSD 7.8 x86-64 is compiled and linked, not run.
- Packaging: the vcpkg port in `packaging/vcpkg` has an optional feature `big-endian` (default off):
  it builds the package with `XBUFFER_PORTABLE=ON` and installs `contrib/portable/xbuffer_portable.hpp`
  as `xbuffer_portable.hpp`. Without it a big-endian triplet stops at the endianness check.

Fixes (2.0.0 to 2.1.1 have these defects unless an entry says otherwise):

- Writes that lost a value without an error. `test_write_arguments`.
  - `XOptional`: `opt = v`, `set(v)` and `emplace(v)` through a proxy cleared the old value first. When `v`
    was part of it (`tag = part of tag`) the result was an empty value with `ok()` true, and when there
    was no room the old value was gone. The value is now assigned first and marked present afterwards; a
    write that fails changes nothing. `XOptional::emplace(v)` in a build without exceptions marked the
    value present even when the assignment had failed.
  - Proxies: when a write had to move the buffer, an argument in the same buffer (a string, a key or a
    record for `emplace_back`, `push_back`, `insert`, `append`, `try_emplace`, `insert_or_assign`) was read at
    its old address. It is now read at the new one, and records may live in this buffer too.
  - `XMap` proxy: `map[key] = v` with a new key that is a view of one of the map's own keys wrote nothing,
    or to another entry.
  - `=` on a temporary proxy of a record, container, optional, variant or array
    (`u.items()[0] = u.items()[1]`) made the temporary name another object and copied nothing. It no longer
    compiles; only code that had no effect is refused. `=` between named proxies, scalars and strings is
    unchanged (USER_GUIDE section 3.5).
- Writes that failed with room to spare, on a received message or on any buffer that proxies grew to
  exactly what they needed (the default `create(bytes)`). Such a buffer has no spare byte, so an operation
  has only the room it asks for, and some asked for too little. `test_received_mutation`,
  `test_received_fuzz [steps] [first seed]`.
  - Through proxies, `XMap::try_emplace` / `operator[]` of a new key before the last one, `insert_or_assign`,
    `XSet::insert` and `XVector::insert` before the end could fail with `out_of_storage` far below the maximum
    when the container was full (at 4 or 8 entries, for example) and its elements are records with strings
    or containers. With growth policy Automatic it did not happen.
  - `XVector::insert(i, value)` through a proxy ended the program (`std::terminate`) when the element type
    has strings or containers and the value was not empty.
  - A value already in a full `XSet`, or an assignment to an existing key of an `XMap`, no longer asks
    for room, so it works at the maximum too.
  - The first `save_compact` (or `save_verified` with an explicit emission) after such a write could fail
    with `invalid_state` ("arena owner lookup failed") when it had to recompute the free blocks and
    a movable slot moved for it; sending again worked.
  - Without exceptions, 17 kinds of container writes inside `edit()` could abort the program when the
    storage was full, or keep half an element after a recorded failure: insertions before the end,
    `insert_or_assign` on an existing key, `assign`, `resize` and copies of elements with strings or
    containers. They now have no effect and record the failure, as documented. Reading an existing key
    with `operator[]` or `try_emplace` in a full map no longer fails.
- A buffer could become impossible to send after one small free. When no freed block was large enough
  for the free directory and the storage had no room past the used bytes, the free state became
  incomplete, and the next `save_verified` or `save_delta` failed with `capacity_exceeded` ("no room for the
  free directory"). The send now makes room for the directory first, as a proxy's growth would (in
  place, or a movable slot moves). Two cases still refuse: a buffer at its maximum, until a free block of
  24 bytes or more can hold the directory, and a save inside a `read()` scope, where a movable slot
  cannot move, at any size. The content is intact; save after the scope returns, or save a `clone()` made
  inside it (USER_GUIDE section 3.6). `test_free_directory_room`.
- `reset()` threw `XBadAlloc` ("arena allocation failed"; without exceptions: the fatal handler) on a
  buffer whose last reload, or key delta, had failed, unless its growth policy was Automatic or
  Relocating. It now makes room for the root in the storage it kept, for every growth policy. Reloading
  such a buffer always worked. `test_reset_after_failed_reload`.
- `clone_into` could write zeros past its destination's accessible pages and crash, on address-stable
  storage after `reset()` of a larger content, a reload of an image up to 4 KiB smaller, `shrink_to_fit()`
  and `reclaim_tail_pages()`. It now stops at the logical length; growth clears the rest. `test_clone`.
- 32-bit hosts, 2.1.0 and 2.1.1: `view_fixed_batch` computed the size of a batch in `size_t`, so a
  received count such as 0x10000001 of 16-byte records wrapped to the size of a short batch: a 24-byte
  message was accepted with 268,435,457 records, and reading them left the message. `place_fixed_batch`
  accepted such a count the same way. The size is now computed in 64 bits (`fixed_batch_bytes`). 64-bit
  hosts were not affected and run the same code. `test_fixed_message`.
- Two threads making the first proxy (`root()`, `ref<T>()`) of one buffer at the same time could each
  create a control block; one proxy then stayed valid after the buffer was destroyed and read and wrote
  released memory. The block is now published with a compare-and-swap, and both threads use the same one.
  This is still outside the one-thread-per-buffer rule (USER_GUIDE 3.6). The fast path reads the block
  pointer with acquire order: the same instruction on x86-64, `add` + `ldar` instead of `ldr` on AArch64.
- `demo/gameserver`: a `soak` run longer than 4 hours no longer fails when its bots resume sessions.
  `GS_SOAK_BOTS` sets the number of bots, `GS_SOAK_FAULTS` the kinds of faults.

Docs, tests and checks (no library change):

- USER_GUIDE: section 4 recommends `XBUFFER_SCRUB_PADDING`, `XBUFFER_SCRUB_POPPED` and `XBUFFER_SCRUB_ERASED`
  for programs that send to clients (the defaults do not change), section 3.6 says how several threads can
  read one state that no longer changes (a shared `XView`), and section 5 why `std::sort` and `std::swap` do
  not work on records with strings or containers and what to do instead.
  BUILD_AND_PLATFORMS "32-bit hosts" has a vcpkg custom triplet for i386 System V.
- A cross-version corpus ([tests/compat](tests/compat/README.md)): each release's whole wires, deltas,
  shared deltas, add-only family messages, handshake and, since 2.2.0, fixed-size messages are frozen in
  `tests/compat/corpus`. `test_compat_corpus` reads them all through every receive tier, and the `compat`
  step of `tools/local_validate.sh` builds each release and has it read what the others write. All of
  them read each other with the same content, so the 2.1.0 entry no longer asks to upgrade both ends of a
  delta or shared-delta link together.
- `.github/workflows/checks.yml` builds C++20 and runs the full CTest with GCC 13, Clang 18, MSVC and Apple
  clang on every pull request and every push to `main`.
- Receive code is fuzzed when it changes, ten minutes per target (`tools/fuzz_hosted.sh`, or
  `.github/workflows/nightly-fuzz.yml` started by hand). It replaces the round over every target before each
  release (RELEASING.md section 3.1).

## 2.1.1: packaging fixes, a single header and a page on choosing XBuffer

Patch release after 2.1.0. Installed packages no longer lower a consumer's C++ standard, schema names
build on Clang 18.1.0, GCC 14 builds `-Werror` clean, and the release adds a single-header build, a
"Try it online" example, a vcpkg port and a Conan recipe in `packaging/`, and docs/CHOOSING.md. The
API, Wire 3.0, Delta 2.0, shared delta 2.0 and every schema fingerprint are unchanged.

- CMake: the exported `XBuffer::xbuffer` target no longer adds `-std=c++20` to consumers. It came
  after the consumer's own flag, so a C++23 or C++26 program was built as C++20. Consumers now get
  only the `cxx_std_20` floor; the forced flag stays on the project's own top-level build.
- Clang 18.1.0 with libstdc++ 13.2 rejected `schema_name_digest_v` (moving a short `std::string` out
  of a constexpr function was not a constant expression before 18.1.3). The digest and the signature
  now build their strings locally and return a hash or a `std::array`; the values are unchanged.
- GCC 14: `xbuffer_shared_publisher.hpp` no longer warns "ignoring loop annotation" (an error under
  `-Werror`). GCC 14 ignores `#pragma GCC novector` before a do-while loop in a template and warns;
  the five such loops now take no annotation on GCC 14 (`XBUFFER_DETAIL_NOVECTOR_DO`), which leaves
  GCC 14's code as it was. Other compilers expand the same pragma as before (machine code identical
  with GCC 16 and P2996 Clang, Ir 1.0000). Found by the one-time all-architecture run (LoongArch64
  GCC 14.2); x86-64 GCC 14.4 now builds and passes the C++20 suite (329 tests) with no warnings.
- Single-header build: `single_include/xbuffer_single.hpp`, generated by `tools/amalgamate.py` from
  the library headers and regenerated in every release PR. `examples/try_online.cpp` builds against
  it (CTest `example_try_online`), and the README links it on Compiler Explorer at the release tag.
- Packaging, in the repository (not in the source archive): `packaging/vcpkg` (header-only port of
  the C++20 package, no third-party headers), `packaging/conan` (ConanCenter-layout header-library
  recipe with a test package) and `packaging/test_consumer`; `packaging/README.md` has the local
  checks and the submission steps.
- Docs: README lead in domain-neutral terms and [CHOOSING.md](docs/CHOOSING.md) (when XBuffer fits
  and how it compares with Boost.Interprocess, cista, Cap'n Proto, FlatBuffers and Protocol Buffers);
  platform notes from the all-architecture run in BUILD_AND_PLATFORMS.md and CLIENT_TARGETS.md.
- Tools: `tools/msvc-wine/fetch_msvc.py` run on an existing directory now merges the Windows SDK tree
  into it (an x86 SDK fetched later used to stay outside it, failing the x86 link).

## 2.1.0: a leaner library, 32-bit hosts, deltas that cost what was touched

First minor release after 2.0.0. The library drops the add-ons and low-level calls that 2.0.0 did not
promise (user guide section 8: the add-ons of section 9 are experimental, the low-level interface of
section 11 carries no promise), moves the trading add-ons to `contrib/trading`, accepts 32-bit
little-endian hosts with no switch and adds an opt-in big-endian extension; the library headers went
from 32,393 lines in 31 files to 31,020 in 27. The stable API, Wire 3.0, Delta 2.0, shared delta 2.0
and every schema fingerprint are unchanged, and the release gate read 2.0.0's whole wires with the same
outcomes. The release gate ran on `ebc954e` (main after #477): every validation step and client column
passed, the pre-release fuzz round found nothing, and the SLG scorecard has 19 main cells: 18 wins, 1
tie, 0 losses. The long form of each entry is in the Git history of this file.

- Removed (experimental, section 9 of the 2.0.0 user guide): the JSON dump (`xbuffer_dump.hpp`), the
  stored-data converter and the schema freeze tool (`xbuffer_evolution.hpp`,
  `xbuffer_schema_freeze.hpp`; [SCHEMA_EVOLUTION.md](docs/SCHEMA_EVOLUTION.md) sections 6 and 7 say
  what to do instead) and the sender option `XWireEmission::zero_runs` (receivers still accept
  zero-run wires).
- Removed (low-level interface, section 11): `XUntypedBuffer::load_unverified`, the untyped
  `XUntypedBuffer::load(bytes)`, `unsafe_root<T>()`, `unsafe_has_root<T>()` and the direct receive
  (`begin_verified_reload<T>`, `try_begin_verified_reload<T>`, `VerifiedReloadToken`); receive into a
  reused buffer with `XReceiver::reload`. The undocumented build switch
  `XBUFFER_RELOCATING_RESERVE_BYTES` goes: a relocating buffer's first reservation is at most 1 MiB.
- Moved: fixed-size messages (`xbuffer_fixed_message.hpp`, experimental) to `contrib/trading/`. Include
  it by path; it is not installed and carries no stability promise. An empty batch's span now points
  right after the header instead of being null, and the entries refuse a big-endian host at compile
  time (the message is a record's host-order bytes).
- 32-bit little-endian hosts, with no switch: zero-copy, delta sync and shared deltas included. Four
  places that assumed a 64-bit `size_t` are fixed, 32-bit targets default to a 16 MiB maximum and 4 MiB
  relocation steps, and a 32-bit MSVC build no longer warns in the library headers. i386 System V
  (Linux x86-32, Android x86) builds with `-malign-double -msse2 -mfpmath=sse`, and the alignment
  check's message says so ([BUILD_AND_PLATFORMS.md](docs/BUILD_AND_PLATFORMS.md#32-bit-hosts)).
- Big-endian hosts, an opt-in extension (`XBUFFER_PORTABLE=1`; [contrib/portable](contrib/portable/README.md)):
  images stay in host order and convert at the boundary, so the wire, image deltas, key deltas and
  shared delta messages stay little-endian and a big-endian host interoperates with every other. The
  cost stays on that host: no zero-copy, about 5x a little-endian host's trusted receive or send of a
  1 MiB game state (Apple M4), and a copy and conversion of the whole image per image delta
  ([DEPLOYMENT.md section 3.1](docs/DEPLOYMENT.md#31-a-big-endian-host-in-the-deployment)). A
  big-endian build without the switch does not compile, and a host-order image sent by mistake is
  refused by the receiver's magic check. A 64-bit little-endian build is unchanged (same code).
- Added (experimental): `XBuffer<T>::prefault()` makes the buffer's current storage resident and
  writable before a latency-critical period; `XBuffer<T>::stop_delta_tracking()` drops the touch log
  of a buffer that will send no more `touched_only` deltas; `save_compact_into(std::span<char>, ...)`
  and `save_compact_at(out, offset, ...)` write a compact wire into caller storage (with `try_`
  forms).
- Viewport publisher (experimental): `XSyncConn<>` serves root-only and fixed-table subscriptions;
  a dirty table's `changes(m, index, slot)` takes no source (the form with a source is deprecated); a
  publication that throws can be retried or given up with `abandon_publication(pub)`, and
  `XSyncPublisher::interrupted()` tells the two cases apart; `published_changes(pub)` lists this
  tick's changed held entities; the slot-aware `release(pub, cold, i, slot)` keeps the delivery checks
  exact; changes and messages before the first `begin_tick` are refused.
- `contrib/trading` (not part of the library, no stability promise): `XIdIndex`, an index from ids to
  pool positions kept in the buffer, with the lookup handle `XIdIndex::Finder`; shared memory
  publication (`XShmPublisher`, `XShmReader`). With the trading guide
  [TRADING.md](docs/TRADING.md), `examples/trading`, `demo/trading` and the trading benches in
  `bench/hft` and `bench/shm`.
- Performance: a `touched_only` delta costs what the touches since its baseline cost, not the
  buffer's size (levels above the touch log's 64-byte stamps): a trading replica's 1 ms delta went
  from 15-20 us to under 1 us on Apple M4, same bytes; a stamped touch costs 4-6% more instructions.
  ARM64 compares 64-byte blocks with NEON in the delta encoder. Shared-delta receivers keep a short
  message's operations on the stack and dispatch once per run of operations; `XBasicSyncSlots::clear()`
  no longer rebuilds the free list. C++20 builds copy a dense image straight into the output string.
- Fixed: Linux hosts with transparent huge pages set to `always` (the default of Debian and RHEL
  kernels, among others): slot chunks of every class and the owner table take base pages
  (`MADV_NOHUGEPAGE`), so a buffer that touches a page or two of a chunk no longer makes a whole huge
  page resident. Under 4 KiB pages a default small buffer went from 7.4 KiB of RSS to 4.2 KiB and the
  first buffer of a process from 2 MiB to 128 KiB; under 16 KiB pages (AArch64) the owner table's first
  entry made 32 MiB resident per process (2,000 small buffers: 16.8 MB instead of 50.6 MB). VM storage
  keeps huge pages; hosts set to `madvise`, where the gates and benchmarks run, are unchanged.
- Fixed: `save_delta_into(std::span<char>, ...)` and its `try_` form on a buffer with a recorded
  failure copied out a queued delta instead of refusing. `try_save_verified`,
  `try_save_verified_into` and `try_save_delta_into` return `capacity_exceeded`, instead of calling
  the fatal handler in no-exception builds, when a recomputed free state has no room for its
  directory. Hardened builds (pin quarantine): replacing a buffer's content inside its own `edit()`
  scope no longer frees the scope's held blocks into the new content, a freed block that could not be
  listed is recovered by the next image, and `save_compact` inside a scope no longer makes the
  scope's freed blocks reusable before the scope closes.
- Docs: the user guide says when a buffer on a movable slot moves (also at a proxy operation or an
  `edit()` entry that needs room, not only at `grow()`, reload and receive), so a `plain_root()`
  reference kept across container operations can dangle; `relocating()` starts with a reservation
  sized from its first content (64 KiB to 1 MiB). Library comments condensed.
- Tools, tests and demos (no library change): the source archive ships the native client workflow
  (`tools/native_targets.sh`, toolchain files, MSVC Wine launchers, the ADB runner, the iOS test
  host); validation columns for Windows x86 (MSVC), Android armeabi-v7a, MinGW i686, Linux armhf and
  IBM Z s390x; fuzz targets `portable_reverse` and `delta_wire_path`; `tools/fuzz_prerelease.sh`
  keeps every attempt; `tools/perf_gate` stops when a benchmark source is missing;
  `demo/gameserver` runs its own Redis on loopback and no longer flushes one it finds; unused tools
  and the device mesh demo are archived ([ARCHIVED_EVIDENCE.md](docs/ARCHIVED_EVIDENCE.md)).

## 2.0.0: first stable release

First public stable release of XBuffer V2, under the name XBuffer (the library was XOffsetDatastructure
until 2.0.0-preview.8). Coming from a preview: whoever receives data from untrusted senders with the full
check upgrades from every preview before 2.0.0-preview.9, which added the check of a received free
directory's size (the first entry of 2.0.0-preview.9 below); and a client whose shared-delta target has
only fixed tables needs 2.0.0 to compile with Clang or MSVC in `NDEBUG` builds (the entry below). From
this release versions follow Semantic Versioning with the wire format in the contract: incompatible wire,
delta or public API changes come only in a new major version, and every 2.x release reads the wires and
deltas of every other 2.x release (`docs/RELEASING.md` section 1.1); the install packages accept
`find_package(XBuffer 2.0 ...)`. Wire 3.0, Delta 2.0 and shared delta 2.0 are unchanged since
2.0.0-preview.1, so 2.0.0 exchanges data with every preview on the same schemas (schemas that use
`XOptional` or `XVariant` need 2.0.0-preview.7 or later). Source code written against a preview needs the
renames and the migration list of 2.0.0-preview.9 below. The full release gate and the K4 pre-release
fuzz round ran on the release candidate `cd1703e` (main after #422; the SLG scorecard there: 19 main
cells, 18 wins, 1 tie, 0 losses); the release pull request carries the reports.

- Fixed: a shared-delta target whose tables are all fixed (no `enter<K>` or `leave<K>`, which only
  keyed tables need) did not compile with Clang or MSVC in `NDEBUG` builds when
  `XReceiver::apply_sync` used the default check, `XCheck::admit` ("no member named 'enter'",
  error C2039 in `xbuffer_shared_delta.hpp`). GCC compiled it, and so did debug builds, where the
  full check replaces admit. A compile error only: the wire and the behaviour are unchanged.

## 2.0.0-preview.9: renamed to XBuffer, one public buffer class, received free directories checked

Ninth preview of 2.0.0 and the first under the name XBuffer: the repository is now
https://github.com/ximicpp/XBuffer (the old URL redirects to it) and the release archive is
`xbuffer-2.0.0-preview.9.tar.gz`. The API, the wire format and the delta format may still change until
the final 2.0.0. Source code written against an earlier preview needs the renames and the migration
below. Wire 3.0, Delta 2.0, shared delta 2.0 and every schema fingerprint are unchanged, so
2.0.0-preview.9 exchanges data with the earlier previews; use the same schemas on both ends. Upgrade
wherever data from untrusted senders is received with the full check (the first entry). Published
without the full release gate and the fuzz run, as for every preview; GCC 16 and P2996 ran again on the
release commit.

- Fixed: the full check refuses a free directory of fewer than two entries (`invalid_payload`,
  "invalid free blocks"): `XBuffer<T>::load`, `XReceiver` `load`, `reload` and `apply_delta` with
  `XCheck::full` (the default on `XLink::from_client`), and the low-level `load_verified`,
  `reload_verified` and `apply_delta_verified`. A refused delta leaves the replica and the cursor as
  they were. The library never writes such a directory, so no wire it writes is affected, and the wire
  format is unchanged. Every earlier 2.0.0 preview accepted such a wire from an untrusted sender, and
  editing the buffer after that was not memory safe. Upgrade wherever data from untrusted senders is
  received with the full check. `XCheck::admit` (trusted links) still takes the free directory as the
  sender's promise, as documented.
- Fixed: with Android NDK r30, `save_compact` of a root whose compact size equals its `sizeof` warned
  `'memset' will set 0 bytes` (failing `-Werror` builds); the dead branch is now `if constexpr`.
- Renamed to XBuffer. The library was XOffsetDatastructure; from 2.0.0 every name follows the new
  one (`tools/rename/rename_to_xbuffer.py` did the rename, `tools/rename/README.md`):

  | Before | From 2.0.0 |
  | --- | --- |
  | namespace `XOffsetDatastructure` | `xbuffer` |
  | CMake package `XOffsetDatastructure` (`find_package`, `lib/cmake/...`, `share/...`) | `XBuffer` |
  | targets `XOffset::xoffset`, `XOffset::storage` | `XBuffer::xbuffer`, `XBuffer::storage` |
  | umbrella header `xoffsetdatastructure.hpp`, FetchContent name | `xbuffer.hpp`, `xbuffer` |
  | headers `xoffset_*.hpp` | `xbuffer_*.hpp` |
  | macros, CMake options and environment variables `XOFFSET_*` | `XBUFFER_*` (same suffix) |
  | version file `XOFFSET_VERSION`, archive `xoffsetdatastructure-<version>.tar.gz` | `XBUFFER_VERSION`, `xbuffer-<version>.tar.gz` |
  | class `TypedXBuffer<T>` | `XBuffer<T>` |
  | class `XBuffer` (untyped) | `XUntypedBuffer` |

  There is no compatibility layer (no namespace alias, forwarding headers or old macro names). A
  build that still defines a documented switch under its old name (`-DXOFFSET_CHECK_UPLINK=0`,
  `-DXOFFSET_NO_EXCEPTIONS=1`, ...) stops with an `#error` instead of silently getting the default,
  and a configure that sets a CMake option or cache setting under its old name
  (`-DXOFFSET_HARDENED=ON`, `XOFFSET_CXX_STANDARD`, ...) stops with a message naming the new one.
  Frozen headers written by the freeze tool (`xbuffer_schema_freeze.hpp`) spell the namespace, so
  regenerate checked-in ones. Kept as they were: the handshake schema names `"xoffset.hello"` and
  `"xoffset.hello.ack"`, the wire magic, and every byte of the wire. Wire 3.0, Delta 2.0, shared
  delta 2.0 and every schema fingerprint are unchanged, so 2.0.0 exchanges data with every preview
  on the same schemas. Released entries below keep the names of their release.
- `XBuffer<T>` is the one public buffer class. It now holds the untyped class privately instead of
  deriving from it publicly, so the members below are all a typed buffer offers; everything else of
  the untyped class is the low-level interface, reached through `raw()`, with no compatibility promise
  (USER_GUIDE sections 8 and 11). Migration:

  | Before | From 2.0.0 |
  | --- | --- |
  | `XBuffer<T>::load_verified(wire, cap)`, `try_load_verified` | `XBuffer<T>::load(wire, cap)`, `try_load` (the same full check) |
  | `XBuffer<T>::load_unverified`, `reload_verified`, `try_reload_verified` | `XReceiver<L>::reload(buf, wire)` (the link's tier; `reload<XCheck::full>` on any link); unverified loads only through `raw()` |
  | `XBuffer<T>::apply_delta_verified`, `try_apply_delta_verified` | `XReceiver<L>::apply_delta(buf, delta, cursor)` (`apply_delta<XCheck::full>` on any link) |
  | `XBuffer<T>::matches_schema()` and every untyped member used on a typed buffer (`root<T>()`, `make<T>()`, `epoch()`, `storage_kind()`, `get_buffer()`, `copy_bytes()`, `allocator<T>()`, the free-table and statistics members, ...) | `buf.raw().<member>` (low-level) |
  | `XUntypedBuffer::maximum_capacity(bytes)`, `XUntypedBuffer::relocating(max)`, `XUntypedBuffer::MaximumCapacity` | `maximum_capacity(bytes)`, `relocating(max)`, `MaximumCapacity` at namespace scope |
  | `XBuffer<T> buf(size)`, `XBuffer<T> buf(size, cap)` (constructors inherited from the untyped class: a buffer with no root) | `XBuffer<T>::create(size, cap)` (a buffer with a default-constructed root); `XBuffer<T>()` stays the empty buffer a reload fills |
  | `XUntypedBuffer::trim_slot_storage()`, `slot_storage_stats()` | the same names at namespace scope (storage tuning, an add-on) |
  | an `XBuffer<T>` passed where `XUntypedBuffer&` is expected | `buf.raw()`; the constructor from `XUntypedBuffer&&` is now `explicit` |
  | `XReceiver<L>::load<T>(wire)` returning `XResult<XUntypedBuffer>`, `load_typed<T>` | `load<T>(wire)` returns `XResult<XBuffer<T>>`; the untyped result is `load_untyped<T>` |
  | `XHandle<T>`, `handle<T>()`, `make_handle<T>()`, `unsafe_handle<T>()` | removed: use the proxy `root()` (it follows the content and survives moves of the buffer) or a pin scope (`edit` / `read`) |
  | `XCompactor`, `xbuffer_compactor.hpp` | removed from the library (it stays in `tests/support/` as the tests' oracle): use `save_compact` (`XCompactOptions{.slack_div = 0}` for the smallest wire) and load the result, or `relayout()` in place |

  `tests/test_public_surface.cpp` pins the list. The instructions on the measured paths are unchanged,
  and so are the wire and every fingerprint.
- Stable scope from 2.0.0 (USER_GUIDE section 8): the guarantees K0 to K9, plus K10, versions of one
  add-only family interoperate without conversion and a peer of another generation is refused at
  connect time (`XSpare`, `XBUFFER_SCHEMA_FAMILY`, `make_schema_hello`, `accept_schema_hello`,
  `read_schema_ack`; tests in STABILITY_TESTS). The stable interface is `XBuffer<T>` with the listed
  members, the containers, `XOptional`, `XVariant`, the proxies, `XReceiver`, `XView`, the deltas and
  the handshake. Add-ons are experimental (USER_GUIDE section 9): the viewport publisher, stored data of
  older generations and the freeze tool, fixed-size messages (now in `docs/FIXED_MESSAGE.md`), JSON
  diagnostics, storage tuning, `XWireEmission::zero_runs` and the composing `save_compact_into`. The
  low-level interface (section 11) carries no promise. The documents use the public form throughout.
- Changed behavior: `XReceiver::reload` and a key delta in `XReceiver::apply_delta` into a buffer
  without storage (default constructed or moved from) give it storage as the receiver's `load` would,
  from the receiver's `MaximumCapacity` (limit, growth policy, pool, storage kind). Before, such a
  buffer got the default limit (64 MiB) whatever the receiver's was, so a wire or key delta above the
  receiver's limit was accepted there; it is now refused with `capacity_exceeded`, and the buffer
  stays as it was (without storage, with its own growth policy). A buffer that has storage keeps its own limit, as before, and the low-level
  `reload_verified<T>` and `apply_delta_verified<T>` are unchanged.
- Fixed: `edit(f, expected_growth)` makes room for `expected_growth` bytes on every kind of storage.
  On an Explicit buffer that does not move (a pinned slot, which every Explicit limit up to
  256 KiB - 64 B gets, and `XStorage::Pinned`) the argument was ignored, and such a buffer does not
  grow inside the scope, so a batch stopped midway with `out_of_storage`, also when the documents'
  `expected_growth` was passed. Such a buffer now grows in place up to its limit before the scope
  opens; room past the limit is not made, and the operation inside fails as before. `build(f,
  expected_growth)` gets the same room. Automatic and relocating buffers give the same results.
- iOS: `cmake/toolchains/ios-simulator.cmake` and `ios-device.cmake` default to deployment target
  15.0 (was 14.0), and the documented iOS minimum is iOS 15. The libc++ of the iOS SDK of Xcode 27.2
  raises `#warning "The selected platform is no longer supported by libc++"` in every translation unit
  below iOS 15.0, so the warnings-as-errors tests failed to build at 14.0 and the iOS simulator column
  had not built since 2026-11-29. The library code is unchanged; a project may still pass its own
  `CMAKE_OSX_DEPLOYMENT_TARGET`.
- macOS: embedding the library (`FetchContent`, `add_subdirectory`) no longer sets the embedding
  project's deployment target. A macOS project that embedded an earlier preview without setting
  `CMAKE_OSX_DEPLOYMENT_TARGET` was built for macOS 12.0 as a whole (every target, also ones that do
  not link the library, so for example `std::to_chars` for `double` was unavailable). It now keeps its
  own target, and `XBUFFER_USE_PMR` follows that target (1 from macOS 14). The library's own top-level
  C++20 / C++23 build still defaults to macOS 12.0. `tests/package_consumer` fails when the embedded
  library changes `CMAKE_OSX_DEPLOYMENT_TARGET`.

## 2.0.0-preview.8: game server demo iteration, clang-cl builds again with warnings as errors

Eighth preview of 2.0.0: the API, the wire format and the delta format may still change until the
final 2.0.0. Wire 3.0 and Delta 2.0 are unchanged from 2.0.0-preview.7 and the library changes only in
one attribute for clang-cl, so 2.0.0-preview.8 interoperates with the earlier previews; use the same
schemas on both ends. Most of this preview is the game server demo (`demo/gameserver`, not part of the
library or the install packages). Published without the full release gate and the fuzz run, as for
every preview; GCC 16 and P2996 ran again on the release commit.

- clang-cl: the public headers warned `-Wunknown-attributes` on `[[no_unique_address]]`
  (`FlatRecordWriter`, `xoffset_verified_paths.hpp`), so with 2.0.0-preview.7 a clang-cl build with
  warnings as errors failed, the clang-cl build of `test_public_headers_warnings` included. Every
  compiler on the MSVC ABI (cl, clang-cl, clang with `--target=*-windows-msvc`) now takes
  `[[msvc::no_unique_address]]`, so clang-cl also lays out that internal member as cl does. No change
  to the wire format (#400).
- `demo/gameserver`: the `soak` scenario moves 100 players from each node to the other and back
  before its RSS reference point (minute 5). The library keeps a process's slot chunks and free slots
  for reuse, so a node's first intake of migrated players is a step up to its working set; the first
  30-minute run measured that step as growth (node 1 +11.0%). With the same faults now: node 0 -7.6%,
  node 1 +1.3%, the gateway +2.0%, all within the 5% bound. New logic-node metrics from
  `XBuffer::slot_storage_stats()`: `gs_slot_chunks`, `gs_slot_carved_bytes`, `gs_slot_free_slots`,
  `gs_slot_free_dirty_bytes`; the soak records the bytes handed out as slots and the dirty bytes of free
  slots per node beside RSS. `docs/USER_GUIDE.md` section 3.4 says that the pages of free slots are kept
  up to `XOFFSET_SLOT_RETAIN_BYTES` (64 MiB by default) and discarded above it. No library change.
- `demo/gameserver`: the command hot path. Each shard thread of a logic node runs its own event loop,
  and every gateway opens one link per shard of each node (`l_hello` names the shard, `l_ack` carries
  the shard count and the incarnation; a node is linked while all its shard links are verified with one
  incarnation). The IO thread checks a gateway link's hello and hands the socket to that shard. A
  command is read with `XReceiver::view` where it landed in the receive buffer, the rules change the
  player in place and `touch` / `touch_set` what they change, and each delta is written by
  `try_save_delta_into` straight into the link's send buffer (`touched_only`), only for the entities the
  command changed; each link is written once per loop wakeup. No frame changes threads on the command
  path, and once the buffers have grown nothing is allocated; a delta is never copied. A shard reads at
  most 256 KiB per link per wakeup; `busy` now comes from the gateway's 4 MiB per shard link, and
  `--max-queue` with the IO thread's `busy` is gone. New `gs_logic --baseline copy|touches`
  (`XDeltaRecord`) and `--delta-digest on|off` (on in Debug and sanitizer builds: a change the rules did
  not touch fails at the client, which counts it, asks for key deltas, and `gs_bot` fails the run). New
  metrics `gs_node_shard_pending_out_bytes` and `gs_node_shard_gateways`;
  `gs_node_shard_max_stall_seconds` is the longest loop wakeup; `gs_node_busy_total` is gone. New
  scenarios run by name only: `perf` (a fixed 20,000 commands a second, with `tools/perf_ab.sh` for
  same-machine A/B runs) and `soak` (30 minutes of random node and Redis restarts, migrations and
  resumes; RSS growth under 5%). Same-machine A/B against the previous step: logic-node CPU per command
  0.56x (12.9 to 7.2 us), p50 and p99 equal. `touched_only` keeps a touch log (256 bytes) per player and
  city buffer: with 40,000 players on one node, RSS per player is 11.1 KiB with `--baseline copy` (10.2
  KiB before) and 10.4 KiB with `touches`; with the `slg` profile 22.9 KiB and 16.7 KiB. The README is
  rewritten around the four guarantees. No library change.
- `demo/gameserver`: a client core and a Windows client. `include/gs/client_core.hpp` holds the
  protocol side of a game client with no socket and no exception (handshake, ticket login, resume with
  the token, the player and city replicas, the commands in flight under the sequence rules, one outcome
  per command); it uses only `try_*` entries, `XStatus` / `XResult` and `edit()`. `ClientCore<PlayerT>`
  takes `game::Player` or the previous release's `game_v1::Player`. `gs_bot` is built on it, and
  `--v1-share F` makes that share of the bots previous-release clients (0.3 in every fault scenario);
  `gs_bot --check-replica DIR` compares a client's replicas with the saves. New `gs_client`, a console
  client over POSIX sockets or Winsock (login, commands, a dropped connection and a resume, logout,
  `--replica-out`), and `gs_client_noexc`, the same without exceptions; on Windows CMake builds only
  `gs_client_noexc` and the client core's unit tests (`gameserver_client`, `gameserver_client_noexc`:
  an in-memory gateway). `demo/gameserver/tools/windows_client.sh` builds them with MSVC C++20
  `/EHs-c-` under wine and runs the new required fault scenario `windows-client` with that `.exe`
  against the Linux servers. `rolling-upgrade` also checks that the current-release bots see
  `vip_level` and that every previous-release bot's save equals its replica. The byte helpers moved
  to `include/gs/wire.hpp`. No library change.
- `demo/gameserver`: migration handoff, drain and rolling upgrades. A migration is a two-step handoff:
  the source keeps the player (its commands get `retry_later`) and sends `n_migrate` with a migration
  id; the target moves the owner record (`transfer`), takes the player over and answers the new
  `n_migrate_ack`, and both ends send `l_moved` (now with the node it came from). The source drops the
  player only at an ok and serves it again at a fail; with no answer within 2 s or a dropped link it
  moves the owner record to a new token of its own, so Redis decides and a late transfer of the target
  fails. The `moved_` table and the forwarding of `n_joined` are gone (sequence rule 5). Logic nodes
  take `POST /migrate?to=N&player=ID|count=N`, `POST /drain` (every player to the other nodes, logins
  redirected), `POST /rebalance` (players back to their live home node) and `POST /reload-config` (the
  `--config-file` table, written by `gs_logic --write-config`, taken by one shard at a time). New
  target `gs_logic_v1`: the same source built with the previous release's `game_v1::Player`; release
  2's `collect` raises `vip_level`. A join with an alliance whose node is down gets `retry_later` at
  once. `gs_bot` reports connections the servers closed, saves with `vip_level` set and the farm
  upgrade price per segment. New required fault scenarios `migrate-under-load`, `migrate-kill`
  (target or source killed with 200 migrations in flight), `drain`, `rolling-upgrade` and
  `config-reload`; `start_redis` refuses a port where a Redis already answers. The `gameserver` step
  of `tools/local_validate.sh` also builds `gs_logic_v1`. No library change.
- `demo/gameserver`: storage and ownership. Redis holds one owner record per entity
  (`gs:owner:<kind>:<id>`, a token `<node>:<incarnation>:<claim>`; every logic node takes a new
  incarnation from `gs:incarnation` at start), and every access is a Lua script that checks it in the
  same step: `claim` (a load and a claim in one round trip; a player another live node owns gets
  `redirect`), `save` and `save_release` (a player and its city together, only for the owner and only
  newer than the version Redis holds), `transfer` (migration). A node whose save finds another owner
  gives the entity up; a node that is no longer its node's current incarnation stops serving and exits
  with 3. The write-behind thread keeps the newest save per entity while Redis is away (backlog metrics,
  backoff, 1 s timeouts, `EVALSHA` with the scripts loaded on every connect); after 5 x `--flush-ms` the
  node refuses new logins with `storage_unavailable` and `/healthz` answers 503. At shutdown what Redis
  did not confirm within `--shutdown-timeout-ms` goes to `--spill-file` (exit status 4) and is written
  at the next start. Loads run on two loader threads, so no shard thread waits for Redis. The gateway no
  longer connects to Redis (`gs:route` is gone; logins go to the home node, which redirects). `n_migrate`
  carries the source's owner token and both wires start 8-byte aligned; `n_joined` can say the alliance
  is not loaded (`retry_later`). The scripts run Redis with AOF. New fault scenarios `redis-down`,
  `redis-down-shutdown` and `fencing`; `redis-restart`, `redis-down`, `redis-down-shutdown`, `fencing`
  and `login-storm` are now required. The README states the demo's four guarantees and the scenario
  that checks each. `slow-client` compares the p99 while the slow clients send with the median p99 of
  the 4-second windows without them, instead of the one window before (that window alone swung by 2x
  without any slow client); `overload` compares the medians of the 3-second windows after and before
  the surge the same way. A shard saves a round in slices of up to 2 ms between its jobs.
  `login-storm` reads the longest shard stall 3 s after the last login, before the bots close their
  40,000 sockets. No library change.
- `demo/gameserver`: failure handling and capacity. When a gateway loses its link to a logic node it
  suspends the node's sessions (commands get `retry_later`), reconnects without blocking and with
  backoff (100 ms to 2 s, 3 s for the handshake), and once the link is verified logs every session in
  again at `--login-rate` (shared with client logins); the client gets `g_login_ok` on its live
  connection, with `rolled_back` when the node had to load the player again. Logic nodes detach the
  players of a lost gateway and unload them after `--detach-grace-ms` (30 s), send `l_kick` to the old
  gateway when a player logs in through another one, refuse logins over `--max-players` (`full`), answer
  `busy` from the IO thread when a shard mailbox is over `--max-queue`, use the `try_*` entry points on
  the shard threads and survive a job that throws. Alliance joins are idempotent and answered when the
  alliance's node answers (`--join-timeout-ms`). Output limits: 256 KiB per client (over a fixed 64 KiB
  kernel send buffer; then the connection is closed and the session kept), 4 MiB per node link (`busy`),
  64 MiB (closed). `--max-connections` on the gateway. Player and city buffer limits are 128 KiB and
  64 KiB less the slot header, so they stay in pinned slots: 40,000 players on one node use about 2,000
  memory mappings (the node aborted at about 28,500 before). New fault scenarios `multi-gateway`,
  `slow-client` and `overload`; `node-kill`, `gateway-kill`, `multi-gateway`, `slow-client`, `overload`
  and `capacity` are now required. `gs_bot` can keep several commands in flight (`--window`) and gains
  `--schedule`, `--switch`, `--slow` and `--expect-login-fail`. No library change.
- `demo/gameserver`: protocol 2. Every command carries a sequence number and gets exactly one answer:
  the ack flag on its last delta, or `g_result` with a code (`accepted`, `malformed`, `refused`,
  `rate_limited`, `busy`, `retry_later`, `duplicate`). Logic nodes keep `last_seq` per player, move it
  with a migration, never run a seq twice, run only commands from the gateway the player is bound to,
  and no longer forward commands to each other (`l_unknown` makes the gateway log the session in again
  where the player is). `g_login_ok` waits for the node's `l_login_ok` and carries `last_seq`; key deltas
  carry it too, with a `rolled_back` flag when the node had to load the player again. Logins need an
  HMAC-SHA-256 ticket (`gs/sha256.hpp`, tested against RFC 6234 and RFC 4231; `gs_gateway
  --auth-secret-file`, constant-time check, expiry); `c_hello` carries the protocol version; `c_resync`
  asks for key deltas without a reconnect; session tokens come from `getrandom`. Server links use an
  8-byte frame header and pad bodies to 8 bytes, so the XOffset bytes inside arrive 8-byte aligned.
  `c_gm_migrate` is gone: migrations are `POST /migrate` on the gateway's admin port. `gs_bot` keeps the
  protocol state apart from the sockets, measures latency from the first send to the answer, resends
  per the sequence rules, fails a run with an unanswered command or a refused one (unless the player
  was loaded again while it was in flight), and adds hostile checks
  (another protocol version, forged, expired and borrowed tickets, a replayed seq, a burst over the rate
  limit). No library change.
- `demo/gameserver`: measuring before fixing. `gs_logic` and `gs_gateway` take `--admin-port` (127.0.0.1
  only): `GET /metrics` in the Prometheus text format (sessions, commands, deltas, links, save backlog and
  failures, mailbox depth, the longest loop and shard stalls, CPU, memory and mappings) and `GET /healthz`.
  `tools/run_faults.sh` runs fault scenarios (`baseline`, `node-kill`, `gateway-kill`, `redis-restart`,
  `capacity`, `login-storm`) against the real processes and checks them through the bots and the metrics;
  the ones in `tools/faults_required.txt` must pass (only `baseline` so far), the others report. `gs_bot`
  now fails a run that completes fewer than 95% of its target commands, and checks the player and city
  saves of 200 random players field by field (it checked 50 players picked with a stride, which could
  all live on one node). `gs_logic --new-player-profile slg` makes new players of about 5 KiB. Unit tests
  of the frames, RESP replies and metrics format (CTest `gameserver_unit`, `gameserver_faults`). New step
  `gameserver` in `tools/local_validate.sh` (daily and release tiers): the GCC 16 build of the demo and
  `ctest -L demo`. No library change.

## 2.0.0-preview.7: XOptional and XVariant, version macros, pin scopes refuse to emit in hardened builds

Seventh preview of 2.0.0: the API, the wire format and the delta format may still change until the
final 2.0.0. Wire 3.0 and Delta 2.0 are unchanged and no existing signature, hash or layout changes,
so 2.0.0-preview.7 interoperates with the earlier previews for schemas that do not use the new types;
use the same schemas on both ends. Published without the full release gate and the fuzz run, as for
every preview; GCC 16 and P2996 ran again on the release commit.

- New wire type `XVariant<Ts...>` (`xoffset_containers.hpp`): one of its alternatives or nothing, with
  one layout on every platform (the largest alternative's bytes, then the index byte, rounded up to the
  largest alignment). Alternatives are types every byte pattern of which is valid and that own no block:
  scalars, enums, `std::array`, records of those, `XOptional` of such a type and nested `XVariant`;
  `bool` and containers at any depth do not compile, with a message that names the alternative. No tier
  checks the index or the storage, and no walk needs to know which alternative is held. An index a
  later version appended is accepted as opaque bytes (`unknown()`), so alternatives can be appended in a
  family; `XVariantSpare<N>` reserves storage for them. Members `holds`, `get_if`, `emplace`,
  assignment, `reset`, `visit`; proxies (`index`, `holds`, `get`, `emplace`, `reset`); JSON `null` or
  `{"index":i,"value":...}`; signature token `xvariant[s:,a:,n:]<a|b>` and name signature `(a|b)`.
  Across generations `evolve` converts it by position (alternative K into alternative K, the index
  written at the target's storage size; an alternative the target lacks, or an index the source does
  not know, fails the conversion; a hook `xevolve<OldVariant, NewVariant>` replaces the default), and
  the freeze tool writes it with its alternatives and `XVariantSpare` reserves. No existing signature,
  hash, layout or code path changes. `docs/USER_GUIDE.md` section 2.5.
- New wire type `XOptional<T>` (`xoffset_containers.hpp`): a value that is present or absent, with one
  layout on every platform (`alignof(T)` state bytes, then T; 8 bytes for `std::int32_t`, 16 for
  `XString`). T may be any wire type, containers and records included. Any state byte other than 1
  reads absent, so no tier checks it; the value is checked as usual whatever the state. Writes go
  through `emplace` or assignment, `reset()` frees a string's or container's block; `XOptional<int>{5}`
  and brace elision do not compile (`of(5)` does). Proxies (`has_value`, `value`, `emplace`, `set`,
  `reset`), JSON `null`, signature token `xoptional[s:,a:]<T>` and name signature `?`. An optional of a
  type without containers can be taken from `XSpare` bytes in a family (zero bytes read absent), and
  lineage conversion and the freeze tool handle it. No existing signature, hash, layout or code path
  changes. `docs/USER_GUIDE.md` section 2.4.
- Three more header warnings are gone. GCC 13 at `-O3` reported `-Wstringop-overflow` in the shared
  publisher's `XSyncMessage::give` (the hot-stack bound was checked in 32 bits, where `n + k` could
  wrap; it is now checked in `size_t`). Clang (the P2996 toolchain) reported `-Wnontrivial-memcall` when
  `stable_erase_if` moved a record that is not trivially copyable (an `XString` member, for example);
  the deliberate raw copy now goes through `void*`. The C++17 OS layer (`XOffset::storage`) used the
  C++20 attributes `[[likely]]`/`[[unlikely]]` (MSVC C5051, Clang `-Wpedantic`); it now spells them
  through `XOFFSET_DETAIL_LIKELY`/`XOFFSET_DETAIL_UNLIKELY`, which are empty before C++20.
  `test_public_headers_warnings` now also calls `stable_erase_if` on such a record and runs the shared
  publisher with `apply_sync`; new test `test_storage_headers_warnings` builds the storage headers as
  C++17 with `-Wall -Wextra -Wpedantic` (MSVC `/W3`), warnings as errors; GCC builds
  `test_shared_delta_publisher` with warnings as errors (the only context that reproduced the GCC 13
  warning). No change to the wire format. The generated code changes only where the bound is checked
  (two instructions fewer in each `give`; the publisher's D3 send stages measure +0.06% to +0.19% Ir from
  register allocation around it) and, with Clang, in how `stable_erase_if` splits that inline copy
  (same instruction count); the Ir gate's stages are unchanged.
- Hardened builds (`XOFFSET_PIN_QUARANTINE`, set by `XOFFSET_HARDENED`) refuse to save, send or clone
  inside a pin scope: `save`, `save_verified`, `save_verified_into`, `save_delta`, `save_delta_into`
  (string and span), `clone`, `clone_into` and their `try_*` forms, on `XBuffer` and `TypedXBuffer<T>`,
  throw (or return) `XErrc::borrowed` inside any `edit()`, `read()` or `build()` scope, whether or not
  a block was freed there; the buffer is not changed, no failure is recorded on it and the output is
  left empty. Before, such an image, delta or clone held quarantined blocks that full-tier receivers
  rejected (`invalid_payload`), and the next delta failed with `delta_base_mismatch`. `save_compact`
  stays allowed. Default builds are unchanged (same instructions). New test `test_pin_scope_emit`
  (default, `_hardened`, `_noexc`, `_hardened_noexc`).
- Version macros: new header `xoffset_version.hpp` (included by every library header) defines
  `XOFFSET_VERSION_MAJOR`, `_MINOR`, `_PATCH`, `XOFFSET_VERSION_PRERELEASE`, `XOFFSET_VERSION_STRING`
  and `XOFFSET_VERSION_AT_LEAST(major, minor, patch)`, so code that does not use CMake can test the
  version. The configuration check now includes the version: a program whose translation units
  include two XOffset versions does not link (MSVC: `LNK2038` naming `XOFFSET_VERSION`; Apple:
  aborts before `main`), as for mixed build switches. The ELF duplicate symbol is renamed once to
  `XOFFSET_CONFIG_MISMATCH__same_XOffset_version_and_XOFFSET_switches_in_every_translation_unit`; it,
  the MSVC key `XOFFSET_VERSION` and Apple's `detail::config_first` are frozen from 2.0.0, since two
  releases are checked against each other only through them (the `config_check_*_fail` tests match the
  full ELF name and, for the version, the MSVC key). `XOFFSET_VERSION` stays the only source of
  truth: CMake configure, the `meta` validation step and `tools/prepare_release.py` refuse a tree
  whose header disagrees. The header ships in the source archive and in both install archives.
  New tests `test_version` and `config_check_version_fail`. No change to the generated code.
- The public headers compile without warnings under `-Wall -Wextra`: GCC no longer reports
  `-Wclass-memaccess` in every translation unit (`xoffset_arena.hpp`), and `XOFFSET_PIN_SCHEMA` uses the
  computed static_assert message only from C++26, so Clang versions that offer it in C++20/C++23 mode
  (P2996 Clang 21) no longer warn `-Wc++26-extensions` for every pin (the C++20/C++23 message is the
  one older compilers already showed). Examples `server_to_server` and `client_uplink` are
  `-Wextra` clean. New test `test_public_headers_warnings` includes every public header and builds
  with `-Wall -Wextra` on GCC and Clang and `/W3` on MSVC, warnings as errors through the
  `COMPILE_WARNING_AS_ERROR` target property (CMake 3.24+; `cmake --compile-no-warning-as-error` turns it
  off, so a warning a future compiler adds does not break a user's test build). No change to the
  generated code.
- `examples/game_server`: a command sent on a session whose login failed (no save, or a refused save)
  no longer loops forever on the shard thread. A shard that does not hold the player forwards the
  frame only when the route names another shard (the player moved away), and drops it otherwise, as
  `demo/gameserver` does. A migration now posts the arrival before it changes the route, so no frame
  is dropped while a player moves. The example runs the failed-login case. No library change.
- Release packaging: the source archive ships `docs/GAME_SERVER_ARCHITECTURE.md` and
  `demo/gameserver/README.md` (the demo sources stay in the Git repository, as for `demo/mapstate`), so
  `tools/prepare_release.py create` passes its closure checks again. New `prepare_release.py
  check-closure` runs those checks without the dependency trees; the `meta` step of
  `tools/local_validate.sh` runs it on the tracked files, so the `pr` and `quick` tiers catch a file
  missing from the packaging lists. No library change.
- `try_save_verified` / `try_save_verified_into` / `save_verified_into` on an empty buffer (moved from)
  crashed while resolving its owner; they now refuse it with `XErrc::no_root`, as `save_verified` does
  (`xoffset_verified_paths.hpp`).
- New demo `demo/gameserver` (`-DXOFFSET_BUILD_GAMESERVER_DEMO=ON`, Linux and macOS): the game server design
  of `docs/GAME_SERVER_ARCHITECTURE.md` as separate processes over TCP: a gateway (schema handshake,
  sessions with resume tokens, heartbeats, rate limits, routing through a directory in Redis), logic
  nodes (an IO thread, shard threads owning one buffer per entity, write-behind saves of arena images to
  Redis, migration and alliance requests between nodes), and a load generator with latency percentiles,
  session resumes, migrations, hostile-client checks and a final check of the saves against the client
  replicas. CTest `gameserver_demo` when `redis-server` is installed. No library change.
- New document `docs/GAME_SERVER_ARCHITECTURE.md` and example `examples/game_server`: an SLG / MMO back
  end in one program (gateway with the schema handshake and frame cap, logic shards on their own threads
  owning one buffer per player, city and alliance, a KV store of raw saves, key delta at login and small
  deltas after, a cross-shard request by id, migration, a release-1 client and save against release-2
  servers). Runs under CTest as `example_game_server`. No library change.

## 2.0.0-preview.6: README and getting-started updates

Sixth preview of 2.0.0: the API, the wire format and the delta format may still change until the
final 2.0.0. The library code is the same as in 2.0.0-preview.5 (Wire 3.0 and Delta 2.0 unchanged, so
all six previews interoperate; use the same schemas on both ends); only documents changed. Published
without the full release gate and the fuzz run, as for every preview.

- README: the example also shows the receiver (`TypedXBuffer<World>::load`, then changes in place,
  ready to send again). The Performance section now leads with the realistic `RichCharacter`
  benchmark across 8 libraries (trusted send + receive, receive-edit-send hop, equal-check, in-place
  read/write) and summarizes the other workloads: the CppCon 2024 `Character`, read-only views, the
  SLG scorecard and memory, sizes and churn (full tables in `docs/PERFORMANCE.md`). The FetchContent
  snippet sets `XOFFSET_CXX_STANDARD` to 20 and says that C++26 reflection builds use the release
  archive, which bundles the pinned dependencies. More links to the documents.
- GETTING_STARTED: section 2 configures a C++20 build from a checkout and builds and runs `helloworld`
  with the three use-case examples; the link to the removed README quick start now points to the
  README "Use it" section and `BUILD_AND_PLATFORMS.md`.

## 2.0.0-preview.5: MSVC builds again, record elements checked in the loop without exceptions

Fifth preview of 2.0.0: the API, the wire format and the delta format may still change until the
final 2.0.0. Wire 3.0 and Delta 2.0 are unchanged from 2.0.0-preview.4, so all five previews
interoperate; use the same schemas on both ends. Published without the full release gate and the fuzz
run, as for every preview; GCC 16 and P2996 ran again on the release commit.

- MSVC 19.44 (C++20 and C++23 field-list builds) works again: since 2.0.0-preview.2 it instantiated
  a discarded branch of the member type check (`explain_member_types`, `xoffset_wire.hpp`), so the
  configure probe failed. The member type walk now dispatches by partial specialization (#374).
- README: the example says that `create(4096)` is the initial size, not a limit (the buffer grows up to
  the default 64 MiB cap) (#375).
- Without exceptions, a record element of a vector or array is checked in the element loop again
  (`validate_wire_element`, `xoffset_wire.hpp`). 2.0.0-preview.3 left it a call per element with
  P2996 Clang: the full check of the demo's `ViewSnapshot` took 1.2x to 1.45x the instructions of
  2.0.0-preview.2 (callgrind, 200 and 2,000 units); now within 2% of it. GCC 16 and builds with
  exceptions are unchanged.
- Builds without `NDEBUG` check that a root key always comes with typed root access (the verified
  save paths and the root lookups rely on it).
- Tests: `test_fresh_fast_paths` (and `_noexc`) compares the 2.0.0-preview.3 fast fresh load and
  `save_verified` paths with the general paths, including injected storage failures, verification
  failures after the slot copy, and every state change of typed root access.

## 2.0.0-preview.4: simpler README

Fourth preview of 2.0.0: the API, the wire format and the delta format may still change until the
final 2.0.0. Documentation only: library code, Wire 3.0 and Delta 2.0 are unchanged from
2.0.0-preview.3, so all four previews interoperate; use the same schemas on both ends.

- README reduced to about 60 lines: the core idea, a minimal example, the classic CppCon 2024 table
  and the FetchContent entry point; the
  `RichCharacter` table stays in docs/PERFORMANCE.md (#370).

## 2.0.0-preview.3: fast fresh load/save, faster wire validation, and realistic 8-library benchmark

Third preview of 2.0.0: the API, the wire format and the delta format may still change until the
final 2.0.0. Wire 3.0 and Delta 2.0 are unchanged from 2.0.0-preview.1 and 2.0.0-preview.2, so all
three previews interoperate; use the same schemas on both ends. No public API or wire format breaks;
this preview adds receive/send hot-path optimizations and the expanded realistic 8-library benchmark
suite.

- Fresh-buffer send and receive (`xoffset_error.hpp`, `xoffset_receiver.hpp`,
  `xoffset_virtual_memory.hpp`, `xoffset_arena.hpp`, `xoffset_buffer.hpp`):
  - `detail::try_v_emplace<T>` constructs `XBuffer` / `TypedXBuffer<T>` directly in the returned
    `XResult` slot (NRVO), removing the out-of-line `XBufferCore::move_from` and second destructor
    from `XReceiver::load`, `XBuffer::try_load_verified`, and `TypedXBuffer::load` / `load_verified`
    / `try_load_verified`.
  - `VirtualMemoryStorage::take_slot_copy` and inline slot release in `~VirtualMemoryStorage` give
    dense slot-sized images a direct single-step acquire + copy path in `load_admit_v` and
    `load_verified_v` (preserving capacity limits, failure injection, and rollback).
  - `XBuffer::save_verified<T>()` adds an inline dense fast path for clean buffers below the
    automatic compaction threshold, keeping `emit_failed()`, `auto_compact`, `save_self_check`, and
    `XOFFSET_REJECT_IMPLICIT_PADDING` unchanged.
  - On Skylake 2.19 GHz (GCC 16.2 `-O3`, 7 interleaved pairs vs `v2.0.0-preview.2`, the parent of these changes): `Flat-3KB` `sr_fresh`
    improves 1.69x (`369 -> 218` ns; `rx.load` 2.03x, `212 -> 104` ns), `Rich-3KB` `sr_fresh` 1.59x,
    and `load_verified` 1.20–1.55x across flat and nested graphs.
- Full wire graph validation (`xoffset_wire.hpp`, `xoffset_buffer.hpp`):
  - `WireGranuleIndex::prepare()` defers zeroing the `free_` bitmap until a free region is touched;
    `try_mark_live` checks and marks live granules in one pass; `register_owned_granules` inlines
    single-word bitmap updates after the `begin == ctx.cursor` check.
  - `checked_block` uses unsigned offset arithmetic, `validate_string_slow` / `validate_vector_slow`
    move cold error paths out of line so `XString` and `XVectorCore` head validation inline cleanly,
    and `validate_record` replaces `for_each_reflected_subobject_v` with a direct fold expression.
  - Improves `verify_only` by 1.17–1.26x and `reload_verified` by 1.13–1.24x with zero semantic
    changes (verified by 30,000 granule oracle ops, 2,505 differential fuzz cases with
    `cursor=off` comparison and 0 inconsistencies, C++20 `-fno-exceptions`, and ASan + UBSan).
- Realistic 8-library benchmark and refreshed docs (`bench/cppcon2024/complexity_bench.cpp`,
  `README.md`, `docs/PERFORMANCE.md`, `bench/cppcon2024/README.md`):
  - Adds a depth-4 RPG `RichCharacter` (~12 KB, 373 containers/strings > SSO) and L1d-resident
    iso-byte control (`Flat-3KB` vs `Rich-3KB`) across all 8 CppCon 2024 libraries covering
    16-shape `varied_reuse`, `fresh_trusted` / `fresh_checked`, cross-server handoff
    (`Receive -> Gameplay Mutate -> Send`), in-place `rw_rich`, and read-only zero-copy `view`.

## 2.0.0-preview.2: configuration check, and misuse that fails loudly

Second preview of 2.0.0: the API, the wire format and the delta format may still change until the
final 2.0.0. Wire 3.0 and Delta 2.0 are the same as in 2.0.0-preview.1. Behaviour changes: a program
whose translation units set the `XOFFSET_` switches differently no longer links (on Apple it aborts
before `main`); in no-exception builds a send from a buffer with a recorded failure calls the fatal
handler instead of returning an empty wire; a write through a stale proxy records `XErrc::stale`.
Published without the full release gate and the fuzz run, as decided for previews: each change
passed the PR-tier checks (`tools/local_validate.sh` pr tier with the Ir gates), and GCC 16 and P2996
ran again on the release commit.

- Configuration check (`xoffset_config.hpp`, "Configuration check"; USER_GUIDE section 5): translation
  units of one program that set the hardening switches, `XOFFSET_CHECK_UPLINK`, `XOFFSET_USE_PMR`,
  `XOFFSET_NO_EXCEPTIONS`, `XOFFSET_THREAD_CACHES` or the storage sizes differently used to link and
  run silently, each inline function taken from whichever unit the linker kept (an ODR violation:
  a requested scrub skipped, a slot returned to a size class of the other configuration). Such a
  program is now refused: GCC and Clang on ELF (Linux, Android) fail to link with a duplicate hidden
  symbol `XOFFSET_CONFIG_MISMATCH__define_XOFFSET_switches_identically_in_every_translation_unit`;
  MSVC and clang-cl fail to link with `LNK2038` (lld-link: `/failifmismatch`; `#pragma detect_mismatch`); on Apple (Mach-O has
  no COMDAT groups) a static initializer per unit aborts the program before `main` with
  "XOffset configuration mismatch". No data path changes and no library symbol is renamed. Found by the review of 2.0.0-preview.1. The
  `NDEBUG`-dependent checks are not compared; `-DXOFFSET_NO_CONFIG_CHECK=1` turns the check off. The
  storage size defaults moved from `xoffset_slot_storage.hpp` to `xoffset_config.hpp` unchanged.
  Tests: `config_check_same`, `config_check_{scrub,uplink,slot}_fail`.

Misuse fails loudly (new-user API review of 2.0.0):

- No-exception builds: without a fatal handler, `detail::fatal` now writes the code and message to
  `stderr` before `abort()`. `save_verified_into`, `save_compact_into` and `save_delta_into` on a
  buffer with a recorded failure call the fatal handler instead of returning an empty wire (with
  exceptions they throw, as before); `examples/client_uplink.cpp` sends with
  `try_save_verified_into`.
- A write through a proxy of replaced content (after `reset`, `reload`, `clone_into`) records
  `XErrc::stale` in the buffer, so it refuses to send until `clear_error()` (before, the write was
  dropped and `ok()` stayed true). A proxy of a destroyed buffer still records nothing.
- `XResult<T>::error()` on a result with a value returns an empty `XError` (it read an inactive
  union member); `error() &&` returns `XError` by value. `*r` / `r->` without a value call the fatal
  handler in builds without `NDEBUG` and in `XOFFSET_HARDENED=1` builds.
- Compile errors: the global-scope check of `XOFFSET_RECORD` and the other registration macros now
  fires inside a namespace (it always passed) and shows the qualified spelling; a buffer, wire or
  compaction of a record with a `std::string`, `std::vector`, `std::map`, `std::optional`,
  `std::variant` or pointer member (directly or nested) fails first with an error that names the
  member and the type to use; a proxy of a record without a field list asks for
  `XOFFSET_RECORD`; the wire admission asserts and the base-class assert of wire types have readable
  messages; an incomplete field list no longer also reports a misleading natural-layout error.

## 2.0.0-preview.1: first public preview of XOffset V2

First public preview of the XOffset V2 architecture, published on 2026-11-25 as `2.0.0` and renamed
`2.0.0-preview.1` on 2026-11-26: the public API, the wire format and the delta format may still change
until the final 2.0.0, which starts Semantic Versioning ([RELEASING.md](docs/RELEASING.md) section
1.1). The internal builds below (tags `internal-3.0.0` to `internal-4.3.0`, named `v3.0.0`–`v4.3.0`
until 2026-11-26) were pre-public V2 iterations after the legacy `v1.0.0` and `v2.0-*` prototypes.
From the final `2.0.0` onward, incompatible wire, delta or public API changes come only in a new major
version, and every `2.x` release interoperates on Wire 3.0 and Delta 2.0. Stable installs support
CMake `SameMajorVersion` `find_package` version matching; prereleases such as this preview remain
`exact-full-version-only`. Release evidence on the candidate `75122b23` (the release commit changes
only documentation, the source-archive and version tools, `XOFFSET_VERSION` and
`SOURCE_MANIFEST.json`): pre-release K4 fuzz (`--budget hour`) with 0
findings (GCC 16 ASan+UBSan differential, 4 × 550,195 cases + replay; P2996 libFuzzer, 6 reflection and 5 field-list targets
including `schema_family`; 3-way outcome-diff identical across reflection, field-list and
no-exceptions builds); `--release` validation 28/28: Linux C++26 `gcc`/`asan`/`tsan`/`p2996` 287/287,
8-column C++20/23 matrix 252/252, MSVC C++20/C++23, clang-cl and MinGW under Wine and Android NDK
r29/r30 under QEMU 252/252 each plus 52 no-exceptions tests, wire matrix 8 builds × 64 reads with the
same bytes, map state demo 202 verdicts. Ir gate against internal-4.3.0 on GCC 16 and P2996: every total
0.9990–1.0001 and every stage 0.9954–1.0004; the benchmark programs differ from internal-4.3.0 only in
growth paths that can report a capacity error, so the performance numbers measured on internal-4.3.0 stand.

- CMake packaging (`cmake/XOffsetVersion.cmake`, `XOffsetDatastructureConfig.cmake.in`,
  `XOffsetDatastructureConfigVersion.cmake.in`, `tools/prepare_release.py`,
  `tools/validate_vm_package.py`): stable releases now use `same-major-version` compatibility in
  `find_package(XOffsetDatastructure 2.0 CONFIG REQUIRED ...)` (accepting same-major numeric,
  `EXACT` and range requests at or below the installed numeric version, rejecting cross-major or
  newer requests); prereleases keep `exact-full-version-only` conservative rejection.
- Fixed two edge cases in add-only schema families (`XOFFSET_SCHEMA_FAMILY`) and shared deltas:
  - `XOFFSET_SCHEMA_FAMILY` now checks non-padding leaf bytes recursively inside new plain records,
    arrays and container elements taken from `XSpare<N>` bytes, rejecting internal or tail padding
    with `spare_to_padding` (before, a nested padded record taken from `XSpare` compiled and caused
    `XRecordBody::Whole` plain-byte length mismatches across versions; `XRecordBody` now also
    asserts identical plain-byte layouts across a family at compile time).
  - `XRecordBody::numbered_mask` now maps each member of a later family version to all overlapping
    first-version members instead of only its starting member, so a new field spanning adjacent
    `XSpare` members sends every byte in shared-delta change bodies.
- Examples and getting started reserve bytes for later versions and handshake on connect. The shared
  protocol header of the three use-case examples (`examples/game_protocol.hpp`) ends every record with
  an `XSpare<N>` member (8 bytes in `Unit`, 20 in `WorldView` and `PlayerState`, 16 in `MoveOrder`;
  pins regenerated), and `server_to_client`, `client_uplink` and `server_to_server` start with the
  schema handshake (`make_schema_hello`, `accept_schema_hello`, `read_schema_ack`; between servers
  `XSchemaRole::server`), also in their no-exception builds. GETTING_STARTED section 3, its checklist,
  the short example (now in HOW_IT_WORKS) and CLIENT_TARGETS say why: spare bytes can only be reserved in a type's first
  release, and without them every later change is a new generation that servers and clients take
  together. Library unchanged.
- `tools/local_validate.sh` has a `demo` step, run by `--release` and `--tier daily` (not by the `pr`
  tier): the map state demo built with GCC 16 and `demo/mapstate/tools/run_all_tiers.sh` with the
  schema version-1 client beside the current one (self-test, schema lock check, 1 / 100 / 10000 units
  x 500 steps in both buffer modes, failure inputs). The demo is the only run of the server to client
  path between processes over TCP; its `writeback` self-test failed from internal-4.2.0 until the fix below
  without any validation step noticing.
- Performance documentation measured on internal-4.3.0. PERFORMANCE.md section 2 comes from a new
  `bench/premises` run (2026-11-25, 31 processes, `results/2026-11-25/`): the churned-buffer losses of
  the internal-4.1.0 run are gone under the default `automatic` emission (from 2.9 KB up, trusted 0.32–0.60
  and full validation 0.51–0.76 of zpp::bits), and full validation loses narrowly only below about
  80 bytes (1.07 at 68 bytes). The SLG demo cases against all five rivals: trusted tier 15 wins, 0
  ties, 0 losses (internal-4.1.0: 13 wins, 2 ties). Section 3 has the internal-4.3.0 memory run: RSS 538.3 MiB, 0.92x the
  smallest rival, page tables 0.42%. The examples and guides no longer recommend
  `XWireEmission::zero_runs` across machines: it always sends the churned image and took 0.99–9.5
  times zpp::bits's time where the default took 0.32–0.60; `server_to_client` and `server_to_server`
  send with the default. Library unchanged.
- Map state demo: `mapdemo_selftest` `writeback` passes again. Its client sends the image
  (`XWireEmission::free_runs`), so the bytes it hides in a vector's spare capacity reach A; since
  internal-4.2.0 the default `save_verified` may send the compact wire, which leaves them behind, and the test
  failed. A's check is unchanged: its `save_compact` rebuild drops those bytes. Library and wire
  unchanged.
- README trimmed to a short description, the CppCon 2024 `Character` benchmark and a quick start. The
  SLG scorecard and the other comparisons are in PERFORMANCE.md only; the short example and the
  description of the arena moved to the new `docs/HOW_IT_WORKS.md`, the CppCon 2024 `Character` notes
  to PERFORMANCE.md section 2, and the tested compiler floors and the default language standard to
  BUILD_AND_PLATFORMS.md. Documentation only.
- Threads: 2.0.0-preview.1 supports one thread per buffer. The new USER_GUIDE section 3.6 states the rule: a
  buffer, with its proxies, `XHandle`s, delta baselines and `edit()`/`read()` scopes, is used by one
  thread at a time, reads included (a proxy's first use, a `read()` scope and `save_delta_into` with
  touches update the buffer's own bookkeeping); one state goes to many connections as one saved copy;
  one `XBufferPool` or `XReceiver` can be shared by several threads; and with `XOFFSET_HARDENED=1` or
  `XOFFSET_PIN_QUARANTINE=1` nothing is saved or sent inside an `edit()` scope, because the receiver
  rejects such a wire or delta. USER_GUIDE 3.3 and section 5, DELTA_SYNC, DEPLOYMENT,
  ALPHA_COMPATIBILITY and BUILD_AND_PLATFORMS no longer suggest that several threads may read one
  buffer at once; that is planned for a later version. Documentation only.
- Stale bytes: V2_THREAT_MODEL (T5, P3, P4) and DEPLOYMENT section 4 no longer say that
  `save_compact` never carries old bytes. It writes no holes and zeroes slack and string tails, but
  copies the implicit padding of records as it is, so after `reset` a padded record or an
  `XMap<std::int32_t, std::int64_t>` entry can carry bytes of the previous message even in a compact
  wire. A send buffer shared by several receivers is clean with types without implicit padding
  (`XOFFSET_REQUIRE_NO_PADDING`), with `XOFFSET_SCRUB_RESET=1`, or with one buffer per receiver.
  Documentation and comments only.
- Floating-point keys: `XSet<float>` / `XSet<double>` and `XMap<float, V>` / `XMap<double, V>`
  refuse a NaN key, which compares false with every key and has no place in the sorted order.
  Before, the insert succeeded, `find` could not see the key, and the receiver's full validation
  rejected the wire (`set keys not strictly ordered`). Now `insert`, `emplace`, `try_emplace`,
  `insert_or_assign` and `operator[]` insert nothing: plain references throw `XException` with
  `invalid_argument`; proxies return false (batch `insert`: 0) and record `invalid_argument`; in
  no-exception builds the soft-fail scope records it. -0.0 and +0.0 stay one key. Integer and
  string keys compile to the same code as before. API-visible behaviour change; wire unchanged.
- Error codes: a request past `maximum_capacity`, past the payload limit (2 GiB - 8) or past a
  container's element limit now reports `capacity_exceeded` on every path. Before, plain references
  and `edit()` scopes reported `out_of_storage` ("XOffset arena allocation failed") for it while
  proxies reported `capacity_exceeded`. `out_of_storage` keeps its meaning: an Explicit buffer is
  full, or the operating system refused the memory. API-visible behaviour change (the error code
  and the message of these `XBadAlloc`s); wire unchanged.
- Wire admission diagnostics: when `save_verified`, `load_verified`, the delta entries,
  `XReceiver::view` or `schema_pin` get a type that cannot be a wire type, the compile error now
  names the rule it breaks (alignment above 8, such as `alignas(16)` SIMD vectors; pointers and
  references; unions; scalars without one size on every peer; base classes; virtual functions;
  classes whose members cannot be listed; the natural layout) before the generic message. Which
  types are admitted is unchanged.
- USER_GUIDE section 5.1 lists the size and type limits in one table: the payload and
  `maximum_capacity`, the element limit of one container, `push_back` growth reaching about half of
  `maximum_capacity`, `XString` length and contents (raw bytes, no UTF-8 check), floating-point
  keys, alignment, 256 members per field list, recursive types (not supported; section 2.3 said
  local roots could use them), and about 32,700 live VM-backed buffers per process on Linux.
  DEPLOYMENT section 4 states that string contents, enum values and floating-point values are not
  validated.
- Source archive (`xoffsetdatastructure-2.0.0-preview.1.tar.gz`): ships every current document (`docs/*.md`,
  `SECURITY.md`, `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`) and the benchmark and map state demo reports
  they link to. Before, it shipped four documents, and most links of its README had no target in the
  archive. `tools/prepare_release.py` now refuses to create or audit an archive in which a relative
  Markdown link has no target. Library and wire unchanged.
- Version: `XOFFSET_VERSION` is `2.0.0-preview.1`; `preview` joins `alpha`, `beta` and `rc` as a
  prerelease identifier (`cmake/XOffsetVersion.cmake`, `tools/prepare_release.py`,
  `tools/validate_vm_package.py`). Like every prerelease, the install refuses versioned `find_package`
  requests: discover it unversioned ([BUILD_AND_PLATFORMS.md](docs/BUILD_AND_PLATFORMS.md)).
- Internal builds renamed: the tags `v3.0.0` to `v4.3.0` (15 tags, with `v3.2.0-rc.1` and `v3.2.0-rc.2`) are
  now `internal-3.0.0` to `internal-4.3.0` on the same commits, and the GitHub releases of `internal-4.2.0` and `internal-4.3.0` are
  marked pre-release, so none of them is taken for a release newer than 2.0.0.

## internal-4.3.0: add-only schema evolution

A type can gain fields without conversion: a field added in reserved `XSpare<N>` bytes keeps the first
version's fingerprint, so old and new programs exchange whole wires, image deltas and stored images
both ways at the same cost, and any other change starts a new generation that the handshake refuses
on the network and `evolve_load_verified` upgrades once on load for stored data. Per-peer conversion
(`XPeerSchemas`, `XBroadcast`) is removed; Wire format 3.0 is unchanged, and types that declare no
family keep their fingerprints and machine code. The client headers build after Unreal Engine and
Apple assert macros (source renames below), and from 5.0.0 releases follow Semantic Versioning with
the wire format in the contract. Pre-release scorecard: 19 main cells, 17 wins, 2 ties, 0 losses
([PERFORMANCE.md](docs/PERFORMANCE.md)); pre-release K4 fuzz (`--budget hour`) with 0 findings (GCC 16
ASan+UBSan differential, 4 × 662,370 cases + replay; P2996 libFuzzer, 6 reflection and 5 field-list
targets including `schema_family`; 3-way outcome-diff); `--release` validation 27/27: Linux C++26
`gcc`/`asan`/`tsan`/`p2996` 282/282, 8-column C++20/23 matrix 247/247, MSVC C++20/C++23, clang-cl and
MinGW under Wine and Android NDK r29/r30 under QEMU 247/247 each plus 52 no-exceptions tests, wire
matrix 8 builds × 64 reads with the same bytes. Ir gate against internal-4.2.0: every total and stage 1.0000
on GCC 16 and P2996, and the benchmark programs have the same machine code as internal-4.2.0.

- Compatibility policy ([RELEASING.md](docs/RELEASING.md) section 1.1, USER_GUIDE section 8,
  SECURITY.md): 4.x releases keep promising nothing between versions; from 5.0.0, the first release
  meant for outside projects, incompatible wire or API changes come only in a new major version, and
  every release of one major version reads every other one's wires and deltas.

- The client headers build after engine macros: no library identifier is named `check`, `verify`
  or `require` and called, so Unreal Engine's `check`/`verify` and Apple `AssertMacros.h`'s
  `check`/`verify`/`require` no longer break the build. New test `test_engine_macros` (and
  `_noexc`) defines those macros first and builds and runs the client headers.
  **Breaking (source):** `XView::check()` is now `XView::tier()`, and the
  `XOFFSET_SYNC_CHECKS` helper `XSyncDirtyTable::verify(pub)` is now `verify_delivered(pub)`.
  Renames only: no change to the wire or to the generated code.
- The C++20/C++23 compiler floors are the oldest versions that ran the full CTest and the wire
  corpus: GCC 13, Clang 18, Apple clang 21 and MSVC 19.44 (were GCC 12, Clang 16, Apple clang 15
  and MSVC 19.38, never run).
- Docs: `FetchContent` takes the release archive (`URL .../archive/refs/tags/vX.Y.Z.tar.gz`, about
  3 MB) instead of a Git clone (about 2 GB with every branch and the recursive Boost submodule);
  a section on using the headers without CMake (engine build systems, Unreal Engine); the iOS
  address-space advice puts limits, slots and pools before the Extended Virtual Addressing
  entitlement, which has not run on a device; the K5 guarantee and the trusted tier no longer
  mention the hole table that wire format 3.0 removed; `XBufferPool` byte limits must allow for
  page rounding.
- Examples: `stable_storage` sized its pool from the maximum capacity, so the second mapping did
  not fit the reserved-bytes limit and an `assert` failed in Debug builds; it now sizes the pool
  from `reserved_bytes()`. `helloworld`, `stable_storage`, `schema_handshake`, `delta_sync` and
  `shared_delta` (and the C++26 `demo`) now run under CTest with `assert` on.
- Add-only type versions without conversion ([SCHEMA_EVOLUTION.md](docs/SCHEMA_EVOLUTION.md)
  sections 1 to 5). `XSpare<N>` reserves N opaque zero bytes; `XOFFSET_SCHEMA_FAMILY(New, Prev)` declares that
  `New` only takes fields from `Prev`'s spare bytes (or turns an `XSpare<N>` element into a record of N
  bytes), and the build fails with the rule and the field when it does anything else. Every version
  of a family has the first version's fingerprint, so old and new programs exchange whole wires, image
  deltas and stored images both ways with no conversion, and the handshake answers `same` between them
  (the hello lists the family's earlier field-name digests; its format does not change). Shared
  deltas number change bodies by the first version's members, so masks stay compatible. Types that
  declare no family keep their fingerprints and their code (the same machine code on GCC 16 and P2996);
  the Ir gate's new `family.*` rows require a send, receive and delta between versions to cost exactly
  what they cost within one version. New test `fuzz_schema_family` (pre-release fuzz now about 4.5 hours).
- One evolution model ([SCHEMA_EVOLUTION.md](docs/SCHEMA_EVOLUTION.md), rewritten): a field added in
  reserved bytes keeps the fingerprint (above); any other change starts a new generation. Programs of
  different generations do not talk (the handshake refuses them), and stored data of an older
  generation is upgraded once on load (`evolve_load_verified` with `XOFFSET_SCHEMA_LINEAGE`, each entry
  the last version of a generation). Nothing converts messages per peer any more.
  **Breaking (source):** removed from `xoffset_evolution.hpp`, with what to use instead:
  - `XPeerSchemas` (`accept`, `load_verified`, `save`, `save_into`, `sends_working_version`, ...):
    `accept_schema_hello<Roots...>` (`xoffset_handshake.hpp`) answers the hello; afterwards the peer
    works in this program's generation, so the plain `load_verified` and `save_*` calls apply. A server
    that must still serve a peer of an older generation converts each message itself with
    `evolve<Old>(buffer)` and `save_compact`.
  - `XBroadcast<W>`: send the same wire to every peer (one generation, one encoding).
  - `make_server_schema_hello<Roots...>(label)`: `make_schema_hello<Roots...>(label, XSchemaRole::server)`.
  - `XOFFSET_SCHEMA_NAME_ALIAS` (a rename under the same layout): renames are not compatible changes;
    keep the released names, or start a new generation.
  - `XPeerSchemas::load_verified` for stored data: `evolve_load_verified<W>`.
  **Behaviour change:** the handshake verdict `convert` (value 1) is retired: nothing writes it, and
  `accepted()` and `read_schema_ack` read an ack that has it (from 4.2 or earlier) as a rejection. The
  hello and ack formats, pins and field-name digests do not change.
- `evolve` never copies `XSpare` bytes: a spare member of the target stays zero, a field taken from the
  source's spare bytes starts at its initial value, and `evolve_plan` prints `spare (not copied)`.
  Before, generations with spare members of different sizes did not compile, and equal sizes copied
  the old spare bytes into the new type.
- Map-state demo: version 1 of `ViewSnapshot` is frozen again with reserved bytes and version 2 takes
  `scene_units` from them, so A sends a version-1 client the same wires as any client, deltas included,
  and forwards write-backs between both versions (it converted every snapshot for it before).

## internal-4.2.0: one-image Wire 3.0 and in-place relayout

Wire format 3.0 merges the arena image and the wire into one 40-byte-header format with an in-band
allocator and whole-state delta format 2.0, `XWireEmission::automatic` emits churned buffers
compact by default, `relayout()` / `relayout_advised()` compact long-lived delta senders in place,
and same-version layout interoperability is checked at compile time. C++20/C++23 builds drop the
Boost submodule dependency, optional `std::pmr` (`XOFFSET_USE_PMR=0` default on older Apple
targets) lowers the Apple floor to macOS 12 / iOS 14, and `-fno-exceptions` builds gain complete
`try_*` create, clone, save, delta and compact entry points. Pre-release scorecard: 19 main cells,
17 wins, 2 ties, 0 losses ([PERFORMANCE.md](docs/PERFORMANCE.md)); pre-release K4 fuzz (`--budget
hour`) with 0 findings across GCC 16 (1.17M differential cases + replay) and P2996 Clang (36M+
libFuzzer executions across 9 reflection/fieldlist targets + 3-way outcome-diff); Linux C++26
`gcc`/`asan`/`tsan`/`p2996` and 6-column C++20/23 matrix, Windows MSVC C++20/23 (214/214 each),
macOS 12.0 C++20/23 and iOS 14.0 simulator (214/214 each) all pass with 27/27 Wire 3.0 corpus
identity (plus 2026-11-24 physical Android 11 and iPhone 15 Pro Max verification). Ir gate against
internal-4.1.0: 0 failures, every scenario total level or better (`slg.A`–`slg.D` 0.863–0.976,
`formal.emit_after`/`mutate`/`reload` 0.912–0.959); warnings on `reloc.map/set.erase/find`
(1.020–1.035) and GCC `slg.A.apply` (1.040), plus ledger exemptions for `slg.B.back_encode` and
P2996 `slg.A.apply`.

- **Breaking:** same-version interoperability is checked at compile time
  ([USER_GUIDE.md](docs/USER_GUIDE.md) section 2.3). A wire record must have the natural layout
  (each member at the next offset its type's alignment allows, the size rounded up to the
  record's alignment): `#pragma pack`, `/Zp`, `-fpack-struct`, `alignas` on a member,
  `[[no_unique_address]]` and unnamed bit-fields no longer compile, where before a peer built
  differently was only rejected on load by the fingerprint. `std::array<E, 0>` is rejected (its
  layout differs between libstdc++/libc++ and MSVC). The platform check uses `std::endian`, adds
  8-bit bytes, a one-byte `bool`, IEEE 754 `float` and `double` and size-aligned fixed-width
  scalars, and can no longer be turned off (`XOFFSET_DISABLE_PLATFORM_CHECKS`, `XOFFSET_LITTLE_ENDIAN` and `XOFFSET_ARCH_64BIT`
  are gone). Compile time only: no change to the wire or to the generated code.
- Optional `std::pmr` (`XOFFSET_USE_PMR`, header-only `XMemoryResource` when `0`, default `0` below
  macOS 14 / iOS 17): lowers Apple deployment targets to macOS 12 / iOS 14 with zero `std::pmr`
  symbol imports (verified on macOS 12.0, iOS 14.0 simulator and physical iPhone 15 Pro Max).
- Zero-submodule C++20/C++23 builds: CMake no longer requires `external/boost` for C++20/C++23
  targets, `tools/prepare_release.py pack-prefix --component full` packages and audits
  zero-dependency C++20/C++23 installs alongside C++26 installs, and installed C++26 `find_package`
  accepts GCC 16+ in addition to P2996 Clang.
- Complete `-fno-exceptions` API coverage: added non-throwing `try_create`, `try_clone`,
  `try_clone_into`, `try_save_verified`, `try_save_verified_into`, `try_save_compact`,
  `try_save_compact_into`, `try_save_delta`, `try_save_delta_into` and `try_compact`, and fixed
  `XCompactor`, `ref()` and `pin_root()` under `-fno-exceptions`.
- Added schema-driven JSON diagnostics (`xoffset_dump.hpp`), `docs/ROADMAP.md`, and public
  repository governance docs (`SECURITY.md`, `CODE_OF_CONDUCT.md`, issue and PR templates).
- Eliminated MSVC `/W3 /WX` narrowing and signed/unsigned comparison warnings
  (`std::cmp_less`/`std::cmp_equal`) and consumer `-Wextra` warnings; optimized `XResult`, receiver
  bounds walk, shared-delta publish/fanout/apply, inline container access and `XBuffer::edit()` hot
  paths.
- **Breaking:** wire format 3.0 ([WIRE_FORMAT.md](docs/WIRE_FORMAT.md) section 6). A buffer's
  memory and its wire are the same bytes: one 40-byte header (magic and version, fingerprint,
  `used_bytes`, extent count, free directory, free bytes), the root at offset 40, and the free
  blocks and their directory inside the image. No hole table on the wire. A 3.0 reader rejects
  2.1 wires and a 2.1 reader rejects 3.0 wires. Send, receive, clone and reset are one copy and a
  few checks; the full check walks the free directory. `begin_verified_reload<T>(used_bytes,
  extent_count)` takes the image size; root types are aligned to at most 8 bytes. Whole-state
  deltas move to format 2.0 (the same framing, image offsets with the root at 40); a 2.0
  receiver rejects 1.0 deltas.
- Deltas of the one image (format 2.0): the hole table section is gone. The allocator's own writes
  (the header's free state, the free directory, the blocks it takes and gives back) are touches,
  so a delta carries them like any other change, and the receiver's free state is the bytes it
  applies. The touch log lists byte runs (up to 25 a period; when full, runs less than a block
  apart in touch order are joined before it overflows to stamps). An `XDeltaRecord::touches`
  baseline whose log lists every run since its last delta writes the run frame on a short path,
  one run or several, and `save_delta_into(std::span<char>, ...)` writes it into the caller's
  memory. Instructions (callgrind, `touch_set` and the delta, Character fixture), GCC 16 / P2996:
  publish one scalar 448 -> 118 / 584 -> 117, publish and apply (admit) 749 -> 283 / 920 -> 266,
  32 scattered fields published and applied with the full check 11,082 -> 6,526 / 12,211 -> 6,894.
  SLG demo delta keys (GCC 16): sends 17-26% fewer instructions, receives 0.8-3.8% fewer, full
  compares 0.6-12.5% fewer.
- The full check registers the free blocks after the live walk: a live block is checked against
  the live blocks only, each free block against both. Checked receive of the Character wire
  (GCC 16) 2,695 -> 2,503 instructions, a wire with free blocks 3,694 -> 3,621, the formal
  scenario's reload 15.75 M -> 15.51 M. A live block over a free block is now reported as
  "invalid free blocks" (or as overlapping live ranges when it also meets a live block).
- Less host-side state per buffer. The root type is one key per type (`root_is<T>()` is one
  compare; `reset<T>()` of the same type keeps it), the owner record is made on first use (the
  verified paths and `stable_erase_if` still find their owner through it), and the root cache and
  the binding fields are gone. `edit`, `build` and `read` with no expected growth, on a buffer with
  no other scope open whose payload stays put, open without a control block, and each instantiates
  its callable once. A first block is taken with a lean bump; every load checks that `used_bytes`
  is a multiple of 8, as the format requires. Instructions (callgrind, fixed part, GCC 16 / P2996):
  clone 264 -> 44 / 367 -> 42, reset to an empty root 82 -> 37 / 74 -> 27, an empty edit scope
  60 -> 13 / 59 -> 12, create and destroy a buffer 1,088 -> 756 / 1,320 -> 896; a build of one
  layout through the map's sorted base 1,621 -> 1,507 (GCC 16).
- `save_delta_into(std::string&, ...)` of a touches baseline takes the run-frame short path inline
  (a buffer with a recorded failure still refuses). A compared delta whose changed bytes are one
  run in one block is a run frame ([DELTA_SYNC.md](docs/DELTA_SYNC.md), "One changed field").
  GCC 16, Character fixture, one scalar: touches publish 182 -> 126, publish and apply 327 -> 269;
  compared publish 1,907 -> 1,863, publish and apply 2,243 -> 2,034.
- The host-side free table is gone: `FreeTable`, its per-thread cache and recycler, and the paths
  that inserted into it and took from it (`xoffset_arena.hpp` 4,089 -> 3,199 lines). The in-band
  allocator is the only one and no longer sits behind `XOFFSET_INBAND_ALLOCATOR` (the macro is now
  ignored). Removed: `XBufferCore::trim_free_table_cache()` and `free_table_inline_entries`.
  `prefetch_for_update()` prefetches the owner map entry, the owner word and the arena header.
  `free_table_complete()` stays: a free block the directory has no room for is still lost until
  `save_verified` recomputes the free blocks. Instructions unchanged (SLG and formal totals 0.9995
  to 1.0000, GCC 16 and P2996).
- `save_compact_into` into a reused output takes one walk with nothing else around it: a buffer
  with T's root key writes the compact wire straight into the output's capacity (no owner record,
  no header recheck; the alias and header checks run with `XOFFSET_SAVE_SELF_CHECK`, as for
  `save_verified_into`), and anything else, a first save into a short string for example, takes
  the general path as before. The writer builds each container head, inline string and the wire
  header in registers: they were assembled on the stack and copied out, and each copy waited on a
  failed store-to-load forward, which cost more time than all the writer's instructions. Blocks
  of up to 64 bytes are copied and spare capacity zeroed by a few moves instead of `memcpy` and
  `memset` calls; the bytes past the last element in the last word are still cleared. Character
  fixture, GCC 16 (scratch timing, median of 5 interleaved runs): tight 185 -> 62 ns, default
  slack after 2,000 read-write rounds 194 -> 87 ns; the hand-written floor (compact into a fresh
  arena, then send) is 115 ns. Instructions (callgrind, GCC 16 / P2996): 1,853 -> 1,442 /
  2,027 -> 1,801, a nearly empty root 475 -> 194 / 618 -> 378. SLG A 0.974 / 0.963; B to D,
  formal, delta and build cells unchanged.
- **Changed default:** `XSaveOptions{}` is `XWireEmission::automatic`. `save_verified` and
  `save_verified_into` send an image whose free blocks are at least 512 bytes and at least an
  eighth of it as its compact wire (`save_compact`, default slack), and any other image as before
  (`free_runs`). The choice reads the header's free bytes: a clean send runs the same instructions
  as before. The receiver gets the same contents with no free block. `free_runs`, `dense` and
  `zero_runs` still send the image; tests and the cross-compiler corpus that pin image bytes now
  ask for `free_runs`. `save_compact_into` is inline up to its reused-output path (P2996 1,801 ->
  1,476 instructions). Character after churn, send plus trusted receive vs zpp::bits (premises
  sweep, 15 processes, GCC 16): 11.5 KB 1.27-4.3 -> 0.33-0.36, 46 KB 1.01-3.5 -> 0.59-0.62; with
  the full check 1.65-4.96 -> 0.54-0.57 and 1.27-4.31 -> 0.73-0.77; clean cells unchanged. Below
  12 KB of image the trusted pair is 0.85 to 1.17 of before (copying an image that stays in L1
  costs about as much as the compact walk; 2.9 KB Character about +5%, still 0.41 of zpp::bits),
  the checked pair 0.52 to 0.75. Spare capacity inside containers (no free block) is not in the
  header; the next entry counts it.
  SLG demo, M scale (time): B 0.82, S save and receive 0.57-0.86, A 0.98 (its responses: 9% of
  them go compact, a ~4 KB message of many small blocks, +5.8% for encode plus decode). SLG
  instructions (GCC 16 / P2996): A 0.996 / 1.005, B 0.980 / 0.974, C 1.000 / 1.000, D 0.978 /
  1.000; on P2996 slg.A rises in `A.apply`, battle results written into players that arrived
  compact (small vectors without spare capacity), not in a send or receive.
- The automatic emission counts spare capacity. A vector grown in place and shrunk back keeps its
  spare capacity inside its live block, where the header's free bytes do not see it, so such an
  image went out whole (the premises g8 cells, every vector grown 8 times and shrunk back: 7 to
  10 times zpp::bits). A container whose size falls from above a quarter of its capacity to a
  quarter or below, with a capacity of at least 1 KiB, now registers its head in a host-side list
  of up to 8 heads (allocated on the first registration, never on the wire). When the free bytes
  alone keep the image, the automatic emission reads the listed heads from the image, drops the
  ones grown back above half of their capacity or no longer read as a head inside `used_end`, and
  applies the same rule to the free bytes plus the spare. The list follows move, swap and clone;
  reload and reset drop it. Every in-place shrink registers (`pop_back`, `erase`, map erase,
  `resize`, `clear`, `stable_erase_if`, a shorter `assign_range`/`assign_bytes`, POD assignment);
  `XString` does not. Premises sweep (GCC 16, 15 processes, send plus receive ÷ zpp::bits): g8
  trusted 1.38-8.83 -> 0.32-0.59, full check 2.28-10.01 -> 0.57-0.75, the wire now the compact
  wire (12,392 -> 992 bytes at k = 1/4, 717,680 -> 53,184 at k = 16); k = 1/4 g4 likewise
  (0.71 -> 0.47); the other 442 cells send the same bytes with at most 3 more instructions per
  message (30 of them 13 to 62 fewer). Instructions (ops cells, GCC 16): push
  and pop +1, append 8 and resize back +2, insert and erase in the middle of a vector +3, map
  insert and erase +6; the clean send unchanged (the flag shares the free state's 16-bit word: one
  load and compare); checked receive -12 (`reload_into`'s small path is inline); building a
  Character element by element +65 (1.7%; no hook runs there: GCC inlines differently inside that
  build function). Perf gate (GCC 16 / P2996): map and set erase +2.0 to 2.5% / +2.4 to 3.0% (the
  quarter test runs on every erase from a container with at least 1 KiB of capacity), slg
  `A.apply` +1.9% / +2.8%; every scenario total within 0.3%. The hooks keep the callers' code as
  on main: `clear()` tests the old size (a capacity load there was kept by the refill loop that
  followed), an assignment in place tests the capacity after the copy and reads the old size out of
  line, `erase` has one hook after its branches, the flat map and set `erase(key)` are inline at
  the caller under Clang, and a move assignment between payloads copies out of line.
- The automatic emission counts the spare capacity of freshly built messages from 16 KiB of
  image. `push_back` doubles a vector's capacity in place, so a message built element by element
  can be up to half spare; nothing shrank, so the spare watch does not list it (premises k = 5,
  every container just past a doubling: 23,544 bytes sent whole). From 16 KiB of `used_bytes`
  (`wire_spare_scan_min`), when the free bytes and the watched heads alone keep the image, the
  choice also reads the vector, map and set heads inside the root object (its members, the
  records it holds by value, fixed arrays; not the heads inside container elements, not strings;
  a root type with more than 64 such heads, `wire_spare_scan_max_heads`, is not read) and counts
  capacity - size - (size / 8 + 1) elements of each, signed (the compact wire keeps size / 8 + 1
  spare elements, so a vector filled to capacity counts minus that slack); the same rule then
  applies (at least 512 bytes and an eighth of the image). Below 16 KiB the image copy stays in
  L1 and beats the compact walk whatever the spare. No container hook, no state, no wire change:
  the heads' positions are known at compile time, and `save_verified_into` reaches the scan from
  the compare that already bounds its small path (16 KiB instead of 1 MiB for such a root, out
  of line from there). Premises (GCC 16): k = 5 23,544 -> 16,792 bytes, k = 17 93,432 -> 56,488;
  send plus trusted receive 0.45 and 0.77 of before (0.35 and 0.61 of zpp::bits; 15 processes),
  with the full check 0.51 and 0.73; instructions 0.67 and 0.58. The other 494 cells send the
  same bytes. Instructions per message: below 16 KiB the same (the shrunk g4 and g8 cells +1);
  from 16 KiB, images that stay the image +77 (the scan of Character's 5 heads; k = 16 to 256),
  churned images that go compact on their free bytes -18 (they no longer pass through the
  general path). Ops cells unchanged except building a Character element by element, +25 (0.4%;
  nothing of this runs there: GCC inlines a container accessor differently inside that build
  function). SLG instructions (GCC 16): A, D and S unchanged, B -0.8%, C +0.01%.
- `XBuffer::relayout<T>()` and `TypedXBuffer::relayout()`: a sender that edits its content in
  place tick after tick rewrites it, in place and with the same values, as the image
  `save_compact` writes (no holes, vectors with the slack of `XCompactOptions{}`). Freed blocks and
  spare capacity never left such a buffer, and every path that pays per used byte paid for them:
  delta compares, key deltas, `touches` runs over whole containers, `clone()`, the replicas'
  memory (after 100,000 churn edits `used_end` was 2.2-2.5 times the compact size). The lineage
  stays (proxies and `XHandle` re-resolve), the epoch advances; no delta code changed: a copy
  baseline (also with `touched_only`) compares the whole payload once, a `touches` baseline sends
  a key delta. `relayout_advised<T>()` is true once `used_end` is twice the size of the last
  relayout of the content (measured with one walk on the first call for new content, then 13
  instructions). Refused with nothing changed: inside a pin scope (`borrowed`), with a recorded
  failure, without a verified root of `T` (`no_root`), on a storage or scratch allocation
  failure. Never for a replica that applies deltas. Two words in `XBufferCore`'s padding (size
  unchanged); no other path changed. Cost (GCC 16, Character fixture): one relayout k = 1
  0.50 us / 2.2 K instructions, k = 16 9.7 us / 99 K. Steady churn with relayouts as advised
  (instructions per tick of the hint, the relayout, the delta and its admit receive; the edit not
  counted), k = 1 / k = 16: compare-all -13% / -26%, `touches` -1% / -35%, `touched_only` -1% /
  -5%, whole-state send and reload -12% / +1.7%; the sender's (and each replica's) mean `used_end`
  8,280 -> 5,982 and 128,760 -> 74,618 bytes. USER_GUIDE section 4.7, DELTA_SYNC section 5.
- Fixed: a client that includes `<windows.h>` before the library compiles again (a variable in
  `save_delta_into` was named `small`, which `rpcndr.h` defines as a macro).
- `xoffsetdatastructure.hpp` includes seven parts in its former order: `xoffset_arena.hpp`,
  `xoffset_containers.hpp`, `xoffset_wire.hpp`, `xoffset_schema_hash.hpp`, `xoffset_buffer.hpp`,
  `xoffset_compactor.hpp` and `xoffset_registration.hpp`. Includes do not change; the code is the same.
- `xoffset_config.hpp` holds the compiler and platform detection, the attribute macros (24 per-file
  macros are 11 shared ones) and the build switches with their defaults; the storage headers include it
  too. Removed: the `XOFFSET_*_API` feature macros (every feature they announced is always present),
  `XOFFSET_REGISTER_TYPE` / `_CONTAINER` / `_MAP` and the `XOFFSET_REGISTER_MIGRATION_*` macros,
  `XFlatSet` / `XFlatMap` (the same types as `XSet` / `XMap`), `XFixedBlob`,
  `schema_snapshot_body` and unused internal helpers. `is_v1_wire_admitted_v` is now
  `is_wire_admitted_v`.
- `XString`, `XSet` and `XMap` are one class each: `XFixedString`, `XFixedFlatSet` and
  `XFixedFlatMap` are gone, and `XFixedVector` is `XVectorCore`, the base of `XVector`, `XSet` and
  `XMap` (no longer a field type). Behavior, layout and wire bytes are unchanged.
- The `XBuffer` and `TypedXBuffer` load, reload and delta-apply entries take the bytes as one
  `XByteView` (a `std::string`, `std::string_view` or byte span) instead of a string and a span
  overload, and the validation memory resource as a defaulted `upstream` argument: the
  `*_with_resource` entries are gone (`reload_verified` with a null `upstream` uses the buffer's own
  scratch). Removed aliases: `segment_size()` (use `get_size()`), `arena_allocator<T>()` (use
  `allocator<T>()`) and `TypedXBuffer::ref()` (use `root()`).
- Removed the experimental direct receive (`begin_verified_receive`, `finish_verified`, the second
  validator `receive_raw::validate`, the custom lifetime hooks `wire_activation` and
  `wire_future_lifetime`, `canonical_bytes_at`, `freeze_verified` / `VerifiedSnapshot` and
  `VirtualMemoryStorage::for_receive`), the optional shared validation scratch pool
  (`XOFFSET_BUILD_VALIDATION_SCRATCH_RUNTIME`, `XOffset::ValidationScratch`) and the snapshot index
  (`XOFFSET_BUILD_SNAPSHOT_INDEX_RUNTIME`). Receiving goes through `load_verified`, `reload_verified`,
  `begin_verified_reload` and `XReceiver` as before. With them went the owner index and the storage's
  second byte origin that only the direct receive used (the storage is 8 bytes smaller, the owner keeps
  its size and its per-line layout), and an empty loop over the live elements that in-place container
  growth still ran.
- A vector that grows into a new block moves trivially copyable elements of up to 16 bytes with one
  block copy instead of one element at a time (the loop reloaded the size on every element). 64
  `push_back` calls of a `float` into an empty vector, regrowing on the way: 2,097 -> 1,885
  instructions, 171-184 -> 120 ns.
- A buffer that gives its storage back (to a slot, to the pool or to the system) passes on how far it
  actually wrote: on a settled buffer (exact free table, nothing written past its used size or the extent
  of its last reset) that is its used size, so the next owner of that slot or mapping clears only those
  bytes as it grows instead of the whole length the old owner reached. A buffer that is not settled (a
  load that ended below what the storage held, an unverified load) passes on the old length. Building
  the CppCon 2024 character into a new buffer each time with `assign_sorted`: 3,999 -> 3,283
  instructions, 231-243 -> 184-187 ns.
- `XString::assign(std::string_view)` is always inlined and its general path (allocation, growth,
  checks) is out of line on every compiler, as it already was on Clang. Growing a short string to a long
  one and back: 93 -> 64 instructions, 4.1 -> 2.6 ns; setting a short string: 43.5 -> 33.5, 1.7 -> 1.2 ns.
  The build cells take 9 fewer instructions but measure 4-12% slower in time (cause not found).
- Shorter small-block allocation and retirement, same placement: an empty vector's first block (from
  `assign_range`, `reserve` or a first `push_back`) is taken in one call that runs the exact-bin hit or
  the tail bump inline; a retired block entering a bin with room calls nothing; the tail bump and the
  retired block's range are one compare each (`used_end` stays within the payload on every load, reset
  and delta); and a block's offset from its head is stored without the 32-bit reach check (a payload is
  under 2 GiB). Adding an equipment record with an 8-float array and removing it: 302 -> 220
  instructions; filling the CppCon 2024 character without its map: 1,992 -> 1,481.
- Small deltas take a shorter path on both ends; the bytes on the wire are unchanged. A sender with an
  `XDeltaRecord::touches` baseline whose touch log lists at most 8 blocks, with the same hole table,
  used size and root and no digest, writes the touched bytes in one pass; an admitting receiver
  (`XReceiver` on a trusted link) applies a delta with no flags and at most 8 blocks in one pass over its
  bytes, with the same checks. `tests/test_delta_small.cpp` holds both against the general path byte for
  byte. One `touch_set` of a scalar plus `save_delta_into`: 926 -> 436 instructions; with the apply:
  1,550 -> 767. `save_delta_into` also takes a root the buffer has cached instead of looking it up.
- `XSet` / `XMap` `assign_sorted(range)` (also an iterator pair): fills from input already sorted by
  key in one exact block, without lookups; a contiguous range of the element type is one copy. 64
  entries of `XMap<std::uint64_t, 24-byte record>`: 39 ns from a same-layout vector, 58 ns converted
  entry by entry; the CppCon 2024 build with it 152-162 ns (289 ns with 64 `try_emplace` calls). New
  switch `XOFFSET_CHECK_SORTED` checks the order (1 without `NDEBUG` or with `XOFFSET_HARDENED=1`,
  else 0).
- Single-element inserts of trivially copyable elements that grow the container (`push_back` of
  elements above 16 bytes, `emplace_back`, `XMap::try_emplace` / `XSet::insert` at the end or in the
  middle) copy the element into a local first and grow out of line without it, which removes a
  store-forwarding stall per growth: 64 ascending `try_emplace` calls 520 -> 167 ns, the CppCon 2024
  build 623 -> 293 ns.
- `bench/premises`: where the send + receive lead holds, by message size (68 bytes to 729 KB), receiver
  checks and churn of the sender's buffer, against zpp::bits, cista, FlatBuffers, Protocol Buffers and
  cereal. `docs/PERFORMANCE.md` section 2 has the results; its reading notes no longer say the lead
  grows with message size or that small messages tie (both were wrong: the lead is largest at 3–12 KB,
  and small messages tie only under full validation). Churn matters most: one read/write pass makes
  the trusted tier lose from about 11 KB messages, and `save_compact` brings the lead back. README:
  the tuned read/write layout ties cista. Documentation and benchmark only.
- Apple clang client columns re-run on the internal-4.1.0 tag (macOS arm64 C++20 and C++23, iOS 27.0 simulator
  C++20): full CTest 211/211 each, the 24-file reference corpus accepted and written byte for byte.
  Documentation only; the last such run was for internal-3.3.0.

## internal-4.1.0: speed-first defaults

Hardening and zeroing become compile-time switches, off by default; the client uplink bounds check stays
on. Faster first growth of `XVector`, a fairer CppCon 2024 comparison, and an English-only, shorter
documentation set. Pre-release scorecard: 19 main cells, 16 wins, 3 ties, 0 losses
([PERFORMANCE.md](docs/PERFORMANCE.md)); pre-release fuzz with no findings; release validation 27/27.
Ir gate warnings (no failures, every total level or better): GCC `reloc.str.assign_short.copy` 1.039 and
P2996 `reloc.vec.push_back` 1.040 against internal-4.0.0; the same rows on the other compiler are level.

- `reset()` no longer zeroes the payload it discards (`XOFFSET_SCRUB_RESET`, 0 by default, 1 with
  `XOFFSET_HARDENED=1`). **Behaviour change:** the next content's slack, string tails and padding
  carry the previous content, so a send buffer used for different receivers in turn can put one
  receiver's data into the next one's `save_verified` wire or delta; build with the switch, send with
  `save_compact`, or keep a buffer per receiver ([threat model](docs/V2_THREAT_MODEL.md) 3.2 P4).
  SLG UP.send -4.1% instructions, UC.send -2.6%, a reset alone -43%.
- New switch `XOFFSET_CHECK_UPLINK`, **1 by default**: `-DXOFFSET_CHECK_UPLINK=0` gives
  `XReceiver<XLink::from_client>` the trusted links' default (`XCheck::admit`), for deployments whose
  clients are their own code over a protected transport; any client can then make the server read or
  write out of bounds. It saves 9.6% of the instructions of receiving an SLG uplink order. Default
  builds are unchanged.
- **Hardening is opt-in** (speed first). Measures that cost time on mutate and send are compile-time
  switches, 0 by default: `XOFFSET_SCRUB_POPPED`, `XOFFSET_SCRUB_ERASED`, `XOFFSET_SCRUB_PADDING`,
  `XOFFSET_PIN_QUARANTINE`, `XOFFSET_SAVE_SELF_CHECK`. `XOFFSET_HARDENED=1` turns on every one a build
  does not set itself (the behaviour up to internal-4.0.0). **Behaviour change:** a default build can carry
  bytes of removed elements and padding in `save_verified` output and deltas; use `save_compact` or a
  hardened build where a receiver must not see them ([threat model](docs/V2_THREAT_MODEL.md) 4.1).
- `XVector`: an empty vector's first block holds at least 4 elements and 32 bytes; `push_back` of a
  small value into a full vector takes a lean path. CppCon 2024 read/write loop, 2024 layout:
  203 -> 144 ns; send + receive 103 -> 83 ns. Wire format unchanged.
- CppCon 2024 bench made fairer: Protocol Buffers frees removed messages like every other library
  (its `RemoveLast` reuse is a report-only row); a new map key every iteration; report-only rows for
  send + receive of a buffer after the read/write loop.
- Performance documents updated with the 2026-11-17 review of every published comparison
  (`docs/PERFORMANCE.md` section 1). No verdict changed.
- Documentation: README rewritten as an introduction; `docs/GETTING_STARTED.md` with one runnable
  example per use case; repository is English only (`tools/check_no_cjk.py`); historical evidence
  removed from the tree (see `docs/ARCHIVED_EVIDENCE.md`). The source package now carries
  `docs/BUILD_AND_PLATFORMS.md`.

## internal-4.0.0: shared deltas in the library

Pre-release scorecard: 19 main cells, 14 wins, 5 ties, 0 losses ([PERFORMANCE.md](docs/PERFORMANCE.md)).
Release validation 27/27; pre-release fuzz with no findings.

- Shared delta publisher in the library (`xoffset_shared_publisher.hpp`: `XSyncPublisher`,
  `XSyncConn`, `XSyncMessage`, `XSyncDirtyTable`, `XSyncImageTable`); `XOFFSET_SYNC_CHECKS` checks its
  contracts in debug builds.
- **Breaking:** shared-delta format XS 2.0 replaces XS 1.0 (no XS 1.0 reader). Each entity is encoded
  once per tick and every message copies the bytes; no varints or byte masks.
- `xsync::XSyncSlots`: per-table id -> slot index for clients of `apply_sync`.
- Configure picks C++26 when the toolchain has reflection and otherwise builds C++20 with a note.
- `tools/perf_gate/repro_scorecard.sh`: one command from a ref to the SLG scorecard. bench/slg gains a
  zpp_bits shared-encoding rival for the D cells.

## internal-3.6.0: losing cells and memory

- Growth policy: `XGrowPolicy::Relocating` buffers move when they outgrow their storage. Proxies
  (`XRef<T>`, `ref<T>()`, named field accessors, batch operations) and pinned `edit()` / `read()`
  scopes stay valid across a move. **Breaking:** `TypedXBuffer<T>::root()` and `reset()` return a
  proxy instead of `T&`.
- Shared deltas send changed members only (`XRecordDelta<T>::fields`).
- Free table about 2.4 KiB instead of 12 KiB; retired blocks of at least 16 KiB return their pages
  (`MADV_DONTNEED`); memory 0.98x the most frugal rival.
- `XReceiver::view` prefetches wires of at most 1 KiB.
- Cloud x86 scorecard columns gate releases (`tools/perf_gate/x86_columns.sh`).

## internal-3.5.0: performance on the production platform

- Shared deltas are a product interface: `XReceiver<L>::apply_sync`, format XS 1.0;
  `fuzz_shared_delta`.
- Client uplink check: `XReceiver<XLink::from_client>::view<T>` and `XView<T>` (bounds tier,
  read-only, no copy).
- A delta announcing a payload above the replica's `maximum_capacity()` is refused before anything is
  copied.
- Faster small-message server send on x86 (`XBufferCore` 64-byte aligned, hot fields in the first line).
- `tools/fuzz_prerelease.sh --budget hour`.

## internal-3.4.0: delta sync on trusted links

- `XReceiver<L>::apply_delta<T>`: deltas checked at the link's tier. Delta format 1.0 frozen.
- Fuzzing covers the trusted tier.
- Faster `XMap` / `XSet` random-order inserts and small-message saves.
- VM storage keeps its host header inside the payload's first 64 bytes.
- Withdrawn: the `root<T>()` cache refill of internal-3.3.1 (slower on the Mac).

## internal-3.3.1: trusted receive

- `xoffset_receiver.hpp`: `XReceiver<XLink>` picks the receive check by connection type
  (trusted tier for server links).
- A maximum capacity above the 2 GiB payload limit fails at create with `capacity_exceeded`.
- Merges and releases are judged in the cloud only.

## internal-3.3.0: native delta sync

- Delta sync (`xoffset_delta.hpp`, [DELTA_SYNC.md](docs/DELTA_SYNC.md)): `XDeltaBaseline`,
  `save_delta_into<T>`, `XBuffer::touch` with `touched_only`, baselines without a copy; deltas are
  checked as strictly as `load_verified` but only where they can change the buffer.
- Fixed-size messages (`xoffset_fixed_message.hpp`, experimental).
- Pre-release fuzzing replaces nightly fuzzing (`tools/fuzz_prerelease.sh`), including delta sync
  and the client builds.
- Many hot-path improvements (inline small-block bump, root cache, in-place reloads keep the free
  table, one-pass `save_verified_into`). `bench/hft` added (record only).

## internal-3.2.1

- iOS test host serves by default; `demo/mesh` batch fixes. Library unchanged.

## internal-3.2.0: clients on native compilers

Includes internal-3.2.0-rc.1 and rc.2.

- **Client build path:** C++20/C++23 with one `XOFFSET_RECORD` field list per record; MSVC, Android
  NDK Clang and Apple clang build clients. Builds without exceptions (`-fno-exceptions`, `/EHs-c-`)
  with non-throwing receive entry points.
- Schema evolution: `xoffset_handshake.hpp`, `xoffset_evolution.hpp`
  ([SCHEMA_EVOLUTION.md](docs/SCHEMA_EVOLUTION.md)).
- Schemas that mean different things on different platforms (keys ordered by plain `char`, enums
  without a fixed underlying type) fail to compile.
- **Breaking:** container iterators are `fixed_detail::contiguous_iterator<T>` instead of `T*`.
  `T* p = v.begin()` no longer compiles; use `v.data()` or `std::to_address(it)`.
- Demos: `demo/mapstate` (Linux servers to native clients), `demo/mesh` (cross-device). iOS test host,
  `tools/schema_guard`, `contrib/zstd_dict`. Opt-in `XOFFSET_OWNER_MAP_SHARED`.

## internal-3.1.0: wire format 2.1

- **Breaking:** wire format 2.1 (40-byte header, 12-byte container heads). A 2.1 reader rejects
  2.0 wires.
- Faster dense small-message reloads and `XVector` inserts.
- Nightly libFuzzer without GitHub Actions.

## internal-3.0.0: first release of the C++26 line

- `save_compact` / `save_compact_into` (compact wire, message composition from parts);
  `XSaveOptions{.emission}`; `XBuffer::clone()` / `clone_into()`;
  `begin_verified_reload` for receiving directly into a buffer.
- **Contract change:** small buffers live on slots of a library slab (`xoffset_slot_storage.hpp`).
- Faster verified loads (bitmaps per 8-byte granule; a fast path for canonical wires).
- Release procedure ([RELEASING.md](docs/RELEASING.md)); V1/VM-era documents removed.

## 0.3.0-beta.1: production-readiness beta

- Untrusted-input hardening ([V2_THREAT_MODEL.md](docs/V2_THREAT_MODEL.md)), coverage-guided fuzzing,
  schema pins (`XOFFSET_PIN_SCHEMA`), cross-compiler wire corpus, GCC 16 support.
- In-place buffer reuse: `reload_verified<T>`.

## 0.2.0-alpha.1: V2 storage and wire format

- Header-less blocks, a binned free table that travels as the wire hole table, inline strings of up to
  10 bytes, sparse wires.

## 0.1.0-alpha.1

- Reflected root objects and offset containers in an address-stable VM arena, verified transport,
  schema registration, handles, and packaging tooling.
