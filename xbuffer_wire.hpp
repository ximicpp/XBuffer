#ifndef XBUFFER_WIRE_HPP
#define XBUFFER_WIRE_HPP

// The wire: header and extent table, emission forms, save and delta
// options, and validation of a received wire against its type. Part of
// xbuffer.hpp; include that. Format: docs/WIRE_FORMAT.md; guarantees:
// docs/V2_THREAT_MODEL.md.

#include "xbuffer_containers.hpp"

namespace xbuffer {

    namespace detail {
        template <typename T>
        inline constexpr bool is_fixed_string_v =
            std::is_base_of_v<XString, std::remove_cv_t<T>>;

        template <typename T, typename = void>
        struct is_fixed_vector : std::false_type {};
        template <typename T>
        struct is_fixed_vector<T, std::void_t<typename std::remove_cv_t<T>::value_type>>
            : std::bool_constant<
                std::is_base_of_v<
                    XVectorCore<typename std::remove_cv_t<T>::value_type>,
                    std::remove_cv_t<T>>> {};
        template <typename T>
        inline constexpr bool is_fixed_vector_v = is_fixed_vector<T>::value;

        template <typename T, typename = void>
        struct is_fixed_flat_set : std::false_type {};
        template <typename T>
        struct is_fixed_flat_set<T, std::void_t<typename std::remove_cv_t<T>::value_type>>
            : std::bool_constant<
                std::is_base_of_v<
                    XSet<typename std::remove_cv_t<T>::value_type>,
                    std::remove_cv_t<T>>> {};
        template <typename T>
        inline constexpr bool is_fixed_flat_set_v = is_fixed_flat_set<T>::value;

        template <typename T, typename = void>
        struct is_fixed_flat_map : std::false_type {};
        template <typename T>
        struct is_fixed_flat_map<T, std::void_t<typename std::remove_cv_t<T>::key_type,
                                                typename std::remove_cv_t<T>::mapped_type>>
            : std::bool_constant<
                std::is_base_of_v<
                    XMap<typename std::remove_cv_t<T>::key_type,
                                  typename std::remove_cv_t<T>::mapped_type>,
                    std::remove_cv_t<T>>> {};
        template <typename T>
        inline constexpr bool is_fixed_flat_map_v = is_fixed_flat_map<T>::value;

        template <typename T>
        struct is_spare : std::false_type {};
        template <std::size_t N>
        struct is_spare<XSpare<N>> : std::true_type {};
        // XSpare<N> (reserved bytes of a later version), cv ignored.
        template <typename T>
        inline constexpr bool is_spare_v = is_spare<std::remove_cv_t<T>>::value;

        template <typename T>
        struct is_xoptional : std::false_type {};
        template <typename T>
        struct is_xoptional<XOptional<T>> : std::true_type {};
        // XOptional<T>, cv ignored.
        template <typename T>
        inline constexpr bool is_xoptional_v = is_xoptional<std::remove_cv_t<T>>::value;

        // A record whose signature names what its fields do not show (a hash
        // table's hash function): T::xbuffer_signature_tag, a string literal,
        // goes before its signature, so another tag is another type
        // (contrib/trading/xbuffer_id_index.hpp).
        template <typename T>
        concept has_signature_tag = requires { T::xbuffer_signature_tag; };

        template <typename T>
        struct is_xvariant : std::false_type {};
        template <typename... Ts>
        struct is_xvariant<XVariant<Ts...>> : std::true_type {};
        // XVariant<Ts...>, cv ignored.
        template <typename T>
        inline constexpr bool is_xvariant_v = is_xvariant<std::remove_cv_t<T>>::value;
        // XVariantSpare<N, A> (room reserved in an XVariant's alternative list).
        template <typename T>
        inline constexpr bool is_xvariant_spare_v = variant_detail::is_reserve<std::remove_cv_t<T>>::value;

        template <typename T>
        struct is_wire_admitted_impl;

        template <typename T, std::size_t N>
        consteval bool reflected_member_wire_admitted() {
            using member = schema::member_t<T, N>;
            using ReflectedMemberType = typename member::type;
            using MemberType = std::remove_cv_t<ReflectedMemberType>;
            return is_wire_admitted_impl<MemberType>::value;
        }

        template <typename T, std::size_t N = 0>
        consteval bool reflected_members_wire_admitted_impl() {
            if constexpr (N >= schema::member_count_v<T>) {
                return true;
            } else {
                return reflected_member_wire_admitted<T, N>() &&
                    reflected_members_wire_admitted_impl<T, N + 1>();
            }
        }

        template <typename T>
        consteval bool reflected_members_wire_admitted() {
            return reflected_members_wire_admitted_impl<T>();
        }

        // Natural layout: each member at the first offset its alignment allows
        // after the one before, the size rounded up to the record's alignment
        // (empty: its alignment). Every supported ABI (x86-64 System V and
        // Windows, AArch64 Linux, Android, Apple, ARMv7, Windows x86; i386 with
        // -malign-double) lays out such a record the same way, so a wire type
        // that compiles has one layout on every peer. #pragma pack, /Zp,
        // -fpack-struct, member alignas, [[no_unique_address]] and unnamed
        // bit-fields move members, and compilers disagree about them, so they
        // are not admitted; alignas on the record (at most 8) only raises
        // alignment and size and is kept.
        // False only when the field list does not name every member in order
        // (XBUFFER_RECORD reports that better).
        template <typename T>
        consteval bool field_list_complete() {
#if !XBUFFER_SCHEMA_REFLECTION
            if constexpr (schema::is_described_v<T>)
                return schema::describe_detail::offsets_ascending<T>() &&
                       schema::describe_detail::covers_all_members<T>();
            else
                return true;
#else
            return true;
#endif
        }

        template <typename T>
        consteval bool natural_record_layout() {
            return []<std::size_t... I>(std::index_sequence<I...>) {
                const std::size_t offset[] = {schema::member_t<T, I>::offset..., 0};
                const std::size_t size[] = {sizeof(schema::member_type_t<T, I>)..., 0};
                const std::size_t align[] = {alignof(schema::member_type_t<T, I>)..., 1};
                std::size_t end = 0;
                std::size_t max_align = 1;
                for (std::size_t i = 0; i < sizeof...(I); ++i) {
                    const std::size_t at = (end + align[i] - 1) / align[i] * align[i];
                    if (offset[i] != at) return false;
                    end = at + size[i];
                    if (align[i] > max_align) max_align = align[i];
                }
                constexpr std::size_t record_align = alignof(T);
                return record_align >= max_align &&
                       sizeof(T) == ((end == 0 ? 1 : end) + record_align - 1) / record_align * record_align;
            }(std::make_index_sequence<schema::member_count_v<T>>{});
        }

        // std::array<E, 0> is an empty class in libstdc++ and libc++ and one
        // element E in MSVC's library: not admitted.
        template <typename T>
        inline constexpr bool is_empty_std_array_v = false;
        template <typename E>
        inline constexpr bool is_empty_std_array_v<std::array<E, 0>> = true;

        // A function template, not a lambda in the static member's initializer:
        // MSVC instantiates discarded if-constexpr branches of a non-generic
        // lambda (C2825). An XVariant alternative is admitted and valid for
        // every byte pattern (no container or bool at any depth), so no walk
        // needs the index; XVariantSpare is room.
        template <typename A>
        consteval bool xvariant_alternative_admitted() {
            if constexpr (is_xvariant_spare_v<A>) return true;
            else return is_wire_admitted_impl<A>::value && !wire_value_needs_validation<A>::value;
        }
        template <typename... As>
        consteval bool xvariant_alternatives_admitted(variant_detail::list<As...>*) {
            return (xvariant_alternative_admitted<As>() && ...);
        }

        template <typename CleanT>
        consteval bool compute_wire_admitted() {
            if constexpr (!is_byte_copy_safe_v<CleanT>) {
                return false;
            } else if constexpr (std::is_reference_v<CleanT> ||
                                 std::is_pointer_v<CleanT> ||
                                 std::is_member_pointer_v<CleanT> ||
                                 std::is_union_v<CleanT>) {
                return false;
            } else if constexpr (std::is_array_v<CleanT>) {
                return is_wire_admitted_impl<std::remove_extent_t<CleanT>>::value;
            } else if constexpr (fixed_size_scalar<CleanT>) {
                return true;
            } else if constexpr (std::is_enum_v<CleanT>) {
                return fixed_size_scalar<std::underlying_type_t<CleanT>>;
            } else if constexpr (is_fixed_string_v<CleanT>) {
                return std::is_same_v<CleanT, XString>;
            } else if constexpr (is_fixed_flat_map_v<CleanT>) {
                return std::is_same_v<CleanT, XMap<typename CleanT::key_type, typename CleanT::mapped_type>> &&
                    is_wire_admitted_impl<typename CleanT::key_type>::value &&
                    is_wire_admitted_impl<typename CleanT::mapped_type>::value;
            } else if constexpr (is_fixed_flat_set_v<CleanT>) {
                return std::is_same_v<CleanT, XSet<typename CleanT::value_type>> &&
                    is_wire_admitted_impl<typename CleanT::value_type>::value;
            } else if constexpr (is_fixed_vector_v<CleanT>) {
                return std::is_same_v<CleanT, XVector<typename CleanT::value_type>> &&
                    is_wire_admitted_impl<typename CleanT::value_type>::value;
            } else if constexpr (is_seg_vector_v<CleanT>) {
                // The class asserts the extent rules (X a power of two,
                // sizeof(T) at most X / 2, alignment at most 8).
                return is_wire_admitted_impl<typename CleanT::value_type>::value;
            } else if constexpr (is_empty_std_array_v<CleanT>) {
                return false;
            } else if constexpr (is_xvariant_v<CleanT>) {
                return xvariant_alternatives_admitted(static_cast<typename CleanT::alternatives*>(nullptr)) &&
                    reflected_members_wire_admitted<CleanT>() && natural_record_layout<CleanT>();
            } else if constexpr (std::is_class_v<CleanT>) {
                if constexpr (alignof(CleanT) > 8 || !std::is_standard_layout_v<CleanT> ||
                              std::is_polymorphic_v<CleanT> || schema::base_count_v<CleanT> != 0) {
                    return false;
                } else {
                    return reflected_members_wire_admitted<CleanT>() && natural_record_layout<CleanT>();
                }
            } else {
                return false;
            }
        }

        template <typename T>
        struct is_wire_admitted_impl {
            static constexpr bool value = compute_wire_admitted<std::remove_cv_t<T>>();
        };

        template <typename T>
        consteval bool wire_admitted() {
            return is_wire_admitted_impl<std::remove_cvref_t<T>>::value;
        }

        // Validation errors leave the hot path through one out-of-line call.
        XBUFFER_VNORETURN XBUFFER_DETAIL_COLD inline vstatus wire_reject(const char* what) {
            XBUFFER_VFAIL(XException, XErrc::invalid_payload, what);
        }

        // Retained validation words of a long-lived reload buffer: bitmaps of
        // payloads above inline_extent reuse them instead of a fresh host
        // block. They grow to the largest payload validated and go with the
        // buffer (or release_reload_scratch()). The validator clears every
        // word it reads, as on fresh memory; they never reach the payload or
        // wire.
        class WireValidationScratch {
        public:
            WireValidationScratch() = default;
            WireValidationScratch(const WireValidationScratch&) = delete;
            WireValidationScratch& operator=(const WireValidationScratch&) = delete;
            ~WireValidationScratch() { release(); }
            std::size_t capacity() const noexcept { return capacity_; }
            std::uint64_t* words(std::size_t count) {
                if (count > capacity_) {
                    auto* fresh = new std::uint64_t[count];
                    delete[] words_;
                    words_ = fresh;
                    capacity_ = count;
                }
                return words_;
            }
            void release() noexcept {
                delete[] words_;
                words_ = nullptr;
                capacity_ = 0;
            }
        private:
            std::uint64_t* words_ = nullptr;
            std::size_t capacity_ = 0;
        };

        // Validation index: one bit per 8-byte granule, one bitmap for live
        // blocks and one for holes. Every registered range is granule aligned
        // (blocks 8-aligned with 8-rounded length, header and holes multiples
        // of 8), so a granule bit records exactly what a byte index would.
        //
        // Payloads up to inline_extent use words inside the index; larger
        // ones a reload buffer's retained words or one upstream block,
        // returned when the index dies. Size follows the payload extent,
        // already bounded by the maximum capacity, never a wire count. Both
        // bitmaps are cleared once, on the first registration.
        class WireGranuleIndex {
        public:
            static constexpr std::size_t inline_words = 64;              // per bitmap
            static constexpr std::size_t inline_extent = inline_words * 64 * 8; // 32 KiB
            WireGranuleIndex() noexcept {} // inline words stay uninitialized until prepare()
            WireGranuleIndex(const WireGranuleIndex&) = delete;
            WireGranuleIndex& operator=(const WireGranuleIndex&) = delete;
            WireGranuleIndex(WireGranuleIndex&&) = delete;
            WireGranuleIndex& operator=(WireGranuleIndex&&) = delete;
            ~WireGranuleIndex() {
                if (block_) block_upstream_->deallocate(block_, block_words_ * sizeof(std::uint64_t),
                                                        alignof(std::uint64_t));
            }

            bool prepared() const noexcept { return owned_ != nullptr; }
            XBUFFER_DETAIL_INLINE std::uint64_t* owned_words() const noexcept { return owned_; }
            // Granules of the payload; a trailing partial granule (extent not
            // a multiple of 8) is never registered and never free.
            std::size_t granules() const noexcept { return granules_; }
            // Host words this index took from outside itself (0: inline or retained).
            std::size_t upstream_words() const noexcept { return block_words_; }

            void prepare(std::size_t extent, XMemoryResource* upstream,
                         WireValidationScratch* retained) {
                const auto granules = extent / 8u;
                const auto words = (granules + 63u) / 64u;
                std::uint64_t* storage;
                if (words <= inline_words) {
                    storage = inline_;
                } else if (retained) {
                    storage = retained->words(2 * words);
                } else {
                    if (!upstream) XBUFFER_THROW(std::invalid_argument("validation scratch: null upstream"));
                    storage = static_cast<std::uint64_t*>(
                        upstream->allocate(2 * words * sizeof(std::uint64_t), alignof(std::uint64_t)));
                    block_ = storage;
                    block_words_ = 2 * words;
                    block_upstream_ = upstream;
                }
                // Clear only the live bitmap up front; the free bitmap is cleared
                // lazily on first free-region touch (wires without holes skip it).
                if (words) std::memset(storage, 0, words * sizeof(std::uint64_t));
                owned_ = storage;
                free_ = nullptr;
                words_ = words;
                granules_ = granules;
            }

            XBUFFER_DETAIL_INLINE std::uint64_t* ensure_free() noexcept {
                if (!free_) [[unlikely]] {
                    free_ = owned_ + words_;
                    if (words_) std::memset(free_, 0, words_ * sizeof(std::uint64_t));
                }
                return free_;
            }

            // Single-pass live check + mark for [g0, g1) (nonempty, g1 <= granules()).
            // Returns false without modifying owned_ if any granule is already live.
            XBUFFER_DETAIL_INLINE bool try_mark_live(std::size_t g0, std::size_t g1) noexcept {
                const auto w0 = g0 / 64u, w1 = (g1 - 1u) / 64u;
                if (w0 == w1) [[likely]] {
                    const auto m = (~std::uint64_t(0) << (g0 % 64u)) & (~std::uint64_t(0) >> (63u - (g1 - 1u) % 64u));
                    if (owned_[w0] & m) [[unlikely]] return false;
                    owned_[w0] |= m;
                    return true;
                }
                if (w1 == w0 + 1u) [[likely]] {
                    const auto m0 = ~std::uint64_t(0) << (g0 % 64u);
                    const auto m1 = ~std::uint64_t(0) >> (63u - (g1 - 1u) % 64u);
                    if ((owned_[w0] & m0) | (owned_[w1] & m1)) [[unlikely]] return false;
                    owned_[w0] |= m0;
                    owned_[w1] |= m1;
                    return true;
                }
                return try_mark_live_words(g0, g1);
            }
            XBUFFER_DETAIL_NOINLINE bool try_mark_live_words(std::size_t g0, std::size_t g1) noexcept {
                const auto w0 = g0 / 64u, w1 = (g1 - 1u) / 64u;
                const auto first = ~std::uint64_t(0) << (g0 % 64u);
                const auto last = ~std::uint64_t(0) >> (63u - (g1 - 1u) % 64u);
                if (owned_[w0] & first) return false;
                for (auto w = w0 + 1u; w < w1; ++w)
                    if (owned_[w]) return false;
                if (owned_[w1] & last) return false;
                owned_[w0] |= first;
                for (auto w = w0 + 1u; w < w1; ++w) owned_[w] = ~std::uint64_t(0);
                owned_[w1] |= last;
                return true;
            }

