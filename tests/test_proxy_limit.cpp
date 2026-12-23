// Stable never implicitly repacks. The older Explicit tests ("default"
// below) relayout once and ask for the room again before recording
// capacity_exceeded (XBufferCore::relayout_for_room).
//   - map churn at a 64 KiB maximum through proxies on default, Automatic and
//     relocating storage: no failure, and the content equals a std::map mirror;
//   - proxies taken before such a relayout (the root's, a map value's, a
//     vector element's, a string's) read and write the right objects after it;
//   - live data over the maximum: capacity_exceeded, the values unchanged;
//   - a batch scope's expected growth is made the same way;
//   - not in a pin scope, not for a buffer that applied a delta in this epoch
//     (a replica: its layout is its sender's), not for a string assigned from
//     a view into the same payload: capacity_exceeded, nothing relayouted;
//   - a first long append that fits under the maximum succeeds: the room asked
//     for is what the string's growth allocates (the length, or twice the
//     capacity), not twice the length;
//   - push_back past the capacity grows the vector in place when the
//     committed payload has the room (the payload stays), else out of line;
//     two proxies on one vector, and a recorded failure, keep their rules;
//   - the same paths with and without exceptions (this file builds as both).
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace xo = xbuffer;

namespace pl {
struct Small { std::uint32_t id{}; xo::XString text; };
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
struct Groups { xo::XVector<Strings> rows; };
// A trivially copyable leaf with an observable nonzero default. Constructing
// a fresh record must visit both bases, its array, then the last member.
struct Stamp {
    static inline std::uint32_t next{};
    std::uint32_t value = ++next;
};
struct Left { Stamp a; };
struct Right { Stamp b; };
struct Ordered : Left, Right {
    Stamp pair[2];
    xo::XString name;
    Stamp last;
};
struct OrderedRows { xo::XVector<Ordered> rows; };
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
} // namespace pl
XBUFFER_RECORD(pl::Small, id, text)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Small, "test.proxy_limit.Small")
template<> inline constexpr std::size_t xbuffer::default_maximum_capacity<pl::Small> = 960;
XBUFFER_RECORD(pl::Item, id, count, note)
XBUFFER_RECORD(pl::Player, gold, name, items, bag)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Player, "test.proxy_limit.Player")
XBUFFER_RECORD(pl::Strings, text)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Strings, "test.proxy_limit.Strings")
XBUFFER_RECORD(pl::Groups, rows)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Groups, "test.proxy_limit.Groups")
XBUFFER_RECORD(pl::Stamp, value)
XBUFFER_RECORD(pl::Left, a)
XBUFFER_RECORD(pl::Right, b)
XBUFFER_RECORD_DERIVED(pl::Ordered, (pl::Left, pl::Right), pair, name, last)
XBUFFER_RECORD(pl::OrderedRows, rows)
XBUFFER_RECORD(pl::Four, id, values, a, b, c, d)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Four, "test.proxy_limit.Four")
XBUFFER_RECORD(pl::Cached, v, m)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Cached, "test.proxy_limit.Cached")
XBUFFER_RECORD(pl::Ints, tag, v)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Ints, "test.proxy_limit.Ints")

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
            need(!name.append(std::string(600, 'c')) && b.error() == xo::XErrc::capacity_exceeded,
                 where + ": an append over the maximum was not refused");
            need(name.size() == n && name.copy() == std::string(n, 'a'), where + ": a refused append changed the string");
            b.clear_error();
        }
    }
}

void append_in_place() {
    Buffer b = Buffer::create(4096, xo::stable(4096));
    auto name = b.root().name();
    const auto base = b.raw().data();
    need(name.append({}) && name.append("abc"), "append: null head");
    auto& raw = b.plain_root().name;
    need(name.append(raw.view()) && name.append(raw.view().substr(2)) &&
             raw.is_inline() && name.copy() == "abcabccabc", "append: inline self view");
    need(name.append(raw.view()) && !raw.is_inline(), "append: inline growth");
    raw.reserve(128);
    const auto before = image_of(b);
    const auto status = b.transact([&](auto r) {
        need(r.name().append(raw.view()) && r.name().size() == 40, "append: tx in place");
        return false;
    });
    need(!status && status.code() == xo::XErrc::aborted && image_of(b) == before && b.ok(),
         "append: tx rollback");
    auto current = b.root().name();
    const auto original = current.copy();
    need(!current.append(std::string(5000, 'x')) && b.error() == xo::XErrc::capacity_exceeded,
         "append: expected refusal");
    auto& live = b.plain_root().name;
    need(current.append(live.view().substr(1, 17)) && current.copy() == original + original.substr(1, 17) &&
             b.error() == xo::XErrc::capacity_exceeded, "append: sticky in-place write");
    b.clear_error();
    for (std::size_t count = 31; count <= 65; ++count) {
        std::string data(count, 'x');
        for (std::size_t i = 0; i < count; ++i) data[i] = static_cast<char>(i);
        need(current.assign(data), "append: binary source");
        live.reserve(2 * count);
        auto* const at = live.data();
        need(current.append(live.view()) && current.copy() == data + data && live.data() == at,
             "append: binary self view in place");
    }

    xo::XDeltaBaseline touched(17), full(17);
    xo::XDeltaOptions options;
    options.touched_only = true;
    auto compare = [&] {
        std::string d, ref;
        (void)b.save_delta_into(d, touched, options);
        (void)b.save_delta_into(ref, full);
        need(!d.empty() && d == ref, "append: missed delta");
    };
    compare();
    need(current.append(live.view().substr(1, 31)), "append: tracked heap");
    compare();
    auto item = b.root().items().emplace_back();
    need(item.note().append("abc"), "append: tracked null");
    compare();
    need(item.note().append("def"), "append: tracked inline");
    compare();
    need(b.raw().data() == base && b.ok(), "append: fixed base");
    b.reset();
    need(!current.append("x") && !item.note().append("y") && b.plain_root().name.empty() &&
             b.plain_root().items.empty(), "append: stale proxy reached reset root");
}

// Opting into a fit trades spare capacity for space. The ordinary append
// contract in long_append() above stays independent.
void fitting_strings() {
    const auto limit = xo::maximum_capacity(4096);
    for (auto cap : {limit, limit.with_storage(xo::XStorage::Pinned),
                     limit.with_growth(xo::XGrowPolicy::Automatic), xo::relocating(4096), xo::fitted(4096)}) {
        auto b = Buffer::create(256, cap);
        auto s = b.root().name();
        const auto last = 4096 - used_of(b) - 1;
        const std::string first(2500, 'a');
        need(s.assign(first), "fit: first");
        const auto part = b.plain_root().name.view().substr(100, 600);
        need(b.append_fit(s, part) && s.copy() == first + first.substr(100, 600), "fit: tail alias");
        need(b.append_fit(s, std::string(last - s.size(), 'b')) && used_of(b) == 4096,
             "fit: last payload byte");
        const auto saved = image_of(b);
        need(!b.append_fit(s, "!") && b.error() == xo::XErrc::capacity_exceeded && image_of(b) == saved,
             "fit: true exhaustion");
        need(!b.assign_fit(s, "other") && image_of(b) == saved, "fit: sticky failure");
    }

    auto b = Buffer::create(4096, limit);
    auto name = b.root().name();
    need(name.assign(std::string(1800, 'x')), "fit: initial text");
    auto item = b.root().items().emplace_back();
    item.id() = 42;
    auto note = item.note();
    need(note.assign(std::string(1200, 'y')), "fit: nested text");
    const auto before = image_of(b);
    const auto epoch = b.raw().epoch();
    const auto other = b.plain_root().items[0].note.view().substr(100, 600);
    xo::detail::fail_next_vm_operation(xo::detail::VmOperation::Prepare);
    need(!b.append_fit(name, other) && b.error() == xo::XErrc::out_of_storage &&
             b.raw().epoch() == epoch && image_of(b) == before, "fit: failed install");
    xo::detail::clear_vm_failures();
    b.clear_error();
    const auto status = b.transact([&](xo::XRef<Player> root) {
        root.gold() = 55;
        need(b.append_fit(name, other), "fit: transaction");
        need(b.raw().epoch() != epoch && item.id().get() == 42, "fit: retained element");
        return false;
    });
    need(!status && status.code() == xo::XErrc::aborted && image_of(b) == before && b.ok(),
         "fit: rollback");
    need(!b.edit([&](Player&) { (void)b.append_fit(name, std::string(600, 'z')); }) &&
             b.error() == xo::XErrc::capacity_exceeded && image_of(b) == before, "fit: pin");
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
        need(!d.empty() && d == ref && replica.raw().try_apply_delta_verified<Player>(d, cursor).has_value() &&
                 image_of(replica) == image_of(b), "fit: touched delta");
    };
    sync();
    need(!replica.append_fit(replica.root().name(), std::string(600, 'z')) &&
             replica.error() == xo::XErrc::capacity_exceeded && image_of(replica) == before, "fit: replica");
    replica.clear_error();
    const auto alias = b.plain_root().items[0].note.view().substr(100, 600);
    need(b.append_fit(name, alias) && name.copy() == std::string(1800, 'x') + std::string(600, 'y') &&
             note.copy() == std::string(1200, 'y'), "fit: source in another block");
    sync();
    const auto from_name = b.plain_root().name.view().substr(400, 1480);
    need(b.assign_fit(note, from_name) && note.copy() == std::string(1400, 'x') + std::string(80, 'y') &&
             item.id().get() == 42, "fit: nested assign");
    sync();
    auto wire = b.try_save_verified();
    need(wire && Buffer::try_load(wire.value()).has_value(), "fit: verified round trip");
    auto wrong = Buffer::create();
    need(!wrong.append_fit(name, "!") && wrong.error() == xo::XErrc::invalid_argument && b.ok(),
         "fit: wrong owner");
    auto stale = b.root().name();
    (void)b.reset();
    need(!b.append_fit(stale, "!") && b.error() == xo::XErrc::stale, "fit: stale proxy");
}

// Each typed factory must construct the root exactly once. Exercise
// both arms of a runtime choice, including reuse after destruction.
void typed_factories() {
    // A reflected root constructs each member. Observe the default
    // initializer of the Stamp member, not that of a scalar root field.
    using B = xo::XBuffer<pl::Left>;
    pl::Stamp::next = 0;
    for (unsigned i = 1; i <= 32; ++i) {
        const bool limited = (i % 2) != 0;
        auto b = limited ? B::create(256, xo::stable(960)) : B::create();
        auto r = b.root();
        need(b.ok() && r.valid() && b.plain_root().a.value == i && pl::Stamp::next == i,
             "factory: single root construction");
        need(b.maximum_capacity() == (limited ? 960 : xo::default_maximum_capacity<pl::Left>),
             "factory: capacity selection");
        r.a().value() += 10;
        need(b.plain_root().a.value == i + 10 && b.ok(), "factory: write through new root");
    }
}

// Reacquiring a root inside a transaction must still see the write hook.
// The control can survive a schema change at the same address.
void reacquire_root() {
    auto b = xo::XUntypedBuffer::create<Player>(4032, xo::stable(8192));
    auto* base = b.data();
    need(!b.ref<pl::Small>().valid(), "root: mismatch before first access");
    auto initial = b.ref<Player>();
    need(initial.valid() && !b.ref<pl::Small>().valid(), "root: mismatch with live control");
    for (int i = 1; i <= 64; ++i) b.ref<Player>().gold() += i;
    need(initial.gold().get() == 2080 && b.root<Player>().gold == 2080, "root: repeated access");
    const auto tx = b.transact<Player>([&](auto root) {
        b.ref<Player>().gold() += 17;
        need(root.gold().get() == 2097, "root: transaction visibility");
        return false;
    });
    need(!tx && tx.code() == xo::XErrc::aborted && initial.gold().get() == 2080 && b.ok(),
         "root: rollback of reacquired proxy");
    b.reset<pl::Small>();
    auto small = b.ref<pl::Small>();
    need(b.data() == base && !initial.valid() && !b.ref<Player>().valid() && small.valid(),
         "root: type changed at the same address");
    small.id() += 3;
    need(b.root<pl::Small>().id == 3 && b.ok(), "root: new type");
    b.reset<Player>();
    need(!small.valid() && !initial.valid() && b.ref<Player>().gold().get() == 0 && b.ok(),
         "root: same type again must not revive earlier proxies");
}

