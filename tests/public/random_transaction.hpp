// change_named(): one random operation of a transaction on a game::Unit, with declarations as fine as they can be: single
// fields, single elements, keys. ModelWriter does for the model what XWriter does for the message.
#pragma once

#include "random_change.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace test {

// XWriter for the model.
class ModelWriter {
public:
    template <class T>
    T& write(const T& value) {
        return const_cast<T&>(value);
    }
    template <class T>
    T& append(const std::vector<T>& vector) {
        return write(vector).emplace_back();
    }
    template <class T>
    T& insert(const std::vector<T>& vector, typename std::vector<T>::const_iterator at) {
        return *write(vector).emplace(at);
    }
    template <class T>
    void erase(const std::vector<T>& vector, typename std::vector<T>::const_iterator at) {
        write(vector).erase(at);
    }
    template <class T, class P>
    std::size_t erase_if(const std::vector<T>& vector, P predicate) {
        return std::erase_if(write(vector), predicate);
    }
    template <class K, class V>
    V& entry(const std::map<K, V>& map, const K& key) {
        return write(map)[key];
    }
    template <class K, class V>
    bool erase(const std::map<K, V>& map, const K& key) {
        return write(map).erase(key) != 0;
    }
};

// One change with its declarations. Called with the same generator for the model and for the message; returns what the writer
// returned.
template <class U, class W>
std::size_t change_named(const U& u, W& w, Random random) {
    const auto below = [&](std::size_t n) { return static_cast<std::size_t>(random() % n); };
    const auto text = [&] { return random_text(random); };
    const auto at = [&](const auto& list) { return list.begin() + static_cast<std::ptrdiff_t>(below(list.size())); };
    const auto pick = [&](const auto& list) -> const auto& { return list[below(list.size())]; };
    const auto fill = [&](auto& item) {
        item.id = static_cast<std::uint32_t>(random());
        item.name = text();
        item.marks.resize(below(5));
        item.price = 5;
    };
    const std::uint32_t key = static_cast<std::uint32_t>(below(30));
    const std::int16_t small_key = static_cast<std::int16_t>(static_cast<int>(below(40)) - 20);
    std::string word = "n" + std::to_string(below(20));   // one draw in each statement: the same change with every compiler
    word += below(3) == 0 ? " with a longer name" : "";
    switch (below(38)) {
        case 0:
            w.write(u.level) += 1;
            w.write(u.weight) = 1.5;
            break;
        case 1:
            w.write(u.name) = text();
            break;
        case 2:
            w.write(u.name).append(text());
            break;
        case 3:
        case 4:
            fill(w.append(u.items));
            break;
        case 5:
            if (!u.items.empty()) {
                fill(w.insert(u.items, at(u.items)));
            } else {
                fill(w.insert(u.items, u.items.end()));
            }
            break;
        case 6:
        case 7:
            if (!u.items.empty()) {
                w.erase(u.items, at(u.items));
            }
            break;
        case 8:
            w.erase_if(u.items, [](const auto& item) { return item.id % 3 == 0; });
            break;
        case 9:
            if (!u.items.empty()) {
                w.write(pick(u.items).id) += 1;
                w.write(pick(u.items).rank) = game::Rank::captain;
            }
            break;
        case 10:
            if (!u.items.empty()) {
                w.write(pick(u.items).name) = text();
            }
            break;
        case 11:
            if (!u.items.empty()) {
                const auto& marks = pick(u.items).marks;
                for (std::size_t n = below(20); n != 0; --n) {
                    w.append(marks) = static_cast<std::uint32_t>(n);
                }
            }
            break;
        case 12:
            if (!u.items.empty()) {
                auto& marks = w.write(pick(u.items).marks);
                marks.push_back(1);
                marks.resize(below(9));
            }
            break;
        case 13:
            if (!u.items.empty()) {
                fill(w.write(pick(u.items)));
            }
            break;
        case 14:
        case 15:
            fill(w.entry(u.bag, key));
            break;
        case 16:
        case 17:
            return w.erase(u.bag, key);
        case 18:
            w.entry(u.notes, word) += 1;
            break;
        case 19:
            return w.erase(u.notes, word);
        case 20:
            w.entry(u.counts, small_key) = static_cast<std::int64_t>(random());
            break;
        case 21:
            return w.erase(u.counts, small_key);
        case 22:
            for (std::size_t n = below(30); n != 0; --n) {
                w.append(u.steps) = static_cast<std::uint16_t>(n);
            }
            break;
        case 23:
            if (!u.steps.empty()) {
                w.write(pick(u.steps)) = 4;
                w.erase(u.steps, at(u.steps));
                w.insert(u.steps, u.steps.begin()) = 9;
            }
            break;
        case 24:
            w.write(u.steps).resize(below(200));
            break;
        case 25:
            w.append(u.lines) = text();
            break;
        case 26:
            if (!u.lines.empty()) {
                w.write(pick(u.lines)) = text();
                w.erase(u.lines, at(u.lines));
            }
            break;
        case 27:
            w.append(u.rows).resize(below(30));
            w.append(pick(u.rows)) = 7;
            break;
        case 28:
            w.write(u.title).emplace() = text();
            break;
        case 29:
            w.write(u.title).reset();
            w.write(u.place).emplace().x = 3;
            break;
        case 30:
            w.write(pick(u.tags)) = text();
            break;
        case 31:
            if (const auto found = u.bag.find(key); found != u.bag.end()) {
                w.write(found->second.name) = text();
                w.append(found->second.marks) = 8;
            }
            break;
        case 32:
            if (below(4) == 0) {
                w.write(u.items).clear();
            }
            break;
        case 33: {
            const Random same(random());
            change(w.write(u), same);  // everything named at once
            break;
        }
        case 34:
            if (u.items.size() > 1) {
                w.write(u.items.front()) = u.items.back();
            }
            break;
        case 35:
            if (!u.lines.empty()) {
                w.write(u.name) = u.lines[0];
                w.write(u.lines[0]) = u.tags[1];
            }
            break;
        case 36: {
            // Content that this transaction added needs no declaration of its own.
            auto& item = w.append(u.items);
            for (std::uint32_t n = 0; n != 5; ++n) {
                item.marks.push_back(n);
                item.name.append("more ");
            }
            item.marks.erase(item.marks.begin());
            break;
        }
        default:
            w.write(u.bag).clear();
    }
    return 0;
}

}  // namespace test
