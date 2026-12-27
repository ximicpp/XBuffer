// The bytes of a message: its header, the head of a container, the words of free blocks.
// Nothing outside this file knows what a state bit means. All integers are little-endian.
#pragma once

#include <xbuffer/config.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace xbuffer::image {

inline constexpr std::uint8_t FORMAT_VERSION = 1;
inline constexpr std::uint32_t BLOCK_ALIGN = 8;              // of every block, and of the message itself
inline constexpr std::uint32_t MAX_USED = 0x7fff'fff8;       // 2 GiB - 8: the largest message
inline constexpr std::uint32_t COPY_SLACK = 32;              // bytes behind the end that a copy may write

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
// From one block to another a program has to count in addresses: they can lie in different pieces of memory.
XBUFFER_INLINE std::uintptr_t address_of(const void* place) noexcept { return reinterpret_cast<std::uintptr_t>(place); }
XBUFFER_INLINE std::byte* place_at(std::uintptr_t address) noexcept { return reinterpret_cast<std::byte*>(address); }
XBUFFER_INLINE std::byte* bytes_at(void* object) noexcept { return static_cast<std::byte*>(object); }
XBUFFER_INLINE const std::byte* bytes_at(const void* object) noexcept { return static_cast<const std::byte*>(object); }

constexpr std::uint64_t round_up(std::uint64_t bytes) noexcept { return (bytes + 7) & ~std::uint64_t{7}; }

// The bits of the last `count` bytes, 0 to 8, of a word in memory.
XBUFFER_INLINE std::uint64_t last_bytes(std::uint64_t count) noexcept {
    const std::uint64_t half = 4 * count;   // a shift by 64 is not allowed, two by 32 are
    if constexpr (std::endian::native == std::endian::little) {
        return ~(~std::uint64_t{0} >> half >> half);
    } else {
        return ~(~std::uint64_t{0} << half << half);
    }
}
// The last `padding` bytes of a block that ends at `end`: something else than 0 if they are not 0.
XBUFFER_INLINE std::uint64_t tail_of(const std::byte* end, std::uint64_t padding) noexcept {
    return load<std::uint64_t>(end - 8) & last_bytes(padding);
}

XBUFFER_INLINE void fill_zero(std::byte* from, std::byte* to) noexcept {
    const std::size_t bytes = static_cast<std::size_t>(to - from);
    if (bytes > 64) {
        std::memset(from, 0, bytes);
    } else if (bytes >= 16) {
        // Two or four stores, which may overlap. The compilers would make a call of a loop.
        std::memset(from, 0, 16);
        std::memset(to - 16, 0, 16);
        if (bytes > 32) {
            std::memset(from + 16, 0, 16);
            std::memset(to - 32, 0, 16);
        }
    } else if (bytes >= 8) {
        store(from, std::uint64_t{0});
        store(to - 8, std::uint64_t{0});
    } else if (bytes >= 4) {
        store(from, std::uint32_t{0});
        store(to - 4, std::uint32_t{0});
    } else if (bytes != 0) {
        from[0] = std::byte{0};
        from[bytes / 2] = std::byte{0};
        to[-1] = std::byte{0};
    }
}

// ---------------------------------------------------------------- the header

// The first 32 bytes. The root object follows at offset 32, then the blocks, which have no header of their own.
struct Header {
    std::uint8_t mark[2];     // 'X' 'B'
    std::uint8_t version;     // FORMAT_VERSION
    std::uint8_t flags;       // bit 0 CLEAN; the others are 0
    std::uint32_t used;       // bytes of the whole message, a multiple of 8
    std::uint64_t type;       // fingerprint<T>()
    std::uint32_t dead;       // bytes in blocks that are not in use
    std::uint32_t free;       // offset / 8 of the first free block that can be used again, or 0
    std::uint64_t reserved;   // 0
};
static_assert(sizeof(Header) == 32 && offsetof(Header, type) == 8 && std::is_trivially_copyable_v<Header>);

// Fields of a message whose bytes start anywhere. Loading the whole Header for two of them costs as much as the checks.
XBUFFER_INLINE std::uint8_t flags_at(const std::byte* message) noexcept {
    return std::to_integer<std::uint8_t>(message[offsetof(Header, flags)]);
}
XBUFFER_INLINE std::uint32_t used_at(const std::byte* message) noexcept { return load<std::uint32_t>(message + offsetof(Header, used)); }
XBUFFER_INLINE std::uint64_t type_at(const std::byte* message) noexcept { return load<std::uint64_t>(message + offsetof(Header, type)); }

