// The body of a delta frame: which bytes of a block of 64 differ, and these bytes one behind the other. delta.hpp puts the
// blocks into frames.
//
//   1 byte     bit i: something in the word i of the block changed. 0: all 64 bytes follow, and no masks
//   1 to 8     for each of these words a mask of its bytes
//   the rest   the bytes, in the order in which they lie in the message
#pragma once

#include <xbuffer/config.hpp>
#include <xbuffer/format.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__x86_64__) || (defined(_M_X64) && !defined(_M_ARM64EC))
#include <tmmintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#define XBUFFER_DELTA_SSE 1
#elif (defined(__aarch64__) && defined(__ARM_NEON) && !defined(__AARCH64EB__)) || defined(_M_ARM64)
#include <arm_neon.h>
#define XBUFFER_DELTA_NEON 1
#endif

// For functions with instructions that not every x86-64 has: CAN_SHUFFLE says whether this one can run them. Everything that is
// called for each block exists twice, with FAST and without, and is part of one large function with this attribute or without.
#if defined(XBUFFER_DELTA_SSE) && (defined(__GNUC__) || defined(__clang__))
#define XBUFFER_FAST [[gnu::target("ssse3,popcnt")]]
#else
#define XBUFFER_FAST
#endif

namespace xbuffer::image {

inline constexpr std::uint32_t DELTA_BLOCK = 64;
inline constexpr std::uint32_t DELTA_WORDS = 8;

// Byte 0 is in the lowest bits on every host.
constexpr std::uint64_t first_byte_lowest(std::uint64_t word) noexcept {
    if constexpr (std::endian::native == std::endian::little) {
        return word;
    } else {
        return std::uint64_t{little(static_cast<std::uint32_t>(word))} << 32 | little(static_cast<std::uint32_t>(word >> 32));
    }
}
XBUFFER_INLINE std::uint64_t load_word(const std::byte* from) noexcept { return first_byte_lowest(load<std::uint64_t>(from)); }
XBUFFER_INLINE void store_word(std::byte* to, std::uint64_t word) noexcept { store(to, first_byte_lowest(word)); }

// Bytes of a frame that ends at `end` and has at least 8: up to 8 of them, with anything behind the last one.
XBUFFER_INLINE std::uint64_t load_before(const std::byte* from, const std::byte* end) noexcept {
    const std::ptrdiff_t missing = 8 - (end - from);
    return missing <= 0 ? load<std::uint64_t>(from) : load<std::uint64_t>(from - missing) >> (8 * missing & 63);
}

// Without an instruction for it std::popcount() is a call.
template <bool FAST>
XBUFFER_INLINE std::uint32_t count_bits(std::uint64_t bits) noexcept {
    if constexpr (FAST) {
        return static_cast<std::uint32_t>(std::popcount(bits));
    }
    bits -= bits >> 1 & 0x5555'5555'5555'5555;
    bits = (bits & 0x3333'3333'3333'3333) + (bits >> 2 & 0x3333'3333'3333'3333);
    bits = (bits + (bits >> 4)) & 0x0f0f'0f0f'0f0f'0f0f;
    return static_cast<std::uint32_t>(bits * 0x0101'0101'0101'0101 >> 56);
}
// The same for 8 bits.
inline constexpr std::array<std::uint8_t, 256> BITS_IN_BYTE = [] {
    std::array<std::uint8_t, 256> counts{};
    for (std::uint32_t byte = 1; byte != 256; ++byte) {
        counts[byte] = static_cast<std::uint8_t>(counts[byte / 2] + byte % 2);
    }
    return counts;
}();
// Bit i: byte i is not 0.
constexpr std::uint32_t bytes_in(std::uint64_t word) noexcept {
    constexpr std::uint64_t LOW = 0x7f7f'7f7f'7f7f'7f7f;
    const std::uint64_t high = (((word & LOW) + LOW) | word) & ~LOW;
    return static_cast<std::uint32_t>((high >> 7) * 0x0102'0408'1020'4080 >> 56);
}

// ---------------------------------------------------------------- comparing

// Bit i: byte i differs. The first `words` words of a block.
XBUFFER_INLINE std::uint64_t compare_words(const std::byte* a, const std::byte* b, std::uint32_t words) noexcept {
    std::uint64_t differ = 0;
    for (std::uint32_t i = 0; i != words; ++i) {
        differ |= std::uint64_t{bytes_in(load_word(a + 8 * i) ^ load_word(b + 8 * i))} << 8 * i;
    }
    return differ;
}
XBUFFER_INLINE std::uint64_t compare_blocks(const std::byte* a, const std::byte* b) noexcept {
#if defined(XBUFFER_DELTA_SSE)
    const auto equal = [a, b](std::ptrdiff_t at) {
        return _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + at)),
                              _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + at)));
    };
    const __m128i first = equal(0), second = equal(16), third = equal(32), fourth = equal(48);
    if (_mm_movemask_epi8(_mm_and_si128(_mm_and_si128(first, second), _mm_and_si128(third, fourth))) == 0xffff) [[likely]] {
        return 0;
    }
    const auto bits = [](__m128i bytes) { return std::uint64_t{static_cast<std::uint32_t>(_mm_movemask_epi8(bytes))}; };
    return ~(bits(first) | bits(second) << 16 | bits(third) << 32 | bits(fourth) << 48);
