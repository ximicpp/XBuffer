#ifndef XBUFFER_DELTA_CHANGES_HPP
#define XBUFFER_DELTA_CHANGES_HPP

// XDeltaChanges (experimental; not included by xbuffer.hpp): which elements
// and fields the delta a receiver just applied changed, read from the delta's
// own bytes (docs/DELTA_SYNC.md section 8).

#include "../xbuffer.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <type_traits>
#include <utility>

namespace xbuffer {
    namespace detail {
        // n zeros of a trivial type; false when there is no memory. One moved
        // from is empty.
        template <typename V>
        class DeltaRoom {
        public:
            DeltaRoom() = default;
            DeltaRoom(DeltaRoom&& other) noexcept
                : at_(std::move(other.at_)), size_(std::exchange(other.size_, 0)) {}
            DeltaRoom& operator=(DeltaRoom&& other) noexcept {
                at_ = std::move(other.at_);
                size_ = std::exchange(other.size_, 0);
                return *this;
            }
            bool make(std::size_t n) noexcept {
                std::unique_ptr<V[]> fresh(new (std::nothrow) V[n]{});
                if (!fresh) return false;
                at_ = std::move(fresh);
                size_ = n;
                return true;
            }
            V* data() const noexcept { return at_.get(); }
            std::size_t size() const noexcept { return size_; }

        private:
            std::unique_ptr<V[]> at_;
            std::size_t size_ = 0;
        };

        // A mark per image byte: the delta wrote it, or what lies there now
        // was elsewhere or nowhere before the delta. Offsets are image offsets.
        class DeltaMarks {
        public:
            enum class Taken : std::uint8_t { refused, key, parts };

            // Marks what `delta` writes, when it is the one that made version
            // `version` of `stream`, an image of `used` bytes. A key delta
            // writes everything: no marks. The checks are DeltaAccess::parse's:
            // nothing outside the delta is read, nothing outside the image is
            // marked. Refused: no marks.
            XBUFFER_DETAIL_NOINLINE Taken take(std::span<const std::byte> delta, std::uint64_t stream,
                                               std::uint32_t version, std::size_t used) noexcept {
                clear();
                const auto* q = reinterpret_cast<const unsigned char*>(delta.data());
                const auto* const end = q + delta.size();
                if (delta.size() < XDELTA_HEADER_FIXED || q[0] != 'X' || q[1] != 'D' ||
                    q[2] != ((XDELTA_FORMAT_MAJOR << 4) | XDELTA_FORMAT_MINOR))
                    return Taken::refused;
                const std::uint32_t flags = q[3];
                const bool key = (flags & XDELTA_FLAG_KEY) != 0, runs = (flags & XDELTA_FLAG_RUNS) != 0;
                const bool extent = (flags & XDELTA_FLAG_EXTENT) != 0;
                if ((flags & ~XDELTA_FLAGS_KNOWN) != 0 || (key && (runs || !extent))) return Taken::refused;
                if (version == 0 || delta_load_le<std::uint64_t>(q + 4) != stream) return Taken::refused;
                q += XDELTA_HEADER_FIXED;
                std::uint32_t made = 0, words = 0, blocks = 0;
                if (runs) {
                    if (end - q < 4) return Taken::refused;
                    made = delta_load_le<std::uint32_t>(q);
                    q += 4;
                } else if (!delta_get_varint(q, end, made)) {
                    return Taken::refused;
                }
                if (made != version || (extent && !delta_get_varint(q, end, words)) ||
                    (extent && XWIRE_PAYLOAD_BEGIN + std::uint64_t(words) * 8u != used) ||
                    (!runs && !delta_get_varint(q, end, blocks)))
                    return Taken::refused;
                if (key) return Taken::key;
                if ((flags & XDELTA_FLAG_DIGEST) != 0) {
                    if (end - q < 8) return Taken::refused;
                    q += 8;
                }
                if (!cover(used)) return Taken::refused;
                if (runs ? !take_runs(q, end) : !take_blocks(q, end, blocks)) {
                    clear();
                    return Taken::refused;
                }
                return Taken::parts;
            }

            void clear() noexcept {
                for (std::size_t w = 0; w * 4096u < used_ && w * 64u < masks_.size(); ++w) {
                    for (std::uint64_t left = blocks_.data()[w]; left != 0; left &= left - 1)
                        masks_.data()[w * 64u + unsigned(std::countr_zero(left))] = 0;
                    blocks_.data()[w] = 0;
                }
            }

