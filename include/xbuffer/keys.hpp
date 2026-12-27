// The order of the keys of a map: numbers by their value, strings by their unsigned bytes and then their length, records
// field by field.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/type.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <type_traits>
#include <utility>

namespace xbuffer::image {

// The value or 0, without a branch: a search takes either way half of the time, and a wrong guess of the processor costs more
// than the step. Each compiler makes a branch of what the other one needs.
XBUFFER_INLINE std::size_t value_if(bool yes, std::size_t value) noexcept {
#if defined(__clang__)
    return __builtin_unpredictable(yes) ? value : 0;
#else
    return value & (0 - std::size_t{yes});
#endif
}

// The text of a string whose head is here.
XBUFFER_INLINE std::string_view text_at(const std::byte* head) noexcept {
    // The word in one access and all from one pointer: a loop over texts notices every step that a compiler makes twice.
    const std::uint64_t word = Head::word_at(head);
    if ((word & 1) != 0) [[likely]] {
        return {reinterpret_cast<const char*>(head + static_cast<std::int64_t>(word & ~std::uint64_t{3})), Head::size_at(head)};
    }
    return {reinterpret_cast<const char*>(head) + 1, static_cast<std::uint32_t>(word) >> 2 & 0x3f};   // 0 for an empty one
}

// The first 8 bytes of a text as a number, 0 for those behind its end. Different numbers have the order of the texts, equal
// ones say nothing. The first byte is the highest.
XBUFFER_INLINE std::uint64_t first_highest(std::uint64_t bytes) noexcept {
    if constexpr (std::endian::native == std::endian::big) {
        return bytes;
    } else {
#if defined(_MSC_VER) && !defined(__clang__)
        return _byteswap_uint64(bytes);
#else
        return __builtin_bswap64(bytes);
#endif
    }
}
XBUFFER_INLINE std::uint64_t start_of(std::string_view text) noexcept {
    const std::byte* const first = bytes_at(text.data());
    const std::size_t size = text.size();
    if (size >= 8) [[likely]] {
        return first_highest(load<std::uint64_t>(first));
    }
    std::uint64_t start = 0;
    for (std::size_t i = 0; i != size; ++i) {
        start |= std::to_integer<std::uint64_t>(first[i]) << (56 - 8 * i);
    }
    return start;
}
// Below 0, 0 or above 0. Keys are short and many start alike: a call of memcmp takes longer than this. The first `known` bytes
// are the same if both have that many.
XBUFFER_INLINE int compare_texts(std::string_view a, std::string_view b, std::size_t known = 0) noexcept {
    const std::size_t common = std::min(a.size(), b.size());
    if (common >= 8) [[likely]] {
        const std::size_t last = common - 8;   // the last 8 bytes that both have
        for (std::size_t at = std::min(known, last);; at = std::min(at + 8, last)) {
            const std::uint64_t x = load<std::uint64_t>(bytes_at(a.data()) + at);
            const std::uint64_t y = load<std::uint64_t>(bytes_at(b.data()) + at);
            if (x != y) {
                return first_highest(x) < first_highest(y) ? -1 : 1;
            }
            if (at == last) {
                break;
            }
        }
    } else {
        const int order = std::memcmp(a.data(), b.data(), common);
        if (order != 0) {
            return order;
        }
    }
    return (a.size() > b.size()) - (a.size() < b.size());
}
// A stored string has zeros behind its end, up to the 8th byte at least.
XBUFFER_INLINE std::uint64_t start_of(const Head& head) noexcept {
    return first_highest(load<std::uint64_t>(bytes_at(text_at(bytes_at(&head)).data())));
}

template <std::uint32_t SIZE, bool SIGNED>
using IntegerOf = std::conditional_t<
    SIGNED,
    std::conditional_t<SIZE == 1, std::int8_t,
                       std::conditional_t<SIZE == 2, std::int16_t, std::conditional_t<SIZE == 4, std::int32_t, std::int64_t>>>,
    std::conditional_t<
        SIZE == 1, std::uint8_t,
        std::conditional_t<SIZE == 2, std::uint16_t, std::conditional_t<SIZE == 4, std::uint32_t, std::uint64_t>>>>;

constexpr bool is_signed(const Type& number) {
    return number.kind == Kind::signed_int || number.kind == Kind::signed_enum;
}

// Below 0, 0 or above 0, for a type that the compiler knows.
template <const Type& KEY>
XBUFFER_INLINE int compare_keys(const std::byte* a, const std::byte* b) noexcept {
    if constexpr (KEY.kind == Kind::string) {
        return compare_texts(text_at(a), text_at(b));
    } else if constexpr (KEY.kind == Kind::record) {
        int result = 0;
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            static_cast<void>(
                ((result = compare_keys<*KEY.fields[I].type>(a + KEY.fields[I].offset, b + KEY.fields[I].offset)) || ...));
        }(std::make_index_sequence<KEY.count>{});
        return result;
    } else {
        using I = IntegerOf<KEY.size, is_signed(KEY)>;
        const I x = load<I>(a);
        const I y = load<I>(b);
        return (x > y) - (x < y);
    }
}

// Is every key larger than the one before it? Not for strings, whose blocks have to be looked at first.
template <class I>
bool ascending_numbers(const std::byte* first, std::uint32_t count, std::uint32_t stride) noexcept {
    I before = load<I>(first);
    for (const std::byte* at = first; --count != 0;) {
        at += stride;
        const I next = load<I>(at);
        if (!(before < next)) {
            return false;
        }
        before = next;
    }
    return true;
}
template <const Type& KEY>
bool ascending_keys(const std::byte* first, std::uint32_t count, std::uint32_t stride) noexcept {
    if constexpr (KEY.kind == Kind::record) {
        for (; --count != 0; first += stride) {
            if (compare_keys<KEY>(first, first + stride) >= 0) {
                return false;
            }
        }
        return true;
    } else {
        return ascending_numbers<IntegerOf<KEY.size, is_signed(KEY)>>(first, count, stride);
    }
}

}  // namespace xbuffer::image
