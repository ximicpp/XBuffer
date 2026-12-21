// Proxies at the maximum: an operation that would pass the buffer's maximum
// relayouts the content once and asks for the room again before it records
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
//   - a long string assigned to a head without a block (an element
//     emplace_back() just built, or an inline value) takes a block at the end
//     of the payload, as an assignment through edit() does (the same bytes);
//     with a free block of its size it takes that block; with too little
//     room the buffer grows; after a recorded failure it is refused;
//   - the same paths with and without exceptions (this file builds as both).
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <utility>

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
struct Ints {
    std::int64_t tag{};
    xo::XVector<std::int32_t> v;
};
} // namespace pl
XBUFFER_RECORD(pl::Item, id, count, note)
XBUFFER_RECORD(pl::Player, gold, name, items, bag)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Player, "test.proxy_limit.Player")
XBUFFER_RECORD(pl::Ints, tag, v)
XBUFFER_REGISTER_SCHEMA_NAME(pl::Ints, "test.proxy_limit.Ints")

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
        y.edit([&](Player& p) {
            for (std::int32_t i = 0; i < 4; ++i) {
                auto& e = p.items.emplace_back();
                e.id = i;
                e.note.assign(long_a + std::to_string(i));
            }
            p.items[1].note.assign("short");
            p.items[1].note.assign(long_b);
            p.items.emplace_back().note.assign(std::string(p.items[0].note));
            p.items.emplace_back().note.assign(std::string(p.items[2].note));
        });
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
    long_append();
    push_growth();
    string_first_block();
    std::printf("test_proxy_limit: OK\n");
    return 0;
}