            // No marks, of no image.
            void reset() noexcept {
                clear();
                used_ = 0;
            }
            // Those of an image of `used` bytes that did not change. False: no memory.
            bool start(std::size_t used) noexcept {
                clear();
                return cover(used);
            }
            // The marks of `other` too. False: no memory, and nothing was added.
            bool add(const DeltaMarks& other) noexcept {
                if (other.used_ > masks_.size() * delta_block) {
                    DeltaMarks larger;
                    if (!larger.cover(other.used_)) return false;
                    (void)larger.add(*this);
                    *this = std::move(larger);
                }
                used_ = (std::max)(used_, other.used_);
                other.for_each_block(other.used_, [&](std::size_t b, std::size_t) { add(b, other.masks_.data()[b]); });
                return true;
            }

            // The bytes [at, at + bytes) lie in the image.
            bool holds(std::size_t at, std::size_t bytes) const noexcept {
                return masks_.size() != 0 && bytes <= used_ && at <= used_ - bytes;
            }
            void mark(std::size_t at, std::size_t bytes) noexcept {
                if (bytes == 0 || !holds(at, bytes)) return;
                const std::size_t first = at / delta_block, last = (at + bytes - 1u) / delta_block;
                const std::uint64_t from = ~std::uint64_t(0) << (at % delta_block);
                const std::uint64_t to = ~std::uint64_t(0) >> (63u - (at + bytes - 1u) % delta_block);
                if (first == last) return add(first, from & to);
                add(first, from);
                for (std::size_t b = first + 1u; b < last; ++b) add(b, ~std::uint64_t(0));
                add(last, to);
            }
            // Bytes [0, end) of the image, `before` as they were (with room to a
            // whole block): the marks of those that did not change go.
            void keep_changed(const char* before, const char* now, std::size_t end) noexcept {
                for_each_block(end, [&](std::size_t b, std::size_t bytes) {
                    const std::size_t at = b * delta_block;
                    char block[delta_block];
                    std::memcpy(block, before + at, delta_block);
                    std::memcpy(block, now + at, bytes);
                    std::uint64_t& mask = masks_.data()[b];
                    if (bytes == delta_block) mask &= delta_block_mask(before + at, block);
                    else mask &= delta_block_mask(before + at, block) | ~std::uint64_t(0) << bytes;
                    if (mask == 0) blocks_.data()[b / 64u] &= ~(std::uint64_t(1) << (b % 64u));
                });
            }
            // The marked blocks of [0, end), copied.
            void copy_marked(char* to, const char* now, std::size_t end) const noexcept {
                for_each_block(end, [&](std::size_t b, std::size_t bytes) {
                    std::memcpy(to + b * delta_block, now + b * delta_block, bytes);
                });
            }

            // The first marked byte in [at, end), or end. (In the image.)
            XBUFFER_DETAIL_INLINE std::size_t next(std::size_t at, std::size_t end) const noexcept {
                if (at >= end) return end;
                const std::size_t b = at / delta_block;
                if (const std::uint64_t mask = masks_.data()[b] >> (at % delta_block)) {
                    at += unsigned(std::countr_zero(mask));
                    return at < end ? at : end;
                }
                return next_block(b + 1u, end);
            }
            // Whether one of [at, at + bytes), at least one byte, is marked.
            XBUFFER_DETAIL_INLINE bool any(std::size_t at, std::size_t bytes) const noexcept {
                return next(at, at + bytes) != at + bytes;
            }
            const std::uint64_t* masks() const noexcept { return masks_.data(); }
            std::size_t used() const noexcept { return used_; }
            // f(i) for each of n elements of Size bytes from `first` on that
            // has a marked byte, ascending. f may mark more of element i, and
            // bytes that are in none of the elements.
            template <std::size_t Size, typename F>
            XBUFFER_DETAIL_INLINE void each(std::size_t first, std::size_t n, F&& f) const {
                if (n == 0) return;
                const std::size_t end = first + n * Size;
                const std::size_t begin_block = first / delta_block, last_block = (end - 1u) / delta_block;
                std::size_t told = first;  // the end of the last element told
                for (std::size_t w = begin_block / 64u; w <= last_block / 64u; ++w) {
                    std::uint64_t left = blocks_.data()[w];
                    if (w == begin_block / 64u) left &= ~std::uint64_t(0) << (begin_block % 64u);
                    if (w == last_block / 64u) left &= ~std::uint64_t(0) >> (63u - last_block % 64u);
                    for (; left != 0; left &= left - 1) {
                        const std::size_t b = w * 64u + unsigned(std::countr_zero(left)), at = b * delta_block;
                        std::uint64_t mask = masks_.data()[b];
                        if (b == begin_block) mask &= ~std::uint64_t(0) << (first % delta_block);
                        if (b == last_block) mask &= ~std::uint64_t(0) >> (63u - (end - 1u) % delta_block);
                        // Nothing here waits for the block before (but a
                        // branch, on `told`): the loop's speed rests on it.
                        while (mask != 0) {
                            const std::size_t i = (at + unsigned(std::countr_zero(mask)) - first) / Size;
                            const std::size_t past = first + (i + 1u) * Size;
                            if (past > told) {
                                f(i);
                                told = past;
                            }
                            mask = past - at < delta_block ? mask & ~std::uint64_t(0) << (past - at) : 0u;
                        }
                    }
                }
            }

