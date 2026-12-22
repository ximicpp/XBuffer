// The default storage (XGrowPolicy::InPlace) and the trusted receivers' maximum:
//   - a buffer starts in the slot its content needs, whatever the maximum, and
//     above SLOT_MAX in a reservation of the maximum; Automatic and Explicit
//     with a maximum of at most SLOT_MAX take a pinned slot of the whole
//     maximum;
//   - a root larger than the slot of the initial size gets one that holds it;
//   - edit()'s entry never moves the buffer, however full the slot, and the
//     scope grows it in place up to the slot's edge and on past it;
//   - proxies, grow() and loads move it to the slot that fits; a relayout
//     that leaves it under a quarter full moves it to a smaller one, one
//     inside a transaction when the transaction commits;
//   - after proxies grew each object, one scalar edit() each leaves the
//     storage as it is;
//   - set_growth_policy; set_maximum_capacity: the storage a buffer created
//     with the new maximum gets;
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
struct Wide {
    std::int64_t cells[1000]{};
    xo::XString name;
};
} // namespace fit
XBUFFER_RECORD(fit::Item, id, count, note)
XBUFFER_RECORD(fit::Wide, cells, name)
XBUFFER_RECORD(fit::Player, gold, name, items, bag)
XBUFFER_REGISTER_SCHEMA_NAME(fit::Player, "test.content.Player")

