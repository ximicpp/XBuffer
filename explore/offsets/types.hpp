// "Memory is the message" with handles and offsets, second prototype: what records are made of.
//
//     struct Item { std::uint32_t id, count; off::Text name; off::List<std::uint32_t> flags; };
//     struct Hero { std::uint64_t id; std::int32_t gold; std::uint32_t level; off::Text name; off::Map<std::uint32_t, Item> items; };
//     OFF_RECORD(Item, id, count, name, flags)
//     OFF_RECORD(Hero, id, gold, level, name, items)
//
// A container in a record is a handle: where its block starts, counted from the start of the message, and how many elements
// there are. Only the message can follow it. So a record is the same bytes wherever it lies: in the message, in another place
// of the message, or on the stack.
//
// A prototype for GCC and Clang on little-endian hosts with 64 bits.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <type_traits>
#include <utility>

#if defined(__SANITIZE_ADDRESS__)
#define OFF_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define OFF_ASAN 1
#endif
#endif
#ifndef OFF_ASAN
#define OFF_ASAN 0
#endif
#if OFF_ASAN
extern "C" void __asan_poison_memory_region(const volatile void*, std::size_t);
extern "C" void __asan_unpoison_memory_region(const volatile void*, std::size_t);
#endif
// Checks that every handle leads to a block of this message, and moves the message whenever its references end.
#ifndef OFF_DEBUG
#define OFF_DEBUG OFF_ASAN
#endif

#define OFF_INLINE [[gnu::always_inline]] inline
#define OFF_LAMBDA __attribute__((always_inline))
#define OFF_NOINLINE [[gnu::noinline]]

namespace off {

using u32 = std::uint32_t;
using u64 = std::uint64_t;
using Bytes = std::byte*;
using Own = char32_t;   // no field has this type, so a loop that writes elements keeps sizes and places in registers

[[noreturn, gnu::cold]] OFF_NOINLINE void fail(const char* what) {
    std::fprintf(stderr, "offsets: %s\n", what);
    std::abort();
}

constexpr u64 round_up(u64 n) { return (n + 7) & ~u64{7}; }
template <class T>
OFF_INLINE T load(const void* from) {
    T value;
    std::memcpy(&value, from, sizeof(T));
    return value;
}
template <class T>
OFF_INLINE void store(void* to, T value) {
    std::memcpy(to, &value, sizeof(T));
}

// ---------------------------------------------------------------- containers

// 8 bytes. The blocks lie at multiples of 8, so three bits of `at` are free:
//     0        empty
//     ... 00   a block that is as long as its content
//     ... 01   a block with room, which a Room in front of it describes
//     ... 10   texts of 1 to 7 characters lie in the handle: byte 0 is 2 + 4 * length, all behind the characters is 0
// Moving a handle takes the content along and leaves an empty one. There are no copies: two handles of one block would be
// two owners.
struct Handle {
    Own at = 0;
    Own size = 0;

    constexpr Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    OFF_INLINE Handle(Handle&& other) noexcept : at(std::exchange(other.at, 0)), size(std::exchange(other.size, 0)) {}
    OFF_INLINE Handle& operator=(Handle&& other) noexcept {   // the other one owns what this one had
        std::swap(at, other.at);
        std::swap(size, other.size);
        return *this;
    }
    OFF_INLINE bool roomy() const { return (at & 3) == 0 && at != 0; }
    OFF_INLINE bool in_place() const { return (at & 2) != 0; }
    OFF_INLINE bool in_block() const { return at > 7 && (at & 2) == 0; }
    OFF_INLINE u32 block() const { return at & ~7u; }
};
inline constexpr u32 IN_PLACE = 7;   // characters

struct Text : Handle {};
template <class T>
struct List : Handle {
    using Element = T;
};
// Keys in ascending order in an array of their own, the values in another one. Large values, and those with containers, stay
// where they are when others come and go; the places of the values then lie behind the keys.
template <class K, class V>
struct Map : Handle {
    using Key = K;
    using Value = V;
};

struct Room {          // in front of the elements
    Own capacity;
    Own free;          // maps: 1 + the first of the free places among the values, each of which names the next one
};

struct Header {        // 32 bytes, like that of XBuffer
    u32 mark;
    u32 used;
    u64 type;
    u32 dead;
    u32 extra[3];
};
static_assert(sizeof(Header) == 32 && sizeof(Room) == 8 && sizeof(Text) == 8);
inline constexpr u32 MARK = 0x0146464f;   // "OFF", version 1

// ---------------------------------------------------------------- what the compiler knows of a type

enum class Kind : u32 { number = 1, boolean, text, list, map, array, record };

template <class T>
struct Fields;   // OFF_RECORD defines it

constexpr u64 mixed(u64 hash, u64 with) {
    hash = (hash ^ with) * 0x9e3779b97f4a7c15u;
    return hash ^ hash >> 32;
}

// holds: there are containers in it. checks: not all of its bytes are fine in a message from anywhere.
template <class T>
struct Type {
    static_assert(std::is_class_v<T>, "a field is a number, bool, an enum, std::array, Text, List, Map or a record");
    static constexpr Kind kind = Kind::record;
    static constexpr bool holds = Fields<T>::holds, checks = Fields<T>::checks, dense = Fields<T>::dense;
    static constexpr u64 print = Fields<T>::print;
};
template <class T>
    requires(std::is_arithmetic_v<T> || std::is_enum_v<T>)
struct Type<T> {
    static_assert(sizeof(T) <= 8);
    static constexpr Kind kind = std::is_same_v<T, bool> ? Kind::boolean : Kind::number;
    static constexpr bool holds = false, checks = kind == Kind::boolean, dense = true;
    static constexpr u64 print = mixed(static_cast<u64>(kind), sizeof(T) * 4 + std::is_floating_point_v<T> * 2 + std::is_signed_v<T>);
};
template <>
struct Type<Text> {
    static constexpr Kind kind = Kind::text;
    static constexpr bool holds = true, checks = true, dense = true;
    static constexpr u64 print = mixed(0, static_cast<u64>(kind));
};
template <class T>
struct Type<List<T>> {
    static constexpr Kind kind = Kind::list;
    static constexpr bool holds = true, checks = true, dense = Type<T>::dense;
    static constexpr u64 print = mixed(static_cast<u64>(kind), Type<T>::print);
};
template <class K, class V>
struct Type<Map<K, V>> {
    static_assert(std::is_integral_v<K> || std::is_enum_v<K> || std::is_same_v<K, Text>, "the key of a map");
    static constexpr Kind kind = Kind::map;
    static constexpr bool holds = true, checks = true, dense = Type<V>::dense;
    static constexpr u64 print = mixed(mixed(static_cast<u64>(kind), Type<K>::print), Type<V>::print);
};
template <class T, std::size_t N>
struct Type<std::array<T, N>> {
    static constexpr Kind kind = Kind::array;
    static constexpr bool holds = Type<T>::holds, checks = Type<T>::checks, dense = Type<T>::dense;
    static constexpr u64 print = mixed(mixed(static_cast<u64>(kind), N), Type<T>::print);
};
// While the fields of a record are added up.
struct Layout {
    std::size_t end = 0;
    std::size_t align = 1;
    bool padded = false;
    u64 print = static_cast<u64>(Kind::record);

