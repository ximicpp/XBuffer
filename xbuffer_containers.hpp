#ifndef XBUFFER_CONTAINERS_HPP
#define XBUFFER_CONTAINERS_HPP

// XString, XVector, XSet, XMap and their core XVectorCore. Part of xbuffer.hpp;
// include that. Semantics: docs/USER_GUIDE.md.

#include "xbuffer_arena.hpp"
#include <cassert>

namespace xbuffer {
    namespace detail {
        template <class T, class... Heads> consteval bool heads_described();  // xbuffer_buffer.hpp

        template <typename T, typename Alloc>
        void reflect_init_all(void* raw, Alloc alloc);

        template <typename T, typename Src, typename Alloc>
        void reflect_transfer_init_all(void* dst, Src&& src, Alloc alloc);

        template <std::size_t Count, typename Fn>
        void static_for(Fn&& fn) {
            if constexpr (Count > 0) {
                [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                    (fn(std::integral_constant<std::size_t, Is>{}), ...);
                }(std::make_index_sequence<Count>{});
            }
        }

        template <typename T, typename BaseFn, typename MemberFn>
        void for_each_reflected_subobject(BaseFn&& on_base, MemberFn&& on_member) {
            static_for<schema::base_count_v<T>>([&](auto index) {
                on_base(index);
            });
            static_for<schema::member_count_v<T>>([&](auto index) {
                on_member(index);
            });
        }

        // Without exceptions the walk stops at the first callback that returns false.
        template <typename T, typename BaseFn, typename MemberFn>
        vstatus for_each_reflected_subobject_v(BaseFn&& on_base, MemberFn&& on_member) {
#if XBUFFER_NO_EXCEPTIONS
            const bool bases = [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                return (bool(on_base(std::integral_constant<std::size_t, Is>{})) && ...);
            }(std::make_index_sequence<schema::base_count_v<T>>{});
            return bases && [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                return (bool(on_member(std::integral_constant<std::size_t, Is>{})) && ...);
            }(std::make_index_sequence<schema::member_count_v<T>>{});
#else
            for_each_reflected_subobject<T>(on_base, on_member);
#endif
        }

        template <typename T>
        concept fixed_size_scalar =
            std::is_same_v<T, bool> ||
            std::is_same_v<T, char> ||
            std::is_same_v<T, signed char> ||
            std::is_same_v<T, unsigned char> ||
            std::is_same_v<T, std::byte> ||
            std::is_same_v<T, int8_t> ||
            std::is_same_v<T, uint8_t> ||
            std::is_same_v<T, int16_t> ||
            std::is_same_v<T, uint16_t> ||
            std::is_same_v<T, int32_t> ||
            std::is_same_v<T, uint32_t> ||
            std::is_same_v<T, int64_t> ||
            std::is_same_v<T, uint64_t> ||
            std::is_same_v<T, float> ||
            std::is_same_v<T, double>;
    } // namespace detail

    using XArena = XBufferCore::arena_header;
    template <typename T>
    using XArenaAllocator = XArenaAllocatorBase<T, XArena>;

    template <typename Elem, typename Arg>
    concept alloc_aware_convertible =
        requires { typename Elem::allocator_type; } &&
        !std::is_same_v<std::decay_t<Arg>, Elem>;

    namespace fixed_detail {
        struct allocator_ref {
            XArena* segment{};

            XArena* arena() const noexcept { return segment; }
        };

        // Detects a dead or replaced reservation after host allocation or a predicate
        // callback. It does not pin the mapping or allow concurrent changes.
        struct StableEraseOwnerWitness {
            XBufferCore::OwnerRecordPtr record;
            const void* head{};
            std::size_t head_bytes{}, head_offset{};
            bool head_in_payload{};

            StableEraseOwnerWitness(const allocator_ref& alloc,
                                    const void* address, std::size_t bytes)
                : head(address), head_bytes(bytes) {
                auto& owner = XBufferCore::owner_from_arena(alloc.segment);
                record = owner.owner_identity(); // made on first use
                const auto base = reinterpret_cast<std::uintptr_t>(record->payload);
                const auto at = reinterpret_cast<std::uintptr_t>(address);
                if (at >= base && at - base < owner.buffer_.size()) {
                    head_in_payload = true;
                    head_offset = at - base;
                }
                validate();
            }

            // Out of line under Clang, whose stable_erase_if loop is 5 % slower with it inline
            // (GCC: 3 % slower out of line).
            XBUFFER_DETAIL_NOINLINE_CLANG void validate() const {
                // Replaced storage gets a new record: the owner field alone says that the
                // payload is live.
                if (!record->owner.load(std::memory_order_acquire)) throw_stale("stable_erase_if owner is no longer live");
                if (!head_in_payload) return;
                const auto size = XBufferCore::owned_record_owner(*record)->buffer_.size();
                if (head_offset > size || head_bytes > size - head_offset)
                    throw_stale("stable_erase_if target is no longer in storage");
            }

            [[noreturn]] XBUFFER_DETAIL_COLD static void throw_stale(const char* what) {
                XBUFFER_THROW(XException(XErrc::invalid_state, what));
            }
        };

        template <typename T> consteval bool stable_erase_supported();
        template <typename T> consteval bool default_construct_reads_binding();
        template <typename T> void stable_erase_relocate(T*, T&) noexcept;
        template <typename T> consteval bool can_relocate_without_allocation();
        template <typename T> void relocate_construct(T* dst, T& src) noexcept;

        template <typename T>
        T* resolve_rel32(const std::int32_t* origin, std::int32_t delta) noexcept {
            if (delta == 0) return nullptr;
            auto* base = reinterpret_cast<const char*>(origin);
            return std::launder(reinterpret_cast<T*>(const_cast<char*>(base + delta)));
        }

        // delta != 0 is known (a head with capacity names a live block).
        template <typename T>
        T* resolve_rel32_live(const std::int32_t* origin, std::int32_t delta) noexcept {
            auto* base = reinterpret_cast<const char*>(origin);
            return std::launder(reinterpret_cast<T*>(const_cast<char*>(base + delta)));
        }

        // 1..16 bytes. Every source byte is loaded before any store: src may overlap dst.
        inline void move_short_bytes(char* dst, const char* src, std::size_t count) noexcept {
            if (count >= 8) {
                std::uint64_t head, tail;
                std::memcpy(&head, src, 8);
                std::memcpy(&tail, src + count - 8, 8);
                std::memcpy(dst, &head, 8);
                std::memcpy(dst + count - 8, &tail, 8);
            } else if (count >= 4) {
                std::uint32_t head, tail;
                std::memcpy(&head, src, 4);
                std::memcpy(&tail, src + count - 4, 4);
                std::memcpy(dst, &head, 4);
                std::memcpy(dst + count - 4, &tail, 4);
            } else {
                const char first = src[0], middle = src[count >> 1], last = src[count - 1];
                dst[0] = first;
                dst[count >> 1] = middle;
                dst[count - 1] = last;
            }
        }

        [[noreturn]] XBUFFER_DETAIL_COLD inline void throw_unbound() {
            XBUFFER_THROW(XException(XErrc::invalid_state, detail::unbound_failure_message));
        }

        [[noreturn]] XBUFFER_DETAIL_COLD inline void throw_rel32_range() {
            XBUFFER_THROW(XException(XErrc::capacity_exceeded, "relative offset exceeds rel32 range"));
        }

        XBUFFER_DETAIL_INLINE void set_rel32(std::int32_t& field, const void* origin, const void* target) {
            if (!target) {
                field = 0;
                return;
            }
            auto delta = static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(target)) -
                         static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(origin));
            if (delta < static_cast<std::ptrdiff_t>(std::numeric_limits<std::int32_t>::min()) ||
                delta > static_cast<std::ptrdiff_t>(std::numeric_limits<std::int32_t>::max())) [[unlikely]] {
                throw_rel32_range();
            }
            field = static_cast<std::int32_t>(delta);
        }

        // `to` takes the block of `from`, at `delta` from its own head.
        template <class Head>
        void take_head(Head& to, Head& from, std::int32_t delta) noexcept {
            to.data_delta = delta;
            to.size_ = from.size_;
            to.capacity_ = from.capacity_;
            from.data_delta = 0;
            from.size_ = 0;
            from.capacity_ = 0;
        }

        // Within one payload, which is below 2^31 bytes, the offset needs no check.
        XBUFFER_DETAIL_INLINE void set_rel32_in_payload(std::int32_t& field, const void* origin,
                                                             const void* target) noexcept {
            static_assert(XBufferCore::MAX_PAYLOAD <= std::size_t(std::numeric_limits<std::int32_t>::max()));
            if constexpr (sizeof(std::intptr_t) == 8) {
                field = static_cast<std::int32_t>(reinterpret_cast<std::intptr_t>(target) -
                                                  reinterpret_cast<std::intptr_t>(origin));
            } else {
                // Unsigned: the two may lie on either side of 2 GiB.
                field = static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(target) -
                                                  reinterpret_cast<std::uintptr_t>(origin));
            }
        }

        inline std::uint32_t round_up_to_alignment(std::uint32_t value,
                                                   std::uint32_t alignment) noexcept {
            return (value + alignment - 1u) & ~(alignment - 1u);
        }

        // A heap string of capacity c owns block_bytes_of(c + 1) bytes, readable in
        // whole words: save_compact_into with assignments relies on it.
        inline std::uint32_t block_bytes_of(std::uint32_t bytes) noexcept {
            return XArena::block_size(bytes);
        }

        inline void* allocate_dynamic_bytes(const allocator_ref& alloc_ref,
                                            std::uint32_t bytes,
                                            std::size_t alignment) {
            auto* arena = alloc_ref.segment;
            if (!arena) {
                XBUFFER_THROW(XException(XErrc::invalid_state, "allocator binding has no arena"));
            }
            if (alignment == 0 || (alignment & (alignment - 1)) != 0 ||
                alignment > XBufferCore::MAX_PAYLOAD) {
                XBUFFER_THROW(XBadAlloc());
            }
            if (bytes > XBufferCore::MAX_PAYLOAD - std::max<std::size_t>(alignment, 8u))
                detail::throw_capacity_exceeded();
            return XBufferCore::owner_from_arena(arena).allocate_block(block_bytes_of(bytes), alignment);
        }

        // allocate_dynamic_bytes for a compile-time alignment of at most 8.
        template <std::size_t Alignment>
        XBUFFER_DETAIL_INLINE void* allocate_dynamic_bytes_aligned(const allocator_ref& alloc_ref,
                                                                        std::uint32_t bytes) {
            static_assert(Alignment != 0 && (Alignment & (Alignment - 1)) == 0);
            if constexpr (Alignment > 8) {
                return allocate_dynamic_bytes(alloc_ref, bytes, Alignment);
            } else {
                auto* owner = XBufferCore::owner_from_arena_noexcept(alloc_ref.segment);
                if (!owner || bytes > XBufferCore::MAX_PAYLOAD - 8u) [[unlikely]]
                    return allocate_dynamic_bytes(alloc_ref, bytes, Alignment); // throws the usual error
                return owner->allocate_block(block_bytes_of(bytes), Alignment);
            }
        }

        // An empty vector's first block (alignment <= 8), published in the head at
        // `data_delta`. Out of line, one copy for all element types; the common
        // outcomes call nothing and keep no frame.
        XBUFFER_DETAIL_NOINLINE inline void* publish_first_block_general(std::int32_t& data_delta, std::uint32_t bytes) {
            auto* const segment = reinterpret_cast<XArena*>(detail::OwnerMap::payload_of(&data_delta));
            if (!segment) [[unlikely]] throw_unbound();
            auto* owner = XBufferCore::owner_from_arena_noexcept(segment);
            void* const block = !owner || bytes > XBufferCore::MAX_PAYLOAD - 8u
                ? allocate_dynamic_bytes(allocator_ref{segment}, bytes, 8u) // throws the usual error
                : owner->allocate_block(block_bytes_of(bytes), 8u);
            set_rel32_in_payload(data_delta, &data_delta, block);
            return block;
        }
        XBUFFER_DETAIL_NOINLINE inline void* publish_first_block_owned(XBufferCore& owner, std::int32_t& data_delta,
                                                                       std::uint32_t bytes) {
            void* const block = owner.allocate_block(block_bytes_of(bytes), 8u);
            set_rel32_in_payload(data_delta, &data_delta, block);
            return block;
        }
        XBUFFER_DETAIL_NOINLINE inline void* publish_first_block(std::int32_t& data_delta, std::uint32_t bytes) {
            auto* const segment = reinterpret_cast<XArena*>(detail::OwnerMap::payload_of(&data_delta));
            auto* const owner = segment ? XBufferCore::owner_from_arena_noexcept(segment) : nullptr;
            // With no free blocks an accessible extent needs only a bump. The bound is
            // the general path's, before rounding to eight bytes.
            if (!owner || bytes - 1u >= XBufferCore::MAX_PAYLOAD - 8u) [[unlikely]]
                return publish_first_block_general(data_delta, bytes);
            void* const block = owner->try_bump_first_at(reinterpret_cast<char*>(segment), (bytes + 7u) & ~7u);
            if (!block) [[unlikely]]
                return publish_first_block_owned(*owner, data_delta, bytes);
            set_rel32_in_payload(data_delta, &data_delta, block);
            return block;
        }

        XBUFFER_DETAIL_INLINE void* allocate_first_chars(const allocator_ref& alloc_ref, std::uint32_t bytes) {
            auto* owner = XBufferCore::owner_from_arena_noexcept(alloc_ref.segment);
            if (!owner || bytes > XBufferCore::MAX_PAYLOAD - 8u) [[unlikely]]
                return allocate_dynamic_bytes(alloc_ref, bytes, alignof(char)); // throws the usual error
            const std::uint32_t block = block_bytes_of(bytes);
            if (void* fresh = owner->try_bump_first(block)) [[likely]] return fresh;
            return owner->allocate_block(block, alignof(char));
        }

        // For a block that may end at the payload's used_end.
        XBUFFER_DETAIL_INLINE void* try_expand_dynamic_tail(const XArena* arena, void* ptr, std::uint32_t old_bytes,
                                                            std::uint32_t new_bytes, std::size_t alignment,
                                                            std::int32_t* head) {
            if (!ptr || old_bytes == 0 || new_bytes == 0 || alignment == 0 ||
                (alignment & (alignment - 1)) != 0 || alignment > XBufferCore::MAX_PAYLOAD ||
                reinterpret_cast<std::uintptr_t>(ptr) % alignment != 0 ||
                new_bytes > XBufferCore::MAX_PAYLOAD - 8u) return nullptr;
            // Without an owner the fresh block's allocation reports it.
            auto* const owner = XBufferCore::owner_from_arena_noexcept(arena);
            return owner ? owner->try_expand_block(ptr, block_bytes_of(old_bytes), block_bytes_of(new_bytes), head)
                         : nullptr;
        }
        // Only a block ending at used_end can grow in place, so that is tested first, at
        // the caller. (In the window of a split buffer, whose header has no used_end, the
        // owner answers.) Returns the block, which has moved when `head` (the distance of
        // a container that holds no heads) lies in a pin scope whose storage ended there;
        // null when it did not grow.
        XBUFFER_DETAIL_INLINE void* try_expand_dynamic_bytes(const allocator_ref& alloc_ref,
                                                             void* ptr, std::uint32_t old_bytes,
                                                             std::uint32_t new_bytes,
                                                             std::size_t alignment, std::int32_t* head = nullptr) {
            const auto* arena = alloc_ref.segment;
            if (!arena || reinterpret_cast<std::uintptr_t>(ptr) - reinterpret_cast<std::uintptr_t>(arena) +
                              block_bytes_of(old_bytes) < arena->used_end) return nullptr;
            return try_expand_dynamic_tail(arena, ptr, old_bytes, new_bytes, alignment, head);
        }

        inline void retire_dynamic_bytes(const allocator_ref& alloc_ref,
                                         void* ptr, std::uint32_t bytes) noexcept {
            if (!ptr || bytes == 0) return;
            if (auto* owner = XBufferCore::owner_from_arena_noexcept(alloc_ref.segment))
                owner->retire_block(ptr, block_bytes_of(bytes));
        }

        // A fresh block, `fill` (moves the live run in, publishes, returns the old
        // block; must not throw), then the old block retired. The owner is read again
        // for that, since new_handler may move the Core.
        template <typename Fill>
        XBUFFER_DETAIL_INLINE void regrow_dynamic_bytes(const allocator_ref& alloc_ref,
                                                             std::uint32_t old_bytes, std::uint32_t new_bytes,
                                                             std::size_t alignment, Fill&& fill) {
            auto* arena = alloc_ref.segment;
            auto* owner = XBufferCore::owner_from_arena_noexcept(arena);
            if (!owner || alignment == 0 || (alignment & (alignment - 1)) != 0 ||
                alignment > XBufferCore::MAX_PAYLOAD ||
                new_bytes > XBufferCore::MAX_PAYLOAD - std::max<std::size_t>(alignment, 8u)) [[unlikely]] {
                (void)allocate_dynamic_bytes(alloc_ref, new_bytes, alignment); // throws the usual error
            }
            void* fresh = owner->allocate_block(block_bytes_of(new_bytes), alignment);
            void* old = fill(fresh);
            if (old && old_bytes != 0)
                if (auto* now = XBufferCore::owner_from_arena_noexcept(arena))
                    now->retire_block(old, block_bytes_of(old_bytes));
        }

        template <class E> std::true_type deep_is_vector(const XVectorCore<E>*);
        std::false_type deep_is_vector(...);

        // An upper bound of the payload bytes a deep copy of `value` takes beyond its own
        // slot. Tight: for fresh copies of described payloads, without spare capacity.
        template <bool Tight = false, class T>
        std::size_t deep_bytes(const T& value) noexcept;
        template <bool Tight, class T, std::size_t... I>
        std::size_t deep_member_bytes(const T& value, std::index_sequence<I...>) noexcept {
            return (std::size_t(0) + ... + deep_bytes<Tight>(schema::member_t<T, I>::get(value)));
        }
        template <bool Tight, class T, std::size_t... I>
        std::size_t deep_base_bytes(const T& value, std::index_sequence<I...>) noexcept {
            return (std::size_t(0) + ... + deep_bytes<Tight>(static_cast<const schema::base_t<T, I>&>(value)));
        }
        template <bool Tight, class T>
        std::size_t deep_bytes(const T& value) noexcept {
            using U = std::remove_cvref_t<T>;
            if constexpr (std::is_base_of_v<XString, U>) {
                if constexpr (Tight)
                    return value.size() <= U::inline_max ? 0 : block_bytes_of(value.size() + 1u);
                return value.size() == 0 ? 0 : std::size_t(value.size()) + 24u;
            } else if constexpr (!Tight && std::is_convertible_v<const U&, std::string_view> && !std::is_arithmetic_v<U>) {
                const std::string_view view = value;
                return view.size() + 24u;
            } else if constexpr (std::is_trivially_copyable_v<U>) {
                return 0;
            } else if constexpr (decltype(deep_is_vector(static_cast<const U*>(nullptr)))::value) {
                using E = typename U::value_type;
                auto bytes = std::size_t(value.size()) * sizeof(E);
                if constexpr (Tight && alignof(E) <= 8) bytes = (bytes + 7u) & ~std::size_t(7);
                else bytes += alignof(E) + 24u;
                if constexpr (!std::is_trivially_copyable_v<E>)
                    for (const auto& element : value) bytes += deep_bytes<Tight>(element);
                return bytes;
            } else if constexpr (Tight && std::is_array_v<U>) {
                std::size_t bytes = 0;
                for (const auto& e : value) bytes += deep_bytes<true>(e);
                return bytes;
            } else if constexpr (std::is_class_v<U> && schema::is_described_v<U>) {
                return deep_base_bytes<Tight>(value, std::make_index_sequence<schema::base_count_v<U>>{}) +
                       deep_member_bytes<Tight>(value, std::make_index_sequence<schema::member_count_v<U>>{});
            } else {
                return 0;
            }
        }
        template <class E>
        constexpr std::size_t array_bytes(std::size_t count) noexcept {
            // Saturates past the payload limit (any such request fails).
            if constexpr (sizeof(std::size_t) == 8) {
                if (std::uint64_t(count) > (std::uint64_t(1) << 32)) return static_cast<std::size_t>(std::uint64_t(1) << 40);
            } else {
                if (count > (XBufferCore::MAX_PAYLOAD - alignof(E) - 24u) / sizeof(E)) return std::size_t(0x80000000u);
            }
            return count * sizeof(E) + alignof(E) + 24u;
        }
        // 4 elements and at least 32 bytes, so that 5 to 8 small scalars fit without a
        // second block. reserve() and range assigns size exactly.
        template <class E>
        constexpr std::uint32_t first_capacity() noexcept {
            return sizeof(E) >= 8u ? 4u : static_cast<std::uint32_t>(32u / sizeof(E));
        }
        template <class E>
        constexpr std::size_t next_capacity(std::size_t capacity) noexcept {
            return capacity ? capacity * 2u : first_capacity<E>();
        }
        // Whether resize() grows in small steps as push_back does: not where a growth
        // copies its elements deeply, and not for an E that contains itself.
        template <class E>
        consteval bool grows_in_steps() {
            if constexpr (alignof(E) > 8 || !can_relocate_without_allocation<E>()) return false;
            else if constexpr (std::is_trivially_copyable_v<E>) return true;
            else return detail::heads_described<E>();
        }
        // Less than an eighth more: resize() then takes the block push_back would, so
        // that many small steps stay linear; a larger one sizes exactly.
        template <class E>
        constexpr bool small_step(std::size_t capacity, std::size_t count) noexcept {
            if constexpr (!grows_in_steps<E>()) return false;
            else return count > capacity && std::uint64_t(count) * 8u < std::uint64_t(capacity) * 9u;
        }
        template <class E>
        constexpr std::size_t grow_bytes(std::size_t capacity) noexcept {
            return array_bytes<E>(next_capacity<E>(capacity));
        }
        // A full container builds an element with heads in a block of its own first
        // (with_staged). 0 where the margin of array_bytes holds that block.
        template <class E>
        constexpr std::size_t stage_bytes(std::size_t capacity) noexcept {
            if constexpr (std::is_trivially_copyable_v<E>) {
                return 0;
            } else {
                constexpr std::size_t padding = alignof(E) > 8 ? 2u * (alignof(E) - 8u) : 0u;
                const auto block = [](std::size_t bytes) { return (bytes + 7u) & ~std::size_t(7u); };
                const std::size_t both = block(capacity * 2u * sizeof(E)) + block(sizeof(E)) + padding;
                const std::size_t grown = grow_bytes<E>(capacity);
                return both > grown ? both - grown : 0u;
            }
        }

        // What inserting one E built from `args` takes besides the array.
        template <class E, class... Args>
        std::size_t insert_extra(const Args&... args) noexcept {
            if constexpr (std::is_trivially_copyable_v<E>) return 0;
            else return array_bytes<E>(1) + (std::size_t(0) + ... + deep_bytes(args));
        }

        // A tail block grows in place. No credit for free blocks: they may not fit.
        inline std::size_t block_growth_bytes(const XBufferCore& owner, const void* data,
                                              std::uint32_t old, std::uint32_t fresh) noexcept {
            const auto* arena = owner.arena();
            const auto end = data ? reinterpret_cast<std::uintptr_t>(data) -
                reinterpret_cast<std::uintptr_t>(arena) + old : 0;
            if (end == arena->used_end && fresh - old <= owner.raw_maximum() - arena->used_end)
                return fresh - old;
            return fresh;
        }

        inline std::size_t growth_bytes(const XBufferCore& owner, const XString& s, std::size_t requested) noexcept;
        XBUFFER_DETAIL_INLINE void publish_first_chars(XString& s, void* raw, const char* src,
                                                       std::uint32_t count, std::uint32_t cap) noexcept;

        // A non-relocatable prefix is copied while the original is live: budget the
        // whole operation without spending one hole twice.
        template <class E>
        inline std::size_t staged_bytes(const XVectorCore<E>& v, std::size_t count) noexcept {
            if (count > (XBufferCore::MAX_PAYLOAD - 8u) / sizeof(E))
                return XBufferCore::MAX_PAYLOAD + 1u;
            auto bytes = array_bytes<E>(count);
            if constexpr (alignof(E) <= 8 && !default_construct_reads_binding<E>())
                bytes = block_bytes_of(static_cast<std::uint32_t>(count * sizeof(E)));
            if constexpr (!can_relocate_without_allocation<E>()) {
                for (const auto& element : v) {
                    const auto extra = deep_bytes<true>(element);
                    if (bytes > XBufferCore::MAX_PAYLOAD || extra > XBufferCore::MAX_PAYLOAD - bytes)
                        return XBufferCore::MAX_PAYLOAD + 1u;
                    bytes += extra;
                }
            }
            return bytes;
        }

        template <class E>
        inline std::size_t growth_bytes(const XBufferCore& owner, const XVectorCore<E>& v,
                                        std::size_t requested) noexcept {
            if (requested <= v.capacity()) return 0;
            if (requested > (XBufferCore::MAX_PAYLOAD - 8u) / sizeof(E)) return XBufferCore::MAX_PAYLOAD + 1u;
            if constexpr (alignof(E) > 8 || !can_relocate_without_allocation<E>()) {
                return staged_bytes(v, requested);
            } else {
                const auto fresh = block_bytes_of(static_cast<std::uint32_t>(requested * sizeof(E)));
                if (!v.capacity()) return block_growth_bytes(owner, nullptr, 0, fresh);
                return block_growth_bytes(owner, v.data(),
                    block_bytes_of(static_cast<std::uint32_t>(v.capacity() * sizeof(E))), fresh);
            }
        }

        // Null for a container whose block holds heads (XBufferCore::carry_tail).
        template <class E>
        XBUFFER_DETAIL_INLINE std::int32_t* carried_head(XVectorCore<E>& v) noexcept {
            if constexpr (std::is_trivially_copyable_v<E>) return &v.data_delta;
            else return nullptr;
        }
        struct HeldBlock {
            const void* at;
            std::uint32_t bytes;
            std::int32_t* head;
        };
        template <class E>
        HeldBlock held_block(XVectorCore<E>& v) noexcept {
            return {v.data(), v.capacity() == 0 ? 0u : block_bytes_of(static_cast<std::uint32_t>(v.capacity() * sizeof(E))),
                    carried_head(v)};
        }
        inline HeldBlock held_block(XString& s) noexcept;
        // What the image grows by when `head`'s container grows by `bytes`. The last block
        // past the end of a pin scope's storage is carried into a window now, where it
        // grows in place; when it cannot be, the operation takes a fresh block.
        template <class Head>
        std::size_t carry_growth(XBufferCore& owner, Head& head, std::size_t bytes) noexcept {
            const HeldBlock held = held_block(head);
            if (bytes != 0 && held.bytes != 0 && bytes <= XBufferCore::MAX_PAYLOAD - held.bytes &&
                owner.ends_blocks(held.at, held.bytes) && owner.leaves_scope_storage(bytes)) [[unlikely]] {
                const auto fresh = static_cast<std::uint32_t>(bytes + held.bytes);
                if (!held.head || !owner.carry_tail(held.at, held.bytes, fresh, *held.head)) return fresh;
            }
            return bytes;
        }

        // The source stays readable until a replacement is built: a whole hole is
        // usable, a tail delta is not.
        template <class E>
        inline std::size_t replacement_bytes(const XBufferCore& owner, const XVectorCore<E>& v,
                                             std::size_t count) noexcept {
            if (count > (XBufferCore::MAX_PAYLOAD - 8u) / sizeof(E)) return XBufferCore::MAX_PAYLOAD + 1u;
            if constexpr (alignof(E) > 8 || !can_relocate_without_allocation<E>() ||
                          default_construct_reads_binding<E>()) return staged_bytes(v, count);
            const auto bytes = block_bytes_of(static_cast<std::uint32_t>(count * sizeof(E)));
            return block_growth_bytes(owner, nullptr, 0, bytes);
        }

        struct BlockRequest { std::size_t capacity; };
        struct Replacement { std::size_t capacity; };

        // Growth at the maximum. Containers double. When the doubled block passes the
        // buffer's maximum, a block that ends the image grows in place by half of what
        // is left, another one takes no more than the write needs. Only asked after the
        // doubled block was refused.
        struct Refit {
            std::uint32_t capacity = 0;  // elements (characters); 0: `need` does not fit
            std::uint32_t bytes = 0;     // what the image grows by; 0: a free block takes it
            bool in_place = false;       // the last block grows by `bytes`
        };
        // `old` and `need` are block sizes, `extra` payload bytes the write takes
        // besides. `carried`: the block may go on in a window (carry_growth).
        inline Refit refit_block(XBufferCore& owner, const void* data, std::uint32_t old,
                                 std::uint32_t need, std::size_t extra, bool carried) noexcept {
            const auto used = owner.arena()->used_end;
            const std::size_t rest = owner.raw_maximum() - used;
            if (extra > rest) return {};
            const auto left = static_cast<std::uint32_t>(rest - extra) & ~7u;
            const auto end = data ? reinterpret_cast<std::uintptr_t>(data) -
                reinterpret_cast<std::uintptr_t>(owner.arena()) + old : 0;
            const bool tail = end == used;
            // `extra` too: a window opened for it would leave the block behind.
            const auto in_place = [&](std::uint32_t more) {
                return tail && more <= left &&
                       (carried || !owner.leaves_scope_storage(more + static_cast<std::uint32_t>(extra)));
            };
            // Doubled after all: the write may take less than it asked for, or find a
            // free block.
            const std::uint32_t doubled = (std::max)(need, 2u * old);
            if (in_place(doubled - old)) return {doubled, doubled - old, true};
            if (owner.holds_free_block(doubled)) return {doubled, 0};
            if (doubled <= left) return {doubled, doubled};
            if (in_place(need - old)) {
                const auto half = (left / 2u) & ~7u;
                const auto more = half > need - old && in_place(half) ? half : need - old;
                return {old + more, more, true};
            }
            if (owner.holds_free_block(need)) return {need, 0};
            return need <= left ? Refit{need, need} : Refit{};
        }
        // Types whose growth copies deeply have no smaller block.
        inline Refit refit_capacity(XBufferCore& owner, const XString& s, std::size_t need,
                                    std::size_t extra = 0) noexcept;
        template <class E>
        Refit refit_capacity(XBufferCore& owner, const XVectorCore<E>& v, std::size_t need,
                             std::size_t extra = 0) noexcept {
            if constexpr (alignof(E) > 8 || !can_relocate_without_allocation<E>()) {
                return {};
            } else {
                if (need > (XBufferCore::MAX_PAYLOAD - 8u) / sizeof(E)) return {};
                const std::uint32_t cap = v.capacity();
                Refit fit = refit_block(owner, cap ? v.data() : nullptr,
                                        cap ? block_bytes_of(static_cast<std::uint32_t>(cap * sizeof(E))) : 0u,
                                        block_bytes_of(static_cast<std::uint32_t>(need * sizeof(E))), extra,
                                        std::is_trivially_copyable_v<E>);
                fit.capacity /= static_cast<std::uint32_t>(sizeof(E));
                return fit;
            }
        }
        // A last block that leaves its pin scope's storage is carried first.
        template <class Head>
        std::size_t refit_bytes(XBufferCore& owner, Head& head, const Refit& fit) noexcept {
            return fit.in_place ? carry_growth(owner, head, fit.bytes) : fit.bytes;
        }
        // 0 past the format's limit.
        template <class C>
        std::uint32_t capacity_block(std::size_t need) noexcept {
            if constexpr (std::is_base_of_v<XString, C>) {
                return need > XBufferCore::MAX_PAYLOAD - 9u ? 0u : block_bytes_of(static_cast<std::uint32_t>(need + 1u));
            } else {
                using E = typename C::value_type;
                return need > (XBufferCore::MAX_PAYLOAD - 8u) / sizeof(E)
                    ? 0u : block_bytes_of(static_cast<std::uint32_t>(need * sizeof(E)));
            }
        }
        // False for elements whose growth allocates, as a copy does.
        template <class C>
        bool free_block_holds(const XBufferCore& owner, std::size_t capacity) noexcept {
            if constexpr (!std::is_base_of_v<XString, C>) {
                using E = typename C::value_type;
                if constexpr (alignof(E) > 8 || !can_relocate_without_allocation<E>()) return false;
            }
            const std::uint32_t block = capacity_block<C>(capacity);
            return block != 0 && owner.holds_free_block(block);
        }
