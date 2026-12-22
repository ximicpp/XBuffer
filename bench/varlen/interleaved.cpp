// Build the same cases for the two APIs. Without a mode, trace both
// to their stopping points and time full adaptive writes only.
#include "xbuffer.hpp"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

using namespace xbuffer;
using U = std::uint32_t;
using Q = std::uint64_t;
struct Row { XString a, b, c, d; };
XBUFFER_RECORD(Row, a, b, c, d)
XBUFFER_REGISTER_SCHEMA_NAME(Row, "pressure.Row")
using B = XBuffer<Row>;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                            \
            std::exit(2);                                                                                    \
        }                                                                                                    \
    } while (0)

#ifndef FIT_BENCH_MODE
#define FIT_BENCH_MODE 0
#endif
static_assert(FIT_BENCH_MODE >= 0 && FIT_BENCH_MODE <= 2);

struct Case {
    const char* name;
    U limit, fields, chunk, steps;
    bool assign = false, cold = false;
};
constexpr Case cases[] = {
#if FIT_BENCH_MODE == 0
    {"one4k", 4096, 1, 64, 62}, {"two4k", 4096, 2, 64, 62}, {"four4k", 4096, 4, 64, 62},
    {"one64k", 65536, 1, 64, 1022}, {"two64k", 65536, 2, 64, 1022},
    {"four64k", 65536, 4, 64, 1022}, {"four256k", 262144, 4, 256, 1023},
    {"tiny4", 65536, 4, 16, 4088}, {"assign4", 65536, 4, 64, 1022, true},
    {"hot1", 65536, 1, 64, 157, false, true}, {"hot_assign", 65536, 1, 64, 157, true, true},
    {"hot2", 65536, 2, 64, 156, false, true}, {"hot2_assign", 65536, 2, 64, 156, true, true},
    {"hot2_tiny", 65536, 2, 16, 624, false, true},
#endif
    {"one_half", 65536, 1, 64, 511}, {"hot2_partial", 65536, 2, 64, 76, false, true},
    {"four60", 65536, 4, 64, 612}, {"replace75", 65536, 4, 64, 768, true},
    {"half4", 65536, 4, 64, 511}, {"room4", 65536, 4, 64, 128},
};
const std::string input[]{std::string(65536, 'a'), std::string(65536, 'b'),
                          std::string(65536, 'c'), std::string(65536, 'd')};
static volatile Q sink;
template <bool fit, bool trace, class Buffer = B> static Q fill(const Case& c) {
    auto b = Buffer::create(c.limit, maximum_capacity(c.limit));
    auto r = b.root();
    decltype(r.a()) fields[]{r.a(), r.b(), r.c(), r.d()};
    U expected[4]{};
    auto initial = b.raw().arena()->used_end;
    if (c.cold) {
        for (U i = 0; i < 4; ++i) {
            expected[i] = i < c.fields ? 64 : 55296 / (4 - c.fields);
            CHECK(fields[i].assign(std::string_view(input[i]).substr(0, expected[i])));
        }
    }
    auto epoch = b.raw().epoch();
    U moves = 0, peak = 0, last = b.raw().arena()->used_end;
    Q copied = 0;
    U k = 0;
    for (; k < c.steps; ++k) {
        U j = k % c.fields;
        const auto part = std::string_view(input[j]).substr(0, c.assign ? expected[j] + c.chunk : c.chunk);
        auto& field = fields[j];
        bool ok;
        if constexpr (fit) ok = c.assign ? b.assign_fit(field, part) : b.append_fit(field, part);
        else ok = c.assign ? field.assign(part) : field.append(part);
        if (!ok) {
            CHECK(!fit && trace && FIT_BENCH_MODE == 0 && b.error() == XErrc::capacity_exceeded);
            b.clear_error();
            break;
        }
        expected[j] += c.chunk;
        if constexpr (trace) {
            const auto used = b.raw().arena()->used_end;
            CHECK(used <= c.limit);
            if (epoch != b.raw().epoch()) {
                ++moves;
                copied += used;
                epoch = b.raw().epoch();
            }
            if (used > peak) peak = used;
            last = used;
        }
    }
    Q total = 0;
    U dense = initial;
    for (U j = 0; j < 4; ++j) {
        CHECK(fields[j].size() == expected[j]);
        total += expected[j];
        if (expected[j] > XString::inline_max) dense += (expected[j] + 8u) & ~7u;
    }
    CHECK(b.ok());
    if constexpr (trace) {
        auto wire = b.try_save_verified();
        CHECK(wire);
        auto copy = B::try_load(wire.value());
        CHECK(copy);
        auto v = copy->root();
        decltype(v.a()) got[]{v.a(), v.b(), v.c(), v.d()};
        for (U j = 0; j < 4; ++j) {
            auto want = std::string_view(input[j]).substr(0, expected[j]);
            CHECK(got[j] == want && fields[j] == want);
        }
        CHECK(dense <= last && last <= peak && peak <= c.limit);
        std::printf("trace %zu %d %u %llu %u %u %u %u %llu\n", std::size_t(&c - cases), int(fit), k,
                    (unsigned long long)total, dense, last, peak, moves, (unsigned long long)copied);
    }
    return total;
}
template <bool fit> void measure(const Case& c, int ms) {
    using Clock = std::chrono::steady_clock;
    const auto gold = fill<fit, false>(c);
    auto start = Clock::now();
    Q elapsed = 0, reps = 0;
    do {
        const auto result = fill<fit, false>(c);
        CHECK(result == gold);
        sink = result;
        ++reps;
        elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    } while (elapsed < Q(ms) * 1000000);
    std::printf("time %s %.6f %llu %llu 1 %llu\n", c.name, double(elapsed) / reps,
                (unsigned long long)elapsed, (unsigned long long)reps, (unsigned long long)gold);
}
int main(int argc, char** argv) {
    int ms = argc > 1 ? std::atoi(argv[1]) : 25;
    CHECK(ms >= 0);
    std::printf("no_exceptions %d\n", XBUFFER_NO_EXCEPTIONS);
    for (const auto& c : cases) {
        if (!ms) {
#if FIT_BENCH_MODE != 2
            fill<false, true>(c);
#endif
#if FIT_BENCH_MODE != 1
            fill<true, true>(c);
#endif
        }
        measure<FIT_BENCH_MODE != 1>(c, ms);
    }
}
