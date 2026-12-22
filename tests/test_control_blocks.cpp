// Proxies need a control block per buffer (detail::XCtlPool). Each thread keeps
// up to 64 free ones, by the rules of the slot storage's thread caches. Checked
// here: threads that build and destroy buffers of their own, or each other's,
// take no more blocks than live at once; a thread's free blocks come back when
// it ends or trims; buffers destroyed after the thread's cache (thread_local
// and static ones) give theirs back too; a refused allocation changes nothing;
// and an allocation handler may use buffers itself.
#include "xbuffer.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <new>
#include <optional>
#include <thread>
#include <vector>

namespace xo = xbuffer;
using Pool = xo::detail::XCtlPool;

namespace cb {
struct Unit {
    std::uint32_t id;
    xo::XString name;
};
} // namespace cb
XBUFFER_RECORD(cb::Unit, id, name)
XBUFFER_REGISTER_SCHEMA_NAME(cb::Unit, "test.ControlBlocksUnit")
using Buffer = xo::XBuffer<cb::Unit>;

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
    Pool::trim();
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
    Pool::trim();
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

// trim_slot_storage() leaves this thread's free blocks to the others.
static void trimmed() {
    { const auto b = unit(1); need(b.ok(), "a buffer"); }
    xo::trim_slot_storage();
    std::size_t here = 0, there = 0;
    std::thread([&] { there = free_blocks(); }).join();
    here = free_blocks();
    need(there == here && there >= kBlocks, "trim_slot_storage() gives free blocks to the other threads");
}

// A buffer that gets no block has proxies that name nothing (the write below
// reaches no memory); it works again once there are blocks.
static void refused() {
    auto b = Buffer::create(256);
    const auto held = take_all();
    g_refuse = true;
    need(Pool::acquire() == nullptr, "no block without memory");
    b.root().id() = 7;
    g_refuse = false;
    for (auto* const ctl : held) Pool::release(ctl);
    b.root().id() = 8;
    need(b.ok() && b.root().id().get() == 8, "the buffer works once there are blocks");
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
    trimmed();
    refused();
    used_by_the_handler();
    need(is_unit(*g_late, 1), "a buffer that outlives the thread's cache");
    std::puts("test_control_blocks: all checks passed");
    return 0;
}
