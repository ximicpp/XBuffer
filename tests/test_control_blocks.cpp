// Proxies need a control block per buffer (detail::XCtlPool). Each thread keeps
// up to 64 free ones, by the rules of the slot storage's thread caches. Checked
// here: threads that build and destroy buffers of their own, or each other's,
// take no more blocks than live at once; a thread's free blocks come back when
// it ends; buffers destroyed after the thread's cache (thread_local
// and static ones) give theirs back too; a buffer that gets no block records
// host_allocation_failed for whatever needed it (a proxy, a scope) and sends
// nothing until clear_error(); and an allocation handler may use buffers itself.
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"
#include "contrib/delta/xbuffer_delta.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace xo = xbuffer;
using Pool = xo::detail::XCtlPool;

namespace cb {
struct Unit {
    std::uint32_t id;
    xo::XString name;
};
struct World {
    std::uint64_t tick;
    xo::XVector<Unit> units;
};
} // namespace cb
XBUFFER_RECORD(cb::Unit, id, name)
XBUFFER_RECORD(cb::World, tick, units)
XBUFFER_REGISTER_SCHEMA_NAME(cb::Unit, "test.ControlBlocksUnit")
XBUFFER_REGISTER_SCHEMA_NAME(cb::World, "test.ControlBlocksWorld")
using Buffer = xo::XBuffer<cb::Unit>;
using World = xo::XBuffer<cb::World>;

constexpr std::size_t kSlab = 4096;                              // the pool grows by this much
constexpr std::size_t kBlocks = kSlab / sizeof(xo::detail::XCtl); // blocks in it

static std::atomic<int> g_slabs{0};       // allocations the pool made
static std::atomic<bool> g_refuse{false}; // answer them with null
static void (*g_handler)() = nullptr;     // runs once, inside the next one

static void need(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "test_control_blocks FAILED: %s\n", what);
    std::exit(1);
}

void* operator new(std::size_t bytes, std::align_val_t align, const std::nothrow_t&) noexcept {
    if (bytes == kSlab && align == std::align_val_t{alignof(xo::detail::XCtl)}) {
        if (g_refuse) return nullptr;
        ++g_slabs;
        if (auto* const handler = std::exchange(g_handler, nullptr)) handler();
    }
#if XBUFFER_NO_EXCEPTIONS
    return ::operator new(bytes, align);
#else
    try {
        return ::operator new(bytes, align);
    } catch (...) {
        return nullptr;
    }
#endif
}

static Buffer unit(std::uint32_t id) {
    auto b = Buffer::create(256);
    b.root().id() = id;
    b.root().name().assign("a name that does not fit inline");
    return b;
}
static bool is_unit(Buffer& b, std::uint32_t id) {
    return b.root().id().get() == id && b.plain_root().name == "a name that does not fit inline";
}

// Every free block this thread can reach; the pool may not grow meanwhile.
static std::vector<xo::detail::XCtl*> take_all() {
    std::vector<xo::detail::XCtl*> all;
    g_refuse = true;
    while (auto* const ctl = Pool::acquire()) all.push_back(ctl);
    g_refuse = false;
    return all;
}
static std::size_t free_blocks() {
    const auto all = take_all();
    for (auto* const ctl : all) Pool::release(ctl);
    return all.size();
}

// Destroyed after the main thread's caches.
static std::optional<Buffer> g_late;

static void own_buffers() {
    const int before = g_slabs;
    std::vector<std::thread> threads;
    std::atomic<int> bad{0};
    for (std::uint32_t t = 0; t < 4; ++t)
        threads.emplace_back([&bad, t] {
            std::vector<Buffer> live;
            for (std::uint32_t i = 0; i < 6000; ++i) {
                live.push_back(unit(t << 16 | i));
                // Lists that fill, overflow and run dry: 1 to 200 live buffers.
                if (live.size() <= i % 200u) continue;
                const std::uint32_t first = i + 1u - std::uint32_t(live.size());
                for (std::uint32_t k = 0; k < live.size(); ++k) bad += !is_unit(live[k], t << 16 | (first + k));
                live.clear();
            }
        });
    for (auto& t : threads) t.join();
    need(bad == 0, "content of buffers built on four threads");
    // 200 live blocks and 64 free ones at most for each thread.
    need(std::size_t(g_slabs - before) * kBlocks <= 4 * (200 + 2 * kBlocks), "four threads: blocks are used again");
}

