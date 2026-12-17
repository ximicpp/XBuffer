// Fitted storage (XGrowPolicy::Fitted, experimental) and the trusted
// receivers' maximum:
//   - a fitted buffer starts in the slot its content needs, whatever the
//     maximum (a default buffer with a maximum of at most SLOT_MAX takes a
//     pinned slot of the whole maximum), and above SLOT_MAX in a reservation
//     of the maximum;
//   - edit()'s entry never moves it, however full the slot (a default buffer
//     more than half full moves to a slot twice the size), and inside the
//     scope it grows in place up to the slot's edge; past it the operation
//     fails and leaves nothing;
//   - proxies, grow(), update() commits and loads move it to the slot that
//     fits; a relayout (or a compacting commit) that leaves it under a
//     quarter full moves it to a smaller one;
//   - after update() commits, one scalar edit() each leaves the storage as
//     it is (default buffers double);
//   - a touches delta stream keeps its log across a commit that moves the
//     buffer;
//   - set_growth_policy to and from Fitted; set_maximum_capacity by content;
//   - receivers on trusted links (from_server, server_peer) with the admit
//     check raise a destination's maximum the sender outgrew, for deltas,
//     reloads and loads; the full check, and a client link, still refuse.
//   - the same paths with and without exceptions (this file builds as both).
// Built with XBUFFER_FORCE_FULL_CHECK=0 so that admit is the real admit path
// (test assertions undefine NDEBUG).
#define XBUFFER_FORCE_FULL_CHECK 0
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace xo = xbuffer;

namespace fit {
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
} // namespace fit
XBUFFER_RECORD(fit::Item, id, count, note)
XBUFFER_RECORD(fit::Player, gold, name, items, bag)
XBUFFER_REGISTER_SCHEMA_NAME(fit::Player, "test.fitted.Player")

