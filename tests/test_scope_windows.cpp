// The addresses that growth inside pin scopes takes (detail::SplitWindows) are
// shared by the buffers of an address range. Checked here: many threads fill
// their buffers inside one scope each at the same time, and none is refused;
// how many buffers can be far past their slots at once; the windows other
// threads keep idle go back before a scope is refused; and a buffer whose scope
// is refused for want of addresses has the room the next time.
#include "xbuffer.hpp"
#include "slot_probe.hpp"  // (tests/support)

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__)
#  include <sys/resource.h>
#  include <sys/wait.h>
#  include <unistd.h>
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#  define TEST_SANITIZED 1
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#    define TEST_SANITIZED 1
#  endif
#endif

namespace xo = xbuffer;

namespace sw {
struct World {
    std::int64_t tick;
    xo::XVector<xo::XString> parts;
    xo::XVector<std::int64_t> log;
};
} // namespace sw
XBUFFER_RECORD(sw::World, tick, parts, log)
XBUFFER_REGISTER_SCHEMA_NAME(sw::World, "test.scope_windows.world")

namespace {
using sw::World;
using Buffer = xo::XBuffer<World>;
using xo::detail::SlotRanges;

void need(bool ok, const char* what, const char* detail = "") {
    if (ok) return;
    std::fprintf(stderr, "test_scope_windows FAILED: %s %s\n", what, detail);
    std::exit(1);
}

// Every thread's scope is open, its buffer full, when the first one closes.
void threads_fill_at_once() {
    constexpr int kThreads = 16;
    constexpr std::size_t kPart = 1000 * 1000, kParts = 30;
    std::mutex mutex;
    std::condition_variable all_full;
    int full = 0;
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t)
        threads.emplace_back([&, t] {
            const std::string part(kPart, static_cast<char>('a' + t));
            auto b = Buffer::create(4096);
            const char* const slot = b.raw().data();
            std::unique_lock<std::mutex> lock(mutex, std::defer_lock);
            const bool ok = b.edit([&](World& w) {
                std::int64_t& tick = w.tick;
                for (std::size_t i = 0; i < kParts; ++i) w.parts.emplace_back(part);
                tick = t;  // a reference from before the growth
                lock.lock();
                if (++full == kThreads) all_full.notify_all();
                all_full.wait(lock, [&] { return full == kThreads; });
            });  // closed under the lock: one copy at a time
            need(ok, "a scope was refused:", xo::to_string(b.error()));
            const World& w = b.plain_root();
            need(b.raw().data() != slot && w.tick == t && w.parts.size() == kParts, "the content of a filled buffer");
            for (const auto& s : w.parts) need(s.view() == part, "a part");
            b = Buffer::create(4096);
        });
    for (auto& thread : threads) thread.join();
}

// Buffers whose scopes are open at the same time, each grown to 60 MiB.
int nested(int depth) {
    auto b = Buffer::create(4096);
    int inner = 0;
    const bool ok = b.edit([&](World& w) {
        w.log.reserve((std::size_t(1) << 20) / 8);  // the first window, then a larger one
        w.log.reserve((std::size_t(60) << 20) / 8);  // addresses: nothing is written
        if (b.ok()) inner = nested(depth + 1);
    });
    if (ok) return inner;
    need(b.error() == xo::XErrc::borrowed, "no window is left:", xo::to_string(b.error()));
    return depth;
}

// This thread finds no free address; another one keeps an idle window.
void idle_windows_go_back() {
    std::mutex mutex;
    std::condition_variable changed;
    bool kept = false, done = false;
    std::thread other([&] {
        auto b = Buffer::create(4096);
        need(b.edit([](World& w) { w.log.resize(20000); }), "the other thread's scope");
        std::unique_lock<std::mutex> lock(mutex);
        kept = true;
        changed.notify_all();
        changed.wait(lock, [&] { return done; });
    });
    {
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [&] { return kept; });
    }
    auto b = Buffer::create(4096);
    std::vector<char*> taken;
    while (char* const w = SlotRanges::take_window(b.raw().data(), SlotRanges::unit)) taken.push_back(w);
    const bool grew = b.edit([](World& w) { w.log.resize(5000); });
