// Compare independent lifetimes with reusing a fixed population in place.
// Keep the vector's allocation in both cases. Include every owner destructor.
#include "xbuffer.hpp"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <psapi.h>
#include <vector>
#pragma comment(lib, "psapi.lib")

using namespace xbuffer;
using U = std::uint32_t;
using Q = unsigned long long;
using Clock = std::chrono::steady_clock;
struct Small { U id{}, score{}; XString name; XVector<U> ids; };
XBUFFER_RECORD(Small, id, score, name, ids)
XBUFFER_REGISTER_SCHEMA_NAME(Small, "sample.ordinary.Small")
using B = XBuffer<Small>;
struct Entry {
    B owner = B::create();
};
static_assert(sizeof(Entry) == sizeof(B));

static void check(bool ok) { if (!ok) std::abort(); }
static long long memory() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    return static_cast<long long>(m.PrivateUsage);
}
static Q ns(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}

int main(int argc, char** argv) {
    check(argc == 3);
    const U n = std::atoi(argv[1]);
    const bool reuse = std::atoi(argv[2]) != 0;
    check(n && n <= 131072);
    constexpr unsigned waves = 4;
    struct Row {
        Q create, write, retire;
        long long live, idle;
    } rows[waves]{};
    const auto initial = memory();
    check(detail::OwnerMap::ready());
    std::vector<Entry> v;
    auto start = Clock::now();
    v.reserve(n);
    const auto reserve = ns(start);
    for (unsigned wave = 0; wave < waves; ++wave) {
        auto& row = rows[wave];
        start = Clock::now();
        if (v.empty()) v.resize(n);
        row.create = ns(start);
        start = Clock::now();
        auto id = v.front().owner.root().id();
        auto* const base = v.front().owner.raw().data();
        for (U j = 0; j < n; ++j) {
            auto& b = v[j].owner;
            check(b.ok() && !b.plain_root().id && b.plain_root().name.empty());
            b.root().id() = j + 1 + wave;
            check(b.root().name().assign("alice"));
        }
        for (U j = 0; j < n; ++j) {
            auto& b = v[j].owner;
            check(b.plain_root().id == j + 1 + wave && b.plain_root().name.view() == "alice");
            check(b.raw().arena()->used_end == 72);
        }
        check(id.get() == 1 + wave);
        row.write = ns(start);
        row.live = memory() - initial;
        start = Clock::now();
        if (reuse && wave + 1 < waves) {
            for (auto& e : v) e.owner.reset();
        } else {
            v.clear();
        }
        row.retire = ns(start);
        check(!id.valid());
        if (!v.empty()) check(v.front().owner.raw().data() == base);
        row.idle = memory() - initial;
    }
    start = Clock::now();
    std::vector<Entry>().swap(v);
    const auto release = ns(start);
    start = Clock::now();
    trim_stable_cache();
    trim_slot_storage();
    const auto trim = ns(start);
    const auto end = memory() - initial;
    unsigned w = 0;
    for (auto r : rows)
        std::printf("%d,%u,%d,%u,%llu,%llu,%llu,%llu,%llu,%llu,%lld,%lld,%lld\n",
                    int(XBUFFER_NO_EXCEPTIONS), n, int(reuse), w++, reserve, r.create,
                    r.write, r.retire, release, trim, r.live, r.idle, end);
}
