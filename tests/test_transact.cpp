// Proxy transactions (XUntypedBuffer::transact, xbuffer_buffer.hpp).
//
// Random steps on buffers of several storage kinds (relocating from 4 KiB, a
// movable slot, a pinned VM range, the default, a tight maximum (failures,
// relayout at it) in a pinned slot and in a slot by content (a relayout may
// leave a quarter of the slot)): one to four random proxy operations
// of every kind (now and then followed by a free-table replacement, the path
// that recomputes a lost table) run inside a transaction, which commits,
// returns false, throws, or fails inside (an operation that runs out of
// room). After each step:
//   - a rolled-back transaction left the image as it was: the same payload
//     bytes and holes, zero bytes past the used size still zero, no
//     recorded failure, and the status names the cause (aborted, the
//     failing operation's code);
//   - a committed transaction left the same image as the same operations on
//     a clone without a transaction (byte for byte, holes included; until a
//     relayout moves the clone to a smaller slot, which the source does
//     only at its commit);
//   - the delta streams of test_proxy_touch check that the commit's touches
//     (the blocks written) are complete and that a rollback needs none;
//   - the used size lies inside the storage's length.
// Plain proxy operations run between transactions, so a rollback meets
// touches that wait for the next delta.
//
// Fixed cases: commit and abort; a failure inside (its code, rolled back,
// the failure cleared); a throw (rethrown after the rollback); refusals
// before f (a recorded failure, a pin scope, no root, a replica) and inside
// f (edit, build, relayout, a delta, a nested transaction: all roll back),
// read inside f; a reset or a move of the buffer inside f (the transaction
// ends, its writes stay); a transaction on another buffer inside f; a
// relayout at the maximum inside f (no smaller slot until the commit);
// storage calls inside f (shrink_to_fit, reclaim_tail_pages,
// set_maximum_capacity, set_growth_policy roll back; save() keeps the
// length); a storage move inside f; the commit's
// touches keep the delta short (touched_only compares the written blocks,
// a touches delta is no key delta) and a rollback sends nothing; a
// free-table replacement inside f (whole image saved); removing and replacing
// records whose containers hold strings and containers themselves; no memory
// for the text of a failure (rolled back all the same, the code alone).
//
// Built with and without exceptions (test_transact_noexc).
//
//   test_transact [steps] [first-seed]     (default 600 steps per storage kind)
#include <cstdlib>
#include <new>
#include <stdexcept>
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "proxy_ops.hpp"

