# Performance

Published numbers, how they were measured, and their limits. Compression is never timed; "zstd" is the size after zstd at level 3.

## A character

[`bench/cppcon2024`](../bench/README.md#cppcon2024): `RichCharacter`, the character of a role-playing game with 4 levels of
containers, 373 containers and strings, and 12 KB of content, in 16 different shapes. Cloud Xeon (2.6 GHz), GCC 16.2 `-O3`, one
core, medians of 9 processes in random library order. Times in ns:

| Library | Send + receive, trusted | New object each time, trusted | Receive, change, send, trusted | Every receiver checks: reused / new | Read and write in place | Message, raw / zstd (B) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | **477** | **503** | **602** | **2,502** / **2,767** | **140** | 18,984 / 11,306 |
| cista offset | 6,340 | 6,491 | 7,685 | 23,889 / 22,095 | 394 | 18,450 / 11,211 |
| cista raw | 6,651 | 6,784 | 7,824 | 22,596 / 20,840 | 349 | 18,450 / 11,199 |
| zpp::bits | 6,935 | 20,407 | 7,855 | 6,935 / 20,407 | 345\* | 11,860 / 9,834 |
| Cap'n Proto | 19,824 | 35,291 | 20,882 | 19,824 / 35,291 | 345\* | 16,384 / 10,777 |
| FlatBuffers | 20,725 | 31,537 | 21,399 | 24,719 / 35,312 | 345\* | 16,416 / 11,544 |
| MessagePack | 29,021 | 40,233 | 29,786 | 29,021 / 40,233 | 345\* | 12,515 / 11,036 |
| Protocol Buffers | 61,676 | 84,003 | 60,835 | 61,676 / 84,003 | 331 | 13,889 / 12,236 |

\* On `std` containers, which these libraries decode into.

On the trusted link XBuffer sends its image, the memory of a character that has been changed before. Where every receiver checks
it sends the compact form, 16,248 bytes (10,849 after zstd). That form over the trusted link takes 1,675 ns.

- **A character that was only filled** leaves no room for more. Its first insertion after receiving moves the content once:
  receiving, changing and sending it takes 3,747 ns, and 602 after that.
- **Read only**, with a `view()`: 124 ns trusted, 2,167 ns with `pack()` and the bounds check, against 5,768 to 21,424 ns for
  Cap'n Proto, cista and FlatBuffers.
- **Time follows bytes, not objects.** The same 3 KB of content as a flat character takes XBuffer 75 ns, and with 107 containers
  106 ns. zpp::bits goes from 444 to 1,095 ns, FlatBuffers from 767 to 4,376.

`Character`, the flat one of the CppCon 2024 talk, about 3 KB, on the same machine:

| Library | Send + receive, reused / new (ns) | Read and write / the same tuned (ns) | Message, raw / zstd (B) |
| --- | ---: | ---: | ---: |
| XBuffer | **59** / **107** | **174** / 104 | 3,056 / 2,972 |
| zpp::bits | 433 / 1,265 | 380\* / 96\* | 2,916 / 2,926 |
| FlatBuffers | 748 / 1,393 | 380\* / — | 3,680 / 3,128 |
| cista offset | 759 / 970 | 318 / 82 | 3,216 / 2,992 |
| cista raw | 808 / 961 | 276 / **72** | 3,216 / 2,992 |
| Cap'n Proto | 2,825 / 3,375 | 380\* / — | 3,656 / 3,131 |
| MessagePack | 6,538 / 7,251 | 380\* / — | 3,542 / 3,391 |
| Protocol Buffers | 9,753 / 16,504 | 614 / 100 | 4,095 / 3,802 |

In the compact form with the full check XBuffer takes 172 ns reused and 249 ns new. "Tuned" keeps short lists inside the record
and adds in bulk; there cista and zpp::bits are faster. All tables: [RichCharacter](../bench/cppcon2024/results/rich.md),
[Character](../bench/cppcon2024/results/flat.md).

## A strategy game server

[`bench/slg`](../bench/README.md#slg): battles and players that move between servers, saving, logins, what changes in the view of
each client, and orders of clients. The table has the time of XBuffer divided by that of the fastest rival, zpp::bits or cista
without its check, in each cell. Cloud Xeon, GCC 13 `-O3`:

| Group | Ratios |
| --- | --- |
| Between servers | Battle 0.42, a player moves to another server 0.19, save 0.19, save of changes 0.23 |
| The server sends | Login 0.35, moving over the map 0.63, own changes 0.52, changes in the view 0.83 (peace) and 0.53 (battle) |
| The client receives | The same: 0.31, 0.74, 0.59, 0.99 and 0.64 |
| The server receives orders, with the bounds check | 0.89 |

XBuffer is faster in 14 of 15 cells. When a client applies what changed in its view in peace, a few numbers in a large object, it
is as fast as cista.

**Memory**: the whole run as one process takes 567 MiB, 1.01 times as much as with the most frugal library, Protocol Buffers.

## Limits of these numbers

- **Messages are larger** than those of zpp::bits: the character 1.6 times as an image and 1.4 times in the compact form, 1.15 and
  1.10 times after zstd.
- Two workloads, with one adapter for each rival. Another workload or adapter changes the numbers.
- The machines are in the cloud, where neighbors disturb, and times differ between processors. Compare within one table only.
- The benchmarks keep buffers and objects, and most of their data is in the caches. A server that visits each object seldom waits
  for memory first, with any library.
