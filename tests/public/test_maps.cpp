// Maps whose values have containers or more than 32 bytes: the values stay where they are when keys come and go, and an array of
// places tells whose they are. Every kind of key, compared with std::map after each step, and with the format after each round:
// through copies and messages, with and without the mark, and while there is no memory.
//
//   test_maps [SEED [ROUNDS]]
#include "heap.hpp"
#include "verify.hpp"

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
// Without a container, but too large to move.
template <class In>
struct Large {
    std::uint32_t id;
    std::array<std::uint32_t, 8> numbers;
};
template <class In>
struct Maps {
    typename In::template Map<std::uint8_t, Owner<In>> bytes;
    typename In::template Map<std::int16_t, Owner<In>> shorts;
    typename In::template Map<std::uint32_t, Owner<In>> numbers;
    typename In::template Map<std::int64_t, Large<In>> large;
    typename In::template Map<Rank, Owner<In>> ranks;
    typename In::template Map<Cell<In>, Owner<In>> cells;
    typename In::template Map<typename In::String, Owner<In>> texts;
    typename In::template Map<std::uint32_t, typename In::template Map<std::uint16_t, typename In::String>> nested;
    typename In::String last;
};

// Values that move with their keys, and could be keys.
struct Steps {
    lib::XMap<Cell<Lib>, Cell<Lib>> next;
};

GAME_FIELDS(Cell, a, b, c)
GAME_FIELDS(Owner, a, b, c)
GAME_FIELDS(Large, a, b)
GAME_FIELDS(Maps, a, b, c, d, e, f, g, h, i)

template <class In>
checker::Message describe(const Maps<In>*) {
    std::string text =
        "test.Maps {bytes <u8 OWNER>, shorts <i16 OWNER>, numbers <u32 OWNER>, large <i64 {id u32, numbers 8*u32}>, "
        "ranks <enum_u16 OWNER>, cells <{x i32, y i16, rank enum_u16} OWNER>, texts <string OWNER>, "
        "nested <u32 <u16 string>>, last string}";
    for (std::size_t at; (at = text.find("OWNER")) != std::string::npos;) {
        text.replace(at, 5, "{id u32, name string, marks [u16]}");
    }
    return checker::parse(text);
}

}  // namespace game

GAME_RECORD(game::Cell, x, y, rank)
GAME_RECORD(game::Owner, id, name, marks)
GAME_RECORD(game::Large, id, numbers)
GAME_RECORD(game::Maps, bytes, shorts, numbers, large, ranks, cells, texts, nested, last)
XBUFFER_RECORD(game::Steps, next)
XBUFFER_MESSAGE(game::Steps, "test.Steps")
XBUFFER_MESSAGE(game::Maps<game::Lib>, "test.Maps")
XBUFFER_CLIENT_MESSAGE(game::Maps<game::Marked>, "test.Maps")