// Every byte that is not part of the content is 0; the padding of records counts as content. Set in the compact form and in
// buffers of marked types, clear in all other buffers, whatever they received.
inline constexpr std::uint8_t CLEAN = 1;

constexpr Header make_header(std::uint64_t type, std::uint32_t used, bool clean) noexcept {
    return {{'X', 'B'}, FORMAT_VERSION, clean ? CLEAN : std::uint8_t{0}, used, type, 0, 0, 0};
}
// The first four bytes of it as a number.
constexpr std::uint32_t start_of_header(std::uint8_t flags) noexcept {
    return std::bit_cast<std::uint32_t>(std::array<std::uint8_t, 4>{'X', 'B', FORMAT_VERSION, flags});
}
XBUFFER_INLINE bool has_mark(const std::byte* header) noexcept {
    constexpr std::uint32_t ALL_BUT_FLAGS = ~(start_of_header(0) ^ start_of_header(0xff));
    return (load<std::uint32_t>(header) & ALL_BUT_FLAGS) == start_of_header(0);
}
// The same, written in whole words. Copying a Header that was just put together from bytes costs as much as packing a few
// strings, because the processor has to wait for the bytes.
XBUFFER_INLINE void write_header(std::byte* to, std::uint64_t type, std::uint32_t used, bool clean) noexcept {
    store(to, clean ? start_of_header(CLEAN) : start_of_header(0));
    store(to + offsetof(Header, used), used);
    store(to + offsetof(Header, type), type);
    store(to + offsetof(Header, dead), std::uint64_t{0});   // and `free`
    store(to + offsetof(Header, reserved), std::uint64_t{0});
}

// ---------------------------------------------------------------- the head of a container

// The two low bits of the word of a container's head.
enum class State : std::uint32_t {
    empty = 0,          // all 12 bytes are 0
    exact = 1,          // a block with room for `size` elements
    inline_string = 2,  // 1 to 10 characters in the head: byte 0 is 2 | length << 2, then the characters, the rest is 0
    roomy = 3,          // a block with a Room in front of its first element
};
inline constexpr std::uint32_t INLINE_LENGTH = 10;

// The numbers that describe a block have a type that no element has. So a compiler knows that a loop which writes numbers into
// a list does not change the list's size, capacity or place, and keeps them in registers.
using Own = char32_t;
// The same for the word of a head. It is one number, not two halves: GCC reads halves as one number too, but then it no longer
// sees that a loop does not change them.
enum class Word : std::uint64_t {};

// In front of the first element of a roomy block.
//
// A map whose values have containers does not move its entries for each one that comes or goes, for that would change every
// head in them. Once a key has come between others, a new entry is put behind the last one, and the last one takes the place of
// one that goes. Then the block has the order of the keys in front of its Room: for each entry a copy of its key and its place,
// its signpost. A block without them has its entries in order, as every block of the compact form.
struct Room {
    Own capacity;   // elements; for a string bytes, a multiple of 8, with the final zero
    Own front;      // of a map with place for signposts, else 0: front_size(), and IN_USE once they tell the order
};
inline constexpr std::uint32_t IN_USE = 1;
static_assert(sizeof(Room) == 8 && offsetof(Room, front) == 4);

