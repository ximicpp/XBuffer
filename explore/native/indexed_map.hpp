// Prototype I: a map that inserts and erases without moving the entries behind, made of the containers of the rewrite, so
// records keep the native syntax.
//
// Entries lie side by side in any order; places[i] tells which one is the i-th in the order of the keys. A new entry comes
// at the end, and the last one takes the place of an erased one. So a change moves 4-byte places and at most one entry.
// While the entries are in order, as in a packed message or after filling in ascending keys, places is empty and the map is
// the sorted array that XMap is.
//
// Meant for values that have containers in them, whose offsets a move has to change. For others XMap is as fast or faster.
#pragma once

#include <xbuffer/xbuffer.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace explore {

template <class K, class V>
struct IndexedEntry {
    K first;
    V second;
};

template <class K, class V>
struct IndexedMap {
    using Entry = IndexedEntry<K, V>;
    xbuffer::XVector<std::uint32_t> places;
    xbuffer::XVector<Entry> entries;

    template <class E>
    struct Iterator {
        E* entries;
        const std::uint32_t* places;   // null: in order
        std::uint32_t index;
        E& operator*() const { return entries[places == nullptr ? index : places[index]]; }
        E* operator->() const { return &**this; }
        Iterator& operator++() {
            ++index;
            return *this;
        }
        bool operator==(const Iterator& other) const { return index == other.index; }
    };

    std::uint32_t size() const { return entries.size(); }
    auto begin() { return Iterator<Entry>{entries.data(), order(), 0}; }
    auto begin() const { return Iterator<const Entry>{entries.data(), order(), 0}; }
    auto end() { return Iterator<Entry>{nullptr, nullptr, size()}; }
    auto end() const { return Iterator<const Entry>{nullptr, nullptr, size()}; }
    void reserve(std::size_t count) { entries.reserve(count); }

    Entry* find(K key) {
        const std::uint32_t i = lower_bound(key);
        if (i == size()) {
            return nullptr;
        }
        Entry& e = entries[place_of(i)];
        return e.first == key ? &e : nullptr;
    }
    V& operator[](K key) {
        const std::uint32_t count = size();
        if (places.empty() && (count == 0 || entries[count - 1].first < key)) {
            Entry& e = entries.emplace_back();
            e.first = key;
            return e.second;
        }
        const std::uint32_t i = lower_bound(key);
        if (i != count && entries[place_of(i)].first == key) {
            return entries[place_of(i)].second;
        }
        name_places();
        places.push_back(count);
        std::uint32_t* const all = places.data();
        std::memmove(all + i + 1, all + i, std::size_t{count - i} * sizeof(*all));
        all[i] = count;
        Entry& e = entries.emplace_back();
        e.first = key;
        return e.second;
    }
    bool erase(K key) {
        using namespace xbuffer::image;
        constexpr const Table& TABLE = elements_of<xbuffer::XVector<Entry>>();
        const std::uint32_t i = lower_bound(key);
        if (i == size() || entries[place_of(i)].first != key) {
            return false;
        }
        name_places();
        std::uint32_t* const all = places.data();
        const std::uint32_t place = all[i], last = size() - 1;
        std::memmove(all + i, all + i + 1, std::size_t{last - i} * sizeof(*all));
        if (place != last) {
            for (std::uint32_t k = 0; k != last; ++k) {   // the place of the last entry; a vector loop
                all[k] = all[k] == last ? place : all[k];
            }
            release_below_one<TABLE>(bytes_at(&entries[place]));
            slide<TABLE, false>(bytes_at(&entries[last]), 1, last - place);
            std::memset(bytes_at(&entries[last]), 0, sizeof(Entry));   // its containers have moved
        }
        entries.pop_back();
        places.pop_back();
        return true;
    }

    const std::uint32_t* order() const { return places.empty() ? nullptr : places.data(); }
    std::uint32_t place_of(std::uint32_t index) const { return places.empty() ? index : places[index]; }
    std::uint32_t lower_bound(K key) const {
        const auto search = [&](auto key_at) {   // without a branch, as in XMap
            std::uint32_t first = 0;
            for (std::uint32_t n = size(); n > 1;) {
                const std::uint32_t half = n / 2;
                first += static_cast<std::uint32_t>(xbuffer::image::value_if(key_at(first + half - 1) < key, half));
                n -= half;
            }
            return first + (first != size() && key_at(first) < key);
        };
        const Entry* const all = entries.data();
        if (const std::uint32_t* const at = order()) {
            return search([=](std::uint32_t i) { return all[at[i]].first; });
        }
        return search([=](std::uint32_t i) { return all[i].first; });
    }
    void name_places() {
        if (places.empty()) {
            places.resize(entries.size());
            for (std::uint32_t i = 0; i != entries.size(); ++i) {
                places[i] = i;
            }
        }
    }
};

}  // namespace explore
