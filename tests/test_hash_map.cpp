// XHashMap (xbuffer_hash_map.hpp; docs/USER_GUIDE.md section 3.8).
//
//   model:   random operations inside edit() against std::map, with integer,
//            string and enum keys, records, strings and nested maps as values;
//            now and then the buffer is sent (verified and compact), cloned
//            and relayouted, and every copy answers as the model does;
//   proxies: the same through proxies and transact() on a buffer that moves,
//            one that grows in place and one that keeps touches only. A
//            rolled-back transaction leaves the image byte for byte; a replica
//            fed with touched_only deltas (digest on) follows, so every write
//            of the map marked what it wrote, inside edit() too;
//   scopes:  maps that outgrow the buffer's slot inside one edit();
//   full:    a buffer at its maximum: a write that has no room, at any of its
//            allocations, leaves the content as it was; a proxy write takes
//            the room that freed blocks and spare capacity hold;
//   nested:  a rolled-back transaction that removed or replaced a record whose
//            containers hold records with strings gives all of them back;
//   aliases: keys and values that lie in the map itself, at every size around
//            a growth;
//   whole:   a map assigned from another one, alone and in a record: a copy
//            without room hides no entry, a move within one buffer allocates
//            nothing, and a replica follows;
//   hostile: any bytes in the index: no operation leaves the payload (run
//            under ASan), a rolled-back one leaves the image byte for byte,
//            rebuild() makes it right and finds a key twice;
//   api:     the std::unordered_map names, references across a reserve, the
//            slot of a key (the hash is part of the wire content), the schema.
//
// Built with and without exceptions. Usage: [steps] (default 12000 per part).
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "../experimental/xbuffer_hash_map.hpp"
#include "../xbuffer_receiver.hpp"
#include "../contrib/delta/xbuffer_delta.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace xo = xbuffer;

namespace hm {
struct Item {
    std::int64_t id{};
    xo::XString name;
    xo::XVector<std::int32_t> values;
};
enum class Kind : std::int8_t {};
struct Shelf {
    std::uint32_t row{};
    xo::XHashMap<std::uint32_t, std::uint32_t> counts;
};
struct Root {
    std::int64_t step{};
    xo::XHashMap<std::int32_t, Item> items;
    xo::XHashMap<xo::XString, xo::XString> names;
    xo::XHashMap<std::uint64_t, std::uint64_t> plain;
    xo::XHashMap<Kind, xo::XOptional<xo::XString>> kinds;
    xo::XHashMap<std::uint32_t, Shelf> shelves;
};
// Containers of records with containers, on both sides of a map.
struct Crate {
    xo::XVector<Item> goods;
    xo::XHashMap<std::int32_t, Item> listed;
};
struct Depot {
    xo::XHashMap<std::uint32_t, Crate> crates;
    xo::XVector<Crate> spare;
};
// The layout of XHashMap<uint64, uint64> under another name.
struct Lookalike {
    xo::XVector<xo::XKeyValue<std::uint64_t, std::uint64_t>> entries_;
    xo::XVector<std::uint32_t> index_;
};
} // namespace hm
XBUFFER_RECORD(hm::Item, id, name, values)
XBUFFER_RECORD(hm::Shelf, row, counts)
XBUFFER_RECORD(hm::Root, step, items, names, plain, kinds, shelves)
XBUFFER_RECORD(hm::Crate, goods, listed)
XBUFFER_RECORD(hm::Depot, crates, spare)
XBUFFER_RECORD(hm::Lookalike, entries_, index_)
XBUFFER_REGISTER_SCHEMA_NAME(hm::Root, "test.hash_map.Root")
XBUFFER_REGISTER_SCHEMA_NAME(hm::Depot, "test.hash_map.Depot")

