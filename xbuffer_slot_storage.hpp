#pragma once

// Slot storage: the slab for small payloads (docs/USER_GUIDE.md section 3.4). A 4 MiB chunk
// serves one power-of-two class. A slot is aligned to its size; its 64-byte header ends with
// the owner word at payload - 8 and records dirty_end, from which the payload is known zero.
// Free slots go to per-thread lists, then to one global list per class; above the retention
// budget they give their pages back. Slots are never unmapped. No atfork handlers.

#include "xbuffer_config.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>

#if defined(_WIN32)
#elif defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__)
#  include <sys/mman.h>
#  include <sys/resource.h>
#  include <unistd.h>
#  if defined(__APPLE__)
#    include <TargetConditionals.h>
#  endif
#else
#  error "XBuffer slot storage requires Windows, Linux, macOS, FreeBSD, or OpenBSD"
#endif

#if defined(__SANITIZE_ADDRESS__)
#  define XBUFFER_DETAIL_SLOT_ASAN 1
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer)
#    define XBUFFER_DETAIL_SLOT_ASAN 1
#  endif
#endif
#if defined(XBUFFER_DETAIL_SLOT_ASAN)
#  include <sanitizer/asan_interface.h>
#endif

namespace xbuffer {
// Lookups are forced inline: GCC stops inlining them once the table reads are atomic.

namespace detail {
#if defined(_WIN32)
inline void* reserve_aligned_windows(std::size_t bytes, std::size_t alignment, DWORD flags, DWORD protection) noexcept {
#  if defined(MEM_EXTENDED_PARAMETER_TYPE_BITS)
    using Allocate = PVOID (WINAPI*)(HANDLE, PVOID, SIZE_T, ULONG, ULONG, MEM_EXTENDED_PARAMETER*, ULONG);
    static const Allocate allocate = []() noexcept -> Allocate {
        const auto module = ::GetModuleHandleW(L"kernelbase.dll");
        if (!module) return nullptr;
        const auto proc = ::GetProcAddress(module, "VirtualAlloc2");
        Allocate fn = nullptr;
        static_assert(sizeof(fn) == sizeof(proc));
        std::memcpy(&fn, &proc, sizeof(fn));
        return fn;
    }();
    if (allocate) {
        MEM_ADDRESS_REQUIREMENTS address{};
        address.Alignment = alignment;
        MEM_EXTENDED_PARAMETER parameter{};
        parameter.Type = MemExtendedParameterAddressRequirements;
        parameter.Pointer = &address;
        return allocate(nullptr, nullptr, bytes, flags, protection, &parameter, 1);
    }
#  endif
    // Older systems only support probing: our probes take turns, unrelated mappings can still win.
    static SRWLOCK lock = SRWLOCK_INIT;
    ::AcquireSRWLockExclusive(&lock);
    void* region = nullptr;
    for (int attempt = 0; attempt < 8; ++attempt) {
        void* probe = ::VirtualAlloc(nullptr, bytes + alignment, MEM_RESERVE, PAGE_NOACCESS);
        if (!probe) break;
        const auto aligned = (reinterpret_cast<std::uintptr_t>(probe) + alignment - 1) &
                             ~std::uintptr_t(alignment - 1);
        ::VirtualFree(probe, 0, MEM_RELEASE);
        region = ::VirtualAlloc(reinterpret_cast<void*>(aligned), bytes, flags, protection);
        if (region || ::GetLastError() != ERROR_INVALID_ADDRESS) break;
    }
    ::ReleaseSRWLockExclusive(&lock);
    return region;
}
#endif

constexpr std::size_t slot_log2(std::size_t value) noexcept {
    std::size_t shift = 0;
    while ((std::size_t(1) << shift) < value) ++shift;
    return shift;
}

// Owner lookup: the payload base of an address. One byte per 4 MiB granule of a 48-bit address
// space: 0 no region, else bit 7 set and bits 0..5 k: the region (slot or VM mapping) starts at
// a 2^k boundary with the 64-byte host header, so masking a - 64 finds it. Entries change only
// while no head lives in the region, but two threads can write one (unmap, then map again), so
// every access is relaxed atomic.
struct OwnerMap {
    static constexpr std::size_t granule_shift = 22;
    static constexpr std::size_t granule_bytes = std::size_t(1) << granule_shift;
    static constexpr std::size_t address_bits = sizeof(void*) == 8 ? 48 : 32;
    static constexpr std::size_t entries = std::size_t(1) << (address_bits - granule_shift);
    static constexpr std::uint8_t slot_bit = 0x80;
    static constexpr std::uintptr_t header_bytes = 64;
    XBUFFER_DETAIL_INLINE static std::uintptr_t decode(std::uintptr_t a, std::uint8_t e) noexcept {
        return ((a - header_bytes) & (~std::uintptr_t(0) << (e & 63u))) + header_bytes;
    }

