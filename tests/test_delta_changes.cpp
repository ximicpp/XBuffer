// XDeltaChanges (xbuffer_delta_changes.hpp, docs/DELTA_SYNC.md section 8).
//
// Random streams over a model with every kind of field a delta can change:
// inline and heap strings, vectors in vectors (three deep), a set, maps with
// containers in keys and values, optionals and variants, fixed arrays of
// vectors. The sender compares with a copy, compares what was touched, or
// sends what was touched; with and without digest and whole_blocks; it
// relayouts, grows, swaps and moves containers, removes and adds again what
// was there, and resets its baseline. The receiver now and then skips a
// read() or loses a delta. After every read() each node of the held object
// (element, field, container, the value in an optional or a variant) is
// compared with a copy made at the last read(): what has another value, or
// was not there, must be reported by touches() and, for an element, by
// each(). `exact` streams change values in place only and compare with a
// copy: there nothing else may be reported.
//
// Damaged deltas (cut, extended, flipped, of another stream or version), each
// in a block of its own size so that ASan sees a read past it: read() returns
// false or something that stays inside the image, and a refused delta leaves
// the next one exact. No memory: false and everything(). No try/catch of its
// own: also built as test_delta_changes_noexc.
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "../xbuffer.hpp"
#include "../experimental/xbuffer_delta_changes.hpp"
#include "../experimental/xbuffer_hash_map.hpp"
#include "../xbuffer_receiver.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <new>
#include <random>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace xo = xbuffer;

// XDeltaChanges allocates with new (std::nothrow) T[n] only.
namespace no_memory {
int allow = -1;  // so many more of them succeed (-1: all)
int asked = 0;
} // namespace no_memory
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept {
    ++no_memory::asked;
    if (no_memory::allow == 0) return nullptr;
    if (no_memory::allow > 0) --no_memory::allow;
    return ::operator new[](n);
}

namespace dc {
struct Pos {
    std::int32_t x{};
    std::int32_t y{};
};
struct Item {
    std::uint32_t id{};
    std::uint32_t count{};
    xo::XString label;
    xo::XVector<std::uint32_t> marks;
};
struct Unit {
    std::uint32_t id{};
    std::int32_t hp{};
    xo::XString name;
    xo::XOptional<std::int64_t> target;
    xo::XVariant<std::int64_t, Pos, std::uint32_t> order;
    xo::XOptional<xo::XString> title;
    xo::XVector<Item> items;
};
struct World {
    std::uint64_t tick{};
    xo::XVector<Unit> units;
    xo::XVector<std::uint32_t> numbers;
    xo::XSet<std::uint32_t> ids;
    xo::XMap<xo::XString, Item> by_name;
    xo::XMap<std::uint32_t, xo::XVector<xo::XString>> notes;
    xo::XVector<xo::XVector<xo::XVector<std::uint32_t>>> deep;
    xo::XOptional<Item> chosen;
    xo::XVariant<std::int64_t, xo::XOptional<std::uint32_t>, Pos> mode;
    std::array<xo::XVector<std::uint32_t>, 3> lanes;
    xo::XString motto;
};
struct Group {
    std::uint32_t id{};
    xo::XVector<Pos> spots;
};
struct Zone {
    std::uint64_t tick{};
    xo::XVector<Group> groups;
    xo::XHashMap<std::uint32_t, Item> items;
};
} // namespace dc
XBUFFER_RECORD(dc::Pos, x, y)
XBUFFER_RECORD(dc::Item, id, count, label, marks)
XBUFFER_RECORD(dc::Unit, id, hp, name, target, order, title, items)
XBUFFER_RECORD(dc::World, tick, units, numbers, ids, by_name, notes, deep, chosen, mode, lanes, motto)
XBUFFER_RECORD(dc::Group, id, spots)
XBUFFER_RECORD(dc::Zone, tick, groups, items)
XBUFFER_REGISTER_SCHEMA_NAME(dc::World, "test.delta_changes.World")
XBUFFER_REGISTER_SCHEMA_NAME(dc::Zone, "test.delta_changes.Zone")

