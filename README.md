# XBuffer

**2.5.0** · C++20 / C++26 · header-only · little-endian, 64- and 32-bit (big-endian hosts: [opt-in extension](contrib/portable/README.md))

C++ structs, strings, vectors and maps live in one buffer that uses relative offsets.
**The buffer is the message:** change the data in place, send the bytes, and the receiver
uses and changes them directly. No serialization, no IDL. For C++ programs that share the same
types and pass state between processes and machines: server to server, and between Linux servers and
Windows, macOS, iOS and Android clients. Receivers validate bytes they do not trust before using them.
Not sure it fits? See [Does it fit?](docs/GETTING_STARTED.md#1-does-it-fit)

```cpp
struct Unit { std::uint32_t id; std::int32_t hp; XString name; XSpare<8> spare{}; }; // spare: optional future fields
XBUFFER_RECORD(Unit, id, hp, name, spare)
struct World { std::uint64_t tick; XVector<Unit> units; XSpare<16> spare{}; };
XBUFFER_RECORD(World, tick, units, spare)
XBUFFER_REGISTER_SCHEMA_NAME(World, "game.World")

auto world = XBuffer<World>::create(4096); // 4096 B to start, not a limit: grows (default cap 64 MiB)
auto u = world.root().units().emplace_back();   // change in place
u.id() = 1; u.hp() = 100; u.name() = "Archer";
std::string wire;
world.save_verified_into(wire);                 // the bytes are the message

auto recv = XBuffer<World>::load(wire);    // receiver validates and uses directly
recv.root().units()[0].hp() = 90;               // still mutable in place, ready to send again
recv.root().units()[0].name() = "Elite Archer";
```

## Performance

Realistic RPG character (`RichCharacter`, ~12 KB, depth 4, 373 containers/strings),
x86-64 Linux, GCC 16.2 `-O3`, 9 processes ([method](bench/README.md#cppcon2024),
[all numbers](docs/PERFORMANCE.md)):

| Library | Send + recv, trusted (ns) | Hop: recv→edit→send (ns) | Equal-check: varied / fresh (ns) | In-place R/W (ns) |
| --- | ---: | ---: | ---: | ---: |
| **XBuffer** | **1,027** | **1,818** | **3,201** / **3,418** | **509** |
| cista offset | 11,250 *(11x)* | 13,451 *(7.4x)* | 46,404 / 44,202 *(14.5x / 13x)* | 836 |
| cista raw | 12,045 *(12x)* | 13,790 *(7.6x)* | 41,808 / 38,627 *(13x / 11x)* | 721 |
| zpp::bits | 14,143 *(14x)* | 15,429 *(8.5x)* | 14,143 / 36,971 *(4.4x / 11x)* | 657\* |
| Cap'n Proto | 33,191 *(32x)* | 35,113 *(19x)* | 33,191 / 62,310 *(10x / 18x)* | 657\* |
| FlatBuffers | 36,135 *(35x)* | 37,633 *(21x)* | 45,277 / 66,847 *(14x / 20x)* | 657\* |
| MessagePack | 55,891 *(54x)* | 60,636 *(33x)* | 55,891 / 76,421 *(17x / 22x)* | 657\* |
| Protocol Buffers | 108,441 *(106x)* | 103,785 *(57x)* | 108,441 / 150,721 *(34x / 44x)* | 606 |

Single default XBuffer layout (`save_compact()` / `slack_div = 8`; exact-reserved buffers reach
**942 ns** varied / **1,157 ns** fresh, up to **130x**). \* Shared `std` container model
(`FlatBuffers` and `Cap'n Proto` unpack to mutate variable-length fields).

**Why the gap grows (`O(bytes)` vs `O(objects)`):** holding payload size fixed inside L1d
(`Flat-3KB → Rich-3KB`), XBuffer scales only with bytes (`124 → 165 ns`), while `zpp::bits`
widens to **12x–39x** and `FlatBuffers` to **46x–57x**.

**Other workloads:**

- **Flat `Character` of the CppCon 2024 talk (~3 KB)**: **121 ns** against 775 to 18,840 ns; with the full check 386 ns.
- **Read-only `view` (~12 KB)**: **249 ns** trusted, 1,591 ns with the bounds check, against 10,017 to 43,395 ns.
- **Strategy game server**: 17 wins, 2 ties and 0 losses in 19 cells, with the least memory (538 MiB, 0.92x Protobuf).
- **Limits**: the full check of messages below 78 bytes is slightly slower (1.07x at 68 bytes), and the wire is 1.1 to
  1.45 times that of zpp::bits (1.00 to 1.12 after zstd).

## Use it

The library is header-only: put this directory on the include path, or use CMake:

```cmake
include(FetchContent)
FetchContent_Declare(xbuffer
    URL https://github.com/ximicpp/XBuffer/archive/refs/tags/v2.5.0.tar.gz)
set(XBUFFER_CXX_STANDARD 20 CACHE STRING "" FORCE) # zero external deps: GCC 13+, Clang 18+, Apple Clang 21+, MSVC 19.44+
FetchContent_MakeAvailable(xbuffer)
target_link_libraries(my_app PRIVATE XBuffer::xbuffer)
```

With [vcpkg](https://vcpkg.io/en/package/xbuffer): `vcpkg install xbuffer` (or add `"xbuffer"` to the
`dependencies` of your `vcpkg.json`), then:

```cmake
find_package(XBuffer CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE XBuffer::xbuffer)
```

The vcpkg registry has **2.1.1**; this page describes 2.5.0, and later versions fixed defects of 2.1.1
([CHANGELOG.md](CHANGELOG.md)). Use the archive above for the current version.

C++20 and C++23 builds need only the standard library and one `XBUFFER_RECORD` line per struct. C++26 reflection builds need no
such line: use GCC 16+ or the P2996 Clang and `XBUFFER_CXX_STANDARD=26`.

## Documents

- **Use it:** [getting started](docs/GETTING_STARTED.md) · [user guide](docs/USER_GUIDE.md) ·
  [schema evolution](docs/SCHEMA_EVOLUTION.md) · [delta sync](docs/DELTA_SYNC.md) · [shared deltas](docs/SHARED_DELTA.md) ·
  [C#](docs/CSHARP.md) (experimental)
- **Run it:** [build and platforms](docs/BUILD_AND_PLATFORMS.md) · [deployment](docs/DEPLOYMENT.md) ·
  [threat model](docs/V2_THREAT_MODEL.md)
- **Reference:** [performance](docs/PERFORMANCE.md) · [wire format](docs/WIRE_FORMAT.md) · [changelog](CHANGELOG.md) ·
  [contributing](CONTRIBUTING.md)

License: [LICENSE](LICENSE).
