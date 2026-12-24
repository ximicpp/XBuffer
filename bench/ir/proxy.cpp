// Single writes through proxies taken anew from the root, as user code writes
// them (docs/USER_GUIDE.md section 3.5): the Ir rows proxy.* (docs/PERF_GATE.md).
// The other programs of the gate hold a proxy or a reference across a loop, so
// what one new proxy costs shows up only here. A call makes 50 rounds.
//
//   fresh.push_pop  b.root().n().push_back(i), then pop_back()
//   held.push_pop   the same on one proxy, held for the 50 rounds
//   text.push_pop   b.root().lines().emplace_back(30 characters), then pop_back()
//   text.append     8 characters appended to one string through one proxy,
//                   which clear() empties before the 50 rounds
//   map.assign      b.root().names().insert_or_assign(a present key, 5 characters)
//   map.find_text   find() of 50 of the 100 keys of 8 characters in a map read
//                   through plain_root(): no proxy, the plain lookup by a string
//   records.append  a new object with 16 records of an integer and 64
//                   characters, each one from emplace_back() (5 objects a call)
#include "rows.hpp"
#include "xbuffer.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace proxy_model {
using namespace xbuffer;
struct State {
    XVector<std::int64_t> n;
    XVector<XString> lines;
    XMap<std::int32_t, XString> names;
    XString title;
};
struct Item {
    std::int32_t id{};
    XString note;
};
struct Unit {
    XVector<Item> items;
};
struct Prices {
    XMap<XString, std::int32_t> by_name;
};
} // namespace proxy_model
XBUFFER_RECORD(proxy_model::State, n, lines, names, title)
XBUFFER_REGISTER_SCHEMA_NAME(proxy_model::State, "bench.proxy.State")
XBUFFER_RECORD(proxy_model::Item, id, note)
XBUFFER_RECORD(proxy_model::Unit, items)
XBUFFER_REGISTER_SCHEMA_NAME(proxy_model::Unit, "bench.proxy.Unit")
XBUFFER_RECORD(proxy_model::Prices, by_name)
XBUFFER_REGISTER_SCHEMA_NAME(proxy_model::Prices, "bench.proxy.Prices")