namespace {
using fit::Item;
using fit::Player;
using Buffer = xo::XBuffer<Player>;
using Core = xo::XBufferCore;
constexpr std::size_t kKiB = 1024;

[[noreturn]] void fail(const std::string& message) {
    std::fprintf(stderr, "test_fitted_storage FAILED: %s\n", message.c_str());
    std::exit(1);
}
void need(bool ok, const std::string& what) {
    if (!ok) fail(what);
}

std::uint32_t used_of(Buffer& b) { return b.raw().arena()->used_end; }
std::string image_of(Buffer& b) { return std::string(b.raw().data(), used_of(b)); }
std::size_t reach(Buffer& b) { return b.raw().reservation_limit(); }
// The payload of the smallest slot holding `bytes`.
std::size_t slot_for(std::size_t bytes) {
    std::size_t slot = kKiB;
    while (slot - 64 < bytes) slot *= 2;
    return slot - 64;
}
// A slot fits `b`: the smallest slot class that holds its used size.
bool fits(Buffer& b) {
    return b.raw().storage_kind() == xo::XStorageKind::MovableSlot && reach(b) == slot_for(used_of(b));
}
std::string str(std::size_t n, char c) { return std::string(n, c); }

void creation() {
    // Content-sized for every maximum; the default takes the maximum's slot.
    for (std::size_t maximum : {std::size_t(16) * kKiB, std::size_t(200) * kKiB, std::size_t(64) << 20}) {
        auto b = Buffer::create(256, xo::fitted(maximum));
        need(b.growth_policy() == xo::XGrowPolicy::Fitted, "policy");
        need(fits(b), "fitted create: slot of " + std::to_string(reach(b)) + " for max " + std::to_string(maximum));
        need(!b.address_stable(), "a fitted slot is movable");
    }
    auto d = Buffer::create(256, xo::maximum_capacity(16 * kKiB));
    need(d.raw().storage_kind() == xo::XStorageKind::PinnedSlot && reach(d) == 16 * kKiB,
         "default create with a small maximum: pinned slot of the maximum");
    // Above SLOT_MAX: a reservation of the maximum, growing in place.
    auto big = Buffer::create(Core::SLOT_MAX + 1, xo::fitted(std::size_t(8) << 20));
    need(big.raw().storage_kind() == xo::XStorageKind::Vm && reach(big) == (std::size_t(8) << 20),
         "fitted above SLOT_MAX: VM of the maximum");
    // A pool or a pinned request is refused.
    auto pinned = Buffer::try_create(256, xo::fitted(kKiB * 64).with_storage(xo::XStorage::Pinned));
    need(!pinned && pinned.error().code == xo::XErrc::invalid_argument, "fitted + Pinned refused");
    std::printf("  creation ok\n");
}

// Fills `b` (by proxies) to just under `fraction` of its reach.
void fill_to(Buffer& b, double fraction) {
    const std::size_t target = static_cast<std::size_t>(static_cast<double>(reach(b)) * fraction);
    std::uint32_t k = 0;
    while (used_of(b) + 200 < target) {
        auto it = b.root().items().emplace_back();
        need(it.valid(), "fill_to: emplace_back");
        it.id() = static_cast<std::int32_t>(k++);
        if (used_of(b) + 200 >= target) break;
    }
}

void edit_never_moves() {
    for (int fitted = 0; fitted < 2; ++fitted) {
        auto b = Buffer::create(4096, fitted ? xo::fitted(std::size_t(1) << 20) : xo::maximum_capacity(std::size_t(1) << 20));
        // Into a slot that fits 6 KiB: an 8 KiB slot.
        need(b.update([](Player& p) { p.name = str(6000, 'n'); }).has_value(), "update to 6 KiB");
        need(reach(b) == slot_for(used_of(b)), "the commit fits the slot");
        const std::size_t before = reach(b);
        const auto epoch = b.raw().epoch();
        need(b.edit([](Player& p) { p.gold += 1; }), "scalar edit");
        if (fitted) {
            need(reach(b) == before && b.raw().epoch() == epoch, "fitted: edit's entry moved the buffer");
        } else {
            need(reach(b) > before && b.raw().epoch() != epoch, "default: edit's entry did not move");
        }
    }
    // With a control block (proxies taken), the scope's slow entry: no move either.
    auto b = Buffer::create(4096, xo::fitted());
    need(b.update([](Player& p) { p.name = str(6000, 'n'); }).has_value(), "update");
    (void)b.root().gold();
    const std::size_t before = reach(b);
    need(b.edit([](Player& p) { p.gold += 1; }, 0), "edit with a block");
    need(b.edit([](Player& p) { p.gold += 2; }, 16), "edit with expected growth");
    need(reach(b) == before, "fitted: the counted scope moved the buffer");
    std::printf("  edit never moves ok\n");
}

void grows_to_the_slot_edge() {
    auto b = Buffer::create(256, xo::fitted());
    need(b.update([](Player& p) { p.name = str(3000, 'a'); }).has_value(), "update to 3 KiB");
    const std::size_t edge = reach(b);
    need(edge == slot_for(used_of(b)), "slot of the content");
    need(b.raw().get_size() < edge, "logical size below the slot's edge");
    // Inside the scope: grows past the logical size, up to the edge.
    const std::size_t room = edge - used_of(b);
    need(b.edit([&](Player& p) { p.items.push_back(Item{}); p.items.back().note = str(room / 4, 'x'); }),
         "edit grows inside the slot: " + std::string(xo::to_string(b.error())));
    need(reach(b) == edge, "still in its slot");
    // Past the edge: the operation fails and leaves nothing.
    const std::string image = image_of(b);
    need(!b.edit([&](Player& p) { p.name = str(edge, 'b'); }), "edit past the slot's edge must fail");
    // (Without exceptions the preflight answers borrowed: the room needs a move.)
    need(b.error() == xo::XErrc::out_of_storage || b.error() == xo::XErrc::borrowed,
         std::string("past the edge: ") + xo::to_string(b.error()));
    need(image_of(b) == image, "a failed in-scope growth changed bytes");
    b.clear_error();
    // The default refuses any growth inside the scope.
    auto d = Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 20));
    need(d.update([](Player& p) { p.name = str(1000, 'a'); }).has_value(), "default update");
    const bool grew = d.edit([](Player& p) { p.items.push_back(Item{}); p.items.back().note = str(4000, 'y'); });
    need(!grew, "default: in-scope growth past the payload should fail");
    std::printf("  grows to the slot edge ok (edge %zu)\n", edge);
}

