// XMap: entries inside a buffer, sorted by their key. A new key moves the entries behind it, so it ends references to them.
// docs/rewrite/API.md, "Containers", has the rules that all four containers share.
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/keys.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/string.hpp>
#include <xbuffer/text.hpp>
#include <xbuffer/type.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <type_traits>

namespace xbuffer {

class XWriter;   // of transact(): it finds a key before the map changes

// Integers and enums are ordered by their number, strings by their bytes, records field by field.
template <class K, class V>
class XMap {
    static_assert(image::IS_KEY<K>,
                  "XMap: a key is an integer, an enum, an XString, or a record of integers and enums");

public:
    struct Entry {
        const K first;
        V second;
    };
    using key_type = K;
    using mapped_type = V;
    using value_type = Entry;
    using size_type = std::uint32_t;
    using difference_type = std::ptrdiff_t;
    using reference = Entry&;
    using const_reference = const Entry&;
    using iterator = Entry*;
    using const_iterator = const Entry*;
    // Any text finds a string key.
    using key_argument = std::conditional_t<std::is_same_v<K, XString>, std::string_view, const K&>;

    constexpr XMap() noexcept = default;
    XMap& operator=(const XMap& other);

    V& operator[](key_argument key);  // the value of the key; a new entry with V{} if there is none
    Entry* find(key_argument key) noexcept;  // end() if there is none
    const Entry* find(key_argument key) const noexcept;
    bool contains(key_argument key) const noexcept;
    bool erase(key_argument key) noexcept;  // was there an entry?
    template <class P>
        requires(std::is_same_v<P, Entry*> || std::is_same_v<P, const Entry*>)
    Entry* erase(P at) noexcept {  // the entry behind it
        const std::uint32_t index = static_cast<std::uint32_t>(at - begin());
        image::erase_elements<image::elements_of<XMap>()>(mHead, index, 1);
        return begin() + index;
    }

    Entry* begin() noexcept;
    const Entry* begin() const noexcept;
    Entry* end() noexcept;
    const Entry* end() const noexcept;

    std::uint32_t size() const noexcept;
    bool empty() const noexcept;
    void reserve(std::size_t count);
    void clear() noexcept;

private:
    friend class XWriter;
    XMap(const XMap&) noexcept = default;  // private: a container cannot leave its buffer

    static constexpr const image::Table& table() { return image::elements_of<XMap>(); }
    static int compare(const Entry& entry, key_argument key, std::uint64_t start) noexcept;
    const Entry* lower_bound(key_argument key) const noexcept;
    static V& make_entry(std::byte* at, const void* key) noexcept;
    bool search(key_argument key, const Entry*& at) const noexcept;
    V& find_or_insert(key_argument key);
    V& insert(std::uint32_t index, key_argument key);

