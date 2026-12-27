// Random operations on both maps and on std::map, with edits, sending and packing in between. Run it with ASan and UBSan.
//
//   g++ -std=c++20 -g -fsanitize=address,undefined -I NEW/include -I bench/core '-DBENCH_SUBJECT="subject_stable.hpp"' test.cpp
#define BENCH_OWN_MAIN
#include "frame.hpp"

#include "indexed_map.hpp"

#include <map>

namespace model {
struct Thing {
    std::uint32_t id;
    xbuffer::XString name;
    xbuffer::XVector<std::uint32_t> numbers;
};
using Stable = explore::StableMap<std::uint32_t, Thing>;
using Indexed = explore::IndexedMap<std::uint32_t, Thing>;
template <class M>
struct Bag {
    std::uint64_t id;
    M items;
    std::uint32_t reserved;
};
using StableBag = Bag<Stable>;
using IndexedBag = Bag<Indexed>;
}  // namespace model
XBUFFER_RECORD(model::Thing, id, name, numbers)
XBUFFER_RECORD(model::Indexed::Entry, first, second)
XBUFFER_RECORD(model::Stable, keys, places, values)
XBUFFER_RECORD(model::Indexed, places, entries)
XBUFFER_RECORD(model::StableBag, id, items, reserved)
XBUFFER_RECORD(model::IndexedBag, id, items, reserved)
BENCH_MESSAGE(model::StableBag, "bench.StableBag")
BENCH_MESSAGE(model::IndexedBag, "bench.IndexedBag")

using bench::need;

struct Plain {
    std::uint32_t id = 0;
    std::string name;
    std::vector<std::uint32_t> numbers;
};

template <class Bag>
void run(std::uint32_t seed) {
    std::mt19937 random(seed);
    const auto below = [&](std::uint32_t n) { return static_cast<std::uint32_t>(random() % n); };
    bench::Object<Bag> object, other;
    std::map<std::uint32_t, Plain> plain;
    std::string message;
    const auto same = [&](const bench::Object<Bag>& o) {
        o.read([&](const Bag& b) {
            need(b.items.size() == plain.size(), "the size");
            auto expected = plain.begin();
            for (const auto& [key, thing] : b.items) {
                need(key == expected->first && thing.id == expected->second.id && thing.name == expected->second.name,
                     "an entry");
                need(thing.numbers.size() == expected->second.numbers.size() &&
                         std::equal(thing.numbers.begin(), thing.numbers.end(), expected->second.numbers.begin()),
                     "its numbers");
                ++expected;
            }
            return 0;
        });
    };
    for (std::uint32_t step = 0; step != 30000; ++step) {
        object.edit([&](Bag& b) {
            for (std::uint32_t n = below(4); n != 0; --n) {
                const std::uint32_t key = below(80);
                if (below(5) < 2) {
                    need(b.items.erase(key) == (plain.erase(key) != 0), "erase");
                    continue;
                }
                Plain& p = plain[key];
                p.id = step;
                p.name.assign(below(40), static_cast<char>('a' + key % 26));
                p.numbers.push_back(step);
                auto& thing = b.items[key];
                thing.id = step;
                thing.name = p.name;
                thing.numbers.push_back(step);
            }
            const std::uint32_t key = below(80);
            need((b.items.find(key) != nullptr) == plain.contains(key), "find");
        });
        if (step % 8 == 0) {
            same(object);
            if (step % 16 == 0) {
                object.send(message);
                need(other.load(message), "load");
            } else {
                object.pack(message);
                need(other.load_checked(message), "load_checked");
            }
            same(other);
            if (below(3) == 0) {
                need(object.load(message), "load");
            }
        }
    }
}

int main() {
    for (std::uint32_t seed = 0; seed != 3; ++seed) {
        run<model::StableBag>(seed);
        run<model::IndexedBag>(seed);
    }
    std::puts("ok");
}