void moves_to_fit() {
    // Proxies.
    auto b = Buffer::create(256, xo::fitted());
    for (int i = 0; i < 400; ++i) {
        auto it = b.root().items().emplace_back();
        need(it.valid(), "proxy emplace_back");
        it.id() = i;
        it.note() = str(40, 'p');
        need(reach(b) <= 2 * slot_for(used_of(b)) + 64, "proxy growth: slot more than twice the content");
    }
    need(b.raw().storage_kind() == xo::XStorageKind::MovableSlot, "proxies: still a slot");
    // grow().
    const std::size_t at = reach(b);
    need(b.grow(at * 3 - b.get_size()), "grow");
    need(reach(b) == slot_for(at * 3), "grow: the slot that fits");
    // Past SLOT_MAX: virtual memory.
    need(b.update([](Player& p) { p.name = str(Core::SLOT_MAX + 1000, 'v'); }).has_value(), "update past SLOT_MAX");
    need(b.raw().storage_kind() == xo::XStorageKind::Vm, "past SLOT_MAX: VM");
    // A load of the image: slot by content.
    std::string wire;
    auto small = Buffer::create(256, xo::fitted(std::size_t(64) * kKiB));
    need(small.update([](Player& p) { p.name = str(5000, 'l'); }).has_value(), "update");
    small.save_verified_into(wire);
    xo::XReceiver<xo::XLink::server_peer> rx(xo::fitted(std::size_t(64) * kKiB));
    auto loaded = rx.load<Player>(wire);
    need(loaded.has_value(), "load");
    need(fits(*loaded) && loaded->growth_policy() == xo::XGrowPolicy::Fitted, "load: fitted slot by content");
    std::printf("  moves to fit ok\n");
}

void shrinks_after_relayout() {
    auto b = Buffer::create(256, xo::fitted());
    need(b.update([](Player& p) {
        for (std::uint32_t i = 0; i < 200; ++i) p.bag[i].note = str(300, 'm');
    }).has_value(), "fill");
    const std::size_t full = reach(b);
    need(b.update([](Player& p) {
        for (std::uint32_t i = 0; i < 195; ++i) (void)p.bag.erase(i);
    }).has_value(), "erase");
    need(reach(b) == full, "an update that does not compact keeps the slot");
    auto ref = b.root();  // a proxy across the relayout
    need(b.raw().relayout<Player>().has_value(), "relayout");
    need(fits(b) && reach(b) < full / 4, "relayout under a quarter: a smaller slot (" + std::to_string(reach(b)) + ")");
    need(ref.bag().size() == 5, "a proxy after the shrink");
    // A relayout that leaves it more than a quarter full keeps the slot.
    need(b.update([](Player& p) { p.name = str(2000, 'q'); }).has_value(), "grow again");
    const std::size_t now = reach(b);
    need(b.raw().relayout<Player>().has_value(), "relayout 2");
    need(reach(b) == now, "more than a quarter full: same slot");
    std::printf("  shrinks after relayout ok (%zu -> %zu)\n", full, now);
}

// After update() commits each object fits; one scalar edit each: the
// storage stays (default buffers move to twice the slot).
void edit_after_commit() {
    for (int fitted = 0; fitted < 2; ++fitted) {
        std::vector<Buffer> all;
        std::size_t before = 0, after = 0;
        std::mt19937_64 r(11);
        for (int i = 0; i < 300; ++i) {
            all.push_back(Buffer::create(256, fitted ? xo::fitted(std::size_t(1) << 20)
                                                     : xo::maximum_capacity(std::size_t(1) << 20)));
            const std::size_t bytes = 1000 + r() % 12000;
            need(all.back().update([&](Player& p) { p.name = str(bytes, 'e'); }).has_value(), "update");
            before += all.back().raw().reserved_bytes();
        }
        for (auto& b : all) {
            need(b.edit([](Player& p) { p.gold += 1; }), "scalar edit");
            after += b.raw().reserved_bytes();
        }
        if (fitted) need(after == before, "fitted: reserved bytes changed after scalar edits");
        else need(after > before + before / 2, "default: expected the edit-entry doubling");
        std::printf("  edit after commit %-7s reserved %zu -> %zu\n", fitted ? "fitted" : "default", before, after);
    }
}

