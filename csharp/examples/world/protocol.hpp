// The messages of the example. C++ programs include this header; generate.cpp writes World.g.cs from it for C#.
#pragma once

#include <xbuffer/xbuffer.hpp>

#include <cstdint>

// From the server to a client: what the player sees.
struct Unit {
    std::uint32_t id;
    std::uint32_t owner;
    std::int32_t x;
    std::int32_t y;
    std::int32_t hp = 100;
    xbuffer::XString name;
    xbuffer::XSpare<8> spare;   // for fields of later versions
};
XBUFFER_RECORD(Unit, id, owner, x, y, hp, name, spare)

struct WorldView {
    std::uint64_t tick;
    xbuffer::XVector<Unit> units;
    xbuffer::XSpare<20> spare;
};
XBUFFER_RECORD(WorldView, tick, units, spare)
XBUFFER_CLIENT_MESSAGE(WorldView, "game.WorldView")

// From a client: an order of a player.
struct MoveOrder {
    std::uint64_t player_id;
    std::uint32_t unit_id;
    xbuffer::XVector<std::int32_t> waypoints;   // x0, y0, x1, y1, ...
    xbuffer::XSpare<16> spare;
};
XBUFFER_RECORD(MoveOrder, player_id, unit_id, waypoints, spare)
XBUFFER_CLIENT_MESSAGE(MoveOrder, "game.MoveOrder")
