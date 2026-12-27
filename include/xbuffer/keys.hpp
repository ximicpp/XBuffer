// The order of the keys of a map: numbers by their value, strings by their unsigned bytes and then their length, records
// field by field.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/type.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>

namespace xbuffer::image {

// The text of a string whose head is here.
XBUFFER_INLINE std::string_view text_at(const std::byte* head) noexcept {
    const std::uint64_t word = Head::word_at(head);
    if ((word & 1) == 0) {
        const char* const text = reinterpret_cast<const char*>(head) + 1;
        return {text, static_cast<std::size_t>(word >> 2 & 0x3f)};   // 0 for an empty one
    }
    return {reinterpret_cast<const char*>(head + (word & ~std::uint64_t{3})), Head::size_at(head)};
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
        return text_at(a).compare(text_at(b));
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