            // [g0, g1) nonempty, g1 <= granules(). 0 none, 1 live, 2 free; a
            // live hit wins (a free region's check). One word inline, more
            // out of line.
            XBUFFER_DETAIL_INLINE unsigned overlap(std::size_t g0, std::size_t g1) noexcept {
                std::uint64_t* const fbits = ensure_free();
                const auto w0 = g0 / 64u, w1 = (g1 - 1u) / 64u;
                if (w0 == w1) [[likely]] {
                    const auto m = (~std::uint64_t(0) << (g0 % 64u)) & (~std::uint64_t(0) >> (63u - (g1 - 1u) % 64u));
                    if (owned_[w0] & m) return 1;
                    return (fbits[w0] & m) ? 2 : 0;
                }
                return overlap_words(g0, g1);
            }
            // True when a granule of [g0, g1) is live. A live block is checked
            // against live blocks only: free regions are registered after
            // every live block, each checked against both.
            XBUFFER_DETAIL_INLINE bool live_hit(std::size_t g0, std::size_t g1) const noexcept {
                const auto w0 = g0 / 64u, w1 = (g1 - 1u) / 64u;
                if (w0 == w1) [[likely]]
                    return (owned_[w0] & (~std::uint64_t(0) << (g0 % 64u)) &
                            (~std::uint64_t(0) >> (63u - (g1 - 1u) % 64u))) != 0;
                return live_hit_words(g0, g1);
            }
            XBUFFER_DETAIL_NOINLINE bool live_hit_words(std::size_t g0, std::size_t g1) const noexcept {
                const auto w0 = g0 / 64u, w1 = (g1 - 1u) / 64u;
                if (owned_[w0] & (~std::uint64_t(0) << (g0 % 64u))) return true;
                for (auto w = w0 + 1u; w < w1; ++w)
                    if (owned_[w]) return true;
                return (owned_[w1] & (~std::uint64_t(0) >> (63u - (g1 - 1u) % 64u))) != 0;
            }
            XBUFFER_DETAIL_NOINLINE unsigned overlap_words(std::size_t g0, std::size_t g1) noexcept {
                std::uint64_t* const fbits = ensure_free();
                const auto w0 = g0 / 64u, w1 = (g1 - 1u) / 64u;
                const auto first = ~std::uint64_t(0) << (g0 % 64u);
                const auto last = ~std::uint64_t(0) >> (63u - (g1 - 1u) % 64u);
                if (owned_[w0] & first) return 1;
                std::uint64_t dead = fbits[w0] & first;
                for (auto w = w0 + 1u; w < w1; ++w) {
                    if (owned_[w]) return 1;
                    dead |= fbits[w];
                }
                if (owned_[w1] & last) return 1;
                dead |= fbits[w1] & last;
                return dead ? 2 : 0;
            }

            XBUFFER_DETAIL_INLINE void mark(bool free, std::size_t g0, std::size_t g1) noexcept {
                auto* bits = free ? ensure_free() : owned_;
                const auto w0 = g0 / 64u, w1 = (g1 - 1u) / 64u;
                if (w0 == w1) [[likely]] {
                    bits[w0] |= (~std::uint64_t(0) << (g0 % 64u)) & (~std::uint64_t(0) >> (63u - (g1 - 1u) % 64u));
                    return;
                }
                mark_words(bits, g0, g1);
            }
            XBUFFER_DETAIL_NOINLINE static void mark_words(std::uint64_t* bits, std::size_t g0, std::size_t g1) noexcept {
                const auto w0 = g0 / 64u, w1 = (g1 - 1u) / 64u;
                const auto first = ~std::uint64_t(0) << (g0 % 64u);
                const auto last = ~std::uint64_t(0) >> (63u - (g1 - 1u) % 64u);
                bits[w0] |= first;
                for (auto w = w0 + 1u; w < w1; ++w) bits[w] = ~std::uint64_t(0);
                bits[w1] |= last;
            }

            // Marks [g0, g1) free unless one of its granules is free or live
            // already (false, nothing marked).
            XBUFFER_DETAIL_INLINE bool mark_free_disjoint(std::size_t g0, std::size_t g1) noexcept {
                std::uint64_t* const fbits = ensure_free();
                const auto w0 = g0 / 64u, w1 = (g1 - 1u) / 64u;
                if (w0 == w1) [[likely]] {
                    const auto m = (~std::uint64_t(0) << (g0 % 64u)) & (~std::uint64_t(0) >> (63u - (g1 - 1u) % 64u));
                    if ((fbits[w0] | owned_[w0]) & m) [[unlikely]] return false;
                    fbits[w0] |= m;
                    return true;
                }
                return mark_free_words(g0, g1);
            }
            // mark_free_disjoint over several words: one pass checks, one marks.
            XBUFFER_DETAIL_NOINLINE bool mark_free_words(std::size_t g0, std::size_t g1) noexcept {
                std::uint64_t* const fbits = ensure_free();
                const auto w0 = g0 / 64u, w1 = (g1 - 1u) / 64u;
                const auto first = ~std::uint64_t(0) << (g0 % 64u);
                const auto last = ~std::uint64_t(0) >> (63u - (g1 - 1u) % 64u);
                if ((fbits[w0] | owned_[w0]) & first) return false;
                for (auto w = w0 + 1u; w < w1; ++w)
                    if (fbits[w] | owned_[w]) return false;
                if ((fbits[w1] | owned_[w1]) & last) return false;
                fbits[w0] |= first;
                for (auto w = w0 + 1u; w < w1; ++w) fbits[w] = ~std::uint64_t(0);
                fbits[w1] |= last;
                return true;
            }

            bool member(bool free, std::size_t granule) const noexcept {
                // The pointer is chosen first: GCC 13 at -O0 with UBSan
                // miscompiles the conditional used directly as the array.
                if (free && !free_) return false;
                const std::uint64_t* bits = free ? free_ : owned_;
                return (bits[granule / 64u] >> (granule % 64u)) & 1u;
            }

        private:
            std::uint64_t* owned_ = nullptr;
            std::uint64_t* free_ = nullptr;
            std::size_t words_ = 0;
            std::size_t granules_ = 0;
            std::uint64_t* block_ = nullptr;
            std::size_t block_words_ = 0;
            XMemoryResource* block_upstream_ = nullptr;
            std::uint64_t inline_[2 * inline_words];
        };

        // Test switch for the cursor path below (differential on/off runs).
        inline constinit bool wire_validation_cursor = true;
        // Test switch for XUntypedBuffer's small dense reload path (differential on/off runs).
        inline constinit bool small_reload_fast_path = true;

        // default_memory_resource(), looked up once: verified reloads
        // name it on every read, and the lookup may be an out-of-line call.
        inline XMemoryResource* default_wire_upstream() noexcept {
            static XMemoryResource* const resource = default_memory_resource();
            return resource;
        }

#if defined(XBUFFER_VALIDATION_LAYOUT_STATS)
        // Diagnostic build only: per root type, layout classes of wires that
        // pass, printed to stderr at exit. canonical: the cursor path
        // validated the whole graph; ascending: blocks at rising offsets with
        // holes between; out_of_order: a block starts below the previous end
        // (first_offset_sum, out_of_order_blocks).
        struct WireLayoutStats {
            const char* type = nullptr;
            WireLayoutStats* next = nullptr;
            std::uint64_t canonical = 0, ascending = 0, out_of_order = 0;
            std::uint64_t out_of_order_blocks = 0, first_offset_sum = 0;
        };
        inline WireLayoutStats* wire_layout_stats_list = nullptr;
        struct WireLayoutStatsReport {
            ~WireLayoutStatsReport() {
                for (auto* s = wire_layout_stats_list; s; s = s->next)
                    std::fprintf(stderr,
                        "xbuffer layout stats %s: canonical %llu ascending %llu out_of_order %llu"
                        " out_of_order_blocks %llu first_offset_sum %llu\n", s->type,
                        (unsigned long long)s->canonical, (unsigned long long)s->ascending,
                        (unsigned long long)s->out_of_order, (unsigned long long)s->out_of_order_blocks,
                        (unsigned long long)s->first_offset_sum);
            }
        };
        inline WireLayoutStatsReport wire_layout_stats_report;
        template <typename T> inline WireLayoutStats wire_layout_stats_of{};
        template <typename T> WireLayoutStats& wire_layout_stats() {
            auto& s = wire_layout_stats_of<T>;
            if (!s.type) {
                s.type = typeid(T).name();
                s.next = wire_layout_stats_list;
                wire_layout_stats_list = &s;
            }
            return s;
        }
#endif

        struct WireValidationContext {
            static constexpr std::size_t no_cursor = ~std::size_t(0);
            const char* base{};
            const char* end{};
            XArena* segment{};
            // Exact coverage: bytes registered as live and as holes. Ranges
            // never overlap (rejected on insert), so equality with used_end
            // proves the payload is tiled exactly.
            std::uint64_t owned_bytes = 0;
            std::uint64_t free_bytes = 0;
            // Host-only scratch for bitmaps above the inline size: a reload
            // buffer's retained words when set, else one upstream block.
            XMemoryResource* upstream = default_wire_upstream();
            WireValidationScratch* retained = nullptr;
            // Cursor path: while no hole is registered and every live block
            // starts where the previous ended (canonical preorder), the live
            // set is [0, cursor) and no bitmap is touched. At the first block
            // elsewhere or the first hole the live bitmap is set to [0,
            // cursor) and validation continues on the bitmaps, with the same
            // result and first error. no_cursor: bitmaps only.
            std::size_t cursor = wire_validation_cursor ? 0 : no_cursor;
            WireGranuleIndex granules{};
#if defined(XBUFFER_VALIDATION_LAYOUT_STATS)
            std::size_t stats_end = 0, stats_first = no_cursor;
            std::uint64_t stats_out_of_order = 0;
#endif

            std::size_t extent() const noexcept {
                return static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(end) -
                                                reinterpret_cast<std::uintptr_t>(base));
            }
            // The bitmaps with the cursor's live range folded in. The only
            // place that prepares them, so prepared() implies cursor ==
            // no_cursor.
            WireGranuleIndex& general() {
                auto& bits = granules;
                if (!bits.prepared()) bits.prepare(extent(), upstream, retained);
                if (cursor != no_cursor) {
                    if (cursor) bits.mark(false, 0, cursor / 8u);
                    cursor = no_cursor;
                }
                return bits;
            }
        };

        XBUFFER_DETAIL_INLINE vstatus validate_storage_range(const void* ptr, std::size_t bytes,
                                           std::size_t alignment,
                                           const WireValidationContext& ctx,
                                           const char* what) {
            if (bytes == 0) return vok();
            if (!ptr) {
                return wire_reject(what);
            }
            auto begin = reinterpret_cast<std::uintptr_t>(ptr);
            auto base = reinterpret_cast<std::uintptr_t>(ctx.base);
            auto end = reinterpret_cast<std::uintptr_t>(ctx.end);
            if (begin < base || begin > end || bytes > end - begin) {
                return wire_reject(what);
            }
            if ((reinterpret_cast<std::uintptr_t>(ptr) % alignment) != 0) {
                return wire_reject(what);
            }
            return vok();
        }

        vstatus register_owned_general(std::size_t begin, std::size_t bytes, WireValidationContext& ctx);

        // Registers granules [begin, begin + bytes) of a range known to lie in
        // the payload on granules (bytes >= 8). Canonical preorder takes the
        // 3-instruction cursor path, non-canonical single-word spans the inline
        // bitmap check and mark, multi-word spans and the first transition
        // register_owned_general.
        XBUFFER_DETAIL_INLINE vstatus register_owned_granules(std::size_t begin, std::size_t bytes,
                                                                 WireValidationContext& ctx) {
#if defined(XBUFFER_VALIDATION_LAYOUT_STATS)
            if (begin < ctx.stats_end) {
                if (ctx.stats_first == WireValidationContext::no_cursor) ctx.stats_first = begin;
                ++ctx.stats_out_of_order;
            }
            ctx.stats_end = begin + bytes;
#endif
            if (begin == ctx.cursor) [[likely]] {
                ctx.cursor = begin + bytes;
                ctx.owned_bytes += bytes;
                return vok();
            }
            if (std::uint64_t* const owned = ctx.granules.owned_words()) [[likely]] {
                const auto g0 = begin / 8u, g1 = (begin + bytes) / 8u;
                const auto w0 = g0 / 64u, w1 = (g1 - 1u) / 64u;
                if (w0 == w1) [[likely]] {
                    const auto m = (~std::uint64_t(0) << (g0 % 64u)) & (~std::uint64_t(0) >> (63u - (g1 - 1u) % 64u));
                    if (owned[w0] & m) [[unlikely]]
                        return wire_reject("wire validation detected overlapping dynamic ranges");
                    owned[w0] |= m;
                    ctx.owned_bytes += bytes;
                    return vok();
                }
            }
            return register_owned_general(begin, bytes, ctx);
        }

        XBUFFER_DETAIL_NOINLINE inline vstatus register_owned_general(std::size_t begin, std::size_t bytes,
                                                                WireValidationContext& ctx) {
            auto& index = ctx.general();
            const auto g0 = begin / 8u, g1 = (begin + bytes) / 8u;
            if (!index.try_mark_live(g0, g1)) [[unlikely]]
                return wire_reject("wire validation detected overlapping dynamic ranges");
            ctx.owned_bytes += bytes;
            /* XBV3: owned-registered */
            return vok();
        }

        // Offset of a range that passed validate_storage_range; a range that
        // is not on 8-byte granules is rejected with `what` (the validator
        // never registers one: see WireGranuleIndex).
        inline vstatus granule_range_offset(const void* ptr, std::size_t bytes,
                                            const WireValidationContext& ctx,
                                            const char* what, std::size_t& begin) {
            begin = static_cast<std::size_t>(
                reinterpret_cast<std::uintptr_t>(ptr) -
                reinterpret_cast<std::uintptr_t>(ctx.base));
            if (((begin | bytes) & 7u) != 0) return wire_reject(what);
            return vok();
        }

        inline vstatus register_owned_range(const void* ptr, std::size_t bytes,
                                            WireValidationContext& ctx,
                                            const char* what) {
            if (bytes == 0 || !ptr) return vok();
            XBUFFER_VTRY(validate_storage_range(ptr, bytes, 1, ctx, what));
            std::size_t begin;
            XBUFFER_VTRY(granule_range_offset(ptr, bytes, ctx, what, begin));
            return register_owned_granules(begin, bytes, ctx);
        }

        inline vstatus register_free_range(const void* ptr, std::size_t bytes,
                                           WireValidationContext& ctx,
                                           const char* what) {
            if (bytes == 0 || !ptr) return vok();
            XBUFFER_VTRY(validate_storage_range(ptr, bytes, 1, ctx, what));
            std::size_t begin;
            XBUFFER_VTRY(granule_range_offset(ptr, bytes, ctx, what, begin));
            auto& index = ctx.general();
            const auto g0 = begin / 8u, g1 = (begin + bytes) / 8u;
            const auto overlap = index.overlap(g0, g1);
            if (overlap == 1) {
                return wire_reject(
                    "wire validation detected free-list overlap with live ranges");
            }
            if (overlap == 2) {
                return wire_reject(
                    "wire validation detected overlapping free-list ranges");
            }
            index.mark(true, g0, g1);
            ctx.free_bytes += bytes;
            /* XBV3: free-registered */
            return vok();
        }

