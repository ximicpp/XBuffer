// The tables that ext/untyped.hpp makes from a description at run time against those that the compiler makes from the C++ type,
// the image of an empty message, the order of keys, and a search in a map.
#include <xbuffer/ext/untyped.hpp>
#include <xbuffer/xbuffer.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace xbuffer;
using namespace xbuffer::image;

namespace shapes {

enum class Hand : std::int8_t { below = -1, head, hand };
struct Pos {
    float x;
    float y;
};
struct Cell {
    std::int16_t x;
    std::uint8_t level;
    std::int8_t side;
};
struct Item {
    std::uint32_t id = 7;
    bool bound = true;
    bool worn;
    XString name;
    XOptional<Pos> place;
};
struct Hero {
    std::uint64_t id;
    std::int32_t hp = 100;
    XOptional<XString> title;
    XOptional<Item> hand;
    std::array<Item, 3> belt;
    std::array<bool, 5> marks;
    XVector<Item> bag;
    XMap<Hand, Item> gear;
    XMap<XString, std::uint16_t> skills;
    XMap<std::uint8_t, std::array<double, 4>> small;    // 32 bytes: a value that moves
    XMap<std::uint8_t, std::array<double, 5>> large;
};
struct World {
    std::uint8_t kind;
    XVector<XVector<Hero>> groups;
    XMap<Cell, XMap<std::uint32_t, XString>> cells;
    XVector<Pos> points;
    XSpare<24> spare;
};

}  // namespace shapes
XBUFFER_RECORD(shapes::Pos, x, y)
XBUFFER_RECORD(shapes::Cell, x, level, side)
XBUFFER_RECORD(shapes::Item, id, bound, worn, name, place)
XBUFFER_RECORD(shapes::Hero, id, hp, title, hand, belt, marks, bag, gear, skills, small, large)
XBUFFER_RECORD(shapes::World, kind, groups, cells, points, spare)
XBUFFER_MESSAGE(shapes::World, "test.World")
XBUFFER_CLIENT_MESSAGE(shapes::Cell, "test.Cell")
XBUFFER_MESSAGE(shapes::Hero, "test.Hero")

namespace {

using namespace shapes;

void require(bool ok, const char* what) {
    if (!ok) {
        std::printf("test_made_types: FAILED: %s\n", what);
        std::exit(1);
    }
}

// As the program in another language does it: each type once, its parts first. Types stay to the end, and something has to know
// them until then: the leak checker looks for that.
const image::Type& make(const image::Type& type) {
    static auto& made = *new std::map<const image::Type*, const image::Type*>;
    const image::Type*& result = made[&type];
    if (result == nullptr) {
        image::Type copy = type;
        if (type.has_element()) {
            copy.element = &make(*type.element);
        }
        if (type.has_value()) {
            copy.value = &make(*type.value);
        }
        if (type.kind == Kind::record) {
            Field* const fields = take_constants<Field>(type.count);
            for (std::uint32_t i = 0; i != type.count; ++i) {
                fields[i] = {type.fields[i].name, type.fields[i].offset, &make(*type.fields[i].type)};
            }
            copy.fields = fields;
        }
        result = &make_type(copy, type.kind == Kind::record ? bytes_at(type.start) : nullptr).type;
    }
    return *result;
}

bool same(const Table* made, const Table* expected);
bool same(const Contents& made, const Contents& expected) {
    return made.kind == expected.kind && made.plain == expected.plain && made.map.key == expected.map.key &&
           made.map.value == expected.map.value && made.map.stays == expected.map.stays && made.stride == expected.stride &&
           made.key->kind == expected.key->kind && made.key->size == expected.key->size && same(made.element, expected.element) &&
           same(made.value, expected.value);
}
bool same(const Table* made, const Table* expected) {
    if (made == nullptr || expected == nullptr) {
        return made == expected;
    }
    if (made->size != expected->size || made->slot_count != expected->slot_count || made->flag_count != expected->flag_count) {
        return false;
    }
    for (std::uint32_t i = 0; i != made->slot_count; ++i) {
        if (made->slots[i].offset != expected->slots[i].offset || !same(made->slots[i].contents, expected->slots[i].contents)) {
            return false;
        }
    }
    for (std::uint32_t i = 0; i != made->flag_count; ++i) {
        const Flag &a = made->flags[i], &b = expected->flags[i];
        if (a.offset != b.offset || a.count != b.count || a.value != b.value || a.rest != b.rest) {
            return false;
        }
    }
    // Null and all zeros are the same.
    const auto byte = [](const void* start, std::uint32_t at) { return start != nullptr ? bytes_at(start)[at] : std::byte{0}; };
    for (std::uint32_t at = 0; at != made->size; ++at) {
        if (byte(made->start, at) != byte(expected->start, at)) {
            return false;
        }
    }
    return true;
}

template <class T>
const Table& check_message() {
    const Message& message = message_of<T>();
    const Message described{message.name, &make(*message.type), message.to_players};
    static const Table& made = make_message(described);
    const Table& expected = MessageLayout<T>::TABLE;
    require(same(&made, &expected), "the tables of a message");
    require(made.fingerprint == expected.fingerprint && made.fingerprint == fingerprint<T>(), "the fingerprint");
    require(made.message->to_players == message.to_players && made.message->name == message.name, "the message");
    require(std::memcmp(made.empty, expected.empty, root_end(expected)) == 0, "the empty message");
    require(load<std::uint64_t>(bytes_at(made.empty) - sizeof(Room)) == 0, "what is in front of the empty message");
    return made;
}

void check_keys() {
    const Cell cells[]{{-300, 5, 1}, {-2, 0, 1}, {-2, 1, -1}, {-2, 1, 0}, {4, 0, 0}, {4, 200, 0}};
    const image::Type& cell = make(type_of<Cell>());
    const Contents& contents = made_of(make(type_of<XMap<Cell, std::uint32_t>>())).contents;
    for (std::size_t a = 0; a != std::size(cells); ++a) {
        for (std::size_t b = 0; b != std::size(cells); ++b) {
            const int order = compare_any_keys(cell, bytes_at(&cells[a]), bytes_at(&cells[b]));
            require((order < 0) == (a < b) && (order > 0) == (a > b), "the order of records");
            const int same_order = compare_keys<type_of<Cell>()>(bytes_at(&cells[a]), bytes_at(&cells[b]));
            require((order < 0) == (same_order < 0) && (order > 0) == (same_order > 0), "the order that the compiler makes");
        }
    }
    require(contents.key == &cell && contents.map.values(6, false) == 24, "the block of a map with records as keys");
    const Hand below = Hand::below, head = Hand::head;
    require(compare_any_keys(make(type_of<Hand>()), bytes_at(&below), bytes_at(&head)) < 0, "the order of an enum with a sign");
}

}  // namespace

int main() {
    const Table& world = check_message<World>();
    check_message<Hero>();
    check_message<Cell>();
    require(same(&world, &MessageLayout<World>::TABLE) && !same(&world, &MessageLayout<Hero>::TABLE), "different tables");
    check_keys();
    std::printf("test_made_types: passed\n");
    return 0;
}