#if !XBUFFER_NO_EXCEPTIONS
static bool g_no_memory = false;
void* operator new(std::size_t bytes) {
    if (!g_no_memory)
        if (void* p = std::malloc(bytes ? bytes : 1)) return p;
    throw std::bad_alloc();
}
void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept {
    return g_no_memory ? nullptr : std::malloc(bytes ? bytes : 1);
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
#endif

namespace nested {
struct Kid {
    std::int32_t id{0};
    XString name;
    XVector<XString> tags;
};
struct Node {
    std::int32_t id{0};
    XString name;
    XVector<Kid> kids;
    XMap<std::int32_t, XString> by_id;
    XOptional<XString> best;
    friend bool operator<(const Node& a, const Node& b) { return a.id < b.id; }
    friend bool operator==(const Node& a, const Node& b) { return a.id == b.id; }
};
struct Tree {
    XVector<std::int32_t> pad;   // its length moves the blocks after it
    XVector<Node> items;
    XMap<std::int32_t, Kid> bag;
    XMap<XString, Node> named;
    XSet<Node> roster;
    XOptional<Node> best;
    XVector<XVector<Kid>> grid;
};
} // namespace nested
XBUFFER_RECORD(nested::Kid, id, name, tags)
XBUFFER_RECORD(nested::Node, id, name, kids, by_id, best)
XBUFFER_RECORD(nested::Tree, pad, items, bag, named, roster, best, grid)
XBUFFER_REGISTER_SCHEMA_NAME(nested::Tree, "test.transact.Tree")

namespace {

// Like REQUIRE inside a function that returns a value: the failure counts,
// the function goes on.
#define CHECK(c)                                                                                         \
    do {                                                                                                 \
        if (!(c)) {                                                                                      \
            std::fprintf(stderr, "FAIL %s seed %llu step %d op %s: %s:%d: %s\n", g_kind,                \
                         (unsigned long long)g_seed, g_step, g_op, __FILE__, __LINE__, #c);              \
            ++g_failures;                                                                                \
        }                                                                                                \
    } while (0)

// Test builds as <name>_layout: any free block brings a layout on.
#if defined(XBUFFER_STRESS_LAYOUT)
constexpr bool kStressLayout = true;
#else
constexpr bool kStressLayout = false;
#endif

struct TxTotals {
    std::size_t steps = 0, commits = 0, compared = 0, aborts = 0, failed = 0, thrown = 0, relayouts = 0, moves = 0, tables = 0, refits = 0, other_room = 0;
} tx;

// The image as a transaction found it: payload, holes, and which bytes past
// the used size were zero.
struct Snapshot {
    std::string payload;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> holes;
    std::string tail;
};
constexpr std::size_t kTail = 64 * 1024;

std::string tail_of(const Buffer& b) {
    const auto used = static_cast<std::size_t>(b.raw().arena()->used_end);
    const std::size_t end = std::min(b.raw().get_size(), used + kTail);
    return std::string(static_cast<const char*>(b.raw().get_address()) + used, end - used);
}
bool tail_clean(const Buffer& b) {
    const auto used = static_cast<std::size_t>(b.raw().arena()->used_end);
    const char* p = static_cast<const char*>(b.raw().get_address());
    for (std::size_t i = used; i < b.raw().get_size(); ++i)
        if (p[i] != 0) return false;
    return true;
}
Snapshot snap(const Buffer& b) { return {payload_of(b), holes_of(b), tail_of(b)}; }
bool rolled_back(const Buffer& b, const Snapshot& s) {
    if (payload_of(b) != s.payload || holes_of(b) != s.holes) return false;
    const std::string now = tail_of(b);
    for (std::size_t i = 0; i < std::min(now.size(), s.tail.size()); ++i)
        if (s.tail[i] == 0 && now[i] != 0) return false;
    return true;
}

struct Boom {};

// Replaces the free table with the buffer's own free regions: as they are
// (the directory first: adopted) or reversed (rebuilt). Near the maximum a
// rebuild may find no room for the directory: the table stays lost. One that
// lost a region already is not the whole free space: left alone.
void replace_table(Buffer& b, bool reversed) {
    if (!b.raw().free_table_complete()) return;
    std::vector<XBufferCore::WireHole> regions;
    b.raw().for_each_free_region([&](XBufferCore::WireHole h) { regions.push_back(h); });
    if (reversed) std::reverse(regions.begin(), regions.end());
#if XBUFFER_NO_EXCEPTIONS
    (void)b.raw().replace_free_blocks_v(regions);
#else
    try {
        b.raw().replace_free_blocks(regions);
    } catch (const XException&) {
    }
#endif
}

// ---- random steps ---------------------------------------------------------------

void fuzz(const Kind& k, std::uint64_t seed, int steps) {
    Stream s(k.make(), seed);
    Ops ops(seed);
    std::mt19937_64 dice(seed * 0x9E3779B97F4A7C15ull + 1);
    for (g_step = 0; g_step < steps && g_failures == 0; ++g_step) {
        // Plain operations first, now and then (touches wait in the log).
        if (dice() % 3 == 0) {
            g_op = "plain";
            for (int i = 1 + int(dice() % 2); i > 0; --i) {
                ops.op(s.src);
                if (!s.src.ok()) s.src.clear_error();
            }
        }
        const Snapshot before = snap(s.src);
        // A clone's bytes past its used size are zero; the source's may not
        // be after a relayout (a fresh block's spare capacity then shows
        // them): compare only from a clean tail.
        Buffer twin = s.src.clone();
        const bool twin_same = tail_clean(s.src) && same_image(twin, s.src);
        Ops replay = ops;
        bool twin_live = twin_same, twin_differs = false;
        std::vector<const char*> names;  // the operations inside, for a failure report
        int compared = 0;
        const int n = 1 + int(dice() % 4);
        const int mode = int(dice() % 100);  // < 20: return false; < 25: throw; else commit
        const std::uint64_t epoch = s.src.raw().epoch();
        const void* address = s.src.raw().get_address();
        XErrc inside = XErrc::ok;
        std::uint64_t before_commit = 0;
        bool threw = false;
        XStatus st;
        g_op = "transact";
#if !XBUFFER_NO_EXCEPTIONS
        try {
#endif
            st = s.src.transact([&](XRef<Root>) -> bool {
                // Each operation also on the clone, without a transaction:
                // the same image after each (until one fails).
                for (int i = 0; i < n; ++i) {
                    const std::uint64_t src_epoch = s.src.raw().epoch();
                    const bool same_room = s.src.raw().get_size() == twin.raw().get_size();
                    ops.op(s.src, false);
                    names.push_back(g_op);
                    if (!twin_live) continue;
                    const std::uint64_t twin_epoch = twin.raw().epoch();
                    replay.op(twin, false);
                    if (!s.src.ok() || !twin.ok()) {
                        twin_live = false;
                        continue;
                    }
                    // A twin that relayouted moved to a smaller,
                    // clean slot (its epoch advanced once more); the source
                    // keeps its slot (and what the relayout left past the
                    // used size) until the commit: bytes no block clears
                    // may differ from here on. So may all of them when the
                    // twin was laid out instead of growing: the source grew.
                    const auto twin_moves = twin.raw().epoch() - twin_epoch;
                    if ((twin.raw().storage_kind() == XStorageKind::MovableSlot &&
                         twin_moves > s.src.raw().epoch() - src_epoch) ||
                        (twin_moves != 0 && twin.raw().arena()->used_end < s.src.raw().arena()->used_end)) {
                        ++tx.refits;
                        twin_live = false;
                        continue;
                    }
                    // Storage of another length: a clone's may be shorter
                    // than its source's, and a range written in a transaction
                    // gets its room before the write, outside of one only
                    // when it needs it. The shorter one cuts a free block
                    // (or has no room for a larger free directory) where the
                    // longer one uses its tail: blocks lie elsewhere from
                    // here on.
                    if ((!same_room || s.src.raw().get_size() != twin.raw().get_size()) &&
                        twin.raw().arena()->used_end != s.src.raw().arena()->used_end) {
                        ++tx.other_room;
                        twin_live = false;
                        continue;
                    }
                    // Stress mode lays the twin out at any growth that finds
                    // a free block; the source, in a transaction, only when
                    // the maximum leaves nothing else, so later in the same
                    // operation: with other bytes in the blocks by then.
                    if (kStressLayout && twin_moves != 0) {
                        ++tx.refits;
                        twin_live = false;
                        continue;
                    }
#if defined(XBUFFER_STRESS_SPLIT)
                    // Stress mode split the twin at the batch's first growth
                    // (the transaction does not split): its blocks may lie
                    // elsewhere from here on.
                    if (std::string_view(g_op) == "batch") {
                        twin_live = false;
                        continue;
                    }
#endif
                    ++compared;
                    if (!same_image(twin, s.src)) {
#if defined(XBUFFER_DETAIL_SLOT_ASAN)
                        // AddressSanitizer builds hold the blocks an operation
                        // retires until its scope ends, in a transaction they
                        // do not: the twin's blocks may lie elsewhere from
                        // here on, with the same content.
                        constexpr XCompactOptions canonical{.slack_div = 0};
                        twin_live = false;
                        if (twin.save_compact(canonical) == s.src.clone().save_compact(canonical)) continue;
#endif
                        describe_diff(twin, s.src);
                        twin_differs = true;
                        twin_live = false;
                    }
                }
                // Now and then the free table replaced (the path that
                // recomputes a lost one), on both.
                if (s.src.ok() && dice() % 16 == 0) {
                    names.push_back("free_table");
                    ++tx.tables;
                    const bool reversed = dice() % 2 != 0;
                    replace_table(s.src, reversed);
                    if (twin_live) {
                        replace_table(twin, reversed);
                        ++compared;
                        if (!same_image(twin, s.src)) {
                            describe_diff(twin, s.src);
                            twin_differs = true;
                            twin_live = false;
                        }
                    }
                }
                inside = s.src.error();
                before_commit = s.src.raw().epoch();
                if (mode < 20) return false;
#if !XBUFFER_NO_EXCEPTIONS
                if (mode < 25) throw Boom{};
#endif
                return true;
            });
#if !XBUFFER_NO_EXCEPTIONS
        } catch (const Boom&) {
            threw = true;
        }
#endif
        REQUIRE(!twin_differs);
        tx.compared += compared;
        tx.relayouts += s.src.raw().epoch() != epoch && s.src.raw().get_address() == address;
        tx.moves += s.src.raw().get_address() != address;
        if (threw) {
            ++tx.thrown;
            REQUIRE(mode >= 20 && mode < 25);
            REQUIRE(rolled_back(s.src, before) && s.src.ok());
        } else if (st) {
            ++tx.commits;
            REQUIRE(inside == XErrc::ok && mode >= (XBUFFER_NO_EXCEPTIONS ? 20 : 25));
            REQUIRE(s.src.ok());
            // The commit of a transaction that grew the storage lays the source
            // out when that pays, the twin does so at its next growth.
            // (Stress mode: for any free block, so not always to fewer bytes.)
            if (twin_live && s.src.raw().epoch() != before_commit &&
                (kStressLayout || s.src.raw().arena()->used_end < twin.raw().arena()->used_end)) {
                ++tx.refits;
                twin_live = false;
            }
            if (twin_live) REQUIRE(same_image(twin, s.src));
        } else {
            if (inside != XErrc::ok) {
                ++tx.failed;
                REQUIRE(st.code() == inside);
            } else {
                ++tx.aborts;
                REQUIRE(mode < 20 && st.code() == XErrc::aborted);
            }
            REQUIRE(rolled_back(s.src, before));
            REQUIRE(s.src.ok());
        }
        REQUIRE(s.src.raw().arena()->used_end <= s.src.raw().get_size());
        g_op = "sync";
        s.sync();
        if (g_failures) {
            std::fprintf(stderr, "  the step's transaction (%s):", st ? "committed" : to_string(st.code()));
            for (const char* name : names) std::fprintf(stderr, " %s", name);
            std::fprintf(stderr, "\n");
        }
        ++tx.steps;
    }
}

// ---- fixed cases ----------------------------------------------------------------

Buffer automatic(std::size_t max) {
    return Buffer::create(4096, XUntypedBuffer::maximum_capacity(max).with_growth(XGrowPolicy::Automatic));
}

void case_commit_abort() {
    g_op = "commit_abort";
    Buffer b = automatic(std::size_t(1) << 22);
    auto r = b.root();
    REQUIRE(r.title().assign("start") && r.ints().push_back(1));
    XStatus st = b.transact([](XRef<Root> root) {
        root.counter() += 5;
        (void)root.title().assign("a title long enough for a block of its own, written in a transaction");
        (void)root.ints().push_back(2);
    });
    REQUIRE(st && b.ok() && r.counter().get() == 5 && r.ints().size() == 2u);
    const Snapshot before = snap(b);
    st = b.transact([](XRef<Root> root) -> bool {
        root.counter() += 1;
        (void)root.title().append(" and more");
        for (int i = 0; i < 1000; ++i) (void)root.ints().push_back(i);
        (void)root.players().emplace_back().name().assign("someone");
        return false;
    });
    REQUIRE(!st && st.code() == XErrc::aborted && b.ok());
    REQUIRE(rolled_back(b, before));
    REQUIRE(r.counter().get() == 5 && r.ints().size() == 2u && r.players().size() == 0u);
    // The typed buffer and the untyped one share the implementation.
    st = b.raw().transact<Root>([](XRef<Root> root) { root.counter() += 1; });
    REQUIRE(st && r.counter().get() == 6);
}

// An operation inside fails: its code, everything rolled back, the failure
// cleared. A recorded failure refuses the next transaction before f.
void case_failure_inside() {
    g_op = "failure_inside";
    Buffer b = automatic(24 * 1024);
    auto r = b.root();
    REQUIRE(r.ints().push_back(1));
    const Snapshot before = snap(b);
    bool ran_on = false;
    XStatus st = b.transact([&](XRef<Root> root) {
        root.counter() = 9;
        for (int i = 0; i < 100000 && root.ints().push_back(i); ++i) {}
        ran_on = true;
    });
    REQUIRE(!st && st.code() == XErrc::capacity_exceeded && ran_on);
    REQUIRE(b.ok() && rolled_back(b, before) && r.counter().get() == 0);

    for (int i = 0; i < 100000 && r.ints().push_back(i); ++i) {}
    REQUIRE(!b.ok());
    const XErrc failed = b.error();
    bool called = false;
    st = b.transact([&](XRef<Root>) { called = true; });
    REQUIRE(!st && st.code() == failed && !called);
    b.clear_error();
}

#if !XBUFFER_NO_EXCEPTIONS
// No memory for the text of the failure: the transaction ends and rolls back
// as ever, and the status has the code alone.
void case_no_memory_for_the_text() {
    g_op = "no_memory_for_the_text";
    for (const bool fails : {true, false}) {
        Buffer b = automatic(24 * 1024);
        auto r = b.root();
        REQUIRE(r.ints().push_back(1));
        const Snapshot before = snap(b);
        XStatus st = b.transact([&](XRef<Root> root) {
            root.counter() = 9;
            if (fails) (void)root.ints().resize(100000);
            g_no_memory = true;
            return false;
        });
        g_no_memory = false;
        REQUIRE(!st && st.code() == (fails ? XErrc::capacity_exceeded : XErrc::aborted) && st.error().message.empty());
        REQUIRE(b.ok() && rolled_back(b, before) && r.counter().get() == 0);
        st = b.transact([](XRef<Root> root) { root.counter() = 5; });
        REQUIRE(st && r.counter().get() == 5);
    }
    // Refused before f.
    Buffer b = automatic(24 * 1024);
    (void)b.root().ints().resize(100000);
    g_no_memory = true;
    const XStatus st = b.transact([](XRef<Root>) {});
    g_no_memory = false;
    REQUIRE(!st && st.code() == XErrc::capacity_exceeded && st.error().message.empty());
}

void case_throw() {
    g_op = "throw";
    Buffer b = automatic(std::size_t(1) << 22);
    auto r = b.root();
    REQUIRE(r.title().assign("kept"));
    const Snapshot before = snap(b);
    bool caught = false;
    try {
        (void)b.transact([](XRef<Root> root) {
            (void)root.title().assign("not kept, and long enough for a block of its own");
            (void)root.notes().emplace_back(std::string_view("a note"));
            throw std::runtime_error("boom");
        });
    } catch (const std::runtime_error&) {
        caught = true;
    }
    REQUIRE(caught && b.ok() && rolled_back(b, before) && r.title().copy() == "kept");
}
#endif

// Refused before f, nothing changed: a pin scope, no root, a replica.
void case_refused_before() {
    g_op = "refused_before";
    Buffer b = automatic(std::size_t(1) << 22);
    REQUIRE(b.root().ints().push_back(1));
    bool called = false;
    XStatus inner;
    REQUIRE(b.edit([&](Root&) { inner = b.transact([&](XRef<Root>) { called = true; }); }));
    REQUIRE(!inner && inner.code() == XErrc::borrowed && !called);

    XUntypedBuffer empty(4096);
    const XStatus none = empty.transact<Root>([&](XRef<Root>) { called = true; });
    REQUIRE(!none && none.code() == XErrc::no_root && !called);

    Stream s(automatic(std::size_t(1) << 22), 3);
    REQUIRE(s.src.root().title().assign("for the replica"));
    s.sync();
    const XStatus replica = s.rx.transact([&](XRef<Root>) { called = true; });
    REQUIRE(!replica && replica.code() == XErrc::invalid_state && !called);
}

// Refused inside f, and the transaction rolls back: edit, build, relayout,
// a nested transaction on the same buffer. A delta inside f is refused (no
// failure recorded). read works.
void case_refused_inside() {
    g_op = "refused_inside";
    Stream s(automatic(std::size_t(1) << 22), 5);
    auto r = s.src.root();
    REQUIRE(r.title().assign("before") && r.ints().push_back(1));
    s.sync();
    s.sync();
    const Snapshot before = snap(s.src);
    bool edited = true, built = true;
    XStatus relaid, nested;
    XErrc delta = XErrc::ok;
    std::int64_t seen = -1;
    for (int which = 0; which < 5; ++which) {
        const XStatus st = s.src.transact([&](XRef<Root> root) {
            root.counter() += 1;
            (void)root.title().assign("inside, long enough for a block of its own somewhere");
            switch (which) {
                case 0: edited = s.src.edit([](Root& x) { x.counter = 100; }); break;
                case 1: built = s.src.raw().build<Root>([](Root& x) { x.counter = 100; }); break;
                case 2: relaid = s.src.relayout(); break;
                case 3: nested = s.src.transact([](XRef<Root> x) { x.counter() += 100; }); break;
                default: {
                    std::string out;
                    const auto d = s.src.try_save_delta_into(out, s.xb);
                    delta = d ? XErrc::ok : d.error().code;
                    seen = s.src.read([](const Root& x) { return x.counter; });
                    break;
                }
            }
        });
        if (which < 4) {
            REQUIRE(!st && st.code() == XErrc::invalid_state);
            REQUIRE(s.src.ok() && rolled_back(s.src, before));
        } else {
            REQUIRE(st && delta == XErrc::invalid_state && seen == 1);
        }
    }
    REQUIRE(!edited && !built && !relaid && relaid.code() == XErrc::invalid_state);
    REQUIRE(!nested && nested.code() == XErrc::invalid_state);
    s.sync();  // the delta after the commit
    REQUIRE(s.rx.root().counter().get() == 1);
}

// A reset or a move of the buffer inside f ends the transaction: its writes
// stay, invalid_state. The next transaction works.
void case_replaced_inside() {
    g_op = "replaced_inside";
    Buffer b = automatic(std::size_t(1) << 22);
    REQUIRE(b.root().ints().push_back(1));
    XStatus st = b.transact([&](XRef<Root> root) {
        root.counter() = 3;
        (void)b.reset().counter().set(4);
    });
    REQUIRE(!st && st.code() == XErrc::invalid_state && b.ok());
    REQUIRE(b.root().counter().get() == 4 && b.root().ints().size() == 0u);

    Buffer moved;
    st = b.transact([&](XRef<Root> root) {
        root.counter() = 5;
        moved = std::move(b);
        (void)root.counter().set(6);  // follows the content
    });
    REQUIRE(!st && st.code() == XErrc::invalid_state);
    REQUIRE(moved.root().counter().get() == 6);
    st = moved.transact([](XRef<Root> root) -> bool {
        root.counter() = 7;
        return false;
    });
    REQUIRE(!st && st.code() == XErrc::aborted && moved.root().counter().get() == 6);

    Buffer other = automatic(std::size_t(1) << 22);
    REQUIRE(other.root().ints().push_back(2));
    st = moved.transact([&](XRef<Root> root) {
        root.counter() = 8;
        moved.raw().swap(other.raw());
    });
    REQUIRE(!st && st.code() == XErrc::invalid_state);
    REQUIRE(other.root().counter().get() == 8 && moved.root().ints()[0].get() == 2);
}

// A transaction on another buffer inside f: its own log, its own outcome.
void case_other_buffer() {
    g_op = "other_buffer";
    Buffer a = automatic(std::size_t(1) << 22), b = automatic(std::size_t(1) << 22);
    REQUIRE(a.root().ints().push_back(1) && b.root().ints().push_back(1));
    const Snapshot before = snap(a);
    XStatus inner, inner2;
    XStatus st = a.transact([&](XRef<Root> ra) -> bool {
        ra.counter() += 5;
        (void)ra.ints().append(500, 7);
        inner = b.transact([](XRef<Root> rb) { rb.counter() += 7; (void)rb.ints().append(300, 9); });
        inner2 = b.transact([](XRef<Root> rb) -> bool { rb.counter() += 100; return false; });
        return false;
    });
    REQUIRE(!st && st.code() == XErrc::aborted && rolled_back(a, before));
    REQUIRE(inner && !inner2 && inner2.code() == XErrc::aborted);
    REQUIRE(b.root().counter().get() == 7 && b.root().ints().size() == 301u);
    st = a.transact([](XRef<Root> ra) { ra.counter() += 1; });
    REQUIRE(st && a.root().counter().get() == 1);
}

// A tight buffer with holes but no run long enough: a growing vector inside
// f relayouts at the maximum. Abort: the image before the relayout comes
// back. Commit: the same image as without a transaction, and the deltas.
void case_relayout_at_maximum() {
    g_op = "relayout_at_maximum";
    for (int commit = 0; commit < 2; ++commit) {
        Stream s(automatic(24 * 1024), 21 + commit);
        auto notes = s.src.root().notes();
        const std::string note(200, 'n');
        while (s.src.raw().arena()->used_end + 512 < 24 * 1024 && notes.emplace_back(std::string_view(note)).valid()) {}
        s.src.clear_error();
        for (std::uint32_t i = notes.size(); i-- > 0;)
            if (i % 2 == 0) REQUIRE(notes.erase(i));
        const std::uint32_t kept = notes.size();
        REQUIRE(kept > 20u);
        s.sync();
        const Snapshot before = snap(s.src);
        Buffer twin = s.src.clone();
        REQUIRE(same_image(twin, s.src));
        const std::uint64_t epoch = s.src.raw().epoch();
        std::uint64_t inside = 0;
        const auto grow = [](XRef<Root> root) { return root.ints().append(1000, 3); };
        const XStatus st = s.src.transact([&](XRef<Root> root) -> bool {
            const bool grown = grow(root);
            inside = s.src.raw().epoch();
            return grown && commit == 1;
        });
        REQUIRE(inside != epoch);  // the relayout ran inside
        if (commit) {
            REQUIRE(st && s.src.root().ints().size() == 1000u);
            REQUIRE(grow(twin.root()) && same_image(twin, s.src));
        } else {
            REQUIRE(!st && st.code() == XErrc::aborted && rolled_back(s.src, before));
            REQUIRE(notes.size() == kept && notes[0].copy() == note);  // proxies still work
        }
        s.sync();
    }
}

// Holes, and room for one more text at the end but for nothing else: the text
// goes there in a transaction too. (Asking for more, such as a longer vector,
// would lay the content out, and leave another image than without one.)
void case_text_at_maximum() {
    g_op = "text_at_maximum";
    constexpr std::size_t limit = 24 * 1024, block = 104;
    const std::string note(199, 'n'), text(block - 1, 't');
    for (int mode = 0; mode < 4; ++mode) {
        Stream s(automatic(limit), 31 + mode);
        const auto room = [&] { return limit - s.src.raw().arena()->used_end; };
        auto notes = s.src.root().notes();
        REQUIRE(notes.reserve(200));
        while (room() > 600) REQUIRE(notes.emplace_back(std::string_view(note)).valid());
        REQUIRE(notes.emplace_back(std::string(room() - block - 1, 'f')).valid() && room() == block);
        REQUIRE(notes.emplace_back().valid());
        for (std::uint32_t i = 40; i-- > 0;) REQUIRE(notes[i].assign("gone") && notes.erase(i));
        s.sync();
        const Snapshot before = snap(s.src);
        Buffer twin = s.src.clone();
        REQUIRE(same_image(twin, s.src));
        const auto write = [&](XRef<Root> root) {
            auto to = root.notes();
            return mode / 2 ? to[to.size() - 1u].append(text) : to.emplace_back(std::string_view(text)).valid();
        };
        const XStatus st = s.src.transact([&](XRef<Root> root) -> bool { return write(root) && mode % 2; });
        if (mode % 2) REQUIRE(st && write(twin.root()) && same_image(twin, s.src));
        else REQUIRE(!st && st.code() == XErrc::aborted && rolled_back(s.src, before));
        s.sync();
    }
}

// A buffer at its maximum with most of its content erased: a string
// that needs room relayouts inside f, leaving the content under a quarter of
// the slot. No smaller slot while the transaction is open (the rollback
// writes the image from before the relayout into this storage): abort
// restores it there; the commit moves to the smaller slot.
void case_relayout_refit() {
    g_op = "relayout_refit";
    for (int commit = 0; commit < 2; ++commit) {
        Stream s(Buffer::create(256, maximum_capacity(64 * 1024)), 41 + commit);
        auto names = s.src.root().names();
        const std::string name(200, 'a');
        std::int32_t n = 0;
        while (names[n].assign(name)) ++n;
        s.src.clear_error();
        (void)names.erase(n);  // an entry whose text found no room
        for (std::int32_t k = 0; k + 4 < n; ++k) REQUIRE(names.erase(k));
        s.sync();
        const std::size_t reach = s.src.raw().reservation_limit();
        REQUIRE(s.src.raw().arena()->used_end > reach / 2);
        const Snapshot before = snap(s.src);
        const std::uint64_t epoch = s.src.raw().epoch();
        std::uint64_t epoch_inside = 0;
        std::size_t reach_inside = 0;
        const std::string big(12000, 'z');
        const XStatus st = s.src.transact([&](XRef<Root> root) -> bool {
            const bool done = root.title().assign(big);
            epoch_inside = s.src.raw().epoch();
            reach_inside = s.src.raw().reservation_limit();
            return done && commit == 1;
        });
        REQUIRE(epoch_inside != epoch && reach_inside == reach);  // relayouted, same slot
        REQUIRE(s.src.raw().arena()->used_end <= s.src.raw().get_size());
        if (commit) {
            REQUIRE(st && s.src.root().title().copy() == big && names.size() == 4u);
            REQUIRE(s.src.raw().reservation_limit() < reach);
        } else {
            REQUIRE(!st && st.code() == XErrc::aborted && rolled_back(s.src, before));
            REQUIRE(s.src.raw().reservation_limit() == reach && names.size() == 4u && names[n - 1].copy() == name);
        }
        s.sync();
    }
}

// Calls on the storage inside f, after a relayout at the maximum lowered
// the used size: shrink_to_fit, reclaim_tail_pages, set_maximum_capacity
// and set_growth_policy change nothing, record invalid_state, and the
// transaction rolls back into storage that is all still there. save()
// inside f emits the used bytes and keeps the length (the commit works).
void case_storage_calls_inside() {
    g_op = "storage_calls_inside";
    for (int which = 0; which < 5; ++which) {
        Buffer b = Buffer::create(4096, XUntypedBuffer::maximum_capacity(std::size_t(1) << 20)
                                            .with_growth(XGrowPolicy::Automatic));
        auto names = b.root().names();
        const std::string name(1000, 'a');
        std::int32_t n = 0;
        while (names[n].assign(name)) ++n;
        b.clear_error();
        (void)names.erase(n);  // an entry whose text found no room
        for (std::int32_t k = 0; k + 4 < n; ++k) REQUIRE(names.erase(k));
        const Snapshot before = snap(b);
        const std::size_t maximum = b.maximum_capacity(), accessible = b.raw().accessible_bytes();
        const XGrowPolicy policy = b.growth_policy();
        std::uint32_t used_inside = 0;
        std::size_t size_inside = 0;
        XStatus call;
        xbuffer::detail::VmReclaimResult reclaimed;
        std::string saved;
        const XStatus st = b.transact([&](XRef<Root> root) {
            (void)root.title().assign(std::string(200000, 'z'));  // past the maximum: relayout once
            used_inside = b.raw().arena()->used_end;
            size_inside = b.raw().get_size();
            switch (which) {
                case 0: b.shrink_to_fit(); break;
                case 1: reclaimed = b.reclaim_tail_pages(); break;
                case 2: call = b.set_maximum_capacity(maximum * 2); break;
                case 3: b.set_growth_policy(XGrowPolicy::Relocating); break;
                default: saved = b.raw().save(); break;
            }
        });
        REQUIRE(used_inside < before.payload.size() && b.raw().get_size() >= size_inside);
        REQUIRE(b.raw().accessible_bytes() >= accessible && b.raw().arena()->used_end <= b.raw().get_size());
        REQUIRE(b.maximum_capacity() == maximum && b.growth_policy() == policy);
        if (which < 4) {
            REQUIRE(!st && st.code() == XErrc::invalid_state && b.ok() && rolled_back(b, before));
            REQUIRE(names.size() == 4u && names[n - 1].copy() == name && b.root().title().size() == 0u);
        } else {
            REQUIRE(st && saved.size() == used_inside);
            REQUIRE(std::memcmp(saved.data(), b.raw().get_address(), used_inside) == 0);
        }
        if (which == 1) REQUIRE(reclaimed.status == xbuffer::detail::VmReclaimStatus::Failed && reclaimed.discarded_bytes == 0);
        if (which == 2) REQUIRE(!call && call.code() == XErrc::invalid_state);
    }
}

// The payload moves inside f (a relocating buffer outgrows its storage):
// abort puts the content back in the new storage; commit keeps it.
void case_storage_move() {
    g_op = "storage_move";
    for (int commit = 0; commit < 2; ++commit) {
        Stream s(Buffer::create(4096, relocating()), 31 + commit);
        auto r = s.src.root();
        REQUIRE(r.title().assign("moves") && r.ints().push_back(1));
        s.sync();
        const Snapshot before = snap(s.src);
        const void* address = s.src.raw().get_address();
        const XStatus st = s.src.transact([&](XRef<Root> root) -> bool {
            for (int i = 0; i < 20000; ++i) (void)root.ints().push_back(i);
            return commit == 1;
        });
        REQUIRE(s.src.raw().get_address() != address);
        if (commit) REQUIRE(st && r.ints().size() == 20001u);
        else REQUIRE(!st && rolled_back(s.src, before) && r.ints().size() == 1u && r.title().copy() == "moves");
        s.sync();
    }
}

// The commit touches the blocks written: the next touched_only delta
// compares little, the touches delta is no key delta. A rollback leaves
// nothing to send.
void case_touches() {
    g_op = "touches";
    Stream s(automatic(std::size_t(1) << 22), 41);
    auto players = s.src.root().players();
    for (int i = 0; i < 300; ++i) {
        auto p = players.emplace_back();
        REQUIRE(p.name().assign("player number " + std::to_string(i) + " with a longer name"));
        REQUIRE(p.items().append(16, i));
    }
    s.sync();
    s.sync();
    XStatus st = s.src.transact([](XRef<Root> root) {
        auto ps = root.players();
        ps[3].level() += 1;
        (void)ps[150].name().assign("renamed inside a transaction, long enough");
        (void)ps[299].items().push_back(5);
    });
    REQUIRE(st);
    XDeltaOptions touched;
    touched.touched_only = true;
    std::string dt, dw, dx;
    const auto sx = s.src.save_delta_into(dx, s.xb);
    REQUIRE(!sx.empty && !sx.key);
    REQUIRE(bool(s.rx.raw().template try_apply_delta_verified<Root>(dx, s.xcur)) && same_image(s.src, s.rx));
    const auto st1 = s.src.save_delta_into(dt, s.tb, touched);
    const auto sw = s.src.save_delta_into(dw, s.wb);
    REQUIRE(dt == dw && !st1.empty);
    if (!(st1.compared_bytes * 16 < sw.compared_bytes))
        std::fprintf(stderr, "  touches: touched_only compared %llu, whole %llu\n",
                     (unsigned long long)st1.compared_bytes, (unsigned long long)sw.compared_bytes);
    REQUIRE(st1.compared_bytes * 16 < sw.compared_bytes);
    REQUIRE(bool(s.rt.raw().template try_apply_delta_verified<Root>(dt, s.tcur)) && same_image(s.src, s.rt));

    st = s.src.transact([](XRef<Root> root) -> bool {
        auto ps = root.players();
        for (std::uint32_t i = 0; i < ps.size(); i += 7) ps[i].level() += 1;
        (void)ps.emplace_back().name().assign("not kept");
        return false;
    });
    REQUIRE(!st);
    std::string ex, et;
    REQUIRE(s.src.save_delta_into(ex, s.xb).empty && ex.empty());
    REQUIRE(s.src.save_delta_into(et, s.tb, touched).empty);
    std::string ew;
    REQUIRE(s.src.save_delta_into(ew, s.wb).empty);
}

// A free-table replacement inside f (the path that recomputes a lost free
// table before a send or a save): it writes the image without hooks, so the
// transaction saves the whole image first. A rollback restores the image and
// the holes; a commit leaves the touch log lost (the next touches delta is a
// full compare) and every stream in step.
void case_free_table_inside() {
    g_op = "free_table";
    Stream s(automatic(std::size_t(1) << 22), 43);
    auto players = s.src.root().players();
    for (int i = 0; i < 64; ++i) {
        auto p = players.emplace_back();
        REQUIRE(p.name().assign("player number " + std::to_string(i) + " with a longer name"));
        REQUIRE(p.items().append(8, i));
    }
    for (std::uint32_t i = 60; i >= 4; i -= 4) REQUIRE(players.erase(i));  // their blocks become free blocks
    REQUIRE(s.src.raw().free_block_count() != 0);
    s.sync();
    // The free regions with the directory first (adopted as they are) or
    // last (rebuilt).
    int round = 0;
    for (const bool keep : {false, true, false, true}) {
        const bool rebuild = round++ >= 2;
        const Snapshot before = snap(s.src);
        Buffer& b = s.src;
        XStatus st = b.transact([&](XRef<Root> root) -> bool {
            root.counter() += 1;
            (void)root.players()[1].name().assign("renamed before the free table is replaced");
            replace_table(b, rebuild);
            (void)root.players()[2].items().push_back(77);
            return keep;
        });
        if (keep) {
            REQUIRE(st && b.ok());
        } else {
            REQUIRE(!st && st.code() == XErrc::aborted && b.ok());
            REQUIRE(rolled_back(b, before));
        }
        s.sync();
    }
}

// Removing or replacing a record destroys what its containers hold, down to
// the innermost string, in blocks the removed element itself does not lie in.
// Each operation twice: rolled back, the payload is byte for byte the one
// before; committed, a delta of the touches gives a replica the same payload.
void fill(nested::Kid& k, int i) {
    k.id = i;
    k.name = "a kid's name of more than ten bytes " + std::to_string(i);
    for (int t = 0; t < 2; ++t) k.tags.emplace_back() = "a tag of more than ten bytes " + std::to_string(t);
}
void fill(nested::Node& n, int i) {
    n.id = i;
    n.name = "a node's name of more than ten bytes " + std::to_string(i);
    for (int k = 0; k < 3; ++k) fill(n.kids.emplace_back(), k);
    for (int k = 0; k < 2; ++k) n.by_id.try_emplace(k).first->second = "a value of more than ten bytes " + std::to_string(k);
    n.best.emplace() = "the best name of more than ten bytes";
}
std::string key_of(int i) { return "a key of more than ten bytes " + std::to_string(i); }

void case_nested() {
    using nested::Node;
    using Trees = XBuffer<nested::Tree>;
    using Ref = XRef<nested::Tree>;
    const auto bytes_of = [](const Trees& b) {
        return std::string(static_cast<const char*>(b.raw().get_address()),
                           static_cast<std::size_t>(b.raw().arena()->used_end));
    };
    auto one = XBuffer<Node>::create(8192);
    CHECK(one.edit([](Node& n) { fill(n, 2); }));
    const Node& node = one.plain_root();
    struct Op {
        const char* name;
        void (*run)(Ref, const Node&);
    };
    const Op ops[] = {
        {"items.erase", [](Ref r, const Node&) { (void)r.items().erase(1); }},
        {"items.erase last", [](Ref r, const Node&) { (void)r.items().erase(3); }},
        {"items.pop_back", [](Ref r, const Node&) { r.items().pop_back(); }},
        {"items.clear", [](Ref r, const Node&) { r.items().clear(); }},
        {"items.resize", [](Ref r, const Node&) { (void)r.items().resize(2); }},
        {"items.insert", [](Ref r, const Node& n) { (void)r.items().insert(1, n); }},
        {"items.reserve", [](Ref r, const Node&) { (void)r.items().reserve(40); }},
        {"bag.erase", [](Ref r, const Node&) { (void)r.bag().erase(1); }},
        {"bag.clear", [](Ref r, const Node&) { r.bag().clear(); }},
        {"bag.insert_or_assign", [](Ref r, const Node& n) { (void)r.bag().insert_or_assign(2, n.kids[0]); }},
        {"named.erase", [](Ref r, const Node&) { (void)r.named().erase(key_of(1)); }},
        {"named.clear", [](Ref r, const Node&) { r.named().clear(); }},
        {"named.insert_or_assign", [](Ref r, const Node& n) { (void)r.named().insert_or_assign(key_of(2), n); }},
        {"roster.erase", [](Ref r, const Node& n) { (void)r.roster().erase(n); }},
        {"roster.clear", [](Ref r, const Node&) { r.roster().clear(); }},
        {"best.reset", [](Ref r, const Node&) { r.best().reset(); }},
        {"best.emplace", [](Ref r, const Node&) { (void)r.best().emplace(); }},
        {"best.batch", [](Ref r, const Node&) { (void)r.best().batch([](XOptional<Node>& o) { o.reset(); }); }},
        {"grid.erase", [](Ref r, const Node&) { (void)r.grid().erase(0); }},
        {"grid[].clear", [](Ref r, const Node&) { r.grid()[1].clear(); }},
        // One level down: two levels below the element instead of three.
        {"kids.erase", [](Ref r, const Node&) { (void)r.items()[1].kids().erase(0); }},
        {"kids.pop_back", [](Ref r, const Node&) { r.named().find(key_of(1)).kids().pop_back(); }},
        {"kids.clear", [](Ref r, const Node&) { r.items()[2].kids().clear(); }},
        {"by_id.erase", [](Ref r, const Node&) { (void)r.items()[0].by_id().erase(1); }},
        {"by_id.clear", [](Ref r, const Node&) { r.items()[0].by_id().clear(); }},
        {"items[].best.reset", [](Ref r, const Node&) { r.items()[3].best().reset(); }},
        // Whole objects and ranges.
        {"items.erase range", [](Ref r, const Node&) { (void)r.items().erase(1, 3); }},
        {"items.erase_if", [](Ref r, const Node&) { (void)erase_if(r.items(), [](const Node& n) { return n.id % 2 == 0; }); }},
        {"items.sort", [](Ref r, const Node&) { (void)r.items().sort([](const Node& x, const Node& y) { return x.id > y.id; }); }},
        {"items = range", [](Ref r, const Node& n) { r.items() = std::span<const Node>(&n, 1); }},
        {"items.append_range", [](Ref r, const Node& n) { (void)r.items().append_range(std::span<const Node>(&n, 1)); }},
        {"items[] = items[]", [](Ref r, const Node&) { r.items()[0] = r.items()[1]; }},
        {"best.set", [](Ref r, const Node&) { (void)r.items()[0].best().set(r.items()[3].best()); }},
        {"grid[] = grid[]", [](Ref r, const Node&) { r.grid()[0] = r.grid()[2]; }},
        {"named[] = named[]", [](Ref r, const Node&) { r.named().find(key_of(0)) = r.named().find(key_of(3)); }},
    };
    for (int pad = 0; pad < 16; pad += 2) {   // every place in a 64-byte block
        g_step = pad;
        auto b = Trees::create(4096);
        CHECK(b.edit([&](nested::Tree& t) {
            t.pad.resize(static_cast<std::uint32_t>(pad));
            for (int i = 0; i < 4; ++i) {
                fill(t.items.emplace_back(), i);
                fill(t.bag.try_emplace(i).first->second, i);
                fill(t.named.try_emplace(key_of(i)).first->second, i);
                auto& row = t.grid.emplace_back();
                for (int k = 0; k < 2; ++k) fill(row.emplace_back(), k);
            }
            (void)t.roster.insert(node);
            fill(t.best.emplace(), 9);
        }));
        REQUIRE(b.ok());
        const std::string before = bytes_of(b);
        for (const Op& op : ops) {
            g_op = op.name;
            const XStatus aborted = b.transact([&](Ref r) {
                op.run(r, node);
                return false;
            });
            REQUIRE(aborted.code() == XErrc::aborted && b.ok() && bytes_of(b) == before);

            auto src = b.clone();
            auto dst = Trees::create(4096);
            XDeltaBaseline base(XDeltaRecord::touches, 1);
            XDeltaCursor cursor;
            std::string delta;
            (void)src.save_delta_into(delta, base);
            REQUIRE(bool(dst.raw().template try_apply_delta_verified<nested::Tree>(delta, cursor)));
            REQUIRE(bool(src.transact([&](Ref r) { op.run(r, node); })) && bytes_of(src) != before);
            (void)src.save_delta_into(delta, base);
            REQUIRE(bool(dst.raw().template try_apply_delta_verified<nested::Tree>(delta, cursor)));
            REQUIRE(bytes_of(dst) == bytes_of(src));
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    const int steps = argc > 1 ? std::atoi(argv[1]) : 600;
    const std::uint64_t first = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1;
    g_kind = "fixed";
    case_commit_abort();
    case_failure_inside();
#if !XBUFFER_NO_EXCEPTIONS
    case_no_memory_for_the_text();
    case_throw();
#endif
    case_refused_before();
    case_refused_inside();
    case_replaced_inside();
    case_other_buffer();
    case_relayout_at_maximum();
    case_text_at_maximum();
    case_relayout_refit();
    case_storage_calls_inside();
    case_storage_move();
    case_touches();
    case_free_table_inside();
    case_nested();
    std::uint64_t seed = first;
    for (const Kind& k : kKinds) {
        if (g_failures) break;
        g_kind = k.name;
        g_seed = seed;
        fuzz(k, seed, steps);
        ++seed;
    }
    if (g_failures == 0 && !(tx.commits && tx.aborts && tx.failed && tx.tables && tx.compared > tx.commits)) {
        std::fprintf(stderr, "FAIL too few outcomes of a kind (commits %zu compared %zu aborts %zu failed %zu)\n",
                     tx.commits, tx.compared, tx.aborts, tx.failed);
        ++g_failures;
    }
    std::printf("test_transact: %zu steps: %zu commits (%zu operations compared with a clone), %zu aborts, %zu failed inside, "
                "%zu thrown; %zu relayouts, %zu moves (%zu refits of a twin, %zu twins of another length), %zu free tables replaced; deltas: %zu touched_only comparing %llu of %llu bytes; "
                "%zu relayouts for a lost free table%s\n",
                tx.steps, tx.commits, tx.compared, tx.aborts, tx.failed, tx.thrown, tx.relayouts, tx.moves, tx.refits, tx.other_room, tx.tables,
                totals.touched_deltas, (unsigned long long)totals.compared_touched,
                (unsigned long long)totals.compared_whole, totals.table_relayouts, g_failures ? " FAILED" : "");
    return g_failures ? 1 : 0;
}
