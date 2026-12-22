// Random writes on received messages, against a std model.
//
// Each step is a chain of a few hops: a message is received (random storage
// and maximum), changed by random writes (test_received_mutation's, through
// proxies and through plain references inside edit()), compared with the
// model, sent (compact, verified or dense) and received by the next hop.
//   - A proxy write below the maximum succeeds; at a tight maximum it may
//     report capacity_exceeded, never another code, and then changes nothing.
//   - A write inside edit() succeeds when the scope was given room, and
//     otherwise succeeds or records why, changing nothing.
//   - What is sent is received again and holds the model's content.
// Usage: test_received_fuzz [steps] [first seed]. A failure prints its seed:
// `test_received_fuzz 1 <seed>` runs that step alone. Built with exceptions
// on and off.
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "support/received_ops.hpp"

#include <algorithm>
#include <cstdlib>

using namespace received;

namespace {

std::uint64_t g_seed = 0;
std::vector<std::string> g_trace;   // what the step did, printed on failure

[[noreturn]] void fail(const std::string& what) {
    std::fprintf(stderr, "test_received_fuzz FAILED: seed %llu: %s\n", static_cast<unsigned long long>(g_seed), what.c_str());
    for (const auto& line : g_trace) std::fprintf(stderr, "  %s\n", line.c_str());
    std::exit(1);
}

// splitmix64
struct Rng {
    std::uint64_t state;
    std::uint64_t next() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15u);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
        return z ^ (z >> 31);
    }
    std::uint32_t below(std::uint32_t n) { return static_cast<std::uint32_t>(next() % n); }
};

Args random_args(Rng& rng, Donor& donor) {
    Args a = donor.args(rng.below(8));
    // Few keys, so that writes meet existing ones; every fourth has a block.
    a.key = 1 + rng.below(60) + (rng.below(4) == 0 ? 1000u : 0u);
    a.index = rng.below(64);
    a.count = 1 + rng.below(5);
    const std::uint32_t kind = rng.below(8);
    const std::uint32_t length = kind < 2 ? rng.below(11) : kind < 7 ? rng.below(60) : rng.below(900);
    a.text = std::string(length, static_cast<char>('a' + rng.below(26)));
    return a;
}

// Any write; mostly erasing ones once the message is large.
Op random_op(Rng& rng, std::size_t bytes) {
    if (bytes > 24000 && rng.below(3) != 0) {
        static constexpr Op smaller[] = {Op::rows_shrink, Op::rows_erase,   Op::items_erase,    Op::names_erase,
                                         Op::lines_erase, Op::title_assign, Op::numbers_shrink, Op::rows_field_assign,
                                         Op::table_erase, Op::labels_erase};
        return smaller[rng.below(static_cast<std::uint32_t>(std::size(smaller)))];
    }
    return static_cast<Op>(rng.below(op_count));
}
// Inside edit() these are several operations: a failure may leave the first ones done.
bool several(Op op) {
    return op == Op::rows_append || op == Op::lines_append || op == Op::plain_insert_batch || op == Op::ids_insert_batch;
}

void hop(Rng& rng, Donor& donor, Model& m, std::string& wire) {
    const Storage& storage = storages[rng.below(static_cast<std::uint32_t>(std::size(storages)))];
    const bool tight = rng.below(4) == 0;
    const std::size_t maximum = tight ? wire.size() + 64 + rng.below(4096) : large_maximum;
    g_trace.push_back(std::string("receive ") + std::to_string(wire.size()) + " bytes, " + storage.name +
                      ", maximum " + std::to_string(maximum));
    xo::XReceiver<xo::XLink::from_client> rx(storage.cap(maximum));
    auto received = rx.load<Root, xo::XCheck::full>(wire);
    if (!received) fail("message refused: " + received.error().message);
    Buffer& b = *received;
    if (const std::string d = differs(b, m); !d.empty()) fail("received content differs in " + d);

    const std::uint32_t writes = 1 + rng.below(10);
    for (std::uint32_t w = 0; w < writes; ++w) {
        const Op op = random_op(rng, wire.size());
        const Args a = random_args(rng, donor);
        const bool proxies = !edit_only(op) && (rng.below(3) != 0 || (tight && several(op)));
        const bool with_room = !proxies && !tight && (several(op) || rng.below(2) == 0);
        g_trace.push_back(std::string(proxies ? "proxy " : with_room ? "edit with room " : "edit ") + name_of(op) +
                          ", key " + std::to_string(a.key) + ", index " + std::to_string(a.index) + ", count " +
                          std::to_string(a.count) + ", text " + std::to_string(a.text.size()) + ", donor " +
                          std::to_string(a.donor_row));
        if (proxies) apply(op, a, b.root());
        else (void)b.edit([&](Root& r) { apply(op, a, r); }, with_room ? std::size_t(48) << 10 : 0);
        if (b.ok()) {
            apply(op, a, m);
        } else {
            const xo::XErrc code = b.error();
            const bool at_maximum = tight && code == xo::XErrc::capacity_exceeded;
            const bool in_scope = code == xo::XErrc::out_of_storage || code == xo::XErrc::borrowed;
            if (!at_maximum && (proxies || with_room || !in_scope))
                fail(std::string("write failed: ") + xo::to_string(code));
            b.clear_error();
        }
        if (const std::string d = differs(b, m); !d.empty()) fail("content differs in " + d);
    }
    const std::uint32_t kind = rng.below(3);
    auto sent = kind == 0   ? b.try_save_compact()
                : kind == 1 ? b.try_save_verified()
                            : b.try_save_verified(xo::XSaveOptions{.emission = xo::XWireEmission::dense});
    if (sent) {
        wire = std::move(*sent);
    } else {
        // At the maximum there may be no room to recompute the free directory.
        if (!tight || sent.error().code != xo::XErrc::capacity_exceeded)
            fail("send " + std::to_string(kind) + " refused: " + sent.error().message);
        wire = message_of(m);
    }
    if (const std::string d = differs(b, m); !d.empty()) fail("content after the send differs in " + d);
}

} // namespace

int main(int argc, char** argv) {
    const long steps = argc > 1 ? std::strtol(argv[1], nullptr, 10) : 400;
    const std::uint64_t first = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1;
    Donor donor;
    if (!donor.ok()) fail("the donor buffer");
    for (long step = 0; step < steps; ++step) {
        g_seed = first + static_cast<std::uint64_t>(step);
        g_trace.clear();
        Rng rng{g_seed * 0x9e3779b97f4a7c15u};
        Model m;
        for (std::uint32_t i = rng.below(30); i != 0; --i) apply(static_cast<Op>(rng.below(op_count)), random_args(rng, donor), m);
        std::string wire = message_of(m);
        for (std::uint32_t h = 0; h < 6; ++h) hop(rng, donor, m, wire);
    }
    std::printf("test_received_fuzz ok: %ld steps from seed %llu\n", steps, static_cast<unsigned long long>(first));
    return 0;
}
