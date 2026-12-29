// XMap: values by their keys, in the order of the keys. XMapView reads one, XMapAccess changes it: message[player.items][7] += 3.
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/entries.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/keys.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/string.hpp>
#include <xbuffer/type.hpp>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <new>
#include <string_view>
#include <type_traits>
#include <utility>

namespace xbuffer {

// A handle, see XString: it cannot be copied, and moving it takes the entries along, within one message.
//
// Integers and enums are ordered by their number, strings by their bytes, records field by field.
template <class K, class V>
class XMap {
    static_assert(image::IS_KEY<K>,
                  "XMap: a key is an integer, an enum, an XString, or a record of integers and enums");

public:
    using key_type = K;
    using mapped_type = V;

    constexpr XMap() noexcept = default;
    XMap(XMap&& other) noexcept : mHandle(std::exchange(other.mHandle, {})) {}
    XMap& operator=(XMap&& other) noexcept {
        std::swap(mHandle, other.mHandle);
        return *this;
    }
    constexpr ~XMap() { image::let_go(mHandle); }

private:
    friend struct image::HandleOf;
    XMap(const XMap&) noexcept = default;   // private, see XString

    image::Handle mHandle;
};

namespace image {

// Any text finds a string key.
template <class K>
using KeyArgument = std::conditional_t<std::is_same_v<K, XString>, std::string_view, const K&>;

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
// Of a key that a program gives.
template <class K>
XBUFFER_INLINE NewKey new_key(KeyArgument<K> key) noexcept {
    if constexpr (std::is_same_v<K, XString>) {
        if (key.size() > MAX_USED) {
            fail_too_large();
        }
        return {bytes_at(key.data()), static_cast<std::uint32_t>(key.size())};
    } else {
        return {bytes_at(&key), sizeof(K)};
    }
}

}  // namespace image

// Goes through the entries in the order of the keys, with random access: for (auto [key, value] : message[map]). Keys and values
// lie in arrays of their own, so an entry is made for the caller: it holds the key, a text as std::string_view, and a reference
// to the value. V is const for a map that is only read.
template <class K, class V>
class XMapIterator {
public:
    struct Entry {
        image::KeyArgument<K> first;
        V& second;
    };
    class Arrow {
    public:
        explicit Arrow(const Entry& entry) noexcept : mEntry(entry) {}
        const Entry* operator->() const noexcept { return &mEntry; }

    private:
        Entry mEntry;
    };
    using iterator_category = std::random_access_iterator_tag;
    using value_type = Entry;
    using difference_type = std::ptrdiff_t;
    using reference = Entry;
    using pointer = Arrow;

    XMapIterator() noexcept = default;
    XBUFFER_INLINE operator XMapIterator<K, const V>() const noexcept
        requires(!std::is_const_v<V>)
    {
        return {mWindows, mKey, mPlace, mValue};
    }

    XBUFFER_INLINE Entry operator*() const noexcept {
        std::byte* const value = SHAPE.stays && mPlace != nullptr ? mValue + *mPlace : mValue;
        if constexpr (std::is_same_v<K, XString>) {
            return {image::text_of(*mWindows, image::handle_of(*mKey)), *image::object_at<V>(value)};
        } else {
            return {*mKey, *image::object_at<V>(value)};
        }
    }
    Arrow operator->() const noexcept { return Arrow(**this); }
    Entry operator[](difference_type n) const noexcept { return *(*this + n); }

    XBUFFER_INLINE XMapIterator& operator+=(difference_type n) noexcept {
        mKey += n;
        if (mPlace != nullptr) {
            mPlace += n;
        } else {
            mValue += n * static_cast<difference_type>(sizeof(V));
        }
        return *this;
    }
    XMapIterator& operator-=(difference_type n) noexcept { return *this += -n; }
    XMapIterator& operator++() noexcept { return *this += 1; }
    XMapIterator& operator--() noexcept { return *this += -1; }
    XMapIterator operator++(int) noexcept { return std::exchange(*this, *this + 1); }
    XMapIterator operator--(int) noexcept { return std::exchange(*this, *this - 1); }
    friend XMapIterator operator+(XMapIterator at, difference_type n) noexcept { return at += n; }
    friend XMapIterator operator+(difference_type n, XMapIterator at) noexcept { return at += n; }
    friend XMapIterator operator-(XMapIterator at, difference_type n) noexcept { return at -= n; }
    friend difference_type operator-(const XMapIterator& a, const XMapIterator& b) noexcept { return a.mKey - b.mKey; }
    friend bool operator==(const XMapIterator& a, const XMapIterator& b) noexcept { return a.mKey == b.mKey; }
    friend std::strong_ordering operator<=>(const XMapIterator& a, const XMapIterator& b) noexcept { return a.mKey <=> b.mKey; }

private:
    template <class, class>
    friend class XMapView;
    template <class, class>
    friend class XMapAccess;
    template <class, class>
    friend class XMapIterator;

