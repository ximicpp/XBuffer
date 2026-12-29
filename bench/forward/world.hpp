// What the servers pass on: a unit of about 400 bytes, a player of 9 KB and a region of the map of 100 KB. The same types with
// std containers say what the content must be; bench/slg has the makers, copies and digests of the larger two.
#pragma once

#include "slg/generic.hpp"
#include "slg/model_std.hpp"
#include "slg/trace.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace forward {

using slg::Digest;
using slg::Rng;

namespace plain {

using slg::stdm::Buff;
using Player = slg::stdm::PlayerState;
using Region = slg::stdm::ShardState;

struct Unit {
    std::int64_t id{}, owner{}, target{};
    std::int32_t x{}, y{}, hp{}, max_hp{}, level{}, state{};
    std::int32_t attack{}, defense{}, speed{}, morale{};
    std::int64_t power{}, last_update{};
    std::string name, owner_name;
    std::vector<Buff> buffs;
    std::vector<std::int32_t> slots;
};

}  // namespace plain

// The messages. They stay between servers, so they need no mark and no fillers.
namespace wire {

using xbuffer::XMap;
using xbuffer::XString;
using xbuffer::XVector;

struct Buff { std::int32_t id{}, stacks{}; std::int64_t expire_ms{}; };
struct Skill { std::int32_t id{}, level{}; };
struct Troop { std::int32_t type{}, count{}, wounded{}; };
struct Hero {
    std::int32_t id{}, level{}, star{};
    XString name;
    XVector<Skill> skills;
    XVector<Buff> buffs;
};
struct Army {
    std::int64_t army_id{}, owner_id{};
    std::int32_t x{}, y{};
    XVector<Hero> heroes;
    XVector<Troop> troops;
    XVector<Buff> buffs;
};
struct City {
    std::int64_t city_id{};
    std::int32_t level{};
    XMap<std::int32_t, std::int32_t> buildings;
    XMap<std::int32_t, std::int64_t> resources;
};
struct Player {
    std::int64_t player_id{};
    XString name;
    City city;
    XVector<Army> armies;
    XVector<Hero> heroes;
    XMap<std::int32_t, std::int32_t> research;
    XMap<std::int32_t, std::int64_t> items;
};
struct Tile { std::int32_t x{}, y{}, terrain{}, level{}; std::int64_t owner{}; };
struct March {
    std::int64_t march_id{}, owner{};
    std::int32_t from_x{}, from_y{}, to_x{}, to_y{}, eta{};
    XVector<Troop> troops;
};
struct Region {
    std::int32_t shard_id{};
    std::int64_t tick{};
    std::int32_t width{};
    XVector<Tile> tiles;
    XVector<City> cities;
    XVector<March> marches;
};
struct Unit {
    std::int64_t id{}, owner{}, target{};
    std::int32_t x{}, y{}, hp{}, max_hp{}, level{}, state{};
    std::int32_t attack{}, defense{}, speed{}, morale{};
    std::int64_t power{}, last_update{};
    XString name, owner_name;
    XVector<Buff> buffs;
    XVector<std::int32_t> slots;
};

}  // namespace wire
}  // namespace forward

XBUFFER_RECORD(forward::wire::Buff, id, stacks, expire_ms)
XBUFFER_RECORD(forward::wire::Skill, id, level)
XBUFFER_RECORD(forward::wire::Troop, type, count, wounded)
XBUFFER_RECORD(forward::wire::Hero, id, level, star, name, skills, buffs)
XBUFFER_RECORD(forward::wire::Army, army_id, owner_id, x, y, heroes, troops, buffs)
XBUFFER_RECORD(forward::wire::City, city_id, level, buildings, resources)
XBUFFER_RECORD(forward::wire::Player, player_id, name, city, armies, heroes, research, items)
XBUFFER_RECORD(forward::wire::Tile, x, y, terrain, level, owner)
XBUFFER_RECORD(forward::wire::March, march_id, owner, from_x, from_y, to_x, to_y, eta, troops)
XBUFFER_RECORD(forward::wire::Region, shard_id, tick, width, tiles, cities, marches)
XBUFFER_RECORD(forward::wire::Unit, id, owner, target, x, y, hp, max_hp, level, state, attack, defense, speed, morale, power,
               last_update, name, owner_name, buffs, slots)
#if defined(XBUFFER_REGISTER_SCHEMA_NAME)   // 2.x
XBUFFER_REGISTER_SCHEMA_NAME(forward::wire::Unit, "forward.Unit")
XBUFFER_REGISTER_SCHEMA_NAME(forward::wire::Player, "forward.Player")
XBUFFER_REGISTER_SCHEMA_NAME(forward::wire::Region, "forward.Region")
#else
XBUFFER_MESSAGE(forward::wire::Unit, "forward.Unit")
XBUFFER_MESSAGE(forward::wire::Player, "forward.Player")
XBUFFER_MESSAGE(forward::wire::Region, "forward.Region")
#endif

namespace forward {

// For each kind of message: make() as std containers, copy() into a message, the few changes that a server makes to an object
// that passes through it, the field that says where it goes, and the digest of its content.
struct UnitKind {
    using Plain = plain::Unit;
    using Wire = wire::Unit;

