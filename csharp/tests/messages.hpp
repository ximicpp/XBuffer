#ifndef XBUFFER_CSHARP_TESTS_MESSAGES_HPP
#define XBUFFER_CSHARP_TESTS_MESSAGES_HPP

// The message types of the C# tests: the ones of the examples, and Kitchen,
// which holds every kind of field that C# can read.

#include "../../examples/game_protocol.hpp"
#include "../../xbuffer_csharp.hpp"
#include "../../xbuffer_schema_family.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace kitchen {
    enum class Mode : std::uint8_t { idle = 0, run = 1, attack = 2, dead = 7 };
    enum class Level : std::int32_t { low = -5, zero = 0, high = 100 };
    enum class Region : std::uint32_t { none = 0, east = 1000, west = 0x80000001u };
    enum Old : std::int16_t { old_a = 3, old_b = 4 };

    struct Pos { float x; float y; };
    struct Damage { std::int32_t amount; std::int32_t source; };
    struct Heal { std::int32_t amount; };
    struct alignas(8) Mark { std::uint16_t kind; std::uint8_t is; };    // `is`: a C# keyword; padding inside

    using Event = XVariant<Damage, Heal, Mode, std::int64_t>;

    // Without containers: C# values.
    struct Item {
        std::uint32_t id;
        std::uint16_t count;
        bool locked;
        std::byte star;
        std::array<std::int32_t, 3> rolls;
        std::array<Pos, 2> path;
        std::int16_t table[2][3];
        XOptional<std::int32_t> price;
        XOptional<Mode> last;
        Mark mark;
        Event event;
        std::array<bool, 2> seen;
        XSpare<8> spare{};
    };
    struct Hero {
        std::uint32_t id;
        bool alive;
        XString name;
        XVector<Item> bag;
        double power;
        std::array<std::uint16_t, 4> marks;
        XSpare<8> spare{};
    };

    struct Kitchen {
        std::int8_t i8; std::uint8_t u8; std::int16_t i16; std::uint16_t u16;
        std::int32_t i32; std::uint32_t u32; std::int64_t i64; std::uint64_t u64;
        float f32; double f64;
        bool flag; char letter; std::byte raw;
        Mode mode; Level level; Region region; Old old;
        Pos pos;
        Item item;
        Mark mark;
        Hero hero;
        XString title;
        std::array<std::int32_t, 4> quad;
        std::array<Pos, 2> path;
        std::array<XString, 2> tags;
        bool switches[3];
        XOptional<std::int32_t> maybe;
        XOptional<Pos> maybe_pos;
        XOptional<XString> maybe_name;
        XOptional<Hero> maybe_hero;
        Event event;
        XVariant<Pos, XVariantSpare<24>> shape;
        XVector<std::int32_t> scores;
        XVector<double> doubles;
        XVector<char> letters;
        XVector<bool> bits;
        XVector<Mode> modes;
        XVector<Item> items;
        XVector<XOptional<std::int32_t>> maybes;
        XVector<Event> events;
        XVector<std::array<std::int32_t, 3>> triples;
        XVector<XString> lines;
        XVector<XVector<std::int32_t>> grid;
        XVector<Hero> heroes;
        XSet<std::uint32_t> ids;
        XSet<Mode> mode_set;
        XSet<std::int8_t> small;
        XSet<std::uint16_t> ports;
        XSet<std::int64_t> ledger;
        XSet<std::uint64_t> guids;
        XSet<double> points;
        XSet<XString> words;
        XMap<std::uint32_t, std::int32_t> quests;
        XMap<std::uint8_t, double> weights;
        XMap<float, std::int32_t> by_price;
        XMap<Level, Item> by_level;
        XMap<std::uint32_t, Hero> by_id;
        XMap<std::int16_t, XVector<std::int64_t>> groups;
        XMap<XString, std::int32_t> stats;
        XMap<XString, std::int64_t> totals;
        XMap<XString, Hero> by_name;
        XMap<XString, XString> aliases;
        XSpare<16> spare{};
    };

    // Two versions of one type: C# gets the newer one, which reads both.
    struct Profile1 { std::uint64_t id; XString name; XSpare<20> spare{}; };
    struct Profile2 { std::uint64_t id; XString name; std::int32_t rank; bool vip; XSpare<15> spare{}; };

    // A root without containers.
    struct Tick { std::uint64_t frame; bool paused; XSpare<7> spare{}; };
}

XBUFFER_RECORD(kitchen::Pos, x, y)
XBUFFER_RECORD(kitchen::Damage, amount, source)
XBUFFER_RECORD(kitchen::Heal, amount)
XBUFFER_RECORD(kitchen::Mark, kind, is)
XBUFFER_RECORD(kitchen::Item, id, count, locked, star, rolls, path, table, price, last, mark, event, seen, spare)
XBUFFER_RECORD(kitchen::Hero, id, alive, name, bag, power, marks, spare)
XBUFFER_RECORD(kitchen::Kitchen, i8, u8, i16, u16, i32, u32, i64, u64, f32, f64, flag, letter, raw, mode, level,
    region, old, pos, item, mark, hero, title, quad, path, tags, switches, maybe, maybe_pos, maybe_name,
    maybe_hero, event, shape, scores, doubles, letters, bits, modes, items, maybes, events, triples, lines, grid,
    heroes, ids, mode_set, small, ports, ledger, guids, points, words, quests, weights, by_price, by_level, by_id,
    groups, stats, totals, by_name, aliases, spare)
XBUFFER_RECORD(kitchen::Profile1, id, name, spare)
XBUFFER_RECORD(kitchen::Profile2, id, name, rank, vip, spare)
XBUFFER_RECORD(kitchen::Tick, frame, paused, spare)
XBUFFER_REGISTER_SCHEMA_NAME(kitchen::Kitchen, "kitchen.Kitchen")
XBUFFER_REGISTER_SCHEMA_NAME(kitchen::Profile1, "kitchen.Profile")
XBUFFER_REGISTER_SCHEMA_NAME(kitchen::Profile2, "kitchen.Profile")
XBUFFER_REGISTER_SCHEMA_NAME(kitchen::Tick, "kitchen.Tick")
XBUFFER_SCHEMA_FAMILY(kitchen::Profile2, kitchen::Profile1)

XBUFFER_CSHARP_NAME(kitchen::Event, "Event")
XBUFFER_CSHARP_NAME(kitchen::Profile2, "Profile")
XBUFFER_CSHARP_ENUM(kitchen::Region, none, east, west)

// Messages/Messages.g.cs.
inline int generate_messages(const char* path) {
    return xbuffer::csharp::generate<kitchen::Kitchen, kitchen::Profile2, kitchen::Tick, WorldView, MoveOrder, PlayerState>(
        path, {.name_space = "Game"});
}

#endif