    static constexpr const image::MapShape& SHAPE = image::CONTENTS_OF<XMap<K, std::remove_const_t<V>>>.map;
    XMapIterator(const image::Windows* windows, const K* key, const image::Own* place, std::byte* value) noexcept
        : mWindows(windows), mKey(key), mPlace(place), mValue(value) {}
    // The entry with this key.
    XBUFFER_INLINE XMapIterator(const image::Windows& windows, const image::Parts& parts, std::uint32_t index) noexcept
        : mWindows(&windows), mKey(image::object_at<K>(parts.keys) + index),
          mPlace(parts.places != nullptr ? image::object_at<image::Own>(parts.places) + index : nullptr),
          mValue(parts.places != nullptr ? parts.values : parts.values + std::size_t{index} * sizeof(V)) {}

    const image::Windows* mWindows = nullptr;   // for the text of a key
    const K* mKey = nullptr;
    const image::Own* mPlace = nullptr;         // null: the values lie in the order of the keys
    std::byte* mValue = nullptr;                // the value of this key, or with places the first one
};

// A map that is only read.
template <class K, class V>
class XMapView {
public:
    using key_type = K;
    using mapped_type = V;
    using size_type = std::uint32_t;
    using key_argument = image::KeyArgument<K>;
    using const_iterator = XMapIterator<K, const V>;
    using iterator = const_iterator;

    const_iterator begin() const noexcept;
    const_iterator end() const noexcept;
    const_iterator find(key_argument key) const noexcept;   // end() if there is none
    bool contains(key_argument key) const noexcept;
    std::uint32_t size() const noexcept;
    bool empty() const noexcept;

private:
    friend class XConstSpace;
    XMapView(const image::Windows& windows, const image::Handle& map) noexcept : mWindows(&windows), mMap(&map) {}
    XBUFFER_INLINE const_iterator at(std::uint32_t index) const noexcept {
        return {*mWindows, image::parts_of(*mWindows, *mMap, const_iterator::SHAPE), index};
    }

    const image::Windows* mWindows;
    const image::Handle* mMap;
};

// All functions are const: they change the map, not the access. An iterator ends when a key comes or goes. So does a reference
// to a value, unless the values have containers or more than 32 bytes: then it ends when its own key goes or the map has to grow.
template <class K, class V>
class XMapAccess {
public:
    using key_type = K;
    using mapped_type = V;
    using size_type = std::uint32_t;
    using key_argument = image::KeyArgument<K>;
    using iterator = XMapIterator<K, V>;
    using const_iterator = XMapIterator<K, const V>;

    XMapAccess(const XMapAccess&) noexcept = default;
    XMapAccess& operator=(const XMapAccess&) = delete;   // XSpace::copy() copies the entries

    V& operator[](key_argument key) const;   // the value of the key; a new entry with V{} if there is none
    iterator find(key_argument key) const noexcept;   // end() if there is none
    bool contains(key_argument key) const noexcept;
    bool erase(key_argument key) const noexcept;         // was there an entry?
    iterator erase(const_iterator at) const noexcept;    // the entry behind it

    iterator begin() const noexcept;
    iterator end() const noexcept;
    std::uint32_t size() const noexcept;
    bool empty() const noexcept;
    void reserve(std::size_t count) const;
    void clear() const noexcept;

private:
    friend class XSpace;
    XMapAccess(image::Space& space, image::Handle& handle) noexcept : mSpace(&space), mHandle(&handle) {}
    static constexpr const image::Contents& contents() noexcept { return image::CONTENTS_OF<XMap<K, V>>; }
    XBUFFER_INLINE iterator at(std::uint32_t index) const noexcept {
        return {mSpace->windows, image::parts_of(mSpace->windows, *mHandle, contents().map), index};
    }
    XBUFFER_INLINE std::byte* keys() const noexcept { return image::content_of(mSpace->windows, *mHandle); }
    XBUFFER_INLINE image::Found search(key_argument key) const noexcept {
        return image::search<K>(mSpace->windows, keys(), mHandle->size, key);
    }