namespace {
using fit::Item;
using fit::Player;
using fit::Wide;
using Buffer = xo::XBuffer<Player>;
using Core = xo::XBufferCore;
constexpr std::size_t kKiB = 1024;

[[noreturn]] void fail(const std::string& message) {
    std::fprintf(stderr, "test_storage_by_content FAILED: %s\n", message.c_str());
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
// The root's name becomes `n` bytes of `c`, through a proxy.
bool set_name(Buffer& b, std::size_t n, char c) { return b.root().name().assign(str(n, c)); }

void creation() {
    constexpr std::size_t MiB = std::size_t(1) << 20;
    // Content-sized for every maximum.
    for (std::size_t maximum : {8 * kKiB, 16 * kKiB, 64 * kKiB, 200 * kKiB, 256 * kKiB, 64 * MiB}) {
        auto b = Buffer::create(256, xo::maximum_capacity(maximum));
        need(b.growth_policy() == xo::XGrowPolicy::InPlace, "policy");
        need(fits(b), "create: slot of " + std::to_string(reach(b)) + " for max " + std::to_string(maximum));
        need(!b.address_stable(), "a slot by content is movable");
        // Pinned: a fixed address, for every maximum.
        auto p = Buffer::create(256, xo::maximum_capacity(maximum).with_storage(xo::XStorage::Pinned));
        need(p.raw().storage_kind() == xo::XStorageKind::Vm && p.address_stable() && reach(p) == maximum, "Pinned");
    }
    for (const auto policy : {xo::XGrowPolicy::Automatic, xo::XGrowPolicy::Explicit}) {
        auto d = Buffer::create(256, xo::maximum_capacity(16 * kKiB).with_growth(policy));
        need(d.raw().storage_kind() == xo::XStorageKind::PinnedSlot && reach(d) == 16 * kKiB && d.address_stable(),
             "Automatic and Explicit with a small maximum: a pinned slot of the maximum");
    }
    // Above SLOT_MAX: a reservation of the maximum, growing in place.
    auto big = Buffer::create(Core::SLOT_MAX + 1, xo::maximum_capacity(8 * MiB));
    need(big.raw().storage_kind() == xo::XStorageKind::Vm && reach(big) == 8 * MiB, "above SLOT_MAX: VM of the maximum");
    need(set_name(big, Core::SLOT_MAX / 2, 'c'), "fill above SLOT_MAX");
    auto copy = big.try_clone();
    need(copy && copy->growth_policy() == xo::XGrowPolicy::InPlace && copy->root().name().size() == Core::SLOT_MAX / 2,
         "clone of a buffer above SLOT_MAX");
    std::printf("  creation ok\n");
}

// The slot of the initial size may not hold the root.

void wide_root() {
    using W = xo::XBuffer<Wide>;
    for (std::size_t maximum : {16 * kKiB, std::size_t(1) << 20}) {
        auto w = W::create(256, xo::maximum_capacity(maximum));
        need(w.root().name().assign("wide") && w.raw().reservation_limit() == slot_for(w.raw().arena()->used_end),
             "create with a root larger than the slot: " + std::to_string(w.raw().reservation_limit()));
        auto t = W::try_create(256, xo::maximum_capacity(maximum));
        need(t.has_value() && t->root().name().assign("wide"), "try_create with a root larger than the slot");
    }
    // Past the maximum: refused with its code.
    auto small = W::try_create(256, xo::maximum_capacity(4 * kKiB));
    need(!small && small.error().code == xo::XErrc::capacity_exceeded, "a root larger than the maximum");
    std::printf("  wide root ok\n");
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
    for (const std::size_t maximum : {64 * kKiB, std::size_t(1) << 20}) {
        auto b = Buffer::create(4096, xo::maximum_capacity(maximum));
        // Into a slot that fits 6 KiB: an 8 KiB slot.
        need(set_name(b, 6000, 'n'), "grow to 6 KiB");
        need(reach(b) == slot_for(used_of(b)), "the growth fits the slot");
        const std::size_t before = reach(b);
        const auto epoch = b.raw().epoch();
        need(b.edit([](Player& p) { p.gold += 1; }), "scalar edit");
        need(reach(b) == before && b.raw().epoch() == epoch, "edit's entry moved the buffer");
    }
    // With a control block (proxies taken), the scope's slow entry: no move either.
    auto b = Buffer::create(4096);
    need(set_name(b, 6000, 'n'), "grow");
    (void)b.root().gold();
    const std::size_t before = reach(b);
    need(b.edit([](Player& p) { p.gold += 1; }, 0), "edit with a block");
    need(b.edit([](Player& p) { p.gold += 2; }, 16), "edit with expected growth");
    need(reach(b) == before, "the counted scope moved the buffer");
    std::printf("  edit never moves ok\n");
}

void grows_to_the_slot_edge() {
    auto b = Buffer::create(256);
    need(set_name(b, 3000, 'a'), "grow to 3 KiB");
    const std::size_t edge = reach(b);
    need(edge == slot_for(used_of(b)), "slot of the content");
    need(b.raw().get_size() < edge, "logical size below the slot's edge");
    // Inside the scope: grows past the logical size, up to the edge.
    const std::size_t room = edge - used_of(b);
    need(b.edit([&](Player& p) { p.items.push_back(Item{}); p.items.back().note = str(room / 4, 'x'); }),
         "edit grows inside the slot: " + std::string(xo::to_string(b.error())));
    need(reach(b) == edge, "still in its slot");
    // Past the edge: the scope goes on, and its end leaves the content in the
    // slot that fits.
    need(b.edit([&](Player& p) {
        std::int64_t& gold = p.gold;
        p.name = str(edge, 'b');
        gold = 7;
    }), "edit past the slot's edge: " + std::string(xo::to_string(b.error())));
    need(b.plain_root().name.size() == edge && b.plain_root().gold == 7, "the content past the edge");
    need(reach(b) == slot_for(used_of(b)), "past the edge: the slot that fits");
    // Explicit refuses any growth inside the scope.
    auto d = Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 20).with_growth(xo::XGrowPolicy::Explicit));
    need(set_name(d, 1000, 'a'), "Explicit grow");
    const std::size_t at = reach(d);
    need(!d.edit([](Player& p) { p.items.push_back(Item{}); p.items.back().note = str(4000, 'y'); }) && reach(d) == at,
         "in-scope growth past the payload: Explicit fails");
    std::printf("  grows to the slot edge ok (edge %zu)\n", edge);
}

