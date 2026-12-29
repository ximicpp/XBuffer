// The demo with XBuffer; offsets.cpp is the same with offsets. A character moves 20,000 times between two servers, each
// changes it, and then a player gets it. Three processes, connected by sockets.
//
//     g++ -std=c++20 -O3 -DNDEBUG -I../../include demo/native.cpp -o demo-native && ./demo-native
#include "wire.hpp"

#include <xbuffer/xbuffer.hpp>

#include <array>

namespace game {
struct Item {
    std::int32_t count;
    xbuffer::XString name;
    xbuffer::XVector<float> affixes;
};
struct Quest {
    xbuffer::XVector<std::uint32_t> progress;
};
struct Hero {
    std::uint64_t id;
    std::uint32_t level;
    float x, y;
    xbuffer::XString name;
    xbuffer::XMap<std::uint32_t, Item> bag;
    xbuffer::XVector<Quest> quests;
};
struct Order {   // from a player
    std::uint64_t hero;
    std::uint32_t drop;
    xbuffer::XString note;
};
}  // namespace game
XBUFFER_RECORD(game::Item, count, name, affixes)
XBUFFER_RECORD(game::Quest, progress)
XBUFFER_RECORD(game::Hero, id, level, x, y, name, bag, quests)
XBUFFER_RECORD(game::Order, hero, drop, note)
XBUFFER_CLIENT_MESSAGE(game::Hero, "demo.Hero")
XBUFFER_CLIENT_MESSAGE(game::Order, "demo.Order")

using namespace demo;
using namespace xbuffer;
using game::Hero, game::Item, game::Order;

