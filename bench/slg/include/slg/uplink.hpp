// Clients send orders to the server (UL).
//
// Every client that is online sends march orders, 4 per cycle: one of its armies, a target, an arrival time, and a part of
// each kind of troops. UL.send writes the order and encodes it, UL.recv receives it with the checks that the format runs on
// data from a client and reads every field. What the server then does with an order is not timed.
//
// The other formats decode as everywhere here. XBuffer reads the order in the bytes that arrived, on an untrusted link.
#pragma once
#include <cstdint>
#include <vector>
#include "generic.hpp"
#include "login.hpp"

namespace slg {

// A march order from the player a client holds.
template <class M, class From, class P> void fill_order(M& m, From& from, const P& p, Rng& rng, int64_t seq) {
    m.march_id = seq;
    m.owner = p.player_id;
    m.to_x = int32_t(rng.below(4096));
    m.to_y = int32_t(rng.below(4096));
    m.eta = int32_t(rng.range(30, 600));
    m.troops.clear();
    const auto& armies = from[p.armies];
    if (armies.size() == 0) { m.from_x = 0; m.from_y = 0; return; }
    const auto& a = armies[std::size_t(rng.below(int32_t(armies.size())))];
    m.from_x = a.x;
    m.from_y = a.y;
    const auto& troops = from[a.troops];
    m.troops.reserve(troops.size());
    for (const auto& t : troops) {
        auto& d = m.troops.emplace_back();
        d.type = t.type;
        d.count = 1 + int32_t(rng.below(t.count > 1 ? t.count : 1));
        d.wounded = 0;
    }
}

// The values of an order, drawn from the held player before UL.send, which copies them into the message of the format:
// choosing an army, a target and the troops is the game's own logic.
struct OrderTroop { int32_t type{}; int32_t count{}; int32_t wounded{}; };
struct OrderInput {
    int64_t march_id{}; int64_t owner{};
    int32_t from_x{}; int32_t from_y{}; int32_t to_x{}; int32_t to_y{}; int32_t eta{};
    std::vector<OrderTroop> troops;
};

template <class To, class M> void copy_order(To& to, M& m, const OrderInput& order) {
    m.march_id = order.march_id; m.owner = order.owner;
    m.from_x = order.from_x; m.from_y = order.from_y; m.to_x = order.to_x; m.to_y = order.to_y; m.eta = order.eta;
    auto&& troops = to[m.troops];
    troops.clear();
    troops.reserve(order.troops.size());
    for (const auto& t : order.troops) {
        auto& d = troops.emplace_back();
        d.type = t.type; d.count = t.count; d.wounded = t.wounded;
    }
}

// The server reads every field of an order.
template <class In, class M> uint64_t query_order(In& in, const M& m) {
    uint64_t h = uint64_t(m.march_id) * 31u + uint64_t(m.owner) * 7u;
    h += uint64_t(uint32_t(m.from_x)) * 1315423911u + uint64_t(uint32_t(m.from_y)) * 2654435761u;
    h += uint64_t(uint32_t(m.to_x)) * 40503u + uint64_t(uint32_t(m.to_y)) * 69069u + uint64_t(uint32_t(m.eta));
    for (const auto& t : in[m.troops]) h = h * 3u + uint64_t(uint32_t(t.type)) * 5u + uint64_t(uint32_t(t.count)) + uint64_t(uint32_t(t.wounded));
    return h;
}

//   void up_encode(const OrderInput&)       write the order into the message of the format and encode it
//   std::string_view up_wire()
//   uint64_t up_recv()                      the server receives it and returns query_order()
template <class Ops> void run_uplink(Ops& ops, uint64_t seed, int cycle, int rounds, CycleStats& st) {
    static thread_local WireLog sent;
    static thread_local OrderInput order;
    sent.clear();
    for (int r = 0; r < rounds; ++r)
        for (int p = 0; p < ops.online(); ++p) {
            Rng rng(mix_seed(seed, (uint64_t(cycle) * 64 + uint64_t(r)) * 100019 + uint64_t(p)));
            const int64_t seq = (int64_t(cycle) * 64 + r) * 1000003 + p;
            look_at(ops.held(p), [&](auto& in, const auto& player) { fill_order(order, in, player, rng, seq); });
            timed(st, "UL.send", [&] { ops.up_encode(order); });
            timed(st, "UL.recv", [&] { st.read_sum += ops.up_recv(); });
            sent.add(ops.up_wire());
        }
    count_all(st, "UL.order", sent);
}

} // namespace slg
