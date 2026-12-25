#pragma once
// The writes a buffer records for its next delta (contrib/delta): XUntypedBuffer::touch and touch_set, and the hooks
// the proxies call. Without a delta sender no buffer has a touch log, and each call is one null check.

#include "xbuffer.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace xbuffer {
namespace detail {
    template <typename T>
    const T* delta_heap_data(const std::int32_t& delta) noexcept {
        return reinterpret_cast<const T*>(reinterpret_cast<const char*>(&delta) + delta);
    }

    struct TouchAccess {
        static constexpr std::size_t payload_begin = XWIRE_PAYLOAD_BEGIN;

        // Cut at used: bytes past a receiver's used size go anyway. A touch outside the payload cannot be
        // recorded, so the next delta compares everything.
        XBUFFER_DETAIL_INLINE static void touch_range(XBufferCore& core, DeltaTouchLog& log, const void* p,
                                                      std::size_t bytes) noexcept {
            const auto* sm = core.arena();
            if (sm == nullptr) [[unlikely]] return log.lose();
            const std::uint64_t at = std::uint64_t(static_cast<const char*>(p) - reinterpret_cast<const char*>(sm));
            const std::uint64_t used = sm->used_end;
            if (at - payload_begin < used - payload_begin && bytes <= used - at) [[likely]] {
                if (bytes != 0) log.add(static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(bytes));
                return;
            }
            touch_range_cut(core, log, at, bytes);
        }
        XBUFFER_DETAIL_NOINLINE static void touch_range_cut(XBufferCore& core, DeltaTouchLog& log, std::uint64_t at,
                                                            std::size_t bytes) noexcept {
            const std::uint64_t used = core.arena()->used_end, size = core.raw_size();
            if (bytes == 0) return;
            if (at < payload_begin || at > size || bytes > size - at) return log.lose();
            if (at < used) log.add(static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(used - at));
        }
        // Big-endian hosts widen a touch to the 8-byte words it meets: a delta's bytes are little-endian, and a
        // scalar's changed bytes sit elsewhere in memory there.
        static void touch(XBufferCore& core, const void* p, std::size_t bytes) noexcept {
            if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) {
                if (bytes == 0) return;
                const auto at = reinterpret_cast<std::uintptr_t>(p);
                const std::uintptr_t first = at & ~std::uintptr_t(7);
                bytes = static_cast<std::size_t>(((at + bytes + 7u) & ~std::uintptr_t(7)) - first);
                p = reinterpret_cast<const void*>(first);
            }
            if (DeltaTouchLog* log = core.touch_log_.get()) touch_range(core, *log, p, bytes);
        }
        // The buffer holding p when it keeps a touch log, else null. Null in a transaction too: its
        // commit touches what it wrote.
        XBUFFER_DETAIL_INLINE static XBufferCore* touch_owner(const void* p) noexcept {
            char* const payload = OwnerMap::payload_of(p);
            if (payload == nullptr) [[unlikely]] return nullptr;
            XBufferCore* const core = XBufferCore::owner_from_arena_noexcept(payload);
            return core != nullptr && core->touch_log_ && core->tx_log() == nullptr ? core : nullptr;
        }
        template <typename T>
        static void touch_reached(XBufferCore& core, const T& value) noexcept {
            if (DeltaTouchLog* log = core.touch_log_.get()) touch_reached(core, *log, value);
        }
        static void touch_lost(XBufferCore& core) noexcept {
            if (DeltaTouchLog* log = core.touch_log_.get()) log->lose();
        }
        // Every block value's strings and containers own, saved before a write that may rewrite them.
        template <typename T>
        static void save_reached(const char* base, TxLog& tx, const T& value) noexcept {
            using CleanT = std::remove_cv_t<T>;
            const auto save = [&](const void* p, std::size_t bytes) noexcept {
                tx.save(base, reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(base), bytes);
            };
            if constexpr (!wire_value_needs_validation_v<CleanT>) {
                (void)save;
                (void)value;
            } else if constexpr (std::is_array_v<CleanT>) {
                for (const auto& elem : value) save_reached(base, tx, elem);
            } else if constexpr (is_fixed_string_v<CleanT>) {
                const auto& str = static_cast<const XString&>(value);
                if (!str.is_inline() && str.capacity_ != 0)
                    save(delta_heap_data<char>(str.data_delta),
                         XBufferCore::arena_header::block_size(str.capacity_ + 1u));
            } else if constexpr (is_fixed_flat_set_v<CleanT> || is_fixed_flat_map_v<CleanT> ||
                                 is_fixed_vector_v<CleanT>) {
                using Elem = typename CleanT::value_type;
                const auto& v = static_cast<const XVectorCore<Elem>&>(value);
                if (v.capacity_ == 0) return;
                const Elem* data = delta_heap_data<Elem>(v.data_delta);
                save(data, XBufferCore::arena_header::block_size(
                               static_cast<std::uint32_t>(std::size_t(v.capacity_) * sizeof(Elem))));
                if constexpr (wire_value_needs_validation_v<Elem>)
                    for (std::uint32_t i = 0; i < v.size_; ++i) save_reached(base, tx, data[i]);
            } else if constexpr (std::is_class_v<CleanT>) {
                for_each_member<CleanT>([&](auto index) {
                    using member = schema::member_t<CleanT, decltype(index)::value>;
                    save_reached(base, tx, member::get(value));
                });
            }
        }
        static void touch_owned(XBufferCore& core, const void* p, std::size_t bytes) noexcept {
            touch_range(core, *core.touch_log_, p, bytes);
        }
        template <typename T>
        static void touch_owned_value(XBufferCore& core, const T& value) noexcept {
            touch_range(core, *core.touch_log_, &value, sizeof(T));
            touch_reached(core, *core.touch_log_, value);
        }
        // A changed scalar at p: x is old xor new (nonzero, little endian); the bytes from the first
        // changed to the last are touched.
        XBUFFER_DETAIL_INLINE static void touch_changed(XBufferCore& core, const void* p, std::uint64_t x) noexcept {
            DeltaTouchLog* const log = core.touch_log_.get();
            if (log == nullptr) return;
            const unsigned lo = static_cast<unsigned>(std::countr_zero(x)) >> 3;
            const unsigned bytes = ((71u - static_cast<unsigned>(std::countl_zero(x))) >> 3) - lo;
            const char* const first = static_cast<const char*>(p) + lo;
            if (const auto* sm = core.arena()) [[likely]] {
                const std::uint64_t at = std::uint64_t(first - reinterpret_cast<const char*>(sm));
                const std::uint64_t used = sm->used_end;
                if (at - payload_begin < used - payload_begin && bytes <= used - at) [[likely]]
                    return log->add(static_cast<std::uint32_t>(at), bytes);
            }
            touch_range_out(core, *log, first, bytes);
        }
        XBUFFER_DETAIL_NOINLINE static void touch_range_out(XBufferCore& core, DeltaTouchLog& log, const void* p,
                                                            std::size_t bytes) noexcept {
            touch_range(core, log, p, bytes);
        }
        template <typename T>
        static void touch_value(XBufferCore& core, const T& value) noexcept {
            DeltaTouchLog* const log = core.touch_log_.get();
            if (log == nullptr) return;
            touch_range(core, *log, &value, sizeof(T));
            touch_reached(core, *log, value);
        }
        template <typename T>
        static void touch_reached(XBufferCore& core, DeltaTouchLog& log, const T& value) noexcept {
            using CleanT = std::remove_cv_t<T>;
            if constexpr (!wire_value_needs_validation_v<CleanT>) {
                (void)core;
                (void)log;
                (void)value;
            } else if constexpr (std::is_array_v<CleanT>) {
                for (const auto& elem : value) touch_reached(core, log, elem);
            } else if constexpr (is_fixed_string_v<CleanT>) {
                const auto& str = static_cast<const XString&>(value);
                // The whole block: a reused one may have its old bytes zeroed in the slack.
                if (!str.is_inline() && str.capacity_ != 0)
                    touch_range(core, log, delta_heap_data<char>(str.data_delta),
                                XBufferCore::arena_header::block_size(str.capacity_ + 1u));
            } else if constexpr (is_fixed_flat_set_v<CleanT> || is_fixed_flat_map_v<CleanT> ||
                                 is_fixed_vector_v<CleanT>) {
                using Elem = typename CleanT::value_type;
                const auto& v = static_cast<const XVectorCore<Elem>&>(value);
                if (v.capacity_ == 0) return;
                const Elem* data = delta_heap_data<Elem>(v.data_delta);
                touch_range(core, log, data,
                            XBufferCore::arena_header::block_size(
                                static_cast<std::uint32_t>(std::size_t(v.capacity_) * sizeof(Elem))));
                if constexpr (wire_value_needs_validation_v<Elem>)
                    for (std::uint32_t i = 0; i < v.size_; ++i) touch_reached(core, log, data[i]);
            } else if constexpr (std::is_class_v<CleanT>) {
                for_each_member<CleanT>([&](auto index) {
                    using member = schema::member_t<CleanT, decltype(index)::value>;
                    touch_reached(core, log, member::get(value));
                });
            }
        }
    };

    inline void proxy_touch(XBufferCore& core, const void* p, std::size_t bytes) noexcept {
        TouchAccess::touch(core, p, bytes);
    }
    template <typename T>
    void proxy_touch_reached(XBufferCore& core, const T& value) noexcept { TouchAccess::touch_reached(core, value); }
    inline void proxy_touch_lost(XBufferCore& core) noexcept { TouchAccess::touch_lost(core); }
    template <typename T>
    void tx_save_reached(XBufferCore& core, const T& value) noexcept {
        if (TxLog* tx = core.tx_log())
            TouchAccess::save_reached(reinterpret_cast<const char*>(core.arena()), *tx, value);
    }
} // namespace detail

