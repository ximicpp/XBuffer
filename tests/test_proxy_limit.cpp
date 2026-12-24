// Proxies at the maximum: an operation that would pass the buffer's maximum
// takes less spare capacity, and when even that does not fit lays the content
// out again with the room it needs, before it records capacity_exceeded
// (fixed_detail::refit_capacity, XBufferCore::relayout_for_growth).
//   - strings, vectors, sets and maps, alone and several in turn, fill the
//     maximum (>= 99 % of 64 KiB and 1 MiB) with few relayouts; plain
//     references in a pin scope and Pinned buffers move nothing;
//   - map churn at a 64 KiB maximum through proxies on default, Automatic and
//     relocating storage: no failure, and the content equals a std::map mirror;
//   - proxies taken before such a relayout (the root's, a map value's, a
//     vector element's, a string's) read and write the right objects after it;
//   - live data over the maximum: capacity_exceeded, the values unchanged;
//   - a buffer created with XStorage::Pinned is never relayouted by a write:
//     plain references into it stay right, the write is refused, relayout()
//     makes the room (also after a load, a move, a clone, a new maximum);
//   - a batch scope's expected growth is made the same way;
//   - not in a pin scope, not for a buffer that applied a delta in this epoch
//     (a replica: its layout is its sender's): capacity_exceeded, nothing
//     relayouted; a string assigned from a view into the same payload is
//     copied out first;
//   - a first long append that fits under the maximum succeeds: the room asked
//     for is what the string's growth allocates (the length, or twice the
//     capacity), not twice the length;
//   - push_back past the capacity grows the vector in place when the
//     committed payload has the room (the payload stays), else out of line;
//     two proxies on one vector, and a recorded failure, keep their rules;
//   - a long string assigned to a head without a block (an element
//     emplace_back() just built, or an inline value) takes a block at the end
//     of the payload, as an assignment through edit() does (the same bytes);
//     with a free block of its size it takes that block; with too little
//     room the buffer grows; after a recorded failure it is refused;
//   - the same paths with and without exceptions (this file builds as both).
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "support/checked_delta.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xo = xbuffer;

namespace pl {
struct Item {
    std::int32_t id{};
    std::int32_t count{};
    xo::XString note;
};
struct Player {
    std::int64_t gold{};
    xo::XString name;
    xo::XVector<Item> items;
    xo::XMap<std::uint32_t, Item> bag;
};
} // namespace pl
namespace pl {
struct Strings { xo::XVector<xo::XString> text; };
struct Four {
    std::uint32_t id{};
    xo::XVector<std::uint32_t> values;
    xo::XString a, b, c, d;
};
struct Cached { xo::XVector<int> v; xo::XMap<int, int> m; };
struct Ints {
    std::int64_t tag{};
    xo::XVector<std::int32_t> v;
};
struct Full {
    xo::XString a, b, c, d;
    xo::XVector<std::uint64_t> v, w;
    xo::XSet<std::uint32_t> s;
    xo::XMap<std::uint32_t, std::uint32_t> m;
};
} // namespace pl
XBUFFER_RECORD(pl::Item, id, count, note)
XBUFFER_RECORD(pl::Player, gold, name, items, bag)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Player, "test.proxy_limit.Player")
XBUFFER_RECORD(pl::Strings, text)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Strings, "test.proxy_limit.Strings")
XBUFFER_RECORD(pl::Four, id, values, a, b, c, d)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Four, "test.proxy_limit.Four")
XBUFFER_RECORD(pl::Cached, v, m)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Cached, "test.proxy_limit.Cached")
XBUFFER_RECORD(pl::Ints, tag, v)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Ints, "test.proxy_limit.Ints")
XBUFFER_RECORD(pl::Full, a, b, c, d, v, w, s, m)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Full, "test.proxy_limit.Full")

// Force the copy fallback even though this destructor never throws.
struct CopyOnly { xo::XString text; ~CopyOnly() noexcept(false) {} };
XBUFFER_RECORD_DERIVED(CopyOnly, (), text)
namespace xbuffer {
template <> struct is_byte_copy_safe<CopyOnly> : std::true_type {};
}
static_assert(!xo::fixed_detail::can_relocate_without_allocation<CopyOnly>());
struct CopyInts { xo::XVector<int> ints; ~CopyInts() noexcept(false) {} };
XBUFFER_RECORD_DERIVED(CopyInts, (), ints)
namespace xbuffer {
template <> struct is_byte_copy_safe<CopyInts> : std::true_type {};
}
struct IntRoot { xo::XVector<CopyInts> v; };
XBUFFER_RECORD(IntRoot, v)
XBUFFER_REGISTER_SCHEMA_NAME(IntRoot, "test.proxy_limit.IntRoot")
struct CopyRoot { xo::XVector<CopyOnly> v; };
XBUFFER_RECORD(CopyRoot, v)
XBUFFER_REGISTER_SCHEMA_NAME(CopyRoot, "test.proxy_limit.CopyRoot")

