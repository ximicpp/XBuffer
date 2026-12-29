// The logic of the game, deep copies and digests, written once as templates for the models of all formats: std containers
// (model_std.hpp), cista's (model_cista.hpp) and XBuffer's (model_xbuffer.hpp). The names of the members are the same, and
// the containers share the part of the std interface that is used here.
//
// The way to a container is in[army.troops]: with XBuffer `in` is the message that the army is a part of, and with the other
// formats it is Direct, for which in[x] is x.
#pragma once
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace slg {

// Devices that hold one view or one player each, warm in the cache (U*W, LDW).
inline constexpr int kWarmDevices = 16;
inline volatile uint64_t warm_sink = 0;   // the warm devices' untimed reads
inline int warm_devices(int clients) { return clients < kWarmDevices ? clients : kWarmDevices; }

// ---- helpers --------------------------------------------------------------

inline std::string_view sv(std::string_view s) { return s; }
template <class S>
    requires requires(const S& s) { s.view(); }
std::string_view sv(const S& s) { return s.view(); }

// The containers of the model are what the program uses.
struct Direct {
    template <class C> C& operator[](C& container) const noexcept { return container; }
    template <class T, class From> void copy(T& to, const From&, const T& from) const { to = from; }
};
inline constexpr Direct direct;

// An object that a runner holds: the object, the buffer that it is the root of, or something with a read() and an edit() of its
// own. f(in, object) reads or changes it.
template <class Held, class F> decltype(auto) look_at(const Held& held, F&& f) {
    if constexpr (requires { held.read(f); }) return held.read(f);
    else if constexpr (requires { *held; }) return f(held, *held);
    else return f(direct, held);
}
template <class Held, class F> void change(Held& held, F&& f) {
    if constexpr (requires { held.edit(f); }) held.edit(f);
    else if constexpr (requires { *held; }) f(held, *held);
    else f(direct, held);
    // What is only changed and read, such as the view of a client, never comes to borrow(), which tidies.
    if constexpr (requires { bool(held.tidy()); })
        if (!held.tidy()) throw std::runtime_error("no memory");
}

// splitmix64: small, fast and identical on every platform.
struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed) {}
    static constexpr uint64_t step = 0x9e3779b97f4a7c15ull;
    static constexpr uint64_t mix_word(uint64_t z) noexcept {
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
    uint64_t next() { return mix_word(state += step); }
    int32_t below(int32_t n) { return n <= 0 ? 0 : static_cast<int32_t>(next() % static_cast<uint64_t>(n)); }
    int32_t range(int32_t lo, int32_t hi) { return lo + below(hi - lo + 1); }
};

inline uint64_t mix_seed(uint64_t a, uint64_t b) { return Rng(a * 0x100000001b3ull ^ b).next(); }

// FNV-1a over a defined traversal of the logical content (not the bytes of any format).
struct Digest {
    uint64_t h = 1469598103934665603ull;
    void u(uint64_t v) {
        for (int i = 0; i < 8; ++i) { h ^= (v >> (8 * i)) & 0xff; h *= 1099511628211ull; }
    }
    void s(std::string_view v) {
        u(v.size());
        for (unsigned char c : v) { h ^= c; h *= 1099511628211ull; }
    }
};

// ---- deep copy between any two models --------------------------------------

template <class D, class S> void copy_buff(D& d, const S& s) { d.id = s.id; d.stacks = s.stacks; d.expire_ms = s.expire_ms; }
template <class D, class S> void copy_skill(D& d, const S& s) { d.id = s.id; d.level = s.level; }
template <class D, class S> void copy_troop(D& d, const S& s) { d.type = s.type; d.count = s.count; d.wounded = s.wounded; }
template <class D, class S> void copy_tile(D& d, const S& s) {
    d.x = s.x; d.y = s.y; d.terrain = s.terrain; d.level = s.level; d.owner = s.owner;
}

