// Slot chunks and windows share reserved address ranges (detail::SlotRanges):
// chunks from a range's low end, windows from the rest of it. Checked here: a
// window lies after every slot of its range and ends within a 32-bit offset of
// it, windows do not overlap and read as zero each time they are taken, chunks
// stay available when the windows run out, and a process with little address
// space still gets slots.
#include "xbuffer.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <utility>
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

namespace {
using xbuffer::detail::SlotGeometry;
using xbuffer::detail::SlotHeader;
using xbuffer::detail::SlotRanges;
using xbuffer::detail::SlotSlab;

constexpr std::size_t kUnit = SlotRanges::unit;

void need(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "test_slot_ranges FAILED: %s\n", what);
    std::exit(1);
}
std::uintptr_t at(const void* p) { return reinterpret_cast<std::uintptr_t>(p); }

struct Window {
    char* begin;
    std::size_t bytes;
};

// What a buffer that continues in a window relies on.
void window_follows(const SlotHeader* slot, const Window& w) {
    need(at(w.begin) % w.bytes == 0, "a window starts at a multiple of its size");
    need(at(w.begin) > at(slot), "a window lies after the slots of its range");
    need(at(w.begin) + w.bytes - at(slot) <= std::uint64_t(1) << 31, "a window ends within 2 GiB of a slot");
}

void windows_follow_slots() {
    // Slots of the largest class: four chunks or more.
    std::vector<SlotHeader*> slots;
    const std::size_t per_chunk = kUnit / SlotGeometry::slab_slot_bytes;
    for (std::size_t i = 0; i < 4 * per_chunk; ++i) {
        slots.push_back(SlotSlab::acquire(SlotGeometry::classes - 1));
        need(slots.back() != nullptr, "a slot");
    }
    const auto stats = SlotSlab::stats();
    need(stats.ranges > 0 && stats.chunks >= 4, "the chunks come from a range");
    need(stats.range_bytes >= 2 * stats.chunks * kUnit, "at most half of a range is for chunks");
    for (const SlotHeader* slot : slots) {
        std::vector<Window> taken;
        for (const std::size_t bytes : {kUnit, 2 * kUnit, kUnit}) {
            char* const begin = SlotRanges::take_window(slot, bytes);
            need(begin != nullptr, "a window");
            const Window w{begin, bytes};
            for (const SlotHeader* other : slots) window_follows(other, w);
            for (const Window& v : taken)
                need(at(begin) + bytes <= at(v.begin) || at(v.begin) + v.bytes <= at(begin), "windows overlap");
            // Zero again after an earlier use.
            const std::size_t used = 3 * 4096;
            need(SlotRanges::enable(begin, 64 * 1024), "enable the front");
            need(std::all_of(begin, begin + used, [](char c) { return c == 0; }), "a window reads as zero");
            std::memset(begin, 0x5a, used);
            taken.push_back(w);
        }
        for (const Window& w : taken) SlotRanges::give_window(w.begin, w.bytes);
    }

    // A window after a window: larger ones follow, never one before it.
    const Window first{SlotRanges::take_window(slots[0], kUnit), kUnit};
    const Window second{SlotRanges::take_window(slots[0], kUnit), kUnit};
    need(first.begin && second.begin && at(first.begin) < at(second.begin), "the first free window is taken");
    SlotRanges::give_window(first.begin, kUnit);
    const Window next{SlotRanges::take_window(second.begin, 2 * kUnit), 2 * kUnit};
    need(next.begin && at(next.begin) >= at(second.begin) + kUnit, "a window after a window");
    window_follows(slots[0], next);
    char* const after = SlotRanges::take_window(second.begin, kUnit);
    need(after && at(after) > at(second.begin), "the free window before it is not taken");
    SlotRanges::give_window(after, kUnit);
    SlotRanges::give_window(next.begin, next.bytes);
    SlotRanges::give_window(second.begin, kUnit);

    // Windows run out; chunks do not. What was given back is taken again.
    std::vector<char*> all;
    while (char* begin = SlotRanges::take_window(slots[0], kUnit)) all.push_back(begin);
    const std::size_t units = SlotRanges::range_bytes / kUnit;
    const std::size_t windows = units - std::min<std::size_t>(units / 2, 64);  // 256 MiB for chunks at most
    need(!all.empty() && all.size() <= windows, "windows come from the rest of a range");
    for (std::size_t i = 0; i < 2 * per_chunk; ++i) {
        slots.push_back(SlotSlab::acquire(SlotGeometry::classes - 1));
        need(slots.back() != nullptr, "a chunk without free windows");
    }
    std::sort(all.begin(), all.end());
    need(std::unique(all.begin(), all.end()) == all.end(), "a window was handed out twice");
    char* const middle = all[all.size() / 2];
    SlotRanges::give_window(middle, kUnit);
    need(SlotRanges::take_window(slots[0], kUnit) == middle, "the window given back is the free one");
    for (char* begin : all) SlotRanges::give_window(begin, kUnit);
    // Neighbours given back serve a larger window. From the end: the last one.
    std::size_t large = kUnit;
    while (2 * large <= all.size() * kUnit) large *= 2;
    char* const last = SlotRanges::take_window(slots[0], large, true);
    need(last && last + large == all.back() + kUnit, "the last units together");
    char* const small = SlotRanges::take_window(slots[0], kUnit, true);
    need(all.size() * kUnit == large ? small == nullptr : small && at(small) + kUnit == at(last), "the one before");
    if (small) SlotRanges::give_window(small, kUnit);
    SlotRanges::give_window(last, large);

    need(SlotRanges::take_window(slots[0], kUnit / 2) == nullptr, "below the unit");
    need(SlotRanges::take_window(slots[0], 3 * kUnit) == nullptr, "not a power of two");
    need(SlotRanges::take_window(slots[0], 2 * SlotRanges::range_bytes) == nullptr, "larger than a range");
    need(SlotRanges::take_window(&all, kUnit) == nullptr, "an address outside every range");
    for (SlotHeader* slot : slots) SlotSlab::release(slot);
}

