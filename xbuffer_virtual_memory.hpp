#pragma once

#include "xbuffer_config.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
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
// Test hook: one-shot failure injection per thread. Reserve also covers taking a slot.
enum class VmOperation : unsigned { Reserve = 1, Enable = 2, Prepare = 4 };

inline thread_local unsigned vm_pending_failures = 0;
// Until a thread arms a failure, consume_vm_failure reads no thread-local storage.
inline std::atomic<bool> vm_failure_injection_used{false};

inline void fail_next_vm_operation(VmOperation operation) noexcept {
    vm_failure_injection_used.store(true, std::memory_order_relaxed);
    vm_pending_failures |= static_cast<unsigned>(operation);
}

inline void clear_vm_failures() noexcept { vm_pending_failures = 0; }

XBUFFER_DETAIL_COLD inline bool consume_armed_vm_failure(VmOperation operation) noexcept {
    const auto bit = static_cast<unsigned>(operation);
    const bool fail = (vm_pending_failures & bit) != 0;
    vm_pending_failures &= ~bit;
    return fail;
}

XBUFFER_DETAIL_INLINE bool consume_vm_failure(VmOperation operation) noexcept {
    if (!vm_failure_injection_used.load(std::memory_order_relaxed)) [[likely]] return false;
    return consume_armed_vm_failure(operation);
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

// Payload bytes in the whole pages that hold `bytes` of them: round_up(64 + bytes, page) - 64.
inline bool checked_vm_payload_round_up(std::size_t bytes, std::size_t page,
                                        std::size_t& payload) noexcept {
    constexpr std::size_t header = SlotGeometry::header_bytes;
    std::size_t region = 0;
    if (bytes > (std::numeric_limits<std::size_t>::max)() - header ||
        !checked_vm_round_up(bytes + header, page, region)) return false;
    payload = region - header;
    return true;
}

class VirtualMemoryStorage;

// A bounded cache of idle mappings; live storage keeps its state alive without the handle.
class VmStoragePool {
public:
    struct Limits {
        std::size_t max_cached_blocks;
        std::size_t max_reserved_bytes;
        std::size_t max_accessible_bytes;
    };
    struct Stats {
        std::size_t cached_blocks{0};
        std::size_t cached_reserved_bytes{0};
        std::size_t cached_accessible_bytes{0};
        std::uint64_t hits{0};
        std::uint64_t misses{0};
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

// OS storage. A region starts with a 64-byte host header laid out as a slot's (SlotHeader),
// which is never sent; the payload follows it. Accessible means page permissions, not
// residency.
class VirtualMemoryStorage {
public:
    // Accessible and reserved bytes count from the payload: whole pages minus this header.
    static constexpr std::size_t host_header = SlotGeometry::header_bytes;
    VirtualMemoryStorage() noexcept = default;

    VirtualMemoryStorage(std::size_t logical_bytes, std::size_t maximum_capacity)
        : VirtualMemoryStorage(logical_bytes, maximum_capacity, VmStoragePool{}) {}

    VirtualMemoryStorage(std::size_t logical_bytes, std::size_t maximum_capacity,
                         const VmStoragePool& pool)
        : VirtualMemoryStorage(logical_bytes, maximum_capacity, pool, false) {}

private:
    VirtualMemoryStorage(std::size_t logical_bytes, std::size_t maximum_capacity,
                         const VmStoragePool& pool, bool full_copy) {
        XBUFFER_VREQUIRE(reserve_v(logical_bytes, maximum_capacity, pool, full_copy));
    }

    // *_v functions return a vstatus. A failed reserve_v leaves an owner its destructor releases.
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
        // Before an idle owner is taken, so that a rejected call keeps the cache.
        if (consume_vm_failure(VmOperation::Reserve)) XBUFFER_VFAIL_BAD_ALLOC();
        pool_ = pool;
        if (!acquire_from_pool()) {
            // OwnerMap finds the payload from any address in it: the region starts at a 2^k boundary,
            // k = max(22, ceil(log2 maximum)), and covers whole 4 MiB granules, shared with no other
            // mapping.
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
            if (consume_vm_failure(VmOperation::Enable)) XBUFFER_VFAIL_BAD_ALLOC();
#if defined(_WIN32)
            auto* region = static_cast<char*>(reserve_aligned_windows(span, align, MEM_RESERVE, PAGE_NOACCESS));
            if (!region) XBUFFER_VFAIL_BAD_ALLOC();
            if (!OwnerMap::reachable(region, span) ||
                !::VirtualAlloc(region, page_size_, MEM_COMMIT, PAGE_READWRITE)) {
                ::VirtualFree(region, 0, MEM_RELEASE);
                XBUFFER_VFAIL_BAD_ALLOC();
            }
            base_ = region + host_header;
            accessible_bytes_ = page_size_ - host_header;
#else
            const std::size_t total = span + align;
            void* raw = ::mmap(nullptr, total, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (raw == MAP_FAILED) XBUFFER_VFAIL_BAD_ALLOC();
            const auto start = reinterpret_cast<std::uintptr_t>(raw);
            const auto aligned = (start + align - 1) & ~std::uintptr_t(align - 1);
            if (aligned != start) ::munmap(raw, aligned - start);
            if (start + total != aligned + span)
                ::munmap(reinterpret_cast<void*>(aligned + span), start + total - (aligned + span));
            char* region = reinterpret_cast<char*>(aligned);
            const std::size_t enabled = full_copy ? region_bytes : page_size_;
            if (!OwnerMap::reachable(region, span) ||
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
        // A throwing constructor does not run this object's destructor.
        if (!grow_to(logical_bytes)) {
            release();
            XBUFFER_VFAIL_BAD_ALLOC();
        }
        return vok();
    }

public:
    static vstatus create_v(VirtualMemoryStorage& owner, std::size_t logical_bytes,
                            std::size_t maximum_capacity, const VmStoragePool& pool = {}) {
        return owner.reserve_v(logical_bytes, maximum_capacity, pool, false);
    }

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
        if (length == 0) return vok();
        if (!owner.enable_prefix(length) || consume_vm_failure(VmOperation::Prepare)) {
            XBUFFER_VFAIL_BAD_ALLOC();
        }
        std::memcpy(owner.base_ + at, bytes, length - at);
        owner.logical_bytes_ = length;
        if (owner.zero_from_ < length) owner.zero_from_ = length;
        return vok();
    }

    // Extent i is {u32 offset, u32 bytes} at extents + 8*i (unaligned); the caller has checked that
    // they ascend within [0, length). Gaps read as zero.
    static vstatus from_extents_v(VirtualMemoryStorage& owner, const char* stored, const void* extents,
                                  std::size_t count, std::size_t length,
                                  std::size_t maximum_capacity,
                                  const VmStoragePool& pool = {}) {
        if (length > maximum_capacity) {
            XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument,
                              "VM input length exceeds maximum capacity");
        }
        XBUFFER_VTRY(owner.reserve_v(0, maximum_capacity, pool, false));
        return length == 0 ? vok() : owner.assign_extents_v(stored, extents, count, length);
    }

    // maximum_capacity may exceed the slot only for a movable owner.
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
    // False, nothing changed, when no slot is available. The owner must be empty.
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
        owner.placement_ = movable ? Placement::Movable : Placement::Fixed;
        owner.set_host_owner(nullptr);
        return true;
    }

    // take_slot and assign_bytes in one step, on an empty owner.
    XBUFFER_DETAIL_INLINE bool take_slot_copy(std::size_t cls, std::size_t maximum_capacity, const char* bytes,
                                              std::size_t length, void* host_owner) noexcept {
        if (consume_vm_failure(VmOperation::Reserve)) [[unlikely]] return false;
        SlotHeader* slot = SlotSlab::acquire(cls);
        if (!slot) [[unlikely]] return false;
        if (consume_vm_failure(VmOperation::Prepare)) [[unlikely]] {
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
        placement_ = Placement::Movable;
        slot->owner = host_owner;
        std::memcpy(payload, bytes, length);
        return true;
    }

    // The largest length this owner reaches without moving.
    std::size_t reservation_limit() const noexcept {
        const std::size_t limit = is_slot() ? accessible_bytes_ : reserved_bytes_;
        return limit < maximum_capacity_ ? limit : maximum_capacity_;
    }
    // Growth stops at the reservation; past it the buffer moves. Only without a pool.
    void raise_maximum(std::size_t maximum) noexcept {
        if (!is_slot() && !pool_.enabled() && maximum > maximum_capacity_) maximum_capacity_ = maximum;
    }
    // At least the logical length; only without a pool.
    void set_maximum(std::size_t maximum) noexcept { maximum_capacity_ = maximum; }

    // A split buffer (XBufferCore::open_window) counts length and maximum from this base into its
    // last window: nothing here grows or fits any more. The same call swaps the values back.
    struct Extent {
        std::size_t logical_bytes, maximum_capacity, zero_from;
    };
    Extent extent() const noexcept { return {logical_bytes_, maximum_capacity_, zero_from_}; }
    void set_extent(const Extent& extent) noexcept {
        logical_bytes_ = extent.logical_bytes;
        maximum_capacity_ = extent.maximum_capacity;
        zero_from_ = extent.zero_from;
    }

    void adopt_window(SplitWindow& window, std::size_t length, std::size_t maximum_capacity) noexcept {
        base_ = window.payload();
        logical_bytes_ = zero_from_ = length;
        reserved_bytes_ = window.capacity();
        mapped_bytes_ = window.bytes;
        maximum_capacity_ = maximum_capacity;
        accessible_bytes_ = window.accessible();
        page_size_ = reservation_granularity_ = SlotSlab::page_size();
        placement_ = Placement::Movable;
        window_ = true;
        window = SplitWindow{};
    }

    // Old bytes past `length` stay below zero_from_, so later growth zeroes them. A failure leaves
    // the old bytes and length.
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
        std::memcpy(base_ + at, bytes, length - at);
        logical_bytes_ = length;
        if (zero_from_ < length) zero_from_ = length;
        return vok();
    }

    // The accessible prefix holds `length`: only an injected failure is left.
    bool holds_in_place(std::size_t length) const noexcept {
        return length <= accessible_bytes_ && length <= maximum_capacity_;
    }
    bool assign_in_place(const char* bytes, std::size_t length) noexcept {
        if (consume_vm_failure(VmOperation::Prepare)) return false;
        std::memcpy(base_, bytes, length);
        logical_bytes_ = length;
        if (zero_from_ < length) zero_from_ = length;
        return true;
    }

    // The logical length stays.
    bool overwrite_in_place(const char* bytes, std::size_t length) noexcept {
        if (consume_vm_failure(VmOperation::Prepare)) return false;
        std::memcpy(base_, bytes, length);
        return true;
    }

    // from_extents_v in place.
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

    // [0, length) for a writer that overwrites it. Bytes from `clean_from` on are zero, the others
    // are not cleared.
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

    // A receive written in place: the logical length is 0 while the bytes arrive, so nothing reads
    // them, and zero_from_ covers them, so growth clears them.
    bool open_in_place(std::size_t length) noexcept {
        if (consume_vm_failure(VmOperation::Prepare)) return false;
        logical_bytes_ = 0;
        if (zero_from_ < length) zero_from_ = length;
        return true;
    }
    void set_length(std::size_t length) noexcept { logical_bytes_ = length; }

    XBUFFER_DETAIL_INLINE ~VirtualMemoryStorage() {
        if (is_slot()) [[likely]] {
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
    const VmStoragePool& pool() const noexcept { return pool_; }
    std::size_t reserved_bytes() const noexcept { return reserved_bytes_; }
    // Bytes from here on are zero.
    std::size_t zero_from() const noexcept { return zero_from_; }
    // The caller knows that every byte in [from, zero_from_) is zero.
    void note_zero_from(std::size_t from) noexcept {
        if (from < logical_bytes_) from = logical_bytes_;
        if (from < zero_from_) zero_from_ = from;
    }
    // Only as the last step before release: every reserved byte from `from` is zero. The one place
    // where zero_from_ may drop below logical_bytes_.
    void note_clean_tail_for_release(std::size_t from) noexcept {
        if (from < zero_from_) zero_from_ = from;
    }
    std::size_t accessible_bytes() const noexcept { return accessible_bytes_; }
    std::size_t page_size() const noexcept { return page_size_; }
    bool is_slot() const noexcept { return slot_class_ != no_slot; }
    std::size_t slot_class() const noexcept { return slot_class_; }
    bool movable() const noexcept { return placement_ == Placement::Movable; }
    // Asked for by name (XStorage::Pinned): plain references are kept into it.
    bool pinned() const noexcept { return placement_ == Placement::Pinned; }
    void pin() noexcept { placement_ = Placement::Pinned; }
    void unpin() noexcept {
        if (pinned()) placement_ = Placement::Fixed;
    }
    std::size_t reservation_granularity() const noexcept { return reservation_granularity_; }
    bool empty() const noexcept { return logical_bytes_ == 0; }

    // A failed growth keeps the old bytes and length. Only newly exposed bytes are zeroed.
    bool grow_to(std::size_t new_logical_bytes) noexcept {
        if (new_logical_bytes < logical_bytes_ ||
            new_logical_bytes > maximum_capacity_) return false;
        if (new_logical_bytes == logical_bytes_) return true;
        if (!enable_prefix(new_logical_bytes)) return false;
        if (consume_vm_failure(VmOperation::Prepare)) return false;
        const std::size_t dirty_end = (std::min)(new_logical_bytes,
            (std::max)(zero_from_, logical_bytes_));
        if (dirty_end > logical_bytes_)
            std::memset(base_ + logical_bytes_, 0, dirty_end - logical_bytes_);
        logical_bytes_ = new_logical_bytes;
        if (zero_from_ < new_logical_bytes) zero_from_ = new_logical_bytes;
        return true;
    }

    // Regrowth zeroes the range again.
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
        swap(placement_, other.placement_);
        swap(window_, other.window_);
    }

    bool acquire_from_pool() noexcept;
    void release() noexcept;
    // The accessible extent stays right when a later step fails.
    bool enable_prefix(std::size_t new_logical_bytes) noexcept {
        if (is_slot()) return new_logical_bytes <= accessible_bytes_;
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
            // One read/write prefix and one PROT_NONE tail: mprotect crosses no other mapping.
            if (::mprotect(base_ + accessible_bytes_, extra,
                           PROT_READ | PROT_WRITE) != 0) return false;
#endif
            accessible_bytes_ = new_accessible_bytes;
        }
        return true;
    }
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
        slot->dirty_end = zero_from_ < accessible_bytes_ ? zero_from_ : accessible_bytes_;
        SlotSlab::release(slot);
        base_ = nullptr;
        reserved_bytes_ = maximum_capacity_ = accessible_bytes_ = logical_bytes_ = 0;
        zero_from_ = 0;
        page_size_ = reservation_granularity_ = 0;
        slot_class_ = no_slot;
        placement_ = Placement::Fixed;
    }

    void release_mapping() noexcept {
        if (base_) {
            // Before the range can be mapped again.
            char* const region = base_ - host_header;
            OwnerMap::set(region, mapped_bytes_, 0);
            if (window_) {
                SlotRanges::give_window(region, mapped_bytes_);
            } else {
#if defined(_WIN32)
                ::VirtualFree(region, 0, MEM_RELEASE);
#else
                ::munmap(region, mapped_bytes_);
#endif
            }
        }
        base_ = nullptr;
        window_ = false;
        reserved_bytes_ = mapped_bytes_ = maximum_capacity_ = accessible_bytes_ = logical_bytes_ = 0;
        zero_from_ = 0;
        page_size_ = reservation_granularity_ = 0;
        placement_ = Placement::Fixed;
    }

    // First: every access reads them together.
    char* base_{nullptr};
    std::size_t logical_bytes_{0};
    std::size_t reserved_bytes_{0};
    // 0 for a slot owner.
    std::size_t mapped_bytes_{0};
    std::size_t maximum_capacity_{0};
    std::size_t accessible_bytes_{0};
    // Every reserved byte from here on is zero. zero_from_ >= logical_bytes_ while owned.
    std::size_t zero_from_{0};
    std::size_t page_size_{0};
    std::size_t reservation_granularity_{0};
    static constexpr std::uint8_t no_slot = 0xff;
    std::uint8_t slot_class_{no_slot};
    enum class Placement : std::uint8_t { Fixed, Movable, Pinned };
    Placement placement_{Placement::Fixed};
    bool window_{false};  // see adopt_window()
    VmStoragePool pool_;
};

struct VmStoragePool::State {
    explicit State(Limits value) : limits(value) {
        // Returning owners never allocate.
        cached.reserve(limits.max_cached_blocks);
    }
    Limits limits;
    std::mutex mutex;
    std::vector<VirtualMemoryStorage> cached;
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
    // Without a pool handle, so that destruction does not lock again.
    state_->cached.clear();
    state_->statistics.cached_blocks = 0;
    state_->statistics.cached_reserved_bytes = 0;
    state_->statistics.cached_accessible_bytes = 0;
}

inline bool VirtualMemoryStorage::acquire_from_pool() noexcept {
    if (!pool_.state_) return false;
    auto& state = *pool_.state_;
    std::lock_guard<std::mutex> lock(state.mutex);
    for (std::size_t i = 0; i < state.cached.size(); ++i) {
        if (state.cached[i].maximum_capacity_ != maximum_capacity_) continue;
        state.statistics.cached_reserved_bytes -= state.cached[i].reserved_bytes_;
        state.statistics.cached_accessible_bytes -= state.cached[i].accessible_bytes_;
        swap_storage(state.cached[i]);
        if (i + 1 != state.cached.size()) state.cached[i].swap_storage(state.cached.back());
        state.cached.pop_back();
        --state.statistics.cached_blocks;
        ++state.statistics.hits;
        return true;
    }
    ++state.statistics.misses;
    return false;
}

inline void VirtualMemoryStorage::release() noexcept {
    // Alive until its mutex is released, even with the last reference.
    auto state = std::move(pool_.state_);
    if (is_slot()) {
        release_slot();
        return;
    }
    if (base_ && state) {
        std::lock_guard<std::mutex> lock(state->mutex);
        const auto& limits = state->limits;
        auto& statistics = state->statistics;
        if (state->cached.size() < limits.max_cached_blocks &&
            reserved_bytes_ <= limits.max_reserved_bytes - statistics.cached_reserved_bytes &&
            accessible_bytes_ <= limits.max_accessible_bytes - statistics.cached_accessible_bytes) {
            statistics.cached_reserved_bytes += reserved_bytes_;
            statistics.cached_accessible_bytes += accessible_bytes_;
            logical_bytes_ = 0;
            placement_ = Placement::Fixed;
            set_host_owner(nullptr);
            state->cached.emplace_back();
            swap_storage(state->cached.back());
            ++statistics.cached_blocks;
            return;
        }
    }
    release_mapping();
}
} // namespace detail
} // namespace xbuffer