#if !XBUFFER_NO_EXCEPTIONS
        // In the handler of a refused growth. Any failure but the maximum's is thrown on.
        template <class Head>
        XBUFFER_DETAIL_COLD std::uint32_t refit_or_rethrow(const Head& head, std::size_t need, const XBadAlloc& refused) {
            auto* segment = reinterpret_cast<XArena*>(detail::OwnerMap::payload_of(&head));
            auto* owner = segment ? XBufferCore::owner_from_arena_noexcept(segment) : nullptr;
            if (!owner || refused.code() != XErrc::capacity_exceeded) throw;
            const Refit fit = refit_capacity(*owner, head, need);
            if (fit.capacity == 0) throw;
            return fit.capacity;
        }
#endif
#if XBUFFER_NO_EXCEPTIONS
        template <class Head, class Request>
        bool soft_growth_slow(const Head* head, Request request, std::size_t need, std::size_t extra) noexcept;
#endif
        // grow(doubled), or refit() when that passes the maximum. Without exceptions the
        // growth's preflight has made the choice; it is made again when the element built
        // in between grew a container of its own.
        template <class Head, class Grow, class Refit>
        XBUFFER_DETAIL_INLINE void grow_or_refit([[maybe_unused]] const Head& head, std::uint32_t doubled,
                                                 [[maybe_unused]] std::size_t need, Grow&& grow, Refit&& refit) {
#if XBUFFER_NO_EXCEPTIONS
            auto& state = detail::soft_fail_state();
            std::uint32_t cap = 0;
            if (state.depth != 0) {
                if (state.refit_for != &head) [[unlikely]] (void)soft_growth_slow(&head, BlockRequest{doubled}, need, 0);
                state.refit_for = nullptr;
                cap = state.refit;
            }
            if (cap != 0) [[unlikely]] refit(cap);
            else grow(doubled);
#else
            std::uint32_t cap = 0;
            try {
                grow(doubled);
                return;
            } catch (const XBadAlloc& refused) {
                cap = refit_or_rethrow(head, need, refused);
            }
            refit(cap);
#endif
        }

#if XBUFFER_NO_EXCEPTIONS
        // In a fail-soft region (pin scope or proxy operation, no-exception builds) an
        // operation first checks that its allocations fit without moving the payload. If
        // not, it records the failure and returns without effect.
        template <bool Replace = false, class Head>
        XBUFFER_DETAIL_NOINLINE inline bool soft_preflight_slow(const Head* head, std::size_t bytes,
                                                                std::size_t block_alignment) noexcept {
            auto* segment = reinterpret_cast<XArena*>(detail::OwnerMap::payload_of(head));
            auto* owner = segment ? XBufferCore::owner_from_arena_noexcept(segment) : nullptr;
            if (!owner) {
                (void)detail::soft_fail(XErrc::invalid_state, detail::unbound_failure_message);
                return false;
            }
            if constexpr (!std::is_void_v<Head>) {
                if (free_block_holds<Head>(*owner, bytes)) return true;
                if constexpr (Replace) bytes = replacement_bytes(*owner, *head, bytes);
                else bytes = carry_growth(*owner, *const_cast<Head*>(head), growth_bytes(*owner, *head, bytes));
            }
            const XErrc code = block_alignment != 0 ? owner->reserve_block_in_place(bytes, block_alignment)
                                                    : owner->reserve_in_place(bytes);
            if (code == XErrc::ok) return true;
            (void)detail::soft_fail(code);
            return false;
        }
        XBUFFER_DETAIL_INLINE bool soft_preflight(const void* head, std::size_t bytes) noexcept {
            return !detail::soft_fail_active() || soft_preflight_slow(head, bytes, 0);
        }
        // For one block of `bytes` (not rounded): exact, and a free block counts.
        XBUFFER_DETAIL_INLINE bool soft_preflight_block(const void* head, std::size_t bytes,
                                                        std::size_t alignment) noexcept {
            return !detail::soft_fail_active() || soft_preflight_slow(head, bytes, alignment);
        }
        // False when an allocation of `build` failed (its code stays recorded): the
        // caller then releases what was built, as XBUFFER_CATCH does.
        template <class Build>
        bool soft_built(Build&& build) noexcept {
            if (!detail::soft_fail_active()) {
                build();
                return true;
            }
            XErrc code;
            {
                detail::SoftFailScope soft;
                build();
                code = soft.code();
            }
            return code == XErrc::ok || !detail::soft_fail(code);
        }
        // `request` for the doubled block, else the smaller one for `need` elements.
        template <class Head, class Request>
        XBUFFER_DETAIL_NOINLINE bool soft_growth_slow(const Head* head, Request request, std::size_t need,
                                                      std::size_t extra) noexcept {
            auto& state = detail::soft_fail_state();
            state.refit_for = head;
            state.refit = 0;
            auto* segment = reinterpret_cast<XArena*>(detail::OwnerMap::payload_of(head));
            auto* owner = segment ? XBufferCore::owner_from_arena_noexcept(segment) : nullptr;
            if (!owner) {
                (void)detail::soft_fail(XErrc::invalid_state, detail::unbound_failure_message);
                return false;
            }
            std::size_t bytes;
            if constexpr (std::is_same_v<Request, Replacement>) bytes = replacement_bytes(*owner, *head, request.capacity);
            else if constexpr (std::is_same_v<Request, BlockRequest>) {
                if (free_block_holds<Head>(*owner, request.capacity)) return true;
                bytes = carry_growth(*owner, *const_cast<Head*>(head), growth_bytes(*owner, *head, request.capacity));
            } else bytes = request;
            XErrc code = owner->reserve_in_place(bytes);
            if (code == XErrc::capacity_exceeded) {
                Refit fit = refit_capacity(*owner, *head, need, extra);
                if (fit.capacity == 0 && extra != 0) {
                    // The element asks for its blocks itself, and is undone when one has no room.
                    extra = 0;
                    fit = refit_capacity(*owner, *head, need);
                }
                if (fit.capacity != 0) {
                    code = fit.bytes == 0 ? XErrc::ok
                        : owner->reserve_in_place(refit_bytes(*owner, *const_cast<Head*>(head), fit) + extra);
                    if (code == XErrc::ok) state.refit = fit.capacity;
                }
            }
            if (code == XErrc::ok) return true;
            (void)detail::soft_fail(code);
            return false;
        }
        template <class Head, class Request>
        XBUFFER_DETAIL_INLINE bool soft_growth(const Head* head, Request request, std::size_t need,
                                               std::size_t extra) noexcept {
            return !detail::soft_fail_active() || soft_growth_slow(head, request, need, extra);
        }
        template <class Head>
        XBUFFER_DETAIL_INLINE bool soft_preflight(const Head* head, BlockRequest request) noexcept {
            return !detail::soft_fail_active() || soft_preflight_slow(head, request.capacity, 0);
        }
        template <class Head>
        XBUFFER_DETAIL_INLINE bool soft_preflight(const Head* head, Replacement request) noexcept {
            return !detail::soft_fail_active() || soft_preflight_slow<true>(head, request.capacity, 0);
        }
        // Where a failed operation's reference points: a value-initialized T in host
        // memory, per thread. Operations on its containers fail softly too.
        template <class T>
        T& soft_sink() noexcept {
            alignas(T) static thread_local unsigned char storage[sizeof(T)];
            std::memset(storage, 0, sizeof(T));
            // A type with allocator constructors only is used as zero bytes.
            if constexpr (std::is_default_constructible_v<T>) return *::new (static_cast<void*>(storage)) T{};
            else return *std::launder(reinterpret_cast<T*>(storage));
        }
#define XBUFFER_SOFT_PREFLIGHT(head, bytes, ...) \
    do { if (!::xbuffer::fixed_detail::soft_preflight((head), (bytes))) return __VA_ARGS__; } while (0)
// Without exceptions only: with them the condition is not evaluated.
#define XBUFFER_SOFT_PREFLIGHT_IF(cond, head, bytes, ...) \
    do { if (cond) XBUFFER_SOFT_PREFLIGHT(head, bytes, __VA_ARGS__); } while (0)
#define XBUFFER_SOFT_PREFLIGHT_BLOCK(head, bytes, alignment, ...) \
    do { if (!::xbuffer::fixed_detail::soft_preflight_block((head), (bytes), (alignment))) return __VA_ARGS__; } while (0)
// (build) constructs elements of type E; the statements after it release them
// when it failed. With exceptions: (build) alone, its throw is caught.
#define XBUFFER_SOFT_BUILD(E, build, ...) \
    do { if constexpr (std::is_trivially_copyable_v<E>) build; \
         else if (!::xbuffer::fixed_detail::soft_built([&] { build; })) { __VA_ARGS__ } } while (0)
#define XBUFFER_SOFT_PLACED(at) ((at) != this->end())
#define XBUFFER_SOFT_GROWTH_IF(cond, head, bytes, need, extra, ...) \
    do { \
        if ((cond) && !::xbuffer::fixed_detail::soft_growth((head), (bytes), (need), (extra))) return __VA_ARGS__; \
    } while (0)
// Without exceptions a scope runs on after its first failure. Assignment from
// another container then returns without effect: a source which that failure left
// empty would replace live contents. Operations that need no room go on, since a
// loop may wait for their effect.
#define XBUFFER_SOFT_STOP(...) \
    do { if (::xbuffer::detail::soft_fail_failed()) [[unlikely]] return __VA_ARGS__; } while (0)
#else
#define XBUFFER_SOFT_PREFLIGHT(head, bytes, ...) ((void)0)
#define XBUFFER_SOFT_PREFLIGHT_IF(cond, head, bytes, ...) ((void)0)
#define XBUFFER_SOFT_PREFLIGHT_BLOCK(head, bytes, alignment, ...) ((void)0)
#define XBUFFER_SOFT_BUILD(E, build, ...) build
#define XBUFFER_SOFT_PLACED(at) true
#define XBUFFER_SOFT_GROWTH_IF(cond, head, bytes, need, extra, ...) ((void)0)
#define XBUFFER_SOFT_STOP(...) ((void)0)
#endif

        template <typename T>
        void destroy_n(T* ptr, std::uint32_t count) noexcept {
            if constexpr (!std::is_trivially_destructible_v<T>) {
                std::destroy_n(ptr, count);
            }
        }
#if defined(__linux__)

        // On x86-64 glibc one overlapping memmove over tens of KiB is a third slower than
        // 4 KiB chunks. Chunks go low to high, so none overwrites unread bytes.
#if defined(__GLIBC__) && defined(__x86_64__)
        XBUFFER_DETAIL_NOINLINE inline void overlap_move_down_chunked(
                unsigned char* d, const unsigned char* s, std::size_t bytes) noexcept {
            constexpr std::size_t chunk = 4096;
            do {
                std::memmove(d, s, chunk);
                d += chunk;
                s += chunk;
                bytes -= chunk;
            } while (bytes > chunk);
            std::memmove(d, s, bytes);
        }
#endif

        inline void overlap_move_down(void* dst, const void* src, std::size_t bytes) noexcept {
#if defined(__GLIBC__) && defined(__x86_64__)
            if (bytes > 16384) [[unlikely]] {
                overlap_move_down_chunked(static_cast<unsigned char*>(dst),
                                          static_cast<const unsigned char*>(src), bytes);
                return;
            }
#endif
            std::memmove(dst, src, bytes);
        }
