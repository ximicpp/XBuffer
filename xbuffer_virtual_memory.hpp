#pragma once

#include "xbuffer_config.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <exception>
#include <stdexcept>
#include <utility>
#include <vector>

#if defined(_WIN32)
// <windows.h> comes from xbuffer_config.hpp.
#elif defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__)
#  include <sys/mman.h>
#  include <unistd.h>
#else
#  error "XBuffer virtual memory storage requires Windows, Linux, macOS, FreeBSD, or OpenBSD"
#endif

#include "xbuffer_error.hpp"
#include "xbuffer_slot_storage.hpp"

namespace xbuffer {
namespace detail {

// Deterministic, thread-local, one-shot failure injection. Enable is consumed
// only when additional pages are required; Prepare precedes logical publication.
// Reserve also models taking a slot (slot storage has no other OS step).
enum class VmOperation : std::uint8_t { Reserve, Enable, Prepare, Reclaim, Protect };

inline thread_local unsigned vm_pending_failures = 0;
// Set once any thread arms a failure: until then consume_vm_failure reads no
// thread-local storage (a call through the TLV descriptor on Apple targets).
inline std::atomic<bool> vm_failure_injection_used{false};

inline unsigned vm_operation_bit(VmOperation operation) noexcept {
    switch (operation) {
        case VmOperation::Reserve: return 1u;
        case VmOperation::Enable: return 2u;
        case VmOperation::Prepare: return 4u;
        case VmOperation::Reclaim: return 8u;
        case VmOperation::Protect: return 16u;
    }
    return 0;
}

inline void fail_next_vm_operation(VmOperation operation) noexcept {
    vm_failure_injection_used.store(true, std::memory_order_relaxed);
    vm_pending_failures |= vm_operation_bit(operation);
}

inline void clear_vm_failures() noexcept { vm_pending_failures = 0; }

inline bool consume_vm_failure(VmOperation operation) noexcept {
    if (!vm_failure_injection_used.load(std::memory_order_relaxed)) return false;
    const unsigned bit = vm_operation_bit(operation);
    const bool fail = (vm_pending_failures & bit) != 0;
    vm_pending_failures &= ~bit;
    return fail;
}

inline bool checked_vm_round_up(std::size_t bytes, std::size_t alignment,
                                std::size_t& rounded) noexcept {
    if (alignment == 0) return false;
    const std::size_t remainder = bytes % alignment;
    const std::size_t extra = remainder == 0 ? 0 : alignment - remainder;
    if (bytes > (std::numeric_limits<std::size_t>::max)() - extra) return false;
    rounded = bytes + extra;
    return true;
}

// A VM region starts with the 64-byte host header (SlotGeometry::header_bytes),
// and the payload follows it. Payload bytes that whole pages from the region
// start cover once `bytes` of payload are: round_up(64 + bytes, page) - 64.
inline bool checked_vm_payload_round_up(std::size_t bytes, std::size_t page,
                                        std::size_t& payload) noexcept {
    constexpr std::size_t header = SlotGeometry::header_bytes;
    std::size_t region = 0;
    if (bytes > (std::numeric_limits<std::size_t>::max)() - header ||
        !checked_vm_round_up(bytes + header, page, region)) return false;
    payload = region - header;
    return true;
}

enum class VmReclaimStatus : std::uint8_t {
    NoOp,
    Reclaimed,
    DiscardedButAccessible,
    Failed
};

// Byte counts describe completed OS operations, not an RSS measurement. A
// failed operation may still have discarded some unused pages. Live bytes,
// logical size, and the reservation are preserved in every result.
struct VmReclaimResult {
    VmReclaimStatus status{VmReclaimStatus::NoOp};
    std::size_t attempted_bytes{0};
    std::size_t discarded_bytes{0};
    std::size_t inaccessible_bytes{0};

    bool complete() const noexcept {
        return status == VmReclaimStatus::NoOp || status == VmReclaimStatus::Reclaimed;
    }
};

class VirtualMemoryStorage;

// An empty handle does not allocate. An explicitly constructed pool owns a
// bounded shared cache; live storage keeps that state alive independently of
// the caller's handle. Budgets apply only to idle mappings, never live owners.
class VmStoragePool {
public:
    struct Limits {
        std::size_t max_cached_blocks;
        std::size_t max_reserved_bytes;
        std::size_t max_accessible_bytes;
        // Per mapping, including the host page. Zero disables caching.
        std::size_t max_idle_pages = (std::numeric_limits<std::size_t>::max)();
        // Includes the granule padding omitted by max_reserved_bytes.
        std::size_t max_mapped_bytes = (std::numeric_limits<std::size_t>::max)();
    };
    struct Stats {
        std::size_t cached_blocks{0};
        std::size_t cached_reserved_bytes{0};
        std::size_t cached_accessible_bytes{0};
        std::uint64_t hits{0};
        std::uint64_t misses{0};
        std::size_t cached_mapped_bytes{0};
    };

    VmStoragePool() noexcept = default;
    explicit VmStoragePool(Limits limits);
    bool enabled() const noexcept { return static_cast<bool>(state_); }
    Stats stats() const noexcept;
    void clear() const noexcept;

private:
    struct State;
    std::shared_ptr<State> state_;
    friend class VirtualMemoryStorage;
};

// OS storage. A region starts with a 64-byte host header laid out as a slot's
// (SlotHeader); its last word names the owner (host_owner) and the payload follows on
// the same page. The header is never copied, emitted or exposed by data()/size().
// Accessible means read/write page permissions, not residency or fault-free future
// allocation.
class VirtualMemoryStorage {
    friend struct StableCache;
    friend struct VmStoragePool::State;
public:
    // Bytes before every payload: the host header. A VM owner's accessible
    // and reserved bytes count from the payload, so they are whole pages
    // minus this header.
    static constexpr std::size_t host_header = SlotGeometry::header_bytes;
    VirtualMemoryStorage() noexcept = default;

    VirtualMemoryStorage(std::size_t logical_bytes, std::size_t maximum_capacity)
        : VirtualMemoryStorage(logical_bytes, maximum_capacity, VmStoragePool{}) {}

    VirtualMemoryStorage(std::size_t logical_bytes, std::size_t maximum_capacity,
                         const VmStoragePool& pool)
        : VirtualMemoryStorage(logical_bytes, maximum_capacity, pool, false) {}

private:
    // Only a fresh copied load exposing the entire reservation can combine
    // reservation and page enabling. Pooled owners retain their normal path.
    VirtualMemoryStorage(std::size_t logical_bytes, std::size_t maximum_capacity,
                         const VmStoragePool& pool, bool full_copy) {
        XBUFFER_VREQUIRE(reserve_v(logical_bytes, maximum_capacity, pool, full_copy));
    }

    // The constructor's work on an empty owner. *_v functions report failure
    // as detail::vstatus (throw with exceptions, else return false with the
    // failure recorded). A failed reserve_v leaves an owner its destructor
    // releases.
    vstatus reserve_v(std::size_t logical_bytes, std::size_t maximum_capacity,
                      const VmStoragePool& pool, [[maybe_unused]] bool full_copy) {
        if (logical_bytes > maximum_capacity) {
            XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument,
                              "VM initial length exceeds maximum capacity");
        }
        if (maximum_capacity > static_cast<std::size_t>(
                (std::numeric_limits<std::ptrdiff_t>::max)())) {
            XBUFFER_VFAIL_STD(std::length_error, XErrc::length_error,
                              "VM capacity exceeds pointer difference range");
        }
        XBUFFER_VTRY(query_page_geometry());
        std::size_t reserved = 0;
        if ((maximum_capacity != 0 && !checked_vm_payload_round_up(maximum_capacity, page_size_, reserved)) ||
            reserved > static_cast<std::size_t>(
                (std::numeric_limits<std::ptrdiff_t>::max)()) - host_header) {
            XBUFFER_VFAIL_STD(std::length_error, XErrc::length_error, "VM reservation page rounding overflows");
        }
        maximum_capacity_ = maximum_capacity;
        if (reserved == 0) return vok();
        // This failure models acquisition, including a cache hit. It is checked
        // before removing an idle owner, so a rejected acquisition keeps the cache.
        if (consume_vm_failure(VmOperation::Reserve)) XBUFFER_VFAIL_BAD_ALLOC();
        pool_ = pool;
        if (!acquire_from_pool()) {
            // Owner lookup: the region starts at a 2^k boundary, k = max(22,
            // ceil(log2 maximum)), and the mapping covers whole 4 MiB
            // granules, so OwnerMap finds the payload (64 bytes past the
            // boundary, as for a slot) from any payload byte and no other
            // mapping shares a granule. A maximum of exactly 2^k (for example
            // 64 MiB) keeps 2^k: page rounding takes one granule past it,
            // mapped with the same entry, and no payload byte reaches past
            // region + 64 + 2^k.
            const std::size_t region_bytes = reserved + host_header;
            const std::size_t span =
                (region_bytes + OwnerMap::granule_bytes - 1) & ~(OwnerMap::granule_bytes - 1);
            if (span < region_bytes)
                XBUFFER_VFAIL_STD(std::length_error, XErrc::length_error, "VM reservation page rounding overflows");
            std::size_t shift = slot_log2(maximum_capacity);
            if (shift < OwnerMap::granule_shift) shift = OwnerMap::granule_shift;
            if (shift >= OwnerMap::address_bits || !OwnerMap::ready()) XBUFFER_VFAIL_BAD_ALLOC();
            const std::size_t align = std::size_t(1) << shift;
            if (span > (std::numeric_limits<std::size_t>::max)() - align) XBUFFER_VFAIL_BAD_ALLOC();
            // Enabling the header page (or, for a full copy, every page) is
            // this owner's first Enable.
            if (consume_vm_failure(VmOperation::Enable)) XBUFFER_VFAIL_BAD_ALLOC();
#if defined(_WIN32)
            // Only commit the first page (host header and start of payload).
            auto* region = reserve_region(span, align);
            if (!region) XBUFFER_VFAIL_BAD_ALLOC();
            if (!OwnerMap::prepare(region, span) ||
                !::VirtualAlloc(region, page_size_, MEM_COMMIT, PAGE_READWRITE)) {
                ::VirtualFree(region, 0, MEM_RELEASE);
                XBUFFER_VFAIL_BAD_ALLOC();
            }
            base_ = region + host_header;
            accessible_bytes_ = page_size_ - host_header;
#else
            // Over-map PROT_NONE, then trim both ends.
            const std::size_t total = span + align;
            void* raw = ::mmap(nullptr, total, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (raw == MAP_FAILED) XBUFFER_VFAIL_BAD_ALLOC();
            const auto start = reinterpret_cast<std::uintptr_t>(raw);
            const auto aligned = (start + align - 1) & ~std::uintptr_t(align - 1);
            if (aligned != start) ::munmap(raw, aligned - start);
            if (start + total != aligned + span)
                ::munmap(reinterpret_cast<void*>(aligned + span), start + total - (aligned + span));
            char* region = reinterpret_cast<char*>(aligned);
            // The first page is always read/write: it holds the host header.
            const std::size_t enabled = full_copy ? region_bytes : page_size_;
            if (!OwnerMap::prepare(region, span) ||
                ::mprotect(region, enabled, PROT_READ | PROT_WRITE) != 0) {
                ::munmap(region, span);
                XBUFFER_VFAIL_BAD_ALLOC();
            }
            base_ = region + host_header;
            accessible_bytes_ = enabled - host_header;
#endif
            mapped_bytes_ = span;
            OwnerMap::set(region, span, static_cast<std::uint8_t>(OwnerMap::slot_bit | shift));
            reserved_bytes_ = reserved;
        }
        set_host_owner(nullptr);
        // Return the mapping before reporting failure. A throwing
        // constructor skips this destructor and create_v callers may
        // retry with the same (now empty) destination.
        if (!grow_to(logical_bytes)) {
            *this = VirtualMemoryStorage{};
            XBUFFER_VFAIL_BAD_ALLOC();
        }
        return vok();
    }

public:
    // The public constructor into an empty owner.
    static vstatus create_v(VirtualMemoryStorage& owner, std::size_t logical_bytes,
                            std::size_t maximum_capacity, const VmStoragePool& pool = {}) {
        return owner.reserve_v(logical_bytes, maximum_capacity, pool, false);
    }

