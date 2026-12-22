// Windows x64, separate process per pool, pattern and count.
#include "xbuffer.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

using namespace xbuffer;
using U = std::uint32_t;
using Q = unsigned long long;
using Clock = std::chrono::steady_clock;
struct Small { U id{}, score{}; XString name; XVector<U> ids; };
XBUFFER_RECORD(Small, id, score, name, ids)
XBUFFER_REGISTER_SCHEMA_NAME(Small, "sample.ordinary.Small")
using B = XBuffer<Small>;
static void check(bool v) { if (!v) std::abort(); }
static Q ns(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}
struct Bytes { long long priv{}, ws{}; };
static Bytes sample() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    return {static_cast<long long>(m.PrivateUsage), static_cast<long long>(m.WorkingSetSize)};
}
int main(int argc, char** argv) {
    check(argc == 4);
    const U n = std::atoi(argv[1]), keys = std::atoi(argv[2]), observe = std::atoi(argv[3]);
    check(n && n <= 131072 && !(n % 64) && keys <= n && (!keys || !(n % keys)));
    SYSTEM_INFO sys{};
    GetSystemInfo(&sys);
    check(sys.dwPageSize == 4096);
    constexpr Q width = 4u << 20, cap = width - 64, initial = 4096 - 64;
    std::allocator<B> alloc;
    auto* data = alloc.allocate(n);
    std::memset(static_cast<void*>(data), 0, sizeof(B) * n);
    std::vector<Q> times(n / 64);
    const auto base = sample();
    auto start = Clock::now();
    auto pool = keys ? XBufferPool({n, n * cap, n * initial, 1, n * width}) : XBufferPool{};
    const auto setup = ns(start);
    const auto made = sample();
    for (U wave = 0; wave < 3; ++wave) {
        auto limit = [&](U i) { return keys ? cap - (wave % 2 ? keys - 1 - i / (n / keys) : i / (n / keys)) : cap; };
        start = Clock::now();
        for (U batch = 0; batch < n; batch += 64) {
            const auto t = Clock::now();
            if (keys) {
                for (U i = batch; i < batch + 64; ++i)
                    ::new (data + i) B(B::create(initial, stable(limit(i)).with_pool(pool)));
            } else {
                for (U i = batch; i < batch + 64; ++i) ::new (data + i) B(B::create());
            }
            times[batch / 64] = ns(t);
        }
        const auto create = ns(start);
        start = Clock::now();
        for (U i = 0; i < n; ++i) {
            auto& b = data[i];
            check(b.ok() && !b.plain_root().id && b.plain_root().name.empty());
#ifdef DENSITY_SLOT
            if (keys)
#endif
                check(b.maximum_capacity() == limit(i) && b.address_stable());
            b.root().id() = i + 1;
            check(b.root().name().assign("alice"));
        }
        for (U i = 0; i < n; ++i)
            check(data[i].plain_root().id == i + 1 && data[i].plain_root().name.view() == "alice" &&
                  data[i].raw().arena()->used_end == 72);
        const auto work = ns(start);
        const auto live = observe ? sample() : Bytes{};
        start = Clock::now();
        for (U i = 0; i < n; ++i) std::destroy_at(data + i);
        const auto destroy = ns(start);
        const auto idle = observe ? sample() : Bytes{};
        const auto stats = keys ? pool.stats() : stable_cache_stats();
        check(!keys || (stats.cached_blocks == n && stats.hits == Q(wave) * n && stats.misses == n &&
                        stats.cached_mapped_bytes == n * width && stats.cached_accessible_bytes == n * initial));
        std::sort(times.begin(), times.end());
        std::printf("%u,%u,%u,%u,%u,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%zu,%zu,%zu,%lld,%lld,%lld,%lld\n",
                    U(XBUFFER_NO_EXCEPTIONS), n, keys, observe, wave, setup, create, work, destroy,
                    times[(times.size() * 99 + 99) / 100 - 1], Q(stats.hits), Q(stats.misses),
                    stats.cached_blocks, stats.cached_mapped_bytes, stats.cached_accessible_bytes,
                    made.priv - base.priv, observe ? live.priv - base.priv : 0,
                    observe ? live.ws - base.ws : 0, observe ? idle.priv - base.priv : 0);
    }
    start = Clock::now();
    pool.clear();
    trim_stable_cache();
    const auto trim = ns(start);
    check(!pool.stats().cached_blocks && !stable_cache_stats().cached_blocks);
    const auto trimmed = sample();
    pool = {};
    std::printf("trim,%llu,%lld,%lld\n", trim, trimmed.priv - base.priv, sample().priv - base.priv);
    alloc.deallocate(data, n);
}
