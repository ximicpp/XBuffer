// A matched prefix for skew and round robin. Keep allocation counters,
// end-to-end timing and individual growth samples in separate passes.
#include "xbuffer.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace xbuffer;
using Clock = std::chrono::steady_clock;
using U = std::uint32_t;
using Q = std::uint64_t;
struct Many { XVector<XString> text; };
XBUFFER_RECORD(Many, text)
XBUFFER_REGISTER_SCHEMA_NAME(Many, "fragment.Many")
using B = XBuffer<Many>;
constexpr U limit = 49152, steps = 1024;
static std::string chunks[9];
static volatile U sink;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d\n", __LINE__); std::exit(2); } } while (0)

static Q elapsed(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}

static U field(U j, bool skew) {
    return skew ? (j % 5 ? 0 : 1 + (j / 5) % 8) : j % 9;
}

static B create() {
    auto b = B::create(256, stable(limit));
    auto v = b.root().text();
    CHECK(v.reserve(9));
    for (U i = 0; i < 9; ++i) CHECK(v.emplace_back().valid());
    return b;
}

static U batch(bool skew) {
    auto b = create();
    auto v = b.root().text();
    for (U j = 0; j < steps; ++j) {
        const U i = field(j, skew);
        CHECK(v[i].append(chunks[i]));
    }
    U total = 0;
    for (const auto& s : b.plain_root().text) total += s.size();
    CHECK(total == 31 * steps && b.ok());
    return total;
}

static void probe(bool skew, bool cold) {
    auto b = create();
    auto v = b.root().text();
    const auto* const base = b.raw().data();
    const auto epoch = b.raw().epoch();
    const auto& text = b.plain_root().text;
    U moves = 0, copied = 0, logical = 0, enabled = 0, growth = 0;
    std::string expected[9];
    for (U j = 0;; ++j) {
        const U i = field(j, skew);
        const auto& s = text[i];
        auto* old = s.data();
        const auto cap = s.capacity(), len = s.size();
        const auto before = b.get_size(), pages = b.accessible_bytes();
        const bool ok = v[i].append(chunks[i]);
        CHECK(b.raw().data() == base && b.raw().epoch() == epoch);
        if (!ok) CHECK(b.error() == XErrc::capacity_exceeded && s.capacity() == cap && s.data() == old);
        else {
            expected[i] += chunks[i];
            if (len && old != s.data()) { ++moves; copied += len; }
            growth += cap != s.capacity();
            logical += before != b.get_size();
            enabled += pages != b.accessible_bytes();
        }
        if (ok && j + 1 != steps && j + 1 != 400) continue;
        for (U k = 0; k < 9; ++k) CHECK(text[k].view() == expected[k]);
        std::printf("trace,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%zu,%zu,%zu,%zu\n",
                    U(skew), U(cold), j + U(ok), moves, copied, growth, logical, enabled,
                    b.raw().arena()->used_end, b.raw().arena()->free_bytes, b.get_size(),
                    b.accessible_bytes() + 64, b.mapped_bytes(), b.reserved_bytes());
        if (!ok) { b.clear_error(); CHECK(j >= steps && b.try_save_verified()); break; }
    }
}

static void sample_growth(bool skew, std::vector<Q>& samples) {
    auto b = create();
    auto v = b.root().text();
    for (U j = 0; j < steps; ++j) {
        const U i = field(j, skew);
        const auto& s = b.plain_root().text[i];
        if (s.size() + 31 > s.capacity()) {
            const auto t = Clock::now();
            CHECK(v[i].append(chunks[i]));
            samples.push_back(elapsed(t));
        } else CHECK(v[i].append(chunks[i]));
    }
}

static Q percentile(const std::vector<Q>& v, U rank) {
    return v[(v.size() * rank + 99) / 100 - 1];
}

#ifndef XBUFFER_BENCH_SKEW_NO_MAIN
int main(int argc, char** argv) {
    CHECK(argc == 2);
    const auto n = std::atoi(argv[1]);
    CHECK(n >= 0);
    for (U i = 0; i < 9; ++i) chunks[i].assign(31, char('a' + i));
    for (bool skew : {false, true}) for (bool cold : {true, false}) {
        trim_stable_cache();
        if (!cold) for (int j = 0; j < 3; ++j) sink = batch(skew);
        if (!n) { probe(skew, cold); continue; }
        std::vector<Q> all, growth;
        all.reserve(n);
        growth.reserve(n * 128u);
        for (int i = 0; i < n; ++i) {
            if (cold) trim_stable_cache();
            const auto start = Clock::now();
            sink = batch(skew);
            all.push_back(elapsed(start));
        }
        for (int i = 0; i < n; ++i) {
            if (cold) trim_stable_cache();
            sample_growth(skew, growth);
        }
        std::sort(all.begin(), all.end());
        std::sort(growth.begin(), growth.end());
        CHECK(!growth.empty());
        std::printf("time,%u,%u,%d,%llu,%llu,%llu,%zu,%llu,%llu,%llu\n",
                    U(skew), U(cold), n, percentile(all, 50), percentile(all, 95), percentile(all, 99),
                    growth.size(), percentile(growth, 50), percentile(growth, 95), percentile(growth, 99));
    }
    return 0;
}
#endif
