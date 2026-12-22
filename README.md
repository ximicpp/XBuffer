# XBuffer

**2.1.1** · C++20 / C++26 · header-only · little-endian, 64- and 32-bit (big-endian hosts: [opt-in extension](contrib/portable/README.md))

C++ structs, strings, vectors and maps live in one buffer that uses relative offsets.
**The buffer is the message:** change the data in place, send the bytes, and the receiver
uses and changes them directly. No serialization, no IDL. For C++ programs that share the same
types and pass state between processes and machines: server to server, and between Linux servers and
Windows, macOS, iOS and Android clients. Receivers validate bytes they do not trust before using them.
Not sure it fits? See [when to use XBuffer, and when not](docs/CHOOSING.md).

```cpp
struct Unit { std::uint32_t id; std::int32_t hp; XString name; XSpare<8> spare{}; }; // spare: optional future fields
XBUFFER_RECORD(Unit, id, hp, name, spare)
struct World { std::uint64_t tick; XVector<Unit> units; XSpare<16> spare{}; };
XBUFFER_RECORD(World, tick, units, spare)
XBUFFER_REGISTER_SCHEMA_NAME(World, "game.World")

auto world = XBuffer<World>::create(); // Stable, 4 MiB including the 64-byte host prefix
auto u = world.root().units().emplace_back();   // change in place
u.id() = 1; u.hp() = 100; u.name() = "Archer";
std::string wire;
world.save_verified_into(wire);                 // the bytes are the message

auto recv = XBuffer<World>::load(wire);    // receiver validates and uses directly
recv.root().units()[0].hp() = 90;               // still mutable in place, ready to send again
recv.root().units()[0].name() = "Elite Archer";
```

