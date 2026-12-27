// Maps whose values have containers: their entries stay where they are when others come and go, and signposts tell their
// order. Every kind of key, compared with std::map after each step, and with the format after each edit(): through copies and
// messages, with and without the mark, and while there is no memory.
//
//   test_maps [SEED [SCOPES]]
#include "heap.hpp"
#include "verify.hpp"

#include <xbuffer/image.hpp>

#include <array>
#include <compare>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace game {

template <class In>
struct Cell {
    std::int32_t x;
    std::int16_t y;
    Rank rank;
    friend auto operator<=>(const Cell&, const Cell&) = default;
};
template <class In>
struct Owner {
    std::uint32_t id;
    typename In::String name;
    typename In::template Vector<std::uint16_t> marks;
};
template <class In>
struct Maps {
    typename In::template Map<std::uint8_t, Owner<In>> bytes;
    typename In::template Map<std::int16_t, Owner<In>> shorts;
    typename In::template Map<std::uint32_t, Owner<In>> numbers;
    typename In::template Map<std::int64_t, Owner<In>> large;
    typename In::template Map<Rank, Owner<In>> ranks;
    typename In::template Map<Cell<In>, Owner<In>> cells;
    typename In::template Map<typename In::String, Owner<In>> texts;
    typename In::template Map<std::uint32_t, typename In::template Map<std::uint16_t, typename In::String>> nested;
    typename In::String last;
};

GAME_FIELDS(Cell, a, b, c)
GAME_FIELDS(Owner, a, b, c)
GAME_FIELDS(Maps, a, b, c, d, e, f, g, h, i)

template <class In>
checker::Message describe(const Maps<In>*) {
    std::string text =
        "test.Maps {bytes <u8 OWNER>, shorts <i16 OWNER>, numbers <u32 OWNER>, large <i64 OWNER>, ranks <enum_u16 OWNER>, "
        "cells <{x i32, y i16, rank enum_u16} OWNER>, texts <string OWNER>, nested <u32 <u16 string>>, last string}";
    for (std::size_t at; (at = text.find("OWNER")) != std::string::npos;) {
        text.replace(at, 5, "{id u32, name string, marks [u16]}");
    }
    return checker::parse(text);
}

}  // namespace game

GAME_RECORD(game::Cell, x, y, rank)
GAME_RECORD(game::Owner, id, name, marks)
GAME_RECORD(game::Maps, bytes, shorts, numbers, large, ranks, cells, texts, nested, last)
TEST_MESSAGE(game::Maps<game::Lib>, "test.Maps")
TEST_CLIENT_MESSAGE(game::Maps<game::Marked>, "test.Maps")

