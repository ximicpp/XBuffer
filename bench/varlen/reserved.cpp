// MSVC x64. Use trace_reserved.py and argument 0 for counts. For the
// phase probe use stock headers and a positive sample count. The main
// throughput comparison remains in the uninstrumented stable.cpp.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <intrin.h>
#include <vector>

using U = std::uint32_t;
using Q = std::uint64_t;
struct Events { U reserves{}, fallbacks{}, refinds{}, hooked{}; };
static Events events;
#include "xbuffer.hpp"

using namespace xbuffer;
struct Item { U id{}; XString note; };
struct Player { U score{}; XString a, b, c, d; XVector<Item> items; XVector<U> ints; };
XBUFFER_RECORD(Item, id, note)
XBUFFER_RECORD(Player, score, a, b, c, d, items, ints)
XBUFFER_REGISTER_SCHEMA_NAME(Player, "growth.Player")
using B = XBuffer<Player>;
using Values = decltype(B::create().root().ints());
constexpr U width = 2048;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d\n", __LINE__); std::exit(2); } } while (0)

static B make() { return B::create(256, stable(4 * 1024 * 1024 - 64)); }

static __declspec(noinline) void push(Values& v, U n) {
    for (U j = 0; j < n; ++j) CHECK(v.push_back(j));
}

static void trace() {
    for (bool ready : {false, true}) {
        auto b = make();
        if (ready) CHECK(b.root().ints().reserve(width));
        auto v = b.root().ints();
        events = {};
        CHECK(v.reserve(width));
        CHECK(events.reserves == U(!ready));
        const auto* data = b.plain_root().ints.data();
        auto old = b.raw().epoch();
        push(v, width);
        CHECK(events.hooked == 0 && v.size() == width && v.get(width - 1) == width - 1);
        CHECK(data == b.plain_root().ints.data() && b.raw().epoch() == old);
        std::printf("count,%u,%u,%u,%u,%u\n", U(ready), events.reserves, events.fallbacks,
                    events.refinds, events.hooked);
        v.clear();
        events = {};
        const auto tx = b.transact([&](auto) {
            CHECK(v.reserve(width) && v.push_back(42) && v.get(0) == 42);
            return false;
        });
        CHECK(!tx && b.ok() && v.empty() && events.hooked == 1);
        CHECK(v.push_back(7) && v.get(0) == 7 && b.try_save_verified());
    }
}

static Q stamp() {
    unsigned aux;
    auto t = __rdtscp(&aux);
    _mm_lfence();
    return t;
}

static void phases(U n, U reps) {
    std::array<std::vector<Q>, 7> samples;
    for (auto& s : samples) s.reserve(reps);
    for (U k = 0; k < reps + 32; ++k) {
        Q t[8];
        t[0] = stamp();
        {
            auto b = make();
            t[1] = stamp();
            auto v = b.root().ints();
            CHECK(v.reserve(width));
            t[2] = stamp();
            push(v, n);
            t[3] = stamp();
            v.clear();
            t[4] = stamp();
            push(v, n);
            t[5] = stamp();
            CHECK(v.size() == n && v.get(n / 2) == n / 2 && v.get(n - 1) == n - 1);
            t[6] = stamp();
        }
        t[7] = stamp();
        if (k < 32) continue;
        for (U i = 0; i < samples.size(); ++i) samples[i].push_back(t[i + 1] - t[i]);
    }
    std::printf("ticks,%u", n);
    for (auto& s : samples) {
        std::sort(s.begin(), s.end());
        std::printf(",%llu", s[s.size() / 2]);
    }
    std::puts("");
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const int reps = std::atoi(argv[1]);
    CHECK(reps >= 0 && reps <= 1000000);
    if (reps == 0) trace();
    else for (U n : {1, 32, 512, 1024, 2048}) phases(n, U(reps));
}