void threads_take_windows() {
    SlotHeader* const slot = SlotSlab::acquire(0);
    need(slot != nullptr, "a slot");
    std::vector<std::thread> threads;
    for (int t = 1; t <= 4; ++t)
        threads.emplace_back([slot, t] {
            for (int i = 0; i < 200; ++i) {
                const std::size_t bytes = kUnit << (i % 2);
                char* const begin = SlotRanges::take_window(slot, bytes);
                need(begin && SlotRanges::enable(begin, 4096), "a window per thread");
                need(begin[0] == 0 && begin[4095] == 0, "a thread's window reads as zero");
                std::memset(begin, t, 4096);
                need(begin[0] == t && begin[4095] == t, "no other thread writes this window");
                SlotRanges::give_window(begin, bytes);
            }
        });
    for (auto& thread : threads) thread.join();
    SlotSlab::release(slot);
}

#if defined(__linux__) && !defined(TEST_SANITIZED)
// In a child, before this process has a range: a limit on addresses gives a
// smaller range, or chunks without one.
void little_address_space(std::size_t limit) {
    const pid_t child = ::fork();
    need(child >= 0, "fork");
    if (child == 0) {
        rlimit now{};
        now.rlim_cur = now.rlim_max = limit;
        if (::setrlimit(RLIMIT_AS, &now) != 0 || ::getrlimit(RLIMIT_AS, &now) != 0 || now.rlim_cur != limit)
            std::_Exit(0);  // no such limit here (an emulator)
        for (int i = 0; i < 24; ++i) {
            SlotHeader* const slot = SlotSlab::acquire(SlotGeometry::classes - 1);
            need(slot != nullptr, "a slot in a small address space");
            slot->payload()[100] = char(i);
        }
        const auto stats = SlotSlab::stats();
        need(stats.chunks >= 24 * SlotGeometry::slab_slot_bytes / kUnit, "chunks in a small address space");
        need(stats.range_bytes <= limit / 4, "ranges leave the address space to others");
        std::_Exit(0);
    }
    int status = 0;
    need(::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
         "the child with little address space");
}
#endif
} // namespace

int main() {
    if (!SlotGeometry::enabled) {
        std::printf("Slot storage disabled at build time; skipped\n");
        return 0;
    }
#if defined(__linux__) && !defined(TEST_SANITIZED)
    little_address_space(std::size_t(1) << 30);
    little_address_space(std::size_t(200) << 20);
#endif
    windows_follow_slots();
    threads_take_windows();
    std::printf("test_slot_ranges passed\n");
    return 0;
}