Use `root()` for routine access, `read()` and `edit()` for a batch of native
accesses within a callback, and `transact()` for rollback. Never retain a
borrow outside its callback. The advanced `plain_root()` leaves lifetime
management to the caller. The [access rules](docs/USER_GUIDE.md#35-choosing-an-access-method)
cover element movement, views, proxies and explicit limit increases.

When many small records coexist and their full arena fits a known bound,
use e.g. `XBuffer<World>::create(256, stable(960))`. On Windows x64 this
can fit four owners per 4 KiB page. The limit is real. A write past it
fails. With the default limit, Windows x64 can reserve 16 separate 4 MiB
ranges at once during a burst. For a fixed population, `reset()` starts a
new message while retaining each owner's pages. Reacquire handles after
reset. See [small-buffer measurements and tradeoffs](bench/varlen/G16_MEDIUM.md).

For a larger maximum use `XBuffer<World>::create(4096, stable((32u << 20) - 64))`
or explicitly call `set_maximum_capacity(bytes)` outside a borrow or
transaction. Successful increases invalidate all old handles including
proxies. Failure preserves them. See the [measurements](bench/varlen/G15.md).

## Performance

Realistic RPG character (`RichCharacter`, ~12 KB, depth 4, 373 containers/strings),
x86-64 Linux, GCC 16.2 `-O3`, 9 processes ([method](bench/cppcon2024/README.md),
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

**Across other workloads** ([docs/PERFORMANCE.md](docs/PERFORMANCE.md)):
- **Classic CppCon 2024 flat `Character` (~3 KB)**: **121 ns** vs `775–18,840 ns` (`6.4x–156x`);
  full check **386 ns** (`2.0x` `zpp::bits`) / **508 ns** fresh (`4.3x`); read/write **310 ns**
  (tuned `123 ns`, `cista raw` `122 ns`).
- **Read-only zero-copy `view` (`Rich-12KB`)**: **249 ns** trusted / **1,591 ns** bounds-checked
  vs `10,017–43,395 ns` (`Cap'n Proto`, `cista`, `FlatBuffers`).
- **SLG server scorecard & memory**: **17 wins, 2 ties, 0 losses** across 19 cells (deltas,
  shared viewports, uplink); lowest single-process RSS (**538 MiB**, `0.92x` Protobuf).
- **Size, churn & tradeoffs**: trusted wins from **68 B to 729 KB** and after **100k random
  edits**; only full validation below `78 B` is narrowly slower (`1.07x` at `68 B`), and
  uncompressed wire is `1.1–1.45x` `zpp::bits` (`1.00–1.12x` after zstd-3).

## Use it

**Try it in the browser:** [build, send, receive, change in place and send on in Compiler Explorer][try-online]
([source](examples/try_online.cpp); GCC 15, C++20). For a quick start without CMake, copy the
single header [`single_include/xbuffer_single.hpp`](single_include/xbuffer_single.hpp) into your project.

```cmake
include(FetchContent)
FetchContent_Declare(xbuffer
    URL https://github.com/ximicpp/XBuffer/archive/refs/tags/v2.1.1.tar.gz)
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

C++20 / C++23 uses only the C++ standard library (`XBUFFER_RECORD` per struct). For C++26
reflection (GCC 16+ or P2996 Clang, no `XBUFFER_RECORD` required), use the release archive
([xbuffer-2.1.1.tar.gz](https://github.com/ximicpp/XBuffer/releases/download/v2.1.1/xbuffer-2.1.1.tar.gz),
which bundles pinned dependencies) with `XBUFFER_CXX_STANDARD=26`.

Next: [GETTING_STARTED.md](docs/GETTING_STARTED.md) · [CHOOSING.md](docs/CHOOSING.md) ·
[HOW_IT_WORKS.md](docs/HOW_IT_WORKS.md) · [USER_GUIDE.md](docs/USER_GUIDE.md) ·
[BUILD_AND_PLATFORMS.md](docs/BUILD_AND_PLATFORMS.md) · [DEPLOYMENT.md](docs/DEPLOYMENT.md) ·
[PERFORMANCE.md](docs/PERFORMANCE.md) · [CHANGELOG.md](CHANGELOG.md)

License: [LICENSE](LICENSE).

[try-online]: https://godbolt.org/clientstate/eyJzZXNzaW9ucyI6IFt7ImlkIjogMSwgImxhbmd1YWdlIjogImMrKyIsICJzb3VyY2UiOiAiLy8gPT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PVxuLy8gWEJ1ZmZlciBpbiBvbmUgZmlsZTogYnVpbGQsIHNlbmQsIHJlY2VpdmUsIGNoYW5nZSBpbiBwbGFjZSwgc2VuZCBvbi5cbi8vIFRoZSBleGFtcGxlIGJlaGluZCB0aGUgXCJUcnkgaXQgb25saW5lXCIgbGluayBpbiBSRUFETUUubWQuIEl0IGluY2x1ZGVzIHRoZVxuLy8gc2luZ2xlLWhlYWRlciBidWlsZCAodG9vbHMvYW1hbGdhbWF0ZS5weSk7IHRoZSBvbmxpbmUgdmVyc2lvbiBpbmNsdWRlcyB0aGVcbi8vIHNhbWUgZmlsZSBieSBVUkwuIEJ1aWxkcyB3aXRoIEMrKzIwLCBDKysyMyBhbmQgQysrMjYuXG4vLyA9PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09XG5cbiNpbmNsdWRlIDxodHRwczovL3Jhdy5naXRodWJ1c2VyY29udGVudC5jb20veGltaWNwcC9YQnVmZmVyL3YyLjEuMS9zaW5nbGVfaW5jbHVkZS94YnVmZmVyX3NpbmdsZS5ocHA+XG5cbiNpbmNsdWRlIDxjc3RkaW50PlxuI2luY2x1ZGUgPGV4Y2VwdGlvbj5cbiNpbmNsdWRlIDxpb3N0cmVhbT5cbiNpbmNsdWRlIDxzdHJpbmc+XG5cbnVzaW5nIG5hbWVzcGFjZSB4YnVmZmVyO1xuXG5zdHJ1Y3QgVGFzayB7XG4gICAgc3RkOjp1aW50MzJfdCBpZHt9O1xuICAgIGJvb2wgZG9uZXt9O1xuICAgIFhTdHJpbmcgdGl0bGU7XG59O1xuWEJVRkZFUl9SRUNPUkQoVGFzaywgaWQsIGRvbmUsIHRpdGxlKVxuXG5zdHJ1Y3QgQm9hcmQge1xuICAgIHN0ZDo6dWludDY0X3QgdmVyc2lvbnt9O1xuICAgIFhWZWN0b3I8VGFzaz4gdGFza3M7XG59O1xuWEJVRkZFUl9SRUNPUkQoQm9hcmQsIHZlcnNpb24sIHRhc2tzKVxuWEJVRkZFUl9SRUdJU1RFUl9TQ0hFTUFfTkFNRShCb2FyZCwgXCJleGFtcGxlLkJvYXJkXCIpXG5cbnN0YXRpYyB2b2lkIHByaW50KGNvbnN0IGNoYXIqIHdobywgWEJ1ZmZlcjxCb2FyZD4mIGJ1ZmZlcikge1xuICAgIGJ1ZmZlci5yZWFkKFsmXShjb25zdCBCb2FyZCYgYm9hcmQpIHtcbiAgICAgICAgc3RkOjpjb3V0IDw8IHdobyA8PCBcIjogdmVyc2lvbiBcIiA8PCBib2FyZC52ZXJzaW9uIDw8IFwiXFxuXCI7XG4gICAgICAgIGZvciAoY29uc3QgVGFzayYgdGFzayA6IGJvYXJkLnRhc2tzKVxuICAgICAgICAgICAgc3RkOjpjb3V0IDw8IFwiICAjXCIgPDwgdGFzay5pZCA8PCAodGFzay5kb25lID8gXCIgW3hdIFwiIDogXCIgWyBdIFwiKVxuICAgICAgICAgICAgICAgICAgICAgIDw8IHN0ZDo6c3RyaW5nKHRhc2sudGl0bGUudmlldygpKSA8PCBcIlxcblwiO1xuICAgIH0pO1xufVxuXG5pbnQgbWFpbigpIHtcbiAgICAvLyAxLiBTZW5kZXI6IGJ1aWxkIHRoZSBzdGF0ZSBkaXJlY3RseSBpbiB0aGUgYnVmZmVyLlxuICAgIGF1dG8gc2VuZGVyID0gWEJ1ZmZlcjxCb2FyZD46OmNyZWF0ZSgxMDI0KTtcbiAgICBhdXRvIGJvYXJkID0gc2VuZGVyLnJvb3QoKTtcbiAgICBib2FyZC52ZXJzaW9uKCkgPSAxO1xuICAgIGZvciAoc3RkOjp1aW50MzJfdCBpZCA6IHsxdSwgMnV9KSB7XG4gICAgICAgIGF1dG8gdGFzayA9IGJvYXJkLnRhc2tzKCkuZW1wbGFjZV9iYWNrKCk7XG4gICAgICAgIHRhc2suaWQoKSA9IGlkO1xuICAgICAgICB0YXNrLnRpdGxlKCkgPSBpZCA9PSAxID8gXCJXcml0ZSBkb2NzXCIgOiBcIlNoaXBcIjtcbiAgICB9XG4gICAgc3RkOjpzdHJpbmcgd2lyZTtcbiAgICBzZW5kZXIuc2F2ZV92ZXJpZmllZF9pbnRvKHdpcmUpOyAgICAgICAgICAgICAgLy8gdGhlIGJ1ZmZlciBieXRlcyBhcmUgdGhlIG1lc3NhZ2VcbiAgICBzdGQ6OmNvdXQgPDwgXCJzZW50IFwiIDw8IHdpcmUuc2l6ZSgpIDw8IFwiIGJ5dGVzXFxuXCI7XG5cbiAgICAvLyAyLiBSZWNlaXZlcjogdmFsaWRhdGUgdGhlIGJ5dGVzLCB0aGVuIHVzZSBhbmQgY2hhbmdlIHRoZW0gaW4gcGxhY2UsXG4gICAgLy8gICAgaW5jbHVkaW5nIGdyb3dpbmcgYSBzdHJpbmcgYW5kIGFwcGVuZGluZyB0byBhIHZlY3Rvci5cbiAgICBhdXRvIHJlY2VpdmVyID0gWEJ1ZmZlcjxCb2FyZD46OmxvYWQod2lyZSk7XG4gICAgYXV0byByZWNlaXZlZCA9IHJlY2VpdmVyLnJvb3QoKTtcbiAgICByZWNlaXZlZC50YXNrcygpWzBdLmRvbmUoKSA9IHRydWU7XG4gICAgcmVjZWl2ZWQudGFza3MoKVsxXS50aXRsZSgpID0gXCJTaGlwIHRoZSByZWxlYXNlIHRvIGV2ZXJ5IHBsYXRmb3JtXCI7XG4gICAgYXV0byBleHRyYSA9IHJlY2VpdmVkLnRhc2tzKCkuZW1wbGFjZV9iYWNrKCk7XG4gICAgZXh0cmEuaWQoKSA9IDM7XG4gICAgZXh0cmEudGl0bGUoKSA9IFwiV3JpdGUgdGhlIGFubm91bmNlbWVudFwiO1xuICAgIHJlY2VpdmVkLnZlcnNpb24oKSA9IDI7XG4gICAgcHJpbnQoXCJyZWNlaXZlclwiLCByZWNlaXZlcik7XG5cbiAgICAvLyAzLiBGb3J3YXJkIHRoZSBzYW1lIGJ1ZmZlcjogbm8gZGVjb2RlLCBubyByZS1lbmNvZGUuXG4gICAgc3RkOjpzdHJpbmcgZm9yd2FyZGVkO1xuICAgIHJlY2VpdmVyLnNhdmVfdmVyaWZpZWRfaW50byhmb3J3YXJkZWQpO1xuICAgIGF1dG8gbmV4dF9ob3AgPSBYQnVmZmVyPEJvYXJkPjo6bG9hZChmb3J3YXJkZWQpO1xuICAgIHByaW50KFwibmV4dCBob3BcIiwgbmV4dF9ob3ApO1xuXG4gICAgLy8gNC4gQnl0ZXMgdGhhdCBmYWlsIHZhbGlkYXRpb24gYXJlIHJlZnVzZWQgYmVmb3JlIGFueXRoaW5nIHJlYWRzIHRoZW0uXG4gICAgc3RkOjpzdHJpbmcgYnJva2VuID0gZm9yd2FyZGVkLnN1YnN0cigwLCBmb3J3YXJkZWQuc2l6ZSgpIC8gMik7XG4gICAgdHJ5IHtcbiAgICAgICAgKHZvaWQpWEJ1ZmZlcjxCb2FyZD46OmxvYWQoYnJva2VuKTtcbiAgICAgICAgc3RkOjpjb3V0IDw8IFwidHJ1bmNhdGVkIHdpcmUgYWNjZXB0ZWQgKHVuZXhwZWN0ZWQpXFxuXCI7XG4gICAgICAgIHJldHVybiAxO1xuICAgIH0gY2F0Y2ggKGNvbnN0IHN0ZDo6ZXhjZXB0aW9uJiBlKSB7XG4gICAgICAgIHN0ZDo6Y291dCA8PCBcInRydW5jYXRlZCB3aXJlIHJlZnVzZWQ6IFwiIDw8IGUud2hhdCgpIDw8IFwiXFxuXCI7XG4gICAgfVxuICAgIHJldHVybiAwO1xufVxuIiwgImNvbXBpbGVycyI6IFt7ImlkIjogImcxNTMiLCAib3B0aW9ucyI6ICItc3RkPWMrKzIwIC1PMiIsICJsaWJzIjogW119XSwgImV4ZWN1dG9ycyI6IFt7ImFyZ3VtZW50cyI6ICIiLCAic3RkaW4iOiAiIiwgImNvbXBpbGVyIjogeyJpZCI6ICJnMTUzIiwgIm9wdGlvbnMiOiAiLXN0ZD1jKysyMCAtTzIiLCAibGlicyI6IFtdfX1dfV19
