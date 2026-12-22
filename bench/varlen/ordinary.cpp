// Same protocol as varlen.cpp. Use the public checked proxy in both modes.
#include "xbuffer.hpp"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <intrin.h>

using namespace xbuffer;
using U = std::uint32_t;
using Q = std::uint64_t;
struct Small { U id{}, score{}; XString name; XVector<U> ids; };
XBUFFER_RECORD(Small, id, score, name, ids)
XBUFFER_REGISTER_SCHEMA_NAME(Small, "sample.ordinary.Small")
using B = XBuffer<Small>;
using Clock = std::chrono::steady_clock;
static volatile Q sink;
static void check(bool ok) { if (!ok) std::abort(); }
static XBUFFER_DETAIL_INLINE B make_owner() {
#ifdef TEST_STABLE
    return B::create(4096, stable(4 * 1024 * 1024 - 64));
#else
    return B::create();
#endif
}

template<class F> static void measure(const char* name, int batch, int ms, F fn) {
    const Q gold = fn(batch);
    sink = gold;
    const auto start = Clock::now();
    Q reps = 0, elapsed = 0;
    do {
        const Q v = fn(batch);
        sink = v;
        check(v == gold);
        ++reps;
        elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    } while (elapsed < Q(ms) * 1000000);
    std::printf("time %s %.6f %llu %llu %d %llu\n", name, double(elapsed) / (reps * batch),
                (unsigned long long)elapsed, (unsigned long long)reps, batch, (unsigned long long)gold);
}
template<int mode> static Q life(int n) {
    Q sum = 0;
    for (int i = 0; i < n; ++i) {
        auto b = make_owner();
        if constexpr (mode == 1) b.root().score() = U(i + 1);
        check(b.ok());
        sum += b.plain_root().score + 1;
    }
    return sum;
}
template<int mode> static Q fields(int n) {
    auto b = make_owner();
    auto root = b.root();
    root.id() = 17;
    root.score() = 29;
    auto id = root.id();
    Q sum = 0;
    for (int i = 0; i < n; ++i) {
        // Keep independent reads/writes observable without a hardware fence.
        _ReadWriteBarrier();
        if constexpr (mode == 0) sum += b.root().id().get();
        if constexpr (mode == 1) b.root().id() = U(i + 1);
        if constexpr (mode == 2) sum += id.get();
        if constexpr (mode == 3) id = U(i + 1);
        if constexpr (mode == 4) {
            auto r = b.root();
            r.id() += r.score().get();
            sum += r.id().get();
        }
        if constexpr (mode == 5) {
            auto v = i & 1 ? std::string_view("tom") : std::string_view("alice");
            check(b.root().name().assign(v));
            sum += b.plain_root().name.view()[0];
        }
    }
    check(b.ok());
    const auto& r = b.plain_root();
    if constexpr (mode == 1 || mode == 3) check(r.id == U(n));
    if constexpr (mode == 4) check(r.id == 17 + U(n) * 29);
    return sum + r.id;
}
int main(int argc, char** argv) {
    const int ms = argc > 1 ? std::atoi(argv[1]) : 12;
    std::printf("no_exceptions %d\n", XBUFFER_NO_EXCEPTIONS);
    measure("lifetime", 256, ms, life<0>);
    measure("one_write", 256, ms, life<1>);
    measure("read", 8192, ms, fields<0>);
    measure("write", 8192, ms, fields<1>);
    measure("cached_read", 8192, ms, fields<2>);
    measure("cached_write", 8192, ms, fields<3>);
    measure("read_write", 8192, ms, fields<4>);
    measure("short", 2048, ms, fields<5>);
}