    // Internal fresh-owner load path. A complete copy initializes every logical
    // byte; normal growth (including reused pages after shrink) still zeroes.
    static VirtualMemoryStorage from_bytes(const char* bytes, std::size_t length,
                                           std::size_t maximum_capacity) {
        return from_bytes(bytes, length, maximum_capacity, VmStoragePool{});
    }

    // With `at`, `bytes` fill [at, length) and the caller writes [0, at).
    static VirtualMemoryStorage from_bytes(const char* bytes, std::size_t length,
                                           std::size_t maximum_capacity,
                                           const VmStoragePool& pool, std::size_t at = 0) {
        VirtualMemoryStorage owner;
        XBUFFER_VREQUIRE(from_bytes_v(owner, bytes, length, maximum_capacity, pool, at));
        return owner;
    }
    // from_bytes into an empty owner.
    static vstatus from_bytes_v(VirtualMemoryStorage& owner, const char* bytes, std::size_t length,
                                std::size_t maximum_capacity,
                                const VmStoragePool& pool, std::size_t at = 0) {
        if (length > maximum_capacity || at > length) {
            XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument,
                              "VM input length exceeds maximum capacity");
        }
        if (length != at && bytes == nullptr) {
            XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument, "VM input is null");
        }
        XBUFFER_VTRY(owner.reserve_v(0, maximum_capacity, pool,
            length != 0 && length == maximum_capacity && !pool.enabled()));
        return owner.assign_bytes_v(bytes, length, at);
    }

