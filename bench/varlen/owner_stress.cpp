// Additional stress outside the timed binaries. Each buffer has one
// owning thread at a time. Threads share the cache budget and an explicit pool.
#include "xbuffer.hpp"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <thread>
#include <vector>
#include <string>
#include <random>

using namespace xbuffer;
struct Small { unsigned id{}; XString name; XVector<unsigned> nums; };
XBUFFER_RECORD(Small, id, name, nums)
XBUFFER_REGISTER_SCHEMA_NAME(Small, "sample.g15.Small")
using B = XBuffer<Small>;
#define NEED(x) do { if (!(x)) { std::fprintf(stderr, "line %d %s\n", __LINE__, #x); std::abort(); } } while (0)

// One thread owns each buffer. Different threads concurrently return
// neighbours of the same page after its allocating thread has exited.
static void page_handoff() {
    constexpr unsigned workers = 8;
    using Map = detail::OwnerMap;
    for (const auto bound : {192u, 448u, 960u, 1984u, 4032u, 4033u, 65472u, 2097088u, 4194240u}) {
        const auto length = bound < 448 ? 24u : 311u;
        for (const auto n : {1u, 3u, 132u, 2047u, 4096u, 4101u}) {
            std::vector<B> a;
            std::vector<const char*> addresses;
            std::thread producer([&] {
                a.reserve(n);
                for (unsigned i = 0; i < n; ++i) {
                    auto& b = a.emplace_back(B::create(128, stable(bound)));
                    b.root().id() = i + 1;
                    NEED(b.root().name().assign(std::string(length, char('a' + i % 26))));
                    if (bound > 4032 && bound < 4194240 && i % 3 == 1)
                        NEED(b.grow((std::min)(bound, 32768u) - b.get_size()));
                    addresses.push_back(b.raw().data());
                }
            });
            producer.join();
            std::vector<std::thread> releases;
            for (unsigned j = 0; j < workers; ++j) {
                releases.emplace_back([&, j] {
                    for (unsigned i = j; i < n; i += workers) {
                        auto b = std::move(a[i]);
                        auto* p = b.raw().data();
                        NEED(p == addresses[i] && Map::payload_of(p) == p &&
                             b.root().id().get() == i + 1 && b.plain_root().name.view()[length - 1] == char('a' + i % 26));
                        auto stale = b.root();
                        if (i % 19 == 7) {
                            NEED(b.set_maximum_capacity(bound > 8192 ? 8388544u : 8192u) &&
                                 !stale.valid() && b.root().id().get() == i + 1);
                        } else {
                            NEED(b.root().nums().push_back(i));
                        }
                        if ((i / workers) % 29 == 0) trim_stable_cache();
                    }
                });
            }
            for (auto& t : releases) t.join();
            for (auto* p : addresses) NEED(Map::payload_of(p) == nullptr);
            NEED(!detail::StableCache::allocated.load());
        }
    }
    std::puts("handoff 54 waves passed");
}

// Exercise the last 128 KiB of headroom without allocating 256 MiB.
static void batch_budget() {
#if defined(_WIN64) && XBUFFER_THREAD_CACHES
    if (detail::SlotSlab::page_size() != 4096) return;
    using Cache = detail::StableCache;
    trim_stable_cache();
    NEED(!Cache::allocated.load());
    for (auto limit : {192u, 448u, 960u, 961u, 1985u, 4033u}) {
        const unsigned cost = limit <= 960 ? 1 : limit == 961 ? 2 : 4;
        for (const auto spare : {cost - 1, cost}) {
            const auto start = Cache::max_units - spare;
            Cache::allocated.store(start);
            {
                auto a = B::create(128, stable(limit));
                auto b = B::create(128, stable(limit));
                NEED(a.ok() && b.ok());
            }
            NEED(stable_cache_stats().cached_blocks == (spare == cost ? 2u : 1u));
            NEED(Cache::allocated.load() == (spare == cost ? Cache::max_units : start));
            trim_stable_cache();
            NEED(Cache::allocated.exchange(0) == start);
        }
    }
    // The same global budget applies across exact limits. A stream of
    // unrelated one-off sizes must not buy a whole batch for each.
    for (unsigned spare : {0u, 1u, 3u, 4u, 16u}) {
        const auto start = Cache::max_units - spare;
        Cache::allocated.store(start);
        std::vector<B> v;
        for (unsigned i = 0; i < 80; ++i)
            v.emplace_back(B::create(128, stable(800 + i)));
        while (!v.empty()) v.pop_back();
        const auto admitted = (std::min)(spare, 4u);
        NEED(stable_cache_stats().cached_blocks == 1 + admitted);
        NEED(Cache::allocated.load() == start + admitted);
        trim_stable_cache();
        NEED(Cache::allocated.exchange(0) == start);
    }
#endif
}

