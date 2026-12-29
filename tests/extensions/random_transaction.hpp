// change_named(): one random operation of a transaction on a game::Unit, with names as fine as they can be: single fields,
// single elements, keys. ModelWriter does for the model what XWriter does for the message.
#pragma once

#include "random_change.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace test {

class ModelWriter {
public:
    template <class T>
    T& write(const T& value) const {
        return const_cast<T&>(value);
    }
    template <class T>
    T& operator[](const T& field) const {
        return const_cast<T&>(field);
    }
    template <class T>
    void copy(const T& to, const ModelWriter&, const T& from) const {
        T made(from);
        write(to) = std::move(made);
    }
};

// The content without a word to the transaction: what C++ writes there is seen all the same, because the buffer notices that
// somebody comes in.
template <class U>
U& come_in(game::Direct&, const U& unit) {
    return const_cast<U&>(unit);
}
template <class U>
U& come_in(lib::XBuffer<U>& buffer, const U&) {
    return *buffer;
}

inline constexpr std::size_t NAMED_CHANGES = 52;
// These also use functions of the buffer, which can end the program if its memory handler throws.
inline bool uses_the_buffer(std::size_t change) { return change == 33 || change == 36 || change == 38 || change == 44; }

// Called with the same generator for the model and for the message; returns what the writer returned. `in` is the buffer or a
// game::Direct. chosen(number) is called once it is known which change it will be.
template <class In, class W, class U, class F>
std::size_t change_named(In& in, W& w, const U& u, Random random, F chosen) {
    const auto below = [&](std::size_t n) { return static_cast<std::size_t>(random() % n); };
    const auto text = [&] { return random_text(random); };
    const auto pick = [&](const auto& list) -> const auto& { return *position(list, below(list.size())); };   // names nothing
    const auto fill = [&](auto& item) {
        item.id = static_cast<std::uint32_t>(random());
        w[item.name] = text();
        w[item.marks].resize(below(5));
        item.price = 5;
    };
    auto&& items = w[u.items];
    auto&& steps = w[u.steps];
    const std::uint32_t key = static_cast<std::uint32_t>(below(30));
    const std::int16_t small_key = static_cast<std::int16_t>(static_cast<int>(below(40)) - 20);
    std::string word = "n" + std::to_string(below(20));   // one draw in each statement: the same change with every compiler
    word += below(3) == 0 ? " with a longer name" : "";
    const std::size_t change_number = below(NAMED_CHANGES);
    chosen(change_number);
    switch (change_number) {
        case 0:
            w.write(u.level) += 1;
            w.write(u.weight) = 1.5;
            break;
        case 1:
            w[u.name] = text();
            break;
        case 2:
            w[u.name].append(text());
            break;
        case 3:
        case 4:
            fill(items.emplace_back());
            break;
        case 5:
            fill(test::emplace_at(items, below(items.size() + 1)));
            break;
        case 6:
        case 7:
            if (!items.empty()) {
                test::erase_at(items, below(items.size()));
            }
            break;
        case 8:
            return test::remove_if(items, [](const auto& item) { return item.id % 3 == 0; });
        case 9:
            if (!items.empty()) {
                w.write(pick(items).id) += 1;
                w.write(pick(items).rank) = game::Rank::captain;
            }
            break;
        case 10:
            if (!items.empty()) {
                w[pick(items).name] = text();
            }
            break;
        case 11:
            if (!items.empty()) {
                auto&& marks = w[pick(items).marks];
                for (std::size_t n = below(20); n != 0; --n) {
                    marks.push_back(static_cast<std::uint32_t>(n));
                }
            }
            break;
        case 12:
            if (!items.empty()) {
                auto&& marks = w[pick(items).marks];
                marks.push_back(1);
                marks.resize(below(9));
                marks.insert(marks.begin(), 5u);
            }
            break;
        case 13:
            if (!items.empty()) {
                fill(w.write(pick(items)));
                fill(items[below(items.size())]);
            }
            break;
        case 14:
        case 15:
            fill(w[u.bag][key]);
            break;
        case 16:
        case 17:
            return w[u.bag].erase(key);
        case 18:
            w[u.notes][word] += 1;
            break;
        case 19:
            return w[u.notes].erase(word);
        case 20:
            w[u.counts][small_key] = static_cast<std::int64_t>(random());
            break;
        case 21:
            return w[u.counts].erase(small_key);
        case 22:
            for (std::size_t n = below(30); n != 0; --n) {
                steps.push_back(static_cast<std::uint16_t>(n));
            }
            break;
        case 23:
            if (!steps.empty()) {
                steps[below(steps.size())] = 4;
                test::erase_at(steps, below(steps.size()));
                steps.insert(steps.begin(), std::uint16_t{9});
                steps.pop_back();
            }
            break;
        case 24:
            steps.resize(below(200));
            break;
        case 25:
            w[u.lines].emplace_back(text());
            break;
        case 26:
            if (auto&& lines = w[u.lines]; !lines.empty()) {
                w[pick(lines)] = text();
                test::erase_at(lines, below(lines.size()));
            }
            break;
        case 27:
            w[w[u.rows].emplace_back()].resize(below(30));
            w[pick(w[u.rows])].push_back(7);
            break;
        case 28:
            w[u.title] = text();
            break;
        case 29:
            w[u.title].reset();
            w.write(u.place).emplace().x = 3;
            break;
        case 30:
            w[pick(u.tags)] = text();
            break;
        case 31:
            if (const auto found = w[u.bag].find(key); found != w[u.bag].end()) {
                w[found->second.name] = text();
                w[found->second.marks].push_back(8);
            }
            break;
        case 32:
            if (below(4) == 0) {
                items.clear();
            }
            break;
        case 33: {
            const Random same(random());
            change(in, w.write(u), same);   // everything is named at once
            break;
        }
        case 34:
            if (items.size() > 1) {
                w.copy(pick(items), w, pick(items));
            }
            break;
        case 35:
            if (auto&& lines = w[u.lines]; !lines.empty()) {
                w[u.name] = w[pick(lines)];
                w[pick(lines)] = w[u.tags[1]];
            }
            break;
        case 36: {
            // Content that this transaction added needs no name of its own.
            auto& item = items.emplace_back();
            for (std::uint32_t n = 0; n != 5; ++n) {
                in[item.marks].push_back(n);
                in[item.name].append("more ");
            }
            in[item.marks].erase(in[item.marks].begin());
            item.rank = game::Rank::soldier;
            break;
        }
        case 37:
            w[u.bag].clear();
            break;
        case 38:
            if (below(3) == 0) {
                const Random same(random());
                change(in, come_in(in, u), same);   // nothing is named
                w.write(u.team) = 5;
            }
            break;
        case 39:
            if (!items.empty()) {
                auto taken = test::extract(items, below(items.size()));
                if constexpr (requires { taken->id; }) {
                    taken->id += 1;
                } else {
                    taken.id += 1;
                }
                if (below(3) != 0) {
                    const std::size_t at = below(items.size() + 1);
                    items.insert(position(items, at), std::move(taken));
                }
            }
            break;
        case 40:
            if (!items.empty()) {
                auto& first = items[below(items.size())];
                std::swap(first, items[below(items.size())]);
            }
            break;
        case 41:
            steps.reserve(below(600));
            break;
        case 42:
            if (auto&& title = w[u.title]; title.has_value()) {
                w[*title].append(text());
            }
            break;
        case 43:
            if (below(3) == 0) {
                // Containers that the program empties with a number: what they had is dropped, and counted.
                w.write(u.lines) = {};
                w.write(u.counts) = {};
            }
            break;
        case 44:
            in.copy(w.write(u.bag), in, u.bag);
            break;
        case 45: {
            const std::vector<std::uint16_t> more(below(600), static_cast<std::uint16_t>(random()));
            below(2) != 0 ? test::append(steps, more) : test::assign(steps, more);
            break;
        }
        case 46: {
            const std::vector<int> others(below(20), 3);   // of another type, so they come one by one
            below(2) != 0 ? test::append(steps, others) : test::assign(steps, others);
            test::insert(steps, below(steps.size() + 1), others);
            break;
        }
        case 47:
            if (steps.size() < 4000) {
                below(3) != 0 ? test::append(steps, steps) : test::assign(steps, steps);
            }
            break;
        case 48: {
            std::vector<std::string> more(below(4));
            for (std::string& line : more) {
                line = text();
            }
            auto&& lines = w[u.lines];
            below(3) != 0 ? test::insert(lines, below(lines.size() + 1), more) : test::assign(lines, more);
            if (!lines.empty()) {
                lines.emplace_back(w[pick(lines)]);
            }
            break;
        }
        case 49:
            if (const std::string_view name = w[u.name]; name.size() > 2 && name.size() < 2000) {
                const std::string half(name.substr(name.size() / 2));
                w[u.name].assign(name.substr(below(3)));
                w[u.name].append(w[u.name]);
                if (below(4) == 0) {
                    w[u.name].clear();
                    w[u.name] = half;
                }
            }
            break;
        case 50:
            if (auto&& notes = w[u.notes]; notes.begin() != notes.end()) {
                if constexpr (requires { notes.reserve(1); }) {
                    notes.reserve(word.size() * 3);
                }
                notes.erase(notes.begin());
            }
            break;
        default:
            if (!items.empty()) {
                items.back().price.reset();
                items.front().name = {};
            }
    }
    return 0;
}
template <class In, class W, class U>
std::size_t change_named(In& in, W& w, const U& u, Random random) {
    return change_named(in, w, u, random, [](std::size_t) {});
}

}  // namespace test
