#ifndef XBUFFER_SEG_VECTOR_HPP
#define XBUFFER_SEG_VECTOR_HPP

// XSegVector<T, X>: a vector that stops moving its elements once it holds
// one extent. Below one extent it is one block, laid out as an XVector head
// (same first twelve bytes, same doubling, last step lands on E); from then
// on it grows by extents of E elements (E = X / sizeof(T) rounded down to a
// power of two) listed in a directory, so a growth step copies nothing and
// a full image keeps no free half. Part of xbuffer.hpp; include that.
//
// Head, 16 bytes, offsets relative to the head (its first byte):
//   dir_delta   direct mode (bit 0 clear): the element block.
//               indexed mode (bit 0 set, bit 1 clear): the directory.
//   size_       elements.
//   capacity_   direct: the block's capacity (at most E). indexed: the end of
//               the tail extent, the one being filled; the push fast path
//               compares size_ with it and needs nothing else.
//   tail_delta  in units of 4 bytes: head + 4 * tail_delta + i * sizeof(T)
//               is element i for every i in the tail extent. Equals
//               dir_delta / 4 in direct mode. (Heads and blocks are aligned
//               to 4, and the 4-byte unit keeps the value in range in every
//               payload: its two terms are below 2 GiB each.)
// The directory: word 0 is n, the number of extents (at least 2); word
// k + 1 is extent k, a nonzero 32-bit offset relative to the directory's
// first byte; the rest are zero. Its block has W = max(8, bit_ceil(n + 1)) words. The tail
// is extent (capacity_ - 1) >> K and holds index size_ (or size_ is its
// end); extents after it are retained, empty and full sized. Only a tail
// that is the last extent may be short (a compact image); a short tail is
// completed when it fills and released when the tail moves back past it.

#include "xbuffer_containers.hpp"

#include <bit>
#include <span>

namespace xbuffer {

    template <typename T, std::uint32_t X = 4096>
    class XSegVector;

    namespace detail {
        template <typename T>
        struct is_seg_vector : std::false_type {};
        template <typename T, std::uint32_t X>
        struct is_seg_vector<XSegVector<T, X>> : std::true_type {};
        template <typename T>
        inline constexpr bool is_seg_vector_v = is_seg_vector<std::remove_cv_t<T>>::value;
    } // namespace detail

    namespace fixed_detail {
        // Directory words for n extents (word 0 holds n).
        constexpr std::uint32_t seg_dir_words(std::uint32_t extents) noexcept {
            return std::max<std::uint32_t>(8u, std::bit_ceil(extents + 1u));
        }

        template <typename V, bool Const>
        class seg_iterator;
    } // namespace fixed_detail

    template <typename T, std::uint32_t X>
    class XSegVector {
        static_assert(X >= 64 && (X & (X - 1u)) == 0, "XSegVector: X must be a power of two, at least 64");
        static_assert(sizeof(T) <= X / 2u, "XSegVector: an element must fit at least twice into X bytes");
        static_assert(alignof(T) <= 8, "XSegVector: elements aligned above 8 bytes are not supported");
        static_assert((std::bit_floor(X / sizeof(T)) * sizeof(T)) % 4u == 0,
                      "XSegVector: an element larger than X / 4 bytes needs an even size: pad it by one byte");

    public:
        using value_type = T;
        using size_type = std::uint32_t;
        using allocator_type = fixed_detail::allocator_ref;
        using iterator = fixed_detail::seg_iterator<XSegVector, false>;
        using const_iterator = fixed_detail::seg_iterator<XSegVector, true>;

        // Elements per extent (a power of two), its log, the extent's bytes.
        static constexpr size_type extent_elements = std::bit_floor(static_cast<size_type>(X / sizeof(T)));
        static constexpr unsigned extent_shift = static_cast<unsigned>(std::countr_zero(extent_elements));
        static constexpr std::uint32_t extent_bytes = static_cast<std::uint32_t>(extent_elements * sizeof(T));
        static constexpr std::uint32_t extent_target = X;

        std::int32_t dir_delta = 0;
        char32_t size_ = 0;
        char32_t capacity_ = 0;
        std::int32_t tail_delta = 0;

        XSegVector() = default;
        // As XVector: the head's address names its payload.
        explicit XSegVector(allocator_type) noexcept {}
        template <typename Alloc>
            requires (!std::is_same_v<Alloc, allocator_type> && !std::is_same_v<Alloc, XSegVector>)
        explicit XSegVector(const Alloc& alloc) noexcept(noexcept(fixed_detail::allocator_ref_of(alloc))) {
            (void)fixed_detail::allocator_ref_of(alloc);
        }
        XSegVector(const XSegVector& other) { assign_from(other); }
        XSegVector(XSegVector&& other) : XSegVector(static_cast<const XSegVector&>(other)) {}
        XSegVector(const XSegVector& other, allocator_type) { assign_from(other); }
        XBUFFER_DETAIL_INLINE ~XSegVector() {
            if (dir_delta != 0) [[unlikely]] release_live();
        }

        XSegVector& operator=(const XSegVector& other) {
            if (this != &other) assign_from(other);
            return *this;
        }

        // Within one payload the storage moves over (no element is copied);
        // otherwise it copies.
        XSegVector& operator=(XSegVector&& other) {
            if (this == &other) return *this;
            if constexpr (fixed_detail::can_relocate_without_allocation<T>()) {
                if (detail::OwnerMap::same_payload(this, &other) && !owns_address(&other) &&
                    !other.owns_address(this)) {
                    release();
                    other.relocate_payload_to(*this);
                    return *this;
                }
            }
            return *this = static_cast<const XSegVector&>(other);
        }

        // ---- binding ------------------------------------------------------
        XBUFFER_DETAIL_INLINE XArena* arena() const noexcept {
            return reinterpret_cast<XArena*>(detail::OwnerMap::payload_of(this));
        }
        bool is_bound() const noexcept { return arena() != nullptr; }
        allocator_type binding() const noexcept { return {arena()}; }
        XBUFFER_DETAIL_INLINE allocator_type bound_binding() const {
            auto* const a = arena();
            if (!a) [[unlikely]] throw_unbound();
            return {a};
        }
        allocator_type element_binding() const noexcept {
            if constexpr (std::is_trivially_copyable_v<T>) return {};
            else return binding();
        }
        allocator_type default_binding() const noexcept {
            if constexpr (std::is_trivially_copyable_v<T> ||
                          !fixed_detail::default_construct_reads_binding<T>()) return {};
            else return binding();
        }

