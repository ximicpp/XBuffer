// Several changes as one, and content over the maximum (docs/USER_GUIDE.md
// section 3.7; experimental, since 2.3.0).
//
// A game server keeps one buffer per player and one per mailbox: each sits in
// the slot its content needs, and a scalar edit() never moves it. Best
// practices shown here:
//   scalars   - edit(): no allocation, nothing can fail halfway;
//   several   - transact(f): the proxy writes in f stay together or none
//   changes     does, and f may return false to roll back;
//   full      - capacity_exceeded leaves the player as it was: refuse, or
//               put what does not fit into the mailbox (its own transaction
//               first, then the player's scalars, which cannot fail), or
//               raise this object's maximum and run the change again;
//   deltas    - a commit touches the blocks it wrote, so the client's delta
//               stream follows without touch() calls.
// Built with and without exceptions; nothing here throws.
#include "../xbuffer.hpp"
#include "../xbuffer_receiver.hpp"
#include "../contrib/delta/xbuffer_delta.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>

using namespace xbuffer;

struct Item {
    std::int32_t id{};
    std::int32_t count{};
    XString note;
};
struct Player {
    std::int64_t gold{};
    std::int32_t mail_count{};
    XString name;
    XVector<Item> bag;
};
struct Mailbox {
    XVector<Item> items;
};
XBUFFER_RECORD(Item, id, count, note)
XBUFFER_RECORD(Player, gold, mail_count, name, bag)
XBUFFER_RECORD(Mailbox, items)
XBUFFER_REGISTER_SCHEMA_NAME(Player, "example.transact.Player")
XBUFFER_REGISTER_SCHEMA_NAME(Mailbox, "example.transact.Mailbox")

namespace {

constexpr std::size_t kPlayerMax = 8 * 1024;    // the server's guard for one player object
constexpr std::size_t kClientMax = 64 * 1024;   // the largest player a client accepts

// Fills `item` through its proxy (an element's proxy type names its path).
template <class ItemRef>
void put(ItemRef item, std::int32_t id, const std::string& note) {
    item.id() = id;
    item.count() = 1;
    item.note().assign(note);
}

// Buys an item: pay and put it in the bag, both or neither.
XStatus buy(XBuffer<Player>& player, std::int32_t id, std::int64_t price, const std::string& note) {
    return player.transact([&](XRef<Player> p) {
        if (p.gold().get() < price) return false;  // aborted: nothing changed
        p.gold() -= price;
        put(p.bag().emplace_back(), id, note);     // may fail at the maximum: all rolls back
        return true;
    });
}

std::size_t bag_size(XBuffer<Player>& b) { return b.root().bag().size(); }

}  // namespace

int main() {
    auto player = XBuffer<Player>::create(256, maximum_capacity(kPlayerMax));
    auto mailbox = XBuffer<Mailbox>::create(256);
    {
        const XStatus st = player.transact([](XRef<Player> p) {
            p.name().assign(std::string("Ada"));
            p.gold() = 1000;
        });
        assert(st);
        (void)st;
    }
    // The client holds a copy and follows deltas; a touches baseline needs no
    // touch() calls for transact(): the commit touches what it wrote.
    // The client accepts more than the server's guard, so a player whose
    // maximum the server raises still reaches it.
    XDeltaBaseline baseline(XDeltaRecord::touches);
    auto client = XBuffer<Player>::create(256, maximum_capacity(kClientMax));
    XDeltaCursor cursor;
    XReceiver<XLink::from_server> rx(maximum_capacity(kClientMax));
    std::string delta;
    auto send = [&] {
        const auto sent = try_save_delta_into(player, delta, baseline);
        assert(sent);
        (void)sent;
        if (delta.empty()) return std::size_t{0};
        const XStatus applied = apply_delta(rx, client, delta, cursor);
        assert(applied);
        (void)applied;
        return delta.size();
    };
    send();

    // Scalars: edit() (touch() what it writes, for the delta).
    const bool edited = player.edit([&](Player& p) {
        p.gold += 50;
        player.touch(p.gold);
    });
    assert(edited);
    (void)edited;
    std::printf("scalar edit: delta %zu bytes\n", send());

    // Several changes that belong together: transact().
    XStatus r = buy(player, 1, 300, "a sword");
    assert(r);
    r = buy(player, 2, 5000, "a castle");  // too expensive
    assert(r.code() == XErrc::aborted && bag_size(player) == 1);
    std::printf("bought 1 item, refused 1: delta %zu bytes\n", send());

    // Fill the bag until the player object reaches its guard.
    int bought = 0;
    for (std::int32_t id = 10;; ++id) {
        r = buy(player, id, 1, std::string(200, 'x'));
        if (!r) break;
        ++bought;
    }
    assert(r.code() == XErrc::capacity_exceeded && player.ok());
    const std::size_t bag = bag_size(player);
    std::printf("bag full after %d more items: %s\n", bought, r.error().message.c_str());

    // Overflow: the next item goes to the mailbox. Two buffers are two
    // transactions, not one: the one that can fail (the mailbox grows) goes
    // first; the player's scalars cannot fail after it.
    r = mailbox.transact([](XRef<Mailbox> m) { put(m.items().emplace_back(), 99, "delivered by mail"); });
    assert(r);
    r = player.transact([](XRef<Player> p) {
        p.gold() -= 1;
        p.mail_count() += 1;
    });
    assert(r && bag_size(player) == bag);
    std::printf("overflow to the mailbox: bag %zu items, mailbox %zu, mail_count %d\n", bag_size(player),
                std::size_t(mailbox.root().items().size()), int(player.root().mail_count().get()));

    // Or raise this object's guard (an explicit choice) and run the change again.
    r = buy(player, 100, 1, std::string(200, 'y'));
    assert(r.code() == XErrc::capacity_exceeded);
    const XStatus raised = player.set_maximum_capacity(player.maximum_capacity() * 2);
    assert(raised);
    (void)raised;
    r = buy(player, 100, 1, std::string(200, 'y'));
    assert(r);
    std::printf("raised the maximum to %zu: bag %zu items\n", player.maximum_capacity(), bag_size(player));

    // The client followed every committed change.
    send();
    assert(bag_size(client) == bag_size(player) && client.root().gold().get() == player.root().gold().get());
    std::printf("client in step: %zu items, %lld gold\n", bag_size(client),
                static_cast<long long>(client.root().gold().get()));
    return 0;
}
