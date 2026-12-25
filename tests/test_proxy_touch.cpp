// Proxy writes and the touch log (xbuffer_proxy.hpp, docs/DELTA_SYNC.md).
//
// Once a buffer keeps a touch log (its first touched_only delta, or a
// baseline with XDeltaRecord::touches), every proxy write touches what it
// changed: the bytes it wrote, a container's head, the elements it wrote or
// shifted, a block that replaced the old one, the blocks a fresh non-plain
// element reaches. Random proxy operations of every kind (scalars,
// optionals, strings, plain and non-plain vectors, sets and maps,
// element and keyed proxies, batch scopes) run on buffers of several
// storage kinds: relocating from 4 KiB, a movable slot, a pinned VM range, a
// tight maximum in a pinned slot and in a slot by content (failures, relayout
// at the maximum, moves), and the default. After
// every step:
//   - a touches delta (it carries only the touched bytes, no copy is kept)
//     brings its replica to the source's payload and holes: a write that
//     was not touched would be missing there;
//   - a touched_only delta equals the delta of a whole comparison over the
//     same stream, compares no more, and brings its replica to the source.
// Over the run the touched_only deltas compare far less than the whole
// comparisons (the log is kept across growth moves). Fixed cases: a proxy
// made before the log existed touches; a growth move keeps the log (the next
// touched_only delta compares less than a whole comparison); batch touches
// the whole object; leftovers in a block's padding reach the replica when the
// block grows in place. No try/catch: also built as test_proxy_touch_noexc.
//
//   test_proxy_touch [steps] [first-seed]     (default 700 steps per storage kind)
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "proxy_ops.hpp"

namespace {

// Steps of one to three operations, each step followed by the deltas.
void fuzz(Stream& s, std::uint64_t seed, int steps) {
    Ops ops(seed);
    for (g_step = 0; g_step < steps && g_failures == 0; ++g_step) {
        const int n = 1 + int(ops.rng()() % 3);
        for (int i = 0; i < n && g_failures == 0; ++i) {
            ops.op(s.src);
            ++totals.ops;
            if (!s.src.ok()) {
                ++totals.failed;
                s.src.clear_error();
            }
        }
        g_op = "sync";
        s.sync();
        ++totals.steps;
    }
}

// ---- fixed cases ----------------------------------------------------------------

// A proxy made before the buffer had a touch log touches once there is one.
void case_proxy_before_log() {
    g_kind = "fixed";
    g_op = "proxy_before_log";
    Stream s(Buffer::create(4096, XUntypedBuffer::maximum_capacity(std::size_t(1) << 22).with_growth(XGrowPolicy::Automatic)), 7);
    auto ints = s.src.root().ints();
    auto title = s.src.root().title();
    REQUIRE(ints.push_back(1) && title.assign("before"));
    s.sync();  // the first deltas make the log (key deltas)
    REQUIRE(ints.push_back(2) && title.assign("a title long enough for a block of its own, after the log"));
    s.sync();
    REQUIRE(ints.size() == 2u && s.rx.root().ints().size() == 2u && s.rx.root().title() == title.copy());
}

// A growth move keeps the log: the delta right after a proxy write that moved
// the storage compares only what was touched (and equals a whole comparison).
void case_move_keeps_log() {
    g_kind = "fixed";
    g_op = "move_keeps_log";
    Stream s(Buffer::create(4096, relocating()), 9);
    auto notes = s.src.root().notes();
    REQUIRE(notes.reserve(4000));
    s.sync();
    s.sync();
    const std::string note(300, 'n');
    std::size_t moves = 0;
    for (int i = 0; i < 4000 && moves < 3; ++i) {
        const void* before = s.src.raw().get_address();
        REQUIRE(notes.emplace_back(std::string_view(note)).valid());
        if (s.src.raw().get_address() == before) {
            if (i % 50 == 0) s.sync();
            continue;
        }
        ++moves;
        XDeltaOptions touched;
        touched.touched_only = true;
        std::string dt, dw;
        const auto st = xbuffer::save_delta_into(s.src, dt, s.tb, touched);
        const auto sw = xbuffer::save_delta_into(s.src, dw, s.wb);
        REQUIRE(dt == dw && !st.empty && !st.key);
        if (!(st.compared_bytes * 8 < sw.compared_bytes))
            std::fprintf(stderr, "  after the move: touched_only compared %llu, whole %llu\n",
                         (unsigned long long)st.compared_bytes, (unsigned long long)sw.compared_bytes);
        REQUIRE(st.compared_bytes * 8 < sw.compared_bytes);
        REQUIRE(bool(xbuffer_test::apply_checked(s.rt, dt, s.tcur)) && same_image(s.src, s.rt));
        std::string dx;
        const auto sx = xbuffer::save_delta_into(s.src, dx, s.xb);
        REQUIRE(!sx.empty && !sx.key);
        REQUIRE(bool(xbuffer_test::apply_checked(s.rx, dx, s.xcur)) && same_image(s.src, s.rx));
    }
    REQUIRE(moves == 3);
}

// batch touches the object and every block it reaches.
void case_batch() {
    g_kind = "fixed";
    g_op = "batch";
    Stream s(Buffer::create(4096, XUntypedBuffer::maximum_capacity(std::size_t(1) << 22).with_growth(XGrowPolicy::Automatic)), 11);
    auto players = s.src.root().players();
    for (int i = 0; i < 5; ++i) REQUIRE(players.emplace_back().name().assign("player " + std::to_string(i)));
    s.sync();
    s.sync();
    REQUIRE(players[2].batch([](Player& p) {
        p.level = 42;
        p.name = "a name long enough to take a block of its own inside the batch scope";
    }, 256));
    s.sync();
    REQUIRE(s.rx.root().players()[2].level().get() == 42);
}

// A block of an odd number of int32 ends in four bytes of padding, which may hold anything. Growing
// in place makes them an element that nobody wrote. A big-endian host converts elements and not
// padding, so their bytes in a delta change; on every host the replica stays the same.
template <typename Grow>
void grow_over_padding(const char* op, bool digest, Grow grow) {
    g_kind = "fixed";
    g_op = op;
    Stream s(Buffer::create(4096, XUntypedBuffer::maximum_capacity(std::size_t(1) << 22).with_growth(XGrowPolicy::Automatic)), 13);
    auto ints = s.src.root().ints();
    REQUIRE(ints.reserve(143) && ints.push_back(1));
    const auto* const data = s.src.plain_root().ints.data();
    const std::int32_t leftover = 0x01020304;
    std::memcpy(const_cast<std::int32_t*>(data) + 143, &leftover, 4);
    s.sync();  // key deltas
    REQUIRE(s.src.root().counter().set(1));
    s.sync();
    grow(s.src);
    const auto& grown = s.src.plain_root().ints;
    REQUIRE(grown.data() == data && grown.capacity() >= 300 && grown.size() == 1);
    if (digest) {
        XDeltaOptions o;
        o.digest = true;
        std::string d;
        const auto stats = save_delta_into(s.src, d, s.xb, o);
        REQUIRE(!stats.empty && !stats.key);
        REQUIRE(bool(xbuffer_test::apply_checked(s.rx, d, s.xcur)));
    }
    s.sync();
}
void case_grow_over_padding() {
    for (const bool digest : {false, true}) {
        grow_over_padding("grow_over_padding", digest, [](Buffer& b) { (void)b.root().ints().reserve(300); });
        grow_over_padding("grow_over_padding, transact", digest, [](Buffer& b) {
            (void)b.transact([](XRef<Root> r) { (void)r.ints().reserve(300); });
        });
        grow_over_padding("grow_over_padding, head touched", digest, [](Buffer& b) {
            Root& r = b.plain_root();
            r.ints.reserve(300);
            b.raw().touch(&r.ints, sizeof(r.ints));
        });
    }
}

} // namespace