void moves_to_fit() {
    // Proxies.
    auto b = Buffer::create(256);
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
    need(set_name(b, Core::SLOT_MAX + 1000, 'v'), "grow past SLOT_MAX");
    need(b.raw().storage_kind() == xo::XStorageKind::Vm, "past SLOT_MAX: VM");
    // A load of the image: slot by content.
    std::string wire;
    auto small = Buffer::create(256, xo::maximum_capacity(64 * kKiB));
    need(set_name(small, 5000, 'l'), "grow");
    small.save_verified_into(wire);
    xo::XReceiver<xo::XLink::server_peer> rx(xo::maximum_capacity(64 * kKiB));
    auto loaded = rx.load<Player>(wire);
    need(loaded.has_value(), "load");
    need(fits(*loaded), "load: a slot by content");
    auto copy = loaded->clone();
    need(fits(copy) && copy.maximum_capacity() == 64 * kKiB, "clone: a slot by content");
    std::printf("  moves to fit ok\n");
}

void shrinks_after_relayout() {
    auto b = Buffer::create(256);
    for (std::uint32_t i = 0; i < 200; ++i) need(b.root().bag()[i].note().assign(str(300, 'm')), "fill");
    const std::size_t full = reach(b);
    for (std::uint32_t i = 0; i < 195; ++i) need(b.root().bag().erase(i), "erase");
    need(reach(b) == full, "erasing keeps the slot");
    auto ref = b.root();  // a proxy across the relayout
    need(b.raw().relayout<Player>().has_value(), "relayout");
    need(fits(b) && reach(b) < full / 4, "relayout under a quarter: a smaller slot (" + std::to_string(reach(b)) + ")");
    need(ref.bag().size() == 5, "a proxy after the shrink");
    // A relayout that leaves it more than a quarter full keeps the slot.
    need(set_name(b, 2000, 'q'), "grow again");
    const std::size_t now = reach(b);
    need(b.raw().relayout<Player>().has_value(), "relayout 2");
    need(reach(b) == now, "more than a quarter full: same slot");
    // The proxies' own relayout at the maximum refits too, in a transaction
    // at its commit.
    for (int in_tx = 0; in_tx < 2; ++in_tx) {
        auto t = Buffer::create(256, xo::maximum_capacity(16 * kKiB));
        // Holes of 504 bytes and less than 3,000 at the end.
        std::uint32_t n = 0;
        while (used_of(t) + 2500 < 16 * kKiB) need(t.root().bag()[n++].note().assign(str(500, 'm')), "fill");
        for (std::uint32_t i = 0; i < n; ++i) need(t.root().bag().erase(i), "erase");
        const std::size_t whole = reach(t);
        need(whole == slot_for(9 * kKiB), "in the 16 KiB slot");
        const auto write = [](auto root) { return root.name().assign(str(3000, 't')); };
        need(in_tx ? bool(t.transact(write)) : write(t.root()), "a write that takes a relayout");
        need(t.root().name().size() == 3000 && fits(t) && reach(t) < whole, "a smaller slot after it");
    }
    std::printf("  shrinks after relayout ok (%zu -> %zu)\n", full, now);
}

// Proxies grow each object; one scalar edit each: the storage stays.
void edit_after_commit() {
    for (const std::size_t maximum : {64 * kKiB, std::size_t(1) << 20}) {
        std::vector<Buffer> all;
        std::size_t before = 0, after = 0;
        std::mt19937_64 r(11);
        for (int i = 0; i < 300; ++i) {
            all.push_back(Buffer::create(256, xo::maximum_capacity(maximum)));
            const std::size_t bytes = 1000 + r() % 12000;
            need(set_name(all.back(), bytes, 'e'), "proxy growth");
            before += all.back().raw().reserved_bytes();
        }
        for (auto& b : all) {
            need(b.edit([](Player& p) { p.gold += 1; }), "scalar edit");
            after += b.raw().reserved_bytes();
        }
        need(after == before, "reserved bytes changed after scalar edits");
        std::printf("  edit after commit, maximum %zu: reserved %zu -> %zu\n", maximum, before, after);
    }
}

