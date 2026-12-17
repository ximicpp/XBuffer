// Memory of many small objects by storage strategy (the memory gate of
// fitted storage), one fresh process per run.
//   mem_fitted <strategy> <dist> <objects>
//   strategy: estimate | relocating | demo_fitted | proxy | update | fitted | fitted_proxy
//   dist:     uniform (3,620 B each) | mixed (1K 40%, 3.6K 35%, 8K 15%, 16K 7%, 48K 3%)
// Phases: build every object (push_back, no reserve, like business code),
// grow 30% of them by about 2.2 KB, then one scalar edit() on every object
// (scalar changes stay on edit()), then destroy all and trim.
// The update strategies use the library's update() and fitted(); demo_fitted is
// how an application kept objects fitted before them (a pinned slot of the class + clone).
#include "../../xbuffer.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace xo = xbuffer;
using namespace xbuffer;

struct Item { std::int32_t id{}; std::int32_t count{}; XString note; };
struct Player { std::int64_t gold{}; std::int32_t level{}; XString name; XVector<Item> items; };
XBUFFER_RECORD(Item, id, count, note)
XBUFFER_RECORD(Player, gold, level, name, items)
XBUFFER_REGISTER_SCHEMA_NAME(Player, "bench.Player")

static long status_kb(const char* key) {
    std::ifstream f("/proc/self/status"); std::string line;
    while (std::getline(f, line)) if (line.rfind(key, 0) == 0) return std::atol(line.c_str() + std::strlen(key));
    return -1;
}
static long mappings() {
    std::ifstream f("/proc/self/maps"); std::string line; long n = 0;
    while (std::getline(f, line)) ++n;
    return n;
}
static const std::string note(40, 'x');

static void build(Player& p, std::size_t target) {
    p.gold = 1000000; p.name = "player-name-0001";
    const std::size_t n = target > 300 ? (target - 300) / 72 : 1;
    for (std::size_t i = 0; i < n; ++i) { auto& it = p.items.emplace_back(); it.id = int(i); it.count = 1; it.note = note; }
}
static void grow_more(Player& p) {
    for (int i = 0; i < 30; ++i) { auto& it = p.items.emplace_back(); it.id = -i; it.note = note; }
}
// A careful caller's estimate for grow_more: 30 items + notes, and a vector
// reallocation if it runs out of capacity.
static std::uint32_t grow_estimate(XBuffer<Player>& b) {
    return b.read([](const Player& p) {
        std::uint32_t g = 30 * 48 + 64;
        if (p.items.size() + 30 > p.items.capacity()) g += std::uint32_t(2 * (p.items.size() + 30) * sizeof(Item) + 64);
        return g;
    });
}
static std::uint32_t used_of(XBuffer<Player>& b) { return b.raw().arena()->used_end; }
static std::size_t fit_for(std::size_t used) { return std::bit_ceil(std::max<std::size_t>(1024, used + 64)) - 64; }
// Fitting by hand: a pinned slot of exactly the class the content needs,
// filled by a clone.
static XBuffer<Player> fitted_copy(XBuffer<Player>& from, std::size_t extra) {
    auto to = XBuffer<Player>::create(256, maximum_capacity(fit_for(used_of(from) + extra))
                                                .with_growth(XGrowPolicy::Automatic));
    from.clone_into(to);
    return to;
}
static XBuffer<Player>& scratch() {
    static auto ws = XBuffer<Player>::create(4096, maximum_capacity(std::size_t(64) << 20).with_growth(XGrowPolicy::Automatic));
    return ws;
}

