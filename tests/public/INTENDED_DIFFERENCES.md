# What the new library does differently from 2.x

The tests in this directory run on the new library and, through [on_2x.hpp](on_2x.hpp), on 2.x (`afee66e2`). Where the two agree a
test says nothing. A test that expects something else of 2.x says so with `TEST_ON_2X`, and the reason is a row here. Any other
difference is a mistake in the new library or in the test.

| Topic | 2.x | The new library | Where |
| --- | --- | --- | --- |
| Message format | wire 3.0 | another one: 2.x messages are `wrong_type` | `test_damaged_messages`, only new |
| Over the limit in `edit()` | the change that does not fit fails, the others stay, `edit()` returns `false` | all changes stay, `over_limit` | `test_buffer` |
| Over the limit in `resize()` and `reserve()` of a container | fails before memory is taken | succeeds; `try_resize()` is for counts from outside | `test_no_memory` |
| A message that is refused | the target is empty afterwards | the target is as before | adapter |
| Limit of a trusted receiver | raised by a larger message | never raised | adapter |
| Another name for a field | the same type | `wrong_type` | `test_receive` |
| `edit()` inside `transact()` | joins it | `busy` | `test_buffer` |
| Bytes of a message that belong to nothing | not looked at | have to be 0 on the untrusted link, or it is `damaged`; only the padding of records is not looked at | `test_receive` |
| Ranges that can be read only once | not taken | taken by `insert()`, `append()`, `assign()` | `test_operations` |
| Moving a buffer inside its own `edit()` | reads freed memory at the end | the open `edit()` goes along | `test_buffer` |
| Reasons for refusing a message | one code per cause | `wrong_type`, `damaged`, `not_compact`, `over_limit`, `misaligned` | adapter |
| Untrusted link | takes every message whose structure is right, images too | only what `pack()` writes | `test_receive` |
| Messages for players | cleared if the whole program is built with `XBUFFER_SCRUB=1` | cleared for the marked types, always | `test_traces` |
| Bytes that are not content | may come from elsewhere in the process | only padding inside records of unmarked types may | `test_traces` |
| Failure inside a container | exception, or an error that the buffer remembers | no error: the memory handler, or the program ends | `test_no_memory` |
| Empty buffer, moved-from buffer | has no root; reading it fails | reads `T{}`, takes no memory | adapter |
| Containers outside a buffer | short texts work | end the program | `test_ends_program` |
| Keys | also floating point | integers, enums, strings, records of these | `tests/api/refused.cpp` |
| `XMap::erase(key)` | returns the number of entries | returns `bool` | |
| `XVector::emplace(at)` | not there | a new element in place | `game.hpp` |
| `append_range()` | that name | `append()` | `game.hpp` |
| Transactions | proxies write | writes are named with `XWriter` | adapter |
| `next()` without a change | no bytes | a frame that is `empty()`, which shows whether one before it got lost | `test_deltas` |
| A frame that did not fit | is sent by the next call, without what changed since | the next call sends one with everything | `test_deltas` |
| The buffer of a receiver was changed by somebody else | seen only with a digest in the frame | always `need_whole` | `test_deltas` |
| Proxies, `sort()`, `rotate()`, `swap()` of elements, `XHashMap`, growth policies | there | not there | |

"Adapter" means that `on_2x.hpp` hides the difference, so that the rest of the test can be compared.
