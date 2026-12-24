// The C++ side of the C# tests (../Differential.cs): XBuffer<Kitchen> behind a
// small C interface. peer_op makes one edit through the proxies; Ops.cs makes
// the same one through the C# views, with the same numbers.
#define XBUFFER_SCRUB_PADDING 1     // C# never leaves anything in padding
#define XBUFFER_FORCE_FULL_CHECK 0
#include "../messages.hpp"
#include "../../../experimental/xbuffer_delta_changes.hpp"
#include "../../../xbuffer_receiver.hpp"

#include <bit>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>

#ifdef _WIN32
#  define PEER_API extern "C" __declspec(dllexport)
#  define PEER_CALL __stdcall  // see XC_CALL
#else
#  define PEER_API extern "C" __attribute__((visibility("default")))
#  define PEER_CALL
#endif

using namespace xbuffer;
using namespace kitchen;

struct Peer {
    XBuffer<Kitchen> buffer;
    XReceiver<XLink::from_server> receiver;
    XDeltaBaseline baseline;
    XDeltaCursor cursor;
    XDeltaChanges changes;
    std::string wire, delta, told;
    explicit Peer(std::uint32_t maximum)
        : buffer(XBuffer<Kitchen>::create(4096, maximum_capacity(maximum))), receiver(maximum_capacity(maximum)) {}
};

namespace {
    // Every field that the types name, in order: the C# side computes the same.
    struct Digest {
        std::uint64_t h = 0xcbf29ce484222325ull;
        void u(std::uint64_t v) {
            for (int i = 0; i < 8; ++i) h = (h ^ (v >> (8 * i) & 0xFF)) * 0x100000001b3ull;
        }
        template <class T>
        void add(const T& v) {
            if constexpr (std::is_same_v<T, bool>) u(v);
            else if constexpr (std::is_same_v<T, float>) u(std::bit_cast<std::uint32_t>(v));
            else if constexpr (std::is_same_v<T, double>) u(std::bit_cast<std::uint64_t>(v));
            else if constexpr (std::is_same_v<T, char> || std::is_same_v<T, std::byte>) u(std::uint8_t(v));
            else if constexpr (std::is_enum_v<T>) add(static_cast<std::underlying_type_t<T>>(v));
            else if constexpr (std::is_integral_v<T>) u(std::uint64_t(std::int64_t(v)));
            else if constexpr (std::is_same_v<T, XString>) {
                u(v.size());
                for (const char c : v.view()) h = (h ^ std::uint8_t(c)) * 0x100000001b3ull;
            } else if constexpr (std::is_array_v<T> || detail::schema_names::is_std_array<T>::value) {
                for (const auto& e : v) add(e);
            } else if constexpr (detail::is_xoptional_v<T>) {
                u(v.has_value());
                if (v.has_value()) add(*v);
            } else if constexpr (detail::is_xvariant_v<T>) {
                u(v.index());
                v.visit([this](const auto& held) { if constexpr (requires { add(held); }) add(held); });
            } else if constexpr (detail::is_fixed_flat_map_v<T>) {
                u(v.size());
                for (const auto& [key, value] : v) add(key), add(value);
            } else if constexpr (detail::is_fixed_flat_set_v<T> || detail::is_fixed_vector_v<T>) {
                u(v.size());
                for (const auto& e : v) add(e);
            } else {
                [&]<std::size_t... I>(std::index_sequence<I...>) {
                    (member(*reinterpret_cast<const typename schema::member_t<T, I>::type*>(
                         reinterpret_cast<const char*>(&v) + schema::member_t<T, I>::offset)), ...);
                }(std::make_index_sequence<schema::member_count_v<T>>{});
            }
        }
        template <class M> void member(const M& m) { add(m); }
        template <std::size_t N> void member(const XSpare<N>&) {}
    };