namespace {
using dc::Item;
using dc::Pos;
using dc::Unit;
using dc::World;
using Rng = std::mt19937_64;

// A big-endian host reports what shares an 8-byte word with a change too.
constexpr bool to_the_byte = !XBUFFER_DETAIL_BIG_ENDIAN;

void need(bool ok, const std::string& what) {
    if (ok) return;
    std::cerr << "test_delta_changes: FAILED: " << what << "\n";
    std::exit(1);
}

// ---- the copy to compare with -------------------------------------------

template <class T>
inline constexpr bool container_v = xo::detail::is_delta_container_v<T>;

// f(part, name) for each part of a value but a container's elements.
template <class T, class F>
void parts(const T& v, F&& f) {
    if constexpr (std::is_array_v<T>) {
        std::size_t i = 0;
        for (const auto& e : v) f(e, "." + std::to_string(i++));
    } else {
        [&]<std::size_t... Ms>(std::index_sequence<Ms...>) {
            (f(xo::schema::member_t<T, Ms>::get(v), "." + std::to_string(Ms)), ...);
        }(std::make_index_sequence<xo::schema::member_count_v<T>>{});
    }
}

template <class T>
void dump(const T& v, std::string& out) {
    if constexpr (std::is_same_v<T, xo::XString>) {
        out += std::to_string(v.size()) + ":";
        out.append(v.data(), v.size());
    } else if constexpr (container_v<T>) {
        out += "[" + std::to_string(v.size());
        for (const auto& e : v) dump(e, out);
        out += "]";
    } else if constexpr (xo::detail::is_xoptional_v<T>) {
        out += v.has_value() ? "+" : "-";
        if (v.has_value()) dump(*v, out);
    } else if constexpr (xo::detail::is_xvariant_v<T>) {
        out += "#" + std::to_string(int(v.index()));
        (void)v.visit([&](const auto& held) { dump(held, out); });
    } else if constexpr (std::is_class_v<T> || std::is_array_v<T>) {
        parts(v, [&](const auto& part, const std::string&) { dump(part, out); });
    } else {
        out += std::to_string(v) + ",";
    }
}
template <class T>
std::string dumped(const T& v) {
    std::string out;
    dump(v, out);
    return out;
}

// f(node, path) for a value and everything in it.
template <class T, class F>
void nodes(const T& v, const std::string& path, F& f) {
    f(v, path);
    if constexpr (std::is_same_v<T, xo::XString>) {
    } else if constexpr (container_v<T>) {
        std::size_t i = 0;
        for (const auto& e : v) nodes(e, path + "[" + std::to_string(i++) + "]", f);
    } else if constexpr (xo::detail::is_xoptional_v<T>) {
        if (v.has_value()) nodes(*v, path + "?", f);
    } else if constexpr (xo::detail::is_xvariant_v<T>) {
        (void)v.visit([&](const auto& held) { nodes(held, path + "#" + std::to_string(int(v.index())), f); });
    } else if constexpr (std::is_class_v<T> || std::is_array_v<T>) {
        parts(v, [&](const auto& part, const std::string& name) { nodes(part, path + name, f); });
    }
}

using Copy = std::unordered_map<std::string, std::string>;  // path -> value

template <class T>
Copy copy_of(const T& root) {
    Copy out;
    auto note = [&](const auto& v, const std::string& path) { out.emplace(path, dumped(v)); };
    nodes(root, "", note);
    return out;
}

struct Totals {
    std::size_t reads = 0, whole = 0, nodes = 0, changed = 0, reported = 0, exact = 0, skipped = 0, lost = 0;
    std::size_t refused = 0, taken = 0;
} totals;

// Everything that differs from `then` is reported; with `exact`, only that.
template <class T>
void compare(const xo::XDeltaChanges& changes, const T& root, const Copy& then, bool exact, const std::string& where) {
    auto look = [&](const auto& v, const std::string& path) {
        using V = std::remove_cvref_t<decltype(v)>;
        const auto differs = [&](const std::string& at, const auto& value) {
            const auto was = then.find(at);
            return was == then.end() || was->second != dumped(value);
        };
        const bool changed = differs(path, v), told = changes.touches(v);
        ++totals.nodes;
        totals.changed += changed;
        totals.reported += told;
        need(told || !changed, where + ": " + path + " changed and touches() says no");
        need(!exact || !to_the_byte || changed || !told, where + ": " + path + " did not change and touches() says yes");
        if constexpr (container_v<V>) {
            std::vector<bool> named(v.size());
            std::size_t last = 0;
            changes.each(v, [&](std::size_t i) {
                need(i < v.size() && (last == 0 || i + 1 > last), where + ": " + path + " each() out of order");
                last = i + 1;
                named[i] = true;
            });
            std::size_t i = 0;
            for (const auto& e : v) {
                const std::string at = path + "[" + std::to_string(i) + "]";
                need(named[i] == changes.touches(e), where + ": " + at + " each() and touches() differ");
                ++i;
            }
        }
    };
    nodes(root, "", look);
}

// ---- the sender's changes -----------------------------------------------

std::string text(std::uint64_t seed) {
    static const char* const words[] = {"", "a", "short", "ten chars!", "eleven char", "a string on the heap",
                                        "another string on the heap", "a long string that takes a larger block of its own"};
    return words[seed % 8];
}
void fill(Item& item, std::uint64_t seed) {
    item.id = std::uint32_t(seed);
    item.count = std::uint32_t(seed % 3);
    item.label = text(seed);
    item.marks.clear();
    for (std::uint64_t i = 0; i < seed % 4; ++i) item.marks.push_back(std::uint32_t(seed + i));
}
void fill(Unit& u, std::uint64_t seed) {
    u.id = std::uint32_t(seed);
    u.hp = std::int32_t(seed % 5);
    u.name = text(seed / 2);
    if (seed % 2) u.target.emplace(std::int64_t(seed % 3));
    if (seed % 3) u.order = std::int64_t(seed % 2);
    if (seed % 4 == 1) u.title.emplace(text(seed));
    for (std::uint64_t i = 0; i < seed % 3; ++i) fill(u.items.emplace_back(), seed + i);
}

// The value of a variant: small numbers, so that a change of the type often
// leaves the bytes.
template <class V>
void set_variant(V& v, Rng& r) {
    switch (r() % 3) {
    case 0: v = std::int64_t(r() % 3); break;
    case 1: v = Pos{std::int32_t(r() % 3), 0}; break;
    default: v = std::uint32_t(r() % 3); break;
    }
}
void set_mode(World& w, Rng& r) {
    switch (r() % 4) {
    case 0: w.mode = std::int64_t(r() % 3); break;
    case 1: w.mode = Pos{std::int32_t(r() % 3), 0}; break;
    case 2: w.mode = xo::XOptional<std::uint32_t>{}; break;
    default: w.mode = xo::XOptional<std::uint32_t>::of(std::uint32_t(r() % 2)); break;
    }
}

// Changes of values where they are, at the root also of sizes (within the
// capacity): a sender that compares with a copy sends just these. A string
// that changes twice may end with its old characters in another block, which
// is a change to a receiver: `strings` false leaves strings alone.
void change_in_place(xo::XBuffer<World>& b, World& w, Rng& r, bool strings) {
    Unit* const u = w.units.empty() ? nullptr : &w.units[r() % w.units.size()];
    switch (r() % (strings ? 15 : 10)) {
    case 0: b.touch_set(w.tick, w.tick + 1); break;
    case 1: if (u) b.touch_set(u->hp, std::int32_t(r() % 5)); break;
    case 2: set_mode(w, r); b.touch(w.mode); break;
    case 3:
        if (!u) break;
        if (r() % 2) u->target.reset();
        else u->target.emplace(std::int64_t(r() % 2));
        b.touch(u->target);
        break;
    case 4: if (u) { set_variant(u->order, r); b.touch(u->order); } break;
    case 5:
        for (auto& a : w.deep)
            for (auto& c : a)
                for (auto& n : c)
                    if (r() % 8 == 0) b.touch_set(n, std::uint32_t(r() % 9));
        break;
    case 6:
        if (!u || u->items.empty()) break;
        b.touch_set(u->items[r() % u->items.size()].count, std::uint32_t(r() % 5));
        break;
    case 7:
        if (w.numbers.empty()) break;
        b.touch_set(w.numbers[r() % w.numbers.size()], std::uint32_t(r() % 1000));
        break;
    case 8:  // removed and added again: often the same number
        for (std::uint64_t i = 0, n = r() % 3; i < n && !w.numbers.empty(); ++i) w.numbers.pop_back();
        for (std::uint64_t i = 0, n = r() % 3; i < n && w.numbers.size() < 40; ++i)
            w.numbers.push_back(std::uint32_t(w.numbers.size()));
        b.touch(w.numbers);
        break;
    case 9:
        if (r() % 2 && w.ids.size() < 40) (void)w.ids.insert(std::uint32_t(r() % 60));
        else (void)w.ids.erase(std::uint32_t(r() % 60));
        b.touch(w.ids);
        break;
    case 10: if (u) { u->name = text(r()); b.touch(u->name); } break;
    case 11:
        if (!u) break;
        if (r() % 3 == 0) u->title.reset();
        else u->title.emplace(text(r()));
        b.touch(u->title);
        break;
    case 12:
        for (auto& [key, item] : w.by_name)
            if (r() % 4 == 0) { item.label = text(r()); b.touch(item); }
        break;
    case 13: w.motto = text(r()); b.touch(w.motto); break;
    default:
        if (w.chosen) { w.chosen->id = std::uint32_t(r() % 9); w.chosen->label = text(r()); }
        b.touch(w.chosen);
        break;
    }
}

// Changes that move blocks, reuse them, and change sizes anywhere.
void change_shape(xo::XBuffer<World>& b, World& w, Rng& r) {
    const auto n = w.units.size();
    switch (r() % 18) {
    case 0: if (n < 7) { fill(w.units.emplace_back(), r() % 6); b.touch(w.units); } break;
    case 1: if (n) { w.units.pop_back(); b.touch(w.units); } break;
    case 2:  // the last one again, its containers often in the blocks they had
        if (!n) break;
        {
            const std::uint64_t seed = w.units.back().id;
            w.units.pop_back();
            fill(w.units.emplace_back(), seed);
        }
        b.touch(w.units);
        break;
    case 3: if (n) { w.units.erase(w.units.begin() + std::ptrdiff_t(r() % n)); b.touch(w.units); } break;
    case 4: if (n > 1) { swap(w.units[0].items, w.units[n - 1].items); b.touch(w.units); } break;
    case 5: if (n > 1) { w.units[0].items = std::move(w.units[n - 1].items); b.touch(w.units); } break;
    case 6:
        if (!n) break;
        {
            auto& items = w.units[r() % n].items;
            if (r() % 2 && items.size() < 5) fill(items.emplace_back(), r() % 6);
            else if (!items.empty()) items.pop_back();
            b.touch(items);
        }
        break;
    case 7:  // cleared, and filled as before
        if (!n) break;
        {
            auto& items = w.units[r() % n].items;
            std::vector<std::uint64_t> seeds;
            for (const Item& item : items) seeds.push_back(item.id);
            items.clear();
            for (const std::uint64_t seed : seeds) fill(items.emplace_back(), seed);
            b.touch(items);
        }
        break;
    case 8:
        if (r() % 2 && w.by_name.size() < 6) fill(w.by_name[text(r())], r() % 6);
        else (void)w.by_name.erase(text(r()));
        b.touch(w.by_name);
        break;
    case 9:
        if (r() % 2 && w.notes.size() < 6) w.notes[std::uint32_t(r() % 9)].push_back(text(r()));
        else (void)w.notes.erase(std::uint32_t(r() % 9));
        b.touch(w.notes);
        break;
    case 10:
        if (r() % 2 && w.deep.size() < 4) w.deep.emplace_back();
        else if (!w.deep.empty()) w.deep.pop_back();
        b.touch(w.deep);
        break;
    case 11:
        if (w.deep.empty()) break;
        {
            auto& a = w.deep[r() % w.deep.size()];
            if (r() % 3 && a.size() < 4) a.emplace_back().push_back(std::uint32_t(r() % 3));
            else if (!a.empty()) a.pop_back();
            b.touch(a);
        }
        break;
    case 12:
        for (auto& a : w.deep)
            if (!a.empty()) {
                auto& c = a[r() % a.size()];
                if (r() % 2 && c.size() < 9) c.push_back(std::uint32_t(r() % 3));
                else if (!c.empty()) c.pop_back();
                b.touch(c);
            }
        break;
    case 13: if (w.deep.size() > 1) { swap(w.deep[0], w.deep[w.deep.size() - 1]); b.touch(w.deep); } break;
    case 14:
        swap(w.lanes[0], w.lanes[1 + r() % 2]);
        b.touch(w.lanes);
        break;
    case 15:
        {
            auto& lane = w.lanes[r() % 3];
            if (r() % 3 && lane.size() < 12) lane.push_back(std::uint32_t(lane.size()));
            else lane.clear();
            b.touch(lane);
        }
        break;
    case 16:
        if (r() % 2) w.chosen.reset();
        else fill(w.chosen.emplace(), r() % 4);
        b.touch(w.chosen);
        break;
    default:  // the block goes back, and a new one comes
        w.lanes[2] = std::move(w.numbers);
        if (r() % 2) w.numbers.reserve(64);
        b.touch(w.numbers);
        b.touch(w.lanes);
        break;
    }
}

// The same through proxies, which touch what they write.
void change_by_proxy(xo::XBuffer<World>& b, Rng& r) {
    auto w = b.root();
    const auto n = w.units().size();
    switch (r() % 9) {
    case 0: if (n < 7) { auto u = w.units().emplace_back(); u.id() = std::uint32_t(r() % 3); u.name() = text(r()); } break;
    case 1: if (n) w.units().pop_back(); break;
    case 2: if (n) w.units()[r() % n].hp() = std::int32_t(r() % 5); break;
    case 3: if (n) w.units()[r() % n].name() = text(r()); break;
    case 4: if (n) w.units()[r() % n].items().emplace_back().label() = text(r()); break;
    case 5: if (n) w.units().erase(r() % n); break;
    case 6: w.notes()[std::uint32_t(r() % 9)].push_back(text(r())); break;
    case 7: w.lanes()[r() % 3].push_back(std::uint32_t(r() % 3)); break;
    default: w.motto() = text(r()); break;
    }
}

// ---- damaged deltas -------------------------------------------------------

// read() of bytes in a block of just their size.
template <class T>
bool read_of(xo::XDeltaChanges& changes, xo::XBuffer<T>& held, const std::string& bytes,
             const xo::XDeltaCursor& cursor) {
    const std::unique_ptr<std::byte[]> own(new std::byte[bytes.size() + (bytes.empty() ? 1u : 0u)]);
    if (!bytes.empty()) std::memcpy(own.get(), bytes.data(), bytes.size());
    const bool ok = changes.read(held, xo::XByteView(own.get(), bytes.size()), cursor);
    if (ok) {
        ++totals.taken;
        const T& root = held.plain_root();
        auto look = [&](const auto& v, const std::string&) {
            (void)changes.touches(v);
            if constexpr (container_v<std::remove_cvref_t<decltype(v)>>)
                changes.each(v, [&](std::size_t i) { need(i < v.size(), "damaged: an index out of bounds"); });
        };
        nodes(root, "", look);
    } else {
        ++totals.refused;
        need(changes.everything(), "damaged: refused, and everything() is false");
    }
    return ok;
}

std::string damaged(const std::string& delta, Rng& r) {
    std::string out = delta;
    switch (r() % 5) {
    case 0: out.resize(r() % out.size()); break;
    case 1: out.append(1 + r() % 9, char(r())); break;
    case 2: out[r() % out.size()] ^= char(1u << (r() % 8)); break;
    case 3: out[r() % (std::min)(out.size(), std::size_t(40))] = char(r()); break;
    default:
        for (int k = 0; k < 4; ++k) out[r() % out.size()] = char(r() % 3 ? r() : 0xFF);
        break;
    }
    return out;
}

// ---- streams --------------------------------------------------------------

enum class Send { copy, touched_only, touches };

void stream(std::uint64_t seed, Send how, bool digest, bool whole_blocks, bool exact) {
    const std::string name = "seed " + std::to_string(seed) + " send " + std::to_string(int(how)) +
                             (digest ? " digest" : "") + (whole_blocks ? " whole_blocks" : "") + (exact ? " exact" : "");
    Rng r(seed);
    auto b = xo::XBuffer<World>::create(1024);
    need(b.edit([&](World& w) {
        w.numbers.reserve(64);
        w.ids.reserve(64);
        for (int i = 0; i < 4; ++i) {
            fill(w.units.emplace_back(), std::uint64_t(i + 1));
            fill(w.by_name[text(std::uint64_t(i))], std::uint64_t(i));
            w.numbers.push_back(std::uint32_t(i));
        }
        w.notes[3].push_back("a note");
        w.deep.emplace_back().emplace_back().push_back(1);
        w.deep.emplace_back().emplace_back().push_back(2);
        for (auto& lane : w.lanes) lane.push_back(7);
        if (seed % 2) fill(w.chosen.emplace(), seed % 4);
    }), name + ": setup");
    xo::XDeltaBaseline base(how == Send::touches ? xo::XDeltaRecord::touches : xo::XDeltaRecord::copy);
    xo::XDeltaOptions options;
    options.digest = digest;
    options.touched_only = how == Send::touched_only;
    options.whole_blocks = whole_blocks;
    xo::XReceiver<xo::XLink::from_server> rx(xo::maximum_capacity(1 << 20));
    auto held = xo::XBuffer<World>::create(1024, xo::maximum_capacity(1 << 20));
    xo::XDeltaCursor cursor;
    xo::XDeltaChanges changes, other;  // `other` also reads damaged deltas
    Copy then;
    bool follows = false, other_follows = false;  // the last delta was read
    std::string delta, before;
    for (int tick = 0; tick < 160; ++tick) {
        const std::string where = name + " tick " + std::to_string(tick);
        if (!exact && r() % 40 == 0) need(b.relayout() || b.ok(), where + ": relayout");
        if (!exact && r() % 50 == 0) base.reset();
        if (!exact && r() % 3 == 0) change_by_proxy(b, r);
        need(b.edit([&](World& w) {
            for (std::uint64_t i = 0, n = r() % 4; i < n; ++i) {
                if (!exact && r() % 2) change_shape(b, w, r);
                else change_in_place(b, w, r, !exact || i == 0);
            }
        }), where + ": " + b.error_message());
        const xo::XDeltaStats stats = b.save_delta_into(delta, base, options);
        need(b.ok(), where + ": " + b.error_message());
        if (stats.empty) {
            need(delta.empty(), where + ": an empty delta with bytes");
            continue;
        }
        if (cursor.version() != 0 && !stats.key && r() % 30 == 0) {  // lost on the way: the next is refused, then a key
            ++totals.lost;
            base.reset();
            continue;
        }
        need(rx.apply_delta(held, delta, cursor).has_value(), where + ": apply");
        const World& now = held.plain_root();
        bool other_known = other_follows && !stats.key;
        if (r() % 4 == 0) {
            for (int k = 0; k < 6; ++k)
                if (read_of(other, held, damaged(delta, r), cursor)) other_known = false;
            if (!before.empty()) need(!read_of(other, held, before, cursor), where + ": took the delta before");
        }
        before = delta;
        // The sender's bytes also compare as a copy at the last read of `other`.
        need(read_of(other, held, delta, cursor), where + ": refused");
        need(other.everything() == !other_known, where + ": everything() after damaged deltas");
        if (other_known && follows) compare(other, now, then, exact, where + " (after damaged)");
        other_follows = true;
        if (r() % 12 == 0) {  // not read: the next one cannot say what changed since
            ++totals.skipped;
            follows = false;
            continue;
        }
        need(changes.read(held, delta, cursor), where + ": refused");
        need(changes.everything() == (stats.key || !follows), where + ": everything()");
        ++totals.reads;
        totals.exact += exact && to_the_byte && !changes.everything();
        totals.whole += changes.everything();
        compare(changes, now, then, exact && !changes.everything(), where);
        then = copy_of(now);
        follows = true;
        need(!changes.read(held, "", cursor) && changes.everything(), where + ": an empty delta");
    }
}

// ---- fixed cases ----------------------------------------------------------

// A sender of one receiver, and that receiver's side.
template <class T>
struct Link {
    xo::XBuffer<T> sent = xo::XBuffer<T>::create(1024), held = xo::XBuffer<T>::create(1024, xo::maximum_capacity(1 << 20));
    xo::XDeltaBaseline base;
    xo::XDeltaCursor cursor;
    xo::XReceiver<xo::XLink::from_server> rx{xo::maximum_capacity(1 << 20)};
    std::string delta;

