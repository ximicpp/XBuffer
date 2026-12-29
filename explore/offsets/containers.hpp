// What message[field] gives: a text, a list or a map to work with, like those of the standard library. It is two addresses,
// that of the message and that of the handle, and is meant for one expression or one loop.
//
// A reference to an element ends when its own container grows or shrinks before it, and all of them end with
// message.bytes(). References to the values of a map with large values stay when other keys come and go, until it grows.
#pragma once

#include "space.hpp"

#include <initializer_list>
#include <span>
#include <string_view>

namespace off {

template <class T>
void give_content(Space& space, T& record);   // walk.hpp: the blocks of the containers in it

// ---------------------------------------------------------------- texts

class TextOf {
public:
    OFF_INLINE TextOf(Space& space, Text& text) : mSpace(&space), mText(&text) {}

    OFF_INLINE const TextOf& operator=(std::string_view s) const {
        mSpace->set_text(*mText, s);
        return *this;
    }
    OFF_INLINE const TextOf& operator=(const char* s) const { return *this = std::string_view(s); }
    OFF_INLINE const TextOf& operator=(const TextOf& other) const { return *this = other.view(); }
    TextOf(const TextOf&) = default;

    void append(std::string_view s) const {
        const std::string_view old = view();
        const u32 before = static_cast<u32>(old.size());
        const u64 all = u64{before} + s.size();
        if (all <= IN_PLACE) {
            char both[IN_PLACE + 1];
            std::memcpy(both, old.data(), before);
            std::memcpy(both + before, s.data(), s.size());
            *this = std::string_view(both, all);
            return;
        }
        if (mText->in_place()) {   // from the handle to a block
            const Text short_one = std::move(*mText);
            const Bytes to = mSpace->grow(*mText, 1, all + all / 2);
            std::memcpy(to, mSpace->text(short_one).data(), before);
            std::memcpy(to + before, s.data(), s.size());
        } else {
            const u64 room = !mText->in_block() ? 0 : mText->roomy() ? u32{Space::room_of(mSpace->data(*mText)).capacity} : before;
            Bytes to = mText->in_block() ? mSpace->data(*mText) : nullptr;
            if (all > room) {
                to = mSpace->grow(*mText, 1, std::max(all, all + all / 2));
            }
            std::memcpy(to + before, s.data(), s.size());
        }
        mText->size = static_cast<u32>(all);
    }
    OFF_INLINE std::string_view view() const { return mSpace->text(*mText); }
    OFF_INLINE operator std::string_view() const { return view(); }
    OFF_INLINE std::size_t size() const { return view().size(); }
    OFF_INLINE bool empty() const { return size() == 0; }
    OFF_INLINE void clear() const { *this = std::string_view(); }
    friend bool operator==(const TextOf& a, std::string_view b) { return a.view() == b; }

private:
    Space* mSpace;
    Text* mText;
};

// ---------------------------------------------------------------- lists

template <class T>
class ListOf {
    static constexpr u32 STRIDE = sizeof(T);

public:
    using value_type = T;

    OFF_INLINE ListOf(Space& space, List<T>& list) : mSpace(&space), mList(&list) {}

    OFF_INLINE std::size_t size() const { return mList->size; }
    OFF_INLINE bool empty() const { return mList->size == 0; }
    OFF_INLINE T* data() const { return reinterpret_cast<T*>(mSpace->data(*mList)); }
    OFF_INLINE T* begin() const { return data(); }
    OFF_INLINE T* end() const { return data() + size(); }
    OFF_INLINE T& operator[](std::size_t i) const { return data()[i]; }
    OFF_INLINE T& front() const { return data()[0]; }
    OFF_INLINE T& back() const { return data()[size() - 1]; }
    OFF_INLINE operator std::span<T>() const { return {data(), size()}; }