        // ---- shape --------------------------------------------------------
        size_type size() const noexcept { return size_; }
        bool empty() const noexcept { return size_ == 0; }
        // Elements the allocated storage holds, retained extents included.
        size_type capacity() const noexcept {
            if (!is_indexed() || tail_short()) return capacity_;
            return count_of(directory()) << extent_shift;
        }
        // The fill limit of the tail extent (the push fast path's bound).
        size_type tail_capacity() const noexcept { return capacity_; }
        bool is_indexed() const noexcept { return (dir_delta & 1) != 0; }
        // Allocated extents: 0 empty, 1 direct, n indexed.
        size_type extent_count() const noexcept {
            if (dir_delta == 0) return 0;
            if (!is_indexed()) return 1;
            return count_of(directory());
        }
        static constexpr size_type max_size() noexcept {
            return static_cast<size_type>(((XBufferCore::MAX_PAYLOAD - 8u) / sizeof(T)) >> extent_shift)
                   << extent_shift;
        }

        // ---- element access -----------------------------------------------
        XBUFFER_DETAIL_INLINE T& operator[](size_type i) noexcept { return *slot_of(i); }
        XBUFFER_DETAIL_INLINE const T& operator[](size_type i) const noexcept {
            return *const_cast<XSegVector*>(this)->slot_of(i);
        }
        T& front() noexcept { return *slot_of(0); }
        const T& front() const noexcept { return *const_cast<XSegVector*>(this)->slot_of(0); }
        // size_ - 1 is in the tail extent unless size_ is its first index.
        T& back() noexcept { return *slot_of(size_ - 1u); }
        const T& back() const noexcept { return *const_cast<XSegVector*>(this)->slot_of(size_ - 1u); }

        iterator begin() noexcept { return iterator(this, 0); }
        iterator end() noexcept { return iterator(); }
        const_iterator begin() const noexcept { return const_iterator(this, 0); }
        const_iterator end() const noexcept { return const_iterator(); }
        const_iterator cbegin() const noexcept { return begin(); }
        const_iterator cend() const noexcept { return end(); }

        // f(std::span<T>) once per extent holding elements, in order. The
        // loop over one span is the XVector loop. Use it for hot loops: the
        // compilers do not vectorize a range for over the iterators, whose
        // ++ may cross into the next extent.
        template <typename F>
        void for_each_chunk(F&& f) {
            const size_type n = size_;
            if (n == 0) return;
            if (!is_indexed()) {
                f(std::span<T>(block(), n));
                return;
            }
            const std::int32_t* const dir = directory();
            const std::int32_t* entry = dir + 1;
            for (size_type left = n;; ++entry) {
                const size_type run = left < extent_elements ? left : extent_elements;
                f(std::span<T>(entry_target<T>(dir, entry), run));
                left -= run;
                if (left == 0) return;
            }
        }
        template <typename F>
        void for_each_chunk(F&& f) const {
            const_cast<XSegVector*>(this)->for_each_chunk([&](std::span<T> run) {
                f(std::span<const T>(run.data(), run.size()));
            });
        }

        // ---- appends --------------------------------------------------------
        XBUFFER_DETAIL_INLINE void push_back(const T& value) {
            const size_type n = size_;
            if (n == capacity_) [[unlikely]] {
                if constexpr (std::is_trivially_copyable_v<T> && sizeof(T) <= 16 && !std::is_array_v<T>) {
                    XBUFFER_SOFT_PREFLIGHT(static_cast<const void*>(this), growth_bytes(), );
                    // By value: it cannot lie in storage the growth retires.
                    const Grown grown = push_back_full(T(value));
                    // The head restated: known on both paths, so a caller's
                    // append loop computes the next size once (XVector).
                    tail_delta = grown.tail_delta;
                    capacity_ = grown.capacity;
                    size_ = n + 1u;
                } else {
                    push_back_staged(value);
                }
                return;
            }
            fixed_detail::transfer_construct(tail_slot(n), value, element_binding());
            size_ = n + 1u;
        }
        void push_back(T&& value) { push_back(static_cast<const T&>(value)); }

        XBUFFER_DETAIL_INLINE T& emplace_back() {
            const size_type n = size_;
            T* slot;
            if (n == capacity_) [[unlikely]] {
                XBUFFER_SOFT_PREFLIGHT(static_cast<const void*>(this), growth_bytes(), fixed_detail::soft_sink<T>());
                slot = grow_back_slot();
            } else {
                slot = tail_slot(n);
                size_ = n + 1u;
            }
            fixed_detail::default_construct(slot, default_binding());
            return *slot;
        }

        template <typename... Args>
            requires (sizeof...(Args) > 0)
        T& emplace_back(Args&&... args) {
            const size_type n = size_;
            if (n < capacity_) [[likely]] {
                // No growth: args stay valid even when they name elements.
                T* const slot = tail_slot(n);
                fixed_detail::construct_bound(slot, element_binding(), std::forward<Args>(args)...);
                size_ = n + 1u;
                return *slot;
            }
            XBUFFER_SOFT_PREFLIGHT(static_cast<const void*>(this),
                                   growth_bytes() + stage_bytes() + (std::size_t(0) + ... + fixed_detail::deep_bytes(args)),
                                   fixed_detail::soft_sink<T>());
            // Built before the growth: args may name storage it retires.
            if constexpr (std::is_trivially_copyable_v<T>) {
                XBUFFER_INDETERMINATE Staged staged;
                fixed_detail::construct_bound(staged.get(), element_binding(), std::forward<Args>(args)...);
                T* const slot = grow_back_slot();
                std::memcpy(static_cast<void*>(slot), staged.bytes, sizeof(T));
                return *slot;
            } else {
                return *grow_with_staged([&](T* dst) {
                    fixed_detail::construct_bound(dst, element_binding(), std::forward<Args>(args)...);
                });
            }
        }

