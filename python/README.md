# XBuffer in Python (experimental)

Python programs read, change and send the messages of C++ programs in place: no serialization step, and the bytes are the C++
ones. It is made for tools, tests, bots and data analysis. Python in the process of a C++ program can also work on
[the same message](#7-one-message-with-c).

```python
import messages                                 # written from the C++ types

world = messages.WorldView()                    # keep it, use it for every message
world.load(data, trusted=True)                  # nothing is decoded
for unit in world.root.units:
    print(unit.name, unit.hp)

world.root.tick += 1                            # attributes are the fields in the message
unit = world.root.units.add()                   # hp is 100, as in C++
unit.name = "Archer"
world.root.units.numpy()["hp"] -= 5             # all units at once, without a copy
socket.send(world.borrow())                     # the message as it lies there
```

## 1. Install

Copy the directory [`xbuffer`](xbuffer) into your program, and the native library beside its `__init__.py`; it is the one of
the C# package, for all message types. It needs Python 3.11 or later and no other package.
[`.github/workflows/native.yml`](../.github/workflows/native.yml) makes the native library for every platform, or build it:

```sh
cmake -S csharp/native -B build-native -DCMAKE_BUILD_TYPE=Release && cmake --build build-native
```

It can also lie elsewhere, if the environment variable `XBUFFER_CORE` has its path. Take both from the same version of XBuffer.

## 2. Generate the Python types

Your C++ headers stay the only definition of the messages. A small program writes a Python module from them
([example](examples/generate.cpp)):

```cpp
#include "messages.hpp"             // your types, with their XBUFFER_RECORD lines
#include <xbuffer/ext/python.hpp>

int main(int, char** argv) {
    return xbuffer::python::generate<WorldView, PlayerState>(argv[1]);
}
```

Commit the file it writes, and run the program in the C++ build, so that a type and its Python code change together. A program
with an old module finds out at the [handshake](#6-send-and-receive), or with the first message: `wrong_type`.

| C++ | Python |
| --- | --- |
| Integers, `char`, `std::byte` | `int`; a value outside of the type raises `OverflowError` |
| `float`, `double`, `bool` | `float`, `bool` |
| Enum | A member of an `IntEnum`, or an `int` if no member has the number |
| `XString` | `str`. Bytes that are not UTF-8 come and go as with `errors="surrogateescape"` |
| `XOptional` | The value, or `None` |
| Record, `XVector`, `XMap`, `std::array` | A **view**, which names a place in the message |
| `XSpare<N>` | Nothing; the bytes are kept |

The names are those of C++; a Python keyword gets an underscore, as in `is_`. `XBUFFER_CSHARP_NAME` and `XBUFFER_CSHARP_ENUM`
([C#](../docs/CSHARP.md#2-generate-the-c-types)) count for both languages.

## 3. Read and change

```python
k = buffer.root
k.hero.hp = 7;  k.scores[2] += 1;  k.path[0].x = 1.5;  k.price = None
k.units.append({"id": 5, "name": "Bob"})        # what is not named is as C++ starts it
k.hero = other.hero                             # copies the content
k.gold[player_id] = k.gold.get(player_id, 0) + 10
k.heroes.add("Ada").hp = 80                     # the value of a key of a map, a new one if there is none
k.units.remove_if(lambda unit: unit.hp <= 0)
```

- A list works like a `list` and a map like a `dict`, in the order of its keys. Keys are `int`, enums, `str`, or a tuple for a
  record. In a loop over a list, remove with `remove_if()`; the keys of a map can be removed while you go over them.
- A record is set from a dict or another record, a list from anything one can loop over. A `dict` of several fields replaces the
  whole record.
- A text is a copy: `k.title += "."` writes all of it again.
- `xbuffer.to_python(view)` makes dicts, lists and numbers that do not depend on the message. `==` compares the content.
- **A view is a place, not a value.** `a[0], a[1] = a[1], a[0]` does not swap two records: after the first assignment both are
  the same. Take `xbuffer.to_python()` of one first.

## 4. Many values at once: NumPy

`list.numpy()` gives the elements as an array, without a copy, with a named field for each field of a record. Strings, lists and
maps are left out.

```python
units = world.root.units.numpy()
units["hp"][units["owner"] == 3] -= 10
del units                                       # or the message cannot be sent
```

As long as an array, or a part of one, is alive, calls for the whole message raise `BufferError`, and so does adding to that list
and removing from it. `world.root.units.numpy()["hp"] += 1` in one line leaves nothing behind. For a map `keys, values =
m.numpy()`, if its values are numbers or records of up to 32 bytes without strings, lists and maps. To write many new values,
use `resize()` and then the array.

## 5. When views end

The rule is that of C++ ([docs/API.md](../docs/API.md#when-references-end)):

1. **A call for the whole message ends all views**: `borrow`, `tidy`, `clear`, `reserve`, `copy_from`, `load`, `prepare`,
   `commit` and `close`. `pack` does not. Take them from `root` again.
2. **An element ends when its own list or map takes it away or has to move it**: when elements in front of it come or go, or the
   list has to grow. Views of everything else stay.

A view that has ended by rule 1 always raises `ReferenceError`. One that has ended by rule 2 raises it with
[checks](#8-errors-checks-and-speed); otherwise it reads and writes what lies there now.

## 6. Send and receive

| Call | What it gives | For |
| --- | --- | --- |
| `buffer.pack()` | `bytes` of the compact form: the smallest | players, storage, everybody who does not trust the sender |
| `buffer.borrow()` | a `memoryview` of the message as it lies in memory, valid until its next change | receivers that trust the sender |

A program that only packs calls `tidy()` once after each round of changes: it takes out what was removed.

`load()` checks every byte and takes only the compact form. With `trusted=True` it looks at the header, for your own servers. A
message that is refused raises `xbuffer.Error`, whose `code` is the name of the error in C++, and changes nothing. `limit=` is
the largest one that is taken. To save a copy, let the network write into the buffer:

```python
socket.recv_into(buffer.prepare(size, limit=1 << 20), size, MSG_WAITALL)
buffer.commit()
```

`WorldView(limit=1 << 20)` limits what is sent: `borrow()` and `pack()` raise `OverLimit`, with the bytes in its `message`.

`xbuffer.hello(WorldView, PlayerState)` is what `handshake_hello<>()` sends in C++, and `check_hello(theirs, WorldView,
PlayerState)` gives the names of the messages that the two programs cannot exchange.

## 7. One message with C++

Python in the process of a C++ program, or a C++ library in Python, can work on one message: no copy, and nothing to synchronize
([example](examples/shared.py)). The side that makes the message owns it:

| Made by | The other side |
| --- | --- |
| C++: `xbuffer::XShared<WorldView> world;` | `WorldView.attach(address)` with `world.address()` |
| Python: `buffer = WorldView()` | `xbuffer::XBuffer<WorldView>::from(address)` with `buffer.address`; null if it is not that message |

- **One thread at a time changes it**, Python and C++ together. Load your C++ library with `ctypes.PyDLL`, which keeps other
  threads of Python waiting, or use a lock.
- **Section 5 is the only rule**, whichever side does it. After `borrow()` in C++ the views of Python raise. C++ does not know of
  the arrays of NumPy: let go of them before it changes the list or calls something for the whole message.
- When the owner gives the message back, everything on the other side raises.

## 8. Errors, checks and speed

- Wrong use raises what Python raises for its own types: `IndexError`, `KeyError`, `TypeError`, `OverflowError`; `ReferenceError`
  for a view that has ended, `ValueError` for a buffer that is closed, `BufferError` for memory that is in use, `RuntimeError` in
  a loop over a list or a map that has changed.
- The memory is given back when the buffer, its views and its arrays are gone, or with `close()` or `with`.
- `python -X dev` or `xbuffer.enable_checks()` finds views that have ended by rule 2, also when C++ has ended them. Do not
  measure with it.
- To take an element and read a field takes about 15 times as long as with a `dict`, and a pass through a list with NumPy a
  hundredth of a loop: go through arrays for much data. Sending and receiving run in the native library.

Not there yet: deltas and transactions, for which the native library already has the calls. There are no fixed messages.

## Work on it

The Python code does what is a few steps: to find a view, to read and write numbers and texts. For the rest it calls the native
library with `ctypes`, through the interface of C# ([`xbuffer_core.h`](../csharp/native/xbuffer_core.h)); raise `INTERFACE` in
[`_native.py`](xbuffer/_native.py) with it. No C++ or C# file knows of Python, except the generator,
[`xbuffer/ext/python.hpp`](../include/xbuffer/ext/python.hpp).

CTest runs the tests and the examples (`ctest -L python`). `tests/test_same.py` makes the same random changes in Python, in C++,
and by both in turn on one message, and compares the bytes; `XBUFFER_SEEDS="FIRST COUNT STEPS"` says how many.
`test_python_generator --write` writes the committed modules again. By hand:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build
export PYTHONPATH=python XBUFFER_CORE=build/csharp/tests/lib/libxbuffer_core.so
python3 python/tests/test_use.py
```

For AddressSanitizer build with GCC and `-fsanitize=address`, and set
`LD_PRELOAD="$(g++ -print-file-name=libasan.so) $(g++ -print-file-name=libstdc++.so)"`, `ASAN_OPTIONS=detect_leaks=0` and
`PYTHONMALLOC=malloc`.