        XBUFFER_DETAIL_INLINE vstatus checked_relative(const std::int32_t& delta,
                                                          const WireValidationContext& ctx,
                                                          const char*& ptr) {
            auto address = static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(&delta)) + delta;
            ptr = reinterpret_cast<const char*>(static_cast<std::uintptr_t>(address));
            // Flat (validated range).
            return validate_storage_range(ptr, 1, 1, ctx, "wire validation: relative pointer out of bounds");
        }

        // One check for a head's block: data_delta resolves to an 8-aligned
        // address with [data, data + block) in the payload. When it holds,
        // every check of the full sequence (checked_relative, payload range,
        // register_allocation) passes and the block is registered directly;
        // otherwise `data` is nullptr and the caller runs that sequence, which
        // reports its own first error.
        XBUFFER_DETAIL_INLINE vstatus checked_block(const std::int32_t& delta, std::size_t block,
                                                       WireValidationContext& ctx, const char*& data) {
            const auto address = static_cast<std::uintptr_t>(
                static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(&delta)) + delta);
            const auto base = reinterpret_cast<std::uintptr_t>(ctx.base);
            const auto extent = reinterpret_cast<std::uintptr_t>(ctx.end) - base;
            const auto off = address - base;
            if (off > extent || block > extent - off || ((off | base) & 7u) != 0) [[unlikely]] {
                data = nullptr;
                return vok();
            }
            XBUFFER_VTRY(register_owned_granules(static_cast<std::size_t>(off), block, ctx));
            XBUFFER_DETAIL_ASSUME(address != 0);
            data = reinterpret_cast<const char*>(address);
            return vok();
        }

        // A block has no header. Its extent is derived from its owner:
        // 8-byte aligned, length rounded up to a multiple of 8.
        inline vstatus register_allocation(const void* ptr, std::size_t bytes,
                                           std::size_t alignment, WireValidationContext& ctx,
                                           bool free = false) {
            const auto block = (bytes + 7u) & ~std::size_t(7u);
            XBUFFER_VTRY(validate_storage_range(ptr, block, std::max<std::size_t>(alignment, 8u), ctx,
                                                "wire validation: allocation out of bounds"));
            if (free) return register_free_range(ptr, block, ctx, "wire validation: invalid free block");
            else return register_owned_range(ptr, block, ctx, "wire validation: invalid live block");
        }

        // One free region whose range is known valid (a nonempty run of
        // 8-byte granules inside the payload) into the bitmaps of
        // ctx.general().
        XBUFFER_DETAIL_INLINE vstatus register_wire_hole(XBufferCore::WireHole hole, WireGranuleIndex& index,
                                                         WireValidationContext& ctx) {
            const auto g0 = std::size_t(hole.offset) / 8u, g1 = (std::size_t(hole.offset) + hole.bytes) / 8u;
            const auto overlap = index.overlap(g0, g1);
            if (overlap == 1) [[unlikely]]
                return wire_reject("wire validation detected free-list overlap with live ranges");
            if (overlap == 2) [[unlikely]]
                return wire_reject("wire validation detected overlapping free-list ranges");
            index.mark(true, g0, g1);
            ctx.free_bytes += hole.bytes;
            return vok();
        }

        // Free regions (a delta's hole table): each entry is a free range of
        // the image.
        inline vstatus register_wire_holes(const void* holes, std::size_t count,
                                           WireValidationContext& ctx) {
            // A valid entry is a nonempty granule range inside the payload, so
            // each hole goes to the bitmaps directly, errors in order. The
            // bitmaps are prepared after the first entry's check (an invalid
            // first entry takes no host words).
            const auto used = static_cast<std::uint64_t>(ctx.end - ctx.base);
            const auto entry = [&](std::size_t i, XBufferCore::WireHole& hole) {
                std::memcpy(&hole, static_cast<const char*>(holes) + i * sizeof(hole), sizeof(hole));
                return hole.bytes != 0 && (hole.bytes & 7u) == 0 && (hole.offset & 7u) == 0 &&
                       hole.offset >= sizeof(XArena) && hole.offset <= used && hole.bytes <= used - hole.offset;
            };
            XBufferCore::WireHole hole;
            if (count == 0) return vok();
            if (!entry(0, hole)) return wire_reject("wire validation failed: invalid hole table entry");
            auto& index = ctx.general();
            for (std::size_t i = 0; i < count; ++i) {
                if (!entry(i, hole)) [[unlikely]] return wire_reject("wire validation failed: invalid hole table entry");
                XBUFFER_VTRY(register_wire_hole(hole, index, ctx));
            }
            return vok();
        }

        XBUFFER_VNORETURN XBUFFER_DETAIL_COLD inline vstatus reject_free_blocks(const char* who) {
            XBUFFER_VFAIL(XException, XErrc::invalid_payload, std::string(who) + ": invalid free blocks");
        }

        // The full check of a loaded image's free state after the walk
        // registered the live blocks: the directory and every stack hold what
        // the allocator relies on (at least two entries, blocks inside and
        // aligned, one size per stack, sizes ascending, unused entries
        // unused, a zero second word in every free block, the header's free
        // bytes), and no region overlaps a live block or another region (a
        // looping stack meets a marked block, so every walk ends). Coverage
        // then requires they tile the image with the live blocks.
        XBUFFER_DETAIL_NOINLINE inline vstatus register_inband_free_regions_slow(
            const XBufferCore& xbuf, WireValidationContext& ctx, const char* who) {
            const auto* const sm = xbuf.arena();
            const std::uint32_t dir = sm->free_dir;
            if (dir == 0) return reject_free_blocks(who);
            const char* const base = reinterpret_cast<const char*>(sm);
            const auto word = [&](std::uint64_t at) noexcept { return XBufferCore::inband_word(base + at); };
            const std::uint64_t used = sm->used_end;
            if ((dir & 7u) != 0 || dir < XBufferCore::root_at || std::uint64_t(dir) + 8u > used) [[unlikely]]
                return reject_free_blocks(who);
            const std::uint32_t n = word(dir), cap = word(dir + 4u);
            const std::uint64_t dir_bytes = 8u + 8u * std::uint64_t(cap);  // not inband_dir_bytes: no wrap
            if (cap < XBufferCore::inband_dir_cap_min || n >= cap || dir + dir_bytes > used) [[unlikely]]
                return reject_free_blocks(who);
            auto& index = ctx.general();
            if (!index.mark_free_disjoint(dir / 8u, static_cast<std::size_t>((dir + dir_bytes) / 8u))) [[unlikely]]
                return reject_free_blocks(who);
            std::uint64_t total = 0;
            std::uint32_t previous = 0;
            for (std::uint32_t i = 0; i < cap; ++i) {
                const std::uint32_t bytes = word(dir + 8u + 8u * i);
                const std::uint32_t head = word(dir + 12u + 8u * i);
                if (i >= n) {
                    if (bytes != XBufferCore::inband_end || head != 0) [[unlikely]] return reject_free_blocks(who);
                    continue;
                }
                if (bytes <= previous || (bytes & 7u) != 0 || bytes == XBufferCore::inband_end) [[unlikely]]
                    return reject_free_blocks(who);
                previous = bytes;
                // The highest offset a block of this size may have (none: 0,
                // below every block; an empty stack of any size is valid).
                const std::uint64_t last = bytes <= used ? used - bytes : 0u;
                const std::size_t granules = bytes / 8u;
                for (std::uint64_t at = head; at != 0; at = word(at)) {
                    if ((at & 7u) != 0 || at < XBufferCore::root_at || at > last || word(at + 4u) != 0 ||
                        !index.mark_free_disjoint(static_cast<std::size_t>(at / 8u),
                                                  static_cast<std::size_t>(at / 8u) + granules)) [[unlikely]]
                        return reject_free_blocks(who);
                    total += bytes;
                }
            }
            if (total != sm->free_bytes) [[unlikely]] return reject_free_blocks(who);
            ctx.free_bytes += dir_bytes + total;
            return vok();
        }

        XBUFFER_DETAIL_INLINE vstatus register_inband_free_regions(const XBufferCore& xbuf, WireValidationContext& ctx,
                                                                   const char* who) {
            const auto* const sm = xbuf.arena();
            if (sm->free_dir == 0 && sm->free_bytes == 0) [[likely]] return vok();
            return register_inband_free_regions_slow(xbuf, ctx, who);
        }

        inline vstatus require_exact_coverage(const WireValidationContext& ctx) {
            if (ctx.owned_bytes + ctx.free_bytes != static_cast<std::uint64_t>(ctx.end - ctx.base)) {
                return wire_reject(
                    "wire validation failed: payload is not exactly covered by live blocks and holes");
            }
            return vok();
        }

        // Calls fn(begin, end) for each maximal run of payload bytes in no
        // live block, in ascending order (the bytes of a trailing partial
        // granule are in no block).
        template <typename Fn>
        void for_each_unowned_run(WireValidationContext& ctx, Fn&& fn) {
            const auto used = ctx.extent();
            const auto& index = ctx.general();
            std::size_t g = 0;
            const auto count = index.granules();
            while (g < count) {
                if (index.member(false, g)) { ++g; continue; }
                const auto start = g;
                while (g < count && !index.member(false, g)) ++g;
                if (g == count) { fn(start * 8u, used); return; }
                fn(start * 8u, g * 8u);
            }
            if (count * 8u < used) fn(count * 8u, used);
        }

        template <typename T>
        vstatus validate_wire_value(const T& value, WireValidationContext& ctx);
        template <typename T, std::size_t... Bs, std::size_t... Ms>
        vstatus validate_record(const T& value, WireValidationContext& ctx,
                                std::index_sequence<Bs...>, std::index_sequence<Ms...>);
        // True means that visiting a value can reject wire bytes or validate a
        // binding/range. False is permitted only for an admitted representation
        // whose old recursive validator has no observable checks at all.
        template <typename T> struct wire_value_needs_validation;

        template <typename T, std::size_t N = 0>
        consteval bool reflected_member_needs_validation() {
            if constexpr (N >= schema::member_count_v<T>) {
                return false;
            } else {
                using member = schema::member_t<T, N>;
                using Member = typename member::type;
                return wire_value_needs_validation<Member>::value ||
                    reflected_member_needs_validation<T, N + 1>();
            }
        }
        // See compute_wire_admitted.
        template <typename CleanT>
        consteval bool compute_wire_value_needs_validation() {
            if constexpr (!wire_admitted<CleanT>()) {
                return true; // conservative for non-admitted/detail callers
            } else if constexpr (std::is_same_v<CleanT, bool>) {
                return true; // representation bytes must still be checked
            } else if constexpr (std::is_array_v<CleanT>) {
                return wire_value_needs_validation<std::remove_extent_t<CleanT>>::value;
            } else if constexpr (fixed_size_scalar<CleanT> || std::is_enum_v<CleanT>) {
                return false; // enum values were not range-checked by V1
            } else if constexpr (is_fixed_string_v<CleanT> || is_fixed_vector_v<CleanT> ||
                                 is_fixed_flat_set_v<CleanT> || is_fixed_flat_map_v<CleanT> ||
                                 is_seg_vector_v<CleanT>) {
                return true; // also covers sorted-key checks and empty bindings
            } else if constexpr (std::is_class_v<CleanT>) {
                // Admitted classes have no bases. Non-admitted classes took
                // the conservative branch above, retaining their old walk.
                return reflected_member_needs_validation<CleanT>();
            } else {
                return true;
            }
        }
        template <typename T>
        struct wire_value_needs_validation {
            static constexpr bool value = compute_wire_value_needs_validation<std::remove_cv_t<T>>();
        };
        template <typename T>
        inline constexpr bool wire_value_needs_validation_v = wire_value_needs_validation<T>::value;



        // Padding bytes [n, 11) of an inline string of length n, as masks of
        // bytes 0..7 and 8..10 (little endian). A table keeps the check free
        // of length-dependent branches.
        struct InlinePadMasks {
            std::uint64_t low[XString::inline_max + 1];
            std::uint32_t high[XString::inline_max + 1];
        };
        inline constexpr InlinePadMasks inline_pad_masks = [] {
            InlinePadMasks masks{};
            for (unsigned n = 0; n <= XString::inline_max; ++n)
                for (unsigned i = n; i < 11u; ++i) {
                    if (i < 8u) masks.low[n] |= std::uint64_t(0xff) << (8u * i);
                    else masks.high[n] |= std::uint32_t(0xff) << (8u * (i - 8u));
                }
            return masks;
        }();

        // Head bytes 0..11 of an inline string (byte 11 = 0x80 | length).
        XBUFFER_DETAIL_INLINE vstatus validate_inline_string_bytes(const char* head) {
            std::uint64_t low;   // head bytes 0..7
            std::uint32_t high;  // head bytes 8..11
            std::memcpy(&low, head, sizeof(low));
            std::memcpy(&high, head + 8, sizeof(high));
            if constexpr (host_big_endian) {
                // The masks read the head as little-endian words.
                low = byteswap64(low);
                high = byteswap32(high);
            }
            const unsigned length = (high >> 24) & 0x7fu;
            if (length > XString::inline_max)
                return wire_reject("wire validation failed: inline XString length exceeds 10");
            // String bytes [length, 11) must be zero.
            if (((low & inline_pad_masks.low[length]) | (high & inline_pad_masks.high[length])) != 0)
                return wire_reject("wire validation failed: inline XString has nonzero padding");
            return vok();
        }

        XBUFFER_DETAIL_COLD inline vstatus validate_string_slow(const XString& value, std::size_t block,
                                                                WireValidationContext& ctx, const char*& data) {
            XBUFFER_VTRY(checked_relative(value.data_delta, ctx, data));
            XBUFFER_VTRY(validate_storage_range(data, static_cast<std::size_t>(value.capacity_) + 1,
                                                alignof(char), ctx,
                                                "wire validation failed: XString payload out of bounds"));
            return register_allocation(data, block, 8, ctx);
        }

        XBUFFER_DETAIL_INLINE vstatus validate_wire_value(const XString& value,
                                           WireValidationContext& ctx) {
            if (value.is_inline()) {
                return validate_inline_string_bytes(reinterpret_cast<const char*>(&value));
            }
            if (value.size_ > value.capacity_ || value.capacity_ >= XBufferCore::MAX_PAYLOAD) [[unlikely]] {
                return wire_reject(
                    "wire validation failed: XString size exceeds capacity");
            }
            if (value.capacity_ == 0) [[unlikely]] {
                if (value.data_delta != 0) {
                    return wire_reject(
                        "wire validation failed: empty XString has invalid payload");
                }
                return vok();
            }

            const auto block = fixed_detail::round_up_to_alignment(value.capacity_ + 1, 8);
            const char* data;
            XBUFFER_VTRY(checked_block(value.data_delta, block, ctx, data));
            if (!data) [[unlikely]] {
                XBUFFER_VTRY(validate_string_slow(value, block, ctx, data));
            }
            if (data[value.size_] != '\0') [[unlikely]] {
                return wire_reject(
                    "wire validation failed: XString missing terminator");
            }
            return vok();
        }

        // A member, array element or vector element. Without exceptions the
        // reject paths return a status, and Clang then kept a record
        // element's check out of the element loop (a call per element: P2996
        // Clang, demo ViewSnapshot, 1.2x to 1.45x the instructions of a full
        // check). So a record element's members are checked in the loop
        // (validate_record, forced inline; a vector member is still a call,
        // ending recursion).
        template <typename T>
        XBUFFER_DETAIL_INLINE vstatus validate_wire_element(const T& value, WireValidationContext& ctx) {
#if XBUFFER_NO_EXCEPTIONS
            using CleanT = std::remove_cv_t<T>;
            if constexpr (std::is_class_v<CleanT> && !std::is_array_v<CleanT> && !is_fixed_string_v<CleanT> &&
                          !is_fixed_flat_set_v<CleanT> && !is_fixed_flat_map_v<CleanT> &&
                          !is_fixed_vector_v<CleanT> && !is_seg_vector_v<CleanT> &&
                          wire_value_needs_validation_v<CleanT>)
                return validate_record(value, ctx, std::make_index_sequence<schema::base_count_v<CleanT>>{},
                                       std::make_index_sequence<schema::member_count_v<CleanT>>{});
            else
#endif
                return validate_wire_value(value, ctx);
        }

        template <typename T>
        XBUFFER_DETAIL_COLD vstatus validate_vector_slow(const XVectorCore<T>& value, std::size_t bytes,
                                                         std::size_t block, WireValidationContext& ctx,
                                                         const char*& raw) {
            XBUFFER_VTRY(checked_relative(value.data_delta, ctx, raw));
            XBUFFER_VTRY(validate_storage_range(raw, bytes, alignof(T), ctx,
                                                "wire validation failed: XVector payload out of bounds"));
            return register_allocation(raw, block, std::max<std::size_t>(alignof(T), 8), ctx);
        }

        // Leaf vector head check: validates size/capacity and registers the
        // element storage block, returning the validated element pointer.
        template <typename T>
        XBUFFER_DETAIL_INLINE vstatus validate_vector_head(const XVectorCore<T>& value,
                                                           WireValidationContext& ctx,
                                                           const T*& out_data) {
            if (value.size_ > value.capacity_ ||
                value.capacity_ > (XBufferCore::MAX_PAYLOAD - 8u) / sizeof(T)) [[unlikely]] {
                return wire_reject(
                    "wire validation failed: XVector size exceeds capacity");
            }
            if (value.capacity_ == 0) [[unlikely]] {
                if (value.data_delta != 0) {
                    return wire_reject(
                        "wire validation failed: empty XVector has invalid payload");
                }
                out_data = nullptr;
                return vok();
            }

            const auto bytes = static_cast<std::size_t>(value.capacity_) * sizeof(T);
            const auto block = (bytes + 7u) & ~std::size_t(7u);
            const char* raw = nullptr;
            if constexpr (alignof(T) <= 8) XBUFFER_VTRY(checked_block(value.data_delta, block, ctx, raw));
            if (!raw) [[unlikely]] {
                XBUFFER_VTRY(validate_vector_slow(value, bytes, block, ctx, raw));
            }
            out_data = reinterpret_cast<const T*>(raw);
            return vok();
        }

        template <typename T>
        inline vstatus validate_vector_with_data(const XVectorCore<T>& value,
                                                 WireValidationContext& ctx,
                                                 const T*& out_data) {
            XBUFFER_VTRY(validate_vector_head(value, ctx, out_data));
            if constexpr (wire_value_needs_validation_v<T>) {
                const std::uint32_t count = value.size_;
                for (std::uint32_t i = 0; i < count; ++i) {
                    /* XV4: checked-element-visited */
                    XBUFFER_VTRY(validate_wire_element(out_data[i], ctx));
                }
            } else {
                /* XV4: no-op-elements-elided */
            }
            return vok();
        }

        template <typename T>
        inline vstatus validate_wire_value(const XVectorCore<T>& value,
                                           WireValidationContext& ctx) {
            const T* data = nullptr;
            return validate_vector_with_data(value, ctx, data);
        }

        // One block of a segmented vector at origin + delta: in the payload,
        // 8-aligned, registered as live (no overlap with any other block).
        XBUFFER_DETAIL_INLINE vstatus validate_seg_block(const void* origin, std::int32_t delta, std::size_t bytes,
                                                         WireValidationContext& ctx, const char*& data) {
            const auto address = static_cast<std::uintptr_t>(
                static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(origin)) + delta);
            const auto block = (bytes + 7u) & ~std::size_t(7u);
            const auto base = reinterpret_cast<std::uintptr_t>(ctx.base);
            const auto extent = reinterpret_cast<std::uintptr_t>(ctx.end) - base;
            const auto off = address - base;
            if (delta == 0 || off > extent || block > extent - off || ((off | base) & 7u) != 0) [[unlikely]]
                return wire_reject("wire validation failed: XSegVector block out of bounds or misaligned");
            XBUFFER_VTRY(register_owned_granules(static_cast<std::size_t>(off), block, ctx));
            data = reinterpret_cast<const char*>(address);
            return vok();
        }

        // Invariants I1 to I8 of an XSegVector head (xbuffer_seg_vector.hpp),
        // then its live elements extent by extent. Blocks register in
        // compact order: the directory, extents 0..n-1, then the elements'
        // own blocks.
        template <typename T, std::uint32_t X>
        inline vstatus validate_wire_value(const XSegVector<T, X>& value, WireValidationContext& ctx) {
            using V = XSegVector<T, X>;
            constexpr std::uint32_t E = V::extent_elements;
            const std::uint32_t size = value.size_, cap = value.capacity_;
            if (size > cap || cap > V::max_size()) [[unlikely]]
                return wire_reject("wire validation failed: XSegVector size exceeds capacity");
            if (value.dir_delta == 0) {
                if (cap != 0 || value.tail_delta != 0) [[unlikely]]
                    return wire_reject("wire validation failed: empty XSegVector has invalid head");
                return vok();
            }
            if (!(value.dir_delta & 1)) {
                // Direct: one block of cap <= E elements, tail_delta == dir_delta.
                if (cap == 0 || cap > E || value.tail_delta != value.dir_delta) [[unlikely]]
                    return wire_reject("wire validation failed: direct XSegVector head is invalid");
                const char* raw = nullptr;
                XBUFFER_VTRY(validate_seg_block(&value, value.dir_delta, std::size_t(cap) * sizeof(T), ctx, raw));
                if constexpr (wire_value_needs_validation_v<T>) {
                    const T* items = reinterpret_cast<const T*>(raw);
                    for (std::uint32_t i = 0; i < size; ++i) XBUFFER_VTRY(validate_wire_element(items[i], ctx));
                }
                return vok();
            }
            if ((value.dir_delta & 2) != 0 || cap == 0) [[unlikely]]
                return wire_reject("wire validation failed: indexed XSegVector head is invalid");
            // The directory's first 8 words, then its count, then the rest.
            const char* raw = nullptr;
            const std::int32_t dir_delta = value.dir_delta & ~std::int32_t(3);
            {
                const auto address = static_cast<std::uintptr_t>(
                    static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(&value)) + dir_delta);
                const auto base = reinterpret_cast<std::uintptr_t>(ctx.base);
                const auto extent = reinterpret_cast<std::uintptr_t>(ctx.end) - base;
                const auto off = address - base;
                if (off > extent || 32u > extent - off || ((off | base) & 7u) != 0) [[unlikely]]
                    return wire_reject("wire validation failed: XSegVector directory out of bounds");
                raw = reinterpret_cast<const char*>(address);
            }
            std::int32_t count_word;
            std::memcpy(&count_word, raw, 4);
            const auto n = static_cast<std::uint32_t>(count_word);
            if (n < 2u || n > (V::max_size() >> V::extent_shift)) [[unlikely]]
                return wire_reject("wire validation failed: XSegVector extent count out of range");
            const std::uint32_t words = fixed_detail::seg_dir_words(n);
            XBUFFER_VTRY(validate_seg_block(&value, dir_delta, std::size_t(words) * 4u, ctx, raw));
            const auto* const dir = reinterpret_cast<const std::int32_t*>(raw);
            for (std::uint32_t w = n + 1u; w < words; ++w)
                if (dir[w] != 0) [[unlikely]]
                    return wire_reject("wire validation failed: XSegVector directory tail is not zero");
            const std::uint32_t tail = (cap - 1u) >> V::extent_shift;
            const bool tail_short = (cap & (E - 1u)) != 0;
            if (tail >= n || (tail_short && tail + 1u != n) || size < (tail << V::extent_shift)) [[unlikely]]
                return wire_reject("wire validation failed: XSegVector tail is invalid");
            const char* tail_extent = nullptr;
            const char* extents[64];
            for (std::uint32_t k = 0; k < n; ++k) {
                const std::uint32_t held = (k + 1u == n && tail_short) ? cap - (k << V::extent_shift) : E;
                const char* ext = nullptr;
                XBUFFER_VTRY(validate_seg_block(dir + 1 + k, dir[1 + k], std::size_t(held) * sizeof(T), ctx, ext));
                if (k == tail) tail_extent = ext;
                if constexpr (wire_value_needs_validation_v<T>) {
                    // Elements after every block of this head is registered:
                    // the first 64 extents keep their address, the rest are
                    // found again below.
                    if (k < 64u) extents[k] = ext;
                }
            }
            const auto expected = static_cast<std::int32_t>(
                static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(tail_extent) -
                                           reinterpret_cast<std::uintptr_t>(&value)) -
                static_cast<std::uint32_t>((std::size_t(tail) << V::extent_shift) * sizeof(T)));
            if (value.tail_delta != expected) [[unlikely]]
                return wire_reject("wire validation failed: XSegVector tail_delta is invalid");
            if constexpr (wire_value_needs_validation_v<T>) {
                std::uint32_t rest = size;
                for (std::uint32_t k = 0; rest != 0; ++k) {
                    const char* ext = k < 64u ? extents[k]
                        : reinterpret_cast<const char*>(dir + 1 + k) + dir[1 + k];
                    const T* items = reinterpret_cast<const T*>(ext);
                    const std::uint32_t run = rest < E ? rest : E;
                    for (std::uint32_t i = 0; i < run; ++i) XBUFFER_VTRY(validate_wire_element(items[i], ctx));
                    rest -= run;
                }
            } else {
                (void)extents;
            }
            return vok();
        }

        template <typename T, std::size_t N>
        XBUFFER_DETAIL_INLINE vstatus validate_base_at(const T& value, WireValidationContext& ctx) {
            using BaseType = schema::base_t<T, N>;
            return validate_wire_value(static_cast<const BaseType&>(value), ctx);
        }

        template <typename T, std::size_t N>
        XBUFFER_DETAIL_INLINE vstatus validate_member_at(const T& value, WireValidationContext& ctx) {
            using member = schema::member_t<T, N>;
            using Member = typename member::type;
            if constexpr (wire_value_needs_validation_v<Member>)
                return validate_wire_element(member::get(value), ctx);
            else
                return vok();
        }

        template <typename T, std::size_t... Bs, std::size_t... Ms>
        XBUFFER_DETAIL_INLINE vstatus validate_record(const T& value, WireValidationContext& ctx,
                                                      std::index_sequence<Bs...>, std::index_sequence<Ms...>) {
#if XBUFFER_NO_EXCEPTIONS
            if (!(validate_base_at<T, Bs>(value, ctx) && ...)) return false;
            if (!(validate_member_at<T, Ms>(value, ctx) && ...)) return false;
            return vok();
#else
            (validate_base_at<T, Bs>(value, ctx), ...);
            (validate_member_at<T, Ms>(value, ctx), ...);
#endif
        }

        template <typename T>
        inline vstatus validate_wire_value(const T& value, WireValidationContext& ctx) {
            using CleanT = std::remove_cv_t<T>;
            if constexpr (std::is_same_v<CleanT, bool>) {
                unsigned char bits;
                std::memcpy(&bits, &value, 1);
                if (bits > 1) [[unlikely]] return wire_reject("wire validation: invalid bool representation");
            } else if constexpr (std::is_array_v<CleanT>) {
                if constexpr (wire_value_needs_validation_v<std::remove_extent_t<CleanT>>)
                    for (const auto& elem : value) XBUFFER_VTRY(validate_wire_element(elem, ctx));
            } else if constexpr (is_fixed_string_v<CleanT>) {
                return validate_wire_value(static_cast<const XString&>(value), ctx);
            } else if constexpr (is_fixed_flat_set_v<CleanT>) {
                using Elem = typename CleanT::value_type;
                const Elem* elems = nullptr;
                XBUFFER_VTRY(validate_vector_with_data(
                    static_cast<const XVectorCore<Elem>&>(value), ctx, elems));
                // No early exit: one error, and the loop vectorizes.
                bool unordered = false;
                const std::uint32_t count = value.size();
                for (std::uint32_t i = 1; i < count; ++i)
                    unordered |= !fixed_detail::ordered_less(elems[i - 1], elems[i]);
                if (unordered) [[unlikely]] return wire_reject("wire validation: set keys not strictly ordered");
            } else if constexpr (is_fixed_flat_map_v<CleanT>) {
                using Elem = typename CleanT::value_type;
                const Elem* elems = nullptr;
                XBUFFER_VTRY(validate_vector_with_data(
                    static_cast<const XVectorCore<Elem>&>(value), ctx, elems));
                // No early exit: one error, and the loop vectorizes.
                bool unordered = false;
                const std::uint32_t count = value.size();
                for (std::uint32_t i = 1; i < count; ++i)
                    unordered |= !fixed_detail::ordered_less(elems[i - 1].first, elems[i].first);
                if (unordered) [[unlikely]] return wire_reject("wire validation: map keys not strictly ordered");
            } else if constexpr (is_fixed_vector_v<CleanT>) {
                return validate_wire_value(
                    static_cast<const XVectorCore<typename CleanT::value_type>&>(value), ctx);
            } else if constexpr (is_seg_vector_v<CleanT>) {
                return validate_wire_value<typename CleanT::value_type, CleanT::extent_target>(value, ctx);
            } else if constexpr (std::is_class_v<CleanT> && wire_value_needs_validation_v<CleanT>) {
                return validate_record(value, ctx,
                                       std::make_index_sequence<schema::base_count_v<CleanT>>{},
                                       std::make_index_sequence<schema::member_count_v<CleanT>>{});
            }
            return vok();
        }

        // holes == nullptr && check_coverage == false walks the graph without
        // free regions (used to recompute them from the live set).
        template <typename T, typename RegisterFree>
        vstatus verify_structural_wire_graph_with(const T& root, XBufferCore& xbuf,
                                                  XMemoryResource* upstream,
                                                  RegisterFree&& register_free,
                                                  bool check_coverage,
                                                  std::vector<XBufferCore::WireHole>* recomputed,
                                                  WireValidationScratch* retained);

        template <typename T>
        vstatus verify_structural_wire_graph(const T& root, XBufferCore& xbuf,
                                             XMemoryResource* upstream,
                                             const void* holes,
                                             std::size_t hole_count,
                                             bool check_coverage = true,
                                             std::vector<XBufferCore::WireHole>* recomputed = nullptr,
                                             WireValidationScratch* retained = nullptr) {
            return verify_structural_wire_graph_with(root, xbuf, upstream,
                [&](WireValidationContext& ctx) -> vstatus {
                    if (holes && hole_count != 0) return register_wire_holes(holes, hole_count, ctx);
                    return vok();
                }, check_coverage, recomputed, retained);
        }

        // The graph walk of an image loaded with its in-band free state: the
        // directory and its stacks are checked and tile the image with the
        // live blocks (load_verified, reload_verified, a delta key).
        template <typename T>
        vstatus verify_loaded_image(const T& root, XBufferCore& xbuf, XMemoryResource* upstream,
                                    WireValidationScratch* retained, const char* who) {
            return verify_structural_wire_graph_with(root, xbuf, upstream,
                [&](WireValidationContext& ctx) -> vstatus { return register_inband_free_regions(xbuf, ctx, who); },
                true, nullptr, retained);
        }

        // register_free(ctx) registers the free regions (after the live
        // blocks, each region checked against them as it is registered).
        template <typename T, typename RegisterFree>
        vstatus verify_structural_wire_graph_with(const T& root, XBufferCore& xbuf,
                                                  XMemoryResource* upstream,
                                                  RegisterFree&& register_free,
                                                  bool check_coverage,
                                                  std::vector<XBufferCore::WireHole>* recomputed,
                                                  WireValidationScratch* retained) {
            if (!upstream)
                XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument, "validation scratch: null upstream");
            const auto used = xbuf.arena()->used_end;
            // used_end <= size is an allocator/load invariant: this only turns
            // a corrupted extent into an error instead of an out-of-bounds
            // validation context.
            if (used > xbuf.get_size())
                return wire_reject("wire validation: payload extent out of bounds");
            const char* validated_end = static_cast<const char*>(xbuf.get_address()) + used;
            // Default-initialized, then assigned: prepare() writes the
            // index's inline words before any read. GCC 16 zeroes the whole
            // 1 KiB context for an aggregate initializer (with or without
            // [[indeterminate]]) and for a default-initialized one without
            // the attribute.