namespace {

using game::Direct;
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

template <class In, class V>
void set(In&& in, V& value, std::uint32_t n) {
    if constexpr (requires { value.marks; }) {
        value.id = n;
        in[value.name] = std::string(n % 30, static_cast<char>('a' + n % 26));
        in[value.marks].resize(n % 7);
        for (auto& mark : in[value.marks]) {
            mark = static_cast<std::uint16_t>(n);
        }
    } else if constexpr (requires { value.numbers; }) {
        value.id = n;
        value.numbers.fill(n);
    } else {  // of `nested`
        in[in[value][static_cast<std::uint16_t>(n * 40503u)]] = std::string(n % 14, 'n');
    }
}

template <class Map, class Std>
void same_order(lib::XConstSpace in, const Map& map, const Std& model, std::size_t number) {
    EXPECT(map.size() == model.size() && map.empty() == model.empty());
    EXPECT(map.end() - map.begin() == static_cast<std::ptrdiff_t>(model.size()));
    auto expected = model.begin();
    bool ascending = true;
    for (auto at = map.begin(); at != map.end(); ++at, ++expected) {
        EXPECT(test::content_of(in, at->first) == test::content_of(expected->first));
        ascending = ascending && (at == map.begin() || &(at - 1)->second < &at->second);
    }
    for (auto at = map.end(); at != map.begin();) {
        --at;
        --expected;
        EXPECT(test::content_of(in, at->second) == test::content_of(expected->second));
    }
    if (map.size() > 1) {
        ++(ascending ? gInOrder : gInNoOrder)[number];
    }
}

// One step on a map of a message and on that of the model.
template <class Message, class Field, class Std>
void step(lib::XBuffer<Message>& buffer, Field& field, Std& model, Random& random) {
    using K = typename Field::key_type;
    const auto map = buffer[field];
    const auto below = [&](std::uint32_t n) { return static_cast<std::uint32_t>(random() % n); };
    const auto any_key = [&] { return key_number<typename Std::key_type>(below(60)); };
    const auto insert = [&](const auto& key) {
        const std::uint32_t n = below(1000);
        set(buffer, map[as_key<K>(key)], n);
        set(Direct{}, model[key], n);
    };
    const auto index_of = [&](const auto& key) { return std::distance(model.begin(), model.lower_bound(key)); };
    switch (below(18)) {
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
        case 5: {  // in order, behind what is there or among it
            Std more;
            for (std::uint32_t n = below(20); n != 0; --n) {
                more[any_key()];
            }
            for (const auto& entry : more) {
                insert(entry.first);
            }
            break;
        }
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
                set(buffer, at->second, n);
                set(Direct{}, expected->second, n);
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
        case 14:  // a value from the map itself; the new entry comes first, because the map can grow
            if (!model.empty()) {
                const auto key = any_key();
                auto& value = map[as_key<K>(key)];
                buffer.copy(value, buffer, map.begin()->second);
                auto& expected = model[key];
                Direct{}.copy(expected, Direct{}, model.begin()->second);
            }
            break;
        case 15:  // two values change places, and one is dropped
            if (model.size() > 1) {
                std::swap(map.begin()->second, (map.end() - 1)->second);
                std::swap(model.begin()->second, std::prev(model.end())->second);
                map.begin()->second = {};
                model.begin()->second = {};
            }
            break;
        default: {
            const lib::XBuffer<Message>& constant = buffer;
            for (const auto& [key, value] : constant[std::as_const(field)]) {
                EXPECT(&map.find(key)->second == &value);
            }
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
void run(std::uint64_t seed, int rounds, const char* name) {
    using Buffer = lib::XBuffer<Message>;
    Random random(seed);
    Buffer buffer(test::LARGE_LIMIT);
    Model model{};
    for (int i = 0; i != rounds && test::gFailures == 0; ++i) {
        test::gWhere = std::string(name) + ", round " + std::to_string(i);
        static_cast<void>(*buffer);   // takes the first memory, which there has to be
#if TEST_HEAP
        if (random() % 4 == 0) {
            test::fail_at(static_cast<long>(random() % 3));
            test::gNoMemory = random() % 4 == 0;
        }
#endif
        Message& maps = *buffer;
        for (std::uint64_t n = random() % 6; n != 0; --n) {
            with_map(maps, model, random() % MAPS, [&](auto& field, auto& expected, std::size_t number) {
                step(buffer, field, expected, random);
                same_order(buffer, buffer[field], expected, number);
            });
        }
        if (random() % 8 == 0) {  // a whole map, from another one and from itself
            buffer.copy(maps.numbers, buffer, maps.numbers);
            if (!model.nested.empty()) {
                auto& to = buffer[maps.nested][7];
                buffer.copy(to, buffer, buffer[maps.nested].begin()->second);
                auto& expected = model.nested[7];
                Direct{}.copy(expected, Direct{}, model.nested.begin()->second);
            }
        }
        test::fail_at(-1);
        test::gNoMemory = false;
        if (random() % 2 == 0) {
            test::verify(buffer, model);
        } else {
            test::verify_packed(buffer, test::content_of(model));
        }
        if (random() % 4 == 0) {
            Buffer other(test::LARGE_LIMIT);
            switch (random() % 5) {
                case 4:
                    test::take_any_image(other, test::content_of(model), random);
                    break;
                case 0:  // compact: all in order again
                    EXPECT(test::Trusted(test::LARGE_LIMIT).load(other, test::packed(buffer)));
                    break;
                case 1:  // as it is
                    EXPECT(test::Trusted(test::LARGE_LIMIT).load(other, test::borrowed(buffer)));
                    break;
                case 2:
                    EXPECT(other.copy_from(buffer));
                    break;
                default:  // map by map, into one that has entries already
                    set(other, other[other->numbers][1], 5);
                    other.copy(*other, buffer, *buffer);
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
    for (std::uint32_t key = 0; key != 1000; ++key) {
        set(buffer, buffer[buffer->numbers][key], key);
        set(Direct{}, model.numbers[key], key);
    }
    EXPECT(test::Trusted(test::LARGE_LIMIT).load(buffer, test::packed(buffer)));
    for (std::uint32_t i = 0; i != 100; ++i) {
        const std::uint32_t key = i % 3 == 0 ? i : i % 3 == 1 ? 500 - i : 999 - i;
        test::gNoMemory = !memory;
        EXPECT(buffer[buffer->numbers].erase(key));
        test::gNoMemory = false;
        EXPECT(model.numbers.erase(key) == 1);
        if (i % 10 == 0) {
            test::verify(buffer, model);
        }
    }
    test::gWhere.clear();
}

// A value stays where it is while other keys come and go, as long as its block has room.
void values_stay() {
    using Message = game::Maps<game::Lib>;
    lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
    {   // reserve() is enough for keys that come in any order
        const auto map = buffer[buffer->large];
        map.reserve(100);
        const auto* const first = &map[50];
        const std::size_t bytes = buffer.size_bytes();
        for (std::int64_t key = 100; key != 0; --key) {
            map[key].id = 1;
        }
        EXPECT(&map.find(50)->second == first);
        EXPECT(buffer.size_bytes() == bytes);
    }
    const auto map = buffer[buffer->numbers];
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
    EXPECT(first->id == 1 && middle->id == 50);
}

// A new key can be a value of the same map, which moves to make place for it. With and without room for one more.
void a_key_among_the_values() {
    using Cell = game::Cell<game::Lib>;
    for (std::int32_t count = 1; count != 40; ++count) {
        for (std::int32_t from = 0; from != count; ++from) {
            for (const std::int32_t to : {-1, 2 * from + 1, 1000}) {
                lib::XBuffer<game::Steps> buffer;
                const auto next = buffer[buffer->next];
                for (std::int32_t i = 0; i != count; ++i) {
                    next[Cell{2 * i, 0, {}}] = i == from ? Cell{to, 7, {}} : Cell{5000 + i, 1, {}};
                }
                next[next.find(Cell{2 * from, 0, {}})->second] = Cell{1, 2, {}};
                const auto found = next.find(Cell{to, 7, {}});
                EXPECT(found != next.end() && found->second == (Cell{1, 2, {}}));
                EXPECT(next.size() == static_cast<std::uint32_t>(count) + 1 && next.find(Cell{2 * from, 0, {}})->second == (Cell{to, 7, {}}));
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int rounds = static_cast<int>(test::argument(argc, argv, 2, 1000));
    // A step can need more than the reserve of the library, above all in a debug build, which does not use dead blocks again.
    lib::set_memory_handler([](std::size_t) {
        test::gNoMemory = false;
        test::gFailAt = -1;
        return true;
    });
    run<game::Maps<game::Lib>>(seed, rounds, "unmarked");
    run<game::Maps<game::Marked>>(seed, rounds, "marked");
    for (const bool memory : {true, false}) {
        a_large_map_shrinks<game::Maps<game::Lib>>(memory);
        a_large_map_shrinks<game::Maps<game::Marked>>(memory);
    }
    values_stay();
    a_key_among_the_values();
    for (std::size_t i = 0; i != MAPS; ++i) {
        EXPECT_THAT(gInOrder[i] > 30 && gInNoOrder[i] > 30, "map " + std::to_string(i) + ": " + std::to_string(gInOrder[i]) +
                                                                  " in order, " + std::to_string(gInNoOrder[i]) + " not");
    }
    return test::finish("test_maps");
}
