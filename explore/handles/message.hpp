// Message<Root>: the operations of the prototypes, on top of offsets.hpp or, with MIM_SLOTS, slots.hpp.
//
// References and ranges are valid until their own container gets a new block, and all of them until the message is sent,
// packed or received into. With MIM_SPLICE every change of a size ends all of them.
#pragma once
#ifdef MIM_SLOTS
#include "slots.hpp"
#else
#include "offsets.hpp"
#endif

namespace mim {

template <class Root>
class Message : Core {
public:
    explicit Message(u32 room = 256, u64 type = sizeof(Root)) : Core(type, sizeof(Root), Tables<Root>::table) { start(room); }

    MIM_INLINE Root& root() { return *reinterpret_cast<Root*>(mBase + sizeof(Header)); }
    MIM_INLINE const Root& root() const { return *reinterpret_cast<const Root*>(mBase + sizeof(Header)); }

    // ------------------------------------------------ reading

    template <class T>
    MIM_INLINE Range<T> operator[](const List<T>& list) {
        return {reinterpret_cast<T*>(data(list)), size(list, sizeof(T))};
    }
    template <class T>
    MIM_INLINE Range<const T> operator[](const List<T>& list) const {
        return {reinterpret_cast<const T*>(data(list)), size(list, sizeof(T))};
    }
    MIM_INLINE std::string_view operator[](const Text& t) const { return text(t); }

    // ------------------------------------------------ changing

    template <class T>
    MIM_INLINE T& add(List<T>& list) {
        auto&& h = named(list);
        const u32 n = size(h, sizeof(T));
        T* const to = reinterpret_cast<T*>(room_for_one(h, sizeof(T)));
        set_size(h, sizeof(T), n + 1);
        return *new (to + n) T{};
    }
    template <class T>
    MIM_INLINE void add(List<T>& list, const T& value) {
        auto&& h = named(list);
        const u32 n = size(h, sizeof(T));
        reinterpret_cast<T*>(room_for_one(h, sizeof(T)))[n] = value;
        set_size(h, sizeof(T), n + 1);
    }
    template <class T>
    void append(List<T>& list, const T* from, u32 count) {
        auto&& h = named(list);
        const u32 n = size(h, sizeof(T));
        std::memcpy(room_for(h, sizeof(T), n + count) + std::size_t{n} * sizeof(T), from, count * sizeof(T));
        set_size(h, sizeof(T), n + count);
    }
    template <class T>
    MIM_INLINE void pop(List<T>& list) {
        auto&& h = named(list);
        const u32 n = size(h, sizeof(T)) - 1;
        release_below<Tables<T>::table>(data(h) + std::size_t{n} * sizeof(T));
        shrink(h, sizeof(T), n);
    }
    template <class T>
    MIM_INLINE T& insert(List<T>& list, u32 index) {
        auto&& h = named(list);
        const u32 n = size(h, sizeof(T));
        T* const to = reinterpret_cast<T*>(room_for_one(h, sizeof(T)));
        std::memmove(static_cast<void*>(to + index + 1), to + index, (n - index) * sizeof(T));
        set_size(h, sizeof(T), n + 1);
        return *new (to + index) T{};
    }
    template <class T>
    MIM_INLINE void erase(List<T>& list, u32 index) {
        auto&& h = named(list);
        const u32 n = size(h, sizeof(T)) - 1;
        release_below<Tables<T>::table>(data(h) + std::size_t{index} * sizeof(T));
        T* const from = reinterpret_cast<T*>(data(h));
        std::memmove(static_cast<void*>(from + index), from + index + 1, (n - index) * sizeof(T));
        shrink(h, sizeof(T), n);
    }
    template <class T>
    void clear(List<T>& list) {
        auto&& h = named(list);
        if constexpr (Tables<T>::count != 0) {
            for (u32 i = 0, n = size(h, sizeof(T)); i != n; ++i) {
                release_below<Tables<T>::table>(data(h) + std::size_t{i} * sizeof(T));
            }
        }
        shrink(h, sizeof(T), 0);
    }
    template <class T>
    void reserve(List<T>& list, u32 count) {
#ifndef MIM_SPLICE
        auto&& h = named(list);
        static_cast<void>(room_for(h, sizeof(T), count));
#else
        static_cast<void>(list), static_cast<void>(count);
#endif
    }
    MIM_INLINE void set(Text& t, std::string_view s) {
        auto&& h = named(t);
        set_text(h, s);
    }

    // Maps with numbers as keys.
    template <class K, class V>
    MIM_INLINE u32 lower_bound(const Map<K, V>& map, K key) const {
        const auto all = (*this)[map];
        const Entry<K, V>* first = all.first;
        for (std::size_t n = all.count; n > 1;) {
            const std::size_t half = n / 2;
            first += half * static_cast<std::size_t>(first[half - 1].first < key);
            n -= half;
        }
        const u32 index = static_cast<u32>(first - all.first);
        return index + (index != all.count && first->first < key);
    }
    template <class K, class V>
    MIM_INLINE V* find(Map<K, V>& map, K key) {
        const u32 i = lower_bound(map, key);
        const auto all = (*this)[map];
        return i != all.count && all[i].first == key ? &all[i].second : nullptr;
    }
    template <class K, class V>
    MIM_INLINE V& entry(Map<K, V>& map, K key) {
        const auto all = (*this)[map];
        const u32 n = static_cast<u32>(all.count);
        const u32 i = n == 0 || all[n - 1].first < key ? n : lower_bound(map, key);
        if (i == n || all[i].first != key) {
            Entry<K, V>& e = insert(map, i);
            e.first = key;
            return e.second;
        }
        return all[i].second;
    }
    template <class K, class V>
    MIM_INLINE void erase_key(Map<K, V>& map, K key) {
        const u32 i = lower_bound(map, key);
        const auto all = (*this)[map];
        if (i != all.count && all[i].first == key) {
            erase(map, i);
        }
    }

    // ------------------------------------------------ messages

    void clear() { start(mRoom); }
    MIM_INLINE std::string_view bytes() {   // the memory itself
        settle();
        return {reinterpret_cast<const char*>(mBase), mEnd};
    }
    void send(std::string& out) { out.assign(bytes()); }
    void pack(std::string& out) const {
        if (out.size() < std::size_t{mEnd} + SLACK) {
            out.resize(mEnd + SLACK);
        }
        out.resize(pack_to(reinterpret_cast<Bytes>(out.data())));
    }
    bool load(std::string_view message) {
        const Header h = message.size() < mRootEnd ? Header{} : mim::load<Header>(message.data());
        if (h.mark != MARK || h.used != message.size() || h.type != mType) {
            return false;
        }
        receive(reinterpret_cast<const std::byte*>(message.data()), h.used);
        return true;
    }
    bool load_checked(std::string_view message) {
        return is_compact(reinterpret_cast<const std::byte*>(message.data()), message.size()) && load(message);
    }
};

}  // namespace mim
