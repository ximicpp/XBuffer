// The client headers compile after an engine has defined function-like
// macros with common names. Unreal Engine's CoreMinimal.h defines check,
// checkf, checkSlow, verify, verifyf, ensure, ensureMsgf, LIKELY, UNLIKELY
// and TEXT before any third-party header is included, and Apple's
// AssertMacros.h defines check, verify, require, require_action,
// check_noerr, verify_noerr and nrequire when its unprefixed names are on.
// A library identifier with one of these names followed by '(' would be
// expanded by the preprocessor and break the build.
//
// <windows.h> defines object-like macros with plain names: minwindef.h's near,
// far, pascal and cdecl (in every Windows build, the library's own lean include
// too), rpcndr.h's small and hyper and combaseapi.h's interface (when a client
// includes the full <windows.h> first), and upper-case words such as IN, OUT,
// CONST, DELETE, ERROR and IGNORE. They are defined here as the SDK does, so
// every build catches a library identifier with one of these names, not only
// the Windows columns.
//
// The standard and platform headers are included first, so the test covers
// the library's own identifiers, not the toolchain's.

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cassert>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <climits>
#include <cmath>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <ostream>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <vector>
#include <version>
#if __has_include(<memory_resource>)
#include <memory_resource>
#endif
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

// Unreal Engine (AssertionMacros.h, Platform.h, the shapes of the checked
// build): statements in braces, so a use as an expression fails too.
#define check(expr) { if (!(expr)) std::abort(); }
#define checkf(expr, ...) { if (!(expr)) std::abort(); }
#define checkSlow(expr) { if (!(expr)) std::abort(); }
#define verify(expr) { if (!(expr)) std::abort(); }
#define verifyf(expr, ...) { if (!(expr)) std::abort(); }
#define ensure(expr) (!!(expr))
#define ensureMsgf(expr, ...) (!!(expr))
#define LIKELY(x) (!!(x))
#define UNLIKELY(x) (!!(x))
#define TEXT(x) x
// Apple AssertMacros.h with __ASSERT_MACROS_DEFINE_VERSIONS_WITHOUT_UNDERSCORES.
#define require(assertion, exceptionLabel) do { if (!(assertion)) goto exceptionLabel; } while (0)
#define require_action(assertion, exceptionLabel, action) \
    do { if (!(assertion)) { action; goto exceptionLabel; } } while (0)
#define check_noerr(errorCode) do { (void)(errorCode); } while (0)
#define verify_noerr(errorCode) do { (void)(errorCode); } while (0)
#define nrequire(assertion, exceptionLabel) require(!(assertion), exceptionLabel)
// <windows.h> (minwindef.h, winnt.h, winbase.h, wingdi.h, rpcndr.h, combaseapi.h).
#ifndef near
#define near
#endif
#ifndef far
#define far
#endif
#ifndef pascal
#define pascal
#endif
#ifndef cdecl
#define cdecl
#endif
#ifndef small
#define small char
#endif
#ifndef hyper
#define hyper long long
#endif
#ifndef interface
#define interface struct
#endif
#ifndef IN
#define IN
#endif
#ifndef OUT
#define OUT
#endif
#ifndef OPTIONAL
#define OPTIONAL
#endif
#ifndef CONST
#define CONST const
#endif
#ifndef DELETE
#define DELETE (0x00010000L)
#endif
#ifndef ERROR
#define ERROR 0
#endif
#ifndef IGNORE
#define IGNORE 0
#endif
#ifndef INFINITE
#define INFINITE 0xFFFFFFFF
#endif
#ifndef ABSOLUTE
#define ABSOLUTE 1
#endif
#ifndef RELATIVE
#define RELATIVE 2
#endif
#ifndef OPAQUE
#define OPAQUE 2
#endif
#ifndef TRANSPARENT
#define TRANSPARENT 1
#endif