#endif

        inline allocator_ref allocator_ref_of(XArena* sm) noexcept {
            return {sm};
        }

        template <typename Alloc>
            requires requires(const Alloc& alloc) { alloc.arena(); }
        inline allocator_ref allocator_ref_of(const Alloc& alloc) noexcept {
            return {alloc.arena()};
        }

        struct stored_allocator_proxy {
            XArena* segment{};

            XArena* arena() const noexcept { return segment; }
        };

        template <typename T, typename Alloc>
        XBUFFER_DETAIL_INLINE void default_construct(T* dst, const Alloc& alloc) {
            if constexpr (std::is_array_v<T>) {
                std::uint32_t built = 0;
                XBUFFER_TRY {
                    for (; built < std::extent_v<T>; ++built) default_construct(&(*dst)[built], alloc);
                } XBUFFER_CATCH(...) {
                    destroy_n(*dst, built);
                    XBUFFER_RETHROW;
                }
            } else if constexpr (requires(const Alloc& value) { T(value); }) {
                std::construct_at(dst, alloc);
            } else if constexpr (!std::is_trivially_copyable_v<T> && std::is_class_v<T>) {
                detail::reflect_init_all<T>(static_cast<void*>(dst), alloc);
            } else {
                std::construct_at(dst);
            }
            detail::scrub_implicit_padding(dst);
        }

        template <typename T, typename Src, typename Alloc>
        void transfer_construct(T* dst, Src&& src, const Alloc& alloc) {
            using CleanSrc = std::remove_reference_t<Src>;
            if constexpr (std::is_array_v<T>) {
                std::uint32_t built = 0;
                XBUFFER_TRY {
                    for (; built < std::extent_v<T>; ++built) transfer_construct(&(*dst)[built], src[built], alloc);
                } XBUFFER_CATCH(...) {
                    destroy_n(*dst, built);
                    XBUFFER_RETHROW;
                }
            } else if constexpr (std::is_trivially_copyable_v<T>) {
                std::construct_at(dst, static_cast<const CleanSrc&>(src));
            } else if constexpr (requires(const CleanSrc& value, const Alloc& alloc_value) {
                T(value, alloc_value);
            }) {
                std::construct_at(dst, static_cast<const CleanSrc&>(src), alloc);
            } else if constexpr (std::is_class_v<T>) {
                detail::reflect_transfer_init_all<T>(
                    static_cast<void*>(dst),
                    static_cast<const CleanSrc&>(src),
                    alloc);
            } else {
                std::construct_at(dst, static_cast<const CleanSrc&>(src));
            }
            detail::scrub_implicit_padding(dst);
        }

        template <typename T, typename Alloc, typename... Args>
        void construct_bound(T* dst, const Alloc& alloc, Args&&... args) {
            if constexpr (sizeof...(Args) == 0) {
                default_construct(dst, alloc);
            } else if constexpr (sizeof...(Args) == 1 &&
                                 (std::is_same_v<T, std::remove_cvref_t<Args>> && ...)) {
                transfer_construct(dst, std::forward<Args>(args)..., alloc);
            } else if constexpr (sizeof...(Args) == 1 &&
                                 (requires { allocator_ref_of(args); } && ...)) {
                std::construct_at(dst, std::forward<Args>(args)...);
            } else if constexpr (requires { T(std::forward<Args>(args)..., alloc); }) {
                std::construct_at(dst, std::forward<Args>(args)..., alloc);
            } else if constexpr (sizeof...(Args) == 1 && requires { T(alloc); } &&
                                 (std::is_assignable_v<T&, Args&&> && ...)) {
                std::construct_at(dst, alloc);
                XBUFFER_TRY {
                    ((*dst = std::forward<Args>(args)), ...);
                } XBUFFER_CATCH(...) {
                    std::destroy_at(dst);
                    XBUFFER_RETHROW;
                }
            } else {
                std::construct_at(dst, std::forward<Args>(args)...);
            }
            detail::scrub_implicit_padding(dst);
        }

        // commit(T&) with a T built by construct(T*) in a block of its own, which goes back
        // afterwards. A construct that fails leaves everything as it was.
        template <typename T, typename Alloc, typename Construct, typename Commit>
        void with_staged([[maybe_unused]] const void* head, const Alloc& alloc, Construct&& construct, Commit&& commit) {
            XBUFFER_SOFT_PREFLIGHT_BLOCK(head, sizeof(T), alignof(T), );
            auto* staged = detail::begin_dynamic_array<T>(
                fixed_detail::allocate_dynamic_bytes(alloc, sizeof(T), alignof(T)), 1u);
            bool built = false;
            XBUFFER_TRY {
                XBUFFER_SOFT_BUILD(T, (construct(staged)), std::destroy_at(staged);
                                   fixed_detail::retire_dynamic_bytes(alloc, staged, sizeof(T)); return;);
                built = true;
                commit(*staged);
            } XBUFFER_CATCH(...) {
                if (built) std::destroy_at(staged);
                fixed_detail::retire_dynamic_bytes(alloc, staged, sizeof(T));
                XBUFFER_RETHROW;
            }
            std::destroy_at(staged);
            fixed_detail::retire_dynamic_bytes(alloc, staged, sizeof(T));
        }

        // Throws, or in a fail-soft region without exceptions records the code; the caller
        // then returns without effect.
        XBUFFER_DETAIL_COLD inline void refuse(XErrc code, const char* why) {
#if XBUFFER_NO_EXCEPTIONS
            if (detail::soft_fail(code, why)) return;
#endif
            XBUFFER_THROW(XException(code, why));
        }
        // Without exceptions an empty T outside the buffer stands in for it.
        template <typename T>
        T& nothing_there(const char* why) {
#if XBUFFER_NO_EXCEPTIONS
            refuse(XErrc::out_of_range, why);
            return soft_sink<T>();
#else
            XBUFFER_THROW(XException(XErrc::out_of_range, why));
#endif
        }

        template <typename Alloc>
        concept names_payload = requires(const Alloc& alloc) { allocator_ref_of(alloc); };
        template <typename T, typename U>
        concept made_from = std::is_same_v<T, std::remove_cvref_t<U>> || std::is_constructible_v<T, U> ||
                            std::is_assignable_v<T&, U>;
        // Not a string literal, whose terminator would become an element.
        template <typename R, typename T>
        concept elements_for = std::ranges::forward_range<R> && made_from<T, std::ranges::range_reference_t<R>> &&
                               !std::is_convertible_v<R, const char*>;
        // What a braced list of T holds: views for strings, which cannot live outside a
        // buffer, and pairs for map entries.
        template <typename T>
        struct listed { using type = T; };
        template <>
        struct listed<XString> { using type = std::string_view; };
        template <typename T>
        using listed_t = typename listed<T>::type;
        template <typename K, typename V>
        struct listed<XKeyValue<K, V>> { using type = std::pair<listed_t<K>, listed_t<V>>; };

        template <typename T>
        concept string_view_like = std::is_convertible_v<T, std::string_view>;

        template <typename T>
        concept has_ordered_member_view = requires(const T& value) {
            { value.view() } -> std::convertible_to<std::string_view>;
        };

        template <typename T>
        struct is_char_array : std::false_type {};

        template <std::size_t N>
        struct is_char_array<char[N]> : std::true_type {};

        template <std::size_t N>
        struct is_char_array<const char[N]> : std::true_type {};

        template <typename T>
        inline constexpr bool is_char_array_v = is_char_array<std::remove_cvref_t<T>>::value;

        template <typename T>
        concept ordered_string_like =
            has_ordered_member_view<T> ||
            std::is_same_v<std::remove_cvref_t<T>, std::string_view> ||
            std::is_convertible_v<T, const char*> ||
            is_char_array_v<T> ||
            std::is_convertible_v<T, std::string_view>;

        template <typename T>
            requires has_ordered_member_view<T>
        inline std::string_view ordered_view(const T& value) noexcept {
            return std::string_view(value.view());
        }

        inline std::string_view ordered_view(std::string_view value) noexcept {
            return value;
        }

        inline std::string_view ordered_view(const char* value) noexcept {
            return value ? std::string_view(value) : std::string_view{};
        }

        template <std::size_t N>
        inline std::string_view ordered_view(const char (&value)[N]) noexcept {
            return std::string_view(value);
        }

        template <string_view_like T>
            requires (!has_ordered_member_view<T> &&
                      !std::is_same_v<std::remove_cvref_t<T>, std::string_view> &&
                      !std::is_convertible_v<T, const char*> &&
                      !is_char_array_v<T>)
        inline std::string_view ordered_view(const T& value) noexcept {
            return std::string_view(value);
        }

        // Clang resolves `a < b` to the enum's ADL operator<=>, GCC to the builtin
        // operator<. Calling <=> gives the same key order on every compiler.
        template <typename L, typename R>
        concept enum_ordered_by_spaceship_only =
            std::is_enum_v<L> && std::is_same_v<L, R> &&
            requires(const L& a, const R& b) { operator<=>(a, b); } &&
            !requires(const L& a, const R& b) { operator<(a, b); };

        template <typename T>
        inline constexpr bool standard_int_v =
            std::is_integral_v<T> &&
            !std::is_same_v<std::remove_cv_t<T>, bool> &&
            !std::is_same_v<std::remove_cv_t<T>, char> &&
            !std::is_same_v<std::remove_cv_t<T>, char8_t> &&
            !std::is_same_v<std::remove_cv_t<T>, char16_t> &&
            !std::is_same_v<std::remove_cv_t<T>, char32_t> &&
            !std::is_same_v<std::remove_cv_t<T>, wchar_t>;

        template <typename L, typename R>
        bool ordered_less(const L& lhs, const R& rhs) {
            if constexpr (ordered_string_like<L> && ordered_string_like<R>) {
                return ordered_view(lhs) < ordered_view(rhs);
            } else if constexpr (enum_ordered_by_spaceship_only<L, R>) {
                return (lhs <=> rhs) < 0;
            } else if constexpr (standard_int_v<L> && standard_int_v<R> &&
                                 std::is_signed_v<L> != std::is_signed_v<R>) {
                return std::cmp_less(lhs, rhs);
            } else {
                return lhs < rhs;
            }
        }

        // Every comparison with a NaN is false, so the flat array cannot place it. Tested
        // on the bits: -ffast-math cannot fold it.
        template <typename K, typename Arg>
        XBUFFER_DETAIL_INLINE bool nan_key(const Arg& key) noexcept {
            static_assert(std::is_floating_point_v<K>);
            if constexpr (!std::is_arithmetic_v<std::remove_cvref_t<Arg>>) {
                return false;
            } else {
                const K k = static_cast<K>(key);
                if constexpr (sizeof(K) == 4) {
                    return (std::bit_cast<std::uint32_t>(k) & 0x7fffffffu) > 0x7f800000u;
                } else {
                    static_assert(sizeof(K) == 8, "XSet/XMap: floating-point keys are float or double");
                    return (std::bit_cast<std::uint64_t>(k) & 0x7fffffffffffffffull) > 0x7ff0000000000000ull;
                }
            }
        }
        XBUFFER_DETAIL_COLD inline void reject_nan_key() {
            refuse(XErrc::invalid_argument,
                "XSet/XMap: a NaN key is refused (it compares false with every key, so it has no place "
                "in the sorted order)");
        }

        template <typename L, typename R>
        bool ordered_equal(const L& lhs, const R& rhs) {
            if constexpr (ordered_string_like<L> && ordered_string_like<R>) {
                return ordered_view(lhs) == ordered_view(rhs);
            } else if constexpr (standard_int_v<L> && standard_int_v<R> &&
                                 std::is_signed_v<L> != std::is_signed_v<R>) {
                return std::cmp_equal(lhs, rhs);
            } else {
                return lhs == rhs;
            }
        }

        // A number that may change when it is stored as a K: an insertion converts it
        // first, so that the key goes where the stored one belongs.
        template <typename Arg, typename K>
        concept narrowed_key = std::is_arithmetic_v<K> && std::is_arithmetic_v<std::remove_cvref_t<Arg>> &&
                               !requires(const std::remove_cvref_t<Arg>& key) { K{key}; };
        // For floating-point keys the number as it would be stored (0.1 finds the float
        // it became), else the key as it is (2^32 is not the int key 0).
        template <typename K, typename Arg>
        XBUFFER_DETAIL_INLINE decltype(auto) sought_key(const Arg& key) noexcept {
            if constexpr (std::is_floating_point_v<K> && std::is_arithmetic_v<Arg>) return static_cast<K>(key);
            else return static_cast<const Arg&>(key);
        }

        // key(*it) may refer into a temporary *it: both are used within one expression.
        template <typename It, typename S, typename KeyFn>
        bool strictly_ascending(It first, S last, KeyFn key) {
            if (first == last) return true;
            for (It prev = first; ++first != last; prev = first) {
                if (!ordered_less(key(*prev), key(*first))) return false;
            }
            return true;
        }

        // The head of an inline string as two little-endian words: bytes 0..7, then bytes
        // 8..10 with the length byte 0x80 | count. Built in registers: a byte-filled stack
        // buffer reloaded as words stalls store forwarding.
        XBUFFER_DETAIL_INLINE void inline_string_words(const char* src, std::uint32_t count, std::uint64_t& lo,
                                                       std::uint32_t& hi) noexcept {
            if constexpr (detail::host_big_endian) {
                unsigned char bytes[12] = {};
                std::memcpy(bytes, src, count);
                bytes[11] = static_cast<unsigned char>(0x80u | count);
                std::memcpy(&lo, bytes, 8);
                std::memcpy(&hi, bytes + 8, 4);
                return;
            }
            lo = 0;
            hi = 0;
            if (count >= 8) {
                std::memcpy(&lo, src, 8);
                if (count == 10) {
                    std::uint16_t tail;
                    std::memcpy(&tail, src + 8, 2);
                    hi = tail;
                } else if (count == 9) {
                    hi = static_cast<unsigned char>(src[8]);
                }
            } else if (count >= 4) {
                std::uint32_t head, tail;
                std::memcpy(&head, src, 4);
                std::memcpy(&tail, src + count - 4, 4);
                lo = head | (std::uint64_t(tail) << ((count - 4) * 8));
            } else if (count != 0) {
                lo = std::uint64_t(static_cast<unsigned char>(src[0])) |
                     (std::uint64_t(static_cast<unsigned char>(src[count >> 1])) << ((count >> 1) * 8)) |
                     (std::uint64_t(static_cast<unsigned char>(src[count - 1])) << ((count - 1) * 8));
            }
            hi |= (0x80u | count) << 24;
        }

        // The first 8 bytes as a number, bytes past the end as 0. Different numbers have
        // the strings' order, equal ones decide nothing (a string may hold '\0').
        XBUFFER_DETAIL_INLINE std::uint64_t leading_bytes(const XString& value) noexcept;
        XBUFFER_DETAIL_INLINE std::uint64_t leading_bytes(std::string_view value) noexcept {
            std::uint64_t head;
            if (value.size() >= 8) {
                std::memcpy(&head, value.data(), 8);
            } else {
                std::uint32_t rest;
                inline_string_words(value.data(), static_cast<std::uint32_t>(value.size()), head, rest);
            }
            return detail::host_big_endian ? head : detail::byteswap64(head);
        }
        template <typename T>
        XBUFFER_DETAIL_INLINE std::uint64_t leading_bytes_of(const T& value) noexcept {
            if constexpr (std::is_base_of_v<XString, T>) return leading_bytes(value);
            else return leading_bytes(ordered_view(value));
        }

        template <typename Elem, typename KeyLike, typename KeyFn>
        std::uint32_t lower_bound_index(const Elem* data, std::uint32_t size,
                                        const KeyLike& key, KeyFn&& key_fn) {
            if constexpr (std::is_scalar_v<std::remove_cvref_t<decltype(key_fn(*data))>> &&
                          std::is_scalar_v<KeyLike>) {
                // Scalar keys: branch-free halving; random keys mispredict half the loop's branches.
                if (size == 0) return 0;
                const Elem* base = data;
                std::uint32_t n = size;
                while (n > 1) {
                    const std::uint32_t half = n / 2;
                    base = ordered_less(key_fn(base[half - 1]), key) ? base + half : base;
                    n -= half;
                }
                return static_cast<std::uint32_t>(base - data) +
                       static_cast<std::uint32_t>(ordered_less(key_fn(*base), key));
            }
            const auto search = [&](auto&& below) XBUFFER_DETAIL_LAMBDA_INLINE {
                std::uint32_t first = 0;
                std::uint32_t count = size;
                while (count > 0) {
                    std::uint32_t step = count / 2;
                    std::uint32_t mid = first + step;
                    if (below(key_fn(data[mid]))) {
                        first = mid + 1;
                        count -= step + 1;
                    } else {
                        count = step;
                    }
                }
                return first;
            };
            using Stored = std::remove_cvref_t<decltype(key_fn(*data))>;
            if constexpr (ordered_string_like<Stored> && ordered_string_like<KeyLike>) {
                // The first 8 bytes decide most steps without a call to memcmp.
                const std::string_view sought = ordered_view(key);
                const std::uint64_t head = leading_bytes(sought);
                return search([&](const Stored& stored) XBUFFER_DETAIL_LAMBDA_INLINE {
                    const std::uint64_t stored_head = leading_bytes_of(stored);
                    return stored_head != head ? stored_head < head : ordered_view(stored) < sought;
                });
            } else {
                return search([&](const Stored& stored) XBUFFER_DETAIL_LAMBDA_INLINE {
                    return ordered_less(stored, key);
                });
            }
        }

        // The position of `key`, which is <= the last of `size` (>= 1) elements. Always
        // inlined: else Clang stops inlining XSet::insert.
        template <typename Elem, typename KeyLike, typename KeyFn>
        std::uint32_t insert_index_below_last(const Elem* data, std::uint32_t size,
                                              const KeyLike& key, KeyFn&& key_fn) {
            if constexpr (std::is_scalar_v<std::remove_cvref_t<decltype(key_fn(*data))>> &&
                          std::is_scalar_v<KeyLike>) {
                return lower_bound_index(data, size, key, key_fn);
            } else {
                return lower_bound_index(data, size - 1, key, key_fn);
            }
        }
    } // namespace fixed_detail

    template <typename K, typename V>
    struct XKeyValue {
        using first_type = K;
        using second_type = V;
        K first{};
        V second{};
    };

    // N bytes a record keeps for fields of later versions (docs/SCHEMA_EVOLUTION.md).
    // A program writes zeros and never reads them; a newer peer keeps fields there.
    template <std::size_t N>
    struct XSpare {
        static_assert(N > 0, "XSpare<N>: reserve at least one byte");
        std::uint8_t bytes[N]{};
    };

    // A library enum on purpose: no user value converts to it, so XOptional<int>{5} and
    // brace elision into an enclosing record (Unit{1, 100}) do not compile.
    enum class XOptionalState : std::uint8_t { absent = 0, present = 1 };

    // An optional T in place: { head_[alignof(T)], value_ } (docs/WIRE_FORMAT.md).
    // head_[0] is the state; any value but `present` reads as absent. value_ always
    // holds a valid T (T{} when absent), and every library walk visits it. All-zero
    // bytes are absent, so a later version may take an XOptional from XSpare bytes.
    // Writing through operator* does not change the state.
    template <class T>
    struct XOptional {
        static_assert(!std::is_array_v<T>,
            "XOptional<T>: T is a built-in array; use std::array<E, N>");
        static_assert(!std::is_reference_v<T>, "XOptional<T>: T cannot be a reference");
        static_assert(!std::is_const_v<T> && !std::is_volatile_v<T>,
            "XOptional<T>: T cannot be const or volatile");
        static_assert(!std::is_same_v<T, XSpare<sizeof(T)>>,
            "XOptional<T>: T cannot be XSpare (spare bytes are never a value)");

        using value_type = T;
        XOptionalState head_[alignof(T)]{};
        T value_{};

        constexpr bool has_value() const noexcept { return head_[0] == XOptionalState::present; }
        constexpr explicit operator bool() const noexcept { return has_value(); }
        // The value; T{} when absent.
        constexpr const T& operator*() const noexcept { return value_; }
        constexpr T& operator*() noexcept { return value_; }
        constexpr const T* operator->() const noexcept { return &value_; }
        constexpr T* operator->() noexcept { return &value_; }
        constexpr T value_or(const T& fallback) const noexcept
            requires std::is_trivially_copyable_v<T> {
            return has_value() ? value_ : fallback;
        }
        std::string_view value_or(std::string_view fallback) const noexcept
            requires std::is_same_v<T, XString> {
            return has_value() ? value_.view() : fallback;
        }
        const T& value() const { return const_cast<XOptional&>(*this).value(); }
        T& value() {
            return has_value() ? value_ : fixed_detail::nothing_there<T>("XOptional::value(): no value");
        }
        bool operator==(std::nullopt_t) const noexcept { return !has_value(); }
        template <class U>
            requires(!std::is_same_v<U, XOptional>) &&
                    requires(const T& v, const U& u) { { v == u } -> std::convertible_to<bool>; }
        bool operator==(const U& u) const { return has_value() && value_ == u; }
        T& emplace() {
            clear_value();
            head_[0] = XOptionalState::present;
            return value_;
        }
        // `u` may be part of the old value. When the assignment fails, an absent value is
        // T{} again and a present one is what the assignment left.
        template <class U>
            requires std::is_assignable_v<T&, U&&>
        T& emplace(U&& u) {
            if constexpr (std::is_trivially_copyable_v<T> || std::is_nothrow_assignable_v<T&, U&&>) {
                value_ = std::forward<U>(u);
            } else {
                XBUFFER_TRY {
                    XBUFFER_SOFT_BUILD(T, (value_ = std::forward<U>(u)), if (!has_value()) clear_value(); return value_;);
                } XBUFFER_CATCH(...) {
                    if (!has_value()) clear_value();
                    XBUFFER_RETHROW;
                }
            }
            head_[0] = XOptionalState::present;
            return value_;
        }
        template <class U>
            requires(!std::is_same_v<std::remove_cvref_t<U>, XOptional> && std::is_assignable_v<T&, U &&>)
        XOptional& operator=(U&& u) {
            emplace(std::forward<U>(u));
            return *this;
        }
        XOptional& operator=(std::nullopt_t) {
            reset();
            return *this;
        }
        void reset() {
            clear_value();
            head_[0] = XOptionalState::absent;
        }
        static constexpr XOptional of(const T& v) noexcept
            requires std::is_trivially_copyable_v<T> {
            XOptional o;
            o.head_[0] = XOptionalState::present;
            o.value_ = v;
            return o;
        }

    private:
        void clear_value() {
            if constexpr (std::is_trivially_copyable_v<T>) {
                value_ = T{};
            } else {
                std::destroy_at(&value_);
                ::new (static_cast<void*>(&value_)) T{};
            }
        }
    };

    // Room an XVariant reserves for alternatives of later versions: it counts toward
    // the storage size and alignment and takes no index (docs/SCHEMA_EVOLUTION.md).
    template <std::size_t N, std::size_t A = (N >= 8 ? 8 : N >= 4 ? 4 : N >= 2 ? 2 : 1)>
    struct XVariantSpare {
        static_assert(N > 0, "XVariantSpare<N, A>: reserve at least one byte");
        static_assert(A == 1 || A == 2 || A == 4 || A == 8, "XVariantSpare<N, A>: A is 1, 2, 4 or 8");
    };

    namespace detail {
        // Defined in xbuffer_wire.hpp; used when XVariant's members are instantiated.
        template <typename T> struct is_wire_admitted_impl;
        template <typename T> struct wire_value_needs_validation;
    } // namespace detail

    namespace variant_detail {
        template <class... Ts> struct list {};
        template <class T> struct is_reserve : std::false_type {};
        template <std::size_t N, std::size_t A> struct is_reserve<XVariantSpare<N, A>> : std::true_type {};
        template <class T> struct storage_of {
            static constexpr std::size_t size = sizeof(T), align = alignof(T);
        };
        template <std::size_t N, std::size_t A> struct storage_of<XVariantSpare<N, A>> {
            static constexpr std::size_t size = N, align = A;
        };
        template <class... Ts>
        inline constexpr std::size_t storage_size = (std::max)({std::size_t(1), storage_of<Ts>::size...});
        template <class... Ts>
        inline constexpr std::size_t storage_align = (std::max)({std::size_t(1), storage_of<Ts>::align...});
        template <class... Ts>
        inline constexpr std::size_t total_size =
            (storage_size<Ts...> + 1 + storage_align<Ts...> - 1) / storage_align<Ts...> * storage_align<Ts...>;
        template <class... Ts>
        inline constexpr std::size_t count = (std::size_t(0) + ... + (is_reserve<Ts>::value ? 0 : 1));
        // 1-based, reserves not counted; 0 when T is not one.
        template <class T, class... Ts>
        consteval std::size_t index_of() {
            std::size_t at = 0, found = 0;
            ((is_reserve<Ts>::value ? void() : (++at, std::is_same_v<T, Ts> && found == 0 ? void(found = at) : void())), ...);
            return found;
        }
        template <class T, class... Ts>
        inline constexpr std::size_t times = (std::size_t(0) + ... + (std::is_same_v<T, Ts> && !is_reserve<Ts>::value ? 1 : 0));
        template <class T>
        inline constexpr bool object_alternative =
            is_reserve<T>::value ||
            (std::is_object_v<T> && !std::is_array_v<T> && !std::is_const_v<T> && !std::is_volatile_v<T>);
        template <class T>
        inline constexpr bool copyable_alternative = is_reserve<T>::value || std::is_trivially_copyable_v<T>;
        template <class T>
        inline constexpr bool aligned_alternative = is_reserve<T>::value || alignof(T) <= 8;
        // An admitted wire type that owns no block and for which every byte pattern is valid.
        template <class T>
        inline constexpr bool in_scope =
            detail::is_wire_admitted_impl<T>::value && !detail::wire_value_needs_validation<T>::value;
    } // namespace variant_detail

    // One of several alternatives in place (docs/WIRE_FORMAT.md):
    //   bytes_[0, storage_size)   the value held; unused bytes are 0
    //   bytes_[storage_size]      index: 0 empty, i + 1 the i-th alternative
    //                             (XVariantSpare entries are not counted)
    //   the rest                  0
    // storage_size is the largest sizeof of alternatives and reserves, the alignment
    // the largest alignof (<= 8). An index above alternative_count (appended later)
    // is opaque: unknown() is true, holds/get_if/visit miss, a relay forwards the bytes.
    template <class... Ts>
    struct alignas(variant_detail::storage_align<Ts...>) XVariant {
        static_assert(variant_detail::count<Ts...> >= 1 && variant_detail::count<Ts...> <= 255,
            "XVariant: 1 to 255 alternatives");
        static_assert(((variant_detail::times<Ts, Ts...> <= 1) && ...),
            "XVariant: an alternative is listed twice");
        static_assert((variant_detail::object_alternative<Ts> && ...),
            "XVariant: an alternative is an object type that is not a built-in array (use "
            "std::array<E, N>), a reference, const or volatile");
        static_assert((variant_detail::copyable_alternative<Ts> && ...),
            "XVariant: an alternative must be a type every byte pattern of which is valid and that "
            "owns no block (no XString, XVector, XSet, XMap or bool at any depth); use a record of "
            "XOptional fields for values with containers");
        static_assert((variant_detail::aligned_alternative<Ts> && ...),
            "XVariant: an alternative has an alignment of at most 8");

        using alternatives = variant_detail::list<Ts...>;   // reserves included, in declared order
        static constexpr std::size_t storage_size = variant_detail::storage_size<Ts...>;
        static constexpr std::size_t alternative_count = variant_detail::count<Ts...>;
        // 1-based, 0 when T is not an alternative.
        template <class T>
        static constexpr std::uint8_t index_of = static_cast<std::uint8_t>(variant_detail::index_of<T, Ts...>());

        std::byte bytes_[variant_detail::total_size<Ts...>]{};

        constexpr std::uint8_t index() const noexcept { return std::to_integer<std::uint8_t>(bytes_[storage_size]); }
        constexpr bool empty() const noexcept { return index() == 0; }
        constexpr bool unknown() const noexcept { return index() > alternative_count; }

        template <class T>
        bool holds() const noexcept {
            check_alternative<T>();
            return index() == index_of<T>;
        }
        template <class T>
        T* get_if() noexcept {
            check_alternative<T>();
            return index() == index_of<T> ? std::launder(reinterpret_cast<T*>(bytes_)) : nullptr;
        }
        template <class T>
        const T* get_if() const noexcept {
            check_alternative<T>();
            return index() == index_of<T> ? std::launder(reinterpret_cast<const T*>(bytes_)) : nullptr;
        }
        // Holds T{args...}, which may refer to the value held now (it is built aside first).
        template <class T, class... A>
        T& emplace(A&&... args) noexcept(noexcept(T{std::forward<A>(args)...})) {
            check_alternative<T>();
            alignas(T) std::byte value[sizeof(T)]{};
            ::new (static_cast<void*>(value)) T{std::forward<A>(args)...};
            std::memcpy(bytes_, value, sizeof(T));
            std::memset(bytes_ + sizeof(T), 0, sizeof(bytes_) - sizeof(T));
            bytes_[storage_size] = std::byte{index_of<T>};
            return *std::launder(reinterpret_cast<T*>(bytes_));
        }
        template <class T>
            requires(variant_detail::index_of<std::remove_cvref_t<T>, Ts...>() != 0)
        XVariant& operator=(const T& value) noexcept {
            emplace<std::remove_cvref_t<T>>(value);
            return *this;
        }
        void reset() noexcept { std::memset(bytes_, 0, sizeof(bytes_)); }

        // f(alternative&), then true; false when empty or unknown. A helper per alternative:
        // MSVC rejects a lambda with if constexpr inside a fold.
        template <class F>
        bool visit(F&& f) {
            const std::uint8_t at = index();
            return (visit_one<Ts>(f, at) || ...);
        }
        template <class F>
        bool visit(F&& f) const {
            const std::uint8_t at = index();
            return (visit_one_const<Ts>(f, at) || ...);
        }

    private:
        template <class T>
        static constexpr void check_alternative() noexcept {
            static_assert(index_of<T> != 0, "XVariant: T is not an alternative of this XVariant");
            static_assert(variant_detail::in_scope<T>,
                "XVariant: an alternative must be a type every byte pattern of which is valid and "
                "that owns no block (no XString, XVector, XSet, XMap or bool at any depth); use "
                "std::uint8_t or an enum instead of bool, and a record of XOptional fields for "
                "values with containers");
        }
        template <class T, class F>
        bool visit_one(F& f, std::uint8_t at) {
            if constexpr (variant_detail::is_reserve<T>::value) {
                return false;
            } else {
                check_alternative<T>();
                if (at != index_of<T>) return false;
                f(*std::launder(reinterpret_cast<T*>(bytes_)));
                return true;
            }
        }
        template <class T, class F>
        bool visit_one_const(F& f, std::uint8_t at) const {
            if constexpr (variant_detail::is_reserve<T>::value) {
                return false;
            } else {
                check_alternative<T>();
                if (at != index_of<T>) return false;
                f(*std::launder(reinterpret_cast<const T*>(bytes_)));
                return true;
            }
        }
    };

    namespace detail {
        // XString::capacity_ on a big-endian host, stored little-endian: an inline string
        // is then the same 12 bytes on every host (contrib/portable converts the rest).
        struct le_capacity {
            std::uint32_t bytes = 0;
            le_capacity() = default;
            constexpr le_capacity(std::uint32_t v) noexcept : bytes(byteswap32(v)) {}
            constexpr operator std::uint32_t() const noexcept { return byteswap32(bytes); }
            constexpr le_capacity& operator=(std::uint32_t v) noexcept { bytes = byteswap32(v); return *this; }
        };
        using xstring_capacity_t = std::conditional_t<host_big_endian, le_capacity, std::uint32_t>;
        static_assert(sizeof(xstring_capacity_t) == 4 && alignof(xstring_capacity_t) == 4);
    } // namespace detail

    namespace fixed_detail {
        template <typename T> void swap_objects(T& a, T& b);   // xbuffer::swap
    }

    // A container head is {data_delta, size_, capacity_}, 12 bytes, 4-aligned. It belongs
    // to the payload it lies in, which is found from the head's address
    // (detail::OwnerMap), never stored in the head.
    class XString {
    public:
        using allocator_type = fixed_detail::allocator_ref;
        using stored_allocator_type = fixed_detail::stored_allocator_proxy;

        // A string of at most inline_max bytes may live in bytes 0..10 of the head: bit 31 of
        // capacity_ marks it, bits 24..30 hold the length, unused inline bytes are 0.
        static constexpr std::uint32_t inline_flag = 0x80000000u;
        static constexpr std::uint32_t inline_max = 10;

        std::int32_t data_delta = 0;
        std::uint32_t size_ = 0;
        detail::xstring_capacity_t capacity_ = 0;   // std::uint32_t; little-endian on every host

        friend void swap(XString& a, XString& b) { fixed_detail::swap_objects(a, b); }
        XString() = default;
        // `alloc` is not stored: the head's address names the payload.
        template <fixed_detail::names_payload Alloc>
        explicit XString(const Alloc& alloc) noexcept(noexcept(fixed_detail::allocator_ref_of(alloc))) {
            static_cast<void>(fixed_detail::allocator_ref_of(alloc));
        }
        XBUFFER_DETAIL_INLINE ~XString() {
            if (is_inline() || data_delta == 0) [[likely]] {
                reset_head();
                return;
            }
            release_live();
        }

        // No copy or move construction: a new object has no buffer to put the content in.
        // Compilers quote the deleted line in their error, so it says what to write instead.
        XString(const XString&) = delete;  // cannot leave its buffer: read it there (const auto&) or copy it into std types; order with XVector::sort(), swap(); add with emplace_back()
        XString(XString&&) = delete;       // cannot leave its buffer: read it there (const auto&) or copy it into std types; order with XVector::sort(), swap(); add with emplace_back()

        template <fixed_detail::string_view_like ViewLike, typename Alloc>
        XString(const ViewLike& value, const Alloc& alloc)
            : XString(alloc) {
            assign(std::string_view(value));
        }

        template <typename Alloc>
        XString(const XString& other, const Alloc& alloc)
            : XString(alloc) {
            *this = other;
        }

        XString& operator=(const XString& other) {
            if (this == &other) return *this;
            XBUFFER_SOFT_STOP(*this);
            if (other.is_inline() && is_inline()) [[likely]] {
                std::memcpy(inline_bytes(), other.inline_bytes(), 12);
                return *this;
            }
            // assign() looks the binding up only when it needs a block.
            assign(other.view());
            return *this;
        }
        XString& operator=(XString&& other) {
            if (this == &other) return *this;
            XBUFFER_SOFT_STOP(*this);
            if (other.is_inline()) {
                release();
                std::memcpy(inline_bytes(), other.inline_bytes(), 12);
                other.reset_head();
                return *this;
            }
            if (auto* const shared = reinterpret_cast<XArena*>(detail::OwnerMap::same_payload(this, &other))) {
                std::int32_t delta = 0;
                fixed_detail::set_rel32(delta, &data_delta, other.data());  // may throw: before the release
                if (!is_inline() && data_delta != 0) release_in(allocator_type{shared});
                fixed_detail::take_head(*this, other, delta);
                return *this;
            }
            return (*this = static_cast<const XString&>(other));
        }

        // Bound = the head lies in a registered payload; each call is one owner-table read.
        bool is_bound() const noexcept { return arena() != nullptr; }

        allocator_type binding() const noexcept {
            return {arena()};
        }

        XBUFFER_DETAIL_INLINE allocator_type bound_binding() const {
            auto* const a = arena();
            if (!a) [[unlikely]] fixed_detail::throw_unbound();
            return {a};
        }

        XBUFFER_DETAIL_INLINE XArena* arena() const noexcept {
            return reinterpret_cast<XArena*>(detail::OwnerMap::payload_of(this));
        }

        stored_allocator_type get_stored_allocator() const noexcept {
            return {arena()};
        }

        bool is_inline() const noexcept { return (capacity_ & inline_flag) != 0; }

        std::size_t owned_extent() const noexcept {
            return is_inline() || capacity_ == 0 ? 0u : std::size_t(capacity_) + 1u;
        }

        char* data() noexcept {
            if (is_inline()) return inline_bytes();
            return fixed_detail::resolve_rel32<char>(&data_delta, data_delta);
        }

        const char* data() const noexcept {
            if (is_inline()) return inline_bytes();
            return fixed_detail::resolve_rel32<const char>(&data_delta, data_delta);
        }

        std::uint32_t size() const noexcept { return is_inline() ? inline_size() : size_; }
        std::uint32_t capacity() const noexcept { return is_inline() ? inline_max : std::uint32_t(capacity_); }
        bool empty() const noexcept { return size() == 0; }

        std::string_view view() const noexcept {
            if (is_inline()) return std::string_view(inline_bytes(), inline_size());
            return data_delta ? std::string_view(
                fixed_detail::resolve_rel32<const char>(&data_delta, data_delta), size_)
                              : std::string_view{};
        }

        operator std::string_view() const noexcept { return view(); }
        operator std::string() const { return std::string(view()); }

        const char* c_str() const noexcept {
            auto* ptr = data();
            return ptr ? ptr : "";
        }

        void clear() noexcept {
            if (is_inline()) {
                store_inline(nullptr, 0);
                return;
            }
            if constexpr (detail::scrub_erased) {
                // M4: old characters never stay behind as spare capacity.
                if (auto* ptr = data()) std::memset(ptr, 0, std::size_t(size_) + 1u);
            } else {
                if (auto* ptr = data()) ptr[0] = '\0';
            }
            size_ = 0;
        }

        void reserve(std::size_t requested) {
            XBUFFER_SOFT_PREFLIGHT(this, fixed_detail::BlockRequest{requested}, );
            if (requested >= XBufferCore::MAX_PAYLOAD) detail::throw_capacity_exceeded();
            auto new_cap = static_cast<std::uint32_t>(requested);
            if (new_cap <= capacity()) return;
            reserve_bound(bound_binding(), new_cap);
        }
        // reserve() for a refit_capacity, whose room the growth's preflight has checked.
        XBUFFER_DETAIL_COLD void reserve_refit(std::uint32_t new_cap) {
            if (new_cap > capacity()) reserve_bound(bound_binding(), new_cap);
        }

    private:
#if defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
        // MSVC emits a CRT self-move over the entire new array, which on a large
        // jump faults in pages that the caller may never use.
        static constexpr std::size_t saved_char_limit = 8192;
        XBUFFER_DETAIL_NOINLINE static void extend_chars(void* storage, std::size_t old_extent,
                                                         std::size_t extent) noexcept {
            assert(old_extent <= saved_char_limit && old_extent < extent);
            // Save the old bytes (with the NUL and any aliased spare bytes) before
            // replacing the array; only use the new array pointer afterwards.
            unsigned char saved[saved_char_limit];
            std::memcpy(saved, storage, old_extent);
            auto* fresh = detail::begin_dynamic_array<char>(storage, extent);
            std::memcpy(fresh, saved, old_extent);
        }
#endif

        void reserve_bound(allocator_type alloc, std::uint32_t new_cap) {
            if (is_inline()) {
                const auto count = inline_size();
                move_to_heap(alloc, inline_bytes(), count, new_cap);
                return;
            }
            if (void* const old_storage = fixed_detail::try_expand_dynamic_bytes(
                    alloc, data(), static_cast<std::uint32_t>(capacity_ + 1),
                    static_cast<std::uint32_t>(new_cap + 1), alignof(char), &data_delta)) {
                const auto extent = std::size_t(new_cap) + 1u;
#if defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
                const auto old_extent = std::size_t(capacity_) + 1u;
                if (old_extent <= saved_char_limit && extent >= 4096 && extent > 2 * old_extent)
                    extend_chars(old_storage, old_extent, extent);
                else
#endif
                    (void)detail::rebuild_dynamic_array<char>(old_storage, extent, size_ + 1u);
                capacity_ = new_cap;
                return;
            }
            auto* new_data = detail::begin_dynamic_array<char>(fixed_detail::allocate_dynamic_bytes(
                alloc, static_cast<std::uint32_t>(new_cap + 1), alignof(char)), std::size_t(new_cap) + 1u);

            if (auto* old_data = data()) {
                if (size_ != 0) std::memcpy(new_data, old_data, size_);
                new_data[size_] = '\0';
                fixed_detail::retire_dynamic_bytes(
                    alloc, old_data, static_cast<std::uint32_t>(capacity_ + 1));
            } else {
                new_data[0] = '\0';
            }

            fixed_detail::set_rel32_in_payload(data_delta, &data_delta, new_data);
            capacity_ = new_cap;
        }

    public:
        XBUFFER_DETAIL_INLINE void assign(std::string_view rhs) {
            if (!try_assign_in_place(rhs)) assign_general(rhs);
        }
        // Nonempty overwrite without allocation. On false nothing changed.
        XBUFFER_DETAIL_INLINE bool try_assign_in_place(std::string_view rhs) noexcept {
            bool inline_head = is_inline();
            if (!inline_head) {
                if (rhs.size() - 1u < capacity_) [[likely]] {
                    // capacity_ != 0 without the inline flag implies a bound head and a live
                    // block. rhs may alias the block (memmove).
                    auto* const chars = fixed_detail::resolve_rel32_live<char>(&data_delta, data_delta);
                    const auto new_size = static_cast<std::uint32_t>(rhs.size());
                    [[maybe_unused]] const auto old_size = size_;
                    std::memmove(chars, rhs.data(), new_size);
                    chars[new_size] = '\0';
                    // M4: zero the old characters after the terminator.
                    if constexpr (detail::scrub_erased)
                        if (old_size > new_size) std::memset(chars + new_size + 1, 0, old_size - new_size);
                    size_ = new_size;
                    return true;
                }
                inline_head = data_delta == 0;
            }
            if (inline_head && rhs.size() - 1u < inline_max) [[likely]] {
                store_inline(rhs.data(), static_cast<std::uint32_t>(rhs.size()));
                return true;
            }
            return false;
        }

    private:
        // Out of line, so that a caller keeps only assign()'s checks and copy inline.
        XBUFFER_DETAIL_NOINLINE void assign_general(std::string_view rhs) {
            if (rhs.size() > inline_max) XBUFFER_SOFT_PREFLIGHT(this, fixed_detail::BlockRequest{rhs.size()}, );
            if (rhs.size() >= XBufferCore::MAX_PAYLOAD) detail::throw_capacity_exceeded();
            if (rhs.empty()) { clear(); return; }
            const auto new_size = static_cast<std::uint32_t>(rhs.size());
            if (is_inline() || data_delta == 0) {
                // rhs may alias the inline bytes: it is read before the head is rewritten.
                if (new_size <= inline_max) {
                    store_inline(rhs.data(), new_size);
                    return;
                }
                move_to_heap_inline(bound_binding(), rhs.data(), new_size, new_size);
                return;
            }
            auto* old_data = data();
            if (new_size <= capacity_) {
                [[maybe_unused]] const auto old_size = size_;
                std::memmove(old_data, rhs.data(), rhs.size());
                if constexpr (detail::scrub_erased) {
                    // M4: zero the terminator and any old characters after it.
                    std::memset(old_data + new_size, 0, std::size_t(old_size > new_size ? old_size - new_size : 0) + 1u);
                } else {
                    old_data[new_size] = '\0';
                }
                size_ = new_size;
                return;
            }

            const auto alloc = binding();
            if (void* const block = fixed_detail::try_expand_dynamic_bytes(
                    alloc, old_data, static_cast<std::uint32_t>(capacity_ + 1),
                    static_cast<std::uint32_t>(new_size + 1), alignof(char), &data_delta)) {
                // A self-view can only fit if it spans the entire old array with its
                // terminator. Preserve it across the restart.
                const bool aliases_old = rhs.data() == block && rhs.size() == std::size_t(capacity_) + 1u;
                const auto extent = std::size_t(new_size) + 1u;
                auto* expanded = aliases_old
                    ? detail::rebuild_dynamic_array<char>(block, extent, size_ + 1u)
                    : detail::begin_dynamic_array<char>(block, extent);
                if (!aliases_old) std::memmove(expanded, rhs.data(), rhs.size());
                expanded[new_size] = '\0';
                size_ = new_size;
                capacity_ = new_size;
                return;
            }
            auto* fresh = detail::begin_dynamic_array<char>(fixed_detail::allocate_dynamic_bytes(
                alloc, static_cast<std::uint32_t>(new_size + 1), alignof(char)), std::size_t(new_size) + 1u);
            std::int32_t incoming_delta = 0;
            XBUFFER_TRY {
                fixed_detail::set_rel32_in_payload(incoming_delta, &data_delta, fresh);
            } XBUFFER_CATCH(...) {
                fixed_detail::retire_dynamic_bytes(
                    alloc, fresh, static_cast<std::uint32_t>(new_size + 1));
                XBUFFER_RETHROW;
            }
            // rhs may alias the old block: read it before the block becomes a free-list node.
            std::memmove(fresh, rhs.data(), rhs.size());
            fresh[new_size] = '\0';
            const auto old_capacity = capacity_;
            data_delta = incoming_delta;
            size_ = new_size;
            capacity_ = new_size;
            fixed_detail::retire_dynamic_bytes(
                alloc, old_data, static_cast<std::uint32_t>(old_capacity + 1));
        }

    public:
        XString& operator=(std::string_view rhs) {
            assign(rhs);
            return *this;
        }

        XString& operator=(const char* rhs) {
            assign(rhs ? std::string_view(rhs) : std::string_view{});
            return *this;
        }

        // rhs may view this string's own characters. Growth at least doubles the capacity.
        XBUFFER_DETAIL_INLINE XString& append(std::string_view rhs) {
            if (!try_append_in_place(rhs)) append_general(rhs);
            return *this;
        }

        // False, and nothing changed, when the characters do not fit where the string is.
        XBUFFER_DETAIL_INLINE bool try_append_in_place(std::string_view rhs) noexcept {
            const auto count = rhs.size();
            if (!is_inline() && count - 1u < std::size_t(capacity_ - size_)) [[likely]] {
                auto* const chars = fixed_detail::resolve_rel32_live<char>(&data_delta, data_delta);
                if (count <= 16) fixed_detail::move_short_bytes(chars + size_, rhs.data(), count);
                else std::memmove(chars + size_, rhs.data(), count);
                size_ += static_cast<std::uint32_t>(count);
                chars[size_] = '\0';
                return true;
            }
            // Inline or null: the bytes after the characters are zero.
            if ((is_inline() || data_delta == 0) && count - 1u < inline_max - size()) {
                const std::uint32_t old_size = size();
                fixed_detail::move_short_bytes(inline_bytes() + old_size, rhs.data(), count);
                inline_bytes()[11] = static_cast<char>(0x80u | (old_size + count));
                return true;
            }
            return false;
        }

        XString& operator+=(std::string_view rhs) { return append(rhs); }
        template <std::same_as<char> C>   // not a number
        XString& operator+=(C rhs) { return append(std::string_view(&rhs, 1)); }

        bool operator==(const XString& rhs) const noexcept { return view() == rhs.view(); }
        bool operator==(std::string_view rhs) const noexcept { return view() == rhs; }
        bool operator==(const char* rhs) const noexcept {
            return view() == (rhs ? std::string_view(rhs) : std::string_view{});
        }
        // The other orders, and std::greater<> for sort().
        std::strong_ordering operator<=>(const XString& rhs) const noexcept { return view() <=> rhs.view(); }
        std::strong_ordering operator<=>(std::string_view rhs) const noexcept { return view() <=> rhs; }
        std::strong_ordering operator<=>(const char* rhs) const noexcept {
            return view() <=> (rhs ? std::string_view(rhs) : std::string_view());
        }
        bool operator<(const XString& rhs) const noexcept { return view() < rhs.view(); }
        bool operator<(std::string_view rhs) const noexcept { return view() < rhs; }
        bool operator<(const char* rhs) const noexcept {
            return view() < (rhs ? std::string_view(rhs) : std::string_view{});
        }
        friend bool operator==(std::string_view lhs, const XString& rhs) noexcept {
            return lhs == rhs.view();
        }
        friend bool operator==(const char* lhs, const XString& rhs) noexcept {
            return (lhs ? std::string_view(lhs) : std::string_view{}) == rhs.view();
        }
        friend bool operator<(std::string_view lhs, const XString& rhs) noexcept {
            return lhs < rhs.view();
        }
        friend bool operator<(const char* lhs, const XString& rhs) noexcept {
            return (lhs ? std::string_view(lhs) : std::string_view{}) < rhs.view();
        }

        friend std::ostream& operator<<(std::ostream& os, const XString& value) {
            return os << value.view();
        }

        // Moves this head's payload into dst (a freshly bound head) and empties this head.
        void relocate_payload_to(XString& dst) noexcept {
            if (is_inline()) {
                std::memcpy(dst.inline_bytes(), inline_bytes(), 12);
            } else {
                fixed_detail::set_rel32(dst.data_delta, &dst.data_delta, data());
                dst.size_ = size_;
                dst.capacity_ = capacity_;
            }
            reset_head();
        }

    private:
        char* inline_bytes() noexcept { return reinterpret_cast<char*>(this); }
        const char* inline_bytes() const noexcept { return reinterpret_cast<const char*>(this); }
        std::uint32_t inline_size() const noexcept { return (capacity_ >> 24) & 0x7fu; }

        void reset_head() noexcept {
            data_delta = 0;
            size_ = 0;
            capacity_ = 0;
        }

        // src may alias these bytes: all are loaded before the head is written.
        // Two register stores: a byte-filled stack buffer stalled store forwarding.
        XBUFFER_DETAIL_INLINE void store_inline(const char* src, std::uint32_t count) noexcept {
            std::uint64_t lo;
            std::uint32_t hi;
            fixed_detail::inline_string_words(src, count, lo, hi);
            std::memcpy(inline_bytes(), &lo, 8);
            std::memcpy(inline_bytes() + 8, &hi, 4);
        }

        XBUFFER_DETAIL_NOINLINE void append_general(std::string_view rhs) {
            if (rhs.empty()) return;
            const std::size_t old_size = size();
            if (rhs.size() >= XBufferCore::MAX_PAYLOAD - old_size) {
#if XBUFFER_NO_EXCEPTIONS
                if (detail::soft_fail(XErrc::capacity_exceeded)) return;
#endif
                detail::throw_capacity_exceeded();
            }
            const auto new_size = static_cast<std::uint32_t>(old_size + rhs.size());
            // rhs may view the current characters, which reserve() may move and zero:
            // read them from the new storage.
            const char* const old_chars = data();
            const std::size_t extent = is_inline() ? 11u : std::size_t(capacity_) + 1u;
            const auto offset = reinterpret_cast<std::uintptr_t>(rhs.data()) -
                reinterpret_cast<std::uintptr_t>(old_chars);
            const bool aliases = old_chars && offset < extent;
            const auto grown = std::max<std::uint64_t>(new_size, std::uint64_t(capacity()) * 2u);
            const auto target = static_cast<std::uint32_t>(
                (std::min<std::uint64_t>)(grown, XBufferCore::MAX_PAYLOAD - 1u));
            XBUFFER_SOFT_GROWTH_IF(true, this, fixed_detail::BlockRequest{target}, new_size, 0, );
            const auto grow = [&](std::uint32_t cap) XBUFFER_DETAIL_LAMBDA_INLINE { reserve_bound(bound_binding(), cap); };
            fixed_detail::grow_or_refit(*this, target, new_size, grow, [&](std::uint32_t cap) { reserve_refit(cap); });
            auto* const chars = fixed_detail::resolve_rel32_live<char>(&data_delta, data_delta);
            std::memmove(chars + old_size, aliases ? chars + offset : rhs.data(), rhs.size());
            size_ = new_size;
            chars[new_size] = '\0';
        }

        // src may alias the inline bytes: it is copied before the head is rewritten.
        void move_to_heap(const allocator_type& alloc, const char* src, std::uint32_t count, std::uint32_t new_cap) {
            move_to_heap_inline(alloc, src, count, new_cap);
        }
        // Inlined into assign_general: GCC spent 20 instructions on the call.
        XBUFFER_DETAIL_INLINE void move_to_heap_inline(const allocator_type& alloc, const char* src,
                                                       std::uint32_t count, std::uint32_t new_cap) {
            void* const raw = fixed_detail::allocate_first_chars(alloc, new_cap + 1u);
            fixed_detail::publish_first_chars(*this, raw, src, count, new_cap);
        }

        XBUFFER_DETAIL_NOINLINE void release_live() noexcept {
            release_in(binding());
        }

        XBUFFER_DETAIL_INLINE void release() noexcept {
            if (is_inline() || data_delta == 0) [[likely]] {
                reset_head();
                return;
            }
            release_live();
        }

        void release_in(allocator_type alloc) noexcept {
            if (is_inline()) {
                reset_head();
                return;
            }
            auto* old_data = data();
            std::uint32_t old_cap = capacity_;

            data_delta = 0;
            size_ = 0;
            capacity_ = 0;

            if (old_data && alloc.segment) {
                fixed_detail::retire_dynamic_bytes(
                    alloc, old_data, static_cast<std::uint32_t>(old_cap + 1));
            }
        }
    };

    namespace fixed_detail {
        XBUFFER_DETAIL_INLINE std::uint64_t leading_bytes(const XString& value) noexcept {
            if (!value.is_inline() && value.data_delta != 0) return leading_bytes(value.view());
            // Inline or empty: the characters are in the head, zeros after them.
            std::uint64_t head;
            std::memcpy(&head, static_cast<const void*>(&value), 8);
            return detail::host_big_endian ? head : detail::byteswap64(head);
        }

        // src may alias the inline bytes: it is read before the head is written.
        XBUFFER_DETAIL_INLINE void publish_first_chars(XString& s, void* raw, const char* src,
                                                       std::uint32_t count, std::uint32_t cap) noexcept {
            auto* fresh = detail::begin_dynamic_array<char>(raw, std::size_t(cap) + 1u);
            if (count != 0) std::memmove(fresh, src, count);
            fresh[count] = '\0';
            set_rel32_in_payload(s.data_delta, &s.data_delta, fresh);
            s.size_ = count;
            s.capacity_ = cap;
        }

        // Both blocks include the final zero and round to eight bytes.
        inline HeldBlock held_block(XString& s) noexcept {
            return {s.data(), s.is_inline() || s.data_delta == 0 ? 0u : block_bytes_of(s.capacity() + 1u), &s.data_delta};
        }
        inline std::size_t growth_bytes(const XBufferCore& owner, const XString& s, std::size_t requested) noexcept {
            if (requested <= s.capacity()) return 0;
            if (requested > XBufferCore::MAX_PAYLOAD - 9u) return XBufferCore::MAX_PAYLOAD + 1u;
            const auto fresh = block_bytes_of(static_cast<std::uint32_t>(requested + 1u));
            if (s.is_inline() || s.data_delta == 0) return block_growth_bytes(owner, nullptr, 0, fresh);
            return block_growth_bytes(owner, s.data(), block_bytes_of(s.capacity() + 1u), fresh);
        }
        inline Refit refit_capacity(XBufferCore& owner, const XString& s, std::size_t need,
                                    std::size_t extra) noexcept {
            if (need > XBufferCore::MAX_PAYLOAD - 9u) return {};
            const bool own = !s.is_inline() && s.data_delta != 0;
            Refit fit = refit_block(owner, own ? s.data() : nullptr, own ? block_bytes_of(s.capacity() + 1u) : 0u,
                                    block_bytes_of(static_cast<std::uint32_t>(need + 1u)), extra, true);
            if (fit.capacity != 0) --fit.capacity;
            return fit;
        }

        // A pointer whose operator* returns T&, which tells the optimizer that every
        // element is dereferenceable; behind a raw T* loads stay conditional.
        template <typename T>
        class contiguous_iterator {
            T* p_ = nullptr;

        public:
            using iterator_concept = std::contiguous_iterator_tag;
            using iterator_category = std::random_access_iterator_tag;
            using value_type = std::remove_cv_t<T>;
            using element_type = T;
            using difference_type = std::ptrdiff_t;
            using pointer = T*;
            using reference = T&;

            contiguous_iterator() = default;
            constexpr contiguous_iterator(T* p) noexcept : p_(p) {}
            template <typename U>
                requires(std::is_same_v<const U, T> && !std::is_same_v<U, T>)
            constexpr contiguous_iterator(contiguous_iterator<U> other) noexcept : p_(other.operator->()) {}

            constexpr T& operator*() const noexcept { return *p_; }
            constexpr T* operator->() const noexcept { return p_; }
            constexpr T& operator[](difference_type n) const noexcept { return p_[n]; }
            constexpr contiguous_iterator& operator++() noexcept { ++p_; return *this; }
            constexpr contiguous_iterator operator++(int) noexcept { auto t = *this; ++p_; return t; }
            constexpr contiguous_iterator& operator--() noexcept { --p_; return *this; }
            constexpr contiguous_iterator operator--(int) noexcept { auto t = *this; --p_; return t; }
            constexpr contiguous_iterator& operator+=(difference_type n) noexcept { p_ += n; return *this; }
            constexpr contiguous_iterator& operator-=(difference_type n) noexcept { p_ -= n; return *this; }
            friend constexpr contiguous_iterator operator+(contiguous_iterator i, difference_type n) noexcept { return i.p_ + n; }
            friend constexpr contiguous_iterator operator+(difference_type n, contiguous_iterator i) noexcept { return i.p_ + n; }
            friend constexpr contiguous_iterator operator-(contiguous_iterator i, difference_type n) noexcept { return i.p_ - n; }
            friend constexpr difference_type operator-(contiguous_iterator a, contiguous_iterator b) noexcept { return a.p_ - b.p_; }
            friend constexpr bool operator==(contiguous_iterator a, contiguous_iterator b) noexcept { return a.p_ == b.p_; }
            friend constexpr std::strong_ordering operator<=>(contiguous_iterator a, contiguous_iterator b) noexcept {
                return a.p_ <=> b.p_;
            }
        };
    } // namespace fixed_detail

    // The head and element operations that XVector, XSet and XMap share: a
    // base class only, never a field type.
    template <typename T>
    struct XVectorCore {
        using allocator_type = fixed_detail::allocator_ref;
        using stored_allocator_type = fixed_detail::stored_allocator_proxy;
        using value_type = T;
        using size_type = std::uint32_t;
        using iterator = fixed_detail::contiguous_iterator<T>;
        using const_iterator = fixed_detail::contiguous_iterator<const T>;

        // char32_t is a distinct type for alias analysis: a store to an int or
        // unsigned element cannot alias these, so loops keep them in registers.
        std::int32_t data_delta = 0;
        char32_t size_ = 0;
        char32_t capacity_ = 0;

        XVectorCore() = default;
        explicit XVectorCore(allocator_type) noexcept {}
        XBUFFER_DETAIL_INLINE ~XVectorCore() {
            if (data_delta != 0) [[unlikely]] release_live();
        }
        XVectorCore(const XVectorCore& other, allocator_type alloc) : XVectorCore(alloc) {
            copy_from(other);
        }

        XVectorCore(const XVectorCore&) = delete;
        XVectorCore(XVectorCore&&) = delete;
        XVectorCore& operator=(const XVectorCore& other) {
            XBUFFER_SOFT_STOP(*this);
            if constexpr (detail::subtree_copy_supported<T>() && std::is_trivially_copyable_v<T> &&
                          std::is_trivially_copy_constructible_v<T> &&
                          std::is_trivially_destructible_v<T> &&
                          !std::is_const_v<T> && !std::is_volatile_v<T>) {
                const size_type count = other.size_;
                if (this != &other && count != 0 && count <= capacity_) [[likely]] {
                    T* items = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta);
                    [[maybe_unused]] const size_type old_size = size_;
                    std::memmove(static_cast<void*>(items), other.data(), std::size_t(count) * sizeof(T));
                    note_shrinking(count);
                    size_ = count;
                    if constexpr (detail::scrub_erased)
                        if (old_size > count)
                            std::memset(static_cast<void*>(items + count), 0, std::size_t(old_size - count) * sizeof(T));
                    for (size_type i = 0; i < count; ++i) detail::scrub_implicit_padding(items + i);
                    return *this;
                }
                return assign_general_out_of_line(other);
            } else {
                return assign_general(other);
            }
        }

    private:
        XBUFFER_DETAIL_NOINLINE XVectorCore& assign_general_out_of_line(const XVectorCore& other) {
            return assign_general(other);
        }

        XVectorCore& assign_general(const XVectorCore& other) {
            if (this == &other) return *this;
            if (other.size_ == 0) { clear(); return *this; }
            XBUFFER_SOFT_PREFLIGHT(this, 0, *this);  // bound, no recorded failure; each step below asks for its blocks
            if constexpr (detail::subtree_copy_supported<T>()) {
                if constexpr (std::is_trivially_copyable_v<T>) {
                    assign_trivial_copy(other);
                    return *this;
                } else {
                    // Unbound, it falls through to rebuild(), which throws.
                    if (detail::subtree_copy_assign(*this, other)) return *this;
                }
            }
            const auto alloc = element_binding();
            rebuild(other.size_, std::max(capacity_, other.size_), [&](T* dst, size_type i) {
                fixed_detail::transfer_construct(dst, other.data()[i], alloc);
            });
            return *this;
        }

    public:
        XVectorCore& operator=(XVectorCore&& other) {
            if (this == &other) return *this;
            XBUFFER_SOFT_STOP(*this);
            if constexpr (fixed_detail::can_relocate_without_allocation<T>()) {
                if (auto* const shared = reinterpret_cast<XArena*>(detail::OwnerMap::same_payload(this, &other))) {
                    std::int32_t delta = 0;
                    fixed_detail::set_rel32(delta, &data_delta, other.data());  // may throw: before the release
                    if (data_delta != 0) release_in(allocator_type{shared});
                    fixed_detail::take_head(*this, other, delta);
                    return *this;
                }
            }
            return copy_assign_out_of_line(other);
        }

    private:
        // Between payloads a move copies; out of line, so that the move above inlines.
        XBUFFER_DETAIL_NOINLINE XVectorCore& copy_assign_out_of_line(const XVectorCore& other) {
            return *this = other;
        }

    public:
        // Bound = the head lies in a registered payload; each call is one owner-table read.
        bool is_bound() const noexcept { return arena() != nullptr; }

        allocator_type binding() const noexcept {
            return {arena()};
        }

        XBUFFER_DETAIL_INLINE allocator_type bound_binding() const {
            auto* const a = arena();
            if (!a) [[unlikely]] fixed_detail::throw_unbound();
            return {a};
        }

        // Elements without heads never use the binding: no owner lookup.
        allocator_type element_binding() const noexcept {
            if constexpr (std::is_trivially_copyable_v<T>) return {};
            else return binding();
        }
        // Default construction reads the binding only through a user allocator
        // constructor or a custom lifetime policy: otherwise no owner lookup.
        allocator_type default_binding() const noexcept {
            if constexpr (std::is_trivially_copyable_v<T> ||
                          !fixed_detail::default_construct_reads_binding<T>()) return {};
            else return binding();
        }

        XBUFFER_DETAIL_INLINE XArena* arena() const noexcept {
            return reinterpret_cast<XArena*>(detail::OwnerMap::payload_of(this));
        }

        stored_allocator_type get_stored_allocator() const noexcept {
            return {arena()};
        }

        T* data() noexcept {
            return fixed_detail::resolve_rel32<T>(&data_delta, data_delta);
        }

        const T* data() const noexcept {
            return fixed_detail::resolve_rel32<const T>(&data_delta, data_delta);
        }

    private:
        T* live_data() noexcept {
            return fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta);
        }
        const T* live_data() const noexcept {
            return fixed_detail::resolve_rel32_live<const T>(&data_delta, data_delta);
        }

    public:
        size_type size() const noexcept { return size_; }
        size_type capacity() const noexcept { return capacity_; }
        bool empty() const noexcept { return size_ == 0; }

        // A nonempty vector's head names a live block: no null test.
        T& operator[](size_type index) noexcept { return live_data()[index]; }
        const T& operator[](size_type index) const noexcept { return live_data()[index]; }
        iterator begin() noexcept { return data(); }
        iterator end() noexcept { return data() + size_; }
        const_iterator begin() const noexcept { return data(); }
        const_iterator end() const noexcept { return data() + size_; }
        T& front() noexcept { return live_data()[0]; }
        const T& front() const noexcept { return live_data()[0]; }
        T& back() noexcept { return live_data()[size_ - 1]; }
        const T& back() const noexcept { return live_data()[size_ - 1]; }

        // Returns the position after the erased elements.
        iterator erase(const_iterator first, const_iterator last) {
            const auto index = static_cast<size_type>(first - begin());
            erase_index(index, static_cast<size_type>(last - first));
            return data() + index;
        }

        void clear() noexcept {
            const auto old_size = size_;
            if (old_size == 0) return;
            if constexpr (!std::is_trivially_destructible_v<T>)
                fixed_detail::destroy_n(data(), old_size);
            size_ = 0;
            note_cleared(old_size);
            scrub(0, old_size);
        }

        void truncate(size_type count) noexcept {
            const auto old_size = size_;
            if (count >= old_size) return;
            if constexpr (!std::is_trivially_destructible_v<T>)
                fixed_detail::destroy_n(data() + count, old_size - count);
            size_ = count;
            note_shrunk(old_size, count);
            scrub(count, old_size);
        }

        // The no-op case inline (capacity_ <= max_size(), so checked_count would not throw).
        XBUFFER_DETAIL_INLINE void reserve(std::size_t requested) {
            if (requested <= capacity_) return;
            XBUFFER_SOFT_PREFLIGHT(this, fixed_detail::BlockRequest{requested}, );
            reserve_first_or_grow(requested);
        }
        // reserve() for a refit_capacity, whose room the growth's preflight has checked.
        XBUFFER_DETAIL_COLD void reserve_refit(size_type cap) {
            if (cap > capacity_) reserve_first_or_grow(cap);
        }

    private:
        void reserve_first_or_grow(std::size_t requested) {
            if (capacity_ != 0 || requested > max_size()) return reserve_more(requested);
            first_storage(static_cast<size_type>(requested));
        }
        void reserve_more(std::size_t requested) { reserve_grow(requested); }
        XBUFFER_DETAIL_INLINE void first_or_grow(std::size_t requested) {
            if (capacity_ != 0 || requested > max_size()) return reserve_grow(requested);
            first_storage(static_cast<size_type>(requested));
        }
        XBUFFER_DETAIL_INLINE void first_storage(size_type new_cap) {
            if constexpr (alignof(T) <= 8) {
                (void)detail::begin_dynamic_array<T>(fixed_detail::publish_first_block(
                    data_delta, static_cast<std::uint32_t>(new_cap * sizeof(T))), new_cap);
            } else {
                auto* fresh = detail::begin_dynamic_array<T>(fixed_detail::allocate_dynamic_bytes_aligned<alignof(T)>(
                    bound_binding(), static_cast<std::uint32_t>(new_cap * sizeof(T))), new_cap);
                fixed_detail::set_rel32_in_payload(data_delta, &data_delta, fresh);
            }
            capacity_ = new_cap;
        }

        XBUFFER_DETAIL_INLINE void reserve_grow(std::size_t requested) {
            auto new_cap = checked_count(requested);
            if (new_cap <= capacity_) return;
            const auto alloc = bound_binding();
            if (capacity_ == 0) {
                auto* fresh = detail::begin_dynamic_array<T>(fixed_detail::allocate_dynamic_bytes(
                    alloc, static_cast<std::uint32_t>(new_cap * sizeof(T)), alignof(T)), new_cap);
                fixed_detail::set_rel32_in_payload(data_delta, &data_delta, fresh);
                capacity_ = new_cap;
                return;
            }
            if (void* const block = fixed_detail::try_expand_dynamic_bytes(
                    alloc, data(), static_cast<std::uint32_t>(capacity_ * sizeof(T)),
                    static_cast<std::uint32_t>(new_cap * sizeof(T)), alignof(T), fixed_detail::carried_head(*this))) {
                (void)detail::rebuild_dynamic_array<T>(block, new_cap, size_);
                capacity_ = new_cap;
                return;
            }
            if constexpr (fixed_detail::can_relocate_without_allocation<T>()) {
                reserve_relocate(new_cap, alloc);
            } else {
                rebuild(size_, new_cap, [&](T* dst, size_type i) {
                    fixed_detail::transfer_construct(dst, data()[i], alloc);
                });
            }
        }

    private:
        XBUFFER_DETAIL_NOINLINE void reserve_relocate(size_type new_cap, allocator_type alloc) {
            if (new_cap > max_size()) detail::throw_capacity_exceeded();
            fixed_detail::regrow_dynamic_bytes(alloc, static_cast<std::uint32_t>(capacity_ * sizeof(T)),
                                               static_cast<std::uint32_t>(new_cap * sizeof(T)), alignof(T),
                                               [&](void* block) -> void* {
                auto* fresh = detail::begin_dynamic_array<T>(block, new_cap);
                auto* old = data();
                relocate_live_run(fresh, old);
                fixed_detail::set_rel32_in_payload(data_delta, &data_delta, fresh);
                capacity_ = new_cap;
                return old;
            });
        }

    public:
        // `values` may overlap this or another live container.
        XBUFFER_DETAIL_INLINE void assign_range(std::span<const T> values)
            requires (!std::is_const_v<T> && !std::is_volatile_v<T> &&
                      std::is_trivially_copyable_v<T> &&
                      std::is_trivially_copy_constructible_v<T> &&
                      std::is_trivially_destructible_v<T>) {
            assign_bytes(values.data(), values.size());
        }
        // `values` may be a subrange of this vector: a growing append reads both
        // ranges before it retires the old block.
        XBUFFER_DETAIL_INLINE void append_range(std::span<const T> values)
            requires (!std::is_const_v<T> && !std::is_volatile_v<T> &&
                      std::is_trivially_copyable_v<T> &&
                      std::is_trivially_copy_constructible_v<T> &&
                      std::is_trivially_destructible_v<T>) {
            const auto added = values.size();
            if (added == 0) return;
            const auto old_size = size_;
            if (added <= std::size_t(capacity_ - old_size)) [[likely]] {
                auto* tail = live_data() + old_size;
                std::memmove(tail, values.data(), values.size_bytes());
                for (std::size_t i = 0; i < added; ++i) detail::scrub_implicit_padding(tail + i);
                size_ = static_cast<size_type>(old_size + added);
                return;
            }
            append_range_grow(values);
        }

        XBUFFER_DETAIL_NOINLINE void append_range_grow(std::span<const T> values)
            requires (!std::is_const_v<T> && !std::is_volatile_v<T> &&
                      std::is_trivially_copyable_v<T> &&
                      std::is_trivially_copy_constructible_v<T> &&
                      std::is_trivially_destructible_v<T>) {
            const auto old_size = size_;
            const auto added = checked_count(values.size());
            if (added > max_size() - old_size) detail::throw_capacity_exceeded();
            const auto wanted = static_cast<size_type>(old_size + added);
            const auto new_capacity = std::max(wanted, grown_capacity());
            XBUFFER_SOFT_GROWTH_IF(true, this, fixed_detail::Replacement{new_capacity}, wanted, 0, );
            fixed_detail::grow_or_refit(*this, new_capacity, wanted,
                [&](size_type cap) XBUFFER_DETAIL_LAMBDA_INLINE {
                    const auto* old = data();
                    rebuild(wanted, cap, [&](T* dst, size_type i) {
                        const auto& element = i < old_size ? old[i] : values[i - old_size];
                        std::construct_at(dst, element);
                        detail::scrub_implicit_padding(dst);
                    });
                },
                [&](size_type cap) {
                    append_range({static_cast<const T*>(reserve_keeping(cap, values.data())), values.size()});
                });
        }

        // reserve_refit(cap); returns where `src`, which may view this vector's own
        // elements, is afterwards.
        const void* reserve_keeping(size_type cap, const void* src) {
            const auto* const old = reinterpret_cast<const char*>(data());
            const auto offset = reinterpret_cast<std::uintptr_t>(src) - reinterpret_cast<std::uintptr_t>(old);
            const bool inside = old && offset < std::size_t(capacity_) * sizeof(T);
            reserve_refit(cap);
            return inside ? reinterpret_cast<const char*>(data()) + offset : src;
        }

        // Doubled as by push_back, less near the maximum (refit_capacity). Elements that
        // may take blocks of their own keep half of what is left for them.
        size_type range_capacity(size_type count) const noexcept {
            const auto* const arena = reinterpret_cast<const XArena*>(detail::OwnerMap::payload_of(this));
            auto* const owner = XBufferCore::owner_from_arena_noexcept(arena);
            if (!owner) return count;
            if constexpr (std::is_trivially_copyable_v<T>) {
                return std::max(count, fixed_detail::refit_capacity(*owner, *this, count).capacity);
            } else {
                const auto wanted = std::max(std::size_t(count), std::size_t(capacity_) * 2u);
                return fixed_detail::growth_bytes(*owner, *this, wanted) <= (owner->raw_maximum() - arena->used_end) / 2u
                    ? static_cast<size_type>(wanted) : count;
            }
        }

        // The capacity a small step of resize() to `count` elements takes, with room
        // for `extra` bytes besides. 0 when that much cannot be had: the resize then
        // goes on at its exact size.
        XBUFFER_DETAIL_NOINLINE size_type step_capacity(std::size_t count, std::size_t extra) noexcept {
            auto* const arena = reinterpret_cast<const XArena*>(detail::OwnerMap::payload_of(this));
            auto* const owner = arena ? XBufferCore::owner_from_arena_noexcept(arena) : nullptr;
            if (!owner || count > max_size() || extra > XBufferCore::MAX_PAYLOAD) return 0;
            const auto reserved = [&](std::size_t bytes) {
                return bytes + extra == 0 ? XErrc::ok
                    : bytes > XBufferCore::MAX_PAYLOAD ? XErrc::capacity_exceeded : owner->reserve_in_place(bytes + extra);
            };
            const std::size_t doubled = std::size_t(capacity_) * 2u;
            const XErrc code = reserved(fixed_detail::free_block_holds<XVectorCore>(*owner, doubled) ? 0u
                : fixed_detail::carry_growth(*owner, *this, fixed_detail::growth_bytes(*owner, *this, doubled)));
            if (code == XErrc::ok) return static_cast<size_type>(doubled);
            if (code != XErrc::capacity_exceeded) return 0;
            const auto fit = fixed_detail::refit_capacity(*owner, *this, static_cast<size_type>(count), extra);
            return fit.capacity >= count && reserved(fixed_detail::refit_bytes(*owner, *this, fit)) == XErrc::ok
                ? fit.capacity : 0;
        }
        // False, with nothing changed, when there is no room for a small step.
        bool reserve_step(std::size_t count) {
            if constexpr (fixed_detail::grows_in_steps<T>())
                return fixed_detail::small_step<T>(capacity_, count) && take_step(count);
            else return false;
        }
        XBUFFER_DETAIL_NOINLINE bool take_step(std::size_t count) {
            const auto cap = step_capacity(count, 0);
            if (cap != 0) reserve_refit(cap);
            return cap != 0;
        }

        // Appends elements built by construct(dst), before the old block is retired:
        // they may be made from its elements, and recording the free block may itself
        // take room. On a failure nothing has changed. The caller has checked the
        // new size against max_size().
        template <typename Construct>
        void append_elements(size_type added, size_type cap, Construct&& construct) {
            const auto count = static_cast<size_type>(size_ + added);
            const auto room = std::max(count, cap);
            // An expansion that carries the block leaves its old bytes readable.
            if (void* const block = count > capacity_ && capacity_ != 0 ? fixed_detail::try_expand_dynamic_bytes(
                    binding(), data(), static_cast<std::uint32_t>(capacity_ * sizeof(T)),
                    static_cast<std::uint32_t>(room * sizeof(T)), alignof(T), fixed_detail::carried_head(*this)) : nullptr) {
                (void)detail::rebuild_dynamic_array<T>(block, room, size_);
                capacity_ = room;
            }
            resize_construct(count, construct, room);
        }
        // False, with nothing changed, when there is no room for a small step.
        XBUFFER_DETAIL_NOINLINE bool default_step(size_type count) {
            if (!take_step(count)) return false;
            resize_construct(count, [alloc = element_binding()](T* dst) {
                fixed_detail::default_construct(dst, alloc);
            }, Within{});
            return true;
        }
        // As default_step; `value` may lie in this vector.
        template <typename Value, typename Construct>
        XBUFFER_DETAIL_NOINLINE bool fill_step(size_type count, const Value& value, Construct construct) {
            std::size_t extra = 0;   // (a conversion that may throw is not run for an estimate)
            if constexpr (!std::is_convertible_v<const Value&, std::string_view> ||
                          std::is_nothrow_convertible_v<const Value&, std::string_view>)
                extra = fixed_detail::deep_bytes(value);
            const auto cap = step_capacity(count, std::size_t(count - size_) * extra);
            if (cap != 0) append_elements(static_cast<size_type>(count - size_), cap, construct);
            return cap != 0;
        }
        void append_copies(std::span<const T> values) requires (!std::is_trivially_copyable_v<T>) {
            const std::size_t wanted = std::size_t(size_) + values.size();
            XBUFFER_SOFT_PREFLIGHT_IF(wanted > max_size(), this, soft_count_bytes(wanted), );
            const auto added = static_cast<size_type>(checked_count(wanted) - size_);
            const auto alloc = element_binding();
            const T* next = values.data();
            const auto construct = [&](T* dst) { fixed_detail::transfer_construct(dst, *next++, alloc); };
            if (wanted <= capacity_) resize_construct(static_cast<size_type>(wanted), construct, Within{});
            else append_elements(added, range_capacity(static_cast<size_type>(wanted)), construct);
        }

        // src need not be aligned for T (a message or file buffer): no T* to it is formed.
        XBUFFER_DETAIL_INLINE void assign_bytes(const void* src, std::size_t count)
            requires (!std::is_const_v<T> && !std::is_volatile_v<T> &&
                      std::is_trivially_copyable_v<T> &&
                      std::is_trivially_copy_constructible_v<T> &&
                      std::is_trivially_destructible_v<T>) {
            // 0 < count <= capacity_ <= max_size(): a live block, and nothing below throws.
            if (count - 1u < std::size_t(capacity_)) [[likely]] {
                const auto n = static_cast<size_type>(count);
                const auto bytes = static_cast<std::uint32_t>(n * sizeof(T));
                [[maybe_unused]] const auto old_size = size_;
                std::memmove(live_data(), src, bytes);
                note_shrinking(n);
                size_ = n;
                scrub(n, old_size);
                return;
            }
            // The first block stays inline, so that fixed-size ranges fold into SIMD stores.
            if constexpr (alignof(T) <= 8) {
                if (capacity_ == 0 && count - 1u < std::size_t(max_size())) {
                    XBUFFER_SOFT_PREFLIGHT(this, fixed_detail::Replacement{count}, );
                    const auto n = static_cast<size_type>(count);
                    const auto bytes = static_cast<std::uint32_t>(n * sizeof(T));
                    T* const fresh = detail::begin_dynamic_array<T>(
                        fixed_detail::publish_first_block(data_delta, bytes), n);
                    capacity_ = n;
                    size_ = n;
                    std::memmove(fresh, src, bytes);
                    return;
                }
            }
            assign_bytes_slow(src, count);
        }

        XBUFFER_DETAIL_NOINLINE void assign_bytes_slow(const void* src, std::size_t count)
            requires (!std::is_const_v<T> && !std::is_volatile_v<T> &&
                      std::is_trivially_copyable_v<T> &&
                      std::is_trivially_copy_constructible_v<T> &&
                      std::is_trivially_destructible_v<T>) {
            if (count == 0) { clear(); return; }
            const auto cap = (std::max)(count, (std::min)(std::size_t(max_size()), 2u * std::size_t(capacity_)));
            XBUFFER_SOFT_GROWTH_IF(true, this, fixed_detail::Replacement{cap}, count, 0, );
            const auto n = checked_count(count);
            const auto bytes = static_cast<std::uint32_t>(n * sizeof(T));
            fixed_detail::grow_or_refit(*this, static_cast<size_type>(cap), n,
                [&](size_type to) XBUFFER_DETAIL_LAMBDA_INLINE { assign_range_regrow(src, n, bytes, to); },
                [&](size_type to) { assign_bytes(reserve_keeping(to, src), count); });
        }

        XBUFFER_DETAIL_INLINE void assign_range_regrow(const void* src, size_type count,
                                                       std::uint32_t bytes, size_type new_cap) {
            const auto alloc = bound_binding();
            const auto cap_bytes = static_cast<std::uint32_t>(new_cap * sizeof(T));
            // Read the source before the old storage is retired, which may write
            // free-list metadata over its first bytes.
            fixed_detail::regrow_dynamic_bytes(alloc, static_cast<std::uint32_t>(capacity_ * sizeof(T)),
                                               cap_bytes, alignof(T), [&](void* block) -> void* {
                auto* fresh = detail::begin_dynamic_array<T>(block, new_cap);
                std::memmove(fresh, src, bytes);
                void* old = data();
                fixed_detail::set_rel32_in_payload(data_delta, &data_delta, fresh);
                size_ = count;
                capacity_ = new_cap;
                return old;
            });
        }

        // Other than contiguous trivially copyable ranges are built in a fresh block
        // before the old is released: the source may alias this container.
        template <std::forward_iterator It, std::sentinel_for<It> S>
            requires std::constructible_from<T, std::iter_reference_t<It>> ||
                     requires(T* dst, It it, allocator_type alloc) {
                         fixed_detail::construct_bound(dst, alloc, *it);
                     }
        void assign(It first, S last) {
            if constexpr (std::contiguous_iterator<It> && std::sized_sentinel_for<S, It> &&
                          std::is_same_v<std::remove_cv_t<std::iter_value_t<It>>, T> &&
                          std::is_trivially_copyable_v<T> &&
                          std::is_trivially_copy_constructible_v<T> &&
                          std::is_trivially_destructible_v<T> &&
                          !std::is_const_v<T> && !std::is_volatile_v<T>) {
                const auto count = static_cast<std::size_t>(last - first);
                XBUFFER_SOFT_STOP();
                assign_range(std::span<const T>(count ? std::to_address(first) : nullptr, count));
            } else {
                const auto distance = static_cast<std::size_t>(std::ranges::distance(first, last));
                XBUFFER_SOFT_STOP();
                XBUFFER_SOFT_PREFLIGHT(this, soft_count_bytes(distance), );
                const auto count = checked_count(distance);
                if (count == 0) { clear(); return; }
                rebuild(count, count, [&](T* dst, size_type) {
                    fixed_detail::construct_bound(dst, element_binding(), *first);
                    ++first;
                });
            }
        }

        void push_back(const T& value) {
            const size_type n = size_;
            if (n < capacity_) [[likely]] {
                T* const slot = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta) + n;
                XBUFFER_SOFT_BUILD(T, (fixed_detail::transfer_construct(slot, value, element_binding())),
                                   std::destroy_at(slot); return;);
                size_ = n + 1u;
                return;
            }
            if constexpr (std::is_trivially_copyable_v<T>) {
                XBUFFER_SOFT_GROWTH_IF(true, this, fixed_detail::BlockRequest{fixed_detail::next_capacity<T>(capacity_)},
                                       n + 1u, 0, );
            } else {
                XBUFFER_SOFT_GROWTH_IF(true, this, fixed_detail::grow_bytes<T>(capacity_) + fixed_detail::deep_bytes(value),
                                       n + 1u, fixed_detail::insert_extra<T>(value), );
            }
            const Grown grown = push_back_full(value);
