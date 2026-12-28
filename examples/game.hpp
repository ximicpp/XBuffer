// The messages of the examples. Programs that talk to each other include the same header, servers and clients alike.
#pragma once

#include <xbuffer/xbuffer.hpp>

#include <cstdint>

namespace game {

struct Hero {
    std::uint32_t id;
    std::int32_t level = 1;
    xbuffer::XVector<std::uint32_t> skills;
};

// An XSpare is room for fields of later versions: save_file.cpp.
struct Player {
    std::uint64_t id;
    std::int64_t gold;
    std::int32_t level = 1;
    xbuffer::XString name;
    xbuffer::XVector<Hero> heroes;
    xbuffer::XMap<std::uint32_t, std::int32_t> items;  // how many of each kind
    xbuffer::XSpare<16> spare;
};

struct Unit {
    std::int32_t x;
    std::int32_t y;
    std::int32_t health = 100;
    xbuffer::XString name;
};

// What one client sees of the map.
struct View {
    std::uint64_t tick;
    xbuffer::XMap<std::uint32_t, Unit> units;
    xbuffer::XSpare<12> spare;
};

struct MoveOrder {
    std::uint32_t unit;
    xbuffer::XVector<std::int32_t> path;  // x and y of every step
};

}  // namespace game

XBUFFER_RECORD(game::Hero, id, level, skills)
XBUFFER_RECORD(game::Player, id, gold, level, name, heroes, items, spare)
XBUFFER_RECORD(game::Unit, x, y, health, name)
XBUFFER_RECORD(game::View, tick, units, spare)
XBUFFER_RECORD(game::MoveOrder, unit, path)

// Between servers and in storage. What players get or send is a XBUFFER_CLIENT_MESSAGE: nothing but the content leaves the
// server in it.
XBUFFER_MESSAGE(game::Player, "game.Player")
XBUFFER_CLIENT_MESSAGE(game::View, "game.View")
XBUFFER_CLIENT_MESSAGE(game::MoveOrder, "game.MoveOrder")
