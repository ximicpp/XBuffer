# Seeing XBuffer values in a debugger

A container head holds an offset, a size and a capacity, so a debugger shows three numbers where the
program sees a string or a vector. These files teach it the rest:

| Debugger | File | Load it |
| --- | --- | --- |
| gdb | `xbuffer_gdb.py` | `source <path>/xbuffer_gdb.py`; the same line in `~/.gdbinit` for every session |
| lldb, Xcode | `xbuffer_lldb.py` | `command script import <path>/xbuffer_lldb.py`; the same line in `~/.lldbinit` |
| Visual Studio, WinDbg | `xbuffer.natvis` | Add the file to the project, or copy it to `Documents\Visual Studio <version>\Visualizers`; in WinDbg and cdb `.nvload <path>\xbuffer.natvis` |

```text
(gdb) print w.items
$1 = XVector of size 2 = {{id = 10, name = "sword"}, {id = 0, name = "a shield with a longer name"}}
(gdb) print buffer
$2 = XBuffer, ok, 5752 bytes = {root = {id = 1, name = "a name that is long enough", ...}}
```

- **Shown:** the text of an `XString`; the elements of an `XVector`, `XSet` and `XMap`; the value an
  `XOptional` or `XVariant` holds; the root of an `XBuffer<T>`, with `ok` or its error; what a proxy
  (`XRef`) names now, or that it is stale. A proxy found by key shows `by key`. The natvis file
  follows a proxy to the root and to a field of the root only, and an `XVariant` up to its fourth
  alternative; the others show their members.
- **Damaged content:** the size, the capacity and the offset are checked before anything is read
  through them (`corrupt: ...`), and a debugger never lists more elements than its own limit
  (`set print elements` in gdb, `target.max-children-count` in lldb).
- They only read memory and call nothing in the program: they work on a core dump, and need the
  program's debug information (`-g`, `/Zi`). Little-endian hosts.

They use the names of private members, so take them from the same version as the headers.
`cmake --install` puts them in `share/XBuffer/debugger`. `tests/debugger` compares what each debugger
prints.