#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "../xbuffer.hpp"
#include "xbuffer_compactor.hpp"   // the tests' oracle (tests/support)
#include "../xbuffer_fixed_message.hpp"
#include "../xbuffer_handshake.hpp"
#include "../xbuffer_hash_map.hpp"
#include "../xbuffer_delta_changes.hpp"
#include "../xbuffer_csharp.hpp"
#if !XBUFFER_DETAIL_BIG_ENDIAN  // the core of the C# library: little-endian hosts only (docs/CSHARP.md)
#  include "../xbuffer_runtime_root.hpp"
#endif
#include "../xbuffer_receiver.hpp"
#include "../xbuffer_shared_delta.hpp"
#include "../xbuffer_shared_publisher.hpp"

using namespace xbuffer;

namespace engine_macros {

struct Unit {
    std::uint32_t id;
    std::int32_t hp;
    XString name;
    XOptional<std::int32_t> shield;
    XVariant<std::int32_t, float> buff;
};

struct World {
    std::uint64_t tick;
    XVector<Unit> units;
    XHashMap<std::uint32_t, std::int32_t> scores;
};

} // namespace engine_macros

XBUFFER_RECORD(engine_macros::Unit, id, hp, name, shield, buff)
XBUFFER_RECORD(engine_macros::World, tick, units, scores)
XBUFFER_REGISTER_SCHEMA_NAME(engine_macros::World, "test.engine_macros.World")

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

} // namespace

int main() {
    using engine_macros::World;
    auto world = XBuffer<World>::create(4096, XUntypedBuffer::maximum_capacity(1 << 20));
    auto unit = world.root().units().emplace_back();
    unit.id() = 7;
    unit.hp() = 100;
    unit.name() = "engine client";
    unit.shield() = 5;
    unit.buff().emplace<float>(1.5f);
    world.root().tick() = 3;
    world.root().scores()[7u] = 90;
    expect(world.ok(), "build the state through proxies");

    std::string wire;
    expect(static_cast<bool>(world.try_save_verified_into(wire)), "save");

    XReceiver<XLink::from_server> rx{XUntypedBuffer::maximum_capacity(1 << 20)};
    auto held = XBuffer<World>::create(4096, XUntypedBuffer::maximum_capacity(1 << 20));
    expect(static_cast<bool>(rx.reload(held, wire)), "trusted reload");
    held.read([&](const World& w) {
        expect(w.tick == 3 && w.units.size() == 1 && w.units[0].name.view() == "engine client",
               "received state");
        expect(w.scores.contains(7u) && w.scores.at(7u) == 90, "received hash map");
        expect(w.units[0].shield && *w.units[0].shield == 5 && w.units[0].buff.get_if<float>() &&
                   *w.units[0].buff.get_if<float>() == 1.5f,
               "received optional and one-of values");
    });

    XDeltaBaseline base;
    XDeltaCursor cursor;
    XDeltaChanges changes;
    world.save_delta_into(wire, base);
    expect(rx.apply_delta(held, wire, cursor) && changes.read(held, wire, cursor) && changes.everything(), "key delta");
    unit.hp() = 90;
    world.save_delta_into(wire, base);
    expect(rx.apply_delta(held, wire, cursor) && changes.read(held, wire, cursor), "small delta");
    held.read([&](const World& w) {
        expect(changes.touches(w.units[0].hp) && !changes.touches(w.units[0].name) && !changes.touches(w.tick),
               "what the delta changed");
    });
    expect(static_cast<bool>(world.try_save_verified_into(wire)), "save again");

    XReceiver<XLink::from_client> up{XUntypedBuffer::maximum_capacity(1 << 20)};
    auto view = up.view<World>(wire);
    expect(view.has_value() && view->root().units[0].hp == 90, "uplink view");
    if (view) expect(view->tier() == (XBUFFER_CHECK_UPLINK ? XCheck::bounds : XCheck::admit), "view tier");

    if (failures != 0) return 1;
    std::printf("engine macros: OK\n");
    return 0;
}
