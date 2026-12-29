// Every operation of the four containers, compared with std. Each one runs in all situations that decide where its content
// goes: in a buffer that was just loaded, so that its containers have no room to spare; in containers with room; in containers
// that were just filled; in a buffer whose memory is in pieces; in an image that the library would not write; in a buffer with
// much room or with little; and for types with and without the mark. The arguments are, wherever that is possible, elements and
// parts of the container that is written.
//
//   test_operations [SEED]
#include "verify.hpp"

#include <algorithm>
#include <compare>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <list>
#include <ranges>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace game {

template <class In>
struct Cell {
    std::int32_t x;
    std::int16_t y;
    Rank rank;
    friend auto operator<=>(const Cell&, const Cell&) = default;
};

// Every kind of key.
template <class In>
struct Keys {
    typename In::template Map<std::uint8_t, std::uint8_t> bytes;
    typename In::template Map<std::int8_t, std::uint32_t> small;
    typename In::template Map<std::uint16_t, typename In::String> names;
    typename In::template Map<std::int32_t, std::int32_t> numbers;
    typename In::template Map<std::uint64_t, std::uint16_t> large;
    typename In::template Map<std::int64_t, std::int64_t> both;
    typename In::template Map<Rank, std::uint32_t> ranks;
    typename In::template Map<Cell<In>, typename In::template Vector<std::uint16_t>> cells;
    typename In::template Map<typename In::String, typename In::String> texts;
};

GAME_FIELDS(Cell, a, b, c)
GAME_FIELDS(Keys, a, b, c, d, e, f, g, h, i)

template <class In>
checker::Message describe(const Keys<In>*) {
    return checker::parse(
        "test.Keys {bytes <u8 u8>, small <i8 u32>, names <u16 string>, numbers <i32 i32>, large <u64 u16>, both <i64 i64>, "
        "ranks <enum_u16 u32>, cells <{x i32, y i16, rank enum_u16} [u16]>, texts <string string>}");
}

}  // namespace game

GAME_RECORD(game::Cell, x, y, rank)
GAME_RECORD(game::Keys, bytes, small, names, numbers, large, both, ranks, cells, texts)
XBUFFER_MESSAGE(game::Keys<game::Lib>, "test.Keys")
XBUFFER_CLIENT_MESSAGE(game::Keys<game::Marked>, "test.Keys")