    // Sparse load: `stored` holds the concatenated extents; extent i is {u32
    // offset, u32 bytes} at extents + 8*i (unaligned), ascending, validated by
    // the caller to tile [0, length) with gaps, which read as zero ([0, first
    // offset) included).
    static VirtualMemoryStorage from_extents(const char* stored, const void* extents,
                                             std::size_t count, std::size_t length,
                                             std::size_t maximum_capacity,
                                             const VmStoragePool& pool = {}) {
        VirtualMemoryStorage owner;
        XBUFFER_VREQUIRE(from_extents_v(owner, stored, extents, count, length, maximum_capacity, pool));
        return owner;
    }
    // from_extents into an empty owner.
    static vstatus from_extents_v(VirtualMemoryStorage& owner, const char* stored, const void* extents,
                                  std::size_t count, std::size_t length,
                                  std::size_t maximum_capacity,
                                  const VmStoragePool& pool = {}) {
        if (length > maximum_capacity) {
            XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument,
                              "VM input length exceeds maximum capacity");
        }
        XBUFFER_VTRY(owner.reserve_v(0, maximum_capacity, pool, false));
        return owner.assign_extents_v(stored, extents, count, length);
    }

    // Slot owner: an empty owner on a slot of class `cls` with
    // accessible_bytes() capacity; maximum_capacity may exceed it only for a
    // movable owner (growth past the slot is the caller's relocation). No OS
    // step, so it never fails to grow inside the slot except by failure
    // injection.
    static VirtualMemoryStorage for_slot(std::size_t cls, std::size_t maximum_capacity, bool movable) {
        VirtualMemoryStorage owner;
        XBUFFER_VREQUIRE(for_slot_v(owner, cls, maximum_capacity, movable));
        return owner;
    }
    // for_slot into an empty owner.
    static vstatus for_slot_v(VirtualMemoryStorage& owner, std::size_t cls, std::size_t maximum_capacity,
                              bool movable) {
        if (cls >= SlotGeometry::classes)
            XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument, "slot class out of range");
        if (!movable && maximum_capacity > SlotGeometry::payload_bytes(cls))
            XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument,
                              "pinned slot smaller than maximum capacity");
        if (!owner.take_slot(cls, maximum_capacity, movable)) XBUFFER_VFAIL_BAD_ALLOC();
        return vok();
    }
    // for_slot_v without reporting: false (nothing changed) when no slot of
    // class `cls` is available. The owner must be empty; the class valid.
    bool take_slot(std::size_t cls, std::size_t maximum_capacity, bool movable) noexcept {
        if (consume_vm_failure(VmOperation::Reserve)) return false;
        SlotHeader* slot = SlotSlab::acquire(cls);
        if (!slot) return false;
        VirtualMemoryStorage& owner = *this;
        owner.base_ = slot->payload();
        owner.reserved_bytes_ = SlotGeometry::slot_bytes(cls);
        owner.accessible_bytes_ = SlotGeometry::payload_bytes(cls);
        owner.maximum_capacity_ = maximum_capacity;
        owner.zero_from_ = slot->dirty_end;
        owner.page_size_ = owner.reservation_granularity_ = SlotSlab::page_size();
        owner.slot_class_ = static_cast<std::uint8_t>(cls);
        owner.movable_ = movable;
        if (movable) {
            const std::size_t reach = owner.reservation_limit();
            owner.stay_end_ = static_cast<std::uint32_t>(reach / 2);
        }
        owner.set_host_owner(nullptr);
        return true;
    }

    // Fresh dense load directly into a slot of class `cls` on an empty owner:
    // combines take_slot + assign_bytes + owner publication without a temporary
    // VirtualMemoryStorage or move. Checks both Reserve and Prepare injection.
    XBUFFER_DETAIL_INLINE bool take_slot_copy(std::size_t cls, std::size_t maximum_capacity, bool movable,
                                              const char* bytes, std::size_t length, void* host_owner) noexcept {
        if (consume_vm_failure(VmOperation::Reserve)) XBUFFER_DETAIL_UNLIKELY return false;
        SlotHeader* slot = SlotSlab::acquire(cls);
        if (!slot) XBUFFER_DETAIL_UNLIKELY return false;
        if (consume_vm_failure(VmOperation::Prepare)) XBUFFER_DETAIL_UNLIKELY {
            SlotSlab::release(slot);
            return false;
        }
        char* const payload = slot->payload();
        const std::size_t accessible = SlotGeometry::payload_bytes(cls);
        base_ = payload;
        logical_bytes_ = length;
        reserved_bytes_ = SlotGeometry::slot_bytes(cls);
        maximum_capacity_ = maximum_capacity;
        accessible_bytes_ = accessible;
        zero_from_ = slot->dirty_end < length ? length : slot->dirty_end;
        page_size_ = reservation_granularity_ = SlotSlab::page_size();
        slot_class_ = static_cast<std::uint8_t>(cls);
        movable_ = movable;
        if (movable) {
            const std::size_t reach = accessible < maximum_capacity ? accessible : maximum_capacity;
            stay_end_ = static_cast<std::uint32_t>(reach / 2);
        }
        slot->owner = host_owner;
        std::memcpy(payload, bytes, length);
        return true;
    }

    // The largest logical length this owner reaches without moving: a
    // slot's payload, or a VM owner's reservation (at most the maximum).
    std::size_t reservation_limit() const noexcept {
        const std::size_t limit = is_slot() ? accessible_bytes_ : reserved_bytes_;
        return limit < maximum_capacity_ ? limit : maximum_capacity_;
    }
    // The used length up to which a pin scope may open without moving
    // first: half of a movable slot's reach (reservation_limit), and no
    // bound for storage whose address stays put. Set when a slot is taken.
    std::uint32_t stay_end() const noexcept { return stay_end_; }
    // A movable slot's stay bound: half its reach (`bound`), or none (a
    // fitted buffer, which never moves at a pin scope's entry).
    void set_stay_bound(bool bound) noexcept {
        if (!is_slot() || !movable_) return;
        stay_end_ = bound ? static_cast<std::uint32_t>(reservation_limit() / 2) : no_stay_bound;
    }
    // A relocating buffer's VM owner: its maximum becomes `maximum`, above
    // its reservation. Growth stops at the reservation (reservation_limit);
    // past it the buffer moves. Only for an owner without a pool.
    void raise_maximum(std::size_t maximum) noexcept {
        if (!is_slot() && !pool_.enabled() && maximum > maximum_capacity_) maximum_capacity_ = maximum;
    }
    // XBufferCore::set_maximum_capacity: the maximum becomes `maximum` (at
    // least the logical length; an owner without a pool). A movable slot's
    // stay bound follows its new reach.
    void set_maximum(std::size_t maximum) noexcept {
        maximum_capacity_ = maximum;
        if (is_slot() && movable_ && stay_end_ != no_stay_bound) {
            const std::size_t reach = accessible_bytes_ < maximum ? accessible_bytes_ : maximum;
            stay_end_ = static_cast<std::uint32_t>(reach / 2);
        }
    }

    // In-place reload: `length` bytes replace the content, keeping the
    // reservation, accessible pages and payload address. Old bytes past
    // `length` stay below zero_from_, so later growth zeroes them. A
    // failure leaves the old bytes and length. `at` as in from_bytes.
    void assign_bytes(const char* bytes, std::size_t length, std::size_t at = 0) {
        XBUFFER_VREQUIRE(assign_bytes_v(bytes, length, at));
    }
    vstatus assign_bytes_v(const char* bytes, std::size_t length, std::size_t at = 0) {
        if (length > maximum_capacity_ || at > length) {
            XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument,
                              "VM input length exceeds maximum capacity");
        }
        if (length != at && bytes == nullptr) {
            XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument, "VM input is null");
        }
        if (length == 0) { logical_bytes_ = 0; return vok(); }
        if (!base_ || !enable_prefix(length) || consume_vm_failure(VmOperation::Prepare)) {
            XBUFFER_VFAIL_BAD_ALLOC();
        }
        if (length != at) std::memcpy(base_ + at, bytes, length - at);
        logical_bytes_ = length;
        if (zero_from_ < length) zero_from_ = length;
        return vok();
    }

    // assign_bytes for a length that the accessible prefix already holds
    // (can_assign_in_place): no permission change, so the only failure left
    // is the injected Prepare failure, reported as false with nothing changed.
    bool can_assign_in_place(std::size_t length) const noexcept {
        return base_ != nullptr && length != 0 && length <= accessible_bytes_ && length <= maximum_capacity_;
    }
    // can_assign_in_place for a length known not to be 0: without storage
    // the accessible prefix is 0.
    bool holds_in_place(std::size_t length) const noexcept {
        return length <= accessible_bytes_ && length <= maximum_capacity_;
    }
    bool assign_in_place(const char* bytes, std::size_t length, std::size_t at) noexcept {
        if (consume_vm_failure(VmOperation::Prepare)) return false;
        std::memcpy(base_ + at, bytes, length - at);
        logical_bytes_ = length;
        if (zero_from_ < length) zero_from_ = length;
        return true;
    }

    // assign_in_place of the first `length` bytes (length <= size()), the
    // logical length kept (a clone into a buffer of the same size).
    bool overwrite_in_place(const char* bytes, std::size_t length) noexcept {
        if (consume_vm_failure(VmOperation::Prepare)) return false;
        std::memcpy(base_, bytes, length);
        return true;
    }

    // In-place form of from_extents (same extent contract). Gap bytes are
    // cleared wherever the old content may have left them dirty.
    void assign_extents(const char* stored, const void* extents, std::size_t count,
                        std::size_t length) {
        XBUFFER_VREQUIRE(assign_extents_v(stored, extents, count, length));
    }
    vstatus assign_extents_v(const char* stored, const void* extents, std::size_t count,
                             std::size_t length) {
        if (length > maximum_capacity_) {
            XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument,
                              "VM input length exceeds maximum capacity");
        }
        if (length == 0) { logical_bytes_ = 0; return vok(); }
        if (!base_ || !enable_prefix(length) || consume_vm_failure(VmOperation::Prepare)) {
            XBUFFER_VFAIL_BAD_ALLOC();
        }
        std::size_t cursor = 0;
        auto clear = [&](std::size_t begin, std::size_t end) {
            const auto dirty = (std::min)(end, zero_from_);
            if (begin < dirty) std::memset(base_ + begin, 0, dirty - begin);
        };
        for (std::size_t i = 0; i < count; ++i) {
            std::uint32_t entry[2];
            std::memcpy(entry, static_cast<const char*>(extents) + i * sizeof(entry), sizeof(entry));
            clear(cursor, entry[0]);
            std::memcpy(base_ + entry[0], stored, entry[1]);
            stored += entry[1];
            cursor = std::size_t(entry[0]) + entry[1];
        }
        clear(cursor, length);
        logical_bytes_ = length;
        if (zero_from_ < length) zero_from_ = length;
        return vok();
    }

    // In-place direct receive: [0, length) becomes the content for a writer
    // that overwrites it, keeping the reservation and address; nothing is
    // cleared. Returns the previous zero_from_ (bytes from there are zero),
    // so a writer skipping ranges clears only below it. A failure leaves the
    // old bytes and length.
    vstatus expose_for_overwrite_v(std::size_t length, std::size_t& clean_from) {
        if (length > maximum_capacity_) {
            XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument,
                              "VM input length exceeds maximum capacity");
        }
        if (!base_ || !enable_prefix(length) || consume_vm_failure(VmOperation::Prepare)) {
            XBUFFER_VFAIL_BAD_ALLOC();
        }
        clean_from = zero_from_;
        logical_bytes_ = length;
        if (zero_from_ < length) zero_from_ = length;
        return vok();
    }

    XBUFFER_DETAIL_INLINE ~VirtualMemoryStorage() {
        if (is_slot()) XBUFFER_DETAIL_LIKELY {
            auto* slot = SlotHeader::from_payload(base_);
            slot->owner = nullptr;
            slot->dirty_end = zero_from_ < accessible_bytes_ ? zero_from_ : accessible_bytes_;
            SlotSlab::release(slot);
            return;
        }
        if (base_ || pool_.state_) release();
    }

    VirtualMemoryStorage(const VirtualMemoryStorage&) = delete;
    VirtualMemoryStorage& operator=(const VirtualMemoryStorage&) = delete;

    VirtualMemoryStorage(VirtualMemoryStorage&& other) noexcept { swap(other); }

    VirtualMemoryStorage& operator=(VirtualMemoryStorage&& other) noexcept {
        if (this != &other) {
            VirtualMemoryStorage old(std::move(other));
            swap(old);
        }
        return *this;
    }

    // Host-only owner slot in the page preceding the payload (null if none).
    void* host_owner() const noexcept {
        return base_ ? *reinterpret_cast<void* const*>(base_ - sizeof(void*)) : nullptr;
    }
    void set_host_owner(void* owner) noexcept {
        if (base_) *reinterpret_cast<void**>(base_ - sizeof(void*)) = owner;
    }
    char* data() noexcept { return base_; }
    const char* data() const noexcept { return base_; }
    std::size_t size() const noexcept { return logical_bytes_; }
    std::size_t logical_bytes() const noexcept { return logical_bytes_; }
    std::size_t capacity() const noexcept { return maximum_capacity_; }
    std::size_t maximum_capacity() const noexcept { return maximum_capacity_; }
    // The pool this storage was acquired through (empty when none).
    const VmStoragePool& pool() const noexcept { return pool_; }
    std::size_t reserved_bytes() const noexcept { return reserved_bytes_; }
    std::size_t mapped_bytes() const noexcept { return mapped_bytes_; }
    // Bytes at or beyond this offset have not been exposed since the OS
    // supplied them; growth below it zeroes what it exposes.
    std::size_t zero_from() const noexcept { return zero_from_; }
    // For a caller that knows every byte in [from, zero_from_) is zero: lowers
    // the watermark (never below the logical length), so later growth does
    // not clear those bytes again.
    void note_zero_from(std::size_t from) noexcept {
        if (from < logical_bytes_) from = logical_bytes_;
        if (from < zero_from_) zero_from_ = from;
    }
    // Only as the owner's last step before release: every reserved byte from
    // `from` is zero. The slot or pooled mapping hands its next owner that
    // watermark, so it clears only [0, from). The one place zero_from_ may
    // drop below logical_bytes_.
    void note_clean_tail_for_release(std::size_t from) noexcept {
        if (from < zero_from_) zero_from_ = from;
    }
    std::size_t accessible_bytes() const noexcept { return accessible_bytes_; }
    std::size_t page_size() const noexcept { return page_size_; }
    bool is_slot() const noexcept { return slot_class_ != no_slot; }
    std::size_t slot_class() const noexcept { return slot_class_; }
    // A movable slot owner may be replaced by a larger owner at explicit points.
    bool movable() const noexcept { return movable_; }
    std::size_t reservation_granularity() const noexcept { return reservation_granularity_; }
    bool empty() const noexcept { return logical_bytes_ == 0; }

    // A failed growth retains all old bytes and the old logical length. Pages
    // enabled before a Prepare failure remain accurately recorded, but are not
    // published to the upper allocator. Only newly exposed bytes are zeroed.
    bool grow_to(std::size_t new_logical_bytes) noexcept {
        if (new_logical_bytes < logical_bytes_ ||
            new_logical_bytes > maximum_capacity_) return false;
        if (new_logical_bytes == logical_bytes_) return true;
        if (!enable_prefix(new_logical_bytes)) return false;
        if (consume_vm_failure(VmOperation::Prepare)) return false;
        // Bytes at or beyond zero_from_ have never been exposed since the OS
        // supplied them (fresh anonymous/committed or replaced pages) and are
        // therefore already zero; only previously exposed bytes are cleared.
        const std::size_t dirty_end = (std::min)(new_logical_bytes,
            (std::max)(zero_from_, logical_bytes_));
        if (dirty_end > logical_bytes_)
            std::memset(base_ + logical_bytes_, 0, dirty_end - logical_bytes_);
        logical_bytes_ = new_logical_bytes;
        if (zero_from_ < new_logical_bytes) zero_from_ = new_logical_bytes;
        return true;
    }

    // Logical shrink keeps the reservation and page permissions. Regrowth
    // zeroes the newly exposed range even when it lies in previously used pages.
    void resize_logical(std::size_t new_logical_bytes) {
        if (new_logical_bytes > maximum_capacity_) {
            XBUFFER_THROW(std::length_error("VM length exceeds maximum capacity"));
        }
        if (new_logical_bytes <= logical_bytes_) {
            logical_bytes_ = new_logical_bytes;
        } else if (!grow_to(new_logical_bytes)) {
            XBUFFER_THROW(std::bad_alloc());
        }
    }

    // Discards only whole pages past the logical end; the partial last page
    // stays accessible and regrowth zeroes every newly exposed byte. No caller
    // may map, unmap or protect an owned address.
    VmReclaimResult reclaim_tail() noexcept { return reclaim_after(logical_bytes_); }
    VmReclaimResult reclaim_after(std::size_t prefix) noexcept {
        if (!base_ || accessible_bytes_ == 0 || is_slot() || accessible_bytes_ + host_header < page_size_) return {};
        std::size_t retained = 0;
        if (prefix < logical_bytes_ || !checked_vm_payload_round_up(prefix, page_size_, retained) ||
            retained > accessible_bytes_) return {VmReclaimStatus::Failed};
        const auto bytes = accessible_bytes_ - retained;
        if (bytes == 0) return {};
        VmReclaimResult result{VmReclaimStatus::Failed, bytes, 0, 0};
        if (consume_vm_failure(VmOperation::Reclaim)) return result;
        char* const tail = base_ + retained;
#if defined(_WIN32)
        if (!::VirtualFree(tail, bytes, MEM_DECOMMIT)) return result;
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__)
        // Darwin's fixed anonymous replacement is atomic with respect to the
        // old mapping (XNU kern_mman.c, MAP_FIXED/VM_FLAGS_OVERWRITE). It creates
        // fresh backing while keeping ownership of the address range. Never
        // unmap first: another thread could claim the resulting address hole.
        // FreeBSD (vm_map_fixed) and OpenBSD (UVM_FLAG_UNMAP) also replace
        // under the map lock; there MADV_DONTNEED keeps the pages' content,
        // so it could not give the zero-filled pages counted on below.
        void* replacement = ::mmap(tail, bytes, PROT_NONE,
            MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        if (replacement == MAP_FAILED) return result;
#else
        // Discard before protection: if protection fails, accessible_bytes_
        // stays exact and the same range remains eligible for a later retry.
        if (::madvise(tail, bytes, MADV_DONTNEED) != 0) return result;
        result.discarded_bytes = bytes;
        if (consume_vm_failure(VmOperation::Protect) ||
            ::mprotect(tail, bytes, PROT_NONE) != 0) {
            result.status = VmReclaimStatus::DiscardedButAccessible;
            return result;
        }
#endif
        accessible_bytes_ = retained;
        // Decommitted/replaced pages return zero-filled when enabled again.
        if (zero_from_ > retained) zero_from_ = retained;
        result.status = VmReclaimStatus::Reclaimed;
        result.discarded_bytes = bytes;
        result.inaccessible_bytes = bytes;
        return result;
    }

    void swap(VirtualMemoryStorage& other) noexcept {
        pool_.state_.swap(other.pool_.state_);
        swap_storage(other);
    }

    friend void swap(VirtualMemoryStorage& lhs, VirtualMemoryStorage& rhs) noexcept {
        lhs.swap(rhs);
    }