#if XBUFFER_NO_EXCEPTIONS
            if (size_ == n) return;   // the element could not be built
#endif
            // Restating the head makes it known on both paths, so a caller's
            // push_back loop keeps size_ and capacity_ in registers.
            data_delta = grown.data_delta;
            capacity_ = grown.capacity;
            size_ = n + 1u;
        }

        void push_back(T&& value) {
            push_back(static_cast<const T&>(value));
        }

        // The predicate gets const T& once per element in order. It may throw, but
        // must not change this target, nor may any other callback until the return
        // (new_handler, destructors), and an enclosing vector must not relocate this head.
        template <typename Predicate>
            requires (fixed_detail::stable_erase_supported<T>() &&
                      std::is_invocable_r_v<bool, Predicate&, const T&>)
        size_type stable_erase_if(Predicate&& predicate) {
            const auto original_size = size_;
            if (original_size == 0) return 0;
            const auto alloc = bound_binding();
            const auto original_data_delta = data_delta;
            const auto original_capacity = capacity_;
            auto* const items = data();
            fixed_detail::StableEraseOwnerWitness witness(alloc, this, sizeof(*this));
            const auto decision_bytes = (std::size_t(original_size) + 7u) / 8u;
            auto decisions = std::make_unique<std::uint8_t[]>(decision_bytes);
            // Preparing host scratch can call new_handler: check the reservation again.
            auto validate_target = [&] {
                witness.validate();
                if (data_delta != original_data_delta ||
                    size_ != original_size || capacity_ != original_capacity)
                    XBUFFER_THROW(XException(XErrc::invalid_state, "stable_erase_if target changed during decisions"));
            };
            validate_target();
            size_type removed = 0;
            for (size_type read = 0; read < original_size; ++read) {
                const bool erase = std::invoke(predicate, std::as_const(items[read]));
                validate_target();
                if (erase) {
                    decisions[read / 8u] |= std::uint8_t(1u << (read % 8u));
                    ++removed;
                }
            }
            if (removed == 0) return 0;
            // Nothing below throws. Every write slot is dead: removed earlier, or
            // the source of an earlier relocation.
            size_type write = 0;
            for (size_type read = 0; read < original_size; ++read) {
                if (decisions[read / 8u] & std::uint8_t(1u << (read % 8u))) {
                    std::destroy_at(items + read);
                } else {
                    if (write != read) {
                        fixed_detail::stable_erase_relocate(items + write, items[read]);
                        std::destroy_at(items + read);
                    }
                    ++write;
                }
            }
            size_ = write;
            note_shrunk(original_size, write);
            scrub(write, original_size);
            return removed;
        }

        // The removed bytes stay in spare capacity, with empty container heads, unless
        // XBUFFER_SCRUB_POPPED=1 zeroes them (M4). Owned blocks are retired and zeroed (M3).
        XBUFFER_DETAIL_INLINE void pop_back() {
            if (size_ == 0) return;
            const size_type last = size_ - 1u;
            T* const slot = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta) + last;
            fixed_detail::destroy_n(slot, 1);
            size_ = last;
            note_popped(last);
            if constexpr (detail::scrub_popped) std::memset(static_cast<void*>(slot), 0, sizeof(T));
            else if constexpr (detail::settles_vacated_heads<T>()) detail::empty_vacated_slot(slot);
        }

        XBUFFER_DETAIL_INLINE T& emplace_back() {
            const size_type n = size_;
            if (n < capacity_) [[likely]] {
                T* const slot = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta) + n;
                fixed_detail::default_construct(slot, default_binding());
                size_ = n + 1u;
                return *slot;
            }
            XBUFFER_SOFT_GROWTH_IF(true, this, fixed_detail::BlockRequest{fixed_detail::next_capacity<T>(capacity_)},
                                   n + 1u, fixed_detail::insert_extra<T>(), fixed_detail::soft_sink<T>());
            return emplace_back_general();
        }

        template <typename... Args>
            requires (sizeof...(Args) > 0)
        T& emplace_back(Args&&... args) {
            XBUFFER_SOFT_GROWTH_IF(size_ >= capacity_, this, fixed_detail::grow_bytes<T>(capacity_) +
                                   (std::size_t(0) + ... + fixed_detail::deep_bytes(args)),
                                   size_ + 1u, fixed_detail::insert_extra<T>(args...), fixed_detail::soft_sink<T>());
            if constexpr (std::is_trivially_copyable_v<T>) {
                const size_type n = size_;
                if (n < capacity_) [[likely]] {
                    T* const slot = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta) + n;
                    fixed_detail::construct_bound(slot, element_binding(), std::forward<Args>(args)...);
                    size_ = n + 1u;
                    return *slot;
                }
                XBUFFER_INDETERMINATE Staged staged;
                fixed_detail::construct_bound(staged.get(), element_binding(), std::forward<Args>(args)...);
                T* const slot = grow_back_slot();
                std::memcpy(static_cast<void*>(slot), staged.bytes, sizeof(T));
                return *slot;
            } else {
#if XBUFFER_NO_EXCEPTIONS
                const iterator at = append_construct([&](T* dst) {
                    fixed_detail::construct_bound(dst, element_binding(), std::forward<Args>(args)...);
                });
                if (!XBUFFER_SOFT_PLACED(at)) return fixed_detail::soft_sink<T>();
                return *at;
#else
                return *append_construct([&](T* dst) {
                    fixed_detail::construct_bound(dst, element_binding(), std::forward<Args>(args)...);
                });
#endif
            }
        }

    protected:
        // insert_body directly: through insert_construct Clang added a call level per growth.
        XBUFFER_DETAIL_NOINLINE T& emplace_back_general() {
            auto construct = [&](T* dst) {
                fixed_detail::default_construct(dst, default_binding());
            };
            return *insert_body<false>(size_, construct);
        }
        struct Grown {
            std::int32_t data_delta;
            char32_t capacity;
        };

    public:
        // The declared return type keeps a walk of a recursive element type from
        // instantiating the body. A larger value is staged before the growth: it may
        // lie in the retired block (Staged).
        Grown push_back_full(const T& value) {
            if constexpr (std::is_trivially_copyable_v<T> && sizeof(T) <= 16) {
                return push_back_general<T>(value);
            } else if constexpr (std::is_trivially_copyable_v<T> && !std::is_array_v<T>) {
                XBUFFER_INDETERMINATE Staged staged;
                std::memcpy(staged.bytes, static_cast<const void*>(std::addressof(value)), sizeof(T));
                T* const slot = grow_back_slot();
                std::memcpy(static_cast<void*>(slot), staged.bytes, sizeof(T));
                detail::scrub_implicit_padding(slot);
                return {data_delta, capacity_};
            } else {
                return push_back_general<const T&>(value);
            }
        }

    protected:
        // A small value arrives in registers, and the changed head fields come back
        // in registers for push_back to restate.
        template <typename V>
        XBUFFER_DETAIL_NOINLINE Grown push_back_general(V value) {
            if constexpr (std::is_same_v<V, T> && std::is_trivially_copyable_v<T> && !std::is_array_v<T>) {
                const size_type n = size_;
                if (n >= capacity_) [[likely]] grow_one<true>(grown_capacity());
                T* const slot = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta) + n;
                fixed_detail::transfer_construct(slot, static_cast<const T&>(value), element_binding());
                size_ = n + 1u;
                return {data_delta, capacity_};
            }
            append_construct([&](T* dst) {
                fixed_detail::transfer_construct(dst, static_cast<const T&>(value), element_binding());
            });
            return {data_delta, capacity_};
        }

        static size_type checked_count(std::size_t count) {
            if (count > max_size()) detail::throw_capacity_exceeded();
            return static_cast<size_type>(count);
        }

        static constexpr size_type max_size() noexcept {
            return static_cast<size_type>((XBufferCore::MAX_PAYLOAD - 8u) / sizeof(T));
        }

        // The preflight of one more element built from `parts` in a full vector.
        template <typename... Parts>
        std::size_t soft_grow_bytes(const Parts&... parts) const noexcept {
            return fixed_detail::grow_bytes<T>(capacity_) + (std::size_t(0) + ... + fixed_detail::deep_bytes(parts));
        }
        // A count no payload holds fails before checked_count throws.
        static constexpr std::size_t soft_count_bytes(std::size_t count) noexcept {
            return count > max_size() ? fixed_detail::array_bytes<T>(count) : 0u;
        }

        size_type grown_capacity() const {
            if (size_ == max_size()) detail::throw_capacity_exceeded();
            return std::max(size_ + 1u, static_cast<size_type>(
                std::min<std::uint64_t>(max_size(), capacity_ ? std::uint64_t(capacity_) * 2u
                                                                  : fixed_detail::first_capacity<T>())));
        }

        // Room for one more element: `doubled`, or less at the maximum. First: it may be empty.
        template <bool First>
        XBUFFER_DETAIL_INLINE void grow_one(size_type doubled) {
            fixed_detail::grow_or_refit(*this, doubled, size_ + 1u,
                [&](size_type cap) XBUFFER_DETAIL_LAMBDA_INLINE {
                    if constexpr (First) first_or_grow(cap);
                    else reserve_grow(cap);
                },
                [&](size_type cap) { reserve_refit(cap); });
        }
        template <bool OutOfLine>
        XBUFFER_DETAIL_INLINE void grow_for_insert() {
            if constexpr (OutOfLine) reserve_for_insert(grown_capacity());
            else grow_one<false>(grown_capacity());
        }
        XBUFFER_DETAIL_NOINLINE void reserve_for_insert(size_type new_cap) { grow_one<false>(new_cap); }

        // Publishes only after all potentially throwing work.
        template <typename Construct>
        void rebuild(size_type count, size_type cap, Construct&& construct) {
            XBUFFER_SOFT_PREFLIGHT_BLOCK(this, std::size_t(cap) * sizeof(T), alignof(T), );
            const auto alloc = bound_binding();
            if (cap > max_size() || count > cap) detail::throw_capacity_exceeded();
            if (cap == 0) { clear(); return; }
            auto bytes = static_cast<std::uint32_t>(cap * sizeof(T));
            auto* fresh = detail::begin_dynamic_array<T>(
                fixed_detail::allocate_dynamic_bytes(alloc, bytes, alignof(T)), cap);
            size_type constructed = 0;
            std::int32_t delta = 0;
            XBUFFER_TRY {
                fixed_detail::set_rel32_in_payload(delta, &data_delta, fresh);
                for (; constructed < count; ++constructed)
                    XBUFFER_SOFT_BUILD(T, (construct(fresh + constructed, constructed)),
                                       fixed_detail::destroy_n(fresh, constructed + 1u);
                                       fixed_detail::retire_dynamic_bytes(alloc, fresh, bytes); return;);
            } XBUFFER_CATCH(...) {
                fixed_detail::destroy_n(fresh, constructed);
                fixed_detail::retire_dynamic_bytes(alloc, fresh, bytes);
                XBUFFER_RETHROW;
            }
            auto* old = data();
            auto old_size = size_;
            auto old_cap = capacity_;
            data_delta = delta;
            size_ = count;
            capacity_ = cap;
            fixed_detail::destroy_n(old, old_size);
            fixed_detail::retire_dynamic_bytes(alloc, old, static_cast<std::uint32_t>(old_cap * sizeof(T)));
        }

        // A nonempty vector is built in a fresh block before the old is released:
        // the source may alias this container.
        template <typename It, typename S, typename Construct>
        void fill_construct(It first, S /*last*/, std::size_t count, Construct&& construct) {
            XBUFFER_SOFT_PREFLIGHT(this, soft_count_bytes(count), );
            const auto n = checked_count(count);
            if (n == 0) { clear(); return; }
            if (size_ != 0) {
                rebuild(n, n, [&](T* dst, size_type) {
                    construct(dst, *first);
                    ++first;
                });
                return;
            }
            reserve(n);
#if XBUFFER_NO_EXCEPTIONS
            if (capacity_ < n) return;
#endif
            T* const items = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta);
            size_type built = 0;
            XBUFFER_TRY {
                for (; built < n; ++built, ++first)
                    XBUFFER_SOFT_BUILD(T, (construct(items + built, *first)),
                                       fixed_detail::destroy_n(items, built + 1u); return;);
            } XBUFFER_CATCH(...) {
                fixed_detail::destroy_n(items, built);
                XBUFFER_RETHROW;
            }
            size_ = n;
        }

        // Elements of a range in any order; of equal keys the first stays. Sorted
        // input is built from as it is, other input through a list of its positions.
        template <typename Key, typename It, typename S, typename KeyOf, typename Construct>
        void assign_keyed(It first, S last, KeyOf key_of, Construct construct) {
            XBUFFER_SOFT_STOP();
            // Keys compare as they will be stored.
            const auto less = [&](const auto& a, const auto& b) {
                if constexpr (std::is_scalar_v<Key>)
                    return fixed_detail::ordered_less(static_cast<Key>(key_of(a)), static_cast<Key>(key_of(b)));
                else return fixed_detail::ordered_less(key_of(a), key_of(b));
            };
            if constexpr (std::is_floating_point_v<Key>)
                for (It it = first; it != last; ++it)
                    if (fixed_detail::nan_key<Key>(key_of(*it))) [[unlikely]] return fixed_detail::reject_nan_key();
            const auto alloc = element_binding();
            It behind = first;
            std::size_t sorted = first != last ? 1 : 0;
            if (first != last) for (It it = std::next(first); it != last && less(*behind, *it); behind = it, ++it) ++sorted;
            const auto count = static_cast<std::size_t>(std::ranges::distance(first, last));
            if (sorted == count)
                return fill_construct(first, last, count, [&](T* dst, auto&& value) {
                    construct(dst, alloc, std::forward<decltype(value)>(value));
                });
            std::vector<It> order;
            order.reserve(count);
            for (; first != last; ++first) order.push_back(first);
            std::stable_sort(order.begin(), order.end(), [&](const It& a, const It& b) { return less(*a, *b); });
            order.erase(std::unique(order.begin(), order.end(), [&](const It& a, const It& b) { return !less(*a, *b); }),
                        order.end());
            fill_construct(order.begin(), order.end(), order.size(), [&](T* dst, const It& at) { construct(dst, alloc, *at); });
        }

        // Under Clang a call costs more than it saves (slg.A).
        template <typename Construct>