        // ---- removal --------------------------------------------------------
        XBUFFER_DETAIL_INLINE void pop_back() {
            if (size_ == 0) return;
            const size_type last = size_ - 1u;
            size_ = last;
            // Below the tail's first index (never in direct mode): the tail
            // moves back to the extent holding the element first.
            if (last < ((capacity_ - 1u) & ~(extent_elements - 1u))) [[unlikely]] retreat_tail();
            T* const slot = tail_slot(last);
            fixed_detail::destroy_n(slot, 1);
            vacate(slot);
        }

        void clear() noexcept { truncate(0); }

        // Destroys the elements from count on; storage stays.
        void truncate(size_type count) noexcept {
            const size_type old_size = size_;
            if (count >= old_size) return;
            destroy_range(count, old_size);
            size_ = count;
            if (count < ((capacity_ - 1u) & ~(extent_elements - 1u))) retreat_tail();
        }

        void resize(size_type count) {
            if (count <= size_) {
                truncate(count);
                return;
            }
            reserve(count);
            while (size_ < count) emplace_back();
        }

        // Removes element index; the later ones move down one slot, across
        // extents (heads in them are relocated, as in XVector's erase).
        void erase(size_type index) {
            static_assert(fixed_detail::can_relocate_without_allocation<T>(),
                          "XSegVector::erase needs relocatable elements");
            const size_type n = size_;
            if (index >= n) return;
            T* gap = slot_of(index);
            std::destroy_at(gap);
            size_type i = index;
            while (i + 1u < n) {
                // [i + 1, run_end) shares the extent of i: one shift down.
                const size_type run_end = std::min<size_type>(n, (i | (extent_elements - 1u)) + 1u);
                const size_type run = run_end - (i + 1u);
                move_down(gap, gap + 1, run);
                gap += run;
                i = run_end - 1u;
                if (i + 1u < n) {
                    // The next extent's first element closes the gap.
                    T* const next = slot_of(i + 1u);
                    move_down(gap, next, 1u);
                    gap = next;
                    ++i;
                }
            }
            size_ = n - 1u;
            vacate(gap);
            if (n - 1u < ((capacity_ - 1u) & ~(extent_elements - 1u))) retreat_tail();
        }
        iterator erase(const_iterator pos) {
            const size_type index = pos.index();
            erase(index);
            return iterator(this, index);
        }

        // ---- storage ----------------------------------------------------------
        // Room for `requested` elements. Up to one extent the block grows;
        // above it every extent and the directory are allocated now (the
        // tail stays where it is: retained extents are taken one by one).
        void reserve(std::size_t requested) {
            if (requested <= capacity_) return;
            reserve_slow(requested);
        }

        // Releases the extents after the tail; one extent left goes back
        // to direct mode; no elements: all storage.
        void shrink_to_fit() noexcept {
            if (dir_delta == 0) return;
            if (size_ == 0) {
                release();
                return;
            }
            if (!is_indexed()) return;
            const auto alloc = binding();
            std::int32_t* const dir = directory();
            const size_type n = count_of(dir);
            const size_type keep = tail_index() + 1u;
            if (keep == n) return;
            for (size_type k = keep; k < n; ++k) {
                fixed_detail::retire_dynamic_bytes(alloc, extent_of(dir, k), extent_bytes);
                dir[1 + k] = 0;
            }
            if (keep == 1u) {
                demote(alloc, dir, n);
                return;
            }
            set_extent_count(alloc, dir, n, keep);
        }

        // ---- engine support ---------------------------------------------------
        // Upper bounds of the bytes a growth allocates (every block rounded
        // up to 8): the next step of a full head, and reserve(want) (want at
        // most max_size()). A proxy makes this much room before it grows.
        std::size_t next_growth_bytes() const noexcept { return growth_bytes() + 16u; }
        std::size_t reserve_bytes(std::size_t want) const noexcept {
            if (want <= capacity()) return 0;
            constexpr std::size_t extent_room = (std::size_t(extent_bytes) + 7u) & ~std::size_t(7);
            if (!is_indexed() && want <= extent_elements)
                return (std::size_t(bytes_for(static_cast<size_type>(want))) + 7u) & ~std::size_t(7);
            const std::size_t extents = (want + extent_elements - 1u) >> extent_shift;
            return (extents + 1u) * extent_room + dir_bytes_for(static_cast<size_type>(extents));
        }
        // The directory (indexed mode).
        std::int32_t* directory() noexcept {
            return reinterpret_cast<std::int32_t*>(reinterpret_cast<char*>(this) + (dir_delta & ~std::int32_t(3)));
        }
        const std::int32_t* directory() const noexcept { return const_cast<XSegVector*>(this)->directory(); }
        // The element block (direct mode with a block).
        T* block() noexcept {
            return std::launder(reinterpret_cast<T*>(reinterpret_cast<char*>(this) + dir_delta));
        }
        const T* block() const noexcept { return const_cast<XSegVector*>(this)->block(); }
        static size_type count_of(const std::int32_t* dir) noexcept { return static_cast<size_type>(dir[0]); }
        static T* extent_of(const std::int32_t* dir, size_type k) noexcept { return entry_target<T>(dir, dir + 1 + k); }
        // Index of the tail extent (indexed mode).
        size_type tail_index() const noexcept { return (static_cast<size_type>(capacity_) - 1u) >> extent_shift; }
        // The tail is a short last extent (indexed mode).
        bool tail_short() const noexcept { return (capacity_ & (extent_elements - 1u)) != 0; }
        static constexpr std::uint32_t bytes_for(size_type elements) noexcept {
            return static_cast<std::uint32_t>(elements * sizeof(T));
        }
        static constexpr std::uint32_t dir_bytes_for(size_type extents) noexcept {
            return fixed_detail::seg_dir_words(extents) * 4u;
        }
        // Bytes of extent k of n (indexed mode).
        std::uint32_t extent_bytes_at(size_type k, size_type n) const noexcept {
            if (k + 1u == n && tail_short()) return bytes_for(static_cast<size_type>(capacity_) - (k << extent_shift));
            return extent_bytes;
        }

