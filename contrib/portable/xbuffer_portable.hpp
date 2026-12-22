#pragma once
// Portable hosts: XBuffer on big-endian machines. Contrib, not part of the
// library (contrib/portable/README.md); it uses library internals
// (xbuffer::detail type traits, the schema interface and the image layout),
// so take it from the same XBuffer version as the library.
//
// The wire is little-endian on every host (docs/WIRE_FORMAT.md). A
// big-endian host keeps its images in host order, so every multi-byte value
// in memory is a plain value of its type, and converts at the boundary:
//
//   receive   to_host<T>(wire)   the wire's bytes, reversed in place to host
//                                order, then any core receive (XReceiver,
//                                XBuffer<T>::try_load, a view) on them
//   send      to_wire<T>(image)  a core save's output (dense or compact),
//                                reversed in place to little-endian
//
// try_load, try_save_verified(_into), try_save_compact(_into) and the
// handshake functions below do both steps. On a little-endian host every
// function forwards to the core call and to_host / to_wire do nothing, so
// code written once against xbuffer::portable costs nothing there.
//
// A conversion reverses the bytes of each multi-byte value the image holds
// and leaves everything else alone: the header's fields, the free directory
// and the link word of each free block, then the root walked by its type
// (scalars and enums, the heads of strings and containers, the elements of
// containers, the alternative an XVariant holds, an XOptional's value
// whatever its state). A container's capacity slack is reversed as elements
// too, because erase and pop_back leave the old elements' bytes there: its
// scalars and heads, without following the heads (their blocks belong to
// live elements or were freed). Bytes are never reversed: characters,
// std::byte, one-byte scalars, XSpare and XVariantSpare room, an XVariant
// whose index this program does not know (a later version's), padding and
// the bodies of free blocks. An XString's capacity word is little-endian on
// every host (the core stores it so), so an inline string's 12 bytes are the
// same everywhere and are never touched.
//
// Received bytes are not trusted: every range the conversion follows is
// checked inside the image (8-aligned, at or after offset 40), each block it
// reverses is claimed in a map of 8-byte granules (a block met twice is
// refused, so nothing is reversed twice and a cycle ends), and the walk keeps
// its own work list (no recursion). It allocates that map and that list and
// nothing else. On failure the bytes are left partly converted: discard
// them. What it lets through is checked again by the core receive that
// follows, on host-order bytes.
//
// Delta sync, shared deltas and the publisher take their conversions from
// this header too (xbuffer::detail::portable_codec, at the end): their bytes
// are little-endian on every host, and a big-endian host converts an image
// before it computes or applies an image delta, and each record's bytes as
// it writes or reads a shared delta. So on a big-endian host this header
// comes before any XBuffer header (it includes the library itself); the
// core refuses those calls at compile time without it. A big-endian
// sender's full-image emission is dense or compact.

#if !defined(XBUFFER_DETAIL_PORTABLE_CODEC)
#  if defined(XBUFFER_DETAIL_BIG_ENDIAN) && XBUFFER_DETAIL_BIG_ENDIAN
#    error "XBuffer: on a big-endian host include contrib/portable/xbuffer_portable.hpp before any XBuffer header (contrib/portable/README.md)"
#  endif
#  define XBUFFER_DETAIL_PORTABLE_CODEC 1
#endif

