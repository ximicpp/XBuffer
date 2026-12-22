// Build against each revision and run via compare.py. See VM_GROWTH.md.
#include "xbuffer_receiver.hpp"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

using namespace xbuffer;
using U = std::uint32_t;
using Q = std::uint64_t;

struct Entry {
    U id{}, count{};
    XString note;
};
struct Player {
    std::int64_t gold{};
    XString name;
    XVector<Entry> items;
    XMap<U, Entry> bag;
};
XBUFFER_RECORD(Entry, id, count, note)
XBUFFER_RECORD(Player, gold, name, items, bag)
XBUFFER_REGISTER_SCHEMA_NAME(Player, "sample.growth.Player")

#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "check failed at %d: %s\n", __LINE__, #x);                                 \
            std::exit(2);                                                                                    \
        }                                                                                                    \
    } while (0)

using P = XBuffer<Player>;
using Clock = std::chrono::steady_clock;
static const std::string text(16384, 'v');
static volatile Q sink;

struct Case {
    const char* name;
    bool vm, reserve;
    U count, bytes;
    U reload = 0;  // Nonzero: reload a message with this name length before each fill.
};
static constexpr Case cases[] = {
    {"slot200", false, false, 200, 64},
    {"auto2048", false, false, 2048, 64},
    {"auto4096", false, false, 4096, 64},
    {"auto16384", false, false, 16384, 64},
    {"pre16384", false, true, 16384, 64},
    {"vm200", true, false, 200, 64},
    {"vm4096", true, false, 4096, 64},
    {"vm_pre4096", true, true, 4096, 64},
    {"vm_short", true, true, 4096, 11},
    {"vm_mixed", true, true, 4096, 0},
    {"vm_512", true, true, 1024, 512},
    {"vm_4096", true, true, 256, 4096},
    {"vm_16384", true, true, 64, 16384},
    {"reload_inline_1", true, false, 1, 64, 5},
    {"reload1k_1", true, false, 1, 64, 1024},
    {"reload4k_1", true, false, 1, 64, 4096},
    {"reload4k_8", true, false, 8, 64, 4096},
    {"reload4k_64", true, false, 64, 64, 4096},
    {"reload4k_512", true, false, 512, 64, 4096},
    {"reload4k_4096", true, false, 4096, 64, 4096},
};

static std::string_view note(const Case& c, U j) {
    constexpr U lengths[]{5, 11, 16, 32, 64, 64, 128, 512};
    return std::string_view(text).substr(0, c.bytes ? c.bytes : lengths[j % 8]);
}

template <bool trace> static Q fill(P& p, const Case& c) {
    auto items = p.root().items();
    auto size = p.get_size(), accessible = p.accessible_bytes();
    const auto initial = size;
    auto epoch = p.raw().epoch();
    U grows = 0, changes = 0, moves = 0, vm_grows = 0;
    auto observe = [&] {
        if constexpr (trace) {
            auto& r = p.raw();
            CHECK(r.arena()->used_end <= r.get_size() && r.get_size() <= r.reservation_limit());
            CHECK(r.get_size() <= r.accessible_bytes() && r.get_size() <= r.maximum_capacity());
            grows += size < r.get_size();
            vm_grows += size < r.get_size() && r.storage_kind() == XStorageKind::Vm;
            changes += accessible < r.accessible_bytes();
            moves += epoch != r.epoch();
            size = r.get_size();
            accessible = r.accessible_bytes();
            epoch = r.epoch();
        }
    };
    if (c.reserve) {
        CHECK(items.reserve(c.count));
        observe();
    }
    for (U j = 0; j < c.count; ++j) {
        auto v = items.emplace_back();
        v.id() = j;
        observe();
        CHECK(v.note().assign(note(c, j)));
        observe();
    }
    const auto& v = p.plain_root().items;
    CHECK(p.ok() && v.size() == c.count);
    if constexpr (trace) {
        auto wire = p.try_save_verified();
        CHECK(wire);
        auto copy = P::try_load(wire.value());
        CHECK(copy);
        const auto& w = copy->plain_root().items;
        CHECK(w.size() == v.size() && copy->plain_root().name.view() == std::string_view(text).substr(0, c.reload));
        for (U j = 0; j < c.count; ++j) {
            CHECK(v[j].id == j && v[j].note.view() == note(c, j));
            CHECK(w[j].id == j && w[j].note.view() == note(c, j));
        }
        std::printf("trace %zu %zu %u %u %u %u %zu %zu %zu %zu %zu\n", std::size_t(&c - cases), initial, grows,
                    vm_grows, changes, moves, std::size_t(p.raw().arena()->used_end), size, accessible,
                    p.reserved_bytes(), wire->size());
    }
    return Q(v[c.count - 1].id) + v[c.count - 1].note.size() + v[0].note.view()[0];
}

template <class F> static void measure(const Case& c, int ms, F run) {
    // Trace and verify one complete round trip only in the untimed probe.
    const auto gold = ms ? run.template operator()<false>() : run.template operator()<true>();
    auto start = Clock::now();
    Q elapsed = 0, reps = 0;
    do {
        const auto got = run.template operator()<false>();
        sink = got;
        CHECK(got == gold);
        ++reps;
        elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    } while (elapsed < Q(ms) * 1000000);
    std::printf("time %s %.6f %llu %llu 1 %llu\n", c.name, double(elapsed) / reps,
                (unsigned long long)elapsed, (unsigned long long)reps, (unsigned long long)gold);
}

int main(int argc, char** argv) {
    const int ms = argc > 1 ? std::atoi(argv[1]) : 25;
    CHECK(ms >= 0);
    std::printf("no_exceptions %d\n", XBUFFER_NO_EXCEPTIONS);
    const auto cap = maximum_capacity(64u << 20).with_storage(XStorage::Pinned);
    for (const auto& c : cases) {
        if (!c.reload) {
            measure(c, ms, [&]<bool trace>() {
                auto p = c.vm ? P::create(4096, cap) : P::create();
                return fill<trace>(p, c);
            });
            continue;
        }
        // Use a retained VM owner with a previously written 1 MiB tail.
        auto p = P::create(4096, cap);
        CHECK(p.root().name().assign(std::string(1u << 20, 'p')));
        auto src = P::create(16384);
        CHECK(src.root().name().assign(std::string_view(text).substr(0, c.reload)));
        auto wire = src.try_save_verified();
        CHECK(wire);
        XReceiver<XLink::from_server> rx(cap);
        const auto addr = p.raw().data();
        measure(c, ms, [&]<bool trace>() {
            CHECK(rx.reload(p, wire.value()));
            CHECK(p.raw().data() == addr);
            return fill<trace>(p, c);
        });
    }
}
