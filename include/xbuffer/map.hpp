// XMap: entries inside a buffer, in the order of their keys. An entry that comes or goes ends the references to the others.
// docs/rewrite/API.md, "Containers", has the rules that all four containers share.
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/keys.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/string.hpp>
#include <xbuffer/text.hpp>
#include <xbuffer/type.hpp>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <string_view>
#include <type_traits>
#include <utility>

namespace xbuffer {

class XWriter;   // of transact(): it saves what a change of the map overwrites

// Integers and enums are ordered by their number, strings by their bytes, records field by field.
//
// The entries lie one behind the other. Those with containers in their value stay where they are when others come and go, and
// then signposts tell their order, see Room in format.hpp.
template <class K, class V>
class XMap {
    static_assert(image::IS_KEY<K>,
                  "XMap: a key is an integer, an enum, an XString, or a record of integers and enums");

public:
    struct Entry {
        const K first;
        V second;
    };
    template <bool CONST>
    class Iterator;
    using key_type = K;
    using mapped_type = V;
    using value_type = Entry;
    using size_type = std::uint32_t;
    using difference_type = std::ptrdiff_t;
    using reference = Entry&;
    using const_reference = const Entry&;
    using iterator = Iterator<false>;
    using const_iterator = Iterator<true>;
    // Any text finds a string key.
    using key_argument = std::conditional_t<std::is_same_v<K, XString>, std::string_view, const K&>;

    constexpr XMap() noexcept = default;
    XMap& operator=(const XMap& other);

    V& operator[](key_argument key);  // the value of the key; a new entry with V{} if there is none
    iterator find(key_argument key) noexcept;  // end() if there is none
    const_iterator find(key_argument key) const noexcept;
    bool contains(key_argument key) const noexcept;
    bool erase(key_argument key) noexcept;       // was there an entry?
    iterator erase(const_iterator at) noexcept;  // the entry behind it

    iterator begin() noexcept;
    const_iterator begin() const noexcept;
    iterator end() noexcept;
    const_iterator end() const noexcept;

    std::uint32_t size() const noexcept;
    bool empty() const noexcept;
    void reserve(std::size_t count);
    void clear() noexcept;

private:
    friend class XWriter;
    XMap(const XMap&) noexcept = default;  // private: a container cannot leave its buffer

    static constexpr const image::Table& table() { return image::elements_of<XMap>(); }
    // An entry with more of them behind it does not move them when it comes, or when it goes. As many as lie in a few cache
    // lines do move: that is fast, and a map in order is faster to walk.
    static constexpr std::uint32_t FEW_TO_MOVE = 512 / sizeof(Entry), MANY_TO_MOVE = 128;

    static constexpr std::uint32_t signpost() { return table().signpost; }  // 0: the entries of this map are always in order
    bool has_signs() const noexcept;
    iterator at(std::uint32_t index) const noexcept;

    struct Place;
    Place search(key_argument key) const noexcept;
    static V& make_entry(std::byte* at, const void* key) noexcept;
    static void write_sign(std::byte* data, std::uint32_t index, std::uint32_t entry) noexcept;
    void write_signs() noexcept;
    V& find_or_insert(key_argument key);
    V& insert(std::uint32_t index, key_argument key);
    void erase_at(std::uint32_t index) noexcept;
    // Before one of the two: save(address, bytes) for all that it writes to the blocks that are there. A place can be named twice,
    // and one that does not change.
    template <class SAVE>
    void before_insert(std::uint32_t index, SAVE save) const;
    template <class SAVE>
    void before_erase(std::uint32_t index, SAVE save) const;
    std::uint32_t index_of(const_iterator at) const noexcept { return static_cast<std::uint32_t>(at - this->at(0)); }

    image::Head mHead;
};

// ---------------------------------------------------------------- access

// Entries by the order of their keys. Random access, but they need not lie in this order.
template <class K, class V>
template <bool CONST>
class XMap<K, V>::Iterator {
public:
    using iterator_category = std::random_access_iterator_tag;
    using value_type = Entry;
    using difference_type = std::ptrdiff_t;
    using reference = std::conditional_t<CONST, const Entry&, Entry&>;
    using pointer = std::conditional_t<CONST, const Entry*, Entry*>;

    Iterator() noexcept = default;
    XBUFFER_INLINE operator Iterator<true>() const noexcept
        requires(!CONST)
    {
        return {mStart, mPlace};
    }

