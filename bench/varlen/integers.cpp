// Isolate allocation from in-capacity pushes. Uses the varlen/compare.py
// protocol in a separate executable to keep the original benchmark unchanged.
#include "xbuffer.hpp"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

using namespace xbuffer;
using U = std::uint32_t;
using Q = std::uint64_t;

struct Row {
    U id{};
    XString name;
    XVector<U> values;
};
XBUFFER_RECORD(Row, id, name, values)
XBUFFER_REGISTER_SCHEMA_NAME(Row, "sample.varlen.Row")

using Buffer = XBuffer<Row>;
using Values = decltype(Buffer::create().root().values());
using Clock = std::chrono::steady_clock;
static volatile Q sink;
static void check(bool ok) {
    if (!ok) std::abort();
}

template <class F>
static void measure(const char* name, int batch, int ms, F op) {
    const Q gold = op(batch);
    sink = gold;
    const auto start = Clock::now();
    Q reps = 0, elapsed = 0;
    do {
        const Q result = op(batch);
        check(result == gold);
        sink = result;
        ++reps;
        elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    } while (elapsed < Q(ms) * 1000000);
    std::printf("time %s %.6f %llu %llu %d %llu\n", name, double(elapsed) / (reps * batch),
                (unsigned long long)elapsed, (unsigned long long)reps, batch, (unsigned long long)gold);
}

static Q reserve_only(int n) {
    Q sum = 0;
    for (int i = 0; i < n; ++i) {
        auto b = Buffer::create(4096);
        auto v = b.root().values();
        check(v.reserve(2048) && v.capacity() == 2048 && v.empty());
        sum += v.capacity();
    }
    return sum;
}

// Keep one copy of the loop at the same address for all fill lengths.
static XBUFFER_DETAIL_NOINLINE Q fill(Values& v, U count, U first) {
    for (U j = 0; j < count; ++j) check(v.push_back(first + j));
    check(v.size() == count);
    return v.get(first % count) + v.get(count - 1);
}

static Q reuse(int n, U count) {
    auto b = Buffer::create(4096);
    auto v = b.root().values();
    check(v.reserve(2048));
    const auto used = b.raw().arena()->used_end;
    const auto epoch = b.raw().epoch();
    Q sum = 0;
    for (int i = 0; i < n; ++i) {
        v.clear();
        sum += fill(v, count, U(i));
    }
    check(used == b.raw().arena()->used_end && epoch == b.raw().epoch() && b.ok());
    return sum;
}

static Q alternate(int n) {
    auto b = Buffer::create(4096);
    auto v = b.root().values();
    check(v.reserve(2048));
    auto w = v;
    Q sum = 0;
    for (int i = 0; i < n; ++i) {
        v.clear();
        for (U j = 0; j < 2048; j += 2) {
            check(v.push_back(j));
            check(w.push_back(j + 1));
        }
        check(v.size() == 2048 && w.size() == 2048 && b.ok());
        sum += v.get(2046) + w.get(2047);
    }
    return sum;
}

int main(int argc, char** argv) {
    const int ms = argc > 1 ? std::atoi(argv[1]) : 15;
    check(ms >= 0);
    std::printf("no_exceptions %d\n", XBUFFER_NO_EXCEPTIONS);
    measure("reserve_only", 64, ms, reserve_only);
    measure("reuse64", 512, ms, [](int n) { return reuse(n, 64); });
    measure("reuse512", 128, ms, [](int n) { return reuse(n, 512); });
    measure("reuse2048", 64, ms, [](int n) { return reuse(n, 2048); });
    measure("alternate", 8, ms, alternate);
}
