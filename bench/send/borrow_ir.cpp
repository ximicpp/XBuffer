// Borrowed send (docs/USER_GUIDE.md section 4.6): the Ir rows of borrow_wire()
// (docs/PERF_GATE.md "borrow.*"). The object is a game unit of about 1 KB, as a
// map server sends thousands of per tick; `large` is one past 16 KiB, where
// automatic emission also looks at the root's spare capacity.
//
//   small.hand      the same decision written by hand against the low-level
//                   interface (what a program did before borrow_wire()): the
//                   reference
//   small.wire      borrow_wire(): at most 6 instructions per call above
//                   small.hand, and no library function called
//   small.scratch   borrow_wire(scratch), the form that always has a wire
//   large.wire      borrow_wire() past the inline test
//
//   borrow_ir --list            the rows
//   borrow_ir --check           every row gives save_verified's bytes, in the
//                               buffer's own memory (the gate runs it first)
//   borrow_ir --row NAME [N]    N measured calls (default 20) after one warm-up;
//                               with BORROW_IR_COUNT=1 callgrind collects only
//                               inside them (valgrind --collect-atstart=no)
#include "xbuffer.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

#if BORROW_IR_COUNT
#include <valgrind/callgrind.h>
#define BORROW_COLLECT(expr) do { CALLGRIND_TOGGLE_COLLECT; expr; CALLGRIND_TOGGLE_COLLECT; } while (0)
#else
#define BORROW_COLLECT(expr) do { expr; } while (0)
#endif

namespace unit_model {
using namespace xbuffer;
struct Item {
    std::uint32_t id{};
    std::uint32_t count{};
    XVector<std::int32_t> rolls;
};
struct Unit {
    std::uint64_t id{};
    std::int32_t x{};
    std::int32_t y{};
    XString name;
    XVector<Item> items;
};
} // namespace unit_model
XBUFFER_RECORD(unit_model::Item, id, count, rolls)
XBUFFER_RECORD(unit_model::Unit, id, x, y, name, items)
XBUFFER_REGISTER_SCHEMA_NAME(unit_model::Unit, "bench.borrow.Unit")

// The measured functions: the gate finds them by this namespace, and any other
// function in small.wire's profile is a call it must not make.
namespace borrow_rows {
using namespace xbuffer;
using Buffer = XBuffer<unit_model::Unit>;

[[gnu::noinline]] std::string_view hand(Buffer& unit) {
    auto& raw = unit.raw();
    if (!raw.send_flags_clear()) return {};
    const auto* header = raw.arena();
    if (!header || header->free_bytes >= detail::wire_auto_compact_min_free ||
        header->used_end >= detail::wire_spare_scan_min || header->used_end > raw.get_size())
        return {};
    return {raw.data(), header->used_end};
}
[[gnu::noinline]] std::string_view wire(Buffer& unit) {
    if (const auto borrowed = unit.borrow_wire()) return *borrowed;
    return {};
}
[[gnu::noinline]] std::string_view scratch(Buffer& unit, std::string& saved) { return unit.borrow_wire(saved); }
} // namespace borrow_rows

namespace {
using borrow_rows::Buffer;
constexpr const char* kRows[] = {"small.hand", "small.wire", "small.scratch", "large.wire"};

Buffer make_unit(int items, int rolls) {
    auto b = Buffer::create(std::size_t(64) << 10, xbuffer::maximum_capacity(std::size_t(1) << 20));
    (void)b.edit([&](unit_model::Unit& u) {
        u.id = 900001;
        u.x = 12;
        u.y = 34;
        u.name = "a unit with a plausible name";
        u.items.reserve(std::uint32_t(items));
        for (int i = 0; i < items; ++i) {
            auto& item = u.items.emplace_back();
            item.id = std::uint32_t(i);
            item.count = 1;
            item.rolls.reserve(std::uint32_t(rolls));
            item.rolls.resize(std::uint32_t(rolls));
        }
    });
    return b;
}
Buffer small_unit() { return make_unit(8, 20); }
Buffer large_unit() { return make_unit(200, 24); }

int check() {
    Buffer small = small_unit(), large = large_unit();
    std::string saved;
    const std::string image = small.save_verified();
    const char* const at = small.raw().data();
    for (const std::string_view got :
         {borrow_rows::hand(small), borrow_rows::wire(small), borrow_rows::scratch(small, saved)}) {
        if (got.data() != at || got != image) {
            std::fprintf(stderr, "borrow_ir: a small row does not give save_verified's bytes in place\n");
            return 1;
        }
    }
    const std::string_view got = borrow_rows::wire(large);
    if (large.raw().arena()->used_end < xbuffer::detail::wire_spare_scan_min || got.data() != large.raw().data() ||
        got != large.save_verified()) {
        std::fprintf(stderr, "borrow_ir: the large row does not give save_verified's bytes in place\n");
        return 1;
    }
    std::printf("borrow_ir: check ok (small %zu B, large %zu B)\n", image.size(), got.size());
    return 0;
}

template <class Borrow>
int run_row(Buffer unit, int n, Borrow&& borrow) {
    std::size_t sum = borrow(unit).size();
    const std::size_t one = sum;
    for (int i = 0; i < n; ++i) {
        std::string_view got;
        BORROW_COLLECT(got = borrow(unit));
        sum += got.size();
    }
    return one != 0 && sum == one * std::size_t(n + 1) ? 0 : 1;
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    if (mode == "--list") {
        for (const char* r : kRows) std::printf("%s\n", r);
        return 0;
    }
    if (mode == "--check") return check();
    if (mode != "--row" || argc < 3) {
        std::fprintf(stderr, "usage: borrow_ir --list | --check | --row NAME [N]\n");
        return 2;
    }
    const std::string_view row = argv[2];
    const int n = argc > 3 ? std::atoi(argv[3]) : 20;
    std::string saved;
    if (row == "small.hand") return run_row(small_unit(), n, borrow_rows::hand);
    if (row == "small.wire") return run_row(small_unit(), n, borrow_rows::wire);
    if (row == "small.scratch") return run_row(small_unit(), n, [&](Buffer& u) { return borrow_rows::scratch(u, saved); });
    if (row == "large.wire") return run_row(large_unit(), n, borrow_rows::wire);
    std::fprintf(stderr, "borrow_ir: unknown row %.*s\n", int(row.size()), row.data());
    return 2;
}
