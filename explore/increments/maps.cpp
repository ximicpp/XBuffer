// What one item for another costs in XMap, whose entries move, and in the two maps of explore/native: the time of the change
// and of a search, and how much of the image is different afterwards, which is what an increment has to carry.
//
//   g++ -std=c++20 -O3 -DNDEBUG -I NEW/include -I bench/core -I explore/native '-DBENCH_SUBJECT="subject_stable.hpp"' maps.cpp
#define BENCH_OWN_MAIN
#include "frame.hpp"

#include "indexed_map.hpp"
#include "stamps.hpp"

#include <map>
#include <random>

namespace model {
struct Thing {
    std::uint32_t id, count;
    std::uint64_t uid;
    xbuffer::XString name;
    xbuffer::XVector<std::uint32_t> affixes;
};
using Stable = explore::StableMap<std::uint64_t, Thing>;
using Indexed = explore::IndexedMap<std::uint64_t, Thing>;
template <class M>
struct Bag {
    std::uint64_t id;
    std::int64_t gold;
    M items;
};
using SortedBag = Bag<xbuffer::XMap<std::uint64_t, Thing>>;
using StableBag = Bag<Stable>;
using IndexedBag = Bag<Indexed>;
}  // namespace model
XBUFFER_RECORD(model::Thing, id, count, uid, name, affixes)
XBUFFER_RECORD(model::Stable, keys, places, values)
XBUFFER_RECORD(model::Indexed::Entry, first, second)
XBUFFER_RECORD(model::Indexed, places, entries)
XBUFFER_RECORD(model::SortedBag, id, gold, items)
XBUFFER_RECORD(model::StableBag, id, gold, items)
XBUFFER_RECORD(model::IndexedBag, id, gold, items)
BENCH_MESSAGE(model::SortedBag, "bench.SortedBag")
BENCH_MESSAGE(model::StableBag, "bench.StableBag")
BENCH_MESSAGE(model::IndexedBag, "bench.IndexedBag")

template <class Bag>
void run(const char* name, std::uint32_t items) {
    constexpr std::size_t STEPS = 1000;
    const auto start = [&](bench::Object<Bag>& object, std::mt19937_64& random, std::map<std::uint64_t, std::uint32_t>& all) {
        object.edit([&](Bag& b) {
            while (all.size() != items) {
                const std::uint64_t key = random() % 1000000000000;
                all[key] = 0;
                model::Thing& item = b.items[key];
                item.name = "a sword of some length";
                item.affixes.push_back(1);
                item.affixes.push_back(2);
            }
        });
    };
    const auto step = [&](bench::Object<Bag>& object, std::uint64_t gone, std::uint64_t added, std::uint32_t s) {
        object.edit([&](Bag& b) {
            b.items.erase(gone);
            model::Thing& item = b.items[added];
            item.id = s;
            item.name = "a sword of other length";
            item.affixes.push_back(3);
            item.affixes.push_back(4);
        });
    };
    // The keys of all steps first, so that finding them is not part of the time.
    std::mt19937_64 random(1);
    std::map<std::uint64_t, std::uint32_t> all;
    bench::Object<Bag> object;
    start(object, random, all);
    std::vector<std::pair<std::uint64_t, std::uint64_t>> steps;
    for (std::size_t s = 0; s != STEPS; ++s) {
        const std::uint64_t gone = std::next(all.begin(), static_cast<std::ptrdiff_t>(random() % items))->first;
        const std::uint64_t added = random() % 1000000000000;
        all.erase(gone);
        all.emplace(added, 0);
        steps.push_back({gone, added});
        bench::need(all.size() == items, "a new key");
    }
    using Clock = std::chrono::steady_clock;
    double best = 1e9;
    for (int round = 0; round != 9; ++round) {
        std::mt19937_64 again(1);
        std::map<std::uint64_t, std::uint32_t> keys;
        bench::Object<Bag> one;
        start(one, again, keys);
        const auto from = Clock::now();
        for (std::size_t s = 0; s != STEPS; ++s) {
            step(one, steps[s].first, steps[s].second, static_cast<std::uint32_t>(s));
        }
        best = std::min(best, std::chrono::duration<double, std::nano>(Clock::now() - from).count() / STEPS);
    }
    explore::Stamps<8> stamps;
    std::string image, frame, held;
    std::uint32_t version = 0;
    std::size_t bytes = 0;
    object.send(image);
    stamps.commit(image);
    stamps.write(frame, 0);
    bench::need(stamps.apply(held, version, frame), "apply");
    for (std::size_t s = 0; s != STEPS; ++s) {
        step(object, steps[s].first, steps[s].second, static_cast<std::uint32_t>(s));
        object.send(image);
        stamps.commit(image);
        stamps.write(frame, version);
        bench::need(stamps.apply(held, version, frame) && held == image, "the receiver's image");
        bytes += frame.size();
    }
    // The content is what a map of std has.
    object.read([&](const Bag& b) {
        bench::need(b.items.size() == all.size(), "the number of items");
        auto expected = all.begin();
        for (const auto& [key, item] : b.items) {
            bench::need(key == expected++->first && item.name.size() > 20 && item.affixes.size() == 2, "an item");
        }
        return 0;
    });
    // A search for a key that is there, and a walk over all, in the state that the changes have left.
    std::vector<std::uint64_t> asked;
    for (std::size_t i = 0; i != 4096; ++i) {
        asked.push_back(std::next(all.begin(), static_cast<std::ptrdiff_t>(random() % items))->first);
    }
    double search = 1e9, walk = 1e9;
    std::uint64_t sum = 0;
    for (int round = 0; round != 9; ++round) {
        object.edit([&](Bag& b) {
            auto from = Clock::now();
            for (const std::uint64_t key : asked) {
                const auto found = b.items.find(key);
                if constexpr (requires { found->second; }) {
                    sum += found->second.id;
                } else {
                    sum += found->id;
                }
            }
            search = std::min(search, std::chrono::duration<double, std::nano>(Clock::now() - from).count() / 4096.0);
            from = Clock::now();
            for (int i = 0; i != 64; ++i) {
                for (const auto& [key, item] : b.items) {
                    sum += key + item.count;
                }
                bench::keep(&b);
            }
            walk = std::min(walk, std::chrono::duration<double, std::nano>(Clock::now() - from).count() / 64 / items);
        });
    }
    bench::keep(&sum);
    std::printf("%4u items, %-7s image %6zu: %5.0f ns a change, %4.1f a search, %4.2f a step of a walk; increment %5zu bytes\n",
                items, name, image.size(), best, search, walk, bytes / STEPS);
}

int main() {
    for (const std::uint32_t items : {20u, 48u, 100u, 400u, 2000u}) {
        run<model::SortedBag>("sorted", items);
        run<model::StableBag>("stable", items);
        run<model::IndexedBag>("indexed", items);
    }
}
