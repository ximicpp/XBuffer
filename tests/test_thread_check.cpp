// One thread per buffer (USER_GUIDE 3.6): the control block's compare-and-swap
// publication and the XBUFFER_USE_CHECK debug check.
//
// Every build:
//   - first proxies: two threads take root() of a freshly loaded buffer at
//     the same moment, then the buffer is destroyed. Both proxies must name
//     the one control block the buffer retires, so both are stale afterwards
//     (before the compare-and-swap a proxy could keep an orphaned block and
//     stay valid() on freed memory). ThreadSanitizer must report nothing.
//   - hand-over: a buffer moves between threads, synchronized, with no
//     operation running: proxies, scopes, deltas, touches, proxy growth, a
//     move and the destruction on the other thread. Legal with the check on.
//   - nesting: one thread nests a read() scope, a proxy batch, touches and
//     proxies inside an edit() scope, and moves, destroys or replaces the
//     buffer inside its own batch; afterwards another thread may take the
//     buffer.
//   - const reads: several threads read one buffer through a const reference
//     at the same moment (read(), plain_root(), has_root()), alone and with
//     the buffer handed to a writer between rounds; const reads nest in each
//     other and in an edit(), and may save. ThreadSanitizer must report
//     nothing.
// With XBUFFER_USE_CHECK=1, on POSIX hosts outside ThreadSanitizer (the
// overlapping uses are data races it reports by itself): one thread waits
// inside an operation while a second thread starts another on the same
// buffer; the second must stop the program (fatal handler, abort) with the
// check's message. Each case runs in a child process; a start barrier makes
// the two uses overlap in time. A const read also stops every change of its
// buffer on its own thread.
//
// Built as test_thread_check (the configured setting: on in Debug test
// builds) and test_thread_check_on (XBUFFER_USE_CHECK=1).
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"

#if defined(__SANITIZE_THREAD__)
#  define XB_TEST_TSAN 1
#elif defined(__has_feature)
#  if __has_feature(thread_sanitizer)
#    define XB_TEST_TSAN 1
#  endif
#endif
#ifndef XB_TEST_TSAN
#  define XB_TEST_TSAN 0
#endif
#if XBUFFER_USE_CHECK && !XB_TEST_TSAN && (defined(__unix__) || defined(__APPLE__))
#  define XB_TEST_DEATH 1
#  include <csignal>
#  include <sys/wait.h>
#  include <unistd.h>
#else
#  define XB_TEST_DEATH 0
#endif

using namespace xbuffer;

struct Player {
    std::int32_t id{0};
    std::int32_t level{0};
    XString name;
    XVector<std::int32_t> items;
};
XBUFFER_RECORD(Player, id, level, name, items)
XBUFFER_REGISTER_SCHEMA_NAME(Player, "test.thread_check.Player")

#define CHECK(c)                                                                     \
    do {                                                                             \
        if (!(c)) {                                                                  \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
            return false;                                                            \
        }                                                                            \
    } while (0)

