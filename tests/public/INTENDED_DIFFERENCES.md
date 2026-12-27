# What the new library does differently from 2.x

The tests in this directory run on the new library and, through [on_2x.hpp](on_2x.hpp), on 2.x (`afee66e2`). Where the two agree a
test says nothing. A test that expects something else of 2.x says so with `TEST_ON_2X`, and the reason is a row here. Any other
difference is a mistake in the new library or in the test.

| Topic | 2.x | The new library | Where |
| --- | --- | --- | --- |
| Message format | wire 3.0 | another one: 2.x messages are `wrong_type` | `test_damaged_messages`, only new |
| Over the limit in `edit()` | the change that does not fit fails, the others stay, `edit()` returns `false` | all changes stay, `over_limit` | |
| Over the limit in `resize()` and `reserve()` of a container | fails before memory is taken | succeeds; `try_resize()` is for counts from outside | |
| A message that is refused | the target is empty afterwards | the target is as before | adapter |
| Limit of a trusted receiver | raised by a larger message | never raised | adapter |
| Reasons for refusing a message | one code per cause | `wrong_type`, `damaged`, `not_compact`, `over_limit`, `misaligned` | adapter |
| Untrusted link | takes every message whose structure is right, images too | only what `pack()` writes | |
| Messages for players | cleared if the whole program is built with `XBUFFER_SCRUB=1` | cleared for the marked types, always | |
| Bytes that are not content | may come from elsewhere in the process | only padding inside records of unmarked types may | |
| Failure inside a container | exception, or an error that the buffer remembers | no error: the memory handler, or the program ends | |
| Empty buffer, moved-from buffer | has no root; reading it fails | reads `T{}`, takes no memory | adapter |
| Containers outside a buffer | short texts work | end the program | |
| Keys | also floating point | integers, enums, strings, records of these | `tests/api/refused.cpp` |
| `XMap::erase(key)` | returns the number of entries | returns `bool` | |
| `XVector::emplace(at)` | not there | a new element in place | `game.hpp` |
| `append_range()` | that name | `append()` | `game.hpp` |
| Transactions | proxies write | writes are named with `XWriter` | adapter |
| Proxies, `sort()`, `rotate()`, `swap()` of elements, `XHashMap`, growth policies | there | not there | |

"Adapter" means that `on_2x.hpp` hides the difference, so that the rest of the test can be compared.
