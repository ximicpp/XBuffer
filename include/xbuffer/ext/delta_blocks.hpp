// The body of a delta frame: which bytes of a block of 64 differ, and these bytes one behind the other. delta.hpp puts the
// blocks into frames.
//
//   1 byte     bit i: something in the word i of the block changed. 0: all 64 bytes follow, and no masks
//   1 to 8     for each of these words a mask of its bytes. A few masks also name bytes to invert: see SIGN_CHANGES
//   the rest   the bytes, in the order in which they lie in the message
#pragma once

#include <xbuffer/config.hpp>
#include <xbuffer/format.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>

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

// For functions with instructions that not every x86-64 has: can_shuffle() says whether this one can run them. Everything that is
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

inline constexpr std::uint64_t EACH_BYTE = 0x0101'0101'0101'0101;

// Without an instruction for it std::popcount() is a call.
template <bool FAST>
XBUFFER_INLINE std::uint32_t count_bits(std::uint64_t bits) noexcept {
    if constexpr (FAST) {
        return static_cast<std::uint32_t>(std::popcount(bits));
    }
    bits -= bits >> 1 & 0x5555'5555'5555'5555;
    bits = (bits & 0x3333'3333'3333'3333) + (bits >> 2 & 0x3333'3333'3333'3333);
    bits = (bits + (bits >> 4)) & 0x0f0f'0f0f'0f0f'0f0f;
    return static_cast<std::uint32_t>(bits * EACH_BYTE >> 56);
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

// ---------------------------------------------------------------- distances that change their sign

// A head holds the distance to its block in 64 bits. If the blocks of a list lie on both sides of it, moving its elements
// changes the sign of many distances, and that inverts most of their bytes. Five masks that hardly ever occur stand for this:
// as many bytes follow as they have bits, and other bytes are to be inverted. If one of them occurs as itself, bit 6 is set
// too, so that a byte follows that did not change.
struct SignChange {
    std::uint8_t mask, sent, inverted;
};
inline constexpr std::array<SignChange, 5> SIGN_CHANGES{{
    {0b1000'0001, 0b0000'0011, 0b1111'1100},   // the word is a distance
    {0b1000'0011, 0b0000'0111, 0b1111'1000},   // a longer one
    {0b1001'0000, 0b0011'0000, 0b1100'0000},   // its second half is the first half of a distance
    {0b1001'0001, 0b0011'0001, 0b1100'0000},   // and in front of it a small number changed
    {0b1000'0010, 0b0011'0000, 0b0000'1111},   // its first half is the second half of a distance, a size can be behind it
}};
static_assert(std::ranges::all_of(SIGN_CHANGES, [](const SignChange& change) {
    return change.mask >> 5 == 0b100 && std::popcount(change.mask) == std::popcount(change.sent) &&
           (change.sent & change.inverted) == 0 && (change.inverted & 0x88) != 0;
}));
// What each mask stands for.
struct Masks {
    std::array<std::uint8_t, 256> sent;
    std::array<std::uint8_t, 256> inverted;
};
inline constexpr Masks MASKS = [] {
    Masks masks{};
    for (std::uint32_t mask = 0; mask != 256; ++mask) {
        masks.sent[mask] = static_cast<std::uint8_t>(mask);
    }
    for (const SignChange& change : SIGN_CHANGES) {
        masks.sent[change.mask] = change.sent;
        masks.inverted[change.mask] = change.inverted;
    }
    return masks;
}();

// Can one of the eight words be such a distance, or need a mask that is one of the five? In both cases the last byte of the word
// or of its first half differs, which most changes leave as it is.
constexpr bool may_be_sign_change(std::uint64_t differ) noexcept { return (differ & 0x88 * EACH_BYTE) != 0; }
// The masks of eight words of which these bytes differ, some of them in all bits. All eight at once and without a branch for
// each: nothing says ahead of time which of them change the sign.
constexpr std::uint64_t masks_of(std::uint64_t differ, std::uint64_t inverted) noexcept {
    constexpr std::uint64_t LOW = 0x7f * EACH_BYTE;
    // The five begin with the bits 100.
    const std::uint64_t others = (differ & 0xe0 * EACH_BYTE) ^ 0x80 * EACH_BYTE;
    std::uint64_t masks = differ;
    if (((others - EACH_BYTE) & ~others & 0x80 * EACH_BYTE) != 0) {
        for (std::uint32_t shift = 0; shift != 64; shift += 8) {
            const std::uint32_t mask = differ >> shift & 0xff;
            masks |= std::uint64_t{MASKS.sent[mask] != mask ? 0x40u : 0u} << shift;
        }
    }
    if (inverted != 0) {
        const auto look_for = [&]<std::size_t I>(std::integral_constant<std::size_t, I>) {
            constexpr SignChange CHANGE = SIGN_CHANGES[I];
            constexpr std::uint64_t INVERTED = CHANGE.inverted * EACH_BYTE;
            constexpr std::uint64_t OTHERS = (CHANGE.inverted | CHANGE.sent) * EACH_BYTE;
            // 0 in the bytes of the words that match, then 0xff there and 0 elsewhere.
            const std::uint64_t against = ((inverted & INVERTED) ^ INVERTED) | (differ & ~OTHERS);
            const std::uint64_t matches = (~(((against & LOW) + LOW) | against) >> 7 & EACH_BYTE) * 0xff;
            masks ^= (masks ^ CHANGE.mask * EACH_BYTE) & matches;
        };
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (look_for(std::integral_constant<std::size_t, sizeof...(I) - 1 - I>{}), ...);   // the first one wins
        }(std::make_index_sequence<SIGN_CHANGES.size()>{});
    }
    return masks;
}

// ---------------------------------------------------------------- comparing

// The masks of the first `words` words of a block.
XBUFFER_INLINE std::uint64_t compare_words(const std::byte* now, const std::byte* before, std::uint32_t words) noexcept {
    std::uint64_t differ = 0, inverted = 0;
    for (std::uint32_t i = 0; i != words; ++i) {
        const std::uint64_t different = load_word(now + 8 * i) ^ load_word(before + 8 * i);
        differ |= std::uint64_t{bytes_in(different)} << 8 * i;
        inverted |= std::uint64_t{bytes_in(~different) ^ 0xff} << 8 * i;
    }
    return masks_of(differ, inverted);
}
#if defined(XBUFFER_DELTA_SSE)
using Bytes16 = __m128i;
XBUFFER_INLINE Bytes16 load_bytes(const std::byte* from) noexcept { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(from)); }
XBUFFER_INLINE Bytes16 load_aligned(const std::byte* from) noexcept { return _mm_load_si128(reinterpret_cast<const __m128i*>(from)); }
XBUFFER_INLINE Bytes16 equal_bytes(Bytes16 a, Bytes16 b) noexcept { return _mm_cmpeq_epi8(a, b); }
XBUFFER_INLINE Bytes16 inverted_bytes(Bytes16 a) noexcept { return _mm_xor_si128(a, _mm_set1_epi8(-1)); }
XBUFFER_INLINE bool all_set(Bytes16 a, Bytes16 b, Bytes16 c, Bytes16 d) noexcept {
    return _mm_movemask_epi8(_mm_and_si128(_mm_and_si128(a, b), _mm_and_si128(c, d))) == 0xffff;
}
// A bit for each byte, of bytes that are 0 or 0xff.
XBUFFER_INLINE std::uint64_t bits_of(Bytes16 a, Bytes16 b, Bytes16 c, Bytes16 d) noexcept {
    const auto bits = [](Bytes16 bytes) { return std::uint64_t{static_cast<std::uint32_t>(_mm_movemask_epi8(bytes))}; };
    return bits(a) | bits(b) << 16 | bits(c) << 32 | bits(d) << 48;
}
#elif defined(XBUFFER_DELTA_NEON)
using Bytes16 = uint8x16_t;
XBUFFER_INLINE Bytes16 load_bytes(const std::byte* from) noexcept { return vld1q_u8(reinterpret_cast<const std::uint8_t*>(from)); }
XBUFFER_INLINE Bytes16 load_aligned(const std::byte* from) noexcept { return load_bytes(from); }
XBUFFER_INLINE Bytes16 equal_bytes(Bytes16 a, Bytes16 b) noexcept { return vceqq_u8(a, b); }
XBUFFER_INLINE Bytes16 inverted_bytes(Bytes16 a) noexcept { return vmvnq_u8(a); }
XBUFFER_INLINE bool all_set(Bytes16 a, Bytes16 b, Bytes16 c, Bytes16 d) noexcept {
    return vminvq_u8(vandq_u8(vandq_u8(a, b), vandq_u8(c, d))) == 0xff;
}
// A bit for each byte, of bytes that are 0 or 0xff: each keeps one bit, another one for each of eight neighbors, and three sums
// make one byte of them.
XBUFFER_INLINE std::uint64_t bits_of(Bytes16 a, Bytes16 b, Bytes16 c, Bytes16 d) noexcept {
    alignas(16) static constexpr std::uint8_t BITS[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
    const Bytes16 bits = vld1q_u8(BITS);
    const Bytes16 sums = vpaddq_u8(vpaddq_u8(vandq_u8(a, bits), vandq_u8(b, bits)), vpaddq_u8(vandq_u8(c, bits), vandq_u8(d, bits)));
    return vgetq_lane_u64(vreinterpretq_u64_u8(vpaddq_u8(sums, sums)), 0);
}
#endif
#if defined(XBUFFER_DELTA_SSE) || defined(XBUFFER_DELTA_NEON)
// The masks of a block of which these bytes differ. In a function of its own, so that the loop over the blocks stays small.
XBUFFER_NOINLINE std::uint64_t masks_with_signs(const std::byte* now, const std::byte* before, std::uint64_t differ) noexcept {
    const auto inverted = [now, before](std::ptrdiff_t at) {
        return equal_bytes(load_bytes(now + at), inverted_bytes(load_bytes(before + at)));
    };
    return masks_of(differ, bits_of(inverted(0), inverted(16), inverted(32), inverted(48)));
}
#endif
// The masks of a block, 0 if nothing differs. `before` is a multiple of 16.
XBUFFER_INLINE std::uint64_t compare_blocks(const std::byte* now, const std::byte* before) noexcept {
#if defined(XBUFFER_DELTA_SSE) || defined(XBUFFER_DELTA_NEON)
    const auto equal = [now, before](std::ptrdiff_t at) { return equal_bytes(load_bytes(now + at), load_aligned(before + at)); };
    const Bytes16 first = equal(0), second = equal(16), third = equal(32), fourth = equal(48);
    if (all_set(first, second, third, fourth)) [[likely]] {
        return 0;
    }
    const std::uint64_t differ = ~bits_of(first, second, third, fourth);
    return may_be_sign_change(differ) ? masks_with_signs(now, before, differ) : differ;
#else
    return compare_words(now, before, DELTA_WORDS);
#endif
}

// ---------------------------------------------------------------- the size

// Of a block in a frame, without the distance to the one before. With masks a block can take more than the block itself.
XBUFFER_INLINE std::uint32_t packed_size(std::uint64_t masks) noexcept {
    const std::uint32_t bytes = BITS_IN_BYTE[bytes_in(masks)] + count_bits<false>(masks);
    return 1 + (bytes < DELTA_BLOCK ? bytes : DELTA_BLOCK);
}

// ---------------------------------------------------------------- moving the bytes of a word

#if defined(XBUFFER_DELTA_SSE) || defined(XBUFFER_DELTA_NEON)
inline constexpr bool HAS_SHUFFLE = true;   // there is code for it
// The orders in which one instruction moves all bytes of a word. GATHER takes the bytes of a set to the front, with zeros behind
// them. SCATTER is for each mask the inverse: it takes the bytes that did not follow from the upper half, the word as it was.
struct Scatter {
    std::uint64_t order;
    std::uint64_t inverted;   // the bytes to invert behind that, 0xff each
};
inline constexpr std::array<std::uint64_t, 256> GATHER = [] {
    std::array<std::uint64_t, 256> orders{};
    for (std::uint32_t bytes = 0; bytes != 256; ++bytes) {
        std::uint64_t order = 0x8080'8080'8080'8080;
        std::uint32_t count = 0;
        for (std::uint32_t byte = 0; byte != 8; ++byte) {
            if ((bytes >> byte & 1) != 0) {
                order ^= std::uint64_t{0x80 ^ byte} << 8 * count++;
            }
        }
        orders[bytes] = order;
    }
    return orders;
}();
inline constexpr std::array<Scatter, 256> SCATTER = [] {
    std::array<Scatter, 256> scatter{};
    for (std::uint32_t mask = 0; mask != 256; ++mask) {
        std::uint32_t count = 0;
        for (std::uint32_t byte = 0; byte != 8; ++byte) {
            const bool sent = (MASKS.sent[mask] >> byte & 1) != 0;
            scatter[mask].order |= std::uint64_t{sent ? count++ : 8 + byte} << 8 * byte;
            scatter[mask].inverted |= std::uint64_t{(MASKS.inverted[mask] >> byte & 1) * 0xffu} << 8 * byte;
        }
    }
    return scatter;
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
// Since 2008 on Intel's, since 2011 on AMD's processors. It is asked once, by the first delta: a variable of the program would
// be set at its start, also in a program that has no deltas.
inline bool can_shuffle() noexcept {
    static const bool found = find_fast_instructions();
    return found;
}

// These bytes of a word, one behind the other, and a word as it was with the bytes that follow its mask.
XBUFFER_FAST inline std::uint64_t gather(std::uint64_t word, std::uint32_t bytes) noexcept {
    const auto one = [](std::uint64_t from) { return _mm_cvtsi64_si128(static_cast<long long>(from)); };
    return static_cast<std::uint64_t>(_mm_cvtsi128_si64(_mm_shuffle_epi8(one(word), one(GATHER[bytes]))));
}
XBUFFER_FAST inline std::uint64_t scatter(std::uint64_t bytes, std::uint64_t word, std::uint32_t mask) noexcept {
    const auto one = [](std::uint64_t from) { return _mm_cvtsi64_si128(static_cast<long long>(from)); };
    const __m128i both = _mm_unpacklo_epi64(one(bytes), one(word));
    return static_cast<std::uint64_t>(_mm_cvtsi128_si64(_mm_shuffle_epi8(both, one(SCATTER[mask].order)))) ^ SCATTER[mask].inverted;
}
#else
constexpr bool can_shuffle() noexcept { return true; }
inline std::uint64_t gather(std::uint64_t word, std::uint32_t bytes) noexcept {
    return vget_lane_u64(vreinterpret_u64_u8(vtbl1_u8(vcreate_u8(word), vcreate_u8(GATHER[bytes]))), 0);
}
inline std::uint64_t scatter(std::uint64_t bytes, std::uint64_t word, std::uint32_t mask) noexcept {
    const uint8x16_t both = vcombine_u8(vcreate_u8(bytes), vcreate_u8(word));
    return vget_lane_u64(vreinterpret_u64_u8(vqtbl1_u8(both, vcreate_u8(SCATTER[mask].order))), 0) ^ SCATTER[mask].inverted;
}
#endif
#else
inline constexpr bool HAS_SHUFFLE = false;
constexpr bool can_shuffle() noexcept { return false; }
std::uint64_t gather(std::uint64_t word, std::uint32_t bytes) noexcept;
std::uint64_t scatter(std::uint64_t bytes, std::uint64_t word, std::uint32_t mask) noexcept;
#endif

// ---------------------------------------------------------------- a block

// Writes a block with these masks, packed_size() bytes, and returns the end. Nothing from `end` on is touched.
template <bool FAST>
XBUFFER_INLINE std::byte* put_block(std::byte* to, const std::byte* end, const std::byte* block, std::uint64_t masks) noexcept {
    const std::uint32_t words = bytes_in(masks);
    if (count_bits<FAST>(words) + count_bits<FAST>(masks) >= DELTA_BLOCK) [[unlikely]] {
        *to = std::byte{0};
        std::memcpy(to + 1, block, DELTA_BLOCK);
        return to + 1 + DELTA_BLOCK;
    }
    *to++ = static_cast<std::byte>(words);
    if constexpr (FAST) {
        if (end - to >= static_cast<std::ptrdiff_t>(DELTA_BLOCK + 8)) [[likely]] {   // each step writes 8 bytes
            store(to, gather(masks, words));
            to += count_bits<FAST>(words);
            for (std::uint32_t left = words; left != 0; left &= left - 1) {
                const std::uint32_t word = static_cast<std::uint32_t>(std::countr_zero(left));
                const std::uint32_t mask = masks >> 8 * word & 0xff;
                store(to, gather(load<std::uint64_t>(block + 8 * word), MASKS.sent[mask]));
                to += count_bits<FAST>(mask);
            }
            return to;
        }
    }
    for (std::uint32_t left = words; left != 0; left &= left - 1) {
        *to++ = static_cast<std::byte>(masks >> 8 * std::countr_zero(left));
    }
    for (std::uint32_t left = words; left != 0; left &= left - 1) {
        const std::uint32_t word = static_cast<std::uint32_t>(std::countr_zero(left));
        for (std::uint32_t bytes = MASKS.sent[masks >> 8 * word & 0xff]; bytes != 0; bytes &= bytes - 1) {
            *to++ = block[8 * word + static_cast<std::uint32_t>(std::countr_zero(bytes))];
        }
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
        const std::uint32_t mask = std::to_integer<std::uint32_t>(*masks++);
        if constexpr (FAST) {
            store(word, scatter(load_before(from, end), load<std::uint64_t>(word), mask));
            from += count_bits<FAST>(mask);
        } else {
            for (std::uint32_t bytes = MASKS.sent[mask]; bytes != 0; bytes &= bytes - 1) {
                word[std::countr_zero(bytes)] = *from++;
            }
            for (std::uint32_t bytes = MASKS.inverted[mask]; bytes != 0; bytes &= bytes - 1) {
                word[std::countr_zero(bytes)] ^= std::byte{0xff};
            }
        }
    }
    return from;
}

}  // namespace xbuffer::image
