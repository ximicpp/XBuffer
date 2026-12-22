// Windows x64. Keep host storage between waves, but destroy every owner.
#include "xbuffer.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <vector>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

using namespace xbuffer;
using U = std::uint32_t;
using Q = unsigned long long;
struct Small { U id{}, score{}; XString name; XVector<U> ids; };
XBUFFER_RECORD(Small, id, score, name, ids)
XBUFFER_REGISTER_SCHEMA_NAME(Small, "sample.ordinary.Small")
using B = XBuffer<Small>;
using Clock = std::chrono::steady_clock;
static void check(bool value) { if (!value) std::abort(); }
static long long ns(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}
struct Memory { long long priv, ws; };
static Memory sample() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    return {static_cast<long long>(m.PrivateUsage), static_cast<long long>(m.WorkingSetSize)};
}
int main(int argc, char** argv) {
    check(argc > 2 && argc % 2);
    U peak = 0;
    for (int arg = 1; arg < argc; arg += 2) peak = (std::max)(peak, U(std::atoi(argv[arg])));
    check(peak && peak <= 262144);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    check(info.dwPageSize == 4096);
    std::allocator<B> alloc;
    auto* data = alloc.allocate(peak);
    std::memset(static_cast<void*>(data), 0, peak * sizeof(B));
    const auto base = sample();
    for (int arg = 1; arg <= argc; arg += 2) {
        const U n = arg < argc ? std::atoi(argv[arg]) : 0;
        const U loops = arg < argc ? std::atoi(argv[arg + 1]) : 1;
        check(n <= peak && loops && loops <= 16777216);
        const auto before = stable_cache_stats();
        long long create = 0, destroy = 0, write = 0, trim = 0;
        Memory live{};
        for (U pass = 0; pass < loops; ++pass) {
            auto t = Clock::now();
            if (!n) {
                trim_stable_cache();
                trim_slot_storage();
                trim += ns(t);
                continue;
            }
            for (U i = 0; i < n; ++i) ::new(data + i) B(B::create());
            create += ns(t);
            t = Clock::now();
            for (U i = 0; i < n; ++i) {
                auto& b = data[i];
                check(b.ok() && !b.plain_root().id && b.plain_root().name.empty());
#ifndef DENSITY_SLOT
                check(b.address_stable() && b.maximum_capacity() == 4194240);
#endif
                b.root().id() = i + 1;
                check(b.root().name().assign("alice"));
            }
            for (U i = 0; i < n; ++i)
                check(data[i].plain_root().id == i + 1 && data[i].plain_root().name.view() == "alice" &&
                      data[i].raw().arena()->used_end == 72);
            write += ns(t);
            if (pass == 0) live = sample();
            t = Clock::now();
            for (U i = 0; i < n; ++i) std::destroy_at(data + i);
            destroy += ns(t);
        }
        const auto after = stable_cache_stats();
        const auto mem = sample();
        std::printf("%u,%u,%u,%lld,%lld,%lld,%lld,%llu,%llu,%zu,%zu,%zu,%lld,%lld,%lld,%lld\n",
                    unsigned(XBUFFER_NO_EXCEPTIONS), n, loops, create, write, destroy, trim,
                    Q(after.hits - before.hits), Q(after.misses - before.misses), after.cached_blocks,
                    after.cached_accessible_bytes + after.cached_blocks * 64, after.cached_mapped_bytes,
                    n ? live.priv - base.priv : 0, n ? live.ws - base.ws : 0,
                    mem.priv - base.priv, mem.ws - base.ws);
    }
    alloc.deallocate(data, peak);
}