#if XBUFFER_THREAD_CACHES
    need(grew, "a scope with an idle window elsewhere:", xo::to_string(b.error()));
#else
    need(!grew, "a window that no thread keeps");
#endif
    for (char* const w : taken) SlotRanges::give_window(w, SlotRanges::unit);
    {
        std::lock_guard<std::mutex> lock(mutex);
        done = true;
    }
    changed.notify_all();
    other.join();
}

// 20,000 small scopes on one buffer while no window can be had: a refused one
// works when it is run again, and every refusal makes the storage larger.
int scopes_without_windows() {
    auto b = Buffer::create(4096);
    int refused = 0;
    for (int i = 0; i < 20000; ++i) {
        const auto add = [&](World& w) {
            w.log.resize(i);  // (again: without what the refused scope did)
            w.log.push_back(i);
            w.parts.resize((i + 7) / 8);
            if (i % 8 == 0) w.parts.emplace_back("a part that does not fit inline, of 48 characters");
        };
        if (b.edit(add)) continue;
        need(b.error() == xo::XErrc::borrowed, "a scope without a window:", xo::to_string(b.error()));
        b.clear_error();
        need(b.edit(add), "the scope after a refused one:", xo::to_string(b.error()));
        ++refused;
    }
    const World& w = b.plain_root();
    need(w.log.size() == 20000 && w.parts.size() == 2500, "the content of a refused buffer");
    for (int i = 0; i < 20000; ++i) need(w.log[i] == i, "a number of a refused buffer");
    return refused;
}

void refused_scopes_get_room() {
    auto first = Buffer::create(4096);  // so that there is a range
    xo::detail::SplitWindows::reclaim();   // (and no window this thread keeps)
    std::vector<char*> taken;
    while (char* const w = SlotRanges::take_window(first.raw().data(), SlotRanges::unit)) taken.push_back(w);
    const int refused = scopes_without_windows();
    std::printf("  %d of 20000 scopes refused once while other buffers hold every window\n", refused);
    need((refused > 0 || taken.empty()) && refused <= 10, "refusals double the storage");
    for (char* const w : taken) SlotRanges::give_window(w, SlotRanges::unit);
}

#if defined(__linux__) && !defined(TEST_SANITIZED)
// In a child, before this process has a range: too few addresses for one.
void little_address_space() {
    const pid_t child = ::fork();
    need(child >= 0, "fork");
    if (child == 0) {
        constexpr std::size_t limit = std::size_t(250) << 20;
        rlimit now{};
        now.rlim_cur = now.rlim_max = limit;
        if (::setrlimit(RLIMIT_AS, &now) != 0 || ::getrlimit(RLIMIT_AS, &now) != 0 || now.rlim_cur != limit)
            std::_Exit(0);  // no such limit here (an emulator)
        const int refused = scopes_without_windows();
        std::fprintf(stderr, "  %d of 20000 scopes refused once in 250 MiB of addresses\n", refused);
        need(refused <= 10, "refusals double the storage in a small address space");
        std::_Exit(0);
    }
    int status = 0;
    need(::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
         "the child with little address space");
}
#endif
} // namespace

int main() {
#if defined(__linux__) && !defined(TEST_SANITIZED)
    little_address_space();
#endif
    idle_windows_go_back();
    refused_scopes_get_room();
    auto first = Buffer::create(4096);  // so that there is a range
    int at_once = 0;
    const auto stats = xo::detail::SlotProbe::read();
    // (32-bit hosts and iOS have smaller ranges.)
    if (stats.ranges != 0 && SlotRanges::range_bytes >> 30 == 2 && stats.range_bytes >= SlotRanges::range_bytes) {
        at_once = nested(0);
        std::printf("  %d buffers grown to 60 MiB in scopes open at once\n", at_once);
        need(at_once >= 26, "buffers past their slots at once");
        threads_fill_at_once();
    }
    std::printf("test_scope_windows OK\n");
    return 0;
}
