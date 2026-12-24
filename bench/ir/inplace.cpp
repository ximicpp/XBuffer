// Receive in place against reload: the Ir rows inplace.* of the perf gate
// (docs/PERF_GATE.md). A message arrives in a transport's buffer. Every row
// brings it into a held buffer, whose content it replaces:
//
//   <tier>.<size>.reload   copy it to the program's packet buffer (what recv()
//                          does), then XReceiver::reload
//   <tier>.<size>.prepare  XReceiver::prepare, copy it into the room given,
//                          XReceiver::commit
//
//   tier   trusted (server_peer, admit) | full (from_client)
//   size   unit (about 3 KB) | player (about 21 KB)
//
// A prepare row must cost less than its reload row: it is a reload without
// its copy.
#include "rows.hpp"
#include "xbuffer_receiver.hpp"
#include "slg/model_xbuffer.hpp"

#include <cstdint>
#include <cstring>
#include <string>

namespace {
using namespace xbuffer;
using Player = slg::xm::PlayerState;

constexpr std::string_view kRows[] = {
    "trusted.unit.reload", "trusted.unit.prepare", "trusted.player.reload", "trusted.player.prepare",
    "full.unit.reload",    "full.unit.prepare",    "full.player.reload",    "full.player.prepare"};

MaximumCapacity cap() { return maximum_capacity(std::size_t(1) << 20).with_growth(XGrowPolicy::Automatic); }

std::uint32_t next(std::uint32_t& s) {
    s = s * 1664525u + 1013904223u;
    return s >> 8;
}

// A player with that many armies of 9 heroes and as many heroes at home.
std::string make_wire(int armies) {
    auto b = XBuffer<Player>::create(std::size_t(64) << 10, cap());
    (void)b.edit([armies](Player& p) {
        std::uint32_t s = 20261222;
        p.player_id = 900001;
        p.name.assign("player-with-a-plausible-name");
        p.city.city_id = 77;
        p.city.level = 12;
        for (int i = 0; i < 6; ++i) p.city.resources.emplace(i, std::int64_t(next(s)) * 10);
        int id = 1;
        const auto fill = [&](slg::xm::Hero& h) {
            h.id = id++;
            h.level = std::int32_t(next(s) % 60 + 1);
            h.name.assign("hero-" + std::to_string(h.id) + "-of-the-north");
            for (std::uint32_t i = 0; i < 3; ++i) {
                h.skills.emplace_back();
                h.skills.back().id = std::int32_t(next(s) % 500);
                h.skills.back().level = std::int32_t(next(s) % 10);
            }
            h.buffs.emplace_back();
            h.buffs.back().id = std::int32_t(next(s) % 200);
        };
        for (int a = 0; a < armies; ++a) {
            p.armies.emplace_back();
            auto& army = p.armies.back();
            army.army_id = 5000 + a;
            for (int h = 0; h < 9; ++h) {
                army.heroes.emplace_back();
                fill(army.heroes.back());
            }
            for (int h = 0; h < 9; ++h) {
                p.heroes.emplace_back();
                fill(p.heroes.back());
            }
        }
        for (int i = 0; i < 20; ++i) p.items.emplace(1000 + i * 11, std::int64_t(next(s) % 99));
    });
    if (!b.ok()) die("fixture");
    std::string wire;
    b.save_compact_into(wire);
    return wire;
}

// Not inlined, so both rows of a pair run the same harness code around the call.
template <XLink L>
[[gnu::noinline]] int reload_row(const std::string& wire, int n, XBuffer<Player>& dst) {
    XReceiver<L> rx(cap());
    std::string packet(wire);
    int ok = 0;
    const auto once = [&] {
        std::memcpy(packet.data(), wire.data(), wire.size());
        return bool(rx.reload(dst, packet));
    };
    if (!once()) die("reload");
    for (int i = 0; i < n; ++i) IR_COLLECT(ok += once());
    return ok == n ? 0 : 1;
}

template <XLink L>
[[gnu::noinline]] int prepare_row(const std::string& wire, int n, XBuffer<Player>& dst) {
    XReceiver<L> rx(cap());
    int ok = 0;
    const auto once = [&] {
        const auto room = rx.prepare(dst, wire.size());
        if (!room) return false;
        std::memcpy(room->data(), wire.data(), wire.size());
        return bool(rx.commit(dst, wire.size()));
    };
    if (!once()) die("commit");
    for (int i = 0; i < n; ++i) IR_COLLECT(ok += once());
    return ok == n ? 0 : 1;
}

std::string wire_of(std::string_view row) { return make_wire(row.find(".unit.") != row.npos ? 1 : 9); }

int receive(std::string_view row, int n, XBuffer<Player>& dst) {
    const std::string wire = wire_of(row);
    const bool in_place = row.ends_with(".prepare");
    if (row.starts_with("trusted."))
        return in_place ? prepare_row<XLink::server_peer>(wire, n, dst) : reload_row<XLink::server_peer>(wire, n, dst);
    return in_place ? prepare_row<XLink::from_client>(wire, n, dst) : reload_row<XLink::from_client>(wire, n, dst);
}

int run(std::string_view row, int n) {
    auto dst = XBuffer<Player>::create(4096, cap());
    return receive(row, n, dst);
}

// Every row leaves the wire's content.
void check() {
    for (const std::string_view row : kRows) {
        auto dst = XBuffer<Player>::create(4096, cap());
        if (receive(row, 2, dst) != 0) die("a receive failed");
        std::string again;
        dst.save_verified_into(again, {XWireEmission::dense});
        if (again != wire_of(row)) die("a row's buffer is not the wire");
    }
}
} // namespace

int main(int argc, char** argv) { return rows_main(argc, argv, kRows, check, run); }