#elif defined(XBUFFER_DELTA_NEON)
    const auto equal = [a, b](std::ptrdiff_t at) {
        return vceqq_u8(vld1q_u8(reinterpret_cast<const std::uint8_t*>(a + at)), vld1q_u8(reinterpret_cast<const std::uint8_t*>(b + at)));
    };
    const uint8x16_t first = equal(0), second = equal(16), third = equal(32), fourth = equal(48);
    if (vminvq_u8(vandq_u8(vandq_u8(first, second), vandq_u8(third, fourth))) == 0xff) [[likely]] {
        return 0;
    }
    // Each equal byte keeps one bit, another one for each of eight neighbors, and three sums make one byte of them.
    alignas(16) static constexpr std::uint8_t BITS[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
    const uint8x16_t bits = vld1q_u8(BITS);
    const uint8x16_t low = vpaddq_u8(vandq_u8(first, bits), vandq_u8(second, bits));
    const uint8x16_t high = vpaddq_u8(vandq_u8(third, bits), vandq_u8(fourth, bits));
    const uint8x16_t sums = vpaddq_u8(low, high);
    return ~vgetq_lane_u64(vreinterpretq_u64_u8(vpaddq_u8(sums, sums)), 0);
#else
    return compare_words(a, b, DELTA_WORDS);
#endif
}

// ---------------------------------------------------------------- the size

// Of a block in a frame, without the distance to the one before. With masks a block can take more than the block itself.
XBUFFER_INLINE std::uint32_t packed_size(std::uint64_t differ) noexcept {
    const std::uint32_t bytes = BITS_IN_BYTE[bytes_in(differ)] + count_bits<false>(differ);
    return 1 + (bytes < DELTA_BLOCK ? bytes : DELTA_BLOCK);
}

// ---------------------------------------------------------------- moving the bytes of a word

#if defined(XBUFFER_DELTA_SSE) || defined(XBUFFER_DELTA_NEON)
inline constexpr bool HAS_SHUFFLE = true;   // there is code for it
// For each mask of 8 bytes the order in which one instruction moves all of them: `gather` takes the changed ones to the front,
// with zeros behind them; `scatter` puts them back, and takes the others from the upper half, which is the word as it was.
struct ByteOrders {
    std::array<std::uint64_t, 256> gather;
    std::array<std::uint64_t, 256> scatter;
};
inline constexpr ByteOrders BYTE_ORDERS = [] {
    ByteOrders orders{};
    for (std::uint32_t mask = 0; mask != 256; ++mask) {
        std::uint64_t gather = 0x8080'8080'8080'8080;
        std::uint64_t scatter = 0;
        std::uint32_t count = 0;
        for (std::uint32_t byte = 0; byte != 8; ++byte) {
            const bool changed = (mask >> byte & 1) != 0;
            scatter |= std::uint64_t{changed ? count : 8 + byte} << 8 * byte;
            if (changed) {
                gather ^= std::uint64_t{0x80 ^ byte} << 8 * count++;
            }
        }
        orders.gather[mask] = gather;
        orders.scatter[mask] = scatter;
    }
    return orders;
}();

#if defined(XBUFFER_DELTA_SSE)
inline bool find_fast_instructions() noexcept {
#if defined(__SSSE3__) && defined(__POPCNT__)
    return true;
#else
    unsigned c = 0;
#if defined(_MSC_VER) && !defined(__clang__)
    int registers[4];
    __cpuid(registers, 1);
    c = static_cast<unsigned>(registers[2]);
#else
    unsigned a, b, d;
    if (__get_cpuid(1, &a, &b, &c, &d) == 0) {
        return false;
    }
#endif
    return (c >> 9 & 1) != 0 && (c >> 23 & 1) != 0;
#endif
}
// Since 2008 on Intel's, since 2011 on AMD's processors. False before the program has set it, which costs only time.
inline const bool CAN_SHUFFLE = find_fast_instructions();