namespace {
using Buf = XBuffer<Player>;
constexpr std::size_t kLimit = 8u << 20;

std::string make_wire() {
    auto b = Buf::create(4096, maximum_capacity(kLimit));
    auto p = b.root();
    p.id() = 1;
    p.level() = 2;
    p.name() = "a name long enough to live on the heap";
    for (int i = 0; i < 64; ++i) p.items().push_back(i);
    return b.save_verified();
}

// Runs a(0) and b(1) on two threads that start together.
template <class A, class B>
void together(A&& a, B&& b) {
    std::atomic<int> ready{0};
    std::thread ta([&] { ready.fetch_add(1); while (ready.load() < 2) {} a(); });
    std::thread tb([&] { ready.fetch_add(1); while (ready.load() < 2) {} b(); });
    ta.join();
    tb.join();
}

// Runs `work` on a new thread and waits for it: a synchronized hand-over in
// both directions.
template <class F>
void on_other_thread(F&& work) {
    std::thread t(std::forward<F>(work));
    t.join();
}

bool first_proxies(const std::string& wire) {
    constexpr int kRounds = XB_TEST_TSAN ? 100 : 400;
    int stale_misses = 0, split = 0;
    for (int round = 0; round < kRounds; ++round) {
        XRef<Player> got[2];
        {
            auto in = Buf::load(wire, maximum_capacity(kLimit));
            together([&] { got[0].rebind(in.root()); }, [&] { got[1].rebind(in.root()); });
            CHECK(got[0].valid() && got[1].valid());
            CHECK(got[0].id() == 1 && got[1].id() == 1);
            // One block: a write through one proxy is seen through the other.
            got[0].level() = round;
            if (got[1].level() != round) ++split;
        }
        if (got[0].valid() || got[1].valid()) ++stale_misses;
    }
    CHECK(split == 0);
    CHECK(stale_misses == 0);
    std::printf("  first proxies: %d rounds, every proxy stale after the buffer is gone\n", kRounds);
    return true;
}

bool hand_over(const std::string& wire) {
    auto w = Buf::create(4096, maximum_capacity(kLimit).with_growth(XGrowPolicy::Automatic));
    {
        auto p = w.root();
        p.name() = "sender";
        for (int i = 0; i < 256; ++i) p.items().push_back(i);
    }
    auto replica = Buf::create(4096, maximum_capacity(kLimit));
    XDeltaBaseline baseline;
    XDeltaCursor cursor;
    std::string delta;
    bool ok = true;
    auto send_delta = [&] {
        (void)w.save_delta_into(delta, baseline);
        if (!delta.empty()) replica.raw().apply_delta_verified<Player>(delta, cursor);
    };
    send_delta();   // the key delta, on this thread
    auto root = w.root();
    for (int step = 0; step < 6; ++step) {
        // Each step runs on a thread of its own, after the previous one ended.
        on_other_thread([&] {
            if (!w.edit([&](Player& p) {
                    p.level = step;
                    p.items[static_cast<std::uint32_t>(step)] += 1;
                })) ok = false;
            const long sum = w.read([](const Player& p) {
                long s = 0;
                for (auto v : p.items) s += v;
                return s;
            });
            if (sum <= 0) ok = false;
            auto& plain = w.plain_root();
            w.touch(plain.level);
            w.touch(plain.items);
            root.id() = step;   // a proxy made on another thread
            auto items = w.root().items();
            for (int i = 0; i < 2048; ++i) (void)items.push_back(i);   // grows (allocating proxy writes)
            (void)w.root().items().batch([&](XVector<std::int32_t>& v) { v[0] = step; });
            send_delta();
            if (!w.ok() || !replica.ok()) ok = false;
        });
    }
    CHECK(ok);
    CHECK(replica.save_compact() == w.save_compact());
    // A move and the destruction on other threads.
    Buf moved;
    on_other_thread([&] { moved = std::move(w); });
    CHECK(moved.root().id() == 5);
    on_other_thread([&] {
        auto in = Buf::load(wire, maximum_capacity(kLimit));
        (void)in.root().id();
        Buf gone = std::move(in);
        (void)gone;
    });
    on_other_thread([&] { Buf drop = std::move(moved); });
    std::printf("  hand-over: 6 steps and a move across threads\n");
    return true;
}

bool nesting(const std::string& wire) {
    auto w = Buf::load(wire, maximum_capacity(kLimit).with_growth(XGrowPolicy::Automatic));
    bool inner = false;
    const bool ok = w.edit([&](Player& p) {
        p.level = 3;
        w.touch(p.level);
        auto root = w.root();   // the first proxy, made inside the scope
        root.id() = 4;
        inner = w.read([](const Player& q) { return q.level == 3; });
        (void)root.items().batch([](XVector<std::int32_t>& v) { v[1] = 11; });
        inner = inner && w.read([](const Player& q) { return q.items[1] == 11; });
    });
    CHECK(ok && inner);
    // Every hold ended: another thread may use the buffer.
    bool after = false;
    on_other_thread([&] {
        after = w.edit([](Player& p) { p.level = 9; }) &&
                w.read([](const Player& p) { return p.level == 9 && p.id == 4; });
    });
    CHECK(after);

    // A batch goes on when its callback moves the buffer: the hold must not be
    // ended on the destroyed object (AddressSanitizer), nor stay on either.
    auto first = std::make_unique<Buf>(std::move(w));
    std::unique_ptr<Buf> second;
    auto items = first->root().items();
    const bool moved = items.batch([&](XVector<std::int32_t>& v) {
        (void)items.batch([&](XVector<std::int32_t>&) {
            second = std::make_unique<Buf>(std::move(*first));
            first.reset();
        });
        v[0] = 21;
    });
    CHECK(moved);
    // The object stays and takes new content inside the batch.
    auto kept = second->root().items();
    (void)kept.batch([&](XVector<std::int32_t>& v) {
        const std::int32_t was = v[0];
        *second = Buf::load(wire, maximum_capacity(kLimit));
        after = was == 21;
    });
    CHECK(after);
    after = false;
    on_other_thread([&] { after = second->edit([](Player& p) { p.level = 10; }) && second->root().level() == 10; });
    CHECK(after);
    std::printf("  nesting: read, batch, touch and proxies inside edit, a buffer moved or replaced in its batch\n");
    return true;
}

bool const_reads(const std::string& wire) {
    auto w = Buf::load(wire, maximum_capacity(kLimit).with_growth(XGrowPolicy::Automatic));
    const Buf& shared = w;
    static_assert(std::is_same_v<decltype(shared.plain_root()), const Player&>);
    const auto sum = [](const Buf& b) {
        return b.read([](const Player& p) {
            long s = static_cast<long>(p.name.size());
            for (auto v : p.items) s += v;
            return s;
        });
    };
    long want = sum(shared);
    CHECK(want == w.read([](const Player& p) { return static_cast<long>(p.name.size()) + 63 * 64 / 2; }));
    std::atomic<int> wrong{0};
    for (int round = 0; round < 8; ++round) {
        std::atomic<int> ready{0};
        std::vector<std::thread> readers;
        for (int t = 0; t < 4; ++t)
            readers.emplace_back([&] {
                ready.fetch_add(1);
                while (ready.load() < 4) {}
                for (int k = 0; k < 200; ++k) {
                    if (sum(shared) != want || !shared.has_root()) wrong.fetch_add(1);
                    if (shared.plain_root().items.size() != 64u + static_cast<unsigned>(round)) wrong.fetch_add(1);
                }
            });
        for (auto& t : readers) t.join();
        CHECK(wrong.load() == 0);
        on_other_thread([&] { (void)w.root().items().push_back(1); });
        want += 1;
    }
    // Nested, with a save inside; void and a move-only result.
    std::string inside;
    shared.read([&](const Player&) { if (sum(shared) == want) inside = w.save_verified(); });
    CHECK(inside == w.save_verified());
    CHECK(*shared.read([](const Player& p) { return std::make_unique<std::int32_t>(p.id); }) == 1);
    long seen = 0;
    CHECK(w.edit([&](Player& p) {
        p.items.push_back(5);
        seen = sum(shared);
        p.items.push_back(5);
    }));
    CHECK(seen == want + 5 && sum(shared) == want + 10);
    // An exception leaves no hold, and an empty buffer has no root to read.
#if !XBUFFER_NO_EXCEPTIONS
    bool thrown = false, no_root = false;
    try { shared.read([](const Player&) { throw 1; }); } catch (int) { thrown = true; }
    const Buf empty;
    try { (void)sum(empty); } catch (const XException& e) { no_root = e.code() == XErrc::no_root; }
    CHECK(thrown && no_root && !empty.has_root());
#endif
    on_other_thread([&] { (void)w.edit([](Player& p) { p.id = 6; }); });
    CHECK(shared.plain_root().id == 6);
    std::printf("  const reads: 4 threads at once, 8 rounds, nested, inside edit\n");
    return true;
}

#if XB_TEST_DEATH
// One thread enters an operation on `w` (enter calls `inside` once it is in)
// and waits; then `second` runs on another thread. The child process must
// abort with the check's message.
// `second` gets a root proxy made before `first` started.
struct Overlap {
    const char* name;
    std::function<void(Buf&, const std::function<void()>&)> first;
    std::function<void(Buf&, XRef<Player>&)> second;
    const char* message = "another thread is using";
};

void spin_forever() {
    for (;;) std::this_thread::sleep_for(std::chrono::milliseconds(50));
}

[[noreturn]] void run_overlap(const Overlap& o, const std::string& wire) {
    auto w = Buf::load(wire, maximum_capacity(kLimit).with_growth(XGrowPolicy::Automatic));
    XRef<Player> root = w.root();
    std::atomic<bool> in{false};
    if (!o.second) {
        // One thread: `first` makes both uses.
        o.first(w, [] {});
        std::fprintf(stderr, "no report\n");
        std::_Exit(3);
    }
    std::thread holder([&] { o.first(w, [&] { in.store(true); spin_forever(); }); });
    while (!in.load()) std::this_thread::yield();
    o.second(w, root);
    // Not stopped: the check missed the overlap.
    std::fprintf(stderr, "no report\n");
    std::_Exit(3);
}

bool expect_report(const Overlap& o, const std::string& wire) {
    int pipe_fd[2];
    if (pipe(pipe_fd) != 0) return false;
    std::fflush(nullptr);
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(pipe_fd[1], 2);
        close(pipe_fd[0]);
        close(pipe_fd[1]);
        run_overlap(o, wire);
    }
    close(pipe_fd[1]);
    std::string err;
    char chunk[512];
    for (ssize_t n; (n = read(pipe_fd[0], chunk, sizeof chunk)) > 0;) err.append(chunk, static_cast<std::size_t>(n));
    close(pipe_fd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    const bool aborted = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
    const bool message = err.find("XBUFFER_USE_CHECK: ") != std::string::npos &&
                         err.find(o.message) != std::string::npos;
    if (!aborted || !message) {
        std::fprintf(stderr, "FAIL overlap '%s': aborted=%d stderr=[%s]\n", o.name, int(aborted), err.c_str());
        return false;
    }
    return true;
}

bool overlaps(const std::string& wire) {
    using Inside = std::function<void()>;
    const auto in_read = [](Buf& w, const Inside& inside) { (void)w.read([&](const Player&) { inside(); return 0; }); };
    const auto in_edit = [](Buf& w, const Inside& inside) { (void)w.edit([&](Player&) { inside(); }); };
    // run_overlap made a proxy (and so the block) first: these scopes are
    // counted on it. A bare scope opens on a buffer without a block.
    const auto in_bare_read = [](Buf& w, const Inside& inside) {
        Buf fresh = Buf::load(w.save_verified(), maximum_capacity(kLimit));
        w = std::move(fresh);
        (void)w.read([&](const Player&) { inside(); return 0; });
    };
    const auto in_batch = [](Buf& w, const Inside& inside) {
        (void)w.root().items().batch([&](XVector<std::int32_t>&) { inside(); });
    };
    const auto in_transact = [](Buf& w, const Inside& inside) {
        (void)w.transact([&](XRef<Player>&) { inside(); });
    };
    const auto in_const_read = [](Buf& w, const Inside& inside) { std::as_const(w).read([&](const Player&) { inside(); }); };
    const auto in_own = [](auto change) {
        return [change](Buf& w, const Inside&) { std::as_const(w).read([&](const Player&) { change(w); }); };
    };
    const auto read = [](Buf& w, XRef<Player>&) { (void)w.read([](const Player& p) { return p.id; }); };
    const auto edit = [](Buf& w, XRef<Player>&) { (void)w.edit([](Player& p) { p.level = 1; }); };
    const auto const_read = [](Buf& w, XRef<Player>&) { (void)std::as_const(w).read([](const Player& p) { return p.id; }); };
    constexpr const char* kConst = "while a read() through a const XBuffer runs on it";
    const std::vector<Overlap> cases = {
        // The probes' cases: two read() scopes (counted on a block, and bare).
        {"read during read", in_read, read},
        {"read during a bare read", in_bare_read, read},
        {"edit during read", in_read, edit},
        {"root() during edit", in_edit, [](Buf& w, XRef<Player>&) { (void)w.root(); }},
        {"read during a proxy batch", in_batch, read},
        {"read during transact", in_transact, read},
        {"save_delta_into during edit", in_edit,
         [](Buf& w, XRef<Player>&) {
             XDeltaBaseline b;
             std::string d;
             (void)w.save_delta_into(d, b);
         }},
        {"touch during read", in_read, [](Buf& w, XRef<Player>&) { w.touch(w.plain_root().level); }},
        {"save_verified during edit", in_edit, [](Buf& w, XRef<Player>&) { (void)w.save_verified(); }},
        {"save_compact during read", in_read, [](Buf& w, XRef<Player>&) { (void)w.save_compact(); }},
        {"allocating proxy write during read", in_read,
         [](Buf&, XRef<Player>& root) {
             auto items = root.items();
             for (int i = 0; i < 100000; ++i) (void)items.push_back(i);
         }},
        {"move during read", in_read, [](Buf& w, XRef<Player>&) { Buf other = std::move(w); }},
        // A const read runs beside other const reads only.
        {"const read during edit", in_edit, const_read},
        {"const read during read", in_read, const_read},
        {"const read during a proxy batch", in_batch, const_read},
        {"read during a const read", in_const_read, read},
        {"save_verified during a const read", in_const_read, [](Buf& w, XRef<Player>&) { (void)w.save_verified(); }},
        {"root() during a const read", in_const_read, [](Buf& w, XRef<Player>&) { (void)w.root(); }},
        {"edit during a const read", in_const_read, edit, kConst},
        {"transact during a const read", in_const_read,
         [](Buf& w, XRef<Player>&) { (void)w.transact([](XRef<Player>&) {}); }},
        {"proxy growth during a const read", in_const_read,
         [](Buf&, XRef<Player>& root) { for (int i = 0; i < 100000; ++i) (void)root.items().push_back(i); }},
        // On the reading thread too.
        {"edit in a const read", in_own([](Buf& w) { (void)w.edit([](Player&) {}); }), {}, kConst},
        {"transact in a const read", in_own([](Buf& w) { (void)w.transact([](XRef<Player>&) {}); }), {}, kConst},
        {"plain growth in a const read", in_own([](Buf& w) { w.plain_root().items.push_back(1); }), {}, kConst},
        {"proxy growth in a const read", in_own([](Buf& w) { (void)w.root().items().push_back(1); }), {}, kConst},
        {"reload in a const read",
         in_own([](Buf& w) {
             const std::string in = w.save_verified();
             (void)XReceiver<XLink::from_server>(maximum_capacity(kLimit)).reload(w, in);
         }), {}, kConst},
        {"reload_verified in a const read",
         in_own([](Buf& w) { const std::string in = w.save_verified(); w.raw().reload_verified<Player>(in); }), {}, kConst},
        {"reset in a const read", in_own([](Buf& w) { (void)w.reset(); }), {}, kConst},
        {"touch in a const read", in_own([](Buf& w) { w.touch(w.plain_root().level); }), {}, kConst},
        {"move in a const read", in_own([](Buf& w) { Buf other = std::move(w); }), {}, kConst},
        {"destruction in a const read",
         [](Buf& w, const Inside&) {
             auto gone = std::make_unique<Buf>(std::move(w));
             const Buf& c = *gone;
             c.read([&](const Player&) { gone.reset(); });
         }, {}, kConst},
    };
    for (const auto& o : cases)
        if (!expect_report(o, wire)) return false;
    std::printf("  overlaps: %zu cases reported\n", cases.size());
    return true;
}
#endif
} // namespace

int main() {
    const std::string wire = make_wire();
    bool ok = true;
    std::printf("test_thread_check (XBUFFER_USE_CHECK=%d%s)\n", XBUFFER_USE_CHECK,
                XB_TEST_TSAN ? ", ThreadSanitizer" : "");
#if XB_TEST_DEATH
    // First, while this process has no other thread (fork).
    ok = overlaps(wire) && ok;
#elif XBUFFER_USE_CHECK
    std::printf("  overlaps: not run (%s)\n", XB_TEST_TSAN ? "ThreadSanitizer" : "no fork on this host");
#endif
    ok = first_proxies(wire) && ok;
    ok = hand_over(wire) && ok;
    ok = nesting(wire) && ok;
    ok = const_reads(wire) && ok;
    std::printf("test_thread_check: %s\n", ok ? "passed" : "FAILED");
    return ok ? 0 : 1;
}