static void report(const char* phase, std::size_t n, double secs, std::vector<XBuffer<Player>>* objs = nullptr) {
    const long rss = status_kb("VmRSS:"), pte = status_kb("VmPTE:"), vsz = status_kb("VmSize:");
    double reserved = 0;
    if (objs) for (auto& b : *objs) reserved += double(b.raw().reserved_bytes());
    std::printf("  %-9s rss=%7.1f MiB (%6.0f B/obj)  pte=%6.2f MiB (%.2f%% of rss)  maps=%6ld  va=%7.1f GiB  reserved=%7.1f MiB  %.2f s\n",
                phase, rss / 1024.0, n ? rss * 1024.0 / double(n) : 0.0, pte / 1024.0, rss ? 100.0 * pte / rss : 0.0,
                mappings(), vsz / 1048576.0, reserved / 1048576.0, secs);
    std::fflush(stdout);
}

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    const std::string strat = argv[1], dist = argv[2];
    const std::size_t n = std::strtoull(argv[3], nullptr, 10);
    std::mt19937_64 rng(42);
    std::vector<std::uint32_t> target(n);
    double data = 0;
    for (auto& t : target) {
        if (dist == "uniform") t = 3620;
        else {
            const auto r = rng() % 100;
            t = r < 40 ? 1024 : r < 75 ? 3620 : r < 90 ? 8192 : r < 97 ? 16384 : 49152;
        }
        data += t;
    }
    std::printf("%s %s objects=%zu  target data=%.1f MiB\n", strat.c_str(), dist.c_str(), n, data / 1048576.0);
    std::vector<XBuffer<Player>> objs;
    objs.reserve(n);
    std::size_t fails = 0, moves = 0;
    double used_sum = 0;
    auto t0 = std::chrono::steady_clock::now();
    auto secs = [&] { auto t1 = std::chrono::steady_clock::now(); double s = std::chrono::duration<double>(t1 - t0).count(); t0 = t1; return s; };
    auto via_proxies = [&](XBuffer<Player>& b, std::size_t t) {
        auto p = b.root();
        p.gold() = 1000000; p.name() = "player-name-0001";
        const std::size_t cnt = t > 300 ? (t - 300) / 72 : 1;
        auto items = p.items();
        for (std::size_t k = 0; k < cnt; ++k) { auto it = items.emplace_back(); it.id() = int(k); it.count() = 1; it.note() = note; }
        return b.ok();
    };
    for (std::size_t i = 0; i < n; ++i) {
        const auto t = target[i];
        if (strat == "estimate") {
            auto b = XBuffer<Player>::create(4096);
            if (!b.edit([&](Player& p) { build(p, t); }, t + 1024)) ++fails;
            objs.push_back(std::move(b));
        } else if (strat == "relocating") {
            auto b = XBuffer<Player>::create(4096, relocating());
            if (!b.edit([&](Player& p) { build(p, t); })) ++fails;
            objs.push_back(std::move(b));
        } else if (strat == "demo_fitted") {
            auto& ws = scratch();
            ws.raw().reset<Player>();
            (void)ws.edit([&](Player& p) { build(p, t); });
            objs.push_back(fitted_copy(ws, 0));
        } else if (strat == "update" || strat == "fitted") {
            auto b = strat == "update" ? XBuffer<Player>::create(256) : XBuffer<Player>::create(256, xo::fitted());
            if (!b.update([&](Player& p) { build(p, t); })) ++fails;
            objs.push_back(std::move(b));
        } else if (strat == "proxy" || strat == "fitted_proxy") {
            auto b = strat == "proxy" ? XBuffer<Player>::create(256) : XBuffer<Player>::create(256, xo::fitted());
            if (!via_proxies(b, t)) ++fails;
            objs.push_back(std::move(b));
        } else { std::printf("unknown strategy\n"); return 2; }
    }
    for (auto& b : objs) used_sum += used_of(b);
    std::printf("  built: failures=%zu  used=%.1f MiB\n", fails, used_sum / 1048576.0);
    report("built", objs.size(), secs(), &objs);

    fails = 0;
    for (std::size_t i = 0; i < objs.size(); i += 3) {
        auto& b = objs[i];
        if (strat == "estimate") {
            if (!b.edit([&](Player& p) { grow_more(p); }, grow_estimate(b))) ++fails;
        } else if (strat == "relocating") {
            if (!b.edit([&](Player& p) { grow_more(p); })) ++fails;
        } else if (strat == "demo_fitted") {
            const auto g = grow_estimate(b);
            if (used_of(b) + g > b.raw().get_size()) { b = fitted_copy(b, g); ++moves; }
            if (!b.edit([&](Player& p) { grow_more(p); }, g)) ++fails;
        } else if (strat == "update" || strat == "fitted") {
            if (!b.update([&](Player& p) { grow_more(p); })) ++fails;
        } else {
            auto items = b.root().items();
            for (int k = 0; k < 30; ++k) { auto it = items.emplace_back(); it.id() = -k; it.note() = note; }
            if (!b.ok()) ++fails;
        }
    }
    used_sum = 0;
    for (auto& b : objs) used_sum += used_of(b);
    std::printf("  grown:  failures=%zu moves=%zu used=%.1f MiB\n", fails, moves, used_sum / 1048576.0);
    report("grown", objs.size(), secs(), &objs);
    fails = 0;
    for (auto& b : objs) if (!b.edit([](Player& p) { p.gold -= 1; })) ++fails;
    std::printf("  scalar edit: failures=%zu\n", fails);
    report("scalar-ed", objs.size(), secs(), &objs);
    const std::size_t count = objs.size();
    objs.clear();
    objs.shrink_to_fit();
    report("destroyed", count, secs());
    trim_slot_storage();
    report("trimmed", count, secs());
    return 0;
}