// A touches stream keeps its log when a commit moves the buffer.
void touches_across_a_move() {
    auto s = Buffer::create(256, xo::fitted());
    auto rx = Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 20));
    xo::XDeltaBaseline base(xo::XDeltaRecord::touches, 5);
    xo::XDeltaCursor cursor;
    std::string d;
    need(s.update([](Player& p) { p.name = str(500, 'a'); }).has_value(), "first");
    (void)s.save_delta_into(d, base);
    need(rx.raw().try_apply_delta_verified<Player>(d, cursor).has_value(), "apply first");
    int moved = 0;
    for (int k = 0; k < 40; ++k) {
        const auto epoch = s.raw().epoch();
        need(s.update([&](Player& p) {
            p.items.push_back(Item{});
            p.items.back().note = str(400, char('a' + k % 26));
            p.gold = k;
        }).has_value(), "update");
        const bool move = s.raw().epoch() != epoch;
        moved += move;
        const xo::XDeltaStats stats = s.save_delta_into(d, base);
        need(rx.raw().try_apply_delta_verified<Player>(d, cursor).has_value(), "apply");
        need(image_of(rx) == image_of(s), "receiver differs");
        if (move) need(!stats.key && stats.compared_bytes < used_of(s) / 2,
                       "after a commit that moved: compared " + std::to_string(stats.compared_bytes) + " of " +
                           std::to_string(used_of(s)));
    }
    need(moved >= 2, "no commit moved the buffer");
    std::printf("  touches across %d moves ok\n", moved);
}

void policy_switches() {
    auto b = Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 20));
    need(b.update([](Player& p) { p.name = str(5000, 's'); }).has_value(), "update");
    need(used_of(b) > reach(b) / 2, "more than half full");
    b.set_growth_policy(xo::XGrowPolicy::Fitted);
    const std::size_t at = reach(b);
    need(b.edit([](Player& p) { p.gold = 1; }) && reach(b) == at, "switched to Fitted: edit stays");
    b.set_growth_policy(xo::XGrowPolicy::Explicit);
    need(b.edit([](Player& p) { p.gold = 2; }) && reach(b) > at, "back to Explicit: edit's entry moves again");
    // set_maximum_capacity on a fitted buffer in a VM reservation: by content.
    auto v = Buffer::create(Core::SLOT_MAX + 1, xo::fitted(std::size_t(1) << 20));
    need(v.update([](Player& p) { p.name = str(Core::SLOT_MAX + 100, 'v'); }).has_value(), "update");
    need(v.set_maximum_capacity(std::size_t(4) << 20).has_value(), "raise");
    need(v.maximum_capacity() == (std::size_t(4) << 20) && v.raw().storage_kind() == xo::XStorageKind::Vm, "raised");
    std::printf("  policy switches ok\n");
}