    template <class F>
    const T& pass(F&& change) {
        need(sent.edit(change), "link: edit");
        sent.save_delta_into(delta, base);
        need(!delta.empty() && rx.apply_delta(held, delta, cursor).has_value(), "link: apply");
        return held.plain_root();
    }
};

void groups_and_hash_map() {
    Link<dc::Zone> link;
    xo::XDeltaChanges changes;
    (void)link.pass([](dc::Zone& z) {
        for (int i = 0; i < 3; ++i) {
            auto& group = z.groups.emplace_back();
            for (int k = 0; k < 3; ++k) group.spots.push_back(Pos{i, k});
        }
        for (std::uint32_t k = 0; k < 100; ++k) z.items[k].count = k;
        z.items.at(7).label = "a string on the heap";
    });
    need(changes.everything() && changes.read(link.held, link.delta, link.cursor) && changes.everything(), "zone: key");
    using At = std::vector<std::size_t>;
    const auto in = [&](const auto& container) {
        At out;
        changes.each(container, [&](std::size_t i) { out.push_back(i); });
        return out;
    };
    const dc::Zone* z = &link.pass([](dc::Zone& to) { to.groups[1].spots[2].x = 5; });
    need(changes.read(link.held, link.delta, link.cursor) && !changes.everything(), "zone: read");
    need(in(z->groups) == At{1} && in(z->groups[1].spots) == At{2} && in(z->groups[0].spots).empty() &&
             changes.touches(z->groups) && !changes.touches(z->groups[1].id) && !changes.touches(z->items) &&
             !changes.touches(z->tick),
         "zone: a spot");
    z = &link.pass([](dc::Zone& to) { swap(to.groups[0].spots, to.groups[2].spots); });
    need(changes.read(link.held, link.delta, link.cursor), "zone: read a swap");
    need(in(z->groups) == At{0, 2} && in(z->groups[0].spots) == At{0, 1, 2} && !changes.touches(z->groups[1]),
         "zone: swapped spots");
    z = &link.pass([](dc::Zone& to) { to.items.at(7).label.assign("another heap string."); });
    need(changes.read(link.held, link.delta, link.cursor), "zone: read an entry");
    for (std::uint32_t k = 0; k < 100; ++k)
        need(changes.touches(z->items.at(k)) == (k == 7), "zone: entry " + std::to_string(k));
    need(changes.touches(z->items) && !changes.touches(z->groups), "zone: the map");
}

void other_deltas() {
    Link<World> link, foreign;
    xo::XDeltaChanges changes;
    const auto tick = [](World& w) { ++w.tick; };
    const auto two = [](World& w) { w.numbers.push_back(1); w.numbers.push_back(2); };
    (void)foreign.pass(two);
    (void)link.pass(two);
    (void)foreign.pass(tick);
    need(changes.read(link.held, link.delta, link.cursor), "other: key");
    const World* w = &link.pass([](World& to) { to.numbers[1] = 3; });
    const std::string older = link.delta;
    need(!changes.read(link.held, foreign.delta, link.cursor) && changes.everything() && changes.touches(w->tick),
         "other: a delta of another stream");
    need(!changes.read(foreign.held, older, foreign.cursor), "other: a delta of another stream, its buffer");
    need(changes.read(link.held, older, link.cursor) && !changes.everything() && changes.touches(w->numbers[1]) &&
             !(to_the_byte && changes.touches(w->numbers[0])) && !changes.touches(w->tick),
         "other: exact after refused ones");
    w = &link.pass(tick);
    need(!changes.read(link.held, older, link.cursor) && changes.everything(), "other: the delta before");
    need(changes.read(link.held, link.delta, link.cursor) && changes.touches(w->tick) && !changes.touches(w->numbers),
         "other: exact again");
    // Read twice: what the second would say of the time since the first is nothing it can know.
    need(changes.read(link.held, link.delta, link.cursor) && changes.everything(), "other: the same again");
    // Not read, so what it changed is reported with the next one.
    (void)link.pass([](World& to) { to.numbers[0] = 8; });
    (void)link.pass(tick);
    need(changes.read(link.held, link.delta, link.cursor) && changes.everything(), "other: one skipped");
    // An object without content, and an XDeltaChanges that moved.
    const auto empty = xo::XBuffer<World>::create(1024);
    need(!changes.read(empty, link.delta, xo::XDeltaCursor{}) && changes.everything(), "other: no state held");
    w = &link.pass(tick);
    xo::XDeltaChanges moved = std::move(changes);
    need(moved.read(link.held, link.delta, link.cursor) && !moved.everything() && moved.touches(w->tick) &&
             !moved.touches(w->numbers),
         "other: moved");
}

void without_memory() {
    const auto tick = [](World& w) { ++w.tick; };
    for (int allow = 0; allow < 4; ++allow) {
        const std::string where = "no memory after " + std::to_string(allow);
        Link<World> link;
        xo::XDeltaChanges changes;
        (void)link.pass([](World& w) { w.numbers.push_back(1); });
        (void)link.pass(tick);
        const auto read = [&](int room) {
            no_memory::allow = room;
            no_memory::asked = 0;
            const bool ok = changes.read(link.held, link.delta, link.cursor);
            no_memory::allow = -1;
            return ok;
        };
        need(read(allow) == (allow == 3) && no_memory::asked == (std::min)(allow + 1, 3) && changes.everything(), where);
        const World* w = &link.pass(tick);
        need(read(-1) && changes.everything() == (allow != 3), where + ": the next");
        w = &link.pass(tick);
        need(read(0) && no_memory::asked == 0 && !changes.everything() && changes.touches(w->tick) &&
                 !changes.touches(w->numbers),
             where + ": needs none any more");
        // More room is needed for a larger object.
        w = &link.pass([](World& to) { to.numbers.resize(5000); });
        need(!read(allow % 2) && changes.everything() && changes.touches(w->tick), where + ": to grow");
        (void)link.pass(tick);
        need(read(-1) && changes.everything(), where + ": grown");
        w = &link.pass(tick);
        need(read(0) && !changes.everything() && changes.touches(w->tick) && !changes.touches(w->numbers),
             where + ": exact again");
    }
}

template <class C>
concept takes_copies = requires(const C& changes) { changes.touches(std::uint32_t(1)); };
static_assert(!takes_copies<xo::XDeltaChanges>);
static_assert(std::is_nothrow_move_constructible_v<xo::XDeltaChanges> && std::is_nothrow_move_assignable_v<xo::XDeltaChanges>);
} // namespace

int main() {
    groups_and_hash_map();
    other_deltas();
    without_memory();
    for (std::uint64_t seed = 1; seed <= 24; ++seed) {
        const Send how = seed % 3 == 0 ? Send::copy : seed % 3 == 1 ? Send::touched_only : Send::touches;
        stream(seed, how, seed % 4 == 0, seed % 5 == 0, false);
    }
    for (std::uint64_t seed = 1; seed <= 8; ++seed)
        stream(100 + seed, seed % 2 ? Send::copy : Send::touched_only, seed % 4 == 0, false, true);
    std::cout << "test_delta_changes: " << totals.reads << " reads (" << totals.whole << " everything, " << totals.exact
              << " exact, " << totals.skipped << " skipped, " << totals.lost << " lost), " << totals.nodes << " nodes, "
              << totals.changed << " changed, " << totals.reported << " reported; damaged: " << totals.refused
              << " refused, " << totals.taken << " taken\n";
}