private:
    void swap_storage(VirtualMemoryStorage& other) noexcept {
        using std::swap;
        swap(base_, other.base_);
        swap(reserved_bytes_, other.reserved_bytes_);
        swap(mapped_bytes_, other.mapped_bytes_);
        swap(maximum_capacity_, other.maximum_capacity_);
        swap(accessible_bytes_, other.accessible_bytes_);
        swap(logical_bytes_, other.logical_bytes_);
        swap(zero_from_, other.zero_from_);
        swap(page_size_, other.page_size_);
        swap(reservation_granularity_, other.reservation_granularity_);
        swap(slot_class_, other.slot_class_);
        swap(movable_, other.movable_);
        swap(stay_end_, other.stay_end_);
    }

    bool acquire_from_pool() noexcept;
    void release() noexcept;
    // Publish permissions separately from logical bytes. Both initialization
    // paths keep an accurate accessible extent if preparation later fails.
    bool enable_prefix(std::size_t new_logical_bytes) noexcept {
        // A slot or subpage reservation is already open in full.
        if (new_logical_bytes <= accessible_bytes_) return true;
        if (is_slot()) return false;
        std::size_t new_accessible_bytes = 0;
        if (!checked_vm_payload_round_up(new_logical_bytes, page_size_, new_accessible_bytes) ||
            new_accessible_bytes > reserved_bytes_) return false;
        if (new_accessible_bytes > accessible_bytes_) {
            if (consume_vm_failure(VmOperation::Enable)) return false;
            const std::size_t extra = new_accessible_bytes - accessible_bytes_;
#if defined(_WIN32)
            void* committed = ::VirtualAlloc(base_ + accessible_bytes_, extra,
                                             MEM_COMMIT, PAGE_READWRITE);
            if (!committed) return false;
#else
            // This owner keeps a read/write prefix and one PROT_NONE tail, so
            // enabling the prefix crosses no VMAs with different attributes.
            // External changes to this reservation are unsupported; mprotect
            // over several VMAs need not roll back on a later failure.
            if (::mprotect(base_ + accessible_bytes_, extra,
                           PROT_READ | PROT_WRITE) != 0) return false;
#endif
            accessible_bytes_ = new_accessible_bytes;
        }
        return true;
    }
#if defined(_WIN32)
    // The aligned allocator can repeatedly search all earlier alignment
    // gaps. Try one OS-selected range's aligned successor first. This is
    // only an integer hint, never a lease. MEM_RESERVE rejects collisions.
    static char* reserve_region(std::size_t span, std::size_t align) noexcept {
        static thread_local std::uintptr_t next;
        char* p = nullptr;
        if (next && !(next & (align - 1)) && OwnerMap::reachable(reinterpret_cast<void*>(next), span)) {
#if defined(_WIN64)
            if (const auto old = OwnerMap::reuse_hint(next, span, align))
                p = static_cast<char*>(::VirtualAlloc(reinterpret_cast<void*>(old), span, MEM_RESERVE, PAGE_NOACCESS));
#endif
            if (!p)
                p = static_cast<char*>(::VirtualAlloc(reinterpret_cast<void*>(next), span, MEM_RESERVE, PAGE_NOACCESS));
        }
        if (!p) p = static_cast<char*>(reserve_aligned_windows(span, align, MEM_RESERVE, PAGE_NOACCESS));
        if (p) next = (reinterpret_cast<std::uintptr_t>(p) + span + align - 1) & ~(align - 1);
        return p;
    }
#endif
    vstatus query_page_geometry() {
#if defined(_WIN32)
        static const SYSTEM_INFO info = [] {
            SYSTEM_INFO result{};
            ::GetSystemInfo(&result);
            return result;
        }();
        page_size_ = static_cast<std::size_t>(info.dwPageSize);
        reservation_granularity_ = static_cast<std::size_t>(info.dwAllocationGranularity);
#else
        const long page = ::sysconf(_SC_PAGESIZE);
        if (page <= 0) XBUFFER_VFAIL_BAD_ALLOC();
        page_size_ = static_cast<std::size_t>(page);
        reservation_granularity_ = page_size_;
#endif
        if (page_size_ == 0 || reservation_granularity_ == 0) XBUFFER_VFAIL_BAD_ALLOC();
        return vok();
    }

    void release_slot() noexcept {
        auto* slot = SlotHeader::from_payload(base_);
        slot->owner = nullptr;
        // zero_from_ >= logical_bytes_: everything from it on is still zero.
        slot->dirty_end = zero_from_ < accessible_bytes_ ? zero_from_ : accessible_bytes_;
        SlotSlab::release(slot);
        base_ = nullptr;
        reserved_bytes_ = maximum_capacity_ = accessible_bytes_ = logical_bytes_ = 0;
        zero_from_ = 0;
        page_size_ = reservation_granularity_ = 0;
        slot_class_ = no_slot;
        movable_ = false;
        stay_end_ = no_stay_bound;
    }