    template <class... A>
    OFF_INLINE T& emplace_back(A&&... a) const {
        if constexpr (sizeof...(A) != 0) {
            return push_back(T{std::forward<A>(a)...});   // made first, because `a` may be a part of this list
        } else {
            List<T>& list = *mList;
            const Bytes to = mSpace->room_near(list);
            if (to == nullptr) [[unlikely]] {
                return push_slow(*mSpace, list, T{});
            }
            const u32 n = list.size;
            T& made = *new (reinterpret_cast<T*>(to) + n) T{};
            list.size = n + 1;
            return made;
        }
    }
    // Takes the content of its containers along.
    OFF_INLINE T& push_back(T value) const {
        // The slow way does not come back into the fast one: then a loop keeps what it knows in registers.
        List<T>& list = *mList;
        const Bytes to = mSpace->room_near(list);
        if (to == nullptr) [[unlikely]] {
            return push_slow(*mSpace, list, std::move(value));
        }
        const u32 n = list.size;
        T& made = *new (reinterpret_cast<T*>(to) + n) T(std::move(value));
        list.size = n + 1;
        return made;
    }
    T& insert(const T* where, T value) const {
        const std::size_t i = static_cast<std::size_t>(where - data());
        const u32 n = mList->size;
        T* const to = reinterpret_cast<T*>(mSpace->room_for_one(*mList, STRIDE)) + i;
        std::memmove(static_cast<void*>(to + 1), to, (n - i) * STRIDE);
        mList->size = n + 1;
        return *new (to) T(std::move(value));
    }
    OFF_INLINE void pop_back() const {
        const u32 n = mList->size - 1;
        if constexpr (Type<T>::holds) {
            give_content(*mSpace, data()[n]);
        }
        mSpace->shrink(*mList, STRIDE, n);
    }
    void erase(const T* where) const { erase(where, where + 1); }
    void erase(const T* first, const T* last) const {
        T* const all = data();
        T* const to = all + (first - all);
        const u32 gone = static_cast<u32>(last - first);
        if constexpr (Type<T>::holds) {
            for (T* x = to; x != to + gone; ++x) {
                give_content(*mSpace, *x);
            }
        }
        std::memmove(static_cast<void*>(to), last, static_cast<std::size_t>(all + size() - last) * STRIDE);
        mSpace->shrink(*mList, STRIDE, mList->size - gone);
    }
    template <class F>
    std::size_t erase_if(F f) const {
        T* const all = data();
        const u32 n = mList->size;
        u32 kept = 0;
        for (u32 i = 0; i != n; ++i) {
            if (!f(std::as_const(all[i]))) {
                if (kept != i) {
                    std::memcpy(static_cast<void*>(all + kept), all + i, STRIDE);
                }
                ++kept;
            } else if constexpr (Type<T>::holds) {
                give_content(*mSpace, all[i]);
            }
        }
        if (kept != n) {
            mSpace->shrink(*mList, STRIDE, kept);
        }
        return n - kept;
    }
    // Takes one out, with the content of its containers.
    T extract(const T* where) const {
        T* const x = data() + (where - data());
        T taken = std::move(*x);
        std::memmove(static_cast<void*>(x), x + 1, static_cast<std::size_t>(end() - (x + 1)) * STRIDE);
        mSpace->shrink(*mList, STRIDE, mList->size - 1);
        return taken;
    }
    void clear() const {
        if constexpr (Type<T>::holds) {
            for (T& x : *this) {
                give_content(*mSpace, x);
            }
        }
        if (mList->in_block()) {
            mSpace->shrink(*mList, STRIDE, 0);
        }
    }
    void reserve(std::size_t count) const { static_cast<void>(mSpace->room_for(*mList, STRIDE, count)); }
    void resize(std::size_t count) const {
        const u32 n = mList->size;
        if (count > n) {
            T* const to = reinterpret_cast<T*>(mSpace->room_for(*mList, STRIDE, count));
            if constexpr (std::is_arithmetic_v<T>) {
                std::memset(static_cast<void*>(to + n), 0, (count - n) * STRIDE);
            } else {
                for (std::size_t i = n; i != count; ++i) {
                    new (to + i) T{};
                }
            }
            mList->size = static_cast<u32>(count);
        } else if (count != n) {
            if constexpr (Type<T>::holds) {
                for (T* x = data() + count; x != data() + n; ++x) {
                    give_content(*mSpace, *x);
                }
            }
            mSpace->shrink(*mList, STRIDE, static_cast<u32>(count));
        }
    }
    void append(std::span<const T> values) const
        requires(!Type<T>::holds)
    {
        const u32 n = mList->size;
        const u64 all = u64{n} + values.size();
        if (values.empty()) {
            return;
        }
        Bytes to = mList->in_block() ? mSpace->data(*mList) : nullptr;
        if (!mList->roomy() || all > Space::room_of(to).capacity) {
            to = mSpace->grow(*mList, STRIDE, std::max(all, Space::grown(n * STRIDE, !mList->roomy()) / STRIDE));
        }
        std::memcpy(to + std::size_t{n} * STRIDE, values.data(), values.size() * STRIDE);
        mList->size = static_cast<u32>(all);
    }
    void assign(std::span<const T> values) const
        requires(!Type<T>::holds)
    {
        if (values.empty()) {
            return clear();
        }
        const Bytes to = mSpace->room_for(*mList, STRIDE, values.size());
        std::memcpy(to, values.data(), values.size() * STRIDE);
        if (values.size() < mList->size) {
            mSpace->shrink(*mList, STRIDE, static_cast<u32>(values.size()));
        }
        mList->size = static_cast<u32>(values.size());
    }

private:
    OFF_NOINLINE static T& push_slow(Space& space, List<T>& list, T value) {
        const u32 n = list.size;
        T& made = *new (reinterpret_cast<T*>(space.room_for_one_slow(list, STRIDE)) + n) T(std::move(value));
        list.size = n + 1;
        return made;
    }
    Space* mSpace;
    List<T>* mList;
};

// ---------------------------------------------------------------- maps

// How the block of a map is divided. `n` is the capacity, or, in a block without room, the size.
struct MapForm {
    u32 key, value;    // their bytes
    bool stays;        // the values do not move, and the places are needed