#if defined(__APPLE__) && defined(__clang__)
            // Initialize the supplied resource directly rather than looking up
            // the default and immediately replacing it.
            WireValidationContext ctx{
                .base = static_cast<const char*>(xbuf.get_address()),
                .end = validated_end,
                .segment = xbuf.arena(),
                .upstream = upstream,
                .retained = retained,
            };
#else
            XBUFFER_INDETERMINATE WireValidationContext ctx;
            ctx.base = static_cast<const char*>(xbuf.get_address());
            ctx.end = validated_end;
            ctx.segment = xbuf.arena();
            ctx.upstream = upstream;
            ctx.retained = retained;
#endif
            // An image is dense: a loaded wire's extent count is cleared.
            if (ctx.segment->extent_count != 0) [[unlikely]] {
                return wire_reject("wire validation: unsupported arena header flags");
            }
            constexpr std::size_t root_block = (sizeof(T) + 7u) & ~std::size_t(7u);
            if (ctx.cursor == 0 &&
                reinterpret_cast<const char*>(&root) == ctx.base + sizeof(XArena) &&
                sizeof(XArena) + root_block <= used &&
                (reinterpret_cast<std::uintptr_t>(ctx.base) & 7u) == 0 &&
                (reinterpret_cast<std::uintptr_t>(&root) & (std::max<std::size_t>(alignof(T), 8u) - 1u)) == 0) [[likely]] {
                ctx.cursor = sizeof(XArena) + root_block;
                ctx.owned_bytes = sizeof(XArena) + root_block;
#if defined(XBUFFER_VALIDATION_LAYOUT_STATS)
                ctx.stats_end = sizeof(XArena) + root_block;
#endif
            } else {
                XBUFFER_VTRY(register_owned_range(ctx.base, sizeof(XArena), ctx, "wire validation: invalid arena header"));
                XBUFFER_VTRY(register_allocation(&root, sizeof(T), alignof(T), ctx));
            }
            XBUFFER_VTRY(validate_wire_value(root, ctx));
            // The free regions after the live blocks (the graph walk's
            // cursor then covers the live blocks up to the first gap), each
            // checked against them and against each other.
            XBUFFER_VTRY(register_free(ctx));
            if (check_coverage) XBUFFER_VTRY(require_exact_coverage(ctx));