namespace {
using hm::Item;
using hm::Kind;
using hm::Root;
using Buffer = xo::XBuffer<Root>;

int g_failures = 0;
int g_step = 0;
const char* g_part = "";
#define CHECK(c)                                                                                       \
    do {                                                                                               \
        if (!(c) && ++g_failures <= 20)                                                                \
            std::fprintf(stderr, "FAIL %s step %d, line %d: %s\n", g_part, g_step, __LINE__, #c);      \
    } while (0)

struct ItemModel {
    std::int64_t id = 0;
    std::string name;
    std::vector<std::int32_t> values;
    bool operator==(const ItemModel&) const = default;
};
struct Model {
    std::map<std::int32_t, ItemModel> items;
    std::map<std::string, std::string> names;
    std::map<std::uint64_t, std::uint64_t> plain;
    std::map<int, std::optional<std::string>> kinds;
    std::map<std::uint32_t, std::map<std::uint32_t, std::uint32_t>> shelves;
};

// Every key of the model is found with its value, and the sizes agree.
template <class Map, class Ref, class Same>
bool same_map(const Map& map, const Ref& ref, Same same) {
    if (map.size() != ref.size()) return false;
    std::size_t seen = 0;
    for (const auto& entry : map) seen += map.find(entry.first) == map.begin() + (&entry - std::to_address(map.begin()));
    if (seen != ref.size()) return false;
    for (const auto& [key, value] : ref) {
        const auto it = map.find(static_cast<typename Map::key_arg>(key));
        if (it == map.end() || !same(it->second, value)) return false;
    }
    return true;
}
bool same(const Root& r, const Model& m) {
    const auto equal = [](const auto& a, const auto& b) { return a == b; };
    return same_map(r.items, m.items, [](const Item& a, const ItemModel& b) {
               return ItemModel{a.id, std::string(a.name.view()), {a.values.begin(), a.values.end()}} == b;
           }) &&
           same_map(r.names, m.names, equal) && same_map(r.plain, m.plain, equal) &&
           same_map(r.kinds, m.kinds, [](const auto& a, const auto& b) {
               return a.has_value() == b.has_value() && (!b || a->view() == *b);
           }) &&
           same_map(r.shelves, m.shelves, [&](const hm::Shelf& a, const auto& b) { return same_map(a.counts, b, equal); });
}
bool same(Buffer& b, const Model& m) {
    bool good = false;
    b.read([&](const Root& r) { good = same(r, m); });
    return good;
}
void check_copies(Buffer& b, const Model& m) {
    CHECK(same(b, m));
    auto verified = Buffer::load(b.save_verified()), compact = Buffer::load(b.save_compact());
    CHECK(same(verified, m) && same(compact, m));
    xo::XReceiver<xo::XLink::from_client> rx(xo::maximum_capacity(std::size_t(1) << 24));
    auto got = rx.load<Root, xo::XCheck::full>(b.save_compact());
    CHECK(got && same(*got, m));
}

struct Random {
    std::mt19937 rng;
    std::uint32_t operator()(std::uint32_t below) { return static_cast<std::uint32_t>(rng() % below); }
    std::string text() {
        std::string t = "n" + std::to_string((*this)(1000));
        if ((*this)(3) == 0) t += std::string(1 + (*this)(90), 'x');
        return t;
    }
};

// A record with strings and a vector in another buffer, and its model.
ItemModel donor_model(std::uint32_t i) {
    return {i, std::string(i * 13u % 70u, 'd'), std::vector<std::int32_t>(i * 5u % 17u, static_cast<std::int32_t>(i))};
}
const Item& donor(std::uint32_t i) {
    static Buffer buffer = [] {
        auto b = Buffer::create(4096);
        CHECK(b.edit([](Root& r) {
            for (std::uint32_t k = 0; k < 16; ++k) {
                const ItemModel from = donor_model(k);
                Item& to = r.items[static_cast<std::int32_t>(k)];
                to.id = from.id;
                to.name = from.name;
                to.values.assign(from.values.begin(), from.values.end());
            }
        }, 8192));
        return b;
    }();
    const Item* item = nullptr;
    buffer.read([&](const Root& r) { item = &r.items.at(static_cast<std::int32_t>(i)); });
    return *item;
}

// One random change of the map, drawn once and applied to the model, to a
// plain reference inside edit() and to proxies.
struct Change {
    std::uint32_t what;
    std::int32_t key;
    std::string text, other;
    std::vector<std::int32_t> values;

    Change(Random& random, std::uint32_t span, std::uint32_t erases)
        : what(random(16)), key(static_cast<std::int32_t>(random(span)) - 3), text(random.text()), other(random.text()) {
        if (random(10) < erases) what = 16 + random(6);
        values.assign(random(9), key);
    }
    std::string name() const { return (key % 2 ? "key-with-a-block-of-its-own-" : "k") + std::to_string(key); }
    std::uint64_t wide() const { return static_cast<std::uint64_t>(key) * 0x100000001ull; }
    Kind kind() const { return static_cast<Kind>(key % 100); }
    std::uint32_t shelf() const { return static_cast<std::uint32_t>(key) % 7u; }

    void to(Model& m) const {
        const auto k = static_cast<std::uint32_t>(key);
        switch (what) {
            case 0: case 1: case 2: m.items[key] = {key, text, values}; break;
            case 3: m.items.insert_or_assign(key, donor_model(k & 15u)); break;
            case 4: case 5: case 6: m.names.insert_or_assign(name(), text); break;
            case 7: m.names.try_emplace(name(), other); break;
            case 8: case 9: m.plain[wide()] = k; break;
            case 10: m.plain.insert_or_assign(wide(), 3); break;
            case 11: m.plain.try_emplace(wide(), 4); break;
            case 12: m.kinds[key % 100] = text; break;
            case 13: m.kinds.try_emplace(key % 100); break;
            case 14: case 15: m.shelves[shelf()][k] = k; break;
            case 16: case 17: m.items.erase(key); break;
            case 18: m.names.erase(name()); break;
            case 19: m.plain.erase(wide()); break;
            case 20: m.kinds.erase(key % 100); break;
            default: if (auto it = m.shelves.find(shelf()); it != m.shelves.end() && !it->second.erase(k)) m.shelves.erase(it);
        }
    }
    // `mark` is called with what this function wrote itself; the maps mark
    // their own writes.
    template <class Mark>
    void to(Root& r, Mark mark) const {
        const auto k = static_cast<std::uint32_t>(key);
        switch (what) {
            case 0: case 1: case 2: {
                Item& e = r.items[key];
                e.id = key;
                e.name = text;
                e.values.assign(values.begin(), values.end());
                mark(e);
                break;
            }
            case 3: (void)r.items.insert_or_assign(key, donor(k & 15u)); break;
            case 4: case 5: case 6: (void)r.names.insert_or_assign(name(), text); break;
            case 7: (void)r.names.try_emplace(name(), other); break;
            case 8: case 9: mark(r.plain[wide()] = k); break;
            case 10: (void)r.plain.insert_or_assign(wide(), 3); break;
            case 11: (void)r.plain.try_emplace(wide(), 4u); break;
            case 12: mark(r.kinds[kind()] = text); break;
            case 13: (void)r.kinds.try_emplace(kind()); break;
            case 14: case 15: mark(r.shelves[shelf()].counts[k] = k); break;
            case 16: r.items.erase(key); break;
            case 17: if (const auto it = r.items.find(key); it != r.items.end()) r.items.erase(it); break;
            case 18: r.names.erase(name()); break;
            case 19: r.plain.erase(wide()); break;
            case 20: r.kinds.erase(kind()); break;
            default: if (auto it = r.shelves.find(shelf()); it != r.shelves.end() && !it->second.counts.erase(k)) r.shelves.erase(it);
        }
    }
    void to(xo::XRef<Root> r) const {
        const auto k = static_cast<std::uint32_t>(key);
        switch (what) {
            case 0: case 1: case 2: {
                auto e = r.items()[key];
                e.id() = key;
                e.name() = text;
                e.values().assign(values);
                break;
            }
            case 3: (void)r.items().insert_or_assign(key, donor(k & 15u)); break;
            case 4: case 5: case 6: (void)r.names().insert_or_assign(name(), text); break;
            case 7: (void)r.names().try_emplace(name(), other); break;
            case 8: case 9: r.plain()[wide()] = k; break;
            case 10: (void)r.plain().insert_or_assign(wide(), 3); break;
            case 11: (void)r.plain().try_emplace(wide(), 4u); break;
            case 12: r.kinds()[kind()] = text; break;
            case 13: (void)r.kinds().try_emplace(kind()); break;
            case 14: case 15: r.shelves()[shelf()].counts()[k] = k; break;
            case 16: case 17: r.items().erase(key); break;
            case 18: r.names().erase(name()); break;
            case 19: r.plain().erase(wide()); break;
            case 20: r.kinds().erase(kind()); break;
            default: if (r.shelves().contains(shelf()) && !r.shelves()[shelf()].counts().erase(k)) r.shelves().erase(shelf());
        }
    }
};

constexpr std::uint32_t spans[] = {8, 60, 700, 9000};
// Fill, then as many erases as inserts, then mostly erases.
std::uint32_t erases_at(int i, int steps) { return i < steps / 3 ? 2u : i < steps * 2 / 3 ? 5u : 8u; }

void model(int steps) {
    g_part = "model";
    Random random{std::mt19937(7)};
    auto b = Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 26));
    Model m;
    for (const std::uint32_t span : spans)
        for (int i = 0; i < steps; ++i, ++g_step) {
            const Change c(random, span, erases_at(i, steps));
            c.to(m);
            CHECK(b.edit([&](Root& r) { c.to(r, [](const auto&) {}); }, std::size_t(1) << 20));
            CHECK(b.ok());
            if (g_step % 1499 == 0 || i + 1 == steps) check_copies(b, m);
            if (g_step % 6007 == 0) CHECK(b.relayout() && same(b, m));
            if (random(4000) == 0) {
                CHECK(b.edit([](Root& r) { r.items.clear(); r.names.clear(); }));
                m.items.clear();
                m.names.clear();
            }
        }
}