    constexpr u64 places(u64 n) const { return round_up(n * key); }
    constexpr u64 values(u64 n, bool roomy) const { return places(n) + (roomy && stays ? round_up(n * 4) : 0); }
    constexpr u64 bytes(u64 n, bool roomy) const { return values(n, roomy) + round_up(n * value); }
};
template <class K, class V>
inline constexpr MapForm MAP_FORM{sizeof(K), sizeof(V), Type<V>::holds || (sizeof(V) > 32)};

// One copy of the code for all types: another block with room for `capacity` entries, those of `h` in it. A text or a list
// does this in Space::grow().
struct MapBlocks {
    template <class S>
    OFF_NOINLINE static void grow(S& space, Handle& h, const MapForm& form, u64 capacity) {
        const u64 all = form.bytes(capacity, true) + sizeof(Room);
        if (all > LARGEST) {
            fail("a message is at most 2 GB");
        }
        const u32 offset = space.take(static_cast<u32>(all));
        const Bytes to = space.at(offset) + sizeof(Room);
        new (to - sizeof(Room)) Room{static_cast<u32>(capacity), 0};
        const u32 n = h.size;
        if (h.in_block()) {
            const Bytes from = space.data(h);
            const bool roomy = h.roomy();
            const u32 before = roomy ? u32{S::room_of(from).capacity} : n;
            std::memcpy(to, from, std::size_t{n} * form.key);
            Bytes value = to + form.values(capacity, true);
            const std::byte* const values = from + form.values(before, roomy);
            if (!form.stays || !roomy || (S::room_of(from).free & 1) == 0) {
                std::memcpy(value, values, std::size_t{n} * form.value);
            } else {   // from now on in the order of the keys
                const std::byte* const places = from + form.places(before);
                for (u32 i = 0; i != n; ++i, value += form.value) {
                    std::memcpy(value, values + load<u32>(places + std::size_t{i} * 4), form.value);
                }
            }
            give(space, h, form);
        }
        h.at = offset + static_cast<u32>(sizeof(Room));
    }
    template <class S>
    static void give(S& space, const Handle& h, const MapForm& form) {
        if (h.roomy()) {
            const u32 capacity = S::room_of(space.data(h)).capacity;
            space.give(h.block() - static_cast<u32>(sizeof(Room)), static_cast<u32>(form.bytes(capacity, true) + sizeof(Room)));
        } else {
            space.give(h.block(), static_cast<u32>(form.bytes(h.size, false)));
        }
    }
};

// The places of the parts of a map that has a block.
template <class K, class V>
struct MapParts {
    static constexpr MapForm FORM = MAP_FORM<K, V>;
    K* keys = nullptr;
    Own* places = nullptr;   // null: the values lie in the order of the keys
    V* values = nullptr;