    static std::size_t index(std::uintptr_t address) noexcept {
        return (address >> granule_shift) & (entries - 1);
    }
    // False when the table cannot be allocated (only on Windows, where that happens at run time).
    static bool ready() noexcept;
    static std::uint8_t entry(std::uintptr_t address) noexcept;
    // For a prefetch hint only: it is not an atomic access. Null while no table exists.
    static const std::uint8_t* entry_address(std::uintptr_t address) noexcept;
    XBUFFER_DETAIL_INLINE static std::uint8_t load(const std::uint8_t& e) noexcept {
#if defined(__GNUC__) || defined(__clang__)
        return __atomic_load_n(&e, __ATOMIC_RELAXED);
#else
        return *static_cast<const volatile std::uint8_t*>(&e);
#endif
    }
    XBUFFER_DETAIL_INLINE static void store(std::uint8_t& e, std::uint8_t value) noexcept {
#if defined(__GNUC__) || defined(__clang__)
        __atomic_store_n(&e, value, __ATOMIC_RELAXED);
#else
        *static_cast<volatile std::uint8_t*>(&e) = value;
#endif
    }
    static char* payload_of(const void* p) noexcept;
    // The payload of a if b belongs to the same buffer (the same payload, or the slot and the
    // windows of a split buffer), else null.
    static char* same_payload(const void* a, const void* b) noexcept;
    // The end of the host header.
    static void*& owner_word(char* payload) noexcept { return reinterpret_cast<void**>(payload)[-1]; }
    XBUFFER_DETAIL_NOINLINE static char* same_owner(char* pa, const void* b) noexcept {
        char* const pb = payload_of(b);
        if (pb == pa) return pa;
        return pb && owner_word(pa) && owner_word(pa) == owner_word(pb) ? pa : nullptr;
    }
    static void set(const void* begin, std::size_t bytes, std::uint8_t value) noexcept;
    static bool reachable(const void* begin, std::size_t bytes) noexcept {
        const auto a = reinterpret_cast<std::uintptr_t>(begin);
        // #if, not if constexpr: MSVC compiles the discarded branch of a non-template.
#if UINTPTR_MAX > 0xFFFFFFFFu
        return bytes != 0 && (a >> address_bits) == 0 &&
               bytes <= (std::uintptr_t(1) << address_bits) - a;
#else
        return bytes != 0 && std::uint64_t(bytes) <= (std::uint64_t(1) << address_bits) - a;
#endif
    }
};

#if defined(_WIN32)
// A PE image stores zero-initialized COMDAT data in the file, so on Windows the table is
// committed at the first registration. A thread holding a head has synchronized with it.
inline std::atomic<std::uint8_t*> owner_map_table{nullptr};

inline bool OwnerMap::ready() noexcept {
    if (owner_map_table.load(std::memory_order_acquire)) return true;
    auto* fresh = static_cast<std::uint8_t*>(
        ::VirtualAlloc(nullptr, entries, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!fresh) return false;
    std::uint8_t* expected = nullptr;
    if (!owner_map_table.compare_exchange_strong(expected, fresh, std::memory_order_acq_rel))
        ::VirtualFree(fresh, 0, MEM_RELEASE);
    return true;
}

XBUFFER_DETAIL_INLINE std::uint8_t OwnerMap::entry(std::uintptr_t address) noexcept {
    const std::uint8_t* table = owner_map_table.load(std::memory_order_relaxed);
    return table ? load(table[index(address)]) : std::uint8_t(0);
}

XBUFFER_DETAIL_INLINE const std::uint8_t* OwnerMap::entry_address(std::uintptr_t address) noexcept {
    const std::uint8_t* table = owner_map_table.load(std::memory_order_relaxed);
    return table ? table + index(address) : nullptr;
}
#else
// Mach-O puts a weak zero-initialized variable in __DATA,__data, all 64 MiB in the file; the
// zero-fill section keeps it out.
#if defined(__APPLE__)
__attribute__((section("__DATA,__bss")))
#endif
inline std::uint8_t owner_map_table[OwnerMap::entries];

inline bool OwnerMap::ready() noexcept { return true; }

XBUFFER_DETAIL_INLINE std::uint8_t OwnerMap::entry(std::uintptr_t address) noexcept {
    return load(owner_map_table[index(address)]);
}

XBUFFER_DETAIL_INLINE const std::uint8_t* OwnerMap::entry_address(std::uintptr_t address) noexcept {
    return owner_map_table + index(address);
}
#endif

XBUFFER_DETAIL_INLINE char* OwnerMap::payload_of(const void* p) noexcept {
    const auto a = reinterpret_cast<std::uintptr_t>(p);
    const std::uint8_t e = entry(a);
    if (e == 0) return nullptr;
    return reinterpret_cast<char*>(decode(a, e));
}

XBUFFER_DETAIL_INLINE char* OwnerMap::same_payload(const void* a, const void* b) noexcept {
    const auto ua = reinterpret_cast<std::uintptr_t>(a);
    const auto ub = reinterpret_cast<std::uintptr_t>(b);
    const std::uint8_t e = entry(ua);
    if (e == 0) return nullptr;
    char* const pa = reinterpret_cast<char*>(decode(ua, e));
    // In one granule, two payload bytes share a region exactly when they share a 2^k block.
    if (index(ua) == index(ub)) return ((ua ^ ub) >> (e & 63u)) == 0 ? pa : nullptr;
    return same_owner(pa, b);
}

#if defined(__linux__) && defined(MADV_NOHUGEPAGE)
// With transparent huge pages the first entry written would make 2 to 32 MiB of this sparse
// table resident.
inline void owner_map_no_huge_pages(std::uint8_t* table) noexcept {
    static const bool done = [table] {
        const long page = ::sysconf(_SC_PAGESIZE);
        const auto p = static_cast<std::uintptr_t>(page > 0 ? page : 4096);
        const auto a = reinterpret_cast<std::uintptr_t>(table);
        const auto lo = (a + p - 1) & ~(p - 1), hi = (a + OwnerMap::entries) & ~(p - 1);
        if (hi > lo) (void)::madvise(reinterpret_cast<void*>(lo), hi - lo, MADV_NOHUGEPAGE);
        return true;
    }();
    (void)done;
}
#endif

inline void OwnerMap::set(const void* begin, std::size_t bytes, std::uint8_t value) noexcept {
    if (bytes == 0) return;
#if defined(_WIN32)
    std::uint8_t* const table = owner_map_table.load(std::memory_order_acquire);
    if (!table) return;  // before any registration
#else
    std::uint8_t* const table = owner_map_table;
#endif
#if defined(__linux__) && defined(MADV_NOHUGEPAGE)
    owner_map_no_huge_pages(table);
#endif
    const auto a = reinterpret_cast<std::uintptr_t>(begin);
    for (std::size_t i = index(a), last = index(a + bytes - 1); ; ++i) {
        store(table[i], value);
        if (i == last) break;
    }
}

struct SlotGeometry {
    static constexpr std::size_t header_bytes = 64;
    static constexpr std::size_t min_shift = 10;   // 1 KiB
    static constexpr std::size_t chunk_shift = 22; // 4 MiB
    static constexpr std::size_t chunk_bytes = std::size_t(1) << chunk_shift;
    // The Auto storage rule's largest slot.
    static constexpr std::size_t max_slot_bytes = XBUFFER_SLOT_MAX_BYTES;
    static constexpr bool enabled = max_slot_bytes != 0;
    static_assert(max_slot_bytes == 0 ||
                  ((max_slot_bytes & (max_slot_bytes - 1)) == 0 &&
                   max_slot_bytes >= (std::size_t(1) << min_shift) && max_slot_bytes <= chunk_bytes),
                  "XBUFFER_SLOT_MAX_BYTES must be 0 or a power of two from 1 KiB to 4 MiB");
    // A relocating buffer's largest first reservation.
    static constexpr std::size_t relocating_slot_bytes = std::size_t(1) << 20;
    static constexpr std::size_t slab_slot_bytes =
        !enabled ? 0 : max_slot_bytes > relocating_slot_bytes ? max_slot_bytes : relocating_slot_bytes;
    static constexpr std::size_t classes = enabled ? slot_log2(slab_slot_bytes) - min_shift + 1 : 0;
    // Largest payload the Auto rule puts in a slot.
    static constexpr std::size_t max_payload = enabled ? max_slot_bytes - header_bytes : 0;
    static constexpr std::size_t slab_max_payload = enabled ? slab_slot_bytes - header_bytes : 0;
    static constexpr std::size_t relocating_payload = relocating_slot_bytes - header_bytes;
    static constexpr std::size_t retain_bytes = XBUFFER_SLOT_RETAIN_BYTES;

    static constexpr std::size_t slot_bytes(std::size_t cls) noexcept {
        return std::size_t(1) << (min_shift + cls);
    }
    static constexpr std::size_t payload_bytes(std::size_t cls) noexcept {
        return slot_bytes(cls) - header_bytes;
    }
    // `classes` if none does.
    static constexpr std::size_t class_for(std::size_t bytes) noexcept {
        if (!enabled || bytes > max_payload) return classes;
        std::size_t cls = 0;
        while (payload_bytes(cls) < bytes) ++cls;
        return cls;
    }
};
static_assert(SlotGeometry::header_bytes == OwnerMap::header_bytes, "owner lookup assumes the 64-byte host header");

struct SlotHeader {
    SlotHeader* next;       // free-list link, only while free
    std::size_t dirty_end;  // payload offset from which every byte is zero
    std::uint32_t cls;
    std::uint32_t accounted;  // bytes it adds to the global free_dirty while listed
    char unused[SlotGeometry::header_bytes - 3 * sizeof(void*) - 2 * sizeof(std::uint32_t)];
    void* owner;

    char* payload() noexcept { return reinterpret_cast<char*>(this) + SlotGeometry::header_bytes; }
    static SlotHeader* from_payload(char* payload) noexcept {
        return reinterpret_cast<SlotHeader*>(payload - SlotGeometry::header_bytes);
    }
};
static_assert(sizeof(SlotHeader) == SlotGeometry::header_bytes);
static_assert(offsetof(SlotHeader, owner) == SlotGeometry::header_bytes - sizeof(void*));

// Reserved address space for slot chunks and windows. Chunks are taken from the low end of a
// range and kept; windows come from the rest and are given back. A window lies after every slot
// of its range and ends less than 2 GiB after it, so a 32-bit offset from the slot reaches it:
// there a buffer whose slot is full inside a pin scope continues.
class SlotRanges {
public:
    static constexpr std::size_t unit = SlotGeometry::chunk_bytes;
    static constexpr std::size_t range_bytes =
#if UINTPTR_MAX <= 0xFFFFFFFFu
        std::size_t(64) << 20;   // 4 GiB of addresses in all
#elif defined(__APPLE__) && TARGET_OS_IPHONE
        std::size_t(128) << 20;  // a process has about 3.4 GiB to reserve
#else
        std::size_t(2) << 30;
#endif
    // Two chunks and two units of windows.
    static constexpr std::size_t min_range_bytes = 4 * unit;

    static char* take_chunk() noexcept {
        auto& state = global();
        std::lock_guard<std::mutex> lock(state.mutex);
        if (!state.newest || state.newest->chunks == state.newest->low_units()) add_range(state);
        Range* const range = state.newest;
        if (range && range->chunks < range->low_units()) {
            char* const chunk = range->begin + std::size_t(range->chunks) * unit;
            if (!enable(chunk, unit)) return nullptr;
            ++range->chunks;
            return chunk;
        }
        char* const chunk = reserve(unit, unit);
        if (chunk && !enable(chunk, unit)) {
            release(chunk, unit);
            return nullptr;
        }
        return chunk;
    }

    // A window of `bytes` (a power of two) after `after`, a slot or a window of the same range: the
    // first free one, or the last (`from_end`), so that the small ones stay in front. Addresses
    // only: enable() makes a part usable. Null when there is none.
    static char* take_window(const void* after, std::size_t bytes, bool from_end = false) noexcept {
        if (bytes < unit || (bytes & (bytes - 1)) != 0) return nullptr;
        auto& state = global();
        std::lock_guard<std::mutex> lock(state.mutex);
        Range* const range = find(state, after);
        const std::size_t n = bytes / unit;
        if (!range || n > range->units / 2) return nullptr;
        const std::size_t past = static_cast<std::size_t>(static_cast<const char*>(after) - range->begin) / unit + 1;
        const std::size_t low = range->low_units(), first = ((past > low ? past : low) + n - 1) / n * n;
        const std::size_t end = range->units;
        for (std::size_t k = 0; first + (k + 1) * n <= end; ++k) {
            const std::size_t at = from_end ? end - (k + 1) * n : first + k * n;
            if (any_taken(*range, at - low, n)) continue;
            mark(*range, at - low, n, true);
            return range->begin + at * unit;
        }
        return nullptr;
    }

    // If the system refuses, the addresses are not used again.
    static void give_window(char* window, std::size_t bytes) noexcept {
        if (!disable(window, bytes)) return;
        auto& state = global();
        std::lock_guard<std::mutex> lock(state.mutex);
        if (Range* const range = find(state, window))
            mark(*range, static_cast<std::size_t>(window - range->begin) / unit - range->low_units(), bytes / unit, false);
    }

    static bool enable(void* begin, std::size_t bytes) noexcept {
#if defined(_WIN32)
        return ::VirtualAlloc(begin, bytes, MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
        return ::mprotect(begin, bytes, PROT_READ | PROT_WRITE) == 0;
#endif
    }

private:
    friend struct SlotProbe;  // tests/support/slot_probe.hpp
    static constexpr std::size_t max_low_units = (std::size_t(256) << 20) / unit;
    static constexpr std::size_t max_window_units =
        range_bytes / unit / 2 < max_low_units ? range_bytes / unit / 2 : range_bytes / unit - max_low_units;
    struct Range {
        Range* older;
        char* begin;            // at a multiple of half the range
        std::size_t units;      // a power of two
        std::size_t chunks;     // taken, from the low end
        std::uint8_t taken[(max_window_units + 7) / 8];  // window units, after low_units()
        std::size_t low_units() const noexcept { return units / 2 < max_low_units ? units / 2 : max_low_units; }
    };
    struct State {
        std::mutex mutex;
        Range* newest = nullptr;
    };
    static State& global() noexcept {
        // Process lifetime, as SlotSlab's.
        alignas(State) static unsigned char storage[sizeof(State)];
        static State* state = ::new (static_cast<void*>(storage)) State;
        return *state;
    }

    static Range* find(State& state, const void* p) noexcept {
        const auto at = reinterpret_cast<std::uintptr_t>(p);
        for (Range* range = state.newest; range; range = range->older) {
            const auto begin = reinterpret_cast<std::uintptr_t>(range->begin);
            if (at >= begin && at - begin < range->units * unit) return range;
        }
        return nullptr;
    }
    static bool any_taken(const Range& range, std::size_t from, std::size_t n) noexcept {
        for (std::size_t i = from; i < from + n; ++i)
            if (range.taken[i / 8] & (1u << (i % 8))) return true;
        return false;
    }
    static void mark(Range& range, std::size_t from, std::size_t n, bool taken) noexcept {
        for (std::size_t i = from; i < from + n; ++i) {
            const auto bit = static_cast<std::uint8_t>(1u << (i % 8));
            range.taken[i / 8] = static_cast<std::uint8_t>(taken ? range.taken[i / 8] | bit : range.taken[i / 8] & ~bit);
        }
    }

    static void add_range(State& state) noexcept {
        std::size_t bytes = range_bytes;
#if !defined(_WIN32)
        // Under a limit on addresses, a sixteenth of it at most. OpenBSD has only RLIMIT_DATA.
#if defined(RLIMIT_AS)
        constexpr auto addresses = RLIMIT_AS;
#else
        constexpr auto addresses = RLIMIT_DATA;
#endif
        struct rlimit limit{};
        if (::getrlimit(addresses, &limit) == 0 && limit.rlim_cur != RLIM_INFINITY)
            while (bytes >= min_range_bytes && bytes > static_cast<std::uint64_t>(limit.rlim_cur) / 16) bytes /= 2;
#endif
        for (; bytes >= min_range_bytes; bytes /= 2) {
            char* const begin = reserve(bytes, bytes / 2);
            if (!begin) continue;
            auto* const range = static_cast<Range*>(std::malloc(sizeof(Range)));
            if (!range) {
                release(begin, bytes);
                return;
            }
            *range = Range{state.newest, begin, bytes / unit, 0, {}};
            state.newest = range;
            return;
        }
    }

    static char* reserve(std::size_t bytes, std::size_t alignment) noexcept {
#if defined(_WIN32)
        return static_cast<char*>(reserve_aligned_windows(bytes, alignment, MEM_RESERVE, PAGE_NOACCESS));
#else
        const std::size_t total = bytes + alignment;
        void* const raw = ::mmap(nullptr, total, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (raw == MAP_FAILED) return nullptr;
        const auto start = reinterpret_cast<std::uintptr_t>(raw);
        const auto aligned = (start + alignment - 1) & ~std::uintptr_t(alignment - 1);
        if (aligned != start) ::munmap(raw, aligned - start);
        if (const auto tail = start + total - (aligned + bytes))
            ::munmap(reinterpret_cast<void*>(aligned + bytes), tail);
        no_huge_pages(reinterpret_cast<void*>(aligned), bytes);
        return reinterpret_cast<char*>(aligned);
#endif
    }
    static void release(char* begin, [[maybe_unused]] std::size_t bytes) noexcept {
#if defined(_WIN32)
        ::VirtualFree(begin, 0, MEM_RELEASE);
#else
        ::munmap(begin, bytes);
#endif
    }
    static bool disable(char* begin, std::size_t bytes) noexcept {
#if defined(_WIN32)
        return ::VirtualFree(begin, bytes, MEM_DECOMMIT) != 0;
#else
        // A new mapping in place: also ends the commit charge.
        if (::mmap(begin, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) return false;
        no_huge_pages(begin, bytes);
        return true;
#endif
    }
#if !defined(_WIN32)
    // A huge page would make up to 2 MiB resident for the page or two a buffer touches.
    static void no_huge_pages([[maybe_unused]] void* begin, [[maybe_unused]] std::size_t bytes) noexcept {
#if defined(__linux__) && defined(MADV_NOHUGEPAGE)
        (void)::madvise(begin, bytes, MADV_NOHUGEPAGE);
#endif
    }
#endif
};

class SlotSlab {
public:
    static constexpr std::size_t classes = SlotGeometry::classes;

    // The payload is unpoisoned.
    static SlotHeader* acquire(std::size_t cls) noexcept {
        SlotHeader* slot = nullptr;
        if (cache_available()) {
            auto& cache = thread_cache();
            if (!cache.head[cls]) refill(cache, cls);
            slot = cache.head[cls];
            if (slot) {
                cache.head[cls] = slot->next;
                --cache.count[cls];
            }
        } else {
            slot = take_one(cls);
        }
        if (slot) {
            slot->next = nullptr;
            unpoison(slot);
        }
        return slot;
    }

    // `slot` has no owner and its dirty_end is current.
    static void release(SlotHeader* slot) noexcept {
        const auto cls = slot->cls;
        poison(slot);
        if (!cache_available()) {
            give_back(slot, slot, 1, cls);
            return;
        }
        auto& cache = thread_cache();
        slot->next = cache.head[cls];
        cache.head[cls] = slot;
        if (++cache.count[cls] > cache_limit(cls)) {
            // The most recently freed stay warm here.
            const auto keep = cache_limit(cls) / 2u;
            SlotHeader* last_kept = cache.head[cls];
            for (std::size_t i = 1; i < keep; ++i) last_kept = last_kept->next;
            SlotHeader* first = last_kept->next;
            SlotHeader* last = first;
            std::size_t moved = 1;
            while (last->next) { last = last->next; ++moved; }
            last_kept->next = nullptr;
            cache.count[cls] = keep;
            give_back(first, last, moved, cls);
        }
    }

    static std::size_t page_size() noexcept {
        static const std::size_t page = [] {
#if defined(_WIN32)
            SYSTEM_INFO info{};
            ::GetSystemInfo(&info);
            return static_cast<std::size_t>(info.dwPageSize);
#else
            const long value = ::sysconf(_SC_PAGESIZE);
            return value > 0 ? static_cast<std::size_t>(value) : std::size_t(4096);
#endif
        }();
        return page;
    }

private:
    friend struct SlotProbe;
    // Free slots whose every page was given back, listed here because their own bytes are gone.
    // dirty_end is 0 on Linux, where the pages read back as zero; elsewhere their content is
    // unspecified and it stays.
    struct BareSlot {
        SlotHeader* slot;
        std::size_t dirty_end;
    };
    struct BareList {
        BareSlot* entries = nullptr;
        std::size_t count = 0;
        std::size_t capacity = 0;
    };

    struct State {
        std::mutex mutex;
        SlotHeader* free[classes ? classes : 1] = {};
        std::size_t count[classes ? classes : 1] = {};
        BareList bare[classes ? classes : 1] = {};
        char* carve[classes ? classes : 1] = {};
        char* carve_end[classes ? classes : 1] = {};
        std::size_t free_dirty = 0; // sum of `accounted` over the global lists
    };

    struct ThreadCache {
        SlotHeader* head[classes ? classes : 1] = {};
        std::size_t count[classes ? classes : 1] = {};
        void flush() noexcept {
            for (std::size_t cls = 0; cls < classes; ++cls) {
                if (!head[cls]) continue;
                SlotHeader* last = head[cls];
                while (last->next) last = last->next;
                give_back(head[cls], last, count[cls], cls);
                head[cls] = nullptr;
                count[cls] = 0;
            }
        }
        ~ThreadCache() {
            cache_available() = false;
            flush();
        }
    };

    static constexpr std::size_t cache_limit(std::size_t cls) noexcept {
        const auto by_bytes = (std::size_t(1) << 20) / SlotGeometry::slot_bytes(cls);
        return by_bytes > 64 ? 64 : by_bytes < 4 ? 4 : by_bytes;
    }

    // Outlives the cache, so late thread and static destructors use the global lists.
    static bool& cache_available() noexcept {
#if XBUFFER_THREAD_CACHES
        static thread_local bool available = true;
#else
        static bool available = false; // never set: see XBUFFER_THREAD_CACHES
#endif
        return available;
    }
    static ThreadCache& thread_cache() noexcept {
        static thread_local ThreadCache cache;
        return cache;
    }
    static State& global() noexcept {
        // Process lifetime: owners may be released after static destructors.
        alignas(State) static unsigned char storage[sizeof(State)];
        static State* state = ::new (static_cast<void*>(storage)) State;
        return *state;
    }

    static void refill(ThreadCache& cache, std::size_t cls) noexcept {
        auto& state = global();
        std::lock_guard<std::mutex> lock(state.mutex);
        const auto batch = cache_limit(cls) / 2u;
        for (std::size_t i = 0; i < batch; ++i) {
            SlotHeader* slot = pop_locked(state, cls);
            if (!slot) break;
            slot->next = cache.head[cls];
            cache.head[cls] = slot;
            ++cache.count[cls];
        }
    }

    static SlotHeader* take_one(std::size_t cls) noexcept {
        auto& state = global();
        std::lock_guard<std::mutex> lock(state.mutex);
        return pop_locked(state, cls);
    }

    static SlotHeader* pop_locked(State& state, std::size_t cls) noexcept {
        if (SlotHeader* slot = state.free[cls]) {
            state.free[cls] = slot->next;
            --state.count[cls];
            state.free_dirty -= slot->accounted;
            slot->accounted = 0;
            return slot;
        }
        if (auto& bare = state.bare[cls]; bare.count) {
            // Its header page reads back as zero or unspecified: written afresh.
            const BareSlot entry = bare.entries[--bare.count];
            SlotHeader* const slot = entry.slot;
            slot->next = nullptr;
            slot->dirty_end = entry.dirty_end;
            slot->cls = static_cast<std::uint32_t>(cls);
            slot->accounted = 0;
            slot->owner = nullptr;
            return slot;
        }
        if (state.carve[cls] == state.carve_end[cls]) {
            if (!OwnerMap::ready()) return nullptr;
            char* chunk = SlotRanges::take_chunk();
            if (!chunk) return nullptr;
            if (!OwnerMap::reachable(chunk, SlotGeometry::chunk_bytes)) return nullptr;
            OwnerMap::set(chunk, SlotGeometry::chunk_bytes, static_cast<std::uint8_t>(
                OwnerMap::slot_bit | (SlotGeometry::min_shift + cls)));
            state.carve[cls] = chunk;
            state.carve_end[cls] = chunk + SlotGeometry::chunk_bytes;
        }
        auto* slot = reinterpret_cast<SlotHeader*>(state.carve[cls]);
        state.carve[cls] += SlotGeometry::slot_bytes(cls);
        slot->next = nullptr;
        slot->dirty_end = 0;
        slot->cls = static_cast<std::uint32_t>(cls);
        slot->accounted = 0;
        slot->owner = nullptr;
        return slot;
    }

    static void give_back(SlotHeader* first, SlotHeader* last, std::size_t count,
                          std::size_t cls) noexcept {
        auto& state = global();
        // The pages from the header to dirty_end; a slot smaller than a page counts the dirtied bytes.
        const auto payload = SlotGeometry::payload_bytes(cls), page = page_size();
        const auto rest = SlotGeometry::slot_bytes(cls) < page ? 0 : page - 1;
        std::lock_guard<std::mutex> lock(state.mutex);
        for (auto* slot = first; ; slot = slot->next) {
            const auto dirty = SlotGeometry::header_bytes + (slot->dirty_end < payload ? slot->dirty_end : payload);
            slot->accounted = static_cast<std::uint32_t>((dirty + rest) & ~rest);
            state.free_dirty += slot->accounted;
            if (slot == last) break;
        }
        last->next = state.free[cls];
        state.free[cls] = first;
        state.count[cls] += count;
        if (state.free_dirty > SlotGeometry::retain_bytes) shed(state, cls, count);
    }

    // Gives back the pages of the first `n` slots of the list. A slot smaller than a page, or one
    // the bare list has no room for, stays listed and keeps its header page.
    static void shed(State& state, std::size_t cls, std::size_t n) noexcept {
        const bool whole = SlotGeometry::slot_bytes(cls) >= page_size();
        SlotHeader** link = &state.free[cls];
        for (; n && *link; --n) {
            SlotHeader* const slot = *link;
            if (whole && make_bare(state, cls, link)) continue;  // *link is the next one now
            discard(state, slot);
            link = &slot->next;
        }
    }

    // False, changing nothing, when the bare list cannot grow or the pages cannot be given back.
    static bool make_bare(State& state, std::size_t cls, SlotHeader** link) noexcept {
        SlotHeader* const slot = *link;
        auto& bare = state.bare[cls];
        if (bare.count == bare.capacity) {
            const std::size_t capacity = bare.capacity ? 2 * bare.capacity : 256;
            void* grown = std::realloc(static_cast<void*>(bare.entries), capacity * sizeof(BareSlot));
            if (!grown) return false;
            bare.entries = static_cast<BareSlot*>(grown);
            bare.capacity = capacity;
        }
        SlotHeader* const next = slot->next;
        const std::size_t accounted = slot->accounted;
        std::size_t dirty_end = slot->dirty_end;
        const auto bytes = SlotGeometry::slot_bytes(cls);
#if defined(__linux__)
        if (::madvise(static_cast<void*>(slot), bytes, MADV_DONTNEED) != 0) return false;
        dirty_end = 0;
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__)
        (void)::madvise(static_cast<void*>(slot), bytes, MADV_FREE);
#else
        (void)::VirtualAlloc(static_cast<void*>(slot), bytes, MEM_RESET, PAGE_READWRITE);
#endif
        bare.entries[bare.count++] = BareSlot{slot, dirty_end};
        *link = next;
        --state.count[cls];
        state.free_dirty -= accounted;
        return true;
    }

    // Linux reads the pages back as zero; elsewhere their content is unspecified and dirty_end stays.
    static void discard(State& state, SlotHeader* slot) noexcept {
        const auto page = page_size();
        const auto bytes = SlotGeometry::slot_bytes(slot->cls);
        if (bytes < 2 * page) return;
        char* const from = reinterpret_cast<char*>(slot) + page;
        const auto length = bytes - page;
        const auto clean_from = page - SlotGeometry::header_bytes;
        if (slot->dirty_end <= clean_from) return;
#if defined(__linux__)
        if (::madvise(from, length, MADV_DONTNEED) != 0) return;
        slot->dirty_end = clean_from;
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__)
        (void)::madvise(from, length, MADV_FREE);
#else
        (void)::VirtualAlloc(from, length, MEM_RESET, PAGE_READWRITE);
#endif
        // Only the header page still counts.
        if (slot->accounted > page) {
            state.free_dirty -= slot->accounted - page;
            slot->accounted = static_cast<std::uint32_t>(page);
        }
    }

    static void poison([[maybe_unused]] SlotHeader* slot) noexcept {
#if defined(XBUFFER_DETAIL_SLOT_ASAN)
        ASAN_POISON_MEMORY_REGION(slot->payload(), SlotGeometry::payload_bytes(slot->cls));
#endif
    }
    static void unpoison([[maybe_unused]] SlotHeader* slot) noexcept {
#if defined(XBUFFER_DETAIL_SLOT_ASAN)
        ASAN_UNPOISON_MEMORY_REGION(slot->payload(), SlotGeometry::payload_bytes(slot->cls));
#endif
    }
};

// Clears [p, p + n) by discarding the whole pages inside it. False, nothing changed, where
// pages cannot be discarded that way: the caller clears.
inline bool discard_retired_pages(void* p, std::size_t n) noexcept {
#if defined(__linux__) && XBUFFER_RETIRE_DISCARD_BYTES
    if (n < XBUFFER_RETIRE_DISCARD_BYTES) return false;
    const std::size_t page = SlotSlab::page_size();
    const auto a = reinterpret_cast<std::uintptr_t>(p);
    const auto lo = (a + page - 1) & ~std::uintptr_t(page - 1);
    const auto hi = (a + n) & ~std::uintptr_t(page - 1);
    if (hi <= lo || ::madvise(reinterpret_cast<void*>(lo), hi - lo, MADV_DONTNEED) != 0) return false;
    std::memset(p, 0, lo - a);
    std::memset(reinterpret_cast<void*>(hi), 0, a + n - hi);
    return true;
#else
    (void)p; (void)n;
    return false;
#endif
}

// Makes the pages resident and writable without changing a byte (Linux 5.14+). False where
// unavailable.
#if defined(__linux__) && !defined(MADV_POPULATE_WRITE)
#define MADV_POPULATE_WRITE 23
#endif
inline bool populate_write_pages(void* p, std::size_t n) noexcept {
#if defined(__linux__)
    if (p == nullptr || n == 0) return false;
    const std::size_t page = SlotSlab::page_size();
    const auto a = reinterpret_cast<std::uintptr_t>(p);
    const auto lo = a & ~std::uintptr_t(page - 1);
    const auto hi = (a + n + page - 1) & ~std::uintptr_t(page - 1);
    return ::madvise(reinterpret_cast<void*>(lo), hi - lo, MADV_POPULATE_WRITE) == 0;
#else
    (void)p; (void)n;
    return false;
#endif
}

// The part of a split buffer in a window (XBufferCore::open_window): host header, then payload.
struct SplitWindow {
    static constexpr std::size_t header_bytes = SlotGeometry::header_bytes;
    static constexpr std::size_t least_step = std::size_t(256) * 1024;
    char* region{nullptr};
    std::size_t bytes{0};    // a power of two
    std::size_t enabled{0};  // readable and writable, from the region's start

    char* payload() const noexcept { return region + header_bytes; }
    std::size_t capacity() const noexcept { return bytes - header_bytes; }
    std::size_t accessible() const noexcept { return enabled - header_bytes; }

    // Payload bytes [0, need) are usable. False when the system refuses.
    bool reach(std::size_t need) noexcept {
        need += header_bytes;
        if (need <= enabled) return true;
        if (need > bytes) return false;
        std::size_t target = enabled > bytes / 2 ? bytes : enabled * 2;
        if (target < least_step) target = least_step;
        if (target < need) target = need;
        const std::size_t page = SlotSlab::page_size();
        target = (target + page - 1) & ~(page - 1);
        if (!SlotRanges::enable(region + enabled, target - enabled)) {
            target = (need + page - 1) & ~(page - 1);
            if (!SlotRanges::enable(region + enabled, target - enabled)) return false;
        }
        enabled = target;
        return true;
    }
    void clear(std::size_t from, std::size_t to) noexcept {
        if (to > from) std::memset(payload() + from, 0, to - from);
    }
    void poison([[maybe_unused]] bool on) const noexcept {
#if defined(XBUFFER_DETAIL_SLOT_ASAN)
        if (on) ASAN_POISON_MEMORY_REGION(region, enabled);
        else ASAN_UNPOISON_MEMORY_REGION(region, enabled);
#endif
    }
};

// Windows of the smallest size come from the few a thread keeps, larger ones from SlotRanges.
class SplitWindows {
public:
    static constexpr std::size_t least = SlotRanges::unit;
    // A kept window is zeroed up to here; past it its pages go back to the system.
    static constexpr std::size_t keep_written = std::size_t(256) * 1024;

    // A window after `after` that ends at most `reach` bytes past `origin`, its first `need` payload
    // bytes usable. `last`: no larger one will follow it.
    static bool take(SplitWindow& out, const char* origin, const char* after, std::size_t bytes, std::size_t need,
                     std::size_t reach, bool last, void* owner) noexcept {
        const auto fits = [&](const char* region) noexcept {
            const auto at = reinterpret_cast<std::uintptr_t>(region), base = reinterpret_cast<std::uintptr_t>(origin);
            return at > reinterpret_cast<std::uintptr_t>(after) && at + bytes - base <= reach;
        };
        SplitWindow window;
        if (bytes == least && available()) window = local().take(fits);
        if (!window.region) {
            window.region = SlotRanges::take_window(after, bytes, last && bytes > least);
            if (!window.region) return false;
            window.bytes = bytes;
            window.enabled = 0;
            if (!fits(window.region) || !OwnerMap::reachable(window.region, bytes)) {
                release(window);
                return false;
            }
        }
        if (!window.reach(need)) {
            release(window);
            return false;
        }
        OwnerMap::set(window.region, bytes, static_cast<std::uint8_t>(OwnerMap::slot_bit | slot_log2(bytes)));
        OwnerMap::owner_word(window.payload()) = owner;
        out = window;
        return true;
    }

    // Payload bytes [0, head) and [from, to) were written.
    static void give(SplitWindow& window, std::size_t head, std::size_t from, std::size_t to) noexcept {
        OwnerMap::set(window.region, window.bytes, 0);
        const bool few = head + (to - from) <= keep_written;
        if (window.bytes == least && available() && (few || discard_retired_pages(window.payload(), to))) {
            OwnerMap::owner_word(window.payload()) = nullptr;
            if (few) {
                window.clear(0, head);
                window.clear(from, to);
            }
            local().keep(window);
            window = SplitWindow{};
            return;
        }
        release(window);
    }

    // The windows every thread keeps go back. False: there were none.
    static bool reclaim() noexcept {
        auto& all = registry();
        std::lock_guard<std::mutex> lock(all.mutex);
        bool any = false;
        for (Cache* cache = all.first; cache; cache = cache->next) any |= cache->drop();
        return any;
    }

private:
    // One thread's idle windows. A word holds a region (a multiple of `least`) and how much of it is
    // enabled, in units of 4 KiB. Other threads take them only through reclaim().
    struct Cache {
        static constexpr std::size_t room = 4, step = 4096;
        static_assert(least / step < least);
        std::atomic<std::uintptr_t> idle[room] = {};
        std::size_t oldest = 0;
        Cache* next = nullptr;
        Cache* prev = nullptr;

        Cache() noexcept {
            auto& all = registry();
            std::lock_guard<std::mutex> lock(all.mutex);
            next = all.first;
            if (next) next->prev = this;
            all.first = this;
        }
        ~Cache() {
            available() = false;
            {
                auto& all = registry();
                std::lock_guard<std::mutex> lock(all.mutex);
                (prev ? prev->next : all.first) = next;
                if (next) next->prev = prev;
            }
            drop();
        }
        Cache(const Cache&) = delete;
        Cache& operator=(const Cache&) = delete;

        static SplitWindow unpack(std::uintptr_t word) noexcept {
            SplitWindow window;
            window.region = reinterpret_cast<char*>(word & ~(std::uintptr_t(least) - 1u));
            window.bytes = least;
            window.enabled = static_cast<std::size_t>(word & (least - 1u)) * step;
            return window;
        }
        template <class Fits>
        SplitWindow take(const Fits& fits) noexcept {
            for (auto& word : idle) {
                const std::uintptr_t seen = word.load(std::memory_order_relaxed);
                if (seen == 0 || !fits(unpack(seen).region)) continue;
                if (const std::uintptr_t got = word.exchange(0, std::memory_order_acquire)) {
                    const SplitWindow window = unpack(got);
                    window.poison(false);
                    return window;
                }
            }
            return {};
        }
        void keep(const SplitWindow& window) noexcept {
            window.poison(true);
            const auto word = reinterpret_cast<std::uintptr_t>(window.region) | window.enabled / step;
            for (auto& place : idle) {
                if (place.load(std::memory_order_relaxed) != 0) continue;
                place.store(word, std::memory_order_release);
                return;
            }
            give_up(idle[oldest].exchange(word, std::memory_order_acq_rel));
            oldest = (oldest + 1u) % room;
        }
        bool drop() noexcept {
            bool any = false;
            for (auto& word : idle) any |= give_up(word.exchange(0, std::memory_order_acquire));
            return any;
        }
        static bool give_up(std::uintptr_t word) noexcept {
            if (word == 0) return false;
            SplitWindow window = unpack(word);
            window.poison(false);
            release(window);
            return true;
        }
    };
    struct Registry {
        std::mutex mutex;
        Cache* first = nullptr;
    };
    static Registry& registry() noexcept {
        alignas(Registry) static unsigned char storage[sizeof(Registry)];
        static Registry* all = ::new (static_cast<void*>(storage)) Registry;
        return *all;
    }
    // Outlives the cache, as SlotSlab's.
    static bool& available() noexcept {
#if XBUFFER_THREAD_CACHES
        static thread_local bool active = true;
#else
        static bool active = false;
#endif
        return active;
    }
    static Cache& local() noexcept {
        static thread_local Cache cache;
        return cache;
    }
    static void release(SplitWindow& window) noexcept {
        SlotRanges::give_window(window.region, window.bytes);
        window = SplitWindow{};
    }
};
} // namespace detail
} // namespace xbuffer
