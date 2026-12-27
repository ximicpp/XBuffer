// The bytes of a message: its header, the head of a container, the words of free blocks.
// Nothing outside this file knows what a state bit means. All integers are little-endian.
#pragma once

#include <xbuffer/config.hpp>

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace xbuffer::image {

inline constexpr std::uint8_t FORMAT_VERSION = 1;
inline constexpr std::uint32_t BLOCK_ALIGN = 8;              // of every block, and of the message itself
inline constexpr std::uint32_t MAX_USED = 0x7fff'fff8;       // 2 GiB - 8: the largest message
inline constexpr std::uint32_t COPY_SLACK = 32;              // bytes behind the end that a copy may write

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

// Every byte that is not part of the content is 0. Set in the compact form and in buffers of marked types, clear in all
// other buffers, whatever they received.
inline constexpr std::uint8_t CLEAN = 1;

// The two low bits of the word of a container's head.
enum class State : std::uint32_t {
    empty = 0,          // all 12 bytes are 0
    exact = 1,          // a block with room for `size` elements
    inline_string = 2,  // 1 to 10 characters in the head: byte 0 is 2 | length << 2, then the characters, the rest is 0
    roomy = 3,          // a block with a Room in front of its first element
};
inline constexpr std::uint32_t INLINE_LENGTH = 10;

// What a container is in its record: 12 bytes, aligned to 4. The word is `high << 32 | low`, on big-endian hosts too: the
// distance in bytes from the head to the first element, a multiple of 4, with the State in its two low bits.
struct Head {
    std::uint32_t low = 0;
    std::uint32_t high = 0;
    std::uint32_t size = 0;   // elements, or characters without the final zero
};
static_assert(sizeof(Head) == 12 && alignof(Head) == 4 && std::is_standard_layout_v<Head>);

// In front of the first element of a roomy block.
struct Room {
    std::uint32_t capacity;   // elements; for a string bytes, a multiple of 8, with the final zero
    std::uint32_t zero;
};
static_assert(sizeof(Room) == 8);

// The first word of a free block of up to 512 bytes. Blocks of one size form a chain; its first block also leads to the
// chain of the next smaller size, and Header::free leads to the chain of the largest.
//   bits 0-27   offset / 8 of the next block of this size, or 0
//   bits 28-55  first block of a chain only: offset / 8 of the first block of the next chain, or 0
//   bits 56-63  first block of a chain only: size / 8 - 1
inline constexpr std::uint32_t MAX_CHAINED = 512;
inline constexpr std::uint32_t FREE_OFFSET_BITS = 28;

}  // namespace xbuffer::image
