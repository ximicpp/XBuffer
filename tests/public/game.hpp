// One message for most tests, in three versions: with the containers of std, which say what is right, with those of the
// library, and the same again as a type that is exchanged with players. An operation written as a generic function does the
// same to all of them: it takes the message `in` and the record, and writes in[unit.name] = "x". For std that is the field
// itself, see game::Direct. content_of() turns any of them into the content that tests/format/checker.hpp compares and packs.
#pragma once

#include "../format/checker.hpp"

#include <xbuffer/xbuffer.hpp>

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace lib = xbuffer;

namespace game {

struct Std {
    using String = std::string;
    template <class T>
    using Vector = std::vector<T>;
    template <class K, class V>
    using Map = std::map<K, V>;
    template <class T>
    using Optional = std::optional<T>;
};
struct Lib {
    using String = lib::XString;
    template <class T>
    using Vector = lib::XVector<T>;
    template <class K, class V>
    using Map = lib::XMap<K, V>;
    template <class T>
    using Optional = lib::XOptional<T>;
};
struct Marked : Lib {};

// What lib::XSpace is for a message, for a record of std: the containers know their content themselves.
struct Direct {
    template <class T>
    T& operator[](T& field) const {
        return field;
    }
    template <class T>
    void copy(T& to, const Direct&, const T& from) const {
        T made(from);   // `from` can be a part of `to`
        to = std::move(made);
    }
};

enum class Rank : std::uint16_t { none, soldier, captain };

template <class In>
struct Place {
    float x;
    float y;
};
template <class In>
struct Item {
    std::uint32_t id;
    typename In::String name;
    typename In::template Vector<std::uint32_t> marks;
    typename In::template Optional<std::int32_t> price;
    Rank rank;
    std::uint16_t reserved;
};
template <class In>
struct Unit {
    std::uint64_t id;
    double weight;
    typename In::String name;
    std::uint32_t level;
    typename In::template Vector<Item<In>> items;
    typename In::template Map<std::uint32_t, Item<In>> bag;
    typename In::template Map<typename In::String, std::int32_t> notes;
    typename In::template Vector<std::uint16_t> steps;
    typename In::template Vector<typename In::String> lines;
    typename In::template Vector<typename In::template Vector<std::uint8_t>> rows;
    typename In::template Optional<Place<In>> place;
    typename In::template Optional<typename In::String> title;
    std::array<typename In::String, 2> tags;
    typename In::template Map<std::int16_t, std::int64_t> counts;  // padding between key and value
    bool alive;
    std::uint8_t kind;
    std::uint16_t team;
};

inline constexpr const char* UNIT =
    "test.Unit {id u64, weight f64, name string, level u32, items [ITEM], bag <u32 ITEM>, notes <string i32>, steps [u16], "
    "lines [string], rows [[u8]], place ?{x f32, y f32}, title ?string, tags 2*string, counts <i16 i64>, alive bool, "
    "kind u8, team u16}";
inline constexpr const char* ITEM =
    "{id u32, name string, marks [u32], price ?i32, rank enum_u16, reserved u16}";

inline checker::Message unit_type() {
    std::string text = UNIT;
    for (std::size_t at; (at = text.find("ITEM")) != std::string::npos;) {
        text.replace(at, 4, ITEM);
    }
    return checker::parse(text);
}

}  // namespace game

// fields(x): references to all fields. The names only count them.
#define GAME_FIELDS(T, ...) \
    template <class In> \
    auto fields(const T<In>& record) { \
        const auto& [__VA_ARGS__] = record; \
        return std::tie(__VA_ARGS__); \
    }
#define GAME_RECORD(T, ...) \
    XBUFFER_RECORD(T<game::Lib>, __VA_ARGS__) \
    XBUFFER_RECORD(T<game::Marked>, __VA_ARGS__)

namespace game {
GAME_FIELDS(Place, a, b)
GAME_FIELDS(Item, a, b, c, d, e, f)
GAME_FIELDS(Unit, a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, q)

template <class In>
checker::Message describe(const Unit<In>*) {
    return unit_type();
}
}  // namespace game

GAME_RECORD(game::Place, x, y)
GAME_RECORD(game::Item, id, name, marks, price, rank, reserved)
GAME_RECORD(game::Unit, id, weight, name, level, items, bag, notes, steps, lines, rows, place, title, tags, counts, alive,
            kind, team)
XBUFFER_MESSAGE(game::Unit<game::Lib>, "test.Unit")
XBUFFER_CLIENT_MESSAGE(game::Unit<game::Marked>, "test.Unit")

