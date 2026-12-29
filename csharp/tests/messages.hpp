// The messages of the C# tests. Kitchen holds every kind of field that C# can read. It is a message for players, whose images
// have no byte that is left to chance: the tests compare them as a whole.
#pragma once

#include "../examples/world/protocol.hpp"

#include <xbuffer/ext/csharp.hpp>
#include <xbuffer/ext/evolution.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace kitchen {

using xbuffer::XMap;
using xbuffer::XOptional;
using xbuffer::XSpare;
using xbuffer::XString;
using xbuffer::XVector;

enum class Mode : std::uint8_t { idle = 0, run = 1, attack = 2, dead = 7 };
enum class Level : std::int32_t { low = -5, zero = 0, high = 100 };
enum class Region : std::uint32_t { none = 0, east = 1000, west = 0x80000001u };
enum Old : std::int16_t { old_a = 3, old_b = 4 };

struct Pos {
    float x;
    float y;
};
struct Mark {
    std::uint16_t kind;
    std::uint8_t is;    // a C# keyword
    std::uint8_t more;
};

struct Cell {
    std::int16_t x;
    std::int16_t y;
};

// Without containers and optionals: a C# value.
struct Shot {
    std::uint32_t id;
    std::uint16_t count = 1;
    bool locked;
    std::byte star;
    std::array<std::int32_t, 3> rolls;
    std::array<Pos, 2> path;
    std::array<std::array<std::int16_t, 3>, 2> table;
    Mark mark{.kind = 7, .is = 0, .more = 0};
    std::array<bool, 2> seen;
    std::array<char, 5> code;
    XSpare<5> spare;
};
// The other records are views.
struct Item {
    std::uint32_t id;
    std::uint16_t count = 1;
    bool locked;
    std::byte star;
    XOptional<std::int32_t> price;
    XOptional<Mode> last;
    Mark mark{.kind = 7, .is = 0, .more = 0};
    XSpare<10> spare;
};
struct Hero {
    std::uint32_t id;
    bool alive = true;
    std::array<char, 3> initials;
    XString name;
    XVector<Item> bag;
    double power = 1.5;
    std::array<std::uint16_t, 4> marks{0, 0, 9, 0};
    XSpare<8> spare;
};

struct Kitchen {
    std::int8_t i8;
    std::uint8_t u8;
    std::int16_t i16;
    std::uint16_t u16;
    Old old;
    std::int32_t i32 = -5;
    std::uint32_t u32;
    std::int64_t i64;
    std::uint64_t u64;
    float f32;
    Region region;
    double f64;
    bool flag;
    char letter;
    std::byte raw;
    Mode mode = Mode::run;
    Level level;
    Pos pos;
    Item item;
    Shot shot;
    Mark mark;
    std::array<bool, 4> switches;
    Hero hero;
    std::array<Hero, 2> pair;
    XOptional<Hero> maybe_hero;
    XOptional<std::int32_t> maybe;
    XOptional<Pos> maybe_pos;
    XOptional<XString> maybe_name;
    XString title;
    std::array<XString, 2> tags;
    std::array<std::int32_t, 4> quad;
    std::array<Pos, 2> path;
    XVector<std::int32_t> scores;
    XVector<double> doubles;
    XVector<char> letters;
    XVector<bool> bits;
    XVector<Mode> modes;
    XVector<Shot> shots;
    XVector<Item> items;
    XVector<XOptional<std::int32_t>> maybes;
    XVector<std::array<std::int32_t, 3>> triples;
    XVector<XString> lines;
    XVector<XVector<std::int32_t>> grid;
    XVector<Hero> heroes;
    XMap<std::uint32_t, std::int32_t> quests;
    XMap<std::uint8_t, double> weights;
    XMap<std::int64_t, std::uint16_t> ledger;
    XMap<std::uint64_t, bool> guids;
    XMap<Level, Shot> by_level;
    XMap<std::uint32_t, Hero> by_id;
    XMap<std::int16_t, XVector<std::int64_t>> groups;
    XMap<std::int8_t, XString> small;
    XMap<XString, std::int32_t> stats;
    XMap<XString, std::int64_t> totals;
    XMap<XString, Hero> by_name;
    XMap<XString, XString> aliases;
    XMap<Cell, std::int32_t> cells;
    XMap<Cell, Hero> areas;
    XSpare<16> spare;
};