std::string image_of(Buffer& b) { return std::string(b.save_verified()); }

// A replica fed with deltas that compare (or carry) only what was marked; the
// digest refuses one that misses a changed byte.
struct Follower {
    xo::XDeltaBaseline base;
    xo::XDeltaCursor cursor;
    xo::XReceiver<xo::XLink::from_server> rx{xo::maximum_capacity(std::size_t(1) << 26)};
    Buffer replica;
    std::string delta;

    explicit Follower(xo::XDeltaRecord record) : base(record) {}
    bool follow(Buffer& b) {
        xo::XDeltaOptions options;
        options.touched_only = true;
        options.digest = true;
        // (At the maximum the free directory may have no room; a relayout
        // leaves nothing to list.)
        if (!xo::try_save_delta_into(b, delta, base, options) &&
            !(b.relayout() && xo::try_save_delta_into(b, delta, base, options))) return false;
        return delta.empty() || xo::apply_delta(rx, replica, delta, cursor);
    }
};

void proxies(int steps, const char* part, Buffer b, xo::XDeltaRecord record) {
    g_part = part;
    Random random{std::mt19937(11)};
    Model m;
    Follower follower{record};
    std::size_t rolled_back = 0;
    for (const std::uint32_t span : spans)
        for (int i = 0; i < steps; ++i, ++g_step) {
            const std::uint32_t erases = erases_at(i, steps);
            const std::uint32_t how = random(8);
            if (how < 2) {
                const bool keep = random(2) != 0, compare = random(6) == 0;
                const std::string before = keep || !compare ? std::string() : image_of(b);
                Model next = m;
                const xo::XStatus st = b.transact([&](xo::XRef<Root> r) {
                    for (std::uint32_t n = 1 + random(6); n != 0; --n) {
                        const Change c(random, span, erases);
                        c.to(next);
                        c.to(r);
                    }
                    if (random(20) == 0) {
                        r.plain().clear();
                        next.plain.clear();
                    }
                    if (random(20) == 0) r.names().reserve(static_cast<std::uint32_t>(next.names.size()) + random(200));
                    return keep;
                });
                CHECK(bool(st) == keep);
                if (keep) m = std::move(next);
                else ++rolled_back;
                if (!before.empty()) CHECK(image_of(b) == before);
            } else {
                const Change c(random, span, erases);
                c.to(m);
                if (how < 5) c.to(b.root());
                else CHECK(b.edit([&](Root& r) { c.to(r, [&](const auto& written) { b.touch(written); }); }, std::size_t(1) << 20));
            }
            CHECK(b.ok());
            if (random(7) == 0) CHECK(follower.follow(b));
            if (g_step % 997 == 0 || i + 1 == steps) CHECK(same(b, m) && follower.follow(b) && same(follower.replica, m));
            if (g_failures > 20) return;
        }
    CHECK(rolled_back > 0);
    std::uint32_t seen = 0;
    auto items = b.root().items();
    for (std::uint32_t i = 0; i < items.size(); ++i) {
        const auto it = m.items.find(items.entry(i).key());
        seen += it != m.items.end() && items.entry(i).value().id() == it->second.id;
    }
    CHECK(seen == m.items.size() && !items.entry(seen).value().valid());
}