// A stable owner never moves to make room. The individual blocks in it
// have their own lifetimes. Do not dereference an invalidated pointer.
void stable_lifetimes(bool use_default) {
    const auto cap = xo::stable(2 * 1024 * 1024);
    auto b = use_default ? Buffer::create(256) : Buffer::create(256, cap);
    auto& p = b.plain_root();
    auto* base = b.raw().data();
    const auto epoch = b.raw().epoch();
    auto r = b.root();
    auto v = r.items();
    auto elem = v.emplace_back();
    elem.id() = 31;
    auto note = elem.note();
    need(note.assign(std::string(128, 'n')), "stable: nested string");
    auto saved = p.items[0].note.view();
    const auto old_element = reinterpret_cast<std::uintptr_t>(&p.items[0]);
    auto name = r.name();
    need(name.assign(std::string(256, 'a')), "stable: name");
    const auto tail = p.name.data();
    need(name.append(std::string(310000, 'b')) && tail == p.name.data() && b.raw().data() == base &&
             &b.plain_root() == &p && reinterpret_cast<std::uintptr_t>(&p.items[0]) == old_element &&
             saved == std::string(128, 'n') && saved.data() == p.items[0].note.data(), "stable: tail in place");
    const auto unrelated = p.name.view();
    need(v.reserve(1024) && reinterpret_cast<std::uintptr_t>(&p.items[0]) != old_element &&
             elem.id().get() == 31 && note.copy() == std::string(128, 'n') &&
             unrelated.data() == p.name.data() && unrelated[300000] == 'b', "stable: move only vector");
    auto* item = &p.items[0];
    need(note.append(unrelated.substr(1000, 5000)) && item == &p.items[0] &&
             p.items[0].note.size() == 5128 && unrelated[5000] == 'b', "stable: move only note");
    const auto before = image_of(b);
    auto transient = v[1];
    need(!transient.valid(), "stable: missing element");
    auto st = b.transact([&](auto root) {
        root.items().emplace_back().id() = 42;
        need(transient.valid() && transient.id().get() == 42, "stable: new index");
        need(root.items().reserve(4096) && root.name().append(std::string(345000, 'r')), "stable: tx move");
        return false;
    });
    need(!st && st.code() == xo::XErrc::aborted && image_of(b) == before && elem.id().get() == 31 &&
             !transient.valid() && b.raw().epoch() == epoch, "stable: rollback paths");
    auto wire = b.save_verified();
    auto copy = use_default ? Buffer::load(wire) : Buffer::load(wire, cap);
    need(copy.growth_policy() == xo::XGrowPolicy::Stable && copy.clone().growth_policy() == copy.growth_policy(),
         "stable: clone and load");
    need(b.raw().try_reload_verified<Player>(wire).has_value() && b.raw().data() == base && !r.valid() &&
             !note.valid() && !name.assign("old") && b.error() == xo::XErrc::stale, "stable: reload");
    b.clear_error();
    need(!note.append("old") && b.error() == xo::XErrc::stale, "stable: stale append");
    b.clear_error();
    need(!v.reserve(1) && b.error() == xo::XErrc::stale, "stable: stale reserve");
    b.clear_error();
    const auto old = b.root();
    auto fresh = b.reset();
    need(!old.valid() && fresh.valid() && fresh.items().size() == 0 && b.raw().data() == base, "stable: reset");
    // Obtain these members *after* reset. Copying an old anchor must
    // preserve its observed version even if the control is live again.
    const auto stale_copy = old;
    const auto stale_id = stale_copy.gold();
    need(!stale_id.valid() && stale_id.error() == xo::XErrc::stale &&
             !stale_copy.items().valid() && !stale_copy.name().valid() && b.ok(),
         "stable: member construction refreshed a stale root");
    need(b.edit([](Player& x) { x.name.assign(std::string(1200000, 'e')); }) &&
             b.raw().data() == base && fresh.name().size() == 1200000, "stable: pin growth");
}

// G7 pressure case. A growth may only disturb the target's character
// array. Probe the exact refusal point as well as the committed prefix.
void stable_interleaved() {
    using Four = xo::XBuffer<pl::Four>;
    auto b = Four::create(256, xo::stable(kMax));
    auto replica = Four::create(256, xo::stable(kMax));
    auto r = b.root();
    decltype(r.a()) fields[] = {r.a(), r.b(), r.c(), r.d()};
    const auto& p = b.plain_root();
    const xo::XString* words[] = {&p.a, &p.b, &p.c, &p.d};
    const auto* base = b.raw().data();
    const auto epoch = b.raw().epoch();
    const auto image = [](auto& x) { return std::string_view(x.raw().data(), x.raw().arena()->used_end); };
    xo::XDeltaBaseline touched(17), whole(17);
    xo::XDeltaCursor cursor;
    xo::XDeltaOptions options;
    options.touched_only = true;
    const auto sync = [&] {
        std::string dt, dw;
        (void)b.save_delta_into(dt, touched, options);
        (void)b.save_delta_into(dw, whole);
        need(!dt.empty() && dt == dw, "stable: allocator touches match full delta");
        need(replica.raw().try_apply_delta_verified<pl::Four>(dt, cursor).has_value() &&
                 image(replica) == image(b), "stable: replica matches after merge/split");
    };
    std::string expected[4];
    unsigned writes = 0, moved = 0;
    for (; writes < kMax / 64; ++writes) {
        const unsigned i = writes % 4;
        const std::string part(64, char('a' + i));
        const auto before = std::string(image(b));
        const char* previous[] = {p.a.data(), p.b.data(), p.c.data(), p.d.data()};
        const bool grows = words[i]->size() + part.size() > words[i]->capacity();
        if (grows && writes >= 4) {
            const auto status = b.transact([&](auto) {
                (void)fields[i].append(part);
                return false;
            });
            need(!status && b.ok() && image(b) == before, "stable: undo local growth byte for byte");
        }
        const bool ok = fields[i].append(part);
        need(base == b.raw().data() && &p == &b.plain_root() && epoch == b.raw().epoch(),
             "stable: growth moved base or relayouted");
        if (!ok) {
            need(b.error() == xo::XErrc::capacity_exceeded && image(b) == before, "stable: atomic refusal");
            b.clear_error();
            break;
        }
        if (!expected[i].empty() && words[i]->data() != previous[i]) ++moved;
        expected[i] += part;
        for (unsigned j = 0; j < 4; ++j) {
            need(j == i || previous[j] == words[j]->data(), "stable: sibling moved");
            need(words[j]->view() == expected[j], "stable: sibling contents");
        }
        if (grows || writes == 611) sync();
        if (writes == 258) need(moved < 27, "stable: reduce first 259 local moves");
    }
    need(writes >= 612 && writes < kMax / 64 && b.ok(), "stable: bounded pressure target");
    const auto wire = b.try_save_verified();
    need(wire && Four::try_load(wire.value(), xo::stable(kMax)), "stable: valid fragmented image");
}

void stable_holes() {
    using Four = xo::XBuffer<pl::Four>;
    auto b = Four::create(4608, xo::stable(4608));
    auto r = b.root();
    const auto& p = b.plain_root();
    need(r.a().assign(std::string(65, 'a')) && r.b().assign(std::string(1024, 'b')) &&
             r.c().assign(std::string(96, 'c')), "stable: adjacent setup");
    const auto* first = p.a.data();
    const auto sibling = p.c.view();
    // Same 72-byte block, no neighbour needed. The following live b
    // prevents a tail expansion.
    need(r.a().assign(std::string(71, 'a')) && p.a.data() == first, "stable: alignment slack");
    need(r.b().append(std::string(128, 'd')), "stable: free right neighbour");
    const auto end = b.raw().arena()->used_end;
    const auto free = b.raw().free_block_bytes();
    const auto source = p.a.view();
    need(r.a().append(source) && p.a.data() == first && p.a.view() == std::string(142, 'a') &&
             b.raw().arena()->used_end == end && b.raw().free_block_bytes() == free - 72 &&
             p.c.data() == sibling.data() && sibling == std::string(96, 'c'), "stable: split right and self-append");
    // Exhaust the tail. A first allocation can still use the split remainder.
    const auto tail = b.maximum_capacity() - end;
    need(tail > b.raw().free_block_bytes() && r.d().assign(std::string(tail - 1, 'e')), "stable: fill tail");
    need(r.values().reserve(64) && b.raw().arena()->used_end == b.maximum_capacity(),
         "stable: first vector in a hole");
    auto v = r.values();
    for (int i = 0; i != 128; ++i) need(v.push_back(i), "stable: vector into neighbour");
    need(v.get(127) == 127 && v.get(1) == 1 && b.try_save_verified(), "stable: vector verified");
}


// Vacant size classes still have directory entries. Fill every large
// hole except one, then grow a string when even one byte at the tail
// would exceed the limit. Both exception modes must find that hole.
void stable_vacant_classes() {
    constexpr unsigned count = 64, limit = 512 * 1024;
    auto b = xo::XBuffer<pl::Strings>::create(limit, xo::stable(limit));
    auto v = b.root().text();
    need(v.reserve(count * 4), "stable: reserve heads");
    for (unsigned i = 0; i < count; ++i) {
        need(v.emplace_back().assign(std::string(1023 + i * 8, 'v')), "stable: size class");
        need(v.emplace_back().assign(std::string(32, 'g')), "stable: guard");
    }
    for (unsigned i = 0; i < count; ++i)
        need(v[2 * i].assign(std::string(2048, 'r')), "stable: nonadjacent retirement");
    std::vector<unsigned> blocks;
    b.raw().for_each_free_block([&](auto h) {
        if (h.bytes >= 1024) blocks.push_back(static_cast<unsigned>(h.bytes));
    });
    std::sort(blocks.begin(), blocks.end());
    need(blocks.size() > 40, "stable: many sizes");
    while (blocks.size() > 1) {
        need(v.emplace_back().assign(std::string(blocks.back() - 1, 'u')), "stable: empty class");
        blocks.pop_back();
    }
    const auto room = limit - b.raw().arena()->used_end;
    need(room > 2048 && v.emplace_back().assign(std::string(room - 1, 'f')) &&
             b.raw().arena()->used_end == limit, "stable: no tail for remaining class");
    const std::string input(blocks.front() - 1, 'x');
    auto last = v.emplace_back();
    need(last.assign(input) && last.copy() == input && b.try_save_verified(), "stable: find lower occupied class");
}

// Inline replacements can read from the very head that the write replaces.
// End each source at the old terminator, including a full self-assignment.
void inline_assignment_lengths() {
    auto b = Buffer::create();
    auto name = b.root().name();
    const auto base = b.raw().data();
    const auto used = b.raw().arena()->used_end;
    const std::string bytes("a\0b\xff" "cdefgh", 10);
    need(bytes.size() == xo::XString::inline_max, "inline: cover all lengths");
    for (std::size_t n = 0; n <= bytes.size(); ++n) {
        need(name.assign(bytes), "inline: initialize");
        const auto start = bytes.size() - n;
        const auto source = b.plain_root().name.view().substr(start);
        need(name.assign(source) && name.copy() == bytes.substr(start) &&
                 b.raw().arena()->used_end == used && b.try_save_verified(), "inline: suffix");
    }
    need(name.assign(std::string_view{}) && name.empty(), "inline: default empty view");
    const auto limit = xo::XBufferCore::small_block_max;
    for (auto n : {xo::XString::inline_max + 1u, limit - 1u, limit, limit + 1u}) {
        const std::string text(n, 'z');
        auto fresh = b.reset();
        need(fresh.name().assign(text) && fresh.name().copy() == text &&
                 b.raw().data() == base && b.try_save_verified(), "inline: null head");
        for (const auto& prefix : {std::string{}, bytes, std::string(8, '\0')}) {
            auto target = b.reset().name();
            need(target.assign(prefix) && target.assign(text) && target.copy() == text &&
                     b.raw().data() == base && b.try_save_verified(), "inline: first external allocation");
        }
    }
}

