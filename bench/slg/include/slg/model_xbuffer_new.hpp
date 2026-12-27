// SLG benchmark: the model of model_std.hpp in records of the rewritten XBuffer (include/xbuffer). The names of the fields
// are the same, so generic.hpp runs unchanged. What players get is a client message, whose records have no padding: an
// XSpare takes the bytes that would be left over.
#pragma once
#include <cstdint>
#include <xbuffer/xbuffer.hpp>

namespace slg::xn {
using xbuffer::XMap;
using xbuffer::XSpare;
using xbuffer::XString;
using xbuffer::XVector;

struct Buff { int32_t id{}; int32_t stacks{}; int64_t expire_ms{}; };
struct Skill { int32_t id{}; int32_t level{}; };
struct Troop { int32_t type{}; int32_t count{}; int32_t wounded{}; };

struct Hero {
    int32_t id{}; int32_t level{}; int32_t star{};
    XString name;
    XVector<Skill> skills;
    XVector<Buff> buffs;
};

struct Army {
    int64_t army_id{}; int64_t owner_id{}; int32_t x{}; int32_t y{};
    XVector<Hero> heroes;
    XVector<Troop> troops;
    XVector<Buff> buffs;
    XSpare<4> spare;
};

struct City {
    int64_t city_id{}; int32_t level{};
    XMap<int32_t, int32_t> buildings;
    XMap<int32_t, int64_t> resources;
    XSpare<4> spare;
};

struct PlayerState {
    int64_t player_id{};
    City city;
    XString name;
    XVector<Army> armies;
    XVector<Hero> heroes;
    XMap<int32_t, int32_t> research;
    XMap<int32_t, int64_t> items;
    XSpare<4> spare;
};

// Login self deltas and dirty-module saves (login.hpp).
struct PlayerPatch {
    int64_t player_id{}; int64_t seq{};
    XVector<int32_t> army_index;
    XVector<Army> armies;
    XMap<int32_t, int64_t> items;
    int32_t city_changed{};
    City city;
};

struct Event { int32_t round{}; int32_t hero_id{}; int32_t skill_id{}; int32_t target{}; int32_t damage{}; };

struct Report {
    int64_t battle_id{};
    XString summary;
    XVector<Event> events;
};

struct BattleMsg {
    int64_t battle_id{}; int64_t seed{};
    Army attacker;
    Army defender;
    Report report;
    int32_t winner{};
    XSpare<4> spare;
};

struct Tile { int32_t x{}; int32_t y{}; int32_t terrain{}; int32_t level{}; int64_t owner{}; };

struct March {
    int64_t march_id{}; int64_t owner{};
    int32_t from_x{}; int32_t from_y{}; int32_t to_x{}; int32_t to_y{}; int32_t eta{};
    XVector<Troop> troops;
};

struct ShardState {
    int64_t tick{}; int32_t shard_id{}; int32_t width{};
    XVector<Tile> tiles;
    XVector<City> cities;
    XVector<March> marches;
    XSpare<4> spare;
};

// What a client sees of the map (view.hpp).
struct UnitHero { int32_t id{}; int32_t level{}; int32_t star{}; int32_t skin{}; };
struct ViewUnit {
    int32_t id{}; int32_t kind{}; int32_t owner{}; int32_t alliance{}; int32_t x{}; int32_t y{}; int32_t hp{};
    int32_t max_hp{}; int32_t state{}; int32_t level{}; int32_t faction{}; int32_t flags{}; int32_t speed{};
    int32_t attack{}; int32_t defense{}; int32_t morale{}; int32_t load{}; int32_t icon{}; int32_t skin{};
    int32_t banner{}; int32_t title{}; int32_t vip{}; int32_t rank{}; int32_t slots{};
    int64_t power{}; int64_t state_end{}; int64_t shield_end{}; int64_t cooldown_end{}; int64_t last_update{};
    int64_t kills{};
    bool in_battle{}; bool shielded{}; bool hidden{};
    XSpare<5> spare;
    XString name; XString alliance_tag; XString owner_name;
    UnitHero commander;
    XVector<UnitHero> heroes; XVector<Troop> troops; XVector<Buff> buffs;
};

struct ViewMarch {
    int32_t id{}; int32_t owner{}; int32_t x0{}; int32_t y0{}; int32_t x1{}; int32_t y1{}; int64_t t0{}; int64_t t1{};
};

struct ViewSnapshot {
    int64_t request_id{}; int64_t tick{};
    int32_t x0{}; int32_t y0{}; int32_t x1{}; int32_t y1{};
    XVector<ViewUnit> units;
    XVector<ViewMarch> marches;
    XVector<Tile> tiles;
    XSpare<4> spare;
};

struct ViewDelta {
    int64_t request_id{}; int64_t tick{};
    int32_t x0{}; int32_t y0{}; int32_t x1{}; int32_t y1{};
    XVector<ViewUnit> upserts;
    XVector<int32_t> removed;
    XVector<ViewMarch> marches;
    XVector<int32_t> removed_marches;
    XVector<Tile> tiles;
    XSpare<4> spare;
};

} // namespace slg::xn