namespace {

const XReceiver<XLink::trusted> from_servers(1 << 20);
const XReceiver<XLink::untrusted> from_anyone(1 << 20);

// ---------------------------------------------------------------- the game

void create(Hero& h) {
    h.id = 7;
    h.level = 1;
    h.name = "Ada";
    for (std::uint32_t i = 0; i != 30; ++i) {
        Item& item = h.bag[1000 + i];
        item.count = 1;
        item.name = i % 2 == 0 ? "Sword" : "A shield with a long name";
        item.affixes.assign(std::array{1.0f, float(i)});
    }
    h.quests.resize(5);
}

void play(Hero& h, std::uint32_t turn) {
    h.level += 1;
    h.x += 1.5f;
    h.bag[1000 + turn % 30].count += 1;

    Item& potion = h.bag[5000 + turn];
    potion.count = 1;
    potion.name = demo::potion(turn);
    potion.affixes.assign(std::array{0.5f, 1.5f, 2.5f});
    h.bag.erase(5000 + turn - 8);

    auto& progress = h.quests[turn % 5].progress;
    if (progress.size() == 10) {
        progress.clear();
    }
    progress.push_back(turn);
}

std::uint64_t sum_of(const Hero& h) {
    Sum sum;
    sum.add(h.level);
    sum.add(std::string_view(h.name));
    for (const auto& [id, item] : h.bag) {
        sum.add(id);
        sum.add(static_cast<std::uint64_t>(item.count));
        sum.add(std::string_view(item.name));
        for (const float a : item.affixes) {
            sum.add(static_cast<std::uint64_t>(a * 2));
        }
    }
    for (const auto& quest : h.quests) {
        for (const std::uint32_t x : quest.progress) {
            sum.add(x);
        }
    }
    return sum.value();
}

// ---------------------------------------------------------------- the servers

// Plays the turns of one server and gives the character away after each of them.
void serve(XBuffer<Hero>& hero, const Socket& other, std::uint32_t turn, const char* name) {
    Watch watch;
    std::size_t bytes = 0;
    XBuffer<Hero> memory;
    for (; turn < MOVES; turn += 2) {
        if (turn != 0) {
            const std::uint64_t size = other.length();
            XIncoming<Hero> incoming = from_servers.prepare(memory, size);
            need(bool(incoming), "memory");
            other.read({reinterpret_cast<char*>(incoming.data()), size});   // into the memory in which the character will live
            watch.start();
            need(bool(incoming.commit(hero)), "a character from the other server");
        } else {
            watch.start();
        }
        need(bool(hero.edit([&](Hero& h) { play(h, turn); })), "edit");
        const XWire message = hero.borrow();   // and this memory is the message for the next server
        watch.stop();
        bytes = message.size();
        other.send({reinterpret_cast<const char*>(message.data()), message.size()});
    }
    std::printf("server %s   %u turns, receive + play + send %4.0f ns, message %zu bytes\n", name, MOVES / 2, watch.nanoseconds(), bytes);
}

void server_a(const Socket& b) {
    XBuffer<Hero> hero;
    need(bool(hero.edit([](Hero& h) { create(h); })), "edit");
    serve(hero, b, 0, "A");
}

void server_b(const Socket& a, const Socket& player) {
    XBuffer<Hero> hero;
    serve(hero, a, 1, "B");

    std::string packed;
    need(bool(hero.pack(packed)), "pack");
    player.send(packed);

    // What a player sends can be anything: everything about it is checked, first the bytes, then what they say.
    for (std::uint64_t size; (size = player.length()) != 0;) {
        std::vector<std::uint64_t> packet(size / 8 + 1);
        player.read({reinterpret_cast<char*>(packet.data()), size});
        XBuffer<Order> order(1024);
        const XStatus status = from_anyone.load(order, std::string_view(reinterpret_cast<const char*>(packet.data()), size));
        if (!status) {
            std::printf("server B   an order of %llu bytes refused: %s\n", static_cast<unsigned long long>(size), status.message());
            continue;
        }
        const XStatus dropped = hero.edit([&](Hero& h) {
            order.read([&](const Order& o) {
                if (o.hero != h.id || h.bag.erase(o.drop) == 0) {
                    std::printf("server B   an order refused: hero %llu, item %u\n", static_cast<unsigned long long>(o.hero), o.drop);
                } else {
                    std::printf("server B   item %u dropped: \"%s\"\n", o.drop, o.note.c_str());
                }
            });
        });
        need(bool(dropped), "edit");
    }
    need(bool(hero.pack(packed)), "pack");
    player.send(packed);
}

// ---------------------------------------------------------------- the player

void player(const Socket& server) {
    XBuffer<Hero> hero;
    std::string message = server.receive();
    need(bool(from_anyone.load(hero, message)), "the character");
    const std::uint64_t id = hero.read([&](const Hero& h) {
        std::printf("player     %s, level %u, %u items, %zu bytes\n", h.name.c_str(), h.level, h.bag.size(), message.size());
        return h.id;
    });

    XBuffer<Order> order;
    need(bool(order.edit([&](Order& o) {
        o.hero = id;
        o.drop = 1003;
        o.note = "too heavy for me";
    })) && order.pack(message), "the order");
    server.send(message);

    std::string damaged = message;
    damaged[message.size() - 24 - 8] ^= 64;   // the place of the note
    server.send(damaged);
    damaged = message.substr(0, message.size() - 8);
    server.send(damaged);
    need(bool(order.edit([](Order& o) { o.hero = 8; })) && order.pack(message), "the order");   // somebody else's
    server.send(message);
    server.send("");

    message = server.receive();
    need(bool(from_anyone.load(hero, message)), "the character");
    const bool fine = hero.read([](const Hero& h) { return sum_of(h); }) == demo::sum_of(expected());
    std::printf("player     after %u moves the character is %s\n", MOVES, fine ? "exactly what it has to be" : "WRONG");
    need(fine, "the content");
}

}  // namespace

int main() {
    Connection servers, client;
    const pid_t a = process([&] { server_a(servers.left); });
    const pid_t b = process([&] { server_b(servers.right, client.left); });
    const pid_t p = process([&] { player(client.right); });
    return finish({a, b, p});
}
