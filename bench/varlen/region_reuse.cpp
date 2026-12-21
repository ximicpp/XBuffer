// Win64. Observe persistent owner-directory leaves across many generations.
// Count and inspect memory outside the timed owner and trim loops.
#include "xbuffer.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

using U = std::uint32_t;
using Q = unsigned long long;
struct Small { U id{}, score{}; xbuffer::XString name; xbuffer::XVector<U> ids; };
XBUFFER_RECORD(Small, id, score, name, ids)
XBUFFER_REGISTER_SCHEMA_NAME(Small, "sample.ordinary.Small")
using B = xbuffer::XBuffer<Small>;
using Clock = std::chrono::steady_clock;

static void check(bool ok) {
    if (!ok) std::abort();
}

static long long bytes() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    return static_cast<long long>(m.PrivateUsage);
}

static U leaves() {
    U n = 0;
    for (auto& p : xbuffer::detail::owner_leaves)
        n += p.load(std::memory_order_acquire) != nullptr;
    return n;
}

static Q elapsed(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}

int main(int argc, char** argv) {
    check(argc == 5);
    const U n = std::atoi(argv[1]), rounds = std::atoi(argv[2]);
    const bool trim = std::atoi(argv[3]) != 0;
    const U limit = std::atoi(argv[4]);
    check(n && n <= 131072 && rounds && rounds <= 2048);
    std::allocator<B> alloc;
    B* data = alloc.allocate(n);
    std::memset(static_cast<void*>(data), 0, sizeof(B) * n);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    check(info.dwPageSize == 4096 && !leaves());
    const auto start = bytes();
    for (U i = 0; i < rounds; ++i) {
        auto t = Clock::now();
        for (U j = 0; j < n; ++j) {
            auto& b = *::new (data + j) B(limit ? B::create(256, xbuffer::stable(limit)) : B::create());
            check(b.ok() && b.plain_root().id == 0);
            b.root().id() = j + 1;
        }
        const Q create = elapsed(t);
        const auto live = bytes() - start;
        t = Clock::now();
        for (U j = 0; j < n; ++j) {
            check(data[j].plain_root().id == j + 1);
            std::destroy_at(data + j);
        }
        const Q destroy = elapsed(t);
        t = Clock::now();
        if (trim || i + 1 == rounds) xbuffer::trim_stable_cache();
        const Q release = elapsed(t);
        const auto s = xbuffer::stable_cache_stats();
        std::printf("%u,%u,%lld,%lld,%llu,%llu,%llu,%llu,%llu,%llu,%d\n",
                    i, leaves(), live, bytes() - start, Q(s.cached_blocks), Q(s.hits), Q(s.misses),
                    create, destroy, release, XBUFFER_NO_EXCEPTIONS);
    }
    alloc.deallocate(data, n);
}
