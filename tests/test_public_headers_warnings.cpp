// Warning guard for the public headers. One translation unit includes the
// library and every optional public header, declares a record with a field
// list, a schema pin and a schema family, and calls the common entry points
// (create, edit, save_verified, load, save_delta_into, apply_delta, clone,
// save_compact, the schema handshake, stable_erase_if on a record with an
// XString), and writes, loads and reads optional and one-of values through
// proxies. tests/CMakeLists.txt compiles it with -Wall -Wextra -Wshadow
// -Wconversion -Wsign-conversion -Wold-style-cast on GCC and Clang and /W3 on
// MSVC, warnings as errors, so a header change that makes every user
// translation unit warn (-Wclass-memaccess, -Wc++26-extensions,
// -Wnontrivial-memcall, -Wstringop-overflow, ...) fails the build instead of
// reaching users.
// test_storage_headers_warnings.cpp does the same for the C++17 OS layer.
#if defined(_WIN32)
// Match a host that includes the full Windows SDK before the library.
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "../xbuffer.hpp"
#include "../xbuffer_receiver.hpp"
#include "../xbuffer_handshake.hpp"
#include "../xbuffer_fixed_message.hpp"
#include "../experimental/xbuffer_hash_map.hpp"
#include "../experimental/xbuffer_delta_changes.hpp"
#include "../csharp/xbuffer_csharp.hpp"
#if !XBUFFER_DETAIL_BIG_ENDIAN  // the core of the C# library: little-endian hosts only (docs/CSHARP.md)
#  include "../csharp/native/runtime_root.hpp"
#endif
#include "../xbuffer_fixed_string.hpp"
#include "../xbuffer_delta.hpp"
#include "../xbuffer_proxy.hpp"
#include "../xbuffer_schema_names.hpp"

using namespace xbuffer;

namespace warn_guard {
struct Item {
    std::uint32_t id;
    std::int32_t count;
    XSpare<8> spare{};
};
// Generation 1 and generation 2 of one root: generation 2 adds `level` in
// the spare bytes of generation 1 (an add-only change).
struct RootV1 {
    std::uint64_t id;
    XString name;
    XVector<Item> items;
    XMap<std::uint32_t, std::int64_t> stats;
    XSpare<16> spare{};
};
struct Root {
    std::uint64_t id;
    XString name;
    XVector<Item> items;
    XMap<std::uint32_t, std::int64_t> stats;
    std::int32_t level;
    XSpare<12> spare{};
};
struct Hit { std::int32_t amount; std::uint16_t source; std::uint16_t crit; };
struct Extras {
    XOptional<std::int32_t> bonus;
    XOptional<XString> title;
    XVariant<Hit, std::int64_t, XVariantSpare<16>> event;
    XVector<XVariant<std::int16_t, float>> marks;
};
// stable_erase_if moves records that are not trivially copyable (an XString
// member) with a raw copy of their inline bytes (XBUFFER_RECORD declares the
// record ordinary).
struct Hero {
    std::uint32_t id;
    XString name;
};
struct Roster {
    XVector<Hero> heroes;
};
struct Index {
    XHashMap<std::uint32_t, Hero> by_id;
    XHashMap<XString, std::uint32_t> by_name;
};
}  // namespace warn_guard

XBUFFER_RECORD(warn_guard::Hit, amount, source, crit)
XBUFFER_RECORD(warn_guard::Extras, bonus, title, event, marks)
XBUFFER_REGISTER_SCHEMA_NAME(warn_guard::Extras, "warn_guard.Extras")
XBUFFER_RECORD(warn_guard::Item, id, count, spare)
XBUFFER_RECORD(warn_guard::RootV1, id, name, items, stats, spare)
XBUFFER_RECORD(warn_guard::Root, id, name, items, stats, level, spare)
XBUFFER_REGISTER_SCHEMA_NAME(warn_guard::RootV1, "warn_guard.Root")
XBUFFER_REGISTER_SCHEMA_NAME(warn_guard::Root, "warn_guard.Root")
XBUFFER_SCHEMA_FAMILY(warn_guard::Root, warn_guard::RootV1)
XBUFFER_RECORD(warn_guard::Hero, id, name)
XBUFFER_RECORD(warn_guard::Roster, heroes)
XBUFFER_REGISTER_SCHEMA_NAME(warn_guard::Roster, "warn_guard.Roster")
XBUFFER_RECORD(warn_guard::Index, by_id, by_name)
XBUFFER_REGISTER_SCHEMA_NAME(warn_guard::Index, "warn_guard.Index")
XBUFFER_PIN_SCHEMA(warn_guard::Root, "record[s:64,a:8]{@0:u64,@8:xstring[s:12,a:4]{data:rel32,size:u32,capacity:u32}{inline:10},@20:xvector[s:12,a:4]{data:rel32,size:u32,capacity:u32}<record[s:16,a:4]{@0:u32,@4:i32,@8:spare[8]}>,@32:xflatmap[s:12,a:4]{data:rel32,size:u32,capacity:u32}<u32,i64>,@44:i32,@48:spare[12]}");

namespace {
int failures = 0;
void need(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}
}  // namespace