int main() {
    batch_budget();
    page_handoff();
    constexpr unsigned count = 8;
    XBufferPool pool({32, 256u << 20, 1u << 20, 4, 256u << 20});
    std::atomic<unsigned> raised{}, injected{};
    std::vector<std::thread> threads;
    std::vector<B> handoff;
    for (unsigned i = 0; i < count; ++i) {
        auto b = B::create();
        b.root().id() = i + 1;
        handoff.emplace_back(std::move(b));
    }
    for (unsigned id = 0; id < count; ++id) {
        threads.emplace_back([&, id, current = std::move(handoff[id])]() mutable {
            NEED(current.root().id() == id + 1);
            current = B{};
            std::mt19937 rng(15 + id);
            using Op = detail::VmOperation;
            for (unsigned round = 0; round < 24; ++round) {
                std::vector<B> v;
                auto k = 130 + rng() % 250;
                v.reserve(k);
                for (unsigned i = 0; i < k; ++i) {
                    auto b = i % 3 ? B::create() : B::create(256, stable(65536).with_pool(pool));
                    auto root = b.root();
                    NEED(!root.id().get() && !root.name().size() && !root.nums().size());
                    root.id() = i + 1;
                    const std::string data(32 + rng() % 2048, char('a' + i % 26));
                    NEED(root.name().assign(data) && root.nums().push_back(i));
                    const auto* base = b.raw().data();
                    const auto limit = b.maximum_capacity();
                    const auto epoch = b.raw().epoch();
                    if (i % 11 == 0) {
                        detail::fail_next_vm_operation(i % 2 ? Op::Reserve : Op::Prepare);
                        NEED(!b.set_maximum_capacity(limit + 1) && b.maximum_capacity() == limit &&
                             b.raw().data() == base && b.raw().epoch() == epoch && root.valid() &&
                             root.name().copy() == data && root.nums().get(0) == i);
                        ++injected;
                    }
                    if (i % 13 == 0) {
                        NEED(b.set_maximum_capacity(limit + 1) && b.maximum_capacity() == limit + 1 &&
                             !root.valid() && b.root().name().copy() == data && b.root().nums().get(0) == i);
                        ++raised;
                    }
                    v.push_back(std::move(b));
                }
                std::shuffle(v.begin(), v.end(), rng);
                auto stale = v.front().root();
                for (auto& b : v) NEED(b.root().id().get() == b.root().nums().get(0) + 1);
                v.clear();
                auto fresh = B::create();
                NEED(!stale.valid() && !fresh.root().id().get());
                if (round % 4 == 0) {
                    trim_stable_cache();
                    NEED(!stable_cache_stats().cached_blocks);
                    pool.clear();
                }
            }
        });
    }
    for (auto& t : threads) t.join();
    NEED(!detail::StableCache::allocated.load() && pool.stats().cached_blocks <= 32);
    pool.clear();
    NEED(!pool.stats().cached_blocks);
    std::printf("threads %u raises %u injected %u batches left %u\n",
                count, raised.load(), injected.load(), detail::StableCache::allocated.load());
}