    static Plain make(std::uint64_t seed) {
        Rng rng(seed);
        Plain unit;
        unit.id = std::int64_t(rng.next() >> 16);
        unit.owner = rng.below(1 << 20);
        unit.x = rng.below(4096);
        unit.y = rng.below(4096);
        unit.hp = unit.max_hp = rng.range(100, 9999);
        unit.level = rng.range(1, 60);
        unit.attack = rng.below(999);
        unit.defense = rng.below(999);
        unit.speed = rng.below(99);
        unit.power = rng.below(1 << 24);
        unit.name = slg::make_name(rng, "unit_");
        unit.owner_name = slg::make_name(rng, "lord_");
        for (int i = 0, count = rng.range(2, 6); i < count; ++i) {
            unit.buffs.push_back({rng.below(200), 1, rng.below(1 << 20)});
        }
        for (int i = 0; i < 8; ++i) {
            unit.slots.push_back(rng.below(1000));
        }
        return unit;
    }
    template <class In, class To, class From>
    static void copy(In& in, To& to, const From& from) {
        to.id = from.id, to.owner = from.owner, to.target = from.target;
        to.x = from.x, to.y = from.y, to.hp = from.hp, to.max_hp = from.max_hp, to.level = from.level, to.state = from.state;
        to.attack = from.attack, to.defense = from.defense, to.speed = from.speed, to.morale = from.morale;
        to.power = from.power, to.last_update = from.last_update;
        in[to.name] = std::string_view(from.name);
        in[to.owner_name] = std::string_view(from.owner_name);
        slg::copy_buffs(in, to.buffs, slg::direct, from.buffs);
        slg::copy_vec(in, to.slots, slg::direct, from.slots, [](auto& a, const auto& b) { a = b; });
    }
    template <class In, class T>
    static void change(In& in, T& unit, std::uint64_t seed) {
        Rng rng(seed);
        unit.x += rng.range(-2, 2);
        unit.y += rng.range(-2, 2);
        unit.hp -= rng.below(20);
        unit.last_update += 1;
        in[unit.slots][std::size_t(rng.below(8))] = rng.below(1000);
        auto&& buffs = in[unit.buffs];
        if (buffs.size() > 3) {
            buffs.erase(buffs.begin());
        } else {
            auto& buff = buffs.emplace_back();
            buff.id = rng.below(200);
            buff.stacks = 1;
        }
    }
    template <class T>
    static std::uint64_t goes_to(const T& unit) {
        return std::uint64_t(unit.owner);
    }
    template <class In, class T>
    static void digest(Digest& to, In& in, const T& unit) {
        for (const std::int64_t value : {unit.id, unit.owner, unit.target, unit.power, unit.last_update}) {
            to.u(std::uint64_t(value));
        }
        for (const std::int32_t value : {unit.x, unit.y, unit.hp, unit.max_hp, unit.level, unit.state, unit.attack, unit.defense,
                                         unit.speed, unit.morale}) {
            to.u(std::uint64_t(value));
        }
        to.s(slg::sv(in[unit.name]));
        to.s(slg::sv(in[unit.owner_name]));
        slg::dig_buffs(to, in[unit.buffs]);
        for (const std::int32_t value : in[unit.slots]) {
            to.u(std::uint64_t(value));
        }
    }
};

struct PlayerKind {
    using Plain = plain::Player;
    using Wire = wire::Player;

    static Plain make(std::uint64_t seed) { return slg::make_player(seed, std::int64_t(1 + seed % 100000)); }
    template <class In, class To, class From>
    static void copy(In& in, To& to, const From& from) {
        slg::copy_player(in, to, slg::direct, from);
    }
    template <class In, class T>
    static void change(In& in, T& player, std::uint64_t seed) {
        slg::season_edits(in, player, seed, 4);
    }
    template <class T>
    static std::uint64_t goes_to(const T& player) {
        return std::uint64_t(player.city.city_id);
    }
    template <class In, class T>
    static void digest(Digest& to, In& in, const T& player) {
        slg::dig_player(to, in, player);
    }
};

struct RegionKind {
    using Plain = plain::Region;
    using Wire = wire::Region;

    static Plain make(std::uint64_t seed) {
        Plain region = slg::make_shard(seed, {"region", 0, 0, 0, 0, 48, 40, 160});
        region.shard_id = std::int32_t(seed % 1000);
        return region;
    }
    template <class In, class To, class From>
    static void copy(In& in, To& to, const From& from) {
        slg::copy_shard(in, to, slg::direct, from);
    }
    template <class In, class T>
    static void change(In& in, T& region, std::uint64_t seed) {
        Rng rng(seed);
        region.tick += 1;
        for (int i = 0; i < 4; ++i) {
            in[region.tiles][std::size_t(rng.below(48 * 48))].owner = rng.below(5000);
            auto& city = in[region.cities][std::size_t(rng.below(40))];
            in[city.resources][rng.below(6)] += rng.range(100, 10000);
            auto&& marches = in[region.marches];
            marches.erase(marches.begin() + rng.below(std::int32_t(marches.size())));
        }
        for (int i = 0; i < 4; ++i) {
            auto& march = in[region.marches].emplace_back();
            march.march_id = std::int64_t(rng.next() >> 16);
            march.eta = rng.range(1, 30);
            for (int t = 0, count = rng.range(1, 4); t < count; ++t) {
                auto& troop = in[march.troops].emplace_back();
                troop.type = t;
                troop.count = rng.range(100, 5000);
            }
        }
    }
    template <class T>
    static std::uint64_t goes_to(const T& region) {
        return std::uint64_t(region.shard_id);
    }
    template <class In, class T>
    static void digest(Digest& to, In& in, const T& region) {
        slg::dig_shard(to, in, region);
    }
};

}  // namespace forward