    image::Head mHead;
};

// ---------------------------------------------------------------- access

template <class K, class V>
XBUFFER_INLINE auto XMap<K, V>::begin() noexcept -> Entry* {
    return image::object_at<Entry>(mHead.data());
}
template <class K, class V>
XBUFFER_INLINE auto XMap<K, V>::begin() const noexcept -> const Entry* {
    return image::object_at<Entry>(mHead.data());
}
template <class K, class V>
XBUFFER_INLINE auto XMap<K, V>::end() noexcept -> Entry* {
    return begin() + mHead.size;
}
template <class K, class V>
XBUFFER_INLINE auto XMap<K, V>::end() const noexcept -> const Entry* {
    return begin() + mHead.size;
}
template <class K, class V>
XBUFFER_INLINE std::uint32_t XMap<K, V>::size() const noexcept {
    return mHead.size;
}
template <class K, class V>
XBUFFER_INLINE bool XMap<K, V>::empty() const noexcept {
    return mHead.size == 0;
}

// ---------------------------------------------------------------- finding a key

// Below 0, 0 or above 0. `start` is that of a text and decides most comparisons of texts.
template <class K, class V>
XBUFFER_INLINE int XMap<K, V>::compare(const Entry& entry, key_argument key, std::uint64_t start) noexcept {
    if constexpr (std::is_same_v<K, XString>) {
        const std::uint64_t stored = image::start_of(*image::object_at<image::Head>(image::bytes_at(&entry.first)));
        return stored != start ? (stored > start) - (stored < start) : image::compare_texts(entry.first.view(), key, sizeof(start));
    } else if constexpr (std::is_class_v<K>) {
        return image::compare_keys<image::Described<K>::type>(image::bytes_at(&entry.first), image::bytes_at(&key));
    } else {
        return (entry.first > key) - (entry.first < key);
    }
}
// The searches go in steps of a power of two entries, counted in bytes: halving one is a single shift. The first step makes the
// number of places that are left a power of two.
//
// The first entry whose key is not below this one, for keys that are numbers.
template <class K, class V>
XBUFFER_INLINE auto XMap<K, V>::lower_bound(key_argument key) const noexcept -> const Entry* {
    const auto below = [key](const std::byte* end) { return image::object_at<Entry>(end)[-1].first < key; };
    const std::byte* at = mHead.data();
    std::size_t step = sizeof(Entry) << (std::bit_width(mHead.size | 1u) - 1);
    at += image::value_if(below(at + step), (mHead.size + std::size_t{1}) * sizeof(Entry) - step);
    while ((step /= 2) >= sizeof(Entry)) {
        at += image::value_if(below(at + step), step);
    }
    return image::object_at<Entry>(at);
}
// Is there an entry with this key? `at` is where it is, or where it belongs.
template <class K, class V>
XBUFFER_INLINE bool XMap<K, V>::search(key_argument key, const Entry*& at) const noexcept {
    if (mHead.size == 0) {
        at = end();
        return false;
    }
    if constexpr (std::is_class_v<K>) {
        // To the last entry whose key is not above this one. So the last comparison also tells whether it is the key.
        std::uint64_t start = 0;
        if constexpr (std::is_same_v<K, XString>) {
            start = image::start_of(key);
        }
        const auto not_above = [&](const std::byte* place) {
            return compare(*image::object_at<Entry>(place), key, start) <= 0;
        };
        const std::byte* place = mHead.data();
        std::size_t step = sizeof(Entry) << (std::bit_width((mHead.size - 1) | 1u) - 1);
        const std::size_t first = mHead.size * sizeof(Entry) - step;
        place += image::value_if(not_above(place + first), first);
        while ((step /= 2) >= sizeof(Entry)) {
            place += image::value_if(not_above(place + step), step);
        }
        at = image::object_at<Entry>(place);
        const int order = compare(*at, key, start);
        at += order < 0;
        return order == 0;
    } else {
        at = lower_bound(key);
        return at != end() && at->first == key;
    }
}
template <class K, class V>
auto XMap<K, V>::find(key_argument key) const noexcept -> const Entry* {
    const Entry* at;
    return search(key, at) ? at : end();
}
template <class K, class V>
auto XMap<K, V>::find(key_argument key) noexcept -> Entry* {
    return const_cast<Entry*>(static_cast<const XMap&>(*this).find(key));
}
template <class K, class V>
bool XMap<K, V>::contains(key_argument key) const noexcept {
    return find(key) != end();
}

// ---------------------------------------------------------------- changing entries

// `key` points to the bytes of a K.
template <class K, class V>
XBUFFER_INLINE V& XMap<K, V>::make_entry(std::byte* at, const void* key) noexcept {
    if constexpr (sizeof(Entry) != sizeof(K) + sizeof(V)) {
        std::memset(at, 0, sizeof(Entry));
    }
    std::memcpy(at, key, sizeof(K));
    return image::make_new<V>(at + offsetof(Entry, second));
}
template <class K, class V>
XBUFFER_INLINE V& XMap<K, V>::operator[](key_argument key) {
    using namespace image;
    if constexpr (std::is_class_v<K>) {
        return find_or_insert(key);
    } else {
        // The size is stored behind the new entry, and once more behind a call. So a loop has it in a register, and no turn
        // waits for what the turn before has stored.
        const K wanted = key;
        const std::uint32_t size = mHead.size;
        const std::size_t bytes = std::size_t{size} * sizeof(Entry);
        std::byte* data = mHead.data();
        if (size != 0 && !(object_at<Entry>(data + bytes)[-1].first < wanted)) {
            const Entry* const at = lower_bound(key);
            if (at->first == wanted) [[likely]] {
                return const_cast<Entry*>(at)->second;
            }
            V& value = insert(static_cast<std::uint32_t>(at - begin()), key);
            mHead.size = size + 1;
            return value;
        }
        // Keys that come in ascending order go to the end.
        if (!mHead.has_room() || size == room_at(data)) [[unlikely]] {
            data = make_room_for_one(mHead, table(), mHead.word());
        }
        V& value = make_entry(data + bytes, &wanted);
        mHead.size = size + 1;
        return value;
    }
}
template <class K, class V>
XBUFFER_NOINLINE V& XMap<K, V>::find_or_insert(key_argument key) {
    const Entry* at;
    if (search(key, at)) {
        return const_cast<Entry*>(at)->second;
    }
    return insert(static_cast<std::uint32_t>(at - begin()), key);
}
template <class K, class V>
XBUFFER_NOINLINE V& XMap<K, V>::insert(std::uint32_t index, key_argument key) {
    using namespace image;
    Outgrown old;   // the key can lie in it, or in an entry that moves
    leave_block(mHead, table(), old);
    if constexpr (std::is_same_v<K, XString>) {
        if (mHead.size == (mHead.in_block() ? capacity_of(mHead, mHead.data()) : 0)) {
            const std::uint64_t needed = mHead.in_block() ? std::uint64_t{mHead.size} + 1 : table().first_count;
            static_cast<void>(grow(mHead, table(), needed, mHead.size, old));
        }
        Head text;
        std::byte* block = nullptr;
        if (key.size() <= INLINE_LENGTH) {
            text = short_string(key);
        } else {
            block = new_text(scope_of(this), key);
            text.size = static_cast<std::uint32_t>(key.size());
        }
        std::byte* const place = open_gap<elements_of<XMap>()>(mHead, index, 1, old);
        V& value = make_entry(place, &text);
        if (block != nullptr) {
            object_at<Head>(place)->point(block, State::exact);
        }
        return value;
    } else {
        const K copy = key;
        return make_entry(open_gap<elements_of<XMap>()>(mHead, index, 1, old), &copy);
    }
}
template <class K, class V>
bool XMap<K, V>::erase(key_argument key) noexcept {
    const Entry* at;
    if (!search(key, at)) {
        return false;
    }
    image::erase_elements<image::elements_of<XMap>()>(mHead, static_cast<std::uint32_t>(at - begin()), 1);
    return true;
}
template <class K, class V>
void XMap<K, V>::reserve(std::size_t count) {
    if (count > mHead.size) {
        image::reserve(mHead, table(), count);
    }
}
template <class K, class V>
void XMap<K, V>::clear() noexcept {
    if (mHead.in_block()) {
        image::clear_elements(mHead, table());
    }
}
template <class K, class V>
XMap<K, V>& XMap<K, V>::operator=(const XMap& other) {
    image::copy_elements(mHead, other.mHead, table());
    return *this;
}

}  // namespace xbuffer