    MapParts() = default;
    // `free` of a block with room: 0 while the values lie in the order of the keys, and the places are not used.
    OFF_INLINE MapParts(Bytes data, u32 capacity, bool roomy, u32 free)
        : keys(reinterpret_cast<K*>(data)),
          places(FORM.stays && (free & 1) != 0 ? reinterpret_cast<Own*>(data + FORM.places(capacity)) : nullptr),
          values(reinterpret_cast<V*>(data + FORM.values(capacity, roomy))) {}
    OFF_INLINE V& value(u32 i) const {
        if constexpr (FORM.stays) {
            // Of the place in bytes, so that a walk does not have to multiply.
            const std::size_t there = places != nullptr ? std::size_t{places[i]} : std::size_t{i} * sizeof(V);
            return *reinterpret_cast<V*>(reinterpret_cast<Bytes>(values) + there);
        } else {
            return values[i];
        }
    }
};

template <class K>
struct Asked {   // what a program gives as a key
    using Key = K;
};
template <>
struct Asked<Text> {
    using Key = std::string_view;
};

// Goes through the entries in the order of the keys: for (auto [key, value] : message[map]).
template <class K, class V, class Reader>
class Entries {
    using Key = typename Asked<K>::Key;
    static constexpr bool TEXT = std::is_same_v<K, Text>;

public:
    struct Entry {
        Key key;
        V& value;
    };
    // Counts keys. While the values lie in the order of the keys it goes along them, else along the places.
    class Iterator {
        using Value = std::remove_const_t<V>;

    public:
        OFF_INLINE Iterator(const Entries* of, u32 i)
            : mKey(of->mParts.keys + i), mValues(reinterpret_cast<Bytes>(of->mParts.values)),
              mAlong(of->mParts.places != nullptr ? reinterpret_cast<Bytes>(of->mParts.places + i) : mValues + std::size_t{i} * sizeof(Value)),
              mReader(of->mReader), mStep(of->mParts.places != nullptr ? 4 : sizeof(Value)), mPlaced(of->mParts.places != nullptr) {}
        OFF_INLINE Entry operator*() const {
            if constexpr (TEXT) {
                return {(*mReader)[std::as_const(*mKey)], value()};
            } else {
                return {*mKey, value()};
            }
        }
        OFF_INLINE Iterator& operator++() {
            ++mKey;
            mAlong += mStep;
            return *this;
        }
        OFF_INLINE bool operator==(const Iterator& other) const { return mKey == other.mKey; }

    private:
        OFF_INLINE V& value() const {
            if constexpr (MapParts<K, Value>::FORM.stays) {
                return *reinterpret_cast<V*>(mPlaced ? mValues + load<u32>(mAlong) : mAlong);
            } else {
                return *reinterpret_cast<V*>(mAlong);
            }
        }

        const K* mKey;
        Bytes mValues;
        Bytes mAlong;
        const Reader* mReader;
        std::size_t mStep;
        bool mPlaced;
    };