// One thread builds, another destroys, both alive the whole time.
static void handed_over() {
    const int before = g_slabs;
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<Buffer> box;
    int bad = 0;
    std::thread consumer([&] {
        for (int round = 0; round < 100; ++round) {
            std::unique_lock<std::mutex> lock(mutex);
            changed.wait(lock, [&] { return !box.empty(); });
            for (std::uint32_t i = 0; i < box.size(); ++i) bad += !is_unit(box[i], i);
            box.clear();
            changed.notify_all();
        }
    });
    for (int round = 0; round < 100; ++round) {
        std::vector<Buffer> made;
        for (std::uint32_t i = 0; i < 300; ++i) made.push_back(unit(i));
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [&] { return box.empty(); });
        box = std::move(made);
        changed.notify_all();
    }
    consumer.join();
    need(bad == 0, "content of buffers handed over");
    // Two rounds live at once, 64 free blocks at most for each thread.
    need(std::size_t(g_slabs - before) * kBlocks <= 2 * 300 + 3 * kBlocks, "handed over: blocks come back");
}

static void ended_threads() {
    const auto before = free_blocks();
    const int slabs = g_slabs;
    for (std::uint32_t t = 0; t < 100; ++t)
        std::thread([t] {
            // Made before the thread's cache, so destroyed after it.
            static thread_local std::optional<Buffer> last;
            last.emplace(unit(t));
            for (std::uint32_t i = 0; i < 10; ++i) need(unit(i).ok(), "a buffer of a short thread");
        }).join();
    need(free_blocks() == before + std::size_t(g_slabs - slabs) * kBlocks, "an ended thread gives its blocks back");
    need(g_slabs - slabs <= 1, "threads one after another use the same blocks");
}

// While one lives, no buffer gets a control block.
struct NoBlocks {
    std::vector<xo::detail::XCtl*> held = take_all();
    NoBlocks() { g_refuse = true; }
    ~NoBlocks() {
        g_refuse = false;
        for (auto* const ctl : held) Pool::release(ctl);
    }
};

// A world of 3 units, built without a control block.
static World world() {
    auto b = World::create(4096);
    need(b.edit([](cb::World& w) {
             w.tick = 1;
             for (std::uint32_t i = 0; i < 3; ++i) {
                 w.units.push_back(cb::Unit{});
                 w.units.back().id = i;
                 w.units.back().name = "a name that does not fit inline";
             }
         }), "a world");
    return b;
}
static std::string image_of(const World& b) {
    const auto bytes = b.raw().get_buffer();
    return std::string(bytes.data(), b.raw().arena()->used_end);
}
static bool no_memory(const xo::XStatus& s) { return !s && s.code() == xo::XErrc::host_allocation_failed; }
template <class R>
static bool no_memory(const xo::XResult<R>& r) { return !r.has_value() && r.error().code == xo::XErrc::host_allocation_failed; }
#if !XBUFFER_NO_EXCEPTIONS
template <class F>
static bool throws_no_memory(F&& f) {
    try {
        f();
    } catch (const xo::XException& e) {
        return e.code() == xo::XErrc::host_allocation_failed;
    }
    return false;
}
#endif

