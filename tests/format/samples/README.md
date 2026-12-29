# Messages of format version 1

The library writes these files. They can still change until the [format](../../../docs/FORMAT.md) is frozen, which is at the end of
the [plan](../../../docs/DESIGN.md#13-the-plan). From then on every later version has to read them, on every platform and in every
language. [test_samples](../../public/test_samples.cpp) does that in C++, and compares the content with a model and with what
[checker.hpp](../checker.hpp) finds, which shares no code with the library. [Samples.cs](../../../csharp/tests/Samples.cs) will do
it in C#, from the text files alone. The types are in [samples.hpp](../../public/samples.hpp), as C++ structs and in the short form
that the text files use.

| Files | What they are | A later version |
| --- | --- | --- |
| `*.packed` | compact messages | reads them, and writes the same bytes for the same content |
| `*.fixed` | fixed messages | reads them, and writes the same bytes for the same content |
| `program.hello` | the hello of a program with four messages | writes the same bytes |
| `town.image`, `town.marked` | images, as `borrow()` gives them | reads them, and packs them to `town.packed` |
| `town.foreign` | an image with this content that this library would not write | the same |
| `town1.delta` ... `town9.delta` | nine frames, for one receiver after the other | takes them |
| `town1.packed` ... `town9.packed` | the message that this receiver has after each of them, packed | packs it to the same bytes |
| `*.txt` | the type in the first line and the content in the second; in `program.txt` the four types | |

- `kinds`: every kind of field, with negative and large numbers, texts around the length that fits into a handle, and keys whose
  order is easy to get wrong. `empty`: a new message of the same type; only `number` has a default that is not 0.
- `padding`: a record with bytes between its fields. They are `a5` here, and no receiver looks at them.
- `player1`, `player2`, `player3`: three versions of one record, each written by a program with that version. Each version reads
  all three.
- `town`: a message after 60 changes. Its images have dead blocks, blocks with room, five maps with places, three of which use
  them, and holes between the values. `town.marked` comes from a program whose type is marked for players, so what is not in use is
  0; in `town.image` it is mostly `cd`, where a program would have what its heap gave it. `town.foreign` was written by
  [any_image.hpp](../any_image.hpp): blocks and values in any order, short texts in blocks of their own, and random bytes wherever
  the format says nothing.
- `town1` to `town9`: the frames of one sender while a town changes, two images of one size among them, and in frame 5 the first
  maps that use their places. Frame 1 is a whole one; frame 6 makes the image smaller, frame 7 says that nothing has changed, and
  frame 8 starts another stream with a whole frame, so a receiver can also begin there.
- `hit`, `move1`, `move2`: fixed messages, the last two from two versions of one record.
- `program.hello`: the types of `player3`, `town`, `move2` and `hit`. The first and the third have added fields.

**Once the format is frozen, a file that is here does not change any more** as long as its version is 1. For a new kind of field or
another case add its type and content to `samples.hpp` and `test_samples.cpp`, let `test_samples DIRECTORY --write` write all files
into an empty directory, and copy only the new ones.
