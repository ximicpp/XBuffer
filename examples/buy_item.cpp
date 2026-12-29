// A change that is done completely or not at all: transact() puts everything back when the rules of the game say no, when the
// player would outgrow the limit, and when there is no memory.
#include "game.hpp"

#include <xbuffer/ext/transact.hpp>

#include <cstdint>
#include <cstdio>

using namespace xbuffer;

namespace {

// The content is constant here, and the writer is the way to change it: a write that nobody named does not compile.
XStatus buy(XBuffer<game::Player>& player, std::uint32_t item, std::int32_t count, std::int64_t price) {
    return transact(player, [&](const game::Player& p, XWriter& writer) {
        writer.write(p.gold) -= price * count;
        std::int32_t& bag = writer[p.items][item];
        bag += count;
        return p.gold >= 0 && bag <= 99;  // looks at the result; false puts it all back
    });
}

}  // namespace

int main() {
    XBuffer<game::Player> player(64 << 10);
    player->gold = 1000;
    const XStatus bought = buy(player, 7, 3, 300);
    const XStatus refused = buy(player, 7, 1, 300);
    std::printf("three: %s\none more: %s\n", bought.message(), refused.message());
    return bought && refused.code() == XErrc::refused && player->gold == 100 && player[player->items][7] == 3 ? 0 : 1;
}
