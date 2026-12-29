// Finding a key among those of a map, which ascend.
#pragma once

#include <xbuffer/config.hpp>
#include <xbuffer/content.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/keys.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/string.hpp>
#include <xbuffer/type.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace xbuffer::image {

// Any text finds a string key.
template <class K>
using KeyArgument = std::conditional_t<std::is_same_v<K, XString>, std::string_view, std::conditional_t<std::is_class_v<K>, const K&, K>>;

// Where a key is among the others, or where it belongs.
struct Found {
    bool found;   // comes first: with the index in front of it MSVC 19.5x took both together for a 64-bit index
    std::uint32_t index;
};
// What the comparison with the last place of a search says: below 0, 0 or above 0.
XBUFFER_INLINE Found found_at(const std::byte* place, const std::byte* keys, std::size_t stride, int order) noexcept {
    return {order == 0, static_cast<std::uint32_t>(static_cast<std::size_t>(place - keys) / stride) + (order < 0)};
}
// Of at least one key. The first 8 characters decide most comparisons. The text of a key is in its handle or in an exact block,
// which has at least 8 bytes. Behind the last handle there are more bytes of the map.
XBUFFER_NOINLINE Found search_texts(const Windows& windows, std::byte* keys, std::uint32_t size, std::string_view key) noexcept {
    const std::uint64_t start = start_of(key);
    const auto order = [&](const std::byte* place) XBUFFER_INLINE_LAMBDA {
        const Handle& stored = *object_at<Handle>(place);
        const bool in_block = (stored.at & EXACT) != 0;
        const std::byte* const text = in_block ? content_of(windows, stored) : place + 1;
        const std::uint64_t first = first_highest(load<std::uint64_t>(text) & (in_block ? ~std::uint64_t{0} : ~std::uint64_t{0} >> 8));
        if (first != start) {
            return (first > start) - (first < start);
        }
        const std::uint32_t length = in_block ? std::uint32_t{stored.size} : stored.length_in_place();
        return compare_texts({reinterpret_cast<const char*>(text), length}, key, sizeof(start));
    };
    const std::byte* const place =
        last_not_above(keys, size, sizeof(Handle), [&](const std::byte* stored) XBUFFER_INLINE_LAMBDA { return order(stored) <= 0; });
    return found_at(place, keys, sizeof(Handle), order(place));
}
template <class K>
XBUFFER_INLINE Found search(const Windows& windows, std::byte* keys, std::uint32_t size, KeyArgument<K> key) noexcept {
    if (size == 0) {
        return {false, 0};
    }
    if constexpr (std::is_same_v<K, XString>) {
        return search_texts(windows, keys, size, key);
    } else if constexpr (std::is_class_v<K>) {
        const auto order = [&](const std::byte* stored) XBUFFER_INLINE_LAMBDA {
            return compare_keys<Described<K>::type>(stored, bytes_at(&key));
        };
        const std::byte* const place =
            last_not_above(keys, size, sizeof(K), [&](const std::byte* stored) XBUFFER_INLINE_LAMBDA { return order(stored) <= 0; });
        return found_at(place, keys, sizeof(K), order(place));
    } else {
        const K wanted = key;
        const std::byte* const place =   // in this order it is one flag that says which place to take
            last_not_above(keys, size, sizeof(K), [&](const std::byte* stored) XBUFFER_INLINE_LAMBDA { return wanted >= load<K>(stored); });
        const K last = load<K>(place);
        return found_at(place, keys, sizeof(K), (last > wanted) - (last < wanted));
    }
}

}  // namespace xbuffer::image
