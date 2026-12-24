#pragma once
// What the slot storage holds, for the tests of its retention rules: the
// library itself counts none of it.
#include <xbuffer.hpp>

namespace xbuffer::detail {
struct SlotProbe {
    std::size_t ranges = 0;       // address ranges
    std::size_t range_bytes = 0;  // their size
    std::size_t chunks = 0;       // 4 MiB chunks taken from them
    std::size_t carved = 0;       // slot bytes handed out of those chunks so far
    std::size_t free_slots = 0;   // in the global lists
    std::size_t bare_slots = 0;   // of those, the ones whose pages were given back
    std::size_t free_dirty = 0;   // what the retention budget counts

    static SlotProbe read() noexcept {
        SlotProbe out;
        {
            auto& state = SlotRanges::global();
            std::lock_guard<std::mutex> lock(state.mutex);
            for (const auto* range = state.newest; range; range = range->older) {
                ++out.ranges;
                out.range_bytes += range->units * SlotRanges::unit;
                out.chunks += range->chunks;
            }
        }
        auto& state = SlotSlab::global();
        std::lock_guard<std::mutex> lock(state.mutex);
        out.carved = out.chunks * SlotRanges::unit;
        for (std::size_t cls = 0; cls < SlotSlab::classes; ++cls) {
            out.carved -= static_cast<std::size_t>(state.carve_end[cls] - state.carve[cls]);
            out.free_slots += state.count[cls] + state.bare[cls].count;
            out.bare_slots += state.bare[cls].count;
        }
        out.free_dirty = state.free_dirty;
        return out;
    }

    // Gives back the pages of every free slot, this thread's cached ones too.
    static void trim() noexcept {
        if (SlotSlab::cache_available()) SlotSlab::thread_cache().flush();
        auto& state = SlotSlab::global();
        std::lock_guard<std::mutex> lock(state.mutex);
        for (std::size_t cls = 0; cls < SlotSlab::classes; ++cls) SlotSlab::shed(state, cls, state.count[cls]);
    }
};
} // namespace xbuffer::detail
