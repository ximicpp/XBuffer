// Windows x64. Same live population and work, with or without the public hint.
// Every hint addresses an owner whose lifetime extends to the current pass.
#include "xbuffer.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <numeric>
#include <vector>
using namespace xbuffer;
using U = std::uint32_t;
using Q = unsigned long long;
using Clock = std::chrono::steady_clock;
struct Small { U id{}, score{}; XString name; XVector<U> ids; };
XBUFFER_RECORD(Small, id, score, name, ids)
XBUFFER_REGISTER_SCHEMA_NAME(Small, "sample.ordinary.Small")
using B = XBuffer<Small>;

static void check(bool ok) { if (!ok) std::abort(); }
static B make_owner(U limit) {
#ifdef DENSITY_SLOT
    return limit ? B::create(256, maximum_capacity(limit)) : B::create();
#else
    return limit ? B::create(256, stable(limit)) : B::create();
#endif
}

// Also inspect the emitted code in isolation, without the benchmark loops.
extern "C" __declspec(dllexport) void hint_owner(const B& b) { b.prefetch_for_update(); }

template<class F>
static Q visit(B* data, const std::vector<U>& indices, U ahead, F op) {
    const U n = static_cast<U>(indices.size());
    const auto start = Clock::now();
    U i = 0;
    if (ahead) {
        for (; i < n - ahead; ++i) {
            data[indices[i + ahead]].prefetch_for_update();
            op(data[indices[i]], indices[i]);
        }
    }
    for (; i < n; ++i) op(data[indices[i]], indices[i]);
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}

int main(int argc, char** argv) {
    check(argc >= 6);
    const U n = std::atoi(argv[1]), limit = std::atoi(argv[2]), shuffle = std::atoi(argv[3]);
    const U mask = std::atoi(argv[4]);
    check(n && n <= 131072 && shuffle <= 1 && mask <= 7);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    check(info.dwPageSize == 4096 && detail::OwnerMap::ready());
    std::allocator<B> allocator;
    auto* data = allocator.allocate(n);
    std::memset(static_cast<void*>(data), 0, n * sizeof(B));
    std::vector<U> indices(n);
    std::iota(indices.begin(), indices.end(), 0u);
    if (shuffle) {
        U state = 0x57a8u;
        for (U k = n; k > 1; --k) {
            state = state * 1664525u + 1013904223u;
            std::swap(indices[k - 1], indices[(Q(state) * k) >> 32]);
        }
    }
    for (int a = 5; a < argc; ++a) {
        const U ahead = std::atoi(argv[a]);
        check(ahead <= n);
        const auto start = Clock::now();
        for (U i = 0; i < n; ++i) ::new (data + i) B(make_owner(limit));
        const Q create = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
        auto* base = data[0].raw().data();
        auto write = visit(data, indices, mask & 1 ? ahead : 0, [](B& b, U i) {
            check(b.ok() && !b.plain_root().id && b.plain_root().name.empty());
            b.root().id() = i + 1;
            check(b.root().name().assign("alice"));
        });
        auto read = visit(data, indices, mask & 2 ? ahead : 0, [](B& b, U i) {
            check(b.plain_root().id == i + 1 && b.plain_root().name.view() == "alice" &&
                  b.raw().arena()->used_end == 72);
        });
        check(data[0].raw().data() == base);
        auto stale = data[0].root().id();
        check(stale.get() == 1);
        auto destroy = visit(data, indices, mask & 4 ? ahead : 0, [](B& b, U) { std::destroy_at(&b); });
        check(!stale.valid());
        std::printf("%u,%u,%u,%u,%u,%u,%d,%llu,%llu,%llu,%llu\n",
                    U(XBUFFER_NO_EXCEPTIONS), n, limit, shuffle, mask, ahead, a - 5, create, write, read, destroy);
    }
    allocator.deallocate(data, n);
    trim_stable_cache();
    trim_slot_storage();
}