namespace proxy_detail {
    inline void touch(const Anchor& a, const void* p, std::size_t bytes) noexcept {
        if (XBufferCore* core = touching(a)) detail::proxy_touch(*core, p, bytes);
    }
    inline void touches_lost(const Anchor& a) noexcept {
        if (XBufferCore* core = touching(a)) detail::proxy_touch_lost(*core);
    }
} // namespace proxy_detail

template <typename T>
void XUntypedBuffer::touch(const T& value) noexcept {
    static_assert(!std::is_pointer_v<T>, "touch(value) marks the object itself; use touch(p, bytes) for raw bytes");
    detail::TouchAccess::touch_value(*this, value);
}
inline void XUntypedBuffer::touch(const void* p, std::size_t bytes) noexcept {
    detail::TouchAccess::touch(*this, p, bytes);
}
template <typename T, typename V>
XBUFFER_DETAIL_INLINE bool XUntypedBuffer::touch_set(T& field, const V& value) {
    if (field == value) return false;
    if constexpr (std::is_trivially_copyable_v<T> && !std::is_class_v<T> && !std::is_array_v<T> &&
                  sizeof(T) <= 8) {
        // Only the bytes that changed.
        std::uint64_t before = 0, after = 0;
        std::memcpy(&before, &field, sizeof(T));
        field = value;
        std::memcpy(&after, &field, sizeof(T));
        // Big-endian: shifted down, byte k of the xor is byte k of the little-endian value.
        constexpr unsigned shift = XBUFFER_DETAIL_BIG_ENDIAN ? 64u - 8u * sizeof(T) : 0u;
        // A NaN may change none.
        if (before != after) [[likely]] detail::TouchAccess::touch_changed(*this, &field, (before ^ after) >> shift);
    } else {
        field = value;
        touch(field);
    }
    return true;
}
} // namespace xbuffer