#if defined(XBUFFER_VALIDATION_LAYOUT_STATS)
            auto& stats = wire_layout_stats<T>();
            if (!ctx.granules.prepared()) {
                ++stats.canonical;
            } else if (ctx.stats_out_of_order == 0) {
                ++stats.ascending;
            } else {
                ++stats.out_of_order;
                stats.out_of_order_blocks += ctx.stats_out_of_order;
                stats.first_offset_sum += ctx.stats_first;
            }
#endif
            if (recomputed) {
                // Every byte not covered by a live block is free.
                recomputed->clear();
                for_each_unowned_run(ctx,
                    [&](std::size_t begin, std::size_t end) {
                        while (begin < end) {
                            const auto chunk = std::min<std::size_t>(end - begin, 0x40000000u);
                            recomputed->push_back({static_cast<std::uint32_t>(begin),
                                                   static_cast<std::uint32_t>(chunk)});
                            begin += chunk;
                        }
                    });
            }
            return vok();
        }

        template <typename T>
        vstatus verify_structural_wire_graph(const T& root, XBufferCore& xbuf,
                                             XMemoryResource* upstream = default_memory_resource()) {
            // A live buffer's own free regions, the directory block too: they
            // tile the payload with the live blocks.
            std::vector<XBufferCore::WireHole> holes;
            const bool complete = xbuf.free_table_complete();
            if (complete) {
                holes.reserve(xbuf.free_region_count());
                xbuf.for_each_free_region([&](XBufferCore::WireHole hole) { holes.push_back(hole); });
            }
            return verify_structural_wire_graph(root, xbuf, upstream,
                complete ? holes.data() : nullptr, holes.size(), complete);
        }
    } // namespace detail

    namespace fixed_detail {
        template <typename T> struct is_owning_head : std::false_type {};
        template <> struct is_owning_head<XString> : std::true_type {};
        template <typename T> struct is_owning_head<XVectorCore<T>> : std::true_type {};
        template <typename T> struct is_owning_head<XVector<T>> : std::true_type {};
        template <typename T> struct is_owning_head<XSet<T>> : std::true_type {};
        template <typename K, typename V> struct is_owning_head<XMap<K, V>> : std::true_type {};
        template <typename T, std::uint32_t X> struct is_owning_head<XSegVector<T, X>> : std::true_type {};

        // Whether default_construct<T> passes its allocator to anything that
        // reads it: a custom lifetime policy, or a non-head constructor
        // taking the allocator. Aggregates read it when a base or member
        // does.
        template <typename T, std::size_t... B, std::size_t... M>
        consteval bool default_construct_reads_binding_parts(std::index_sequence<B...>, std::index_sequence<M...>) {
            return (false || ... || default_construct_reads_binding<schema::base_t<T, B>>()) ||
                   (false || ... || default_construct_reads_binding<typename schema::member_t<T, M>::type>());
        }
        template <typename T>
        consteval bool default_construct_reads_binding() {
            using U = std::remove_cv_t<T>;
            if constexpr (std::is_array_v<U>) {
                return default_construct_reads_binding<std::remove_extent_t<U>>();
            } else if constexpr (is_owning_head<U>::value) {
                return false;
            } else if constexpr (requires(const allocator_ref& value) { U(value); }) {
                return true;
            } else if constexpr (!std::is_trivially_copyable_v<U> && std::is_class_v<U>) {
                return default_construct_reads_binding_parts<U>(
                    std::make_index_sequence<schema::base_count_v<U>>{},
                    std::make_index_sequence<schema::member_count_v<U>>{});
            } else {
                return false;
            }
        }

        // For a string head, or a vector head of trivially copyable elements,
        // the generic function evaluates one containment test (no recursion);
        // this is that test, inline. Other types call the generic function.
        template <typename T>
        XBUFFER_DETAIL_INLINE bool move_assignment_owns_address_fast(
                const T& value, const void* address) noexcept {
            using CleanT = std::remove_cv_t<T>;
            if constexpr (std::is_trivially_copyable_v<CleanT> || std::is_array_v<CleanT> ||
                          !is_owning_head<CleanT>::value) {
                return move_assignment_owns_address(value, address);
            } else if constexpr (detail::is_fixed_string_v<CleanT>) {
                return move_assignment_contains(value.data(), value.owned_extent(), address);
            } else if constexpr (detail::is_seg_vector_v<CleanT>) {
                return value.owns_address(address);
            } else if constexpr (std::is_trivially_copyable_v<typename CleanT::value_type>) {
                return move_assignment_contains(value.data(),
                    std::size_t(value.capacity_) * sizeof(typename CleanT::value_type), address);
            } else {
                return move_assignment_owns_address(value, address);
            }
        }

        template <typename T, std::size_t I>
        consteval bool member_can_relocate() {
            using member = schema::member_t<T, I>;
            if constexpr (member::is_bit_field) return false;
            else {
                using Member = typename member::type;
                return can_relocate_without_allocation<Member>();
            }
        }

        template <typename T, std::size_t I>
        consteval bool base_can_relocate() {
            using Base = schema::base_t<T, I>;
            return can_relocate_without_allocation<Base>();
        }

        template <typename T>
        consteval bool can_relocate_without_allocation() {
            if constexpr (std::is_const_v<T> || !std::is_nothrow_destructible_v<T>) return false;
            else if constexpr (std::is_array_v<T>) return can_relocate_without_allocation<std::remove_extent_t<T>>();
            else if constexpr (std::is_trivially_copyable_v<T> || is_owning_head<T>::value) return true;
            else if constexpr (std::is_class_v<T> && is_byte_copy_safe_v<T>) {
                constexpr auto bases = schema::base_count_v<T>;
                constexpr auto members = schema::member_count_v<T>;
                return []<std::size_t... I>(std::index_sequence<I...>) {
                    return (base_can_relocate<T, I>() && ...);
                }(std::make_index_sequence<bases>{}) && []<std::size_t... I>(std::index_sequence<I...>) {
                    return (member_can_relocate<T, I>() && ...);
                }(std::make_index_sequence<members>{});
            } else return false;
        }

        // Detect a head embedded anywhere in the other's owned tree.
        // No allocation, object relocation, or source mutation occurs here.
        template <typename T>
        bool move_assignment_owns_address(const T& value, const void* address) noexcept {
            using CleanT = std::remove_cv_t<T>;
            if constexpr (std::is_trivially_copyable_v<CleanT>) {
                return false;
            } else if constexpr (std::is_array_v<CleanT>) {
                for (const auto& child : value) {
                    if (move_assignment_owns_address(child, address)) return true;
                }
                return false;
            } else if constexpr (is_owning_head<CleanT>::value) {
                if constexpr (detail::is_fixed_string_v<CleanT>) {
                    return move_assignment_contains(value.data(), value.owned_extent(), address);
                } else if constexpr (detail::is_seg_vector_v<CleanT>) {
                    return value.owns_address(address);
                } else {
                    const auto* elements = value.data();
                    if (move_assignment_contains(elements,
                        std::size_t(value.capacity_) * sizeof(typename CleanT::value_type), address))
                        return true;
                    if constexpr (!std::is_trivially_copyable_v<typename CleanT::value_type>) {
                        const auto count = value.size();
                        const auto* last = elements ? elements + count : nullptr;
                        for (auto* item = elements; item != last; ++item) {
                            const auto& child = *item;
                            if (move_assignment_owns_address(child, address)) return true;
                        }
                    }
                    return false;
                }
            } else if constexpr (std::is_class_v<CleanT> &&
                                 is_byte_copy_safe_v<CleanT>) {
                bool found = false;
                detail::for_each_reflected_subobject<CleanT>([&](auto index) {
                    using Base = schema::base_t<CleanT, decltype(index)::value>;
                    if (!found) found = move_assignment_owns_address(
                        static_cast<const Base&>(value), address);
                }, [&](auto index) {
                    using member = schema::member_t<CleanT, decltype(index)::value>;
                    if constexpr (!member::is_bit_field) {
                        if (!found) found = move_assignment_owns_address(member::get(value), address);
                    }
                });
                return found;
            } else {
                return false;
            }
        }

        // Both slots must be in the same bounded arena. Only inline ownership
        // heads move; out-of-line payloads keep their addresses and ownership.
        template <typename T>
        void relocate_construct(T* dst, T& src) noexcept {
            static_assert(can_relocate_without_allocation<T>());
            if constexpr (std::is_array_v<T>) {
                for (std::size_t i = 0; i < std::extent_v<T>; ++i) relocate_construct(&(*dst)[i], src[i]);
            } else if constexpr (std::is_trivially_copyable_v<T>) {
                std::memcpy(dst, &src, sizeof(T));
            } else if constexpr (detail::is_fixed_string_v<T> || detail::is_seg_vector_v<T>) {
                std::construct_at(dst);
                src.relocate_payload_to(*dst);
            } else if constexpr (is_owning_head<T>::value) {
                std::construct_at(dst);
                set_rel32(dst->data_delta, &dst->data_delta, src.data());
                dst->size_ = src.size_;
                dst->capacity_ = src.capacity_;
                src.data_delta = 0;
                src.size_ = 0;
                src.capacity_ = 0;
            } else {
                dst = detail::begin_relocated_ordinary_outer<T>(dst, src);
                detail::for_each_reflected_subobject<T>([&](auto index) {
                    using Base = schema::base_t<T, decltype(index)::value>;
                    relocate_construct(static_cast<Base*>(dst), static_cast<Base&>(src));
                }, [&](auto index) {
                    using member = schema::member_t<T, decltype(index)::value>;
                    relocate_construct(&(member::get(*dst)), member::get(src));
                });
                detail::scrub_implicit_padding(dst);
            }
        }
    } // namespace fixed_detail

    // Opt-in customization. It must begin the COMPLETE T lifetime at a dead
    // destination, transfer or rebase all inline ownership heads without
    // allocating, and empty source ownership before destruction; both slots are
    // in one arena. Nothrow syntax is checked; the rest is the author's
    // contract.
    template<class T> struct StableEraseRelocator { static constexpr bool enabled = false; };
    // Explicit SOURCE contract, not a reflection guess: T has only ordinary
    // non-overlapping members, no [[no_unique_address]], union or bases. The
    // mechanical gate also requires aggregate/standard layout, no bit-fields
    // and recursive support. Specialize only for a type audited against
    // these.
    template<class T> struct StableEraseOrdinaryMembers : std::false_type {};
    template<std::size_t N> struct StableEraseOrdinaryMembers<XSpare<N>> : std::true_type {};
    template<class T> struct StableEraseOrdinaryMembers<XOptional<T>> : std::true_type {};
    template<class... Ts> struct StableEraseOrdinaryMembers<XVariant<Ts...>> : std::true_type {};

    // Mechanical part of XBUFFER_ORDINARY_RECORDS. Physical disjointness
    // catches a [[no_unique_address]] member that shares storage, but not one
    // that merely could; the declaration stays a source contract.
    namespace detail {
        template <typename T>
        consteval bool ordinary_record_has_no_bases() {
            return schema::base_count_v<T> == 0;
        }
        template <typename T>
        consteval bool ordinary_record_has_no_bit_fields() {
            return []<std::size_t... I>(std::index_sequence<I...>) {
                return (!schema::member_t<T, I>::is_bit_field && ...);
            }(std::make_index_sequence<schema::member_count_v<T>>{});
        }
        // Every pair of [offset, offset + sizeof) member ranges is disjoint.
        template <typename T>
        consteval bool ordinary_record_members_disjoint() {
            return []<std::size_t... I>(std::index_sequence<I...>) {
                constexpr std::size_t count = sizeof...(I);
                const std::size_t begin[] = {schema::member_t<T, I>::offset..., 0};
                const std::size_t end[] = {
                    (schema::member_t<T, I>::offset + sizeof(schema::member_type_t<T, I>))..., 0};
                for (std::size_t i = 0; i < count; ++i)
                    for (std::size_t j = i + 1; j < count; ++j)
                        if (begin[i] < end[j] && begin[j] < end[i]) return false;
                return true;
            }(std::make_index_sequence<schema::member_count_v<T>>{});
        }
    } // namespace detail

    namespace fixed_detail {
        // [class.prop]: an aggregate whose destructor is not user-provided is
        // implicit-lifetime, even when that destructor is nontrivial because a
        // member owns storage. This branch does not specialize std traits or
        // alter V1/K0 admission. Without std::is_implicit_lifetime (C++23) or
        // the builtin (C++20 on GCC 13, Clang 18): scalars, arrays, and classes
        // with a trivial destructor and a trivial default, copy or move
        // constructor. Callers handle aggregates with an implicit nontrivial
        // destructor.
        template<class T> consteval bool cxx20_implicit_lifetime() {
            using U = std::remove_cv_t<T>;
            if constexpr (std::is_scalar_v<U> || std::is_array_v<U>) return true;
            else if constexpr (std::is_class_v<U>)
                return std::is_trivially_destructible_v<U> &&
                       (std::is_trivially_default_constructible_v<U> ||
                        std::is_trivially_copy_constructible_v<U> ||
                        std::is_trivially_move_constructible_v<U>);
            else return false;
        }
        template<class T> consteval bool std_implicit_lifetime() {
#if defined(__cpp_lib_is_implicit_lifetime)
            return std::is_implicit_lifetime_v<T>;
#elif defined(__clang__)
#if __has_builtin(__builtin_is_implicit_lifetime)
            return __builtin_is_implicit_lifetime(T);
#elif __has_builtin(__is_implicit_lifetime)
            return __is_implicit_lifetime(T);
#else
            return cxx20_implicit_lifetime<T>();
#endif
#else
            return cxx20_implicit_lifetime<T>();
#endif
        }
        template<class T> consteval bool stable_erase_implicit_lifetime() {
            if constexpr (std::is_const_v<T> || std::is_volatile_v<T>) return false;
            else if constexpr (std_implicit_lifetime<T>()) return true;
            else if constexpr (std::is_class_v<T> && std::is_aggregate_v<T> &&
                               StableEraseOrdinaryMembers<T>::value) {
                return schema::implicit_lifetime_aggregate<T>();
            } else return false;
        }
        template<class T> consteval bool stable_erase_supported();
        template<class T, std::size_t I> consteval bool stable_erase_member_supported() {
            using member = schema::member_t<T, I>;
            if constexpr (member::is_bit_field) return false;
            else {
                using Member = typename member::type;
                return stable_erase_supported<Member>();
            }
        }
        template<class T> consteval bool stable_erase_supported() {
            if constexpr (std::is_const_v<T> || std::is_volatile_v<T> ||
                          !can_relocate_without_allocation<T>()) return false;
            else if constexpr (StableEraseRelocator<T>::enabled) {
                return requires(T* destination, T& source) {
                    { StableEraseRelocator<T>::relocate_construct(destination, source) } noexcept -> std::same_as<void>;
                };
            } else if constexpr (is_owning_head<T>::value) return true;
            else if constexpr (!stable_erase_implicit_lifetime<T>()) return false;
            else if constexpr (std::is_array_v<T>) return stable_erase_supported<std::remove_extent_t<T>>();
            else if constexpr (std::is_scalar_v<T>) return true;
            else if constexpr (std::is_class_v<T> &&
                               StableEraseOrdinaryMembers<T>::value &&
                               std::is_aggregate_v<T> && std::is_standard_layout_v<T> &&
                               (std::is_trivially_copyable_v<T> || is_byte_copy_safe_v<T>)) {
                constexpr auto bases = schema::base_count_v<T>;
                constexpr auto members = schema::member_count_v<T>;
                // A placement into an owning base is not by itself a proof of
                // a base-subobject lifetime in a newly begun enclosing T.
                if constexpr (bases != 0) return false;
                else return []<std::size_t... I>(std::index_sequence<I...>) {
                    return (stable_erase_member_supported<T, I>() && ...);
                }(std::make_index_sequence<members>{});
            } else return false;
        }

        template<class T> void stable_erase_relocate(T* destination, T& source) noexcept;
        // The outer memcpy already began every eligible implicit subobject's
        // lifetime. Only nontrivial ownership/custom subobjects need rebuilding.
        template<class T> void stable_erase_rebase_subobjects(T* destination, T& source) noexcept {
            if constexpr (StableEraseRelocator<T>::enabled || is_owning_head<T>::value) {
                stable_erase_relocate(destination, source);
            } else if constexpr (std::is_array_v<T>) {
                for (std::size_t i = 0; i < std::extent_v<T>; ++i)
                    stable_erase_rebase_subobjects(&(*destination)[i], source[i]);
            } else if constexpr (!std::is_trivially_copyable_v<T> && std::is_class_v<T>) {
                static_assert(schema::base_count_v<T> == 0);
                detail::for_each_reflected_subobject<T>([&](auto) {}, [&](auto index) {
                    using member = schema::member_t<T, decltype(index)::value>;
                    stable_erase_rebase_subobjects(&(member::get(*destination)), member::get(source));
                });
            }
        }
        template<class T> void stable_erase_relocate(T* destination, T& source) noexcept {
            static_assert(stable_erase_supported<T>());
            if constexpr (StableEraseRelocator<T>::enabled) {
                StableEraseRelocator<T>::relocate_construct(destination, source);
            } else if constexpr (detail::is_fixed_string_v<T> || detail::is_seg_vector_v<T>) {
                std::construct_at(destination);
                source.relocate_payload_to(*destination);
            } else if constexpr (is_owning_head<T>::value) {
                // These explicit constructors begin owning-head lifetimes even
                // when they were not created by an enclosing implicit copy.
                std::construct_at(destination);
                set_rel32(destination->data_delta, &destination->data_delta, source.data());
                destination->size_ = source.size_;
                destination->capacity_ = source.capacity_;
                source.data_delta = 0; source.size_ = 0; source.capacity_ = 0;
            } else {
                static_assert(stable_erase_implicit_lifetime<T>());
                // Copies only sizeof(T) inline bytes, never the dynamic payload;
                // memcpy gives implicit object creation. The void* cast marks
                // the raw copy of a non-trivially-copyable record as deliberate
                // (Clang -Wnontrivial-memcall).
                std::memcpy(static_cast<void*>(destination), &source, sizeof(T));
                stable_erase_rebase_subobjects(destination, source);
            }
        }
    } // namespace fixed_detail

    struct MemoryStats {
        std::size_t total_size;
        std::size_t free_size;
        std::size_t used_size;
        double usage_percent() const { return total_size > 0 ? (used_size * 100.0 / total_size) : 0.0; }
    };

    inline MemoryStats memory_stats(XBufferCore& xbuf) {
        return { xbuf.get_size(), xbuf.get_free_memory(), xbuf.get_size() - xbuf.get_free_memory() };
    }

    // Wire 3.0 (docs/WIRE_FORMAT.md), little-endian. An image is payload
    // bytes [0, used_bytes): this 40-byte header, the root at offset 40
    // (XWIRE_PAYLOAD_BEGIN), then the other blocks, which have no headers.
    // Free blocks of one size are linked through their first word, a
    // directory block holds one list head per size (free_dir), and live
    // blocks, free blocks and the directory tile [40, used_bytes). A dense
    // wire is the image (extent_count 0). A sparse wire is the header, the
    // extent table (extent_count x {u32 offset, u32 bytes}: ascending,
    // disjoint, 8-byte multiples, the first at 40, inside the image), then
    // the extents' bytes; gaps load as zeros and the loaded image's
    // extent_count is 0.
    struct alignas(8) XWireHeader {
#if XBUFFER_DETAIL_BIG_ENDIAN
        // A big-endian host's image holds the u64 image_magic in host order:
        // its high half (the header size) comes first.
        std::uint32_t header_bytes;  // 40
        std::uint32_t magic;         // XWIRE_MAGIC
#else
        std::uint32_t magic;         // 'X' 'O' major minor (XWIRE_MAGIC)
        std::uint32_t header_bytes;  // 40
#endif
        std::uint64_t schema_hash;   // fingerprint: type name and ABI signature
        std::uint64_t root_type_id;  // fingerprint: type name
        std::uint32_t used_bytes;    // bytes of the image, this header included
        std::uint32_t extent_count;  // 0: dense; else the extent table's entries
        std::uint32_t free_dir;      // offset of the free directory (0: no free block)
        std::uint32_t free_bytes;    // bytes of the free blocks, the directory not counted
    };
    static_assert(sizeof(XWireHeader) == 40 && alignof(XWireHeader) == 8);
    static_assert(sizeof(XWireHeader) == sizeof(XBufferCore::arena_header) &&
                  offsetof(XWireHeader, schema_hash) == offsetof(XBufferCore::arena_header, schema_hash) &&
                  offsetof(XWireHeader, root_type_id) == offsetof(XBufferCore::arena_header, root_type_id) &&
                  offsetof(XWireHeader, used_bytes) == offsetof(XBufferCore::arena_header, used_end) &&
                  offsetof(XWireHeader, extent_count) == offsetof(XBufferCore::arena_header, extent_count) &&
                  offsetof(XWireHeader, free_dir) == offsetof(XBufferCore::arena_header, free_dir) &&
                  offsetof(XWireHeader, free_bytes) == offsetof(XBufferCore::arena_header, free_bytes));

    // Emission forms of save_verified / save_verified_into. Receivers
    // accept every form. Every form but `automatic` loads as the sender's
    // image, byte for byte.
    enum class XWireEmission : std::uint8_t {
        // Default. An image whose dead bytes are at least an eighth of it (and
        // 512 bytes) goes as save_compact's wire (default slack): the same
        // contents in fewer bytes, laid out afresh. Dead bytes: free blocks
        // (from the header, no walk), spare capacity of up to 8 shrunk
        // containers the spare watch holds, and from 16 KiB of image the root's
        // own containers' spare beyond the compact slack
        // (detail::wire_spare_scan_min). Any other image goes as free_runs.
        automatic,
        // Skips each run of at least 4 KiB of adjacent free blocks of at
        // least 1 KiB (one large deletion); the rest, each skipped block's
        // link word too, is copied. Skipped bytes are zero free-block bodies,
        // so every receiver accepts it.
        free_runs,
        // One copy of the whole payload.
        dense,
    };
    // alignas: 2 bytes here, 4 for XDeltaOptions, so each is passed and
    // stored as one word; GCC 16 builds an odd-sized aggregate piecewise
    // (a 3-byte XDeltaOptions: family.delta.same +60 Ir per tick).
    struct alignas(2) XSaveOptions {
        XWireEmission emission = XWireEmission::automatic;
    };

    // Options of save_compact / save_compact_into.
    struct XCompactOptions {
        // Vectors of at least 8 elements (not strings) keep size / slack_div + 1
        // zeroed spare elements, so an editing receiver does not relocate on the
        // first insert. 0: capacity == size, byte-identical to member-by-member
        // compaction plus save_verified (stored or read-only receivers).
        std::uint32_t slack_div = 8;
    };

    // Delta sync (xbuffer_delta.hpp, docs/DELTA_SYNC.md): a sender keeps an
    // XDeltaBaseline per receiver and sends only the changed payload bytes;
    // the receiver patches in place, verifies as load_verified would and
    // keeps an XDeltaCursor.
    class XDeltaBaseline;
    class XDeltaCursor;
    // Options of save_delta / save_delta_into.
    struct alignas(4) XDeltaOptions {
        // Carry the digest of the resulting payload; the receiver rejects
        // (and rolls back) a mismatch, which also catches a replica changed
        // locally. One hash pass over the payload on each side.
        bool digest = false;
        // Compare only what this buffer's touch() marks changed (64-byte
        // blocks touched since the baseline's last delta, allocator writes
        // included) plus bytes past the baseline's used size. The sender
        // touches everything it changes (an untouched change is not sent).
        // A baseline's first such delta from a buffer (unless a key delta
        // from a buffer already keeping touches came first), and any after
        // the content was replaced (reload, reset, swap, storage move),
        // compares everything.
        bool touched_only = false;
        // Send each changed 64-byte block whole (a block ending past
        // used_end still goes by its mask): a larger delta applied with one
        // copy per block, for key deltas where apply time counts more than
        // bytes.
        bool whole_blocks = false;
    };
    // What one save_delta_into wrote.
    struct XDeltaStats {
        bool key = false;                 // a key delta: the receiver starts from an empty payload
        bool empty = false;               // nothing changed: no delta written, version not advanced
        std::uint32_t blocks = 0;         // 64-byte payload blocks sent (those with a changed byte), or a run frame's runs
        std::uint64_t changed_bytes = 0;  // payload bytes carried in them
        std::uint64_t compared_bytes = 0; // payload bytes compared against the baseline
        std::size_t delta_bytes = 0;      // size of the delta written (0 when empty)
    };

    // One assignment of save_compact_into(out, options, xassign(target,
    // source)...): the wire is written as if `*target = *source` had been
    // done. target: a member subobject of the root (any depth, not inside
    // a container); source: a valid value of the same type (one with
    // container heads lives in an XBuffer).
    template <class M>
    struct XAssign {
        using value_type = M;
        M* target;
        const M* source;
    };
    template <class M>
    XAssign<M> xassign(M& target, const M& source) noexcept { return {&target, &source}; }

    inline constexpr std::uint8_t XWIRE_FORMAT_MAJOR = XBufferCore::image_format_major;
    inline constexpr std::uint8_t XWIRE_FORMAT_MINOR = XBufferCore::image_format_minor;
    inline constexpr std::uint32_t XWIRE_MAGIC = 0x4F58u | (std::uint32_t(XWIRE_FORMAT_MAJOR) << 16) |
                                                 (std::uint32_t(XWIRE_FORMAT_MINOR) << 24);
    static_assert(XWIRE_MAGIC == 0x00034F58u &&
                  XWIRE_MAGIC == static_cast<std::uint32_t>(XBufferCore::image_magic & 0xFFFFFFFFu));
    // Payload offset of the root object, the first block: the header's size.
    inline constexpr std::size_t XWIRE_PAYLOAD_BEGIN = 40;
    static_assert(sizeof(XBufferCore::arena_header) == XWIRE_PAYLOAD_BEGIN &&
                  XBufferCore::root_at == XWIRE_PAYLOAD_BEGIN);

    namespace detail {
        XBUFFER_VNORETURN inline vstatus wire_reject(XErrc code, const char* who, const char* what) {
            XBUFFER_VFAIL(XException, code, std::string(who) + what);
        }

        // Reads and version-checks the header of a `size`-byte wire. The
        // version is told apart first, so a short or older wire gets a
        // message naming it. V1 and V2.0 wires begin "XOFFV1" / "XOFFV2".
        inline vstatus read_wire_header(const void* data, std::size_t size, const char* who,
                                        XWireHeader& header) {
            const auto* b = static_cast<const unsigned char*>(data);
            if constexpr (host_big_endian) {
                // A host-order image: the u64 magic word (a little-endian
                // wire reads as bad magic; contrib/portable converts it).
                if (size < sizeof(XWireHeader))
                    return wire_reject(size < 8 ? XErrc::bad_magic : XErrc::truncated, who,
                                       size < 8 ? ": not an XBuffer wire (bad magic)" : ": truncated wire header");
                std::memcpy(&header, data, sizeof(header));
                if ((header.magic & 0xFFFFu) != 0x4F58u)
                    return wire_reject(XErrc::bad_magic, who, ": not an XBuffer wire (bad magic)");
                if (header.magic != XWIRE_MAGIC)
                    XBUFFER_VFAIL(XException, XErrc::unsupported_version, std::string(who) + ": wire format " +
                                  std::to_string((header.magic >> 16) & 0xFFu) + "." +
                                  std::to_string(header.magic >> 24) +
                                  " is not supported; this build reads 3.0 (sender and receiver must upgrade together)");
                if (header.header_bytes != sizeof(XWireHeader)) {
                    std::string hex = "0x";
                    for (int shift = 28; shift >= 0; shift -= 4)
                        hex += "0123456789abcdef"[(header.header_bytes >> shift) & 15u];
                    XBUFFER_VFAIL(XException, XErrc::unsupported_flags, std::string(who) + ": unsupported header size " + hex);
                }
                return vok();
            }
            if (size < 4 || b[0] != 'X' || b[1] != 'O')
                return wire_reject(XErrc::bad_magic, who, ": not an XBuffer wire (bad magic)");
            if (b[2] != XWIRE_FORMAT_MAJOR || b[3] != XWIRE_FORMAT_MINOR) {
                if (size >= 6 && std::memcmp(b, "XOFFV1", 6) == 0)
                    return wire_reject(XErrc::unsupported_version, who,
                                       ": wire format 1 is not supported; this build reads 3.0");
                if (size >= 6 && std::memcmp(b, "XOFFV2", 6) == 0)
                    return wire_reject(XErrc::unsupported_version, who,
                                       ": wire format 2.0 is not supported; this build reads 3.0 "
                                       "(sender and receiver must upgrade together)");
                XBUFFER_VFAIL(XException, XErrc::unsupported_version, std::string(who) + ": wire format " +
                              std::to_string(b[2]) + "." + std::to_string(b[3]) +
                              " is not supported; this build reads 3.0 (sender and receiver must upgrade together)");
            }
            if (size < sizeof(XWireHeader)) return wire_reject(XErrc::truncated, who, ": truncated wire header");
            std::memcpy(&header, data, sizeof(header));
            if (header.header_bytes != sizeof(XWireHeader)) {
                std::string hex = "0x";
                for (int shift = 28; shift >= 0; shift -= 4)
                    hex += "0123456789abcdef"[(header.header_bytes >> shift) & 15u];
                XBUFFER_VFAIL(XException, XErrc::unsupported_flags, std::string(who) + ": unsupported header size " + hex);
            }
            return vok();
        }

        // used_bytes: the image holds its header and a root block, and ends
        // on a word.
        inline vstatus check_wire_extent(const XWireHeader& header, const char* who) {
            if (header.used_bytes < XWIRE_PAYLOAD_BEGIN || header.used_bytes > XBufferCore::MAX_PAYLOAD ||
                header.used_bytes % 8u != 0)
                return wire_reject(XErrc::size_mismatch, who, ": used size mismatch");
            if (header.used_bytes == XWIRE_PAYLOAD_BEGIN)
                return wire_reject(XErrc::root_offset_out_of_bounds, who, ": root offset out of bounds");
            return vok();
        }

        // ---- Wire layout (dense or sparse) --------------------------------

        struct WireLayout {
            const char* stored = nullptr;   // the image (dense), or the header (sparse)
            const char* extents = nullptr;  // extent table (sparse; its bytes follow it) or nullptr
            std::size_t extent_count = 0;
            std::vector<XBufferCore::WireHole> gaps; // skipped image ranges
        };

        // Validates an extent table (count entries at `table`, unaligned) for
        // an image of `used` bytes; appends the gaps and sets `stored` to the
        // extents' bytes on the wire.
        inline vstatus parse_extent_table(const char* table, std::size_t count,
                                          std::uint64_t used, const char* who,
                                          std::vector<XBufferCore::WireHole>& gaps, std::uint64_t& stored) {
            stored = 0;
            if (count == 0) {
                stored = used - XWIRE_PAYLOAD_BEGIN;
                return vok();
            }
            std::uint64_t end = 0;
            for (std::size_t i = 0; i < count; ++i) {
                std::uint32_t e[2];
                std::memcpy(e, table + i * 8u, sizeof(e));
                if (e[1] == 0 || (e[0] & 7u) != 0 || (e[1] & 7u) != 0 ||
                    (i == 0 ? e[0] != XWIRE_PAYLOAD_BEGIN : e[0] <= end) ||
                    std::uint64_t(e[0]) + e[1] > used)
                    return wire_reject(XErrc::invalid_extent_table, who, ": invalid extent table");
                if (i != 0) gaps.push_back({static_cast<std::uint32_t>(end),
                                            static_cast<std::uint32_t>(e[0] - end)});
                end = std::uint64_t(e[0]) + e[1];
                stored += e[1];
            }
            if (end < used) gaps.push_back({static_cast<std::uint32_t>(end),
                                            static_cast<std::uint32_t>(used - end)});
            if (gaps.empty()) return wire_reject(XErrc::invalid_extent_table, who, ": invalid extent table");
            return vok();
        }

        // M2: names the limit a wire exceeds, before any reservation.
        inline vstatus require_wire_within_capacity(std::size_t used, std::size_t limit,
                                                    bool explicit_limit, const char* who) {
            if (used <= limit) return vok();
            XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded,
                          std::string(who) + ": wire used_bytes " + std::to_string(used) +
                          " exceeds " + (explicit_limit ? "maximum_capacity " :
                                         "the default maximum_capacity ") +
                          std::to_string(limit) +
                          (explicit_limit ? "" : "; pass XUntypedBuffer::maximum_capacity() for larger wires"));
        }

        // Validates used_bytes, the extent table and the length of a wire of
        // `size` bytes at `data` whose header passed read_wire_header and the
        // fingerprint check. Does not read the image past the header.
        inline vstatus parse_wire_layout(const XWireHeader& header, const char* data, std::size_t size,
                                         const char* who, WireLayout& layout) {
            XBUFFER_VTRY(check_wire_extent(header, who));
            layout.stored = data;
            if (header.extent_count == 0) {
                if (size != header.used_bytes) return wire_reject(XErrc::size_mismatch, who, ": used size mismatch");
                return vok();
            }
            const std::size_t body = size - sizeof(XWireHeader);
            if (header.extent_count > body / 8u) return wire_reject(XErrc::size_mismatch, who, ": used size mismatch");
            const auto table = std::size_t(header.extent_count) * 8u;
            layout.extent_count = std::size_t(header.extent_count);
            layout.extents = data + sizeof(XWireHeader);
            std::uint64_t stored;
            XBUFFER_VTRY(parse_extent_table(layout.extents, layout.extent_count, header.used_bytes, who, layout.gaps,
                                            stored));
            if (stored != body - table) return wire_reject(XErrc::size_mismatch, who, ": used size mismatch");
            return vok();
        }

        // On Darwin, outputs of at least 1 MiB are copied in 256 KiB
        // chunks, each preceded by madvise(MADV_WILLNEED) on its pages.