namespace {
using pl::Player;
using Buffer = xo::XBuffer<Player>;
constexpr std::size_t kMax = std::size_t(64) << 10;
constexpr xo::XCompactOptions kPlain{.slack_div = 0};

[[noreturn]] void fail(const std::string& message) {
    std::fprintf(stderr, "test_proxy_limit FAILED: %s\n", message.c_str());
    std::exit(1);
}
void need(bool ok, const std::string& what) {
    if (!ok) fail(what);
}

std::uint32_t used_of(Buffer& b) { return b.raw().arena()->used_end; }
std::string image_of(Buffer& b) { return std::string(b.raw().data(), used_of(b)); }

// A buffer whose address and layout its writes never change.
xo::MaximumCapacity pinned(std::size_t maximum) {
    return xo::maximum_capacity(maximum).with_storage(xo::XStorage::Pinned);
}

Buffer make(int storage) {
    switch (storage) {
    case 0: return Buffer::create(4096, xo::maximum_capacity(kMax));
    case 1: return Buffer::create(4096, xo::maximum_capacity(kMax).with_growth(xo::XGrowPolicy::Automatic));
    default: return Buffer::create(4096, xo::relocating(kMax));
    }
}
const char* storage_name(int storage) {
    return storage == 0 ? "default" : storage == 1 ? "automatic" : "relocating";
}

using Mirror = std::map<std::uint32_t, std::pair<std::int32_t, std::string>>;

bool same_as(Buffer& b, const Mirror& mirror) {
    return b.read([&](const Player& p) {
        if (p.bag.size() != mirror.size()) return false;
        for (const auto& [key, value] : mirror) {
            auto it = p.bag.find(key);
            if (it == p.bag.end() || it->second.id != value.first ||
                std::string_view(it->second.note) != value.second)
                return false;
        }
        return true;
    });
}

// Map churn through long-lived proxies: about a third of the maximum is live,
// the rest fills with freed notes. Without the relayout most steps fail once
// the maximum is reached (146,650 of 200,000 on default storage).
void churn(int storage, std::uint64_t steps) {
    Buffer b = make(storage);
    auto root = b.root();
    auto bag = root.bag();
    Mirror mirror;
    std::mt19937_64 r(7);
    std::uint64_t failures = 0, relayouts = 0;
    for (std::uint64_t k = 0; k < steps; ++k) {
        const auto key = static_cast<std::uint32_t>(r() % 160);
        const bool erase = r() % 4 == 0;
        const std::string note(r() % 300, char('a' + k % 26));
        const auto used = used_of(b);
        const auto epoch = b.raw().epoch();
        if (erase) {
            (void)bag.erase(key);
            mirror.erase(key);
        } else {
            auto v = bag[key];
            v.id() = static_cast<std::int32_t>(k);
            v.note() = note;
            mirror[key] = {static_cast<std::int32_t>(k), note};
        }
        if (!b.ok()) {
            ++failures;
            b.clear_error();
        }
        // A relayout advances the epoch and leaves used_end below where it
        // was (a relocating buffer's moves advance the epoch too).
        if (b.raw().epoch() != epoch && used_of(b) < used) ++relayouts;
        if (k % 4096 == 0) need(same_as(b, mirror), std::string(storage_name(storage)) + ": differs from the mirror");
    }
    need(failures == 0, std::string(storage_name(storage)) + ": " + std::to_string(failures) + " failures");
    need(relayouts > 0, std::string(storage_name(storage)) + ": the maximum was never reached");
    need(same_as(b, mirror), std::string(storage_name(storage)) + ": differs from the mirror at the end");
    need(b.raw().maximum_capacity() == kMax, "the maximum changed");
    std::printf("  churn %-10s steps=%llu relayouts=%llu used=%u\n", storage_name(storage),
                static_cast<unsigned long long>(steps), static_cast<unsigned long long>(relayouts), used_of(b));
}

// A buffer near its maximum with most of it freed: bag[0] holds a 4000-byte
// note, every other note was erased, and less than 3500 bytes are left past
// used_end. The compact image is about 6 KB.
Buffer near_limit(int storage) {
    Buffer b = make(storage);
    auto root = b.root();
    auto bag = root.bag();
    bag[0u].note() = std::string(4000, 's');
    std::uint32_t key = 1;
    while (kMax - used_of(b) >= 3500) {
        auto v = bag[key];
        v.id() = static_cast<std::int32_t>(key);
        v.note() = std::string(1000, char('a' + key % 26));
        ++key;
    }
    for (std::uint32_t k = 1; k < key; ++k) (void)bag.erase(k);
    root.items().resize(8);
    root.items()[3].note() = "third";
    root.items()[3].id() = 3;
    need(b.ok(), "near_limit: setup failed");
    need(kMax - used_of(b) < 4024, "near_limit: too much room left");
    return b;
}

// Proxies taken before the relayout a write makes at the maximum.
void proxies_across(int storage) {
    const std::string where = std::string("proxies_across ") + storage_name(storage);
    Buffer b = near_limit(storage);
    auto root = b.root();
    auto value = root.bag()[0u];
    auto element = root.items()[3];
    auto name = root.name();
    root.gold() = 77;
    const auto used = used_of(b);
    const auto epoch = b.raw().epoch();
    name = std::string(5000, 'n');                 // past the maximum without the relayout
    need(b.ok(), where + ": the write failed");
    need(b.raw().epoch() != epoch && used_of(b) < used, where + ": no relayout");
    need(root.gold().get() == 77, where + ": root proxy");
    need(value.note().copy() == std::string(4000, 's'), where + ": map value proxy");
    need(element.id().get() == 3 && element.note().copy() == "third", where + ": vector element proxy");
    need(name.copy() == std::string(5000, 'n'), where + ": string proxy");
    value.count() = 9;                             // writes through proxies taken before it
    element.count() = 8;
    need(b.read([](const Player& p) {
             auto it = p.bag.find(0u);
             return it != p.bag.end() && it->second.count == 9 && p.items[3].count == 8 && p.gold == 77;
         }),
         where + ": writes after the relayout landed elsewhere");
}

// Live data over the maximum: the relayout cannot help.
void over_maximum(int storage) {
    const std::string where = std::string("over_maximum ") + storage_name(storage);
    Buffer b = near_limit(storage);
    const auto values = b.save_compact(kPlain);
    b.root().name() = std::string(kMax, 'x');
    need(b.error() == xo::XErrc::capacity_exceeded, where + ": not capacity_exceeded");
    b.clear_error();
    need(b.save_compact(kPlain) == values, where + ": the values changed");
    // A batch scope whose expected growth only a relayout can give.
    const auto used = used_of(b);
    const bool ok = b.root().bag().batch(
        [](xo::XMap<std::uint32_t, pl::Item>& m) { m[5u].note = std::string(6000, 'b'); }, 6200);
    need(ok && b.ok(), where + ": batch failed");
    need(used_of(b) < used + 6200, where + ": batch did not relayout");
}

// Notes of 3,600 bytes up to less than 9,000 bytes from the end, with three
// freed blocks between them: a write of 9,000 bytes fits none of these, and
// the buffer has the room only after a relayout.
void fill_with_holes(Buffer& b) {
    auto items = b.root().items();
    need(items.resize(16), "holes: items");
    for (int i = 0; i < 16; ++i) {
        items[i].id() = 100 + i;
        need(items[i].note().assign(std::string(3600, char('a' + i))), "holes: notes");
    }
    for (std::uint32_t i : {14u, 12u, 10u}) items.erase(i);
    need(b.ok() && used_of(b) + 9000 > kMax && b.raw().free_block_bytes() > 9000, "holes: layout");
}
// Whether a proxy write that does not fit keeps the plain references held
// into the buffer (values and addresses), and is refused.
bool refused_in_place(Buffer& b, const std::string& where) {
    const Player& root = b.plain_root();
    const pl::Item* item = &root.items[7];
    const char* note = item->note.data();
    const auto image = image_of(b);
    const auto epoch = b.raw().epoch();
    const char* const base = b.raw().data();
    auto name = b.root().name();
    const bool ok = name.assign(std::string(9000, 'n'));
    const bool same = b.raw().data() == base && b.raw().epoch() == epoch && image_of(b) == image;
    if (ok) {
        need(b.ok() && b.raw().epoch() != epoch, where + ": assigned without a relayout");
        return false;
    }
    need(b.error() == xo::XErrc::capacity_exceeded && same, where + ": refused, but the content moved");
    need(&root.items[7] == item && item->id == 107 && item->note.data() == note &&
             item->note.view() == std::string(3600, 'h'), where + ": a held reference is wrong");
    b.clear_error();
    // The other proxy paths to the maximum.
    need(!b.root().items().reserve(1000) && b.error() == xo::XErrc::capacity_exceeded, where + ": reserve");
    b.clear_error();
    need(!b.root().bag().batch([](xo::XMap<std::uint32_t, pl::Item>&) {}, 9000) &&
             b.error() == xo::XErrc::capacity_exceeded, where + ": batch");
    b.clear_error();
    const auto tx = b.transact([](xo::XRef<Player> p) { (void)p.name().assign(std::string(9000, 'n')); });
    need(!tx && tx.code() == xo::XErrc::capacity_exceeded && b.ok(), where + ": transaction");
    need(image_of(b) == image && b.raw().epoch() == epoch && b.raw().data() == base, where + ": moved");
    return true;
}
// relayout() is the caller's own: it makes the room.
void relayout_makes_room(Buffer& b, const std::string& where) {
    const char* const base = b.raw().data();
    auto name = b.root().name();
    need(b.relayout().has_value() && b.raw().data() == base && name.assign(std::string(9000, 'n')) &&
             b.root().items()[7].note().copy() == std::string(3600, 'h'), where + ": relayout()");
}

void pinned_content() {
    for (std::size_t initial : {std::size_t(4096), kMax}) {
        const std::string where = "pinned " + std::to_string(initial);
        Buffer b = Buffer::create(initial, pinned(kMax));
        fill_with_holes(b);
        need(refused_in_place(b, where), where + ": relayouted");

        // The request stays with the content's owner.
        Buffer moved = std::move(b);
        need(refused_in_place(moved, where + " moved"), where + ": relayouted after a move");
        Buffer other = Buffer::create(4096, xo::maximum_capacity(kMax));
        fill_with_holes(other);
        std::swap(moved, other);
        need(refused_in_place(other, where + " swapped"), where + ": relayouted after a swap");
        need(!refused_in_place(moved, where + " swapped default"), where + ": a swap left the request behind");

        Buffer copy = other.clone();
        need(copy.raw().storage_kind() == xo::XStorageKind::Vm && refused_in_place(copy, where + " clone"),
             where + ": relayouted after a clone");
        auto tried = other.try_clone();
        need(tried && refused_in_place(*tried, where + " try_clone"), where + ": relayouted after a try_clone");
        relayout_makes_room(copy, where + " clone");
        relayout_makes_room(other, where);

        const auto wire = Buffer::create(initial).save_verified();
        auto loaded = Buffer::try_load(wire, pinned(kMax));
        need(loaded.has_value(), where + ": load");
        fill_with_holes(*loaded);
        need(refused_in_place(*loaded, where + " load"), where + ": relayouted after a load");
        relayout_makes_room(*loaded, where + " load");
        loaded = Buffer::try_load(wire, xo::maximum_capacity(kMax));
        need(loaded.has_value(), where + ": default load");
        fill_with_holes(*loaded);
        need(!refused_in_place(*loaded, where + " default load"), where + ": a default load is pinned");

        // A copy into a buffer keeps that buffer's request.
        Buffer target = Buffer::create(4096, xo::maximum_capacity(kMax));
        tried->clone_into(target);
        need(!refused_in_place(target, where + " clone_into"),
             where + ": clone_into copied the request");
    }

    // A reservation the storage rule chose is address stable too, but nobody
    // asked for it: its content is relayouted, and a clone's as well.
    Buffer chosen = make(1);
    fill_with_holes(chosen);
    Buffer copy = chosen.clone();
    need(chosen.address_stable() && copy.address_stable(), "chosen: address");
    need(!refused_in_place(chosen, "chosen") && !refused_in_place(copy, "chosen clone"), "chosen: refused");

    // Not left in a pool's idle mapping.
    const xo::XBufferPool pool({.max_cached_blocks = 1, .max_reserved_bytes = 1 << 20, .max_accessible_bytes = 1 << 20});
    { Buffer b = Buffer::create(4096, pinned(kMax).with_pool(pool)); }
    const auto automatic = xo::maximum_capacity(kMax).with_growth(xo::XGrowPolicy::Automatic).with_pool(pool);
    Buffer reused = Buffer::create(4096, automatic);
    need(pool.stats().hits == 1, "pool: not reused");
    fill_with_holes(reused);
    need(!refused_in_place(reused, "pool"), "pool: the request outlived its buffer");

    // A higher maximum moves the content (it asks for it) and keeps the request.
    Buffer grown = Buffer::create(4096, pinned(kMax / 2));
    need(bool(grown.set_maximum_capacity(kMax)) && grown.maximum_capacity() == kMax && grown.address_stable(),
         "new maximum: refused");
    fill_with_holes(grown);
    need(refused_in_place(grown, "new maximum"), "new maximum: relayouted");
}

// A 4 KiB maximum: one append of 2,500 to 3,600 characters needs about that
// many bytes, so it fits (twice the length would not), from a buffer that
// starts at the maximum or below it.
void long_append() {
    for (const std::size_t initial : {std::size_t(4096), std::size_t(256)}) {
        for (const std::size_t n : {std::size_t(2500), std::size_t(3000), std::size_t(3600)}) {
            const std::string where = "long_append " + std::to_string(initial) + "/" + std::to_string(n);
            Buffer b = Buffer::create(initial, xo::maximum_capacity(4096));
            auto name = b.root().name();
            need(name.append(std::string(n, 'a')), where + ": refused");
            need(b.ok() && name.size() == n, where + ": wrong size");
            need(!name.append(std::string(4096 - n, 'c')) && b.error() == xo::XErrc::capacity_exceeded,
                 where + ": an append over the maximum was not refused");
            need(name.size() == n && name.copy() == std::string(n, 'a'), where + ": a refused append changed the string");
            b.clear_error();
        }
    }
}

// Strings written until nothing is left: the last payload byte, sources in
// the same buffer, a failed installation, a rollback, a pin scope, a replica
// and touched deltas across a relayout.
void full_strings() {
    const auto limit = xo::maximum_capacity(4096);
    for (auto cap : {limit, limit.with_storage(xo::XStorage::Pinned),
                     limit.with_growth(xo::XGrowPolicy::Automatic), xo::relocating(4096)}) {
        auto b = Buffer::create(256, cap);
        auto s = b.root().name();
        const auto last = 4096 - used_of(b) - 1;
        const std::string first(2500, 'a');
        need(s.assign(first), "full: first");
        const auto part = b.plain_root().name.view().substr(100, 600);
        need(s.append(part) && s.copy() == first + first.substr(100, 600), "full: tail alias");
        need(s.append(std::string(last - s.size(), 'b')) && used_of(b) == 4096,
             "full: last payload byte");
        const auto saved = image_of(b);
        need(!s.append("!") && b.error() == xo::XErrc::capacity_exceeded && image_of(b) == saved,
             "full: true exhaustion");
    }

    auto b = Buffer::create(4096, limit);
    auto name = b.root().name();
    need(name.assign(std::string(1800, 'x')), "full: initial text");
    auto item = b.root().items().emplace_back();
    item.id() = 42;
    auto note = item.note();
    need(note.assign(std::string(1200, 'y')), "full: nested text");
    const auto before = image_of(b);
    const auto epoch = b.raw().epoch();
    const auto other = b.plain_root().items[0].note.view().substr(100, 600);
    xo::detail::fail_next_vm_operation(xo::detail::VmOperation::Prepare);
    need(!name.append(other) && b.error() == xo::XErrc::out_of_storage &&
             b.raw().epoch() == epoch && image_of(b) == before, "full: failed install");
    xo::detail::clear_vm_failures();
    b.clear_error();
    const auto status = b.transact([&](xo::XRef<Player> root) {
        root.gold() = 55;
        need(name.append(other), "full: transaction");
        need(b.raw().epoch() != epoch && item.id().get() == 42, "full: retained element");
        return false;
    });
    need(!status && status.code() == xo::XErrc::aborted && image_of(b) == before && b.ok(),
         "full: rollback");
    need(!b.edit([&](Player&) { (void)name.append(std::string(600, 'z')); }) &&
             b.error() == xo::XErrc::capacity_exceeded && image_of(b) == before, "full: pin");
    b.clear_error();

    xo::XDeltaBaseline touched(17), full(17);
    xo::XDeltaCursor cursor;
    xo::XDeltaOptions options;
    options.touched_only = true;
    auto replica = Buffer::create(4096, limit);
    const auto sync = [&] {
        std::string d, ref;
        (void)b.save_delta_into(d, touched, options);
        (void)b.save_delta_into(ref, full);
        need(!d.empty() && d == ref && xbuffer_test::apply_checked(replica, d, cursor).has_value() &&
                 image_of(replica) == image_of(b), "full: touched delta");
    };
    sync();
    need(!replica.root().name().append(std::string(600, 'z')) &&
             replica.error() == xo::XErrc::capacity_exceeded && image_of(replica) == before, "full: replica");
    replica.clear_error();
    const auto alias = b.plain_root().items[0].note.view().substr(100, 600);
    need(name.append(alias) && name.copy() == std::string(1800, 'x') + std::string(600, 'y') &&
             note.copy() == std::string(1200, 'y'), "full: source in another block");
    sync();
    const auto from_name = b.plain_root().name.view().substr(400, 1480);
    need(note.assign(from_name) && note.copy() == std::string(1400, 'x') + std::string(80, 'y') &&
             item.id().get() == 42, "full: nested assign");
    sync();
    auto wire = b.try_save_verified();
    need(wire && Buffer::try_load(wire.value()).has_value(), "full: verified round trip");
    auto stale = b.root().name();
    (void)b.reset();
    need(!stale.append("!") && b.error() == xo::XErrc::stale, "full: stale proxy");
}

// The logical tail is full, but a retired block can serve new nested
// strings. A failed write must not consume it. Exercise both allocation
// paths with a source in the same buffer and a previously inline head.
void first_blocks_and_overwrite() {
    auto b = Buffer::create(4096, xo::maximum_capacity(4096));
    auto rows = b.root().items();
    auto name = b.root().name();
    const std::string text(64, 'a');
    need(name.assign("abcdef") && name.assign(b.plain_root().name.view().substr(1, 4)) &&
             name.copy() == "bcde", "first: overlapping inline source");
    const auto image = [&] { return std::string(b.raw().data(), b.raw().get_size()); };
    const auto before = image();
    need(!name.assign(std::string(8192, 'x')) && !rows.emplace_back().valid() &&
             !name.assign(text) && b.error() == xo::XErrc::capacity_exceeded && image() == before,
         "first: no allocation after failure");
    b.clear_error();
    const auto status = b.transact([&](auto) {
        need(name.assign(text) && rows.emplace_back().note().assign(b.plain_root().name.view()),
             "first: hooked allocation");
        return false;
    });
    need(!status && b.ok() && image() == before && rows.empty(), "first: rollback");
    const auto* base = b.raw().data();
    auto second = rows;
    need(name.assign(text) && rows.emplace_back().note().assign(b.plain_root().name.view()) &&
             second.emplace_back().note().assign("small"), "first: retry after rollback");
    const auto& r = b.plain_root();
    const char* p = r.name.data();
    need(name.assign(r.name.view().substr(2, 40)) && r.name.data() == p && p[40] == '\0' &&
             name.copy() == text.substr(2, 40) && r.items.size() == 2 && r.items[0].note.view() == text &&
             r.items[1].note.view() == "small" && b.raw().data() == base && b.try_save_verified(),
         "first: overlapping heap source and two writers");
}

// At a full ordinary tail, consuming a hole before the room check can
// leave the untracked writer on a different layout from the transaction.
void ordinary_first_block_preflight() {
    constexpr unsigned limit = 16384;
    using B = xo::XBuffer<pl::Strings>;
    auto run = [&](bool tx) {
        auto b = B::create(limit, xo::maximum_capacity(limit));
        auto v = b.root().text();
        need(v.reserve(4), "preflight: reserve heads");
        auto first = v.emplace_back();
        auto guard = v.emplace_back();
        auto last = v.emplace_back();
        auto fill = v.emplace_back();
        need(first.assign(std::string(1023, 'o')) && guard.assign(std::string(64, 'g')) &&
                 first.assign(std::string(2048, 'n')), "preflight: hole");
        const auto tail = limit - b.raw().arena()->used_end;
        need(fill.assign(std::string(tail - 1, 'f')) && b.raw().arena()->used_end == limit &&
                 b.raw().free_block_bytes() >= 72, "preflight: full tail");
        const auto write = [&](auto) { return last.assign(std::string(64, 'v')); };
        const bool ok = tx ? bool(b.transact(write)) : write(b.root());
        need(ok && b.ok() && last.copy() == std::string(64, 'v'), "preflight: assign");
        return std::string(b.raw().data(), b.raw().arena()->used_end);
    };
    need(run(false) == run(true), "preflight: same layout with and without hooks");
}

// Distinguish in-capacity, tail-delta and fresh-block requests. At the
// maximum a replacement grows the block at the end in place too.
void exact_batches() {
    using B = xo::XBuffer<pl::Ints>;
    for (unsigned which = 0; which != 9; ++which) {
        auto b = B::create(4096, pinned(4096));
        auto v = b.root().v();
        const auto* base = b.raw().data();
        const auto epoch = b.raw().epoch();
        const auto n = unsigned((4096 - b.raw().arena()->used_end) / sizeof(std::int32_t));
        const auto half = n / 2;
        const std::vector<std::int32_t> data(n, 42);
        if (which == 0) {
            need(v.reserve(n) && v.resize(1) && b.plain_root().v.capacity() == n, "exact: reserved resize");
            need(v.resize(n), "exact: fill reservation");
        } else if (which == 1) {
            need(v.assign(data), "exact: assignment");
        } else if (which == 2) {
            need(b.edit([&](auto& row) { row.v.assign_range(data); }), "exact: raw exact assignment");
        } else {
            need(v.reserve(half) && v.append(half, 42), "exact: half");
            const auto* const prev = b.plain_root().v.data();
            const auto image = [&] { return std::string(b.raw().data(), b.raw().arena()->used_end); };
            const auto before = image();
            auto append_alias = [&] { return v.append(std::span<const std::int32_t>(prev, half)); };
            if (which == 3) need(v.resize(n), "exact: resize");
            if (which == 4) need(v.append(half, 42), "exact: fill");
            if (which == 5) need(append_alias(), "exact: alias");
            if (which == 6) need(b.edit([&](auto& row) { row.v.resize(n); }), "exact: raw resize");
            if (which == 7) {
                auto st = b.transact([&](auto) {
                    need(append_alias() && v.get(n - 1) == 42, "exact: alias in transaction");
                    return false;
                });
                need(!st && image() == before && b.ok() && append_alias(), "exact: alias after undo");
            }
            if (which == 8) need(v.assign(data), "exact: replacement");
            need(b.plain_root().v.data() == prev && v.get(half - 1) == 42, "exact: tail changed");
        }
        need(v.size() == n && v.get(n - 1) == (which == 0 || which == 3 || which == 6 ? 0 : 42) &&
                 b.raw().data() == base && b.raw().epoch() == epoch && b.try_save_verified(), "exact: result");
    }
}

// Two copies keep the same head but see each other's changes to size and
// capacity. Cross the reserved end with a stale cached size in both directions.
void shared_push_length() {
    using Four = xo::XBuffer<pl::Four>;
    auto b = Four::create(4096);
    auto a = b.root().values();
    need(a.reserve(2048), "shared push: reserve");
    auto other = a;
    const auto cap = a.capacity();
    for (std::uint32_t i = 0; i < cap; ++i)
        need((i % 2 ? a : other).push_back(i), "shared push: alternate");
    need(other.push_back(cap) && a.size() == cap + 1, "shared push: grow at actual end");
    for (std::uint32_t i = 0; i <= cap; ++i)
        need(a.get(i) == i, "shared push: preserve order");
    other.clear();
    need(a.push_back(7) && other.push_back(8), "shared push: refill");
    a.pop_back();
    other.emplace_back() = 9;
    need(a.size() == 2 && a.get(0) == 7 && a.get(1) == 9 && b.try_save_verified(),
         "shared push: emplace sees current length");
}

// A failed reserve returns no cached address. The next push still has
// to find the existing vector. A failed stale write must keep reporting
// stale, even when the slow path has already discarded the old address.
void refill_after_miss() {
    using Four = xo::XBuffer<pl::Four>;
    auto b = Four::create(4096, xo::maximum_capacity(kMax));
    auto v = b.root().values();
    need(v.reserve(2048), "refill: reserve");
    auto other = v;
    for (unsigned n = 0; n != 4; ++n) {
        other.clear();
        need(!v.reserve(kMax) && b.error() == xo::XErrc::capacity_exceeded, "refill: refusal");
        b.clear_error();
        for (unsigned j = 0; j != 64; ++j)
            need(v.push_back(n * 64 + j), "refill: retry without reserve");
        need(other.size() == 64 && other.get(0) == n * 64 && other.get(63) == n * 64 + 63,
             "refill: current length and data");
    }
    const auto before = b.save_verified();
    need(b.raw().try_reload_verified<pl::Four>(before).has_value(), "refill: reload");
    for (int retry = 0; retry != 2; ++retry) {
        need(!v.push_back(99) && b.error() == xo::XErrc::stale, "refill: repeated stale push");
        b.clear_error();
    }
    need(b.save_verified() == before, "refill: stale attempt changed image");
}

// A successful reserve may seed the next push. Keep observing the live
// header, hooks and owner even if the vector already had enough capacity.
void first_array_across_small_limit() {
    using B = xo::XBuffer<pl::Four>;
    for (unsigned n : {1023u, 1024u, 1025u, 2048u}) {
        auto b = B::create(16384);
        auto v = b.root().values();
        const auto used = b.raw().arena()->used_end;
        const auto undo = b.transact([&](auto) {
            need(v.reserve(n) && v.push_back(42), "first array: transaction");
            return false;
        });
        need(!undo && b.ok() && v.empty() && !v.capacity() && b.raw().arena()->used_end == used,
             "first array: rollback");
        need(v.reserve(n) && v.capacity() == n && b.raw().arena()->used_end == used + ((4u * n + 7u) & ~7u),
             "first array: rounded extent");
        for (unsigned i = 0; i < n; ++i) need(v.push_back(i), "first array: push");
        need(v.get(n - 1) == n - 1 && b.try_save_verified(), "first array: read");
    }
}

void reserved_writes() {
    using Four = xo::XBuffer<pl::Four>;
    auto b = Four::create(256, pinned(kMax));
    const auto base = b.raw().data();
    const auto epoch = b.raw().epoch();
    auto v = b.root().values();
    need(v.reserve(2048), "reserved: initial capacity");
    for (unsigned i = 0; i < 2048; ++i) need(v.push_back(i), "reserved: fill");
    for (unsigned i = 0; i < 2048; ++i) need(v.get(i) == i, "reserved: ordered contents");
    auto other = b.root().values();
    other.pop_back();
    need(other.reserve(2048) && v.push_back(23), "reserved: stale size");
    const auto old = reinterpret_cast<std::uintptr_t>(b.plain_root().values.data());
    need(b.root().a().assign(std::string(512, 'x')) && other.reserve(4096) &&
             reinterpret_cast<std::uintptr_t>(b.plain_root().values.data()) != old,
         "reserved: another writer moved the array");
    need(v.push_back(24) && other.push_back(25) && v.size() == 2050 && v.get(2047) == 23 &&
             v.get(2048) == 24 && v.get(2049) == 25, "reserved: read current data and length");

    const auto image = [&] { return std::string(b.raw().data(), b.raw().arena()->used_end); };
    const auto before = image();
    need(!v.reserve(kMax) && b.error() == xo::XErrc::capacity_exceeded &&
             !v.reserve(5000) && image() == before, "reserved: atomic failure");
    b.clear_error();
    need(v.reserve(4096), "reserved: retry");
    const auto tx = b.transact([&](auto) {
        need(v.push_back(26) && other.reserve(5000) && other.push_back(27), "reserved: transaction");
        return false;
    });
    need(!tx && b.ok() && image() == before, "reserved: rollback");

    xo::XDeltaOptions options;
    options.touched_only = true;
    xo::XDeltaBaseline touched(31), whole(31);
    std::string dt, dw;
    const auto sync = [&] {
        (void)b.save_delta_into(dt, touched, options);
        (void)b.save_delta_into(dw, whole);
        need(!dt.empty() && dt == dw, "reserved: touch log differs from full delta");
    };
    sync();
    need(v.reserve(4096) && v.push_back(28) && other.reserve(5000) && other.push_back(29),
         "reserved: tracked writes");
    sync();
    need(v.get(2050) == 28 && other.get(2051) == 29 && b.raw().data() == base &&
             b.raw().epoch() == epoch && b.try_save_verified(), "reserved: address or layout changed");

    auto nested = xo::XBuffer<IntRoot>::create(256, pinned(kMax));
    auto rows = nested.root().v();
    need(rows.resize(1), "reserved: nested setup");
    auto child = rows[0].ints();
    need(child.reserve(32), "reserved: nested reserve");
    rows.clear();
    need(!child.push_back(7) && nested.error() == xo::XErrc::out_of_range && rows.empty(), "reserved: removed child must resolve again");
}

// A cached vector or map belongs to the old lineage even at the same address.
void cached_writes() {
    auto b = xo::XBuffer<pl::Cached>::create(4096, pinned(4096));
    for (bool reload : {false, true}) {
        auto v = b.root().v();
        auto m = b.root().m();
        need(v.push_back(1) && m.try_emplace(2, 3), "cached: prime cached heads");
        auto saved = b.root().v();
        need(saved.reserve(64), "cached: reserve before replacing lineage");
        const auto* base = b.raw().data();
        if (reload) {
            auto wire = b.save_verified();
            need(b.raw().try_reload_verified<pl::Cached>(wire).has_value(), "cached: reload cached heads");
        } else (void)b.reset();
        const auto before = b.save_verified();
        need(!saved.push_back(8) && b.error() == xo::XErrc::stale, "cached: stale after replacement");
        b.clear_error();
        need(!v.push_back(4) && b.error() == xo::XErrc::stale, "cached: stale push");
        b.clear_error();
        need(!v.emplace_back() && b.error() == xo::XErrc::stale, "cached: stale emplace");
        b.clear_error();
        need(!m.try_emplace(7, 8) && b.error() == xo::XErrc::stale, "cached: stale map");
        b.clear_error();
        need(b.raw().data() == base && b.save_verified() == before, "cached: stale write changed image");
    }
}

// A fresh run itself fits, but the old element's nested string does not. The
// no-exception builds refuse before anything changes; with exceptions part of
// the new run may have been built when the write throws. Neither publishes it.
void nested_copy_growth() {
    constexpr bool preflight = XBUFFER_NO_EXCEPTIONS;
    for (unsigned excess : {1u, 0u}) for (bool raw : {false, true}) {
        auto b = xo::XBuffer<IntRoot>::create(4096, pinned(4096));
        auto v = b.root().v();
        need(v.resize(1) && v[0].ints().append(25, 42), "nested: initial");
        auto image = [&] { return std::string(b.raw().data(), b.raw().arena()->used_end); };
        const auto before = image();
        // The new prefix owns a copy of the 100-byte vector, rounded to 104.
        const auto n = unsigned((4096 - before.size() - 104) / sizeof(CopyInts)) + excess;
        const bool ok = raw ? b.edit([&](IntRoot& r) { r.v.resize(n); }) : v.resize(n);
        need(ok == !excess && v.size() == (ok ? n : 1u) && v[0].ints().size() == 25 && v[0].ints().get(24) == 42,
             "nested: exact fit, or an unchanged value");
        if (ok) {
            need(b.ok() && b.try_save_verified(), "nested: image");
        } else {
            need(b.error() == xo::XErrc::capacity_exceeded && (!preflight || image() == before), "nested: published");
        }
    }
    for (unsigned excess : {8u, 4u, 1u, 0u}) for (bool raw : {false, true}) {
        auto b = xo::XBuffer<CopyRoot>::create(4096, pinned(4096));
        auto v = b.root().v();
        const std::string note(100, 'z');
        need(v.resize(1) && v[0].text().assign(note), "copy: initial");
        auto image = [&] { return std::string(b.raw().data(), b.raw().arena()->used_end); };
        const auto before = image();
        const auto n = unsigned((4096 - before.size() - 104) / sizeof(CopyOnly)) + excess;
        const bool ok = raw ? b.edit([&](CopyRoot& r) { r.v.resize(n); }) : v.resize(n);
        if (!excess) {
            need(ok && b.ok() && v.size() == n && v[0].text().copy() == note &&
                     b.try_save_verified(), "copy: exact fit rejected");
            continue;
        }
        need(!ok && b.error() == xo::XErrc::capacity_exceeded && v.size() == 1 &&
                 v[0].text().copy() == note && (!preflight || image() == before), "copy: failed resize published");
        b.clear_error();
        need(v.resize(2) && v[0].text().copy() == note, "copy: retry");
    }
}

void interleaved_growth() {
    Buffer b = Buffer::create(kMax, xo::maximum_capacity(kMax));
    auto items = b.root().items();
    need(items.resize(4), "skew: items");
    auto first = items[0].note();
    auto second = items[1].note();
    const std::string cold(27648, 'c');
    need(items[2].note().assign(cold) && items[3].note().assign(cold), "skew: cold notes");
    const auto limit = (kMax - used_of(b) - 16) / 64;
    unsigned layouts = 0;
    for (unsigned i = 0; i < limit; ++i) {
        const auto epoch = b.raw().epoch();
        need((i % 2 ? second : first).append(std::string(64, i % 2 ? 'b' : 'a')), "skew: append");
        layouts += epoch != b.raw().epoch();
        need(used_of(b) <= b.get_size() && b.get_size() <= kMax, "skew: bounds");
    }
    need(layouts < 16 && first.copy() == std::string(64 * ((limit + 1) / 2), 'a') &&
             second.copy() == std::string(64 * (limit / 2), 'b') &&
             items[2].note().copy() == cold && items[3].note().copy() == cold, "skew: relayouts or contents");
}

// Containers written until the first refusal. Proxies may lay the content out
// again: at least 99 % of a 64 KiB or 1 MiB maximum is used, 95 % of 4 KiB,
// with few relayouts. Plain references in a pin scope and a Pinned buffer
// keep every address and take half of what is left instead of doubling.
void filled_to_the_maximum() {
    using B = xo::XBuffer<pl::Full>;
    struct Load {
        const char* name;
        unsigned relayouts;  // at most, per maximum
        bool (*write)(B&, unsigned);
        unsigned in_place;   // percent used without a relayout (pinned, edit())
    };
    static const auto write_text = [](B& b, unsigned i, unsigned n) {
        const std::string part(16, static_cast<char>('a' + i % n));
        auto r = b.root();
        switch (i % n) {
        case 0: return r.a().append(part);
        case 1: return r.b().append(part);
        case 2: return r.c().append(part);
        default: return r.d().append(part);
        }
    };
    const Load loads[] = {
        {"one string", 0, [](B& b, unsigned i) { return write_text(b, i, 1); }, 99},
        {"four strings", 8, [](B& b, unsigned i) { return write_text(b, i, 4); }, 25},
        {"one vector", 0, [](B& b, unsigned i) { return b.root().v().push_back(i); }, 99},
        {"two vectors", 8, [](B& b, unsigned i) { return i % 2 ? b.root().v().push_back(i) : b.root().w().push_back(i); }, 40},
        {"set", 0, [](B& b, unsigned i) { return b.root().s().insert(i); }, 99},
        {"set and map", 14, [](B& b, unsigned i) { return i % 2 ? b.root().s().insert(i) : b.root().m().try_emplace(i, i); }, 40},
        {"edit: string", 0, [](B& b, unsigned) { return bool(b.edit([](pl::Full& f) { f.a.append("0123456789abcdef"); })); }, 99},
        {"edit: vector", 0, [](B& b, unsigned i) { return bool(b.edit([&](pl::Full& f) { f.v.push_back(i); })); }, 99},
        {"edit: range", 0, [](B& b, unsigned i) {
             const std::uint64_t some[3]{i, i, i};
             return bool(b.edit([&](pl::Full& f) { f.v.append_range(some); }));
         }, 73}, // (append_range always takes a new block)
    };
    for (const std::size_t maximum : {std::size_t(4096), kMax, std::size_t(1) << 20}) {
        for (const bool pin : {false, true}) {
            for (const Load& load : loads) {
                const std::string where = std::string("filled: ") + load.name + (pin ? ", pinned " : " ") + std::to_string(maximum);
                B b = B::create(256, pin ? pinned(maximum) : xo::maximum_capacity(maximum));
                unsigned n = 0, relayouts = 0;
                const char* const data = b.raw().data();
                for (auto epoch = b.raw().epoch(); load.write(b, n); ++n) {
                    // (A payload move advances the epoch too.)
                    if (b.raw().epoch() != epoch && b.get_size() == maximum) ++relayouts;
                    epoch = b.raw().epoch();
                }
                need(b.error() == xo::XErrc::capacity_exceeded, where + ": not capacity_exceeded");
                b.clear_error();
                const auto wire = b.save_compact(kPlain);
                const bool proxy = std::strncmp(load.name, "edit", 4) != 0;
                const unsigned percent = proxy && !pin ? 99u : load.in_place;
                need(wire.size() >= maximum / 100 * (percent == 99 && maximum == 4096 ? 95u : percent),
                     where + ": only " + std::to_string(wire.size()) + " bytes used");
                need(!pin || (relayouts == 0 && b.raw().data() == data), where + ": the content moved");
                need(relayouts <= load.relayouts, where + ": " + std::to_string(relayouts) + " relayouts");
                need(B::try_load(wire).has_value(), where + ": not loadable");
                const auto& f = b.plain_root();
                std::uint64_t sum = 0;
                for (const auto x : f.v) sum += x;
                for (const auto x : f.w) sum += x;
                for (const auto x : f.s) sum += x;
                for (const auto& [k, x] : f.m) sum += x;
                const std::size_t chars = f.a.size() + f.b.size() + f.c.size() + f.d.size();
                const std::size_t elements = f.v.size() + f.w.size() + f.s.size() + f.m.size();
                const bool strings = chars != 0, range = std::strcmp(load.name, "edit: range") == 0;
                need(strings ? chars == std::size_t(n) * 16
                             : elements == n * (range ? 3u : 1u) && sum == std::uint64_t(n) * (n - 1u) / 2u * (range ? 3u : 1u),
                     where + ": lost or changed values");
            }
        }
    }
}

// The same writes until the first refusal inside one edit() scope, on storage
// that starts far below the maximum: the scope goes on in windows, where a
// write takes the smaller block too. No address changes before the scope ends.
void filled_in_one_scope() {
    using B = xo::XBuffer<pl::Full>;
    struct Load {
        const char* name;
        unsigned percent;
        void (*write)(B&, pl::Full&, unsigned);
    };
    const Load loads[] = {
        {"string", 99, [](B&, pl::Full& f, unsigned) { f.a.append("0123456789abcdef"); }},
        {"vector", 99, [](B&, pl::Full& f, unsigned i) { f.v.push_back(i); }},
        {"set", 99, [](B&, pl::Full& f, unsigned i) { f.s.insert(i); }},
        {"two vectors", 40, [](B&, pl::Full& f, unsigned i) { (i % 2 ? f.v : f.w).push_back(i); }},
        // (A proxy write makes its room first: its block may stay behind.)
        {"string, proxy", 55, [](B& b, pl::Full&, unsigned) { (void)b.root().a().append("0123456789abcdef"); }},
        {"vector, proxy", 55, [](B& b, pl::Full&, unsigned i) { (void)b.root().v().push_back(i); }},
        {"two vectors, proxy", 40, [](B& b, pl::Full&, unsigned i) {
             (void)(i % 2 ? b.root().v().push_back(i) : b.root().w().push_back(i));
         }},
    };
    for (const std::size_t maximum : {std::size_t(300000), std::size_t(1) << 20, std::size_t(5) << 20}) {
        for (const Load& load : loads) {
            const std::string where = std::string("one scope: ") + load.name + " " + std::to_string(maximum);
            B b = B::create(256, xo::maximum_capacity(maximum));
            unsigned n = 0;
            bool stayed = true, split = false;
            const bool ok = bool(b.edit([&](pl::Full& f) {
                const std::string kept = "a string that stays where it is while the scope lasts";
                f.d.assign(kept);
                const char* const at = f.d.data();
                const auto count = [&] { return f.a.size() + f.v.size() + f.w.size() + f.s.size(); };
                const auto write = [&] {
                    const auto before = count();
#if !XBUFFER_NO_EXCEPTIONS
                    try {
                        load.write(b, f, n);
                    } catch (const xo::XBadAlloc&) {
                    }
#else
                    load.write(b, f, n);
#endif
                    return count() != before;
                };
                while (write()) ++n;
                stayed = f.d.data() == at && f.d.view() == kept;
                split = b.raw().split();
                load.write(b, f, n); // (refused again: the scope's result)
            }));
            need(!ok && b.error() == xo::XErrc::capacity_exceeded, where + ": " + xo::to_string(b.error()));
            b.clear_error();
            need(stayed && split, where + ": an address in the scope changed, or no window");
            const auto& f = b.plain_root();
            std::uint64_t sum = 0;
            for (const auto x : f.v) sum += x;
            for (const auto x : f.w) sum += x;
            for (const auto x : f.s) sum += x;
            need(f.a.size() != 0 ? f.a.size() == std::size_t(n) * 16
                                 : f.v.size() + f.w.size() + f.s.size() == n && sum == std::uint64_t(n) * (n - 1u) / 2u,
                 where + ": lost or changed values");
            const auto wire = b.save_compact(kPlain);
            need(wire.size() >= maximum / 100 * load.percent, where + ": only " + std::to_string(wire.size()) + " bytes used");
            need(b.get_size() <= maximum && B::try_load(wire, xo::maximum_capacity(maximum)).has_value(), where + ": not loadable");
        }
    }
    // The last block holds heads, so it cannot go on in a window.
    for (const std::size_t maximum : {std::size_t(300000), std::size_t(1) << 20}) {
        auto b = xo::XBuffer<pl::Strings>::create(256, xo::maximum_capacity(maximum));
        unsigned n = 0;
        const bool ok = bool(b.edit([&](pl::Strings& s) {
            do ++n, s.text.emplace_back("short");
            while (s.text.size() == n);
        }));
        need(!ok && b.error() == xo::XErrc::capacity_exceeded, std::string("one scope: heads: ") + xo::to_string(b.error()));
        b.clear_error();
        const auto& text = b.plain_root().text;
        need(text.size() >= n - 1u && text.size() * sizeof(xo::XString) >= maximum / 100 * 40, "one scope: heads: "
             + std::to_string(text.size()) + " elements");
        for (const auto& x : text) need(x.view() == "short", "one scope: heads: a changed value");
        need(xo::XBuffer<pl::Strings>::try_load(b.save_verified(), xo::maximum_capacity(maximum)).has_value(),
             "one scope: heads: not loadable");
    }
}

// A full buffer with one free block: a container whose doubled block fits
// nowhere takes it, inside a scope too.
void free_block_at_the_maximum() {
    using B = xo::XBuffer<pl::Full>;
    for (const bool pin : {false, true}) {
        for (int how = 0; how < 5; ++how) {
            const std::string where = "free block: " + std::to_string(how) + (pin ? " pinned" : "");
            B b = B::create(256, pin ? pinned(4096) : xo::maximum_capacity(4096));
            auto r = b.root();
            const std::vector<std::uint64_t> fifty(50, 7), three(3, 7);
            need(r.a().assign(std::string(600, 'a')) && r.c().assign(std::string(399, 'c')) && r.v().assign(fifty), where + ": setup");
            need(r.a().assign(std::string(700, 'a')) && b.raw().free_region_count() != 0, where + ": a free block");
            need(r.b().assign(std::string(4096 - b.raw().arena()->used_end - 9, 'b')), where + ": the rest");
            const std::string more(100, 'd');
            bool ok = true;
            if (how == 0) ok = bool(b.edit([&](pl::Full& f) { f.c.append(more); }));
            if (how == 1) ok = bool(b.edit([&](pl::Full& f) { f.v.push_back(7); }));
            if (how == 2) ok = bool(b.edit([&](pl::Full& f) { f.v.append_range(three); }));
            if (how == 3) ok = bool(b.edit([&](pl::Full&) { (void)b.root().c().append(more); }));
            if (how == 4) ok = bool(b.edit([&](pl::Full&) { (void)b.root().v().push_back(7); }));
            need(ok && b.ok(), where + ": " + xo::to_string(b.error()));
            const auto& f = b.plain_root();
            const std::size_t added = how == 2 ? 3 : how == 1 || how == 4 ? 1 : 0;
            need(f.c.view() == std::string(399, 'c') + (added ? "" : more), where + ": the string");
            need(f.v.size() == 50 + added && std::count(f.v.begin(), f.v.end(), 7u) == std::ptrdiff_t(50 + added), where + ": the vector");
            need(B::try_load(b.save_verified()).has_value(), where + ": not loadable");
        }
    }
}

// A first block that fits only after a relayout, in a buffer whose storage is
// still smaller than its maximum: the storage grows with it.
void first_block_at_the_maximum() {
    using B = xo::XBuffer<pl::Full>;
    constexpr std::size_t maximum = 50000;
    const auto limit = xo::maximum_capacity(maximum);
    for (const auto& cap : {limit, limit.with_growth(xo::XGrowPolicy::Explicit), xo::relocating(maximum)}) {
        for (const bool text : {true, false}) {
            B b = B::create(256, cap);
            auto r = b.root();
            need(r.a().assign(std::string(2000, 'a')) && r.b().assign(std::string(14000, 'b')) &&
                     r.a().assign(std::string(3000, 'a')) && r.d().assign(std::string(10000, 'd')), "first block: setup");
            const bool ok = text ? r.c().assign(std::string(21500, 'c'))
                                 : r.v().assign(std::vector<std::uint64_t>(2688, 7));
            need(ok && b.ok(), std::string("first block: ") + xo::to_string(b.error()));
            const auto& f = b.plain_root();
            need(text ? f.c.view() == std::string(21500, 'c') : f.v.size() == 2688 && f.v[2687] == 7, "first block: value");
            need(f.a.view() == std::string(3000, 'a') && f.b.view() == std::string(14000, 'b') &&
                     f.d.view() == std::string(10000, 'd'), "first block: the other fields");
        }
    }
}

// An insertion before the end into spare capacity needs no byte: not refused
// in a full buffer, and no reason to lay its content out again.
void insert_into_spare_capacity() {
    using B = xo::XBuffer<pl::Full>;
    constexpr std::size_t maximum = 8192;
    for (const bool scoped : {false, true}) {
        B b = B::create(maximum, xo::maximum_capacity(maximum));
        auto r = b.root();
        need(r.v().reserve(32) && r.v().append({1, 2, 3}), "spare capacity: setup");
        const std::size_t left = maximum - b.raw().arena()->used_end;
        need(r.c().assign(std::string(left - 1, 'c')) && b.raw().arena()->used_end == maximum, "spare capacity: not full");
        const auto epoch = b.raw().epoch();
        bool ok = false;
        if (scoped) (void)b.edit([&](pl::Full&) { ok = b.root().v().insert(1, 9); });
        else ok = r.v().insert(1, 9);
        need(ok && b.ok(), std::string("spare capacity: ") + xo::to_string(b.error()));
        const auto& v = b.plain_root().v;
        need(b.raw().epoch() == epoch && v.capacity() == 32, "spare capacity: laid out again");
        need(v.size() == 4 && v[0] == 1 && v[1] == 9 && v[2] == 2 && v[3] == 3, "spare capacity: value");
    }
}

// A live tail block needs only its growth, including the final zero and
// rounding. A fresh block of the same length would not fit.
void string_boundary() {
    constexpr std::size_t limit = 4096;
    // (Automatic: only a relayout advances the epoch, no move.)
    for (const std::size_t initial : {std::size_t(256), limit}) {
        Buffer b = Buffer::create(initial, xo::maximum_capacity(limit).with_growth(xo::XGrowPolicy::Automatic));
        auto name = b.root().name();
        const auto last = limit - used_of(b) - 1;
        need(name.assign(std::string(1800, 'a')), "tail: initial");
        const auto epoch = b.raw().epoch();
        need(name.assign(std::string(2500, 'b')), "tail: overwrite");
        need(name.assign(std::string(last, 'c')), "tail: exact fit");
        need(b.ok() && used_of(b) == limit && b.raw().epoch() == epoch &&
                 name.copy() == std::string(last, 'c') && b.plain_root().name.data()[last] == 0,
             "tail: value, terminator or unnecessary relayout");
        const auto image = image_of(b);
        const auto st = b.transact([&](xo::XRef<Player> root) {
            root.gold() = 55;
            (void)root.name().assign(std::string(last + 1, 'x'));
        });
        need(!st && st.code() == xo::XErrc::capacity_exceeded && b.ok() && image_of(b) == image,
             "tail: transaction did not roll back");
        Buffer a = Buffer::create(initial, xo::maximum_capacity(limit));
        auto s = a.root().name();
        const std::string first(1800, 'z');
        need(s.assign(first), "append: initial");
        const auto part = a.plain_root().name.view().substr(100, 700);
        need(s.append(part) && s.copy() == first + first.substr(100, 700) &&
                 a.plain_root().name.capacity() == 3600, "append: self-view");
        Buffer fresh = Buffer::create(initial, xo::maximum_capacity(limit));
        need(fresh.root().name().assign(std::string(last, 'f')) && used_of(fresh) == limit,
             "fresh: exact fit");
    }
    // Not at the end: a replacement needs a whole new block, which only a
    // relayout makes room for.
    for (const bool pin : {false, true}) {
        Buffer b = Buffer::create(limit, pin ? pinned(limit) : xo::maximum_capacity(limit));
        auto name = b.root().name();
        need(name.assign(std::string(1800, 'a')), "non-tail: initial");
        b.root().items().emplace_back().note() = std::string(512, 'n');
        need(b.ok(), "non-tail: setup");
        const auto before = b.save_compact(kPlain);
        const std::string longer(2500, 'b');
        need(name.assign(longer) == !pin, "non-tail: a live block credited, or no relayout");
        if (pin) {
            need(b.error() == xo::XErrc::capacity_exceeded, "non-tail: not capacity_exceeded");
            b.clear_error();
            need(b.save_compact(kPlain) == before, "non-tail: value changed");
        } else {
            need(name == longer && b.root().items()[0].note() == std::string(512, 'n'), "non-tail: values");
        }
    }
}

void vector_boundary() {
    using IntsBuffer = xo::XBuffer<pl::Ints>;
    auto b = IntsBuffer::create(256, xo::maximum_capacity(4096));
    auto v = b.root().v();
    const auto last = static_cast<std::uint32_t>((4096 - b.raw().arena()->used_end) / sizeof(std::int32_t));
    need(v.reserve(last / 2), "vector: initial reserve");
    for (std::uint32_t i = 0; i <= last / 2; ++i)
        need(v.push_back(static_cast<std::int32_t>(i)), "vector: tail push");
    need(b.ok() && b.raw().arena()->used_end == 4096 && v.get(last / 2) == std::int32_t(last / 2),
         "vector: exact fit");
    need(!v.reserve(last + 1) && b.error() == xo::XErrc::capacity_exceeded &&
             v.size() == last / 2 + 1, "vector: past limit");

    Buffer p = Buffer::create(256, xo::maximum_capacity(4096));
    auto items = p.root().items();
    const auto count = static_cast<std::uint32_t>((4096 - used_of(p)) / sizeof(pl::Item));
    need(items.reserve(count / 2), "items: initial reserve");
    for (std::uint32_t i = 0; i <= count / 2; ++i)
        items.emplace_back().id() = static_cast<std::int32_t>(i);
    need(p.ok() && items[count / 2].id().get() == std::int32_t(count / 2), "items: tail emplace");
    need(items.reserve(count) && items[1].id().get() == 1, "items: tail reserve");
}

// Count logical grows independently of storage moves. Timing is measured
// separately. Small slot classes can fall back to VM.
void amortized_growth() {
    Buffer b = Buffer::create(256);
    auto items = b.root().items();
    const std::string note(64, 'n');
    unsigned grows = 0;
    auto size = b.raw().get_size();
    bool slots = true;
    const auto observe = [&] {
        const auto after = b.raw().get_size();
        slots &= b.raw().storage_kind() != xo::XStorageKind::Vm;
        need(used_of(b) <= after && after <= b.raw().reservation_limit() &&
                 after <= b.raw().maximum_capacity(), "growth: extent bounds");
        if (after > size) {
            ++grows;
            need(after - size <= 4096 || after - used_of(b) <= 4096, "growth: excess room");
        }
        size = after;
    };
    for (int i = 0; i < 200; ++i) {
        auto v = items.emplace_back();
        v.id() = i;
        observe();
        need(v.note().assign(note), "growth: note");
        observe();
    }
    need(b.ok() && items.size() == 200 && items[0].note().copy() == note && items[199].id().get() == 199,
         "growth: retained proxy");
    if (slots) need(grows <= 32, "growth: too many logical grows");
}

// An exact make_room() is the page budget for each proxy write. Compare
// every prefix, including the crossing writes and the last partial page.
void vm_growth() {
    constexpr std::size_t limit = 24 * 1024 + 352;
    const auto cap = xo::maximum_capacity(limit).with_storage(xo::XStorage::Pinned);
    auto b = Buffer::create(256, cap);
    auto exact = Buffer::create(256, cap);
    const auto start = used_of(b);
    const auto epoch = b.raw().epoch();
    const std::string text(limit - start - 1, 'v');
    auto name = b.root().name();
    auto before = b.get_size();
    unsigned grows = 0;
    for (std::size_t length = 63; length < text.size(); length += 64) {
        need(name.assign(std::string_view(text).substr(0, length)), "vm: assign");
        need(exact.raw().make_room(used_of(b) - start) == xo::XErrc::ok, "vm: exact growth");
        need(b.accessible_bytes() == exact.accessible_bytes() && b.reserved_bytes() == exact.reserved_bytes(),
             "vm: extra pages");
        need(used_of(b) <= b.get_size() && b.get_size() <= limit && b.get_size() - used_of(b) <= 4096,
             "vm: extent bounds");
        grows += b.get_size() > before;
        before = b.get_size();
    }
    need(grows < 100, "vm: short writes not amortized");
    need(name.assign(text) && used_of(b) == limit && b.get_size() == limit && b.raw().epoch() == epoch,
         "vm: exact fit");
    const auto saved = image_of(b);
    const auto status = b.transact([&](xo::XRef<Player> root) {
        root.gold() = 42;
        (void)root.name().assign(text + '!');
    });
    need(!status && status.code() == xo::XErrc::capacity_exceeded && b.ok() && image_of(b) == saved,
         "vm: past-limit rollback");

    // A previously exposed tail needs clearing. Bound the first small
    // regrowth and verify that all exposed slack is zero.
    auto dirty = Buffer::create(16384, cap);
    auto s = dirty.root().name();
    need(s.assign(std::string(4096, 'd')), "vm: dirty setup");
    const auto used = used_of(dirty);
    for (std::size_t i = used; i < dirty.get_size(); ++i) dirty.raw().data()[i] = 'x';
    dirty.shrink_to_fit();
    need(s.assign(std::string(4160, 'e')), "vm: dirty regrowth");
    need(dirty.get_size() > used_of(dirty) && dirty.get_size() <= used + 256, "vm: first dirty step");
    for (std::size_t i = used_of(dirty); i < dirty.get_size(); ++i)
        need(dirty.raw().data()[i] == 0, "vm: dirty slack");

    // After shrinking to an empty root the whole first record should
    // fit in one dirty step, even if the root is smaller than the record.
    auto tiny = Buffer::create(4096, cap);
    tiny.shrink_to_fit();
    const auto initial = tiny.get_size();
    auto item = tiny.root().items().emplace_back();
    const auto extent = tiny.get_size();
    need(item.note().assign(std::string(64, 'n')) && tiny.get_size() == extent && extent <= initial + 256,
         "vm: tiny regrowth needed two steps");
}

// Grow a tail from its own view, crossing a slot boundary with a live
// touch log. The next write grows again inside an aborted transaction.
void tail_delta() {
    Buffer b = Buffer::create(256);
    Buffer replica = Buffer::create();
    xo::XDeltaBaseline touched(17), whole(17);
    xo::XDeltaCursor cursor;
    xo::XDeltaOptions options;
    options.touched_only = true;
    const auto sync = [&] {
        std::string dt, dw;
        (void)b.save_delta_into(dt, touched, options);
        (void)b.save_delta_into(dw, whole);
        need(!dt.empty() && dt == dw, "tail: touch log differs from whole comparison");
        need(xbuffer_test::apply_checked(replica, dt, cursor).has_value() &&
                 image_of(replica) == image_of(b), "tail: replica");
    };
    auto name = b.root().name();
    const std::string first = std::string(340, 'a') + std::string(340, 'b');
    need(name.assign(first), "tail delta: setup");
    sync();
    need(name.append(b.plain_root().name.view().substr(170, 352)) &&
             name.copy() == first + first.substr(170, 352), "tail delta: rebased append");
    sync();
    const auto image = image_of(b);
    auto st = b.transact([](xo::XRef<Player> root) {
        need(root.name().append(std::string(3000, 'x')), "tail delta: transaction growth");
        return false;
    });
    need(!st && st.code() == xo::XErrc::aborted && b.ok() && image_of(b) == image,
         "tail delta: rollback");
    need(name.assign(std::string(2400, 'z')), "tail delta: retained proxy");
    sync();
}

// No relayout inside a pin scope, for a replica, or for a value that lives in
// the payload.
void refusals() {
    // A pin scope: the payload cannot change under plain references.
    {
        Buffer b = near_limit(0);
        auto name = b.root().name();
        const auto image = image_of(b);
        const auto epoch = b.raw().epoch();
        const bool scope = b.edit([&](Player&) { name = std::string(5000, 'n'); });
        need(!scope && b.error() == xo::XErrc::capacity_exceeded, "pin scope: not capacity_exceeded");
        need(image_of(b) == image && b.raw().epoch() == epoch, "pin scope: the buffer changed");
        b.clear_error();
    }
    // A string assigned from a view into the same payload: copied out before
    // the relayout moves it.
    {
        Buffer b = near_limit(0);
        auto root = b.root();
        const auto epoch = b.raw().epoch();
        root.name() = std::string_view(b.plain_root().bag.find(0u)->second.note);
        need(b.ok() && b.raw().epoch() != epoch && root.name().copy() == std::string(4000, 's'),
             "inside view: not assigned across a relayout");
    }
    // A replica: after each delta its bytes are the sender's.
    {
        Buffer s = near_limit(0);
        Buffer rx = Buffer::create(4096, xo::maximum_capacity(kMax));
        xo::XDeltaBaseline base;
        xo::XDeltaCursor cursor;
        std::string d;
        for (int tick = 0; tick < 3; ++tick) {  // a key delta, then small ones
            s.root().gold() = tick;
            (void)s.save_delta_into(d, base);
            const xo::XStatus applied = xbuffer_test::apply_checked(rx, d, cursor);
            need(applied.has_value(), "replica: apply failed: " + applied.error().message);
            need(image_of(rx) == image_of(s), "replica: differs from its sender");
            const auto image = image_of(rx);
            rx.root().items()[3].note() = std::string(6000, 'r');
            need(rx.error() == xo::XErrc::capacity_exceeded,
                 "replica: tick " + std::to_string(tick) + ": not capacity_exceeded");
            need(image_of(rx) == image, "replica: tick " + std::to_string(tick) + ": relayouted");
            rx.clear_error();
        }
        // Content that did not come from a delta is relayouted.
        Buffer copy = rx.clone();
        copy.root().items()[3].note() = std::string(6000, 'r');
        need(copy.ok(), "replica clone: not relayouted");
    }
}
// push_back past the capacity: in place inside the committed payload, out of
// line past it, and refused after a recorded failure.
void push_growth() {
    using IntsBuffer = xo::XBuffer<pl::Ints>;
    auto same = [](IntsBuffer& b, std::int32_t n) {
        return b.read([&](const pl::Ints& r) {
            if (r.v.size() != std::uint32_t(n)) return false;
            for (std::int32_t i = 0; i < n; ++i)
                if (r.v[std::uint32_t(i)] != i) return false;
            return true;
        });
    };
    // In place: the payload has the room, so it stays where it is.
    {
        IntsBuffer b = IntsBuffer::create(std::size_t(64) << 10);
        const char* const data = b.raw().data();
        auto v = b.root().v();
        auto other = b.root().v();  // taken before the growth
        for (std::int32_t i = 0; i < 3000; ++i) need(v.push_back(i), "in place: push_back " + std::to_string(i));
        need(b.ok() && b.raw().data() == data, "in place: the payload moved");
        need(same(b, 3000), "in place: values");
        need(other.size() == 3000 && other.get(2999) == 2999, "in place: the other proxy");
        for (std::int32_t i = 3000; i < 4000; ++i) need(other.push_back(i), "in place: other push_back");
        need(v.push_back(4000) && same(b, 4001), "in place: pushes through both proxies");
    }
    // Out of line: the buffer grows past its first payload.
    {
        IntsBuffer b = IntsBuffer::create(256);
        auto v = b.root().v();
        for (std::int32_t i = 0; i < 20000; ++i) need(v.push_back(i), "out of line: push_back " + std::to_string(i));
        need(b.ok() && same(b, 20000), "out of line: values");
    }
    // A recorded failure: no growth, in place or not, until it is cleared.
    {
        IntsBuffer b = IntsBuffer::create(1024, xo::maximum_capacity(8192));
        auto v = b.root().v();
        std::int32_t n = 0;
        while (v.push_back(n)) ++n;
        need(b.error() == xo::XErrc::capacity_exceeded, "failure: not capacity_exceeded");
        need(n > 0 && same(b, n), "failure: values");
        need(!v.push_back(n) && same(b, n), "failure: a push after it changed the vector");
    }
}
// A long string to a head without a block: the proxies bump its block at the
// end of the payload themselves.
void string_first_block() {
    const std::string long_a(31, 'a');
    const std::string long_b(40, 'b');
    // The bytes of an assignment through edit(): a null head, an inline one,
    // a view into the payload (another element's string) as the source.
    {
        Buffer x = Buffer::create(std::size_t(16) << 10);
        Buffer y = Buffer::create(std::size_t(16) << 10);
        need(x.root().items().reserve(8) && y.root().items().reserve(8), "bytes: reserve");
        auto v = x.root().items();
        for (std::int32_t i = 0; i < 4; ++i) {
            auto e = v.emplace_back();
            e.id() = i;
            need(e.note().assign(long_a + std::to_string(i)), "bytes: assign to a null head");
        }
        need(v[1].note().assign("short") && v[1].note().assign(long_b), "bytes: assign to an inline head");
        auto e4 = v.emplace_back();
        need(e4.note().assign(v[0].note().copy()), "bytes: assign a copy");
        x.read([&](const Player& p) {
            const std::string_view from = p.items[2].note;  // in this payload
            auto e5 = x.root().items().emplace_back();
            need(e5.note().assign(from), "bytes: assign a view into the payload");
        });
        need(y.edit([&](Player& p) {
            for (std::int32_t i = 0; i < 4; ++i) {
                auto& e = p.items.emplace_back();
                e.id = i;
                e.note.assign(long_a + std::to_string(i));
            }
            p.items[1].note.assign("short");
            p.items[1].note.assign(long_b);
            p.items.emplace_back().note.assign(std::string(p.items[0].note));
            p.items.emplace_back().note.assign(std::string(p.items[2].note));
        }), "bytes: edit()");
        need(x.ok() && y.ok(), "bytes: failures");
        need(image_of(x) == image_of(y), "bytes: proxies and edit() differ");
        need(x.root().items()[5].note() == long_a + "2" && x.root().items()[1].note() == long_b, "bytes: values");
    }
    // A free block of the size: taken, the payload's end stays.
    {
        Buffer b = Buffer::create(std::size_t(16) << 10);
        auto v = b.root().items();
        need(v.reserve(8), "free block: reserve");
        for (std::int32_t i = 0; i < 4; ++i) need(v.emplace_back().note().assign(long_a), "free block: assign");
        v.pop_back();
        const std::uint32_t used = used_of(b);
        need(v.emplace_back().note().assign(long_a), "free block: assign again");
        need(b.ok() && used_of(b) == used, "free block: not reused");
        need(v.size() == 4 && v[3].note() == long_a, "free block: value");
    }
    // Too little room: the buffer grows (and moves); every value stays.
    {
        Buffer b = Buffer::create(256);
        auto v = b.root().items();
        for (std::int32_t i = 0; i < 200; ++i) {
            auto e = v.emplace_back();
            e.id() = i;
            need(e.note().assign(long_b + std::to_string(i)), "growth: assign " + std::to_string(i));
        }
        need(b.ok() && v.size() == 200, "growth: size");
        for (std::uint32_t i = 0; i < 200; ++i)
            need(v[i].id() == std::int32_t(i) && v[i].note() == long_b + std::to_string(i), "growth: value");
    }
    // A recorded failure: refused, the head unchanged, until it is cleared.
    {
        Buffer b = Buffer::create(std::size_t(16) << 10, xo::maximum_capacity(std::size_t(16) << 10));
        auto v = b.root().items();
        need(v.reserve(4), "failure: reserve");
        auto e = v.emplace_back();
        need(!b.root().name().assign(std::string(std::size_t(20) << 10, 'x')), "failure: an assignment over the maximum");
        need(b.error() == xo::XErrc::capacity_exceeded, "failure: not capacity_exceeded");
        const std::uint32_t used = used_of(b);
        need(!e.note().assign(long_a) && e.note().empty() && used_of(b) == used, "failure: assigned after it");
        b.clear_error();
        need(e.note().assign(long_a) && e.note() == long_a, "failure: refused after clear_error()");
    }
}
} // namespace

int main() {
    churn(0, 200000);
    churn(1, 50000);
    churn(2, 50000);
    for (int storage = 0; storage < 3; ++storage) {
        proxies_across(storage);
        over_maximum(storage);
    }
    refusals();
    pinned_content();
    long_append();
    full_strings();
    first_blocks_and_overwrite();
    ordinary_first_block_preflight();
    nested_copy_growth();
    exact_batches();
    shared_push_length();
    refill_after_miss();
    first_array_across_small_limit();
    reserved_writes();
    cached_writes();
    interleaved_growth();
    first_block_at_the_maximum();
    insert_into_spare_capacity();
    filled_to_the_maximum();
    filled_in_one_scope();
    free_block_at_the_maximum();
    string_boundary();
    vector_boundary();
    amortized_growth();
    vm_growth();
    tail_delta();
    push_growth();
    string_first_block();
    std::printf("test_proxy_limit: OK\n");
    return 0;
}