namespace {
using Buffer = xbuffer::XBuffer<proxy_model::State>;
constexpr std::int32_t kEntries = 1000, kRounds = 50;

Buffer make_state() {
    auto b = Buffer::create(std::size_t(1) << 16, xbuffer::maximum_capacity(std::size_t(8) << 20));
    (void)b.edit([](proxy_model::State& s) {
        s.n.reserve(2 * kEntries);
        for (std::int32_t i = 0; i < kEntries; ++i) s.n.push_back(i);
        s.lines.reserve(8);
        s.title = std::string(8 * kRounds, 'z');
        for (std::int32_t i = 0; i < kRounds; ++i) s.names.try_emplace(i, "name");
    });
    return b;
}

[[gnu::noinline]] void fresh_push_pop(Buffer& b) {
    for (std::int32_t i = 0; i < kRounds; ++i) {
        b.root().n().push_back(i);
        b.root().n().pop_back();
    }
}
[[gnu::noinline]] void held_push_pop(Buffer& b) {
    auto n = b.root().n();
    for (std::int32_t i = 0; i < kRounds; ++i) {
        n.push_back(i);
        n.pop_back();
    }
}
[[gnu::noinline]] void text_push_pop(Buffer& b) {
    static const std::string text(30, 'x');
    for (std::int32_t i = 0; i < kRounds; ++i) {
        b.root().lines().emplace_back(text);
        b.root().lines().pop_back();
    }
}
[[gnu::noinline]] void text_append(Buffer& b) {
    static const std::string text(8, 'z');
    auto title = b.root().title();
    title.clear();
    for (std::int32_t i = 0; i < kRounds; ++i) title.append(text);
}
[[gnu::noinline]] void map_assign(Buffer& b) {
    static const std::string text(5, 'y');
    for (std::int32_t i = 0; i < kRounds; ++i) b.root().names().insert_or_assign(i, text);
}
xbuffer::XBuffer<proxy_model::Unit> make_records() {
    static const std::string text(64, 'r');
    auto b = xbuffer::XBuffer<proxy_model::Unit>::create();
    auto items = b.root().items();
    for (std::int32_t i = 0; i < 16; ++i) {
        auto item = items.emplace_back();
        item.id() = i;
        item.note().assign(text);
    }
    return b;
}
[[gnu::noinline]] void records_append(Buffer&) {
    for (int i = 0; i < 5; ++i) {
        if (!make_records().ok()) std::abort();
    }
}
// The prices of 100 names and the sum of the ones that map.find_text reads.
struct PriceList {
    xbuffer::XBuffer<proxy_model::Prices> buffer = xbuffer::XBuffer<proxy_model::Prices>::create();
    std::vector<std::string> names;
    std::int64_t expected = 0;
    PriceList() {
        for (std::int32_t i = 0; i < 100; ++i) {
            char name[16];
            std::snprintf(name, sizeof name, "unit%04d", int(i * 37 % 100));
            names.emplace_back(name);
            buffer.root().by_name().insert_or_assign(name, i);
            if (i < kRounds) expected += i;
        }
    }
};
[[gnu::noinline]] void map_find_text(Buffer&) {
    static const PriceList prices;
    std::int64_t sum = 0;
    const auto& by_name = prices.buffer.plain_root().by_name;
    for (std::int32_t i = 0; i < kRounds; ++i)
        sum += by_name.find(std::string_view(prices.names[std::size_t(i)]))->second;
    if (sum != prices.expected) std::abort();
}

constexpr std::string_view kRows[] = {"fresh.push_pop", "held.push_pop", "text.push_pop", "text.append",
                                      "map.assign",     "map.find_text", "records.append"};
constexpr void (*kRun[])(Buffer&) = {fresh_push_pop, held_push_pop, text_push_pop, text_append,
                                     map_assign,     map_find_text, records_append};

int run(std::string_view row, int n) {
    const auto call = kRun[std::find(std::begin(kRows), std::end(kRows), row) - std::begin(kRows)];
    auto b = make_state();
    call(b);
    for (int i = 0; i < n; ++i) IR_COLLECT(call(b));
    return 0;
}

// Every row leaves the vectors as they were, the last push below its end, and
// the last one the names it wrote.
void check() {
    for (const auto call : kRun) {
        auto b = make_state();
        b.root().n().push_back(-1);
        b.root().n().pop_back();
        call(b);
        const bool ok = b.read([&](const proxy_model::State& s) {
            const std::int64_t last = call == fresh_push_pop || call == held_push_pop ? kRounds - 1 : -1;
            if (s.n.size() != std::uint32_t(kEntries) || s.n.data()[kEntries] != last) return false;
            for (std::int32_t i = 0; i < kEntries; ++i)
                if (s.n[std::uint32_t(i)] != i) return false;
            for (const auto& [key, name] : s.names)
                if (name.view() != (call == map_assign ? "yyyyy" : "name")) return false;
            return s.lines.empty() && s.title.view() == std::string(8 * kRounds, 'z') && s.names.size() == std::uint32_t(kRounds);
        });
        if (!ok) die("a row leaves the wrong content");
    }
    const auto records = make_records();
    const auto& items = records.plain_root().items;
    if (!records.ok() || items.size() != 16) die("records.append leaves the wrong content");
    for (std::uint32_t i = 0; i < 16; ++i)
        if (items[i].id != std::int32_t(i) || items[i].note.view() != std::string(64, 'r'))
            die("records.append leaves the wrong content");
}
} // namespace

int main(int argc, char** argv) { return rows_main(argc, argv, kRows, check, run); }
