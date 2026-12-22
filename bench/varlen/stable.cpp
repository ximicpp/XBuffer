// MSVC x64. Run once per mode. Timing builds use unmodified headers.
// The trace build uses the temporary headers from trace_stable.py.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <string_view>
#include <vector>
#include <intrin.h>

using U = std::uint32_t;
using Q = std::uint64_t;
struct Counts {
    Q logical{}, commits{}, commit_bytes{}, moves{}, whole_bytes{}, local{}, local_bytes{}, layouts{}, cleared{};
};
static Counts counts;
#include "xbuffer.hpp"

using namespace xbuffer;
struct Item { U id{}; XString note; };
struct Player { U score{}; XString a, b, c, d; XVector<Item> items; XVector<U> ints; };
XBUFFER_RECORD(Item, id, note)
XBUFFER_RECORD(Player, score, a, b, c, d, items, ints)
XBUFFER_REGISTER_SCHEMA_NAME(Player, "growth.Player")
using B = XBuffer<Player>;
using Clock = std::chrono::steady_clock;
constexpr U limit = 4 * 1024 * 1024 - 64;
constexpr U width = 2048;
static const std::string input(65536, 'x');
static volatile Q sink;
static std::string_view mode;
static XBufferPool pool;
static MaximumCapacity cap = maximum_capacity(limit);
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); std::exit(2); } } while (0)

static void configure() {
    if (mode == "slot") return;
    if (mode == "direct") cap = cap.with_storage(XStorage::Pinned);
    else if (mode == "auto") cap = cap.with_growth(XGrowPolicy::Automatic);
    else if (mode == "local") cap = stable(limit);
    else {
        CHECK(mode == "shared" || mode == "trim" || mode == "keep" || mode == "miss" || mode == "one");
        const auto pages = mode == "trim" ? 16u : mode == "one" ? 1u : 1024u;
        pool = XBufferPool({mode == "miss" ? 0u : 1u, limit, limit, pages, limit + 64});
        cap = (mode == "shared" ? cap : stable(limit)).with_pool(pool);
    }
}
static XBufferPool::Stats stats() {
    return mode == "local" ? stable_cache_stats() : pool.stats();
}
static void clear_pool() { pool.clear(); trim_stable_cache(); }
static Q ns(Clock::time_point a, Clock::time_point z) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(z - a).count();
}
static void report(const char* name, std::vector<Q>& samples, U batch, U ops) {
    std::sort(samples.begin(), samples.end());
    const auto n = samples.size();
    std::printf("time,%s,%.3f,%.3f,%u,%u,%zu\n", name, double(samples[n / 2]) / batch,
                double(samples[(95 * n + 99) / 100 - 1]) / batch, batch, ops, n);
}
template<class F>
static void time_case(const char* name, U n, U batch, U ops, F fn) {
    std::vector<Q> samples;
    samples.reserve(n);
    sink = fn();
    for (U i = 0; i < n; ++i) {
        Q total = 0;
        const auto t = Clock::now();
        for (U j = 0; j < batch; ++j) total += fn();
        const auto end = Clock::now();
        sink = total;
        samples.push_back(ns(t, end));
    }
    report(name, samples, batch, ops);
}
static Q stamp() {
    unsigned aux;
    auto value = __rdtscp(&aux);
    _mm_lfence();
    return value;
}
static void lifetime(U n) {
    // Direct construction, including the root. One live buffer at a time.
    alignas(B) unsigned char mem[sizeof(B)];
    std::vector<Q> create, destroy, overhead;
    create.reserve(n);
    destroy.reserve(n);
    overhead.reserve(n);
    const auto before = Clock::now();
    const auto begin = stamp();
    for (U i = 0; i < n; ++i) {
        auto timer = stamp();
        auto t = stamp();
        auto b = ::new (static_cast<void*>(mem)) B(B::create(256, cap));
        auto s = stamp();
        sink = reinterpret_cast<std::uintptr_t>(&b->plain_root());
        auto u = stamp();
        b->~B();
        auto z = stamp();
        overhead.push_back(t - timer);
        create.push_back(s - t);
        destroy.push_back(z - u);
    }
    const auto ticks = stamp() - begin;
    const double scale = double(ns(before, Clock::now())) / ticks;
    std::sort(overhead.begin(), overhead.end());
    const auto correction = overhead[n / 2];
    const auto elapsed = [&](Q value) { return scale * (double(value) - double(correction)); };
    std::printf("cold,%.3f,%.3f\n", elapsed(create[0]), elapsed(destroy[0]));
    auto split = [&](const char* name, std::vector<Q>& values) {
        std::sort(values.begin(), values.end());
        std::printf("time,%s,%.3f,%.3f,1,1,%u\n", name, elapsed(values[n / 2]),
                    elapsed(values[(95 * n + 99) / 100 - 1]), n);
    };
    split("create", create);
    split("destroy", destroy);
    const auto st = stats();
    std::printf("pool,%llu,%llu,%zu,%zu\n", static_cast<unsigned long long>(st.hits),
                static_cast<unsigned long long>(st.misses), st.cached_accessible_bytes, st.cached_mapped_bytes);
}

