// A message is a C++ struct that lies in one piece of memory. Fill it, send its bytes, read and change it at the other end.
#include <xbuffer/xbuffer.hpp>

#include <cstdint>
#include <cstdio>
#include <string>

struct Item {
    std::uint32_t id;
    std::int32_t count;
    xbuffer::XString name;
};
struct Player {
    std::uint64_t id;
    std::int32_t level = 1;
    xbuffer::XString name;
    xbuffer::XVector<Item> bag;
    xbuffer::XMap<std::uint32_t, std::int64_t> currencies;
};
XBUFFER_RECORD(Item, id, count, name)                         // the fields of every record, in their order
XBUFFER_RECORD(Player, id, level, name, bag, currencies)
XBUFFER_CLIENT_MESSAGE(Player, "example.Player")              // the name that both ends know the message by

int main() {
    // The sender. edit() hands out the struct itself; its containers grow inside the buffer.
    xbuffer::XBuffer<Player> player;
    xbuffer::XStatus status = player.edit([](Player& p) {
        p.id = 7;
        p.name = "Alice";
        p.currencies[1] = 250;
        Item& sword = p.bag.emplace_back();
        sword.id = 100;
        sword.count = 1;
        sword.name = "wooden sword";
    });
    std::string message;
    if (!status || !player.pack(message)) {
        return 1;
    }

    // The receiver: another process, another compiler, a phone. The limit is the largest message that it takes.
    const xbuffer::XReceiver<xbuffer::XLink::untrusted> receiver(64 << 10);
    xbuffer::XBuffer<Player> received;
    status = receiver.load(received, message);
    if (!status) {
        std::fprintf(stderr, "refused: %s\n", status.message());
        return 1;
    }
    status = received.edit([](Player& p) { p.level += 1; });  // it is an object right away, not only something to read
    return received.read([&](const Player& p) {
        std::printf("%s, level %d, carries a %s: %zu bytes\n", p.name.c_str(), static_cast<int>(p.level), p.bag[0].name.c_str(),
                    message.size());
        return status && p.level == 2 && p.currencies.contains(1) ? 0 : 1;
    });
}
