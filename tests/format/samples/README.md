# Messages of format version 1

The library wrote these files on x86-64 when the [format](../../../docs/rewrite/FORMAT.md) was frozen. Every later version has to
read them, on every platform and in every language. [test_samples](../../public/test_samples.cpp) does that in C++, and compares
the content with a model and with what [checker.hpp](../checker.hpp) finds, which shares no code with the library.
[Samples.cs](../../../csharp/tests/Samples.cs) does it in C#, from the text files alone. The types are in
[samples.hpp](../../public/samples.hpp), as C++ structs and in the short form that the text files use.

| Files | What they are | A later version |
| --- | --- | --- |
| `*.packed` | compact messages | reads them, and writes the same bytes for the same content |
| `*.fixed` | fixed messages | reads them, and writes the same bytes for the same content |
| `program.hello` | the hello of a program with four messages | writes the same bytes |
| `town.image`, `town.marked` | images, as `borrow()` gives them | reads them, and packs them to `town.packed` |
| `town.foreign` | an image with this content that this library would not write | the same |
| `town1.delta` to `town9.delta` | the frames for one receiver, in this order | reads them; the image after frame N packs to `townN.packed` |
| `*.txt` | the type in the first line and the content in the second; in `program.txt` the four types | |

- `kinds`: every kind of field, with negative and large numbers, texts around the length that fits into a head, and keys whose order
  is easy to get wrong. `empty`: a new message of the same type; only `number` has a default that is not 0.
- `padding`: a record with bytes between its fields. They are `a5` here, and no receiver looks at them.
- `player1`, `player2`, `player3`: three versions of one record, each written by a program with that version. Each version reads
  all three.
- `town`: a message after 60 changes. Its images have free blocks in chains, blocks with room, three maps whose signposts are in
  use, and one with place for signposts that it does not need yet. `town.marked` comes from a program whose type is marked for
  players, so what is not in use is 0. `town.foreign` was written by [any_image.hpp](../any_image.hpp) later, on 2026-12-27: blocks
  and entries of maps in any order, short texts in blocks of their own, and random bytes wherever the format says nothing.
- `hit`, `move1`, `move2`: fixed messages, the last two from two versions of one record.
- `program.hello`: the types of `player3`, `town`, `move2` and `hit`. The first and the third have added fields.
- The frames: the whole content; numbers in place; a larger message in which many distances change their sign, and another one, so
  that all five masks with inverted bytes occur; a map that begins to use its signposts; a smaller message; a frame without a
  change; the whole content in a new stream; and changes in many places.

**A file that is here does not change any more** as long as the version of the format is 1. For a new kind of field or another
case add its type and content to `samples.hpp` and `test_samples.cpp`, let `test_samples DIRECTORY --write` write all files into an
empty directory, and copy only the new ones.
