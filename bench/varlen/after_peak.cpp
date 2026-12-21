// Win64. Run a large burst, then a smaller working set on the same
// thread. Keep it alive but quiescent while another thread uses the pool
// budget. No two threads touch an owner or run a timer at the same time.
#include "xbuffer.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <thread>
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

static PROCESS_MEMORY_COUNTERS_EX memory() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    return m;
}

static void wave(B* data, U n) {
    for (U j = 0; j < n; ++j) {
        auto& b = *::new (data + j) B(B::create());
        check(b.ok() && !b.plain_root().id && b.plain_root().name.empty());
        b.root().id() = j + 1;
        check(b.root().name().assign("alice"));
    }
    for (U j = 0; j < n; ++j) {
        check(data[j].plain_root().id == j + 1 && data[j].plain_root().name.view() == "alice");
        check(data[j].raw().arena()->used_end == 72);
        std::destroy_at(data + j);
    }
}

int main(int argc, char** argv) {
    check(argc == 5);
    const U peak = std::atoi(argv[1]), width = std::atoi(argv[2]);
    const U ops = std::atoi(argv[3]), peer = std::atoi(argv[4]);
    check(peak && peak <= 131072 && width && width <= peak && ops && !(ops % width) && peer && peer <= peak);
    std::allocator<B> alloc;
    B* data = alloc.allocate(peak);
    std::memset(static_cast<void*>(data), 0, peak * sizeof(B));
    const auto base = memory();
    check(xbuffer::detail::OwnerMap::ready());
    const auto step = [&](const char* label, U n, U total) {
        const auto before = xbuffer::stable_cache_stats();
        const auto start = Clock::now();
        if (n) {
            for (U i = 0; i < total; i += n) wave(data, n);
        } else {
            xbuffer::trim_slot_storage();
            xbuffer::trim_stable_cache();
        }
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
        const auto s = xbuffer::stable_cache_stats();
        const auto m = memory();
        std::printf("%s,%u,%u,%lld,%llu,%llu,%llu,%llu,%llu,%lld,%lld,%d\n",
                    label, n, total, static_cast<long long>(ns),
                    Q(s.hits - before.hits), Q(s.misses - before.misses), Q(s.cached_blocks),
                    Q(s.cached_accessible_bytes + 64 * s.cached_blocks), Q(s.cached_mapped_bytes),
                    static_cast<long long>(m.PrivateUsage) - static_cast<long long>(base.PrivateUsage),
                    static_cast<long long>(m.WorkingSetSize) - static_cast<long long>(base.WorkingSetSize),
                    XBUFFER_NO_EXCEPTIONS);
    };
    step("peak", peak, peak);
    step("steady", width, ops);
    std::thread other([&] {
        step("peer0", peer, peer);
        step("peer1", peer, peer);
        step("peer2", peer, peer);
        step("peer_trim", 0, 0);
    });
    other.join();
    step("host_trim", 0, 0);
    alloc.deallocate(data, peak);
}
