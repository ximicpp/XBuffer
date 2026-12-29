// A player's own data on its client, and saves of what changed in a player.
//
//   L     a client logs in and gets its whole player, which it keeps for the session
//   LD    after that the server changes the player (troops, items, buildings, resources) and sends a PlayerPatch: changed
//         armies whole by index, changed item counts, the city when it changed. The client applies it to the player it
//         holds. The server knows what changed from the edit itself, which is not timed
//   LDW   the patches of players 0 to 15 of this cycle, once more after it, received and applied on devices that hold one
//         player each and read it before every patch (not timed), so that it is warm in the cache
//   SD    storage gets only the parts of a player that change often (all armies and items) in a PlayerPatch
#pragma once
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>
#include "generic.hpp"
#include "runner.hpp"

namespace slg {

struct SelfDirty {
    std::vector<int32_t> armies, items;
    bool city = false;
    void clear() { armies.clear(); items.clear(); city = false; }
};

// What one player does in one tick; records what it touched.
template <class In, class P> void self_edits(In& in, P& p, Rng& rng, int ops, SelfDirty& d) {
    for (int i = 0; i < ops; ++i) {
        switch (rng.below(4)) {
        case 0: { const int32_t k = rng.below(200); in[p.items][k] += rng.range(1, 100); d.items.push_back(k); break; }
        case 1:
            if (auto&& armies = in[p.armies]; armies.size() > 0) {
                const int32_t a = rng.below(int32_t(armies.size()));
                auto&& troops = in[armies[std::size_t(a)].troops];
                if (troops.size() > 0) troops[std::size_t(rng.below(int32_t(troops.size())))].count += rng.range(1, 50);
                d.armies.push_back(a);
            }
            break;
        case 2: in[p.city.buildings][rng.below(30)] += 1; d.city = true; break;
        default: in[p.city.resources][rng.below(8)] += rng.range(10, 1000); d.city = true; break;
        }
    }
    for (auto* list : {&d.armies, &d.items}) {
        std::sort(list->begin(), list->end());
        list->erase(std::unique(list->begin(), list->end()), list->end());
    }
}

// Appends a copy of an army to a patch. Where the patch holds the same type of army it is copied whole, else field by field.
template <class To, class L, class From, class A> void append_army(To& to, L& list, From& from, const A& army) {
    using Dst = typename std::remove_cvref_t<L>::value_type;
    if constexpr (std::is_same_v<Dst, A> && requires { list.emplace_back(army); })
        list.emplace_back(army);
    else if constexpr (std::is_same_v<Dst, A>)
        to.copy(list.emplace_back(), from, army);
    else
        copy_army(to, list.emplace_back(), from, army);
}

// The value of a key that is there. A const map has no operator[].
template <class M, class K> const auto& value_at(M&& map, const K& key) {
    if constexpr (requires { map[key]; }) return map[key];
    else return map.find(key)->second;
}

template <class To, class M> void clear_city(To& to, M& m) {
    m.city.city_id = 0; m.city.level = 0; to[m.city.buildings].clear(); to[m.city.resources].clear();
}

template <class To, class M, class From, class P>
void fill_patch(To& to, M& m, From& from, P& p, const SelfDirty& d, int64_t seq) {
    m.player_id = p.player_id; m.seq = seq;
    auto&& index = to[m.army_index];
    auto&& armies = to[m.armies];
    index.clear(); armies.clear();
    index.reserve(d.armies.size()); armies.reserve(d.armies.size());
    for (int32_t a : d.armies) { index.emplace_back(a); append_army(to, armies, from, from[p.armies][std::size_t(a)]); }
    auto&& items = to[m.items];
    items.clear();
    for (int32_t k : d.items) items[k] = value_at(from[p.items], k);
    m.city_changed = d.city ? 1 : 0;
    if (d.city) copy_city(to, m.city, from, p.city);
    else clear_city(to, m);
}

// What a save of the changed modules has: all armies and all items.
template <class To, class M, class From, class P> void fill_modules(To& to, M& m, From& from, const P& p, int64_t seq) {
    m.player_id = p.player_id; m.seq = seq;
    auto&& index = to[m.army_index];
    auto&& armies = to[m.armies];
    const auto& source = from[p.armies];
    index.clear(); armies.clear();
    index.reserve(source.size()); armies.reserve(source.size());
    for (std::size_t a = 0; a < source.size(); ++a) { index.emplace_back(int32_t(a)); append_army(to, armies, from, source[a]); }
    copy_map(to, m.items, from, p.items);
    m.city_changed = 0;
    clear_city(to, m);
}

template <class To, class P, class From, class M> void apply_patch(To& to, P& p, From& from, const M& m) {
    const auto& index = from[m.army_index];
    const auto& armies = from[m.armies];
    for (std::size_t i = 0; i < index.size(); ++i) copy_army(to, to[p.armies][std::size_t(index[i])], from, armies[i]);
    for (const auto& kv : from[m.items]) to[p.items][kv.first] = kv.second;
    if (m.city_changed) copy_city(to, p.city, from, m.city);
}

// What the client reads after a change (its armies, items and city).
template <class In, class P> uint64_t query_self(In& in, const P& p) {
    uint64_t h = uint64_t(p.player_id) * 31u;
    for (const auto& a : in[p.armies]) {
        h += uint64_t(a.army_id) * 7u;
        for (const auto& t : in[a.troops]) h += uint64_t(t.count) * 3u + uint64_t(t.type);
    }
    for (const auto& kv : in[p.items]) h += uint64_t(kv.first) * 1315423911u + uint64_t(kv.second);
    for (const auto& kv : in[p.city.buildings]) h += uint64_t(kv.first) * 2654435761u + uint64_t(kv.second);
    for (const auto& kv : in[p.city.resources]) h += uint64_t(kv.first) * 40503u + uint64_t(kv.second);
    return h;
}

// What a runner provides (Ops):
//   int online()                            players with a client
//   auto& server(int p), held(int p)        the player on the server, and on its client: the object, or its buffer
//   auto& held_w(int d)                     the player of warm device d
//   void login_encode(int p)                encode the whole player
//   std::string_view login_wire()
//   void login_recv(auto& held, std::string_view)    a client receives it into its player
//   void patch_encode(auto fill)            fill(in, PlayerPatch&), then encode
//   std::string_view patch_wire()
//   void patch_recv(std::string_view)       receive it into an object that is reused
//   const auto& patch()                     that object, as one that is held
template <class Ops> void run_login(Ops& ops, uint64_t seed, int cycle, int rounds, CycleStats& st, std::vector<int64_t>& seq) {
    const int online = ops.online(), devices = warm_devices(online);
    const auto query = [](auto& in, const auto& player) { return query_self(in, player); };
    const auto apply = [&](auto& held) {
        look_at(ops.patch(), [&](auto& from, const auto& patch) {
            change(held, [&](auto& to, auto& player) { apply_patch(to, player, from, patch); });
        });
    };
    seq.resize(std::size_t(online));
    // In the first cycle everybody logs in, later a quarter.
    std::vector<int> logins;
    Rng who(mix_seed(seed, 0x1061 + uint64_t(cycle)));
    for (int i = 0, n = cycle ? online / 4 : online; i < n; ++i) logins.push_back(cycle ? who.below(online) : i);
    static thread_local WireLog sent;
    sent.clear();
    for (int p : logins) {
        uint64_t q = 0;
        timed(st, "L.send", [&] { ops.login_encode(p); });
        timed(st, "L.recv", [&] { ops.login_recv(ops.held(p), ops.login_wire()); q = look_at(ops.held(p), query); });
        st.read_sum += q;
        sent.add(ops.login_wire());
    }
    // The warm devices log in after all clients, whose players so lie where they would without them.
    for (std::size_t i = 0; i < logins.size(); ++i) if (logins[i] < devices) ops.login_recv(ops.held_w(logins[i]), sent.at(i));
    count_all(st, "L.player", sent);

    static thread_local std::vector<std::vector<std::string>> replay;   // what each warm device gets in this cycle
    replay.assign(std::size_t(devices), {});
    sent.clear();
    SelfDirty dirty;
    for (int r = 0; r < rounds; ++r)
        for (int p = 0; p < online; ++p) {
            Rng rng(mix_seed(seed, (uint64_t(cycle) * 64 + uint64_t(r)) * 100003 + uint64_t(p)));
            dirty.clear();
            change(ops.server(p), [&](auto& in, auto& player) { self_edits(in, player, rng, 2, dirty); });
            const int64_t number = ++seq[std::size_t(p)];
            timed(st, "LD.send", [&] {
                ops.patch_encode([&](auto& to, auto& m) {
                    look_at(ops.server(p), [&](auto& from, auto& player) { fill_patch(to, m, from, player, dirty, number); });
                });
            });
            timed(st, "LD.recv", [&] { ops.patch_recv(ops.patch_wire()); });
            timed(st, "LD.apply", [&] { apply(ops.held(p)); });
            st.read_sum += look_at(ops.held(p), query);
            sent.add(ops.patch_wire());
            if (p < devices) replay[std::size_t(p)].emplace_back(ops.patch_wire());
        }
    count_all(st, "LD.patch", sent);
    for (int d = 0; d < devices; ++d) {
        for (const std::string& bytes : replay[std::size_t(d)]) {
            warm_sink = look_at(ops.held_w(d), query);
            timed(st, "LDW.recv", [&] {
                ops.patch_recv(bytes);
                apply(ops.held_w(d));
            });
        }
        if (look_at(ops.held_w(d), query) != look_at(ops.held(d), query))
            throw std::runtime_error("the warm player differs from the client's");
    }
}

//   auto& player(int p)                     the player of the scene server
//   std::size_t modules_encode(auto fill)   fill(in, PlayerPatch&), then encode; returns the size
//   void modules_recv()                     storage receives it with the checks of the format and keeps the bytes
template <class Ops> void run_dirty_save(Ops& ops, const std::vector<int>& who, int cycle, CycleStats& st) {
    for (int p : who) {
        std::size_t size = 0;
        timed(st, "SD.save_encode", [&] {
            size = ops.modules_encode([&](auto& to, auto& m) {
                look_at(ops.player(p), [&](auto& from, auto& player) { fill_modules(to, m, from, player, cycle); });
            });
        });
        timed(st, "SD.store_recv", [&] { ops.modules_recv(); });
        st.count("SD.modules", size);
    }
}

} // namespace slg