        // f(const void* block, std::uint32_t bytes) for every block this head
        // owns: the element block, or the directory then each extent
        // (retained ones included). Bytes as allocated (before rounding).
        template <typename F>
        void for_each_block(F&& f) const {
            if (dir_delta == 0) return;
            if (!is_indexed()) {
                f(static_cast<const void*>(block()), bytes_for(capacity_));
                return;
            }
            const std::int32_t* const dir = directory();
            const size_type n = count_of(dir);
            f(static_cast<const void*>(dir), dir_bytes_for(n));
            for (size_type k = 0; k < n; ++k)
                f(static_cast<const void*>(extent_of(dir, k)), extent_bytes_at(k, n));
        }

        // Whether address lies in storage this head owns, or (elements with
        // heads) in storage a live element owns.
        bool owns_address(const void* address) const noexcept {
            bool found = false;
            for_each_block([&](const void* blk, std::uint32_t bytes) {
                found = found || fixed_detail::move_assignment_contains(blk, bytes, address);
            });
            if (found) return true;
            if constexpr (!std::is_trivially_copyable_v<T>) {
                for (const T& item : *this)
                    if (fixed_detail::move_assignment_owns_address(item, address)) return true;
            }
            return false;
        }

        // Moves this head's storage to dst (an empty head in the same
        // payload); this head ends empty. Directory words are relative to
        // the directory and stay.
        void relocate_payload_to(XSegVector& dst) noexcept {
            const auto shift = static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(this) -
                                                         reinterpret_cast<std::uintptr_t>(&dst));
            if (dir_delta == 0) {
                dst.zero_head();
                return;
            }
            dst.dir_delta = dir_delta + shift;
            dst.tail_delta = tail_delta + (shift >> 2);
            dst.size_ = size_;
            dst.capacity_ = capacity_;
            zero_head();
        }
        // The head moved by `shift` bytes (old address - new address) with
        // its storage in place: both offsets change by it, bit 0 stays.
        void rebase_head(std::int32_t shift) noexcept {
            if (dir_delta == 0) return;
            dir_delta += shift;
            tail_delta += shift >> 2;
        }

        void release_in(allocator_type alloc) noexcept {
            if (dir_delta == 0) return;
            if (!alloc.segment) {
                zero_head();
                return;
            }
            const size_type n = size_;
            if (!is_indexed()) {
                T* const items = block();
                const std::uint32_t bytes = bytes_for(capacity_);
                zero_head();
                fixed_detail::destroy_n_in(alloc, items, n);
                fixed_detail::retire_dynamic_bytes(alloc, items, bytes);
                return;
            }
            std::int32_t* const dir = directory();
            const size_type extents = count_of(dir);
            const std::uint32_t last_bytes = extent_bytes_at(extents - 1u, extents);
            zero_head();
            size_type left = n;
            for (size_type k = 0; k < extents; ++k) {
                T* const ext = extent_of(dir, k);
                const size_type live = left < extent_elements ? left : extent_elements;
                fixed_detail::destroy_n_in(alloc, ext, live);
                left -= live;
                fixed_detail::retire_dynamic_bytes(alloc, ext, k + 1u == extents ? last_bytes : extent_bytes);
            }
            fixed_detail::retire_dynamic_bytes(alloc, dir, dir_bytes_for(extents));
        }
        XBUFFER_DETAIL_INLINE void release() noexcept {
            if (dir_delta != 0) [[unlikely]] release_live();
        }

        // A directory entry is relative to the directory (its word 0), so an
        // entry moves within the directory as it is.
        template <typename Target>
        static Target* entry_target(const std::int32_t* dir, const std::int32_t* entry) noexcept {
            return std::launder(reinterpret_cast<Target*>(
                const_cast<char*>(reinterpret_cast<const char*>(dir)) + *entry));
        }

