// Separate transfer of a factory result from reallocation of host storage.
#include "xbuffer.hpp"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

using namespace xbuffer;
using U = std::uint32_t;
using Q = unsigned long long;
using Clock = std::chrono::steady_clock;
struct Small { U id{}, score{}; XString name; XVector<U> ids; };
XBUFFER_RECORD(Small, id, score, name, ids)
XBUFFER_REGISTER_SCHEMA_NAME(Small, "sample.ordinary.Small")
using B = XBuffer<Small>;
constexpr U count = 65536;

static void check(bool ok) { if (!ok) std::abort(); }
static Q ns(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}

static B make_owner(U cap) {
#ifdef DENSITY_SLOT
    return cap ? B::create(256, maximum_capacity(cap)) : B::create();
#else
    return cap ? B::create(256, stable(cap)) : B::create();
#endif
}

struct Entry {
    B owner;
    explicit Entry(B&& value) noexcept : owner(std::move(value)) {}
    explicit Entry(U cap) : owner(make_owner(cap)) {}
};
static_assert(sizeof(Entry) == sizeof(B) && alignof(Entry) == alignof(B));

int main(int argc, char** argv) {
    check(argc == 4 && detail::OwnerMap::ready());
    const U cap = std::atoi(argv[1]), direct = std::atoi(argv[2]), keep = std::atoi(argv[3]);
    check(direct <= 1 && keep <= 1);
    std::vector<Entry> v;
    struct Times { Q reserve, create, work, destroy, release; };
    Times t[4]{};
    for (auto& wave : t) {
        auto start = Clock::now();
        v.reserve(count);
        wave.reserve = ns(start);
        start = Clock::now();
        if (direct) {
            for (U i = 0; i < count; ++i) v.emplace_back(cap);
        } else {
            for (U i = 0; i < count; ++i) v.emplace_back(make_owner(cap));
        }
        wave.create = ns(start);
        start = Clock::now();
        for (U i = 0; i < count; ++i) {
            auto& b = v[i].owner;
            check(b.ok() && !b.plain_root().id && b.plain_root().name.empty());
            b.root().id() = i + 1;
            check(b.root().name().assign("alice"));
        }
        for (U i = 0; i < count; ++i) {
            auto& b = v[i].owner;
            check(b.plain_root().id == i + 1 && b.plain_root().name.view() == "alice");
            check(b.raw().arena()->used_end == 72);
        }
        wave.work = ns(start);
        start = Clock::now();
        v.clear();
        wave.destroy = ns(start);
        start = Clock::now();
        if (!keep || &wave == &t[3]) std::vector<Entry>().swap(v);
        wave.release = ns(start);
    }
    check(v.capacity() == 0);
    U i = 0;
    for (auto w : t)
        std::printf("%u,%u,%u,%u,%u,%u,%zu,%llu,%llu,%llu,%llu,%llu\n",
                    U(XBUFFER_NO_EXCEPTIONS), count, cap, direct, keep, i++, sizeof(B),
                    w.reserve, w.create, w.work, w.destroy, w.release);
}
