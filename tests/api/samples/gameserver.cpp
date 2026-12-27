// demo/gameserver on the new interface: its schema with two versions of the player, the rules that change a player and its
// city, storage, migration between nodes, and the link to the client. It is compiled, not linked.
#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/evolution.hpp>
#include <xbuffer/ext/handshake.hpp>
#include <xbuffer/ext/transact.hpp>
#include <xbuffer/xbuffer.hpp>

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace xbuffer;

// ---------------------------------------------------------------- schema

namespace game {

struct Hero {
    std::uint32_t id;
    std::int32_t level;
    std::int32_t star;
    XSpare<4> spare{};
};

struct Player {
    std::uint64_t player_id;
    std::uint64_t alliance_id;
    std::uint64_t city_id;
    std::int64_t gold;
    std::int64_t food;
    std::int32_t level;
    XString name;
    XVector<Hero> heroes;
    XMap<std::uint32_t, std::int64_t> items;
    std::int32_t vip_level;  // since version 2
    XSpare<12> spare{};
};

enum class Building : std::uint32_t { town_hall = 1, farm = 2, barracks = 3 };

struct City {
    std::uint64_t city_id;
    std::uint64_t owner_id;
    std::int32_t x;
    std::int32_t y;
    std::int32_t level;
    XMap<Building, std::int32_t> buildings;
    XSpare<16> spare{};
};

struct Alliance {
    std::uint64_t alliance_id;
    std::uint64_t leader_id;
    XString name;
    XVector<std::uint64_t> members;
    XString notice;
    XSpare<12> spare{};
};

enum class CommandKind : std::uint32_t { collect = 1, upgrade_building = 2, rename = 3, join_alliance = 4 };

struct Command {
    std::uint64_t player_id;
    std::uint32_t kind;
    std::uint32_t target;
    std::int64_t arg;
    XString text;
    XSpare<12> spare{};
};

struct BuildingConfig {
    Building building;
    std::int32_t max_level;
    std::int64_t gold_per_level;
    XSpare<8> spare{};
};

struct ConfigTable {
    std::uint32_t version;
    XVector<BuildingConfig> buildings;
    XSpare<16> spare{};
};

}  // namespace game

namespace game_v1 {

struct Player {
    std::uint64_t player_id;
    std::uint64_t alliance_id;
    std::uint64_t city_id;
    std::int64_t gold;
    std::int64_t food;
    std::int32_t level;
    XString name;
    XVector<game::Hero> heroes;
    XMap<std::uint32_t, std::int64_t> items;
    XSpare<16> spare{};
};

}  // namespace game_v1

XBUFFER_RECORD(game::Hero, id, level, star, spare)
XBUFFER_RECORD(game::Player, player_id, alliance_id, city_id, gold, food, level, name, heroes, items, vip_level, spare)
XBUFFER_RECORD(game::City, city_id, owner_id, x, y, level, buildings, spare)
XBUFFER_RECORD(game::Alliance, alliance_id, leader_id, name, members, notice, spare)
XBUFFER_RECORD(game::Command, player_id, kind, target, arg, text, spare)
XBUFFER_RECORD(game::BuildingConfig, building, max_level, gold_per_level, spare)
XBUFFER_RECORD(game::ConfigTable, version, buildings, spare)
XBUFFER_RECORD(game_v1::Player, player_id, alliance_id, city_id, gold, food, level, name, heroes, items, spare)

XBUFFER_CLIENT_MESSAGE(game::Player, "game.Player")
XBUFFER_CLIENT_MESSAGE(game_v1::Player, "game.Player")
XBUFFER_CLIENT_MESSAGE(game::City, "game.City")
XBUFFER_CLIENT_MESSAGE(game::Command, "game.Command")
XBUFFER_MESSAGE(game::Alliance, "game.Alliance")
XBUFFER_MESSAGE(game::ConfigTable, "game.ConfigTable")
XBUFFER_EVOLVES(game::Player, game_v1::Player)

// ---------------------------------------------------------------- a logic shard

using game::Alliance;
using game::Building;
using game::City;
using game::Command;
using game::ConfigTable;
using game::Player;

