// What a client sends can be anything. The server reads it over an untrusted link, which makes sure that reading it is safe,
// and then decides itself whether the player may do what the message says.
#include "game.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

using namespace xbuffer;

namespace {

constexpr std::size_t ORDER_LIMIT = 1024;

// The client: one buffer for all orders, which keeps its memory.
class Orders {
public:
    bool move(std::uint32_t unit, std::int32_t to_x, std::int32_t to_y, std::string& message) {
        const XStatus status = mOrder.edit([&](game::MoveOrder& order) {
            order.unit = unit;
            order.path.assign(std::array{to_x / 2, to_y / 2, to_x, to_y});
        });
        return status && mOrder.pack(message);  // the only form that servers take from players
    }

private:
    XBuffer<game::MoveOrder> mOrder{ORDER_LIMIT};
};

// The server. view() reads the message in the packet, without a copy. For an order that it keeps or passes on it calls load(),
// which also refuses whatever pack() does not write.
bool on_order(std::uint32_t players_unit, const std::string& packet) {
    static const XReceiver<XLink::untrusted> receiver(ORDER_LIMIT);
    const XView<game::MoveOrder> order = receiver.view<game::MoveOrder>(packet);
    if (!order) {
        std::printf("refused: %s\n", order.status().message());
        return false;
    }
    // The fields are numbers like those of any request: nobody has compared them with the game yet.
    if (order->unit != players_unit || order->path.empty() || order->path.size() % 2 != 0) {
        std::printf("refused: not an order of this player\n");
        return false;
    }
    std::printf("unit %u goes to %d, %d\n", order->unit, static_cast<int>(order->path[order->path.size() - 2]),
                static_cast<int>(order->path.back()));
    return true;
}

}  // namespace

int main() {
    Orders client;
    std::string packet;
    if (!client.move(17, 40, 60, packet) || !on_order(17, packet)) {
        return 1;
    }
    if (!client.move(18, 1, 1, packet) || on_order(17, packet)) {  // the unit of somebody else
        return 1;
    }
    packet.resize(packet.size() - 8);  // cut off
    return on_order(18, packet) ? 1 : 0;
}
