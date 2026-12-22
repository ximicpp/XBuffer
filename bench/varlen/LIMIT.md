# Writing up to the maximum

A container doubles its block. Near `maximum_capacity` the doubled block no
longer fits, and the library used to refuse the write there: one growing
string or vector stopped at half of the maximum, several at two thirds after
hundreds of relayouts. Ordinary writes now go on until the content itself does
not fit.

## Rule

1. Below the maximum nothing changes. The code runs only after the doubled
   block was refused.
2. A block at the end of the image grows in place by half of what is left, or
   by what the write needs when that is more. Any other block needs a whole
   new one and takes exactly what the write needs. The proxies and the
   containers use the same function, so this also holds inside `edit()` and
   in a buffer created with `XStorage::Pinned`.
3. When that is refused too, a proxy lays the content out once more without
   free blocks and spare capacity, and leaves the growing block its room. A
   write whose content does not fit is refused before anything moves. A pin
   scope, a delta replica and a `Pinned` buffer have no relayout.
4. The relayout hands out spare bytes: at most a quarter of the content's size
   and never into larger storage. Blocks larger than about a quarter of the
   spare bytes get equal shares, the growing one at least a quarter. Smaller
   blocks get none, half of the spare bytes stay at the end for them, and a
   small growing block doubles.

A relayout keeps the proxies, invalidates plain references, resets the free
directory and restarts delta tracking, as `relayout()` does. It needs a
temporary image of at most 1.25 times the content; a transaction can need its
undo image besides.

## Space and relayouts

[interleaved.cpp](interleaved.cpp) starts each buffer at its maximum and
writes until the maximum refuses. [All traces](results/limit_traces.csv) hold
the same source on the library before (`9fb285ee`) and after the change,
GCC 13, `-O2`. The counts do not depend on the machine.

| Maximum and writes | Text before | Text after | Relayouts before | Relayouts after |
| --- | ---: | ---: | ---: | ---: |
| 4 KiB, one string, 64-byte appends | 2,048 | 3,968 | 0 | 0 |
| 4 KiB, four strings, 64-byte appends | 2,816 | 3,968 | 11 | 4 |
| 64 KiB, one string, 64-byte appends | 32,768 | 65,408 | 0 | 0 |
| 64 KiB, two strings, 64-byte appends | 32,896 | 65,408 | 2 | 5 |
| 64 KiB, four strings, 64-byte appends | 43,776 | 65,408 | 149 | 5 |
| 64 KiB, four strings, 16-byte appends | 43,648 | 65,408 | 603 | 4 |
| 64 KiB, four growing replacements | 52,352 | 65,408 | 221 | 13 |
| 64 KiB, two small busy and two cold strings, appends | 60,416 | 65,408 | 16 | 8 |
| 64 KiB, the same with replacements | 62,080 | 65,408 | 44 | 10 |
| 256 KiB, four strings, 256-byte appends | 175,104 | 261,888 | 154 | 5 |

The 64 KiB cases hold 65,408 text bytes of 65,536 (99.8 %). The root, the
terminators and rounding take 120 bytes, and the 8 left are too few for the
next fragment. For the same 612 appends to four strings the relayouts fall
from 77 to 1, and the bytes they write from 3,961,920 to 40,784.

[test_proxy_limit](../../tests/test_proxy_limit.cpp) holds the bounds: one and
two vectors, one and four strings, a set, a set with a map, and writes inside
`edit()` fill at least 99 % of 64 KiB and 1 MiB and 95 % of 4 KiB. A `Pinned`
buffer never moves its content: one container fills it, and the holes that
several leave behind stay. `append_range` on a plain reference always takes a
new block and stops at about three quarters.

## History

Two operations, `append_fit` and `assign_fit`, did this for strings only. They
were removed before release: the ordinary operations now need no second name.
Their report and its Windows timings are in the Git history
(`bench/varlen/FIT.md` at `9fb285ee`).

## Reproduction

```
g++ -std=c++20 -O2 -DNDEBUG -I. -Iexternal/typelayout/include bench/varlen/interleaved.cpp -o interleaved
./interleaved 0    # traces, with a check of the contents after a round trip
./interleaved 25   # time per buffer, 25 ms per case that both versions complete
```