// The buffer has the failure on record and no entry sends or edits it.
static void need_failed(World& b, xo::XDeltaBaseline& copied, xo::XDeltaBaseline& touched, const std::string& where) {
    const auto check = [&](bool ok, const char* what) { need(ok, (where + ": " + what).c_str()); };
    check(!b.ok() && b.error() == xo::XErrc::host_allocation_failed, "the failure is recorded");
    check(*b.error_message() != 0, "it has a sentence");
    const std::string before = image_of(b);
    std::string out = "old";
    check(no_memory(b.try_save_verified_into(out)) && out.empty(), "try_save_verified_into");
    for (auto emission : {xo::XWireEmission::automatic, xo::XWireEmission::free_runs, xo::XWireEmission::dense}) {
        out.assign(8192, 'x');  // room for the image
        check(no_memory(b.try_save_verified_into(out, {.emission = emission})), "try_save_verified_into, every emission");
        check(no_memory(b.try_save_verified({.emission = emission})), "try_save_verified");
        check(!b.borrow_wire({.emission = emission}).has_value(), "borrow_wire");
        check(no_memory(b.try_borrow_wire(out, {.emission = emission})), "try_borrow_wire");
    }
    out.assign(8192, 'x');
    check(no_memory(b.try_save_compact_into(out)), "try_save_compact_into");
    check(no_memory(b.try_save_compact()), "try_save_compact");
    char room[4096];
    check(no_memory(b.try_save_compact_into(std::span<char>(room))), "try_save_compact_into a span");
    out.clear();
    check(no_memory(xo::try_save_delta_into(b, out, copied)), "a delta of a copy baseline");
    check(no_memory(xo::try_save_delta_into(b, out, touched)), "a delta of a touches baseline");
#if !XBUFFER_NO_EXCEPTIONS
    check(throws_no_memory([&] { b.save_verified_into(out); }) && throws_no_memory([&] { (void)b.save_verified(); }) &&
              throws_no_memory([&] { (void)b.borrow_wire(out); }) && throws_no_memory([&] { b.save_compact_into(out); }) &&
              throws_no_memory([&] { xo::save_delta_into(b, out, touched); }),
          "the throwing entries");
#endif
    bool ran = false;
    check(!b.edit([&](cb::World&) { ran = true; }) && !ran, "edit()");
    check(no_memory(b.transact([&](auto&) { ran = true; })) && !ran, "transact()");
    check(no_memory(b.relayout()), "relayout()");
    check(b.read([](const cb::World& w) { return w.units.size(); }) == 3, "read() still reads");
    check(image_of(b) == before, "nothing changed");
}

// What needs a block and gets none is recorded, whatever it is.
template <class Lose>
static void refused(const char* where, Lose&& lose) {
    for (const bool clear_first : {true, false}) {
        auto b = world();
        const std::string before = image_of(b);
        xo::XDeltaBaseline copied, touched(xo::XDeltaRecord::touches);
        std::string out;
        xo::save_delta_into(b, out, copied);
        xo::save_delta_into(b, out, touched);
        std::optional<NoBlocks> none(std::in_place);
        lose(b);
        need(image_of(b) == before, "a write without a control block changes nothing");
        need_failed(b, copied, touched, where);
        lose(b);  // again: the same failure
        need_failed(b, copied, touched, where);
        if (clear_first) {
            b.clear_error();
            need(b.ok() && *b.error_message() == 0 && b.save_verified({.emission = xo::XWireEmission::dense}) == before, "clear_error() without memory");
            none.reset();
        } else {
            // The block made later takes the failure over.
            none.reset();
            b.root().tick() = 2;
            need_failed(b, copied, touched, std::string(where) + ", a block made later");
            b.clear_error();
        }
        b.root().tick() = 3;
        b.root().units()[1].name().assign("another name that does not fit inline");
        need(b.ok() && b.plain_root().tick == 3 && b.edit([](cb::World& w) { w.units[2].id = 9; }) &&
                 b.transact([](auto& w) { w.units()[0].id() = 8; }), "the buffer works again");
        const auto again = World::try_load(b.save_verified());
        need(again.has_value() && again->plain_root().units[1].name == "another name that does not fit inline" &&
                 again->plain_root().units[2].id == 9 && again->plain_root().units[0].id == 8, "and sends");
        need(bool(xo::try_save_delta_into(b, out, copied)) && !out.empty() && bool(xo::try_save_delta_into(b, out, touched)) && !out.empty(),
             "and its deltas");
    }
}
static void refused_blocks() {
    refused("the root's proxy", [](World& b) { b.root().tick() = 7; });
    refused("a nested proxy", [](World& b) { b.root().units()[1].name().assign("a text the buffer would have to allocate"); });
    refused("a proxy added to", [](World& b) { need(!b.root().units().emplace_back(), "emplace_back() reports it"); });
    refused("a proxy read", [](World& b) { need(b.root().tick().get() == 0, "a proxy of nothing reads zero"); });
    refused("a proxy in edit()", [](World& b) {
        need(!b.edit([&](cb::World&) { b.root().tick() = 7; }), "edit() reports a write lost inside it");
    });
    refused("a scope in edit()", [](World& b) {
        need(!b.edit([&](cb::World&) { (void)b.edit([](cb::World& w) { w.tick = 7; }); }), "edit() in edit()");
    });
    refused("an operation that fails in edit()", [](World& b) {
        need(!b.edit([](cb::World& w) { w.units.reserve(1u << 28); }), "edit() reports it");
    });
    refused("a proxy batch", [](World& b) { need(!b.root().batch([](cb::World& w) { w.tick = 7; }), "batch() reports it"); });
}