namespace test {

// A model without content. GCC 13 for Windows crashes if `Model{}` is the argument of a function.
template <class Model>
inline const Model EMPTY{};

template <class T>
inline constexpr bool IS_SPARE = false;
template <auto N>
inline constexpr bool IS_SPARE<lib::XSpare<N>> = true;
template <class T>
inline constexpr bool IS_TEXT = std::is_same_v<T, std::string> || std::is_same_v<T, lib::XString>;

// `in` is game::Direct, or what reads a message: an lib::XConstSpace.
// As checker::parts(), which copies them all.
template <class... Values>
checker::Value whole_of(Values&&... parts) {
    checker::Value result;
    result.parts.reserve(sizeof...(parts));
    (result.parts.push_back(std::move(parts)), ...);
    return result;
}

template <class In, class T>
checker::Value content_of(const In& in, const T& x) {
    if constexpr (std::is_arithmetic_v<T> || std::is_enum_v<T>) {
        std::uint64_t bits = 0;
        if constexpr (std::is_same_v<T, float>) {
            bits = std::bit_cast<std::uint32_t>(x);
        } else if constexpr (std::is_same_v<T, double>) {
            bits = std::bit_cast<std::uint64_t>(x);
        } else {
            bits = static_cast<std::uint64_t>(x);
        }
        return checker::number(bits, sizeof(T));
    } else if constexpr (IS_TEXT<T>) {
        return checker::text(in[x]);
    } else if constexpr (std::is_same_v<T, std::string_view>) {   // the key of a map
        return checker::text(x);
    } else if constexpr (requires { x.has_value(); }) {
        return x.has_value() ? whole_of(content_of(in, *x)) : checker::Value();
    } else if constexpr (requires { typename T::mapped_type; }) {
        checker::Value result;
        for (const auto& entry : in[x]) {
            result.parts.push_back(whole_of(content_of(in, entry.first), content_of(in, entry.second)));
        }
        return result;
    } else if constexpr (requires { typename T::value_type; }) {
        checker::Value result;
        if constexpr (requires { std::tuple_size<T>::value; }) {   // std::array
            for (const auto& element : x) {
                result.parts.push_back(content_of(in, element));
            }
        } else {
            for (const auto& element : in[x]) {
                const typename T::value_type& value = element;   // which std::vector<bool> does not have
                result.parts.push_back(content_of(in, value));
            }
        }
        return result;
    } else if constexpr (IS_SPARE<T>) {
        return checker::text({reinterpret_cast<const char*>(&x), sizeof(T)});
    } else {
        return std::apply([&](const auto&... field) { return whole_of(content_of(in, field)...); }, fields(x));
    }
}
template <class T>
checker::Value content_of(const T& model) {
    return content_of(game::Direct{}, model);
}

// Calls that std and the library name differently, or that std does not allow with a part of the container itself. A list is what
// in[field] gives: a reference to a std::vector, or an lib::XVectorAccess.
template <class T>
inline constexpr bool IS_STD_LIST = false;
template <class T>
inline constexpr bool IS_STD_LIST<std::vector<T>> = true;
template <class V>
inline constexpr bool IS_STD = IS_STD_LIST<std::remove_cvref_t<V>>;

template <class V>
auto position(V&& list, std::size_t index) {
    return list.begin() + static_cast<std::ptrdiff_t>(index);
}
template <class V, class R>
void append(V&& to, const R& range) {
    if constexpr (IS_STD<V>) {
        const std::remove_cvref_t<V> copy(range.begin(), range.end());
        to.insert(to.end(), copy.begin(), copy.end());
    } else {
        to.append(range);
    }
}
template <class V, class R>
void assign(V&& to, const R& range) {
    if constexpr (IS_STD<V>) {
        std::remove_cvref_t<V> copy(range.begin(), range.end());
        to = std::move(copy);
    } else {
        to.assign(range);
    }
}
template <class V, class R>
void insert(V&& to, std::size_t at, const R& range) {
    if constexpr (IS_STD<V>) {
        const std::remove_cvref_t<V> copy(range.begin(), range.end());
        to.insert(position(to, at), copy.begin(), copy.end());
    } else {
        to.insert(position(to, at), range.begin(), range.end());
    }
}
template <class V>
auto& emplace_at(V&& list, std::size_t index) {
    return *list.emplace(position(list, index));
}
template <class V>
void erase_at(V&& list, std::size_t index) {
    list.erase(position(list, index));
}
template <class V, class P>
std::size_t remove_if(V&& from, P predicate) {
    return erase_if(from, predicate);
}
// Another element with the content of this one. For the library a number or a text is an argument like any other; of a record it
// makes a new one, and then copies the content.
template <class In, class V>
void insert_copy(In&& in, V&& list, std::size_t at, std::size_t from) {
    using T = typename std::remove_cvref_t<V>::value_type;
    if constexpr (IS_STD<V>) {
        const T copy = list[from];
        list.insert(position(list, at), copy);
    } else if constexpr (std::is_trivially_copyable_v<T>) {
        list.insert(position(list, at), list[from]);
    } else if constexpr (IS_TEXT<T>) {
        list.insert(position(list, at), in[list[from]]);
    } else {
        auto& added = emplace_at(list, at);
        in.copy(added, in, list[from < at ? from : from + 1]);
    }
}
// Takes an element out of the list: a record of std, or an lib::XTaken.
template <class V>
auto extract(V&& list, std::size_t index) {
    if constexpr (IS_STD<V>) {
        auto result = std::move(list[index]);
        list.erase(position(list, index));
        return result;
    } else {
        return list.extract(position(list, index));
    }
}

}  // namespace test
