// XMap: values by their keys, in the order of the keys. XMapView reads one, XMapAccess changes it: message[player.items][7] += 3.
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/string.hpp>
#include <xbuffer/type.hpp>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>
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
    operator XMapIterator<K, const V>() const noexcept
        requires(!std::is_const_v<V>);

    Entry operator*() const noexcept;
    Arrow operator->() const noexcept { return Arrow(**this); }
    Entry operator[](difference_type n) const noexcept { return *(*this + n); }

    XMapIterator& operator+=(difference_type n) noexcept;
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
    friend class XSpace;
    template <class>
    friend class XView;
    XMapView(const image::Windows& windows, const image::Handle& map) noexcept : mWindows(&windows), mMap(&map) {}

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

    image::Space* mSpace;
    image::Handle* mHandle;
};

}  // namespace xbuffer

template <class K, class V>
inline constexpr bool std::ranges::enable_borrowed_range<xbuffer::XMapView<K, V>> = true;
template <class K, class V>
inline constexpr bool std::ranges::enable_borrowed_range<xbuffer::XMapAccess<K, V>> = true;
