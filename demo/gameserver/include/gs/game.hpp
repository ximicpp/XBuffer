// Game server demo: the schema and helpers every process uses.
#ifndef GS_GAME_HPP
#define GS_GAME_HPP

#include "gs/game_schema.hpp"  // Player, City, Alliance, Command, ConfigTable
#include "gs/protocol.hpp"

#include <xbuffer/ext/transact.hpp>

#include <cstdint>
#include <cstdio>
#include <string>

namespace gs {

using namespace xbuffer;

// Redis keys: one value per entity, holding its packed bytes. Who may
// write them is in the owner records (store.hpp).
inline std::string player_key(std::uint64_t id) { return "gs:player:" + std::to_string(id); }
inline std::string city_key(std::uint64_t id) { return "gs:city:" + std::to_string(id); }
inline std::string alliance_key(std::uint64_t id) { return "gs:alliance:" + std::to_string(id); }
// Where a login goes first; a node that does not hold the player answers
// redirect with the node that does.
inline std::uint32_t home_node(std::uint64_t player_id, std::uint32_t nodes) { return std::uint32_t(player_id % nodes); }
inline std::uint32_t alliance_node(std::uint64_t alliance_id, std::uint32_t nodes) {
    return std::uint32_t(alliance_id % nodes);
}
// The shard (of `shards`) of a logic node that serves an entity. The gateway
// sends a player's frames on its link to that shard (protocol.hpp), so the
// gateways and the nodes compute it alike: the same --nodes list.
inline std::uint32_t shard_index(std::uint64_t id, std::uint32_t nodes, std::uint32_t shards) {
    return std::uint32_t((id / nodes) % shards);
}

// What a new player starts with. minimal: 3 heroes and 1 item (192 bytes
// saved). slg: 40 heroes and 200 kinds of items (about 4 KiB), closer to a
// real SLG account, and collect also adds one item.
enum class NewPlayerProfile { minimal, slg };

inline bool parse_profile(const std::string& s, NewPlayerProfile& out) {
    if (s == "minimal") out = NewPlayerProfile::minimal;
    else if (s == "slg") out = NewPlayerProfile::slg;
    else return false;
    return true;
}

constexpr std::uint32_t kSlgHeroes = 40;
constexpr std::uint32_t kSlgItemKinds = 200;
constexpr std::uint32_t kSlgFirstItem = 1000;

// For a change that nobody can refuse. over_limit: the change is in the entity,
// which is larger than it may be; it is still played and saved. no_memory: the
// change is not in it.
inline void report(const XStatus& status, const char* what) {
    if (!status) std::fprintf(stderr, "%s: %s\n", what, status.message());
}

// PlayerT: game::Player, or game_v1::Player in gs_logic_v1 (the previous
// release of the server).
template <typename PlayerT>
XStatus add_slg_profile(XBuffer<PlayerT>& p) {
    return p.edit([](PlayerT& v) {
        for (std::uint32_t hero = std::uint32_t(v.heroes.size()) + 1; hero <= kSlgHeroes; ++hero) {
            game::Hero& h = v.heroes.emplace_back();
            h.id = hero;
            h.level = 1;
            h.star = 1;
        }
        for (std::uint32_t i = 0; i < kSlgItemKinds; ++i) v.items[kSlgFirstItem + i] = std::int64_t(i % 7 + 1);
    });
}

// collect under the slg profile, as a part of its transaction: one more of an
// item that rotates with the gold.
template <typename PlayerT>
void collect_item(const PlayerT& p, XWriter& w) {
    w.entry(p.items, kSlgFirstItem + std::uint32_t((p.gold / 100) % kSlgItemKinds)) += 1;
}

// The static configuration table, as the offline tool would build it
// (gs_logic --write-config writes one to a file, --config-file reads it).
inline std::string build_config(std::int64_t farm_gold_per_level = kFarmGoldPerLevel, std::uint32_t version = 1) {
    XBuffer<game::ConfigTable> t(kConfigLimit);
    report(t.edit([&](game::ConfigTable& c) {
        auto add = [&](game::Building b, std::int32_t max_level, std::int64_t gold) {
            game::BuildingConfig& e = c.buildings.emplace_back();
            e.building = std::uint32_t(b);
            e.max_level = max_level;
            e.gold_per_level = gold;
        };
        c.version = version;
        add(game::Building::town_hall, 25, 200);
        add(game::Building::farm, kFarmMaxLevel, farm_gold_per_level);
        add(game::Building::barracks, 20, 150);
    }), "configuration table");
    std::string bytes;
    report(t.pack(bytes), "configuration table");
    return bytes;
}

}  // namespace gs

#endif