// transact() returns the failure: nothing was written, nothing is recorded.
static void refused_transaction() {
    auto b = world();
    const std::string before = image_of(b);
    bool ran = false;
    {
        const NoBlocks none;
        const xo::XStatus s = b.transact([&](auto& w) {
            ran = true;
            w.tick() = 7;
        });
        need(no_memory(s) && !ran, "transact() without a control block is refused");
        need(b.ok() && b.save_verified({.emission = xo::XWireEmission::dense}) == before, "and leaves the buffer as it was");
    }
    need(b.transact([&](auto& w) { w.tick() = 7; }) && b.plain_root().tick == 7, "transact() with memory again");
}

// The failure is the content's: it goes with a move or swap, and ends with it.
static void refused_and_moved() {
    const auto lose = [](World& b) {
        const NoBlocks none;
        b.root().tick() = 7;
    };
    const auto failed = [](const World& b) { return b.error() == xo::XErrc::host_allocation_failed; };
    const auto usable = [](World& b) { return b.ok() && b.edit([](cb::World& w) { ++w.tick; }) && !b.save_verified().empty(); };
    for (const bool other_has_block : {false, true}) {
        const auto other = [&] {
            auto o = world();
            if (other_has_block) o.root().tick() = 5;
            return o;
        };
        auto a = world();
        lose(a);
        World b(std::move(a));
        need(failed(b) && a.ok(), "a move takes the failure along");
        auto c = other();
        swap(b, c);
        need(failed(c) && usable(b), "a swap too");
        c = std::move(b);
        need(usable(c), "a move over it ends it");
        auto e = other();
        auto f = world();
        lose(f);
        e = std::move(f);
        need(failed(e) && f.ok(), "a move over content takes the failure along");
        e.reset();
        need(usable(e), "reset() ends it");
        auto g = world();
        lose(g);
        other().clone_into(g);
        need(usable(g), "clone_into() ends it");
        lose(g);
        xo::XReceiver<xo::XLink::server_peer> rx(xo::maximum_capacity(1u << 20));
        need(bool(rx.reload(g, other().save_verified())) && usable(g), "a reload ends it");
        lose(g);
        need(g.raw().build<cb::World>([](cb::World& w) { w.tick = 4; }) && usable(g), "build() starts over");
    }
    World none;
    lose(none);
    need(failed(none), "a buffer without content");
    none = world();
    need(usable(none), "which then gets some");
}

// The content leaves its open scope with no block for it, and then the object
// goes: the scope reports a failure and reads nothing of the object.
static void refused_and_gone() {
    std::optional<World> a(world());
    World kept;
    need(!a->edit([&](cb::World& w) {
        {
            const NoBlocks none;
            kept = std::move(*a);
        }
        a.reset();
        w.tick = 9;
    }), "a scope that lost its block failed");
    need(!xo::detail::OrphanScopes::any(), "its entry stayed behind");
    need(kept.plain_root().tick == 9 && kept.edit([](cb::World& w) { ++w.tick; }), "the content stays usable");
}

// The pool asks for memory without its lock: a handler that builds and
// destroys buffers while it does neither hangs nor loses a block.
static void used_by_the_handler() {
    const auto before = free_blocks();
    const auto held = take_all();
    const int slabs = g_slabs;
    static bool ran;
    ran = false;
    g_handler = [] {
        auto a = unit(1);
        ran = is_unit(a, 1);
    };
    { auto b = unit(2); need(is_unit(b, 2), "content next to a handler's buffer"); }
    need(ran, "a handler that uses buffers");
    for (auto* const ctl : held) Pool::release(ctl);
    need(free_blocks() == before + std::size_t(g_slabs - slabs) * kBlocks, "no block lost around a handler");
}

int main() {
    g_late.emplace(unit(1));
    own_buffers();
    handed_over();
    ended_threads();
    refused_blocks();
    refused_transaction();
    refused_and_moved();
    refused_and_gone();
    used_by_the_handler();
    need(is_unit(*g_late, 1), "a buffer that outlives the thread's cache");
    std::puts("test_control_blocks: all checks passed");
    return 0;
}