        // Element i, either mode (i below capacity()).
        // Indexed, dir_delta has bit 0 set and bit 1 clear (I3): the
        // directory is at head + dir_delta - 1, so its entries (from word 1)
        // start 3 bytes past head + dir_delta, and no mask is needed.
        XBUFFER_DETAIL_INLINE T* slot_of(size_type i) noexcept {
            char* p = reinterpret_cast<char*>(this) + dir_delta;
            // The head is 4-aligned: p's bit 0 is the mode (tested on the
            // address, which the access needs anyway).
            if (reinterpret_cast<std::uintptr_t>(p) & 1u) {
                const auto* const entry = reinterpret_cast<const std::int32_t*>(p + 3) + (i >> extent_shift);
                p += *entry - 1;
                i &= extent_elements - 1u;
            }
            return std::launder(reinterpret_cast<T*>(p)) + i;
        }
        // Element i of the tail extent: head + 4 * tail_delta + i * sizeof(T).
        XBUFFER_DETAIL_INLINE T* tail_slot(size_type i) noexcept {
            const std::size_t offset = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(tail_delta)) * 4u +
                                       static_cast<std::size_t>(i) * sizeof(T);
            return std::launder(reinterpret_cast<T*>(reinterpret_cast<char*>(this) + static_cast<std::ptrdiff_t>(offset)));
        }
        // tail_delta for `at`, the offset of the tail extent's first element
        // (index `first`) from the head.
        static std::int32_t tail_delta_of(std::int64_t at, size_type first) noexcept {
            return static_cast<std::int32_t>((at - static_cast<std::int64_t>(std::uint64_t(first) * sizeof(T))) >> 2);
        }

        // Indexed, the tail full: the next extent becomes the tail, a
        // retained one or a new one listed in a spare directory word (the
        // allocator's inline path: allocate_block's placement). No element
        // or block moves. False: not that case, or no room in the committed
        // payload; nothing changed and grow_one decides.
        XBUFFER_DETAIL_INLINE bool try_next_extent(XBufferCore& owner) noexcept {
            if (!is_indexed() || tail_short()) return false;
            char* const dir_at = reinterpret_cast<char*>(this) + dir_delta - 1;
            auto* const dir = reinterpret_cast<std::int32_t*>(dir_at);
            const size_type cap = capacity_, k = cap >> extent_shift, n = count_of(dir);
            const char* ext;
            if (k < n) {
                ext = dir_at + dir[1 + k];
            } else {
                constexpr std::uint32_t bytes = (extent_bytes + 7u) & ~7u;
                // Full directory: seg_dir_words(n + 1) is the next size.
                if (bytes > XBufferCore::small_block_max || (n >= 7u && (n & (n + 1u)) == 0)) return false;
                void* const raw = owner.try_allocate_small(bytes);
                if (!raw) return false;
                (void)detail::begin_dynamic_array<T>(raw, extent_elements);
                ext = static_cast<const char*>(raw);
                set_entry(dir, n, ext);
                dir[0] = static_cast<std::int32_t>(n + 1u);
            }
            tail_delta = tail_delta_of(ext - reinterpret_cast<const char*>(this), cap);
            capacity_ = cap + extent_elements;
            return true;
        }

    private:
        // A trivially copyable element built before a growth.
        struct Staged {
            alignas(T) std::byte bytes[sizeof(T)];
            T* get() noexcept { return reinterpret_cast<T*>(bytes); }
        };

        void zero_head() noexcept {
            dir_delta = 0;
            size_ = 0;
            capacity_ = 0;
            tail_delta = 0;
        }

        [[noreturn]] XBUFFER_DETAIL_COLD static void throw_unbound() {
            XBUFFER_THROW(XException(XErrc::invalid_state, "XSegVector needs a block but lies outside every XBuffer payload"));
        }

        XBUFFER_DETAIL_NOINLINE void release_live() noexcept { release_in(binding()); }

        void vacate([[maybe_unused]] T* slot) noexcept {
            if constexpr (detail::scrub_popped) std::memset(static_cast<void*>(slot), 0, sizeof(T));
            else if constexpr (detail::settles_vacated_heads<T>()) detail::empty_vacated_slot(slot);
        }
        void destroy_range(size_type from, size_type to) noexcept {
            if constexpr (!std::is_trivially_destructible_v<T> || detail::scrub_erased ||
                          detail::settles_vacated_heads<T>()) {
                const auto alloc = binding();
                for (size_type i = from; i < to; ++i) {
                    T* const slot = slot_of(i);
                    fixed_detail::destroy_n_in(alloc, slot, 1u);
                    if constexpr (detail::scrub_erased) std::memset(static_cast<void*>(slot), 0, sizeof(T));
                    else if constexpr (detail::settles_vacated_heads<T>()) detail::empty_vacated_slot(slot);
                }
            } else {
                (void)from;
                (void)to;
            }
        }
        // count live elements from src down to dst (dst below src, or in
        // an earlier extent); the source slots end dead.
        static void move_down(T* dst, T* src, size_type count) noexcept {
            if (count == 0) return;
            if constexpr (std::is_trivially_copyable_v<T>) {
                std::memmove(static_cast<void*>(dst), static_cast<const void*>(src), std::size_t(count) * sizeof(T));
            } else {
                for (size_type i = 0; i < count; ++i) {
                    fixed_detail::relocate_construct(dst + i, src[i]);
                    std::destroy_at(src + i);
                }
            }
        }
        // count live elements from old to fresh (disjoint blocks).
        static void relocate_run(T* fresh, T* old, size_type count) noexcept {
            if (count == 0) return;
            if constexpr (std::is_trivially_copyable_v<T>) {
                std::memcpy(static_cast<void*>(fresh), static_cast<const void*>(old), std::size_t(count) * sizeof(T));
            } else {
                static_assert(fixed_detail::can_relocate_without_allocation<T>(),
                              "XSegVector needs relocatable elements");
                for (size_type i = 0; i < count; ++i) {
                    fixed_detail::relocate_construct(fresh + i, old[i]);
                    std::destroy_at(old + i);
                }
            }
        }

        // Points the tail at extent k of dir with fill limit cap.
        void set_tail(const std::int32_t* dir, size_type k, size_type cap) noexcept {
            const char* const ext = reinterpret_cast<const char*>(extent_of(dir, k));
            tail_delta = tail_delta_of(ext - reinterpret_cast<const char*>(this), k << extent_shift);
            capacity_ = cap;
        }
        void set_block(const void* blk, size_type cap) noexcept {
            fixed_detail::set_rel32_in_payload(dir_delta, this, blk);
            tail_delta = dir_delta >> 2;
            capacity_ = cap;
        }
        void publish_directory(const std::int32_t* dir) noexcept {
            std::int32_t delta;
            fixed_detail::set_rel32_in_payload(delta, this, dir);
            dir_delta = delta | 1;
        }
        static void set_entry(std::int32_t* dir, size_type k, const void* ext) noexcept {
            fixed_detail::set_rel32_in_payload(dir[1 + k], dir, ext);
        }
        // dir now lists `to` extents (fewer than `from`); a directory that
        // needs fewer words returns its upper words to the free table.
        static void set_extent_count(allocator_type alloc, std::int32_t* dir, size_type from, size_type to) noexcept {
            dir[0] = static_cast<std::int32_t>(to);
            const std::uint32_t old_bytes = dir_bytes_for(from), new_bytes = dir_bytes_for(to);
            if (new_bytes < old_bytes)
                fixed_detail::retire_dynamic_bytes(alloc, reinterpret_cast<char*>(dir) + new_bytes, old_bytes - new_bytes);
        }
        static void* new_extent(allocator_type alloc) {
            void* const raw = fixed_detail::allocate_dynamic_bytes(alloc, extent_bytes, 8u);
            (void)detail::begin_dynamic_array<T>(raw, extent_elements);
            return raw;
        }
        static std::int32_t* new_directory(allocator_type alloc, size_type extents) {
            const std::uint32_t bytes = dir_bytes_for(extents);
            auto* const dir = static_cast<std::int32_t*>(fixed_detail::allocate_dynamic_bytes(alloc, bytes, 8u));
            std::memset(dir, 0, bytes);
            return dir;
        }

        // Bytes the next growth step allocates (the fail-soft preflight).
        std::size_t growth_bytes() const noexcept {
            if (!is_indexed()) {
                if (capacity_ < extent_elements) return bytes_for(next_block_capacity());
                return std::size_t(extent_bytes) + dir_bytes_for(2u);
            }
            if (tail_short()) return extent_bytes;
            const size_type n = count_of(directory());
            if (tail_index() + 1u < n) return 0;
            return std::size_t(extent_bytes) + (fixed_detail::seg_dir_words(n + 1u) != fixed_detail::seg_dir_words(n)
                                                    ? dir_bytes_for(n + 1u) : 0u);
        }
        size_type next_block_capacity() const noexcept {
            const size_type grown = capacity_ ? static_cast<size_type>(capacity_) * 2u : fixed_detail::first_capacity<T>();
            return grown < extent_elements ? grown : extent_elements;
        }

        // One more element in a full head: grows, counts it, returns its
        // slot for the caller to construct (nothing throws in between).
        XBUFFER_DETAIL_NOINLINE T* grow_back_slot() { return grow_back_slot_in(); }
        XBUFFER_DETAIL_INLINE T* grow_back_slot_in() {
            const size_type n = size_;
            if (n == max_size()) detail::throw_capacity_exceeded();
            grow_one();
            T* const slot = tail_slot(n);
            size_ = n + 1u;
            return slot;
        }
        struct Grown {
            std::int32_t tail_delta;
            char32_t capacity;
        };
        // The changed head words come back in registers for push_back.
        XBUFFER_DETAIL_NOINLINE Grown push_back_full(T value) {
            T* const slot = grow_back_slot_in();
            std::memcpy(static_cast<void*>(slot), &value, sizeof(T));
            detail::scrub_implicit_padding(slot);
            return {tail_delta, capacity_};
        }
        // Staged first: value may lie in storage the growth retires (the
        // direct block, a short tail). An element with heads is staged in
        // a block of the payload (its strings and containers need one), as
        // XVector's insert does.
        XBUFFER_DETAIL_NOINLINE void push_back_staged(const T& value) {
            if constexpr (std::is_trivially_copyable_v<T>) {
                XBUFFER_INDETERMINATE Staged staged;
                std::memcpy(staged.bytes, static_cast<const void*>(std::addressof(value)), sizeof(T));
                XBUFFER_SOFT_PREFLIGHT(static_cast<const void*>(this), growth_bytes(), );
                T* const slot = grow_back_slot();
                std::memcpy(static_cast<void*>(slot), staged.bytes, sizeof(T));
                detail::scrub_implicit_padding(slot);
            } else {
                XBUFFER_SOFT_PREFLIGHT(static_cast<const void*>(this),
                                       growth_bytes() + stage_bytes() + fixed_detail::deep_bytes(value), );
                (void)grow_with_staged([&](T* dst) { fixed_detail::transfer_construct(dst, value, element_binding()); });
            }
        }
        static constexpr std::size_t stage_bytes() noexcept {
            return std::is_trivially_copyable_v<T> ? 0u : (sizeof(T) + 7u) & ~std::size_t(7);
        }
        // An element with heads, built by construct in a staged block of
        // the payload, then the growth, then moved into the new slot (heads
        // rebased); the staged block is released.
        template <typename Construct>
        XBUFFER_DETAIL_NOINLINE T* grow_with_staged(Construct&& construct) {
            const auto alloc = bound_binding();
            T* const staged = detail::begin_dynamic_array<T>(
                fixed_detail::allocate_dynamic_bytes(alloc, sizeof(T), alignof(T)), 1u);
            bool built = false;
            T* slot = nullptr;
            XBUFFER_TRY {
                construct(staged);
                built = true;
                slot = grow_back_slot();
            } XBUFFER_CATCH(...) {
                if (built) std::destroy_at(staged);
                fixed_detail::retire_dynamic_bytes(alloc, staged, sizeof(T));
                XBUFFER_RETHROW;
            }
            fixed_detail::relocate_construct(slot, *staged);
            std::destroy_at(staged);
            fixed_detail::retire_dynamic_bytes(alloc, staged, sizeof(T));
            return slot;
        }

        // size_ == capacity_: room for one more element at the tail. Every
        // case allocates first and writes the head last.
        XBUFFER_DETAIL_INLINE void grow_one() {
            if (!is_indexed()) {
                if (capacity_ < extent_elements) grow_block(next_block_capacity());
                else promote(2u);
                return;
            }
            if (try_next_extent(XBufferCore::owner_from_arena(bound_binding().segment))) return;
            std::int32_t* const dir = directory();
            if (tail_short()) {
                complete_tail(dir, tail_index());
                return;
            }
            const size_type n = count_of(dir);
            std::int32_t* const fresh = add_extents(dir, n, n + 1u);
            set_tail(fresh, n, (n + 1u) << extent_shift);
        }

        XBUFFER_DETAIL_NOINLINE void reserve_slow(std::size_t requested) {
            if (requested > max_size()) detail::throw_capacity_exceeded();
            const auto want = static_cast<size_type>(requested);
            if (!is_indexed()) {
                if (want <= extent_elements) {
                    XBUFFER_SOFT_PREFLIGHT(static_cast<const void*>(this), std::size_t(bytes_for(want)), );
                    grow_block(want);
                    return;
                }
                const size_type extents = (want + extent_elements - 1u) >> extent_shift;
                XBUFFER_SOFT_PREFLIGHT(static_cast<const void*>(this),
                                       std::size_t(extents) * extent_bytes + dir_bytes_for(extents), );
                if (capacity_ == 0) {
                    build_indexed(extents);
                    return;
                }
                if (capacity_ < extent_elements) grow_block(extent_elements);
                promote(extents);
                return;
            }
            if (want <= capacity()) return;
            const size_type extents = (want + extent_elements - 1u) >> extent_shift;
            std::int32_t* const dir = directory();
            const size_type n = count_of(dir);
            XBUFFER_SOFT_PREFLIGHT(static_cast<const void*>(this),
                                   std::size_t(extents - n + 1u) * extent_bytes + dir_bytes_for(extents), );
            if (tail_short()) complete_tail(dir, tail_index());
            (void)add_extents(dir, n, extents);
        }

        // Direct mode: the block grows to new_cap (at most E), in place or
        // into a fresh block.
        void grow_block(size_type new_cap) {
            if (capacity_ == 0) {
                void* const raw = fixed_detail::publish_first_block(dir_delta, bytes_for(new_cap));
                (void)detail::begin_dynamic_array<T>(raw, new_cap);
                tail_delta = dir_delta >> 2;
                capacity_ = new_cap;
                return;
            }
            const auto alloc = bound_binding();
            T* const old = block();
            const std::uint32_t old_bytes = bytes_for(capacity_);
            if (fixed_detail::try_expand_dynamic_bytes(alloc, old, old_bytes, bytes_for(new_cap), 8u)) {
                (void)detail::rebuild_dynamic_array<T>(old, new_cap, size_);
                capacity_ = new_cap;
                return;
            }
            void* const raw = fixed_detail::allocate_dynamic_bytes(alloc, bytes_for(new_cap), 8u);
            T* const fresh = detail::begin_dynamic_array<T>(raw, new_cap);
            relocate_run(fresh, old, size_);
            set_block(fresh, new_cap);
            fixed_detail::retire_dynamic_bytes(alloc, old, old_bytes);
        }

        // Allocates extents [from, to) of a directory listing `from` and
        // returns the directory that lists them all: dir, or a larger copy
        // (dir retired, head repointed). On a failure nothing changes.
        std::int32_t* add_extents(std::int32_t* dir, size_type from, size_type to) {
            const auto alloc = bound_binding();
            const bool larger = fixed_detail::seg_dir_words(to) != fixed_detail::seg_dir_words(from);
            std::int32_t* const target = larger ? new_directory(alloc, to) : dir;
            size_type made = from;
            XBUFFER_TRY {
                for (; made < to; ++made) set_entry(target, made, new_extent(alloc));
            } XBUFFER_CATCH(...) {
                for (size_type k = from; k < made; ++k) {
                    fixed_detail::retire_dynamic_bytes(alloc, extent_of(target, k), extent_bytes);
                    target[1 + k] = 0;
                }
                if (larger) fixed_detail::retire_dynamic_bytes(alloc, target, dir_bytes_for(to));
                XBUFFER_RETHROW;
            }
            target[0] = static_cast<std::int32_t>(to);
            if (!larger) return dir;
            // Entries are relative to their directory: recompute the old ones.
            for (size_type k = 0; k < from; ++k) set_entry(target, k, extent_of(dir, k));
            // The tail's offset is relative to the head, not the directory.
            publish_directory(target);
            fixed_detail::retire_dynamic_bytes(alloc, dir, dir_bytes_for(from));
            return target;
        }

        // Direct mode, block of E elements: the block becomes extent 0 of a
        // directory with `extents` extents. The tail is the extent holding
        // size_ (extent 1 when the block is full).
        void promote(size_type extents) {
            const auto alloc = bound_binding();
            std::int32_t* const dir = new_directory(alloc, extents);
            size_type made = 1;
            XBUFFER_TRY {
                for (; made < extents; ++made) set_entry(dir, made, new_extent(alloc));
            } XBUFFER_CATCH(...) {
                for (size_type k = 1; k < made; ++k)
                    fixed_detail::retire_dynamic_bytes(alloc, extent_of(dir, k), extent_bytes);
                fixed_detail::retire_dynamic_bytes(alloc, dir, dir_bytes_for(extents));
                XBUFFER_RETHROW;
            }
            set_entry(dir, 0, block());
            dir[0] = static_cast<std::int32_t>(extents);
            publish_directory(dir);
            const size_type held = size_ >> extent_shift;
            const size_type k = held < extents ? held : extents - 1u;
            set_tail(dir, k, (k + 1u) << extent_shift);
        }

        // Empty head: indexed directly, `extents` extents, tail extent 0.
        void build_indexed(size_type extents) {
            const auto alloc = bound_binding();
            std::int32_t* const dir = new_directory(alloc, extents);
            size_type made = 0;
            XBUFFER_TRY {
                for (; made < extents; ++made) set_entry(dir, made, new_extent(alloc));
            } XBUFFER_CATCH(...) {
                for (size_type k = 0; k < made; ++k)
                    fixed_detail::retire_dynamic_bytes(alloc, extent_of(dir, k), extent_bytes);
                fixed_detail::retire_dynamic_bytes(alloc, dir, dir_bytes_for(extents));
                XBUFFER_RETHROW;
            }
            dir[0] = static_cast<std::int32_t>(extents);
            publish_directory(dir);
            set_tail(dir, 0, extent_elements);
        }

        // The short last extent (the tail) becomes a full one.
        void complete_tail(std::int32_t* dir, size_type tail) {
            const auto alloc = bound_binding();
            T* const old = extent_of(dir, tail);
            const size_type first = tail << extent_shift;
            const std::uint32_t old_bytes = bytes_for(static_cast<size_type>(capacity_) - first);
            const size_type live = size_ - first;
            if (fixed_detail::try_expand_dynamic_bytes(alloc, old, old_bytes, extent_bytes, 8u)) {
                (void)detail::rebuild_dynamic_array<T>(old, extent_elements, live);
            } else {
                void* const raw = fixed_detail::allocate_dynamic_bytes(alloc, extent_bytes, 8u);
                T* const fresh = detail::begin_dynamic_array<T>(raw, extent_elements);
                relocate_run(fresh, old, live);
                set_entry(dir, tail, fresh);
                fixed_detail::retire_dynamic_bytes(alloc, old, old_bytes);
            }
            set_tail(dir, tail, first + extent_elements);
        }

        // Indexed mode, size_ below the tail's first index: the tail moves
        // back to the extent holding index size_. A short tail is released
        // first (only the tail records its size); one extent left goes back
        // to direct mode.
        XBUFFER_DETAIL_NOINLINE void retreat_tail() noexcept {
            std::int32_t* const dir = directory();
            const size_type n = count_of(dir);
            if (tail_short()) {
                const auto alloc = binding();
                const size_type last = n - 1u;
                fixed_detail::retire_dynamic_bytes(alloc, extent_of(dir, last), extent_bytes_at(last, n));
                dir[1 + last] = 0;
                if (last == 1u) {
                    demote(alloc, dir, n);
                    return;
                }
                set_extent_count(alloc, dir, n, last);
            }
            set_tail(dir, size_ >> extent_shift, ((size_ >> extent_shift) + 1u) << extent_shift);
        }

        // Back to direct mode with extent 0 as the block (the others are
        // released already; extents = the count dir was sized for).
        void demote(allocator_type alloc, std::int32_t* dir, size_type extents) noexcept {
            set_block(extent_of(dir, 0), extent_elements);
            fixed_detail::retire_dynamic_bytes(alloc, dir, dir_bytes_for(extents));
        }

        // This head's elements become copies of other's; storage is kept
        // and grows to other's size (direct up to E).
        void assign_from(const XSegVector& other) {
            truncate(0);
            const size_type count = other.size_;
            if (count == 0) return;
            reserve(count);
            const auto alloc = element_binding();
            other.for_each_chunk([&](std::span<const T> run) {
                for (const T& item : run) {
                    const size_type n = size_;
                    if (n == capacity_) grow_one();  // a retained extent: no allocation
                    fixed_detail::transfer_construct(tail_slot(n), item, alloc);
                    size_ = n + 1u;
                }
            });
        }

        template <typename, bool> friend class fixed_detail::seg_iterator;
    };

    namespace fixed_detail {
        // A position: the element, the end of its run (its extent's last
        // live element + 1), the next directory entry and the elements
        // after the run. ++ compares once with the run end; the hop to the
        // next extent inlines (out of line it would spill the iterator).
        // The end is the null position.
        template <typename V, bool Const>
        class seg_iterator {
            template <typename, std::uint32_t> friend class ::xbuffer::XSegVector;
            template <typename, bool> friend class seg_iterator;
            using T = typename V::value_type;
            using size_type = std::uint32_t;

        public:
            using iterator_category = std::forward_iterator_tag;
            using value_type = std::remove_cv_t<T>;
            using difference_type = std::ptrdiff_t;
            using element = std::conditional_t<Const, const T, T>;
            using pointer = element*;
            using reference = element&;

            seg_iterator() = default;
            template <bool C = Const>
                requires C
            seg_iterator(const seg_iterator<V, false>& other) noexcept
                : p_(other.p_), run_end_(other.run_end_), next_(other.next_), dir_(other.dir_), left_(other.left_),
                  run_first_(other.run_first_), run_index_(other.run_index_) {}

            reference operator*() const noexcept { return *p_; }
            pointer operator->() const noexcept { return p_; }

            XBUFFER_DETAIL_INLINE seg_iterator& operator++() noexcept {
                ++p_;
                if (p_ == run_end_) [[unlikely]] hop();
                return *this;
            }
            seg_iterator operator++(int) noexcept {
                auto copy = *this;
                ++*this;
                return copy;
            }
            friend bool operator==(const seg_iterator& a, const seg_iterator& b) noexcept { return a.p_ == b.p_; }

            // Index of the element (the end has none).
            size_type index() const noexcept {
                return run_index_ + static_cast<size_type>(p_ - run_first_);
            }

        private:
            // Position i of v (i >= size: the end).
            seg_iterator(const V* v, size_type i) noexcept {
                const size_type n = v->size_;
                if (i >= n) return;
                auto* const head = const_cast<V*>(v);
                if (!v->is_indexed()) {
                    run_first_ = head->block();
                    p_ = run_first_ + i;
                    run_end_ = run_first_ + n;
                    return;
                }
                const size_type k = i >> V::extent_shift;
                dir_ = v->directory();
                const std::int32_t* const entry = dir_ + 1 + k;
                run_index_ = k << V::extent_shift;
                run_first_ = V::template entry_target<T>(dir_, entry);
                const size_type rest = n - run_index_;
                const size_type run = rest < V::extent_elements ? rest : V::extent_elements;
                p_ = run_first_ + (i - run_index_);
                run_end_ = run_first_ + run;
                next_ = entry + 1;
                left_ = rest - run;
            }

            XBUFFER_DETAIL_INLINE void hop() noexcept {
                if (left_ == 0) {
                    p_ = nullptr;
                    return;
                }
                run_index_ += static_cast<size_type>(run_end_ - run_first_);
                run_first_ = V::template entry_target<T>(dir_, next_);
                ++next_;
                const size_type run = left_ < V::extent_elements ? left_ : V::extent_elements;
                left_ -= run;
                p_ = run_first_;
                run_end_ = run_first_ + run;
            }

            T* p_ = nullptr;
            T* run_end_ = nullptr;
            const std::int32_t* next_ = nullptr;
            const std::int32_t* dir_ = nullptr;
            size_type left_ = 0;
            T* run_first_ = nullptr;
            size_type run_index_ = 0;
        };
    } // namespace fixed_detail
} // namespace xbuffer

// The head's field list for the field-list backend (as XVectorCore's).
namespace xbuffer::schema {
    namespace describe_detail {
        template <class H>
        struct seg_head_fields {
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(H, dir_delta)
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(H, size_)
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(H, capacity_)
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(H, tail_delta)
        };
    } // namespace describe_detail
    template <class T, std::uint32_t X> struct description<XSegVector<T, X>>
        : describe_detail::record<XSegVector<T, X>, false, describe_detail::bases<>,
                                  typename describe_detail::seg_head_fields<XSegVector<T, X>>::field_dir_delta,
                                  typename describe_detail::seg_head_fields<XSegVector<T, X>>::field_size_,
                                  typename describe_detail::seg_head_fields<XSegVector<T, X>>::field_capacity_,
                                  typename describe_detail::seg_head_fields<XSegVector<T, X>>::field_tail_delta> {};
} // namespace xbuffer::schema

#endif // XBUFFER_SEG_VECTOR_HPP