namespace {

using test::Random;
using Model = game::Maps<game::Std>;

constexpr std::size_t MAPS = 8;
std::array<int, MAPS> gInOrder{}, gInNoOrder{};  // maps of more than one entry that were seen

// Key number n for a map of std. Neighbours are far from each other, and many texts begin with the same characters.
template <class K>
K key_number(std::uint32_t n) {
    const std::uint32_t scattered = n * 2654435761u;
    if constexpr (std::is_same_v<K, std::string>) {
        constexpr std::string_view STARTS[] = {"", "k", "sevench", "eight ch", "a start that many texts have ", "\xff\x80"};
        std::string text(STARTS[n % 6]);
        return n < 6 ? text : text + static_cast<char>(scattered >> 24) + std::to_string(n);
    } else if constexpr (std::is_class_v<K>) {
        return {static_cast<std::int32_t>(n % 3) - 1, static_cast<std::int16_t>(scattered >> 30), static_cast<game::Rank>(n)};
    } else if constexpr (std::is_enum_v<K> || sizeof(K) < 4) {
        return static_cast<K>(n * 40503u);
    } else {
        return static_cast<K>(std::uint64_t{scattered} << (sizeof(K) == 8 ? 32 : 0) | n % 2);
    }
}
// The same key for the library.
template <class K, class S>
auto as_key(const S& key) {
    if constexpr (std::is_same_v<K, lib::XString>) {
        return std::string_view(key);
    } else if constexpr (std::is_class_v<K>) {
        return K{key.x, key.y, key.rank};
    } else {
        return key;
    }
}

template <class V>
void set(V& value, std::uint32_t n) {
    if constexpr (requires { value.marks; }) {
        value.id = n;
        value.name = std::string(n % 30, static_cast<char>('a' + n % 26));
        value.marks.resize(n % 7);
        for (auto& mark : value.marks) {
            mark = static_cast<std::uint16_t>(n);
        }
    } else {  // of `nested`
        value[static_cast<std::uint16_t>(n * 40503u)] = std::string(n % 14, 'n');
    }
}

template <class Map, class Std>
void same_order(const Map& map, const Std& model, std::size_t number) {
    EXPECT(map.size() == model.size() && map.empty() == model.empty());
    EXPECT(map.end() - map.begin() == static_cast<std::ptrdiff_t>(model.size()));
    auto expected = model.begin();
    bool ascending = true;
    for (auto at = map.begin(); at != map.end(); ++at, ++expected) {
        EXPECT(test::content_of(at->first) == test::content_of(expected->first));
        ascending = ascending && (at == map.begin() || &*(at - 1) < &*at);
    }
    for (auto at = map.end(); at != map.begin();) {
        --at;
        --expected;
        EXPECT(test::content_of(at->second) == test::content_of(expected->second));
    }
    if (map.size() > 1) {
        ++(ascending ? gInOrder : gInNoOrder)[number];
    }
}

// One step on a map of a message and on that of the model.
template <class Map, class Std>
void step(Map& map, Std& model, Random& random) {
    using K = typename Map::key_type;
    const auto below = [&](std::uint32_t n) { return static_cast<std::uint32_t>(random() % n); };
    const auto any_key = [&] { return key_number<typename Std::key_type>(below(60)); };
    const auto insert = [&](const auto& key) {
        const std::uint32_t n = below(1000);
        set(map[as_key<K>(key)], n);
        set(model[key], n);
    };
    const auto index_of = [&](const auto& key) { return std::distance(model.begin(), model.lower_bound(key)); };
    switch (below(16)) {
        case 0:
        case 1:
        case 2:
            insert(any_key());
            break;
        case 3:
        case 4:
            for (std::uint32_t n = below(30); n != 0; --n) {
                insert(any_key());
            }
            break;
        case 5:  // in order, behind what is there or among it
            for (Std more; const auto& entry : [&]() -> Std& {
                     for (std::uint32_t n = below(20); n != 0; --n) {
                         more[any_key()];
                     }
                     return more;
                 }()) {
                insert(entry.first);
            }
            break;
        case 6:
        case 7: {
            const auto key = any_key();
            EXPECT(map.erase(as_key<K>(key)) == (model.erase(key) != 0));
            break;
        }
        case 8:
            if (!model.empty()) {
                const auto index = static_cast<std::ptrdiff_t>(below(static_cast<std::uint32_t>(model.size())));
                const auto next = map.erase(map.begin() + index);
                EXPECT(next - map.begin() == index);
                model.erase(std::next(model.begin(), index));
            }
            break;
        case 9: {  // in a loop
            const std::uint32_t part = below(4) + 1;
            std::uint32_t n = 0, m = 0;
            for (auto at = map.begin(); at != map.end();) {
                at = n++ % part == 0 ? map.erase(at) : at + 1;
            }
            for (auto at = model.begin(); at != model.end();) {
                at = m++ % part == 0 ? model.erase(at) : std::next(at);
            }
            break;
        }
        case 10:
        case 11: {
            const auto key = any_key();
            const auto at = map.find(as_key<K>(key));
            const auto expected = model.find(key);
            EXPECT((at == map.end()) == (expected == model.end()) && map.contains(as_key<K>(key)) == (expected != model.end()));
            if (expected != model.end()) {
                EXPECT(at - map.begin() == index_of(key));
                const std::uint32_t n = below(1000);
                set(at->second, n);
                set(expected->second, n);
            }
            break;
        }
        case 12:
            map.reserve(map.size() + below(40));
            break;
        case 13:
            if (below(4) == 0) {
                map.clear();
                model.clear();
            }
            break;
        case 14:  // a value from the map itself; the new entry comes first, because it ends all references
            if (!model.empty()) {
                const auto key = any_key();
                auto& value = map[as_key<K>(key)];
                value = map.begin()->second;
                auto& expected = model[key];
                expected = model.begin()->second;
            }
            break;
        default:
            for (const auto& [key, value] : map) {
                EXPECT(&map.find(key)->second == &value);
            }
    }
}

// The function with a map of the message, that of the model and its number.
template <class A, class B, class F>
void with_map(A& a, B& b, std::size_t number, F&& f) {
    const auto maps = [](auto& all) {
        return std::tie(all.bytes, all.shorts, all.numbers, all.large, all.ranks, all.cells, all.texts, all.nested);
    };
    const auto x = maps(a);
    const auto y = maps(b);
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        ((I == number ? f(std::get<I>(x), std::get<I>(y), I) : void()), ...);
    }(std::make_index_sequence<MAPS>());
}