#if defined(__linux__)
        // On Linux, in an output of at least 1 MiB, each copy of at least
        // 256 KiB whose next-to-last page is not resident (a fresh mapping)
        // goes in 256 KiB chunks, each after madvise(MADV_POPULATE_WRITE), so
        // the kernel faults a chunk in one call instead of a trap per page. A
        // kernel before 5.14 answers EINVAL once; then plain copies for the
        // rest of the process.
#ifndef MADV_POPULATE_WRITE
#define MADV_POPULATE_WRITE 23
#endif
#ifndef XBUFFER_WIRE_MADVISE
#define XBUFFER_WIRE_MADVISE ::madvise
#endif
        inline std::atomic<bool> wire_populate_unsupported{false};
#endif
        struct WireCopier {
            bool prefault = false;
            std::size_t page = 0;
            void copy(char* dst, const char* src, std::size_t n) const noexcept {
#if defined(__APPLE__)
                if (prefault) {
                    constexpr std::size_t chunk = std::size_t(256) << 10;
                    for (std::size_t off = 0; off < n; off += chunk) {
                        const auto len = std::min(chunk, n - off);
                        const auto lo = reinterpret_cast<std::uintptr_t>(dst + off) & ~(page - 1u);
                        const auto hi = (reinterpret_cast<std::uintptr_t>(dst + off) + len + page - 1u) & ~(page - 1u);
                        (void)::madvise(reinterpret_cast<void*>(lo), hi - lo, MADV_WILLNEED);
                        std::memcpy(dst + off, src + off, len);
                    }
                    return;
                }
#elif defined(__linux__)
                constexpr std::size_t chunk = std::size_t(256) << 10;
                unsigned char probe_page = 1;
                // Not the last page: libc++'s resize_and_overwrite writes the
                // terminator first, making that page resident. n >= 256 KiB, so
                // the page before it is inside the copy.
                if (prefault && n >= chunk && !wire_populate_unsupported.load(std::memory_order_relaxed) &&
                    ::mincore(reinterpret_cast<void*>((reinterpret_cast<std::uintptr_t>(dst + n - 1u) & ~(page - 1u)) - page),
                              page, &probe_page) == 0 && (probe_page & 1u) == 0) {
                    bool populate = true;
                    for (std::size_t off = 0; off < n; off += chunk) {
                        const auto len = std::min(chunk, n - off);
                        if (populate) {
                            const auto lo = reinterpret_cast<std::uintptr_t>(dst + off) & ~(page - 1u);
                            const auto hi = (reinterpret_cast<std::uintptr_t>(dst + off) + len + page - 1u) & ~(page - 1u);
                            if (XBUFFER_WIRE_MADVISE(reinterpret_cast<void*>(lo), hi - lo, MADV_POPULATE_WRITE) != 0 &&
                                errno == EINVAL) {
                                wire_populate_unsupported.store(true, std::memory_order_relaxed);
                                populate = false;
                            }
                        }
                        std::memcpy(dst + off, src + off, len);
                    }
                    return;
                }
#endif
                std::memcpy(dst, src, n);
            }
        };
        inline WireCopier wire_copier(std::size_t output_bytes) noexcept {
            WireCopier copier;
#if defined(__APPLE__)
            if (output_bytes >= (std::size_t(1) << 20)) {
                copier.prefault = true;
                copier.page = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
                if (copier.page == 0 || (copier.page & (copier.page - 1u)) != 0) copier.prefault = false;
            }
#elif defined(__linux__)
            if (output_bytes >= (std::size_t(1) << 20) && !wire_populate_unsupported.load(std::memory_order_relaxed)) {
                copier.page = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
                copier.prefault = copier.page != 0 && (copier.page & (copier.page - 1u)) == 0;
            }
#else
            (void)output_bytes;
#endif
            return copier;
        }

        // ---- Free-run emission (XWireEmission::free_runs) -------------------
        // Candidates are free blocks of at least wire_free_run_min_block bytes;
        // sorted by offset, adjacent ones form runs, and in every run of at
        // least wire_free_run_min_gap bytes each body (all but the link word)
        // is skipped: it loads as zero, which a free body holds. A save looks
        // for runs only when the header's free_bytes reach one run. Up to
        // wire_free_run_local candidates and wire_free_run_local_runs gaps stay
        // local (no allocation); more go to the heap and are sorted with one
        // counting pass. A skipped body costs an extent (a table entry, a split
        // copy); below 1 KiB that costs more than it saves.
        inline constexpr std::uint32_t wire_free_run_min_block = 1024;
        inline constexpr std::uint32_t wire_free_run_min_gap = 4096;

        // ---- Automatic emission (XWireEmission::automatic, the default) ----
        // The compact walk costs about its blocks plus live bytes, the image
        // copy the used bytes, on both ends. Premises sweep (Character, 1 KB
        // to 400 KB images, GCC 16), churned senders: compact took 0.10 to
        // 0.75 of the image's send and checked receive time at every size,
        // 0.08 to 0.77 with trusted receive from 12 KB up; below that 0.85 to
        // 1.17 (an L1-resident copy costs about the walk). Containers filled
        // to capacity: 1.3 to 2.1. The header's free bytes tell these apart
        // without a walk; below 512 the walk's fixed cost does not pay.
        inline constexpr std::uint32_t wire_auto_compact_min_free = 512;
        inline constexpr std::uint32_t wire_auto_compact_share = 8; // free >= used / 8
        constexpr bool wire_prefers_compact(std::uint64_t used, std::uint64_t free_bytes) noexcept {
            return free_bytes >= wire_auto_compact_min_free && free_bytes * wire_auto_compact_share >= used;
        }
        // Spare capacity is dead too: push_back doubles in place, so a fresh
        // message can carry half of each block as spare. From
        // wire_spare_scan_min used bytes the choice counts the spare of the
        // root's own container heads (members, by-value records, fixed
        // arrays; not heads inside elements): each adds (capacity - size -
        // size / 8 - 1) elements, signed, what the compact wire would not
        // send. Roots with more than wire_spare_scan_max_heads heads are not
        // read. Character by push_back, counts times k (cloud x86, 48 KiB
        // L1d, GCC 16, compact / image time of send and trusted receive): k =
        // 2.5, 3 (11.5 KB, 0.74 and 0.87 of the bytes) 1.36, 1.79, so below
        // 16 KiB the L1-resident copy wins; larger k (23 to 373 KB) at 0.61
        // to 0.87 of the bytes 0.37 to 1.02, at 0.98 to 1.14 of the bytes
        // 0.99 to 1.28. From 16 KiB time is about 1.13x the byte ratio:
        // compact wins from about 1/8 dead. 120 random shapes (1 to 340 KB),
        // geometric mean vs always the image: 0.931 (0.927 picking the faster
        // each time; floors 0, 12, 24 KiB 0.984, 0.946, 0.951; shares 1/6,
        // 1/10 0.935, 0.934).
        inline constexpr std::uint64_t wire_spare_scan_min = 16384;
        inline constexpr std::size_t wire_spare_scan_max_heads = 64;
        inline constexpr std::size_t wire_free_run_local = 64;
        inline constexpr std::size_t wire_free_run_local_runs = 8;

        // The skipped runs, ascending and disjoint: the first
        // wire_free_run_local_runs inline, all of them on the heap once there
        // are more.
        class WireRuns {
        public:
            void push_back(XBufferCore::WireHole run) {
                if (count_ < local_.size() && heap_.empty()) {
                    local_[count_] = run;
                } else {
                    if (heap_.empty()) heap_.assign(local_.begin(), local_.end());
                    heap_.push_back(run);
                }
                ++count_;
            }
            const XBufferCore::WireHole* begin() const noexcept { return heap_.empty() ? local_.data() : heap_.data(); }
            const XBufferCore::WireHole* end() const noexcept { return begin() + count_; }
            std::size_t size() const noexcept { return count_; }
            bool empty() const noexcept { return count_ == 0; }
            const XBufferCore::WireHole& back() const noexcept { return begin()[count_ - 1u]; }

        private:
            std::array<XBufferCore::WireHole, wire_free_run_local_runs> local_{};
            std::vector<XBufferCore::WireHole> heap_;
            std::size_t count_ = 0;
        };

        struct WireGaps {
            WireRuns runs; // ascending, disjoint
            std::uint64_t skipped = 0;
            std::size_t extent_count = 0;
        };

        // A candidate free block. Unlike XBufferCore::WireHole it has no
        // member initializers, so the local array and the heap buffers below
        // are not zeroed before they are written.
        struct WireCandidate {
            std::uint32_t offset;
            std::uint32_t bytes;
        };

        // Sorts holes[first, last) by offset (distinct) by insertion.
        inline void wire_insertion_sort(WireCandidate* holes, std::size_t first, std::size_t last) noexcept {
            for (std::size_t i = first + 1u; i < last; ++i) {
                const auto hole = holes[i];
                std::size_t j = i;
                for (; j > first && holes[j - 1u].offset > hole.offset; --j) holes[j] = holes[j - 1u];
                holes[j] = hole;
            }
        }

        // Sorts in[0, count) by offset into a new buffer with one counting
        // pass. Candidates are disjoint and at least 256 bytes, so about
        // four buckets per candidate usually leaves one per bucket (more:
        // insertion sort, or std::sort over 32). Offsets are distinct.
        inline std::unique_ptr<WireCandidate[]> wire_bucket_sort(const WireCandidate* in, std::size_t count,
                                                                 std::uint32_t low, std::uint32_t high) {
            std::size_t limit = 4;
            while (limit < 4u * count && limit < (std::size_t(1) << 18)) limit <<= 1;
            unsigned shift = 8;
            while (((high - low) >> shift) >= limit) ++shift;
            std::vector<std::uint32_t> bucket_end(std::size_t((high - low) >> shift) + 2u, 0u);
            bool crowded = false;
            for (std::size_t i = 0; i < count; ++i)
                crowded |= ++bucket_end[((in[i].offset - low) >> shift) + 1u] > 1u;
            for (std::size_t i = 1; i < bucket_end.size(); ++i) bucket_end[i] += bucket_end[i - 1u];
            std::unique_ptr<WireCandidate[]> sorted(new WireCandidate[count]);
            for (std::size_t i = 0; i < count; ++i) sorted[bucket_end[(in[i].offset - low) >> shift]++] = in[i];
            // bucket_end[b] is now where bucket b ends (and bucket b + 1 starts).
            if (crowded) {
                std::uint32_t first = 0;
                for (std::size_t b = 0; b + 1u < bucket_end.size(); ++b) {
                    const std::uint32_t last = bucket_end[b];
                    if (last - first > 32u) {
                        std::sort(sorted.get() + first, sorted.get() + last,
                                  [](const auto& x, const auto& y) { return x.offset < y.offset; });
                    } else {
                        wire_insertion_sort(sorted.get(), first, last);
                    }
                    first = last;
                }
            }
            return sorted;
        }

        inline WireGaps wire_free_runs(const XBufferCore& core, std::uint64_t used) {
            WireGaps gaps;
            // A big-endian host emits dense wires only (contrib/portable
            // reverses them in place); the free-run form loads as the same image.
            if constexpr (host_big_endian) return gaps;
            if (core.free_block_bytes() < wire_free_run_min_gap || used == 0) return gaps;
            // The candidates fill the local array first and move to a heap
            // buffer (doubled as needed) only past wire_free_run_local of
            // them: one capacity check per candidate, as a vector push_back.
            std::array<WireCandidate, wire_free_run_local> local;
            std::unique_ptr<WireCandidate[]> heap;
            WireCandidate* store = local.data();
            std::size_t count = 0, capacity = local.size();
            std::uint64_t total = 0;
            std::uint32_t low = ~std::uint32_t(0), high = 0;
            core.for_each_free_block_at_least(wire_free_run_min_block, [&](XBufferCore::WireHole hole) {
                if (count == capacity) [[unlikely]] {
                    std::unique_ptr<WireCandidate[]> bigger(new WireCandidate[2u * capacity]);
                    std::copy(store, store + count, bigger.get());
                    heap = std::move(bigger);
                    store = heap.get();
                    capacity *= 2u;
                }
                store[count++] = {hole.offset, hole.bytes};
                total += hole.bytes;
                low = (std::min)(low, hole.offset);
                high = (std::max)(high, hole.offset);
            });
            if (total < wire_free_run_min_gap) return gaps;
            if (count <= local.size()) wire_insertion_sort(store, 0, count);
            else heap = wire_bucket_sort(store, count, low, high);
            const WireCandidate* const candidates = count <= local.size() ? store : heap.get();
            // A run is candidates [first, i) with no space between them.
            std::size_t first = 0;
            std::uint64_t start = 0, end = 0;
            auto close = [&](std::size_t last) {
                if (end - start < wire_free_run_min_gap) return;
                for (std::size_t k = first; k < last; ++k) {
                    const auto block = candidates[k];
                    gaps.runs.push_back({block.offset + 8u, block.bytes - 8u});
                    gaps.skipped += block.bytes - 8u;
                }
            };
            for (std::size_t i = 0; i < count; ++i) {
                const auto hole = candidates[i];
                if (hole.offset == end && end != 0) { end += hole.bytes; continue; }
                close(i);
                first = i;
                start = hole.offset;
                end = std::uint64_t(hole.offset) + hole.bytes;
            }
            close(count);
            if (!gaps.runs.empty()) {
                // Every gap starts past a free block's first word, so past 40:
                // one extent precedes each gap.
                const auto& last = gaps.runs.back();
                gaps.extent_count = gaps.runs.size() + (std::uint64_t(last.offset) + last.bytes < used ? 1u : 0u);
            }
            return gaps;
        }

        // Exact wire size of a free-run emission (dense when `gaps` is empty).
        inline std::size_t wire_free_run_size(std::uint64_t used, const WireGaps& gaps) noexcept {
            return static_cast<std::size_t>(used - gaps.skipped) + gaps.extent_count * 8u;
        }

        // The extent table, when present, is already in the destination. Out
        // of line on GCC: inlined into write_wire, its only caller, it stops
        // inlining WireCopier::copy (GCC 16: formal.emit_after +880 Ir).
        XBUFFER_DETAIL_NOINLINE_GCC std::size_t write_wire_body(char* out, XWireHeader header, const char* image,
                                           std::size_t extents, [[maybe_unused]] std::size_t stored) noexcept {
            const auto used = static_cast<std::size_t>(header.used_bytes);
            char* at = out + sizeof(XWireHeader);
            header.extent_count = static_cast<std::uint32_t>(extents);
            std::memcpy(out, &header, sizeof(header));
            const auto copier = wire_copier(used);
            if (extents == 0) {
                copier.copy(at, image + XWIRE_PAYLOAD_BEGIN, used - XWIRE_PAYLOAD_BEGIN);
                return used;
            }
            const char* table = at;
            at += extents * 8u;
            for (std::size_t i = 0; i < extents; ++i) {
                std::uint32_t entry[2];
                std::memcpy(entry, table + i * 8u, sizeof(entry));
                copier.copy(at, image + entry[0], entry[1]);
                at += entry[1];
            }
            return static_cast<std::size_t>(at - out);
        }

        // Writes the wire of `image` (`header` with the sender's
        // fingerprint; extent_count set here) into `out`, which holds at
        // least wire_free_run_size(used, gaps) bytes, and returns the bytes
        // written. `gaps` comes from wire_free_runs or is empty. No
        // allocation, no callback.
        inline std::size_t write_wire(char* out, XWireHeader header, const char* image,
                                      XWireEmission emission, const WireGaps& gaps) noexcept {
            const auto used = static_cast<std::size_t>(header.used_bytes);
            char* at = out + sizeof(XWireHeader);
            std::size_t extents = 0;
            std::uint64_t skipped = 0;
            if (emission == XWireEmission::free_runs && gaps.extent_count) {
                extents = gaps.extent_count;
                skipped = gaps.skipped;
                std::uint32_t begin = XWIRE_PAYLOAD_BEGIN;
                for (const auto& gap : gaps.runs) {
                    const std::uint32_t entry[2] = {begin, gap.offset - begin};
                    std::memcpy(at, entry, sizeof(entry));
                    at += sizeof(entry);
                    begin = gap.offset + gap.bytes;
                }
                if (begin < used) {
                    const std::uint32_t entry[2] = {begin, static_cast<std::uint32_t>(used - begin)};
                    std::memcpy(at, entry, sizeof(entry));
                }
            }
            return write_wire_body(out, header, image, extents,
                                   extents ? used - static_cast<std::size_t>(skipped) + extents * 8u : used);
        }