    // Not `fine`: as if it were empty.
    OFF_INLINE Entries(const Reader& reader, const Map<K, std::remove_const_t<V>>& map, bool fine = true)
        : mReader(&reader), mSize(fine && map.in_block() ? u32{map.size} : 0) {
        if (fine && map.in_block()) {
            const Bytes data = reader.data(map);
            const bool roomy = map.roomy();
            mParts = {data, roomy ? u32{reinterpret_cast<Room*>(data)[-1].capacity} : mSize, roomy, roomy ? u32{reinterpret_cast<Room*>(data)[-1].free} : 0};
        }
    }
    OFF_INLINE std::size_t size() const { return mSize; }
    OFF_INLINE bool empty() const { return mSize == 0; }
    OFF_INLINE Iterator begin() const { return {this, 0}; }
    OFF_INLINE Iterator end() const { return {this, mSize}; }
    OFF_INLINE Entry front() const { return *begin(); }
    OFF_INLINE V* find(const Key& key) const {   // null if it is not there
        const Place p = search(key);
        return p.found ? &mParts.value(p.at) : nullptr;
    }
    OFF_INLINE bool contains(const Key& key) const { return search(key).found; }

    // The entry with the key, or the place for a new one.
    struct Place {
        u32 at;
        bool found;
    };
    OFF_INLINE Place search(const Key& key) const {
        if (mSize == 0) {
            return {0, false};
        }
        const Order order(*mReader, key);
        // The last key that is not above the wanted one, or the first key. Without a branch that a processor would have to
        // guess: the first step makes the number of keys that are left a power of two, the others halve it.
        const K* at = mParts.keys;
        u32 step = u32{1} << (31 ^ static_cast<u32>(std::countl_zero((mSize - 1) | 1u)));
        at = choose(order.not_above(at[mSize - step]), at + (mSize - step), at);
        while (step != 1) {
            step /= 2;
            at = choose(order.not_above(at[step]), at + step, at);
        }
        const int last = order(*at);
        return {static_cast<u32>(at - mParts.keys) + (last < 0), last == 0};
    }

    OFF_INLINE const MapParts<K, std::remove_const_t<V>>& parts() const { return mParts; }

private:
    // One of two places by a conditional move.
    OFF_INLINE static const K* choose(bool first, const K* a, const K* b) {
#if defined(__clang__)
        return __builtin_unpredictable(first) ? a : b;
#else
        return __builtin_expect_with_probability(first, 1, 0.5) ? a : b;
#endif
    }
    // Compares stored keys with a wanted one: below 0, 0 or above 0.
    struct Order {
        const Reader& reader;
        const Key key;
        const u64 start;   // of a text: its first 8 characters as a number, which decide most comparisons

        OFF_INLINE Order(const Reader& r, const Key& k) : reader(r), key(k), start(start_of(k)) {}
        OFF_INLINE bool not_above(const K& stored) const {
            if constexpr (TEXT) {
                return (*this)(stored) <= 0;
            } else {
                return stored <= key;
            }
        }
        OFF_INLINE int operator()(const K& stored) const {
            if constexpr (TEXT) {
                const std::string_view s = reader[stored];
                const u64 word = load<u64>(s.data()) & (stored.in_place() ? ~u64{0} >> 8 : ~u64{0});
                const u64 x = __builtin_bswap64(word);
                return x != start ? (x > start) - (x < start) : compare_rest(s, key);
            } else {
                return (stored > key) - (stored < key);
            }
        }
        OFF_INLINE static u64 start_of(const Key& k) {
            if constexpr (TEXT) {
                u64 word = 0;
                if (k.size() >= 8) [[likely]] {
                    word = load<u64>(k.data());
                } else {
                    std::memcpy(&word, k.data(), k.size());
                }
                return __builtin_bswap64(word);
            } else {
                return 0;
            }
        }
        // Both start with the same 8 characters, or are shorter.
        OFF_INLINE static int compare_rest(std::string_view a, std::string_view b) {
            const std::size_t common = std::min(a.size(), b.size());
            if (common > 8) {
                for (std::size_t at = std::min<std::size_t>(8, common - 8);; at = std::min(at + 8, common - 8)) {
                    const u64 x = load<u64>(a.data() + at);
                    const u64 y = load<u64>(b.data() + at);
                    if (x != y) {
                        return __builtin_bswap64(x) < __builtin_bswap64(y) ? -1 : 1;
                    }
                    if (at == common - 8) {
                        break;
                    }
                }
            }
            return (a.size() > b.size()) - (a.size() < b.size());
        }
    };

