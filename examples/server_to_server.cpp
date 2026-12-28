// A player moves to another server, which goes on changing it. Between servers the image is sent, the memory of the buffer as
// it is: borrow() makes no copy, and at the other end the message arrives in the memory in which it stays.
#include "game.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace xbuffer;

namespace {

constexpr std::size_t PLAYER_LIMIT = 256 << 10;
// Clearly more than the limit of a player: one that has just outgrown it can still move.
constexpr std::size_t LINK_LIMIT = 1 << 20;

// Stands for a TCP connection: the bytes come in pieces of any size.
class Connection {
public:
    void send(const void* bytes, std::size_t size) {
        const auto* const first = static_cast<const std::byte*>(bytes);
        mBytes.insert(mBytes.end(), first, first + size);
    }
    bool receive(void* to, std::size_t size) {
        for (auto* at = static_cast<std::byte*>(to); size != 0;) {
            const std::size_t piece = std::min({size, mBytes.size() - mAt, std::size_t{100}});
            if (piece == 0) {
                return false;  // closed
            }
            std::memcpy(at, mBytes.data() + mAt, piece);
            at += piece;
            size -= piece;
            mAt += piece;
        }
        return true;
    }

private:
    std::vector<std::byte> mBytes;
    std::size_t mAt = 0;
};

// The length of a message is the business of the program. Here it goes in front, in 4 bytes.
bool send_player(Connection& to, XBuffer<game::Player>& player) {
    const XWire wire = player.borrow();
    if (!wire) {
        return false;
    }
    const auto size = static_cast<std::uint32_t>(wire.size());
    to.send(&size, sizeof(size));
    to.send(wire.data(), wire.size());  // valid until the player changes
    return true;
}

bool receive_player(Connection& from, XBuffer<game::Player>& player) {
    static const XReceiver<XLink::trusted> receiver(LINK_LIMIT);
    std::uint32_t size = 0;
    if (!from.receive(&size, sizeof(size))) {
        return false;
    }
    XBuffer<game::Player> memory;  // a program with many messages keeps one of these and uses its memory again
    XIncoming<game::Player> incoming = receiver.prepare(memory, size);
    if (!incoming || !from.receive(incoming.data(), size)) {
        return false;
    }
    return bool(incoming.commit(player));  // if it is refused, the player is as before
}

}  // namespace

int main() {
    XBuffer<game::Player> here(PLAYER_LIMIT);
    XStatus status = here.edit([](game::Player& p) {
        p.id = 1001;
        p.gold = 500;
        p.name = "Alice";
        for (std::uint32_t i = 0; i != 40; ++i) {
            game::Hero& hero = p.heroes.emplace_back();
            hero.id = i;
            hero.skills.assign(std::array{i, i + 1, i + 2});
        }
    });

    Connection link;
    XBuffer<game::Player> there(PLAYER_LIMIT);
    if (!status || !send_player(link, here) || !receive_player(link, there)) {
        return 1;
    }
    status = there.edit([](game::Player& p) {
        p.gold += 100;
        p.heroes[3].skills.push_back(99);
    });
    return there.read([&](const game::Player& p) {
        std::printf("%s arrived with %u heroes and has %lld gold\n", p.name.c_str(), p.heroes.size(),
                    static_cast<long long>(p.gold));
        return status && p.heroes.size() == 40 && p.gold == 600 && p.heroes[3].skills.back() == 99 ? 0 : 1;
    });
}