    XBUFFER_INLINE reference operator*() const noexcept {
        if (at_sign()) {
            return *image::object_at<Entry>(image::place_at(mStart - 1) + image::entry_of(mPlace, signpost()));
        }
        return *image::object_at<Entry>(mPlace);
    }
    XBUFFER_INLINE pointer operator->() const noexcept { return &**this; }
    XBUFFER_INLINE reference operator[](difference_type n) const noexcept { return *(*this + n); }

    XBUFFER_INLINE Iterator& operator+=(difference_type n) noexcept {
        mPlace += n * stride();
        return *this;
    }
    XBUFFER_INLINE Iterator& operator-=(difference_type n) noexcept { return *this += -n; }
    XBUFFER_INLINE Iterator& operator++() noexcept {
        if (at_sign()) XBUFFER_SAME_IN_LOOP {
            mPlace -= signpost();
        } else {
            mPlace += sizeof(Entry);
        }
        return *this;
    }
    XBUFFER_INLINE Iterator& operator--() noexcept {
        if (at_sign()) XBUFFER_SAME_IN_LOOP {
            mPlace += signpost();
        } else {
            mPlace -= sizeof(Entry);
        }
        return *this;
    }
    XBUFFER_INLINE Iterator operator++(int) noexcept { return std::exchange(*this, *this + 1); }
    XBUFFER_INLINE Iterator operator--(int) noexcept { return std::exchange(*this, *this - 1); }
    XBUFFER_INLINE friend Iterator operator+(Iterator at, difference_type n) noexcept { return at += n; }
    XBUFFER_INLINE friend Iterator operator+(difference_type n, Iterator at) noexcept { return at += n; }
    XBUFFER_INLINE friend Iterator operator-(Iterator at, difference_type n) noexcept { return at -= n; }
    XBUFFER_INLINE friend difference_type operator-(const Iterator& a, const Iterator& b) noexcept {
        // Two constants to divide by: a division by stride() takes as long as half a search.
        const difference_type bytes = a.mPlace - b.mPlace;
        constexpr difference_type ENTRY = sizeof(Entry), SIGN = -std::max<difference_type>(signpost(), 1);
        return a.at_sign() ? bytes / SIGN : bytes / ENTRY;
    }
    XBUFFER_INLINE friend bool operator==(const Iterator& a, const Iterator& b) noexcept { return a.mPlace == b.mPlace; }
    XBUFFER_INLINE friend std::strong_ordering operator<=>(const Iterator& a, const Iterator& b) noexcept { return a - b <=> 0; }

private:
    friend class XMap;
    template <bool>
    friend class Iterator;
    XBUFFER_INLINE Iterator(std::uintptr_t start, std::byte* place) noexcept : mStart(start), mPlace(place) {}
    XBUFFER_INLINE bool at_sign() const noexcept { return signpost() != 0 && (mStart & 1) != 0; }
    XBUFFER_INLINE difference_type stride() const noexcept {
        // Not with ?: because GCC then writes `sbb reg, reg`, for which Intel processors wait until the old value of
        // that register is there: here it comes from the search before, and each search would wait for the last one.
        constexpr difference_type ENTRY = sizeof(Entry), SIGN = signpost();
        if constexpr (SIGN == 0) return ENTRY;
        return ENTRY - static_cast<difference_type>(mStart & 1) * (ENTRY + SIGN);
    }

