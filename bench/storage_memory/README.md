# Memory of many small objects by storage strategy

`mem_fitted.cpp` builds N objects of one record type the way business code does (push_back, no
reserve), grows every third one by about 2.2 KB, runs one scalar `edit()` on every object, then
destroys them all and calls `trim_slot_storage()`. After each phase it prints the process's RSS,
page tables (VmPTE), mappings (`/proc/self/maps` lines), address space and the buffers'
`reserved_bytes()`. Linux only (it reads `/proc/self`); run one strategy per process.

```sh
g++ -std=c++26 -freflection -O2 -DNDEBUG -I. -isystem external/typelayout/include \
    bench/storage_memory/mem_fitted.cpp -o mem_fitted        # or -std=c++20 (field lists)
./mem_fitted <strategy> <uniform|mixed> <objects>
```

| Strategy | Storage and change path |
| --- | --- |
| `fitted` | `create(256, fitted())`, built and grown with `update()` |
| `fitted_proxy` | `create(256, fitted())`, built and grown through proxies |
| `relocating` | `create(4096, relocating())`, `edit()` |
| `proxy` | `create(256)` (default storage), proxies |
| `update` | `create(256)` (default storage), `update()` |
| `demo_fitted` | a pinned slot of the content's class, filled by `clone_into` (how an application kept objects fitted before fitted storage) |
| `estimate` | `create(4096)`, `edit(f, estimate)` with a careful growth estimate |

Uniform objects are 3,620 bytes (one game unit's image); mixed sizes are 1K 40%, 3.6K 35%,
8K 15%, 16K 7% and 48K 3%. The memory gates are RSS at most 1.10x the best rival and page tables at
most 1% of RSS.

## Results

feature/txn-update (P2 + P3), 2026-12-17, cloud x86-64 (4 vCPU, 15 GB), GCC 16 -O2, 1M objects, RSS in
MiB after the scalar edit:

| Strategy | Uniform | PTE | Mappings | Mixed | PTE | Mappings |
| --- | --- | --- | --- | --- | --- | --- |
| `fitted` | 5,586.8 | 0.24% | 1,665 | 7,825.4 | 0.21% | 2,045 |
| `fitted_proxy` | 5,581.9 | 0.24% | 1,664 | 7,523.9 | 0.22% | 2,043 |
| `relocating` | 5,512.8 | 2.23% | 15,657 | 7,939.8 | 1.64% | 16,603 |
| `proxy` | 6,894.8 | 0.42% | 3,618 | 11,112.7 | 0.31% | 4,323 |
| `update` | 6,899.2 | 0.42% | 3,619 | 11,366.8 | 0.30% | 4,325 |
| `demo_fitted` | 5,551.0 | 0.33% | 2,315 | 7,997.0 | 0.25% | 2,516 |
| `estimate` | 5,572.5 | 0.47% | 3,290 | 8,278.3 | 0.40% | 4,131 |

- Fitted storage passes both gates: uniform 1.013x `relocating` (whose page tables fail the 1%
  gate) and 1.006x `demo_fitted`; mixed 0.986x `relocating`.
- Before the scalar edit, `update` on default storage was the same as `fitted` (5,586.8 / 7,825.4);
  the edit moves every default object more than half full to a slot twice the size.
- `estimate` fails 30,236 builds and 10,190 growths on mixed sizes; no other strategy fails.
- After destroy and trim: uniform about 81 MiB for every strategy but `demo_fitted` (45);
  mixed 855 MiB for fitted storage (`relocating` 76): free 1 KiB and 2 KiB slots share pages and
  keep them, while free slots of a page or more give back every page.
- Before free slots of a page or more gave back their header page (200K uniform objects): fitted
  1,365.4 MiB vs `relocating` 1,104.9 (1.24x, the gate failed); after: 1,175.0 (1.06x).
