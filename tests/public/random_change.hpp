// change(): one random operation on a game::Unit, for the tests that compare a message with its model over many steps. For the
// model `in` is a game::Direct, for the message its buffer.
#pragma once

#include "../format/random_messages.hpp"
#include "game.hpp"
#include "support.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace test {

using checker::random_text;

inline constexpr std::size_t CHANGES = 60;

// One random operation. It is called twice with the same generator, once for the model and once for the message, so what it
// draws must not depend on which of the two it has. Nor may it depend on the compiler, for test_same_bytes: never two draws in
// one list of arguments or on the two sides of a `+`.
//
// Each operation ends no reference but its own: `u` stays valid over any number of them.
template <class In, class U>
void change(In&& in, U& u, Random random) {
    const auto below = [&](std::size_t n) { return static_cast<std::size_t>(random() % n); };
    const auto pick = [&](auto&& list) -> auto& { return list[below(list.size())]; };
    const auto fill = [&](auto& item) {
        item.id = static_cast<std::uint32_t>(random());
        in[item.name] = random_text(random);
        in[item.marks].clear();
        for (std::size_t n = below(5); n != 0; --n) {
            in[item.marks].push_back(static_cast<std::uint32_t>(random()));
        }
        if (below(2) != 0) {
            item.price = static_cast<std::int32_t>(random());
        } else {
            item.price.reset();
        }
        item.rank = static_cast<game::Rank>(below(3));
    };
    const auto by_name = [&](const auto& a, const auto& b) {
        const std::string_view first = in[a.name], second = in[b.name];
        return first != second ? first < second : a.id < b.id;
    };
    auto&& items = in[u.items];
    auto&& steps = in[u.steps];
    auto&& lines = in[u.lines];
    auto&& rows = in[u.rows];
    const std::uint32_t key = static_cast<std::uint32_t>(below(40));
    const std::int16_t small_key = static_cast<std::int16_t>(static_cast<int>(below(60)) - 30);
    std::string word = "n" + std::to_string(below(30));
    word += below(3) == 0 ? " with a longer name" : "";
    switch (below(CHANGES)) {
        // Numbers and texts.
        case 0:
            u.id = random();
            u.weight = static_cast<double>(below(1000)) / 8;
            u.level += 1;
            u.alive = !u.alive;
            u.team = static_cast<std::uint16_t>(random());
            break;
        case 1:
        case 2:
            in[u.name] = random_text(random);
            break;
        case 3:
            in[u.name].append(random_text(random));
            break;
        case 4:
            in[u.name].clear();
            break;
        case 5:
            in[pick(u.tags)] = random_text(random);
            break;
        case 6:
            in[u.tags[0]] = in[u.tags[1]];
            break;
        // Records with containers in a list.
        case 7:
        case 8:
        case 9:
            fill(items.emplace_back());
            break;
        case 10:
            fill(test::emplace_at(items, below(items.size() + 1)));
            break;
        case 11:
            if (!items.empty()) {
                test::erase_at(items, below(items.size()));
            }
            break;
        case 12:
            if (!items.empty()) {
                items.pop_back();
            }
            break;
        case 13:
        case 14:
            if (!items.empty()) {
                fill(pick(items));
            }
            break;
        case 15:
            if (!items.empty()) {
                auto&& marks = in[pick(items).marks];
                for (std::size_t n = below(40); n != 0; --n) {
                    marks.push_back(static_cast<std::uint32_t>(n));
                }
            }
            break;
        case 16:
            items.resize(below(12));
            break;
        case 17:
            test::remove_if(items, [](const auto& item) { return item.id % 3 == 0; });
            break;
        case 18:
            if (items.size() > 1) {
                const std::size_t first = below(items.size()), last = first + below(items.size() - first);
                items.erase(test::position(items, first), test::position(items, last));
            }
            break;
        // Arguments that are parts of the container itself.
        case 19:
            if (!items.empty() && items.size() < 40) {
                test::insert_copy(in, items, items.size(), below(items.size()));
            }
            break;
        case 20:
            if (!items.empty() && items.size() < 40) {
                const std::size_t at = below(items.size() + 1);
                test::insert_copy(in, items, at, below(items.size()));
            }
            break;
        case 21:
            if (items.size() > 1) {
                auto& to = pick(items);
                in.copy(to, in, pick(items));
            }
            break;
        case 22:
            if (!steps.empty() && steps.size() < 4000) {
                test::append(steps, steps);
            }
            break;
        case 23:
            if (!lines.empty()) {
                lines.emplace_back(in[lines[0]]);
            }
            break;
        case 24:
            if (in[u.name].size() > 2) {
                const std::string_view name = in[u.name];
                in[u.name].assign(name.substr(below(3)));
            }
            break;
        case 25:
            if (in[u.name].size() < 2000) {
                in[u.name].append(in[u.name]);
            }
            break;
        // Numbers in a list.
        case 26:
            for (std::size_t n = below(200); n != 0; --n) {
                steps.push_back(static_cast<std::uint16_t>(n));
            }
            break;
        case 27:
            for (std::size_t n = std::min<std::size_t>(below(200), steps.size()); n != 0; --n) {
                steps.pop_back();
            }
            break;
        case 28:
            steps.resize(below(300));
            break;
        case 29:
            if (below(3) == 0) {
                steps.clear();
            }
            break;
        case 30: {
            const std::size_t count = below(60);
            const std::vector<std::uint16_t> more(count, static_cast<std::uint16_t>(random()));
            below(2) != 0 ? test::append(steps, more) : test::assign(steps, more);
            break;
        }
        case 31: {
            const std::vector<std::uint16_t> more{1, 2, 3};
            const std::size_t at = below(steps.size() + 1);
            steps.insert(test::position(steps, at), more.begin(), more.end());
            break;
        }
        case 32:
            test::remove_if(steps, [&](std::uint16_t step) { return step % 7 == 1; });
            break;
        case 33:
            steps.reserve(below(600));
            break;
        // Texts and lists in lists.
        case 34: {
            std::vector<std::string> more(below(4));
            for (std::string& line : more) {
                line = random_text(random);
            }
            below(3) != 0 ? test::append(lines, more) : test::assign(lines, more);
            break;
        }
        case 35:
            if (!lines.empty()) {
                lines.erase(lines.begin());
            }
            break;
        case 36:
            rows.resize(below(6));
            break;
        case 37:
            if (!rows.empty()) {
                in[pick(rows)].resize(below(50));
                in[pick(rows)].push_back(7);
            }
            break;
        // Maps.
        case 38:
        case 39:
        case 40:
            fill(in[u.bag][key]);
            break;
        case 41:
        case 42:
            in[u.bag].erase(key);
            break;
        case 43:
            if (const auto at = in[u.bag].find(key); at != in[u.bag].end()) {
                in[at->second.name] = random_text(random);
            }
            break;
        case 44:
            in[u.notes][word] += 1;
            break;
        case 45:
            in[u.notes].erase(word);
            break;
        case 46:
            in[u.counts][small_key] = static_cast<std::int64_t>(random());
            break;
        case 47:
            if (!in[u.counts].erase(small_key) && below(8) == 0) {
                in[u.counts].clear();
            }
            break;
        // Optionals.
        case 48:
            if (below(3) == 0) {
                u.place.reset();
            } else {
                u.place.emplace() = {1.5f, static_cast<float>(below(100))};
            }
            break;
        case 49:
        case 50:
            if (below(3) == 0) {
                in[u.title].reset();
            } else if (below(2) == 0) {
                in[in[u.title].emplace()] = random_text(random);
            } else {
                in[u.title] = random_text(random);
            }
            break;
        // Records that move, are taken out, or are dropped with what is below them.
        case 51:
            std::sort(items.begin(), items.end(), by_name);
            break;
        case 52:
            if (!items.empty()) {
                auto& first = pick(items);
                std::swap(first, pick(items));
            }
            break;
        case 53:
        case 54:
            if (!items.empty()) {
                auto taken = test::extract(items, below(items.size()));
                if (below(3) != 0) {
                    const std::size_t at = below(items.size() + 1);
                    items.insert(test::position(items, at), std::move(taken));
                }
            }
            break;
        case 55:
            if (!items.empty()) {
                pick(items) = {};
            }
            break;
        case 56:
            if (!items.empty()) {
                in.copy(in[u.bag][key], in, pick(items));
            }
            break;
        case 57:
            if (const auto at = in[u.bag].find(key); at != in[u.bag].end() && !items.empty()) {
                std::swap(at->second, pick(items));
            }
            break;
        case 58:
            u.title = {};
            u.lines = {};
            break;
        default:
            in.copy(u.tags, in, u.tags);
            in.copy(u.bag, in, u.bag);
    }
}

// Which one it is: the number of its case, to find it when a test fails.
inline std::size_t number_of_change(Random random) {
    random.discard(4);   // the keys and the word
    return static_cast<std::size_t>(random() % CHANGES);
}

}  // namespace test