#if defined(__clang__)
        iterator append_construct(Construct&& construct) {
            if (size_ < capacity_) [[likely]] {
                T* const slot = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta) + size_;
                XBUFFER_SOFT_BUILD(T, (construct(slot)), std::destroy_at(slot); return end(););
                ++size_;
                return slot;
            }
            return insert_body<false>(size_, construct);
        }
#else
        XBUFFER_DETAIL_INLINE iterator append_construct(Construct&& construct) {
            return insert_construct(size_, std::forward<Construct>(construct));
        }
#endif

        // GrowOutOfLine: with reserve inlined, GCC stops inlining the flat map's insert.
        template <bool GrowOutOfLine = false, typename Construct>
        iterator insert_construct(size_type index, Construct&& construct) {
            if (index == size_ && size_ < capacity_) [[likely]] {
                // capacity_ != 0 implies a bound head with a live block.
                T* const slot = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta) + size_;
                XBUFFER_SOFT_BUILD(T, (construct(slot)), std::destroy_at(slot); return end(););
                ++size_;
                return slot;
            }
#if defined(__clang__) || defined(_MSC_VER)
            if constexpr (std::is_trivially_copyable_v<T>) {
                const size_type n = size_;
                if (index < n && n < capacity_) [[likely]] {
                    alignas(T) std::byte storage[sizeof(T)];
                    auto* staged = reinterpret_cast<T*>(storage);
                    construct(staged);
                    T* const items = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta);
                    // Nothing below throws: size_ is published before the move, so that the
                    // next operation's load does not wait on a store behind the move.
                    size_ = n + 1u;
                    std::memmove(items + index + 1, items + index, std::size_t(n - index) * sizeof(T));
                    std::memcpy(items + index, staged, sizeof(T));
                    return items + index;
                }
            }
            return insert_general<GrowOutOfLine>(index, construct);
