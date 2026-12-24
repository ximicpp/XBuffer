#ifndef XBUFFER_FIXED_MESSAGE_HPP
#define XBUFFER_FIXED_MESSAGE_HPP

// Fixed messages (docs/USER_GUIDE.md section 4.5): records without arena containers or implicit
// padding, sent as their own sizeof(T) bytes. Stable, bytes included. xbuffer.hpp does not
// include this header. A view reads in place, so the bytes must come from an operation that
// implicitly creates objects (memcpy, a socket read into a byte buffer, the functions here).
// Little-endian hosts only: a big-endian host refuses at compile time.

#include "xbuffer.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <type_traits>
#include <utility>

#if XBUFFER_DETAIL_BIG_ENDIAN
#  define XBUFFER_DETAIL_FIXED_MESSAGE_LITTLE_ENDIAN(...)                                                    \
    static_assert(::xbuffer::detail::fixed_msg::big_endian_refused<__VA_ARGS__>,                              \
                  "XBuffer: fixed messages are a record's host-order bytes with nothing "                     \
                  "to convert them by, so a big-endian host can neither send nor read one; send an XBuffer "  \
                  "image instead (contrib/portable converts it; docs/USER_GUIDE.md section 4.5)")
#else
#  define XBUFFER_DETAIL_FIXED_MESSAGE_LITTLE_ENDIAN(...) static_assert(true)
#endif

namespace xbuffer {
    namespace detail::fixed_msg {
        // Dependent on the record type, so only an entry that is used refuses.
        template <class...> inline constexpr bool big_endian_refused = false;

        template <class T>
        consteval bool no_arena_container();

        template <class C, std::size_t... I>
        consteval bool members_no_arena_container(std::index_sequence<I...>) {
            return (no_arena_container<typename schema::member_t<C, I>::type>() && ...);
        }

        template <class T>
        consteval bool no_arena_container() {
            using C = std::remove_cv_t<T>;
            if constexpr (fixed_size_scalar<C> || std::is_enum_v<C>) {
                return true;
            } else if constexpr (std::is_array_v<C>) {
                return no_arena_container<std::remove_extent_t<C>>();
            } else if constexpr (is_fixed_string_v<C> || is_fixed_vector_v<C> ||
                                 is_fixed_flat_set_v<C> || is_fixed_flat_map_v<C>) {
                return false;
            } else if constexpr (std::is_class_v<C>) {
                return members_no_arena_container<C>(std::make_index_sequence<schema::member_count_v<C>>{});
            } else {
                return false;
            }
        }

        template <class T>
        consteval bool is_fixed_message() {
            using C = std::remove_cv_t<T>;
            if constexpr (!std::is_class_v<C> || std::is_union_v<C>) return false;
            else if constexpr (!wire_admitted<C>()) return false;
            else if constexpr (!no_arena_container<C>()) return false;
            else return !has_implicit_padding_v<C>;
        }

        // ORs the byte of every bool in v, without a branch: the values are valid when it is 0 or 1.
        template <class T>
        inline unsigned bool_bits(const T& v) noexcept {
            using C = std::remove_cv_t<T>;
            if constexpr (!wire_value_needs_validation_v<C>) {
                return 0;
            } else if constexpr (std::is_same_v<C, bool>) {
                unsigned char b;
                std::memcpy(&b, &v, 1);
                return b;
            } else if constexpr (std::is_array_v<C>) {
                unsigned bits = 0;
                for (const auto& e : v) bits |= bool_bits(e);
                return bits;
            } else {
                return [&]<std::size_t... I>(std::index_sequence<I...>) {
                    return (bool_bits(schema::member_t<C, I>::get(v)) | ... | 0u);
                }(std::make_index_sequence<schema::member_count_v<C>>{});
            }
        }

        inline bool aligned_for(const void* p, std::size_t alignment) noexcept {
            return (reinterpret_cast<std::uintptr_t>(p) & (alignment - 1)) == 0;
        }

        // Never 0: peek_fixed_batch_tag answers 0 for "no batch header".
        template <class T>
        consteval std::uint32_t tag() {
            const std::uint64_t h = wire_schema_hash_v<T>() ^ wire_root_type_id_v<T>();
            const auto t = static_cast<std::uint32_t>(h ^ (h >> 32));
            return t != 0 ? t : 1u;
        }
    } // namespace detail::fixed_msg

