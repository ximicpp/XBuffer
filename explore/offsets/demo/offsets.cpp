// The demo with offsets; native.cpp is the same with XBuffer. A character moves 20,000 times between two servers, each
// changes it, and then a player gets it. Three processes, connected by sockets.
//
//     g++ -std=c++20 -O3 -DNDEBUG demo/offsets.cpp -o demo-offsets && ./demo-offsets
#include "../message.hpp"

#include "wire.hpp"

namespace game {
struct Item {
    std::int32_t count;
    off::Text name;
    off::List<float> affixes;
};
struct Quest {
    off::List<std::uint32_t> progress;
};
struct Hero {
    std::uint64_t id;
    std::uint32_t level;
    float x, y;
    off::Text name;
    off::Map<std::uint32_t, Item> bag;
    off::List<Quest> quests;
};
struct Order {   // from a player
    std::uint64_t hero;
    std::uint32_t drop;
    off::Text note;
};
}  // namespace game
OFF_RECORD(game::Item, count, name, affixes)
OFF_RECORD(game::Quest, progress)
OFF_RECORD(game::Hero, id, level, x, y, name, bag, quests)
OFF_RECORD(game::Order, hero, drop, note)

using namespace demo;
using game::Hero, game::Item, game::Order;
using off::From, off::Result;

namespace {

// ---------------------------------------------------------------- the game

void create(off::Message<Hero>& m) {
    m->id = 7;
    m->level = 1;
    m[m->name] = "Ada";
    for (std::uint32_t i = 0; i != 30; ++i) {
        Item& item = m[m->bag][1000 + i];
        item.count = 1;
        m[item.name] = i % 2 == 0 ? "Sword" : "A shield with a long name";
        m[item.affixes].assign(std::array{1.0f, float(i)});
    }
    m[m->quests].resize(5);
}

void play(off::Message<Hero>& m, std::uint32_t turn) {
    m->level += 1;
    m->x += 1.5f;
    m[m->bag][1000 + turn % 30].count += 1;

    Item& potion = m[m->bag][5000 + turn];
    potion.count = 1;
    m[potion.name] = demo::potion(turn);
    m[potion.affixes].assign(std::array{0.5f, 1.5f, 2.5f});
    m[m->bag].erase(5000 + turn - 8);

    auto progress = m[m[m->quests][turn % 5].progress];
    if (progress.size() == 10) {
        progress.clear();
    }
    progress.push_back(turn);
}

template <class M>
std::uint64_t sum_of(const M& m) {   // a message or a view
    Sum sum;
    sum.add(m->level);
    sum.add(m[m->name]);
    for (const auto [id, item] : m[m->bag]) {
        sum.add(id);
        sum.add(static_cast<std::uint64_t>(item.count));
        sum.add(m[item.name]);
        for (const float a : m[item.affixes]) {
            sum.add(static_cast<std::uint64_t>(a * 2));
        }
    }
    for (const auto& quest : m[m->quests]) {
        for (const std::uint32_t x : m[quest.progress]) {
            sum.add(x);
        }
    }
    return sum.value();
}

// ---------------------------------------------------------------- the servers

// Plays the turns of one server and gives the character away after each of them.
void serve(off::Message<Hero>& hero, const Socket& other, std::uint32_t turn, const char* name) {
    Watch watch;
    std::size_t bytes = 0;
    for (; turn < MOVES; turn += 2) {
        if (turn != 0) {
            const std::uint64_t size = other.length();
            other.read(hero.prepare(size));   // the socket writes into the memory in which the character will live
            watch.start();
            need(hero.commit<From::our_servers>(size) == Result::ok, "a character from the other server");
        } else {
            watch.start();
        }
        play(hero, turn);
        const std::string_view message = hero.bytes();   // and this memory is the message for the next server
        watch.stop();
        bytes = message.size();
        other.send(message);
    }
    std::printf("server %s   %u turns, receive + play + send %4.0f ns, message %zu bytes\n", name, MOVES / 2, watch.nanoseconds(), bytes);
}

void server_a(const Socket& b) {
    off::Message<Hero> hero;
    create(hero);
    serve(hero, b, 0, "A");
}

void server_b(const Socket& a, const Socket& player) {
    off::Message<Hero> hero;
    serve(hero, a, 1, "B");

    std::string packed;
    need(hero.pack(packed), "pack");
    player.send(packed);

    // What a player sends can be anything: everything about it is checked, first the bytes, then what they say.
    for (std::uint64_t size; (size = player.length()) != 0;) {
        std::vector<std::uint64_t> packet(size / 8 + 1);
        player.read({reinterpret_cast<char*>(packet.data()), size});
        const auto order = off::View<Order>::open<From::anyone>({reinterpret_cast<const char*>(packet.data()), size});
        off::Message<Order> kept(1024);
        if (!order) {
            std::printf("server B   an order of %llu bytes refused: its header is wrong\n", static_cast<unsigned long long>(size));
        } else if (kept.load<From::anyone>({reinterpret_cast<const char*>(packet.data()), size}) != Result::ok) {
            std::printf("server B   an order of %llu bytes refused: its content is damaged\n", static_cast<unsigned long long>(size));
        } else if (order->hero != hero->id || !hero[hero->bag].contains(order->drop)) {
            std::printf("server B   an order refused: hero %llu, item %u\n", static_cast<unsigned long long>(order->hero), order->drop);
        } else {
            hero[hero->bag].erase(order->drop);
            const std::string note(order[order->note]);
            std::printf("server B   item %u dropped: \"%s\"\n", order->drop, note.c_str());
        }
    }
    need(hero.pack(packed), "pack");
    player.send(packed);
}

// ---------------------------------------------------------------- the player

void player(const Socket& server) {
    off::Message<Hero> hero;
    std::string message = server.receive();
    need(hero.load<From::anyone>(message) == Result::ok, "the character");
    std::printf("player     %s, level %u, %zu items, %zu bytes\n", std::string(hero[hero->name]).c_str(), hero->level,
                hero[hero->bag].size(), message.size());

    off::Message<Order> order;
    order->hero = hero->id;
    order->drop = 1003;
    order[order->note] = "too heavy for me";
    need(order.pack(message), "pack");
    server.send(message);

    std::string damaged = message;
    damaged[sizeof(off::Header) + 16] ^= 64;   // the place of the note
    server.send(damaged);
    damaged = message.substr(0, message.size() - 8);
    server.send(damaged);
    order->hero = 8;   // somebody else's
    need(order.pack(message), "pack");
    server.send(message);
    server.send("");

    message = server.receive();
    need(hero.load<From::anyone>(message) == Result::ok, "the character");
    const bool fine = sum_of(std::as_const(hero)) == demo::sum_of(expected());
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