#else
            // With the insert fast path here GCC 16 inlined less into push_back_general.
            return insert_body<GrowOutOfLine>(index, construct);
#endif
        }

        // A trivially copyable element staged at the caller: built inline, then copied
        // into the slot that the out-of-line growth returns. No reference to the
        // arguments leaves inline code, so a temporary stays in registers, and an
        // argument that aliases an old element stays valid.
        struct Staged {
            alignas(T) std::byte bytes[sizeof(T)];
            T* get() noexcept { return reinterpret_cast<T*>(bytes); }
        };

        // Counts the element: the caller fills the returned slot without a throw between.
        XBUFFER_DETAIL_NOINLINE T* grow_back_slot() {
            const size_type n = size_;
            if (n >= capacity_) [[likely]] grow_one<true>(grown_capacity());
            T* const slot = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta) + n;
            size_ = n + 1u;
            return slot;
        }

        // index < size_. Counts the element and returns the gap, as grow_back_slot.
        XBUFFER_DETAIL_NOINLINE T* grow_gap_slot(size_type index) {
            grow_one<false>(grown_capacity());
            const size_type n = size_;
            T* const items = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta);
            size_ = n + 1u;
            std::memmove(static_cast<void*>(items + index + 1), static_cast<const void*>(items + index),
                         std::size_t(n - index) * sizeof(T));
            return items + index;
        }

        // Only the spare-capacity path is inline: with more here GCC stops inlining
        // XMap::operator[].
        template <typename Construct>
        XBUFFER_DETAIL_INLINE_MSVC iterator append_after_last_construct(Construct&& construct) {
            const size_type n = size_;
            if (n < capacity_) [[likely]] {
                T* const slot = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta) + n;
                XBUFFER_SOFT_BUILD(T, (construct(slot)), std::destroy_at(slot); return end(););
                size_ = n + 1u;
                return slot;
            }
            if constexpr (std::is_trivially_copyable_v<T>) {
                XBUFFER_INDETERMINATE Staged staged;
                construct(staged.get());
                T* const slot = grow_back_slot();
                std::memcpy(static_cast<void*>(slot), staged.bytes, sizeof(T));
                return slot;
            } else {
                return append_full_construct(construct);
            }
        }

        template <typename Construct>
        XBUFFER_DETAIL_NOINLINE iterator append_full_construct(Construct& construct) {
            return insert_body<false>(size_, construct);
        }

        // index < size_: insert_construct without its append check.
        template <bool GrowOutOfLine = false, typename Construct>
        XBUFFER_DETAIL_INLINE_MSVC iterator insert_before_end_construct(size_type index, Construct&& construct) {
            if constexpr (std::is_trivially_copyable_v<T>) {
                const size_type n = size_;
                XBUFFER_INDETERMINATE Staged staged;
                construct(staged.get());
                if (n < capacity_) [[likely]] {
                    T* const items = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta);
                    size_ = n + 1u;
                    std::memmove(static_cast<void*>(items + index + 1), static_cast<const void*>(items + index),
                                 std::size_t(n - index) * sizeof(T));
                    std::memcpy(static_cast<void*>(items + index), staged.bytes, sizeof(T));
                    return items + index;
                }
                T* const slot = grow_gap_slot(index);
                std::memcpy(static_cast<void*>(slot), staged.bytes, sizeof(T));
                return slot;
            } else {
#if defined(__clang__)
                return insert_general<GrowOutOfLine>(index, construct);
#else
                return insert_body<GrowOutOfLine>(index, construct);
#endif
            }
        }

        // Clang inlines insert_construct's fast paths only with this in a separate function.
        template <bool GrowOutOfLine, typename Construct>
        iterator insert_general(size_type index, Construct& construct) {
            return insert_body<GrowOutOfLine>(index, construct);
        }

        template <bool GrowOutOfLine, typename Construct>
        XBUFFER_DETAIL_INLINE iterator insert_body(size_type index, Construct& construct) {
            if (index > size_ || size_ == max_size()) detail::throw_capacity_exceeded();
#if XBUFFER_NO_EXCEPTIONS
            const size_type old_size = size_;
#endif
            if (index == size_ && append_grow(construct)) {
            } else if constexpr (std::is_trivially_copyable_v<T>) {
                // A native temporary is safe only for types without heads.
                alignas(T) std::byte storage[sizeof(T)];
                auto* staged = reinterpret_cast<T*>(storage);
                construct(staged);
                if (size_ == capacity_) grow_for_insert<GrowOutOfLine>();
                T* const items = data();
                if (index != size_)
                    std::memmove(items + index + 1, items + index, (size_ - index) * sizeof(T));
                std::memcpy(items + index, staged, sizeof(T));
                ++size_;
            } else if constexpr (detail::shift_relocate_supported<T>()) {
                with_staged(construct, [&](T& staged) {
                    if (size_ == capacity_) {
                        XBUFFER_SOFT_GROWTH_IF(true, this, fixed_detail::BlockRequest{grown_capacity()}, size_ + 1u, 0, );
                        grow_for_insert<GrowOutOfLine>();
                    }
                    // One memmove plus a rebase of the moved run's inline heads.
                    auto* items = data();
                    const auto moved = size_ - index;
                    std::memmove(static_cast<void*>(items + index + 1), static_cast<const void*>(items + index), std::size_t(moved) * sizeof(T));
                    detail::shift_rebase_moved(items + index + 1, moved,
                        -static_cast<std::int32_t>(sizeof(T)));
                    detail::empty_vacated_slot(items + index);
                    std::destroy_at(items + index);
                    fixed_detail::relocate_construct(items + index, staged);
                    ++size_;
                });
            } else if constexpr (fixed_detail::can_relocate_without_allocation<T>()) {
                with_staged(construct, [&](T& staged) {
                    if (size_ == capacity_) {
                        XBUFFER_SOFT_GROWTH_IF(true, this, fixed_detail::BlockRequest{grown_capacity()}, size_ + 1u, 0, );
                        grow_for_insert<GrowOutOfLine>();
                    }
                    for (size_type i = size_; i > index; --i) {
                        fixed_detail::relocate_construct(data() + i, data()[i - 1]);
                        std::destroy_at(data() + i - 1);
                    }
                    fixed_detail::relocate_construct(data() + index, staged);
                    ++size_;
                });
            } else {
                const auto alloc = element_binding();
                rebuild(size_ + 1, size_ == capacity_ ? grown_capacity() : capacity_,
                    [&](T* dst, size_type i) {
                        if (i == index) construct(dst);
                        else fixed_detail::transfer_construct(dst, data()[i < index ? i : i - 1], alloc);
                    });
            }
#if XBUFFER_NO_EXCEPTIONS
            if (size_ == old_size) return end();   // failed: nothing changed
#endif
            return data() + index;
        }

        // `count` is a constant in the type, so that the erase of one is compiled for
        // one. One hook for every branch: a second copy kept Clang from inlining it.
        template <typename Count = std::integral_constant<size_type, 1>>
        XBUFFER_DETAIL_INLINE_MSVC void erase_index(size_type index, Count count = {}) {
            constexpr bool one = !std::is_same_v<Count, size_type>;
            if (index >= size_) return;
            if constexpr (!one) {
                if (count == 0) return;
                if (index + count == size_) return truncate(index);
            }
            if (one && index + 1 == size_) {
                pop_last();
                if constexpr (detail::scrub_erased && !detail::scrub_popped) scrub(size_, size_ + 1);
            } else if constexpr (std::is_trivially_copyable_v<T>) {
                // The head stays in registers across the move, which compilers reload otherwise.
                const size_type n = size_;
                T* const items = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta);
                std::memmove(items + index, items + index + count, std::size_t(n - index - count) * sizeof(T));
                size_ = n - count;
                if constexpr (detail::scrub_erased) std::memset(static_cast<void*>(items + (n - count)), 0, count * sizeof(T));
            } else if constexpr (detail::shift_relocate_supported<T>()) {
                // One memmove plus a rebase of the moved run's inline heads.
                auto* items = data();
                const auto moved = size_ - index - count;
                for (size_type i = 0; i < count; ++i) std::destroy_at(items + index + i);
#if defined(__linux__) && UINTPTR_MAX > 0xFFFFFFFFu
                fixed_detail::overlap_move_down(static_cast<void*>(items + index), static_cast<const void*>(items + index + count), std::size_t(moved) * sizeof(T));
#else
                // GCC warns here (-Warray-bounds, -Wstringop-overread) when it cannot rule out data() == nullptr.
                T* const live = live_data();
                std::memmove(static_cast<void*>(live + index), static_cast<const void*>(live + index + count), std::size_t(moved) * sizeof(T));
#endif
                detail::shift_rebase_moved(items + index, moved, static_cast<std::int32_t>(count * sizeof(T)));
                for (size_type i = size_ - count; i < size_; ++i) {
                    detail::empty_vacated_slot(items + i);
                    std::destroy_at(items + i);
                }
                size_ -= count;
                scrub(size_, size_ + count);
            } else if constexpr (fixed_detail::can_relocate_without_allocation<T>()) {
                for (size_type i = 0; i < count; ++i) std::destroy_at(data() + index + i);
                for (size_type i = index; i + count < size_; ++i) {
                    fixed_detail::relocate_construct(data() + i, data()[i + count]);
                    std::destroy_at(data() + i + count);
                }
                size_ -= count;
                scrub(size_, size_ + count);
            } else {
                const auto alloc = element_binding();
                rebuild(size_ - count, capacity_, [&](T* dst, size_type i) {
                    fixed_detail::transfer_construct(dst, data()[i < index ? i : i + count], alloc);
                });
                return;
            }
            if constexpr (one) note_popped(size_);
            else note_shrunk(size_ + count, size_);
        }

        template <typename Construct>
        void replace_construct(size_type index, Construct&& construct) {
            if constexpr (fixed_detail::can_relocate_without_allocation<T>()) {
                with_staged(construct, [&](T& staged) {
                    std::destroy_at(data() + index);
                    fixed_detail::relocate_construct(data() + index, staged);
                });
            } else {
                const auto alloc = element_binding();
                rebuild(size_, capacity_, [&](T* dst, size_type i) {
                    if (i == index) construct(dst);
                    else fixed_detail::transfer_construct(dst, data()[i], alloc);
                });
            }
        }

        // Append to a full vector: builds the element at its final slot, then relocates
        // the old run, so that arguments aliasing old elements stay valid. If construct
        // throws, the old run is untouched. False for types that keep the general paths.
        template <typename Construct>
        bool append_grow(Construct& construct) {
            if constexpr (std::is_trivially_copyable_v<T> ||
                          !fixed_detail::can_relocate_without_allocation<T>()) {
                return false;
            } else {
                auto new_cap = grown_capacity();
                const auto alloc = bound_binding();
                void* block = nullptr; // null: grown in place
                const auto grow = [&](size_type cap) XBUFFER_DETAIL_LAMBDA_INLINE {
                    const auto bytes = static_cast<std::uint32_t>(cap * sizeof(T));
                    if (!fixed_detail::try_expand_dynamic_bytes(
                            alloc, data(), static_cast<std::uint32_t>(capacity_ * sizeof(T)), bytes, alignof(T),
                            nullptr))
                        block = fixed_detail::allocate_dynamic_bytes(alloc, bytes, alignof(T));
                };
                fixed_detail::grow_or_refit(*this, new_cap, size_ + 1u, grow, [&](size_type cap) {
                    new_cap = cap;
                    grow(cap);
                });
                if (!block) {
                    (void)detail::rebuild_dynamic_array<T>(data(), new_cap, size_);
                    capacity_ = new_cap;
                    XBUFFER_SOFT_BUILD(T, (construct(data() + size_)), std::destroy_at(data() + size_); return true;);
                    ++size_;
                    return true;
                }
                const auto new_bytes = static_cast<std::uint32_t>(new_cap * sizeof(T));
                auto* fresh = detail::begin_dynamic_array<T>(block, new_cap);
                std::int32_t delta = 0;
                XBUFFER_TRY {
                    fixed_detail::set_rel32_in_payload(delta, &data_delta, fresh);
                    XBUFFER_SOFT_BUILD(T, (construct(fresh + size_)), std::destroy_at(fresh + size_);
                                       fixed_detail::retire_dynamic_bytes(alloc, fresh, new_bytes); return true;);
                } XBUFFER_CATCH(...) {
                    fixed_detail::retire_dynamic_bytes(alloc, fresh, new_bytes);
                    XBUFFER_RETHROW;
                }
                auto* old = data();
                const auto old_cap = capacity_;
                relocate_live_run(fresh, old);
                data_delta = delta;
                capacity_ = new_cap;
                ++size_;
                fixed_detail::retire_dynamic_bytes(alloc, old, static_cast<std::uint32_t>(old_cap * sizeof(T)));
                return true;
            }
        }

        // Leaves `old` emptied, with bindings kept.
        void relocate_live_run(T* fresh, T* old) noexcept
            requires (fixed_detail::can_relocate_without_allocation<T>()) {
            if (size_ == 0) return;
            if constexpr (detail::shift_relocate_supported<T>()) {
                std::memcpy(static_cast<void*>(fresh), static_cast<const void*>(old),
                            std::size_t(size_) * sizeof(T));
                detail::shift_rebase_moved(fresh, size_, static_cast<std::int32_t>(
                    reinterpret_cast<const char*>(old) - reinterpret_cast<const char*>(fresh)));
                for (size_type i = 0; i < size_; ++i) detail::empty_vacated_slot(old + i);
            } else if constexpr (std::is_trivially_copyable_v<T> && !std::is_array_v<T> &&
                                 sizeof(T) <= 16) {
                // The loop reloads size_ every iteration (a store through `fresh` may alias
                // the head); for larger elements the copy gained nothing.
                std::memcpy(static_cast<void*>(fresh), static_cast<const void*>(old),
                            std::size_t(size_) * sizeof(T));
            } else {
                for (size_type i = 0; i < size_; ++i) {
                    fixed_detail::relocate_construct(fresh + i, old[i]);
                }
            }
            fixed_detail::destroy_n(old, size_);
        }

        template <typename Construct, typename Commit>
        void with_staged(Construct&& construct, Commit&& commit) {
            fixed_detail::with_staged<T>(this, bound_binding(), construct, commit);
        }

        XBUFFER_DETAIL_INLINE bool try_resize_trivial_in_place(std::size_t count) noexcept {
            if constexpr (std::is_trivially_destructible_v<T>) {
                const auto old_size = size_;
                if (count <= old_size) {
                    const auto n = static_cast<size_type>(count);
                    size_ = n;
                    note_shrunk(old_size, n);
                    scrub(n, old_size);
                    return true;
                }
                if constexpr (std::is_trivially_copyable_v<T> && std::is_nothrow_default_constructible_v<T>) {
                    if (count <= capacity_) {
                        const auto n = static_cast<size_type>(count);
                        T* const items = live_data();
                        std::uninitialized_value_construct_n(items + old_size, n - old_size);
                        for (size_type i = old_size; i < n; ++i) detail::scrub_implicit_padding(items + i);
                        size_ = n;
                        return true;
                    }
                }
            }
            return false;
        }

        // Growth goes out of line straight to the new block: count > capacity_ is known.
        XBUFFER_DETAIL_INLINE void resize_default_scalar(std::size_t count) requires std::is_scalar_v<T> {
            if (count > capacity_) [[unlikely]] {
                resize_default_scalar_grow(count);
                return;
            }
            const auto n = static_cast<size_type>(count);
            const auto old_size = size_;
            if (n <= old_size) {
                size_ = n;
                note_shrunk(old_size, n);
                scrub(n, old_size);
                return;
            }
            std::uninitialized_value_construct_n(live_data() + old_size, n - old_size);
            size_ = n;
        }

        XBUFFER_DETAIL_NOINLINE bool resize_default_step(std::size_t requested) requires std::is_scalar_v<T> {
            if (!take_step(requested)) return false;
            resize_default_scalar(requested);
            return true;
        }
        XBUFFER_DETAIL_NOINLINE void resize_default_scalar_grow(std::size_t requested) requires std::is_scalar_v<T> {
            if (fixed_detail::small_step<T>(capacity_, requested) && resize_default_step(requested)) return;
            XBUFFER_SOFT_PREFLIGHT(this, fixed_detail::BlockRequest{requested}, );
            const auto count = checked_count(requested);
            const auto old_size = size_;
            const auto alloc = bound_binding();
            const auto bytes = static_cast<std::uint32_t>(count * sizeof(T));
            if (void* const block = fixed_detail::try_expand_dynamic_bytes(
                    alloc, data(), static_cast<std::uint32_t>(capacity_ * sizeof(T)), bytes, alignof(T), &data_delta)) {
                auto* expanded = detail::rebuild_dynamic_array<T>(block, count, old_size);
                std::uninitialized_value_construct_n(expanded + old_size, count - old_size);
                size_ = count;
                capacity_ = count;
                return;
            }
            resize_construct(count, [&](T* dst) {
                fixed_detail::default_construct(dst, alloc);
            });
        }

        // Room: the capacity, when more than `count` (left out: a constant in the type).
        // Steps: a small step for default elements, Fill: for copies of a value.
        // Within: the capacity holds `count`.
        struct Steps {};
        template <typename Value> struct Fill { const Value& source; };
        struct Within {};
        template <typename Construct, typename Room = std::integral_constant<size_type, 0>>
        void resize_construct(size_type count, Construct&& construct, Room room = {}) {
            const size_type cap = [&] {
                if constexpr (std::is_same_v<Room, size_type>) return std::max(room, count);
                else return count;
            }();
            if (count > max_size()) detail::throw_capacity_exceeded();
            if (count <= size_) {
                truncate(count);
            } else if (count <= capacity_) {
                auto old_size = size_;
                XBUFFER_TRY {
                    while (size_ < count) {
                        XBUFFER_SOFT_BUILD(T, (construct(data() + size_)), std::destroy_at(data() + size_);
                                           truncate(old_size); return;);
                        ++size_;
                    }
                } XBUFFER_CATCH(...) {
                    const auto built = size_;
                    while (size_ > old_size) pop_back();
                    scrub(old_size, built);
                    XBUFFER_RETHROW;
                }
            } else if constexpr (std::is_same_v<Room, Within>) {
            } else if constexpr (fixed_detail::can_relocate_without_allocation<T>()) {
                if constexpr (!fixed_detail::grows_in_steps<T>()) {
                } else if constexpr (std::is_same_v<Room, Steps>) {
                    if (fixed_detail::small_step<T>(capacity_, count) && default_step(count)) return;
                } else if constexpr (requires { room.source; }) {
                    if (fixed_detail::small_step<T>(capacity_, count) && fill_step(count, room.source, construct)) return;
                }
                // Every potentially throwing operation comes before the old prefix is
                // touched: fill arguments may refer to an old element.
                XBUFFER_SOFT_PREFLIGHT_BLOCK(this, std::size_t(cap) * sizeof(T), alignof(T), );
                const auto alloc = bound_binding();
                const auto old_size = size_;
                const auto old_cap = capacity_;
                auto* old = data();
                const auto bytes = static_cast<std::uint32_t>(cap * sizeof(T));
                auto* fresh = detail::begin_dynamic_array<T>(fixed_detail::allocate_dynamic_bytes(
                    alloc, bytes, alignof(T)), cap);
                size_type tail_built = 0;
                std::int32_t delta = 0;
                XBUFFER_TRY {
                    fixed_detail::set_rel32_in_payload(delta, &data_delta, fresh);
                    for (; tail_built < count - old_size; ++tail_built)
                        XBUFFER_SOFT_BUILD(T, (construct(fresh + old_size + tail_built)),
                                           fixed_detail::destroy_n(fresh + old_size, tail_built + 1u);
                                           fixed_detail::retire_dynamic_bytes(alloc, fresh, bytes); return;);
                } XBUFFER_CATCH(...) {
                    fixed_detail::destroy_n(fresh + old_size, tail_built);
                    fixed_detail::retire_dynamic_bytes(alloc, fresh, bytes);
                    XBUFFER_RETHROW;
                }
                for (size_type i = 0; i < old_size; ++i)
                    fixed_detail::relocate_construct(fresh + i, old[i]);
                fixed_detail::destroy_n(old, old_size);
                data_delta = delta;
                size_ = count;
                capacity_ = cap;
                fixed_detail::retire_dynamic_bytes(
                    alloc, old, static_cast<std::uint32_t>(old_cap * sizeof(T)));
            } else {
                const auto alloc = element_binding();
                rebuild(count, cap, [&](T* dst, size_type i) {
                    if (i < size_) fixed_detail::transfer_construct(dst, data()[i], alloc);
                    else construct(dst);
                });
            }
        }

    private:
        // Spare watch (XBufferCore::note_spare_head): a shrink in place that crosses a
        // quarter of the capacity registers the head when capacity >= spare_watch_min_bytes.
        // A function, not a data member: MSVC evaluates a static member's initializer
        // where T may be incomplete.
        static constexpr size_type spare_watch_min_capacity() noexcept {
            return static_cast<size_type>((XBufferCore::spare_watch_min_bytes + sizeof(T) - 1u) / sizeof(T));
        }
        // pop_back without the watch, for erase_index. size_ > 0.
        size_type pop_last() {
            const size_type last = size_ - 1u;
            T* const slot = fixed_detail::resolve_rel32_live<T>(&data_delta, data_delta) + last;
            fixed_detail::destroy_n(slot, 1);
            size_ = last;
            if constexpr (detail::scrub_popped) std::memset(static_cast<void*>(slot), 0, sizeof(T));
            else if constexpr (detail::settles_vacated_heads<T>()) detail::empty_vacated_slot(slot);
            return last;
        }
        // The compiler fence makes the capacity test compare memory directly.
        XBUFFER_DETAIL_INLINE void note_popped(size_type new_size) const noexcept {
            if (capacity_ >= spare_watch_min_capacity()) [[unlikely]] {
                std::atomic_signal_fence(std::memory_order_seq_cst);
                if (new_size == (static_cast<size_type>(capacity_) >> 2)) [[unlikely]]
                    XBufferCore::note_spare_head(this, static_cast<std::uint32_t>(sizeof(T)));
            }
        }
        XBUFFER_DETAIL_INLINE void note_shrunk(size_type old_size, size_type new_size) const noexcept {
            if (capacity_ >= spare_watch_min_capacity()) [[unlikely]] note_shrunk_cold(old_size, new_size);
        }
        // Tests the old size, which is in a register, not the capacity in memory.
        XBUFFER_DETAIL_INLINE void note_cleared(size_type old_size) const noexcept {
            if (old_size > spare_watch_min_capacity() / 4u) [[unlikely]] note_shrunk_cold(old_size, 0);
        }
        XBUFFER_DETAIL_COLD void note_shrunk_cold(size_type old_size, size_type new_size) const noexcept {
            if (capacity_ < spare_watch_min_capacity()) return;
            const size_type quarter = static_cast<size_type>(capacity_) >> 2;
            if (new_size <= quarter && old_size > quarter)
                XBufferCore::note_spare_head(this, static_cast<std::uint32_t>(sizeof(T)));
        }
        // Out of line the old size is read from the head, so that no register holds it
        // across the copy.
        XBUFFER_DETAIL_INLINE void note_shrinking(size_type new_size) noexcept {
            if (capacity_ >= spare_watch_min_capacity()) [[unlikely]] note_shrinking_cold(new_size);
        }
        XBUFFER_DETAIL_COLD void note_shrinking_cold(size_type new_size) noexcept {
            const size_type quarter = static_cast<size_type>(capacity_) >> 2;
            if (new_size <= quarter && size_ > quarter) {
                size_ = new_size;
                XBufferCore::note_spare_head(this, static_cast<std::uint32_t>(sizeof(T)));
            }
        }

        // M4 (XBUFFER_SCRUB_ERASED): otherwise the bytes stay in spare capacity, with
        // container heads empty, until overwritten.
        XBUFFER_DETAIL_INLINE void scrub([[maybe_unused]] size_type from,
                                              [[maybe_unused]] size_type to) noexcept {
            if constexpr (detail::scrub_erased) {
                if (to <= from) return;
                if (auto* items = data())
                    std::memset(static_cast<void*>(items + from), 0, std::size_t(to - from) * sizeof(T));
            } else if constexpr (detail::settles_vacated_heads<T>()) {
                if (to <= from) return;
                T* const items = data();
                for (size_type i = from; i < to; ++i) detail::empty_vacated_slot(items + i);
            }
        }

        void copy_from(const XVectorCore& other) {
            if (other.size_ == 0) return;
            XBUFFER_SOFT_PREFLIGHT(this, 0, );   // as assign_general
            if constexpr (detail::subtree_copy_supported<T>()) {
                if constexpr (std::is_trivially_copyable_v<T>) {
                    assign_trivial_copy(other);
                    return;
                } else if (detail::subtree_copy_assign(*this, other)) {
                    return;
                }
            }
            const auto alloc = element_binding();
            reserve(other.size_);
#if XBUFFER_NO_EXCEPTIONS
            if (capacity_ < other.size_) return;
#endif
            size_type constructed = 0;
            XBUFFER_TRY {
                for (; constructed < other.size_; ++constructed) {
                    XBUFFER_SOFT_BUILD(T, (fixed_detail::transfer_construct(
                        data() + constructed, other.data()[constructed], alloc)),
                        fixed_detail::destroy_n(data(), constructed + 1u); return;);
                }
            } XBUFFER_CATCH(...) {
                fixed_detail::destroy_n(data(), constructed);
                size_ = 0;
                XBUFFER_RETHROW;
            }
            size_ = other.size_;
        }

        // Out of line under Clang, which otherwise kept assign_general out of line and
        // paid larger register saves for an empty source.
        XBUFFER_DETAIL_NOINLINE_CLANG void assign_trivial_copy(const XVectorCore& other) {
            assign_range(std::span<const T>(other.data(), other.size_));
            auto* items = data();
            for (size_type i = 0; i < size_; ++i) detail::scrub_implicit_padding(items + i);
        }

        XBUFFER_DETAIL_NOINLINE void release_live() noexcept {
            release_in(binding());
        }

        XBUFFER_DETAIL_INLINE void release() noexcept {
            if (data_delta != 0) [[unlikely]] release_live();
        }

        void release_in(allocator_type alloc) noexcept {
            T* old_data = data();
            size_type old_size = size_;
            size_type old_cap = capacity_;

            data_delta = 0;
            size_ = 0;
            capacity_ = 0;

            if (old_data && alloc.segment) {
                fixed_detail::destroy_n(old_data, old_size);
                fixed_detail::retire_dynamic_bytes(
                    alloc, old_data, static_cast<std::uint32_t>(old_cap * sizeof(T)));
            }
        }
    };

    template <typename T>
    class XSet : public XVectorCore<T> {
        using Base = XVectorCore<T>;

    public:
        using key_type = T;
        using value_type = typename Base::value_type;
        using allocator_type = typename Base::allocator_type;
        using iterator = typename Base::iterator;
        using const_iterator = typename Base::const_iterator;

        friend void swap(XSet& a, XSet& b) { fixed_detail::swap_objects(a, b); }
        XSet() = default;

        template <fixed_detail::names_payload Alloc>
        explicit XSet(const Alloc& alloc) noexcept(noexcept(fixed_detail::allocator_ref_of(alloc)))
            : Base(fixed_detail::allocator_ref_of(alloc)) {}

        XSet(const XSet&) = delete;  // cannot leave its buffer: read it there (const auto&) or copy it into std types; order with XVector::sort(), swap(); add with emplace_back()
        XSet(XSet&&) = delete;       // cannot leave its buffer: read it there (const auto&) or copy it into std types; order with XVector::sort(), swap(); add with emplace_back()

        template <typename Alloc>
        XSet(const XSet& other, const Alloc& alloc)
            : Base(fixed_detail::allocator_ref_of(alloc)) {
            Base::operator=(other);
        }

        XSet& operator=(const XSet&) = default;
        XSet& operator=(XSet&&) = default;

        template <typename KeyLike>
        iterator find(const KeyLike& key) { return const_cast<T*>(std::as_const(*this).find(key).operator->()); }

        template <typename KeyLike>
        const_iterator find(const KeyLike& key) const {
            const auto* items = Base::data();
            const auto& sought = fixed_detail::sought_key<T>(key);
            const auto index = fixed_detail::lower_bound_index(items, Base::size(), sought, [](const T& value) -> const T& { return value; });
            return index < Base::size() && fixed_detail::ordered_equal(items[index], sought) ? items + index : Base::end();
        }

        template <typename KeyLike>
        bool contains(const KeyLike& key) const {
            return find(key) != Base::end();
        }

        // [first, last) must be strictly ascending: one exact block, no lookup. Under
        // XBUFFER_CHECK_SORTED an unordered input throws invalid_argument and leaves
        // the set unchanged.
        template <std::forward_iterator It, std::sentinel_for<It> S>
            requires requires(T* dst, It it, allocator_type alloc) { fixed_detail::construct_bound(dst, alloc, *it); }
        void assign_sorted(It first, S last) {
            if constexpr (std::contiguous_iterator<It> && std::sized_sentinel_for<S, It> &&
                          std::is_same_v<std::remove_cv_t<std::iter_value_t<It>>, T> &&
                          std::is_trivially_copyable_v<T>) {
                const auto count = static_cast<std::size_t>(last - first);
                assign_sorted(std::span<const T>(count ? std::to_address(first) : nullptr, count));
            } else {
                if constexpr (detail::check_sorted)
                    if (!fixed_detail::strictly_ascending(first, last, [](const auto& v) -> const auto& { return v; }))
                        XBUFFER_THROW(XException(XErrc::invalid_argument, "assign_sorted: input not strictly ascending"));
                const auto count = static_cast<std::size_t>(std::ranges::distance(first, last));
                const auto alloc = Base::element_binding();
                Base::fill_construct(first, last, count, [&](T* dst, auto&& value) {
                    fixed_detail::construct_bound(dst, alloc, std::forward<decltype(value)>(value));
                });
            }
        }

        template <std::ranges::forward_range R>
            requires requires(R& range) { std::declval<XSet&>().assign_sorted(std::ranges::begin(range), std::ranges::end(range)); }
        void assign_sorted(R&& range) {
            assign_sorted(std::ranges::begin(range), std::ranges::end(range));
        }

        void assign_sorted(std::span<const T> values)
            requires (std::is_trivially_copyable_v<T> && !std::is_const_v<T> && !std::is_volatile_v<T>) {
            if constexpr (detail::check_sorted)
                if (!fixed_detail::strictly_ascending(values.begin(), values.end(), [](const T& v) -> const T& { return v; }))
                    XBUFFER_THROW(XException(XErrc::invalid_argument, "assign_sorted: input not strictly ascending"));
            Base::assign_range(values);
        }

        XBUFFER_DETAIL_INLINE std::pair<iterator, bool> insert(const T& value) {
            if constexpr (std::is_floating_point_v<T>)
                if (fixed_detail::nan_key<T>(value)) [[unlikely]] {
                    fixed_detail::reject_nan_key();
                    return {Base::end(), false};
                }
            auto* items = Base::data();
            const std::uint32_t size = Base::size();
            auto construct = [&](T* dst) {
                fixed_detail::transfer_construct(dst, value, Base::element_binding());
            };
            if (size == 0 || fixed_detail::ordered_less(items[size - 1], value)) {
                XBUFFER_SOFT_GROWTH_IF(size >= Base::capacity_, this, Base::soft_grow_bytes(value), size + 1u,
                                       fixed_detail::insert_extra<T>(value), {Base::end(), false});
                const iterator at = Base::append_after_last_construct(construct);
                return {at, XBUFFER_SOFT_PLACED(at)};
            }
            const auto index = fixed_detail::insert_index_below_last(
                items, size, value, [](const T& item) -> const T& { return item; });
            if (fixed_detail::ordered_equal(items[index], value)) return {items + index, false};
            XBUFFER_SOFT_GROWTH_IF(size >= Base::capacity_, this, Base::soft_grow_bytes(value), size + 1u,
                                   fixed_detail::insert_extra<T>(value), {Base::end(), false});
            const iterator at = Base::template insert_before_end_construct<true>(index, construct);
            return {at, XBUFFER_SOFT_PLACED(at)};
        }

        template <typename Arg>
            requires alloc_aware_convertible<T, Arg>
        XBUFFER_DETAIL_INLINE std::pair<iterator, bool> insert(Arg&& arg) {
            if constexpr (std::is_floating_point_v<T>)
                if (fixed_detail::nan_key<T>(arg)) [[unlikely]] {
                    fixed_detail::reject_nan_key();
                    return {Base::end(), false};
                }
            auto* items = Base::data();
            const std::uint32_t size = Base::size();
            auto construct = [&](T* dst) {
                fixed_detail::construct_bound(dst, Base::element_binding(), std::forward<Arg>(arg));
            };
            if (size == 0 || fixed_detail::ordered_less(items[size - 1], arg)) {
                XBUFFER_SOFT_GROWTH_IF(size >= Base::capacity_, this, Base::soft_grow_bytes(arg), size + 1u,
                                       fixed_detail::insert_extra<T>(arg), {Base::end(), false});
                const iterator at = Base::append_after_last_construct(construct);
                return {at, XBUFFER_SOFT_PLACED(at)};
            }
            const auto index = fixed_detail::insert_index_below_last(
                items, size, arg, [](const T& item) -> const T& { return item; });
            if (fixed_detail::ordered_equal(items[index], arg)) return {items + index, false};
            XBUFFER_SOFT_GROWTH_IF(size >= Base::capacity_, this, Base::soft_grow_bytes(arg), size + 1u,
                                   fixed_detail::insert_extra<T>(arg), {Base::end(), false});
            const iterator at = Base::template insert_before_end_construct<true>(index, construct);
            return {at, XBUFFER_SOFT_PLACED(at)};
        }

        template <typename... Args>
        std::pair<iterator, bool> emplace(Args&&... args) {
            if constexpr (sizeof...(Args) == 1) {
                return insert(std::forward<Args>(args)...);
            } else {
                XBUFFER_SOFT_PREFLIGHT_BLOCK(this, sizeof(T), alignof(T), {Base::end(), false});
                const auto alloc = Base::bound_binding();
                auto* staged = detail::begin_dynamic_array<T>(
                fixed_detail::allocate_dynamic_bytes(alloc, sizeof(T), alignof(T)), 1u);
                bool constructed = false;
                XBUFFER_TRY {
                    XBUFFER_SOFT_BUILD(T, (fixed_detail::construct_bound(staged, alloc, std::forward<Args>(args)...)),
                                       std::destroy_at(staged);
                                       fixed_detail::retire_dynamic_bytes(alloc, staged, sizeof(T));
                                       return {Base::end(), false};);
                    constructed = true;
                    auto result = insert(*staged);
                    std::destroy_at(staged);
                    fixed_detail::retire_dynamic_bytes(alloc, staged, sizeof(T));
                    return result;
                } XBUFFER_CATCH(...) {
                    if (constructed) std::destroy_at(staged);
                    fixed_detail::retire_dynamic_bytes(alloc, staged, sizeof(T));
                    XBUFFER_RETHROW;
                }
            }
        }

        template <typename KeyLike>
        std::size_t count(const KeyLike& key) const { return contains(key); }
        template <typename KeyLike>
        const_iterator lower_bound(const KeyLike& key) const {
            return Base::begin() + fixed_detail::lower_bound_index(
                Base::data(), Base::size(), fixed_detail::sought_key<T>(key),
                [](const T& value) -> const T& { return value; });
        }
        template <std::input_iterator It, std::sentinel_for<It> S>
            requires fixed_detail::made_from<T, std::iter_reference_t<It>>
        void insert(It first, S last) {
            for (; first != last; ++first) insert(*first);
        }
        void insert(std::initializer_list<fixed_detail::listed_t<T>> values) { insert(values.begin(), values.end()); }
        // Replaces the values with those of a range, in any order.
        template <std::ranges::forward_range R>
            requires (!std::is_base_of_v<XSet, std::remove_cvref_t<R>> &&
                      fixed_detail::made_from<T, std::ranges::range_reference_t<R>>)
        XSet& operator=(R&& values) {
            Base::template assign_keyed<T>(std::ranges::begin(values), std::ranges::end(values), std::identity{},
                [](T* dst, const allocator_type& alloc, auto&& value) {
                    fixed_detail::construct_bound(dst, alloc, std::forward<decltype(value)>(value));
                });
            return *this;
        }
        XSet& operator=(std::initializer_list<fixed_detail::listed_t<T>> values) {
            return *this = std::span(values.begin(), values.size());
        }

        using Base::erase;
        iterator erase(const_iterator pos) {
            const auto index = static_cast<std::uint32_t>(pos - Base::begin());
            Base::erase_index(index);
            return Base::data() + index;
        }
        // Clang needs the hint since the spare watch made erase_index larger.
        template <typename KeyLike>
            requires (!std::is_convertible_v<const KeyLike&, const_iterator>)
        XBUFFER_DETAIL_INLINE_CLANG std::uint32_t erase(const KeyLike& key) {
            const auto it = find(key);
            if (it == Base::end()) return 0;
            Base::erase_index(static_cast<std::uint32_t>(it - Base::begin()));
            return 1;
        }

        iterator insert(const_iterator, const T& value) {
            return insert(value).first;
        }

        template <typename Arg>
            requires alloc_aware_convertible<T, Arg>
        iterator insert(const_iterator, Arg&& arg) {
            return insert(std::forward<Arg>(arg)).first;
        }
    };

    template <typename K, typename V>
    class XMap : public XVectorCore<XKeyValue<K, V>> {
        using value_base = XVectorCore<XKeyValue<K, V>>;
        using listed = fixed_detail::listed_t<XKeyValue<K, V>>;

    public:
        using key_type = K;
        using mapped_type = V;
        using value_type = typename value_base::value_type;
        using allocator_type = typename value_base::allocator_type;
        using iterator = typename value_base::iterator;
        using const_iterator = typename value_base::const_iterator;

        friend void swap(XMap& a, XMap& b) { fixed_detail::swap_objects(a, b); }
        XMap() = default;

        template <fixed_detail::names_payload Alloc>
        explicit XMap(const Alloc& alloc) noexcept(noexcept(fixed_detail::allocator_ref_of(alloc)))
            : value_base(fixed_detail::allocator_ref_of(alloc)) {}

        XMap(const XMap&) = delete;  // cannot leave its buffer: read it there (const auto&) or copy it into std types; order with XVector::sort(), swap(); add with emplace_back()
        XMap(XMap&&) = delete;       // cannot leave its buffer: read it there (const auto&) or copy it into std types; order with XVector::sort(), swap(); add with emplace_back()

        template <typename Alloc>
        XMap(const XMap& other, const Alloc& alloc)
            : value_base(fixed_detail::allocator_ref_of(alloc)) {
            value_base::operator=(other);
        }

        XMap& operator=(const XMap&) = default;
        XMap& operator=(XMap&&) = default;

        template <typename KeyLike>
        iterator find(const KeyLike& key) { return const_cast<value_type*>(std::as_const(*this).find(key).operator->()); }

        template <typename KeyLike>
        const_iterator find(const KeyLike& key) const {
            const auto* items = value_base::data();
            const auto& sought = fixed_detail::sought_key<K>(key);
            const auto index = fixed_detail::lower_bound_index(items, value_base::size(), sought, [](const value_type& item) -> const K& { return item.first; });
            return index < value_base::size() && fixed_detail::ordered_equal(items[index].first, sought) ? items + index : value_base::end();
        }

        template <typename KeyLike>
        bool contains(const KeyLike& key) const {
            return find(key) != value_base::end();
        }

        template <typename KeyArg, typename... Args>
        XBUFFER_DETAIL_INLINE std::pair<iterator, bool> try_emplace(KeyArg&& key, Args&&... args) {
            if constexpr (std::is_floating_point_v<K>)
                if (fixed_detail::nan_key<K>(key)) [[unlikely]] {
                    fixed_detail::reject_nan_key();
                    return {value_base::end(), false};
                }
            auto* items = value_base::data();
            const std::uint32_t size = value_base::size();
            auto construct = [&](value_type* dst) {
                construct_entry(dst, std::forward<KeyArg>(key), std::forward<Args>(args)...);
            };
            if (size == 0 || fixed_detail::ordered_less(items[size - 1].first, key)) {
                XBUFFER_SOFT_GROWTH_IF(size >= value_base::capacity_, this, value_base::soft_grow_bytes(key, args...),
                                       size + 1u, fixed_detail::insert_extra<value_type>(key, args...),
                                       {value_base::end(), false});
                const iterator at = value_base::append_after_last_construct(construct);
                return {at, XBUFFER_SOFT_PLACED(at)};
            }
            const auto index = fixed_detail::insert_index_below_last(
                items, size, key, [](const value_type& item) -> const K& { return item.first; });
            if (fixed_detail::ordered_equal(items[index].first, key)) return {items + index, false};
            XBUFFER_SOFT_GROWTH_IF(size >= value_base::capacity_, this, value_base::soft_grow_bytes(key, args...),
                                   size + 1u, fixed_detail::insert_extra<value_type>(key, args...),
                                   {value_base::end(), false});
            const iterator at = value_base::template insert_before_end_construct<true>(index, construct);
            return {at, XBUFFER_SOFT_PLACED(at)};
        }

        template <fixed_detail::narrowed_key<K> KeyArg, typename... Args>
        std::pair<iterator, bool> try_emplace(KeyArg&& key, Args&&... args) {
            return try_emplace(static_cast<K>(key), std::forward<Args>(args)...);
        }

        template <typename KeyArg, typename ValueArg>
        std::pair<iterator, bool> emplace(KeyArg&& key, ValueArg&& value) {
            return try_emplace(std::forward<KeyArg>(key), std::forward<ValueArg>(value));
        }

        // Pair-like entries (e.first, e.second) with strictly ascending keys: one exact
        // block, no lookup. Under XBUFFER_CHECK_SORTED an unordered input throws
        // invalid_argument and leaves the map unchanged.
        template <std::forward_iterator It, std::sentinel_for<It> S>
            requires requires(It it) { (*it).first; (*it).second; }
        void assign_sorted(It first, S last) {
            if constexpr (std::contiguous_iterator<It> && std::sized_sentinel_for<S, It> &&
                          std::is_same_v<std::remove_cv_t<std::iter_value_t<It>>, value_type> &&
                          std::is_trivially_copyable_v<value_type>) {
                const auto count = static_cast<std::size_t>(last - first);
                assign_sorted(std::span<const value_type>(count ? std::to_address(first) : nullptr, count));
            } else {
                if constexpr (detail::check_sorted)
                    if (!fixed_detail::strictly_ascending(first, last, [](const auto& e) -> const auto& { return e.first; }))
                        XBUFFER_THROW(XException(XErrc::invalid_argument, "assign_sorted: keys not strictly ascending"));
                const auto count = static_cast<std::size_t>(std::ranges::distance(first, last));
                const auto alloc = value_base::element_binding();
                value_base::fill_construct(first, last, count, [&](value_type* dst, auto&& entry) {
                    construct_entry_in(alloc, dst, std::forward<decltype(entry)>(entry).first,
                                       std::forward<decltype(entry)>(entry).second);
                });
            }
        }

        template <std::ranges::forward_range R>
            requires requires(R& range) { std::declval<XMap&>().assign_sorted(std::ranges::begin(range), std::ranges::end(range)); }
        void assign_sorted(R&& range) {
            assign_sorted(std::ranges::begin(range), std::ranges::end(range));
        }

        void assign_sorted(std::span<const value_type> values)
            requires (std::is_trivially_copyable_v<value_type>) {
            if constexpr (detail::check_sorted)
                if (!fixed_detail::strictly_ascending(values.begin(), values.end(),
                                                      [](const value_type& e) -> const K& { return e.first; }))
                    XBUFFER_THROW(XException(XErrc::invalid_argument, "assign_sorted: keys not strictly ascending"));
            value_base::assign_range(values);
        }

        template <typename KeyArg, typename ValueArg>
        std::pair<iterator, bool> insert_or_assign(KeyArg&& key, ValueArg&& value) {
            auto it = find(key);
            if (it != value_base::end()) {
                if constexpr (std::is_nothrow_assignable_v<V&, ValueArg&&>) {
                    it->second = std::forward<ValueArg>(value);
                    return {it, false};
                } else {
                    auto index = static_cast<std::uint32_t>(it - value_base::begin());
                    value_base::replace_construct(index,
                        [&](value_type* dst) {
                            construct_entry(dst, it->first, std::forward<ValueArg>(value));
                        });
                    return {value_base::data() + index, false};
                }
            }
            return try_emplace(std::forward<KeyArg>(key), std::forward<ValueArg>(value));
        }

        template <fixed_detail::narrowed_key<K> KeyArg, typename ValueArg>
        std::pair<iterator, bool> insert_or_assign(KeyArg&& key, ValueArg&& value) {
            return insert_or_assign(static_cast<K>(key), std::forward<ValueArg>(value));
        }

        template <typename KeyArg>
        V& operator[](KeyArg&& key) {
            auto [it, inserted] = try_emplace(std::forward<KeyArg>(key));
            (void)inserted;
#if XBUFFER_NO_EXCEPTIONS
            if (it == value_base::end()) [[unlikely]] return fixed_detail::soft_sink<V>();
#endif
            return it->second;
        }

        template <typename KeyLike>
        V& at(const KeyLike& key) {
            const auto it = find(key);
            return it != value_base::end() ? it->second : fixed_detail::nothing_there<V>("XMap::at(): no such key");
        }
        template <typename KeyLike>
        const V& at(const KeyLike& key) const { return const_cast<XMap&>(*this).at(key); }
        template <typename KeyLike>
        std::size_t count(const KeyLike& key) const { return contains(key); }
        template <typename KeyLike>
        const_iterator lower_bound(const KeyLike& key) const {
            return value_base::begin() + fixed_detail::lower_bound_index(
                value_base::data(), value_base::size(), fixed_detail::sought_key<K>(key),
                [](const value_type& item) -> const K& { return item.first; });
        }
        template <std::input_iterator It, std::sentinel_for<It> S>
            requires requires(It it) { (*it).first; (*it).second; }
        void insert(It first, S last) {
            for (; first != last; ++first) {
                auto&& entry = *first;
                try_emplace(entry.first, entry.second);
            }
        }
        void insert(std::initializer_list<listed> entries) { insert(entries.begin(), entries.end()); }
        template <typename Entry>
            requires requires(const Entry& e) { e.first; e.second; }
        std::pair<iterator, bool> insert(const Entry& entry) { return try_emplace(entry.first, entry.second); }
        std::pair<iterator, bool> insert(const listed& entry) { return try_emplace(entry.first, entry.second); }
        // Replaces the entries with those of a range, in any order.
        template <std::ranges::forward_range R>
            requires (!std::is_base_of_v<value_base, std::remove_cvref_t<R>> &&
                      requires(std::ranges::iterator_t<R> it) { (*it).first; (*it).second; })
        XMap& operator=(R&& entries) {
            value_base::template assign_keyed<K>(std::ranges::begin(entries), std::ranges::end(entries),
                [](const auto& entry) -> const auto& { return entry.first; },
                [](value_type* dst, const allocator_type& alloc, auto&& entry) {
                    construct_entry_in(alloc, dst, std::forward<decltype(entry)>(entry).first,
                                       std::forward<decltype(entry)>(entry).second);
                });
            return *this;
        }
        XMap& operator=(std::initializer_list<listed> entries) {
            return *this = std::span(entries.begin(), entries.size());
        }

        // The erased position and later positions are invalidated.
        XBUFFER_DETAIL_INLINE iterator erase_at(const_iterator pos) {
            if (pos == value_base::end()) return value_base::end();
            const auto index = static_cast<std::uint32_t>(pos - value_base::begin());
            value_base::erase_index(index);
            return value_base::data() + index;
        }

        using value_base::erase;
        iterator erase(const_iterator pos) { return erase_at(pos); }
        template <typename KeyLike>
            requires (!std::is_convertible_v<const KeyLike&, const_iterator>)
        XBUFFER_DETAIL_INLINE_CLANG std::uint32_t erase(const KeyLike& key) {
            auto it = find(key);
            if (it == value_base::end()) return 0;
            erase_at(it);
            return 1;
        }

    private:
        template <typename KeyArg, typename... Args>
        XBUFFER_DETAIL_INLINE void construct_entry(value_type* dst, KeyArg&& key, Args&&... args) {
            construct_entry_in(value_base::element_binding(), dst, std::forward<KeyArg>(key), std::forward<Args>(args)...);
        }

        template <typename KeyArg, typename... Args>
        XBUFFER_DETAIL_INLINE static void construct_entry_in(const allocator_type& alloc, value_type* dst, KeyArg&& key, Args&&... args) {
            fixed_detail::construct_bound(&dst->first, alloc, std::forward<KeyArg>(key));
            if constexpr (std::is_trivially_destructible_v<K>) {
                fixed_detail::construct_bound(&dst->second, alloc, std::forward<Args>(args)...);
            } else {
                XBUFFER_TRY {
                    fixed_detail::construct_bound(&dst->second, alloc, std::forward<Args>(args)...);
                } XBUFFER_CATCH(...) {
                    std::destroy_at(&dst->first);
                    XBUFFER_RETHROW;
                }
            }
            detail::scrub_implicit_padding(dst);  // between key and value (M6)
        }
    };

    static_assert(sizeof(XString) == 12 && alignof(XString) == 4,
        "XString ABI must stay frozen at 12 bytes, 4-aligned (wire 3.0)");
    static_assert(sizeof(XVectorCore<int>) == 12 && alignof(XVectorCore<int>) == 4,
        "XVectorCore ABI must stay frozen at 12 bytes, 4-aligned (wire 3.0)");
    static_assert(sizeof(XSet<int>) == sizeof(XVectorCore<int>),
        "XSet ABI must stay frozen at 12 bytes");
    static_assert(sizeof(XMap<int, int>) == sizeof(XVectorCore<XKeyValue<int, int>>),
        "XMap ABI must stay frozen at 12 bytes");

    namespace fixed_detail {
        // Elements change places without touching what they own: their heads are rebased,
        // blocks stay where they are and nothing is allocated in the payload.
        template <typename T>
        concept byte_movable = std::is_trivially_copyable_v<T> || detail::shift_relocate_supported<T>();

        // Begins, in the dead slot `to`, the element that lived at `from` and whose bytes
        // are now at `bytes`. Not constrained: XString's friend swap is compiled wherever
        // this header is, and byte_movable needs all of xbuffer.hpp.
        template <typename T>
        XBUFFER_DETAIL_INLINE void place_element(T* to, const void* bytes, const T* from) noexcept {
            std::memcpy(static_cast<void*>(to), bytes, sizeof(T));
            if constexpr (!std::is_trivially_copyable_v<T>)
                detail::shift_rebase_moved(to, 1, static_cast<std::int32_t>(
                    reinterpret_cast<const char*>(from) - reinterpret_cast<const char*>(to)));
        }
        template <typename T>
        void swap_elements(T* a, T* b) noexcept {
            alignas(T) std::byte held[sizeof(T)];
            std::memcpy(held, static_cast<const void*>(a), sizeof(T));
            place_element(a, b, b);
            place_element(b, held, a);
        }
        // The elements on the cycle through `start` move one step: slot `to` takes the
        // element of slot take(to). Returns how many moved.
        template <byte_movable T, typename Take>
        std::uint32_t move_cycle(T* items, std::uint32_t start, Take take) noexcept {
            alignas(T) std::byte held[sizeof(T)];
            std::memcpy(held, static_cast<const void*>(items + start), sizeof(T));
            std::uint32_t to = start, moved = 1;
            for (std::uint32_t from = take(to); from != start; from = take(to), ++moved) {
                place_element(items + to, items + from, items + from);
                to = from;
            }
            place_element(items + to, held, items + start);
            return moved;
        }
        // items[i] becomes the old items[order[i]]; `order` is used up.
        template <byte_movable T>
        void reorder_elements(T* items, std::uint32_t* order, std::uint32_t count) noexcept {
            for (std::uint32_t start = 0; start < count; ++start)
                if (order[start] != start)
                    move_cycle(items, start, [&](std::uint32_t to) { return std::exchange(order[to], to); });
        }
        // [0, middle) and [middle, count) trade places.
        template <byte_movable T>
        void rotate_elements(T* items, std::uint32_t middle, std::uint32_t count) noexcept {
            if (middle == 0 || middle >= count) return;
            const std::uint32_t back = count - middle;
            const auto bytes = [](std::uint32_t n) { return std::size_t(n) * sizeof(T); };
            std::byte held[512];
            if (bytes(std::min(middle, back)) <= sizeof(held)) {
                void* const front = items;
                if (middle <= back) {
                    std::memcpy(held, front, bytes(middle));
                    std::memmove(front, items + middle, bytes(back));
                    std::memcpy(static_cast<void*>(items + back), held, bytes(middle));
                } else {
                    std::memcpy(held, static_cast<const void*>(items + middle), bytes(back));
                    std::memmove(static_cast<void*>(items + back), front, bytes(middle));
                    std::memcpy(front, held, bytes(back));
                }
                if constexpr (!std::is_trivially_copyable_v<T>) {
                    detail::shift_rebase_moved(items, back, static_cast<std::int32_t>(bytes(middle)));
                    detail::shift_rebase_moved(items + back, middle, -static_cast<std::int32_t>(bytes(back)));
                }
            } else if constexpr (std::is_trivially_copyable_v<T>) {
                std::rotate(items, items + middle, items + count);
            } else {
                for (std::uint32_t start = 0, left = count; left != 0; ++start)
                    left -= move_cycle(items, start, [&](std::uint32_t to) {
                        return to < back ? to + middle : to - back;
                    });
            }
        }
        struct element_less {
            template <typename L, typename R>
            bool operator()(const L& lhs, const R& rhs) const { return ordered_less(lhs, rhs); }
        };
        template <typename T>
        consteval bool order_supported() {
            static_assert(byte_movable<T>,
                "XVector sort/swap/reverse/rotate, xbuffer::swap: list the element's record types with "
                "XBUFFER_RECORD or XBUFFER_ORDINARY_RECORDS (USER_GUIDE section 3.1)");
            return byte_movable<T>;
        }
        // `value` may lie in the same payload; a failure leaves `mine` as it was.
        template <typename T>
        void replace_with_copy(T& mine, const T& value) {
            if (std::addressof(mine) == std::addressof(value)) return;
            if constexpr (std::is_trivially_copyable_v<T>) {
                std::memmove(static_cast<void*>(std::addressof(mine)), std::addressof(value), sizeof(T));
            } else {
                const allocator_ref alloc{reinterpret_cast<XArena*>(detail::OwnerMap::payload_of(&mine))};
                with_staged<T>(&mine, alloc, [&](T* staged) { transfer_construct(staged, value, alloc); }, [&](T& staged) {
                    if constexpr (can_relocate_without_allocation<T>()) {
                        std::destroy_at(&mine);
                        relocate_construct(&mine, staged);
                    } else {
                        mine = std::move(staged);
                    }
                });
            }
        }
    } // namespace fixed_detail

    namespace fixed_detail {
        template <typename T>
        void swap_objects(T& a, T& b) {
            if (&a == &b) return;
            if (!detail::OwnerMap::same_payload(&a, &b) &&
                (detail::OwnerMap::payload_of(&a) || detail::OwnerMap::payload_of(&b))) [[unlikely]]
                return refuse(XErrc::invalid_argument, "xbuffer::swap: the two objects are not in one XBuffer; copy them instead");
            swap_elements(&a, &b);
        }
        // xbuffer::swap(a, b) trades two records, strings or containers of one buffer in
        // place (std::swap would hold one of them outside it). Argument lookup never finds
        // this template beside std::swap, which MSVC cannot order: strings and containers
        // have a friend swap for the std algorithms.
        namespace qualified {
            template <typename T>
                requires (schema::is_described_v<T> && detail::shift_relocate_supported<T>())
            void swap(T& a, T& b) { swap_objects(a, b); }
        }
    }
    using namespace fixed_detail::qualified;

    template <typename C, typename Predicate>
        requires requires(C& c, Predicate& predicate) { c.stable_erase_if(predicate); }
    auto erase_if(C&& c, Predicate predicate) { return c.stable_erase_if(predicate); }

    template <typename T>
    class XVector : public XVectorCore<T> {
        using Base = XVectorCore<T>;

        std::uint32_t index_from(typename Base::const_iterator pos) const noexcept {
            auto* first = Base::data();
            const T* at = std::to_address(pos);
            if (!first || !at) return 0;
            return static_cast<std::uint32_t>(at - first);
        }

        template <typename Arg>
        typename Base::iterator insert_value(typename Base::const_iterator pos, Arg&& arg) {
            XBUFFER_SOFT_GROWTH_IF(Base::size_ >= Base::capacity_, this, fixed_detail::grow_bytes<T>(Base::capacity_) + fixed_detail::deep_bytes(arg),
                                   Base::size_ + 1u, fixed_detail::insert_extra<T>(arg), Base::end());
            auto index = index_from(pos);
            return Base::insert_construct(index, [&](T* dst) {
                fixed_detail::construct_bound(dst, Base::element_binding(), std::forward<Arg>(arg));
            });
        }

    public:
        using allocator_type = typename Base::allocator_type;
        using value_type = typename Base::value_type;
        using size_type = typename Base::size_type;
        using iterator = typename Base::iterator;
        using const_iterator = typename Base::const_iterator;
        using Base::operator[];
        using Base::begin;
        using Base::end;
        using Base::front;
        using Base::back;
        using Base::data;
        using Base::size;
        using Base::capacity;
        using Base::empty;
        using Base::clear;
        using Base::reserve;
        using Base::append_range;
        using Base::assign_range;
        using Base::assign_bytes;
        using Base::assign;
        using Base::pop_back;
        using Base::emplace_back;

        friend void swap(XVector& a, XVector& b) { fixed_detail::swap_objects(a, b); }
        XVector() = default;

        template <fixed_detail::names_payload Alloc>
        explicit XVector(const Alloc& alloc) noexcept(noexcept(fixed_detail::allocator_ref_of(alloc)))
            : Base(fixed_detail::allocator_ref_of(alloc)) {}

        XVector(const XVector&) = delete;  // cannot leave its buffer: read it there (const auto&) or copy it into std types; order with XVector::sort(), swap(); add with emplace_back()
        XVector(XVector&&) = delete;       // cannot leave its buffer: read it there (const auto&) or copy it into std types; order with XVector::sort(), swap(); add with emplace_back()

        template <typename Alloc>
        XVector(const XVector& other, const Alloc& alloc)
            : Base(fixed_detail::allocator_ref_of(alloc)) {
            Base::operator=(other);
        }

        XVector& operator=(const XVector&) = default;
        XVector& operator=(XVector&&) = default;

        using Base::push_back;

        template <typename Arg>
            requires alloc_aware_convertible<T, Arg>
        void push_back(Arg&& arg) {
            Base::emplace_back(std::forward<Arg>(arg));
        }

        iterator insert(const_iterator pos, const T& value) {
            return insert_value(pos, value);
        }

        iterator insert(const_iterator pos, T&& value) {
            return insert_value(pos, static_cast<const T&>(value));
        }

        template <typename Arg>
            requires alloc_aware_convertible<T, Arg>
        iterator insert(const_iterator pos, Arg&& arg) {
            return insert_value(pos, std::forward<Arg>(arg));
        }

        // Whole ranges. Built before anything old is released: a source in this vector is
        // fine, and a failure changes nothing.
        template <fixed_detail::elements_for<T> R>
        void assign(R&& values) { assign(std::ranges::begin(values), std::ranges::end(values)); }
        void assign(std::initializer_list<fixed_detail::listed_t<T>> values) { assign(values.begin(), values.end()); }
        template <fixed_detail::elements_for<T> R>
            requires (!std::is_base_of_v<XVector, std::remove_cvref_t<R>>)
        XVector& operator=(R&& values) {
            assign(std::ranges::begin(values), std::ranges::end(values));
            return *this;
        }
        XVector& operator=(std::initializer_list<fixed_detail::listed_t<T>> values) {
            assign(values.begin(), values.end());
            return *this;
        }
        template <std::forward_iterator It, std::sentinel_for<It> S>
            requires fixed_detail::made_from<T, std::iter_reference_t<It>>
        iterator insert(const_iterator pos, It first, S last) {
            const auto index = index_from(pos), old_size = Base::size();
            const auto added = static_cast<std::size_t>(std::ranges::distance(first, last));
            if (added == 0) return Base::data() + index;
            XBUFFER_SOFT_PREFLIGHT_IF(old_size + added > Base::max_size(), this,
                                      Base::soft_count_bytes(old_size + added), Base::end());
            const auto count = Base::checked_count(old_size + added);
            const auto cap = count > Base::capacity() ? Base::range_capacity(count) : Base::capacity();
            const auto construct = [&, alloc = Base::element_binding()](T* dst) {
                fixed_detail::construct_bound(dst, alloc, *first);
                ++first;
            };
            if constexpr (fixed_detail::byte_movable<T>) {
                Base::append_elements(static_cast<size_type>(added), cap, construct);
                fixed_detail::rotate_elements(Base::data() + index, old_size - index, Base::size() - index);
            } else {
                const auto alloc = Base::element_binding();
                Base::rebuild(count, cap, [&](T* dst, size_type i) {
                    if (i >= index && i - index < added) construct(dst);
                    else fixed_detail::transfer_construct(dst, Base::data()[i < index ? i : i - added], alloc);
                });
            }
            return Base::data() + index;
        }
        iterator insert(const_iterator pos, std::initializer_list<fixed_detail::listed_t<T>> values) {
            return insert(pos, values.begin(), values.end());
        }
        template <fixed_detail::elements_for<T> R>
            requires (!std::is_trivially_copyable_v<T> || !std::is_convertible_v<R, std::span<const T>>)
        void append_range(R&& values) { insert(Base::end(), std::ranges::begin(values), std::ranges::end(values)); }

        T& at(std::size_t index) {
            return index < Base::size() ? Base::data()[index]
                                        : fixed_detail::nothing_there<T>("XVector::at(): no such element");
        }
        const T& at(std::size_t index) const { return const_cast<XVector&>(*this).at(index); }

        // Order: elements move, what they own stays where it is and nothing is allocated.
        // For elements that own strings or containers use these instead of std::sort,
        // std::swap, std::reverse and std::rotate, which hold elements outside the buffer.
        void swap(size_type i, size_type j) noexcept {
            static_assert(fixed_detail::order_supported<T>());
            if (i != j) fixed_detail::swap_elements(Base::data() + i, Base::data() + j);
        }
        void reverse() noexcept {
            for (size_type i = 0, j = Base::size(); i + 1 < j; ++i) swap(i, --j);
        }
        // Element `middle` becomes the first.
        void rotate(size_type middle) noexcept {
            static_assert(fixed_detail::order_supported<T>());
            fixed_detail::rotate_elements(Base::data(), middle, Base::size());
        }
        // Stable. `comp` and `proj` as for std::ranges::sort: sort({}, &Unit::id). The
        // elements move after the last comparison: when one throws nothing has changed.
        template <typename Compare = fixed_detail::element_less, typename Projection = std::identity>
        void sort(Compare comp = {}, Projection proj = {}) {
            static_assert(fixed_detail::order_supported<T>());
            T* const items = Base::data();
            const size_type count = Base::size();
            const auto less = [&](const T& a, const T& b) -> bool {
                return std::invoke(comp, std::invoke(proj, a), std::invoke(proj, b));
            };
            if (std::is_sorted(items, items + count, less)) return;
            std::uint32_t few[64];
            const std::unique_ptr<std::uint32_t[]> many(count > 64 ? new std::uint32_t[count] : nullptr);
            std::uint32_t* const order = many ? many.get() : few;
            for (size_type i = 0; i < count; ++i) order[i] = i;
            std::stable_sort(order, order + count, [&](std::uint32_t a, std::uint32_t b) { return less(items[a], items[b]); });
            fixed_detail::reorder_elements(items, order, count);
        }

        using Base::erase;
        iterator erase(const_iterator pos) {
            auto index = index_from(pos);
            if (index >= Base::size()) return Base::end();
            Base::erase_index(index);
            if (index >= Base::size()) return Base::end();
            return Base::data() + index;
        }

        XBUFFER_DETAIL_INLINE void resize(std::size_t count) {
            if constexpr (std::is_scalar_v<T>) {
                Base::resize_default_scalar(count);
            } else {
                if (Base::try_resize_trivial_in_place(count)) [[likely]] return;
                resize_grow_or_general(count);
            }
        }

        XBUFFER_DETAIL_NOINLINE void resize_grow_or_general(std::size_t count) requires (!std::is_scalar_v<T>) {
            XBUFFER_SOFT_PREFLIGHT_IF(count > Base::capacity_ && !Base::reserve_step(count),
                                      this, fixed_detail::Replacement{count}, );
            XBUFFER_SOFT_PREFLIGHT(this, Base::soft_count_bytes(count), );
            auto n = Base::checked_count(count);
            Base::resize_construct(n, [alloc = Base::element_binding()](T* dst) {
                fixed_detail::default_construct(dst, alloc);
            }, typename Base::Steps{});
        }

        void resize(std::size_t count, const T& value) {
            if (count > Base::capacity_)
                XBUFFER_SOFT_PREFLIGHT(this, fixed_detail::Replacement{count}, );
            XBUFFER_SOFT_PREFLIGHT(this, Base::soft_count_bytes(count), );
            auto n = Base::checked_count(count);
            Base::resize_construct(n, [&value, alloc = Base::element_binding()](T* dst) {
                fixed_detail::transfer_construct(dst, value, alloc);
            }, typename Base::template Fill<T>{value});
        }

        template <typename Arg>
            requires alloc_aware_convertible<T, Arg>
        void resize(std::size_t count, Arg&& arg) {
            XBUFFER_SOFT_PREFLIGHT(this, Base::soft_count_bytes(count), );
            auto n = Base::checked_count(count);
            Base::resize_construct(n, [&arg, alloc = Base::element_binding()](T* dst) {
                fixed_detail::construct_bound(dst, alloc, arg);
            }, typename Base::template Fill<std::remove_reference_t<Arg>>{arg});
        }

        void assign(std::size_t count, const T& value) {
            XBUFFER_SOFT_PREFLIGHT(this, Base::soft_count_bytes(count), );
            auto n = Base::checked_count(count);
            if (n == 0) { Base::clear(); return; }
            const auto alloc = Base::element_binding();
            Base::rebuild(n, std::max(n, Base::capacity()), [&](T* dst, size_type) {
                fixed_detail::transfer_construct(dst, value, alloc);
            });
        }

        template <typename Arg>
            requires alloc_aware_convertible<T, Arg>
        void assign(std::size_t count, Arg&& arg) {
            XBUFFER_SOFT_PREFLIGHT(this, Base::soft_count_bytes(count), );
            auto n = Base::checked_count(count);
            if (n == 0) { Base::clear(); return; }
            const auto alloc = Base::element_binding();
            Base::rebuild(n, std::max(n, Base::capacity()), [&](T* dst, size_type) {
                fixed_detail::construct_bound(dst, alloc, arg);
            });
        }
    };

    static_assert(sizeof(XVector<int>) == sizeof(XVectorCore<int>),
        "XVector ABI must stay frozen at 12 bytes");

    using XBlob = XVector<std::byte>;
} // namespace xbuffer