#if !defined(__cpp_lib_string_resize_and_overwrite) || __cpp_lib_string_resize_and_overwrite < 202110L
        // In C++20 resize() initializes the new characters. A known dense
        // image can initialize them directly from the source in one copy.
        inline void write_wire_string_cxx20(std::string& out, std::size_t output_size, XWireHeader header,
                                            const char* image, XWireEmission emission, const WireGaps& gaps) {
            if (gaps.extent_count == 0) {
                out.assign(image, output_size);
                header.extent_count = 0;
                std::memcpy(out.data(), &header, sizeof(header));
                return;
            }
            out.resize(output_size);
            out.resize(write_wire(out.data(), header, image, emission, gaps));
        }
#endif
    }

    namespace detail {
        // Walks the members (and elements) of a type about to go in an
        // arena or on the wire and fails at the first std or pointer
        // member with a message naming the replacement; the instantiation
        // context names the member. Seen holds the records on the path, so
        // a recursive type ends the walk.
        template <typename... Seen>
        struct explain_seen {};
        template <typename T, typename Seen>
        struct explain_member_types;
        template <typename T, typename Seen>
        struct explain_member_types_of;
        template <typename T, typename... Seen>
        struct explain_member_types_of<T, explain_seen<Seen...>> {
            template <std::size_t... I>
            static constexpr bool walk(std::index_sequence<I...>) {
                return ((schema::describe_detail::member_type_check<
                             schema::member_t<T, I>,
                             schema::describe_detail::member_hint_v<schema::member_type_t<T, I>>>::value &&
                         explain_member_types<std::remove_cv_t<schema::member_type_t<T, I>>,
                                              explain_seen<Seen..., T>>::value) && ...);
            }
        };
        // Dispatch by partial specialization rather than an if constexpr chain
        // in a lambda: MSVC 19.44 instantiates the discarded record branch of
        // such a lambda (member_count_v<int>) in a static member initializer.
        enum class explain_step { done, array, record };
        template <typename T, typename... Seen>
        inline constexpr explain_step explain_step_v =
            ((std::is_same_v<T, Seen> || ...) ||
             schema::describe_detail::member_hint_v<T> != schema::describe_detail::member_hint::none)
                ? explain_step::done   // on the path, or reported at the member that holds it
            : std::is_array_v<T> ? explain_step::array
            : (std::is_class_v<T> && std::is_aggregate_v<T> && schema::is_described_v<T> &&
               !std::is_base_of_v<XString, T>)
                ? explain_step::record
                : explain_step::done;
        template <explain_step Step, typename T, typename SeenList>
        struct explain_member_types_step {
            static constexpr bool value = true;
        };
        template <typename T, typename... Seen>
        struct explain_member_types_step<explain_step::array, T, explain_seen<Seen...>>
            : explain_member_types<std::remove_cv_t<std::remove_all_extents_t<T>>, explain_seen<Seen...>> {};
        template <typename T, typename... Seen>
        struct explain_member_types_step<explain_step::record, T, explain_seen<Seen...>> {
            static constexpr bool value = explain_member_types_of<T, explain_seen<Seen...>>::walk(
                std::make_index_sequence<schema::member_count_v<T>>{});
        };
        template <typename T, typename... Seen>
        struct explain_member_types<T, explain_seen<Seen...>>
            : explain_member_types_step<explain_step_v<T, Seen...>, T, explain_seen<Seen...>> {};
        template <typename E, typename... Seen>
        struct explain_member_types<XVector<E>, explain_seen<Seen...>>
            : explain_member_types<std::remove_cv_t<E>, explain_seen<Seen...>> {};
        template <typename E, std::uint32_t X, typename... Seen>
        struct explain_member_types<XSegVector<E, X>, explain_seen<Seen...>>
            : explain_member_types<std::remove_cv_t<E>, explain_seen<Seen...>> {};
        template <typename E, typename... Seen>
        struct explain_member_types<XSet<E>, explain_seen<Seen...>>
            : explain_member_types<std::remove_cv_t<E>, explain_seen<Seen...>> {};
        template <typename K, typename V, typename... Seen>
        struct explain_member_types<XMap<K, V>, explain_seen<Seen...>> {
            static constexpr bool value = explain_member_types<K, explain_seen<Seen...>>::value &&
                                          explain_member_types<V, explain_seen<Seen...>>::value;
        };
        // The alternatives of an XVariant (its own member is bytes_).
        template <typename... Ts, typename... Seen>
        struct explain_member_types<XVariant<Ts...>, explain_seen<Seen...>> {
            static constexpr bool value = (explain_member_types<std::remove_cv_t<Ts>, explain_seen<Seen...>>::value && ...);
        };
        // True, after the member walk above (checked before any other
        // property of T, so a std or pointer member is the first error).
        template <typename T>
        inline constexpr bool member_types_explained_v = explain_member_types<std::remove_cv_t<T>, explain_seen<>>::value;
    } // namespace detail

    namespace detail {
        template <typename>
        inline constexpr bool wire_explain_false = false;

        template <typename T>
        consteval bool explain_wire_admission();

        template <typename T, std::size_t... I>
        consteval bool explain_wire_members(std::index_sequence<I...>) {
            return (explain_wire_admission<schema::member_type_t<T, I>>() && ...);
        }

        // An XVariant alternative (named by the instantiation context).
        template <typename A>
        consteval bool explain_xvariant_alternative() {
            if constexpr (is_xvariant_spare_v<A>) {
                return true;
            } else if constexpr (!is_wire_admitted_impl<A>::value) {
                return explain_wire_admission<A>();
            } else {
                static_assert(!wire_value_needs_validation<A>::value,
                    "XBuffer wire type: an XVariant alternative must be a type every byte pattern of "
                    "which is valid and that owns no block: no XString, XVector, XSet, XMap or bool at "
                    "any depth. Use std::uint8_t or an enum instead of bool, and a record of XOptional "
                    "fields for values with containers.");
                return !wire_value_needs_validation<A>::value;
            }
        }
        template <typename... As>
        consteval bool explain_xvariant_alternatives(variant_detail::list<As...>*) {
            return (explain_xvariant_alternative<As>() && ...);
        }

        // The compile-time diagnostic of the send and receive entries: true
        // for an admitted wire type, else a static_assert naming the first
        // rule of compute_wire_admitted that T (or a member, element, key or
        // value at any depth) breaks. Constant evaluation only.
        template <typename T>
        consteval bool explain_wire_admission() {
            using U = std::remove_cv_t<T>;
            if constexpr (is_wire_admitted_impl<U>::value) {
                return true;
            } else if constexpr (std::is_reference_v<U> || std::is_pointer_v<U> || std::is_member_pointer_v<U>) {
                static_assert(wire_explain_false<U>,
                    "XBuffer wire type: a pointer, member pointer or reference is not a wire value (an "
                    "address means nothing on the peer). Store an index or an offset, or hold the data in "
                    "an XVector, XString, XMap or XSet member.");
                return false;
            } else if constexpr (std::is_union_v<U>) {
                static_assert(wire_explain_false<U>,
                    "XBuffer wire type: a union is not a wire type (the receiver cannot tell which member "
                    "is live). Use separate members and a tag.");
                return false;
            } else if constexpr (std::is_array_v<U>) {
                return explain_wire_admission<std::remove_extent_t<U>>();
            } else if constexpr (std::is_arithmetic_v<U>) {
                static_assert(wire_explain_false<U>,
                    "XBuffer wire type: this scalar does not have one size and representation on every "
                    "peer. Use bool, char, std::byte, std::int8_t to std::uint64_t, float or double. "
                    "wchar_t, char8_t, char16_t, char32_t and long double are not wire scalars; long, "
                    "long long and std::size_t are only where they are the fixed-width type of the same "
                    "width, so spell 64-bit integers std::int64_t or std::uint64_t.");
                return false;
            } else if constexpr (std::is_enum_v<U>) {
                static_assert(wire_explain_false<U>,
                    "XBuffer wire type: an enum's underlying type must be a wire scalar; give it one, "
                    "for example enum class E : std::uint8_t.");
                return false;
            } else if constexpr (is_fixed_string_v<U>) {
                static_assert(wire_explain_false<U>, "XBuffer wire type: use XString for a string member.");
                return false;
            } else if constexpr (is_fixed_flat_map_v<U>) {
                static_assert(std::is_same_v<U, XMap<typename U::key_type, typename U::mapped_type>>,
                    "XBuffer wire type: use XMap<K, V> with its default parameters.");
                return explain_wire_admission<typename U::key_type>() &&
                    explain_wire_admission<typename U::mapped_type>();
            } else if constexpr (is_fixed_flat_set_v<U>) {
                static_assert(std::is_same_v<U, XSet<typename U::value_type>>,
                    "XBuffer wire type: use XSet<T> with its default parameters.");
                return explain_wire_admission<typename U::value_type>();
            } else if constexpr (is_fixed_vector_v<U>) {
                static_assert(std::is_same_v<U, XVector<typename U::value_type>>,
                    "XBuffer wire type: use XVector<T> with its default parameters.");
                return explain_wire_admission<typename U::value_type>();
            } else if constexpr (is_seg_vector_v<U>) {
                return explain_wire_admission<typename U::value_type>();
            } else if constexpr (is_empty_std_array_v<U>) {
                static_assert(wire_explain_false<U>,
                    "XBuffer wire type: std::array<T, 0> is not a wire type (standard libraries give it "
                    "different sizes). Remove the member.");
                return false;
            } else if constexpr (is_xvariant_v<U>) {
                return explain_xvariant_alternatives(static_cast<typename U::alternatives*>(nullptr));
            } else if constexpr (std::is_class_v<U>) {
                if constexpr (std::is_polymorphic_v<U>) {
                    static_assert(wire_explain_false<U>,
                        "XBuffer wire type: a class with virtual functions or virtual bases is not a wire "
                        "type (a vtable pointer is an address).");
                    return false;
                } else if constexpr (schema::is_undescribable_v<U>) {
                    static_assert(wire_explain_false<U>,
                        "XBuffer wire type: the members of this class cannot be listed (a union or a "
                        "non-aggregate class, such as std::string, std::vector, std::optional or a class "
                        "with constructors or private members). Use XString, XVector, XMap, XSet and "
                        "aggregate records listed with XBUFFER_RECORD.");
                    return false;
                } else if constexpr (schema::base_count_v<U> != 0) {
                    static_assert(wire_explain_false<U>,
                        "XBuffer wire type: a wire record has no base classes (ABIs lay out derived "
                        "classes differently). Make the base a named member; a local root that is never "
                        "sent may derive (XBUFFER_RECORD_DERIVED).");
                    return false;
                } else if constexpr (!explain_wire_members<U>(std::make_index_sequence<schema::member_count_v<U>>{})) {
                    return false;
                } else if constexpr (alignof(U) > 8) {
                    static_assert(wire_explain_false<U>,
                        "XBuffer wire type: alignment above 8 (alignas(16), alignas(32) or a SIMD vector "
                        "type) is not a wire type: the wire image and the arena align to 8. Use alignas(8) "
                        "or a plain array member such as float v[4], and load it into a SIMD register after "
                        "reading. Containers of a local root that is never sent may hold over-aligned "
                        "elements.");
                    return false;
                } else if constexpr (!std::is_standard_layout_v<U>) {
                    static_assert(wire_explain_false<U>,
                        "XBuffer wire type: a wire record is standard-layout (all non-static members have "
                        "the same access control).");
                    return false;
                } else if constexpr (!natural_record_layout<U>()) {
                    static_assert(wire_explain_false<U> || !field_list_complete<U>(),
                        "XBuffer wire schema: this record does not have the natural layout (each member "
                        "at the next offset its type's alignment allows, the size rounded up to the "
                        "record's alignment). #pragma pack, /Zp, -fpack-struct, alignas on a member, "
                        "[[no_unique_address]] or an unnamed bit-field changed it, and another compiler "
                        "or another flag lays the record out differently, so peers could not exchange "
                        "it byte for byte. Remove it (alignas on the record itself, up to 8, is fine).");
                    return false;
                } else {
                    static_assert(wire_explain_false<U>,
                        "XBuffer wire type: is_byte_copy_safe<T> is false for this record.");
                    return false;
                }
            } else {
                static_assert(wire_explain_false<U>,
                    "XBuffer wire type: not a value type that can be sent (void, a function type or "
                    "std::nullptr_t).");
                return false;
            }
        }
    } // namespace detail

    // Type admission: is_byte_copy_safe_v (xbuffer_admission.hpp); XBuffer's
    // frozen containers are specialized in xbuffer_registration.hpp.

    template <typename T>
    inline constexpr bool is_wire_admitted_v = detail::wire_admitted<T>();
} // namespace xbuffer

#endif // XBUFFER_WIRE_HPP
