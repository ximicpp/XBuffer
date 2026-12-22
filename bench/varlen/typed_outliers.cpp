// Win64. Write every record before a subset needs a larger explicit limit.
#include "xbuffer.hpp"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

using namespace xbuffer;
using U = std::uint32_t;
using Clock = std::chrono::steady_clock;
struct Small { U id{}, score{}; XString name; XVector<U> ids; };
XBUFFER_RECORD(Small, id, score, name, ids)
XBUFFER_REGISTER_SCHEMA_NAME(Small, "sample.ordinary.Small")
#ifdef TYPED_SMALL
template<> inline constexpr std::size_t xbuffer::default_maximum_capacity<Small> = 960;
#endif
using B = XBuffer<Small>;

static void check(bool ok) { if (!ok) std::abort(); }
static long long memory() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    return static_cast<long long>(m.PrivateUsage);
}

int main(int argc, char** argv) {
    check(argc == 3);
    const U period = std::atoi(argv[1]);
    const bool observe = std::atoi(argv[2]) != 0;
    const U count = 16384;
    const std::string body(6000, 'x');
    const auto baseline = memory();
    for (unsigned wave = 0; wave != 3; ++wave) {
        unsigned changed = 0, large = 0;
        const auto start = Clock::now();
        std::vector<B> v;
        v.reserve(count);
        for (unsigned i = 0; i < count; ++i) {
            auto& b = v.emplace_back(B::create());
            b.root().id() = i + 1;
            check(b.root().name().assign("alice"));
        }
        // The application discovers these outliers after writing the id.
        for (U i = 0; period && i < count; i += period) {
            auto& b = v[i];
            auto name = b.root().name();
            const auto before = reinterpret_cast<std::uintptr_t>(b.raw().data());
            if (b.maximum_capacity() < body.size()) {
                check(static_cast<bool>(b.set_maximum_capacity(4194240)));
                check(!name.valid());
                ++changed;
            } else check(name.valid());
            const auto* p = b.raw().data();
            check(b.root().name().assign(body) && p == b.raw().data());
            check(before == reinterpret_cast<std::uintptr_t>(p) || !name.valid());
            ++large;
        }
        for (U i = 0; i < count; ++i) {
            const auto& root = v[i].plain_root();
            check(root.id == i + 1);
            check(period && i % period == 0 ? root.name.view() == body : root.name.view() == "alice");
        }
        const auto live = observe ? memory() - baseline : 0;
        std::vector<B>().swap(v);
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
        std::printf("%u,%u,%u,%u,%lld,%lld\n", wave, count, large, changed, ns, live);
    }
    trim_stable_cache();
}