void policy_switches() {
    constexpr std::size_t MiB = std::size_t(1) << 20;
    // To Automatic: storage of the whole maximum, a pinned slot when one
    // holds it.
    for (const std::size_t maximum : {64 * kKiB, MiB}) {
        auto b = Buffer::create(4096, xo::maximum_capacity(maximum));
        need(set_name(b, 5000, 's'), "grow");
        b.set_growth_policy(xo::XGrowPolicy::Automatic);
        need(b.address_stable() && reach(b) == maximum && b.root().name().size() == 5000, "switched to Automatic");
        need(b.raw().storage_kind() == (maximum <= Core::SLOT_MAX ? xo::XStorageKind::PinnedSlot : xo::XStorageKind::Vm),
             "Automatic: the kind of storage");
    }
    // set_maximum_capacity: the storage a buffer created with the new maximum
    // gets. A VM reservation stays one while the content needs it.
    auto v = Buffer::create(Core::SLOT_MAX + 1, xo::maximum_capacity(MiB));
    need(set_name(v, Core::SLOT_MAX + 100, 'v'), "grow");
    need(v.set_maximum_capacity(4 * MiB).has_value(), "raise");
    need(v.maximum_capacity() == 4 * MiB && v.raw().storage_kind() == xo::XStorageKind::Vm && reach(v) == 4 * MiB, "raised");
    // Pinned and Automatic: the whole new maximum; Explicit, past SLOT_MAX: by
    // content.
    auto p = Buffer::create(256, xo::maximum_capacity(16 * kKiB).with_storage(xo::XStorage::Pinned));
    need(p.set_maximum_capacity(MiB).has_value() && p.address_stable() && reach(p) == MiB, "Pinned raised");
    auto a = Buffer::create(256, xo::maximum_capacity(16 * kKiB).with_growth(xo::XGrowPolicy::Automatic));
    need(a.set_maximum_capacity(64 * kKiB).has_value() && reach(a) == 64 * kKiB, "Automatic raised");
    need(a.set_maximum_capacity(MiB).has_value() && a.address_stable() && reach(a) == MiB, "Automatic raised past SLOT_MAX");
    auto e = Buffer::create(256, xo::maximum_capacity(16 * kKiB).with_growth(xo::XGrowPolicy::Explicit));
    need(e.set_maximum_capacity(MiB).has_value() && fits(e), "Explicit raised past SLOT_MAX");
    // Movable: nothing moves until the content grows.
    auto m = Buffer::create(256, xo::maximum_capacity(16 * kKiB));
    const auto epoch = m.raw().epoch();
    need(m.set_maximum_capacity(MiB).has_value() && m.raw().epoch() == epoch, "a movable slot stays");
    need(set_name(m, 100000, 'm') && fits(m), "and grows to the new maximum");
    std::printf("  policy switches ok\n");
}

// The sender outgrows the receiver's maximum: trusted links follow it.
template <xo::XLink L>
void receiver_follows(const char* name) {
    constexpr bool trusted = L != xo::XLink::from_client;
    auto snd = Buffer::create(4096, xo::maximum_capacity(std::size_t(64) << 20).with_growth(xo::XGrowPolicy::Automatic));
    for (int storage = 0; storage < 3; ++storage) {
        // 0: the default, 1: a small maximum, 2: a pinned slot of one.
        const auto small = xo::maximum_capacity(64 * kKiB);
        Buffer held = storage == 0 ? Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 20))
                    : storage == 1 ? Buffer::create(4096, small)
                                   : Buffer::create(4096, small.with_growth(xo::XGrowPolicy::Automatic));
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
    wide_root();
    edit_never_moves();
    grows_to_the_slot_edge();
    moves_to_fit();
    shrinks_after_relayout();
    edit_after_commit();
    policy_switches();
    receiver_follows<xo::XLink::from_server>("from_server");
    receiver_follows<xo::XLink::server_peer>("server_peer");
    receiver_follows<xo::XLink::from_client>("from_client");
    std::printf("test_storage_by_content: OK\n");
    return 0;
}
