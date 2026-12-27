// "Memory is the message", prototypes with handles: what records are made of, and what a type looks like at run time.
//
//     struct Hero { std::uint32_t id; std::int32_t hp; Text name; List<std::uint32_t> skills; };
//     MIM_RECORD(Hero, id, hp, name, skills)
//     Message<Unit> m;
//     Hero& hero = m.add(m.root().heroes);
//     m.set(hero.name, "Ada");
//     for (std::uint32_t skill : m[hero.skills]) ...
//
// Records are plain data. A container in a record is a handle that only the message can follow, so records can be copied,
// moved and sorted as bytes. offsets.hpp and slots.hpp are two ways to build a message of them.
//
// Prototypes: little-endian, no error returns, no limits, no protection against misuse.
#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#define MIM_INLINE [[gnu::always_inline]] inline
#define MIM_NOINLINE [[gnu::noinline]]

namespace mim {

using u32 = std::uint32_t;
using u64 = std::uint64_t;
using Bytes = std::byte*;
using Own = char32_t;   // no element has this type, so a loop that writes elements keeps sizes and places in registers
enum class Limit : u32 { none = ~u32{0} };   // nor has any size or place this one

constexpr u32 round_up(u64 n) { return static_cast<u32>((n + 7) & ~u64{7}); }
template <class T>
MIM_INLINE T load(const void* from) {
    T value;
    std::memcpy(&value, from, sizeof(T));
    return value;
}
template <class T>
MIM_INLINE void store(void* to, T value) {
    std::memcpy(to, &value, sizeof(T));
}

struct Header {   // 32 bytes, as in the rewrite
    u32 mark;
    u32 used;
    u64 type;
    u32 dead;
    u32 extra[3];
};
static_assert(sizeof(Header) == 32);
inline constexpr u32 MARK = 0x014d494d;
inline constexpr u32 SLACK = 32;   // bytes behind the end that a copy may read or write

#ifdef MIM_SLOTS
struct Handle {
    Own slot = 0;   // the number of an entry of the message's directory; entry 0 is empty and shared by all unused handles
};
#else
struct Handle {     // blocks are aligned to 8. Bit 0 of `at`: {capacity, 0} lies in front of the block
    Own at = 0;     // bit 1, strings only: up to 7 characters lie here, byte 0 is 2 | length << 2
    Own size = 0;
};
#endif

template <class T>
struct List : Handle {};
struct Text : Handle {};
template <class K, class V>
struct Entry {
    K first;
    V second;
};
template <class K, class V>
using Map = List<Entry<K, V>>;   // sorted by its keys

struct Table;
struct Link {
    u32 at;                 // where in the record a handle lies
    const Table* element;
};
struct Table {
    u32 size;
    u32 count;
    const Link* links;
    bool text;
};
template <class T>
struct Fields {   // of a type without a description: none
    static constexpr u32 count = 0;
    static constexpr void fill(Link*, u32, u32&) {}
};
template <class T>
struct Tables {
    static constexpr u32 count = Fields<T>::count;
    struct Links {
        Link of[count + 1]{};
    };
    static constexpr Links make() {
        Links r;
        u32 n = 0;
        Fields<T>::fill(r.of, 0, n);
        return r;
    }
    static constexpr Links links = make();
    static constexpr Table table{sizeof(T), count, links.of, std::is_same_v<T, char>};
};
template <class T>
struct Fields<List<T>> {
    static constexpr u32 count = 1;
    static constexpr void fill(Link* l, u32 at, u32& n) { l[n++] = {at, &Tables<T>::table}; }
};
template <>
struct Fields<Text> {
    static constexpr u32 count = 1;
    static constexpr void fill(Link* l, u32 at, u32& n) { l[n++] = {at, &Tables<char>::table}; }
};
template <class K, class V>
struct Fields<Entry<K, V>> {
    static constexpr u32 count = Fields<K>::count + Fields<V>::count;
    static constexpr void fill(Link* l, u32 at, u32& n) {
        using E = Entry<K, V>;
        Fields<K>::fill(l, at, n);
        Fields<V>::fill(l, at + static_cast<u32>(offsetof(E, second)), n);
    }
};

// The rules of growth of the rewrite, so that only the layouts differ. Sizes are in bytes.
MIM_INLINE u64 grown(u32 capacity, bool exact) {   // a block of exact size first becomes a quarter larger
    return u64{capacity} + (exact && capacity >= 256 ? capacity / 4 : capacity);
}
MIM_INLINE u32 kept_room(u32 bytes, u32 capacity) {   // tidying up leaves room for half as much again, or for as much
    const u32 most = bytes + (bytes >= 4096 ? bytes : bytes / 2);
    return capacity == bytes || bytes < 64 ? 0 : round_up(std::max(std::min(capacity, most), bytes + bytes / 8));
}

template <class T>
struct Range {
    T* first;
    std::size_t count;
    MIM_INLINE T* begin() const { return first; }
    MIM_INLINE T* end() const { return first + count; }
    MIM_INLINE T& operator[](std::size_t i) const { return first[i]; }
    MIM_INLINE std::size_t size() const { return count; }
    MIM_INLINE bool empty() const { return count == 0; }
    MIM_INLINE T& back() const { return first[count - 1]; }
};

// Copies up to 32 bytes as 32: both sides have SLACK bytes behind their end.
MIM_INLINE void copy_block(Bytes to, const std::byte* from, u32 bytes) {
    if (bytes <= 32) {
        std::memcpy(to, from, 32);
    } else {
        std::memcpy(to, from, bytes);
    }
}
// Zeros from `bytes` to the next multiple of 8.
MIM_INLINE void clear_padding(Bytes block, u32 bytes) {
    const u32 all = round_up(bytes);
    if (all != bytes) {
        store(block + all - 8, load<u64>(block + all - 8) & (~u64{0} >> (8 * (all - bytes))));
    }
}

}  // namespace mim

#define MIM_EXPAND(...) MIM_EXPAND2(MIM_EXPAND2(MIM_EXPAND2(__VA_ARGS__)))
#define MIM_EXPAND2(...) MIM_EXPAND1(MIM_EXPAND1(MIM_EXPAND1(__VA_ARGS__)))
#define MIM_EXPAND1(...) __VA_ARGS__
#define MIM_PARENS ()
#define MIM_EACH(M, T, ...) __VA_OPT__(MIM_EXPAND(MIM_STEP(M, T, __VA_ARGS__)))
#define MIM_STEP(M, T, A, ...) M(T, A) __VA_OPT__(MIM_AGAIN MIM_PARENS(M, T, __VA_ARGS__))
#define MIM_AGAIN() MIM_STEP
#define MIM_COUNT_ONE(T, F) +Fields<decltype(T::F)>::count
#define MIM_FILL_ONE(T, F) Fields<decltype(T::F)>::fill(l, at + static_cast<u32>(offsetof(T, F)), n);
#define MIM_RECORD(T, ...)                                                      \
    template <>                                                                 \
    struct mim::Fields<T> {                                                     \
        static constexpr u32 count = 0 MIM_EACH(MIM_COUNT_ONE, T, __VA_ARGS__); \
        static constexpr void fill(Link* l, u32 at, u32& n) {                   \
            static_assert(std::is_trivially_copyable_v<T>);                     \
            static_cast<void>(l), static_cast<void>(at), static_cast<void>(n);  \
            MIM_EACH(MIM_FILL_ONE, T, __VA_ARGS__)                              \
        }                                                                       \
    };
