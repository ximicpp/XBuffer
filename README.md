# XBuffer

**3.0.0-alpha.1** · C++20 / C++26 · header-only · 64- and 32-bit, little- and big-endian

C++ structs with strings, lists and maps live in one block of memory. **The buffer is the message:** change the data in place,
send the bytes, and the receiver reads and changes them where they are. No serialization, no IDL. For C++ programs that share the
same types and pass state between processes and machines: server to server, and between Linux servers and Windows, macOS, iOS and
Android clients. Bytes that come from players are checked before anything uses them. Not sure it fits? See
[Does it fit?](docs/GUIDE.md#does-it-fit)

```cpp
#include <xbuffer/xbuffer.hpp>
using namespace xbuffer;

struct Unit { std::uint32_t id; std::int32_t health; XString name; };
struct World { std::uint64_t tick; XVector<Unit> units; XSpare<12> spare; };    // spare: room for later fields
XBUFFER_RECORD(Unit, id, health, name)
XBUFFER_RECORD(World, tick, units, spare)
XBUFFER_MESSAGE(World, "game.World")

int main() {
    XBuffer<World> world;
    XStatus status = world.edit([](World& w) {              // plain C++ references
        Unit& unit = w.units.emplace_back();
        unit.id = 1;
        unit.health = 100;
        unit.name = "Archer";
    });

    std::string message;
    if (!status || !world.pack(message)) return 1;          // these bytes are the message

    const XReceiver<XLink::untrusted> receiver(1 << 20);    // checks every byte, takes at most 1 MB
    XBuffer<World> received;
    status = receiver.load(received, message);              // nothing is decoded
    if (!status) return 1;
    status = received.edit([](World& w) {                   // changed in place, ready to send again
        w.units[0].health -= 10;
        w.units[0].name = "Elite Archer";
    });
    return status ? 0 : 1;
}
```

## Performance

A realistic character of a role-playing game (`RichCharacter`, 12 KB, 4 levels deep, 373 containers and strings) on an Apple M4,
Apple clang 21 `-O3`, medians of 9 processes ([method](bench/README.md#cppcon2024), [all numbers](docs/PERFORMANCE.md)):

| Library | Send + receive, trusted (ns) | Receive, change, send (ns) | Every receiver checks: reused / new (ns) | Read and write in place (ns) |
| --- | ---: | ---: | ---: | ---: |
| **XBuffer** | **441** | **522** | **2,211** / **2,403** | **77** |
| cista offset | 4,424 *(10x)* | 5,076 *(9.7x)* | 13,986 / 13,429 *(6.3x / 5.6x)* | 380 |
| cista raw | 4,754 *(11x)* | 5,272 *(10x)* | 13,525 / 13,021 *(6.1x / 5.4x)* | 302 |
| zpp::bits | 6,684 *(15x)* | 5,426 *(10x)* | 6,684 / 8,824 *(3.0x / 3.7x)* | 257\* |
| Cap'n Proto | 8,500 *(19x)* | 8,800 *(17x)* | 8,500 / 13,122 *(3.8x / 5.5x)* | 257\* |
| FlatBuffers | 11,321 *(26x)* | 11,686 *(22x)* | 12,969 / 16,494 *(5.9x / 6.9x)* | 257\* |
| MessagePack | 19,359 *(44x)* | 19,713 *(38x)* | 19,359 / 24,139 *(8.8x / 10x)* | 257\* |
| Protocol Buffers | 29,997 *(68x)* | 29,866 *(57x)* | 29,997 / 36,221 *(14x / 15x)* | 261 |

\* On `std` containers, which these libraries decode into.

**What is timed, and where the gap comes from:** sending goes from the object that a program reads and changes to bytes, receiving
from the bytes to such an object. The object of XBuffer is its message, so both only copy bytes. cista, the closest, receives in the
same way and a little faster, 262 ns against 310, but it has to encode its object before sending: 4,111 ns against 257. The others
encode and decode.

- **Strategy game server** (battles, migrations, logins, what changes in the view of each client): faster than zpp::bits and cista
  in all 15 cells, with 1.01 to 1.07 times the memory of Protocol Buffers, the most frugal one.
- **What it costs**: messages are larger, 1.4 to 1.6 times those of zpp::bits for this character, 1.1 to 1.15 times after zstd.

## Use it

Put `include/` on the include path, or use CMake:

```cmake
include(FetchContent)
FetchContent_Declare(xbuffer URL https://github.com/ximicpp/XBuffer/archive/refs/heads/main.tar.gz)
FetchContent_MakeAvailable(xbuffer)
target_link_libraries(my_app PRIVATE XBuffer::core)
```

It needs GCC 13, Clang 18, Apple clang 21 or MSVC 19.44, and no other library. With C++26 reflection the `XBUFFER_RECORD` lines
are not needed. The core has the containers, sending and receiving. Everything else is an extension with a header and a target of
its own: deltas, transactions, handshake, later versions of a type, fixed messages, C#, Python.

**The releases up to 2.5.0, and `xbuffer` in vcpkg, are the library before this one**, with another interface and other messages
([CHANGELOG.md](CHANGELOG.md)).

## Documents

- **Use it:** [guide](docs/GUIDE.md) · [examples](examples) · [build and platforms](docs/BUILD.md) ·
  [deployment](docs/DEPLOYMENT.md) · [C#](docs/CSHARP.md) and [Python](python/README.md) (experimental)
- **Look it up:** [interface](docs/API.md) · [message format](docs/FORMAT.md) · [type fingerprint](docs/FINGERPRINT.md) ·
  [performance](docs/PERFORMANCE.md)
- **Work on it:** [contributing](CONTRIBUTING.md) · [security](SECURITY.md) · [changelog](CHANGELOG.md)

License: [LICENSE](LICENSE).
