// The bytes of a message: its header, the handle of a container, what stands in front of a block with room, the parts of a map.
// Nothing outside this file knows what the low bits of a handle mean. docs/FORMAT.md is the same in words. All integers have
// their lowest byte first.
#pragma once

#include <xbuffer/config.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace xbuffer::image {

inline constexpr std::uint8_t FORMAT_VERSION = 1;
inline constexpr std::uint32_t BLOCK_ALIGN = 8;          // of every block, and of the message itself
inline constexpr std::uint32_t MAX_USED = 0x7fff'fff8;   // 2 GiB - 8: the largest message
inline constexpr std::uint32_t COPY_SLACK = 32;          // bytes behind the end that a copy may write

// ---------------------------------------------------------------- bytes and objects

template <class T>
XBUFFER_INLINE T load(const std::byte* from) noexcept {
    T value;
    std::memcpy(&value, from, sizeof(T));
    return value;
}
template <class T>
XBUFFER_INLINE void store(std::byte* to, T value) noexcept {
    std::memcpy(to, &value, sizeof(T));
}

// The only place where bytes of a message become objects. All of them are implicit-lifetime types.
template <class T>
XBUFFER_INLINE T* object_at(std::byte* at) noexcept {
    return reinterpret_cast<T*>(at);
}
template <class T>
XBUFFER_INLINE const T* object_at(const std::byte* at) noexcept {
    return reinterpret_cast<const T*>(at);
}
XBUFFER_INLINE std::uintptr_t address_of(const void* place) noexcept { return reinterpret_cast<std::uintptr_t>(place); }
XBUFFER_INLINE std::byte* bytes_at(void* object) noexcept { return static_cast<std::byte*>(object); }
XBUFFER_INLINE const std::byte* bytes_at(const void* object) noexcept { return static_cast<const std::byte*>(object); }

constexpr std::uint64_t round_up(std::uint64_t bytes) noexcept { return (bytes + 7) & ~std::uint64_t{7}; }

// ---------------------------------------------------------------- the header

// The first 32 bytes. The root object follows at offset 32, then the blocks, which have no header of their own.
struct Header {
    std::uint8_t mark[2];     // 'X' 'O'
    std::uint8_t version;     // FORMAT_VERSION
    std::uint8_t flags;       // bit 0 CLEAN; the others are 0
    std::uint32_t used;       // bytes of the whole message, a multiple of 8
    std::uint64_t type;       // fingerprint<T>()
    std::uint32_t dead;       // bytes in blocks that are known to be no longer in use
    std::uint32_t free;       // 0
    std::uint64_t reserved;   // 0
};
static_assert(sizeof(Header) == 32 && alignof(Header) == 8 && std::is_trivially_copyable_v<Header>);
static_assert(offsetof(Header, flags) == 3 && offsetof(Header, used) == 4 && offsetof(Header, type) == 8);
static_assert(offsetof(Header, dead) == 16 && offsetof(Header, free) == 20 && offsetof(Header, reserved) == 24);

// Every byte that is not part of the content is 0; the padding of records counts as content. Set in the compact form and in
// buffers of marked types, clear in all other buffers, whatever they received.
inline constexpr std::uint8_t CLEAN = 1;

constexpr Header make_header(std::uint64_t type, std::uint32_t used, bool clean) noexcept {
    return {{'X', 'O'}, FORMAT_VERSION, clean ? CLEAN : std::uint8_t{0}, used, type, 0, 0, 0};
}
// The same to a place in memory, word by word: GCC puts a Header together on the stack and waits for it.
XBUFFER_INLINE void write_header(std::byte* to, std::uint64_t type, std::uint32_t used, bool clean) noexcept {
    constexpr std::uint32_t MARK = 'X' | 'O' << 8 | FORMAT_VERSION << 16;
    store(to, std::uint64_t{used} << 32 | (clean ? CLEAN << 24 | MARK : MARK));
    store(to + 8, type);
    store(to + 16, std::uint64_t{0});
    store(to + 24, std::uint64_t{0});
}

// ---------------------------------------------------------------- the handle of a container

// The numbers that describe a block have a type that no field of a record has. So a compiler knows that a loop which writes
// into a list does not change the list's size, capacity or place, and keeps them in registers. The buffer has more such types.
class Own {
public:
    Own() = default;
    XBUFFER_INLINE constexpr Own(std::uint32_t value) noexcept : mValue(static_cast<Value>(value)) {}
    XBUFFER_INLINE constexpr operator std::uint32_t() const noexcept { return static_cast<std::uint32_t>(mValue); }
    XBUFFER_INLINE constexpr void operator+=(std::uint32_t value) noexcept { *this = *this + value; }
    XBUFFER_INLINE constexpr void operator-=(std::uint32_t value) noexcept { *this = *this - value; }
    XBUFFER_INLINE constexpr void operator|=(std::uint32_t value) noexcept { *this = *this | value; }
    XBUFFER_INLINE constexpr void operator&=(std::uint32_t value) noexcept { *this = *this & value; }

private:
    enum class Value : std::uint32_t {};   // not char32_t: for GCC that is the same as an int
    Value mValue;
};

