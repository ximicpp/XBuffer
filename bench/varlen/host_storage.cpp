// Windows x64. Include the public host array, its moves and its release.
// Numerical workload matches mass.cpp. Take memory samples in separate runs.
#include "xbuffer.hpp"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <psapi.h>
#include <vector>
#pragma comment(lib, "psapi.lib")

using U = std::uint32_t;
using Q = unsigned long long;
using Clock = std::chrono::steady_clock;
using namespace xbuffer;
struct Small { U id{}, score{}; XString name; XVector<U> ids; };
XBUFFER_RECORD(Small, id, score, name, ids)
XBUFFER_REGISTER_SCHEMA_NAME(Small, "sample.ordinary.Small")
using B = XBuffer<Small>;

static void check(bool ok) { if (!ok) std::abort(); }

struct Memory { long long priv{}, resident{}, peak{}; };
static Memory snapshot() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    return {static_cast<long long>(m.PrivateUsage), static_cast<long long>(m.WorkingSetSize),
            static_cast<long long>(m.PeakPagefileUsage)};
}

static B make_owner(U limit) {
#ifdef DENSITY_SLOT
    return limit ? B::create(256, maximum_capacity(limit)) : B::create();
#else
    return limit ? B::create(256, stable(limit)) : B::create();
#endif
}

static Q ns(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}

int main(int argc, char** argv) {
    check(argc == 5);
    const U n = std::atoi(argv[1]), limit = std::atoi(argv[2]);
    const bool reserve = std::atoi(argv[3]) != 0, observe = std::atoi(argv[4]) != 0;
    check(n >= 2 && n <= 131072);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    check(info.dwPageSize == 4096);
    const auto initial = snapshot();
    check(detail::OwnerMap::ready());
    const auto indexed = snapshot();
    struct Phase {
        Q create, write, destroy, moved, capacity;
        Memory live, idle;
    } phases[3]{};
    for (auto& phase : phases) {
        auto start = Clock::now();
        std::vector<B> owners;
        if (reserve) owners.reserve(n);
        owners.emplace_back(make_owner(limit));
        const auto* first_base = owners[0].raw().data();
        auto id = owners[0].root().id();
        id = 1;
        for (U j = 1; j < n; ++j) {
            if (owners.size() == owners.capacity()) phase.moved += owners.size();
            owners.emplace_back(make_owner(limit));
        }
        phase.create = ns(start);
        phase.capacity = owners.capacity();
        start = Clock::now();
        check(owners[0].raw().data() == first_base && id.get() == 1);
        for (U j = 0; j < n; ++j) {
            auto& b = owners[j];
            check(b.ok() && b.plain_root().name.empty());
            if (j) {
                check(!b.plain_root().id);
                b.root().id() = j + 1;
            }
            check(b.root().name().assign("alice"));
        }
        for (U j = 0; j < n; ++j) {
            auto& b = owners[j];
            check(b.plain_root().id == j + 1 && b.plain_root().name.view() == "alice");
            check(b.raw().arena()->used_end == 72);
        }
        phase.write = ns(start);
        if (observe) phase.live = snapshot();
        start = Clock::now();
        std::vector<B>().swap(owners);
        phase.destroy = ns(start);
        check(!id.valid());
        if (observe) phase.idle = snapshot();
    }
    const auto start = Clock::now();
    trim_stable_cache();
    trim_slot_storage();
    const auto trim = ns(start);
    const auto final = snapshot();
    U cycle = 0;
    for (const auto& p : phases) {
        std::printf("%u,%u,%u,%u,%u,%u,%zu,%llu,%llu,%llu,%llu,%llu,%llu,%lld,%lld,%lld,%lld,%lld,%lld\n",
                    U(XBUFFER_NO_EXCEPTIONS), n, limit, U(reserve), U(observe), cycle++, sizeof(B),
                    p.capacity, p.moved, p.create, p.write, p.destroy, trim,
                    indexed.priv - initial.priv,
                    observe ? p.live.priv - initial.priv : 0,
                    observe ? p.live.resident - initial.resident : 0,
                    observe ? p.live.peak - initial.priv : 0,
                    observe ? p.idle.priv - initial.priv : 0, final.priv - initial.priv);
    }
}