#include "xbuffer.hpp"
#include "xbuffer_handshake.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace xbuffer::portable {

    // True where the image in memory is the wire (little-endian hosts).
    inline constexpr bool host_is_wire_order = std::endian::native == std::endian::little;

    namespace detail {
        using xbuffer::detail::fixed_size_scalar;
        using xbuffer::detail::is_fixed_flat_map_v;
        using xbuffer::detail::is_fixed_flat_set_v;
        using xbuffer::detail::is_fixed_string_v;
        using xbuffer::detail::is_fixed_vector_v;
        using xbuffer::detail::is_spare_v;
        using xbuffer::detail::is_xvariant_spare_v;
        using xbuffer::detail::is_xvariant_v;

        inline constexpr std::uint16_t bswap16(std::uint16_t v) noexcept {
            return static_cast<std::uint16_t>((v >> 8) | (v << 8));
        }
        inline constexpr std::uint32_t bswap32(std::uint32_t v) noexcept {
            return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) | ((v >> 8) & 0x0000FF00u) | (v >> 24);
        }
        inline constexpr std::uint64_t bswap64(std::uint64_t v) noexcept {
            return (std::uint64_t(bswap32(static_cast<std::uint32_t>(v))) << 32) |
                   bswap32(static_cast<std::uint32_t>(v >> 32));
        }

        // Reverses the N bytes at p in place.
        template <std::size_t N>
        inline void reverse_bytes(std::byte* p) noexcept {
            if constexpr (N == 2) {
                std::uint16_t v;
                std::memcpy(&v, p, 2);
                v = bswap16(v);
                std::memcpy(p, &v, 2);
            } else if constexpr (N == 4) {
                std::uint32_t v;
                std::memcpy(&v, p, 4);
                v = bswap32(v);
                std::memcpy(p, &v, 4);
            } else if constexpr (N == 8) {
                std::uint64_t v;
                std::memcpy(&v, p, 8);
                v = bswap64(v);
                std::memcpy(p, &v, 8);
            } else {
                static_assert(N == 1, "reverse_bytes: a scalar of 1, 2, 4 or 8 bytes");
            }
        }

        // The value of the u32 / u64 at p, whose bytes are in `order`.
        inline std::uint32_t load32(const std::byte* p, std::endian order) noexcept {
            std::uint32_t v;
            std::memcpy(&v, p, 4);
            return order == std::endian::native ? v : bswap32(v);
        }
        inline std::uint64_t load64(const std::byte* p, std::endian order) noexcept {
            std::uint64_t v;
            std::memcpy(&v, p, 8);
            return order == std::endian::native ? v : bswap64(v);
        }
        inline void store32(std::byte* p, std::uint32_t value, std::endian order) noexcept {
            const std::uint32_t v = order == std::endian::native ? value : bswap32(value);
            std::memcpy(p, &v, 4);
        }

        // ---- What a type holds to reverse ----------------------------------

        template <class T>
        consteval bool needs_reverse();

        template <class T, std::size_t... I>
        consteval bool members_need_reverse(std::index_sequence<I...>) {
            return (needs_reverse<schema::member_type_t<T, I>>() || ...);
        }

        template <class A>
        consteval bool alternative_needs_reverse() {
            if constexpr (is_xvariant_spare_v<A>) return false;
            else return needs_reverse<A>();
        }
        template <class... As>
        consteval bool alternatives_need_reverse(variant_detail::list<As...>*) {
            return (alternative_needs_reverse<As>() || ...);
        }

        // True when the bytes of a T hold a multi-byte value or a head.
        template <class T>
        consteval bool needs_reverse() {
            using C = std::remove_cv_t<T>;
            if constexpr (std::is_enum_v<C>) {
                return sizeof(C) > 1;
            } else if constexpr (fixed_size_scalar<C>) {
                return sizeof(C) > 1;
            } else if constexpr (std::is_array_v<C>) {
                return needs_reverse<std::remove_extent_t<C>>();
            } else if constexpr (xbuffer::detail::is_seg_vector_v<C>) {
                // Its 16-byte head, directory and extents have no conversion
                // yet: refused at compile time rather than reversed as a
                // four-field record.
                static_assert(!xbuffer::detail::is_seg_vector_v<C>,
                              "xbuffer portable: XSegVector is not supported yet (no byte-order conversion)");
                return true;
            } else if constexpr (is_fixed_string_v<C> || is_fixed_vector_v<C> || is_fixed_flat_set_v<C> ||
                                 is_fixed_flat_map_v<C>) {
                return true;
            } else if constexpr (is_spare_v<C>) {
                return false;
            } else if constexpr (is_xvariant_v<C>) {
                return alternatives_need_reverse(static_cast<typename C::alternatives*>(nullptr));
            } else if constexpr (std::is_class_v<C>) {
                return members_need_reverse<C>(std::make_index_sequence<schema::member_count_v<C>>{});
            } else {
                return false;
            }
        }

        // ---- The walk ------------------------------------------------------

        struct ReverseWalk {
            std::byte* base = nullptr;
            std::uint32_t used = 0;
            std::endian from = std::endian::little;   // the byte order the image is in now
            std::vector<std::uint64_t> claimed;       // one bit per 8-byte granule
            struct Job {
                bool (*run)(ReverseWalk&, std::uint32_t, std::uint32_t, std::uint32_t);
                std::uint32_t at;
                std::uint32_t size;       // live elements: heads followed
                std::uint32_t capacity;   // the rest: reversed in place only
            };
            std::vector<Job> jobs;
            const char* why = nullptr;

            bool fail(const char* reason) noexcept {
                if (!why) why = reason;
                return false;
            }

            std::uint32_t read32(std::uint32_t at) const noexcept { return load32(base + at, from); }

            // [at, at + bytes) is an 8-aligned range at or after offset 40
            // inside the image that no other claim holds; claims it.
            bool claim(std::uint64_t at, std::uint64_t bytes, const char* what) {
                if (bytes == 0 || at < XWIRE_PAYLOAD_BEGIN || (at & 7u) != 0 || at > used || bytes > used - at)
                    return fail(what);
                const std::uint64_t first = at >> 3;
                const std::uint64_t last = (at + bytes - 1) >> 3;
                for (std::uint64_t g = first; g <= last;) {
                    const std::uint64_t word = g >> 6;
                    const unsigned lo = static_cast<unsigned>(g & 63u);
                    const unsigned hi = (last >> 6) == word ? static_cast<unsigned>(last & 63u) : 63u;
                    const std::uint64_t mask = (hi - lo == 63u ? ~std::uint64_t(0)
                                                               : ((std::uint64_t(1) << (hi - lo + 1)) - 1)) << lo;
                    std::uint64_t& bits = claimed[static_cast<std::size_t>(word)];
                    if (bits & mask) return fail("portable: a block is reached twice or overlaps another");
                    bits |= mask;
                    g = (word + 1) << 6;
                }
                return true;
            }
        };

        // Follow: the value is live, so the blocks its heads name are
        // claimed and walked; otherwise (capacity slack) only its own bytes
        // are reversed.
        template <class T, bool Follow = true>
        bool reverse_value(ReverseWalk& w, std::uint32_t at);

        template <class T, bool Follow, std::size_t... I>
        bool reverse_members(ReverseWalk& w, std::uint32_t at, std::index_sequence<I...>) {
            return (reverse_value<schema::member_type_t<T, I>, Follow>(
                        w, at + static_cast<std::uint32_t>(schema::member_t<T, I>::offset)) && ...);
        }

        template <class E>
        bool reverse_elements(ReverseWalk& w, std::uint32_t at, std::uint32_t size, std::uint32_t capacity) {
            std::uint32_t i = 0;
            for (; i < size; ++i)
                if (!reverse_value<E, true>(w, at + i * static_cast<std::uint32_t>(sizeof(E)))) return false;
            for (; i < capacity; ++i)
                if (!reverse_value<E, false>(w, at + i * static_cast<std::uint32_t>(sizeof(E)))) return false;
            return true;
        }

        // A string head: {i32 data_delta, u32 size, u32 capacity}. capacity
        // is little-endian on every host; an inline string (its bit 31) is
        // 12 bytes of characters and length and is left alone. The block
        // holds characters only.
        inline bool reverse_string(ReverseWalk& w, std::uint32_t at) {
            const std::uint32_t capacity = load32(w.base + at + 8, std::endian::little);
            if ((capacity & XString::inline_flag) != 0) return true;
            reverse_bytes<4>(w.base + at);
            reverse_bytes<4>(w.base + at + 4);
            return true;
        }

        // A vector, set or map head: {i32 data_delta, u32 size, u32
        // capacity}, decoded in the image's order, then reversed; when
        // Follow and E holds anything to reverse, its block of capacity
        // elements is claimed and queued.
        template <class E, bool Follow>
        bool reverse_vector(ReverseWalk& w, std::uint32_t at) {
            const auto delta = static_cast<std::int32_t>(w.read32(at));
            const std::uint32_t size = w.read32(at + 4);
            const std::uint32_t capacity = w.read32(at + 8);
            reverse_bytes<4>(w.base + at);
            reverse_bytes<4>(w.base + at + 4);
            reverse_bytes<4>(w.base + at + 8);
            if constexpr (Follow && needs_reverse<E>()) {
                if (capacity == 0) return true;
                if (size > capacity) return w.fail("portable: a container's size exceeds its capacity");
                const std::uint64_t bytes = std::uint64_t(capacity) * sizeof(E);
                const std::int64_t block = std::int64_t(at) + delta;
                if (block < 0 || bytes > XBufferCore::MAX_PAYLOAD)
                    return w.fail("portable: a container's block is out of bounds");
                if (!w.claim(std::uint64_t(block), (bytes + 7u) & ~std::uint64_t(7u),
                             "portable: a container's block is out of bounds"))
                    return false;
                w.jobs.push_back({&reverse_elements<E>, static_cast<std::uint32_t>(block), size, capacity});
            } else {
                static_cast<void>(delta);
                static_cast<void>(size);
                static_cast<void>(capacity);
            }
            return true;
        }

        // The alternative an XVariant holds (index byte at storage_size, 1 +
        // its position among the alternatives, reserves not counted); an
        // empty or unknown index leaves the bytes as they are.
        template <class V, bool Follow, class... As>
        bool reverse_variant(ReverseWalk& w, std::uint32_t at, variant_detail::list<As...>*) {
            const auto index = std::to_integer<std::uint8_t>(w.base[at + V::storage_size]);
            std::size_t position = 0;
            bool ok = true;
            auto visit = [&]<class A>(A*) {
                if constexpr (!is_xvariant_spare_v<A>) {
                    ++position;
                    if (position == index) ok = reverse_value<A, Follow>(w, at);
                }
            };
            (visit(static_cast<As*>(nullptr)), ...);
            return ok;
        }

        template <class T, bool Follow>
        bool reverse_value(ReverseWalk& w, std::uint32_t at) {
            using C = std::remove_cv_t<T>;
            if constexpr (!needs_reverse<C>()) {
                return true;
            } else if constexpr (std::is_enum_v<C> || fixed_size_scalar<C>) {
                reverse_bytes<sizeof(C)>(w.base + at);
                return true;
            } else if constexpr (std::is_array_v<C>) {
                using E = std::remove_extent_t<C>;
                for (std::size_t i = 0; i < std::extent_v<C>; ++i)
                    if (!reverse_value<E, Follow>(w, at + static_cast<std::uint32_t>(i * sizeof(E)))) return false;
                return true;
            } else if constexpr (is_fixed_string_v<C>) {
                return reverse_string(w, at);
            } else if constexpr (is_fixed_flat_map_v<C> || is_fixed_flat_set_v<C> || is_fixed_vector_v<C>) {
                return reverse_vector<typename C::value_type, Follow>(w, at);
            } else if constexpr (is_xvariant_v<C>) {
                return reverse_variant<C, Follow>(w, at, static_cast<typename C::alternatives*>(nullptr));
            } else {
                return reverse_members<C, Follow>(w, at, std::make_index_sequence<schema::member_count_v<C>>{});
            }
        }

        // The free directory {u32 n, u32 cap, cap x {u32 size, u32 head}} and
        // the first two words of every block on its stacks (the link and a
        // zero word).
        inline bool reverse_free_state(ReverseWalk& w, std::uint32_t dir) {
            if (dir == 0) return true;
            if (dir < XWIRE_PAYLOAD_BEGIN || (dir & 7u) != 0 || std::uint64_t(dir) + 8 > w.used)
                return w.fail("portable: free directory out of bounds");
            const std::uint32_t n = w.read32(dir);
            const std::uint32_t cap = w.read32(dir + 4);
            if (n >= cap || std::uint64_t(cap) > (w.used - dir - 8u) / 8u)
                return w.fail("portable: free directory out of bounds");
            if (!w.claim(dir, 8u + 8u * std::uint64_t(cap), "portable: free directory out of bounds")) return false;
            std::uint64_t budget = w.used / 8u;   // blocks on all stacks together
            for (std::uint32_t i = 0; i < n; ++i) {
                const std::uint32_t entry = dir + 8u + 8u * i;
                const std::uint32_t bytes = w.read32(entry);
                std::uint32_t block = w.read32(entry + 4);
                if (bytes < 8u || (bytes & 7u) != 0) return w.fail("portable: free directory has an invalid size");
                while (block != 0) {
                    if (budget-- == 0) return w.fail("portable: free stacks hold too many blocks");
                    if (!w.claim(block, bytes, "portable: free block out of bounds")) return false;
                    const std::uint32_t next = w.read32(block);
                    reverse_bytes<4>(w.base + block);
                    reverse_bytes<4>(w.base + block + 4);
                    block = next;
                }
            }
            for (std::uint32_t i = 0; i < 2u + 2u * cap; ++i) reverse_bytes<4>(w.base + dir + 4u * i);
            return true;
        }

        XBUFFER_DETAIL_COLD inline XError reverse_error(XErrc code, std::string message) {
            return XError{code, std::move(message)};
        }

        // Reverses a dense image of T in place: bytes [0, used) of `image`,
        // now in byte order `from` (little: a wire; big: a big-endian host's
        // image). Every host can run it either way.
        template <class T>
        XStatus reverse_image(std::span<std::byte> image, std::endian from) {
            static_assert(xbuffer::detail::explain_wire_admission<std::remove_cvref_t<T>>(),
                          "portable::reverse_image<T> requires an admitted wire type.");
            constexpr const char* who = "portable::reverse_image";
            std::byte* const b = image.data();
            if (image.size() < XWIRE_PAYLOAD_BEGIN)
                return reverse_error(XErrc::truncated, std::string(who) + ": truncated image header");
            const std::uint64_t magic = load64(b, from);
            if (magic != XBufferCore::image_magic) {
                if ((magic & 0xFFFFu) == 0x4F58u && (magic >> 32) == XWIRE_PAYLOAD_BEGIN)
                    return reverse_error(XErrc::unsupported_version,
                                         std::string(who) + ": wire format is not supported; this build reads 3.0");
                return reverse_error(XErrc::bad_magic, std::string(who) + ": not an XBuffer image in this byte order (bad magic)");
            }
            if (load64(b + 8, from) != xbuffer::detail::wire_schema_hash<T>())
                return reverse_error(XErrc::schema_mismatch, std::string(who) + ": schema hash mismatch");
            if (load64(b + 16, from) != xbuffer::detail::wire_root_type_id<T>())
                return reverse_error(XErrc::root_type_mismatch, std::string(who) + ": root type mismatch");
            const std::uint32_t used = load32(b + 24, from);
            const std::uint32_t extents = load32(b + 28, from);
            const std::uint32_t free_dir = load32(b + 32, from);
            if (extents != 0)
                return reverse_error(XErrc::invalid_argument,
                                     std::string(who) + ": a sparse wire (extent table); densify it first");
            if (used <= XWIRE_PAYLOAD_BEGIN || (used & 7u) != 0 || used > XBufferCore::MAX_PAYLOAD)
                return reverse_error(XErrc::size_mismatch, std::string(who) + ": used size mismatch");
            if (used > image.size())
                return reverse_error(XErrc::size_mismatch, std::string(who) + ": image shorter than its used size");
            constexpr std::uint64_t root_block = (sizeof(T) + 7u) & ~std::uint64_t(7u);
            if (root_block > used - XWIRE_PAYLOAD_BEGIN)
                return reverse_error(XErrc::root_mismatch, std::string(who) + ": root not found");

            ReverseWalk w;
            w.base = b;
            w.used = used;
            w.from = from;
            w.claimed.assign((std::size_t(used) / 8u + 63u) / 64u, 0);
            for (std::uint32_t at : {0u, 8u, 16u}) reverse_bytes<8>(b + at);
            for (std::uint32_t at : {24u, 28u, 32u, 36u}) reverse_bytes<4>(b + at);
            bool ok = reverse_free_state(w, free_dir) &&
                      w.claim(XWIRE_PAYLOAD_BEGIN, root_block, "portable: root out of bounds") &&
                      reverse_value<T>(w, XWIRE_PAYLOAD_BEGIN);
            while (ok && !w.jobs.empty()) {
                const auto job = w.jobs.back();
                w.jobs.pop_back();
                ok = job.run(w, job.at, job.size, job.capacity);
            }
            if (!ok) return reverse_error(XErrc::invalid_payload, std::string(who) + ": " + w.why);
            return {};
        }

        // ---- A record's bytes (shared deltas) ------------------------------

        // The multi-byte values of a record of T, by offset: scalars and
        // enums of 2, 4 or 8 bytes, in arrays, nested records and XOptional
        // values. A shared delta carries container heads only through
        // container operations, so they are left out, as are spare bytes; an
        // XVariant is one plain member whose held alternative decides what
        // to reverse (SliceVariant).
        struct SliceScalar {
            std::uint32_t at;
            std::uint32_t size;
        };
        template <class T>
        constexpr void collect_slice_scalars(SliceScalar* out, std::size_t& n, std::size_t base) {
            using C = std::remove_cv_t<T>;
            if constexpr (!needs_reverse<C>()) {
                static_cast<void>(out);
                static_cast<void>(base);
            } else if constexpr (std::is_enum_v<C> || fixed_size_scalar<C>) {
                if (out) out[n] = {static_cast<std::uint32_t>(base), static_cast<std::uint32_t>(sizeof(C))};
                ++n;
            } else if constexpr (std::is_array_v<C>) {
                using E = std::remove_extent_t<C>;
                for (std::size_t i = 0; i < std::extent_v<C>; ++i) collect_slice_scalars<E>(out, n, base + i * sizeof(E));
            } else if constexpr (is_fixed_string_v<C> || is_fixed_vector_v<C> || is_fixed_flat_set_v<C> ||
                                 is_fixed_flat_map_v<C> || is_xvariant_v<C>) {
                // A head (written through container operations) or an
                // XVariant (collect_slice_variants): no scalars of its own.
                static_cast<void>(out);
                static_cast<void>(base);
            } else {
                [&]<std::size_t... I>(std::index_sequence<I...>) {
                    (collect_slice_scalars<schema::member_type_t<C, I>>(out, n, base + schema::member_t<C, I>::offset), ...);
                }(std::make_index_sequence<schema::member_count_v<C>>{});
            }
        }

        template <class T>
        void reverse_slice(char* p, std::size_t at, std::size_t len) noexcept;

        // An XVariant of a record, by offset, with the reversal of the
        // alternative it holds (the index byte at storage_size, the same in
        // either order; an empty or unknown index leaves the bytes).
        struct SliceVariant {
            std::uint32_t at;
            std::uint32_t size;
            void (*reverse)(char* p) noexcept;
        };
        template <class V, class... As>
        void reverse_held(char* p, variant_detail::list<As...>*) noexcept {
            const auto index = static_cast<std::uint8_t>(p[V::storage_size]);
            std::size_t position = 0;
            auto visit = [&]<class A>(A*) {
                if constexpr (!is_xvariant_spare_v<A>) {
                    ++position;
                    if (position == index) reverse_slice<A>(p, 0, sizeof(A));
                }
            };
            (visit(static_cast<As*>(nullptr)), ...);
        }
        template <class V>
        void reverse_variant_slice(char* p) noexcept {
            reverse_held<V>(p, static_cast<typename V::alternatives*>(nullptr));
        }
        template <class T>
        constexpr void collect_slice_variants(SliceVariant* out, std::size_t& n, std::size_t base) {
            using C = std::remove_cv_t<T>;
            if constexpr (!needs_reverse<C>() || std::is_enum_v<C> || fixed_size_scalar<C> || is_fixed_string_v<C> ||
                          is_fixed_vector_v<C> || is_fixed_flat_set_v<C> || is_fixed_flat_map_v<C>) {
                static_cast<void>(out);
                static_cast<void>(base);
            } else if constexpr (is_xvariant_v<C>) {
                if (out) out[n] = {static_cast<std::uint32_t>(base), static_cast<std::uint32_t>(sizeof(C)), &reverse_variant_slice<C>};
                ++n;
            } else if constexpr (std::is_array_v<C>) {
                using E = std::remove_extent_t<C>;
                for (std::size_t i = 0; i < std::extent_v<C>; ++i) collect_slice_variants<E>(out, n, base + i * sizeof(E));
            } else {
                [&]<std::size_t... I>(std::index_sequence<I...>) {
                    (collect_slice_variants<schema::member_type_t<C, I>>(out, n, base + schema::member_t<C, I>::offset), ...);
                }(std::make_index_sequence<schema::member_count_v<C>>{});
            }
        }
        template <class T>
        inline constexpr std::size_t slice_variant_count = [] {
            std::size_t n = 0;
            collect_slice_variants<T>(nullptr, n, 0);
            return n;
        }();
        template <class T>
        inline constexpr auto slice_variants = [] {
            std::array<SliceVariant, slice_variant_count<T>> a{};
            std::size_t n = 0;
            collect_slice_variants<T>(a.data(), n, 0);
            return a;
        }();
        template <class T>
        inline constexpr std::size_t slice_scalar_count = [] {
            std::size_t n = 0;
            collect_slice_scalars<T>(nullptr, n, 0);
            return n;
        }();
        template <class T>
        inline constexpr auto slice_scalars = [] {
            std::array<SliceScalar, slice_scalar_count<T>> a{};
            std::size_t n = 0;
            collect_slice_scalars<T>(a.data(), n, 0);
            std::sort(a.begin(), a.end(), [](const SliceScalar& x, const SliceScalar& y) { return x.at < y.at; });
            return a;
        }();

        // Bytes [at, at + len) of a record of T, at p: each multi-byte value
        // and XVariant that lies in them reversed in place (the same either
        // way).
        template <class T>
        void reverse_slice(char* p, std::size_t at, std::size_t len) noexcept {
            for (const SliceVariant& v : slice_variants<T>)
                if (v.at >= at && v.at + v.size <= at + len) v.reverse(p + (v.at - at));
            constexpr auto& scalars = slice_scalars<T>;
            if constexpr (scalars.size() != 0) {
                const SliceScalar* s = std::lower_bound(scalars.begin(), scalars.end(), at,
                                                        [](const SliceScalar& x, std::size_t a) { return x.at < a; });
                auto* const b = reinterpret_cast<std::byte*>(p);
                for (; s != scalars.end() && s->at + s->size <= at + len; ++s) {
                    std::byte* const q = b + (s->at - at);
                    switch (s->size) {
                    case 2: reverse_bytes<2>(q); break;
                    case 4: reverse_bytes<4>(q); break;
                    default: reverse_bytes<8>(q); break;
                    }
                }
            } else {
                static_cast<void>(p);
                static_cast<void>(at);
                static_cast<void>(len);
            }
        }

        // True when every multi-byte value and XVariant of T lies wholly
        // inside bytes [at, at + len) or wholly outside them: reverse_slice
        // reverses only those inside, so a cut one would go out in swapped
        // halves.
        constexpr bool slice_cuts(std::size_t v_at, std::size_t v_size, std::size_t at, std::size_t len) noexcept {
            return v_at < at + len && at < v_at + v_size && (v_at < at || v_at + v_size > at + len);
        }
        template <class T>
        constexpr bool slice_is_whole(std::size_t at, std::size_t len) noexcept {
            for (const SliceScalar& s : slice_scalars<T>)
                if (slice_cuts(s.at, s.size, at, len)) return false;
            for (const SliceVariant& v : slice_variants<T>)
                if (slice_cuts(v.at, v.size, at, len)) return false;
            return true;
        }

        inline std::span<std::byte> bytes_of(std::string& s) noexcept {
            return {reinterpret_cast<std::byte*>(s.data()), s.size()};
        }
    } // namespace detail

    // ---- Conversion ----------------------------------------------------------

    // A received little-endian dense wire of T, reversed in place to host
    // order (nothing on a little-endian host). Then receive it with the core
    // (XReceiver::reload / load / view, XBuffer<T>::try_load). A sparse wire
    // (an extent table) is refused: densify() it first, or use try_load.
    template <class T>
    [[nodiscard]] XStatus to_host(std::span<std::byte> wire) {
        if constexpr (host_is_wire_order) {
            static_cast<void>(wire);
            return {};
        } else {
            return detail::reverse_image<T>(wire, std::endian::little);
        }
    }

    // An image of T in host order (a core save's dense or compact output),
    // reversed in place to the little-endian wire (nothing on a
    // little-endian host).
    template <class T>
    [[nodiscard]] XStatus to_wire(std::span<std::byte> image) {
        if constexpr (host_is_wire_order) {
            static_cast<void>(image);
            return {};
        } else {
            return detail::reverse_image<T>(image, std::endian::big);
        }
    }

    template <class T>
    [[nodiscard]] XStatus to_wire(std::string& image) {
        return to_wire<T>(detail::bytes_of(image));
    }

    // A wire (dense or sparse, little-endian) as a dense image: the gaps of
    // a sparse wire written as zeros and its extent count 0. Checks the
    // framing a core load checks before it reads the image (magic and
    // version, header size, used size, the extent table and the length); it
    // reads the header in little-endian on every host.
    inline XResult<std::vector<std::byte>> densify(std::span<const std::byte> wire) {
        constexpr const char* who = "portable::densify";
        const std::byte* const b = wire.data();
        if (wire.size() < XWIRE_PAYLOAD_BEGIN)
            return detail::reverse_error(XErrc::truncated, std::string(who) + ": truncated wire header");
        const std::uint64_t magic = detail::load64(b, std::endian::little);
        if (magic != XBufferCore::image_magic)
            return detail::reverse_error((magic & 0xFFFFu) == 0x4F58u ? XErrc::unsupported_version : XErrc::bad_magic,
                                         std::string(who) + ": not an XBuffer 3.0 wire");
        const std::uint32_t used = detail::load32(b + 24, std::endian::little);
        const std::uint32_t count = detail::load32(b + 28, std::endian::little);
        if (used <= XWIRE_PAYLOAD_BEGIN || (used & 7u) != 0 || used > XBufferCore::MAX_PAYLOAD)
            return detail::reverse_error(XErrc::size_mismatch, std::string(who) + ": used size mismatch");
        if (count == 0) {
            if (wire.size() != used)
                return detail::reverse_error(XErrc::size_mismatch, std::string(who) + ": used size mismatch");
            return std::vector<std::byte>(wire.begin(), wire.end());
        }
        if (count > (wire.size() - XWIRE_PAYLOAD_BEGIN) / 8u)
            return detail::reverse_error(XErrc::invalid_extent_table, std::string(who) + ": invalid extent table");
        // The same rules as the core's parse_extent_table: ascending,
        // disjoint, nonempty 8-byte multiples, the first at 40, inside the
        // image, at least one gap.
        std::uint64_t end = 0, stored = 0;
        bool gap = false;
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t off = detail::load32(b + XWIRE_PAYLOAD_BEGIN + 8u * i, std::endian::little);
            const std::uint32_t len = detail::load32(b + XWIRE_PAYLOAD_BEGIN + 8u * i + 4u, std::endian::little);
            if (len == 0 || (off & 7u) != 0 || (len & 7u) != 0 || (i == 0 ? off != XWIRE_PAYLOAD_BEGIN : off <= end) ||
                std::uint64_t(off) + len > used)
                return detail::reverse_error(XErrc::invalid_extent_table, std::string(who) + ": invalid extent table");
            if (i != 0) gap = true;
            end = std::uint64_t(off) + len;
            stored += len;
        }
        if (end < used) gap = true;
        if (!gap)
            return detail::reverse_error(XErrc::invalid_extent_table, std::string(who) + ": invalid extent table");
        if (wire.size() != XWIRE_PAYLOAD_BEGIN + 8u * std::uint64_t(count) + stored)
            return detail::reverse_error(XErrc::size_mismatch, std::string(who) + ": wire length mismatch");
        std::vector<std::byte> image(used);
        std::memcpy(image.data(), b, XWIRE_PAYLOAD_BEGIN);
        detail::store32(image.data() + 28, 0, std::endian::little);
        const std::byte* src = b + XWIRE_PAYLOAD_BEGIN + 8u * std::size_t(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t off = detail::load32(b + XWIRE_PAYLOAD_BEGIN + 8u * i, std::endian::little);
            const std::uint32_t len = detail::load32(b + XWIRE_PAYLOAD_BEGIN + 8u * i + 4u, std::endian::little);
            std::memcpy(image.data() + off, src, len);
            src += len;
        }
        return image;
    }

    // ---- Receive and send ----------------------------------------------------

    // XBuffer<T>::try_load of a little-endian wire (dense or sparse) on any
    // host. On a big-endian host the wire is copied, densified and reversed
    // first.
    template <class T>
    [[nodiscard]] XResult<XBuffer<T>> try_load(std::span<const std::byte> wire,
                                              std::optional<XUntypedBuffer::MaximumCapacity> cap = std::nullopt) {
        if constexpr (host_is_wire_order) {
            return XBuffer<T>::try_load(wire, cap);
        } else {
            auto image = densify(wire);
            if (!image) return std::move(image).error();
            if (XStatus s = to_host<T>(*image); !s) return std::move(s).error();
            return XBuffer<T>::try_load(std::span<const std::byte>(*image), cap);
        }
    }

    template <class T>
    [[nodiscard]] XResult<XBuffer<T>> try_load(std::string_view wire,
                                              std::optional<XUntypedBuffer::MaximumCapacity> cap = std::nullopt) {
        return try_load<T>(std::span<const std::byte>(reinterpret_cast<const std::byte*>(wire.data()), wire.size()),
                           cap);
    }

    // buffer.try_save_verified_into(out, options), then out to little-endian.
    // On a big-endian host the core emits dense or compact (free-run
    // emission is refused there).
    template <class T>
    [[nodiscard]] XStatus try_save_verified_into(XBuffer<T>& buffer, std::string& out, XSaveOptions options = {}) {
        XStatus s = buffer.try_save_verified_into(out, options);
        if constexpr (host_is_wire_order) {
            return s;
        } else {
            if (!s) return s;
            return to_wire<T>(out);
        }
    }

    template <class T>
    [[nodiscard]] XResult<std::string> try_save_verified(XBuffer<T>& buffer, XSaveOptions options = {}) {
        std::string out;
        if (XStatus s = try_save_verified_into(buffer, out, options); !s) return std::move(s).error();
        return out;
    }

    // buffer.try_save_compact_into(out, options), then out to little-endian.
    template <class T>
    [[nodiscard]] XStatus try_save_compact_into(XBuffer<T>& buffer, std::string& out, XCompactOptions options = {}) {
        XStatus s = buffer.try_save_compact_into(out, options);
        if constexpr (host_is_wire_order) {
            return s;
        } else {
            if (!s) return s;
            return to_wire<T>(out);
        }
    }

    template <class T>
    [[nodiscard]] XResult<std::string> try_save_compact(XBuffer<T>& buffer, XCompactOptions options = {}) {
        std::string out;
        if (XStatus s = try_save_compact_into(buffer, out, options); !s) return std::move(s).error();
        return out;
    }

    // ---- Handshake -----------------------------------------------------------

    // peek_wire_fingerprint of a little-endian wire on any host.
    inline XWirePeek peek_wire_fingerprint(std::span<const std::byte> wire) noexcept {
        if constexpr (host_is_wire_order) {
            return xbuffer::peek_wire_fingerprint(wire);
        } else {
            XWirePeek out;
            const std::byte* const b = wire.data();
            if (wire.size() < 4 || b[0] != std::byte{'X'} || b[1] != std::byte{'O'}) {
                out.status = XPeekStatus::bad_magic;
                return out;
            }
            if (std::to_integer<std::uint8_t>(b[2]) != XWIRE_FORMAT_MAJOR ||
                std::to_integer<std::uint8_t>(b[3]) != XWIRE_FORMAT_MINOR) {
                out.status = XPeekStatus::unsupported_version;
                return out;
            }
            if (wire.size() < XWIRE_PAYLOAD_BEGIN) {
                out.status = XPeekStatus::truncated;
                return out;
            }
            if (detail::load32(b + 4, std::endian::little) != XWIRE_PAYLOAD_BEGIN) {
                out.status = XPeekStatus::unsupported_flags;
                return out;
            }
            out.status = XPeekStatus::ok;
            out.fingerprint = {detail::load64(b + 16, std::endian::little), detail::load64(b + 8, std::endian::little)};
            return out;
        }
    }

    inline XWirePeek peek_wire_fingerprint(std::string_view wire) noexcept {
        return peek_wire_fingerprint(
            std::span<const std::byte>(reinterpret_cast<const std::byte*>(wire.data()), wire.size()));
    }

    namespace detail {
        // A copy of a handshake message in host order, or nullopt when it
        // is too large or does not convert (the core then rejects the
        // original bytes with its own message).
        template <class Message>
        std::optional<std::vector<std::byte>> message_to_host(std::span<const std::byte> wire) {
            if (wire.size() > XSCHEMA_HELLO_MAX_BYTES) return std::nullopt;
            auto image = densify(wire);
            if (!image) return std::nullopt;
            if (!to_host<Message>(*image)) return std::nullopt;
            return std::move(*image);
        }
    } // namespace detail

    // make_schema_hello<Roots...>, as a little-endian wire.
    template <typename... Roots>
    std::string make_schema_hello(std::string_view label, XSchemaRole role) {
        std::string hello = xbuffer::make_schema_hello<Roots...>(label, role);
        if constexpr (!host_is_wire_order) static_cast<void>(to_wire<XSchemaHello>(hello));
        return hello;
    }

    // accept_schema_hello<Roots...> of a little-endian hello; ack_out is
    // little-endian.
    template <typename... Roots>
    XSchemaHelloResult accept_schema_hello(std::span<const std::byte> hello, std::string& ack_out,
                                           std::string_view label = {}) {
        if constexpr (host_is_wire_order) {
            return xbuffer::accept_schema_hello<Roots...>(hello, ack_out, label);
        } else {
            auto host = detail::message_to_host<XSchemaHello>(hello);
            XSchemaHelloResult r = host ? xbuffer::accept_schema_hello<Roots...>(std::span<const std::byte>(*host),
                                                                                 ack_out, label)
                                        : xbuffer::accept_schema_hello<Roots...>(hello, ack_out, label);
            if (!ack_out.empty() && !to_wire<XSchemaHelloAck>(ack_out)) ack_out.clear();
            return r;
        }
    }

    template <typename... Roots>
    XSchemaHelloResult accept_schema_hello(std::string_view hello, std::string& ack_out, std::string_view label = {}) {
        return accept_schema_hello<Roots...>(
            std::span<const std::byte>(reinterpret_cast<const std::byte*>(hello.data()), hello.size()), ack_out, label);
    }

    // read_schema_ack<Roots...> of a little-endian ack.
    template <typename... Roots>
    XSchemaAckResult read_schema_ack(std::span<const std::byte> ack) {
        if constexpr (host_is_wire_order) {
            return xbuffer::read_schema_ack<Roots...>(ack);
        } else {
            auto host = detail::message_to_host<XSchemaHelloAck>(ack);
            return host ? xbuffer::read_schema_ack<Roots...>(std::span<const std::byte>(*host))
                        : xbuffer::read_schema_ack<Roots...>(ack);
        }
    }

    template <typename... Roots>
    XSchemaAckResult read_schema_ack(std::string_view ack) {
        return read_schema_ack<Roots...>(
            std::span<const std::byte>(reinterpret_cast<const std::byte*>(ack.data()), ack.size()));
    }

} // namespace xbuffer::portable

namespace xbuffer::detail {

    // The conversions delta sync, shared deltas and the publisher make on a
    // big-endian host (declared by the core, xbuffer_delta.hpp): a whole
    // image of T to little-endian and back (the image checked as
    // portable::to_host checks a wire), and a slice of a record's bytes.
    template <class T>
    struct portable_codec {
        static XStatus to_wire(std::span<std::byte> image) { return portable::to_wire<T>(image); }
        static XStatus to_host(std::span<std::byte> image) { return portable::to_host<T>(image); }
        static void reverse_slice(char* p, std::size_t at, std::size_t len) noexcept {
            portable::detail::reverse_slice<T>(p, at, len);
        }
        static constexpr bool slice_is_whole(std::size_t at, std::size_t len) noexcept {
            return portable::detail::slice_is_whole<T>(at, len);
        }
    };

} // namespace xbuffer::detail
