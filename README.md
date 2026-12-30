# XBuffer

**3.0.0-alpha.1** · C++20 / C++26 · header-only · C# and Python · 64- and 32-bit little-endian hosts

Structs with strings, lists and maps live in one block of memory. **The buffer is the message:** change the data in place, send
the bytes, and the receiver reads and changes them where they are. No serialization, no IDL. For programs that share the same C++
types and pass state between processes and machines: server to server, and between Linux servers and Windows, macOS, iOS and
Android clients. C# and Python work on the same memory as C++, field by field and without a copy, also on one message together in
one process. Bytes that come from players are checked before anything uses them. Not sure it fits? See
[Does it fit?](docs/GUIDE.md#does-it-fit)

```cpp
#include <xbuffer/xbuffer.hpp>
using namespace xbuffer;

struct Unit { std::uint32_t id; std::int32_t health; XString name; };
struct World { std::uint64_t tick; XVector<Unit> units; XSpare<16> spare; };    // spare: room for later fields
XBUFFER_RECORD(Unit, id, health, name)
XBUFFER_RECORD(World, tick, units, spare)
XBUFFER_MESSAGE(World, "game.World")

int main() {
    XBuffer<World> world;
    world->tick = 1;                                        // numbers are plain fields
    Unit& unit = world[world->units].emplace_back();        // strings, lists and maps go through the buffer
    unit.id = 7;
    unit.health = 100;
    world[unit.name] = "Archer";

    std::string message;
    if (!world.pack(message)) return 1;                     // these bytes are the message

    const XReceiver<XLink::untrusted> receiver(1 << 20);    // checks every byte, takes at most 1 MB
    XBuffer<World> received;
    if (!receiver.load(received, message)) return 1;        // nothing is decoded
    Unit& archer = received[received->units][0];
    archer.health -= 10;                                    // changed in place, ready to send again
    received[archer.name] = "Elite Archer";
    return 0;
}
```

The same message in C#, with code that a small C++ program writes from the types:

```csharp
using var world = new XBuffer<World>();
if (receiver.Load(world, message) != XError.Ok) return;
World w = world.Root;
w.tick += 1;                                                // fields are references into the message
w.units[0].health -= 10;
w.units[0].name.Set("Elite Archer");
socket.Send(world.Pack());
```

And in Python:

```python
world = messages.World()
world.load(message)
world.root.units[0].name = "Elite Archer"
world.root.units.numpy()["health"] -= 10                    # all units at once, without a copy
socket.send(world.pack())
```

## Which version is this

This branch, `v3/handle`, is one of two versions that are developed side by side. In a message of this one a string, a list or a
map is a handle, an offset from the beginning of the message. That lets C# change a message as directly as C++ does, and it is
made for programs whose rules are written in C# on top of a C++ core. In the version on
[`v3/native`](https://github.com/ximicpp/XBuffer/tree/v3/native) they are C++ objects with functions of their own, and it also
runs on big-endian hosts. Both take the same type declarations. Their messages are different, and neither reads those of the
other.

**The releases up to 2.5.0, and `xbuffer` in vcpkg, are the library before these two**, with another interface and other messages
([CHANGELOG.md](CHANGELOG.md)).

## Performance

Against 2.x, on x86-64 in the cloud, with GCC and Clang (time of this version divided by that of 2.x, less is better):

| | |
| --- | --- |
| Fill, change, send and receive whole messages | 0.65 to 1.0 |
| Change one thing in a message | 0.2 to 0.85 |
| Take records out, sort and move them | 0.05 to 0.8 |
| Transactions and deltas | most 0.3 to 0.9, all up to 1.05 |
| Walks through some maps, lists of a few numbers that grow one by one, comparing short texts | up to 1.55, tenths of a nanosecond for each element |
| A strategy game server, 15 cells ([bench/slg](bench/slg)) | up to 1.19, seven of them above 1.05 |

- **What it costs**: messages are larger than those of formats that encode, because they are the memory of an object. A buffer has
  328 bytes besides its content.
- In a server that mostly passes whole messages on, the sockets take most of the time, and the versions differ by a tenth.

How this was measured, and what is slower: [DESIGN.md](docs/DESIGN.md#11-speed), with a limit for each operation in
[limits.toml](bench/core/limits.toml). This version has not been measured on an Apple M4 yet; the numbers against other libraries
in [PERFORMANCE.md](docs/PERFORMANCE.md) are those of `v3/native`.

## Use it

Put `include/` on the include path, or use CMake:

```cmake
include(FetchContent)
FetchContent_Declare(xbuffer URL https://github.com/ximicpp/XBuffer/archive/refs/heads/v3/handle.tar.gz)
FetchContent_MakeAvailable(xbuffer)
target_link_libraries(my_app PRIVATE XBuffer::core)
```

It needs GCC 13, Clang 18, Apple clang 21 or MSVC 19.44, and no other library. With C++26 reflection the `XBUFFER_RECORD` lines
are not needed. The core has the containers, sending and receiving. Everything else is an extension with a header and a target of
its own: deltas, transactions, handshake, later versions of a type, fixed messages, C#, Python. C# needs .NET 11, Python 3.11, and
both the native library that [`csharp/native`](csharp/native) builds.

## Documents

- **Use it:** [guide](docs/GUIDE.md) · [examples](examples) · [C#](docs/CSHARP.md) and [Python](python/README.md) (experimental) ·
  [build and platforms](docs/BUILD.md) · [deployment](docs/DEPLOYMENT.md)
- **Look it up:** [interface](docs/API.md) · [message format](docs/FORMAT.md) · [type fingerprint](docs/FINGERPRINT.md) ·
  [performance](docs/PERFORMANCE.md)
- **Work on it:** [design](docs/DESIGN.md) · [contributing](CONTRIBUTING.md) · [security](SECURITY.md) · [changelog](CHANGELOG.md)

License: [LICENSE](LICENSE).