// A map that outgrows the slot of its buffer inside one edit(): what it
// allocates then lies in a second range of addresses until the scope ends.
void scopes(int steps) {
    g_part = "scopes";
    Random random{std::mt19937(13)};
    for (int round = 0; round < steps / 200; ++round) {
        auto b = Buffer::create(256, xo::maximum_capacity(std::size_t(1) << 26));
        Model m;
        Follower follower{round % 2 ? xo::XDeltaRecord::copy : xo::XDeltaRecord::touches};
        for (std::uint32_t scope = 0; scope < 6; ++scope, ++g_step) {
            const std::uint32_t changes = 1 + random(scope % 2 ? 400u : 40u), span = spans[1 + random(3)];
            CHECK(b.edit([&](Root& r) {
                for (std::uint32_t i = 0; i < changes; ++i) {
                    const Change c(random, span, 2 + scope);
                    c.to(m);
                    c.to(r, [&](const auto& written) { b.touch(written); });
                }
                CHECK(b.ok() && same(r, m));
            }));
            CHECK(b.ok() && same(b, m) && follower.follow(b) && same(follower.replica, m));
        }
    }
}

// Every entry is found where it is.
template <class Map>
bool whole_index(const Map& map) {
    for (auto it = map.begin(); it != map.end(); ++it)
        if (map.find(it->first) != it) return false;
    return true;
}