    // What XDeltaChanges says: a digit for each value, the changed positions of
    // each container. Changes.cs writes the same text.
    struct Told {
        const XDeltaChanges& changes;
        std::string& out;
        template <class T>
        void value(const T& v) { out += changes.touches(v) ? '1' : '0'; }
        template <class C>
        void list(const C& c) {
            out += changes.touches(c) ? '[' : '(';
            const auto add = [&](std::size_t i) { out += std::to_string(i) + ' '; };
            if constexpr (detail::is_delta_container_v<C>) {
                changes.each(c, add);
            } else {
                for (std::size_t i = 0; i < std::size(c); ++i)
                    if (changes.touches(c[i])) add(i);
            }
        }
        void hero(const Hero& h) { value(h), value(h.name), list(h.bag), list(h.marks); }
        void kitchen(const Kitchen& k) {
            value(k), hero(k.hero), value(k.title), list(k.quad), list(k.path), list(k.tags), list(k.switches);
            value(k.maybe_name), value(k.maybe_hero);
            if (k.maybe_name) value(*k.maybe_name);
            if (k.maybe_hero) hero(*k.maybe_hero);
            list(k.scores), list(k.doubles), list(k.letters), list(k.bits), list(k.modes), list(k.items), list(k.maybes);
            list(k.events), list(k.triples), list(k.lines), list(k.grid), list(k.heroes);
            for (const auto& line : k.lines) value(line);
            for (const auto& row : k.grid) list(row);
            for (const auto& h : k.heroes) hero(h);
            list(k.ids), list(k.mode_set), list(k.small), list(k.ports), list(k.ledger), list(k.guids), list(k.points);
            list(k.words), list(k.quests), list(k.weights), list(k.by_price), list(k.by_level), list(k.by_id), list(k.groups);
            list(k.stats), list(k.totals), list(k.by_name), list(k.aliases);
            for (const auto& [key, h] : k.by_id) hero(h);
            for (const auto& [key, group] : k.groups) list(group);
            for (const auto& [key, h] : k.by_name) hero(h);
            for (const auto& [key, alias] : k.aliases) value(alias);
        }
    };

    Mode mode_of(int v) { return v % 3 == 0 ? Mode::run : v % 3 == 1 ? Mode::attack : Mode::dead; }
    Level level_of(int v) { return v % 3 == 0 ? Level::low : v % 3 == 1 ? Level::zero : Level::high; }
    Pos pos_of(int v) { return {float(v) * 0.5f, float(-v)}; }
    // `event`: a variant, or the proxy of one.
    template <class E>
    void set_event(E&& event, int v) {
        switch (v % 5) {
            case 0: event.reset(); break;
            case 1: event.template emplace<Damage>(v, -v); break;
            case 2: event.template emplace<Heal>(v); break;
            case 3: event.template emplace<Mode>(mode_of(v)); break;
            default: event.template emplace<std::int64_t>(std::int64_t(v) * -1000003); break;
        }
    }
    Event event_of(int v) {
        Event event{};
        set_event(event, v);
        return event;
    }
    Item item_of(int v) {
        Item item;
        std::memset(static_cast<void*>(&item), 0, sizeof item);     // its padding too
        item.id = std::uint32_t(v);
        item.count = std::uint16_t(v * 7);
        item.locked = v % 2 != 0;
        item.star = std::byte(v % 200);
        item.rolls = {v, v + 1, -v};
        item.path[1] = pos_of(v);
        item.table[1][2] = std::int16_t(v);
        if (v % 3 == 0) item.price = v;
        if (v % 4 == 0) item.last = mode_of(v);
        item.mark.kind = std::uint16_t(v);
        item.mark.is = std::uint8_t(v % 99);
        item.event = event_of(v);
        item.seen[1] = v % 5 == 0;
        return item;
    }

    // The value with its padding, which an assignment may leave as it was.
    template <class R, class T>
    void put(R place, const T& value) {
        if (T* const to = place.get_ptr()) std::memcpy(static_cast<void*>(to), &value, sizeof value);
    }

    // One more element, empty: C# does the same at the end by Add and by Insert.
    template <class List>
    void make(List list, std::uint32_t where) {
        if (where == list.size()) list.emplace_back();
        else list.insert(where, typename List::value_type::value_type{});
    }