// What a container is in its record: 8 bytes, aligned to 4. Blocks start at multiples of 8, so the three low bits of `at` say
// what else there is to know:
//
//     at == 0      empty, and size is 0
//     at % 8 == 0  a block with a Room in front of its content, which starts at `at`
//     at % 8 == 1  an exact block: one without space for more. Its content starts at `at - 1`
//     bit 1        a text of 1 to 7 bytes in the handle itself: byte 0 is 2 + 4 * length, then the text, then zeros
//
// "With room" is 0 for the sake of the push, the most frequent change. at >> 3 is a place in units of 8 bytes, and turned
// around, std::rotr(at, 3), an exact block becomes a number beyond every message: so the comparison with the size of the
// memory that is needed anyway also finds out that there is no room.
struct Handle {
    Own at = 0;
    Own size = 0;   // elements, or bytes of a text in a block

    XBUFFER_INLINE constexpr bool in_block() const noexcept { return at > 7 && (at & 2) == 0; }
    XBUFFER_INLINE constexpr bool in_place() const noexcept { return (at & 2) != 0; }                // a text in the handle
    XBUFFER_INLINE constexpr bool has_room() const noexcept { return (at & 3) == 0 && at != 0; }
    XBUFFER_INLINE constexpr std::uint32_t content() const noexcept { return at & ~std::uint32_t{7}; }   // the offset, if in_block()
    XBUFFER_INLINE constexpr std::uint32_t length_in_place() const noexcept { return (at & 0xff) >> 2; }
};
static_assert(sizeof(Handle) == 8 && alignof(Handle) == 4 && offsetof(Handle, size) == 4);
static_assert(std::is_standard_layout_v<Handle> && std::is_trivially_copyable_v<Handle>);

inline constexpr std::uint32_t EXACT = 1;             // added to the offset of an exact block
inline constexpr std::uint32_t LENGTH_IN_PLACE = 7;   // the longest text that needs no block

// In front of the content of a block with room. The memory of every message has one with a capacity of 0 in front of the header:
// then an empty list, whose content seems to be at 0, needs no check of its own.
struct Room {
    Own capacity;   // elements; for a text bytes
    Own free;       // of a map whose values stay, see below; else 0
};
static_assert(sizeof(Room) == 8 && alignof(Room) == 4 && offsetof(Room, free) == 4);

// ---------------------------------------------------------------- the block of a map

// The keys in ascending order, and behind them the values in an array of their own. Small values without containers move
// together with their keys. All others stay where they are when other keys come and go, because references to them are to stay
// valid, and moving them costs more than the rest. For this a block with room has a third array between the two: the place of
// the value of each key, as the distance in bytes from the first value. Every array starts at a multiple of 8.
//
// Room::free says whether the places are in use:
//
//     0                  they are not: the value of key i is value i. So it is until a key comes out of order, or one goes that
//                        was not the last
//     1                  they are, and there is no hole among the values
//     slot * 2 + 3       they are, and value `slot` is a hole. Its first 4 bytes have what `free` was before it became one
//
// The values and holes are always the first ones of the array, as many as there are together.
inline constexpr std::uint32_t PLACES_IN_USE = 1;
constexpr std::uint32_t hole_at(std::uint32_t slot) noexcept { return slot * 2 + 3; }
constexpr std::uint32_t slot_of_hole(std::uint32_t free) noexcept { return (free - 3) / 2; }   // if free > 1

inline constexpr std::uint32_t MAX_MOVED_VALUE = 32;   // bytes of a value that moves with its key

struct MapShape {
    std::uint32_t key;     // bytes of a key
    std::uint32_t value;   // bytes of a value
    bool stays;            // the values stay where they are

    // Where the places and the values begin behind the first key, and where the block ends. `capacity` is the size if the block
    // is exact.
    constexpr std::uint64_t places(std::uint64_t capacity) const noexcept { return round_up(capacity * key); }
    constexpr std::uint64_t values(std::uint64_t capacity, bool room) const noexcept {
        return places(capacity) + (room && stays ? round_up(capacity * 4) : 0);
    }
    constexpr std::uint64_t bytes(std::uint64_t capacity, bool room) const noexcept {
        return values(capacity, room) + round_up(capacity * value);
    }
};
static_assert(MapShape{4, 4, false}.bytes(3, true) == 32);
static_assert(MapShape{2, 40, true}.places(5) == 16 && MapShape{2, 40, true}.values(5, true) == 40);
static_assert(MapShape{2, 40, true}.values(5, false) == 16 && MapShape{2, 40, true}.bytes(5, false) == 216);

}  // namespace xbuffer::image