void full(int steps) {
    g_part = "full";
    Random random{std::mt19937(13)};
    std::size_t refused = 0;
    for (const std::size_t maximum : {std::size_t(3000), std::size_t(8192), std::size_t(20000), std::size_t(70000)})
        for (const bool by_proxy : {false, true}) {
            auto b = Buffer::create(2048, xo::maximum_capacity(maximum));
            Model m;
            Follower follower{xo::XDeltaRecord::copy};
            for (int i = 0; i < steps / 4; ++i, ++g_step) {
                const Change c(random, 4000, i % 1000 < 600 ? 1u : 7u);
                Model next = m;
                // Writes that are one operation of the map: all or nothing.
                if (c.what < 3 || c.what == 8 || c.what == 9 || c.what == 12 || c.what == 14 || c.what == 15) continue;
                c.to(next);
                bool done;
                if (by_proxy) {
                    c.to(b.root());
                    done = b.ok();
                } else {
                    done = b.edit([&](Root& r) { c.to(r, [](const auto&) {}); });
                    CHECK(done == b.ok());
                }
                if (done) {
                    m = std::move(next);
                } else {
                    ++refused;
                    CHECK(b.error() == xo::XErrc::capacity_exceeded || b.error() == xo::XErrc::out_of_storage);
                    b.clear_error();
                }
                // After every write, also a failed one: that one makes the
                // next delta compare everything, which hides missing marks.
                CHECK(follower.follow(b));
                if (by_proxy && i % 16 == 0) {
                    (void)b.root().names().reserve(b.root().names().size() + random(12));
                    b.clear_error();
                    CHECK(follower.follow(b));
                }
                if (i % 8 == 0) CHECK(same(b, m));
            }
            CHECK(same(b, m) && follower.follow(b) && same(follower.replica, m));
        }
    CHECK(refused > 100);

    // At the maximum a proxy write takes what freed blocks and spare capacity
    // hold: a map filled, thinned out and filled again with longer strings
    // ends as large as one that was filled with them at once.
    for (const int how : {0, 1, 2, 3}) {
        const bool transact = how % 2 != 0;
        const auto add = [&](Buffer& b, std::uint32_t i, std::size_t length) {
            const std::string name = std::to_string(i), text(length, 'x');
            if (!transact) return b.root().names().try_emplace(name, text);
            return bool(b.transact([&](xo::XRef<Root> r) { return r.names().try_emplace(name, text); }));
        };
        const auto limit = xo::maximum_capacity(how < 2 ? 12000 : 30000);
        auto fresh = Buffer::create(2048, limit), b = Buffer::create(2048, limit);
        std::uint32_t most = 0, n = 0;
        while (add(fresh, most, 40)) ++most;
        while (add(b, n, 24)) ++n;
        for (std::uint32_t i = 0; i < n; ++i)
            if (i % 4 != 0) CHECK(b.root().names().erase(std::to_string(i)));
        b.clear_error();
        while (add(b, n, 40)) ++n;
        b.clear_error();
        std::uint32_t size = 0;
        b.read([&](const Root& r) { size = whole_index(r.names) ? r.names.size() : 0u; });
        CHECK(size + 4 >= most);
    }

    // A record that fails in a spare slot leaves bytes there.
    auto big = Buffer::create(4096);
    const Item* item = nullptr;
    CHECK(big.edit([&](Root& r) {
        r.items[1].id = 0x1122334455;
        r.items[1].name = std::string(5000, 'x');
        item = &r.items.at(1);
    }, 8192));
    auto b = Buffer::create(2048, xo::maximum_capacity(4096));
    CHECK(b.edit([](Root& r) {
        r.items.reserve(20);
        for (int i = 0; i < 8; ++i) r.items[i].id = 7;
    }));
    for (const bool by_proxy : {false, true}) {
        Follower follower{xo::XDeltaRecord::copy};
        b.root().items()[0].id() = 8;
        CHECK(follower.follow(b));
        if (by_proxy) CHECK(!b.root().items().try_emplace(9, *item));
        else CHECK(!b.edit([&](Root& r) { (void)r.items.try_emplace(9, *item); }));
        CHECK(!b.ok());
        b.clear_error();
        b.root().items()[0].id() = 9;
        CHECK(b.root().items().size() == 8 && follower.follow(b));
    }
}

void aliases() {
    g_part = "aliases";
    const auto text = [](int i) { return (i % 2 ? "a-name-with-a-block-of-its-own-" : "n") + std::to_string(i); };
    for (int n = 1; n < 70; ++n)
        for (int how = 0; how < 6; ++how) {
            g_step = n * 10 + how;
            auto b = Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 18).with_growth(xo::XGrowPolicy::Explicit));
            Model m;
            for (int i = 0; i < n; ++i) {
                b.root().names().try_emplace(text(i), text(i + 1000));
                m.names.emplace(text(i), text(i + 1000));
            }
            if (n % 3 == 0) (void)b.relayout();   // no spare room: the write moves the payload
            const std::string from = text(n / 2), last = text(n - 1);
            const std::string value = m.names[from];
            std::string_view key_in, value_in;
            const xo::XString* in = nullptr;
            b.read([&](const Root& r) {
                in = &r.names.at(from);
                key_in = r.names.find(from)->first.view();
                value_in = in->view();
            });
            auto names = b.root().names();
            switch (how) {
                case 0:   // a value of the map becomes a key
                    CHECK(b.edit([&](Root& r) { (void)r.names.try_emplace(r.names.at(from), r.names.at(last)); }, 1u << 14));
                    m.names.try_emplace(value, m.names[last]);
                    break;
                case 1:   // a value assigned from another entry, or from itself
                    CHECK(b.edit([&](Root& r) { r.names.insert_or_assign(last, r.names.at(from)); }, 1u << 14));
                    m.names[last] = value;
                    break;
                case 2:   // an entry erased by its own key
                    CHECK(b.edit([&](Root& r) { CHECK(r.names.erase(r.names.find(from)->first) == 1); }));
                    m.names.erase(from);
                    break;
                case 3:   // the same through proxies: the payload may move first
                    CHECK(names.try_emplace(value_in, *in));
                    m.names.emplace(value, value);
                    break;
                case 4:
                    (void)names.insert_or_assign(last, value_in);
                    m.names[last] = value;
                    break;
                default:
                    names[value_in] = "new";
                    m.names[value] = "new";
                    CHECK(names.entry(0).key().with_view([&](std::string_view own) { return names.erase(own); }));
                    m.names.erase(text(0));
            }
            (void)key_in;
            CHECK(b.ok() && same(b, m));
        }
}