// `d` is a list or a map of `to`, `s` one of `from`.
template <class To, class D, class From, class S, class F> void copy_vec(To& to, D& d, From& from, const S& s, F&& f) {
    auto&& list = to[d];
    const auto& source = from[s];
    list.clear();
    list.reserve(source.size());
    for (const auto& e : source) f(list.emplace_back(), e);
}
template <class To, class D, class From, class S> void copy_map(To& to, D& d, From& from, const S& s) {
    auto&& map = to[d];
    map.clear();
    for (const auto& kv : from[s]) map[kv.first] = kv.second;
}

template <class To, class D, class From, class S> void copy_troops(To& to, D& d, From& from, const S& s) {
    copy_vec(to, d, from, s, [](auto& a, const auto& b) { copy_troop(a, b); });
}
template <class To, class D, class From, class S> void copy_buffs(To& to, D& d, From& from, const S& s) {
    copy_vec(to, d, from, s, [](auto& a, const auto& b) { copy_buff(a, b); });
}
template <class To, class D, class From, class S> void copy_hero(To& to, D& d, From& from, const S& s) {
    d.id = s.id; d.level = s.level; d.star = s.star;
    to[d.name] = sv(from[s.name]);
    copy_vec(to, d.skills, from, s.skills, [](auto& a, const auto& b) { copy_skill(a, b); });
    copy_buffs(to, d.buffs, from, s.buffs);
}
template <class To, class D, class From, class S> void copy_army(To& to, D& d, From& from, const S& s) {
    d.army_id = s.army_id; d.owner_id = s.owner_id; d.x = s.x; d.y = s.y;
    copy_vec(to, d.heroes, from, s.heroes, [&](auto& a, const auto& b) { copy_hero(to, a, from, b); });
    copy_troops(to, d.troops, from, s.troops);
    copy_buffs(to, d.buffs, from, s.buffs);
}
template <class To, class D, class From, class S> void copy_city(To& to, D& d, From& from, const S& s) {
    d.city_id = s.city_id; d.level = s.level;
    copy_map(to, d.buildings, from, s.buildings);
    copy_map(to, d.resources, from, s.resources);
}
template <class To, class D, class From, class S> void copy_player(To& to, D& d, From& from, const S& s) {
    d.player_id = s.player_id;
    to[d.name] = sv(from[s.name]);
    copy_city(to, d.city, from, s.city);
    copy_vec(to, d.armies, from, s.armies, [&](auto& a, const auto& b) { copy_army(to, a, from, b); });
    copy_vec(to, d.heroes, from, s.heroes, [&](auto& a, const auto& b) { copy_hero(to, a, from, b); });
    copy_map(to, d.research, from, s.research);
    copy_map(to, d.items, from, s.items);
}
template <class To, class D, class From, class S> void copy_march(To& to, D& d, From& from, const S& s) {
    d.march_id = s.march_id; d.owner = s.owner;
    d.from_x = s.from_x; d.from_y = s.from_y; d.to_x = s.to_x; d.to_y = s.to_y; d.eta = s.eta;
    copy_troops(to, d.troops, from, s.troops);
}
template <class To, class D, class From, class S> void copy_shard(To& to, D& d, From& from, const S& s) {
    d.shard_id = s.shard_id; d.tick = s.tick; d.width = s.width;
    copy_vec(to, d.tiles, from, s.tiles, [](auto& a, const auto& b) { copy_tile(a, b); });
    copy_vec(to, d.cities, from, s.cities, [&](auto& a, const auto& b) { copy_city(to, a, from, b); });
    copy_vec(to, d.marches, from, s.marches, [&](auto& a, const auto& b) { copy_march(to, a, from, b); });
}

// ---- digest of logical content ---------------------------------------------

template <class V, class F> void dig_vec(Digest& g, const V& v, F&& f) { g.u(v.size()); for (const auto& e : v) f(e); }
template <class M> void dig_map(Digest& g, const M& m) { g.u(m.size()); for (const auto& kv : m) { g.u(uint64_t(kv.first)); g.u(uint64_t(kv.second)); } }