    template <class T>
    inline constexpr bool is_fixed_message_v = detail::fixed_msg::is_fixed_message<T>();

    template <class T>
    concept fixed_message = is_fixed_message_v<T>;

    template <fixed_message T>
    inline constexpr std::uint32_t fixed_message_tag_v = detail::fixed_msg::tag<std::remove_cv_t<T>>();

    struct XFixedBatchHeader {
        std::uint32_t count;
        std::uint32_t tag;
    };
    static_assert(sizeof(XFixedBatchHeader) == 8);

    enum class XFixedMessageStatus : std::uint8_t { ok, wrong_size, misaligned, wrong_tag, invalid_value };

    template <class T>
    struct XFixedMessageView {
        const T* record = nullptr;
        XFixedMessageStatus status = XFixedMessageStatus::wrong_size;
        explicit operator bool() const noexcept { return status == XFixedMessageStatus::ok; }
        const T& operator*() const noexcept { return *record; }
        const T* operator->() const noexcept { return record; }
    };

    template <class T>
    struct XFixedBatchView {
        std::span<const T> records;
        XFixedMessageStatus status = XFixedMessageStatus::wrong_size;
        explicit operator bool() const noexcept { return status == XFixedMessageStatus::ok; }
    };

    // `bytes` is 0 when the output was too small or misaligned.
    template <class T>
    struct XFixedBatchSlot {
        std::span<T> records;
        std::size_t bytes = 0;
        explicit operator bool() const noexcept { return bytes != 0; }
    };

    // In 64 bits: on a 32-bit host a received count could wrap to the size of a short batch.
    template <fixed_message T>
    constexpr std::size_t fixed_batch_bytes(std::uint32_t count) noexcept {
        const std::uint64_t bytes = sizeof(XFixedBatchHeader) + std::uint64_t(count) * sizeof(T);
        if constexpr (sizeof(std::size_t) < sizeof(std::uint64_t)) {
            constexpr std::size_t largest = (std::numeric_limits<std::size_t>::max)();
            if (bytes > largest) return largest;
        }
        return static_cast<std::size_t>(bytes);
    }

    // Returns sizeof(T), or 0 when `out` is smaller.
    template <fixed_message T>
    inline std::size_t write_fixed_message(std::span<std::byte> out, const T& value) noexcept {
        XBUFFER_DETAIL_FIXED_MESSAGE_LITTLE_ENDIAN(T);
        if (out.size() < sizeof(T)) return 0;
        std::memcpy(out.data(), &value, sizeof(T));
        return sizeof(T);
    }

    // The header of a batch and the records to fill in place: they hold whatever `out` held, so
    // fill every one before sending. `out` must be aligned for T.
    template <fixed_message T>
    inline XFixedBatchSlot<T> place_fixed_batch(std::span<std::byte> out, std::uint32_t count) noexcept {
        XBUFFER_DETAIL_FIXED_MESSAGE_LITTLE_ENDIAN(T);
        const std::size_t bytes = fixed_batch_bytes<T>(count);
        const bool too_small = out.size() < bytes;
        const bool misaligned = !detail::fixed_msg::aligned_for(out.data(), alignof(T));
        if (too_small | misaligned) [[unlikely]] return {};
        const XFixedBatchHeader h{count, fixed_message_tag_v<T>};
        std::memcpy(out.data(), &h, sizeof h);
        std::byte* first = out.data() + sizeof(XFixedBatchHeader);
        // The nonallocating allocation function implicitly creates the array.
        T* const at = reinterpret_cast<T*>(first);
        T* records = count != 0 ? *static_cast<T(*)[]>(::operator new(std::size_t(count) * sizeof(T), first)) : at;
        return {std::span<T>(records, count), bytes};
    }

    // Returns the bytes written, or 0 when `out` is too small or misaligned or `values` has more
    // than 2^32 - 1 records.
    template <fixed_message T>
    inline std::size_t write_fixed_batch(std::span<std::byte> out, std::span<const T> values) noexcept {
        XBUFFER_DETAIL_FIXED_MESSAGE_LITTLE_ENDIAN(T);
        if (values.size() > (std::numeric_limits<std::uint32_t>::max)()) return 0;
        const auto slot = place_fixed_batch<T>(out, static_cast<std::uint32_t>(values.size()));
        if (!slot) return 0;
        if (!values.empty()) std::memcpy(slot.records.data(), values.data(), values.size_bytes());
        return slot.bytes;
    }