XBUFFER_FAST inline std::uint64_t order_bytes(std::uint64_t low, std::uint64_t high, std::uint64_t order) noexcept {
    const auto one = [](std::uint64_t word) { return _mm_cvtsi64_si128(static_cast<long long>(word)); };
    const __m128i bytes = _mm_unpacklo_epi64(one(low), one(high));
    return static_cast<std::uint64_t>(_mm_cvtsi128_si64(_mm_shuffle_epi8(bytes, one(order))));
}
#else
inline constexpr bool CAN_SHUFFLE = true;
inline std::uint64_t order_bytes(std::uint64_t low, std::uint64_t high, std::uint64_t order) noexcept {
    return vget_lane_u64(vreinterpret_u64_u8(vqtbl1_u8(vcombine_u8(vcreate_u8(low), vcreate_u8(high)), vcreate_u8(order))), 0);
}
#endif
// The bytes of a word that the mask names, one behind the other, and the inverse.
XBUFFER_INLINE std::uint64_t gather(std::uint64_t word, std::uint32_t mask) noexcept {
    return order_bytes(word, 0, BYTE_ORDERS.gather[mask]);
}
XBUFFER_INLINE std::uint64_t scatter(std::uint64_t bytes, std::uint64_t word, std::uint32_t mask) noexcept {
    return order_bytes(bytes, word, BYTE_ORDERS.scatter[mask]);
}
#else
inline constexpr bool HAS_SHUFFLE = false;
inline constexpr bool CAN_SHUFFLE = false;
std::uint64_t gather(std::uint64_t word, std::uint32_t mask) noexcept;
std::uint64_t scatter(std::uint64_t bytes, std::uint64_t word, std::uint32_t mask) noexcept;
#endif

// ---------------------------------------------------------------- a block

// Writes the differing bytes of a block, packed_size() of them, and returns the end. Nothing from `end` on is touched.
template <bool FAST>
XBUFFER_INLINE std::byte* put_block(std::byte* to, const std::byte* end, const std::byte* block, std::uint64_t differ) noexcept {
    std::uint32_t words = bytes_in(differ);
    if (count_bits<FAST>(words) + count_bits<FAST>(differ) >= DELTA_BLOCK) [[unlikely]] {
        *to = std::byte{0};
        std::memcpy(to + 1, block, DELTA_BLOCK);
        return to + 1 + DELTA_BLOCK;
    }
    *to++ = static_cast<std::byte>(words);
    if constexpr (FAST) {
        if (end - to >= static_cast<std::ptrdiff_t>(DELTA_BLOCK + 8)) [[likely]] {   // each step writes 8 bytes
            store(to, gather(differ, words));
            to += count_bits<FAST>(words);
            for (; words != 0; words &= words - 1) {
                const std::uint32_t word = static_cast<std::uint32_t>(std::countr_zero(words));
                const std::uint32_t mask = differ >> 8 * word & 0xff;
                store(to, gather(load<std::uint64_t>(block + 8 * word), mask));
                to += count_bits<FAST>(mask);
            }
            return to;
        }
    }
    for (; words != 0; words &= words - 1) {
        *to++ = static_cast<std::byte>(differ >> 8 * std::countr_zero(words));
    }
    for (; differ != 0; differ &= differ - 1) {
        *to++ = block[std::countr_zero(differ)];
    }
    return to;
}

// The inverse, for a block that was checked.
template <bool FAST>
XBUFFER_INLINE const std::byte* get_block(std::byte* block, const std::byte* from, const std::byte* end) noexcept {
    std::uint32_t words = std::to_integer<std::uint32_t>(*from++);
    if (words == 0) [[unlikely]] {
        std::memcpy(block, from, DELTA_BLOCK);
        return from + DELTA_BLOCK;
    }
    const std::byte* masks = from;
    from += BITS_IN_BYTE[words];
    for (; words != 0; words &= words - 1) {
        std::byte* const word = block + 8 * std::countr_zero(words);
        std::uint32_t mask = std::to_integer<std::uint32_t>(*masks++);
        if constexpr (FAST) {
            store(word, scatter(load_before(from, end), load<std::uint64_t>(word), mask));
            from += count_bits<FAST>(mask);
        } else {
            for (; mask != 0; mask &= mask - 1) {
                word[std::countr_zero(mask)] = *from++;
            }
        }
    }
    return from;
}

}  // namespace xbuffer::image
