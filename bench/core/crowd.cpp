// A server that holds many characters, far more than its caches do, and does a little with one of them after another. Here the
// time is that of the cache lines which an operation touches.
#include "frame.hpp"

#include "characters.hpp"

#include <random>

namespace {

using bench::cell;
using bench::drop_item;
using bench::dropped_key;
using bench::keep;
using bench::need;
using bench::Object;
using Character = model::RichCharacter;

constexpr std::size_t DATA = 16;    // different characters
constexpr std::size_t MANY = 2048;

struct Crowd {
    std::vector<plain::RichCharacter> data;
    std::vector<Object<Character>> objects;
    std::vector<std::uint32_t> order;  // in which the operations go through the characters

    Crowd() {
        std::vector<std::string> packed(DATA);
        for (std::size_t i = 0; i != DATA; ++i) {
            data.push_back(bench::RichGenerator(9000 + i).make());
            Object<Character> filled;
            filled.edit([&](auto& m, Character& c) { bench::fill(m, c, data[i], true); });
            filled.pack(packed[i]);
        }
        objects.reserve(MANY);
        for (std::size_t k = 0; k != MANY; ++k) {
            need(objects.emplace_back().load(packed[k % DATA]), "load");
        }
        // They have been here for some time: each has the room that its changes needed, and items that came in any order.
        for (std::size_t i = 0; i != 2 * MANY; ++i) {
            exchange(i % MANY, i);
        }
        for (std::size_t k = 0; k != MANY; ++k) {
            objects[k].round([&](auto& m, Character& c) {
                for (std::size_t i = 1; i != 9; ++i) {
                    const std::uint64_t key = item(k, i * 5 % 9);
                    m[c.items].erase(key);
                    drop_item(m, c, key, i);
                }
            });
        }
        std::mt19937 random(5);
        for (std::size_t i = 0; i != 4 * MANY; ++i) {
            order.push_back(random() % MANY);
        }
    }

    std::size_t any(std::size_t i) const { return order[i % order.size()]; }
    // The key of one of the first items of character k.
    std::uint64_t item(std::size_t k, std::size_t i) const { return data[k % DATA].items[i + 1].first; }
    void exchange(std::size_t k, std::size_t i) {
        objects[k].round([&](auto& m, Character& c) {
            drop_item(m, c, dropped_key(i), i);
            m[c.items].erase(dropped_key(i));
        });
    }
};

}  // namespace

void cells() {
    Crowd crowd;
    cell("crowd.numbers", [&](std::size_t i) {
        crowd.objects[crowd.any(i)].edit([&](auto& m, Character& c) {
            c.level += 1;
            c.position.x += 1.5f;
        });
    });
    cell("crowd.find_item", [&](std::size_t i) {
        const std::size_t k = crowd.any(i);
        crowd.objects[k].edit([&](auto& m, Character& c) { m[c.items].find(crowd.item(k, i % 8))->second.number += 1; });
    });
    cell("crowd.exchange_item", [&](std::size_t i) { crowd.exchange(crowd.any(i), i); });
    std::uint64_t sum = 0;
    cell("crowd.walk_items", [&](std::size_t i) {
        sum += crowd.objects[crowd.any(i)].read([](const auto& m, const Character& c) {
            std::uint64_t found = 0;
            for (const auto& [key, item] : m[c.items]) {
                found += item.number ^ key;
            }
            return found;
        });
    });
    keep(&sum);
    std::string out;
    cell("crowd.pack", [&](std::size_t i) {
        crowd.objects[crowd.any(i)].pack(out);
        keep(out.data());
    });
}
