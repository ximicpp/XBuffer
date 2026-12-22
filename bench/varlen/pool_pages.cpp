// Windows x64. Observe the actual default-size independent reservations.
// This check is separate from the timed waves.
#include "xbuffer.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

struct Msg {
    std::uint32_t id{};
    xbuffer::XString name;
};
XBUFFER_RECORD(Msg, id, name)
XBUFFER_REGISTER_SCHEMA_NAME(Msg, "sample.pool.Msg")
using B = xbuffer::XBuffer<Msg>;
static void check(bool value) { if (!value) std::abort(); }

static constexpr std::size_t count = 131072;
static constexpr std::size_t span = 4u << 20;
static constexpr std::size_t cap = span - 64;
static constexpr std::size_t initial = 4096 - 64;
static void observe(const char* phase, const std::vector<std::uintptr_t>& bases, bool released = false) {
    std::size_t mapped = 0, enabled = 0;
    for (auto addr : bases) {
        MEMORY_BASIC_INFORMATION s{};
        auto* region = reinterpret_cast<void*>(addr);
        check(VirtualQuery(region, &s, sizeof s) == sizeof s);
        if (released) {
            check(s.State == MEM_FREE);
            continue;
        }
        check(s.AllocationBase == region && s.BaseAddress == region && s.Type == MEM_PRIVATE &&
              s.State == MEM_COMMIT && s.RegionSize == 4096 && s.Protect == PAGE_READWRITE);
        enabled += s.RegionSize;
        mapped += s.RegionSize;
        auto* next = reinterpret_cast<void*>(addr + s.RegionSize);
        check(VirtualQuery(next, &s, sizeof s) == sizeof s);
        check(s.AllocationBase == region && s.BaseAddress == next && s.State == MEM_RESERVE &&
              s.RegionSize == span - 4096);
        mapped += s.RegionSize;
    }
    std::printf("%u,%s,%zu,%zu,%zu\n", unsigned(XBUFFER_NO_EXCEPTIONS), phase, bases.size(), mapped, enabled);
}

int main() {
    SYSTEM_INFO sys{};
    GetSystemInfo(&sys);
    check(sys.dwPageSize == 4096 && sizeof(void*) == 8);
    xbuffer::XBufferPool pool({count, count * cap, count * initial, 1, count * span});
    const auto limit = xbuffer::stable(cap).with_pool(pool);
    std::vector<std::uintptr_t> bases;
    std::vector<B> owners;
    owners.reserve(count);
    bases.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        owners.emplace_back(B::create(initial, limit));
        auto& b = owners.back();
        check(b.ok() && b.address_stable() && b.maximum_capacity() == cap);
        bases.push_back(reinterpret_cast<std::uintptr_t>(b.raw().data()) - 64);
        check((bases.back() & (span - 1)) == 0);
        b.root().id() = static_cast<std::uint32_t>(i + 1);
    }
    std::sort(bases.begin(), bases.end());
    check(std::adjacent_find(bases.begin(), bases.end()) == bases.end());
    observe("live", bases);
    auto old = owners.front().root().id();
    const auto first = owners.front().raw().data();
    check(owners.front().grow(cap - owners.front().get_size()) && owners.front().raw().data() == first);
    check(old.get() == 1 && !owners.front().grow(1) && owners.front().raw().data() == first);
    for (std::size_t i = 0; i < count; ++i) check(owners[i].plain_root().id == i + 1);
    owners.clear();
    check(!old.valid() && pool.stats().cached_blocks == count);
    observe("idle", bases);
    for (std::size_t i = 0; i < count; ++i) {
        owners.emplace_back(B::create(initial, limit));
        check(owners.back().ok() && owners.back().plain_root().id == 0);
    }
    check(pool.stats().hits == count && !old.valid());
    pool.clear();
    observe("active_clear", bases);
    owners.clear();
    pool.clear();
    observe("trim", bases, true);
}