template <class Message>
void run(std::uint64_t seed, int scopes, const char* name) {
    using Buffer = lib::XBuffer<Message>;
    const lib::XReceiver<lib::XLink::trusted> receiver(test::LARGE_LIMIT);
    Random random(seed);
    Buffer buffer(test::LARGE_LIMIT);
    Model model{};
    for (int i = 0; i != scopes && test::gFailures == 0; ++i) {
        test::gWhere = std::string(name) + ", scope " + std::to_string(i);
#if TEST_HEAP
        if (random() % 4 == 0 && i != 0) {
            test::fail_at(static_cast<long>(random() % 3));
            test::gNoMemory = random() % 4 == 0;
        }
#endif
        EXPECT(buffer.edit([&](Message& maps) {
            for (std::uint64_t n = random() % 6; n != 0; --n) {
                with_map(maps, model, random() % MAPS, [&](auto& map, auto& expected, std::size_t number) {
                    step(map, expected, random);
                    same_order(map, expected, number);
                });
            }
            if (random() % 8 == 0) {  // a whole map, from another one and from itself
                maps.numbers = maps.numbers;
                if (!maps.nested.empty()) {
                    maps.nested[7];
                    maps.nested[7] = maps.nested.begin()->second;
                    model.nested[7];
                    model.nested[7] = model.nested.begin()->second;
                }
            }
        }));
        test::fail_at(-1);
        test::gNoMemory = false;
        test::verify(buffer, model);
        if (random() % 4 == 0) {
            Buffer other(test::LARGE_LIMIT);
            switch (random() % 4) {
                case 0:  // compact: all in order again
                    EXPECT(receiver.load(other, test::packed(buffer)));
                    break;
                case 1: {  // as it is
                    const lib::XWire wire = buffer.borrow();
                    REQUIRE(wire);
                    EXPECT(receiver.load(other, wire));
                    break;
                }
                case 2:
                    EXPECT(other.copy_from(buffer));
                    break;
                default:  // map by map, into one that has entries already
                    EXPECT(other.edit([&](Message& maps) {
                        set(maps.numbers[1], 5);
                        buffer.read([&](const Message& from) { maps = from; });
                    }));
            }
            buffer = std::move(other);
            test::verify(buffer, model);
        }
    }
    test::gWhere.clear();
}

// Many entries that arrived in order go one by one, from the front, from the middle and from the end.
template <class Message>
void a_large_map_shrinks(bool memory) {
    test::gWhere = memory ? "a large map" : "a large map without memory";
    lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
    Model model{};
    const auto fill = [](auto& map) {
        for (std::uint32_t key = 0; key != 1000; ++key) {
            set(map[key], key);
        }
    };
    fill(model.numbers);
    EXPECT(buffer.edit([&](Message& maps) { fill(maps.numbers); }));
    EXPECT(lib::XReceiver<lib::XLink::trusted>(test::LARGE_LIMIT).load(buffer, test::packed(buffer)));
    for (std::uint32_t i = 0; i != 100; ++i) {
        const std::uint32_t key = i % 3 == 0 ? i : i % 3 == 1 ? 500 - i : 999 - i;
        test::gNoMemory = !memory;
        EXPECT(buffer.edit([&](Message& maps) { EXPECT(maps.numbers.erase(key)); }));
        test::gNoMemory = false;
        EXPECT(model.numbers.erase(key) == 1);
        if (i % 10 == 0) {
            test::verify(buffer, model);
        }
    }
    test::gWhere.clear();
}

// An entry stays where it is while others come and go, as long as its block has room.
void entries_stay() {
    using Message = game::Maps<game::Lib>;
    lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
    EXPECT(buffer.edit([](Message& maps) {  // reserve() is enough for keys that come in any order
        maps.large.reserve(100);
        const auto* const first = &maps.large[50];
        const std::size_t bytes = lib::image::bytes_of(*lib::image::scope_of(&maps).buffer).size();
        for (std::int64_t key = 100; key != 0; --key) {
            maps.large[key].id = 1;
        }
        EXPECT(&maps.large.find(50)->second == first);
        EXPECT(lib::image::bytes_of(*lib::image::scope_of(&maps).buffer).size() == bytes);
    }));
    EXPECT(buffer.edit([](Message& maps) {
        auto& map = maps.numbers;
        for (std::uint32_t key = 100; key != 0; --key) {
            map[10 * key].id = key;
        }
        map.reserve(200);
        const game::Owner<game::Lib>* const first = &map.find(10)->second;
        const game::Owner<game::Lib>* const middle = &map.find(500)->second;
        for (std::uint32_t key = 0; key != 90; ++key) {
            map[10 * key + 5].id = key;
        }
        for (std::uint32_t key = 60; key != 90; ++key) {
            EXPECT(map.erase(10 * key + 5));
        }
        EXPECT(&map.find(10)->second == first && &map.find(500)->second == middle);
    }));
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int scopes = static_cast<int>(test::argument(argc, argv, 2, 1000));
    run<game::Maps<game::Lib>>(seed, scopes, "unmarked");
    run<game::Maps<game::Marked>>(seed, scopes, "marked");
    for (const bool memory : {true, false}) {
        a_large_map_shrinks<game::Maps<game::Lib>>(memory);
        a_large_map_shrinks<game::Maps<game::Marked>>(memory);
    }
    if (!XBUFFER_POISON) {   // with AddressSanitizer every change moves the block, so that it reports old references
        entries_stay();
    }
    for (std::size_t i = 0; i != MAPS; ++i) {
        EXPECT_THAT(gInOrder[i] > 30 && gInNoOrder[i] > 30, "map " + std::to_string(i) + ": " + std::to_string(gInOrder[i]) +
                                                                  " in order, " + std::to_string(gInNoOrder[i]) + " not");
    }
    return test::finish("test_maps");
}
