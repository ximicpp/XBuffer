// The schema of the game server demo.
//
// In a real project this header lives in its own small library that the
// servers (C++26 reflection) and every client build (C++20, Windows /
// Android / iOS) include. It holds only data types, no behavior.
//
// One root type per entity kind: every player, city and alliance is its own
// XBuffer. Entities refer to each other by id only (Player::city_id,
// Player::alliance_id, Alliance::members), never by a reference into another
// buffer, so each buffer can be saved, sent, migrated and loaded on its own.
//
// Evolution: every record ends with XSpare<N>, and a later release only takes
// fields out of those bytes. game_v1::Player is the Player of the previous
// release; game::Player took `vip_level` from its spare bytes and says so with
// XBUFFER_EVOLVES. Both versions have one name, one fingerprint and the same
// bytes: v1 clients keep working against v2 servers, and v1 saves load as v2
// with no conversion step (docs/rewrite/API.md, "Evolution").
#ifndef GS_GAME_SCHEMA_HPP
#define GS_GAME_SCHEMA_HPP

#include <xbuffer/ext/evolution.hpp>
#include <xbuffer/xbuffer.hpp>

#include <cstdint>

namespace game {
using namespace xbuffer;

// ---- Nested records (unchanged since the first release) ---------------------

struct Hero {
    std::uint32_t id;
    std::int32_t level;
    std::int32_t star;
    XSpare<4> spare{};
};

// ---- Player: owned by one logic shard, synced to its own client -------------

struct Player {
    std::uint64_t player_id;
    std::uint64_t alliance_id;  // 0: none. An id, not a reference into the alliance's buffer
    std::uint64_t city_id;      // the player's city, its own buffer
    std::int64_t gold;
    std::int64_t food;
    std::int32_t level;
    XString name;
    XVector<Hero> heroes;
    XMap<std::uint32_t, std::int64_t> items;  // item id -> count
    std::int32_t vip_level;                   // added in v2, from the spare bytes of v1
    XSpare<12> spare{};
};

// ---- City: one per player, lives on the owner's shard -----------------------

enum class Building : std::uint32_t { town_hall = 1, farm = 2, barracks = 3 };

struct City {
    std::uint64_t city_id;
    std::uint64_t owner_id;
    std::int32_t x;
    std::int32_t y;
    std::int32_t level;
    XMap<std::uint32_t, std::int32_t> buildings;  // Building -> level
    XSpare<16> spare{};
};

// ---- Alliance: lives on the shard alliance_id selects -----------------------

struct Alliance {
    std::uint64_t alliance_id;
    std::uint64_t leader_id;
    XString name;
    XVector<std::uint64_t> members;  // player ids
    XString notice;
    XSpare<12> spare{};
};

// ---- Client -> server: one command per frame --------------------------------

enum class CommandKind : std::uint32_t { collect = 1, upgrade_building = 2, rename = 3, join_alliance = 4 };

struct Command {
    std::uint64_t player_id;  // must match the session; the server checks it
    std::uint32_t kind;       // CommandKind; any value can arrive, the server checks it
    std::uint32_t target;     // building for upgrade_building
    std::int64_t arg;         // alliance id for join_alliance
    XString text;             // new name for rename
    XSpare<12> spare{};
};

// ---- Static configuration: built offline, loaded read-only by every shard ---

struct BuildingConfig {
    std::uint32_t building;  // Building
    std::int32_t max_level;
    std::int64_t gold_per_level;  // upgrading to level L costs L * gold_per_level
    XSpare<8> spare{};
};

struct ConfigTable {
    std::uint32_t version;
    XVector<BuildingConfig> buildings;
    XSpare<16> spare{};
};

}  // namespace game

// ---- The previous release's Player (kept forever, because its clients still play) -----

namespace game_v1 {
using namespace xbuffer;
using game::Hero;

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
    XSpare<16> spare{};
};

}  // namespace game_v1

// ---- What the library has to know about each record --------------------------

XBUFFER_RECORD(game::Hero, id, level, star, spare)
XBUFFER_RECORD(game::Player, player_id, alliance_id, city_id, gold, food, level, name, heroes, items, vip_level, spare)
XBUFFER_RECORD(game::City, city_id, owner_id, x, y, level, buildings, spare)
XBUFFER_RECORD(game::Alliance, alliance_id, leader_id, name, members, notice, spare)
XBUFFER_RECORD(game::Command, player_id, kind, target, arg, text, spare)
XBUFFER_RECORD(game::BuildingConfig, building, max_level, gold_per_level, spare)
XBUFFER_RECORD(game::ConfigTable, version, buildings, spare)
XBUFFER_RECORD(game_v1::Player, player_id, alliance_id, city_id, gold, food, level, name, heroes, items, spare)

// What a client sends or receives. Such a message never carries bytes of
// content that is gone, and the compiler refuses padding in its records.
XBUFFER_CLIENT_MESSAGE(game::Player, "game.Player")
XBUFFER_CLIENT_MESSAGE(game_v1::Player, "game.Player")  // the same name: one message
XBUFFER_CLIENT_MESSAGE(game::City, "game.City")
XBUFFER_CLIENT_MESSAGE(game::Command, "game.Command")
// What stays between the servers, Redis and the configuration tool.
XBUFFER_MESSAGE(game::Alliance, "game.Alliance")
XBUFFER_MESSAGE(game::ConfigTable, "game.ConfigTable")

// v2 took vip_level from the spare bytes of v1. A change that breaks this rule
// (a field moved, removed or retyped) does not compile.
XBUFFER_EVOLVES(game::Player, game_v1::Player)

// ---- Released types ----------------------------------------------------------
// Saves and older clients have these fingerprints. A change that would shut them
// out, and a compiler that lays a type out differently, does not compile.
static_assert(xbuffer::fingerprint<game::Player>() == 0xf687b39663016062);
static_assert(xbuffer::fingerprint<game_v1::Player>() == 0xf687b39663016062);
static_assert(xbuffer::fingerprint<game::City>() == 0x77eca8d2f68d290d);
static_assert(xbuffer::fingerprint<game::Alliance>() == 0x5810548211f6bdae);
static_assert(xbuffer::fingerprint<game::Command>() == 0x416cddc2f4dd60cc);
static_assert(xbuffer::fingerprint<game::ConfigTable>() == 0x7f6174982bacc914);

#endif
