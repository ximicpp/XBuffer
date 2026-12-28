// A change that is done completely or not at all: transact() puts everything back when the rules of the game say no, when the
// player would outgrow the limit, and when there is no memory.
#include "game.hpp"

#include <xbuffer/ext/transact.hpp>

#include <cstdint>
#include <cstdio>

using namespace xbuffer;

namespace {

// The content is const here, and the writer is the way to change it: so a write that nobody named does not compile.
XStatus buy(XBuffer<game::Player>& player, std::uint32_t item, std::int32_t count, std::int64_t price) {
    return transact(player, [&](const game::Player& p, XWriter& writer) {
        writer.write(p.gold) -= price * count;
        writer.entry(p.items, item) += count;
        return p.gold >= 0 && p.items.find(item)->second <= 99;  // looks at the result; false puts it all back
    });
}

}  // namespace

int main() {
    XBuffer<game::Player> player(64 << 10);
    const XStatus filled = player.edit([](game::Player& p) { p.gold = 1000; });
    const XStatus bought = buy(player, 7, 3, 300);
    const XStatus refused = buy(player, 7, 1, 300);
    std::printf("three: %s\none more: %s\n", bought.message(), refused.message());
    return player.read([&](const game::Player& p) {
        return filled && bought && refused.code() == XErrc::refused && p.gold == 100 && p.items.find(7)->second == 3 ? 0 : 1;
    });
}