void whole() {
    g_part = "whole";
    using Counts = std::map<std::uint64_t, std::uint64_t>;
    const auto fill = [](auto& map, std::uint32_t from, std::uint32_t n) {
        for (std::uint32_t i = 0; i < n; ++i) map[from + i] = i;
    };
    const auto equal = [](const auto& a, const auto& b) { return a == b; };
    // n entries at the target, `more` at the source, which shares some keys.
    std::size_t refused = 0;
    for (const std::uint32_t n : {0u, 5u, 20u, 100u})
        for (const std::uint32_t more : {0u, 6u, 90u, 400u}) {
            g_step = static_cast<int>(n * 1000 + more);
            auto from = Buffer::create(1 << 16);
            CHECK(from.edit([&](Root& r) {
                fill(r.plain, 3, more);
                r.shelves[1].row = 9;
                fill(r.shelves[1].counts, 3, more);
                r.shelves[2].row = 7;
            }));
            CHECK(from.ok());
            for (std::size_t maximum = 512; maximum < 16384; maximum += maximum / 16 / 16 * 16)
                for (const bool record : {false, true}) {
                    auto b = Buffer::create(512, xo::maximum_capacity(maximum));
                    if (!b.edit([&](Root& r) {
                            if (record) fill(r.shelves[1].counts, 0, n);
                            else fill(r.plain, 0, n);
                        })) continue;
                    Follower follower{xo::XDeltaRecord::copy};
                    CHECK(follower.follow(b));
                    from.read([&](const Root& s) {
                        const bool done = b.edit([&](Root& r) {
                            if (record) r.shelves.at(1) = s.shelves.at(1);
                            else r.plain = s.plain;
                            // (Of the record this test marks what it wrote itself.)
                            if (record) b.touch(r.shelves.at(1));
                        });
                        CHECK(done == b.ok());
                        if (!done) ++refused;
                        b.clear_error();
                        b.read([&](const Root& r) {
                            CHECK(whole_index(r.plain) && whole_index(r.shelves));
                            if (record) CHECK(whole_index(r.shelves.at(1).counts));
                            if (done && record) CHECK(r.shelves.at(1).row == 9 && r.shelves.at(1).counts.size() == more);
                            if (done && !record) CHECK(r.plain.size() == more);
                        });
                        CHECK(follower.follow(b));
                    });
                }
        }
    CHECK(refused > 100);

    // Within one buffer: a move takes the blocks, the source is empty after it
    // and both go on; a copy leaves the source; onto itself nothing changes.
    for (const std::uint32_t n : {0u, 5u, 50u, 600u}) {
        g_step = static_cast<int>(n);
        auto b = Buffer::create(1 << 17);
        Follower follower{xo::XDeltaRecord::touches};
        Counts left, right;
        fill(right, 0, n);
        CHECK(b.edit([&](Root& r) {
            fill(r.shelves[1].counts, 0, n);
            fill(r.shelves[2].counts, 100, 30);
        }));
        CHECK(b.ok() && follower.follow(b));
        const auto step = [&](auto change) {
            CHECK(b.edit([&](Root& r) { change(r.shelves.at(1).counts, r.shelves.at(2).counts); }));
            CHECK(b.ok());
            b.read([&](const Root& r) {
                CHECK(same_map(r.shelves.at(1).counts, left, equal) && same_map(r.shelves.at(2).counts, right, equal));
            });
            CHECK(follower.follow(b));
        };
        step([](auto& a, auto& c) {
            const auto entries = a.begin();
            const auto index = a.index_.data();
            c = std::move(a);
            CHECK(a.empty() && a.index_.empty());
            if (entries != nullptr) CHECK(c.begin() == entries && c.index_.data() == index);
        });
        step([&](auto& a, auto&) { fill(a, 7, 40); fill(left, 7, 40); });
        left.erase(9);
        right.erase(3);
        step([](auto& a, auto& c) { c.erase(3); a.erase(9); });
        left = right;
        step([](auto& a, auto& c) { a = c; });
        step([](auto& a, auto& c) {
            auto &same_a = a, &same_c = c;
            a = same_a;
            c = std::move(same_c);
        });
    }
}

