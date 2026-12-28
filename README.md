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

A realistic character of a role-playing game (`RichCharacter`, 12 KB, 4 levels deep, 373 containers and strings), Linux x86-64,
GCC 16.2 `-O3`, medians of 9 processes ([method](bench/README.md#cppcon2024), [all numbers](docs/PERFORMANCE.md)):

| Library | Send + receive, trusted (ns) | Receive, change, send (ns) | Every receiver checks: reused / new (ns) | Read and write in place (ns) |
| --- | ---: | ---: | ---: | ---: |
| **XBuffer** | **477** | **602** | **2,502** / **2,767** | **140** |
| cista offset | 6,340 *(13x)* | 7,685 *(13x)* | 23,889 / 22,095 *(9.5x / 8.0x)* | 394 |
| cista raw | 6,651 *(14x)* | 7,824 *(13x)* | 22,596 / 20,840 *(9.0x / 7.5x)* | 349 |
| zpp::bits | 6,935 *(15x)* | 7,855 *(13x)* | 6,935 / 20,407 *(2.8x / 7.4x)* | 345\* |
| Cap'n Proto | 19,824 *(42x)* | 20,882 *(35x)* | 19,824 / 35,291 *(7.9x / 13x)* | 345\* |
| FlatBuffers | 20,725 *(43x)* | 21,399 *(36x)* | 24,719 / 35,312 *(9.9x / 13x)* | 345\* |
| MessagePack | 29,021 *(61x)* | 29,786 *(49x)* | 29,021 / 40,233 *(12x / 15x)* | 345\* |
| Protocol Buffers | 61,676 *(129x)* | 60,835 *(101x)* | 61,676 / 84,003 *(25x / 30x)* | 331 |

\* On `std` containers, which these libraries decode into.

**Why the gap grows:** the time of XBuffer follows the bytes, that of the others the objects. The same 3 KB as a flat struct takes
XBuffer 75 ns, and in 107 containers 106 ns; zpp::bits goes from 444 to 1,095 ns, FlatBuffers from 767 to 4,376.

- **Strategy game server** (battles, migrations, logins, what changes in the view of each client): faster than zpp::bits and cista
  in 14 of 15 cells, as fast in the other one, with as much memory as Protocol Buffers.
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
its own: deltas, transactions, handshake, later versions of a type, fixed messages, C#.

**The releases up to 2.5.0, and `xbuffer` in vcpkg, are the library before this one**, with another interface and other messages
([CHANGELOG.md](CHANGELOG.md)).

## Documents

- **Use it:** [guide](docs/GUIDE.md) · [examples](examples) · [build and platforms](docs/BUILD.md) ·
  [deployment](docs/DEPLOYMENT.md) · [C#](docs/CSHARP.md) (experimental)
- **Look it up:** [interface](docs/API.md) · [message format](docs/FORMAT.md) · [type fingerprint](docs/FINGERPRINT.md) ·
  [performance](docs/PERFORMANCE.md)
- **Work on it:** [contributing](CONTRIBUTING.md) · [security](SECURITY.md) · [changelog](CHANGELOG.md)

License: [LICENSE](LICENSE).
