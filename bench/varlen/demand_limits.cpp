// Run via demand_limits.py with isolated Win64 headers and MSVC ASan.
#include "xbuffer_config.hpp"
#include <array>
#include <barrier>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#define CHECK(v) do { if (!(v)) { std::fprintf(stderr, "line %d\n", __LINE__); std::abort(); } } while (0)
enum class Pressure { None, Query, Physical, Commit, Address, Descriptor };
static thread_local Pressure pressure = Pressure::None;
static thread_local unsigned samples = 0;
static bool sample_memory(MEMORYSTATUSEX* m) {
    CHECK(m->dwLength == sizeof(*m));
    ++samples;
    m->ullAvailPhys = pressure == Pressure::Physical ? 0 : 2ull << 30;
    m->ullAvailPageFile = pressure == Pressure::Commit ? 0 : 2ull << 30;
    m->ullAvailVirtual = pressure == Pressure::Address ? 0 : 1ull << 40;
    return pressure != Pressure::Query;
}

#include "xbuffer.hpp"
using namespace xbuffer;
using C = detail::StableCache;
struct Item { std::uint32_t id{}; XString text; };
XBUFFER_RECORD(Item, id, text)
XBUFFER_REGISTER_SCHEMA_NAME(Item, "sample.demand.Item")
#ifdef TEST_PAGE
template<> inline constexpr std::size_t xbuffer::default_maximum_capacity<Item> = 4032;
#endif
using B = XBuffer<Item>;
using Owners = std::vector<B>;
static_assert(C::per_batch == 128);
constexpr unsigned base = C::max_units / 4 * C::per_batch;
// Extra full groups of 16 after the last hot entry also test the
// one-page spill path. The default range retains its original workload.
#ifdef TEST_PAGE
// Leave enough hits for a 1,024-hit demand review even after a spill.
static_assert(C::max_units == 64);
constexpr unsigned peak = base * 2 + 1 + 256;
constexpr unsigned maximum = 4032;
constexpr unsigned slack = 15;
#else
static_assert(C::max_units == 32);
constexpr unsigned peak = base * 2 + 256;
constexpr unsigned maximum = 4194240;
constexpr unsigned slack = 0;
#endif

static bool saturated(std::size_t count, unsigned budgets) {
    const auto target = budgets * base + 1;
    return count <= target && count >= target - slack;
}

static Owners fill(unsigned n) {
    Owners v;
    v.reserve(n);
    for (unsigned i = 0; i < n; ++i) {
        auto& b = v.emplace_back(B::create());
        CHECK(b.ok() && b.address_stable() && b.maximum_capacity() == maximum);
        CHECK(b.plain_root().text.empty() && !b.plain_root().id);
        b.root().id() = i + 1;
        CHECK(b.root().text().assign("retained"));
    }
    return v;
}

static void empty() {
    CHECK(!C::allocated.load() && !C::borrowed_units.load() && !C::empty_count.load());
    CHECK(!C::advertised.load() && !stable_cache_stats().cached_blocks);
}

static void refusal(Pressure value) {
    empty();
    samples = 0;
    fill(peak).clear();
    CHECK(!samples && saturated(stable_cache_stats().cached_blocks, 1));
    auto v = fill(peak);
    const auto stale = v.front().root();
    pressure = value;
    v.clear();
    const auto count = stable_cache_stats().cached_blocks;
    CHECK(samples == 1 && !stale.valid() && C::allocated.load() == C::max_units);
    CHECK(saturated(count, value == Pressure::None ? 2 : 1));
    CHECK(C::borrowed_units.load() == (value == Pressure::None ? C::max_units : 0));
    pressure = Pressure::None;
    auto retry = fill(peak);
    CHECK(!stale.valid());
    retry.clear();
    CHECK(samples == 2 && saturated(stable_cache_stats().cached_blocks, 2));
    pressure = Pressure::Commit;
    fill(peak).clear();
    CHECK(samples == 3 && !C::borrowed_units.load() && saturated(stable_cache_stats().cached_blocks, 1));
    pressure = Pressure::None;
    trim_stable_cache();
    CHECK(C::local().demand == C::Demand::Normal && !C::local().shed);
    empty();
    std::printf("refusal,%u,%zu\n", unsigned(value), count);
}

static void simultaneous() {
    // Prime eligibility directly to force contenders into both budgets
    // at once, independent of the order in which the OS runs the workers.
    constexpr unsigned workers = 8;
    constexpr unsigned per_worker = 1 + base / 2;
    std::array<std::size_t, workers> entries{};
    std::barrier sync(workers);
    std::vector<std::thread> threads;
    for (unsigned id = 0; id < workers; ++id) {
        threads.emplace_back([&, id] {
            auto v = fill(per_worker);
            auto stale = v.back().root();
            C::local().demand = C::Demand::Repeated;
            sync.arrive_and_wait();
            v.clear();
            CHECK(!stale.valid());
            entries[id] = stable_cache_stats().cached_blocks;
            sync.arrive_and_wait();
            if (!id) {
                std::size_t total = 0;
                for (auto n : entries) total += n;
                CHECK(total == base * 2 + workers);
                CHECK(C::allocated.load() == C::max_units && C::borrowed_units.load() == C::max_units);
            }
            sync.arrive_and_wait();
            auto use = fill(per_worker);
            CHECK(!stale.valid());
            if (id % 2) trim_stable_cache();
            CHECK(use.back().plain_root().id == per_worker);
        });
    }
    for (auto& t : threads) t.join();
    empty();
    std::printf("workers,%u,%u\n", workers, base * 2 + workers);
}

static void handoff() {
    auto v = fill(peak);
    auto stale = v.front().root();
    std::barrier sync(2);
    std::thread retiring([&] {
        C::local().demand = C::Demand::Repeated;
        v.clear();
        sync.arrive_and_wait();
        sync.arrive_and_wait();
    });
    sync.arrive_and_wait();
    CHECK(C::allocated.load() == C::max_units && C::borrowed_units.load() == C::max_units);
    CHECK(!stale.valid());
    const auto hits = stable_cache_stats().hits;
    auto taken = fill(2 * base);
    CHECK(stable_cache_stats().hits == hits + 2 * base);
    CHECK(!C::allocated.load() && !C::borrowed_units.load() && !stale.valid());
    sync.arrive_and_wait();
    retiring.join();
    CHECK(taken.back().plain_root().id == base * 2);
    taken.clear();
    trim_stable_cache();
    empty();
    std::printf("handoff,2,%u\n", base * 2);
}

int main() {
    for (auto kind : {Pressure::None, Pressure::Query, Pressure::Physical, Pressure::Commit,
                      Pressure::Address, Pressure::Descriptor}) refusal(kind);
    for (int i = 0; i < 5; ++i) simultaneous();
    handoff();
}
