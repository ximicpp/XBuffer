// Prototype N: a map whose records do not move, made of the containers of the rewrite, so records keep the native syntax.
//
// The keys lie side by side in ascending order, places[i] tells which record belongs to keys[i]. Records come and go, but
// none moves for another: inserting and erasing shift keys and 4-byte places. places is a permutation of all records; those
// behind the last key are free ones. While the records are in the order of the keys and none is free, as after filling in
// ascending keys, places is empty. A reference to a value ends only when `values` gets a new block, or with its own entry.
//
// Meant for values that have containers in them, whose offsets a move has to change. For others XMap is as fast or faster.
#pragma once

#include <xbuffer/xbuffer.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace explore {

template <class K, class V>
struct StableMap {
    xbuffer::XVector<K> keys;
    xbuffer::XVector<std::uint32_t> places;
    xbuffer::XVector<V> values;

    template <class Value>
    struct Pair {
        const K& first;
        Value& second;
        Pair* operator->() { return this; }
    };
    template <class Value>
    struct Iterator {
        const K* key;
        const K* keys;
        const std::uint32_t* places;   // null: in order
        Value* values;
        Pair<Value> operator*() const {
            const std::size_t i = static_cast<std::size_t>(key - keys);
            return {*key, values[places == nullptr ? i : places[i]]};
        }
        Pair<Value> operator->() const { return **this; }
        Iterator& operator++() {
            ++key;
            return *this;
        }
        bool operator==(const Iterator& other) const { return key == other.key; }
    };

    std::uint32_t size() const { return keys.size(); }
    const std::uint32_t* order() const { return places.empty() ? nullptr : places.data(); }
    std::uint32_t place_of(std::uint32_t index) const { return places.empty() ? index : places[index]; }
    auto begin() { return Iterator<V>{keys.data(), keys.data(), order(), values.data()}; }
    auto begin() const { return Iterator<const V>{keys.data(), keys.data(), order(), values.data()}; }
    auto end() { return Iterator<V>{keys.data() + keys.size(), nullptr, nullptr, nullptr}; }
    auto end() const { return Iterator<const V>{keys.data() + keys.size(), nullptr, nullptr, nullptr}; }
    void reserve(std::size_t count) {
        keys.reserve(count);
        values.reserve(count);
    }
    std::uint32_t lower_bound(K key) const {
        const K* first = keys.data();
        for (std::uint32_t n = keys.size(); n > 1;) {
            const std::uint32_t half = n / 2;
            first += xbuffer::image::value_if(first[half - 1] < key, half);   // without a branch, as in XMap
            n -= half;
        }
        const std::uint32_t index = static_cast<std::uint32_t>(first - keys.data());
        return index + (index != keys.size() && *first < key);
    }
    V* find(K key) {
        const std::uint32_t i = lower_bound(key);
        return i != keys.size() && keys[i] == key ? &values[place_of(i)] : nullptr;
    }
    V& operator[](K key) {
        const std::uint32_t count = keys.size();
        if ((count == 0 || keys[count - 1] < key) && places.empty()) {
            keys.push_back(key);
            return values.emplace_back();
        }
        const std::uint32_t i = lower_bound(key);
        if (i != count && keys[i] == key) {
            return values[place_of(i)];
        }
        name_places();
        if (values.size() == count) {
            values.emplace_back();
            places.push_back(count);
        }
        std::uint32_t* const all = places.data();
        const std::uint32_t place = all[count];
        std::memmove(all + i + 1, all + i, std::size_t{count - i} * sizeof(*all));
        all[i] = place;
        keys.insert(keys.begin() + i, key);
        return values[place];
    }
    void name_places() {
        if (places.empty() && !values.empty()) {
            places.resize(values.size());
            for (std::uint32_t i = 0; i != values.size(); ++i) {
                places[i] = i;
            }
        }
    }
    bool erase(K key) {
        const std::uint32_t i = lower_bound(key);
        if (i == keys.size() || keys[i] != key) {
            return false;
        }
        name_places();
        std::uint32_t* const all = places.data();
        const std::uint32_t place = all[i], last = keys.size() - 1;
        std::byte* const value = xbuffer::image::bytes_at(&values[place]);
        xbuffer::image::release_below_one<xbuffer::image::elements_of<xbuffer::XVector<V>>()>(value);
        std::memset(value, 0, sizeof(V));
        std::memmove(all + i, all + i + 1, std::size_t{last - i} * sizeof(*all));
        all[last] = place;
        keys.erase(keys.begin() + i);
        return true;
    }
};

}  // namespace explore
