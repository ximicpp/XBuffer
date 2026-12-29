// The cells of bench/core/crowd.cpp: a server that holds many characters, far more than its caches do.
#include "characters.hpp"

#include <random>

namespace {

using bench::cell;
using bench::dropped_key;
using bench::keep;
using bench::need;
using namespace proto;

constexpr std::size_t DATA = 16;
constexpr std::size_t MANY = 2048;

struct Crowd {
    std::vector<plain::RichCharacter> data;
    std::vector<Rich> objects;
    std::vector<std::uint32_t> order;

    Crowd() {
        std::vector<std::string> packed(DATA);
        for (std::size_t i = 0; i != DATA; ++i) {
            data.push_back(bench::RichGenerator(9000 + i).make());
            Rich filled;
            fill(filled, data[i], true);
            filled.pack(packed[i]);
        }
        objects.reserve(MANY);
        for (std::size_t k = 0; k != MANY; ++k) {
            need(receive(objects.emplace_back(), packed[k % DATA]), "load");
        }
        for (std::size_t i = 0; i != 2 * MANY; ++i) {
            exchange(i % MANY, i);
        }
        for (std::size_t k = 0; k != MANY; ++k) {
            for (std::size_t i = 1; i != 9; ++i) {
                const std::uint64_t key = item(k, i * 5 % 9);
                objects[k][objects[k]->items].erase(key);
                drop_item(objects[k], key, i);
            }
            static_cast<void>(objects[k].bytes());   // here the pieces are joined, there at the end of each edit()
        }
        std::mt19937 random(5);
        for (std::size_t i = 0; i != 4 * MANY; ++i) {
            order.push_back(random() % MANY);
        }
    }

    std::size_t any(std::size_t i) const { return order[i % order.size()]; }
    std::uint64_t item(std::size_t k, std::size_t i) const { return data[k % DATA].items[i + 1].first; }
    void exchange(std::size_t k, std::size_t i) {
        Rich& m = objects[k];
        drop_item(m, dropped_key(i), i);
        m[m->items].erase(dropped_key(i));
    }
};

}  // namespace

void cells() {
    Crowd crowd;
    cell("crowd.numbers", [&](std::size_t i) {
        Rich& m = crowd.objects[crowd.any(i)];
        m->level += 1;
        m->position.x += 1.5f;
    });
    cell("crowd.find_item", [&](std::size_t i) {
        const std::size_t k = crowd.any(i);
        Rich& m = crowd.objects[k];
        m[m->items].find(crowd.item(k, i % 8))->number += 1;
    });
    cell("crowd.exchange_item", [&](std::size_t i) { crowd.exchange(crowd.any(i), i); });
    std::uint64_t sum = 0;
    cell("crowd.walk_items", [&](std::size_t i) {
        const Rich& m = crowd.objects[crowd.any(i)];
        std::uint64_t found = 0;
        for (const auto [key, item] : m[m->items]) {
            found += item.number ^ key;
        }
        sum += found;
    });
    keep(&sum);
    std::string out;
    cell("crowd.pack", [&](std::size_t i) {
        crowd.objects[crowd.any(i)].pack(out);
        keep(out.data());
    });
}
