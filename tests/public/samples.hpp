// The types and the contents of the messages in tests/format/samples, for test_samples.cpp. They stay as they are: what is
// here says what the files contain. A type is a template as in game.hpp: with the containers of std, those of the library, and
// again as a type that is exchanged with players.
#pragma once

#include "game.hpp"

#include <xbuffer/ext/evolution.hpp>

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>

namespace sample {

using lib::XSpare;

enum class Color : std::uint8_t { red, green, blue };
enum class Level : std::int32_t { low = -1, normal, high };

template <class In>
struct Point {
    float x;
    float y;
};
template <class In>
struct Key {
    std::uint16_t zone;
    std::int16_t row;
    std::uint32_t number;

    friend auto operator<=>(const Key&, const Key&) = default;
};
template <class In>
struct Part {
    std::uint32_t id;
    std::int32_t count;
    typename In::String name;
    typename In::template Vector<std::uint16_t> marks;
    typename In::template Optional<float> weight;
};

// Every kind of field, and every kind of element, key and value.
template <class In>
struct Kinds {
    std::uint64_t u64;
    std::int64_t i64;
    double f64;
    std::uint32_t u32;
    std::int32_t i32;
    float f32;
    std::uint16_t u16;
    std::int16_t i16;
    std::uint8_t u8;
    std::int8_t i8;
    bool yes;
    bool no;
    char letter;
    Color color;
    std::uint16_t number = 7;
    Level level;
    Point<In> point;
    typename In::String none;
    typename In::String one;
    typename In::String seven;
    typename In::String eight;
    typename In::String fifteen;
    typename In::String odd;
    typename In::template Vector<std::uint8_t> bytes;
    typename In::template Vector<double> reals;
    typename In::template Vector<bool> flags;
    typename In::template Vector<typename In::String> words;
    typename In::template Vector<Part<In>> parts;
    typename In::template Vector<typename In::template Vector<std::uint32_t>> rows;
    typename In::template Vector<Key<In>> keys;
    typename In::template Vector<std::uint64_t> nothing;
    typename In::template Map<std::uint32_t, std::int32_t> by_u32;
    typename In::template Map<std::int16_t, std::int64_t> by_i16;  // padding behind a key
    typename In::template Map<Level, typename In::String> by_level;
    typename In::template Map<Key<In>, std::uint8_t> by_key;       // padding behind a value
    typename In::template Map<typename In::String, Part<In>> by_text;
    typename In::template Map<std::uint8_t,
                              typename In::template Map<typename In::String, typename In::template Vector<std::uint16_t>>> nested;
    typename In::template Optional<std::uint32_t> some;
    typename In::template Optional<std::uint32_t> missing;
    typename In::template Optional<typename In::String> text;
    typename In::template Optional<Part<In>> part;
    typename In::template Optional<typename In::template Vector<std::uint8_t>> list;
    typename In::template Optional<double> real;
    std::array<std::uint16_t, 4> four;
    std::array<typename In::String, 2> two;
    std::array<Point<In>, 2> line;
    std::array<typename In::template Optional<std::uint16_t>, 2> maybe;
    XSpare<8> spare;
};
inline constexpr const char* PART = "{id u32, count i32, name string, marks [u16], weight ?f32}";
inline constexpr const char* KEY = "{zone u16, row i16, number u32}";
inline constexpr const char* KINDS =
    "sample.Kinds {u64 u64, i64 i64, f64 f64, u32 u32, i32 i32, f32 f32, u16 u16, i16 i16, u8 u8, i8 i8, yes bool, no bool, "
    "letter char, color enum_u8, number u16, level enum_i32, point {x f32, y f32}, none string, one string, seven string, "
    "eight string, fifteen string, odd string, bytes [u8], reals [f64], flags [bool], words [string], parts [PART], "
    "rows [[u32]], keys [KEY], nothing [u64], by_u32 <u32 i32>, by_i16 <i16 i64>, by_level <enum_i32 string>, by_key <KEY u8>, "
    "by_text <string PART>, nested <u8 <string [u16]>>, some ?u32, missing ?u32, text ?string, part ?PART, list ?[u8], "
    "real ?f64, four 4*u16, two 2*string, line 2*{x f32, y f32}, maybe 2*?u16, spare spare8}";

// A message that is changed many times. The values of the first five maps have containers, so they stay where they are.
template <class In>
struct Town {
    std::uint64_t id;
    std::uint32_t tick;
    std::uint32_t phase;
    typename In::String name;
    typename In::template Vector<std::uint32_t> log;
    typename In::template Vector<Part<In>> parts;
    typename In::template Map<typename In::String, typename In::template Vector<std::uint16_t>> by_text;
    typename In::template Map<std::int16_t, typename In::String> by_row;
    typename In::template Map<Key<In>, typename In::String> by_key;
    typename In::template Map<std::uint64_t, typename In::template Vector<double>> by_id;
    typename In::template Map<std::uint8_t, typename In::String> in_order;
    typename In::template Map<std::uint32_t, std::int32_t> counts;
};
inline constexpr const char* TOWN =
    "sample.Town {id u64, tick u32, phase u32, name string, log [u32], parts [PART], by_text <string [u16]>, by_row <i16 string>, "
    "by_key <KEY string>, by_id <u64 [f64]>, in_order <u8 string>, counts <u32 i32>}";

// Records with padding of their own.
template <class In>
struct Gap {
    std::uint8_t kind;
    std::uint32_t id;
    std::uint16_t end;
};
template <class In>
struct Gaps {
    std::uint8_t kind;
    std::uint64_t id;
    typename In::template Vector<Gap<In>> list;
};
inline constexpr const char* GAPS = "sample.Gaps {kind u8, id u64, list [{kind u8, id u32, end u16}]}";

// One line of versions, of a message and of a record inside it.
template <class In>
struct Stats1 {
    std::int32_t attack;
    XSpare<4> rest;
};
template <class In>
struct Stats2 {
    std::int32_t attack;
    std::int16_t defense;
    bool ready;
    XSpare<1> rest;
};
template <class In>
struct Player1 {
    std::uint64_t id;
    typename In::String name;
    typename In::template Vector<Stats1<In>> stats;
    XSpare<16> rest;
};
template <class In>
struct Player2 {
    std::uint64_t id;
    typename In::String name;
    typename In::template Vector<Stats2<In>> stats;
    std::uint32_t guild;
    XSpare<12> rest;
};
template <class In>
struct Player3 {
    std::uint64_t id;
    typename In::String name;
    typename In::template Vector<Stats2<In>> stats;
    std::uint32_t guild;
    typename In::template Optional<std::uint32_t> rank;
    bool online;
    XSpare<3> rest;
};
inline constexpr const char* PLAYER1 =
    "sample.Player {id u64, name string, stats [{attack i32, rest spare4}], rest spare16}";
inline constexpr const char* PLAYER2 =
    "sample.Player {id u64, name string, stats [STATS2], guild u32, rest spare12} "
    "from {id u64, name string, stats [{attack i32, rest spare4}], rest spare16}";
inline constexpr const char* PLAYER3 =
    "sample.Player {id u64, name string, stats [STATS2], guild u32, rank ?u32, online bool, rest spare3} "
    "from {id u64, name string, stats [STATS2], guild u32, rest spare12} "
    "from {id u64, name string, stats [{attack i32, rest spare4}], rest spare16}";
inline constexpr const char* STATS2 =
    "{attack i32, defense i16, ready bool, rest spare1} from {attack i32, rest spare4}";

// Without containers, for fixed messages: one with padding, and one line of versions.
template <class In>
struct Hit {
    std::uint8_t kind;
    std::uint64_t target;
    bool critical;
    Color color;
    float damage;
    std::array<std::int16_t, 3> path;
    typename In::template Optional<std::uint32_t> combo;
    typename In::template Optional<Gap<In>> thrown;
    typename In::template Optional<double> missing;
    char grade;
};
template <class In>
struct Move1 {
    std::uint32_t unit;
    XSpare<12> rest;
};
template <class In>
struct Move2 {
    std::uint32_t unit;
    typename In::template Optional<std::uint16_t> speed;
    bool run;
    XSpare<7> rest;
};
inline constexpr const char* HIT =
    "sample.Hit {kind u8, target u64, critical bool, color enum_u8, damage f32, path 3*i16, combo ?u32, "
    "thrown ?{kind u8, id u32, end u16}, missing ?f64, grade char}";
inline constexpr const char* MOVE1 = "sample.Move {unit u32, rest spare12}";
inline constexpr const char* MOVE2 =
    "sample.Move {unit u32, speed ?u16, run bool, rest spare7} from {unit u32, rest spare12}";

GAME_FIELDS(Point, a, b)
GAME_FIELDS(Key, a, b, c)
GAME_FIELDS(Part, a, b, c, d, e)
GAME_FIELDS(Kinds, a01, a02, a03, a04, a05, a06, a07, a08, a09, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22,
            a23, a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36, a37, a38, a39, a40, a41, a42, a43, a44, a45, a46,
            a47, a48)
GAME_FIELDS(Town, a, b, c, d, e, f, g, h, i, j, k, l)
GAME_FIELDS(Gap, a, b, c)
GAME_FIELDS(Gaps, a, b, c)
GAME_FIELDS(Stats1, a, b)
GAME_FIELDS(Stats2, a, b, c, d)
GAME_FIELDS(Player1, a, b, c, d)
GAME_FIELDS(Player2, a, b, c, d, e)
GAME_FIELDS(Player3, a, b, c, d, e, f, g)
GAME_FIELDS(Hit, a, b, c, d, e, f, g, h, i, j)
GAME_FIELDS(Move1, a, b)
GAME_FIELDS(Move2, a, b, c, d)

// The type of a message as the files spell it.
inline std::string spell(std::string text) {
    for (const auto& [word, meaning] : {std::pair{"PART", PART}, {"KEY", KEY}, {"STATS2", STATS2}}) {
        for (std::size_t at; (at = text.find(word)) != std::string::npos;) {
            text.replace(at, std::strlen(word), meaning);
        }
    }
    return text;
}
#define SAMPLE_TYPE(T, TEXT) \
    template <class In> \
    std::string spelled(const T<In>*) { \
        return spell(TEXT); \
    } \
    template <class In> \
    checker::Message describe(const T<In>* type) { \
        return checker::parse(spelled(type)); \
    }
SAMPLE_TYPE(Kinds, KINDS)
SAMPLE_TYPE(Town, TOWN)
SAMPLE_TYPE(Gaps, GAPS)
SAMPLE_TYPE(Player1, PLAYER1)
SAMPLE_TYPE(Player2, PLAYER2)
SAMPLE_TYPE(Player3, PLAYER3)
SAMPLE_TYPE(Hit, HIT)
SAMPLE_TYPE(Move1, MOVE1)
SAMPLE_TYPE(Move2, MOVE2)
#undef SAMPLE_TYPE

// ---------------------------------------------------------------- contents

template <auto N>
void fill_spare(XSpare<N>& spare, int first) {
    int value = first;
    for (auto& byte : spare.bytes) {
        byte = static_cast<typename XSpare<N>::Byte>(value++);
    }
}

// `in` is the message, or game::Direct for a model.
template <class M, class P>
void fill_part(M&& in, P& part, std::uint32_t id, std::string_view name, std::size_t marks) {
    part.id = id;
    part.count = -static_cast<std::int32_t>(id);
    in[part.name] = name;
    in[part.marks].clear();
    for (std::size_t i = 0; i != marks; ++i) {
        in[part.marks].push_back(static_cast<std::uint16_t>(id + i));
    }
    if (id % 2 == 0) {
        part.weight = static_cast<float>(id) / 4;
    } else {
        part.weight.reset();
    }
}

template <class M, class In>
void fill(M&& in, Kinds<In>& k) {
    k.u64 = 0x0102'0304'0506'0708;
    k.i64 = -0x0102'0304'0506'0708;
    k.f64 = -1234.5;
    k.u32 = 0xfedc'ba98;
    k.i32 = -2;
    k.f32 = 0.1F;
    k.u16 = 0xfffe;
    k.i16 = -300;
    k.u8 = 200;
    k.i8 = -100;
    k.yes = true;
    k.letter = 'x';
    k.color = Color::blue;
    k.number = 1000;
    k.level = Level::low;
    k.point = {1.5F, -2.5F};
    in[k.one] = "1";
    in[k.seven] = "0123456";
    in[k.eight] = "01234567";
    in[k.fifteen] = "0123456789abcde";
    in[k.odd] = std::string_view("Z\xc3\xbcrich \"\\\0\n end", 16);
    for (int i = 0; i != 5; ++i) {
        in[k.bytes].push_back(static_cast<std::uint8_t>(250 + i));
        in[k.reals].push_back(i / 8.0);
        in[k.flags].push_back(i % 2 == 0);
    }
    in[k.words].emplace_back();
    in[k.words].emplace_back("short");
    in[k.words].emplace_back("a word that needs a block of its own");
    fill_part(in, in[k.parts].emplace_back(), 1, "first", 3);
    fill_part(in, in[k.parts].emplace_back(), 2, "the second part", 0);
    for (std::uint32_t row = 0; row != 3; ++row) {
        auto& numbers = in[k.rows].emplace_back();
        for (std::uint32_t i = 0; i != row; ++i) {
            in[numbers].push_back(10 * row + i);
        }
    }
    in[k.keys].push_back({1, -1, 1});
    in[k.keys].push_back({2, -2, 2});
    for (const std::uint32_t key : {0xffff'fffeU, 3U, 0x8000'0000U, 0U}) {
        in[k.by_u32][key] = static_cast<std::int32_t>(key);
    }
    for (const int key : {5, -5, 0, 300, -300}) {
        in[k.by_i16][static_cast<std::int16_t>(key)] = key;
    }
    in[in[k.by_level][Level::high]] = "high";
    in[in[k.by_level][Level::low]] = "lower than the others";
    in[in[k.by_level][Level::normal]].clear();
    in[k.by_key][{1, 2, 3}] = 1;
    in[k.by_key][{1, -2, 3}] = 2;
    in[k.by_key][{0, 0, 0xffff'ffff}] = 3;
    // Ordered by unsigned bytes, and a prefix comes first.
    fill_part(in, in[k.by_text]["\xc3\xa9t\xc3\xa9"], 3, "summer", 1);
    fill_part(in, in[k.by_text]["zone"], 4, "", 2);
    fill_part(in, in[k.by_text]["a key that needs a block"], 6, "a name that needs one too", 5);
    fill_part(in, in[k.by_text]["zon"], 5, "prefix", 0);
    in[in[in[k.nested][9]]["nine"]].push_back(9);
    in[in[in[k.nested][1]]["one"]].push_back(1);
    in[in[in[k.nested][1]]["eleven"]].push_back(11);
    in[in[k.nested][4]].clear();
    k.some = 0U;
    in[k.text] = "a text that may be missing";
    fill_part(in, in[k.part].emplace(), 8, "optional", 2);
    in[in[k.list].emplace()].push_back(1);
    k.real = 0.5;
    k.four = {1, 2, 3, 0xffff};
    in[k.two[1]] = "the second of two";
    k.line = {Point<In>{0.0F, -0.0F}, Point<In>{3.0F, 4.0F}};
    k.maybe[1] = std::uint16_t{513};
    fill_spare(k.spare, 0xa0);
}

// What happens to a town in one step. The keys of a map come in no order, until it has all of them.
inline constexpr std::uint32_t TOWN_STEPS = 60;
template <class M, class In>
void change(M&& in, Town<In>& town, std::uint32_t step) {
    const auto text = [&](std::uint32_t number) {
        const std::string digits = std::to_string(number * 37 % 101);
        return number % 4 == 0 ? digits + " with more characters" : digits;
    };
    const auto key = [&](std::uint32_t from, std::uint32_t count) { return (step + from) * 11 % count; };
    town.id = 0x1000'0000'0000 + step;
    town.tick = step;
    town.phase = step % 5;
    in[town.name] = text(step);
    in[town.log].push_back(step * step);
    if (step % 16 == 15) {
        in[town.log].resize(in[town.log].size() / 2);
    }
    auto&& parts = in[town.parts];
    fill_part(in, parts.emplace_back(), step, text(step + 1), step % 7);
    if (step % 4 == 3 && parts.size() > 4) {
        parts.erase(parts.begin() + 1);
        parts.pop_back();
        parts.pop_back();
    }
    in[in[town.by_text]["key " + text(key(0, 47))]].push_back(static_cast<std::uint16_t>(step));
    in[in[town.by_row][static_cast<std::int16_t>(static_cast<int>(key(0, 53)) - 26)]] = text(step + 2);
    const Key<In> cell{static_cast<std::uint16_t>(key(0, 5)), static_cast<std::int16_t>(-static_cast<int>(key(0, 9))), step % 2};
    in[in[town.by_key][cell]] = text(step + 3);
    if (step % 6 == 5) {
        in[town.by_text].erase("key " + text(key(20, 47)));
        in[town.by_row].erase(static_cast<std::int16_t>(static_cast<int>(key(20, 53)) - 26));
    }
    if (step % 4 == 0) {
        in[in[town.by_id][std::uint64_t{step} << 40]].resize(step % 8 == 0 ? 2 : 0);
    }
    if constexpr (!std::is_same_v<In, game::Std>) {   // room for many more keys than there are
        if (step % 20 == 19) {
            in[town.by_id].reserve(in[town.by_id].size() + 22);
        }
    }
    in[in[town.in_order][static_cast<std::uint8_t>(step)]] = text(step);
    in[town.counts][key(0, 17)] += static_cast<std::int32_t>(step);
}

template <class M, class In>
void fill(M&& in, Gaps<In>& gaps) {
    gaps.kind = 1;
    gaps.id = 2;
    in[gaps.list].push_back({3, 4, 5});
    in[gaps.list].push_back({6, 7, 8});
}

template <class M, class In>
void fill(M&& in, Player1<In>& player) {
    player.id = 1;
    in[player.name] = "of version 1";
    in[player.stats].emplace_back().attack = 11;
    in[player.stats].emplace_back().attack = -12;
}
template <class M, class In>
void fill(M&& in, Player2<In>& player) {
    player.id = 2;
    in[player.name] = "of version 2";
    auto& stats = in[player.stats].emplace_back();
    stats.attack = 21;
    stats.defense = -22;
    stats.ready = true;
    player.guild = 23;
}
template <class M, class In>
void fill(M&& in, Player3<In>& player) {
    player.id = 3;
    in[player.name] = "of version 3";
    in[player.stats].emplace_back().defense = 31;
    player.guild = 32;
    player.rank = 33U;
    player.online = true;
    fill_spare(player.rest, 0xb0);
}

// Fixed messages have no containers.
template <class In>
void fill(Hit<In>& hit) {
    hit.kind = 3;
    hit.target = 0x0102'0304'0506'0708;
    hit.critical = true;
    hit.color = Color::green;
    hit.damage = 2.5F;
    hit.path = {-1, 0, 256};
    hit.combo = 9U;
    hit.thrown = Gap<In>{1, 2, 3};
    hit.grade = 'A';
}
template <class In>
void fill(Move1<In>& move) {
    move.unit = 0x1122'3344;
}
template <class In>
void fill(Move2<In>& move) {
    move.unit = 0x1122'3344;
    move.speed = std::uint16_t{0x0506};
    move.run = true;
    fill_spare(move.rest, 0xc0);
}

}  // namespace sample

GAME_RECORD(sample::Point, x, y)
GAME_RECORD(sample::Key, zone, row, number)
GAME_RECORD(sample::Part, id, count, name, marks, weight)
GAME_RECORD(sample::Kinds, u64, i64, f64, u32, i32, f32, u16, i16, u8, i8, yes, no, letter, color, number, level, point, none, one,
            seven, eight, fifteen, odd, bytes, reals, flags, words, parts, rows, keys, nothing, by_u32, by_i16, by_level, by_key,
            by_text, nested, some, missing, text, part, list, real, four, two, line, maybe, spare)
GAME_RECORD(sample::Town, id, tick, phase, name, log, parts, by_text, by_row, by_key, by_id, in_order, counts)
GAME_RECORD(sample::Gap, kind, id, end)
GAME_RECORD(sample::Gaps, kind, id, list)
GAME_RECORD(sample::Stats1, attack, rest)
GAME_RECORD(sample::Stats2, attack, defense, ready, rest)
GAME_RECORD(sample::Player1, id, name, stats, rest)
GAME_RECORD(sample::Player2, id, name, stats, guild, rest)
GAME_RECORD(sample::Player3, id, name, stats, guild, rank, online, rest)
GAME_RECORD(sample::Hit, kind, target, critical, color, damage, path, combo, thrown, missing, grade)
GAME_RECORD(sample::Move1, unit, rest)
GAME_RECORD(sample::Move2, unit, speed, run, rest)

#define SAMPLE_EVOLVES(NEW, OLD) \
    XBUFFER_EVOLVES(NEW<game::Lib>, OLD<game::Lib>) \
    XBUFFER_EVOLVES(NEW<game::Marked>, OLD<game::Marked>)
SAMPLE_EVOLVES(sample::Stats2, sample::Stats1)
SAMPLE_EVOLVES(sample::Player2, sample::Player1)
SAMPLE_EVOLVES(sample::Player3, sample::Player2)
SAMPLE_EVOLVES(sample::Move2, sample::Move1)
#undef SAMPLE_EVOLVES

XBUFFER_MESSAGE(sample::Kinds<game::Lib>, "sample.Kinds")
XBUFFER_CLIENT_MESSAGE(sample::Kinds<game::Marked>, "sample.Kinds")
XBUFFER_MESSAGE(sample::Town<game::Lib>, "sample.Town")
XBUFFER_CLIENT_MESSAGE(sample::Town<game::Marked>, "sample.Town")
XBUFFER_MESSAGE(sample::Gaps<game::Lib>, "sample.Gaps")
XBUFFER_MESSAGE(sample::Player1<game::Lib>, "sample.Player")
XBUFFER_CLIENT_MESSAGE(sample::Player1<game::Marked>, "sample.Player")
XBUFFER_MESSAGE(sample::Player2<game::Lib>, "sample.Player")
XBUFFER_CLIENT_MESSAGE(sample::Player2<game::Marked>, "sample.Player")
XBUFFER_MESSAGE(sample::Player3<game::Lib>, "sample.Player")
XBUFFER_CLIENT_MESSAGE(sample::Player3<game::Marked>, "sample.Player")
XBUFFER_MESSAGE(sample::Hit<game::Lib>, "sample.Hit")
XBUFFER_MESSAGE(sample::Move1<game::Lib>, "sample.Move")
XBUFFER_MESSAGE(sample::Move2<game::Lib>, "sample.Move")
