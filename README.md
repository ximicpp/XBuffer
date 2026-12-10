# XBuffer

**2.1.0** · C++20 / C++26 · header-only · little-endian, 64- and 32-bit (big-endian hosts: [opt-in extension](contrib/portable/README.md))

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
    URL https://github.com/ximicpp/XBuffer/archive/refs/tags/v2.1.0.tar.gz)
set(XBUFFER_CXX_STANDARD 20 CACHE STRING "" FORCE) # zero external deps: GCC 13+, Clang 18+, Apple Clang 21+, MSVC 19.44+
FetchContent_MakeAvailable(xbuffer)
target_link_libraries(my_app PRIVATE XBuffer::xbuffer)
```

C++20 / C++23 uses only the C++ standard library (`XBUFFER_RECORD` per struct). For C++26
reflection (GCC 16+ or P2996 Clang, no `XBUFFER_RECORD` required), use the release archive
([xbuffer-2.1.0.tar.gz](https://github.com/ximicpp/XBuffer/releases/download/v2.1.0/xbuffer-2.1.0.tar.gz),
which bundles pinned dependencies) with `XBUFFER_CXX_STANDARD=26`.

Next: [GETTING_STARTED.md](docs/GETTING_STARTED.md) · [CHOOSING.md](docs/CHOOSING.md) ·
[HOW_IT_WORKS.md](docs/HOW_IT_WORKS.md) · [USER_GUIDE.md](docs/USER_GUIDE.md) ·
[BUILD_AND_PLATFORMS.md](docs/BUILD_AND_PLATFORMS.md) · [DEPLOYMENT.md](docs/DEPLOYMENT.md) ·
[PERFORMANCE.md](docs/PERFORMANCE.md) · [CHANGELOG.md](CHANGELOG.md)

License: [LICENSE](LICENSE).

[try-online]: https://godbolt.org/clientstate/eyJzZXNzaW9ucyI6IFt7ImlkIjogMSwgImxhbmd1YWdlIjogImMrKyIsICJzb3VyY2UiOiAiLy8gPT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PVxuLy8gWEJ1ZmZlciBpbiBvbmUgZmlsZTogYnVpbGQsIHNlbmQsIHJlY2VpdmUsIGNoYW5nZSBpbiBwbGFjZSwgc2VuZCBvbi5cbi8vIFRoZSBleGFtcGxlIGJlaGluZCB0aGUgXCJUcnkgaXQgb25saW5lXCIgbGluayBpbiBSRUFETUUubWQuIEl0IGluY2x1ZGVzIHRoZVxuLy8gc2luZ2xlLWhlYWRlciBidWlsZCAodG9vbHMvYW1hbGdhbWF0ZS5weSk7IHRoZSBvbmxpbmUgdmVyc2lvbiBpbmNsdWRlcyB0aGVcbi8vIHNhbWUgZmlsZSBieSBVUkwuIEJ1aWxkcyB3aXRoIEMrKzIwLCBDKysyMyBhbmQgQysrMjYuXG4vLyA9PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09XG5cbiNpbmNsdWRlIDxodHRwczovL3Jhdy5naXRodWJ1c2VyY29udGVudC5jb20veGltaWNwcC9YQnVmZmVyL21haW4vc2luZ2xlX2luY2x1ZGUveGJ1ZmZlcl9zaW5nbGUuaHBwPlxuXG4jaW5jbHVkZSA8Y3N0ZGludD5cbiNpbmNsdWRlIDxleGNlcHRpb24+XG4jaW5jbHVkZSA8aW9zdHJlYW0+XG4jaW5jbHVkZSA8c3RyaW5nPlxuXG51c2luZyBuYW1lc3BhY2UgeGJ1ZmZlcjtcblxuc3RydWN0IFRhc2sge1xuICAgIHN0ZDo6dWludDMyX3QgaWR7fTtcbiAgICBib29sIGRvbmV7fTtcbiAgICBYU3RyaW5nIHRpdGxlO1xufTtcblhCVUZGRVJfUkVDT1JEKFRhc2ssIGlkLCBkb25lLCB0aXRsZSlcblxuc3RydWN0IEJvYXJkIHtcbiAgICBzdGQ6OnVpbnQ2NF90IHZlcnNpb257fTtcbiAgICBYVmVjdG9yPFRhc2s+IHRhc2tzO1xufTtcblhCVUZGRVJfUkVDT1JEKEJvYXJkLCB2ZXJzaW9uLCB0YXNrcylcblhCVUZGRVJfUkVHSVNURVJfU0NIRU1BX05BTUUoQm9hcmQsIFwiZXhhbXBsZS5Cb2FyZFwiKVxuXG5zdGF0aWMgdm9pZCBwcmludChjb25zdCBjaGFyKiB3aG8sIFhCdWZmZXI8Qm9hcmQ+JiBidWZmZXIpIHtcbiAgICBidWZmZXIucmVhZChbJl0oY29uc3QgQm9hcmQmIGJvYXJkKSB7XG4gICAgICAgIHN0ZDo6Y291dCA8PCB3aG8gPDwgXCI6IHZlcnNpb24gXCIgPDwgYm9hcmQudmVyc2lvbiA8PCBcIlxcblwiO1xuICAgICAgICBmb3IgKGNvbnN0IFRhc2smIHRhc2sgOiBib2FyZC50YXNrcylcbiAgICAgICAgICAgIHN0ZDo6Y291dCA8PCBcIiAgI1wiIDw8IHRhc2suaWQgPDwgKHRhc2suZG9uZSA/IFwiIFt4XSBcIiA6IFwiIFsgXSBcIilcbiAgICAgICAgICAgICAgICAgICAgICA8PCBzdGQ6OnN0cmluZyh0YXNrLnRpdGxlLnZpZXcoKSkgPDwgXCJcXG5cIjtcbiAgICB9KTtcbn1cblxuaW50IG1haW4oKSB7XG4gICAgLy8gMS4gU2VuZGVyOiBidWlsZCB0aGUgc3RhdGUgZGlyZWN0bHkgaW4gdGhlIGJ1ZmZlci5cbiAgICBhdXRvIHNlbmRlciA9IFhCdWZmZXI8Qm9hcmQ+OjpjcmVhdGUoMTAyNCk7XG4gICAgYXV0byBib2FyZCA9IHNlbmRlci5yb290KCk7XG4gICAgYm9hcmQudmVyc2lvbigpID0gMTtcbiAgICBmb3IgKHN0ZDo6dWludDMyX3QgaWQgOiB7MXUsIDJ1fSkge1xuICAgICAgICBhdXRvIHRhc2sgPSBib2FyZC50YXNrcygpLmVtcGxhY2VfYmFjaygpO1xuICAgICAgICB0YXNrLmlkKCkgPSBpZDtcbiAgICAgICAgdGFzay50aXRsZSgpID0gaWQgPT0gMSA/IFwiV3JpdGUgZG9jc1wiIDogXCJTaGlwXCI7XG4gICAgfVxuICAgIHN0ZDo6c3RyaW5nIHdpcmU7XG4gICAgc2VuZGVyLnNhdmVfdmVyaWZpZWRfaW50byh3aXJlKTsgICAgICAgICAgICAgIC8vIHRoZSBidWZmZXIgYnl0ZXMgYXJlIHRoZSBtZXNzYWdlXG4gICAgc3RkOjpjb3V0IDw8IFwic2VudCBcIiA8PCB3aXJlLnNpemUoKSA8PCBcIiBieXRlc1xcblwiO1xuXG4gICAgLy8gMi4gUmVjZWl2ZXI6IHZhbGlkYXRlIHRoZSBieXRlcywgdGhlbiB1c2UgYW5kIGNoYW5nZSB0aGVtIGluIHBsYWNlLFxuICAgIC8vICAgIGluY2x1ZGluZyBncm93aW5nIGEgc3RyaW5nIGFuZCBhcHBlbmRpbmcgdG8gYSB2ZWN0b3IuXG4gICAgYXV0byByZWNlaXZlciA9IFhCdWZmZXI8Qm9hcmQ+Ojpsb2FkKHdpcmUpO1xuICAgIGF1dG8gcmVjZWl2ZWQgPSByZWNlaXZlci5yb290KCk7XG4gICAgcmVjZWl2ZWQudGFza3MoKVswXS5kb25lKCkgPSB0cnVlO1xuICAgIHJlY2VpdmVkLnRhc2tzKClbMV0udGl0bGUoKSA9IFwiU2hpcCB0aGUgcmVsZWFzZSB0byBldmVyeSBwbGF0Zm9ybVwiO1xuICAgIGF1dG8gZXh0cmEgPSByZWNlaXZlZC50YXNrcygpLmVtcGxhY2VfYmFjaygpO1xuICAgIGV4dHJhLmlkKCkgPSAzO1xuICAgIGV4dHJhLnRpdGxlKCkgPSBcIldyaXRlIHRoZSBhbm5vdW5jZW1lbnRcIjtcbiAgICByZWNlaXZlZC52ZXJzaW9uKCkgPSAyO1xuICAgIHByaW50KFwicmVjZWl2ZXJcIiwgcmVjZWl2ZXIpO1xuXG4gICAgLy8gMy4gRm9yd2FyZCB0aGUgc2FtZSBidWZmZXI6IG5vIGRlY29kZSwgbm8gcmUtZW5jb2RlLlxuICAgIHN0ZDo6c3RyaW5nIGZvcndhcmRlZDtcbiAgICByZWNlaXZlci5zYXZlX3ZlcmlmaWVkX2ludG8oZm9yd2FyZGVkKTtcbiAgICBhdXRvIG5leHRfaG9wID0gWEJ1ZmZlcjxCb2FyZD46OmxvYWQoZm9yd2FyZGVkKTtcbiAgICBwcmludChcIm5leHQgaG9wXCIsIG5leHRfaG9wKTtcblxuICAgIC8vIDQuIEJ5dGVzIHRoYXQgZmFpbCB2YWxpZGF0aW9uIGFyZSByZWZ1c2VkIGJlZm9yZSBhbnl0aGluZyByZWFkcyB0aGVtLlxuICAgIHN0ZDo6c3RyaW5nIGJyb2tlbiA9IGZvcndhcmRlZC5zdWJzdHIoMCwgZm9yd2FyZGVkLnNpemUoKSAvIDIpO1xuICAgIHRyeSB7XG4gICAgICAgICh2b2lkKVhCdWZmZXI8Qm9hcmQ+Ojpsb2FkKGJyb2tlbik7XG4gICAgICAgIHN0ZDo6Y291dCA8PCBcInRydW5jYXRlZCB3aXJlIGFjY2VwdGVkICh1bmV4cGVjdGVkKVxcblwiO1xuICAgICAgICByZXR1cm4gMTtcbiAgICB9IGNhdGNoIChjb25zdCBzdGQ6OmV4Y2VwdGlvbiYgZSkge1xuICAgICAgICBzdGQ6OmNvdXQgPDwgXCJ0cnVuY2F0ZWQgd2lyZSByZWZ1c2VkOiBcIiA8PCBlLndoYXQoKSA8PCBcIlxcblwiO1xuICAgIH1cbiAgICByZXR1cm4gMDtcbn1cbiIsICJjb21waWxlcnMiOiBbeyJpZCI6ICJnMTUzIiwgIm9wdGlvbnMiOiAiLXN0ZD1jKysyMCAtTzIiLCAibGlicyI6IFtdfV0sICJleGVjdXRvcnMiOiBbeyJhcmd1bWVudHMiOiAiIiwgInN0ZGluIjogIiIsICJjb21waWxlciI6IHsiaWQiOiAiZzE1MyIsICJvcHRpb25zIjogIi1zdGQ9YysrMjAgLU8yIiwgImxpYnMiOiBbXX19XX1dfQ==