template <class V> void dig_buffs(Digest& g, const V& v) { dig_vec(g, v, [&](const auto& b) { g.u(b.id); g.u(b.stacks); g.u(b.expire_ms); }); }
template <class V> void dig_troops(Digest& g, const V& v) { dig_vec(g, v, [&](const auto& t) { g.u(t.type); g.u(t.count); g.u(t.wounded); }); }
template <class In, class T> void dig_hero(Digest& g, In& in, const T& h) {
    g.u(h.id); g.u(h.level); g.u(h.star); g.s(sv(in[h.name]));
    dig_vec(g, in[h.skills], [&](const auto& s) { g.u(s.id); g.u(s.level); });
    dig_buffs(g, in[h.buffs]);
}
template <class In, class T> void dig_army(Digest& g, In& in, const T& a) {
    g.u(a.army_id); g.u(a.owner_id); g.u(a.x); g.u(a.y);
    dig_vec(g, in[a.heroes], [&](const auto& h) { dig_hero(g, in, h); });
    dig_troops(g, in[a.troops]);
    dig_buffs(g, in[a.buffs]);
}
template <class In, class T> void dig_city(Digest& g, In& in, const T& c) {
    g.u(c.city_id); g.u(c.level); dig_map(g, in[c.buildings]); dig_map(g, in[c.resources]);
}
template <class In, class T> void dig_player(Digest& g, In& in, const T& p) {
    g.u(p.player_id); g.s(sv(in[p.name])); dig_city(g, in, p.city);
    dig_vec(g, in[p.armies], [&](const auto& a) { dig_army(g, in, a); });
    dig_vec(g, in[p.heroes], [&](const auto& h) { dig_hero(g, in, h); });
    dig_map(g, in[p.research]); dig_map(g, in[p.items]);
}
template <class In, class T> void dig_shard(Digest& g, In& in, const T& s) {
    g.u(s.shard_id); g.u(s.tick); g.u(s.width);
    dig_vec(g, in[s.tiles], [&](const auto& t) { g.u(t.x); g.u(t.y); g.u(t.terrain); g.u(t.level); g.u(t.owner); });
    dig_vec(g, in[s.cities], [&](const auto& c) { dig_city(g, in, c); });
    dig_vec(g, in[s.marches], [&](const auto& m) {
        g.u(m.march_id); g.u(m.owner); g.u(m.from_x); g.u(m.from_y); g.u(m.to_x); g.u(m.to_y); g.u(m.eta);
        dig_troops(g, in[m.troops]);
    });
}

// ---- a battle, on the battle server --------------------------------------------

constexpr int kBattleRounds = 8;
constexpr std::size_t kMaxHeroBuffs = 6;

template <class In, class H> int64_t hero_power(In& in, const H& h) {
    int64_t p = int64_t(h.level) * 10 + int64_t(h.star) * 25;
    for (const auto& b : in[h.buffs]) p += int64_t(b.stacks) * 7;
    return p;
}

template <class In, class A> int64_t living(In& in, const A& a) {
    int64_t n = 0;
    for (const auto& t : in[a.troops]) n += t.count;
    return n;
}