int main() {
    using warn_guard::Root;
    const auto cap = XUntypedBuffer::maximum_capacity(1u << 20).with_growth(XGrowPolicy::Automatic);
    auto buffer = XBuffer<Root>::create(4096, cap);
    auto root = buffer.root();
    root.id() = 7;
    root.name() = "warning guard";
    root.stats().insert_or_assign(1u, std::int64_t{2});
    root.level() = 3;
    need(buffer.edit([](Root& r) {
        r.items.emplace_back().id = 1;
        r.items.emplace_back().count = 2;
    }), "edit");

    std::string image;
    buffer.save_verified_into(image);
    need(image == buffer.save_verified(), "save_verified_into and save_verified give the same bytes");
    auto loaded = XBuffer<Root>::load(image, cap);
    need(loaded.read([](const Root& r) { return r.items.size() == 2 && r.level == 3; }), "load");

    XReceiver<XLink::server_peer> peer(XUntypedBuffer::maximum_capacity(1u << 20));
    need(static_cast<bool>(peer.load<Root>(image)), "receiver load");
    XReceiver<XLink::from_client> uplink(XUntypedBuffer::maximum_capacity(1u << 20));
    need(static_cast<bool>(uplink.view<Root>(image)), "receiver view");

    XDeltaBaseline baseline;
    XDeltaCursor cursor;
    std::string delta;
    (void)buffer.save_delta_into(delta, baseline);
    auto replica = XBuffer<Root>::create(4096, cap);
    need(static_cast<bool>(peer.apply_delta(replica, delta, cursor)), "key delta");
    root.level() = 4;
    (void)buffer.save_delta_into(delta, baseline);
    need(static_cast<bool>(peer.apply_delta(replica, delta, cursor)), "small delta");
    need(replica.read([](const Root& r) { return r.level == 4; }), "replica follows");
    XDeltaChanges changes;
    need(changes.read(replica, delta, cursor) && changes.everything(), "the first delta read");
    root.level() = 3;
    (void)buffer.save_delta_into(delta, baseline);
    need(peer.apply_delta(replica, delta, cursor) && changes.read(replica, delta, cursor), "delta read");
    need(replica.read([&](const Root& r) {
        std::size_t items = 0;
        changes.each(r.items, [&](std::size_t) { ++items; });
        return items == 0 && changes.touches(r.level) && !changes.touches(r.stats) && !changes.touches(r.name);
    }), "what the delta changed");

    auto copy = buffer.clone();
    need(copy.save_verified() == buffer.save_verified(), "clone");
    auto into = XBuffer<Root>::create(4096, cap);
    buffer.clone_into(into);
    need(into.save_verified() == buffer.save_verified(), "clone_into");
    need(static_cast<bool>(XBuffer<Root>::load(buffer.save_compact(), cap).has_root()), "save_compact");

    std::string ack;
    const XSchemaHelloResult hello =
        accept_schema_hello<Root>(make_schema_hello<warn_guard::RootV1>("old client"), ack, "server");
    need(hello.accepted(), "an add-only family member is accepted");
    need(static_cast<bool>(read_schema_ack<warn_guard::RootV1>(ack)), "ack");

    auto roster = XUntypedBuffer::create<warn_guard::Roster>(4096, cap);
    {
        auto& heroes = roster.root<warn_guard::Roster>().heroes;
        for (std::uint32_t i = 0; i < 5; ++i) {
            auto& hero = heroes.emplace_back();
            hero.id = i;
            hero.name = i == 3 ? "a hero whose name is out of line" : "hero";
        }
        need(heroes.stable_erase_if([](const warn_guard::Hero& h) { return h.id % 2 == 0; }) == 3, "stable_erase_if");
        need(heroes.size() == 2 && heroes[0].id == 1 && heroes[1].id == 3 &&
                 std::string_view(heroes[1].name) == "a hero whose name is out of line",
             "stable_erase_if keeps the order and the payloads");
    }

    using warn_guard::Extras;
    auto extras = XBuffer<Extras>::create(4096, cap);
    auto x = extras.root();
    x.bonus() = 5;
    x.title().emplace() = "a title longer than an inline string";
    x.event().emplace<warn_guard::Hit>(10, std::uint16_t{2}, std::uint16_t{1});
    need(extras.edit([](Extras& e) {
        e.marks.emplace_back() = 2.5f;
        e.marks.emplace_back().emplace<std::int16_t>(std::int16_t{-3});
    }), "edit optional and one-of values");
    auto extras_back = XBuffer<Extras>::load(extras.save_verified(), cap);
    need(extras_back.read([](const Extras& e) {
        std::int64_t sum = 0;
        for (const auto& m : e.marks) m.visit([&](const auto& v) { sum += static_cast<std::int64_t>(v); });
        return e.bonus.value_or(0) == 5 && e.title && e.event.holds<warn_guard::Hit>() && sum == -1;
    }), "load optional and one-of values");

    using warn_guard::Index;
    auto index = XBuffer<Index>::create(4096, cap);
    auto by_name = index.root().by_name();
    for (std::uint32_t i = 0; i < 20; ++i) by_name["hero " + std::to_string(i)] = i;
    need(by_name.erase("hero 3") && by_name.reserve(40) && by_name.entry(0).value().get() == 0, "hash map through a proxy");
    need(index.edit([](Index& ix) {
        for (const auto& [name, id] : ix.by_name) ix.by_id[id].name = name.view();
        ix.by_id.erase(7u);
        ix.by_id.erase(ix.by_id.begin());
        ix.by_id.insert_or_assign(5u, ix.by_id.at(6u));
        (void)ix.by_id.rebuild();
    }), "hash map in place");
    auto index_back = XBuffer<Index>::load(index.save_compact(), cap);
    need(index_back.read([](const Index& ix) {
        return ix.by_id.size() == 17 && ix.by_name.count("hero 9") == 1 && ix.by_id.find(8u) != ix.by_id.end();
    }), "load a hash map");

    if (failures != 0) return 1;
    std::puts("test_public_headers_warnings: passed");
    return 0;
}
