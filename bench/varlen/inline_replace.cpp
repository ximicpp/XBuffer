// Dynamic-size inline replacements through the public proxy. See G16_ACCESS.md.
#include "xbuffer.hpp"
#include <array>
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

// Keep the same routine for every length pattern. Prepare the source views
// outside timing. A varying suffix checks the byte that tends to be dropped.
static std::array<std::string_view, 2048> inputs;
static Q replace(int n) {
    auto b = make_owner();
    Q sum = 0;
    for (int i = 0; i < n; ++i) {
        _ReadWriteBarrier();
        auto v = inputs[i];
        check(b.root().name().assign(v));
        auto actual = b.plain_root().name.view();
        check(!actual.empty());
        sum += static_cast<unsigned char>(actual.back()) + actual.size();
    }
    check(b.ok() && b.plain_root().name.view() == inputs.back());
    return sum;
}

int main(int argc, char** argv) {
    int ms = argc > 1 ? std::atoi(argv[1]) : 12;
    std::printf("no_exceptions %d\n", XBUFFER_NO_EXCEPTIONS);
    constexpr std::string_view bytes = "abcdefghijklmnopqrstuvwxyz";
    U state = 39517;
    for (U length = 0; length <= 11; ++length) {
        Q expected = 0;
        for (auto& v : inputs) {
            state = state * 1664525u + 1013904223u;
            const U count = length == 0 ? 1 + (state >> 16) % 10 :
                            length == 11 ? 1 + (state >> 16) % 3 : length;
            v = bytes.substr(state & 15u, count);
            expected += static_cast<unsigned char>(v.back()) + v.size();
        }
        {
            auto b = make_owner();
            for (auto v : inputs) {
                check(b.root().name().assign(v));
                check(b.plain_root().name.view() == v);
            }
        }
        check(replace(int(inputs.size())) == expected);
        char label[16];
        std::snprintf(label, sizeof label, "length%u", length);
        measure(label, int(inputs.size()), ms, replace);
    }
}
