// XMap: values by their keys, in the order of the keys. XMapView reads one, XMapAccess changes it: message[player.items][7] += 3.
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/entries.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/search.hpp>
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

// Of a key that a program gives. It leads to this very variable.
template <class K>
XBUFFER_INLINE NewKey new_key(const std::remove_reference_t<KeyArgument<K>>& key) noexcept {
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
        return {mWindows, mParts, mIndex};
    }

    XBUFFER_INLINE Entry operator*() const noexcept {
        const K& key = image::object_at<K>(mParts.keys)[mIndex];
        std::byte* const place = SHAPE.stays && mParts.places != nullptr
                                     ? mParts.values + image::object_at<image::Own>(mParts.places)[mIndex]
                                     : mParts.values + mIndex * static_cast<difference_type>(sizeof(V));
        V& value = *image::object_at<V>(place);
        if constexpr (std::is_same_v<K, XString>) {
            return {image::text_of(*mWindows, image::handle_of(key)), value};
        } else {
            return {key, value};
        }
    }
    Arrow operator->() const noexcept { return Arrow(**this); }
    Entry operator[](difference_type n) const noexcept { return *(*this + n); }

    XBUFFER_INLINE XMapIterator& operator+=(difference_type n) noexcept {
        mIndex += n;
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
    friend difference_type operator-(const XMapIterator& a, const XMapIterator& b) noexcept { return a.mIndex - b.mIndex; }
    friend bool operator==(const XMapIterator& a, const XMapIterator& b) noexcept { return a.mIndex == b.mIndex; }
    friend std::strong_ordering operator<=>(const XMapIterator& a, const XMapIterator& b) noexcept { return a.mIndex <=> b.mIndex; }

private:
    template <class, class>
    friend class XMapView;
    template <class, class>
    friend class XMapAccess;
    template <class, class>
    friend class XMapIterator;

    static constexpr const image::MapShape& SHAPE = image::CONTENTS_OF<XMap<K, std::remove_const_t<V>>>.map;
    XBUFFER_INLINE XMapIterator(const image::Windows* windows, const image::Parts& parts, difference_type index) noexcept
        : mWindows(windows), mParts(parts), mIndex(index) {}
    XBUFFER_INLINE static XMapIterator find(const image::Windows& windows, const image::Handle& map, image::KeyArgument<K> key) noexcept {
        std::byte* const content = image::content_of(windows, map);
        const image::Parts parts = image::parts_of(content, map, SHAPE);
        const image::Found place = image::search<K>(windows, content, map.size, key);
        if (!place.found) [[unlikely]] {   // a branch, so that the way to the value does not wait for the last comparison
            return {&windows, parts, map.size};
        }
        return {&windows, parts, place.index};
    }

    // Only the index changes in a loop. So a compiler can make two loops of one, with and without places.
    const image::Windows* mWindows = nullptr;   // for the text of a key
    image::Parts mParts{};
    difference_type mIndex = 0;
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
        return {mWindows, image::parts_of(*mWindows, *mMap, const_iterator::SHAPE), index};
    }

    const image::Windows* mWindows;
    const image::Handle* mMap;
};

// All functions are const: they change the map, not the access. An iterator ends when a key comes or goes. So does a reference
// to a value, unless the values have containers or more than 32 bytes: then it ends when its own key goes or the map has to grow.
// The first key that goes from a map as it arrived, which has no room, counts as growing.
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
    XMapAccess(image::Space& space, image::Handle& handle) noexcept : mSpace(space), mHandle(&handle) {}
    static constexpr const image::Contents& contents() noexcept { return image::CONTENTS_OF<XMap<K, V>>; }
    XBUFFER_INLINE iterator at(std::uint32_t index) const noexcept {
        return {&mSpace.windows, image::parts_of(mSpace.windows, *mHandle, contents().map), index};
    }
    // With all that they need in registers.
    static V& value_of(image::Space& space, image::Handle& handle, key_argument key);
    static V& value_in_order(image::Space& space, image::Handle& handle, key_argument key);
    static V& value_without_room(image::Space& space, image::Handle& handle, key_argument key);
    static bool comes_last(const std::byte* keys, std::uint32_t size, key_argument key) noexcept;
    static V& new_value(image::Space& space, image::Handle& handle, std::uint32_t index, key_argument key);

    XBUFFER_INLINE std::byte* keys() const noexcept { return image::content_of(mSpace.windows, *mHandle); }
    XBUFFER_INLINE image::Found search(key_argument key) const noexcept {
        return image::search<K>(mSpace.windows, keys(), mHandle->size, key);
    }

    image::Space& mSpace;   // as a reference it tells GCC that what comes from here outlives the access: -Wdangling-reference
    image::Handle* mHandle;
};

// ---------------------------------------------------------------- reading