#if defined(_WIN64)
    // Pack power-of-two ranges in one granule. Subpage slices share
    // pages. Wider ranges commit independently. Each owner's 64 B
    // prefix reserves its last sizeof(void*) bytes for the owner word.
    struct PageRun {
        static constexpr std::size_t span = OwnerMap::granule_bytes;
        static constexpr std::size_t page = 4096;
        static constexpr std::size_t min_shift = 8;  // 256 B to half a granule
        using Count = std::atomic<unsigned>;
        static_assert(2 * sizeof(Count) <= host_header - sizeof(void*));
        char* region = nullptr;
        std::size_t cursor = 0, open = 0, stride = 0;

        static char* aligned(char* p, std::size_t n) noexcept {
            return reinterpret_cast<char*>(reinterpret_cast<std::uintptr_t>(p) & ~(n - 1));
        }
        // One reference per page, including unissued pages. Page zero
        // holds the region count and must stay open until the final drop.
        static void drop_pages(char* head, unsigned count) noexcept {
            if (reinterpret_cast<Count*>(head)->fetch_sub(count, std::memory_order_acq_rel) == count) {
                OwnerMap::set(head, span, 0);
                ::VirtualFree(head, 0, MEM_RELEASE);
            }
        }
        static void release(char* p, std::size_t width, std::size_t opened, unsigned count = 1) noexcept {
            auto* start = aligned(p, page);
            if (width < page) {
                auto& slices = *reinterpret_cast<Count*>(start + sizeof(Count));
                if (slices.fetch_sub(count, std::memory_order_acq_rel) != count) return;
            }
            auto* head = aligned(start, span);
            const auto bytes = (std::max)(page, opened);
            if (start != head) ::VirtualFree(start, bytes, MEM_DECOMMIT);
            else if (bytes > page) ::VirtualFree(start + page, bytes - page, MEM_DECOMMIT);
            // Count the complete range, including pages never opened.
            drop_pages(head, static_cast<unsigned>((std::max)(page, width) / page));
        }
        void clear() noexcept {
            if (!region) return;
            // No new slices will be issued. Return the unused portion of
            // the last page and all remaining page references.
            const auto end = (cursor + page - 1) & ~(page - 1);
            if (end < open) ::VirtualFree(region + end, open - end, MEM_DECOMMIT);
            if (end != cursor)
                release(region + cursor, stride, page, static_cast<unsigned>((end - cursor) / stride));
            if (end < span) drop_pages(region, static_cast<unsigned>((span - end) / page));
            region = nullptr;
        }
        ~PageRun() { clear(); }

        XBUFFER_DETAIL_NOINLINE vstatus take(VirtualMemoryStorage& dst, std::size_t initial,
                                             std::size_t maximum, std::size_t shift) {
            if (consume_vm_failure(VmOperation::Reserve)) XBUFFER_VFAIL_BAD_ALLOC();
            XBUFFER_VTRY(dst.query_page_geometry());
            if (!region) {
                if (consume_vm_failure(VmOperation::Enable)) XBUFFER_VFAIL_BAD_ALLOC();
                auto* fresh = reserve_region(span, span);
                if (!fresh) XBUFFER_VFAIL_BAD_ALLOC();
                if (!OwnerMap::prepare(fresh, span) ||
                    !::VirtualAlloc(fresh, page, MEM_COMMIT, PAGE_READWRITE)) {
                    ::VirtualFree(fresh, 0, MEM_RELEASE);
                    XBUFFER_VFAIL_BAD_ALLOC();
                }
                ::new (fresh) Count(static_cast<unsigned>(span / page));
                OwnerMap::set(fresh, span, static_cast<std::uint8_t>(OwnerMap::slot_bit | shift));
                region = fresh;
                stride = std::size_t(1) << shift;
                cursor = 0;
                open = page;
            } else if (stride > page || cursor == open) {
                // Only densely packed pages can share a commit. For a
                // wider slice the normal grow path opens the rest on demand.
                const auto n = stride > page ? page : (std::min)(open, page * 32);
                if (consume_vm_failure(VmOperation::Enable) ||
                    !::VirtualAlloc(region + cursor, n, MEM_COMMIT, PAGE_READWRITE)) XBUFFER_VFAIL_BAD_ALLOC();
                open = cursor + n;
            }
            if (stride < page && cursor % page == 0)
                ::new (region + cursor + sizeof(Count)) Count(static_cast<unsigned>(page / stride));
            dst.base_ = region + cursor + host_header;
            cursor += stride;
            if (cursor == span) region = nullptr;
            dst.reserved_bytes_ = stride - host_header;
            dst.accessible_bytes_ = (std::min)(page, stride) - host_header;
            dst.maximum_capacity_ = maximum;
            dst.mapped_bytes_ = stride;
            dst.set_host_owner(nullptr);
            if (!dst.grow_to(initial)) {
                dst = {};
                XBUFFER_VFAIL_BAD_ALLOC();
            }
            return vok();
        }
    };
    // After sustained demand, reserve a group of independent Stable
    // ranges with one system call. Unissued ranges hold references too.
    struct RegionRun {
        static constexpr std::size_t width = OwnerMap::granule_bytes;
        static constexpr unsigned threshold = 2 * OwnerMap::members;
        static constexpr std::size_t span = width * OwnerMap::members;
        char* next = nullptr;
        unsigned left = 0;
        unsigned demand = 0;

        static void drop(char* region, unsigned n) noexcept {
            if (OwnerMap::references(region).fetch_sub(static_cast<std::uint8_t>(n),
                                                       std::memory_order_acq_rel) == n)
                ::VirtualFree(PageRun::aligned(region, span), 0, MEM_RELEASE);
        }
        void clear() noexcept {
            if (left) drop(next, left);
            next = nullptr;
            left = demand = 0;
        }
        ~RegionRun() { clear(); }

        XBUFFER_DETAIL_NOINLINE vstatus take(VirtualMemoryStorage& dst, std::size_t initial,
                                              std::size_t maximum) {
            if (consume_vm_failure(VmOperation::Reserve) ||
                consume_vm_failure(VmOperation::Enable)) XBUFFER_VFAIL_BAD_ALLOC();
            XBUFFER_VTRY(dst.query_page_geometry());
            char* p = left ? next : reserve_region(span, span);
            // A fragmented address space may still have one 4 MiB slot.
            // Only an unissued reservation can fall back to a single one.
            if (!p) return VirtualMemoryStorage::create_v(dst, initial, maximum);
            if ((!left && !OwnerMap::prepare(p, span)) ||
                !::VirtualAlloc(p, dst.page_size_, MEM_COMMIT, PAGE_READWRITE)) {
                if (!left) ::VirtualFree(p, 0, MEM_RELEASE);
                XBUFFER_VFAIL_BAD_ALLOC();
            }
            if (!left) {
                OwnerMap::references(p).store(OwnerMap::members, std::memory_order_relaxed);
                left = OwnerMap::members;
            }
            --left;
            next = left ? p + width : nullptr;
            OwnerMap::set(p, width, static_cast<std::uint8_t>(
                OwnerMap::slot_bit | OwnerMap::grouped | OwnerMap::granule_shift));
            dst.base_ = p + host_header;
            dst.accessible_bytes_ = dst.page_size_ - host_header;
            dst.reserved_bytes_ = dst.maximum_capacity_ = maximum;
            dst.mapped_bytes_ = width;
            dst.set_host_owner(nullptr);
            if (!dst.grow_to(initial)) {
                dst = {};
                XBUFFER_VFAIL_BAD_ALLOC();
            }
            return vok();
        }
    };
#endif
    void release_mapping() noexcept {
        if (base_) {
            // No head of this payload is live; clear its granules before the
            // range can be mapped again.
            char* const region = base_ - host_header;
#if defined(_WIN64)
            if (mapped_bytes_ < OwnerMap::granule_bytes) {
                set_host_owner(nullptr);
                PageRun::release(region, mapped_bytes_, accessible_bytes_ + host_header);
            } else if (mapped_bytes_ == RegionRun::width &&
                       (OwnerMap::entry(reinterpret_cast<std::uintptr_t>(region)) & OwnerMap::grouped)) {
                OwnerMap::set(region, mapped_bytes_, 0);
                set_host_owner(nullptr);
                // Decommit only our own prefix. An OS failure can retain
                // these pages until the last member releases the group.
                ::VirtualFree(region, accessible_bytes_ + host_header, MEM_DECOMMIT);
                RegionRun::drop(region, 1);
            } else
#endif
            {
                OwnerMap::set(region, mapped_bytes_, 0);
#if defined(_WIN32)
                ::VirtualFree(region, 0, MEM_RELEASE);
#else
                ::munmap(region, mapped_bytes_);
#endif
            }
        }
        base_ = nullptr;
        reserved_bytes_ = mapped_bytes_ = maximum_capacity_ = accessible_bytes_ = logical_bytes_ = 0;
        zero_from_ = 0;
        page_size_ = reservation_granularity_ = 0;
    }

    // data() and size() first: every access reads them together, and an
    // owner that embeds this storage keeps its own hot fields next to them.
    char* base_{nullptr};
    std::size_t logical_bytes_{0};
    std::size_t reserved_bytes_{0};
    // VM bytes attributable to this owner, including its header. An
    // independent mapping spans whole granules, a shared one charges
    // its fixed slice. Zero for legacy slot storage.
    std::size_t mapped_bytes_{0};
    std::size_t maximum_capacity_{0};
    std::size_t accessible_bytes_{0};
    // Lowest offset from which every reserved byte is known to be OS-zero.
    // Invariant: zero_from_ >= logical_bytes_ while the mapping is owned
    // (note_clean_tail_for_release lowers it only on the way to release).
    std::size_t zero_from_{0};
    std::size_t page_size_{0};
    std::size_t reservation_granularity_{0};
    static constexpr std::uint8_t no_slot = 0xff;
    std::uint8_t slot_class_{no_slot};
    bool movable_{false};
    static constexpr std::uint32_t no_stay_bound = 0xFFFFFFFFu;
    std::uint32_t stay_end_{no_stay_bound};  // see stay_end()
    VmStoragePool pool_;
};

// One hot mapping per thread. Batches of small owners can additionally
// reuse single-granule mappings. The batch budget applies to all
// threads together. No list, locks or allocation on the single-owner path.
struct StableCache {
    VirtualMemoryStorage idle;
    std::uint64_t hits = 0, misses = 0;
    std::size_t last_large = 0;

    static constexpr std::size_t per_batch = 128;
    static constexpr std::size_t byte_budget = 512u << 10;
    // Base budget across all threads in this image: <= 256 MiB accessible
    // and <= 256 GiB mapped in addition to the individual hot entries.
    // Charge each batch for its full potential, even when partly filled.
    // At least one 128 KiB unit per batch. This also bounds metadata.
    static constexpr unsigned max_units = sizeof(void*) == 8 ? 2048 : 0;
    static unsigned units(std::size_t mapped) noexcept {
        return mapped >= 4096 ? 4u : mapped >= 2048 ? 2u : 1u;
    }
    inline static std::atomic<unsigned> allocated{0};
    std::uint64_t next_review = 1024;
    // Eligible returns since trim, offset by the request count at trim
    // and discounted by each batch made available to other threads.
    std::uint64_t returns = 0;
#if defined(_WIN64)
    using Run = VirtualMemoryStorage::PageRun;
    VirtualMemoryStorage::RegionRun regions;
#endif
    // Cached reservations have no shared pool or slot state.
    // Only the base, accessible prefix and zero watermark vary within a batch.
    struct Batch {
        struct Block {
            char* base;
            std::uint32_t open, dirty;
        };
        Batch* previous;
        // Opaque sender identity while offered. Once claimed, a nonzero
        // value tells the last take to release the descriptor charge.
        std::uintptr_t source = 0;
        std::size_t used = 0, bytes = 0;
        std::size_t maximum, reserved, page;
#if defined(_WIN64)
        // SYSTEM_INFO supplies a DWORD. Keep the account bit beside it
        // without changing the descriptor size or the hot count fields.
        DWORD granularity;
        bool borrowed = false;
#else
        std::size_t granularity;
#endif
        std::size_t mapped;
        Block blocks[per_batch];