namespace gameserver_sample {

constexpr std::size_t PLAYER_LIMIT = 128 << 10;
constexpr std::size_t CITY_LIMIT = 64 << 10;
constexpr std::size_t COMMAND_LIMIT = 4096;

const XReceiver<XLink::trusted> PEER(4 << 20);  // Redis and other nodes: far above the limit of an object
const XReceiver<XLink::untrusted> CLIENT(COMMAND_LIMIT);

struct OwnedPlayer {
    XBuffer<Player> player{PLAYER_LIMIT};
    XBuffer<City> city{CITY_LIMIT};
    XDeltaSender<Player> player_stream;
    XDeltaSender<City> city_stream;
    bool dirty = false;
};

bool create(OwnedPlayer& e, std::uint64_t id, std::string_view name) {
    const XStatus player = e.player.edit([&](Player& p) {
        p.player_id = p.city_id = id;
        p.level = 1;
        p.gold = 300;
        p.food = 500;
        p.name = name;
        for (std::uint32_t hero = 1; hero <= 3; ++hero) {
            game::Hero& h = p.heroes.emplace_back();
            h.id = hero;
            h.level = h.star = 1;
        }
        p.items[100u] = 5;
    });
    const XStatus city = e.city.edit([&](City& c) {
        c.city_id = c.owner_id = id;
        c.level = 1;
        c.buildings[Building::town_hall] = 1;
    });
    return player && city;
}

void collect(OwnedPlayer& e) {
    const std::int32_t farm = e.city.read([](const City& c) {
        const auto* found = c.buildings.find(Building::farm);
        return found == c.buildings.end() ? 0 : found->second;
    });
    const XStatus status = e.player.edit([&](Player& p) {
        p.food += 100 * (farm + 1);
        p.items[7u] += 1;
    });
    e.dirty = e.dirty || status.applied();
}

// Two buffers: the change that can fail is a transaction and comes first, the one that cannot fail follows.
bool upgrade(OwnedPlayer& e, Building building, std::int64_t cost) {
    if (e.player.read([](const Player& p) { return p.gold; }) < cost) {
        return false;
    }
    const XStatus built = e.city_stream.transact(e.city, [&](const City& c, XWriter& w) {
        std::int32_t& level = w.entry(c.buildings, building);
        ++level;
        return level <= 30;
    });
    if (!built) {
        return false;
    }
    e.dirty = e.player.edit([&](Player& p) { p.gold -= cost; }).applied();
    return true;
}

bool rename(OwnedPlayer& e, std::string_view name) {
    const XStatus status = transact(e.player, [&](const Player& p, XWriter& w) {
        if (p.gold < 50 || p.name == name) {
            return false;
        }
        w.write(p.gold) -= 50;
        w.write(p.name) = name;
        return true;
    });
    return bool(status);
}

// The command is read in the receive buffer of the link.
bool on_command(OwnedPlayer& e, std::string_view body) {
    const XView<Command> command = CLIENT.view<Command>(body);
    if (!command) {
        std::fprintf(stderr, "refused: %s\n", command.status().message());
        return false;
    }
    switch (static_cast<game::CommandKind>(command->kind)) {
    case game::CommandKind::collect:
        collect(e);
        return true;
    case game::CommandKind::upgrade_building:
        return upgrade(e, static_cast<Building>(command->target), 100);
    case game::CommandKind::rename:
        return command->text.size() <= 16 && rename(e, command->text);
    default:
        return false;
    }
}

// The delta is written into the send buffer of the link; if the room was too small, once more with the size it needs.
template <class T>
bool write_downlink(XDeltaSender<T>& stream, XBuffer<T>& buffer, std::vector<std::byte>& link) {
    const std::size_t begin = link.size();
    std::size_t room = 256;
    for (int attempt = 0; attempt != 2; ++attempt) {
        link.resize(begin + room);
        const XDeltaFrame frame = stream.next_into(buffer, std::span(link).subspan(begin));
        if (frame) {
            link.resize(begin + (frame.empty() ? 0 : frame.size()));
            return true;
        }
        if (frame.status().code() != XErrc::no_space) {
            break;
        }
        room = frame.size();
    }
    link.resize(begin);
    return false;
}

// Storage keeps the compact form: the same content is the same bytes.
bool save(const OwnedPlayer& e, std::string& player, std::string& city) {
    return e.player.pack(player) && e.city.pack(city);
}

bool load(OwnedPlayer& e, const std::string& player, const std::string& city) {
    return PEER.load(e.player, player) && PEER.load(e.city, city);
}

// To another node, which goes on changing the objects: the images, straight from their memory.
bool migrate(OwnedPlayer& e, void (*send)(const std::byte*, std::size_t)) {
    const XWire player = e.player.borrow();
    const XWire city = e.city.borrow();
    if (!player || !city) {
        return false;
    }
    send(player.data(), player.size());
    send(city.data(), city.size());
    return true;
}

void join(XBuffer<Alliance>& alliance, std::uint64_t player) {
    const XStatus status = alliance.edit([&](Alliance& a) {
        for (const std::uint64_t member : a.members) {
            if (member == player) {
                return;
            }
        }
        a.members.push_back(player);
        a.notice.append("+");
    });
    if (status.code() == XErrc::over_limit) {
        std::fprintf(stderr, "alliance %zu bytes: %s\n", alliance.size_bytes(), status.message());
    }
}

void leave(XBuffer<Alliance>& alliance, std::uint64_t player) {
    (void)alliance.edit([&](Alliance& a) { erase_if(a.members, [&](std::uint64_t m) { return m == player; }); });
}

// Shared by all shards, never changed after it was loaded.
std::optional<XBuffer<ConfigTable>> read_config(const std::vector<std::byte>& file) {
    XBuffer<ConfigTable> table;
    if (!PEER.load(table, file)) {
        return std::nullopt;
    }
    return table;
}

std::int64_t price(const XBuffer<ConfigTable>& table, Building building, std::int32_t level) {
    return table.read([&](const ConfigTable& t) -> std::int64_t {
        for (const game::BuildingConfig& row : t.buildings) {
            if (row.building == building) {
                return row.gold_per_level * level;
            }
        }
        return 0;
    });
}

// ---------------------------------------------------------------- the client

struct ClientState {
    XBuffer<Player> player;
    XDeltaReceiver<Player> stream;
};

bool on_delta(ClientState& state, std::string_view frame, bool& ask_for_whole) {
    const XStatus status = state.stream.apply(state.player, frame, 4 << 20);
    ask_for_whole = status.code() == XErrc::need_whole;
    return bool(status);
}

bool write_command(std::string& wire, std::uint64_t player, std::string_view name) {
    XBuffer<Command> command(COMMAND_LIMIT);
    return command.edit([&](Command& c) {
        c.player_id = player;
        c.kind = static_cast<std::uint32_t>(game::CommandKind::rename);
        c.text = name;
    }) && command.pack(wire);
}

bool greet(std::string& hello, std::string_view answer) {
    hello = handshake_hello<Player, City, Command>();
    std::vector<std::string_view> different;
    if (!handshake_check<Player, City, Command>(answer, &different)) {
        for (const std::string_view name : different) {
            std::fprintf(stderr, "other version of %.*s\n", static_cast<int>(name.size()), name.data());
        }
        return false;
    }
    return true;
}

}  // namespace gameserver_sample
