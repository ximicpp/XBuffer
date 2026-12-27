// Every operation of the four containers, compared with std. Each one runs in all situations that decide where its content
// goes: in a buffer that was just loaded, so that nothing has room to spare; in containers with room; in containers that
// were filled in the same edit(); in a buffer with much room or with none; and for types with and without the mark. The
// arguments are, wherever that is possible, elements and parts of the container that is written.
#include "verify.hpp"

#include <compare>
#include <cstdint>
#include <functional>
#include <limits>
#include <list>
#include <initializer_list>
#include <iterator>
#include <span>
#include <sstream>
#include <string>
#include <type_traits>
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
TEST_MESSAGE(game::Keys<game::Lib>, "test.Keys")
TEST_CLIENT_MESSAGE(game::Keys<game::Marked>, "test.Keys")

namespace {

using Model = game::Unit<game::Std>;
// std does not allow some arguments that lie in the container itself.
template <class U>
inline constexpr bool IS_MODEL = std::is_same_v<std::remove_cvref_t<U>, Model>;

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
template <class U>
void fill(U& u) {
    u.id = 7;
    u.name = text(40);
    for (std::uint16_t i = 0; i != 20; ++i) {
        u.steps.push_back(static_cast<std::uint16_t>(100 + i));
    }
    const std::size_t sizes[] = {3, 30, 0, 10, 11};
    for (const std::size_t size : sizes) {
        u.lines.emplace_back() = text(size);
    }
    for (std::uint32_t i = 0; i != 4; ++i) {
        auto& item = u.items.emplace_back();
        item.id = i;
        item.name = text(8 + 8 * i, static_cast<char>('A' + i));
        for (std::uint32_t mark = 0; mark != 3 * i; ++mark) {
            item.marks.push_back(10 * i + mark);
        }
        if (i % 2 == 0) {
            item.price = static_cast<std::int32_t>(i);
        }
    }
    u.rows.resize(3);
    u.rows[0].resize(5);
    u.rows[2].push_back(9);
    for (const std::uint32_t key : std::initializer_list<std::uint32_t>{13u, 1u, 9u, 20u, 5u}) {
        auto& item = u.bag[key];
        item.name = text(key + 5);
        item.marks.push_back(key);
    }
    u.notes["b"] = 1;
    u.notes["a long key, not in the record"] = 2;
    u.notes[""] = 3;
    u.title.emplace() = text(25, 'C');
    u.place.emplace() = {1, 2};
    u.tags[1] = text(33, 'D');
    for (int key = -3; key != 4; ++key) {
        u.counts[static_cast<std::int16_t>(key)] = key;
    }
}

// Room to spare in every container.
template <class U>
void spread(U& u) {
    u.steps.reserve(200);
    u.lines.reserve(50);
    u.items.reserve(50);
    u.rows.reserve(50);
    u.bag.reserve(50);
    u.notes.reserve(50);
    u.counts.reserve(200);
    const auto stretch = [](auto& string) {
        const std::string before(string.view());
        string.append(text(300));
        string = before;
    };
    stretch(u.name);
    stretch(u.tags[1]);
    stretch(u.lines[1]);
    if (u.title) {
        stretch(*u.title);
    }
}

enum class Place { loaded, with_room, same_edit };

template <class U>
using Operation = std::function<std::int64_t(U&)>;

template <class Message>
void run(const Operation<Model>& on_model, const Operation<Message>& on_message, Place place, bool roomy_buffer) {
    lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
    Model model{};
    fill(model);
    const auto both = [&](Message& unit) {
        const std::int64_t expected = on_model(model);
        EXPECT(on_message(unit) == expected);
    };
    if (place == Place::same_edit) {
        EXPECT(buffer.edit([&](Message& unit) {
            fill(unit);
            both(unit);
        }));
    } else {
        EXPECT(buffer.edit([](Message& unit) { fill(unit); }));
        EXPECT(lib::XReceiver<lib::XLink::trusted>(test::LARGE_LIMIT).load(buffer, test::packed(buffer)));
        if (roomy_buffer) {
            EXPECT(buffer.reserve(100000));
        }
        EXPECT(buffer.edit([&](Message& unit) {
            if (place == Place::with_room) {
                spread(unit);
            }
            both(unit);
        }));
    }
    test::verify(buffer, model);
    // Again, in what the first edit() left behind.
    EXPECT(buffer.edit(both));
    test::verify(buffer, model);
}

// The operation has the same effect on the model and on a message, and returns the same.
template <class Op>
void same(const std::string& name, Op op) {
    const auto call = [&](auto& unit) -> std::int64_t {
        if constexpr (std::is_void_v<decltype(op(unit))>) {
            op(unit);
            return 0;
        } else {
            return static_cast<std::int64_t>(op(unit));
        }
    };
    const char* const places[] = {"loaded", "with room", "same edit"};
    for (const Place place : {Place::loaded, Place::with_room, Place::same_edit}) {
        for (const bool roomy : {false, true}) {
            test::gWhere = name + ", " + places[static_cast<int>(place)] + (roomy ? ", large buffer" : "");
            run<game::Unit<game::Lib>>(call, call, place, roomy);
            test::gWhere += ", marked";
            run<game::Unit<game::Marked>>(call, call, place, roomy);
        }
    }
    test::gWhere.clear();
}

// Each operation of XVector on the list that `list_of` picks, with its own elements as arguments.
template <class ListOf>
void vector_operations(const std::string& name, ListOf list_of) {
    const auto on_list = [&](const char* operation, auto op) {
        same(name + ": " + operation, [&](auto& unit) { return op(list_of(unit)); });
    };
    on_list("push_back(first)", [](auto& v) { v.push_back(v.front()); });
    on_list("push_back(last), 60 times", [](auto& v) {
        for (int i = 0; i != 60; ++i) {
            v.push_back(v.back());
        }
    });
    on_list("emplace_back(element)", [](auto& v) { v.emplace_back(v[1]); });
    on_list("emplace_back() = element", [](auto& v) {
        v.reserve(v.size() + 1);  // the element must not move while it is read
        auto& added = v.emplace_back();
        added = v[1];
    });
    on_list("pop_back()", [](auto& v) { v.pop_back(); });
    on_list("element = element", [](auto& v) { v[0] = v[1]; });
    on_list("element = itself", [](auto& v) {
        auto& element = v[1];
        element = v[1];
    });
    for (const std::size_t at : std::initializer_list<std::size_t>{0, 1, 2, 3}) {
        for (const std::size_t from : std::initializer_list<std::size_t>{0, 1, 2}) {
            on_list("insert(at, element)", [=](auto& v) {
                const auto place = v.insert(v.begin() + static_cast<std::ptrdiff_t>(at == 3 ? v.size() : at), v[from]);
                return place - v.begin();
            });
        }
        on_list("insert(at, own range)", [=](auto& v) {
            test::insert(v, at == 3 ? v.size() : at, part(v, 0, 3));
        });
        on_list("insert(at, everything)", [=](auto& v) {
            test::insert(v, at == 3 ? v.size() : at, part(v, 0, v.size()));
        });
        on_list("insert(at, nothing)", [=](auto& v) { test::insert(v, at == 3 ? v.size() : at, part(v, 1, 0)); });
    }
    on_list("append(itself)", [](auto& v) { test::append(v, v); });
    on_list("append(own range)", [](auto& v) { test::append(v, part(v, 1, 2)); });
    on_list("append(nothing)", [](auto& v) { test::append(v, part(v, 1, 0)); });
    on_list("assign(itself)", [](auto& v) { test::assign(v, v); });
    on_list("assign(own beginning)", [](auto& v) { test::assign(v, part(v, 0, 2)); });
    on_list("assign(own end)", [](auto& v) { test::assign(v, part(v, 1, v.size() - 1)); });
    on_list("assign(nothing)", [](auto& v) {
        test::assign(v, part(v, 0, 0));
        v.resize(3);
    });
    on_list("= itself", [](auto& v) {
        const auto& same = v;
        v = same;
    });
    on_list("erase(first)", [](auto& v) { return v.erase(v.begin()) - v.begin(); });
    on_list("erase(last)", [](auto& v) {
        const auto behind = v.erase(v.end() - 1);
        return v.end() - behind;
    });
    on_list("erase(range)", [](auto& v) { return v.erase(v.begin() + 1, v.end() - 1) - v.begin(); });
    on_list("erase(empty range)", [](auto& v) { return v.erase(v.begin() + 1, v.begin() + 1) - v.begin(); });
    on_list("erase(all), then fill", [](auto& v) {
        v.erase(v.begin(), v.end());
        v.resize(4);
    });
    on_list("clear()", [](auto& v) {
        v.clear();
        const bool empty = v.empty() && v.begin() == v.end();
        v.resize(2);
        return empty;
    });
    on_list("resize(more)", [](auto& v) { v.resize(v.size() + 7); });
    on_list("resize(the same)", [](auto& v) { v.resize(v.size()); });
    on_list("resize(less)", [](auto& v) { v.resize(2); });
    on_list("reserve()", [](auto& v) {
        v.reserve(77);
        const auto* const before = v.data();
        const bool enough = v.capacity() >= 77;
        v.resize(77);  // stays where it is
        const bool same = v.data() == before;
        v.resize(3);
        return enough && same;
    });
    on_list("erase_if()", [n = 0](auto& v) mutable {
        n = 0;
        return test::remove_if(v, [&](const auto&) { return n++ % 2 == 0; });
    });
    on_list("erase_if(all)", [](auto& v) {
        const std::size_t removed = test::remove_if(v, [](const auto&) { return true; });
        v.resize(3);
        return removed;
    });
}

void vectors() {
    vector_operations("numbers", [](auto& unit) -> auto& { return unit.steps; });
    vector_operations("texts", [](auto& unit) -> auto& { return unit.lines; });
    vector_operations("records", [](auto& unit) -> auto& { return unit.items; });
    vector_operations("lists", [](auto& unit) -> auto& { return unit.rows; });

    // Ranges of other types, and ones that can be read only once.
    same("append a list", [](auto& u) { test::append(u.steps, std::list<std::uint8_t>{1, 2, 3}); });
    same("insert a list", [](auto& u) { test::insert(u.steps, 3, std::list<std::uint16_t>{1, 2, 3}); });
    same("insert what is read once", [](auto& u) {
        std::istringstream input("5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30");
        const std::istream_iterator<std::uint16_t> first(input), last;
        if constexpr (test::ON_2X) {  // takes only forward iterators
            const std::vector<std::uint16_t> read(first, last);
            u.steps.insert(u.steps.begin() + 2, read.begin(), read.end());
        } else {
            u.steps.insert(u.steps.begin() + 2, first, last);
        }
    });
    same("append texts", [](auto& u) { test::append(u.lines, std::vector<std::string>{text(5), text(50), ""}); });
    // Texts that lie in the elements that make room for them.
    same("insert parts of the texts", [](auto& u) {
        const std::string_view line = u.lines[1];
        const std::vector<std::string_view> parts{line.substr(3), line.substr(0, 20), std::string_view(u.lines[4]).substr(1)};
        if constexpr (IS_MODEL<decltype(u)>) {
            const std::vector<std::string> copies(parts.begin(), parts.end());
            u.lines.insert(u.lines.begin(), copies.begin(), copies.end());
        } else {
            u.lines.insert(u.lines.begin(), parts.begin(), parts.end());
        }
    });
    same("emplace_back(part of a text)", [](auto& u) {
        const std::string part(std::string_view(u.lines[1]).substr(2, 20));
        if constexpr (IS_MODEL<decltype(u)>) {
            u.lines.emplace_back(part);
        } else {
            u.lines.emplace_back(std::string_view(u.lines[1]).substr(2, 20));
        }
    });
    same("a list of an element from another", [](auto& u) {
        u.rows[1] = u.rows[0];
        test::append(u.rows[2], u.rows[0]);
        u.items[0].marks = u.items[3].marks;
    });
    same("fill new elements", [](auto& u) {
        for (std::uint32_t i = 0; i != 30; ++i) {
            auto& item = test::emplace_at(u.items, i % (u.items.size() + 1));
            item.id = i;
            item.name = text(i);
            item.marks.resize(i);
        }
    });
    same("read", [](auto& u) {
        std::size_t sum = u.steps.front() + u.steps.back() + *u.steps.data() + *(u.steps.end() - 1) + u.steps.size();
        for (const auto& item : u.items) {
            sum = 31 * sum + item.id + item.name.size() + item.marks.size();
        }
        return sum;
    });
}

void strings() {
    // Lengths around those where the text moves from the record to a block and to a larger one.
    for (const std::size_t size : std::initializer_list<std::size_t>{0, 1, 9, 10, 11, 14, 15, 16, 17, 31, 32, 33, 63, 64, 65, 200}) {
        same("text of " + std::to_string(size), [=](auto& u) {
            u.name = text(size, 'E');
            u.lines[2] = text(size);
            u.lines[1].assign(std::string_view(text(size, 'F')));
            *u.title = text(size, 'G').c_str();
            u.tags[0].append(text(size));
            u.tags[1].append(text(size));
            const bool same = std::string(u.name.c_str()) == text(size, 'E') && u.name.size() == size &&
                              u.name.empty() == (size == 0) && u.name == u.name && u.lines[2] == text(size);
            return same;
        });
    }
    for (const std::size_t from : std::initializer_list<std::size_t>{0, 1, 5, 25, 39, 40}) {
        for (const std::size_t count : std::initializer_list<std::size_t>{0, 1, 8, 10, 11, 25, 40}) {
            const auto cut = [=](std::string_view name) { return name.substr(std::min(from, name.size()), count); };
            same("assign a part of itself", [=](auto& u) {
                const std::string copy(cut(u.name));
                if constexpr (IS_MODEL<decltype(u)>) {
                    u.name = copy;
                } else {
                    u.name.assign(cut(u.name));
                }
            });
            same("append a part of itself", [=](auto& u) {
                const std::string copy(cut(u.name));
                if constexpr (IS_MODEL<decltype(u)>) {
                    u.name.append(copy);
                } else {
                    u.name.append(cut(u.name));
                }
            });
        }
    }
    same("append itself", [](auto& u) {
        for (int i = 0; i != 5; ++i) {
            u.name.append(u.name);
            u.lines[0].append(u.lines[0]);
        }
    });
    same("a text without characters or an address", [](auto& u) {
        const std::string_view nothing;
        u.name.append(nothing);
        u.lines[0].append(text(2000));
        u.lines[0] = nothing;
        u.lines[1].append(nothing);
        u.tags[0] = nothing;
    });
    same("= itself", [](auto& u) {
        const auto& name = u.name;
        u.name = name;
    });
    same("= another", [](auto& u) {
        u.name = u.lines[1];
        u.lines[1] = u.lines[0];
        u.lines[0] = u.tags[1];
        u.tags[0] = u.tags[1];
    });
    same("clear", [](auto& u) {
        u.name.clear();
        u.lines[0].clear();
        return u.name.empty() && u.name.size() == 0 && u.name.c_str()[0] == 0;
    });
    same("characters", [](auto& u) {
        u.name = std::string("a zero \0 inside and \x80\xff behind", 30);
        u.lines[0] = std::string("\0", 1);
        return u.name.size() + std::string(u.name.c_str()).size();
    });
    same("order", [](auto& u) {
        const std::vector<std::string> sorted{"", std::string("\0", 1), "a", std::string("a\0", 2), "ab", "b", "b, longer than the record",
                                              "b, longer than the record.", "c", "\x7f", "\x80", "\xff"};
        u.lines.clear();
        test::append(u.lines, sorted);
        std::size_t right = 0;
        for (std::size_t i = 0; i != sorted.size(); ++i) {
            for (std::size_t j = 0; j != sorted.size(); ++j) {
                const auto &a = u.lines[i], &b = u.lines[j];
                right += (a < b) == (i < j) && (a == b) == (i == j) && (a >= b) == (i >= j) && (a != b) == (i != j);
                right += (a < sorted[j]) == (i < j) && (a == sorted[j]) == (i == j) && (a > sorted[j]) == (i > j);
            }
        }
        return right;
    });
}

void maps() {
    same("[] of a key that is there", [](auto& u) {
        u.bag[9].id = 5;
        u.notes["b"] += 1;
    });
    for (const std::uint32_t key : std::initializer_list<std::uint32_t>{0, 7, 21}) {
        same("[] of a new key", [=](auto& u) {
            auto& item = u.bag[key];
            const bool fresh = item.name.empty();
            item.name = text(30 + key);
            u.counts[static_cast<std::int16_t>(5 * static_cast<int>(key) - 40)] = 1;
            return fresh;
        });
    }
    same("many new keys", [](auto& u) {
        for (std::uint32_t i = 0; i != 60; ++i) {
            u.bag[i * 37 % 61].id = i;
            u.counts[static_cast<std::int16_t>(i * 37 % 61)] = i;
            u.notes[text(i % 23, static_cast<char>('a' + i % 5))] = static_cast<std::int32_t>(i);
        }
        return u.bag.size() + u.counts.size() + u.notes.size();
    });
    // Keys that lie in the entries that move.
    same("[] of its own key", [](auto& u) { u.notes[u.notes.begin()->first] = 8; });
    same("[] of a part of its own key", [](auto& u) {
        const auto last = std::prev(u.notes.end());
        const std::string copy(std::string_view(last->first).substr(1));
        if constexpr (IS_MODEL<decltype(u)>) {
            u.notes[copy] = 9;
        } else {
            u.notes[std::string_view(last->first).substr(1)] = 9;
        }
    });
    same("[] of its own value", [](auto& u) {
        const auto second = std::next(u.bag.begin());
        u.bag[second->second.marks[0] + 1].id = 3;
        u.counts[static_cast<std::int16_t>(u.counts.begin()->second - 1)] = 3;
    });
    same("erase its own key", [](auto& u) {
        const bool first = u.notes.erase(u.notes.begin()->first) != 0;
        const bool second = u.bag.erase(std::next(u.bag.begin())->first) != 0;
        const bool third = u.counts.erase(u.counts.begin()->first) != 0;
        return first && second && third;
    });
    same("erase a key that is not there", [](auto& u) {
        return u.bag.erase(1000u) + 2 * u.notes.erase("no") + 4 * u.counts.erase(std::int16_t{99});
    });
    same("erase positions", [](auto& u) {
        std::int64_t left = 0;
        for (auto at = u.counts.begin(); at != u.counts.end();) {
            if (at->first % 2 == 0) {
                at = u.counts.erase(at);
            } else {
                left += at->second;
                ++at;
            }
        }
        return left;
    });
    same("value = value", [](auto& u) {
        auto& to = u.bag.find(13)->second;
        to = u.bag.find(20)->second;
        to = u.bag.find(13)->second;
        u.items[0] = to;
        u.bag.find(1)->second = u.items[3];
    });
    same("= itself", [](auto& u) {
        const auto &bag = u.bag;
        const auto &notes = u.notes;
        u.bag = bag;
        u.notes = notes;
    });
    same("reserve", [](auto& u) {
        if constexpr (requires { u.bag.reserve(1); }) {
            u.bag.reserve(30);
            u.notes.reserve(2);
            u.counts.reserve(1000);
        }
    });
    same("clear", [](auto& u) {
        u.bag.clear();
        u.notes.clear();
        u.counts.clear();
        const bool empty = u.bag.empty() && u.bag.size() == 0 && u.bag.begin() == u.bag.end() && !test::contains(u.bag, 1u);
        u.bag[4].name = text(12);
        return empty;
    });
    same("find", [](auto& u) {
        const auto& bag = u.bag;
        std::size_t found = 0;
        for (std::uint32_t key = 0; key != 25; ++key) {
            const auto at = bag.find(key);
            found = 2 * found + (at != bag.end() && at->first == key && at->second.marks.size() == 1);
            found += test::contains(u.bag, key) != (at != bag.end());
        }
        return found;
    });
}

void optionals_and_records() {
    same("emplace", [](auto& u) {
        u.title.emplace() = text(12);
        u.place.emplace().x = 5;
        u.items[1].price.emplace() = 3;
        return u.place->y == 0 && u.title.has_value() && bool(u.title);
    });
    same("reset", [](auto& u) {
        u.title.reset();
        u.place.reset();
        u.items[0].price.reset();
        return u.title.has_value() || u.place || u.items[0].price.has_value();
    });
    same("= value", [](auto& u) {
        u.title.reset();
        u.title = u.lines[1];
        u.items[1].price = 44;
        u.items[2].price = *u.items[1].price + 1;
        return *u.items[2].price;
    });
    for (const std::size_t from : std::initializer_list<std::size_t>{0, 1, 14, 15, 16, 25}) {
        same("= a part of itself", [=](auto& u) {
            const std::string_view title = *u.title;
            if constexpr (IS_MODEL<decltype(u)>) {
                u.title = std::string(title.substr(std::min(from, title.size())));
            } else {
                u.title = title.substr(std::min(from, title.size()));
            }
        });
    }
    same("= itself", [](auto& u) {
        const auto& title = u.title;
        const auto& place = u.place;
        u.title = title;
        u.place = place;
        u.place = *place;
    });
    same("copy of one without containers", [](auto& u) {
        const auto place = u.place;
        const auto price = u.items[0].price;
        u.place.reset();
        u.items[0].price.reset();
        u.place = place;
        u.items[1].price = price;
        return place->y;
    });
    same("record = record", [](auto& u) {
        u.items[0] = u.items[3];
        u.items[3] = u.items[1];
        u.items[1] = u.items[1];
        u.items[2] = u.bag.find(20)->second;
        u.tags = u.tags;
    });
    same("everything = {}", [](auto& u) {
        u.items[0].name.clear();
        u.items.clear();
        u.rows.clear();
        u.lines.clear();
        u.steps.clear();
        u.bag.clear();
        u.notes.clear();
        u.counts.clear();
        fill(u);
        u.items.erase(u.items.begin(), u.items.end() - 4);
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
    for (int scope = 0; scope != 300 && test::gFailures == 0; ++scope) {
        test::gWhere = (test::IS_MARKED<Message> ? "marked keys, scope " : "keys, scope ") + std::to_string(scope);
        EXPECT(buffer.edit([&](Message& message) {
            const auto both = [&](auto& expected, auto& map, const auto& key, const auto& own_key, const auto& set) {
                EXPECT(test::contains(map, own_key) == test::contains(expected, key));
                if (random() % 3 == 0) {
                    EXPECT((map.erase(own_key) != 0) == (expected.erase(key) != 0));
                } else {
                    set(expected[key]);
                    set(map[own_key]);
                }
                EXPECT(map.size() == expected.size());
            };
            const auto same = [&](auto& expected, auto& map, const auto& key, const auto& set) {
                both(expected, map, key, key, set);
            };
            const std::uint8_t value = static_cast<std::uint8_t>(random());
            const auto set_number = [&](auto& to) { to = value; };
            const std::string string = text(value % 40, static_cast<char>('a' + value % 7));
            const auto set_text = [&](auto& to) { to = string; };
            for (int i = 0; i != 3; ++i) {
                same(model.bytes, message.bytes, number(std::type_identity<std::uint8_t>{}), set_number);
                same(model.small, message.small, number(std::type_identity<std::int8_t>{}), set_number);
                same(model.names, message.names, number(std::type_identity<std::uint16_t>{}), set_text);
                same(model.numbers, message.numbers, number(std::type_identity<std::int32_t>{}), set_number);
                same(model.large, message.large, number(std::type_identity<std::uint64_t>{}), set_number);
                same(model.both, message.both, number(std::type_identity<std::int64_t>{}), set_number);
                same(model.ranks, message.ranks, static_cast<game::Rank>(random() % 3 * 32767), set_number);
                const auto x = number(std::type_identity<std::int32_t>{}) / 3;
                const auto y = number(std::type_identity<std::int16_t>{});
                const auto rank = static_cast<game::Rank>(random() % 3);
                both(model.cells, message.cells, game::Cell<game::Std>{x, y, rank}, game::Cell<In>{x, y, rank},
                     [&](auto& list) { list.resize(value % 5); });
                std::string key = text(random() % 14, 'x');
                key += random() % 2 == 0 ? std::string() : std::string(random() % 3, static_cast<char>(random()));
                same(model.texts, message.texts, key, set_text);
            }
        }));
        test::verify(buffer, model);
    }
    test::gWhere.clear();
}

}  // namespace

int main(int argc, char** argv) {
    vectors();
    strings();
    maps();
    optionals_and_records();
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    keys<game::Keys<game::Lib>>(seed);
    keys<game::Keys<game::Marked>>(seed);
    return test::finish("test_operations");
}
