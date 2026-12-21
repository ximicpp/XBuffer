// Windows x64. Each owner has exclusive use in each phase. Every worker
// reaches both barriers, including the inactive side of a handoff.
#include "xbuffer.hpp"
#include <barrier>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <thread>
#include <vector>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
using U = std::uint32_t;
using Q = unsigned long long;
using Clock = std::chrono::steady_clock;
struct Small { U id{}, score{}; xbuffer::XString name; xbuffer::XVector<U> ids; };
XBUFFER_RECORD(Small, id, score, name, ids)
XBUFFER_REGISTER_SCHEMA_NAME(Small, "sample.ordinary.Small")
using B = xbuffer::XBuffer<Small>;

static void check(bool ok) {
    if (!ok) std::abort();
}

static long long bytes() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    return static_cast<long long>(m.PrivateUsage);
}

struct alignas(64) Stats {
    Q hits = 0, misses = 0, held = 0;
};

int main(int argc, char** argv) {
#ifdef CONTROL_PROBE
    check(argc == 7);
    const U path = std::atoi(argv[6]);
    check(path <= 2);
#else
    check(argc == 6);
#endif
    const U n = std::atoi(argv[1]), workers = std::atoi(argv[2]);
    const U limit = std::atoi(argv[5]);
    const U handoff = std::atoi(argv[3]), cycles = std::atoi(argv[4]);
    check(n && n <= 131072 && workers && workers <= 4 && !(n % (workers * 16)) &&
          cycles && cycles <= 64 && (!handoff || (workers == 2 && handoff == 1)));
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    check(si.dwPageSize == 4096);
    check(!!SetThreadAffinityMask(GetCurrentThread(), 1ull << 8));
    std::allocator<B> alloc;
    B* const data = alloc.allocate(n);
    std::memset(static_cast<void*>(data), 0, sizeof(B) * n);
    Stats stats[4]{};
    std::vector<std::thread> threads;
    std::barrier sync(static_cast<std::ptrdiff_t>(workers + 1));
#ifdef VM_ONLY
    check(!limit);
    constexpr Q width = 4ull << 20;
    std::vector<char*> pages(n);
#endif
    auto body = [&](U index) {
        check(!!SetThreadAffinityMask(GetCurrentThread(), 1ull << (6 - 2 * index)));
        const U count = handoff ? n : n / workers, start = handoff ? 0 : index * count;
        const bool create = !handoff || index == 0, destroy = !handoff || index == 1;
        auto phase = [&](auto fn) {
            sync.arrive_and_wait();
            fn();
            sync.arrive_and_wait();
        };
        auto observe = [&] {
            const auto s = xbuffer::stable_cache_stats();
            stats[index] = {s.hits, s.misses, s.cached_blocks};
        };
        observe();
        sync.arrive_and_wait();
        for (U pass = 0; pass < cycles; ++pass) {
            phase([&] {
                if (!create) return;
                for (U i = start; i < start + count; ++i) {
#ifdef VM_ONLY
                    auto* p = pages[i];
                    check(VirtualAlloc(p, 4096, MEM_COMMIT, PAGE_READWRITE) == p);
                    volatile char* b = p;
                    b[56] = 1;
                    b[64] = 2;
                    b[128] = 3;
#else
                    if (!limit) {
                        ::new (data + i) B(B::create());
                    } else {
#ifdef SLOT
                        ::new (data + i) B(B::create(256, xbuffer::maximum_capacity(limit)));
#else
                        ::new (data + i) B(B::create(256, xbuffer::stable(limit)));
#endif
                    }
#endif
                }
            });
            phase([&] {
                if (!create) return;
                for (U i = start; i < start + count; ++i) {
#ifdef VM_ONLY
                    volatile char* b = pages[i];
                    check(b[56] == 1 && b[64] == 2 && b[128] == 3);
#else
                    auto& b = data[i];
                    check(b.ok() && !b.plain_root().id && b.plain_root().name.empty());
                    if (limit) check(b.maximum_capacity() == limit);
#ifdef CONTROL_PROBE
                    if (path != 2) {
                        // Same writes, optionally acquiring a control beforehand.
                        if (path == 1) check(b.root().valid());
                        auto& r = b.plain_root();
                        r.id = i + 1;
                        r.name.assign("alice");
                        continue;
                    }
#endif
                    b.root().id() = i + 1;
                    check(b.root().name().assign("alice"));
#endif
                }
            });
            phase([&] {
#ifndef VM_ONLY
                if (destroy) {
                    for (U i = start; i < start + count; ++i) {
                        auto& b = data[i];
                        check(b.plain_root().id == i + 1 && b.plain_root().name.view() == "alice");
                        check(b.raw().arena()->used_end == 72);
                    }
                }
#endif
            });
            phase([&] {
                if (destroy) {
                    for (U i = start; i < start + count; ++i) {
#ifdef VM_ONLY
                        check(!!VirtualFree(pages[i], 4096, MEM_DECOMMIT));
#else
                        std::destroy_at(data + i);
#endif
                    }
                }
            });
            phase(observe);
        }
        phase([] {
            xbuffer::trim_slot_storage();
            xbuffer::trim_stable_cache();
        });
        phase(observe);
        sync.arrive_and_wait();
    };
    for (U i = 0; i < workers; ++i) threads.emplace_back(body, i);
    sync.arrive_and_wait();
    const auto base = bytes();
#ifdef VM_ONLY
    constexpr Q span = width * 16;
    for (U i = 0; i < n; i += 16) {
        auto* next = i ? pages[i - 1] + width : nullptr;
        auto* p = i ? static_cast<char*>(VirtualAlloc(next, span, MEM_RESERVE, PAGE_NOACCESS)) : nullptr;
        if (!p) p = static_cast<char*>(xbuffer::detail::reserve_aligned_windows(span, span, MEM_RESERVE, PAGE_NOACCESS));
        check(p != nullptr);
        for (U j = 0; j < 16; ++j) pages[i + j] = p + j * width;
    }
#else
    check(xbuffer::detail::OwnerMap::ready());
#endif
    auto step = [&] {
        const auto t = Clock::now();
        sync.arrive_and_wait();
        sync.arrive_and_wait();
        return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count();
    };
    Stats prev{};
    for (U pass = 0; pass < cycles; ++pass) {
        const auto make = step();
        const auto write = step();
        const auto verify = step();
        const auto live = bytes() - base;
        const auto drop = step();
        step();
        Stats now{};
        for (auto v : stats) {
            now.hits += v.hits;
            now.misses += v.misses;
            now.held += v.held;
        }
        std::printf("%u,%u,%u,%u,%d,%lld,%lld,%lld,%lld,%llu,%llu,%llu,%lld,%lld\n",
                    n, workers, handoff, pass, XBUFFER_NO_EXCEPTIONS, make, write, verify, drop,
                    now.hits - prev.hits, now.misses - prev.misses, now.held, live, bytes() - base);
        prev = now;
    }
    const auto trim = step();
    step();
    for (auto v : stats) check(!v.held);
#ifdef VM_ONLY
    for (U i = 0; i < n; i += 16) check(!!VirtualFree(pages[i], 0, MEM_RELEASE));
#endif
    std::printf("trim,%lld,%lld\n", trim, bytes() - base);
    sync.arrive_and_wait();
    for (auto& thread : threads) thread.join();
    alloc.deallocate(data, n);
}