        private:
            // f(b, bytes) for each block of [0, end) with a mark; bytes: how many of its bytes lie before end.
            template <typename F>
            void for_each_block(std::size_t end, F&& f) const noexcept {
                for (std::size_t w = 0; w * 4096u < end; ++w)
                    for (std::uint64_t left = blocks_.data()[w]; left != 0; left &= left - 1) {
                        const std::size_t b = w * 64u + unsigned(std::countr_zero(left));
                        if (b * delta_block >= end) return;
                        f(b, (std::min)(delta_block, end - b * delta_block));
                    }
            }
            XBUFFER_DETAIL_INLINE std::size_t next_block(std::size_t b, std::size_t end) const noexcept {
                if (b * delta_block >= end) return end;
                std::size_t w = b / 64u;
                std::uint64_t left = blocks_.data()[w] >> (b % 64u) << (b % 64u);
                while (left == 0)
                    if (++w * 4096u >= end) return end;
                    else left = blocks_.data()[w];
                b = w * 64u + unsigned(std::countr_zero(left));
                const std::size_t at = b * delta_block + unsigned(std::countr_zero(masks_.data()[b]));
                return at < end ? at : end;
            }
            XBUFFER_DETAIL_INLINE void add(std::size_t b, std::uint64_t mask) noexcept {
                masks_.data()[b] |= mask;
                blocks_.data()[b / 64u] |= std::uint64_t(1) << (b % 64u);
            }
            // Room for an image of `used` bytes. (No marks now.)
            bool cover(std::size_t used) noexcept {
                if (used > masks_.size() * delta_block) {
                    const std::size_t words = (used + used / 4u) / 4096u + 1u;
                    if (!blocks_.make(words) || !masks_.make(words * 64u)) {
                        masks_ = {};
                        return false;
                    }
                }
                used_ = used;
                return true;
            }
            // A big-endian host marks the whole 8-byte words of what the delta
            // wrote: the little-endian bytes it names lie elsewhere in them.
            bool take_runs(const unsigned char* q, const unsigned char* end) noexcept {
                std::uint64_t at = XDELTA_IMAGE_BEGIN;
                while (q != end) {
                    std::uint32_t gap = 0, bytes = 0;
                    if (!delta_get_varint(q, end, gap) || !delta_get_varint(q, end, bytes)) return false;
                    at += gap;
                    if (bytes == 0 || at + bytes > used_ || std::size_t(end - q) < bytes) return false;
                    if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) {
                        const std::size_t from = static_cast<std::size_t>(at) / 8u * 8u;
                        mark(from, (std::min)((static_cast<std::size_t>(at) + bytes + 7u) / 8u * 8u, used_) - from);
                    } else {
                        mark(static_cast<std::size_t>(at), bytes);
                    }
                    at += bytes;
                    q += bytes;
                }
                return true;
            }
            bool take_blocks(const unsigned char* q, const unsigned char* end, std::uint32_t count) noexcept {
                const bool shuffle = delta_shuffle_supported();
                const std::uint64_t last = (used_ - 1u) / delta_block;
                for (std::uint64_t b = 0; count != 0; --count, ++b) {
                    std::uint32_t skip = 0;
                    if (!delta_get_varint(q, end, skip) || q == end) return false;
                    b += skip;
                    if (b > last) return false;
                    const unsigned selector = *q++;
                    std::uint64_t mask = ~std::uint64_t(0);
                    std::size_t bytes = delta_block;
                    if (selector != 0) {
                        const std::size_t present = delta_shuffle.count[selector];
                        if (std::size_t(end - q) < present) return false;
                        bool nonzero = true;
                        if (shuffle && end - q >= 8) {
                            nonzero = delta_expand_mask_shuffle(q, selector, mask, bytes);
                            q += present;
                        } else {
                            mask = 0;
                            for (unsigned s = selector; s != 0; s &= s - 1) {
                                nonzero &= *q != 0;
                                mask |= std::uint64_t(*q++) << (8 * std::countr_zero(s));
                            }
                            bytes = delta_popcount(mask);
                        }
                        if (!nonzero) return false;
                    }
                    if (std::size_t(end - q) < bytes ||
                        (b == 0 && unsigned(std::countr_zero(mask)) < XDELTA_IMAGE_BEGIN) ||
                        (b == last && unsigned(std::countl_zero(mask)) < 63u - (used_ - 1u) % delta_block))
                        return false;
                    if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) mask = delta_word_bytes.of[delta_byte_flags(mask)];
                    add(static_cast<std::size_t>(b), mask);
                    q += bytes;
                }
                return q == end;
            }