    image::Space* mSpace;
    image::Handle* mHandle;
};

// ---------------------------------------------------------------- reading

template <class K, class V>
XBUFFER_INLINE XMapView<K, V> XConstSpace::operator[](const XMap<K, V>& map) const noexcept {
    return {*mWindows, image::handle_of(map)};
}
template <class K, class V>
XBUFFER_INLINE auto XMapView<K, V>::begin() const noexcept -> const_iterator {
    return at(0);
}
template <class K, class V>
XBUFFER_INLINE auto XMapView<K, V>::end() const noexcept -> const_iterator {
    return at(mMap->size);
}
template <class K, class V>
inline auto XMapView<K, V>::find(key_argument key) const noexcept -> const_iterator {
    const image::Found place = image::search<K>(*mWindows, image::content_of(*mWindows, *mMap), mMap->size, key);
    return at(place.found ? place.index : std::uint32_t{mMap->size});
}
template <class K, class V>
inline bool XMapView<K, V>::contains(key_argument key) const noexcept {
    return image::search<K>(*mWindows, image::content_of(*mWindows, *mMap), mMap->size, key).found;
}
template <class K, class V>
XBUFFER_INLINE std::uint32_t XMapView<K, V>::size() const noexcept {
    return mMap->size;
}
template <class K, class V>
XBUFFER_INLINE bool XMapView<K, V>::empty() const noexcept {
    return mMap->size == 0;
}

// ---------------------------------------------------------------- changing

template <class K, class V>
XBUFFER_INLINE XMapAccess<K, V> XSpace::operator[](XMap<K, V>& map) noexcept {
    return {mSpace, image::handle_of(map)};
}
template <class K, class V>
XBUFFER_INLINE auto XMapAccess<K, V>::begin() const noexcept -> iterator {
    return at(0);
}
template <class K, class V>
XBUFFER_INLINE auto XMapAccess<K, V>::end() const noexcept -> iterator {
    return at(mHandle->size);
}
template <class K, class V>
XBUFFER_INLINE std::uint32_t XMapAccess<K, V>::size() const noexcept {
    return mHandle->size;
}
template <class K, class V>
XBUFFER_INLINE bool XMapAccess<K, V>::empty() const noexcept {
    return mHandle->size == 0;
}
template <class K, class V>
inline auto XMapAccess<K, V>::find(key_argument key) const noexcept -> iterator {
    const image::Found place = search(key);
    return at(place.found ? place.index : std::uint32_t{mHandle->size});
}
template <class K, class V>
inline bool XMapAccess<K, V>::contains(key_argument key) const noexcept {
    return search(key).found;
}

template <class K, class V>
inline V& XMapAccess<K, V>::operator[](key_argument key) const {
    using namespace image;
    constexpr const MapShape& SHAPE = contents().map;
    if constexpr (!std::is_class_v<K>) {   // numbers that come in ascending order go to the end
        const K wanted = key;
        const std::uint32_t size = mHandle->size;
        std::byte* const content = content_with_room(*mSpace, *mHandle);
        if (content != nullptr && (size == 0 || load<K>(content + (std::size_t{size} - 1) * sizeof(K)) < wanted) &&
            (!SHAPE.stays || room_at(content).free == 0)) {
            const std::size_t values = static_cast<std::size_t>(SHAPE.values(room_at(content).capacity, true));
            store(content + std::size_t{size} * sizeof(K), wanted);
            mHandle->size = size + 1;
            return *::new (static_cast<void*>(content + values + std::size_t{size} * sizeof(V))) V{};
        }
    }
    const Found place = search(key);
    if (place.found) [[likely]] {
        return *object_at<V>(parts_of(mSpace->windows, *mHandle, SHAPE).value(place.index, SHAPE));
    }
    return *object_at<V>(insert_entry(*mSpace, *mHandle, contents(), place.index, new_key<K>(key)));
}
template <class K, class V>
inline bool XMapAccess<K, V>::erase(key_argument key) const noexcept {
    const image::Found place = search(key);
    if (place.found) {
        image::erase_entry(*mSpace, *mHandle, contents(), place.index);
    }
    return place.found;
}
template <class K, class V>
inline auto XMapAccess<K, V>::erase(const_iterator at) const noexcept -> iterator {
    const std::size_t index = static_cast<std::size_t>(at.mKey - image::object_at<K>(keys()));
    image::expects(index < mHandle->size, "a position belongs to another map, or its map has changed since");
    image::erase_entry(*mSpace, *mHandle, contents(), static_cast<std::uint32_t>(index));
    return this->at(static_cast<std::uint32_t>(index));
}
template <class K, class V>
inline void XMapAccess<K, V>::reserve(std::size_t count) const {
    image::reserve(*mSpace, *mHandle, contents(), count);
}
template <class K, class V>
inline void XMapAccess<K, V>::clear() const noexcept {
    image::clear(*mSpace, *mHandle, contents());
}

}  // namespace xbuffer

template <class K, class V>
inline constexpr bool std::ranges::enable_borrowed_range<xbuffer::XMapView<K, V>> = true;
template <class K, class V>
inline constexpr bool std::ranges::enable_borrowed_range<xbuffer::XMapAccess<K, V>> = true;