    const Reader* mReader;
    MapParts<K, std::remove_const_t<V>> mParts;
    u32 mSize;
};

template <class K, class V>
class MapOf {
    static constexpr MapForm FORM = MAP_FORM<K, V>;
    static constexpr bool TEXT = std::is_same_v<K, Text>;
    using All = Entries<K, V, Space>;

public:
    using Key = typename Asked<K>::Key;

    OFF_INLINE MapOf(Space& space, Map<K, V>& map) : mSpace(&space), mMap(&map) {}

    OFF_INLINE std::size_t size() const { return mMap->size; }
    OFF_INLINE bool empty() const { return mMap->size == 0; }
    OFF_INLINE auto begin() const { return all().begin(); }
    OFF_INLINE auto end() const { return all().end(); }
    OFF_INLINE auto front() const { return all().front(); }
    OFF_INLINE V* find(const Key& key) const { return all().find(key); }
    OFF_INLINE bool contains(const Key& key) const { return all().contains(key); }

    // The value of the key; a new one if it is not there.
    OFF_INLINE V& operator[](Key key) const {   // a copy, because it may be a part of this map
        Map<K, V>& map = *mMap;
        const u32 n = map.size;
        if constexpr (!TEXT) {   // keys that come in their order go to the end
            if (const Bytes data = mSpace->room_near(map); data != nullptr) [[likely]] {
                const Room& room = Space::room_of(data);
                K* const keys = reinterpret_cast<K*>(data);
                if ((n == 0 || keys[n - 1] < key) && room.free == 0) {
                    V* const values = reinterpret_cast<V*>(data + FORM.values(room.capacity, true));
                    keys[n] = key;
                    map.size = n + 1;
                    return *new (values + n) V{};
                }
            }
        }
        const All entries = all();
        const auto place = entries.search(key);
        return place.found ? entries.parts().value(place.at) : add(*mSpace, map, place.at, key);
    }
    OFF_INLINE bool erase(const Key& key) const {
        const auto place = all().search(key);
        if (place.found) {
            remove(*mSpace, *mMap, place.at);
        }
        return place.found;
    }
    void clear() const {
        if (mMap->in_block()) {
            const All entries = all();
            for (u32 i = 0; i != mMap->size; ++i) {
                if constexpr (Type<V>::holds) {
                    give_content(*mSpace, entries.parts().value(i));
                }
                if constexpr (TEXT) {
                    give_content(*mSpace, entries.parts().keys[i]);
                }
            }
            if (mMap->roomy()) {
                Space::room_of(mSpace->data(*mMap)).free = 0;
                mMap->size = 0;
            } else {
                MapBlocks::give(*mSpace, *mMap, FORM);
                mMap->at = mMap->size = 0;
            }
        }
    }
    void reserve(std::size_t count) const {
        if (count > (mMap->roomy() ? u32{Space::room_of(mSpace->data(*mMap)).capacity} : u32{mMap->size})) {
            MapBlocks::grow(*mSpace, *mMap, FORM, count);
        }
    }

private:
    OFF_INLINE All all() const { return {*mSpace, *mMap}; }

