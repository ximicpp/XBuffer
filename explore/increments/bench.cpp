// One bag of an online game, changed 1,000 times, for receivers that take every, every 2nd, 4th or 8th state. Compares one
// baseline per receiver (contrib/delta of 2.x) with version stamps. Prints ns, bytes and the memory beside the image.
//
//   g++ -std=c++20 -O3 -DNDEBUG -I BASE -I bench/core -DBENCH_2X=1 '-DBENCH_SUBJECT="subject_2x.hpp"' bench.cpp
#define BENCH_OWN_MAIN
#include "frame.hpp"

#include "contrib/delta/xbuffer_delta.hpp"
#include "stamps.hpp"

#include <map>
#include <random>

namespace model {
struct Item {
    std::uint32_t id, count;
    std::uint64_t uid;
    xbuffer::XString name;
    xbuffer::XVector<std::uint32_t> affixes;
};
struct Bag {
    std::uint64_t id;
    std::int64_t gold;
    std::uint32_t level, mode;
    xbuffer::XString name;
    xbuffer::XMap<std::uint64_t, Item> items;
    xbuffer::XVector<std::uint32_t> skills;
    std::uint32_t reserved;
};
}  // namespace model
XBUFFER_RECORD(model::Item, id, count, uid, name, affixes)
XBUFFER_RECORD(model::Bag, id, gold, level, mode, name, items, skills, reserved)
BENCH_MESSAGE(model::Bag, "bench.Bag")

using bench::need;
using bench::Object;
using model::Bag;

constexpr std::size_t STEPS = 1000;

// Two numbers in each step, and in every fourth one item for another: as in bench/core/changes.cpp.
class Source {
public:
    explicit Source(std::uint32_t items) {
        mObject.edit([&](Bag& b) {
            b.name = "a player with a long name";
            for (std::uint32_t i = 0; i != items; ++i) {
                model::Item& item = b.items[mRandom() % 100000];
                item.name = "a sword of some length";
                item.affixes.push_back(1);
                item.affixes.push_back(2);
            }
            b.skills.resize(20);
        });
    }
    void step() {
        const std::uint64_t at = mRandom(), other = mRandom() % 100000;
        const bool swap = mStep++ % 4 == 0;
        mObject.edit([&](Bag& b) {
            b.gold -= 1;
            const auto place = b.items.begin() + static_cast<std::ptrdiff_t>(at % b.items.size());
            place->second.count += 1;
            if (swap) {
                const std::uint64_t key = place->first;
                b.items.erase(key);
                model::Item& item = b.items[other];
                item.name = "a sword of other length";
                item.affixes.push_back(3);
            }
        });
    }
    std::string_view image() {
        const auto view = mObject.buffer().raw().bytes();
        return {reinterpret_cast<const char*>(view.data()), view.size()};
    }
    Object<Bag>& object() { return mObject; }

private:
    std::mt19937_64 mRandom{1};
    Object<Bag> mObject;
    std::size_t mStep = 0;
};

double seconds(auto&& run) {
    using Clock = std::chrono::steady_clock;
    double best = 1e9;
    for (int i = 0; i != 7; ++i) {
        const auto start = Clock::now();
        run();
        best = std::min(best, std::chrono::duration<double>(Clock::now() - start).count());
    }
    return best;
}

struct Result {
    double ns;
    double bytes;
    std::size_t memory;
};
void print(const char* name, std::size_t receivers, const Result& r, double change) {
    std::printf("  %-26s %3zu receivers: %8.0f ns a step, %8.0f bytes a step, %8zu bytes of memory\n", name, receivers,
                r.ns - change, r.bytes, r.memory);
}

template <std::size_t GRANULE>
Result stamped(std::uint32_t items, std::size_t receivers) {
    Result r{};
    r.ns = 1e9 / STEPS * seconds([&] {
        Source source(items);
        explore::Stamps<GRANULE> stamps;
        std::vector<std::uint32_t> has(receivers);
        std::string frame;
        std::size_t bytes = 0;
        stamps.commit(source.image());
        for (std::uint32_t& v : has) {
            v = stamps.version();
        }
        for (std::size_t s = 1; s <= STEPS; ++s) {
            source.step();
            const std::uint32_t version = stamps.commit(source.image());
            for (std::size_t k = 0; k != receivers; ++k) {
                if (s % (std::size_t{1} << k % 4) == 0) {
                    stamps.write(frame, has[k]);
                    has[k] = version;
                    bytes += frame.size();
                    bench::keep(frame.data());
                }
            }
        }
        r.bytes = double(bytes) / STEPS;
        r.memory = stamps.memory() + receivers * 4;
    });
    return r;
}
Result baselines(std::uint32_t items, std::size_t receivers) {
    Result r{};
    r.ns = 1e9 / STEPS * seconds([&] {
        Source source(items);
        std::vector<xbuffer::XDeltaBaseline> has(receivers);
        std::string frame;
        std::size_t bytes = 0;
        for (auto& base : has) {
            xbuffer::save_delta_into(source.object().buffer(), frame, base);
        }
        for (std::size_t s = 1; s <= STEPS; ++s) {
            source.step();
            for (std::size_t k = 0; k != receivers; ++k) {
                if (s % (std::size_t{1} << k % 4) == 0) {
                    xbuffer::save_delta_into(source.object().buffer(), frame, has[k]);
                    bytes += frame.size();
                    bench::keep(frame.data());
                }
            }
        }
        r.bytes = double(bytes) / STEPS;
        r.memory = receivers * source.image().size();
    });
    return r;
}

// Frames are lost at random; the sender goes on from the last version it knows the receiver has.
template <std::size_t GRANULE>
void check(std::uint32_t items) {
    std::mt19937 random(3);
    Source source(items);
    explore::Stamps<GRANULE> stamps;
    std::string frame, held;
    std::uint32_t version = 0;
    for (std::size_t s = 0; s != STEPS; ++s) {
        source.step();
        stamps.commit(source.image());
        stamps.write(frame, version);
        if (random() % 4 == 0) {
            continue;
        }
        need(explore::Stamps<GRANULE>::apply(held, version, frame) && held == source.image(), "the image after a frame");
        frame.resize(random() % frame.size());
        std::string other = held;
        std::uint32_t v = version;
        static_cast<void>(explore::Stamps<GRANULE>::apply(other, v, frame));   // cut off: must not read behind the end
    }
}

int main() {
    for (const std::uint32_t items : {20u, 100u, 400u}) {
        check<8>(items);
        check<16>(items);
        check<64>(items);
        std::size_t image = 0;
        const double change = 1e9 / STEPS * seconds([&] {
            Source source(items);
            for (std::size_t s = 0; s != STEPS; ++s) {
                source.step();
                image = source.image().size();
            }
        });
        std::printf("%u items, image of %zu bytes; the change itself takes %.0f ns\n", items, image, change);
        for (const std::size_t receivers : {1, 4, 16, 64}) {
            print("a baseline per receiver", receivers, baselines(items, receivers), change);
            print("stamps, 8 bytes", receivers, stamped<8>(items, receivers), change);
            print("stamps, 16 bytes", receivers, stamped<16>(items, receivers), change);
            print("stamps, 64 bytes", receivers, stamped<64>(items, receivers), change);
        }
    }
}