        // The return path holds references into the cache. A replacement
        // new/delete or new_handler can reenter and trim that very cache.
        // Metadata is optional. Never call a C++ allocation hook for it.
        // Windows malloc can also run the handler under _set_new_mode(1).
        static Batch* create() noexcept {
#if defined(_WIN32)
            static_assert(alignof(Batch) <= MEMORY_ALLOCATION_ALIGNMENT);
            void* p = ::HeapAlloc(::GetProcessHeap(), 0, sizeof(Batch));
#else
            void* p = std::malloc(sizeof(Batch));
#endif
            return p ? ::new (p) Batch : nullptr;
        }
        static void destroy(Batch* p) noexcept {
            std::destroy_at(p);
#if defined(_WIN32)
            ::HeapFree(::GetProcessHeap(), 0, p);
#else
            std::free(p);
#endif
        }

        void take(VirtualMemoryStorage& dst) noexcept {
            const auto b = blocks[--used];
            bytes -= b.open + VirtualMemoryStorage::host_header;
            dst.base_ = b.base;
            dst.mapped_bytes_ = mapped;
            dst.maximum_capacity_ = maximum;
            dst.reserved_bytes_ = reserved;
            dst.page_size_ = page;
            dst.reservation_granularity_ = granularity;
            dst.accessible_bytes_ = b.open;
            dst.zero_from_ = b.dirty;
        }
    };
    Batch* top = nullptr;
#if defined(_WIN64)
    // Keep the per-width cursors behind the metadata used by every
    // batch hit and return. Only acquisition on a miss needs a cursor.
    Run pages[OwnerMap::granule_shift - Run::min_shift];
#endif

    // Equal limits remain a single LIFO. Keep three other batch heads
    // reachable during interleaved bursts, under the same global budget.
    // The hot entry and homogeneous batch hits never search these heads.
    static constexpr unsigned extra = 3;
    Batch* parked[extra]{};
    unsigned count = 0;

    // A thread which only destroys owners would keep filling its cache
    // while the producer repeatedly commits new pages. Make surplus full
    // batches available to a matching miss. One maximum at a time.
    // The atomic is only a hint. The lock protects the list, including
    // stats and withdrawal at trim or thread exit. No lock spans a VM
    // call, allocation, payload access or release of an owner.
    inline static std::mutex exchange_lock;
    inline static std::atomic<std::size_t> advertised{0};
    inline static Batch* offered = nullptr;
    bool published = false;

    // Draining a local batch leaves a reusable descriptor with zero
    // entries and bytes. Only this thread can reach its list. The shared
    // count bounds empty metadata across threads independently of the
    // mapping budget. Keep at most one full default burst (~1 MiB).
    static constexpr unsigned max_empty = max_units / 4;
    inline static std::atomic<unsigned> empty_count{0};
    Batch* empty_batches = nullptr;

#if defined(_WIN64)
    // Only a second large wave can borrow another base budget. Keep
    // separate accounts so a borrowed batch cannot block a normal refill.
    static constexpr auto default_limit = OwnerMap::granule_bytes - VirtualMemoryStorage::host_header;
    // A full page per owner exhausts the ordinary byte budget at the
    // same population as the 4 MiB default. Smaller slices already fit
    // at least twice as many owners in the first budget.
    static bool can_extend(std::size_t maximum) noexcept {
        constexpr auto header = VirtualMemoryStorage::host_header;
        return maximum == default_limit ||
               (maximum > Run::page / 2 - header && maximum <= Run::page - header);
    }
    static constexpr auto reuse_threshold = max_units / 8 * per_batch;
    inline static std::atomic<unsigned> borrowed_units{0};
    enum class Demand { Normal, Repeated, Extended };
    Demand demand = Demand::Normal;
    unsigned shed = 0;
    std::uint64_t last_review = 0;

    static bool has_headroom(const MEMORYSTATUSEX& m) noexcept {
        // Leave four times the extra address range and its observed
        // sparse private charge free at admission. This is a snapshot.
        return m.ullAvailPhys >= (2ull << 30) && m.ullAvailPageFile >= (2ull << 30) &&
               m.ullAvailVirtual >= (1ull << 40);
    }
    XBUFFER_DETAIL_NOINLINE bool allow_borrow() noexcept {
        if (!can_extend(idle.maximum_capacity()) || idle.page_size() != Run::page) return false;
        if (demand == Demand::Repeated) {
            MEMORYSTATUSEX m{};
            m.dwLength = sizeof(m);
            demand = ::GlobalMemoryStatusEx(&m) && has_headroom(m) ? Demand::Extended : Demand::Normal;
        }
        return demand == Demand::Extended;
    }
    XBUFFER_DETAIL_NOINLINE void review_demand(std::uint64_t recent) noexcept {
        shed = 0;
        if (!top || !top->used) {
            demand = recent >= reuse_threshold && top && can_extend(top->maximum)
                ? Demand::Repeated : Demand::Normal;
            return;
        }
        if (demand != Demand::Extended ||
            (recent < reuse_threshold && !borrowed_units.load(std::memory_order_relaxed))) {
            demand = Demand::Normal;
            return;
        }
        // Reducing the limit immediately can put a full wave of decommits
        // on a much smaller workload. Spread the work over returns. Only
        // count known unused entries, excluding the one retired below.
        unsigned unused = 0;
        auto* p = top;
        for (unsigned i = 0; i < 8 && p && can_extend(p->maximum); ++i, p = p->previous)
            unused += static_cast<unsigned>(p->used);
        if (unused)
            shed = static_cast<unsigned>((std::min)(recent / per_batch, std::uint64_t(unused - 1)));
    }
#endif

    Batch* acquire_batch() noexcept {
        if (!empty_batches) return Batch::create();
        auto* p = empty_batches;
        empty_batches = p->previous;
        empty_count.fetch_sub(1, std::memory_order_relaxed);
        return p;
    }
    void release_empty_batches() noexcept {
        unsigned released = 0;
        while (auto* p = empty_batches) {
            empty_batches = p->previous;
            Batch::destroy(p);
            ++released;
        }
        if (released) empty_count.fetch_sub(released, std::memory_order_relaxed);
    }

    // Keep the infrequent exchange out of the batch allocation path.
    XBUFFER_DETAIL_NOINLINE void offer_surplus() noexcept {
        if (returns < hits + misses + per_batch) return;
        std::lock_guard<std::mutex> lock(exchange_lock);
        if (offered && offered->maximum != top->maximum) return;
        auto* p = top;
        top = p->previous;
        if (!top && count) top = parked[--count];
        p->source = reinterpret_cast<std::uintptr_t>(this);
        p->previous = offered;
        offered = p;
        returns -= per_batch;
        published = true;
        advertised.store(p->maximum, std::memory_order_relaxed);
    }
    XBUFFER_DETAIL_NOINLINE bool claim(std::size_t limit) noexcept {
        // Leave the entire offer with its sender on a failed reservation.
        if ((top && top->used) || (vm_pending_failures & vm_operation_bit(VmOperation::Reserve))) return false;
        std::lock_guard<std::mutex> lock(exchange_lock);
        if (!offered || offered->maximum != limit) return false;
        // No other thread can trim this batch once it leaves the list.
        // Its full budget charge follows it until pop().
        auto* p = offered;
        offered = p->previous;
        if (!offered) advertised.store(0, std::memory_order_relaxed);
        p->previous = top;
        top = p;
        return true;
    }
    void withdraw() noexcept {
        if (!published) return;
        std::lock_guard<std::mutex> lock(exchange_lock);
        for (auto** link = &offered; *link;) {
            auto* p = *link;
            if (p->source == reinterpret_cast<std::uintptr_t>(this)) {
                *link = p->previous;
                p->previous = top;
                top = p;
            } else link = &p->previous;
        }
        if (!offered) advertised.store(0, std::memory_order_relaxed);
        published = false;
    }