// The word is stored with its lowest byte first on every host: byte 0 is also the first byte of an inline string.
constexpr std::uint32_t little(std::uint32_t value) noexcept {
    if constexpr (std::endian::native == std::endian::little) {
        return value;
    } else {
        return value >> 24 | (value >> 8 & 0xff00) | (value << 8 & 0xff'0000) | value << 24;
    }
}
constexpr std::uint64_t little(std::uint64_t value) noexcept {
    if constexpr (std::endian::native == std::endian::little) {
        return value;
    } else {
        return std::uint64_t{little(static_cast<std::uint32_t>(value))} << 32 | little(static_cast<std::uint32_t>(value >> 32));
    }
}

// What a container is in its record: 12 bytes, aligned to 4. The word is the distance in bytes from the head to the first
// element, a multiple of 4, with the State in its two low bits.
#pragma pack(push, 4)
struct Head {
    Word place = Word{0};
    Own size = 0;   // elements, or characters without the final zero

    // The low half, for what needs no more. Read on its own: the element has often just been written in wider steps, and one
    // of them can end inside the word, which a processor waits for.
    XBUFFER_INLINE std::uint32_t low() const noexcept { return little(load<std::uint32_t>(bytes_at(this))); }
    XBUFFER_INLINE State state() const noexcept { return static_cast<State>(low() & 3); }
    XBUFFER_INLINE bool in_block() const noexcept { return (low() & 1) != 0; }
    // For all containers but strings, which are the only ones with inline content.
    XBUFFER_INLINE bool has_room() const noexcept { return (low() & 2) != 0; }
    XBUFFER_INLINE static bool has_room(std::uint64_t word) noexcept { return (word & 2) != 0; }

    XBUFFER_INLINE std::uint64_t word() const noexcept { return little(static_cast<std::uint64_t>(place)); }
    XBUFFER_INLINE void set_word(std::uint64_t word) noexcept { place = static_cast<Word>(little(word)); }

    // The same for a head in a message whose bytes start anywhere.
    XBUFFER_INLINE static std::uint64_t word_at(const std::byte* head) noexcept { return little(load<std::uint64_t>(head)); }
    XBUFFER_INLINE static void store_word(std::byte* head, std::uint64_t word) noexcept { store(head, little(word)); }
    XBUFFER_INLINE static std::uint32_t size_at(const std::byte* head) noexcept {
        return load<std::uint32_t>(head + 8);
    }
    constexpr static std::uint64_t word_of(std::uint64_t distance, State state) noexcept {
        return distance | static_cast<std::uint32_t>(state);
    }

    // The rest needs a block. The first element:
    XBUFFER_INLINE std::byte* data() noexcept { return at_distance(word() & ~std::uint64_t{3}); }
    // A head is aligned to 4. The mask at the end keeps Clang from adding up the two halves of the word one by one.
    XBUFFER_INLINE const std::byte* data() const noexcept { return place_at((address_of(this) + word()) & ~std::uintptr_t{3}); }
    // The same for a word that was read before and says State::roomy, which saves the mask.
    XBUFFER_INLINE std::byte* roomy_data(std::uint64_t word) noexcept { return at_distance(word - 3); }
    XBUFFER_INLINE void point(const std::byte* data, State state) noexcept {
        const std::int64_t distance = static_cast<std::intptr_t>(address_of(data) - address_of(this));
        set_word(word_of(static_cast<std::uint64_t>(distance), state));
    }
    // The head was copied to another place, `moved` bytes further on, and its block stays where it is.
    XBUFFER_INLINE static std::uint64_t moved(std::uint64_t word, std::ptrdiff_t moved) noexcept {
        if constexpr (sizeof(void*) == 8) {
            return word - (static_cast<std::uint64_t>(moved) & (0 - (word & 1)));
        } else {
            return (word & 1) != 0 ? from_sum(word - static_cast<std::uint64_t>(moved)) : word;
        }
    }
    // A word from a sum of distances. While a message is in pieces, its blocks can be more than 2 GiB apart on a 32-bit host:
    // such a sum is right in its low half only.
    XBUFFER_INLINE static std::uint64_t from_sum(std::uint64_t sum) noexcept {
        return static_cast<std::uint64_t>(std::int64_t{static_cast<std::intptr_t>(sum)});
    }

    // A short string: byte 0 has the length, the characters follow.
    XBUFFER_INLINE std::uint32_t inline_length() const noexcept { return low() >> 2 & 0x3f; }
    XBUFFER_INLINE const char* inline_text() const noexcept { return reinterpret_cast<const char*>(this) + 1; }

private:
    XBUFFER_INLINE std::byte* at_distance(std::uint64_t distance) const noexcept {
        return place_at(address_of(this) + static_cast<std::uintptr_t>(distance));
    }
};
#pragma pack(pop)
static_assert(sizeof(Head) == 12 && alignof(Head) == 4 && std::is_standard_layout_v<Head>);
static_assert(std::is_trivially_copyable_v<Head>);

XBUFFER_INLINE std::uint32_t room_at(const std::byte* data) noexcept { return object_at<Room>(data - sizeof(Room))->capacity; }
XBUFFER_INLINE void set_room(std::byte* data, std::uint32_t capacity, std::uint32_t front = 0) noexcept {
    Room& room = *object_at<Room>(data - sizeof(Room));   // not as a whole: Clang would think that heads can change
    room.capacity = capacity;
    room.front = front;
}
// The bytes in front of the Room that belong to the block, and whether signposts are in them that tell the order. A message
// that arrives can start at any address.
XBUFFER_INLINE std::uint32_t front_at(const std::byte* data) noexcept { return load<std::uint32_t>(data - 4) & ~IN_USE; }
XBUFFER_INLINE bool has_signs_at(const std::byte* data) noexcept { return (load<std::uint32_t>(data - 4) & IN_USE) != 0; }
// Elements that the block has room for; for a string with room bytes, with the final zero.
XBUFFER_INLINE std::uint32_t capacity_of(const Head& head, const std::byte* data) noexcept {
    return head.state() == State::roomy ? room_at(data) : head.size;
}

// The bytes of a container outside its record.
struct Extent {
    std::byte* start;
    std::uint32_t bytes;   // a multiple of 8
};
// `stride` is the size of an element, `text` 1 for a string and 0 for all others.
XBUFFER_INLINE Extent extent_of(Head& head, std::uint32_t stride, std::uint32_t text) noexcept {
    std::byte* const data = head.data();
    if (head.state() == State::roomy) {
        const std::uint32_t front = static_cast<std::uint32_t>(sizeof(Room)) + front_at(data);
        return {data - front, static_cast<std::uint32_t>(round_up(std::uint64_t{room_at(data)} * stride)) + front};
    }
    return {data, static_cast<std::uint32_t>(round_up(std::uint64_t{head.size} * stride + text))};
}

// ---------------------------------------------------------------- the order of a map

// A signpost for each entry of a map, in the order of the keys: a copy of the key, and the distance of the entry from the first
// one in bytes. The copy of a string is its first 8 characters, with zeros behind a shorter one; other keys are copied as they
// are, with zeros up to a multiple of 4 bytes. The first signpost lies next to the Room and the others in front of it, so that a
// search finds them without the capacity. The block has place for as many as entries, and starts with 4 more bytes, always 0,
// if that is not a multiple of 8.
//
// The size of one, `signpost`, is in the table of the entries; 0 says that this map moves its entries.
constexpr std::uint32_t signpost_size(std::uint32_t key_bytes) noexcept { return (key_bytes + 3) / 4 * 4 + 4; }
constexpr std::uint64_t front_size(std::uint64_t capacity, std::uint32_t signpost) noexcept {
    return round_up(capacity * signpost);
}
XBUFFER_INLINE std::byte* signpost_at(std::byte* data, std::size_t index, std::uint32_t signpost) noexcept {
    return data - sizeof(Room) - (index + 1) * signpost;
}
XBUFFER_INLINE const std::byte* signpost_at(const std::byte* data, std::size_t index, std::uint32_t signpost) noexcept {
    return data - sizeof(Room) - (index + 1) * signpost;
}
// The place of its entry.
XBUFFER_INLINE std::uint32_t entry_of(const std::byte* sign, std::uint32_t signpost) noexcept {
    return load<std::uint32_t>(sign + signpost - 4);
}
XBUFFER_INLINE void set_entry(std::byte* sign, std::uint32_t signpost, std::uint32_t place) noexcept {
    store(sign + signpost - 4, place);
}

// ---------------------------------------------------------------- free blocks

// The first word of a free block of up to 512 bytes. Blocks of one size form a chain; its first block also leads to the
// chain of the next larger size, and Header::free leads to the chain of the smallest.
//   bits 0-27   offset / 8 of the next block of this size, or 0
//   bits 28-55  first block of a chain only: offset / 8 of the first block of the next chain, or 0
//   bits 56-63  first block of a chain only: size / 8 - 1
inline constexpr std::uint32_t MAX_CHAINED = 512;
inline constexpr std::uint32_t FREE_OFFSET_BITS = 28;
inline constexpr std::uint32_t CHAINS = MAX_CHAINED / 8;

constexpr std::uint64_t chain_link(std::uint64_t next, std::uint64_t next_chain, std::uint32_t chain) noexcept {
    return next | next_chain << FREE_OFFSET_BITS | std::uint64_t{chain} << (2 * FREE_OFFSET_BITS);
}
constexpr std::uint64_t next_in_chain(std::uint64_t link) noexcept { return link & ((1u << FREE_OFFSET_BITS) - 1); }
constexpr std::uint64_t next_chain(std::uint64_t link) noexcept {
    return link >> FREE_OFFSET_BITS & ((1u << FREE_OFFSET_BITS) - 1);
}
constexpr std::uint32_t chain_of(std::uint64_t link) noexcept {
    return static_cast<std::uint32_t>(link >> (2 * FREE_OFFSET_BITS));
}

}  // namespace xbuffer::image