void hostile(int steps) {
    g_part = "hostile";
    Random random{std::mt19937(17)};
    for (int round = 0; round < steps / 40; ++round, ++g_step) {
        auto b = Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 20));
        const std::uint32_t n = random(40);
        CHECK(b.edit([&](Root& r) {
            for (std::uint32_t i = 0; i < n; ++i) {
                r.plain[i] = i;
                r.names[std::to_string(i)] = "v";
            }
            const auto spoil = [&](xo::XVector<std::uint32_t>& index) {
                if (random(2)) index.resize(random(70));
                const std::uint32_t range = random(3) == 0 ? 0xFFFFFFFFu : n + 3;
                for (std::uint32_t& slot : index)
                    if (random(4) != 0) slot = random(range) + (random(9) == 0 ? 1u : 0u);
            };
            spoil(r.plain.index_);
            spoil(r.names.index_);
        }, std::size_t(1) << 16));
        CHECK(b.ok());
        auto got = Buffer::load(b.save_verified());
        CHECK(got.edit([&](Root& r) {
            for (int i = 0; i < 30; ++i) {
                const std::uint32_t key = random(60);
                const std::string name = std::to_string(key);
                switch (random(6)) {
                    case 0: (void)r.plain.find(key); (void)r.names.contains(name); break;
                    case 5: r.plain.reserve(key); r.names.reserve(random(60)); break;
                    case 1: (void)r.plain.try_emplace(key, 5u); r.names[name] = "w"; break;
                    case 2: r.plain.erase(key); r.names.erase(name); break;
                    case 3: if (!r.plain.empty()) r.plain.erase(r.plain.begin() + key % r.plain.size()); break;
                    default: r.names.insert_or_assign(name, "a-longer-text-than-fits-inline"); break;
                }
            }
        }, std::size_t(1) << 16));
        const std::string before = image_of(got);
        for (const bool keep : {false, true}) {
            CHECK(bool(got.transact([&](xo::XRef<Root> r) {
                r.plain().reserve(random(60));
                r.plain().erase(random(60));
                r.plain()[random(60)] = 1u;
                r.names()[std::to_string(random(60))] = "p";
                r.names().erase(std::to_string(random(60)));
                return keep;
            })) == keep);
            if (!keep) CHECK(image_of(got) == before);
        }
        CHECK(got.ok());
        // The entries are what they are; every one is found after a rebuild,
        // unless a wrong index let a key in twice.
        CHECK(got.edit([&](Root& r) {
            std::map<std::uint64_t, int> keys;
            for (const auto& e : r.plain) ++keys[e.first];
            CHECK(r.plain.rebuild() == (keys.size() == r.plain.size()));
            for (const auto& [key, times] : keys) CHECK(r.plain.contains(key));
            CHECK(r.plain.size() > 8 || r.plain.index_.empty());
        }, std::size_t(1) << 16));
        CHECK(got.ok());
    }
    // An index too short for the entries passes the full check. What makes a
    // new one makes it long enough, whatever it was asked for.
    for (const std::uint32_t slots : {0u, 1u, 2u, 16u})
        for (const std::uint32_t n : {0u, 3u, 10u, 31u, 200u}) {
            auto b = Buffer::create(8192);
            CHECK(b.edit([&](Root& r) {
                for (std::uint32_t i = 0; i < 30; ++i) r.plain[i] = i;
                r.plain.index_.resize(slots);
                for (std::uint32_t& slot : r.plain.index_) slot = 1;
            }));
            xo::XReceiver<xo::XLink::from_client> rx(xo::maximum_capacity(std::size_t(1) << 20));
            auto got = rx.load<Root, xo::XCheck::full>(b.save_compact());
            CHECK(bool(got));
            if (!got) continue;
            CHECK(got->edit([&](Root& r) { r.plain.reserve(n); }, std::size_t(1) << 14));
            const bool renewed = n > (slots < 2 ? 8 : slots - slots / 4);
            got->read([&](const Root& r) { CHECK(!(renewed || slots < 2) || whole_index(r.plain)); });
            if (!renewed) CHECK(got->edit([](Root& r) { CHECK(r.plain.rebuild()); }, std::size_t(1) << 14));
            CHECK(got->ok());
            got->read([&](const Root& r) { CHECK(whole_index(r.plain) && r.plain.index_.size() >= 64); });
        }
    for (const std::uint32_t n : {4u, 30u}) {
        auto b = Buffer::create(4096);
        CHECK(b.edit([&](Root& r) {
            for (std::uint32_t i = 0; i < n; ++i) r.plain[i] = i;
            CHECK(r.plain.rebuild());
            r.plain.entries_[2].first = 1;
            CHECK(!r.plain.rebuild());
            // The index is whole all the same; the key gives its first entry.
            CHECK(r.plain.find(1) == r.plain.begin() + 1 && !r.plain.contains(2));
            for (std::uint32_t i = 3; i < n; ++i) CHECK(r.plain.at(i) == i);
        }));
        CHECK(b.ok());
    }
}