    XBUFFER_DETAIL_NOINLINE bool select_batch(std::size_t maximum) noexcept {
        for (unsigned i = 0; i < count; ++i) {
            if (parked[i]->maximum == maximum) {
                std::swap(top, parked[i]);
                return true;
            }
        }
        return false;
    }
#if defined(_WIN64)
    // Only an exclusively held batch may be drained. Take a whole number of
    // adjacent pages, in either release order, from one reservation.
    // A gap, a partial page or a live neighbour stays on the normal path.
    XBUFFER_DETAIL_NOINLINE static bool release_run(Batch& b, std::size_t limit = per_batch) noexcept {
        const auto width = b.mapped;
        if (b.used < 2) return false;
        auto address = [&](std::size_t i) {
            return reinterpret_cast<std::uintptr_t>(b.blocks[b.used - 1 - i].base) -
                   VirtualMemoryStorage::host_header;
        };
        const auto first = address(0);
        const bool ascending = address(1) > first;
        const auto boundary = ascending ? first : first + width;
        if (boundary % Run::page) return false;
        const auto offset = first % Run::span;
        const auto room = ascending ? Run::span - offset : offset + width;
        const auto count = (std::min)((std::min)(b.used, limit), room / width);
        std::size_t n = 1;
        while (n < count && address(n) == (ascending ? first + n * width : first - n * width)) ++n;
        const auto bytes = n * width / Run::page * Run::page;
        if (bytes < 2 * width) return false;
        auto* start = reinterpret_cast<char*>(ascending ? first : boundary - bytes);
        // Every slice is present. Consume the page references directly.
        Run::release(start, bytes, bytes);
        b.used -= bytes / width;
        b.bytes -= bytes;
        return true;
    }
#endif
    XBUFFER_DETAIL_NOINLINE void pop(bool reuse = false) noexcept {
        auto* p = top;
        top = p->previous;
        if (!top && count) top = parked[--count];
        while (p->used) {
#if defined(_WIN64)
            if (p->mapped <= Run::page && release_run(*p)) continue;
#endif
            VirtualMemoryStorage retired;
            p->take(retired);
        }
#if defined(_WIN64)
        auto& account = p->borrowed ? borrowed_units : allocated;
#else
        auto& account = allocated;
#endif
        account.fetch_sub(units(p->mapped), std::memory_order_relaxed);
        if (reuse && !p->source) {
            // A contended claim can simply fall back to freeing the block.
            auto n = empty_count.load(std::memory_order_relaxed);
            if (n < max_empty && empty_count.compare_exchange_strong(n, n + 1, std::memory_order_relaxed)) {
                p->previous = empty_batches;
                empty_batches = p;
                return;
            }
        }
        Batch::destroy(p);
    }
    static bool charge(std::atomic<unsigned>& account, unsigned cost) noexcept {
        if (account.load(std::memory_order_relaxed) >= max_units) return false;
        if (account.fetch_add(cost, std::memory_order_relaxed) + cost <= max_units) return true;
        account.fetch_sub(cost, std::memory_order_relaxed);
        return false;
    }
    XBUFFER_DETAIL_NOINLINE bool add_batch(std::size_t mapped, bool park) noexcept {
        if (!park && top && top->used == per_batch) offer_surplus();
        const auto cost = units(mapped);
        auto* account = &allocated;
        if (!charge(*account, cost)) {
#if defined(_WIN64)
            if (!allow_borrow() || !charge(borrowed_units, cost)) {
                // Keep a full working set bounded without an individual
                // decommit for every excess page in a long return burst.
                return !park && mapped == Run::page && top && top->used == per_batch &&
                       top->maximum == idle.maximum_capacity() && top->mapped == mapped &&
                       release_run(*top, 16);
            }
            account = &borrowed_units;
#else
            return false;
#endif
        }
        auto* p = acquire_batch();
        if (!p) {
            account->fetch_sub(cost, std::memory_order_relaxed);
            return false;
        }
#if defined(_WIN64)
        p->borrowed = account == &borrowed_units;
        // Reclaim at most one mapping at a batch boundary. No extra
        // branch or counter update on the individual return path.
        if (shed && !park && top && top->used == per_batch && can_extend(top->maximum)) {
            --shed;
            VirtualMemoryStorage retired;
            top->take(retired);
        }
#endif
        if (park) {
            parked[count++] = top;
            top = nullptr;
        }
        p->previous = top;
        top = p;
        return true;
    }
    // A successful save emptied the hot mapping. For matching geometry
    // only the base, open bytes and dirty watermark have to change.
    XBUFFER_DETAIL_INLINE_MSVC bool take_matching(VirtualMemoryStorage& owner) noexcept {
        if (idle.base_ || idle.maximum_capacity_ != owner.maximum_capacity_ ||
            idle.mapped_bytes_ != owner.mapped_bytes_) return false;
        idle.base_ = std::exchange(owner.base_, nullptr);
        idle.accessible_bytes_ = owner.accessible_bytes_;
        idle.zero_from_ = owner.zero_from_;
        return true;
    }
    XBUFFER_DETAIL_NOINLINE void save_spare(std::size_t incoming) noexcept {
        auto& block = idle;
        const auto bytes = block.accessible_bytes() + VirtualMemoryStorage::host_header;
        if (block.mapped_bytes() > OwnerMap::granule_bytes || bytes > 65536) return;
        // Only the last empty descriptor may be kept across bursts.
        // Never bury it under a different geometry.
        if (top && !top->used && top->mapped != block.mapped_bytes()) pop();
        const bool different = top && top->used && top->maximum != block.maximum_capacity() &&
                               !select_batch(block.maximum_capacity());
        // Don't allocate a nearly empty batch for every distinct limit.
        // Sustained returns can still push onto the primary stack.
        if (different && count == extra && incoming != block.maximum_capacity()) return;
        if (different || !top || top->used == per_batch || top->bytes + bytes > byte_budget ||
            top->mapped != block.mapped_bytes()) {
            if (!add_batch(block.mapped_bytes(), different && count < extra)) return;
        }
        if (!top->used) {
            top->mapped = block.mapped_bytes_;
            top->maximum = block.maximum_capacity_;
            top->reserved = block.reserved_bytes_;
            top->page = block.page_size_;
            top->granularity = static_cast<decltype(top->granularity)>(block.reservation_granularity_);
        }
        top->bytes += bytes;
        top->blocks[top->used++] = {block.base_, static_cast<std::uint32_t>(block.accessible_bytes_),
                                    static_cast<std::uint32_t>(block.zero_from_)};
        block.base_ = nullptr;
    }
#if defined(_WIN64)
    // Share the unrolled hint loop between acquisition and retirement.
    // It runs once per 32 owners. Keep the individual take inline.
    XBUFFER_DETAIL_NOINLINE static void hint_batch(Batch& batch) noexcept {
        for (unsigned i = 1; i <= 32; ++i) {
            auto* next = batch.blocks[batch.used - i].base;
            XBUFFER_DETAIL_PREFETCH_WITH_MSVC(next - sizeof(void*), 0);
            XBUFFER_DETAIL_PREFETCH_WITH_MSVC(next, 1);
        }
    }
#endif
    XBUFFER_DETAIL_INLINE_MSVC void take_spare(VirtualMemoryStorage& dst) noexcept {
        auto& batch = *top;
        // The host-owner word is a live null pointer in this thread's
        // idle storage. Touching it starts address translation ahead of
        // reuse. No speculative access outside the cache or into user data.
#if defined(_WIN64)
        // Hint a group at a time so first writes to a fresh owner array
        // don't interrupt a long chain of individual lookahead loads.
        // Like take() below, entry requires a nonempty batch. Every
        // positive multiple of 32 therefore has 32 live idle mappings.
        if (batch.used % 32 == 0) hint_batch(batch);
        constexpr unsigned ahead = 4;
#else
        if (batch.used >= 17) {
            auto* next = batch.blocks[batch.used - 17].base;
            (void)*reinterpret_cast<void* const volatile*>(next - sizeof(void*));
        }
        constexpr unsigned ahead = 8;
#endif
        if (batch.used > ahead) {
            auto* next = batch.blocks[batch.used - (ahead + 1)].base;
            (void)*reinterpret_cast<void* const volatile*>(next - sizeof(void*));
            XBUFFER_DETAIL_PREFETCH_WITH_MSVC(next, 1);
        }
        batch.take(dst);
        if (!batch.used && (batch.previous || count || batch.source)) pop(true);
    }

    // Check on the first return into an empty hot entry. A fully drained
    // cache has nothing to shed. Smaller bursts can leave a spare even
    // when every burst needed more than one owner. Bound each review
    // to one retirement, including after a long interval between returns.
    XBUFFER_DETAIL_NOINLINE void retire_one() noexcept {
#if defined(_WIN64)
        review_demand(hits - last_review);
        last_review = hits;
        next_review = hits + (shed ? per_batch : 1024);
#else
        next_review = hits + 1024;
#endif
        if (top && top->used) {
            VirtualMemoryStorage retired;
            take_spare(retired);
        }
    }

    static bool& available() noexcept {
#if XBUFFER_THREAD_CACHES
        static thread_local bool active = true;
#else
        static bool active = false;
#endif
        return active;
    }
    static StableCache& local() noexcept {
        static thread_local StableCache cache;
        return cache;
    }
    ~StableCache() {
        available() = false;
        withdraw();
        while (top) pop();
        release_empty_batches();
    }