    // From now on a key that comes or goes moves keys and places, and no value.
    static void use_places(Bytes data, Room& room, u32 n) {
        Own* const places = reinterpret_cast<Own*>(data + FORM.places(room.capacity));
        for (u32 i = 0; i != n; ++i) {
            places[i] = i * static_cast<u32>(sizeof(V));
        }
        room.free = 1;
    }
    OFF_NOINLINE static V& add(Space& space, Map<K, V>& map, u32 i, Key key) {
        const u32 n = map.size;
        if (!map.roomy() || n == Space::room_of(space.data(map)).capacity) {
            // Half as much again, because the entries are large; doubled if they are small.
            const u32 more = FORM.stays ? n / 2 : n;
            MapBlocks::grow(space, map, FORM, n + std::max(!map.roomy() && n > 16 ? n / 4 : more, 4u));
        }
        const Bytes data = space.data(map);
        Room& room = Space::room_of(data);
        if constexpr (FORM.stays) {
            if (room.free == 0 && i != n) {
                use_places(data, room, n);
            }
        }
        const MapParts<K, V> parts(data, room.capacity, true, room.free);
        std::memmove(static_cast<void*>(parts.keys + i + 1), parts.keys + i, (n - i) * sizeof(K));
        V* value = parts.values + i;
        if constexpr (FORM.stays) {
            if (parts.places != nullptr) {
                u32 place = n;
                if (room.free != 1) {
                    place = room.free / 2 - 1;
                    room.free = load<u32>(parts.values + place);
                }
                std::memmove(parts.places + i + 1, parts.places + i, (n - i) * 4);
                parts.places[i] = place * static_cast<u32>(sizeof(V));
                value = parts.values + place;
            }
        } else {
            std::memmove(static_cast<void*>(value + 1), value, (n - i) * sizeof(V));
        }
        map.size = n + 1;
        if constexpr (TEXT) {
            space.set_text(*new (parts.keys + i) Text{}, key);
        } else {
            parts.keys[i] = key;
        }
        return *new (value) V{};
    }
    OFF_NOINLINE static void remove(Space& space, Map<K, V>& map, u32 i) {
        const u32 n = map.size;
        if (!map.roomy()) {
            MapBlocks::grow(space, map, FORM, n);
        }
        const Bytes data = space.data(map);
        Room& room = Space::room_of(data);
        if constexpr (FORM.stays) {
            if (room.free == 0 && i != n - 1) {
                use_places(data, room, n);
            }
        }
        const MapParts<K, V> parts(data, room.capacity, true, room.free);
        V& value = parts.value(i);
        if constexpr (Type<V>::holds) {
            give_content(space, value);
        }
        if constexpr (TEXT) {
            give_content(space, parts.keys[i]);
        }
        std::memmove(static_cast<void*>(parts.keys + i), parts.keys + i + 1, (n - 1 - i) * sizeof(K));
        if constexpr (FORM.stays) {
            if (parts.places != nullptr) {
                store<u32>(&value, room.free);
                room.free = static_cast<u32>((parts.places[i] / sizeof(V) + 1) * 2 + 1);
                std::memmove(parts.places + i, parts.places + i + 1, (n - 1 - i) * 4);
            }
        } else {
            std::memmove(static_cast<void*>(&value), &value + 1, (n - 1 - i) * sizeof(V));
        }
        map.size = n - 1;
    }

    Space* mSpace;
    Map<K, V>* mMap;
};

// ---------------------------------------------------------------- message[field]

template <class T>
OFF_INLINE ListOf<T> Space::operator[](List<T>& list) {
    return {*this, mine(list)};
}
template <class K, class V>
OFF_INLINE MapOf<K, V> Space::operator[](Map<K, V>& map) {
    return {*this, mine(map)};
}
OFF_INLINE TextOf Space::operator[](Text& text) { return {*this, mine(text)}; }
template <class T>
OFF_INLINE auto Space::operator[](const List<T>& list) const {
    return std::span<const T>(reinterpret_cast<const T*>(data(list)), list.size);
}
template <class K, class V>
OFF_INLINE auto Space::operator[](const Map<K, V>& map) const {
    return Entries<K, const V, Space>(*this, map);
}
OFF_INLINE std::string_view Space::operator[](const Text& t) const { return text(t); }

}  // namespace off
