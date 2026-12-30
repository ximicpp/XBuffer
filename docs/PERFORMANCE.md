# Performance

Published numbers, how they were measured, and their limits. Compression is never timed; "zstd" is the size after zstd at level 3.

**All numbers on this page are those of the version on [`v3/native`](https://github.com/ximicpp/XBuffer/tree/v3/native).** The one
on this branch has another format and other code, and has not been measured against other libraries on this machine. What is known
of its speed is relative to 2.x and to `v3/native`, on x86-64 in the cloud:

- [the core](DESIGN.md#11-speed), operation by operation, and C#;
- [servers](DESIGN.md#in-a-server): messages that are passed on, the game server of the demo, and the strategy game server below.
  There this version takes at most 0.95 of the time of the faster of zpp::bits and cista in all cells but one: to check and read
  the order of a player, some 40 ns, takes 1.16 of it with GCC and 0.92 with Clang.

Times are from an Apple M4 (macOS 27.2, Apple clang 21 `-O3`), one process at a time, begun when the machine was at least 85%
idle.

## A character

[`bench/cppcon2024`](../bench/README.md#cppcon2024): `RichCharacter`, the character of a role-playing game with 4 levels of
containers, 373 containers and strings, and 12 KB of content, in 16 different shapes. Medians of 9 processes in random library
order. Times in ns:

| Library | Send + receive, trusted | New object each time, trusted | Receive, change, send, trusted | Every receiver checks: reused / new | Read and write in place | Message, raw / zstd (B) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | **441** | **476** | **522** | **2,211** / **2,403** | **77** | 18,984 / 11,305 |
| cista offset | 4,424 | 4,691 | 5,076 | 13,986 / 13,429 | 380 | 18,450 / 11,157 |
| cista raw | 4,754 | 4,954 | 5,272 | 13,525 / 13,021 | 302 | 18,450 / 11,137 |
| zpp::bits | 6,684 | 8,824 | 5,426 | 6,684 / 8,824 | 257\* | 11,860 / 9,830 |
| Cap'n Proto | 8,500 | 13,122 | 8,800 | 8,500 / 13,122 | 257\* | 16,384 / 10,783 |
| FlatBuffers | 11,321 | 15,124 | 11,686 | 12,969 / 16,494 | 257\* | 16,416 / 11,541 |
| MessagePack | 19,359 | 24,139 | 19,713 | 19,359 / 24,139 | 257\* | 12,515 / 11,029 |
| Protocol Buffers | 29,997 | 36,221 | 29,866 | 29,997 / 36,221 | 261 | 13,889 / 12,245 |

\* On `std` containers, which these libraries decode into.

**What is timed.** Sending goes from the object that a program reads and changes to the bytes of a message, receiving from these
bytes to an object that can be read and changed. Filling the object is not timed for any library. The object of XBuffer is its
message, so both steps copy bytes. What that costs a program is in the columns with changes, and in the size of the message.
For one shape of the character, each step measured by itself (those of XBuffer add up to more than the 459 ns that both take
together):

| Library | Send | Receive, trusted | Receive, checked |
| --- | ---: | ---: | ---: |
| XBuffer | 257 | 310 | — |
| XBuffer, compact form | 1,585 | 171 | 481 |
| cista offset | 4,111 | 262 | 8,881 |
| cista raw | 3,998 | 617 | 8,569 |
| zpp::bits | 2,286 | — | 1,404 |
| Cap'n Proto | 2,991 | — | 4,785 |
| FlatBuffers | 8,215 | 1,347 | 2,831 |
| MessagePack | 7,303 | — | 12,115 |
| Protocol Buffers | 5,285 | — | 22,671 |

cista receives as XBuffer does, by copying a message that can then be used in place, and a little faster. Its distance to XBuffer
is the encoding: the content of its object is all over the heap.

On the trusted link XBuffer sends its image, the memory of a character that has been changed before. Where every receiver checks
it sends the compact form, 16,248 bytes (10,868 after zstd). That form has to be encoded too: send and receive over the trusted
link take 1,905 ns with it.

- **A character that was only filled** leaves no room for more. Its first insertion after receiving moves the content once:
  receiving, changing and sending it takes 1,936 ns, and 522 after that.
- **Read only**, with a `view()`: 195 ns trusted, against 4,137 to 8,129 ns for cista and FlatBuffers. With `pack()` and the
  bounds check 1,947 ns, against 3,003 to 12,876 ns for Cap'n Proto, FlatBuffers and cista.
- **Time follows bytes, not objects.** The same 3 KB of content as a flat character takes XBuffer 57 ns, and with 107 containers,
  in a message 1.7 times as large, 101 ns. zpp::bits goes from 342 to 1,346 ns, FlatBuffers from 464 to 2,565. The others take
  1.1 to 2.1 times as long for it, and 10 to 107 times as long as XBuffer.

`Character`, the flat one of the CppCon 2024 talk, about 3 KB:

| Library | Send + receive, reused / new (ns) | Read and write / the same tuned (ns) | Message, raw / zstd (B) |
| --- | ---: | ---: | ---: |
| XBuffer | **56** / **93** | **95** / 70 | 3,056 / 2,971 |
| zpp::bits | 194 / 690 | 387\* / 55\* | 2,916 / 2,926 |
| FlatBuffers | 469 / 873 | 387\* / — | 3,680 / 3,139 |
| cista offset | 580 / 685 | 333 / 58 | 3,216 / 2,991 |
| cista raw | 588 / 683 | 325 / **52** | 3,216 / 2,991 |
| Cap'n Proto | 1,378 / 1,627 | 387\* / — | 3,656 / 3,129 |
| MessagePack | 4,428 / 4,798 | 387\* / — | 3,542 / 3,390 |
| Protocol Buffers | 6,231 / 8,000 | 465 / 58 | 4,092 / 3,804 |

In the compact form with the full check XBuffer takes 136 ns reused and 198 ns new. "Tuned" keeps short lists inside the record
and adds in bulk; there cista, zpp::bits and Protocol Buffers are faster. All tables:
[RichCharacter](../bench/cppcon2024/results/rich.md), [Character](../bench/cppcon2024/results/flat.md).

## A strategy game server

[`bench/slg`](../bench/README.md#slg): battles and players that move between servers, saving, logins, what changes in the view of
each client, and orders of clients. The table has the time of XBuffer divided by that of the fastest rival, zpp::bits or cista
without its check, in each cell:

| Group | Ratios |
| --- | --- |
| Between servers | Battle 0.31, a player moves to another server 0.19, save 0.19, save of changes 0.20 |
| The server sends | Login 0.30, moving over the map 0.41, own changes 0.44, changes in the view 0.80 (peace) and 0.39 (battle) |
| The client receives | The same: 0.45, 0.68, 0.58, 0.87 and 0.67 |
| The server receives orders, with the bounds check | 0.85 |

XBuffer is faster in all 15 cells. The distance is smallest where a client applies what changed in its view in peace, a few
numbers in a large object. Two steps that are not among the cells are slower: a client takes 1.66 times as long as with zpp::bits
to send an order, a new message of about 120 bytes, and 1.07 times as long as with cista to apply a change in peace to data that
is not in its caches.

**Memory**: the whole run as one process on Linux x86-64 takes 569 MiB with glibc and 573 with jemalloc, 1.01 and 1.07 times as
much as with the most frugal library, Protocol Buffers.

## Limits of these numbers

- **Messages are larger** than those of zpp::bits: the character 1.6 times as an image and 1.4 times in the compact form, 1.15 and
  1.11 times after zstd.
- Two workloads, with one adapter for each rival. Another workload or adapter changes the numbers.
- Times differ between processors and compilers. Compare within one table only.
- The benchmarks keep buffers and objects, and most of their data is in the caches. A server that visits each object seldom waits
  for memory first, with any library.
