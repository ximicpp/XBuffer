// The examples of docs/rewrite/FINGERPRINT.md: the compiler's fingerprints against those of fingerprints.py. Compiled only.
#include <xbuffer/ext/evolution.hpp>
#include <xbuffer/xbuffer.hpp>

#include <array>
#include <cstdint>

using namespace xbuffer;

namespace example {

enum class Color : std::uint8_t { red, green };
enum Mode : std::int32_t { idle = -1, busy = 1 };
enum class Layer : std::uint32_t { ground, air };

struct Point {
    float x;
    float y;
};
struct Place {
    float x;
    float y;
};
struct Cell {
    std::int32_t x;
    std::int32_t y;
    Layer layer;
};

struct Scalars {
    std::uint8_t a;
    short b;
    unsigned c;
    long long d;
    float e;
    double f;
    bool g;
    char h;
};
struct Signed {
    int value;
};
struct Unsigned {
    unsigned value;
};
struct Enums {
    Color color;
    Mode mode;
};
struct Padded {
    std::uint8_t a;
    std::uint32_t b;
    std::uint8_t c;
};
struct Text {
    XString text;
};
struct Lists {
    XVector<std::uint32_t> ids;
    XVector<XString> names;
    XVector<XVector<std::int16_t>> rows;
};
struct Nested {
    Point first;
    std::uint32_t id;
    Point second;
};
struct NestedRenamed {
    Place first;
    std::uint32_t id;
    Place second;
};
struct OtherName {
    Point first;
    std::uint32_t id;
    Point second;
};
struct Maps {
    XMap<std::uint32_t, std::int32_t> counts;
    XMap<XString, Point> places;
    XMap<Color, XVector<std::uint8_t>> colors;
};
struct RecordKey {
    XMap<Cell, std::uint64_t> tiles;
};
struct Optionals {
    XOptional<std::int32_t> level;
    XOptional<Point> place;
    XOptional<XString> title;
};
struct Arrays {
    std::array<std::uint16_t, 3> rgb;
    std::array<std::array<float, 2>, 2> matrix;
    std::array<XString, 2> names;
};
struct Spare1 {
    std::uint64_t id;
    XSpare<16> spare;
};
struct Spare2 {
    std::uint64_t id;
    std::int32_t level;
    XSpare<12> spare;
};
struct Spare3 {
    std::uint64_t id;
    std::int32_t level;
    std::uint16_t wins;
    std::uint16_t losses;
    XSpare<8> spare;
};
struct Row1 {
    std::uint32_t id;
    XSpare<8> spare;
};
struct Row2 {
    std::uint32_t id;
    std::uint32_t count;
    XSpare<4> spare;
};
struct Rows1 {
    XVector<Row1> rows;
};
struct Rows2 {
    XVector<Row2> rows;
};

struct Hero {
    std::uint32_t id;
    std::int32_t hp;
    XString name;
    XVector<std::uint32_t> skills;
};
struct March {
    std::uint64_t target;
    std::uint32_t arrives;
};
struct Unit {
    std::uint64_t id;
    Point pos;
    XVector<Hero> heroes;
    XMap<std::uint32_t, std::int32_t> items;
    XOptional<March> march;
    XSpare<16> spare;
};

}  // namespace example

XBUFFER_RECORD(example::Point, x, y)
XBUFFER_RECORD(example::Place, x, y)
XBUFFER_RECORD(example::Cell, x, y, layer)
XBUFFER_RECORD(example::Scalars, a, b, c, d, e, f, g, h)
XBUFFER_RECORD(example::Signed, value)
XBUFFER_RECORD(example::Unsigned, value)
XBUFFER_RECORD(example::Enums, color, mode)
XBUFFER_RECORD(example::Padded, a, b, c)
XBUFFER_RECORD(example::Text, text)
XBUFFER_RECORD(example::Lists, ids, names, rows)
XBUFFER_RECORD(example::Nested, first, id, second)
XBUFFER_RECORD(example::NestedRenamed, first, id, second)
XBUFFER_RECORD(example::OtherName, first, id, second)
XBUFFER_RECORD(example::Maps, counts, places, colors)
XBUFFER_RECORD(example::RecordKey, tiles)
XBUFFER_RECORD(example::Optionals, level, place, title)
XBUFFER_RECORD(example::Arrays, rgb, matrix, names)
XBUFFER_RECORD(example::Spare1, id, spare)
XBUFFER_RECORD(example::Spare2, id, level, spare)
XBUFFER_RECORD(example::Spare3, id, level, wins, losses, spare)
XBUFFER_RECORD(example::Row1, id, spare)
XBUFFER_RECORD(example::Row2, id, count, spare)
XBUFFER_RECORD(example::Rows1, rows)
XBUFFER_RECORD(example::Rows2, rows)
XBUFFER_RECORD(example::Hero, id, hp, name, skills)
XBUFFER_RECORD(example::March, target, arrives)
XBUFFER_RECORD(example::Unit, id, pos, heroes, items, march, spare)

XBUFFER_MESSAGE(example::Scalars, "example.Scalars")
XBUFFER_MESSAGE(example::Signed, "example.Number")
XBUFFER_MESSAGE(example::Unsigned, "example.Number")
XBUFFER_MESSAGE(example::Enums, "example.Enums")
XBUFFER_MESSAGE(example::Padded, "example.Padded")
XBUFFER_MESSAGE(example::Text, "example.Text")
XBUFFER_MESSAGE(example::Lists, "example.Lists")
XBUFFER_MESSAGE(example::Nested, "example.Nested")
XBUFFER_MESSAGE(example::NestedRenamed, "example.Nested")
XBUFFER_MESSAGE(example::OtherName, "example.OtherName")
XBUFFER_MESSAGE(example::Maps, "example.Maps")
XBUFFER_MESSAGE(example::RecordKey, "example.RecordKey")
XBUFFER_MESSAGE(example::Optionals, "example.Optionals")
XBUFFER_MESSAGE(example::Arrays, "example.Arrays")
XBUFFER_MESSAGE(example::Spare1, "example.Spare")
XBUFFER_CLIENT_MESSAGE(example::Spare2, "example.Spare")
XBUFFER_MESSAGE(example::Spare3, "example.Spare")
XBUFFER_MESSAGE(example::Rows1, "example.Rows")
XBUFFER_MESSAGE(example::Rows2, "example.Rows")
XBUFFER_MESSAGE(example::Unit, "game.Unit")

XBUFFER_EVOLVES(example::Spare2, example::Spare1)
XBUFFER_EVOLVES(example::Spare3, example::Spare2)
XBUFFER_EVOLVES(example::Row2, example::Row1)

#define EXAMPLE(TYPE, SIZE, FINGERPRINT)            \
    static_assert(sizeof(example::TYPE) == (SIZE)); \
    static_assert(fingerprint<example::TYPE>() == (FINGERPRINT), #TYPE);
#include "fingerprints.inc"
#undef EXAMPLE

static_assert(fingerprint<example::Signed>() != fingerprint<example::Unsigned>());
static_assert(fingerprint<example::Nested>() == fingerprint<example::NestedRenamed>());
static_assert(fingerprint<example::Nested>() != fingerprint<example::OtherName>());
static_assert(fingerprint<example::Spare1>() == fingerprint<example::Spare2>());
static_assert(fingerprint<example::Spare1>() == fingerprint<example::Spare3>());
static_assert(fingerprint<example::Rows1>() == fingerprint<example::Rows2>());