    template <class F>
    constexpr Layout with() const {
        const std::size_t at = (end + alignof(F) - 1) / alignof(F) * alignof(F);
        return {at + sizeof(F), align < alignof(F) ? alignof(F) : align, padded || at != end, mixed(print, Type<F>::print)};
    }
    constexpr std::size_t size() const { return (end + align - 1) / align * align; }
};
template <class T>
inline constexpr u64 FINGERPRINT = Type<T>::print;
// No byte of a packed message is anything but its content: messages to players need that.
template <class T>
inline constexpr bool DENSE = Type<T>::dense;

}  // namespace off

// Every field, in the order of the struct.
#define OFF_RECORD(T, ...)                                                                                            \
    template <>                                                                                                       \
    struct off::Fields<T> {                                                                                           \
        static constexpr bool holds = false OFF_EACH(OFF_HOLDS, T, __VA_ARGS__);                                      \
        static constexpr bool checks = false OFF_EACH(OFF_CHECKS, T, __VA_ARGS__);                                    \
        static constexpr Layout layout = Layout{} OFF_EACH(OFF_WITH, T, __VA_ARGS__);                                 \
        static_assert(layout.size() == sizeof(T), "OFF_RECORD needs every field, in the order of the struct");        \
        static constexpr bool dense = !layout.padded && layout.end == sizeof(T) OFF_EACH(OFF_DENSE, T, __VA_ARGS__);  \
        static constexpr u64 print = layout.print;                                                                    \
        template <class R, class F>                                                                                   \
        OFF_INLINE static bool each(R& r, F f) {   /* until one returns false */                                      \
            return true OFF_EACH(OFF_VISIT, T, __VA_ARGS__);                                                          \
        }                                                                                                             \
        template <class R, class S, class F>                                                                          \
        OFF_INLINE static void both(R& r, S& s, F f) {                                                                \
            OFF_EACH(OFF_VISIT_BOTH, T, __VA_ARGS__)                                                                  \
        }                                                                                                             \
    };
#define OFF_HOLDS(T, F) || Type<decltype(T::F)>::holds
#define OFF_CHECKS(T, F) || Type<decltype(T::F)>::checks
#define OFF_DENSE(T, F) && Type<decltype(T::F)>::dense
#define OFF_WITH(T, F) .template with<decltype(T::F)>()
#define OFF_VISIT(T, F) && f(r.F)
#define OFF_VISIT_BOTH(T, F) f(r.F, s.F);

#define OFF_EXPAND(...) OFF_EXPAND3(OFF_EXPAND3(OFF_EXPAND3(OFF_EXPAND3(__VA_ARGS__))))
#define OFF_EXPAND3(...) OFF_EXPAND2(OFF_EXPAND2(OFF_EXPAND2(OFF_EXPAND2(__VA_ARGS__))))
#define OFF_EXPAND2(...) OFF_EXPAND1(OFF_EXPAND1(OFF_EXPAND1(OFF_EXPAND1(__VA_ARGS__))))
#define OFF_EXPAND1(...) __VA_ARGS__
#define OFF_PARENS ()
#define OFF_EACH(M, T, ...) __VA_OPT__(OFF_EXPAND(OFF_STEP(M, T, __VA_ARGS__)))
#define OFF_STEP(M, T, A, ...) M(T, A) __VA_OPT__(OFF_AGAIN OFF_PARENS(M, T, __VA_ARGS__))
#define OFF_AGAIN() OFF_STEP