enum class Kind { records, tail, alternating, ints };
struct Case { const char* name; Kind kind; U n, batch; };
constexpr Case cases[] = {
    {"small", Kind::records, 16, 16}, {"records", Kind::records, 200, 4},
    {"cross", Kind::records, 8192, 1}, {"tail", Kind::tail, 8192, 1},
    {"interleave", Kind::alternating, 4096, 1}, {"reserved", Kind::ints, width, 8}
};

// Count previous live data copied to another offset. Moving the base
// alone is accounted for by replace_storage, never charged again here.
struct Block {
    std::size_t at = 0, bytes = 0;
    void observe(B& b, const void* p, std::size_t size) {
        auto next = static_cast<const char*>(p) - b.raw().data();
        if (bytes && at != std::size_t(next)) { ++counts.local; counts.local_bytes += bytes; }
        at = std::size_t(next);
        bytes = size;
    }
};
template<bool trace>
static Q fill(B& b, Case c) {
    auto root = b.root();
    auto part = std::string_view(input).substr(0, 64);
    Block loc[4]{};
    if (c.kind == Kind::records) {
        auto items = root.items();
        for (U i = 0; i < c.n; ++i) {
            auto item = items.emplace_back();
            item.id() = i;
            CHECK(item.note().assign(part));
            if constexpr (trace) loc[0].observe(b, b.plain_root().items.data(), (i + 1) * sizeof(Item));
        }
        CHECK(items.size() == c.n && items.back().id().get() == c.n - 1);
        return items.size();
    } else if (c.kind == Kind::ints) {
        auto v = root.ints();
        CHECK(v.reserve(c.n));
        for (U j = 0; j < c.n; ++j) CHECK(v.push_back(j));
        return v.get(c.n - 1);
    } else {
        decltype(root.a()) fields[]{root.a(), root.b(), root.c(), root.d()};
        auto mask = c.kind == Kind::tail ? 0u : 3u;
        for (U i = 0; i < c.n; ++i) {
            const U j = i & mask;
            CHECK(fields[j].append(part));
            if constexpr (trace) {
                auto& p = b.plain_root();
                const XString* words[]{&p.a, &p.b, &p.c, &p.d};
                loc[j].observe(b, words[j]->data(), words[j]->size());
            }
        }
        CHECK(fields[0].size() * (mask + 1u) == c.n * 64);
        return fields[0].size();
    }
}
static void trace_case(Case c, int pass) {
    counts = {};
    std::size_t used, logical, open, reserved, mapped;
    {
        auto b = B::create(256, cap);
        counts.logical = 0; // the initial extent is not growth
        auto base = b.raw().data();
        auto epoch = b.raw().epoch();
        sink = fill<true>(b, c);
        used = b.raw().arena()->used_end;
        logical = b.get_size();
        open = b.accessible_bytes();
        mapped = b.mapped_bytes();
        reserved = b.reserved_bytes();
        CHECK(b.ok() && used <= logical && logical <= open);
        if (cap.growth == XGrowPolicy::Stable)
            CHECK(base == b.raw().data() && epoch == b.raw().epoch() && !counts.moves && !counts.layouts);
        const auto& p = b.plain_root();
        if (c.kind == Kind::records) {
            for (U i = 0; i < c.n; ++i)
                CHECK(p.items[i].id == i && p.items[i].note.view() == std::string_view(input).substr(0, 64));
        } else if (c.kind == Kind::ints) {
            for (U i = 0; i < c.n; ++i) CHECK(p.ints[i] == i);
        } else {
            U total = 0;
            for (auto s : {p.a.view(), p.b.view(), p.c.view(), p.d.view()}) {
                CHECK(s.find_first_not_of('x') == std::string_view::npos);
                total += static_cast<U>(s.size());
            }
            CHECK(total == c.n * 64);
        }
    }
    const auto s = stats();
    std::printf("trace,%s,%d", c.name, pass);
    for (Q x : std::array<Q, 16>{counts.logical, counts.commits, counts.commit_bytes, counts.moves, counts.whole_bytes,
             counts.local, counts.local_bytes, counts.layouts, counts.cleared, used, logical, open, reserved, mapped,
             s.cached_accessible_bytes, s.cached_mapped_bytes})
        std::printf(",%llu", static_cast<unsigned long long>(x));
    std::puts("");
}