// The sender outgrows the receiver's maximum: trusted links follow it.
template <xo::XLink L>
void receiver_follows(const char* name) {
    constexpr bool trusted = L != xo::XLink::from_client;
    auto snd = Buffer::create(4096, xo::maximum_capacity(std::size_t(64) << 20).with_growth(xo::XGrowPolicy::Automatic));
    for (int storage = 0; storage < 3; ++storage) {
        // 0: default slot, 1: a pinned slot of a small maximum, 2: fitted.
        Buffer held = storage == 0 ? Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 20))
                    : storage == 1 ? Buffer::create(4096, xo::maximum_capacity(std::size_t(64) * kKiB))
                                   : Buffer::create(256, xo::fitted(std::size_t(1) << 20));
        xo::XReceiver<L> rx(xo::maximum_capacity(std::size_t(1) << 20));
        xo::XDeltaBaseline base;
        xo::XDeltaCursor cursor;
        std::string d;
        int failed = 0;
        std::uint32_t k = 0;
        (void)snd.reset();
        for (int round = 0; round < 30; ++round) {
            for (int i = 0; i < 1500; ++i, ++k)
                need(snd.edit([&](Player& p) {
                    p.items.push_back(Item{});
                    p.items.back().id = static_cast<std::int32_t>(k);
                    p.items.back().note = str(16, 'r');
                }), "sender edit");
            snd.save_delta_into(d, base);
            const std::string before = image_of(held);
            xo::XStatus st;
            if constexpr (trusted) st = rx.apply_delta(held, d, cursor);
            else st = rx.template apply_delta<xo::XCheck::full>(held, d, cursor);
            if (!st) {
                ++failed;
                need(st.error().code == xo::XErrc::capacity_exceeded || st.error().code == xo::XErrc::delta_base_mismatch,
                     std::string(name) + ": unexpected " + xo::to_string(st.error().code));
                need(image_of(held) == before, std::string(name) + ": a refused delta changed the receiver");
            } else {
                need(image_of(held) == image_of(snd), std::string(name) + ": receiver differs");
            }
        }
        if (trusted) {
            need(failed == 0, std::string(name) + ": trusted receiver refused " + std::to_string(failed) + " rounds");
            need(held.maximum_capacity() >= used_of(snd), "raised maximum");
        } else {
            need(failed > 0, std::string(name) + ": the client link must keep its maximum");
        }
        // A key wire above the maximum into a buffer with storage, one
        // without, and load().
        std::string wire;
        snd.save_verified_into(wire);
        auto fresh = Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 20));
        xo::XStatus r1;
        if constexpr (trusted) r1 = rx.reload(fresh, wire);
        else r1 = rx.template reload<xo::XCheck::full>(fresh, wire);
        need(bool(r1) == trusted, std::string(name) + ": reload into a 1 MiB buffer");
        const auto count = [](Buffer& b) { return b.read([](const Player& p) { return p.items.size(); }); };
        if (trusted) need(count(fresh) == count(snd), "reload content");
        if constexpr (trusted) {
            // The full check keeps the maximum as a guard.
            auto guarded = Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 20));
            const xo::XStatus g = rx.template reload<xo::XCheck::full>(guarded, wire);
            need(!g && g.error().code == xo::XErrc::capacity_exceeded &&
                     guarded.maximum_capacity() == (std::size_t(1) << 20),
                 std::string(name) + ": the full check raised the maximum");
        }
        Buffer empty;
        xo::XStatus r2;
        if constexpr (trusted) r2 = rx.reload(empty, wire);
        else r2 = rx.template reload<xo::XCheck::full>(empty, wire);
        need(bool(r2) == trusted, std::string(name) + ": reload into a buffer without storage");
        if constexpr (trusted) {
            auto l = rx.template load<Player>(wire);
            need(l.has_value() && count(*l) == count(snd), std::string(name) + ": load");
        } else {
            auto l = rx.template load<Player, xo::XCheck::full>(wire);
            need(!l && l.error().code == xo::XErrc::capacity_exceeded, std::string(name) + ": client load refused");
        }
        std::printf("  receiver %-11s storage %d: failed rounds %d, maximum %zu\n", name, storage, failed,
                    held.maximum_capacity());
    }
}

} // namespace

int main() {
    creation();
    edit_never_moves();
    grows_to_the_slot_edge();
    moves_to_fit();
    shrinks_after_relayout();
    edit_after_commit();
    touches_across_a_move();
    policy_switches();
    receiver_follows<xo::XLink::from_server>("from_server");
    receiver_follows<xo::XLink::server_peer>("server_peer");
    receiver_follows<xo::XLink::from_client>("from_client");
    std::printf("test_fitted_storage: OK\n");
    return 0;
}