namespace {

using game::Direct;
using Model = game::Unit<game::Std>;

std::string text(std::size_t size, char first = 'a') {
    std::string result(size, ' ');
    for (std::size_t i = 0; i != size; ++i) {
        result[i] = static_cast<char>(first + static_cast<char>(i % 20));
    }
    return result;
}

template <class List>
auto part(const List& list, std::size_t from, std::size_t count) {
    return std::span(list.data() + from, count);
}

// What every operation starts from. Each container has short and long texts, and records with containers in them.
template <class In, class U>
void fill(In&& in, U& u) {
    u.id = 7;
    in[u.name] = text(40);
    for (std::uint16_t i = 0; i != 20; ++i) {
        in[u.steps].push_back(static_cast<std::uint16_t>(100 + i));
    }
    const std::size_t sizes[] = {3, 30, 0, 10, 11};
    for (const std::size_t size : sizes) {
        in[in[u.lines].emplace_back()] = text(size);
    }
    for (std::uint32_t i = 0; i != 4; ++i) {
        auto& item = in[u.items].emplace_back();
        item.id = i;
        in[item.name] = text(8 + 8 * i, static_cast<char>('A' + i));
        for (std::uint32_t mark = 0; mark != 3 * i; ++mark) {
            in[item.marks].push_back(10 * i + mark);
        }
        if (i % 2 == 0) {
            item.price = static_cast<std::int32_t>(i);
        }
    }
    in[u.rows].resize(3);
    in[in[u.rows][0]].resize(5);
    in[in[u.rows][2]].push_back(9);
    for (const std::uint32_t key : std::initializer_list<std::uint32_t>{13u, 1u, 9u, 20u, 5u}) {
        auto& item = in[u.bag][key];
        in[item.name] = text(key + 5);
        in[item.marks].push_back(key);
    }
    in[u.notes]["b"] = 1;
    in[u.notes]["a long key, not in the record"] = 2;
    in[u.notes][""] = 3;
    in[in[u.title].emplace()] = text(25, 'C');
    u.place.emplace() = {1, 2};
    in[u.tags[1]] = text(33, 'D');
    for (int key = -3; key != 4; ++key) {
        in[u.counts][static_cast<std::int16_t>(key)] = key;
    }
}

// Room to spare in every container.
template <class In, class U>
void spread(In&& in, U& u) {
    in[u.steps].reserve(200);
    in[u.lines].reserve(50);
    in[u.items].reserve(50);
    in[u.rows].reserve(50);
    in[u.bag].reserve(50);
    in[u.notes].reserve(50);
    in[u.counts].reserve(200);
    const auto stretch = [&](auto& string) {
        const std::string before(in[string]);
        in[string].append(text(300));
        in[string] = before;
    };
    stretch(u.name);
    stretch(u.tags[1]);
    stretch(in[u.lines][1]);
    if (u.title) {
        stretch(*u.title);
    }
}

enum class Place { loaded, with_room, just_filled, in_pieces, any_image };
constexpr const char* PLACES[] = {"loaded", "with room", "just filled", "in pieces", "any image"};

template <class In, class U>
using Operation = std::function<std::int64_t(In&, U&)>;

template <class Message>
void run(const Operation<const Direct, Model>& on_model, const Operation<lib::XBuffer<Message>, Message>& on_message, Place place,
         bool large_buffer) {
    static test::Random random(1);
    const Direct direct;
    lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
    Model model{};
    fill(direct, model);
    if (place == Place::any_image) {
        test::take_any_image(buffer, test::content_of(model), random);
    } else {
        fill(buffer, *buffer);
        if (place != Place::just_filled) {
            EXPECT(test::Trusted(test::LARGE_LIMIT).load(buffer, test::packed(buffer)));
        }
    }
    if (large_buffer) {
        EXPECT(buffer.reserve(100000));
    }
    const std::size_t memory = buffer.memory_bytes();
    if (place == Place::with_room) {
        spread(buffer, *buffer);
    } else if (place == Place::in_pieces) {
        for (const std::size_t size : {memory, 2 * memory}) {   // so there are at least three
            direct[model.lines].emplace_back(text(size));
            buffer[buffer->lines].emplace_back(text(size));
        }
    }
    // Twice: again in what the first time left behind. And once more after borrow(), which can lay the content out again.
    for (const bool borrows : {false, true, true}) {
        const std::int64_t expected = on_model(direct, model);
        EXPECT(on_message(buffer, *buffer) == expected);
        const checker::Value content = test::content_of(model);
        borrows ? static_cast<void>(test::verify_content(buffer, content)) : test::verify_packed(buffer, content);
    }
}

// The operation has the same effect on the model and on a message, and returns the same.
template <class Op>
void same(const std::string& name, Op op) {
    const auto call = [&](auto& in, auto& unit) -> std::int64_t {
        if constexpr (std::is_void_v<decltype(op(in, unit))>) {
            op(in, unit);
            return 0;
        } else {
            return static_cast<std::int64_t>(op(in, unit));
        }
    };
    for (const Place place : {Place::loaded, Place::with_room, Place::just_filled, Place::in_pieces, Place::any_image}) {
        for (const bool large : {false, true}) {
            test::gWhere = name + ", " + PLACES[static_cast<int>(place)] + (large ? ", large buffer" : "");
            run<game::Unit<game::Lib>>(call, call, place, large);
            test::gWhere += ", marked";
            run<game::Unit<game::Marked>>(call, call, place, large);
        }
    }
    test::gWhere.clear();
}

// Each operation of XVectorAccess on the list that `list_of` picks, with its own elements as arguments.
template <class ListOf>
void any_list(const std::string& name, ListOf list_of) {
    const auto on_list = [&](const char* operation, auto op) {
        same(name + ": " + operation, [&](auto& in, auto& unit) {
            auto&& list = list_of(in, unit);
            return op(in, list);
        });
    };
    for (const std::size_t at : std::initializer_list<std::size_t>{0, 1, 2, 3}) {
        for (const std::size_t from : std::initializer_list<std::size_t>{0, 1, 2}) {
            on_list("an element, copied", [=](auto& in, auto& v) { test::insert_copy(in, v, at == 3 ? v.size() : at, from); });
        }
    }
    on_list("the last element, 60 times", [](auto& in, auto& v) {
        for (int i = 0; i != 60; ++i) {
            test::insert_copy(in, v, v.size(), v.size() - 1);
        }
    });
    on_list("emplace_back(), emplace()", [](auto&, auto& v) {
        v.emplace_back();
        const auto first = v.emplace(v.begin());
        const auto place = first - v.begin();
        const auto middle = v.emplace(v.begin() + 2);
        return 10 * place + (middle - v.begin());
    });
    on_list("pop_back()", [](auto&, auto& v) { v.pop_back(); });
    on_list("element = element", [](auto& in, auto& v) {
        in.copy(v[0], in, v[1]);
        in.copy(v[2], in, v[0]);
    });
    on_list("element = itself", [](auto& in, auto& v) { in.copy(v[1], in, v[1]); });
    on_list("element = {}", [](auto&, auto& v) {
        v[1] = {};
        v.back() = {};
    });
    on_list("swap, rotate, reverse", [](auto&, auto& v) {
        std::swap(v.front(), v.back());
        std::rotate(v.begin(), v.begin() + 1, v.end());
        std::reverse(v.begin(), v.begin() + 3);
    });
    on_list("extract() and push_back()", [](auto&, auto& v) {
        for (int i = 0; i != 30; ++i) {
            v.push_back(test::extract(v, static_cast<std::size_t>(i) % v.size()));
        }
    });
    for (const std::size_t from : std::initializer_list<std::size_t>{0, 1, 2}) {
        for (const std::size_t to : std::initializer_list<std::size_t>{0, 1, 2}) {
            on_list("extract() and insert()", [=](auto&, auto& v) {
                auto taken = test::extract(v, from);
                const auto place = v.insert(test::position(v, to), std::move(taken));
                return place - v.begin();
            });
        }
        on_list("extract(), and the element is dropped", [=](auto&, auto& v) {
            [[maybe_unused]] const auto taken = test::extract(v, from % v.size());
            return v.size();
        });
    }
    on_list("erase(first)", [](auto&, auto& v) { return v.erase(v.begin()) - v.begin(); });
    on_list("erase(last)", [](auto&, auto& v) {
        const auto behind = v.erase(v.end() - 1);
        return v.end() - behind;
    });
    on_list("erase(range)", [](auto&, auto& v) {
        const auto behind = v.erase(v.begin() + (v.size() > 2 ? 1 : 0), v.end() - 1);
        const auto place = behind - v.begin();
        v.resize(4);
        return place;
    });
    on_list("erase(empty range)", [](auto&, auto& v) { return v.erase(v.begin() + 1, v.begin() + 1) - v.begin(); });
    on_list("erase(all), then fill", [](auto&, auto& v) {
        v.erase(v.begin(), v.end());
        v.resize(4);
    });
    on_list("clear()", [](auto&, auto& v) {
        v.clear();
        const bool empty = v.empty() && v.size() == 0 && v.begin() == v.end();
        v.resize(2);
        return empty;
    });
    on_list("resize(more)", [](auto&, auto& v) { v.resize(v.size() + 7); });
    on_list("resize(the same)", [](auto&, auto& v) { v.resize(v.size()); });
    on_list("resize(less)", [](auto&, auto& v) { v.resize(2); });
    on_list("reserve()", [](auto&, auto& v) {
        v.reserve(77);
        const auto* const before = v.data();
        const bool enough = v.capacity() >= 77;
        v.resize(77);  // stays where it is
        const bool stays = v.data() == before;
        v.resize(3);
        v.reserve(1);
        return enough && stays && v.size() == 3;
    });
    on_list("erase_if()", [](auto&, auto& v) {
        int n = 0;
        return test::remove_if(v, [&](const auto&) { return n++ % 2 == 0; });
    });
    on_list("erase_if(none)", [](auto&, auto& v) { return test::remove_if(v, [](const auto&) { return false; }); });
    on_list("erase_if(all)", [](auto&, auto& v) {
        const std::size_t removed = test::remove_if(v, [](const auto&) { return true; });
        v.resize(3);
        return removed;
    });
}

// What takes values: numbers, and texts for a list of XString. `values(in, list, from, count)` is a range of its own elements.
template <class ListOf, class Values>
void list_of_values(const std::string& name, ListOf list_of, Values values) {
    const auto on_list = [&](const char* operation, auto op) {
        same(name + ": " + operation, [&](auto& in, auto& unit) {
            auto&& list = list_of(in, unit);
            return op(in, list);
        });
    };
    on_list("emplace_back(element)", [=](auto& in, auto& v) {
        if constexpr (test::IS_STD<decltype(v)>) {
            const auto copy = v[1];
            v.emplace_back(copy);
        } else {
            v.emplace_back(values(in, v, 1, 1)[0]);
        }
        return v.size();
    });
    for (const std::size_t at : std::initializer_list<std::size_t>{0, 1, 2, 3}) {
        on_list("insert(at, own range)", [=](auto& in, auto& v) { test::insert(v, at == 3 ? v.size() : at, values(in, v, 0, 3)); });
        on_list("insert(at, everything)", [=](auto& in, auto& v) {
            test::insert(v, at == 3 ? v.size() : at, values(in, v, 0, v.size()));
        });
        on_list("insert(at, nothing)", [=](auto& in, auto& v) { test::insert(v, at == 3 ? v.size() : at, values(in, v, 1, 0)); });
    }
    on_list("append(everything)", [=](auto& in, auto& v) { test::append(v, values(in, v, 0, v.size())); });
    on_list("append(own range)", [=](auto& in, auto& v) { test::append(v, values(in, v, 1, 2)); });
    on_list("append(nothing)", [=](auto& in, auto& v) { test::append(v, values(in, v, 1, 0)); });
    on_list("assign(everything)", [=](auto& in, auto& v) { test::assign(v, values(in, v, 0, v.size())); });
    on_list("assign(own beginning)", [=](auto& in, auto& v) { test::assign(v, values(in, v, 0, 2)); });
    on_list("assign(own end)", [=](auto& in, auto& v) { test::assign(v, values(in, v, 1, v.size() - 1)); });
    on_list("assign(nothing)", [=](auto& in, auto& v) {
        test::assign(v, values(in, v, 0, 0));
        v.resize(3);
    });
}

void lists() {
    const auto steps = [](auto& in, auto& unit) -> decltype(auto) { return in[unit.steps]; };
    const auto lines = [](auto& in, auto& unit) -> decltype(auto) { return in[unit.lines]; };
    any_list("numbers", steps);
    any_list("texts", lines);
    any_list("records", [](auto& in, auto& unit) -> decltype(auto) { return in[unit.items]; });
    any_list("lists", [](auto& in, auto& unit) -> decltype(auto) { return in[unit.rows]; });
    list_of_values("numbers", steps, [](auto&, auto& v, std::size_t from, std::size_t count) { return part(v, from, count); });
    // Texts that lie in the elements that make room for them, and are read while that goes on.
    list_of_values("texts", lines, [](auto& in, auto& v, std::size_t from, std::size_t count) {
        return part(v, from, count) | std::views::transform([&in](const auto& line) { return std::string_view(in[line]); });
    });

    same("append(itself)", [](auto& in, auto& u) { test::append(in[u.steps], in[u.steps]); });
    same("assign(itself)", [](auto& in, auto& u) { test::assign(in[u.steps], in[u.steps]); });
    // Ranges of other types, and ones that can be read only once.
    same("append a list", [](auto& in, auto& u) { test::append(in[u.steps], std::list<std::uint8_t>{1, 2, 3}); });
    same("insert a list", [](auto& in, auto& u) { test::insert(in[u.steps], 3, std::list<std::uint16_t>{1, 2, 3}); });
    same("insert what is read once", [](auto& in, auto& u) {
        std::istringstream input("5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30");
        const std::istream_iterator<std::uint16_t> first(input), last;
        in[u.steps].insert(in[u.steps].begin() + 2, first, last);
    });
    same("append texts", [](auto& in, auto& u) { test::append(in[u.lines], std::vector<std::string>{text(5), text(50), ""}); });
    same("insert parts of the texts", [](auto& in, auto& u) {
        const std::string_view line = in[in[u.lines][1]];
        const std::string_view last = in[in[u.lines][4]];
        const std::vector<std::string_view> parts{line.substr(3), line.substr(0, 20), last.substr(1)};
        if constexpr (test::IS_STD<decltype(in[u.lines])>) {
            const std::vector<std::string> copies(parts.begin(), parts.end());
            in[u.lines].insert(in[u.lines].begin(), copies.begin(), copies.end());
        } else {
            in[u.lines].insert(in[u.lines].begin(), parts.begin(), parts.end());
        }
    });
    same("a list of an element from another", [](auto& in, auto& u) {
        auto&& rows = in[u.rows];
        in.copy(rows[1], in, rows[0]);
        test::append(in[rows[2]], in[rows[0]]);
        in.copy(in[u.items][0].marks, in, in[u.items][3].marks);
    });
    same("a list and another one change places", [](auto& in, auto& u) {
        std::swap(in[u.items][0].marks, in[u.items][3].marks);
        std::swap(in[u.items][1], in[u.bag].find(20)->second);
        in[in[u.items][0].marks].push_back(1);
        in[in[u.items][1].marks].push_back(2);
    });
    same("fill new elements", [](auto& in, auto& u) {
        for (std::uint32_t i = 0; i != 30; ++i) {
            auto& item = test::emplace_at(in[u.items], i % (in[u.items].size() + 1));
            item.id = i;
            in[item.name] = text(i);
            in[item.marks].resize(i);
        }
    });
    same("change what is taken out", [](auto& in, auto& u) {
        auto taken = test::extract(in[u.items], 1);
        auto& item = [&]() -> auto& {
            if constexpr (requires { *taken; }) {
                return *taken;
            } else {
                return taken;
            }
        }();
        item.id = 99;
        in[item.name] = text(100, 'T');
        in[item.marks].push_back(7);
        in[u.items].insert(in[u.items].begin(), std::move(taken));
    });
    same("read", [](auto& in, auto& u) {
        auto&& steps_of = in[u.steps];
        std::size_t sum = steps_of.front() + steps_of.back() + *steps_of.data() + *(steps_of.end() - 1) + steps_of.size();
        for (const auto& item : in[u.items]) {
            sum = 31 * sum + item.id + in[item.name].size() + in[item.marks].size();
        }
        return sum;
    });
}

void strings() {
    // Lengths around those where the text moves from the handle to a block and to a larger one.
    for (const std::size_t size : std::initializer_list<std::size_t>{0, 1, 6, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 200}) {
        same("text of " + std::to_string(size), [=](auto& in, auto& u) {
            in[u.name] = text(size, 'E');
            in[in[u.lines][2]] = text(size);
            in[in[u.lines][1]].assign(std::string_view(text(size, 'F')));
            in[*u.title] = text(size, 'G').c_str();
            in[u.tags[0]].append(text(size));
            in[u.tags[1]].append(text(size));
            return std::string(in[u.name]) == text(size, 'E') && in[u.name].size() == size && in[u.name].empty() == (size == 0) &&
                   in[u.name] == in[u.name] && in[in[u.lines][2]] == text(size);
        });
    }
    for (const std::size_t from : std::initializer_list<std::size_t>{0, 1, 5, 25, 34, 39, 40}) {
        for (const std::size_t count : std::initializer_list<std::size_t>{0, 1, 7, 8, 25, 40}) {
            const auto cut = [=](std::string_view name) { return name.substr(std::min(from, name.size()), count); };
            same("assign a part of itself", [=](auto& in, auto& u) { in[u.name].assign(cut(in[u.name])); });
            same("append a part of itself", [=](auto& in, auto& u) { in[u.name].append(cut(in[u.name])); });
        }
    }
    same("append itself", [](auto& in, auto& u) {
        for (int i = 0; i != 5; ++i) {
            in[u.name].append(in[u.name]);
            in[in[u.lines][0]].append(in[in[u.lines][0]]);
        }
    });
    same("a text without characters or an address", [](auto& in, auto& u) {
        const std::string_view nothing;
        in[u.name].append(nothing);
        in[in[u.lines][0]].append(text(2000));
        in[in[u.lines][0]] = nothing;
        in[in[u.lines][1]].append(nothing);
        in[u.tags[0]] = nothing;
    });
    same("= itself", [](auto& in, auto& u) {
        in[u.name] = std::string_view(in[u.name]);
        in[u.tags[1]] = in[u.tags[1]];
        in.copy(u.tags[1], in, u.tags[1]);
    });
    same("= another", [](auto& in, auto& u) {
        auto&& lines_of = in[u.lines];
        in[u.name] = in[lines_of[1]];
        in[lines_of[1]] = in[lines_of[0]];
        in[lines_of[0]] = in[u.tags[1]];
        in.copy(u.tags[0], in, u.tags[1]);
    });
    same("change places", [](auto& in, auto& u) {
        std::swap(u.name, u.tags[1]);
        std::swap(in[u.lines][0], in[u.lines][1]);
        in[u.name].append("x");
        u.tags[0] = std::move(u.name);
        u.name = {};
    });
    same("clear", [](auto& in, auto& u) {
        in[u.name].clear();
        in[in[u.lines][0]].clear();
        return in[u.name].empty() && in[u.name].size() == 0;
    });
    same("characters", [](auto& in, auto& u) {
        in[u.name] = std::string("a zero \0 inside and \x80\xff behind", 30);
        in[in[u.lines][0]] = std::string("\0", 1);
        in[in[u.lines][1]] = std::string("\0\0\0\0\0\0\0\0\0", 9);
        return in[u.name].size() + in[in[u.lines][0]].size();
    });
    same("order", [](auto& in, auto& u) {
        const std::vector<std::string> sorted{"",    std::string("\0", 1), "a", std::string("a\0", 2), "ab", "abcdefg", "abcdefgh",
                                              "b",   "b, longer than the handle", "b, longer than the handle.", "c", "\x7f", "\x80",
                                              "\xff"};
        in[u.lines].clear();
        test::append(in[u.lines], sorted);
        std::size_t right = 0;
        for (std::size_t i = 0; i != sorted.size(); ++i) {
            for (std::size_t j = 0; j != sorted.size(); ++j) {
                auto&& a = in[in[u.lines][i]];
                auto&& b = in[in[u.lines][j]];
                right += (a < b) == (i < j) && (a == b) == (i == j) && (a >= b) == (i >= j) && (a != b) == (i != j);
                right += (a < sorted[j]) == (i < j) && (a == sorted[j]) == (i == j) && (a > sorted[j]) == (i > j);
            }
        }
        return right;
    });
}

void maps() {
    same("[] of a key that is there", [](auto& in, auto& u) {
        in[u.bag][9].id = 5;
        in[u.notes]["b"] += 1;
    });
    for (const std::uint32_t key : std::initializer_list<std::uint32_t>{0, 7, 21}) {
        same("[] of a new key", [=](auto& in, auto& u) {
            auto& item = in[u.bag][key];
            const bool fresh = in[item.name].empty();
            in[item.name] = text(30 + key);
            in[u.counts][static_cast<std::int16_t>(5 * static_cast<int>(key) - 40)] = 1;
            return fresh;
        });
    }
    same("many new keys", [](auto& in, auto& u) {
        for (std::uint32_t i = 0; i != 60; ++i) {
            in[u.bag][i * 37 % 61].id = i;
            in[u.counts][static_cast<std::int16_t>(i * 37 % 61)] = i;
            in[u.notes][text(i % 23, static_cast<char>('a' + i % 5))] = static_cast<std::int32_t>(i);
        }
        return in[u.bag].size() + in[u.counts].size() + in[u.notes].size();
    });
    // Keys that lie in the entries that move.
    same("[] of its own key", [](auto& in, auto& u) { in[u.notes][in[u.notes].begin()->first] = 8; });
    same("[] of a part of its own key", [](auto& in, auto& u) {
        const auto last = std::prev(in[u.notes].end());
        if constexpr (std::is_same_v<decltype(u), Model&>) {
            const std::string copy(last->first.substr(1));
            in[u.notes][copy] = 9;
        } else {
            in[u.notes][last->first.substr(1)] = 9;
        }
    });
    same("[] of its own value", [](auto& in, auto& u) {
        const auto second = std::next(in[u.bag].begin());
        in[u.bag][in[second->second.marks][0] + 1].id = 3;
        in[u.counts][static_cast<std::int16_t>(in[u.counts].begin()->second - 1)] = 3;
        in[in[u.bag].begin()->second.marks].emplace_back() += 1;
    });
    same("erase its own key", [](auto& in, auto& u) {
        const bool first = in[u.notes].erase(in[u.notes].begin()->first) != 0;
        const bool second = in[u.bag].erase(std::next(in[u.bag].begin())->first) != 0;
        const bool third = in[u.counts].erase(in[u.counts].begin()->first) != 0;
        return first && second && third;
    });
    same("erase a key that is not there", [](auto& in, auto& u) {
        const bool first = in[u.bag].erase(1000u) != 0;
        const bool second = in[u.notes].erase("no") != 0;
        return first || second || in[u.counts].erase(std::int16_t{99}) != 0;
    });
    same("erase positions", [](auto& in, auto& u) {
        std::int64_t left = 0;
        for (auto at = in[u.counts].begin(); at != in[u.counts].end();) {
            if (at->first % 2 == 0) {
                at = in[u.counts].erase(at);
            } else {
                left += at->second;
                ++at;
            }
        }
        for (auto at = in[u.bag].begin(); at != in[u.bag].end();) {
            at = at->first % 3 == 1 ? in[u.bag].erase(at) : std::next(at);
        }
        return left;
    });
    same("value = value", [](auto& in, auto& u) {
        auto& to = in[u.bag][13];
        in.copy(to, in, in[u.bag][20]);
        in.copy(to, in, to);
        in.copy(in[u.items][0], in, to);
        in.copy(in[u.bag][1], in, in[u.items][3]);
        in[u.bag][20] = {};
    });
    same("= itself", [](auto& in, auto& u) {
        in.copy(u.bag, in, u.bag);
        in.copy(u.notes, in, u.notes);
        in.copy(u.counts, in, u.counts);
    });
    same("reserve", [](auto& in, auto& u) {
        if constexpr (requires { in[u.bag].reserve(1); }) {
            in[u.bag].reserve(30);
            in[u.notes].reserve(2);
            in[u.counts].reserve(1000);
        }
    });
    same("clear", [](auto& in, auto& u) {
        in[u.bag].clear();
        in[u.notes].clear();
        in[u.counts].clear();
        auto&& bag = in[u.bag];
        const bool empty = bag.empty() && bag.size() == 0 && bag.begin() == bag.end() && !bag.contains(1u);
        in[in[u.bag][4].name] = text(12);
        return empty;
    });
    same("find", [](auto& in, auto& u) {
        std::size_t found = 0;
        for (std::uint32_t key = 0; key != 25; ++key) {
            const auto at = in[u.bag].find(key);
            const bool there = at != in[u.bag].end();
            found = 2 * found + (there && at->first == key && in[at->second.marks].size() != 0);
            found += in[u.bag].contains(key) != there;
        }
        return found;
    });
}

void optionals_and_records() {
    same("emplace", [](auto& in, auto& u) {
        in[in[u.title].emplace()] = text(12);
        u.place.emplace().x = 5;
        in[u.items][1].price.emplace() = 3;
        return u.place->y == 0 && u.title.has_value() && bool(u.title) && in[u.title].has_value() && bool(in[u.title]);
    });
    same("reset", [](auto& in, auto& u) {
        in[u.title].reset();
        u.place.reset();
        in[in[u.items][0].price].reset();
        return u.title.has_value() || u.place || in[u.items][0].price.has_value() || in[u.title];
    });
    same("= value", [](auto& in, auto& u) {
        in[u.title].reset();
        in[u.title] = in[in[u.lines][1]];
        in[u.items][1].price = 44;
        in[u.items][2].price = *in[u.items][1].price + 1;
        in[in[*in[u.title]].empty() ? u.tags[0] : *u.title].append("!");
        return *in[u.items][2].price;
    });
    for (const std::size_t from : std::initializer_list<std::size_t>{0, 1, 17, 18, 19, 25}) {
        same("= a part of itself", [=](auto& in, auto& u) {
            const std::string_view title = in[*u.title];
            const std::string_view part_of_it = title.substr(std::min(from, title.size()));
            if constexpr (std::is_same_v<decltype(u), Model&>) {
                u.title = std::string(part_of_it);
            } else {
                in[u.title] = part_of_it;
            }
        });
    }
    same("= itself", [](auto& in, auto& u) {
        in.copy(u.title, in, u.title);
        const auto& place = u.place;
        u.place = place;
        u.place = *place;
    });
    same("change places", [](auto& in, auto& u) {
        std::swap(u.title, u.title);
        auto title = std::move(u.title);
        in[in[u.title].emplace()] = "another";
        std::swap(u.title, title);
        u.title = std::move(title);
    });
    same("copy of one without containers", [](auto& in, auto& u) {
        const auto place = u.place;
        const auto price = in[u.items][0].price;
        u.place.reset();
        in[u.items][0].price.reset();
        u.place = place;
        in[u.items][1].price = price;
        return place->y;
    });
    same("record = record", [](auto& in, auto& u) {
        auto&& items = in[u.items];
        in.copy(items[0], in, items[3]);
        in.copy(items[3], in, items[1]);
        in.copy(items[1], in, items[1]);
        in.copy(items[2], in, in[u.bag].find(20)->second);
        in.copy(u.tags, in, u.tags);
    });
    same("root = {}", [](auto& in, auto& u) {
        u = {};
        fill(in, u);
    });
    same("everything goes", [](auto& in, auto& u) {
        in[in[u.items][0].name].clear();
        in[u.items].clear();
        in[u.rows].clear();
        in[u.lines].clear();
        in[u.steps].clear();
        in[u.bag].clear();
        in[u.notes].clear();
        in[u.counts].clear();
        fill(in, u);
        in[u.items].erase(in[u.items].begin(), in[u.items].end() - 4);
    });
}

// Random keys of every kind, among them the smallest and the largest.
template <class Message>
void keys(std::uint64_t seed) {
    using In = std::conditional_t<test::IS_MARKED<Message>, game::Marked, game::Lib>;
    test::Random random(seed);
    game::Keys<game::Std> model;
    lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
    const auto number = [&]<class K>(std::type_identity<K>) {
        const std::uint64_t bits = random();
        switch (bits % 8) {
            case 0:
                return std::numeric_limits<K>::min();
            case 1:
                return std::numeric_limits<K>::max();
            case 2:
            case 3:
                return static_cast<K>(bits >> 8);
            default:
                return static_cast<K>(static_cast<std::int64_t>(bits >> 8) % 20 - 10);
        }
    };
    for (int round = 0; round != 300 && test::gFailures == 0; ++round) {
        test::gWhere = (test::IS_MARKED<Message> ? "marked keys, round " : "keys, round ") + std::to_string(round);
        Message& message = *buffer;
        const auto both = [&](auto& expected, auto& field, const auto& key, const auto& own_key, const auto& set) {
            auto&& map = buffer[field];
            EXPECT(map.contains(own_key) == expected.contains(key));
            if (random() % 3 == 0) {
                EXPECT(map.erase(own_key) == (expected.erase(key) != 0));
            } else {
                set(Direct{}, expected[key]);
                set(buffer, map[own_key]);
            }
            EXPECT(map.size() == expected.size());
        };
        const auto same_key = [&](auto& expected, auto& field, const auto& key, const auto& set) {
            both(expected, field, key, key, set);
        };
        const std::uint8_t value = static_cast<std::uint8_t>(random());
        const auto set_number = [&](auto&&, auto& to) { to = value; };
        const std::string string = text(value % 40, static_cast<char>('a' + value % 7));
        const auto set_text = [&](auto&& in, auto& to) { in[to] = string; };
        for (int i = 0; i != 3; ++i) {
            same_key(model.bytes, message.bytes, number(std::type_identity<std::uint8_t>{}), set_number);
            same_key(model.small, message.small, number(std::type_identity<std::int8_t>{}), set_number);
            same_key(model.names, message.names, number(std::type_identity<std::uint16_t>{}), set_text);
            same_key(model.numbers, message.numbers, number(std::type_identity<std::int32_t>{}), set_number);
            same_key(model.large, message.large, number(std::type_identity<std::uint64_t>{}), set_number);
            same_key(model.both, message.both, number(std::type_identity<std::int64_t>{}), set_number);
            same_key(model.ranks, message.ranks, static_cast<game::Rank>(random() % 3 * 32767), set_number);
            const auto x = number(std::type_identity<std::int32_t>{}) / 3;
            const auto y = number(std::type_identity<std::int16_t>{});
            const auto rank = static_cast<game::Rank>(random() % 3);
            both(model.cells, message.cells, game::Cell<game::Std>{x, y, rank}, game::Cell<In>{x, y, rank},
                 [&](auto&& in, auto& list) { in[list].resize(value % 5); });
            std::string key = text(random() % 14, 'x');
            key += random() % 2 == 0 ? std::string() : std::string(random() % 3, static_cast<char>(random()));
            same_key(model.texts, message.texts, key, set_text);
        }
        if (round % 8 == 0) {
            test::verify(buffer, model);
        } else {
            test::verify_packed(buffer, test::content_of(model));
        }
        if (round % 32 == 0) {
            test::take_any_image(buffer, test::content_of(model), random);
        }
    }
    test::gWhere.clear();
}

}  // namespace

int main(int argc, char** argv) {
    lists();
    strings();
    maps();
    optionals_and_records();
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    keys<game::Keys<game::Lib>>(seed);
    keys<game::Keys<game::Marked>>(seed);
    return test::finish("test_operations");
}
