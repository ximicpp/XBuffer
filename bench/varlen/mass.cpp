// MSVC x64, fresh process per size and revision. Observation outside timing.
#include "xbuffer.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <memory>
#include <new>
#include <string_view>
#include <vector>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

using namespace xbuffer;
using U = std::uint32_t;
using Q = std::uint64_t;
struct Small { U id{}, score{}; XString name; XVector<U> ids; };
XBUFFER_RECORD(Small, id, score, name, ids)
XBUFFER_REGISTER_SCHEMA_NAME(Small, "sample.ordinary.Small")
using B = XBuffer<Small>;
using Clock = std::chrono::steady_clock;
static void check(bool ok) { if (!ok) std::abort(); }
#if defined(MIXED_LIMITS)
static U mixed_limit(U pattern, U i, U n) {
    constexpr U four[] = {0, 960, 4032, 448};
    switch (pattern) {
    case 1: return i % 2 ? 960 : 0;
    case 2: return i % 2 ? 961 : 960;
    case 3: return four[i % 4];
    case 4: return i < n / 2 ? 960 : 0;
    default: std::abort();
    }
}
#endif
static B make_owner(U initial) {
#if defined(DENSITY_SLOT)
    return initial ? B::create(256, maximum_capacity(initial)) : B::create();
#elif defined(DENSITY_STABLE)
    return initial ? B::create(256, stable(initial)) : B::create();
#elif defined(SAME_LIMIT)
    return B::create(initial ? initial : 4032, stable(4194240));
#elif defined(OLD_STABLE)
    return B::create(initial ? initial : 4096, stable());
#else
    return initial ? B::create(initial) : B::create();
#endif
}
static Q ns(Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count();
}
struct Mem { Q bytes, ws; };
static Mem memory() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    return {m.PrivateUsage, m.WorkingSetSize};
}
static void measure(const char* phase, U pass, Mem base, std::vector<Q>& roots, Q used, Q logical) {
    // Query every committed page of every distinct storage allocation,
    // including latent slots in chunks. A released root has no allocation.
    Q mapped = 0, committed = 0, resident = 0;
    PSAPI_WORKING_SET_EX_INFORMATION q[1024]{};
    U at = 0;
    auto flush = [&] {
        if (!at) return;
        check(!!QueryWorkingSetEx(GetCurrentProcess(), q, DWORD(at * sizeof q[0])));
        for (U j = 0; j < at; ++j) resident += Q(q[j].VirtualAttributes.Valid) * 4096;
        at = 0;
    };
    for (Q start : roots) {
        MEMORY_BASIC_INFORMATION info{};
        const auto before = mapped, charge = committed, present = resident;
        auto p = start;
        while (VirtualQuery(reinterpret_cast<void*>(p), &info, sizeof info) &&
               reinterpret_cast<Q>(info.AllocationBase) == start) {
            check(reinterpret_cast<Q>(info.BaseAddress) == p && info.RegionSize);
            mapped += info.RegionSize;
            if (info.State == MEM_COMMIT) {
                committed += info.RegionSize;
                for (Q k = p; k < p + info.RegionSize; k += 4096) {
                    q[at++].VirtualAddress = reinterpret_cast<void*>(k);
                    if (at == 1024) flush();
                }
            }
            p += info.RegionSize;
        }
        // A released range can have been repurposed by the process heap.
        // Only the original aligned mapping geometry belongs in this set.
        if ((mapped - before) % (4u << 20)) {
            mapped = before;
            committed = charge;
            resident = present;
            at = 0;
        } else {
            flush();
        }
    }
    flush();
    const auto m = memory();
    Q cached = 0, cache_map = 0, cache_commit = 0, hits = 0, misses = 0;
#ifndef BASE_MAIN
    const auto s = stable_cache_stats();
    cached = s.cached_blocks;
    cache_map = s.cached_mapped_bytes;
    cache_commit = s.cached_accessible_bytes + cached * 64;
    hits = s.hits;
    misses = s.misses;
#endif
    const auto slots = slot_storage_stats();
    std::printf("mem,%u,%s,%llu,%llu,%llu,%llu,%llu,%lld,%lld,%llu,%llu,%llu,%llu,%llu,%llu\n",
                pass, phase, used, logical, mapped, committed, resident, (long long)m.bytes - (long long)base.bytes,
                (long long)m.ws - (long long)base.ws, cached, cache_map, cache_commit, hits, misses,
                Q(slots.chunks) * (4u << 20));
}
int main(int argc, char** argv) {
    check(argc == 5);
    const U n = std::atoi(argv[1]), initial = std::atoi(argv[2]), cycles = std::atoi(argv[3]);
    const bool observe = std::atoi(argv[4]) != 0;
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    check(info.dwPageSize == 4096 && n && n <= 131072 && cycles && n % 64 == 0);
    std::allocator<B> alloc;
    B* data = alloc.allocate(n);
    std::memset(static_cast<void*>(data), 0, sizeof(B) * n);
    std::vector<Q> roots(n);
    roots.clear();
    std::vector<Q> create(n / 64), destroy(n / 64);
    auto before = memory();
    check(detail::OwnerMap::ready());
    const auto base = memory();
    std::printf("start,%zu,%llu,%llu,%d\n", sizeof(B), base.bytes - before.bytes, base.ws, XBUFFER_NO_EXCEPTIONS);
    for (U pass = 0; pass < cycles; ++pass) {
        auto t = Clock::now();
        for (U batch = 0; batch < n; batch += 64) {
            auto t0 = Clock::now();
#if defined(MIXED_LIMITS)
            for (U i = batch; i < batch + 64; ++i)
                ::new (data + i) B(make_owner(mixed_limit(initial, i, n)));
#else
            for (U i = batch; i < batch + 64; ++i) ::new (data + i) B(make_owner(initial));
#endif
            create[batch / 64] = ns(t0);
        }
        const auto created = ns(t);
#if defined(DENSITY_SLOT) || defined(DENSITY_STABLE)
        const auto work = Clock::now();
#endif
        Q used = 0, logical = 0;
        for (U i = 0; i < n; ++i) {
            B& b = data[i];
            check(b.ok() && !b.plain_root().id && b.plain_root().name.empty());
#if defined(MIXED_LIMITS)
            const auto limit = mixed_limit(initial, i, n);
            if (limit) check(b.maximum_capacity() == limit);
#endif
            b.root().id() = i + 1;
            check(b.root().name().assign("alice"));
            used += b.raw().arena()->used_end;
            logical += b.get_size();
            if (observe) {
                MEMORY_BASIC_INFORMATION region{};
                check(!!VirtualQuery(b.raw().data(), &region, sizeof region));
                roots.push_back(reinterpret_cast<Q>(region.AllocationBase));
            }
        }
        for (U i = 0; i < n; ++i)
            check(data[i].plain_root().id == i + 1 && data[i].plain_root().name.view() == "alice");
#if defined(DENSITY_SLOT) || defined(DENSITY_STABLE)
        const auto checked = ns(work);
#endif
        if (observe) {
            std::sort(roots.begin(), roots.end());
            roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
            measure("live", pass, base, roots, used, logical);
        }
        t = Clock::now();
        for (U batch = 0; batch < n; batch += 64) {
            auto t0 = Clock::now();
            for (U i = batch; i < batch + 64; ++i) std::destroy_at(data + i);
            destroy[batch / 64] = ns(t0);
        }
        const auto destroyed = ns(t);
#if defined(DENSITY_SLOT) || defined(DENSITY_STABLE)
        std::printf("work,%u,%.4f,%.4f\n", pass, double(checked) / n,
                    double(created + checked + destroyed) / n);
#endif
        std::sort(create.begin(), create.end());
        std::sort(destroy.begin(), destroy.end());
        const auto p99 = (create.size() * 99 + 99) / 100 - 1;
        std::printf("time,%u,%.4f,%.4f,%.4f,%.4f,%llu\n", pass, double(created) / n,
                    double(destroyed) / n, create[p99] / 64., destroy[p99] / 64., used);
        if (observe) measure("idle", pass, base, roots, 0, 0);
    }
    auto t = Clock::now();
    trim_slot_storage();
#ifndef BASE_MAIN
    trim_stable_cache();
#endif
    std::printf("trim,%llu\n", ns(t));
    if (observe) measure("trim", cycles, base, roots, 0, 0);
    alloc.deallocate(data, n);
}