int main(int argc, char** argv) {
    const int steps = argc > 1 ? std::atoi(argv[1]) : 700;
    const std::uint64_t first = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1;
    case_proxy_before_log();
    case_move_keeps_log();
    case_batch();
    case_grow_over_padding();
    std::uint64_t seed = first;
    for (const Kind& k : kKinds) {
        if (g_failures) break;
        g_kind = k.name;
        g_seed = seed;
        Stream s(k.make(), seed);
        fuzz(s, seed, steps);
        ++seed;
    }
    if (g_failures == 0) {
        // The log is kept and proxies touch precisely: touched_only deltas
        // compare far less than whole comparisons over the same stream.
        if (!(totals.compared_touched * 3 < totals.compared_whole && totals.shorter * 2 > totals.steps)) {
            std::fprintf(stderr, "FAIL touched_only compared %llu of %llu bytes, shorter in %zu of %zu steps\n",
                         (unsigned long long)totals.compared_touched, (unsigned long long)totals.compared_whole,
                         totals.shorter, totals.steps);
            ++g_failures;
        }
    }
    std::printf("test_proxy_touch: %zu steps, %zu ops (%zu failed), %zu touches deltas (%llu bytes), "
                "%zu touched_only deltas comparing %llu of %llu bytes (shorter in %zu steps), "
                "%zu relayouts for a lost free table%s\n",
                totals.steps, totals.ops, totals.failed, totals.touches_deltas,
                (unsigned long long)totals.touches_bytes, totals.touched_deltas,
                (unsigned long long)totals.compared_touched, (unsigned long long)totals.compared_whole, totals.shorter,
                totals.table_relayouts, g_failures ? " FAILED" : "");
    return g_failures ? 1 : 0;
}
