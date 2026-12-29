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
    std::uint32_t index;
    bool found;
};
template <class K>
XBUFFER_INLINE Found search(const Windows& windows, std::byte* keys, std::uint32_t size, KeyArgument<K> key) noexcept {
    if (size == 0) {
        return {0, false};
    }
    constexpr std::ptrdiff_t STRIDE = sizeof(K);
    // `order` says for a stored key: below 0, 0 or above 0. The last comparison also tells whether it is the key.
    const auto result = [&](const std::byte* place, int order) XBUFFER_INLINE_LAMBDA -> Found {
        return {static_cast<std::uint32_t>((place - keys) / STRIDE) + (order < 0), order == 0};
    };
    if constexpr (std::is_same_v<K, XString>) {
        // The first 8 characters decide most comparisons. The text of a key is in its handle or in an exact block, which has at
        // least 8 bytes. Behind the last handle there are more bytes of the map.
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
            last_not_above(keys, size, STRIDE, [&](const std::byte* stored) XBUFFER_INLINE_LAMBDA { return order(stored) <= 0; });
        return result(place, order(place));
    } else if constexpr (std::is_class_v<K>) {
        const auto order = [&](const std::byte* stored) XBUFFER_INLINE_LAMBDA {
            return compare_keys<Described<K>::type>(stored, bytes_at(&key));
        };
        const std::byte* const place =
            last_not_above(keys, size, STRIDE, [&](const std::byte* stored) XBUFFER_INLINE_LAMBDA { return order(stored) <= 0; });
        return result(place, order(place));
    } else {
        const K wanted = key;
        const std::byte* const place =
            last_not_above(keys, size, STRIDE, [&](const std::byte* stored) XBUFFER_INLINE_LAMBDA { return load<K>(stored) <= wanted; });
        const K last = load<K>(place);
        return result(place, (last > wanted) - (last < wanted));
    }
}
// The same for a map whose type only its table knows.
XBUFFER_NOINLINE Found find_key(const Windows& windows, const Handle& map, const Contents& contents, NewKey key) noexcept {
    std::byte* const keys = content_of(windows, map);
    const std::uint32_t size = map.size;
    const Type& type = *contents.key;
    if (type.kind == Kind::string) {
        return search<XString>(windows, keys, size, {reinterpret_cast<const char*>(key.bytes), key.size});
    }
    if (type.kind != Kind::record) {
        return with_integer(type, [&]<class I>() { return search<I>(windows, keys, size, load<I>(key.bytes)); });
    }
    if (size == 0) {
        return {0, false};
    }
    const std::byte* const place = last_not_above(keys, size, type.size, [&](const std::byte* stored) {
        return compare_any_keys(type, stored, key.bytes) <= 0;
    });
    const int order = compare_any_keys(type, place, key.bytes);
    return {static_cast<std::uint32_t>((place - keys) / static_cast<std::ptrdiff_t>(type.size)) + (order < 0), order == 0};
}

}  // namespace xbuffer::image
