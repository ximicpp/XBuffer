// Whole changes and content over the maximum (docs/USER_GUIDE.md section 3.7).
//
// A game server keeps one buffer per player and one per mailbox, on fitted
// storage: each sits in the slot its content needs, and a scalar edit()
// never moves it. Best practices shown here:
//   scalars   - edit(): no allocation, nothing can fail halfway;
//   several   - update(f): the changes take effect together or not at all,
//   changes     and f may return false to abort (nothing changed);
//   full      - capacity_exceeded leaves the player as it was: refuse, or
//               move what does not fit into the mailbox with
//               update(player, mailbox, f) (both or neither change), or
//               raise this object's maximum and run the change again;
//   deltas    - a commit touches exactly the words it writes, so the
//               client's delta stream follows without manual touch().
// Built with and without exceptions; nothing here throws.
#include "../xbuffer.hpp"
#include "../xbuffer_receiver.hpp"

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
XBUFFER_REGISTER_SCHEMA_NAME(Player, "example.update.Player")
XBUFFER_REGISTER_SCHEMA_NAME(Mailbox, "example.update.Mailbox")

namespace {

constexpr std::size_t kPlayerMax = 8 * 1024;    // the server's guard for one player object
constexpr std::size_t kClientMax = 64 * 1024;   // the largest player a client accepts

// Buys an item: pay and put it in the bag, both or neither.
XUpdateResult buy(XBuffer<Player>& player, std::int32_t id, std::int64_t price, const std::string& note) {
    return player.update([&](Player& p) {
        if (p.gold < price) return false;  // aborted: nothing changed
        p.gold -= price;
        Item& item = p.bag.emplace_back();
        item.id = id;
        item.count = 1;
        item.note = note;
        return true;
    });
}

std::size_t bag_size(XBuffer<Player>& b) {
    return b.read([](const Player& p) { return std::size_t(p.bag.size()); });
}

}  // namespace

int main() {
    auto player = XBuffer<Player>::create(256, fitted(kPlayerMax));
    auto mailbox = XBuffer<Mailbox>::create(256, fitted());
    {
        XUpdateResult r = player.update([](Player& p) {
            p.name = "Ada";
            p.gold = 1000;
        });
        assert(r);
        (void)r;
    }
    // The client holds a copy and follows deltas; a touches baseline needs no
    // touch() calls for update(): the commit touches what it writes.
    // The client accepts more than the server's guard, so a player whose
    // maximum the server raises still reaches it.
    XDeltaBaseline baseline(XDeltaRecord::touches);
    auto client = XBuffer<Player>::create(256, fitted(kClientMax));
    XDeltaCursor cursor;
    XReceiver<XLink::from_server> rx(fitted(kClientMax));
    std::string delta;
    auto send = [&] {
        player.save_delta_into(delta, baseline);
        if (delta.empty()) return std::size_t{0};
        const XStatus applied = rx.apply_delta(client, delta, cursor);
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

    // Several changes that belong together: update().
    XUpdateResult r = buy(player, 1, 300, "a sword");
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
    assert(r.code() == XErrc::capacity_exceeded && r.needed_bytes() > kPlayerMax);
    const std::size_t bag = bag_size(player);
    (void)bag;
    std::printf("bag full after %d more items: %s\n", bought, r.error().message.c_str());

    // Overflow: the next item goes to the mailbox, in one change of both.
    r = update(player, mailbox, [](Player& p, Mailbox& m) {
        Item& item = m.items.emplace_back();
        item.id = 99;
        item.count = 1;
        item.note = "delivered by mail";
        p.gold -= 1;
        p.mail_count += 1;
    });
    assert(r && bag_size(player) == bag);
    std::printf("overflow to the mailbox: bag %zu items, mailbox %zu, mail_count %d\n", bag_size(player),
                mailbox.read([](const Mailbox& m) { return std::size_t(m.items.size()); }),
                player.read([](const Player& p) { return int(p.mail_count); }));

    // Or raise this object's guard (an explicit choice) and run the change again.
    r = buy(player, 100, 1, std::string(200, 'y'));
    assert(r.code() == XErrc::capacity_exceeded);
    const XStatus raised = player.set_maximum_capacity(r.needed_bytes() + 1024);
    assert(raised);
    (void)raised;
    r = buy(player, 100, 1, std::string(200, 'y'));
    assert(r);
    std::printf("raised the maximum to %zu: bag %zu items\n", player.maximum_capacity(), bag_size(player));

    // The client followed every committed change.
    send();
    const auto gold = [](XBuffer<Player>& b) { return b.read([](const Player& p) { return p.gold; }); };
    assert(bag_size(client) == bag_size(player) && gold(client) == gold(player));
    std::printf("client in step: %zu items, %lld gold\n", bag_size(client), static_cast<long long>(gold(client)));
    return 0;
}