template <class In, class Msg> void simulate_battle(In& in, Msg& m) {
    Rng rng(static_cast<uint64_t>(m.seed));
    m.report.battle_id = m.battle_id;
    int32_t event_no = 0;
    for (int32_t r = 0; r < kBattleRounds; ++r) {
        for (int side = 0; side < 2; ++side) {
            auto& self = side == 0 ? m.attacker : m.defender;
            auto& foe = side == 0 ? m.defender : m.attacker;
            auto&& heroes = in[self.heroes];
            auto&& troops = in[foe.troops];
            for (std::size_t i = 0; i < heroes.size(); ++i) {
                auto& h = heroes[i];
                auto&& skills = in[h.skills];
                auto&& buffs = in[h.buffs];
                if (skills.size() == 0 || troops.size() == 0) continue;
                const auto& sk = skills[(std::size_t(r) + i) % skills.size()];
                const int32_t t = rng.below(static_cast<int32_t>(troops.size()));
                auto& troop = troops[std::size_t(t)];
                const int64_t raw = (hero_power(in, h) + int64_t(sk.level) * 40) * (4 + rng.below(5)) / 4;
                const int32_t dmg = static_cast<int32_t>(std::min<int64_t>(troop.count, raw));
                troop.count -= dmg;
                troop.wounded += dmg / 3;
                auto& e = in[m.report.events].emplace_back();
                e.round = r; e.hero_id = h.id; e.skill_id = sk.id; e.target = t; e.damage = dmg;
                if (++event_no % 3 == 0) {
                    if (buffs.size() < kMaxHeroBuffs) {
                        auto& b = buffs.emplace_back();
                        b.id = sk.id; b.stacks = 1; b.expire_ms = int64_t(r + 2 + rng.below(3)) * 1000;
                    } else {
                        buffs[std::size_t(rng.below(static_cast<int32_t>(buffs.size())))].stacks += 1;
                    }
                }
            }
            // Destroyed troop groups leave the army.
            for (std::size_t k = troops.size(); k-- > 0;)
                if (troops[k].count == 0) troops.erase(troops.begin() + std::ptrdiff_t(k));
        }
        // Expire buffs at the end of the round.
        for (auto* army : {&m.attacker, &m.defender})
            for (auto& h : in[army->heroes]) {
                auto&& buffs = in[h.buffs];
                for (std::size_t k = buffs.size(); k-- > 0;)
                    if (buffs[k].expire_ms <= int64_t(r + 1) * 1000) buffs.erase(buffs.begin() + std::ptrdiff_t(k));
            }
        if (living(in, m.attacker) == 0 || living(in, m.defender) == 0) break;
    }
    const int64_t a = living(in, m.attacker), d = living(in, m.defender);
    m.winner = a > d ? 1 : (d > a ? 2 : 0);
    const std::string summary = "battle " + std::to_string(m.battle_id) +
        (m.winner == 1 ? " won by attacker" : m.winner == 2 ? " won by defender" : " draw");
    in[m.report.summary] = std::string_view(summary);
}

// The scene server writes the result of a battle into its army: how many troops are left and how many are wounded. The buffs
// of the heroes belong to the battle and stay there.
template <class To, class Dst, class From, class Src>
void apply_battle_army(To& to, Dst& army, From& from, const Src& result) {
    if constexpr (std::is_same_v<decltype(army.troops), decltype(result.troops)>)
        to.copy(army.troops, from, result.troops);
    else
        copy_troops(to, army.troops, from, result.troops);
}

// ---- what a player does after it moved to another server -----------------------

template <class In, class P> void season_edits(In& in, P& p, uint64_t seed, int ops) {
    Rng rng(seed);
    for (int i = 0; i < ops; ++i) {
        switch (rng.below(8)) {
        case 0: in[p.items][rng.below(200)] += rng.range(1, 100); break;
        case 1: { auto& lv = in[p.research][rng.below(60)]; lv += 1; break; }
        case 2: {
            auto& h = in[p.heroes].emplace_back();
            h.id = 10000 + rng.below(100000); h.level = 1; h.star = 1;
            const std::string name = (rng.below(2) ? "recruit_" : "season_champion_") + std::to_string(h.id);
            in[h.name] = std::string_view(name);
            for (int k = 0, n = rng.range(3, 4); k < n; ++k) { auto& s = in[h.skills].emplace_back(); s.id = rng.below(500); s.level = 1; }
            break;
        }
        case 3: {
            auto&& heroes = in[p.heroes];
            if (heroes.size() > 5) heroes.erase(heroes.begin() + rng.below(static_cast<int32_t>(heroes.size())));
            break;
        }
        case 4: {
            const std::string name = "lord_" + std::to_string(p.player_id) + "_s" + std::to_string(rng.below(10));
            in[p.name] = std::string_view(name);
            break;
        }
        case 5:
            if (auto&& armies = in[p.armies]; armies.size() > 0) {
                auto&& troops = in[armies[std::size_t(rng.below(static_cast<int32_t>(armies.size())))].troops];
                if (troops.size() > 0) troops[std::size_t(rng.below(static_cast<int32_t>(troops.size())))].count += rng.range(10, 500);
                else { auto& t = troops.emplace_back(); t.type = rng.below(4); t.count = rng.range(100, 1000); }
            }
            break;
        case 6:
            in[p.city.buildings][rng.below(40)] += 1;
            in[p.city.resources][rng.below(6)] += rng.range(100, 10000);
            break;
        default: in[p.items].erase(rng.below(200)); break;
        }
    }
}

} // namespace slg