void api() {
    g_part = "api";
    g_step = 0;
    auto b = Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 22));
    CHECK(b.edit([](Root& r) {
        auto& map = r.plain;
        CHECK(map.empty() && map.find(1) == map.end() && map.count(1) == 0 && map.erase(1) == 0);
        const auto [at, inserted] = map.try_emplace(1, 10u);
        CHECK(inserted && at->first == 1 && at->second == 10 && !map.try_emplace(1, 11u).second);
        CHECK(!map.insert_or_assign(1, 12).second && map.at(1) == 12 && map.count(1) == 1);
        map.reserve(1000);
        const std::uint64_t* const first = &map.at(1);
        for (std::uint64_t i = 2; i <= 1000; ++i) map[i] = i;
        CHECK(first == &map.at(1) && *first == 12);
        // Erase while visiting: every entry is seen once.
        std::uint64_t visited = 0;
        for (auto it = map.begin(); it != map.end();) {
            ++visited;
            if (it->first % 3 == 0) it = map.erase(it);
            else ++it;
        }
        CHECK(visited == 1000 && map.size() == 667 && !map.contains(3) && map.contains(4));
        CHECK(map.erase(map.end()) == map.end());
        map.clear();
        CHECK(map.empty() && !map.contains(4));
        CHECK(static_cast<const Root&>(r).items.find(4) == r.items.end());
    }, std::size_t(1) << 17));
    CHECK(b.ok());
    CHECK(!b.edit([](Root& r) { r.plain.at(77) = 1; }));
    CHECK(b.error() == xo::XErrc::out_of_range);
    b.clear_error();

    // The hash is part of the wire content: these values never change (a
    // new function comes with a new signature tag).
    using Bytes = xo::XHashMap<std::int8_t, int>;
    using Wide = xo::XHashMap<std::uint64_t, int>;
    using Text = xo::XHashMap<xo::XString, int>;
    CHECK(Bytes::hash(-1) == 0x99423fc5cb3198ebull && Wide::hash(~std::uint64_t(0)) == 0x61c8864680b583ebull);
    CHECK((xo::XHashMap<Kind, int>::hash(static_cast<Kind>(-1)) == 0x99423fc5cb3198ebull));
    CHECK((xo::XHashMap<bool, int>::hash(true) == 0x9e3779b97f4a7c15ull && xo::XHashMap<char, int>::hash('\x01') == 0x9e3779b97f4a7c15ull));
    CHECK(Text::hash("") == 0x0000000000000000ull && Text::hash("a") == 0x95da58f99f363d7dull);
    CHECK(Text::hash(std::string_view("a\0", 2)) == 0x23af0b2f2685b908ull);
    CHECK(Text::hash("12345678") == 0xa70b49e53c262b68ull && Text::hash("123456789") == 0xdeaef2a648e237f0ull);
    // A key's own slot is the hash's top bits.
    CHECK(b.edit([](Root& r) {
        r.names.clear();
        for (int i = 0; i < 9; ++i) r.names[std::to_string(i)] = "x";
        CHECK(r.names.index_.size() == 16);
        for (std::uint32_t i = 0; i < 9; ++i) {
            auto slot = static_cast<std::uint32_t>(Text::hash(std::to_string(i)) >> 60);
            while (r.names.index_[slot] != 0 && r.names.index_[slot] != i + 1u) slot = (slot + 1u) & 15u;
            CHECK(r.names.index_[slot] == i + 1u);
        }
    }, std::size_t(1) << 14));
    CHECK(b.ok());

    // The hash function is part of the type: a record of the same layout is
    // another type.
    static_assert(sizeof(xo::XHashMap<std::uint64_t, std::uint64_t>) == 24);
    CHECK((xo::wire_schema_hash_v<xo::XHashMap<std::uint64_t, std::uint64_t>>() != xo::wire_schema_hash_v<hm::Lookalike>()));
}
} // namespace

// The strings and vectors that a removed record reaches only through its own
// containers: destroying it empties their heads, which lie in other blocks.
void nested() {
    g_part = "nested";
    using Depots = xo::XBuffer<hm::Depot>;
    const auto fill = [](hm::Crate& c, std::int32_t n) {
        for (std::int32_t i = 0; i < n; ++i) {
            for (Item* item : {&c.goods.emplace_back(), &c.listed[i]}) {
                item->id = i;
                item->name = std::string(static_cast<std::size_t>(20 + i), 'g');
                item->values.push_back(i);
            }
        }
    };
    const auto build = [&](hm::Depot& d) {
        d.crates.reserve(12);
        for (std::uint32_t i = 0; i < 12; ++i) fill(d.crates[i], 1 + static_cast<std::int32_t>(i));
        fill(d.spare.emplace_back(), 9);
    };
    auto from = Depots::create(4096);
    CHECK(from.edit(build, std::size_t(1) << 20));
    const hm::Crate* other = nullptr;
    from.read([&](const hm::Depot& d) { other = &d.spare[0]; });
    const auto undone = [&](const char* what, auto change) {
        auto b = Depots::create(4096, xo::maximum_capacity(std::size_t(1) << 24));
        CHECK(b.edit(build, std::size_t(1) << 20));
        const std::string before = b.save_verified();
        CHECK(!b.transact([&](xo::XRef<hm::Depot> d) {
            change(d);
            return false;
        }));
        const bool good = b.ok() && b.save_verified() == before;
        if (!good) std::fprintf(stderr, "  not undone: %s\n", what);
        CHECK(good);
    };
    undone("erase", [](auto d) { d.crates().erase(3); });
    undone("erase of the last entry", [](auto d) { d.crates().erase(11); });
    undone("erase of each", [](auto d) { for (std::uint32_t i = 0; i < 12; ++i) d.crates().erase(i); });
    undone("clear", [](auto d) { d.crates().clear(); });
    undone("insert_or_assign", [&](auto d) { d.crates().insert_or_assign(4, *other); });
    undone("a nested clear", [](auto d) { d.crates()[7].listed().clear(); });
    undone("a nested erase", [](auto d) { d.crates()[7].listed().erase(2); });
    undone("a vector's pop_back", [](auto d) { d.spare().pop_back(); });
}

int main(int argc, char** argv) {
    const int steps = argc > 1 ? std::atoi(argv[1]) : 12000;
    api();
    nested();
    aliases();
    whole();
    hostile(steps);
    full(steps);
    model(steps);
    scopes(steps);
    const auto maximum = xo::maximum_capacity(std::size_t(1) << 26);
    proxies(steps, "proxies, moving", Buffer::create(4096, maximum.with_growth(xo::XGrowPolicy::Explicit)), xo::XDeltaRecord::copy);
    proxies(steps, "proxies, in place", Buffer::create(4096, maximum), xo::XDeltaRecord::copy);
    proxies(steps, "proxies, touches", Buffer::create(4096, maximum), xo::XDeltaRecord::touches);
    if (g_failures == 0) std::printf("ok\n");
    return g_failures == 0 ? 0 : 1;
}