    // `i` and `j` choose places, `v` is a value, `t` a text. False: an
    // operation found no room, and the rest of the edit was left out.
    bool edit(XBuffer<Kitchen>& buffer, int op, int i, int j, int v, std::string_view t) {
        auto k = buffer.root();
        const auto ok = [&] { return buffer.error() == XErrc::ok; };
        const auto fill = [&](auto hero) {
            if (!ok()) return;
            hero.id() = std::uint32_t(v);
            hero.alive() = v % 2 != 0;
            hero.power() = v * 0.25;
            hero.marks()[std::size_t(v & 3)] = std::uint16_t(v);
            hero.name() = t;
            if (ok()) put(hero.bag().emplace_back(), item_of(v));
        };
        const auto at = [&](const auto& list) { return std::uint32_t(i) % std::uint32_t(list.size()); };
        const auto some = [](const auto& list) { return list.size() != 0; };
        switch (op) {
            case 0:
                k.i8() = std::int8_t(v), k.u8() = std::uint8_t(v), k.i16() = std::int16_t(v), k.u16() = std::uint16_t(v);
                k.i32() = v, k.u32() = std::uint32_t(v) * 3u, k.i64() = std::int64_t(v) * -5, k.u64() = std::uint64_t(v) << 40;
                k.f32() = float(v) * 0.5f, k.f64() = v * 0.125;
                break;
            case 1:
                k.flag() = v % 2 != 0, k.letter() = char('a' + v % 26), k.raw() = std::byte(v % 256);
                k.mode() = mode_of(v), k.level() = level_of(v), k.region() = v % 2 ? Region::west : Region::east;
                k.old() = v % 2 ? old_a : old_b, k.pos() = pos_of(v);
                break;
            case 2: put(k.item(), item_of(v)); break;
            case 3: put(k.mark(), item_of(v).mark), set_event(k.event(), v); break;
            case 4: k.title() = t; break;
            case 5: k.tags()[std::size_t(i % 2)] = t; break;
            case 6: k.quad()[std::size_t(i % 4)] = v, k.path()[std::size_t(j % 2)] = pos_of(v), k.switches()[std::size_t(j % 3)] = v % 2 != 0; break;
            case 7:
                if (v % 2) k.maybe() = v; else k.maybe().reset();
                if (v % 3) k.maybe_pos() = pos_of(v); else k.maybe_pos().reset();
                break;
            case 8:
                k.maybe_name().emplace();
                k.maybe_name().value() = t;
                break;
            case 9: k.maybe_name().reset(); break;
            case 10:
                k.maybe_hero().emplace();
                fill(k.maybe_hero().value());
                break;
            case 11: k.maybe_hero().reset(); break;
            case 12: if (v % 4) k.shape().emplace<Pos>(pos_of(v)); else k.shape().reset(); break;
            case 13: fill(k.hero()); break;
            case 14: k.scores().push_back(v); break;
            case 15: {
                const std::uint32_t where = std::uint32_t(i) % (k.scores().size() + 1);
                make(k.scores(), where);
                if (ok()) k.scores()[where] = v;
                break;
            }
            case 16: if (some(k.scores())) k.scores().erase(at(k.scores())); break;
            case 17: {
                std::vector<std::int32_t> values(std::size_t(j) * 8u);
                for (std::size_t n = 0; n < values.size(); ++n) values[n] = v + int(n);
                k.scores().assign(std::span<const std::int32_t>(values));
                break;
            }
            case 18: if (some(k.scores())) k.scores()[at(k.scores())] = v; break;
            case 19: k.scores().reserve(k.scores().size() + std::uint32_t(j)); break;
            case 20: k.doubles().push_back(v * 0.75); break;
            case 21: k.letters().push_back(char('a' + v % 26)); break;
            case 22: k.bits().push_back(v % 2 != 0); break;
            case 23: k.modes().push_back(mode_of(v)); break;
            case 24: put(k.items().emplace_back(), item_of(v)); break;
            case 25: {
                const std::uint32_t where = std::uint32_t(i) % (k.items().size() + 1);
                make(k.items(), where);
                if (ok()) put(k.items()[where], item_of(v));
                break;
            }
            case 26: if (some(k.items())) k.items().erase(at(k.items())); break;
            case 27: if (some(k.items())) put(k.items()[at(k.items())], item_of(v)); break;
            case 28: {
                XOptional<std::int32_t> maybe;
                if (v % 2) maybe = v;
                k.maybes().push_back(maybe);
                break;
            }
            case 29: k.events().push_back(event_of(v)); break;
            case 30: k.triples().emplace_back() = std::array<std::int32_t, 3>{v, j, -v}; break;
            case 31: if (some(k.events())) k.events().erase(at(k.events())); break;
            case 32: case 33:
                k.lines().emplace_back();
                if (ok()) k.lines()[k.lines().size() - 1] = t;
                break;
            case 34: {
                const std::uint32_t where = std::uint32_t(i) % (k.lines().size() + 1);
                make(k.lines(), where);
                if (ok()) k.lines()[where] = t;
                break;
            }
            case 35: if (some(k.lines())) k.lines().erase(at(k.lines())); break;
            case 36: if (some(k.lines())) k.lines()[at(k.lines())] = t; break;
            case 37: k.grid().emplace_back(); break;
            case 38: case 39: if (some(k.grid())) k.grid()[at(k.grid())].push_back(v); break;
            case 40: if (some(k.grid())) k.grid().erase(at(k.grid())); break;
            case 41: case 42:
                k.heroes().emplace_back();
                if (ok()) fill(k.heroes()[k.heroes().size() - 1]);
                break;
            case 43: {
                const std::uint32_t where = std::uint32_t(i) % (k.heroes().size() + 1);
                make(k.heroes(), where);
                if (ok()) fill(k.heroes()[where]);
                break;
            }
            case 44: case 45: if (some(k.heroes())) k.heroes().erase(at(k.heroes())); break;
            case 46: if (some(k.heroes())) k.heroes()[at(k.heroes())].name() = t; break;
            case 47: if (some(k.heroes())) put(k.heroes()[at(k.heroes())].bag().emplace_back(), item_of(v)); break;
            case 48:
                if (some(k.heroes())) {
                    auto bag = k.heroes()[at(k.heroes())].bag();
                    if (some(bag)) bag.erase(std::uint32_t(j) % bag.size());
                }
                break;
            case 49: k.ids().insert(std::uint32_t(j)); break;
            case 50: k.ids().erase(std::uint32_t(j)); break;
            case 51: if (v % 2) k.mode_set().insert(mode_of(j)); else k.mode_set().erase(mode_of(j)); break;
            case 52: k.words().insert(t); break;
            case 53: k.words().erase(t); break;
            case 54: k.quests()[std::uint32_t(j)] = v; break;
            case 55: k.quests().erase(std::uint32_t(j)); break;
            case 56: if (v % 4) k.weights()[std::uint8_t(j)] = v * 0.5; else k.weights().erase(std::uint8_t(j)); break;
            case 57: if (v % 4) k.by_price()[float(j) * 0.25f - 2] = v; else k.by_price().erase(float(j) * 0.25f - 2); break;
            case 58: if (v % 4) put(k.by_level()[level_of(j)], item_of(v)); else k.by_level().erase(level_of(j)); break;
            case 59: fill(k.by_id()[std::uint32_t(j)]); break;
            case 60: k.by_id().erase(std::uint32_t(j)); break;
            case 61: {
                auto group = k.groups()[std::int16_t(j - 8)];
                if (ok()) group.push_back(v);
                break;
            }
            case 62: k.groups().erase(std::int16_t(j - 8)); break;
            case 63: k.stats()[t] = v; break;
            case 64: k.stats().erase(t); break;
            case 65: if (v % 3) k.totals()[t] = v; else k.totals().erase(t); break;
            case 66: fill(k.by_name()[t]); break;
            case 67: k.by_name().erase(t); break;
            case 68: {
                auto alias = k.aliases()[t];
                if (ok()) alias = t;
                break;
            }
            case 69: k.aliases().erase(t); break;
            case 70:
                switch (v % 16) {
                    case 0: k.scores().clear(); break;
                    case 1: k.lines().clear(); break;
                    case 2: k.heroes().clear(); break;
                    case 3: k.by_name().clear(); break;
                    case 4: k.words().clear(); break;
                    case 5: k.by_id().clear(); break;
                    case 6: k.stats().clear(); break;
                    case 7: k.ids().clear(); break;
                    case 8: k.grid().clear(); break;
                    default: k.items().clear(); break;
                }
                break;
            case 71: {
                const std::uint64_t key = std::uint64_t(j) * 0x1555555555555555u;     // over the whole range, signs too
                const auto change = [&](auto set, auto x) {
                    if (ok()) v % 4 ? void(set.insert(x)) : void(set.erase(x));
                };
                change(k.small(), std::int8_t(key >> 56));
                change(k.ports(), std::uint16_t(key >> 48));
                change(k.ledger(), std::int64_t(key));
                change(k.guids(), key);
                change(k.points(), double(std::int64_t(key)));
                break;
            }
            default: (void)buffer.relayout(); break;
        }
        return ok();
    }

