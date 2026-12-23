// A buffer whose edit() outgrew its slot against one that never did: the Ir
// rows scope.* of the perf gate (docs/PERF_GATE.md). A default buffer is made
// small and filled in one edit(), so its first scope ends in larger storage.
// Nothing of that may stay: every later operation costs what it costs on a
// buffer with the same content and storage that never grew in a scope.
//
//   <op>.grown   on the buffer that edit() filled past its slot
//   <op>.fresh   on its clone()
//
//   op   edit (one scalar) | reload (its own wire, trusted link)
//        | receive (the same wire by prepare() and commit())
//
//   scope_ir --list            the rows
//   scope_ir --check           both buffers of a pair do the same (the gate runs it first)
//   scope_ir --row NAME [N]    N measured calls (default 20) after one warm-up;
//                              with SCOPE_IR_COUNT=1 callgrind collects only
//                              inside them (valgrind --collect-atstart=no)
#include "xbuffer_receiver.hpp"
#include "slg/model_xbuffer.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

#if SCOPE_IR_COUNT
#include <valgrind/callgrind.h>
#define SCOPE_COLLECT(expr) do { CALLGRIND_TOGGLE_COLLECT; expr; CALLGRIND_TOGGLE_COLLECT; } while (0)
#else
#define SCOPE_COLLECT(expr) do { expr; } while (0)
#endif

namespace {
using namespace xbuffer;
using Player = slg::xm::PlayerState;
using Buffer = XBuffer<Player>;

constexpr std::string_view kRows[] = {"edit.grown",   "edit.fresh",    "reload.grown",
                                      "reload.fresh", "receive.grown", "receive.fresh"};

[[noreturn]] void die(const char* what) {
    std::fprintf(stderr, "scope_ir: %s\n", what);
    std::exit(1);
}

// A player of about 5 KB, written by one scope into a 1 KiB slot.
Buffer grown() {
    auto b = Buffer::create(256, maximum_capacity(std::size_t(1) << 20));
    const std::size_t start = b.accessible_bytes();
    (void)b.edit([](Player& p) {
        p.player_id = 900001;
        p.name.assign("player-with-a-plausible-name");
        for (int i = 0; i < 24; ++i) {
            auto& h = p.heroes.emplace_back();
            h.id = i + 1;
            h.name.assign("hero-" + std::to_string(h.id) + "-of-the-north");
            for (int k = 0; k < 3; ++k) h.skills.emplace_back().id = i * 10 + k;
        }
        for (int i = 0; i < 20; ++i) p.items.emplace(1000 + i * 11, std::int64_t(i));
    });
    if (!b.ok()) die("fixture");
    if (b.accessible_bytes() <= start) die("the scope did not outgrow the slot");
    return b;
}

// Not inlined, so both rows of a pair run the same code around the call.
[[gnu::noinline]] int edit_row(Buffer& b, int n) {
    int ok = 0;
    const auto once = [&] { return b.edit([](Player& p) { ++p.player_id; }); };
    if (!once()) die("edit");
    for (int i = 0; i < n; ++i) SCOPE_COLLECT(ok += once());
    return ok == n ? 0 : 1;
}

[[gnu::noinline]] int reload_row(Buffer& b, int n, const std::string& wire) {
    XReceiver<XLink::server_peer> rx(maximum_capacity(std::size_t(1) << 20));
    int ok = 0;
    const auto once = [&] { return bool(rx.reload(b, wire)); };
    if (!once()) die("reload");
    for (int i = 0; i < n; ++i) SCOPE_COLLECT(ok += once());
    return ok == n ? 0 : 1;
}

[[gnu::noinline]] int receive_row(Buffer& b, int n, const std::string& wire) {
    XReceiver<XLink::server_peer> rx(maximum_capacity(std::size_t(1) << 20));
    int ok = 0;
    const auto once = [&] {
        const auto room = rx.prepare(b, wire.size());
        if (!room) return false;
        std::memcpy(room->data(), wire.data(), wire.size());
        return bool(rx.commit(b, wire.size()));
    };
    if (!once()) die("commit");
    for (int i = 0; i < n; ++i) SCOPE_COLLECT(ok += once());
    return ok == n ? 0 : 1;
}

bool known(std::string_view row) {
    for (const std::string_view r : kRows)
        if (r == row) return true;
    return false;
}

int run(std::string_view row, int n, Buffer& b) {
    std::string wire;
    b.save_verified_into(wire);
    if (row.starts_with("edit.")) return edit_row(b, n);
    return row.starts_with("reload.") ? reload_row(b, n, wire) : receive_row(b, n, wire);
}

Buffer subject(std::string_view row) {
    auto b = grown();
    return row.ends_with(".fresh") ? b.clone() : std::move(b);
}

int check() {
    std::string wires[2];
    for (const std::string_view row : kRows) {
        auto b = subject(row);
        if (run(row, 2, b) != 0) die("a row failed");
        b.save_verified_into(wires[row.ends_with(".fresh")]);
        if (row.ends_with(".fresh") && wires[0] != wires[1]) die("the rows of a pair leave different content");
    }
    std::printf("scope_ir: check ok (%zu B)\n", wires[0].size());
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    if (mode == "--list") {
        for (const std::string_view r : kRows) std::printf("%.*s\n", int(r.size()), r.data());
        return 0;
    }
    if (mode == "--check") return check();
    if (mode != "--row" || argc < 3 || !known(argv[2])) {
        std::fprintf(stderr, "usage: scope_ir --list | --check | --row NAME [N]\n");
        return 2;
    }
    auto b = subject(argv[2]);
    return run(argv[2], argc > 3 ? std::atoi(argv[3]) : 20, b);
}
