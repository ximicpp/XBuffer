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
    std::uint32_t guild;
    xbuffer::XString name;
    xbuffer::XVector<Item> bag;
    xbuffer::XMap<std::uint32_t, std::int64_t> currencies;
};
XBUFFER_RECORD(Item, id, count, name)                            // the fields of every record, in their order
XBUFFER_RECORD(Player, id, level, guild, name, bag, currencies)
XBUFFER_CLIENT_MESSAGE(Player, "example.Player")                 // the name that both ends know the message by

int main() {
    // The sender. A buffer leads to the struct itself. What lies in its strings, lists and maps is somewhere else in the
    // message, so these are reached through the buffer: player[...].
    xbuffer::XBuffer<Player> player;
    player->id = 7;
    player[player->name] = "Alice";
    player[player->currencies][1] = 250;
    Item& sword = player[player->bag].emplace_back();
    sword.id = 100;
    sword.count = 1;
    player[sword.name] = "wooden sword";
    std::string message;
    if (!player.pack(message)) {
        return 1;
    }

    // The receiver: another process, another compiler, a phone. The limit is the largest message that it takes.
    const xbuffer::XReceiver<xbuffer::XLink::untrusted> receiver(64 << 10);
    xbuffer::XBuffer<Player> received;
    const xbuffer::XStatus status = receiver.load(received, message);
    if (!status) {
        std::fprintf(stderr, "refused: %s\n", status.message());
        return 1;
    }
    received->level += 1;  // it is an object right away, not only something to read
    const std::string name(received[received->name]), item(received[received[received->bag][0].name]);
    std::printf("%s, level %d, carries a %s: %zu bytes\n", name.c_str(), static_cast<int>(received->level), item.c_str(),
                message.size());
    return received->level == 2 && received[received->currencies].contains(1) ? 0 : 1;
}
