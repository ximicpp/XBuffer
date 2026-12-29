// A player in storage, and a later version of the game that has two more fields. Old saves are read as they are, and the old
// version still reads what the new one saves.
#include "game.hpp"

#include <xbuffer/ext/evolution.hpp>

#include <cstdint>
#include <cstdio>
#include <string>

using namespace xbuffer;

// Version 2 of game::Player. Its new fields take bytes that version 1 kept free; everything before them is as it was.
namespace game::v2 {
struct Player {
    std::uint64_t id;
    std::int64_t gold;
    std::int32_t level = 1;
    XString name;
    XVector<Hero> heroes;
    XMap<std::uint32_t, std::int32_t> items;
    std::int32_t vip_level;  // 0 in an old save: choose fields for which 0 means "not set"
    std::uint32_t guild;
    XSpare<12> spare;
};
}  // namespace game::v2
XBUFFER_RECORD(game::v2::Player, id, gold, level, name, heroes, items, vip_level, guild, spare)
XBUFFER_EVOLVES(game::v2::Player, game::Player)  // does not compile if version 1 could not read it
XBUFFER_MESSAGE(game::v2::Player, "game.Player")

namespace {

// Files and databases that only our own programs write are a trusted link. A file on the computer of a player is not:
// there it is XLink::untrusted.
const XReceiver<XLink::trusted> STORAGE(1 << 20);

}  // namespace

int main() {
    XBuffer<game::Player> old_player(64 << 10);
    old_player->id = 1001;
    old_player[old_player->name] = "Alice";
    old_player[old_player->items][7] = 3;
    // pack() writes the smallest form, and the same bytes for the same content. A checksum is the business of the program, if
    // its storage has none.
    std::string save;
    if (!old_player.pack(save)) {
        return 1;
    }

    XBuffer<game::v2::Player> player(64 << 10);
    if (const XStatus status = STORAGE.load(player, save); !status) {
        std::fprintf(stderr, "%s\n", status.message());
        return 1;
    }
    player->guild = player->vip_level == 0 ? 12 : 0;
    if (!player.pack(save) || !STORAGE.load(old_player, save)) {
        return 1;
    }
    // The old version keeps the fields that it does not know when it changes the player and saves it again.
    old_player->gold = 50;
    if (!old_player.pack(save) || !STORAGE.load(player, save)) {
        return 1;
    }
    const std::string name(player[player->name]);
    std::printf("%s has %lld gold and is in guild %u\n", name.c_str(), static_cast<long long>(player->gold), player->guild);
    return player->gold == 50 && player->guild == 12 && player[player->items][7] == 3 ? 0 : 1;
}