template <class K, class V>
XBUFFER_INLINE XMapView<K, V> XConstSpace::operator[](const XMap<K, V>& map) const noexcept {
    image::look_at(mSpace, &map, &image::CONTENTS_OF<XMap<K, V>>);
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
XBUFFER_INLINE auto XMapView<K, V>::find(key_argument key) const noexcept -> const_iterator {
    return const_iterator::find(*mWindows, *mMap, key);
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
    image::look_at(&mSpace, &map, &image::CONTENTS_OF<XMap<K, V>>);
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
XBUFFER_INLINE auto XMapAccess<K, V>::find(key_argument key) const noexcept -> iterator {
    return iterator::find(mSpace.windows, *mHandle, key);
}
template <class K, class V>
inline bool XMapAccess<K, V>::contains(key_argument key) const noexcept {
    return search(key).found;
}

template <class K, class V>
XBUFFER_INLINE V& XMapAccess<K, V>::operator[](key_argument key) const {
    return value_of(mSpace, *mHandle, key);
}
template <class K, class V>
XBUFFER_INLINE bool XMapAccess<K, V>::comes_last(const std::byte* keys, std::uint32_t size, key_argument key) noexcept {
    return size == 0 || image::load<K>(keys + (std::size_t{size} - 1) * sizeof(K)) < key;
}
template <class K, class V>
inline V& XMapAccess<K, V>::value_of(image::Space& space, image::Handle& handle, key_argument key) {
    using namespace image;
    if constexpr (std::is_class_v<K>) {
        return value_in_order(space, handle, key);
    } else {   // numbers that come in ascending order go to the end
        constexpr const MapShape& SHAPE = contents().map;
        const K wanted = key;
        std::uint32_t size = handle.size;
        std::byte* const content = content_with_room(space, handle);
        V* value;
        if (content != nullptr && comes_last(content, size, wanted) && (!SHAPE.stays || room_at(content).free == 0)) {
            const std::size_t values = static_cast<std::size_t>(SHAPE.values(room_at(content).capacity, true));
            store(content + std::size_t{size} * sizeof(K), wanted);
            value = ::new (static_cast<void*>(content + values + std::size_t{size} * sizeof(V))) V{};
            ++size;
        } else {
            value = content != nullptr ? &value_in_order(space, handle, key) : &value_without_room(space, handle, key);
            size = handle.size;
        }
        handle.size = size;   // on both ways: only then does a loop keep it in a register
        return *value;
    }
}
template <class K, class V>
XBUFFER_NOINLINE V& XMapAccess<K, V>::value_without_room(image::Space& space, image::Handle& handle, key_argument key) {
    return comes_last(image::content_of(space.windows, handle), handle.size, key) ? new_value(space, handle, handle.size, key)
                                                                                  : value_in_order(space, handle, key);
}
template <class K, class V>
inline V& XMapAccess<K, V>::value_in_order(image::Space& space, image::Handle& handle, key_argument key) {
    using namespace image;
    constexpr const MapShape& SHAPE = contents().map;
    std::byte* const content = content_of(space.windows, handle);
    const Found place = image::search<K>(space.windows, content, handle.size, key);
    return place.found ? *object_at<V>(parts_of(content, handle, SHAPE).value(place.index, SHAPE)) : new_value(space, handle, place.index, key);
}
template <class K, class V>
inline V& XMapAccess<K, V>::new_value(image::Space& space, image::Handle& handle, std::uint32_t index, key_argument key) {
    return *::new (static_cast<void*>(image::insert_entry(space, handle, contents(), index, image::new_key<K>(key)))) V{};
}
template <class K, class V>
inline bool XMapAccess<K, V>::erase(key_argument key) const noexcept {
    const image::Found place = search(key);
    if (place.found) {
        image::erase_entry(mSpace, *mHandle, contents(), place.index);
    }
    return place.found;
}
template <class K, class V>
inline auto XMapAccess<K, V>::erase(const_iterator at) const noexcept -> iterator {
    const std::size_t index = static_cast<std::size_t>(at.mIndex);
    image::expects(at.mParts.keys == keys() && index < mHandle->size, "a position belongs to another map, or its map has changed since");
    image::erase_entry(mSpace, *mHandle, contents(), static_cast<std::uint32_t>(index));
    return this->at(static_cast<std::uint32_t>(index));
}
template <class K, class V>
inline void XMapAccess<K, V>::reserve(std::size_t count) const {
    image::reserve(mSpace, *mHandle, contents(), count);
}
template <class K, class V>
inline void XMapAccess<K, V>::clear() const noexcept {
    image::clear(mSpace, *mHandle, contents());
}

}  // namespace xbuffer

template <class K, class V>
inline constexpr bool std::ranges::enable_borrowed_range<xbuffer::XMapView<K, V>> = true;
template <class K, class V>
inline constexpr bool std::ranges::enable_borrowed_range<xbuffer::XMapAccess<K, V>> = true;