// Field lists of the library's own types (C++26 compares them with reflection in
// test_schema_describe). Containers are not aggregates and carry no completeness
// proof; XKeyValue and std::array keep the XBUFFER_RECORD promise.
namespace xbuffer::schema {
    namespace describe_detail {
        template <class H>
        struct head_fields {
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(H, data_delta)
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(H, size_)
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(H, capacity_)
        };
        template <class H, class F = head_fields<H>>
        using head_record = record<H, false, bases<>,
                                   typename F::field_data_delta, typename F::field_size_,
                                   typename F::field_capacity_>;

        struct le_capacity_fields {
            using C = xbuffer::detail::le_capacity;
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(C, bytes)
        };

        template <class K, class V>
        struct key_value_fields {
            using C = XKeyValue<K, V>;
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(C, first)
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(C, second)
        };
    } // namespace describe_detail

    template <> struct description<XString> : describe_detail::head_record<XString> {};
    template <> struct description<xbuffer::detail::le_capacity>
        : describe_detail::record<xbuffer::detail::le_capacity, false, describe_detail::bases<>,
                                  describe_detail::le_capacity_fields::field_bytes> {};
    template <class T> struct description<XVectorCore<T>> : describe_detail::head_record<XVectorCore<T>> {};
    template <class T> struct description<XVector<T>>
        : describe_detail::record<XVector<T>, false, describe_detail::bases<XVectorCore<T>>> {};
    template <class T> struct description<XSet<T>>
        : describe_detail::record<XSet<T>, false, describe_detail::bases<XVectorCore<T>>> {};
    template <class K, class V> struct description<XMap<K, V>>
        : describe_detail::record<XMap<K, V>, false,
                                  describe_detail::bases<XVectorCore<XKeyValue<K, V>>>> {};
    template <class K, class V> struct description<XKeyValue<K, V>>
        : describe_detail::record<XKeyValue<K, V>, true, describe_detail::bases<>,
              typename describe_detail::key_value_fields<K, V>::field_first,
              typename describe_detail::key_value_fields<K, V>::field_second> {};