// The logical tail is full, but a retired block can serve new nested
// strings. A failed write must not consume it. Exercise both allocation
// paths with a source in the same buffer and a previously inline head.
void first_blocks_and_overwrite() {
    for (bool fixed : {false, true}) {
        auto b = fixed ? Buffer::create(4096, xo::stable(4096)) :
                         Buffer::create(4096, xo::maximum_capacity(4096));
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

// A 64-character value needs 72 bytes including the NUL and rounding.
// The first retired block also provides the 72-byte free directory.
void first_block_free_space() {
    using B = xo::XBuffer<pl::Strings>;
    const std::string note(64, 'g');
    for (const unsigned hole : {64u, 72u, 80u}) {
        auto run = [&](unsigned mode) {
            auto b = B::create(4032, xo::stable(4032));
            auto rows = b.root().text();
            need(rows.reserve(3), "free space: reserve heads");
            auto old = rows.emplace_back();
            auto guard = rows.emplace_back();
            auto next = rows.emplace_back();
            need(old.assign(std::string(72 + hole - 1, 'a')) && guard.assign(note), "free space: seed");
            const auto& text = b.plain_root().text;
            const auto offset = [&](unsigned i) { return text[i].data() - b.raw().data(); };
            const auto first = offset(0);
            need(old.assign(std::string(511, 'b')) && b.raw().free_block_bytes() == hole, "free space: hole");
            const auto used = b.raw().arena()->used_end;
            // The source is another live block in the same payload.
            const auto write = [&](auto) { return next.assign(text[1].view()); };
            if (mode == 0) need(write(b.root()), "free space: proxy");
            if (mode == 1) need(bool(b.transact(write)), "free space: transaction");
            if (mode == 2) {
                need(bool(b.edit([](pl::Strings& r) { r.text[2].assign(r.text[1].view()); })), "free space: edit");
            }
            const bool reuse = hole >= 72;
            need(b.ok() && next.copy() == note && guard.copy() == note && offset(2) == (reuse ? first : used) &&
                     b.raw().arena()->used_end == used + (reuse ? 0 : 72) &&
                     b.raw().free_block_bytes() == hole - (reuse ? 72 : 0),
                 "free space: bump, exact fit or split");
            need(bool(b.try_save_verified()), "free space: verify");
            return std::string(b.raw().data(), b.raw().arena()->used_end);
        };
        const auto ordinary = run(0);
        need(ordinary == run(1) && ordinary == run(2), "free space: identical images");
    }
}

void nested_index_writes() {
    auto b = xo::XBuffer<pl::Groups>::create();
    auto rows = b.root().rows();
    auto values = rows.emplace_back().text();
    auto name = values.emplace_back();
    const std::string body(64, 'm');
    need(name.assign(body), "indices: initial write");
    for (int i = 0; i < 8; ++i) need(rows.emplace_back().valid(), "indices: outer growth");
    need(name.copy() == body && name.assign("short"), "indices: re-resolve after outer growth");
    const auto status = b.transact([&](auto) {
        need(name.assign(body) && values.emplace_back().assign("undo") && values.size() == 2,
             "indices: hooked write and append");
        return false;
    });
    need(!status && name.copy() == "short" && values.size() == 1, "indices: rollback");
    need(values.emplace_back().assign("retry") && values.size() == 2, "indices: append after rollback");
    values.clear();
    need(!name.assign(body) && b.error() == xo::XErrc::out_of_range, "indices: inner missing");
    b.clear_error();
    rows.clear();
    need(!values.emplace_back().valid() && b.error() == xo::XErrc::out_of_range, "indices: no outer row");
    b.clear_error();
    need(!name.assign(body) && b.error() == xo::XErrc::out_of_range, "indices: outer missing");
    b.clear_error();
    need(rows.emplace_back().text().emplace_back().valid() && name.assign(body), "indices: position reused");
    b.reset();
    need(!values.emplace_back().valid() && b.error() == xo::XErrc::stale, "indices: stale append");
    b.clear_error();
    need(!name.assign(body) && b.error() == xo::XErrc::stale && b.plain_root().rows.empty(), "indices: reset");
}

void ordered_initialization() {
    static_assert(std::is_trivially_copyable_v<pl::Stamp>);
    static_assert(xo::detail::reflect_default_init_nothrow<pl::Ordered, xo::fixed_detail::allocator_ref>());
    pl::Stamp::next = 0;
    auto b = xo::XBuffer<pl::OrderedRows>::create();
    auto rows = b.root().rows();
    need(rows.reserve(8), "ordered: reserve");
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (unsigned i = 0; i < 8; ++i) {
            const auto before = pl::Stamp::next;
            auto row = rows.emplace_back();
            const auto& r = b.plain_root().rows[i];
            need(r.a.value == before + 1 && r.b.value == before + 2 &&
                     r.pair[0].value == before + 3 && r.pair[1].value == before + 4 &&
                     r.last.value == before + 5 && pl::Stamp::next == before + 5,
                 "ordered: bases and array initialized once in order");
            need(r.name.empty() && row.name().assign(std::string(64, 'a')), "ordered: fresh string");
        }
        // This multiple-inheritance record exercises local construction only.
        need(b.ok() && rows.size() == 8, "ordered: append all rows");
        rows.clear();
    }
}

void nested_emplace() {
    // The two writers disagree on the cached length after every append.
    // Compare unhooked growth with the transaction's checked path, including
    // the vector's first block and two replacements blocked by the notes.
    const std::string body(64, 'm');
    for (auto initial : {256u, 4032u, 32768u}) {
        auto run = [&](bool transaction) {
            auto b = Buffer::create(initial);
            const auto* base = b.raw().data();
            auto first = b.root().items();
            auto other = first;
            auto fill = [&](auto) {
                for (int i = 0; i < 16; ++i) {
                    auto row = (i & 1 ? first : other).emplace_back();
                    need(row.valid() && !row.id().get() && row.note().empty(), "nested: fresh row");
                    row.id() = i + 1;
                    need(row.note().assign(body), "nested: note");
                }
                return true;
            };
            need(transaction ? bool(b.transact(fill)) : fill(b.root()), "nested: write");
            need(b.ok() && first.size() == 16 && b.raw().data() == base, "nested: stable");
            for (int i = 0; i < 16; ++i)
                need(first[i].id().get() == i + 1 && other[i].note().copy() == body, "nested: alias");
            need(bool(b.try_save_verified()), "nested: verified");
            return image_of(b);
        };
        need(run(false) == run(true), "nested: checked and ordinary layout");
    }
    auto b = Buffer::create(4032, xo::stable(4032));
    auto rows = b.root().items();
    for (int i = 0; i < 4; ++i) need(rows.emplace_back().note().assign(body), "nested: seed");
    const auto before = image_of(b);
    auto fifth = rows[4];
    need(!b.root().name().assign(std::string(8192, 'x')) && !rows.emplace_back().valid() &&
             b.error() == xo::XErrc::capacity_exceeded && image_of(b) == before, "nested: sticky full");
    b.clear_error();
    const auto status = b.transact([&](auto) {
        need(rows.emplace_back().note().assign(body) && fifth.valid(), "nested: tx growth");
        return false;
    });
    need(!status && !fifth.valid() && image_of(b) == before && rows.size() == 4, "nested: rollback");
    need(rows.emplace_back().valid() && fifth.valid() && fifth.note().empty(), "nested: retry");
    b.reset();
    need(!rows.emplace_back().valid() && b.error() == xo::XErrc::stale && b.plain_root().items.empty(),
         "nested: stale append");

    // Leave no room for a replacement. A failed page enable must not
    // fall through to another allocation or change the vector.
    xo::trim_stable_cache();
    const auto page = xo::detail::SlotSlab::page_size();
    auto tight = Buffer::create(page - 64, xo::stable(4 * page));
    auto v = tight.root().items();
    for (int i = 0; i < 4; ++i) need(v.emplace_back().valid(), "nested: tight seed");
    const auto tail = tight.get_size() - used_of(tight);
    need(tight.root().name().assign(std::string(tail - 1, 'n')) && used_of(tight) == tight.get_size(),
         "nested: fill page");
    const auto saved = image_of(tight);
    const auto* base = tight.raw().data();
    xo::detail::fail_next_vm_operation(xo::detail::VmOperation::Enable);
    need(!v.emplace_back().valid() && tight.error() == xo::XErrc::out_of_storage &&
             base == tight.raw().data() && image_of(tight) == saved && v.size() == 4, "nested: refused page");
    xo::detail::clear_vm_failures();
    tight.clear_error();
    need(v.emplace_back().valid() && v.size() == 5 && base == tight.raw().data(), "nested: page retry");
}

void stable_first_chars() {
    constexpr unsigned limit = 16384;
    auto b = xo::XBuffer<pl::Strings>::create(limit, xo::stable(limit));
    auto v = b.root().text();
    need(v.reserve(6), "stable: reserve string heads");
    auto old = v.emplace_back();
    auto guard = v.emplace_back();
    auto note = v.emplace_back();
    auto last = v.emplace_back();
    need(old.assign(std::string(1023, 'o')) && guard.assign(std::string(64, 'g')) &&
             note.assign("inline") && old.assign(std::string(2048, 'n')), "stable: retire first block");
    const auto space = b.raw().free_block_bytes();
    const auto tail = limit - b.raw().arena()->used_end;
    need(space > 72 && tail > space && v.emplace_back().assign(std::string(tail - 1, 'p')) &&
             b.raw().arena()->used_end == limit, "stable: no space at tail");
    const auto* base = b.raw().data();
    const auto epoch = b.raw().epoch();
    const auto& text = b.plain_root().text;
    const auto source = text[1].view();
    const auto image = [&] { return std::string_view(b.raw().data(), limit); };
    const std::string before(image());
    need(!last.assign(std::string(4096, 'x')) && b.error() == xo::XErrc::capacity_exceeded &&
             !note.assign(source) && image() == before, "stable: failure preserves hole");
    b.clear_error();
    const auto status = b.transact([&](auto) {
        need(note.assign(source) && text[2].view() == source, "stable: transaction consumes hole");
        return false;
    });
    need(!status && b.ok() && image() == before, "stable: undo first allocation");
    need(note.assign(source) && text[2].view() == source && text[2].capacity() == 64 &&
             text[2].data()[64] == '\0' && b.raw().free_block_bytes() == space - 72,
         "stable: split without growing");
    const auto* chars = text[2].data();
    need(note.assign(source.substr(0, 32)) && note.append(text[2].view()) && text[2].data() == chars &&
             text[2].view() == source && chars[64] == '\0', "stable: append aliased bytes in place");
    const std::string exact(space - 72 - 1, 'e');
    need(last.assign(exact) && last.copy() == exact && !b.raw().free_block_bytes() &&
             base == b.raw().data() && epoch == b.raw().epoch() && text[1].data() == source.data() &&
             source == std::string(64, 'g') && b.try_save_verified(), "stable: exact take without relayout");
}

// Distinguish in-capacity, tail-delta and fresh-block requests. A
// replacement must not take credit for storage it still needs to read.
void stable_exact_batches() {
    using B = xo::XBuffer<pl::Ints>;
    for (unsigned which = 0; which != 8; ++which) {
        auto b = B::create(4096, xo::stable(4096));
        auto v = b.root().v();
        const auto* base = b.raw().data();
        const auto epoch = b.raw().epoch();
        const auto n = unsigned((4096 - b.raw().arena()->used_end) / sizeof(std::int32_t));
        const auto half = n / 2;
        const std::vector<std::int32_t> data(n, 42);
        if (which == 0) {
            need(v.reserve(n) && v.resize(1) && b.plain_root().v.capacity() == n, "stable: reserved resize");
            need(v.resize(n), "stable: fill reservation");
        } else if (which == 1) {
            need(v.assign(data), "stable: exact assignment");
        } else if (which == 2) {
            need(b.edit([&](auto& row) { row.v.assign_range(data); }), "stable: raw exact assignment");
        } else {
            need(v.reserve(half) && v.append(half, 42), "stable: half");
            const auto* const prev = b.plain_root().v.data();
            const auto image = [&] { return std::string(b.raw().data(), b.raw().arena()->used_end); };
            const auto before = image();
            need(!v.assign(data) && b.error() == xo::XErrc::capacity_exceeded &&
                     image() == before, "stable: replacement needs fresh storage");
            b.clear_error();
            auto append_alias = [&] { return v.append(std::span<const std::int32_t>(prev, half)); };
            if (which == 3) need(v.resize(n), "stable: exact resize");
            if (which == 4) need(v.append(half, 42), "stable: exact fill");
            if (which == 5) need(append_alias(), "stable: exact alias");
            if (which == 6) need(b.edit([&](auto& row) { row.v.resize(n); }), "stable: raw resize");
            if (which == 7) {
                auto st = b.transact([&](auto) {
                    need(append_alias() && v.get(n - 1) == 42, "stable: alias in transaction");
                    return false;
                });
                need(!st && image() == before && b.ok() && append_alias(), "stable: alias after undo");
            }
            need(b.plain_root().v.data() == prev && v.get(half - 1) == 42, "stable: tail changed");
        }
        need(v.size() == n && v.get(n - 1) == (which == 0 || which == 3 || which == 6 ? 0 : 42) &&
                 b.raw().data() == base && b.raw().epoch() == epoch && b.try_save_verified(), "stable: exact result");
    }
}

// Two copies keep the same head but see each other's changes to size and
// capacity. Cross the reserved end with a stale cached size in both directions.
void shared_push_length() {
    using Four = xo::XBuffer<pl::Four>;
    for (bool fixed : {false, true}) {
        auto b = fixed ? Four::create(4096, xo::stable(kMax)) : Four::create(4096);
        auto a = b.root().values();
        need(a.reserve(2048), "shared push: reserve");
        auto other = a;
        const auto cap = a.capacity();
        const auto base = b.raw().data();
        for (std::uint32_t i = 0; i < cap; ++i)
            need((i % 2 ? a : other).push_back(i), "shared push: alternate");
        need(other.push_back(cap) && a.size() == cap + 1, "shared push: grow at actual end");
        for (std::uint32_t i = 0; i <= cap; ++i)
            need(a.get(i) == i, "shared push: preserve order");
        // Neither a length increase nor a shrink needs to change the
        // version. A third writer can miss several updates in either direction.
        auto third = a;
        other.clear();
        for (std::uint32_t i = 0; i < 17; ++i)
            need(other.push_back(i + 10), "shared push: rebuild through other");
        need(third.push_back(27) && a.push_back(28) && other.push_back(29),
             "shared push: refresh after shrink and multiple appends");
        need(a.size() == 20 && a.get(16) == 26 && a.get(17) == 27 && a.get(18) == 28 && a.get(19) == 29,
             "shared push: preserve all writers");
        other.clear();
        need(a.push_back(7) && other.push_back(8), "shared push: refill");
        a.pop_back();
        other.emplace_back() = 9;
        need(a.size() == 2 && a.get(0) == 7 && a.get(1) == 9 && b.try_save_verified(),
             "shared push: emplace sees current length");
        if (fixed) need(b.raw().data() == base, "shared push: stable address");
    }
}

// A failed reserve returns no cached address. The next push still has
// to find the existing vector. A failed stale write must keep reporting
// stale, even when the slow path has already discarded the old address.
void refill_after_miss() {
    using Four = xo::XBuffer<pl::Four>;
    for (bool fixed : {false, true}) {
        auto b = fixed ? Four::create(4096, xo::stable(kMax))
                       : Four::create(4096, xo::maximum_capacity(kMax));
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
}

// A successful reserve may seed the next push. Keep observing the live
// header, hooks and owner even if the vector already had enough capacity.
void first_array_across_small_limit() {
    using B = xo::XBuffer<pl::Four>;
    for (bool fixed : {false, true}) for (unsigned n : {1023u, 1024u, 1025u, 2048u}) {
        auto b = fixed ? B::create(16384, xo::stable(16384)) : B::create(16384);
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
    auto b = Four::create(256, xo::stable(kMax));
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
             b.raw().epoch() == epoch && b.try_save_verified(), "reserved: stable after retry");

    auto nested = xo::XBuffer<IntRoot>::create(256, xo::stable(kMax));
    auto rows = nested.root().v();
    need(rows.resize(1), "reserved: nested setup");
    auto child = rows[0].ints();
    need(child.reserve(32), "reserved: nested reserve");
    rows.clear();
    need(!child.push_back(7) && nested.error() == xo::XErrc::out_of_range && rows.empty(), "reserved: removed child must resolve again");
}

// A cached vector or map belongs to the old lineage even at the same address.
void stable_cached_writes() {
    auto b = xo::XBuffer<pl::Cached>::create(4096, xo::stable(4096));
    for (bool reload : {false, true}) {
        auto v = b.root().v();
        auto m = b.root().m();
        need(v.push_back(1) && m.try_emplace(2, 3), "stable: prime cached heads");
        auto saved = b.root().v();
        need(saved.reserve(64), "reserved: cache before replacing lineage");
        const auto* base = b.raw().data();
        if (reload) {
            auto wire = b.save_verified();
            need(b.raw().try_reload_verified<pl::Cached>(wire).has_value(), "stable: reload cached heads");
        } else (void)b.reset();
        const auto before = b.save_verified();
        need(!saved.push_back(8) && b.error() == xo::XErrc::stale, "reserved: stale after replacement");
        b.clear_error();
        need(!v.push_back(4) && b.error() == xo::XErrc::stale, "stable: stale cached push");
        b.clear_error();
        need(!v.emplace_back() && b.error() == xo::XErrc::stale, "stable: stale cached emplace");
        b.clear_error();
        need(!m.try_emplace(7, 8) && b.error() == xo::XErrc::stale, "stable: stale cached map");
        b.clear_error();
        need(b.raw().data() == base && b.save_verified() == before, "stable: stale write changed image");
    }
}

// One of nine fields receives four in every five writes. The first
// owner and its reused mapping can have different logical capacities.
void stable_skew() {
    xo::trim_stable_cache();
    for (unsigned pass = 0; pass < 3; ++pass) {
        auto b = xo::XBuffer<pl::Strings>::create(256, xo::stable(49152));
        auto v = b.root().text();
        need(v.reserve(9), "stable: skew reserve");
        for (unsigned i = 0; i < 9; ++i) need(v.emplace_back().valid(), "stable: skew heads");
        const auto* base = b.raw().data();
        const auto epoch = b.raw().epoch();
        std::string expected[9];
        for (unsigned j = 0; j < 1280; ++j) {
            const auto i = j % 5 ? 0 : 1 + (j / 5) % 8;
            const std::string chunk(31, char('a' + i));
            // The hot tail skips one doubling. Use an alias here and
            // roll back once, then reacquire it through the retained proxy.
            const bool jump = j == 321;
            auto input = [&]() -> std::string_view {
                if (jump) return b.plain_root().text[i].view().substr(0, chunk.size());
                return chunk;
            };
            if (jump && !pass) {
                auto image = [&] { return std::string(b.raw().data(), b.raw().arena()->used_end); };
                const auto before = image();
                const auto status = b.transact([&](auto) {
                    need(v[i].append(input()) && v[i].copy() == expected[i] + chunk, "stable: aliased jump");
                    return false;
                });
                need(!status && b.ok() && image() == before, "stable: undo aliased jump");
            }
            need(v[i].append(input()) && b.raw().data() == base && b.raw().epoch() == epoch, "stable: skew append");
            expected[i] += chunk;
        }
        for (unsigned i = 0; i < 9; ++i) need(v[i].copy() == expected[i], "stable: skew contents");
        need(b.try_save_verified().has_value(), "stable: skew image");
    }
}

// A fresh run itself fits, but the old element's nested string does not.
void stable_copy_failure() {
    for (bool raw : {false, true}) {
        auto b = xo::XBuffer<IntRoot>::create(4096, xo::stable(4096));
        auto v = b.root().v();
        need(v.resize(1) && v[0].ints().append(25, 42), "nested: initial");
        auto image = [&] { return std::string(b.raw().data(), b.raw().arena()->used_end); };
        const auto before = image();
        // The new prefix owns a copy of the 100-byte vector, rounded to 104.
        const auto fit = unsigned((4096 - before.size() - 104) / sizeof(CopyInts));
        auto resize = [&](unsigned n) {
            return raw ? b.edit([&](IntRoot& r) { r.v.resize(n); }) : v.resize(n);
        };
        need(!resize(fit + 1) && b.error() == xo::XErrc::capacity_exceeded &&
                 image() == before && v.size() == 1, "nested: published");
        b.clear_error();
        need(resize(fit) && v[0].ints().size() == 25 && v[0].ints().get(24) == 42 &&
                 b.try_save_verified(), "nested: exact fit");
    }
    for (unsigned excess : {8u, 4u, 1u, 0u}) for (bool raw : {false, true}) {
        auto b = xo::XBuffer<CopyRoot>::create(4096, xo::stable(4096));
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
                 v[0].text().copy() == note && image() == before, "copy: failed resize published");
        b.clear_error();
        need(v.resize(2) && v[0].text().copy() == note, "copy: retry");
    }
}

void stable_limits() {
    using xo::XErrc;
    using xo::detail::VmOperation;
    const auto cap = xo::stable(4096);
    need(!Buffer::try_create(256, cap.with_storage(xo::XStorage::Movable)), "stable: incompatible request");
    auto b = Buffer::create(256, cap);
    const auto base = b.raw().data();
    need(b.address_stable() && !b.grow(4097 - b.get_size()) && !b.set_maximum_capacity(4095) &&
             b.maximum_capacity() == 4096, "stable: maximum");
    b.set_growth_policy(xo::XGrowPolicy::Fitted);
    need(b.error() == XErrc::invalid_argument && b.growth_policy() == xo::XGrowPolicy::Stable, "stable: fixed");
    b.clear_error();
    auto name = b.root().name();
    need(name.assign(std::string(1800, 'x')), "stable: initial text");
    auto note = b.root().items().emplace_back().note();
    need(note.assign(std::string(1200, 'y')), "stable: second text");
    const auto epoch = b.raw().epoch();
    const auto image = image_of(b);
    const std::string part(600, 'z');
    need(!name.append(part) && b.error() == XErrc::capacity_exceeded && image == image_of(b),
         "stable: no automatic relayout");
    b.clear_error();
    need(!b.append_fit(name, part) && b.error() == XErrc::capacity_exceeded && image == image_of(b) &&
             b.raw().epoch() == epoch && b.raw().data() == base, "stable: no fit relayout");
    b.clear_error();
    need(name.assign("small") && b.relayout() && b.raw().epoch() != epoch && b.raw().data() == base &&
             name.copy() == "small" && note.copy() == std::string(1200, 'y'), "stable: explicit relayout");
    auto tail = Buffer::create(256, cap);
    auto field = tail.root().name();
    need(field.assign(std::string(2700, 'p')) && tail.append_fit(field, std::string(800, 'q')),
         "stable: tight tail");

    const auto large = xo::stable(2 * 1024 * 1024);
    for (auto op : {VmOperation::Enable, VmOperation::Prepare}) {
        auto x = Buffer::create(256, large);
        auto s = x.root().name();
        const auto old = image_of(x);
        const auto length = x.get_size();
        const auto start = x.raw().data();
        const auto open = x.accessible_bytes();
        const std::string text(2 * open, 't');
        xo::detail::fail_next_vm_operation(op);
        need(!s.assign(text) && x.error() == XErrc::out_of_storage && x.raw().data() == start &&
                 x.get_size() == length && image_of(x) == old &&
                 (op == VmOperation::Prepare || x.accessible_bytes() == open), "stable: failed growth");
        x.clear_error();
        need(s.assign(text) && x.raw().data() == start && s.copy() == text, "stable: retry");
    }
    xo::detail::fail_next_vm_operation(VmOperation::Reserve);
    need(!Buffer::try_create(256, large), "stable: failed reserve");
    xo::detail::clear_vm_failures();
}

void stable_raise() {
    using xo::XErrc;
    using Op = xo::detail::VmOperation;
    xo::trim_stable_cache();
    auto b = Buffer::create(256, xo::stable(12000));
    auto root = b.root();
    auto name = root.name();
    auto items = root.items();
    auto note = items.emplace_back().note();
    need(name.assign(std::string(5000, 'a')) && note.assign("kept"), "raise: setup");
    const auto* base = b.raw().data();
    const auto* plain = &b.plain_root();
    const auto view = plain->name.view();
    const auto size = b.get_size(), epoch = b.raw().epoch();
    const auto image = image_of(b);
    auto unchanged = [&] {
        need(b.raw().data() == base && &b.plain_root() == plain && b.maximum_capacity() == 12000 &&
             b.raw().epoch() == epoch && b.get_size() == size && view.data() == plain->name.view().data() &&
             view[4999] == 'a' && name.valid() && note.copy() == "kept" && image_of(b) == image,
             "raise: failed change invalidated content");
    };
    for (auto op : {Op::Reserve, Op::Enable, Op::Prepare}) {
        xo::detail::fail_next_vm_operation(op);
        need(b.set_maximum_capacity(32000).code() == XErrc::out_of_storage, "raise: failure");
        unchanged();
    }
    need(!b.set_maximum_capacity(12000) && !b.set_maximum_capacity(xo::XBufferCore::MAX_PAYLOAD + 1),
         "raise: invalid limit");
    need(b.read([&](const Player&) { return b.set_maximum_capacity(32000).code() == XErrc::borrowed; }),
         "raise: read pin");
    need(b.edit([&](Player&) {
        need(b.set_maximum_capacity(32000).code() == XErrc::borrowed, "raise: edit pin");
    }), "raise: edit");
    unchanged();
    auto status = b.transact([&](auto v) {
        v.gold() = 77;
        need(b.set_maximum_capacity(32000).code() == XErrc::invalid_state, "raise: transaction");
    });
    need(!status && b.ok(), "raise: transaction abort");
    unchanged();
    need(!name.append(std::string(9000, 'b')) && b.error() == XErrc::capacity_exceeded,
         "raise: no automatic raise");
    unchanged();
    need(b.set_maximum_capacity(32000) && b.ok() && b.address_stable() && b.maximum_capacity() == 32000 &&
         b.raw().epoch() != epoch && image_of(b) == image && b.get_size() == size, "raise: success");
    // From here on the old plain pointers and view are never used.
    need(!root.valid() && !name.valid() && !items.valid() && !note.valid() && !note.assign("stale") &&
         b.error() == XErrc::stale, "raise: re-resolved an old path");
    b.clear_error();
    const auto* current = b.raw().data();
    need(b.root().name().append(std::string(9000, 'b')) && b.root().name().size() == 14000 &&
         b.root().items()[0].note().copy() == "kept" && b.raw().data() == current &&
         b.try_save_verified(), "raise: resume");
    xo::XBufferPool pool({2, 16u << 20, 65536, 2});
    auto pooled = Buffer::create(256, xo::stable(32768).with_pool(pool));
    auto old = pooled.root();
    need(pooled.set_maximum_capacity(65536) && !old.valid() && pool.stats().cached_blocks == 1 &&
         pooled.growth_policy() == xo::XGrowPolicy::Stable, "raise: shared pool");
}

void stable_pool() {
    constexpr std::size_t mib = 1024 * 1024;
    xo::XBufferPool pool({1, 3 * mib, mib, 2, 4 * mib});
    const auto cap = xo::stable(2 * mib).with_pool(pool);
    std::uintptr_t address = 0;
    std::size_t page = 0;
    const auto previous = [&] {
        auto b = Buffer::create(256, cap);
        page = b.accessible_bytes() + 64;
        address = reinterpret_cast<std::uintptr_t>(b.raw().data());
        auto name = b.root().name();
        need(name.assign(std::string(500000, 's')), "stable: dirty");
        return name;
    }();
    const auto idle = pool.stats();
    need(idle.cached_blocks == 1 && idle.cached_accessible_bytes == 2 * page - 64 &&
             idle.cached_mapped_bytes == 4 * mib && idle.misses == 1, "stable: idle trim");
#if XBUFFER_THREAD_CACHES
    // Identical limits still use separate caches. Moving a shared
    // owner over a local one must preserve its pool association.
    xo::trim_stable_cache();
    const auto local_cap = xo::stable(2 * mib);
    const auto local = [&] {
        auto b = Buffer::create(256, local_cap);
        b.root().gold() = 77;
        return reinterpret_cast<std::uintptr_t>(b.raw().data());
    }();
    const auto hits = xo::stable_cache_stats().hits;
    need(local != address && xo::stable_cache_stats().cached_blocks == 1 &&
         pool.stats().cached_blocks == 1, "stable: distinct idle owners");
    {
        auto shared = Buffer::create(256, cap);
        auto hot = Buffer::create(256, local_cap);
        need(reinterpret_cast<std::uintptr_t>(shared.raw().data()) == address &&
             reinterpret_cast<std::uintptr_t>(hot.raw().data()) == local &&
             !hot.plain_root().gold && !previous.valid(), "stable: distinct cache hits");
        hot = std::move(shared);
        need(reinterpret_cast<std::uintptr_t>(hot.raw().data()) == address, "stable: moved shared owner");
    }
    need(xo::stable_cache_stats().hits == hits + 1 && pool.stats().hits == 1 &&
         pool.stats().cached_blocks == 1, "stable: shared owner returned to its pool");
    xo::trim_stable_cache();
    need(pool.stats().cached_blocks == 1 && !xo::stable_cache_stats().cached_blocks,
         "stable: local trim keeps shared cache");
#endif
    const auto shared_hits = pool.stats().hits;
    {
        auto b = Buffer::create(256, cap);
        need(reinterpret_cast<std::uintptr_t>(b.raw().data()) == address && pool.stats().hits == shared_hits + 1 &&
                 !previous.valid() && b.ok() && b.root().name().size() == 0, "stable: reuse");
        need(b.grow(600000), "stable: re-enable");
        for (auto i = used_of(b); i < b.get_size(); ++i)
            if (b.raw().data()[i] != 0) fail("stable: dirty bytes leaked");
        xo::detail::fail_next_vm_operation(xo::detail::VmOperation::Reclaim);
    }
    need(pool.stats().cached_blocks == 0 && pool.stats().cached_mapped_bytes == 0, "stable: trim failure");
    xo::detail::clear_vm_failures();
    xo::XBufferPool bounded({2, 8 * mib, mib, 1, 4 * mib});
    {
        auto one = Buffer::create(256, cap.with_pool(bounded));
        auto two = Buffer::create(256, cap.with_pool(bounded));
        need(one.raw().data() != two.raw().data(), "stable: independent owners");
    }
    need(bounded.stats().cached_blocks == 1, "stable: actual address budget");
    bounded.clear();
    need(bounded.stats().cached_mapped_bytes == 0, "stable: clear");
}

void typed_maximum() {
    using Small = xo::XBuffer<pl::Small>;
    using Op = xo::detail::VmOperation;
    static_assert(xo::default_maximum_capacity<Player> == xo::XBufferCore::DEFAULT_MAXIMUM_CAPACITY);
    xo::trim_stable_cache();
    auto a = Small::create();
    auto peer = Small::try_create(128);
    need(a.address_stable() && a.maximum_capacity() == 960 && a.get_size() == 960 &&
         peer && peer->maximum_capacity() == 960 && peer->get_size() == 128, "typed: default and initial");
    auto* base = a.raw().data();
    auto text = a.root().text();
    peer->root().id() = 73;
    need(peer->grow(832) && !peer->grow(1) && text.assign("small"), "typed: exact end");
    auto wire = a.save_verified();
    auto copy = Small::load(wire);
    auto checked = Small::try_load(wire);
    need(copy.maximum_capacity() == 960 && checked && checked->maximum_capacity() == 960 &&
         checked->plain_root().text.view() == "small", "typed: load");
    auto oversized = Small::try_create(961);
    need(!oversized && oversized.error().code == xo::XErrc::capacity_exceeded, "typed: initial too large");
    auto large = Small::create(961, xo::stable(8192));
    std::string body(1800, 'l');
    need(large.root().text().assign(body), "typed: explicit limit");
    auto big = large.save_verified();
    auto refused = Small::try_load(big);
    auto accepted = Small::try_load(big, xo::stable(8192));
    need(!refused && refused.error().code == xo::XErrc::capacity_exceeded &&
         accepted && accepted->root().text().copy() == body, "typed: wire guard and override");
    auto tx = a.transact([](auto r) { r.id() = 12; return false; });
    need(!tx && a.plain_root().id == 0 && text.copy() == "small", "typed: rollback");
    need(!text.assign(body) && a.error() == xo::XErrc::capacity_exceeded && a.raw().data() == base &&
         a.plain_root().text.view() == "small", "typed: implicit increase");
    xo::detail::fail_next_vm_operation(Op::Reserve);
    need(!a.set_maximum_capacity(8192) && a.maximum_capacity() == 960 && a.raw().data() == base &&
         text.valid() && a.plain_root().text.view() == "small", "typed: failed raise");
    need(a.set_maximum_capacity(8192) && !text.valid() && a.root().text().assign(body) &&
         peer->root().id().get() == 73 && checked->root().text().copy() == "small", "typed: retry");
    xo::trim_stable_cache();
    need(peer->root().id().get() == 73 && a.root().text().copy() == body, "typed: trim");
}

void default_owners() {
    using Op = xo::detail::VmOperation;
    const auto policy = xo::XGrowPolicy::Stable;
    const auto limit = xo::XBufferCore::DEFAULT_MAXIMUM_CAPACITY;
    const auto page = xo::detail::SlotSlab::page_size();
    xo::trim_stable_cache();
    {
        auto b = Buffer::try_create();
        need(b && b->address_stable() && b->growth_policy() == policy &&
             b->maximum_capacity() == limit && b->get_size() + 64 == page &&
             b->accessible_bytes() + 64 == page && b->mapped_bytes() == 4194304 &&
             b->reserved_bytes() == 4194240, "default: policy");
        auto base = b->raw().data();
        b->root().gold() = 9;
        auto wire = b->save_verified();
        auto loaded = Buffer::try_load(wire);
        need(loaded && loaded->growth_policy() == policy && loaded->root().gold().get() == 9,
             "default: load");
        const auto size = b->get_size();
        xo::detail::fail_next_vm_operation(Op::Enable);
        need(!b->grow(65536) && b->get_size() == size && b->raw().data() == base &&
             b->plain_root().gold == 9, "default: commit failure");
        need(b->grow(65536) && b->raw().data() == base && b->plain_root().gold == 9,
             "default: retry");
        need(!b->grow(limit) && b->raw().data() == base, "default: reservation exhausted");
        auto exact = Buffer::create(4096);
        need(exact.get_size() == 4096 && exact.growth_policy() == policy, "default: explicit initial");
        need(b->grow(limit - b->get_size()) && b->get_size() == limit && !b->grow(1) &&
             b->raw().data() == base && b->plain_root().gold == 9, "default: last byte");
        need(!Buffer::try_create(limit + 1), "default: no implicit limit increase");
        auto large = Buffer::try_create(256, xo::stable(limit + 1));
        need(large && large->mapped_bytes() == 8388608 && large->address_stable() &&
             large->grow(limit + 1 - 256) && !large->grow(1), "default: explicit maximum");
    }
    xo::trim_stable_cache();
    std::vector<Buffer> owners;
    const unsigned n = sizeof(void*) == 8 ? 273u : 3u;
    owners.reserve(n);
    for (unsigned i = 0; i < n; ++i) {
        owners.push_back(Buffer::create());
        owners.back().root().gold() = i + 1;
        need(owners.back().root().name().assign(std::string(1000, 'v')), "default: dirty");
        // After a reset an owner may have a short image and a longer
        // dirty prefix. Reuse below must clear both kinds of owner.
        if (i % 2) owners.back().reset().gold() = i + 1;
    }
    auto old = owners.front().root();
    const auto before_hints = xo::stable_cache_stats();
    for (const auto& b : owners) b.prefetch_for_update();
    const auto after_hints = xo::stable_cache_stats();
    need(before_hints.hits == after_hints.hits && before_hints.misses == after_hints.misses &&
         before_hints.cached_blocks == after_hints.cached_blocks && old.valid(), "default: hint changed lifetime");
    for (unsigned i = 0; i < n; ++i)
        need(owners[i].plain_root().gold == i + 1 && owners[i].plain_root().name.size() == (i % 2 ? 0u : 1000u),
             "default: hint changed live data");
    owners.clear();
    const auto stats = xo::stable_cache_stats();
    xo::detail::fail_next_vm_operation(Op::Reserve);
    need(!Buffer::try_create() && xo::stable_cache_stats().cached_blocks == stats.cached_blocks,
         "default: failed acquisition consumed an owner");
    xo::detail::fail_next_vm_operation(Op::Prepare);
    need(!Buffer::try_create(), "default: prepare");
    for (unsigned i = 0; i < n; ++i) {
        owners.push_back(Buffer::create());
        auto& b = owners.back();
        need(!b.plain_root().gold && b.plain_root().name.empty() && !old.valid(), "default: stale");
        const auto* p = b.raw().data();
        for (auto j = used_of(b); j < b.get_size(); ++j)
            need(p[j] == 0, "default: dirty tail");
    }
    if (stats.cached_blocks > 1)
        need(xo::stable_cache_stats().hits - stats.hits == stats.cached_blocks, "default: spare hits");
    owners.clear();
    const auto returned = xo::stable_cache_stats();
    if (returned.cached_blocks > 1) {
        for (unsigned i = 0; i < 1024; ++i) {
            auto single = Buffer::create();
            need(single.ok(), "default: reuse after peak");
        }
        need(xo::stable_cache_stats().cached_blocks == returned.cached_blocks - 1,
             "default: single traffic releases one spare");
    }
    xo::trim_stable_cache();
    need(!xo::stable_cache_stats().cached_blocks, "default: release");
}

void stable_after_peak() {
#if XBUFFER_THREAD_CACHES
    if (sizeof(void*) != 8) return;
    xo::trim_stable_cache();
    std::vector<Buffer> owners;
    constexpr unsigned peak = 129;
    owners.reserve(peak);
    auto wave = [&](unsigned n) {
        for (unsigned i = 0; i < n; ++i) {
            auto& b = owners.emplace_back(Buffer::create());
            need(b.ok() && !b.plain_root().gold, "after peak: clean hit");
            b.root().gold() = i + 1;
        }
        auto stale = owners.back().root();
        owners.clear();
        need(!stale.valid(), "after peak: stale root");
    };
    wave(peak);
    const auto full = xo::stable_cache_stats();
    need(full.cached_blocks == peak, "after peak: fill cache");
    // Eight full waves cross the review interval. Only the next,
    // smaller working set leaves any spare at the first return.
    for (unsigned i = 0; i < 8; ++i) wave(peak);
    need(xo::stable_cache_stats().cached_blocks == peak, "after peak: keep active set");
    for (unsigned i = 0; i < 511; ++i) wave(2);
    need(xo::stable_cache_stats().cached_blocks == peak, "after peak: not yet");
    wave(2);
    const auto reduced = xo::stable_cache_stats();
    need(reduced.cached_blocks == peak - 1 && reduced.misses == full.misses,
         "after peak: two-owner traffic releases one spare");
    wave(peak);
    need(xo::stable_cache_stats().misses == reduced.misses + 1, "after peak: refill once");
    xo::trim_stable_cache();
    wave(3);
    for (unsigned i = 0; i < 511; ++i) wave(2);
    need(xo::stable_cache_stats().cached_blocks == 3, "after peak: trim restarts interval");
    wave(2);
    need(xo::stable_cache_stats().cached_blocks == 2, "after peak: extra gone");
    for (unsigned i = 0; i < 512; ++i) wave(2);
    need(xo::stable_cache_stats().cached_blocks == 2, "after peak: no churn");
    xo::trim_stable_cache();
#endif
}

void stable_repeated_demand() {
#if defined(_WIN64) && XBUFFER_THREAD_CACHES
    using Cache = xo::detail::StableCache;
    using Demand = Cache::Demand;
    if (xo::detail::SlotSlab::page_size() != 4096) return;
    MEMORYSTATUSEX status{};
    status.ullAvailPhys = status.ullAvailPageFile = 2ull << 30;
    status.ullAvailVirtual = 1ull << 40;
    need(Cache::has_headroom(status), "demand: all three bounds");
    for (auto* v : {&status.ullAvailPhys, &status.ullAvailPageFile, &status.ullAvailVirtual}) {
        --*v;
        need(!Cache::has_headroom(status), "demand: reject below each bound");
        ++*v;
    }
    xo::trim_stable_cache();
    auto& c = Cache::local();
    const auto cost = Cache::units(Cache::default_limit);
    const auto held = Cache::max_units - cost;
    const auto n = Cache::per_batch;
    // Leave one descriptor in each account. Model a positive OS sample
    // directly so this test also runs on hosts with little free memory.
    need(!Cache::allocated.load() && !Cache::borrowed_units.load(), "demand: clean accounts");
    Cache::allocated.store(held);
    Cache::borrowed_units.store(held);
    std::vector<Buffer> v;
    v.reserve(2 * n + 2);
    auto fill = [&](std::size_t count) {
        while (count--) {
            auto& b = v.emplace_back(Buffer::create());
            need(b.ok() && !b.plain_root().gold, "demand: fresh owner");
            b.root().gold() = 77;
        }
    };
    fill(2 * n + 2);
    v.clear();
    need(xo::stable_cache_stats().cached_blocks == n + 1 && Cache::borrowed_units.load() == held,
         "demand: no extra charge on first wave");
    fill(n + 1);
    c.review_demand(Cache::reuse_threshold - 1);
    need(c.demand == Demand::Normal, "demand: insufficient hits");
    c.review_demand(Cache::reuse_threshold);
    need(c.demand == Demand::Repeated, "demand: drained threshold");
    c.demand = Demand::Extended;
    fill(n + 1);
    auto old = v.back().root();
    v.clear();
    need(Cache::allocated.load() == Cache::max_units && Cache::borrowed_units.load() == Cache::max_units &&
         xo::stable_cache_stats().cached_blocks == 2 * n + 1 && !old.valid(),
         "demand: both accounts bounded");
    fill(2 * n);
    c.review_demand(Cache::reuse_threshold);
    need(!c.shed && !old.valid(), "demand: one unused mapping cannot trigger a second retirement");
    need(Cache::borrowed_units.load() == held && Cache::allocated.load() == Cache::max_units,
         "demand: charge follows descriptor");
    xo::trim_stable_cache();
    need(Cache::allocated.load() == held && Cache::borrowed_units.load() == held &&
         c.demand == Demand::Normal && !c.shed, "demand: trim forgets previous wave");
    for (auto& b : v) need(b.plain_root().gold == 77, "demand: trim keeps live owners");
    Cache::allocated.store(0);
    Cache::borrowed_units.store(0);
    v.clear();
    xo::trim_stable_cache();
    need(!Cache::allocated.load() && !Cache::borrowed_units.load(), "demand: release all charges");

    // The first return goes to the hot entry. Exercise the last few
    // mappings, partial groups and both sides of a descriptor boundary.
    for (auto spares : {1u, 4u, 5u, 31u, 32u, 33u, 63u, 64u, 65u, 127u, 128u, 129u}) {
        fill(spares + 1);
        auto stale = v.back().root();
        v.clear();
        const auto before = xo::stable_cache_stats();
        need(before.cached_blocks == spares + 1, "demand: partial group retained");
        fill(spares + 1);
        const auto after = xo::stable_cache_stats();
        need(!stale.valid() && !after.cached_blocks && after.hits == before.hits + spares + 1,
             "demand: partial group gives fresh lifetimes");
        for (auto& b : v) need(b.plain_root().gold == 77, "demand: lookahead leaves values intact");
        v.clear();
        xo::trim_stable_cache();
    }
#endif
}

// Repeatedly refilling one local batch and repeatedly failing to add a
// second descriptor must not make the active local batch transferable.
void stable_keep_local_batch() {
#if XBUFFER_THREAD_CACHES
    using Cache = xo::detail::StableCache;
    if (!Cache::max_units || xo::detail::SlotSlab::page_size() != 4096) return;
    xo::trim_stable_cache();
    constexpr auto width = Cache::per_batch;
    const auto charged = Cache::allocated.load();
    auto burst = [](std::size_t n) {
        std::vector<Buffer> owners;
        owners.reserve(n);
        while (n--) owners.emplace_back(Buffer::create());
    };
    auto check_local = [] {
        std::thread peer([] {
            auto owner = Buffer::create();
            need(owner.ok() && !xo::stable_cache_stats().hits, "handoff: active batch exposed");
        });
        peer.join();
    };
    burst(width + 1);
    for (int i = 0; i < 4; ++i) burst(2);
    check_local();
    xo::trim_stable_cache();
    const auto hold = Cache::max_units - Cache::units(4u << 20) - charged;
    Cache::allocated.fetch_add(hold);
    burst(width * 2 + 2);
    check_local();
    Cache::allocated.fetch_sub(hold);
    xo::trim_stable_cache();
    need(Cache::allocated.load() == charged, "handoff: local charge");
#endif
}

void cross_thread_controls() {
    // Cross several full lists and leave a partial one. All transfers
    // synchronize through join, including the old proxies.
    constexpr unsigned n = 193;
    std::vector<Buffer> owners;
    owners.reserve(n);
    std::vector<decltype(std::declval<Buffer&>().root())> old;
    std::vector<xo::detail::XCtl*> blocks;
    std::thread([&] {
        for (unsigned i = 0; i < n; ++i) {
            auto& b = owners.emplace_back(Buffer::create());
            old.push_back(b.root());
            old.back().gold() = i + 1;
            blocks.push_back(b.raw().control());
        }
    }).join();
    bool late_ok = false;
    std::thread([&] {
        // Initialize before the first local pool access, so the callback
        // uses the fallback after the cache has been destroyed.
        struct Late {
            bool* ok;
            ~Late() {
                auto* c = xo::detail::XCtlPool::acquire();
                *ok = c && !(c->version & 1);
                if (c) xo::detail::XCtlPool::release(c);
            }
        };
        thread_local Late late{&late_ok};
        (void)late;
        for (unsigned i = 0; i < n; ++i)
            need(old[i].gold().get() == i + 1, "controls: synchronized transfer");
        owners.clear();
    }).join();
    need(late_ok, "controls: late TLS release");
    std::thread([&] {
        unsigned reused = 0;
        for (unsigned i = 0; i < n; ++i) {
            auto& b = owners.emplace_back(Buffer::create());
            b.root().gold() = i + 500;
            auto* c = b.raw().control();
            reused += std::find(blocks.begin(), blocks.end(), c) != blocks.end();
        }
        need(reused == n, "controls: thread exit stranded blocks");
        for (auto& r : old) {
            need(!r.valid(), "controls: stale root revived");
            r.gold() = -1;
        }
        for (unsigned i = 0; i < n; ++i)
            need(owners[i].ok() && owners[i].root().gold().get() == i + 500,
                 "controls: stale write reached another lineage");
    }).join();
}

// A producer has no local spares. The thread returning its dirty owners
// must be able to give it a complete batch without touching live neighbours.
void stable_cross_thread_batch() {
#if XBUFFER_THREAD_CACHES
    using Cache = xo::detail::StableCache;
    using Op = xo::detail::VmOperation;
    if (!Cache::max_units || xo::detail::SlotSlab::page_size() != 4096) return;
    constexpr auto width = Cache::per_batch;
    constexpr auto n = width * 2 + 2;
    xo::trim_stable_cache();
    const auto charged = Cache::allocated.load();
    std::vector<Buffer> owners;
    owners.reserve(n);
    for (unsigned i = 0; i < n; ++i) {
        auto& owner = owners.emplace_back(Buffer::create());
        owner.root().gold() = i + 1;
        need(owner.root().name().assign(std::string(800, 'd')), "handoff: dirty");
    }
    auto old = owners.front().root();
    std::atomic<bool> ready{false}, release{false};
    std::thread consumer([&] {
        owners.clear();
        need(xo::stable_cache_stats().cached_blocks == n, "handoff: returned");
        ready.store(true, std::memory_order_release);
        while (!release.load(std::memory_order_acquire)) std::this_thread::yield();
        need(xo::stable_cache_stats().cached_blocks == n - width, "handoff: one batch claimed");
        xo::trim_stable_cache();
        need(!xo::stable_cache_stats().cached_blocks, "handoff: sender trim");
    });
    while (!ready.load(std::memory_order_acquire)) std::this_thread::yield();
    need(!old.valid(), "handoff: stale proxy");
    const auto hits = xo::stable_cache_stats().hits;
    {
        auto other = Buffer::create(256, xo::stable(960));
        need(other.maximum_capacity() == 960 && xo::stable_cache_stats().hits == hits,
             "handoff: exact maximum");
    }
    xo::trim_stable_cache();
    xo::detail::fail_next_vm_operation(Op::Reserve);
    need(!Buffer::try_create() && !xo::stable_cache_stats().cached_blocks,
         "handoff: rejected acquisition leaves offer with sender");
    xo::detail::fail_next_vm_operation(Op::Prepare);
    need(!Buffer::try_create() && xo::stable_cache_stats().cached_blocks == width - 1,
         "handoff: preparation failure drops only one mapping");
    auto live = Buffer::create();
    live.root().gold() = 123;
    const auto* base = live.raw().data();
    release.store(true, std::memory_order_release);
    consumer.join();
    need(live.raw().data() == base && live.plain_root().gold == 123 && !old.valid(),
         "handoff: receiver survives sender trim");
    for (unsigned i = 2; i < width; ++i) {
        auto& owner = owners.emplace_back(Buffer::create());
        need(owner.plain_root().gold == 0 && owner.root().name().size() == 0,
             "handoff: stale root");
        for (auto j = used_of(owner); j < owner.get_size(); ++j)
            need(owner.raw().data()[j] == 0, "handoff: dirty tail");
    }
    need(xo::stable_cache_stats().hits == hits + width && !old.valid(), "handoff: exact hit count");
    owners.clear();
    xo::trim_stable_cache();
    need(Cache::allocated.load() == charged, "handoff: leaked budget");
#endif
}

void stable_mixed_limits() {
#if defined(_WIN64) && XBUFFER_THREAD_CACHES
    if (xo::detail::SlotSlab::page_size() != 4096) return;
    using Cache = xo::detail::StableCache;
    using Op = xo::detail::VmOperation;
    xo::trim_stable_cache();
    const auto before = Cache::allocated.load();
    // Adjacent limits can have either different or identical geometry.
    // Fill more than one batch per class, then drain in another order.
    constexpr unsigned limits[] = {960, 961, 1000, 4194240};
    constexpr unsigned n = 4 * 137;
    std::vector<Buffer> owners;
    owners.reserve(n);
    for (unsigned i = 0; i < n; ++i) {
        auto& b = owners.emplace_back(Buffer::create(256, xo::stable(limits[i % 4])));
        b.root().gold() = i + 1;
        need(b.root().name().assign(std::string(123, 'x')), "mixed cache: dirty");
    }
    auto stale = owners.front().root();
    owners.clear();
    const auto full = xo::stable_cache_stats();
    need(full.cached_blocks == n && !stale.valid(), "mixed cache: every owner returned");
    for (auto maximum : limits) {
        xo::detail::fail_next_vm_operation(Op::Reserve);
        need(!Buffer::try_create(256, xo::stable(maximum)) &&
             xo::stable_cache_stats().cached_blocks == n, "mixed cache: failed hit");
    }
    for (unsigned i = 0; i < n; ++i) {
        const auto maximum = limits[i / 137];
        auto& b = owners.emplace_back(Buffer::create(256, xo::stable(maximum)));
        need(b.maximum_capacity() == maximum && b.plain_root().name.empty() &&
             !b.plain_root().gold && !stale.valid(), "mixed cache: exact clean hit");
        const auto* p = b.raw().data();
        for (auto j = used_of(b); j < b.get_size(); ++j)
            need(!p[j], "mixed cache: dirty tail");
        if (maximum < 4096)
            need(b.grow(maximum - 256) && !b.grow(1) && b.raw().data() == p, "mixed cache: bound");
    }
    const auto empty = xo::stable_cache_stats();
    need(!empty.cached_blocks && empty.hits - full.hits == n &&
         empty.misses == full.misses, "mixed cache: grouped drain");
    owners.clear();
    xo::trim_stable_cache();
    need(!xo::stable_cache_stats().cached_blocks && Cache::allocated.load() == before,
         "mixed cache: release every batch");
#endif
}

void stable_occupied_hint() {
#if defined(_WIN64)
    using Map = xo::detail::OwnerMap;
    constexpr auto span = 2 * Map::granule_bytes;
    const auto cap = xo::stable(span - 64);
    xo::trim_stable_cache();
    auto first = Buffer::create(256, cap);
    // Choose the next unindexed boundary regardless of address layout.
    constexpr auto extent = Map::granule_bytes * Map::leaf_size;
    constexpr auto maximum = std::size_t(64) << 20;
    auto boundary = (reinterpret_cast<std::uintptr_t>(first.raw().data()) & ~(extent - 1)) + extent;
    while (Map::entry_address(boundary)) boundary += extent;
    const auto start = boundary - maximum;
    need(!Map::reuse_hint(start, maximum, maximum) &&
         Map::reuse_hint(start, maximum + Map::granule_bytes, maximum) == boundary - extent &&
         Map::reuse_hint(boundary, span, span) == boundary - extent &&
         !Map::reuse_hint(boundary, span, extent * 2), "hint: spanning index leaf");
    auto root = first.root();
    root.gold() = 71;
    // Occupy the aligned successor with an unrelated reservation.
    // The OS may already have placed something else there.
    const auto address = reinterpret_cast<std::uintptr_t>(first.raw().data()) - 64 + span;
    auto* guard = ::VirtualAlloc(reinterpret_cast<void*>(address), 4096,
                                MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (guard) *static_cast<volatile unsigned char*>(guard) = 0x37;
    {
        auto second = Buffer::create(256, cap);
        second.root().gold() = 84;
        need(!Map::same_payload(first.raw().data(), second.raw().data()) &&
             root.gold().get() == 71 && second.root().gold().get() == 84, "hint: independent owners");
    }
    xo::trim_stable_cache();
    need(root.valid() && root.gold().get() == 71, "hint: first still live");
    if (guard) {
        need(*static_cast<volatile unsigned char*>(guard) == 0x37 && !Map::payload_of(guard),
             "hint: unrelated page unchanged");
        need(::VirtualFree(guard, 0, MEM_RELEASE) != 0, "hint: release unrelated page");
    }
#endif
}

void stable_group_limits() {
#if defined(_WIN64) && XBUFFER_THREAD_CACHES
    using Map = xo::detail::OwnerMap;
    using Op = xo::detail::VmOperation;
    using Run = decltype(xo::detail::StableCache::regions);
    if (xo::XBufferCore::DEFAULT_MAXIMUM_CAPACITY + 64 != Map::granule_bytes) return;
    xo::trim_stable_cache();
    std::vector<Buffer> single;
    single.reserve(Run::threshold);
    for (unsigned i = 0; i < Run::threshold; ++i) single.emplace_back(Buffer::create());
    auto first = Buffer::create();
    auto* a = first.raw().data();
    auto name = first.root().name();
    need(name.assign("live neighbour") && first.mapped_bytes() == Run::width, "group: first owner");
    MEMORY_BASIC_INFORMATION info{};
    need(::VirtualQuery(a, &info, sizeof info) && info.State == MEM_COMMIT &&
         info.RegionSize == first.accessible_bytes() + 64, "group: first page");
    const auto start = info.AllocationBase;
    const bool grouped = (Map::entry(reinterpret_cast<std::uintptr_t>(a)) & Map::grouped) != 0;
    for (auto op : {Op::Reserve, Op::Enable, Op::Prepare}) {
        xo::detail::fail_next_vm_operation(op);
        need(!Buffer::try_create() && first.raw().data() == a && name.copy() == "live neighbour",
             "group: failed admission");
    }
    auto peer = Buffer::create();
    auto* p = peer.raw().data();
    auto root = peer.root();
    root.gold() = 91;
    need(!Map::same_payload(a, p) && peer.mapped_bytes() == Run::width, "group: independent owners");
    if (grouped)
        need(::VirtualQuery(p, &info, sizeof info) && info.AllocationBase == start, "group: common reservation");
    const auto room = peer.maximum_capacity() - peer.get_size();
    xo::detail::fail_next_vm_operation(Op::Enable);
    need(!peer.grow(room) && peer.raw().data() == p && root.gold().get() == 91, "group: failed commit");
    need(peer.grow(room) && !peer.grow(1) && peer.raw().data() == p && root.gold().get() == 91 &&
         Map::payload_of(p + peer.maximum_capacity() - 1) == p, "group: exact end");
    auto tx = peer.transact([](auto r) { r.gold() = 11; return false; });
    need(!tx && root.gold().get() == 91 && name.copy() == "live neighbour", "group: rollback");
    first = Buffer{};
    xo::trim_stable_cache();
    need(!name.valid() && Map::payload_of(a) == nullptr && root.gold().get() == 91, "group: trim first");
    if (grouped)
        need(::VirtualQuery(a, &info, sizeof info) && info.State == MEM_RESERVE &&
             info.AllocationBase == start && Map::references(p).load() == 1, "group: only live page owner");
    xo::detail::fail_next_vm_operation(Op::Prepare);
    need(!peer.set_maximum_capacity(2 * Run::width - 64) && peer.raw().data() == p && root.valid() &&
         root.gold().get() == 91, "group: limit failure");
    need(peer.set_maximum_capacity(2 * Run::width - 64) && !root.valid() && peer.root().gold().get() == 91,
         "group: increase");
    xo::trim_stable_cache();
    need(!Map::payload_of(p) && (!grouped || !Map::references(p).load()), "group: final release");
#endif
}

void stable_release_runs() {
#if defined(_WIN64) && XBUFFER_THREAD_CACHES
    using Map = xo::detail::OwnerMap;
    using Cache = xo::detail::StableCache;
    if (xo::detail::SlotSlab::page_size() != 4096) return;
    need(!Cache::can_extend(1984) && Cache::can_extend(1985) &&
         Cache::can_extend(4032) && !Cache::can_extend(4033), "pages: budget boundaries");

    // With only one descriptor available the first excess return can
    // free up to 16 pages. Exercise every remainder and the next refill.
    xo::trim_stable_cache();
    const auto held = Cache::max_units - Cache::units(4096);
    need(!Cache::allocated.load() && !Cache::borrowed_units.load(), "pages: initial charge");
    Cache::allocated.store(held);
    for (unsigned extra = 1; extra <= 17; ++extra) {
        std::vector<Buffer> owners;
        auto fill = [&](std::size_t count) {
            while (count--) {
                auto& b = owners.emplace_back(Buffer::create(128, xo::stable(4032)));
                need(!b.plain_root().gold && b.maximum_capacity() == 4032, "pages: dirty spill");
                b.root().gold() = 93;
            }
        };
        const auto count = Cache::per_batch + 1 + extra;
        fill(count);
        auto stale = owners.back().root();
        owners.clear();
        const auto idle = xo::stable_cache_stats();
        need(idle.cached_blocks == count - ((extra + 15) / 16) * 16 &&
             idle.cached_accessible_bytes == idle.cached_blocks * 4032 && !stale.valid() &&
             Cache::allocated.load() == Cache::max_units && !Cache::borrowed_units.load(), "pages: spill");
        fill(count);
        need(xo::stable_cache_stats().hits == idle.hits + idle.cached_blocks && !stale.valid(),
             "pages: refill");
        auto& c = Cache::local();
        c.review_demand(Cache::reuse_threshold);
        need(c.demand == Cache::Demand::Repeated, "pages: repeated demand");
        c.demand = Cache::Demand::Extended;
        owners.clear();
        need(xo::stable_cache_stats().cached_blocks == count && Cache::borrowed_units.load() == 4,
             "pages: bounded second budget");
        xo::trim_stable_cache();
        need(Cache::allocated.load() == held && !Cache::borrowed_units.load(), "pages: leaked charge");
    }
    Cache::allocated.store(0);

    // Straddle a reservation boundary. Keep a partial page at either
    // end and an interior hole alive through trim, in both directions.
    for (unsigned width : {256u, 512u, 1024u, 2048u, 4096u}) {
        for (bool reverse : {false, true}) {
            xo::trim_stable_cache();
            const auto k = Map::granule_bytes / width;
            const std::size_t n = k + 263;
            std::vector<Buffer> v;
            v.reserve(n);
            for (std::size_t j = 0; j < n; ++j) {
                auto& b = v.emplace_back(Buffer::create(128, xo::stable(width - 64)));
                b.root().gold() = j + 1;
            }
            auto* first = v.front().raw().data();
            auto* second = v[k].raw().data();
            auto* interior = v[256].raw().data();
            auto old = v[68].root();
            auto keep = [&](std::size_t i) { return i == 1 || i == 67 || i == k - 2 || i == k + 1 || i == n - 1; };
            for (std::size_t j = 0; j < n; ++j) {
                const auto i = reverse ? n - 1 - j : j;
                if (!keep(i)) v[i] = Buffer{};
            }
            need(xo::stable_cache_stats().cached_blocks == n - 5, "pages: missing spare");
            xo::trim_stable_cache();
            need(!old.valid() && !xo::stable_cache_stats().cached_blocks, "pages: stale after trim");
            MEMORY_BASIC_INFORMATION info{};
            need(::VirtualQuery(interior, &info, sizeof info) && info.State == MEM_RESERVE,
                 "pages: idle run still committed");
            for (std::size_t i = 0; i < n; ++i)
                if (keep(i)) need(v[i].root().gold().get() == static_cast<std::int64_t>(i + 1) &&
                                  v[i].root().name().assign("still live"), "pages: lost neighbour");
            v.clear();
            xo::trim_stable_cache();
            need(!Map::payload_of(first) && !Map::payload_of(second), "pages: leaked reservation");
        }
    }
#endif
}

void stable_page_limits() {
    using Op = xo::detail::VmOperation;
    using Map = xo::detail::OwnerMap;
    xo::trim_stable_cache();
    {
        const auto cap = xo::stable(4032);
        auto first = Buffer::create(1024, cap);
        auto name = first.root().name();
        std::string expected(63, 'c');
        need(name.assign(expected), "page: initial string");
        for (int i = 0; i != 2; ++i) {
            const auto& s = first.plain_root().name;
            expected.push_back('\0');
            need(name.assign(std::string_view(s.data(), s.size() + 1)) && name.copy() == expected,
                 "page: overwrite from alias including terminator");
            first.root().gold() = 71;
        }
        // The next owner needs a new page. A failed commit may not
        // advance the run or invalidate a live peer.
        xo::detail::fail_next_vm_operation(Op::Enable);
        need(!Buffer::try_create(128, cap), "page: second commit succeeded");
        auto next = Buffer::try_create(128, cap);
        need(next && next->root().name().assign("other") && name.copy() == expected &&
             first.root().gold().get() == 71, "page: retry changed peer");
    }
    for (std::size_t maximum : {192u, 193u, 448u, 449u, 960u, 961u, 1984u, 1985u, 4032u, 4033u,
                                8128u, 8129u, 65472u, 65473u, 131008u, 2097088u, 2097089u}) {
        xo::trim_stable_cache();
        const auto cap = xo::stable(maximum);
        for (auto op : {Op::Reserve, Op::Enable, Op::Prepare}) {
            xo::detail::fail_next_vm_operation(op);
            need(!Buffer::try_create(128, cap), "page: injected creation succeeded");
            xo::trim_stable_cache();
        }
        auto b = Buffer::create(128, cap);
        auto peer = Buffer::create(128, cap);
        peer.root().gold() = 81;
        auto* p = b.raw().data();
        need(b.address_stable() && b.growth_policy() == xo::XGrowPolicy::Stable &&
             b.maximum_capacity() == maximum && Map::payload_of(p + maximum - 1) == p &&
             !Map::same_payload(p, peer.raw().data()), "page: owner identity");
#if defined(_WIN64) && XBUFFER_THREAD_CACHES
        if (xo::detail::SlotSlab::page_size() == 4096) {
            std::size_t charge = 256;
            while (charge < maximum + 64) charge *= 2;
            need(b.mapped_bytes() == charge && (charge >= Map::granule_bytes ||
                 reinterpret_cast<std::uintptr_t>(peer.raw().data()) ==
                 reinterpret_cast<std::uintptr_t>(p) + charge), "page: mapping geometry");
            if (charge > 4096 && charge < Map::granule_bytes) {
                need(b.accessible_bytes() == 4032 && b.reserved_bytes() == charge - 64,
                     "page: sparse range opens one page");
                xo::detail::fail_next_vm_operation(Op::Enable);
                need(!b.grow(4033 - b.get_size()) && b.raw().data() == p && b.get_size() == 128 &&
                     b.accessible_bytes() == 4032 && peer.root().gold().get() == 81,
                     "page: failed second page");
                need(b.grow(4033 - b.get_size()) && b.accessible_bytes() >= 4033 &&
                     b.raw().data() == p, "page: retry second page");
            }
        }
#endif
        auto name = b.root().name();
        std::string text(maximum < 256 ? 32 : maximum / 2, 'x');
        need(name.assign(text) && b.raw().data() == p && b.grow(maximum - b.get_size()) &&
             !b.grow(1) && name.copy() == text, "page: growth boundary");
        b.shrink_to_fit();
        need(b.raw().reclaim_tail_pages().complete(), "page: tail reclaim");
        auto wire = b.save_verified();
        auto copy = Buffer::try_load(wire, cap);
        need(copy && copy->root().name().copy() == text && copy->address_stable(), "page: wire");
        auto status = b.transact([](auto r) {
            r.gold() = 1;
            (void)r.name().assign("changed");
            return false;
        });
        need(!status && name.copy() == text && !b.root().gold().get(), "page: undo");
        xo::detail::fail_next_vm_operation(Op::Prepare);
        const auto raised = maximum < 8192 ? 8192u : 4194240u;
        need(!b.set_maximum_capacity(raised) && b.raw().data() == p && name.copy() == text &&
             b.maximum_capacity() == maximum, "page: failed increase");
        need(b.set_maximum_capacity(raised) && !name.valid() && b.root().name().copy() == text &&
             b.root().name().append(std::string(3000, 'z')), "page: explicit increase");
        xo::trim_stable_cache();
        need(peer.root().gold().get() == 81 && copy->root().name().copy() == text, "page: live neighbour");
    }
    xo::trim_stable_cache();
}

void stable_batches() {
    constexpr std::size_t mib = 1024 * 1024;
    xo::trim_stable_cache();
    const auto cap = xo::stable(2 * mib);
    const auto start = xo::stable_cache_stats();
    auto previous = [&] {
        auto b = Buffer::create(256, cap);
        const auto address = b.raw().data();
        const auto epoch = b.raw().epoch();
        auto v = b.root().items();
        unsigned grows = 0, pages = 0;
        for (unsigned i = 0; i < 12000; ++i) {
            const auto logical = b.get_size(), open = b.accessible_bytes();
            auto item = v.emplace_back();
            item.id() = static_cast<int>(i);
            need(item.note().assign("a short out of line note"), "stable: record");
            grows += logical != b.get_size();
            pages += open != b.accessible_bytes();
            need(used_of(b) <= b.get_size() && b.get_size() <= b.accessible_bytes() &&
                     b.raw().data() == address && b.raw().epoch() == epoch, "stable: prefix");
        }
        need(grows <= 16 && pages <= grows && v[11999].id().get() == 11999, "stable: bounded batches");
        return v;
    }();
#if XBUFFER_THREAD_CACHES
    const auto idle = xo::stable_cache_stats();
    need(idle.misses == start.misses + 1 && idle.cached_blocks == 1 &&
             idle.cached_accessible_bytes < 65536, "stable: thread trim");
    xo::detail::fail_next_vm_operation(xo::detail::VmOperation::Reserve);
    need(!Buffer::try_create(256, cap) && xo::stable_cache_stats().cached_blocks == 1,
         "stable: failed hit");
#else
    need(start.cached_blocks == 0 && xo::stable_cache_stats().cached_blocks == 0, "stable: no thread cache");
#endif
    {
        auto b = Buffer::create(256, cap);
        auto v = b.root().items();
        need(!previous.valid() && !previous.reserve(32) && b.ok() && v.size() == 0, "stable: stale cache");
#if XBUFFER_THREAD_CACHES
        need(xo::stable_cache_stats().hits == start.hits + 1, "stable: thread hit");
        need(b.grow(500000), "stable: repeat large");
#endif
    }
#if XBUFFER_THREAD_CACHES
    const auto hot = xo::stable_cache_stats();
    need(hot.cached_accessible_bytes >= 500000 && hot.cached_accessible_bytes < mib, "stable: repeated demand");
    {
        auto b = Buffer::create(256, cap);
        need(b.get_size() == 256 && b.accessible_bytes() == hot.cached_accessible_bytes, "stable: small hit");
    }
    need(xo::stable_cache_stats().cached_accessible_bytes < 65536, "stable: small return");
#endif
    xo::trim_stable_cache();
    need(xo::stable_cache_stats().cached_blocks == 0, "stable: purge");
}

void interleaved_growth() {
    Buffer b = Buffer::create(kMax, xo::maximum_capacity(kMax));
    auto items = b.root().items();
    need(items.resize(4), "fit: items");
    auto first = items[0].note();
    auto second = items[1].note();
    const std::string cold(27648, 'c');
    need(items[2].note().assign(cold) && items[3].note().assign(cold), "fit: cold notes");
    const auto limit = (kMax - used_of(b) - 16) / 64;
    unsigned layouts = 0;
    for (unsigned i = 0; i < limit; ++i) {
        const auto epoch = b.raw().epoch();
        need(b.append_fit(i % 2 ? second : first, std::string(64, i % 2 ? 'b' : 'a')), "fit: interleaved");
        layouts += epoch != b.raw().epoch();
        need(used_of(b) <= b.get_size() && b.get_size() <= kMax, "fit: bounds");
    }
    need(layouts < 16 && first.copy() == std::string(64 * ((limit + 1) / 2), 'a') &&
             second.copy() == std::string(64 * (limit / 2), 'b') &&
             items[2].note().copy() == cold && items[3].note().copy() == cold, "fit: skew or contents");
}

// A live tail block needs only its growth, including the final zero and
// rounding. A fresh block of the same length would not fit.
void string_boundary() {
    constexpr std::size_t limit = 4096;
    for (const std::size_t initial : {std::size_t(256), limit}) {
        Buffer b = Buffer::create(initial, xo::maximum_capacity(limit));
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
    Buffer b = Buffer::create(limit, xo::maximum_capacity(limit));
    auto name = b.root().name();
    need(name.assign(std::string(1800, 'a')), "non-tail: initial");
    b.root().items().emplace_back().note() = std::string(512, 'n');
    need(b.ok(), "non-tail: setup");
    const auto before = b.save_compact(kPlain);
    need(!name.assign(std::string(2500, 'b')) && b.error() == xo::XErrc::capacity_exceeded,
         "non-tail: incorrectly credited a live block");
    b.clear_error();
    need(b.save_compact(kPlain) == before, "non-tail: value changed");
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
    // This checks the legacy slot preflight (4 KiB of slack). Stable
    // grows in adaptive VM batches, covered separately below.
    auto b = Buffer::create(256, xo::maximum_capacity(xo::XBufferCore::DEFAULT_MAXIMUM_CAPACITY));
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
void tail_delta(bool fixed) {
    auto b = fixed ? Buffer::create(256)
                   : Buffer::create(256, xo::maximum_capacity(xo::XBufferCore::DEFAULT_MAXIMUM_CAPACITY));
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
        need(replica.raw().try_apply_delta_verified<Player>(dt, cursor).has_value() &&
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
    if (fixed) {
        need(b.set_maximum_capacity(b.maximum_capacity() + 1) && !name.valid(), "tail delta: raise");
        need(b.root().name().append("after"), "tail delta: raised write");
        sync();
    }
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
    // A string assigned from a view into the same payload (rebased by its
    // offset, which a relayout does not keep); from a copy it is relayouted.
    {
        Buffer b = near_limit(0);
        auto root = b.root();
        const std::string_view inside = std::string_view(b.plain_root().bag.find(0u)->second.note);
        const auto image = image_of(b);
        root.name() = inside;
        need(b.error() == xo::XErrc::capacity_exceeded, "inside view: not capacity_exceeded");
        need(image_of(b) == image, "inside view: the buffer changed");
        b.clear_error();
        root.name() = std::string(inside);
        need(b.ok() && root.name().copy() == std::string(4000, 's'), "inside view: the copy was not assigned");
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
            const xo::XStatus applied = rx.raw().try_apply_delta_verified<Player>(d, cursor);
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
} // namespace

int main() {
    typed_factories();
    reacquire_root();
    churn(0, 200000);
    churn(1, 50000);
    churn(2, 50000);
    for (int storage = 0; storage < 3; ++storage) {
        proxies_across(storage);
        over_maximum(storage);
    }
    refusals();
    long_append();
    append_in_place();
    fitting_strings();
    stable_lifetimes(false);
    stable_lifetimes(true);
    nested_emplace();
    ordered_initialization();
    first_block_free_space();
    nested_index_writes();
    typed_maximum();
    default_owners();
    stable_after_peak();
    stable_repeated_demand();
    stable_keep_local_batch();
    cross_thread_controls();
    stable_cross_thread_batch();
    stable_mixed_limits();
    stable_occupied_hint();
    stable_group_limits();
    stable_release_runs();
    stable_page_limits();
    stable_interleaved();
    stable_holes();
    stable_vacant_classes();
    inline_assignment_lengths();
    first_blocks_and_overwrite();
    ordinary_first_block_preflight();
    stable_first_chars();
    stable_copy_failure();
    stable_exact_batches();
    shared_push_length();
    refill_after_miss();
    first_array_across_small_limit();
    reserved_writes();
    stable_cached_writes();
    stable_skew();
    stable_limits();
    stable_raise();
    stable_pool();
    stable_batches();
    interleaved_growth();
    string_boundary();
    vector_boundary();
    amortized_growth();
    vm_growth();
    tail_delta(false);
    tail_delta(true);
    push_growth();
    std::printf("test_proxy_limit: OK\n");
    return 0;
}