// Separate symbols for assembly inspection. These are accesses to an
// existing owner. The edit/read versions resolve the root once per batch.
using IntRef = decltype(std::declval<B&>().root().ints());
extern "C" XBUFFER_DETAIL_NOINLINE Q proxy_read(IntRef& v) {
    Q sum = 0;
    for (U i = 0; i < width; ++i) sum += v.get(i);
    return sum;
}
extern "C" XBUFFER_DETAIL_NOINLINE Q proxy_write(IntRef& v, U seed) {
    for (U i = 0; i < width; ++i) CHECK(v.set(i, i + seed));
    return v.get(width - 1);
}
extern "C" XBUFFER_DETAIL_NOINLINE Q batch_read(B& b) {
    return b.read([](const Player& p) {
        Q sum = 0;
        for (auto x : p.ints) sum += x;
        return sum;
    });
}
extern "C" XBUFFER_DETAIL_NOINLINE Q batch_write(B& b, U seed) {
    CHECK(b.edit([&](Player& p) {
        auto* data = p.ints.data();
        for (U i = 0; i < width; ++i) data[i] = i + seed;
    }));
    return b.plain_root().ints[width - 1];
}
int main(int argc, char** argv) {
    CHECK(argc == 3);
    mode = argv[1];
    const U n = static_cast<U>(std::atoi(argv[2]));
    configure();
    std::printf("exceptions,%d\n", !XBUFFER_NO_EXCEPTIONS);
    if (!n) {
        for (auto c : cases) {
            clear_pool();
            for (int i = 0; i < 3; ++i) trace_case(c, i);
        }
        return 0;
    }
    lifetime(n * 8);
    const bool slow = mode == "miss" || mode == "direct" || mode == "auto";
    time_case("lifetime", n, slow ? 4 : 256, 1, [] {
        auto b = B::create(256, cap);
        return reinterpret_cast<std::uintptr_t>(&b.plain_root());
    });
    for (auto c : cases) {
        clear_pool();
        time_case(c.name, n, slow ? 1u : c.batch, c.n, [&] {
            auto b = B::create(256, cap);
            return fill<false>(b, c);
        });
    }
    auto b = B::create(256, cap);
    CHECK(fill<false>(b, cases[5]) == width - 1);
    auto v = b.root().ints();
    CHECK(proxy_read(v) == batch_read(b));
    U seed = 0;
    time_case("proxy_read", n, 16, width, [&] { return proxy_read(v); });
    time_case("batch_read", n, 16, width, [&] { return batch_read(b); });
    time_case("proxy_write", n, 16, width, [&] { return proxy_write(v, ++seed); });
    time_case("batch_write", n, 16, width, [&] { return batch_write(b, ++seed); });
    CHECK(proxy_read(v) == Q(seed) * width + Q(width) * (width - 1) / 2);
}