// Two versions of one message, with a record in them that has two versions as well: C# gets the later ones.
struct Badge1 {
    std::uint32_t id;
    XSpare<12> spare;
};
struct Badge2 {
    std::uint32_t id;
    std::uint32_t color;
    XSpare<8> spare;
};
struct Profile1 {
    std::uint64_t id;
    XString name;
    Badge1 badge;
    XSpare<20> spare;
};
struct Profile2 {
    std::uint64_t id;
    XString name;
    Badge2 badge;
    std::int32_t rank;
    bool vip;
    XSpare<15> spare;
};

// A message of a server, with padding.
struct Loose {
    std::uint8_t kind;
    std::uint32_t count = 3;
};
struct Report {
    std::uint8_t kind;
    std::uint64_t time;
    XVector<Mark> marks;
    XVector<Loose> loose;
    XMap<std::uint32_t, Loose> by_id;
};

// A message without containers.
struct Tick {
    std::uint64_t frame;
    bool paused;
    XSpare<7> spare;
};

}  // namespace kitchen

XBUFFER_RECORD(kitchen::Pos, x, y)
XBUFFER_RECORD(kitchen::Mark, kind, is, more)
XBUFFER_RECORD(kitchen::Cell, x, y)
XBUFFER_RECORD(kitchen::Shot, id, count, locked, star, rolls, path, table, mark, seen, code, spare)
XBUFFER_RECORD(kitchen::Item, id, count, locked, star, price, last, mark, spare)
XBUFFER_RECORD(kitchen::Hero, id, alive, initials, name, bag, power, marks, spare)
XBUFFER_RECORD(kitchen::Kitchen, i8, u8, i16, u16, old, i32, u32, i64, u64, f32, region, f64, flag, letter, raw, mode, level, pos,
               item, shot, mark, switches, hero, pair, maybe_hero, maybe, maybe_pos, maybe_name, title, tags, quad, path, scores,
               doubles, letters, bits, modes, shots, items, maybes, triples, lines, grid, heroes, quests, weights, ledger, guids,
               by_level, by_id, groups, small, stats, totals, by_name, aliases, cells, areas, spare)
XBUFFER_RECORD(kitchen::Badge1, id, spare)
XBUFFER_RECORD(kitchen::Badge2, id, color, spare)
XBUFFER_RECORD(kitchen::Profile1, id, name, badge, spare)
XBUFFER_RECORD(kitchen::Profile2, id, name, badge, rank, vip, spare)
XBUFFER_RECORD(kitchen::Loose, kind, count)
XBUFFER_RECORD(kitchen::Report, kind, time, marks, loose, by_id)
XBUFFER_RECORD(kitchen::Tick, frame, paused, spare)
XBUFFER_CLIENT_MESSAGE(kitchen::Kitchen, "kitchen.Kitchen")
XBUFFER_MESSAGE(kitchen::Profile1, "kitchen.Profile")
XBUFFER_MESSAGE(kitchen::Profile2, "kitchen.Profile")
XBUFFER_MESSAGE(kitchen::Report, "kitchen.Report")
XBUFFER_MESSAGE(kitchen::Tick, "kitchen.Tick")
XBUFFER_EVOLVES(kitchen::Badge2, kitchen::Badge1)
XBUFFER_EVOLVES(kitchen::Profile2, kitchen::Profile1)

XBUFFER_CSHARP_NAME(kitchen::Badge2, "Badge")
XBUFFER_CSHARP_NAME(kitchen::Profile2, "Profile")
XBUFFER_CSHARP_ENUM(kitchen::Region, none, east, west)

// Messages/Messages.g.cs.
inline int generate_messages(const char* path) {
    return xbuffer::csharp::generate<kitchen::Kitchen, kitchen::Profile2, kitchen::Report, kitchen::Tick, WorldView, MoveOrder>(
        path, {.name_space = "Game"});
}
