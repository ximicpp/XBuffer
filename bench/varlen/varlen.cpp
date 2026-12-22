// Build this same source against each revision. See README.md.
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

struct Item {
    std::int32_t id{}, count{};
    XString note;
};

struct Player {
    std::int64_t gold{};
    XString name;
    XVector<Item> items;
    XMap<U, Item> bag;
};
XBUFFER_RECORD(Item, id, count, note)
XBUFFER_RECORD(Player, gold, name, items, bag)
XBUFFER_REGISTER_SCHEMA_NAME(Player, "sample.varlen.Player")

struct Row {
    U id{};
    XString name;
    XVector<U> values;
};
XBUFFER_RECORD(Row, id, name, values)
XBUFFER_REGISTER_SCHEMA_NAME(Row, "sample.varlen.Row")
using B = XBuffer<Row>;
using P = XBuffer<Player>;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "check failed at line %d: %s\n", __LINE__, #x);                             \
            std::exit(2);                                                                                    \
        }                                                                                                    \
    } while (0)
using Clock = std::chrono::steady_clock;
static const std::string tiny = "abc", mid(64, 'm'), nextmid(64, 'n'), large(5120, 'L'), xl(12000, 'X');
static volatile Q sink;
static int duration = 15;

static void consume(Q s) { sink = s; }

template <class F> void measure(const char* name, int batch, F fn) {
    const auto gold = fn(batch);
    consume(gold);
    const auto t = Clock::now();
    Q reps = 0, elapsed = 0;
    do {
        Q v = fn(batch);
        consume(v);
        CHECK(v == gold);
        ++reps;
        elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count();
    } while (elapsed < Q(duration) * 1000000);
    std::printf("time %s %.6f %llu %llu %d %llu\n", name, double(elapsed) / (reps * batch),
                (unsigned long long)elapsed, (unsigned long long)reps, batch, (unsigned long long)gold);
}

static Q strcase(int n, const std::string& val, int initial, bool hinted) {
    Q sum = 0;
    for (int i = 0; i < n; i++) {
        auto b = B::create(initial);
        if (hinted) {
            CHECK(b.edit([&](Row& r) { r.name = val; }, val.size() + 24));
        } else {
            CHECK(b.root().name().assign(val));
        }
        const auto& s = b.plain_root().name;
        CHECK(b.ok() && s.size() == val.size());
        sum += s.size() + s.view()[i % val.size()];
    }
    return sum;
}

static Q append_string(int n) {
    Q sum = 0;
    for (int i = 0; i < n; i++) {
        auto b = B::create(256);
        auto a = b.root().name();
        for (int j = 0; j < 16; j++) {
            CHECK(a.append((j & 1) ? mid : nextmid));
        }
        const auto& s = b.plain_root().name;
        CHECK(b.ok() && s.size() == 1024);
        sum += s.view()[i % 64] + s.view()[1023];
    }
    return sum;
}

static Q replace_string(int n) {
    Q sum = 0;
    for (int i = 0; i < n; i++) {
        auto b = B::create(256);
        auto name = b.root().name();
        for (std::size_t k = 64; k <= 2048; k += 64) {
            CHECK(name.assign(std::string_view(xl).substr(0, k)));
        }
        const auto& s = b.plain_root().name;
        CHECK(b.ok() && s.size() == 2048);
        sum += s.size() + s.view()[i % 2048];
    }
    return sum;
}

static Q nested(int n, int count, int initial, bool pre = false) {
    Q sum = 0;
    for (int i = 0; i < n; i++) {
        auto p = initial ? P::create(initial) : P::create();
        auto a = p.root().items();
        if (pre) {
            CHECK(a.reserve(count));
        }
        for (int j = 0; j < count; j++) {
            auto v = a.emplace_back();
            v.id() = i + j;
            CHECK(v.note().assign(mid));
        }
        const auto& v = p.plain_root().items;
        CHECK(p.ok() && int(v.size()) == count);
        sum += v[count - 1].id + v[count - 1].note.size() + v[0].note.view()[i % 64];
    }
    return sum;
}

static Q vector_case(int n, int initial, bool reserve) {
    Q sum = 0;
    for (int i = 0; i < n; i++) {
        auto b = B::create(initial);
        auto v = b.root().values();
        if (reserve) {
            CHECK(v.reserve(2048));
        }
        for (U j = 0; j < 2048; j++) {
            CHECK(v.push_back(i + j));
        }
        const auto& a = b.plain_root().values;
        CHECK(b.ok() && a.size() == 2048);
        sum += a[i % 2048] + a[2047];
    }
    return sum;
}

static Q roundtrip(int n) {
    Q sum = 0;
    for (int i = 0; i < n; i++) {
        auto b = B::create(4096);
        auto r = b.root();
        r.id() = i;
        CHECK(r.name().assign(xl));
        auto a = r.values();
        for (U j = 0; j < 1024; j++) {
            CHECK(a.push_back(i + j));
        }
        auto wire = b.try_save_verified();
        CHECK(wire);
        auto rx = B::try_load(wire.value());
        CHECK(rx);
        const auto& got = rx->plain_root();
        CHECK(got.id == U(i) && got.name.view() == xl && got.values.size() == 1024 &&
              got.values[1023] == U(i + 1023));
        sum += got.id + got.name.size() + got.values[0];
    }
    return sum;
}