    std::uintptr_t mStart = 0;    // the address of the first entry in the block, plus 1 if there are signposts
    std::byte* mPlace = nullptr;  // the entry, or its signpost
};

template <class K, class V>
XBUFFER_INLINE bool XMap<K, V>::has_signs() const noexcept {
    return signpost() != 0 && mHead.has_room() && image::has_signs_at(mHead.data());
}
template <class K, class V>
XBUFFER_INLINE auto XMap<K, V>::at(std::uint32_t index) const noexcept -> iterator {
    std::byte* const data = const_cast<std::byte*>(mHead.data());
    if (has_signs()) {
        return {image::address_of(data) + 1, image::signpost_at(data, index, signpost())};
    }
    return {image::address_of(data), data + std::size_t{index} * sizeof(Entry)};
}
// With signposts a walk reads the entries only when it has read those. The first ones are asked for at the same time; from
// there on the processor sees how it goes on.
template <class K, class V>
XBUFFER_INLINE auto XMap<K, V>::begin() noexcept -> iterator {
    const iterator first = at(0);
    if (first.at_sign()) {
        for (int line = 0; line != 8; ++line) {
            XBUFFER_PREFETCH(mHead.data() + 64 * line);
        }
    }
    return first;
}
template <class K, class V>
XBUFFER_INLINE auto XMap<K, V>::begin() const noexcept -> const_iterator {
    return const_cast<XMap*>(this)->begin();
}
template <class K, class V>
XBUFFER_INLINE auto XMap<K, V>::end() noexcept -> iterator {
    return at(mHead.size);
}
template <class K, class V>
XBUFFER_INLINE auto XMap<K, V>::end() const noexcept -> const_iterator {
    return at(mHead.size);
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

// The last entry that is not above a key, else the first one.
template <class K, class V>
struct XMap<K, V>::Place {
    iterator at;
    bool found;  // it has the key
    bool below;  // its key is below it: an entry with the key belongs behind this one, else in its place
};
template <class K, class V>
XBUFFER_INLINE auto XMap<K, V>::search(key_argument key) const noexcept -> Place {
    using namespace image;
    const std::uint32_t size = mHead.size;
    iterator at = this->at(0);
    if (size == 0) {
        return {at, false, false};
    }
    // The last comparison also tells whether it is the key.
    if constexpr (std::is_same_v<K, XString>) {
        // The first 8 characters decide most comparisons. Below 0, 0 or above 0:
        const std::uint64_t start = start_of(key);
        const auto order = [&](std::uint64_t first, const auto& entry) {
            return first != start ? (first > start) - (first < start) : compare_texts(text_at(entry()), key, sizeof(start));
        };
        const auto look = [&](const auto& order_at) -> Place {
            at.mPlace = last_not_above(at.mPlace, size, at.stride(), [&](const std::byte* place) { return order_at(place) <= 0; });
            const int last = order_at(at.mPlace);
            return {at, last == 0, last < 0};
        };
        if (at.at_sign()) {
            const std::byte* const data = mHead.data();
            return look([&](const std::byte* sign) {
                return order(first_highest(load<std::uint64_t>(sign)), [&] { return data + entry_of(sign, signpost()); });
            });
        }
        return look([&](const std::byte* entry) { return order(start_of(*object_at<Head>(entry)), [&] { return entry; }); });
    } else if constexpr (std::is_class_v<K>) {
        const auto order = [&](const std::byte* stored) {
            return compare_keys<Described<K>::type>(stored, bytes_at(&key));
        };
        at.mPlace = last_not_above(at.mPlace, size, at.stride(), [&](const std::byte* stored) { return order(stored) <= 0; });
        const int last = order(at.mPlace);
        return {at, last == 0, last < 0};
    } else {
        const K wanted = key;
        at.mPlace = last_not_above(at.mPlace, size, at.stride(), [&](const std::byte* stored) { return load<K>(stored) <= wanted; });
        const K last = load<K>(at.mPlace);
        return {at, last == wanted, last < wanted};
    }
}
template <class K, class V>
inline auto XMap<K, V>::find(key_argument key) const noexcept -> const_iterator {
    const Place place = search(key);
    return place.found ? place.at : end();
}
template <class K, class V>
inline auto XMap<K, V>::find(key_argument key) noexcept -> iterator {
    const Place place = search(key);
    return place.found ? place.at : end();
}
template <class K, class V>
inline bool XMap<K, V>::contains(key_argument key) const noexcept {
    return search(key).found;
}

// ---------------------------------------------------------------- a new entry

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
        if (has_signs()) {
            return find_or_insert(wanted);
        }
        if (size != 0 && !(object_at<Entry>(data + bytes)[-1].first < wanted)) {
            const Place place = search(wanted);
            if (place.found) [[likely]] {
                return place.at->second;
            }
            V& value = insert(index_of(place.at) + place.below, wanted);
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
    const Place place = search(key);
    if (place.found) {
        return place.at->second;
    }
    return insert(index_of(place.at) + place.below, key);
}
// The signpost of the entry that lies `entry` bytes behind the first one.
template <class K, class V>
XBUFFER_INLINE void XMap<K, V>::write_sign(std::byte* data, std::uint32_t index, std::uint32_t entry) noexcept {
    using namespace image;
    std::byte* const sign = signpost_at(data, index, signpost());
    if constexpr (std::is_same_v<K, XString>) {
        store(sign, load<std::uint64_t>(bytes_at(text_at(data + entry).data())));
    } else {
        std::memcpy(sign, data + entry, signpost() - 4);
    }
    set_entry(sign, signpost(), entry);
}
// Those of a map that is in order, to the place that its block has for them.
template <class K, class V>
XBUFFER_NOINLINE void XMap<K, V>::write_signs() noexcept {
    std::byte* const data = mHead.data();
    for (std::uint32_t i = 0; i != mHead.size; ++i) {
        write_sign(data, i, i * std::uint32_t{sizeof(Entry)});
    }
    image::set_room(data, image::room_at(data), image::front_at(data) | image::IN_USE);
}
template <class K, class V>
XBUFFER_NOINLINE V& XMap<K, V>::insert(std::uint32_t index, key_argument key) {
    using namespace image;
    const std::uint32_t size = mHead.size;
    const std::uint32_t capacity = mHead.in_block() ? capacity_of(mHead, mHead.data()) : 0;
    const bool had_signs = has_signs();
    const bool signs = signpost() != 0 && (had_signs || size - index > FEW_TO_MOVE);
    Outgrown old;   // the key can lie in it, or in an entry that moves
    if (size == capacity) {
        const std::uint64_t needed = std::max(std::uint64_t{size} + 1, std::uint64_t{table().first_count});
        static_cast<void>(grow(mHead, table(), needed, size, old, Need::must, signs));
    } else if (signs && front_at(mHead.data()) == 0) {
        static_cast<void>(grow(mHead, table(), capacity, size, old, Need::exact, signs));
    } else {
        leave_block(mHead, table(), old);
    }
    if (signs && !had_signs) {
        write_signs();
    }
    std::byte* const data = mHead.data();
    std::conditional_t<std::is_same_v<K, XString>, Head, K> copy;
    std::byte* text = nullptr;
    if constexpr (!std::is_same_v<K, XString>) {
        copy = key;
    } else if (key.size() <= INLINE_LENGTH) {
        copy = short_string(key);
    } else {
        text = new_text(scope_of(this), key);
        copy.size = static_cast<std::uint32_t>(key.size());
    }
    std::byte* const entry = data + std::size_t{signs ? size : index} * sizeof(Entry);
    if (!signs) {
        slide<elements_of<XMap>(), true>(entry, size - index, 1);
    }
    V& value = make_entry(entry, &copy);
    if (text != nullptr) {
        object_at<Head>(entry)->point(text, State::exact);
    }
    if constexpr (signpost() != 0) {
        if (signs) {
            std::byte* const last = signpost_at(data, size, signpost());
            std::memmove(last, last + signpost(), std::size_t{size - index} * signpost());
            write_sign(data, index, size * std::uint32_t{sizeof(Entry)});
        }
    }
    mHead.size = size + 1;
    return value;
}

template <class K, class V>
template <class SAVE>
void XMap<K, V>::before_insert(std::uint32_t index, SAVE save) const {
    using namespace image;
    const std::uint32_t size = mHead.size;
    save(&mHead, std::uint32_t{sizeof(mHead)});
    if (!mHead.in_block() || size == capacity_of(mHead, mHead.data())) {
        return;   // it gets another block
    }
    const std::byte* const data = mHead.data();
    if constexpr (signpost() != 0) {
        const bool had_signs = has_signs();
        if (had_signs || size - index > FEW_TO_MOVE) {
            if (front_at(data) != 0) {
                // The signposts from `index` on move by one. If there were none, all of them are written, and the Room says so.
                const std::uint32_t first = had_signs ? index : 0;
                save(signpost_at(data, size, signpost()),
                     (size + 1 - first) * signpost() + (had_signs ? 0 : std::uint32_t{sizeof(Room)}));
                save(data + std::size_t{size} * sizeof(Entry), std::uint32_t{sizeof(Entry)});
            }
            return;
        }
    }
    save(data + std::size_t{index} * sizeof(Entry), (size + 1 - index) * std::uint32_t{sizeof(Entry)});
}

// ---------------------------------------------------------------- an entry that goes

template <class K, class V>
XBUFFER_NOINLINE void XMap<K, V>::erase_at(std::uint32_t index) noexcept {
    using namespace image;
    constexpr const Table& TABLE = elements_of<XMap>();
    Outgrown old;
    if constexpr (signpost() != 0) {
        const std::uint32_t behind = mHead.size - 1 - index;
        if (!has_signs() && behind > FEW_TO_MOVE) {
            // A new block costs as much as moving half of the entries several times. Without memory for it they do move.
            Outgrown in_order;
            if ((mHead.has_room() && front_at(mHead.data()) != 0) ||
                (behind > MANY_TO_MOVE && grow(mHead, TABLE, mHead.size, mHead.size, in_order, Need::exact_wish, true))) {
                write_signs();
            }
        }
    }
    leave_block(mHead, TABLE, old);
    if constexpr (signpost() != 0) {
        if (has_signs()) {
            const std::uint32_t before = mHead.size;
            std::byte* const data = mHead.data();
            std::byte* const last = data + std::size_t{before - 1} * sizeof(Entry);
            const std::uint32_t gap = entry_of(signpost_at(data, index, signpost()), signpost());
            if (data + gap != last) {
                std::byte* moved;
                if constexpr (std::is_same_v<K, XString>) {
                    moved = search(text_at(last)).at.mPlace;
                } else {
                    moved = search(object_at<Entry>(last)->first).at.mPlace;
                }
                set_entry(moved, signpost(), gap);
                release_below_one<TABLE>(data + gap);
                slide<TABLE, false>(last, 1, before - 1 - gap / std::uint32_t{sizeof(Entry)});
            } else {
                release_below_one<TABLE>(last);
            }
            std::byte* const last_sign = signpost_at(data, before - 1, signpost());
            std::memmove(last_sign + signpost(), last_sign, std::size_t{before - 1 - index} * signpost());
            mHead.size = before - 1;
            if (gives_up_zeros(&mHead)) {
                std::memset(last, 0, sizeof(Entry));
                std::memset(last_sign, 0, signpost());
            }
            return after_removal(mHead, data, TABLE, before);
        }
    }
    erase_elements<TABLE>(mHead, index, 1);
}
template <class K, class V>
template <class SAVE>
void XMap<K, V>::before_erase(std::uint32_t index, SAVE save) const {
    using namespace image;
    const std::uint32_t size = mHead.size;
    const std::byte* const data = mHead.data();
    save(&mHead, std::uint32_t{sizeof(mHead)});
    if (mHead.has_room()) {
        save(data - sizeof(Room), std::uint32_t{sizeof(Room)});   // a block that is mostly empty gives back a part
    }
    if constexpr (signpost() != 0) {
        const bool had_signs = has_signs();
        if (had_signs || (size - 1 - index > FEW_TO_MOVE && mHead.has_room() && front_at(data) != 0)) {
            const std::byte* const last = data + std::size_t{size - 1} * sizeof(Entry);
            std::uint32_t first = 0;
            std::size_t gap = std::size_t{index} * sizeof(Entry);
            if (had_signs) {
                // Those from `index` on move by one, and that of the last entry gets the place of the gap.
                first = index;
                gap = entry_of(signpost_at(data, index, signpost()), signpost());
                if constexpr (std::is_same_v<K, XString>) {
                    save(search(text_at(last)).at.mPlace, signpost());
                } else {
                    save(search(object_at<Entry>(last)->first).at.mPlace, signpost());
                }
            }
            save(signpost_at(data, size - 1, signpost()), (size - first) * signpost());
            save(data + gap, std::uint32_t{sizeof(Entry)});
            save(last, std::uint32_t{sizeof(Entry)});
            return;
        }
    }
    save(data + std::size_t{index} * sizeof(Entry), (size - index) * std::uint32_t{sizeof(Entry)});
}
template <class K, class V>
bool XMap<K, V>::erase(key_argument key) noexcept {
    const Place place = search(key);
    if (place.found) {
        erase_at(index_of(place.at));
    }
    return place.found;
}
template <class K, class V>
auto XMap<K, V>::erase(const_iterator at) noexcept -> iterator {
    const std::uint32_t index = index_of(at);
    erase_at(index);
    return this->at(index);
}

// ---------------------------------------------------------------- all entries

template <class K, class V>
void XMap<K, V>::reserve(std::size_t count) {
    using namespace image;
    if constexpr (signpost() != 0) {
        if (count > FEW_TO_MOVE && count > (mHead.in_block() ? capacity_of(mHead, mHead.data()) : 0)) {
            Outgrown old;
            static_cast<void>(grow(mHead, table(), count, mHead.size, old, Need::exact, true));
            return;
        }
    }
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