            DeltaRoom<std::uint64_t> masks_;   // per 64-byte block of the image: its marked bytes
            DeltaRoom<std::uint64_t> blocks_;  // per block a bit: its mask is not zero
            std::size_t used_ = 0;
        };

        template <typename T>
        inline constexpr bool is_delta_container_v = is_fixed_vector_v<T> || is_fixed_flat_set_v<T> || is_fixed_flat_map_v<T>;

        // Whether Of<U>::value for a T itself or for a U in its own bytes (not
        // in the blocks its containers own).
        template <typename T, template <typename> class Of>
        consteval bool delta_holds() {
            using U = std::remove_cv_t<T>;
            if constexpr (Of<U>::value) {
                return true;
            } else if constexpr (std::is_array_v<U>) {
                return delta_holds<std::remove_extent_t<U>, Of>();
            } else if constexpr (!std::is_class_v<U> || is_fixed_string_v<U> || is_delta_container_v<U> || is_xvariant_v<U>) {
                return false;
            } else {
                return []<std::size_t... Bs, std::size_t... Ms>(std::index_sequence<Bs...>, std::index_sequence<Ms...>) {
                    return (delta_holds<schema::base_t<U, Bs>, Of>() || ...) ||
                           (delta_holds<typename schema::member_t<U, Ms>::type, Of>() || ...);
                }(std::make_index_sequence<schema::base_count_v<U>>{}, std::make_index_sequence<schema::member_count_v<U>>{});
            }
        }
        template <typename T>
        struct is_delta_owner : std::bool_constant<is_fixed_string_v<T> || is_delta_container_v<T>> {};
        // T owns blocks outside its own bytes.
        template <typename T>
        inline constexpr bool delta_owns_v = delta_holds<T, is_delta_owner>();
        // T holds values that may be new though none of their bytes changed:
        // the elements of a container, what an XOptional or an XVariant holds.
        template <typename T>
        struct is_delta_holder
            : std::bool_constant<is_delta_container_v<T> || is_xoptional_v<T> || is_xvariant_v<T>> {};
        template <typename T>
        inline constexpr bool delta_holds_v = delta_holds<T, is_delta_holder>();

        // Adds the marks a delta's bytes do not give, so that the marks of an
        // object's own bytes then answer for all it reaches.
        //
        // Down: a container that is in another block than before, and an
        // element past the old size, may find there the very bytes they have
        // now (left by an earlier content), and then the delta does not carry
        // them; the same for a value in an XOptional that had none, or in an
        // XVariant that held another type. All of these are marked with every
        // block they own. The walk starts at the root and follows what stayed
        // in place: there the marks of a head's own bytes say whether it
        // changed.
        // Up: a string or a container with a mark in a block it owns gets one
        // in its head (after the head was looked at), which lies in the block
        // of the element that holds it, and so on up to the root.
        struct DeltaMarkWalk {
            DeltaMarks& marks;
            const char* image;
            const char* before;  // the image's bytes [0, root_end) before the delta
            std::size_t root_end;
            bool deep = true;    // a block that an element owns may have marks

            template <typename T>
            void root(const T& object) noexcept {
                deep = marked_below(object);
                (void)walk(object);
            }

        private:
            std::size_t offset(const void* p) const noexcept {
                return static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(image));
            }
            template <typename E>
            const E* data(const XVectorCore<E>& v) const noexcept { return delta_heap_data<E>(v.data_delta); }

            // `value` is where it was before the delta. True when a block it
            // owns has a mark now.
            template <typename T>
            bool walk(const T& value) const noexcept {
                if constexpr (!delta_owns_v<T> && !delta_holds_v<T>) {
                    return false;
                } else if constexpr (is_fixed_string_v<T>) {
                    return within(value);
                } else if constexpr (is_delta_container_v<T>) {
                    return walk_elements(static_cast<const XVectorCore<typename T::value_type>&>(value)) && told(value);
                } else if constexpr (is_xoptional_v<T>) {
                    if (marks.any(offset(value.head_), 1)) return mark(value);
                    return walk(value.value_);
                } else if constexpr (is_xvariant_v<T>) {
                    if (marks.any(offset(value.bytes_ + T::storage_size), 1)) return mark(value);
                    (void)value.visit([&](const auto& held) { (void)walk(held); });
                    return false;
                } else {
                    bool any = false;
                    parts([&](const auto& part) { any |= walk(part); }, value);
                    return any;
                }
            }
            // walk() of a value whose own bytes have no marks.
            template <typename T>
            bool within(const T& value) const noexcept {
                if constexpr (!delta_owns_v<T>) {
                    return false;
                } else if constexpr (is_fixed_string_v<T>) {
                    const auto& s = static_cast<const XString&>(value);
                    return !s.is_inline() && s.size_ != 0 && marks.any(offset(delta_heap_data<char>(s.data_delta)), s.size_) &&
                           told(value);
                } else if constexpr (is_delta_container_v<T>) {
                    const auto& v = static_cast<const XVectorCore<typename T::value_type>&>(value);
                    return v.size_ != 0 && walk_kept(v, v.size_) && told(value);
                } else {
                    bool any = false;
                    parts([&](const auto& part) { any |= within(part); }, value);
                    return any;
                }
            }
            // Not 0 where within() is true, and nearly always 0 where it is
            // false, in a quarter of the instructions: the marks of the whole
            // 64-byte blocks that value's blocks lie in, or'ed.
            struct Glance {
                const std::uint64_t* masks;
                const char* image;
                const DeltaMarks& marks;

                XBUFFER_DETAIL_INLINE std::uint64_t block(const char* p, std::size_t bytes) const noexcept {
                    // (No bytes: a look at a neighbor.)
                    const std::size_t at = static_cast<std::size_t>(p - image);
                    const std::size_t first = at / delta_block, last = (at + bytes - 1u) / delta_block;
                    if (last - first > 1u) [[unlikely]] return large(at, bytes);
                    return masks[first] | masks[last];
                }
                XBUFFER_DETAIL_NOINLINE std::uint64_t large(std::size_t at, std::size_t bytes) const noexcept {
                    return bytes != 0 && marks.any(at, bytes);
                }
                template <typename T>
                XBUFFER_DETAIL_INLINE std::uint64_t operator()(const T& value) const noexcept {
                    if constexpr (!delta_owns_v<T>) {
                        return 0;
                    } else if constexpr (is_fixed_string_v<T>) {
                        const auto& s = static_cast<const XString&>(value);
                        return s.is_inline() ? 0u : block(reinterpret_cast<const char*>(&s.data_delta) + s.data_delta, s.size_);
                    } else if constexpr (is_delta_container_v<T>) {
                        using E = typename T::value_type;
                        const auto& v = static_cast<const XVectorCore<E>&>(value);
                        const char* const elements = reinterpret_cast<const char*>(&v.data_delta) + v.data_delta;
                        const std::size_t bytes = std::size_t(v.size_) * sizeof(E);
                        std::uint64_t all = block(elements, bytes);
                        if constexpr (delta_owns_v<E>)
                            for (const char *e = elements, *end = elements + bytes; e != end; e += sizeof(E))
                                all |= (*this)(*reinterpret_cast<const E*>(e));
                        return all;
                    } else if constexpr (std::is_array_v<T>) {
                        std::uint64_t all = 0;
                        for (const auto& element : value) all |= (*this)(element);
                        return all;
                    } else {
                        return parts(value, std::make_index_sequence<schema::base_count_v<T>>{},
                                     std::make_index_sequence<schema::member_count_v<T>>{});
                    }
                }
                template <typename T, std::size_t... Bs, std::size_t... Ms>
                XBUFFER_DETAIL_INLINE std::uint64_t parts(const T& value, std::index_sequence<Bs...>,
                                                          std::index_sequence<Ms...>) const noexcept {
                    return (std::uint64_t(0) | ... | (*this)(static_cast<const schema::base_t<T, Bs>&>(value))) |
                           (std::uint64_t(0) | ... | (*this)(schema::member_t<T, Ms>::get(value)));
                }
            };
            template <typename T>
            bool told(const T& value) const noexcept {
                marks.mark(offset(&value), 1);
                return true;
            }
            // True when an element has a mark now.
            template <typename E>
            bool walk_elements(const XVectorCore<E>& v) const noexcept {
                const std::uint32_t n = v.size_;
                if (n == 0) return false;
                const std::uint32_t kept = marks.any(offset(&v.data_delta), sizeof(v.data_delta)) ? 0u
                                           : marks.any(offset(&v.size_), sizeof(v.size_))         ? size_before(v)
                                                                                                  : n;
                if (kept < n) mark_elements(v, kept);
                return (kept != 0 && walk_kept(v, kept)) || kept < n;
            }
            // The same for the first n (not 0) elements, which are where they were.
            template <typename E>
            bool walk_kept(const XVectorCore<E>& v, std::uint32_t n) const noexcept {
                const E* const elements = data(v);
                const std::size_t first = offset(elements), end = first + std::size_t(n) * sizeof(E);
                bool any = false;
                if (delta_owns_v<E> && deep) {
                    const Glance glance{marks.masks(), image, marks};
                    std::size_t past = first, at = marks.next(first, end);
                    for (std::uint32_t i = 0; i < n; ++i) {
                        past += sizeof(E);
                        if (at < past) {
                            (void)walk(elements[i]);
                            any = true;
                            at = marks.next(past, end);
                        } else if (glance(elements[i]) != 0) {
                            any |= within(elements[i]);
                        }
                    }
                    return any;
                }
                if constexpr (delta_holds_v<E>)
                    marks.each<sizeof(E)>(first, n, [&](std::size_t i) {
                        (void)walk(elements[i]);
                        any = true;
                    });
                else any = marks.any(first, end - first);
                return any;
            }
            // The least size (at most today's) the container may have had.
            template <typename E>
            std::uint32_t size_before(const XVectorCore<E>& v) const noexcept {
                const std::size_t at = offset(&v.size_);
                std::uint32_t n = v.size_;
                if (at + sizeof(n) <= root_end) {
                    std::uint32_t was;
                    std::memcpy(&was, before + at, sizeof(was));
                    return (std::min)(was, n);
                }
                if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) return 0;
                // An unmarked byte is as it was, a marked one was at least 0.
                for (std::size_t k = 0; k < sizeof(n); ++k)
                    if (marks.any(at + k, 1)) n &= ~(std::uint32_t(0xFF) << (8 * k));
                return n;
            }

            // Marks a value and every block it owns.
            template <typename T>
            bool mark(const T& value) const noexcept {
                marks.mark(offset(&value), sizeof(T));
                mark_owned(value);
                return true;
            }
            template <typename E>
            void mark_elements(const XVectorCore<E>& v, std::uint32_t from) const noexcept {
                const std::uint32_t n = v.size_;
                if (from >= n) return;
                const E* const elements = data(v);
                marks.mark(offset(elements + from), std::size_t(n - from) * sizeof(E));
                if constexpr (delta_owns_v<E>)
                    for (std::uint32_t i = from; i < n; ++i) mark_owned(elements[i]);
            }
            template <typename T>
            void mark_owned(const T& value) const noexcept {
                if constexpr (!delta_owns_v<T> || is_fixed_string_v<T>) {
                    // (A string is asked for as a whole: its head is marked.)
                } else if constexpr (is_delta_container_v<T>) {
                    mark_elements(static_cast<const XVectorCore<typename T::value_type>&>(value), 0);
                } else {
                    parts([&](const auto& part) { mark_owned(part); }, value);
                }
            }

            // Whether a mark lies outside the root object and the blocks that
            // it owns itself. (Not looked at to the end: true.)
            template <typename T>
            bool marked_below(const T& object) const noexcept {
                std::size_t at = root_end;
                for (int looks = 0; looks < 16; ++looks) {
                    at = marks.next(at, marks.used());
                    if (at >= marks.used()) return false;
                    at = block_end(object, at);
                    if (at == 0) return true;
                }
                return true;
            }
            // The end of the block with image byte `at`, when a string or a
            // container in value's own bytes owns it; or 0.
            template <typename T>
            std::size_t block_end(const T& value, std::size_t at) const noexcept {
                std::size_t end = 0;
                if constexpr (!delta_owns_v<T>) {
                } else if constexpr (is_fixed_string_v<T>) {
                    const auto& s = static_cast<const XString&>(value);
                    if (!s.is_inline() && s.capacity_ != 0)
                        end = end_with(at, delta_heap_data<char>(s.data_delta), std::size_t(s.capacity_) + 1u);
                } else if constexpr (is_delta_container_v<T>) {
                    using E = typename T::value_type;
                    const auto& v = static_cast<const XVectorCore<E>&>(value);
                    if (v.capacity_ != 0) end = end_with(at, data(v), std::size_t(v.capacity_) * sizeof(E));
                } else {
                    parts([&](const auto& part) { if (end == 0) end = block_end(part, at); }, value);
                }
                return end;
            }
            std::size_t end_with(std::size_t at, const void* block, std::size_t bytes) const noexcept {
                const std::size_t first = offset(block), end = first + (bytes + 7u) / 8u * 8u;  // blocks are whole words
                return at >= first && at < end ? end : 0u;
            }

            // f(part) for the elements of an array, the bases and members of a record.
            template <typename T, typename F>
            XBUFFER_DETAIL_INLINE static void parts(F&& f, const T& value) noexcept {
                if constexpr (std::is_array_v<T>)
                    for (const auto& element : value) f(element);
                else
                    [&]<std::size_t... Bs, std::size_t... Ms>(std::index_sequence<Bs...>, std::index_sequence<Ms...>) {
                        (f(static_cast<const schema::base_t<T, Bs>&>(value)), ...);
                        (f(schema::member_t<T, Ms>::get(value)), ...);
                    }(std::make_index_sequence<schema::base_count_v<T>>{},
                      std::make_index_sequence<schema::member_count_v<T>>{});
            }
        };

        // What XDeltaChanges keeps, without the types: the marks of the last
        // delta read, and the root object's bytes at the version it made.
        class DeltaChanges {
        public:
            // The delta that made cursor's version of an image of `used` bytes
            // whose root object ends at root_end. True: `known` says whether
            // the marks say what changed; then they lack those of
            // DeltaMarkWalk, and kept() has to follow it.
            bool take(const char* image, std::size_t used, std::size_t root_end, std::span<const std::byte> delta,
                      const XDeltaCursor& cursor, bool& known) noexcept {
                known = false;
                everything_ = true;
                if (used < root_end) return false;
                const DeltaMarks::Taken taken = marks_.take(delta, cursor.stream(), cursor.version(), used);
                if (taken == DeltaMarks::Taken::refused) return false;
                known = taken == DeltaMarks::Taken::parts && before_.size() == room_for(root_end) &&
                        stream_ == cursor.stream() && version_ != 0 && version_ + 1u == cursor.version();
                if (known) marks_.keep_changed(before_.data(), image, root_end);
                else if (!copy_root(image, root_end)) return false;
                image_ = image;
                root_end_ = root_end;
                stream_ = cursor.stream();
                version_ = cursor.version();
                return true;
            }
            // Nothing has changed as of now, at cursor's version. False: no memory.
            bool start(const char* image, std::size_t used, std::size_t root_end, const XDeltaCursor& cursor) noexcept {
                everything_ = true;
                if (used < root_end || !marks_.start(used) || !copy_root(image, root_end)) return false;
                image_ = image;
                root_end_ = root_end;
                stream_ = cursor.stream();
                version_ = cursor.version();
                everything_ = false;
                return true;
            }
            DeltaMarkWalk walk() noexcept { return {marks_, image_, before_.data(), root_end_}; }
            void kept() noexcept {
                marks_.copy_marked(before_.data(), image_, root_end_);
                everything_ = false;
            }

            bool everything() const noexcept { return everything_; }
            const DeltaMarks& marks() const noexcept { return marks_; }
            std::size_t offset(const void* p) const noexcept {
                return static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(image_));
            }
            // True also for bytes that are not in the image.
            bool changed(const void* p, std::size_t bytes) const noexcept {
                const std::size_t at = offset(p);
                return everything_ || !marks_.holds(at, bytes) || marks_.any(at, bytes);
            }

        private:
            static std::size_t room_for(std::size_t root_end) noexcept {
                return (root_end + delta_block - 1u) / delta_block * delta_block;
            }
            bool copy_root(const char* image, std::size_t root_end) noexcept {
                version_ = 0;
                const std::size_t room = room_for(root_end);
                if (before_.size() != room && !before_.make(room)) return false;
                std::memcpy(before_.data(), image, root_end);
                return true;
            }

            DeltaMarks marks_;
            DeltaRoom<char> before_;  // the image's bytes [0, root_end_), zeros to a whole block
            const char* image_ = nullptr;
            std::size_t root_end_ = 0;
            std::uint64_t stream_ = 0;   // the version before_ is of (0: none)
            std::uint32_t version_ = 0;
            bool everything_ = true;
        };
    } // namespace detail

    /// Which elements and fields a delta changed (experimental,
    /// docs/DELTA_SYNC.md section 8). Keep one beside each XDeltaCursor, read
    /// every delta right after it was applied, then ask:
    ///
    ///     if (rx.apply_delta(held, delta, cursor)) {
    ///         changed.read(held, delta, cursor);
    ///         held.read([&](const View& v) {
    ///             changed.each(v.units, [&](std::size_t i) { refresh(i, v.units[i]); });
    ///             if (changed.touches(v.tick)) show(v.tick);
    ///         });
    ///     }
    ///
    /// Whatever has another value than at the last read() is reported. More
    /// may be: elements that an erase or insert before them moved, and what a
    /// sender with XDeltaRecord::touches or whole_blocks sent unchanged. What
    /// was removed is not reported: compare size() with what you keep.
    /// The answers are about references into `held`, until its next delta.
    class XDeltaChanges {
    public:
        /// Reads what `delta` changed, the delta `cursor` applied last to
        /// `held`. False when it is not that delta, is damaged, or there is no
        /// memory; everything() is then true, so an ignored result misses
        /// nothing.
        template <typename T>
        bool read(const XBuffer<T>& held, XByteView delta, const XDeltaCursor& cursor) noexcept {
            XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
            const auto* const arena = held.raw().arena();
            const char* const image = reinterpret_cast<const char*>(arena);
            bool known = false;
            if (!state_.take(image, arena == nullptr ? 0u : static_cast<std::size_t>(arena->used_end),
                             XWIRE_PAYLOAD_BEGIN + sizeof(T), delta, cursor, known))
                return false;
            if (known) {
                state_.walk().root(*reinterpret_cast<const T*>(image + XWIRE_PAYLOAD_BEGIN));
                state_.kept();
            }
            return true;
        }

        /// Nothing more exact is known than that anything may have changed,
        /// and each() and touches() report all: after a key delta, after the
        /// first read() and one that skipped a version, after a read() that
        /// returned false, and before any.
        bool everything() const noexcept { return state_.everything(); }

        /// f(i) for each element of an XVector, XSet or XMap that is new or
        /// has another value, by position, ascending. The strings and
        /// containers an element owns are part of it.
        template <typename C, typename F>
        void each(const C& container, F&& f) const {
            static_assert(detail::is_delta_container_v<C>,
                          "XDeltaChanges::each(): takes an XVector, XSet or XMap, as a plain reference from read() of "
                          "the buffer; of an array or an XHashMap ask touches() of each element");
            if constexpr (detail::is_delta_container_v<C>) {
                using E = typename C::value_type;
                const auto& v = static_cast<const XVectorCore<E>&>(container);
                const std::size_t n = v.size_;
                if (n == 0) return;
                const E* const elements = detail::delta_heap_data<E>(v.data_delta);
                const std::size_t first = state_.offset(elements);
                if (state_.everything() || !state_.marks().holds(first, n * sizeof(E))) {
                    for (std::size_t i = 0; i < n; ++i) f(i);
                    return;
                }
                state_.marks().template each<sizeof(E)>(first, n, f);
            }
        }

        /// Whether `value`, a field, an element or a container of the buffer
        /// with all it owns, is new or has another value. A container also
        /// when its size changed.
        template <typename T>
        bool touches(const T& value) const noexcept {
            static_assert(detail::is_wire_admitted_impl<T>::value,
                          "XDeltaChanges::touches(): takes a field or an element as a plain reference from read() of "
                          "the buffer");
            return state_.changed(&value, sizeof(T));
        }
        template <typename T>
        bool touches(const T&& value) const = delete;  // a copy: pass the field itself

    private:
        detail::DeltaChanges state_;
    };
} // namespace xbuffer

#endif // XBUFFER_DELTA_CHANGES_HPP