    static vstatus create_v(VirtualMemoryStorage& owner, std::size_t initial, std::size_t maximum,
                            const VmStoragePool& pool = {}) {
        if (pool.enabled()) return VirtualMemoryStorage::create_v(owner, initial, maximum, pool);
        if (available()) {
            auto& cache = local();
            const bool hot = cache.idle.maximum_capacity() == maximum;
            if (hot || (cache.top && cache.top->used &&
                        (cache.top->maximum == maximum || cache.select_batch(maximum))) ||
                (maximum && advertised.load(std::memory_order_relaxed) == maximum &&
                 cache.claim(maximum))) {
                if (consume_vm_failure(VmOperation::Reserve)) XBUFFER_VFAIL_BAD_ALLOC();
                ++cache.hits;
                // Acquisitions start with an empty owner. Explicit pools
                // bypass this cache, so both pool handles are empty.
                if (!hot) cache.take_spare(owner);
                else owner.swap_storage(cache.idle);
                if (!owner.grow_to(initial)) {
                    owner = {};
                    XBUFFER_VFAIL_BAD_ALLOC();
                }
                return vok();
            }
            ++cache.misses;
#if defined(_WIN64)
            if (maximum == OwnerMap::granule_bytes - VirtualMemoryStorage::host_header &&
                (cache.regions.left || cache.regions.demand++ >= VirtualMemoryStorage::RegionRun::threshold))
                return cache.regions.take(owner, initial, maximum);
            if (maximum && maximum <= Run::span / 2 - VirtualMemoryStorage::host_header &&
                SlotSlab::page_size() == Run::page) {
                const auto bytes = maximum + VirtualMemoryStorage::host_header;
                const auto shift = bytes > Run::page ? slot_log2(bytes) :
                                   bytes > 1024 ? (bytes > 2048 ? 12u : 11u) :
                                   bytes > 512 ? 10u : bytes > 256 ? 9u : 8u;
                return cache.pages[shift - Run::min_shift].take(owner, initial, maximum, shift);
            }
#endif
        }
        return VirtualMemoryStorage::create_v(owner, initial, maximum);
    }
    // Keep the return in the MSVC destructor. Only capacity mismatches
    // with all heads occupied need to compare the incoming limit.
    XBUFFER_DETAIL_INLINE_MSVC static void put(VirtualMemoryStorage& owner) noexcept {
        constexpr std::size_t limit = (sizeof(void*) == 8 ? 68u : 20u) << 20;
        if (!available() || !owner.data() || owner.pool().enabled() || owner.is_slot() ||
            owner.mapped_bytes() > limit) return;
        auto& cache = local();
        ++cache.returns;
#if defined(_WIN64)
        cache.regions.demand = 0;
#endif
        // Keep the first burst small. Two consecutive large returns of
        // the same class justify a larger working set until a small return.
        const auto large = owner.size() + VirtualMemoryStorage::host_header > 65536
            ? owner.maximum_capacity() : 0;
        const std::size_t budget = large && cache.last_large == large ? 1024 * 1024 : 65536;
        cache.last_large = large;
        owner.logical_bytes_ = 0;
        owner.set_host_owner(nullptr);
        const auto keep = (std::max)(owner.page_size(), budget) - VirtualMemoryStorage::host_header;
        if (owner.accessible_bytes() > keep && !owner.reclaim_after(keep).complete()) return;
        if (cache.idle.data()) {
            cache.save_spare(owner.maximum_capacity());
            if (cache.take_matching(owner)) return;
        } else if (cache.hits >= cache.next_review) {
            cache.retire_one();
        }
        owner.swap_storage(cache.idle);
    }
    static VmStoragePool::Stats stats() noexcept {
        if (!available()) return {};
        const auto& c = local();
        VmStoragePool::Stats result{std::size_t(c.idle.data() != nullptr), c.idle.reserved_bytes(),
                                    c.idle.accessible_bytes(), c.hits, c.misses, c.idle.mapped_bytes()};
        auto include = [&](const Batch* p) {
            result.cached_blocks += p->used;
            result.cached_reserved_bytes += p->used * p->reserved;
            result.cached_accessible_bytes += p->bytes - p->used * VirtualMemoryStorage::host_header;
            result.cached_mapped_bytes += p->used * p->mapped;
        };
        for (unsigned i = 0; i <= c.count; ++i)
            for (auto* p = i ? c.parked[i - 1] : c.top; p; p = p->previous) include(p);
        if (c.published) {
            std::lock_guard<std::mutex> lock(exchange_lock);
            for (auto* p = offered; p; p = p->previous)
                if (p->source == reinterpret_cast<std::uintptr_t>(&c)) include(p);
        }
        return result;
    }
    static void clear() noexcept {
        if (available()) {
            local().returns = local().hits + local().misses;
            local().withdraw();
            while (local().top) local().pop();
            local().release_empty_batches();
#if defined(_WIN64)
            for (auto& run : local().pages) run.clear();
            local().regions.clear();
            local().last_review = local().hits;
            local().demand = Demand::Normal;
            local().shed = 0;
#endif
            local().next_review = local().hits + 1024;
            local().last_large = 0;
            local().idle = VirtualMemoryStorage{};
        }
    }
};

// An idle mapping has no logical data, owner or pool handle. Page geometry
// is already available on the next acquisition. Use one-based links so a
// cleared bucket and the end of every list have the same representation.
struct IdleVmMapping {
    char* base;
    std::size_t maximum, reserved, mapped, open, dirty;
    std::size_t same, other;
};

struct VmStoragePool::State {
    explicit State(Limits value) : limits(value) {
        // Allocate both arrays up front. Initialize entries on first use
        // so building a large pool need not touch every metadata page.
        if (!limits.max_cached_blocks) return;
        cached.reset(new IdleVmMapping[limits.max_cached_blocks]);
        // An odd divisor also spreads limits that are multiples of a page.
        heads.resize(1 + 2 * (limits.max_cached_blocks / 8));
    }
    ~State() { clear(); }

    // Visit only distinct limits in this bucket, even if two long runs
    // collide. Only the first item of a run links to the next limit.
    std::size_t& find(std::size_t maximum) noexcept {
        auto* link = &heads[maximum % heads.size()];
        while (*link && cached[*link - 1].maximum != maximum)
            link = &cached[*link - 1].other;
        return *link;
    }
    void put(VirtualMemoryStorage& owner) noexcept {
        auto& link = find(owner.maximum_capacity_);
        // Only [0, used) is initialized. Its holes form the free list.
        const auto index = free_head ? free_head : ++used;
        if (free_head) free_head = cached[index - 1].same;
        cached[index - 1] = {owner.base_, owner.maximum_capacity_, owner.reserved_bytes_,
                             owner.mapped_bytes_, owner.accessible_bytes_, owner.zero_from_,
                             link, link ? cached[link - 1].other : 0};
        link = index;
        owner.base_ = nullptr;
    }
    static void restore(VirtualMemoryStorage& owner, IdleVmMapping& item) noexcept {
        owner.base_ = item.base;
        owner.maximum_capacity_ = item.maximum;
        owner.reserved_bytes_ = item.reserved;
        owner.mapped_bytes_ = item.mapped;
        owner.accessible_bytes_ = item.open;
        owner.zero_from_ = item.dirty;
        item.base = nullptr;
    }
    bool take(VirtualMemoryStorage& owner) noexcept {
        if (heads.empty()) return false;
        auto& link = find(owner.maximum_capacity_);
        if (!link) return false;
        auto& item = cached[link - 1];
        const auto index = link;
        // A burst usually drains in reverse slot order. As in take_spare,
        // start translation early. Lower slots are initialized, and only
        // idle entries still have a base under this lock.
        if (index > 16) {
            const auto& next = cached[index - 17];
            if (next.base && next.maximum == item.maximum)
                (void)*reinterpret_cast<void* const volatile*>(next.base - sizeof(void*));
        }
        if (index > 8) {
            const auto& next = cached[index - 9];
            if (next.base && next.maximum == item.maximum) {
                (void)*reinterpret_cast<void* const volatile*>(next.base - sizeof(void*));
                XBUFFER_DETAIL_PREFETCH_WITH_MSVC(next.base, 1);
            }
        }
        if (item.same) {
            link = item.same;
            cached[link - 1].other = item.other;
        } else link = item.other;
        restore(owner, item);
        item.same = free_head;
        free_head = index;
        return true;
    }
    void clear() noexcept {
        if (!statistics.cached_blocks) return;
        for (std::size_t i = 0; i < used; ++i) {
            auto& item = cached[i];
            if (!item.base) continue;
            VirtualMemoryStorage retired;
            restore(retired, item);
        }
        used = 0;
        std::fill(heads.begin(), heads.end(), 0);
        free_head = 0;
        statistics.cached_blocks = 0;
        statistics.cached_reserved_bytes = 0;
        statistics.cached_accessible_bytes = 0;
        statistics.cached_mapped_bytes = 0;
    }
    Limits limits;
    std::mutex mutex;
    std::unique_ptr<IdleVmMapping[]> cached;
    std::size_t used = 0;
    std::vector<std::size_t> heads;
    std::size_t free_head = 0;
    Stats statistics;
};

inline VmStoragePool::VmStoragePool(Limits limits)
    : state_(std::make_shared<State>(limits)) {}

inline VmStoragePool::Stats VmStoragePool::stats() const noexcept {
    if (!state_) return {};
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->statistics;
}

inline void VmStoragePool::clear() const noexcept {
    if (!state_) return;
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->clear();
}

inline bool VirtualMemoryStorage::acquire_from_pool() noexcept {
    if (!pool_.state_) return false;
    auto& state = *pool_.state_;
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.take(*this)) {
        state.statistics.cached_reserved_bytes -= reserved_bytes_;
        state.statistics.cached_accessible_bytes -= accessible_bytes_;
        state.statistics.cached_mapped_bytes -= mapped_bytes_;
        --state.statistics.cached_blocks;
        ++state.statistics.hits;
        return true;
    }
    ++state.statistics.misses;
    return false;
}

inline void VirtualMemoryStorage::release() noexcept {
    // Keep the state alive until its mutex is released, even when this is the
    // final external reference. Idle owners never retain their pool's state.
    auto state = std::move(pool_.state_);
    if (is_slot()) {
        release_slot();
        return;
    }
    if (base_ && state) {
        const auto& limits = state->limits;
        // No shared lock during the OS call. Never cache more pages than
        // promised, even on a failed discard or protection change.
        if (limits.max_idle_pages == 0 || limits.max_cached_blocks == 0 ||
            reserved_bytes_ > limits.max_reserved_bytes || mapped_bytes_ > limits.max_mapped_bytes)
            return release_mapping();
        if (limits.max_idle_pages < (accessible_bytes_ + host_header) / page_size_) {
            logical_bytes_ = 0;
            if (!reclaim_after(limits.max_idle_pages * page_size_ - host_header).complete()) return release_mapping();
        }
        std::lock_guard<std::mutex> lock(state->mutex);
        auto& statistics = state->statistics;
        if (statistics.cached_blocks < limits.max_cached_blocks &&
            mapped_bytes_ <= limits.max_mapped_bytes - statistics.cached_mapped_bytes &&
            reserved_bytes_ <= limits.max_reserved_bytes - statistics.cached_reserved_bytes &&
            accessible_bytes_ <= limits.max_accessible_bytes - statistics.cached_accessible_bytes) {
            statistics.cached_reserved_bytes += reserved_bytes_;
            statistics.cached_accessible_bytes += accessible_bytes_;
            statistics.cached_mapped_bytes += mapped_bytes_;
            logical_bytes_ = 0;
            set_host_owner(nullptr);
            state->put(*this);
            ++statistics.cached_blocks;
            return;
        }
    }
    release_mapping();
}

} // namespace detail
} // namespace xbuffer
