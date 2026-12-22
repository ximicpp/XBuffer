// Single writes through proxies taken anew from the root, as user code writes
// them (docs/USER_GUIDE.md section 3.5): the Ir rows proxy.* (docs/PERF_GATE.md).
// The other programs of the gate hold a proxy or a reference across a loop, so
// what one new proxy costs shows up only here. A call makes 50 rounds.
//
//   fresh.push_pop  b.root().n().push_back(i), then pop_back()
//   held.push_pop   the same on one proxy, held for the 50 rounds
//
//   proxy_ir --list            the rows
//   proxy_ir --check           every row leaves the content that it should
//                              (the gate runs it first)
//   proxy_ir --row NAME [N]    N measured calls (default 20) after one warm-up;
//                              with PROXY_IR_COUNT=1 callgrind collects only
//                              inside them (valgrind --collect-atstart=no)
#include "xbuffer.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>

#if PROXY_IR_COUNT
#include <valgrind/callgrind.h>
#define PROXY_COLLECT(expr) do { CALLGRIND_TOGGLE_COLLECT; expr; CALLGRIND_TOGGLE_COLLECT; } while (0)
#else
#define PROXY_COLLECT(expr) do { expr; } while (0)
#endif

namespace proxy_model {
using namespace xbuffer;
struct State {
    XVector<std::int64_t> n;
};
} // namespace proxy_model
XBUFFER_RECORD(proxy_model::State, n)
XBUFFER_REGISTER_SCHEMA_NAME(proxy_model::State, "bench.proxy.State")

namespace {
using Buffer = xbuffer::XBuffer<proxy_model::State>;
constexpr std::int32_t kEntries = 1000, kRounds = 50;

Buffer make_state() {
    auto b = Buffer::create(std::size_t(1) << 16, xbuffer::maximum_capacity(std::size_t(8) << 20));
    (void)b.edit([](proxy_model::State& s) {
        s.n.reserve(2 * kEntries);
        for (std::int32_t i = 0; i < kEntries; ++i) s.n.push_back(i);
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

struct Row {
    const char* name;
    void (*run)(Buffer&);
};
constexpr Row kRows[] = {{"fresh.push_pop", fresh_push_pop}, {"held.push_pop", held_push_pop}};

// Every row leaves the vector as it was, and the last push below its end.
int check() {
    for (const Row& r : kRows) {
        auto b = make_state();
        b.root().n().push_back(-1);
        b.root().n().pop_back();
        r.run(b);
        const bool ok = b.read([](const proxy_model::State& s) {
            if (s.n.size() != std::uint32_t(kEntries) || s.n.data()[kEntries] != kRounds - 1) return false;
            for (std::int32_t i = 0; i < kEntries; ++i)
                if (s.n[std::uint32_t(i)] != i) return false;
            return true;
        });
        if (!ok) {
            std::fprintf(stderr, "proxy_ir: %s leaves the wrong content\n", r.name);
            return 1;
        }
    }
    std::printf("proxy_ir: check ok (%d entries, %d rounds a call)\n", int(kEntries), int(kRounds));
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    if (mode == "--list") {
        for (const Row& r : kRows) std::printf("%s\n", r.name);
        return 0;
    }
    if (mode == "--check") return check();
    if (mode != "--row" || argc < 3) {
        std::fprintf(stderr, "usage: proxy_ir --list | --check | --row NAME [N]\n");
        return 2;
    }
    for (const Row& r : kRows) {
        if (argv[2] != std::string_view(r.name)) continue;
        auto b = make_state();
        r.run(b);
        for (int i = argc > 3 ? std::atoi(argv[3]) : 20; i > 0; --i) PROXY_COLLECT(r.run(b));
        return 0;
    }
    std::fprintf(stderr, "proxy_ir: unknown row %s\n", argv[2]);
    return 2;
}