    namespace describe_detail {
        template <std::size_t N>
        struct spare_fields {
            using C = XSpare<N>;
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(C, bytes)
        };
    } // namespace describe_detail
    template <std::size_t N> struct description<XSpare<N>>
        : describe_detail::record<XSpare<N>, true, describe_detail::bases<>,
              typename describe_detail::spare_fields<N>::field_bytes> {};

    namespace describe_detail {
        template <class T>
        struct optional_fields {
            using C = XOptional<T>;
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(C, head_)
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(C, value_)
        };
    } // namespace describe_detail
    template <class T> struct description<XOptional<T>>
        : describe_detail::record<XOptional<T>, true, describe_detail::bases<>,
              typename describe_detail::optional_fields<T>::field_head_,
              typename describe_detail::optional_fields<T>::field_value_> {};

    namespace describe_detail {
        template <class... Ts>
        struct variant_fields {
            using C = XVariant<Ts...>;
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(C, bytes_)
        };
    } // namespace describe_detail
    template <class... Ts> struct description<XVariant<Ts...>>
        : describe_detail::record<XVariant<Ts...>, true, describe_detail::bases<>,
              typename describe_detail::variant_fields<Ts...>::field_bytes_> {};

#if defined(_LIBCPP_VERSION)
#define XBUFFER_SCHEMA_DETAIL_ARRAY_ELEMS __elems_
#elif defined(__GLIBCXX__)
#define XBUFFER_SCHEMA_DETAIL_ARRAY_ELEMS _M_elems
#elif defined(_MSC_VER)
#define XBUFFER_SCHEMA_DETAIL_ARRAY_ELEMS _Elems
#endif
#ifdef XBUFFER_SCHEMA_DETAIL_ARRAY_ELEMS
    namespace describe_detail {
        template <class E, std::size_t N>
        struct array_fields {
            using C = std::array<E, N>;
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(C, XBUFFER_SCHEMA_DETAIL_ARRAY_ELEMS)
        };
    } // namespace describe_detail
    template <class E, std::size_t N> struct description<std::array<E, N>>
        : describe_detail::record<std::array<E, N>, true, describe_detail::bases<>,
              typename describe_detail::array_fields<E, N>::field_XBUFFER_SCHEMA_DETAIL_ARRAY_ELEMS> {};
#undef XBUFFER_SCHEMA_DETAIL_ARRAY_ELEMS
#endif
} // namespace xbuffer::schema

#endif // XBUFFER_CONTAINERS_HPP
