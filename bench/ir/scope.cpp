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
#include "rows.hpp"
#include "xbuffer_receiver.hpp"
#include "slg/model_xbuffer.hpp"

#include <cstdint>
#include <cstring>
#include <string>

namespace {
using namespace xbuffer;
using Player = slg::xm::PlayerState;
using Buffer = XBuffer<Player>;

constexpr std::string_view kRows[] = {"edit.grown",   "edit.fresh",    "reload.grown",
                                      "reload.fresh", "receive.grown", "receive.fresh"};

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
    for (int i = 0; i < n; ++i) IR_COLLECT(ok += once());
    return ok == n ? 0 : 1;
}

[[gnu::noinline]] int reload_row(Buffer& b, int n, const std::string& wire) {
    XReceiver<XLink::server_peer> rx(maximum_capacity(std::size_t(1) << 20));
    int ok = 0;
    const auto once = [&] { return bool(rx.reload(b, wire)); };
    if (!once()) die("reload");
    for (int i = 0; i < n; ++i) IR_COLLECT(ok += once());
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
    for (int i = 0; i < n; ++i) IR_COLLECT(ok += once());
    return ok == n ? 0 : 1;
}

int run_on(Buffer& b, std::string_view row, int n) {
    std::string wire;
    b.save_verified_into(wire);
    if (row.starts_with("edit.")) return edit_row(b, n);
    return row.starts_with("reload.") ? reload_row(b, n, wire) : receive_row(b, n, wire);
}

Buffer subject(std::string_view row) {
    auto b = grown();
    return row.ends_with(".fresh") ? b.clone() : std::move(b);
}

int run(std::string_view row, int n) {
    auto b = subject(row);
    return run_on(b, row, n);
}

// Both buffers of a pair end with the same content.
void check() {
    std::string wires[2];
    for (const std::string_view row : kRows) {
        const bool fresh = row.ends_with(".fresh");
        auto b = subject(row);
        if (run_on(b, row, 2) != 0) die("a row failed");
        b.save_verified_into(wires[fresh]);
        if (fresh && wires[0] != wires[1]) die("the rows of a pair leave different content");
    }
}
} // namespace

int main(int argc, char** argv) { return rows_main(argc, argv, kRows, check, run); }
