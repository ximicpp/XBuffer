// Windows x64. Measure first, grown and released pages of two adjacent
// ranges. Empty the current thread's cache while a neighbour remains live.
#include "xbuffer.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>

struct Item { unsigned id{}; xbuffer::XString text; };
XBUFFER_RECORD(Item, id, text)
XBUFFER_REGISTER_SCHEMA_NAME(Item, "sample.ranges.Item")
using B = xbuffer::XBuffer<Item>;
#define NEED(x) do { if (!(x)) { std::fprintf(stderr, "line %d %s\n", __LINE__, #x); std::abort(); } } while (0)

static std::size_t committed(std::uintptr_t region, std::size_t range) {
    std::size_t count = 0;
    for (auto i = region; i < region + range; i += 4096) {
        MEMORY_BASIC_INFORMATION m{};
        NEED(::VirtualQuery(reinterpret_cast<void*>(i), &m, sizeof m));
        NEED(reinterpret_cast<std::uintptr_t>(m.AllocationBase) == region);
        NEED(m.State == MEM_RESERVE || m.State == MEM_COMMIT);
        count += m.State == MEM_COMMIT;
    }
    return count;
}

int main() {
    using Map = xbuffer::detail::OwnerMap;
    NEED(xbuffer::detail::SlotSlab::page_size() == 4096);
    std::puts("limit,width,initial_pages,full_pages,first_retired,all_retired");
    for (unsigned width = 8192; width <= Map::granule_bytes / 2; width *= 2) {
        for (const auto limit : {width / 2 - 63, width - 64}) {
            const auto cap = xbuffer::stable(limit);
            auto a = B::create(128, cap);
            auto b = B::create(128, cap);
            auto* p = a.raw().data();
            auto* q = b.raw().data();
            const auto start = reinterpret_cast<std::uintptr_t>(p) - 64;
            NEED(!(start % Map::granule_bytes) && reinterpret_cast<std::uintptr_t>(q) == start + width + 64);
            NEED(a.mapped_bytes() == width && b.mapped_bytes() == width);
            auto old = a.root();
            auto peer = b.root();
            old.id() = 12;
            peer.id() = 34;
            const auto initial = committed(start, Map::granule_bytes);
            NEED(initial == 2);
            NEED(a.grow(limit - a.get_size()) && b.grow(limit - b.get_size()));
            NEED(a.raw().data() == p && b.raw().data() == q && old.id().get() == 12 && peer.id().get() == 34);
            NEED(Map::payload_of(p + limit - 1) == p && Map::payload_of(q + limit - 1) == q);
            const auto full = committed(start, Map::granule_bytes);
            NEED(full == (a.accessible_bytes() + b.accessible_bytes() + 128) / 4096);
            a = B{};
            xbuffer::trim_stable_cache();
            const auto first = committed(start, Map::granule_bytes);
            NEED(!old.valid() && peer.id().get() == 34 && b.raw().data() == q &&
                 first == 1 + (b.accessible_bytes() + 64) / 4096);
            b = B{};
            xbuffer::trim_stable_cache();
            MEMORY_BASIC_INFORMATION m{};
            NEED(::VirtualQuery(reinterpret_cast<void*>(start), &m, sizeof m));
            NEED(!peer.valid() && !Map::payload_of(p) && !Map::payload_of(q) && m.State == MEM_FREE);
            std::printf("%u,%u,%zu,%zu,%zu,0\n", limit, width, initial, full, first);
        }
    }
}