XBUFFER_RECORD(slg::xn::Buff, id, stacks, expire_ms)
XBUFFER_RECORD(slg::xn::Skill, id, level)
XBUFFER_RECORD(slg::xn::Troop, type, count, wounded)
XBUFFER_RECORD(slg::xn::Hero, id, level, star, name, skills, buffs)
XBUFFER_RECORD(slg::xn::Army, army_id, owner_id, x, y, heroes, troops, buffs, spare)
XBUFFER_RECORD(slg::xn::City, city_id, level, buildings, resources, spare)
XBUFFER_RECORD(slg::xn::PlayerState, player_id, city, name, armies, heroes, research, items, spare)
XBUFFER_RECORD(slg::xn::PlayerPatch, player_id, seq, army_index, armies, items, city_changed, city)
XBUFFER_RECORD(slg::xn::Event, round, hero_id, skill_id, target, damage)
XBUFFER_RECORD(slg::xn::Report, battle_id, summary, events)
XBUFFER_RECORD(slg::xn::BattleMsg, battle_id, seed, attacker, defender, report, winner, spare)
XBUFFER_RECORD(slg::xn::Tile, x, y, terrain, level, owner)
XBUFFER_RECORD(slg::xn::March, march_id, owner, from_x, from_y, to_x, to_y, eta, troops)
XBUFFER_RECORD(slg::xn::ShardState, tick, shard_id, width, tiles, cities, marches, spare)
XBUFFER_RECORD(slg::xn::UnitHero, id, level, star, skin)
XBUFFER_RECORD(slg::xn::ViewUnit, id, kind, owner, alliance, x, y, hp, max_hp, state, level, faction, flags, speed,
               attack, defense, morale, load, icon, skin, banner, title, vip, rank, slots, power, state_end, shield_end,
               cooldown_end, last_update, kills, in_battle, shielded, hidden, spare, name, alliance_tag, owner_name,
               commander, heroes, troops, buffs)
XBUFFER_RECORD(slg::xn::ViewMarch, id, owner, x0, y0, x1, y1, t0, t1)
XBUFFER_RECORD(slg::xn::ViewSnapshot, request_id, tick, x0, y0, x1, y1, units, marches, tiles, spare)
XBUFFER_RECORD(slg::xn::ViewDelta, request_id, tick, x0, y0, x1, y1, upserts, removed, marches, removed_marches, tiles,
               spare)

XBUFFER_CLIENT_MESSAGE(slg::xn::PlayerState, "slg.PlayerState")
XBUFFER_CLIENT_MESSAGE(slg::xn::PlayerPatch, "slg.PlayerPatch")
XBUFFER_CLIENT_MESSAGE(slg::xn::March, "slg.March")
XBUFFER_CLIENT_MESSAGE(slg::xn::ViewSnapshot, "slg.ViewSnapshot")
XBUFFER_CLIENT_MESSAGE(slg::xn::ViewDelta, "slg.ViewDelta")
XBUFFER_MESSAGE(slg::xn::BattleMsg, "slg.BattleMsg")
XBUFFER_MESSAGE(slg::xn::ShardState, "slg.ShardState")