// Each batch starts from the same state. Only the inner writes are steady-state.
template <int mode> static Q warm(int n) {
    auto b = B::create(4096);
    CHECK(b.root().name().assign(mid));
    Q sum = 0;
    for (int i = 0; i < n; i++) {
        if constexpr (mode == 0) {
            CHECK(b.edit([&](Row& r) { r.id += i + 1; }));
        } else if constexpr (mode == 1) {
            b.root().id() += i + 1;
        } else {
            CHECK(b.root().name().assign((i & 1) ? mid : nextmid));
            sum += b.plain_root().name.view()[i % 64];
        }
    }
    CHECK(b.ok());
    return sum + b.plain_root().id;
}

static void common() {
    measure("create_inline", 256, [](int n) { return strcase(n, tiny, 4096, false); });
    measure("assign5k", 32, [](int n) { return strcase(n, large, 4096, false); });
    measure("assign12k", 32, [](int n) { return strcase(n, xl, 4096, false); });
    measure("hint12k", 64, [](int n) { return strcase(n, xl, 4096, true); });
    measure("str_append16", 32, append_string);
    measure("str_replace32", 16, replace_string);
    measure("append1", 128, [](int n) { return nested(n, 1, 256); });
    measure("append4", 32, [](int n) { return nested(n, 4, 256); });
    measure("append16", 16, [](int n) { return nested(n, 16, 256); });
    measure("append200", 3, [](int n) { return nested(n, 200, 256); });
    measure("default16", 16, [](int n) { return nested(n, 16, 0); });
    measure("default200", 3, [](int n) { return nested(n, 200, 0); });
    measure("preres200", 3, [](int n) { return nested(n, 200, 0, true); });
    measure("room200", 3, [](int n) { return nested(n, 200, 32768); });
    measure("room16", 64, [](int n) { return nested(n, 16, 32768); });
    measure("vec2048", 16, [](int n) { return vector_case(n, 4096, false); });
    measure("reserve2048", 16, [](int n) { return vector_case(n, 4096, true); });
    measure("wire", 16, roundtrip);
    measure("hot_edit", 8192, warm<0>);
    measure("hot_proxy", 8192, warm<1>);
    measure("hot_str64", 2048, warm<2>);
}

// Matched transaction and proxy work, both with a touches baseline.
#ifndef XBUFFER_BENCH_COMMON
template <bool tx> static Q delta_case(int n) {
    auto b = B::create(4096);
    CHECK(b.root().values().reserve(32));
    CHECK(b.root().name().assign(mid));
    XDeltaBaseline baseline(XDeltaRecord::touches, 17);
    std::string d;
    (void)b.save_delta_into(d, baseline);
    Q sum = 0;
    for (int i = 0; i < n; i++) {
        auto step = [&](XRef<Row> a) {
            a.id() = i + 1;
            a.name().assign((i & 1) ? mid : nextmid);
            auto v = a.values();
            if (i & 1) {
                v.pop_back();
            } else {
                CHECK(v.push_back(i + 1));
            }
        };
        if constexpr (tx) {
            CHECK(b.transact(step));
        } else {
            step(b.root());
        }
        (void)b.save_delta_into(d, baseline);
        CHECK(!d.empty() && b.ok());
        sum += d.size();
    }
    CHECK(b.plain_root().values.empty() && b.plain_root().id == U(n) && b.plain_root().name.view() == mid);
    return sum;
}
#endif

// Count logical size changes and storage moves outside the timed loops.
static void trace(int initial) {
    auto p = initial ? P::create(initial) : P::create();
    auto items = p.root().items();
    auto size = p.raw().get_size();
    auto epoch = p.raw().epoch();
    int grows = 0, moves = 0;
    auto observe = [&] {
        auto& r = p.raw();
        CHECK(r.arena()->used_end <= r.get_size() && r.get_size() <= r.reservation_limit());
        grows += size < r.get_size();
        moves += epoch != r.epoch();
        size = r.get_size();
        epoch = r.epoch();
    };
    for (int j = 0; j < 200; j++) {
        auto v = items.emplace_back();
        v.id() = j;
        observe();
        CHECK(v.note().assign(mid));
        observe();
    }
    const auto& v = p.plain_root().items;
    CHECK(p.ok() && v.size() == 200);
    for (int j = 0; j < 200; j++) {
        CHECK(v[j].id == j && v[j].note.view() == mid);
    }
    std::printf("trace %d %d %d %u %zu %zu\n", initial, grows, moves,
                static_cast<unsigned>(p.raw().arena()->used_end), std::size_t(size),
                std::size_t(p.raw().reserved_bytes()));
}

int main(int argc, char** argv) {
    if (argc > 1) {
        duration = std::atoi(argv[1]);
    }
    CHECK(duration >= 0);
    std::printf("no_exceptions %d\n", XBUFFER_NO_EXCEPTIONS);
    if (!duration) {
        for (int i = 0; i < 2; i++) {
            trace(256);
            trace(0);
        }
    }
    common();
#ifndef XBUFFER_BENCH_COMMON
    measure("publish_proxy", 256, delta_case<false>);
    measure("publish_tx", 256, delta_case<true>);
#endif
}