    // Exactly sizeof(T) bytes, aligned for T.
    template <fixed_message T>
    inline XFixedMessageView<T> view_fixed_message(std::span<const std::byte> in) noexcept {
        XBUFFER_DETAIL_FIXED_MESSAGE_LITTLE_ENDIAN(T);
        if (in.size() != sizeof(T)) return {nullptr, XFixedMessageStatus::wrong_size};
        if (!detail::fixed_msg::aligned_for(in.data(), alignof(T))) return {nullptr, XFixedMessageStatus::misaligned};
        const T* p = std::launder(reinterpret_cast<const T*>(in.data()));
        if constexpr (detail::wire_value_needs_validation_v<T>)
            if (detail::fixed_msg::bool_bits(*p) > 1) return {nullptr, XFixedMessageStatus::invalid_value};
        return {p, XFixedMessageStatus::ok};
    }

    // 0 when `in` is shorter than a batch header.
#if XBUFFER_DETAIL_BIG_ENDIAN
    // A template, so that only a call refuses.
    template <class Refused = void>
    std::uint32_t peek_fixed_batch_tag(std::span<const std::byte>) noexcept {
        XBUFFER_DETAIL_FIXED_MESSAGE_LITTLE_ENDIAN(Refused);
        return 0;
    }
#else
    inline std::uint32_t peek_fixed_batch_tag(std::span<const std::byte> in) noexcept {
        if (in.size() < sizeof(XFixedBatchHeader)) return 0;
        XFixedBatchHeader h;
        std::memcpy(&h, in.data(), sizeof h);
        return h.tag;
    }
#endif

    namespace detail::fixed_msg {
        // Why the one check of view_fixed_batch failed, in the order misaligned, wrong_tag, wrong_size.
        template <class T>
        XBUFFER_DETAIL_COLD XFixedMessageStatus batch_failure(std::span<const std::byte> in) noexcept {
            if (!aligned_for(in.data(), alignof(T))) return XFixedMessageStatus::misaligned;
            XFixedBatchHeader h;
            std::memcpy(&h, in.data(), sizeof h);
            if (h.tag != fixed_message_tag_v<T>) return XFixedMessageStatus::wrong_tag;
            return XFixedMessageStatus::wrong_size;
        }
    } // namespace detail::fixed_msg

    // `in`: aligned for T, T's tag, exactly fixed_batch_bytes<T>(count) bytes.
    template <fixed_message T>
    inline XFixedBatchView<T> view_fixed_batch(std::span<const std::byte> in) noexcept {
        XBUFFER_DETAIL_FIXED_MESSAGE_LITTLE_ENDIAN(T);
        if (in.size() < sizeof(XFixedBatchHeader)) [[unlikely]] return {{}, XFixedMessageStatus::wrong_size};
        XFixedBatchHeader h;
        std::memcpy(&h, in.data(), sizeof h);
        const bool tag_ok = h.tag == fixed_message_tag_v<T>;
        const bool size_ok = in.size() == fixed_batch_bytes<T>(h.count);
        const bool aligned = detail::fixed_msg::aligned_for(in.data(), alignof(T));
        if (!(tag_ok & size_ok & aligned)) [[unlikely]] return {{}, detail::fixed_msg::batch_failure<T>(in)};
        // A select rather than a branch: an empty batch has no records to launder.
        const auto* at = reinterpret_cast<const T*>(in.data() + sizeof(XFixedBatchHeader));
        const T* first = h.count != 0 ? std::launder(at) : at;
        const std::span<const T> records(first, h.count);
        if constexpr (detail::wire_value_needs_validation_v<T>) {
            unsigned bits = 0;
            for (const T& v : records) bits |= detail::fixed_msg::bool_bits(v);
            if (bits > 1) return {{}, XFixedMessageStatus::invalid_value};
        }
        return {records, XFixedMessageStatus::ok};
    }
} // namespace xbuffer

#endif // XBUFFER_FIXED_MESSAGE_HPP