    template <class Result>
    std::int32_t code(const Result& result) { return result ? 0 : std::int32_t(result.error().code); }
}

PEER_API Peer* PEER_CALL peer_new(std::uint32_t maximum) { return new Peer(maximum); }
PEER_API void PEER_CALL peer_free(Peer* p) { delete p; }

// Edits: the XErrc of the operation that found no room.
PEER_API std::int32_t PEER_CALL peer_op(Peer* p, std::int32_t op, std::int32_t i, std::int32_t j, std::int32_t v,
                                        const char* text, std::int32_t length) {
    if (edit(p->buffer, op, i, j, v, std::string_view(text, std::size_t(length)))) return 0;
    const XErrc failed = p->buffer.error();
    p->buffer.clear_error();
    return std::int32_t(failed);
}

// `bytes`: the length, or -XErrc.
// Free blocks sent as they are, left out where they are large, or (2) as the library chooses.
PEER_API const char* PEER_CALL peer_wire(Peer* p, std::int32_t how, std::int32_t* bytes) {
    const XWireEmission emission = how == 0 ? XWireEmission::dense : how == 1 ? XWireEmission::free_runs : XWireEmission::automatic;
    const auto saved = p->buffer.try_save_verified_into(p->wire, {emission});
    *bytes = saved ? std::int32_t(p->wire.size()) : -code(saved);
    return p->wire.data();
}
PEER_API std::uint64_t PEER_CALL peer_digest(Peer* p) {
    Digest d;
    p->buffer.read([&](const Kitchen& k) { d.add(k); });
    return d.h;
}
PEER_API std::int32_t PEER_CALL peer_load(Peer* p, const char* wire, std::int32_t bytes) {
    return code(p->receiver.reload<XCheck::full>(p->buffer, std::string_view(wire, std::size_t(bytes))));
}
PEER_API const char* PEER_CALL peer_delta(Peer* p, std::int32_t digest, std::int32_t* bytes) {
    XDeltaOptions options;
    options.digest = digest != 0;
    p->delta.clear();
    const auto saved = p->buffer.try_save_delta_into(p->delta, p->baseline, options);
    *bytes = saved ? std::int32_t(p->delta.size()) : -code(saved);
    return p->delta.data();
}
PEER_API std::int32_t PEER_CALL peer_apply(Peer* p, const char* delta, std::int32_t bytes) {
    return code(p->receiver.apply_delta<XCheck::full>(p->buffer, std::string_view(delta, std::size_t(bytes)), p->cursor));
}
// What the delta that was applied last changed.
PEER_API const char* PEER_CALL peer_changes(Peer* p, const char* delta, std::int32_t bytes) {
    (void)p->changes.read(p->buffer, std::string_view(delta, std::size_t(bytes)), p->cursor);
    p->told.clear();
    p->buffer.read([&](const Kitchen& k) { Told{p->changes, p->told}.kitchen(k); });
    return p->told.c_str();
}

// The name of an XErrc, to compare with XError; null for a number without one.
PEER_API const char* PEER_CALL peer_error_name(std::int32_t number) {
    const char* const name = to_string(static_cast<XErrc>(number));
    return std::strcmp(name, "unknown") == 0 ? nullptr : name;
}
