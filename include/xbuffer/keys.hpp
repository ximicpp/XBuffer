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

// One of two places, without a branch: a search takes either way half of the time, and a wrong guess of the processor costs
// more than the step.
XBUFFER_INLINE std::byte* choose(bool first, std::byte* a, std::byte* b) noexcept {
#if defined(__clang__)
    return __builtin_unpredictable(first) ? a : b;
#elif defined(__GNUC__)
    return __builtin_expect_with_probability(first, 1, 0.5) ? a : b;
#else
    return first ? a : b;
#endif
}

// The first 8 bytes of a text as a number, 0 for those behind its end. Different numbers have the order of the texts, equal
// ones say nothing. The first byte is the highest.
XBUFFER_INLINE std::uint64_t first_highest(std::uint64_t bytes) noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    return _byteswap_uint64(bytes);
#else
    return __builtin_bswap64(bytes);
#endif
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

// Below 0, 0 or above 0, for a type that the compiler knows. Not for strings: only their message knows the texts.
template <const Type& KEY>
XBUFFER_INLINE int compare_keys(const std::byte* a, const std::byte* b) noexcept {
    if constexpr (KEY.kind == Kind::record) {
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

// A search in keys that ascend, `stride` bytes from one to the next: the last place that is not above the wanted key, or the
// first place. `not_above` says whether the key at a place is not. It goes in steps of a power of two places, counted in bytes:
// halving one is a single shift. The first step makes the number of places that are left a power of two.
template <class NotAbove>
XBUFFER_INLINE std::byte* last_not_above(std::byte* first, std::uint32_t count, std::ptrdiff_t stride, NotAbove not_above) noexcept {
    const auto step_if = [&](std::byte* from, std::ptrdiff_t step) {
        std::byte* const next = from + step;
        return choose(not_above(next), next, from);
    };
    std::ptrdiff_t step = stride * (std::ptrdiff_t{1} << (31 ^ std::countl_zero((count - 1) | 1u)));
    std::byte* place = step_if(first, static_cast<std::ptrdiff_t>(count) * stride - step);
    while (step != stride) {
        step >>= 1;
        place = step_if(place, step);
    }
    return place;
}

// Is every key larger than the one before it? Not for strings, see compare_keys().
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

// ---------------------------------------------------------------- the order of the keys, by their description

template <class I>
int compare_numbers(const std::byte* a, const std::byte* b) noexcept {
    const I x = load<I>(a);
    const I y = load<I>(b);
    return (x > y) - (x < y);
}
// Calls f<I>() for the type of the numbers that this one holds.
template <class F>
XBUFFER_INLINE auto with_integer(const Type& number, F f) noexcept {
    const bool negative = is_signed(number);
    switch (number.size) {
    case 1:
        return negative ? f.template operator()<std::int8_t>() : f.template operator()<std::uint8_t>();
    case 2:
        return negative ? f.template operator()<std::int16_t>() : f.template operator()<std::uint16_t>();
    case 4:
        return negative ? f.template operator()<std::int32_t>() : f.template operator()<std::uint32_t>();
    default:
        return negative ? f.template operator()<std::int64_t>() : f.template operator()<std::uint64_t>();
    }
}
XBUFFER_NOINLINE int compare_any_keys(const Type& key, const std::byte* a, const std::byte* b) noexcept {
    if (key.kind != Kind::record) {
        return with_integer(key, [&]<class I>() { return compare_numbers<I>(a, b); });
    }
    for (std::uint32_t i = 0; i != key.count; ++i) {
        const Field& field = key.fields[i];
        if (const int order = compare_any_keys(*field.type, a + field.offset, b + field.offset); order != 0) {
            return order;
        }
    }
    return 0;
}
// Not for strings.
XBUFFER_NOINLINE bool keys_ascend(const Type& key, const std::byte* first, std::uint32_t count) noexcept {
    if (key.kind != Kind::record) {
        return with_integer(key, [&]<class I>() { return ascending_numbers<I>(first, count, sizeof(I)); });
    }
    for (; --count != 0; first += key.size) {
        if (compare_any_keys(key, first, first + key.size) >= 0) {
            return false;
        }
    }
    return true;
}

}  // namespace xbuffer::image
