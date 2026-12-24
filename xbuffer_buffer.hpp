#ifndef XBUFFER_BUFFER_HPP
#define XBUFFER_BUFFER_HPP

// XUntypedBuffer (one root object per buffer: make, save, load and reload with
// validation), XBuffer<T> and XByteView. Part of xbuffer.hpp; include that.
// API: docs/USER_GUIDE.md.

#include "xbuffer_schema_hash.hpp"

namespace xbuffer {
    // XUntypedBuffer -- Single root object per buffer (make/root/has_root).
    // ========================================================================
    namespace detail {
        // save_compact's admission (xbuffer_verified_paths.hpp).
        template <class U> consteval bool compact_direct_supported();
        // The payload bytes of save_compact's image (xbuffer_verified_paths.hpp).
        template <class T> std::size_t measure_compact(const T& root, std::size_t limit, std::uint32_t slack_div) noexcept;

        // XUntypedBuffer::relayout: the image is written with this slack
        // (XCompactOptions::slack_div), and relayout_advised measures with it.
        inline constexpr std::uint32_t relayout_slack_div = 8;
        // The thread's relayout scratch is kept up to this capacity.
        inline constexpr std::size_t relayout_scratch_keep_max = std::size_t(256) * 1024;
#if XBUFFER_THREAD_CACHES
        inline bool& relayout_scratch_available() noexcept {
            static thread_local bool available = true;  // trivial: outlives the scratch
            return available;
        }
        struct RelayoutScratch {
            std::string image;
            ~RelayoutScratch() { relayout_scratch_available() = false; }
        };
        // The thread's relayout scratch; null once it is destroyed (a
        // relayout from a later thread_local destructor uses its own).
        inline std::string* relayout_thread_scratch() noexcept {
            if (!relayout_scratch_available()) return nullptr;
            static thread_local RelayoutScratch scratch;
            return &scratch.image;
        }
        inline bool& tx_log_available() noexcept {
            static thread_local bool available = true;  // trivial: outlives the log
            return available;
        }
        struct ThreadTxLog {
            TxLog log;
            ~ThreadTxLog() { tx_log_available() = false; }
        };
        // The thread's transaction undo log (XUntypedBuffer::transact); null
        // once it is destroyed.
        inline TxLog* tx_thread_log() noexcept {
            if (!tx_log_available()) return nullptr;
            static thread_local ThreadTxLog local;
            return &local.log;
        }
#else
        // No per-thread caches (XBUFFER_THREAD_CACHES): each relayout uses
        // its own scratch, and each transaction its own undo log.
        constexpr std::string* relayout_thread_scratch() noexcept { return nullptr; }
        constexpr TxLog* tx_thread_log() noexcept { return nullptr; }
#endif

        // The send and relayout paths outside the per-message fast ones are
        // compiled once: what they need of a root type T is in these tables.

        // The compact wire of an image's T root (null: save_compact does not
        // admit T), without the slack that would pass the buffer's maximum.
        struct CompactImageOps {
            std::size_t (*write)(XBufferCore&, char* out, std::size_t limit, std::uint32_t slack_div) noexcept;
            // Its payload bytes; slack_div becomes 0 when the slack is left out.
            std::size_t (*measure)(XBufferCore&, std::uint32_t& slack_div) noexcept;
        };
        // The two walks of a relayout at the maximum (relayout_growing). A
        // table of its own: every root key has it (relayout_root), and must not
        // bring in the walks of a send.
        struct GrowthMeasure;
        struct GrowthWriter;
        struct GrowthOps {
            void (*measure)(XBufferCore&, GrowthMeasure&) noexcept;
            void (*write)(XBufferCore&, GrowthWriter&) noexcept;  // what the root holds, after its bytes
            std::uint32_t root_bytes, root_end;                   // the root object's size; where the first block goes
        };
        struct RootTypeOps {
            std::uint64_t schema_hash;
            std::uint64_t root_type_id;
            bool (*keyed)(const XBufferCore&) noexcept;         // the root key is T's
            bool (*has_root)(XBufferCore&);                     // the image holds a T root
            vstatus (*free_blocks)(XBufferCore&, std::vector<XBufferCore::WireHole>&);  // listed from the live graph
            CompactImageOps compact;
            std::int64_t (*root_spare)(XBufferCore&) noexcept;  // the root's own spare bytes (null: not read)
            std::uint32_t root_end;                             // where the root object ends
        };
        template <class T> consteval CompactImageOps make_compact_image_ops();
        template <class T> consteval GrowthOps make_growth_ops();
        template <class T> consteval RootTypeOps make_root_type_ops();
        template <class T> inline constexpr CompactImageOps compact_image_ops = make_compact_image_ops<T>();
        template <class T> inline constexpr GrowthOps growth_ops = make_growth_ops<T>();
        template <class T> inline constexpr RootTypeOps root_type_ops = make_root_type_ops<T>();
        // The table for the buffer `core`, as root_schema_hash.
        const RootTypeOps& runtime_root_ops(const XBufferCore& core) noexcept;
        template <class T>
        XBUFFER_DETAIL_INLINE const RootTypeOps& root_ops_of([[maybe_unused]] const XBufferCore& core) noexcept {
            if constexpr (runtime_root_v<T>) return runtime_root_ops(core);
            else return root_type_ops<T>;
        }

        // Internal friend bridge; no Core/container/wire field is added.
        struct VerifiedPathsAccess {
            // Compiled once (the _in forms: inline in another of these).
            // `listed`: see XBufferCore::replace_free_blocks_v (null: no room for
            // the free directory is a failure).
            static vstatus header_of(XBufferCore&, const RootTypeOps&, bool image_directory, XWireHeader&,
                                     bool* listed = nullptr);
            static vstatus header_in(XBufferCore&, const RootTypeOps&, bool image_directory, XWireHeader&,
                                     bool* listed = nullptr);
            static vstatus save_general_v(XBufferCore&, std::string&, XWireEmission, const RootTypeOps&);
            static vstatus save_image_v(XBufferCore&, std::string&, XWireEmission, const RootTypeOps&);
            static vstatus save_compact_v(XBufferCore&, std::string&, XCompactOptions, const RootTypeOps&);
            static bool auto_compact(XBufferCore&, const RootTypeOps&, bool keyed) noexcept;
            static bool auto_compact_in(XBufferCore&, const RootTypeOps&, bool keyed) noexcept;
            static bool try_compact(XBufferCore&, std::string&, std::uint32_t slack_div, const CompactImageOps&);
            template<class T> static bool keyed(const XBufferCore& source) noexcept { return source.template root_is<T>(); }
            using Identity = XBufferCore::OwnerRecordPtr;
            static Identity identity(XBufferCore& source) { return source.owner_identity(); }
            static XBufferCore& owner(const Identity& value) { return XBufferCore::require_record_owner(value); }
            static vstatus owner_v(const Identity& value, XBufferCore*& out) {
                return XBufferCore::require_record_owner_v(value, out);
            }
            template<class T> static XWireHeader header(XBufferCore&);
            template<class T, bool ImageDirectory = true>
            static vstatus header_v(XBufferCore&, XWireHeader&, bool* listed = nullptr);
            // A compact wire writes its own free state, so with pin
            // quarantine its header check does not recompute the free
            // directory (inside a scope that would make held blocks
            // reusable).
            static constexpr bool compact_rebuilds_directory = !pin_quarantine;
            template<class T> static void save_into(XBufferCore&, std::string&, XSaveOptions);
            template<class T> static vstatus save_into_v(XBufferCore&, std::string&, XSaveOptions);
            template<class T> static bool save_small_into(XBufferCore&, std::string&, XWireEmission);
            template<class T> static bool image_is_wire(XBufferCore&, XWireEmission) noexcept;
            static bool copy_image_into(XBufferCore&, std::string&, const char* image, std::size_t used);
            static vstatus rebuild_free_table_v(XBufferCore&, const RootTypeOps&, bool* listed = nullptr);
            static vstatus complete_in_scope_v(XBufferCore&, XBufferCore::WholeImage&, const RootTypeOps&,
                                               bool* listed = nullptr);
            template<class T> static bool try_save_compact_into(XBufferCore&, std::string&, std::uint32_t);
            template<class Write> static bool compact_into(XBufferCore&, std::string&, std::uint32_t, Write write);
            template<class T> static void save_compact_into(XBufferCore&, std::string&, XCompactOptions);
            template<class T> static vstatus save_compact_into_v(XBufferCore&, std::string&, XCompactOptions);
            template<class T, class... M> static void save_composed_into(XBufferCore&, std::string&, XCompactOptions,
                                                                         const XAssign<M>&...);
            template<class T, class... M> static vstatus save_composed_into_v(XBufferCore&, std::string&, XCompactOptions,
                                                                              const XAssign<M>&...);
            template<bool At, class... M> static vstatus compact_output_disjoint_v(const XBufferCore&, std::size_t,
                                                                                    const std::string&, const XAssign<M>&...);
            template<class T, class... M> static vstatus save_compact_span_v(XBufferCore&, std::size_t, std::span<char>,
                                                                             XCompactOptions, std::size_t&, const XAssign<M>&...);
            template<bool At, class T, class... M> static vstatus save_compact_at_v(XBufferCore&, std::string&, std::size_t,
                                                                                    XCompactOptions, const XAssign<M>&...);
        };
    }

} // namespace xbuffer

#include "xbuffer_proxy.hpp"

namespace xbuffer {
    // The bytes of a wire or delta as the load, reload and apply entries take
    // them: a std::string, a std::string_view, anything that converts to
    // std::span<const std::byte>, any other run of bytes, {pointer, size} or
    // {first, last}. A view: the bytes must outlive the call.
    class XByteView {
    public:
        template <typename S>
            requires std::is_convertible_v<const S&, std::string_view>
        XByteView(const S& text) noexcept : bytes_(bytes_of(text)) {}

        template <typename R>
            requires (std::is_convertible_v<const R&, std::span<const std::byte>> &&
                      !std::is_convertible_v<const R&, std::string_view>)
        XByteView(const R& bytes) noexcept : bytes_(bytes) {}

        // Any other run of bytes: std::vector<char>, std::span<const std::uint8_t>.
        template <typename R>
            requires (!std::is_convertible_v<const R&, std::string_view> &&
                      !std::is_convertible_v<const R&, std::span<const std::byte>> &&
                      std::ranges::contiguous_range<const R> && sizeof(std::ranges::range_value_t<const R>) == 1)
        XByteView(const R& bytes) noexcept
            : bytes_(std::as_bytes(std::span(std::ranges::data(bytes), std::ranges::size(bytes)))) {}

        template <typename B>
            requires (sizeof(B) == 1)
        XByteView(const B* data, std::size_t size) noexcept : bytes_(std::as_bytes(std::span(data, size))) {}
        template <typename B>
            requires (sizeof(B) == 1)
        XByteView(const B* first, const B* last) noexcept : bytes_(std::as_bytes(std::span(first, last))) {}

        // By its parts: GCC 16 keeps a span copied whole on the stack.
        operator std::span<const std::byte>() const noexcept { return {bytes_.data(), bytes_.size()}; }

    private:
        static std::span<const std::byte> bytes_of(std::string_view text) noexcept {
            return {reinterpret_cast<const std::byte*>(text.data()), text.size()};
        }

        std::span<const std::byte> bytes_;
    };

    // A wire given by borrow_wire(): the buffer's own bytes, or the caller's
    // string when they had to be saved there. A pointer and a length, usable as
    // a std::string_view or a std::span<const std::byte>; it owns nothing.
    // While an XBorrowedWire exists, neither the buffer it came from nor that
    // string may change (USER_GUIDE 4.6 lists what is allowed), and what was
    // taken from it (a pointer, a view) is valid only as long. A release build
    // checks nothing; with XBUFFER_USE_CHECK a change stops the program. After
    // a move only the target holds the wire.
    class XBorrowedWire {
    public:
        XBorrowedWire() noexcept = default;

        const char* data() const noexcept { return data_; }
        std::size_t size() const noexcept { return size_; }
        operator std::string_view() const noexcept { return {data_, size_}; }
        operator std::span<const std::byte>() const noexcept {
            return {reinterpret_cast<const std::byte*>(data_), size_};
        }

    private:
        friend class XUntypedBuffer;
        XBUFFER_DETAIL_INLINE XBorrowedWire([[maybe_unused]] const XBufferCore& owner, const char* data,
                                            std::size_t size) noexcept
            : data_(data), size_(size)
#if XBUFFER_USE_CHECK
            , hold_(owner.borrow_hold())
#endif
        {}

        const char* data_ = nullptr;
        std::size_t size_ = 0;
#if XBUFFER_USE_CHECK
        // The borrow, counted on the buffer (a copy counts too).
        detail::BorrowHold hold_;
#endif
    };

    class XUntypedBuffer : public XBufferCore {
    public:
        XUntypedBuffer() = default;

        explicit XUntypedBuffer(std::size_t size)
            : XBufferCore(size) {}

        XUntypedBuffer(const char* data, std::size_t size)
            : XBufferCore(data, size)
        {
            flags_.typed_root_access_allowed = false;
        }

        XUntypedBuffer(const char* data, std::size_t size, std::size_t max_reserved)
            : XBufferCore(data, size, max_reserved)
        {
            flags_.typed_root_access_allowed = false;
        }

        XUntypedBuffer(const char* data, std::size_t size, MaximumCapacity cap)
            : XBufferCore(data, size, cap) {
            flags_.typed_root_access_allowed = false;
        }

        XUntypedBuffer(WirePayload wire, std::size_t size, MaximumCapacity cap)
            : XBufferCore(wire, size, cap) {
            flags_.typed_root_access_allowed = false;
        }

        /// Legacy minimum reservation hint. Use maximum_capacity() for a hard limit.
        struct MaxCapacity { std::size_t value; };
        static MaxCapacity max_capacity(std::size_t bytes) { return {bytes}; }

        XUntypedBuffer(std::size_t size, MaxCapacity cap)
            : XBufferCore(size, cap.value) {}

        XUntypedBuffer(std::size_t size, MaximumCapacity cap)
            : XBufferCore(size, cap) {}

        void swap(XUntypedBuffer& other) noexcept {
            if (this == &other) return;
            XBufferCore::swap(other);
            reload_scratch_.swap(other.reload_scratch_);
        }

        friend void swap(XUntypedBuffer& a, XUntypedBuffer& b) noexcept { a.swap(b); }

        template <typename T>
        static XUntypedBuffer create(std::size_t reserve_bytes = 4096) {
            XUntypedBuffer xbuf(reserve_bytes);
            (void)xbuf.template make<T>();
            return xbuf;
        }

        template <typename T>
        static XUntypedBuffer create(std::size_t initial_bytes, MaximumCapacity cap) {
            XUntypedBuffer xbuf(initial_bytes, cap);
            (void)xbuf.template make<T>();
            return xbuf;
        }

        /// Non-throwing buffer creation (safe in -fno-exceptions builds).
        template <typename T>
        static XResult<XUntypedBuffer> try_create(std::size_t reserve_bytes = 4096) {
            XUntypedBuffer xbuf;
            return detail::try_v_into(xbuf, [&]() -> detail::vstatus {
                XBUFFER_VTRY(xbuf.init_fresh_default_v(reserve_bytes));
                return xbuf.template make_v<T>();
            });
        }

        template <typename T>
        static XResult<XUntypedBuffer> try_create(std::size_t initial_bytes, MaximumCapacity cap) {
            XUntypedBuffer xbuf;
            return detail::try_v_into(xbuf, [&]() -> detail::vstatus {
                XBUFFER_VTRY(xbuf.init_fresh_v(initial_bytes, cap));
                return xbuf.template make_v<T>();
            });
        }

        /// Create the root object. Growth/shrink/save retain its address;
        /// replacing this buffer's storage or destroying it invalidates the pointer.
        template<typename T>
        T* make() { return make_inline<T>(); }

    private:
        template <typename T>
        detail::vstatus make_v() {
            static_assert(detail::member_types_explained_v<T> && is_byte_copy_safe_v<T>,
                "Type is not byte-copy safe. "
                "Allowed: primitives, XString, XVector<T>, XMap<K,V>, XSet<T>, "
                "or structs composed of these.");
            if (!arena()) XBUFFER_VFAIL(XException, XErrc::invalid_state, "make<T>(): buffer has no arena");
            if (arena()->used_end != root_at) {
                XBUFFER_VFAIL(XException, XErrc::invalid_state, "make<T>(): root object already exists. "
                    "Call root<T>() to access the existing object.");
            }
            using StorageT = detail::root_storage_t<T>;
            if constexpr (sizeof(StorageT) > MAX_PAYLOAD)
                XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded, detail::payload_limit_message);
            const size_type root_block = arena_header::block_size(static_cast<std::uint32_t>(sizeof(StorageT)));
            const XErrc room = this->growth_policy() == XGrowPolicy::Explicit ? this->reserve_in_place(root_block)
                                                                              : this->make_room(root_block);
            if (room != XErrc::ok) XBUFFER_VFAIL(XBadAlloc, room, detail::arena_failure_message);
#if XBUFFER_NO_EXCEPTIONS
            const XErrc err = detail::run_fail_soft([&] { (void)detail::construct_root<T>(*this); });
            if (err != XErrc::ok) {
                clear_used_payload();
                XBUFFER_VFAIL(XBadAlloc, err, detail::arena_failure_message);
            }
#else
            (void)detail::construct_root<T>(*this);
#endif
            flags_.typed_root_access_allowed = true;
            this->template bind_root<T>();
            if constexpr (has_schema_name_v<T>) write_fingerprint<T>();
            return detail::vok();
        }
        // make<T>()'s body; reset<T>() inlines it after its reset_arena.
        template<typename T>
        XBUFFER_DETAIL_INLINE T* make_inline() {
            static_assert(detail::member_types_explained_v<T> && is_byte_copy_safe_v<T>,
                "Type is not byte-copy safe. "
                "Allowed: primitives, XString, XVector<T>, XMap<K,V>, XSet<T>, "
                "or structs composed of these.");
            if (!arena()) XBUFFER_THROW(XException(XErrc::invalid_state, "make<T>(): buffer has no arena"));
            if (arena()->used_end != root_at) {
                XBUFFER_THROW(XException(XErrc::invalid_state, "make<T>(): root object already exists. "
                    "Call root<T>() to access the existing object."));
            }
            // A root the smallest slot may not hold: the slot of a small
            // initial size moves to one that does.
            constexpr size_type root_block = arena_header::block_size(sizeof(detail::root_storage_t<T>));
            if constexpr (root_at + root_block > detail::SlotGeometry::payload_bytes(0))
                if (this->growth_policy() != XGrowPolicy::Explicit) (void)this->make_room(root_block);
            auto* result = detail::construct_root<T>(*this);
            flags_.typed_root_access_allowed = true;
            this->template bind_root<T>();
            if constexpr (has_schema_name_v<T>) write_fingerprint<T>();
            return result;
        }

    private:
        // An open pin scope of edit, build or read. Bare (the pin flag,
        // XBufferCore::pin_bare_free): a block made while it is open takes it
        // over and the close exits that block. Counted: entered on the
        // lineage's block (ctl; null when the entry failed), which follows
        // the content if this object moves. f is inlined once after either
        // entry; build once more in its retry.
        struct PinScope {
            XBufferCore* core;
            detail::XCtl* ctl;
            bool bare;
            bool open = true;
            XBUFFER_DETAIL_INLINE PinScope(XBufferCore& owner, detail::XCtl* entered, bool is_bare) noexcept
                : core(&owner), ctl(entered), bare(is_bare) {}
            XBUFFER_DETAIL_INLINE ~PinScope() {
                if (open) (void)close();
            }
            PinScope(const PinScope&) = delete;
            PinScope& operator=(const PinScope&) = delete;
            // Closes the scope. False: a failure was recorded inside it (a
            // counted scope: the buffer's state as the scope ends).
            XBUFFER_DETAIL_INLINE bool close() noexcept {
                open = false;
                if (bare) [[likely]] return core->pin_close_bare();
                return close_counted(core, ctl);
            }
            XBUFFER_DETAIL_NOINLINE static bool close_counted(XBufferCore* core, detail::XCtl* ctl) noexcept {
                const bool ok = core->ok();
                XBUFFER_DETAIL_THREAD_LEAVE(*core);
                XBufferCore::pin_exit(ctl);
                return ok;
            }
        };
        template<typename T>
        T* find_verified_root_ptr() noexcept {
            if (this->template root_is<T>()) [[likely]] return detail::image_root<std::remove_cv_t<T>>(*this);
            if (!flags_.typed_root_access_allowed) return nullptr;
            if (this->root_named() && !matches_schema<T>()) return nullptr;
            return detail::find_root<T>(*this);
        }

        // The root for a pin scope, after room for `expected_growth`. A
        // relocating reservation more than half full moves now, as it cannot
        // inside the scope; other storage grows in place up to its limit, as
        // an Explicit buffer does not grow inside the scope. Room that cannot
        // be made is left to the operation inside.
        template<typename T>
        T* pin_root(size_type expected_growth) {
            size_type want = expected_growth;
            if (!pinned() && moves_at_edit()) {
                const size_type used = arena() ? static_cast<size_type>(arena()->used_end) : 0;
                const size_type limit = reservation_limit();
                if (used > limit / 2) want = std::max(want, limit - used + 1u);
            }
            if (want != 0) (void)this->make_scope_room(want);
            T* root_ptr = find_verified_root_ptr<T>();
            if (!root_ptr) record_error(XErrc::no_root);
            return root_ptr;
        }

    public:
        // The root: when the root key is T's (make<T>(), a verified load of
        // T, reset<T>(), a clone of such a buffer) it is at root_at, read
        // with one compare. Anything else takes the checked path.
        template<typename T>
        T& root() { return root_as<T, false>(); }

        template<typename T>
        const T& root() const { return const_cast<XUntypedBuffer*>(this)->template root<T>(); }  // it writes nothing

    private:
        // `Typed`: for XBuffer<T>, whose buffer without content says so in
        // the terms of that interface.
        template<typename T, bool Typed>
        XBUFFER_DETAIL_INLINE T& root_as() {
            if (this->template root_is<T>()) [[likely]] return *detail::image_root<std::remove_cv_t<T>>(*this);
            return root_checked<T, Typed>();
        }
        XBUFFER_DETAIL_COLD void require_content() const {
            const auto* sm = this->arena();
            if (!sm || sm->used_end <= root_at)
                XBUFFER_THROW(XException(XErrc::no_root, detail::failure_advice(XErrc::no_root)));
        }

        // root<T>()'s checked path, out of line so the inlined compare
        // stays a compare and a load: a root read through another type
        // (same fingerprint, or any type when the root type has no schema
        // name), or a failure.
        template<typename T, bool Typed>
        XBUFFER_DETAIL_NOINLINE T& root_checked() {
            if constexpr (Typed) require_content();
            require_typed_root_access(
                "root<T>(): typed root access requires local construction or load_verified<T>()");
            require_schema_match<T>("root<T>(): schema mismatch for requested root type");
            T* ptr = detail::find_root<T>(*this);
            if (!ptr) {
                XBUFFER_THROW(XException(XErrc::no_root, "root<T>(): no root object in buffer. "
                    "Call make<T>() first or check with has_root<T>()."));
            }
            return *ptr;
        }

    public:
        // ---- proxies and pin scopes (xbuffer_proxy.hpp)

        // A proxy of the root: valid across moves of the payload (and of this
        // XUntypedBuffer object); fail-soft. When the buffer has no root of type
        // T the proxy names nothing, and a write through it records no_root.
        template<typename T>
        XRef<T> ref() noexcept {
            const proxy_detail::RootPath path{root_at};
            if (this->template root_is<T>()) [[likely]]
                if (auto* const ctl = control()) [[likely]] return XRef<T>(proxy_detail::Anchor(ctl), path);
            return XRef<T>(anchor_checked<T>(), path);
        }

    private:
        // ref<T>()'s checked path, out of line as root_checked().
        template<typename T>
        XBUFFER_DETAIL_NOINLINE proxy_detail::Anchor anchor_checked() noexcept {
            auto* const ctl = control();
            if (!ctl) return proxy_detail::Anchor();
            return find_verified_root_ptr<T>() ? proxy_detail::Anchor(ctl) : proxy_detail::Anchor::no_root(ctl);
        }

    public:
        // Proxy transaction: f(XRef<T> root) runs once, and either all of
        // its writes through proxies of this buffer stay or none do. Each
        // 64-byte block a write reaches is saved before its first write
        // (one copy per block; the allocator's blocks too), so a rollback
        // puts the image back as it was, holes included. A touch log gets
        // the blocks written (delta streams send them), not each write.
        //
        // f returns void or bool. ok: f returned (true) and no operation
        // inside failed; the writes stay. Rolled back, with nothing kept:
        // f returned false (aborted); an operation inside failed (its
        // code, as error() would give it; the recorded failure is cleared);
        // f threw (rethrown after the rollback). Refused before f, nothing
        // changed: a recorded failure (its code), no root of T (no_root), a
        // pin scope open (borrowed), a replica that follows deltas, or a
        // transaction already open on this buffer (invalid_state; the open
        // one rolls back), no host memory for the control block or the undo
        // log (host_allocation_failed).
        //
        // Inside f: edit, build and relayout of this buffer are refused
        // with invalid_state (rolls back), and so is a delta of it (send
        // after transact returns). A reset, reload or clone_into of it, or
        // a move or swap of this buffer object, ends the transaction with
        // its writes kept: invalid_state. Plain references from proxies
        // write without saving: write through proxies only. Storage may
        // grow or move inside f as with any proxy write, and a relayout at
        // the maximum works (the rollback restores the image before it). The
        // commit of a transaction that grew may lay the content out again
        // (XBufferCore::layout_pays).
        // Each thread keeps one undo log between transactions (released
        // past 64 MiB); a transaction on another buffer inside f uses one
        // of its own. It is not atomic together with this one.
        template<typename T, typename F>
        [[nodiscard]] XBUFFER_DETAIL_INLINE XStatus transact(F&& f) {
            using R = std::invoke_result_t<F&, XRef<T>&>;
            static_assert(std::is_void_v<R> || std::is_same_v<R, bool>,
                          "transact(f): f must return void or bool (false rolls back)");
            XBUFFER_DETAIL_THREAD_HOLD(*this, "transact()");
            XBUFFER_DETAIL_CHANGE(*this, "transact()");
            detail::TxLog* log = nullptr;
            XRef<T> root;
            if (XStatus refused = tx_enter<T>(log, root); !refused) [[unlikely]] return refused;
#if XBUFFER_NO_EXCEPTIONS
            bool keep = true;
            if constexpr (std::is_void_v<R>) f(root);
            else keep = f(root);
            return tx_leave(*log, keep);
#else
            bool keep = true;
            try {
                if constexpr (std::is_void_v<R>) f(root);
                else keep = f(root);
            } catch (...) {
                tx_unwind(*log);
                throw;
            }
            return tx_leave(*log, keep);
#endif
        }

    private:
        // transact's start: the checks, the root's proxy, the undo log.
        template<typename T>
        XBUFFER_DETAIL_NOINLINE XStatus tx_enter(detail::TxLog*& log, XRef<T>& root) {
            if (!this->ok()) [[unlikely]]
                return detail::failure(this->error(), "transact(): the buffer has a recorded failure (see clear_error())");
            if (this->tx_log()) {
                this->record_error(XErrc::invalid_state);
                return detail::failure(XErrc::invalid_state, "transact(): a transaction is open on this buffer (it rolls back)");
            }
            if (this->pinned())
                return detail::failure(XErrc::borrowed, "transact(): a pin scope (edit, read, build) is open");
            if (this->follows_delta())
                return detail::failure(XErrc::invalid_state, "transact(): a replica follows deltas; write on the sender");
            root.rebind(ref<T>());
            if (this->ctl_refused()) [[unlikely]] {
                this->drop_error();  // (nothing is lost: the caller has the failure)
                return detail::failure(XErrc::host_allocation_failed, "transact(): no memory for the control block");
            }
            if (!root) return detail::failure(XErrc::no_root, "transact(): no verified root object of type T");
            log = detail::tx_thread_log();
            if (!log || log->owner) {
                log = new (std::nothrow) detail::TxLog;
                if (!log) return detail::failure(XErrc::host_allocation_failed, "transact(): no memory for the undo log");
                log->heap = true;
            }
            if (this->tx_begin(*log) != XErrc::ok) {
                tx_free(log);
                return detail::failure(XErrc::host_allocation_failed, "transact(): no memory for the undo log");
            }
            return {};
        }
        // transact's end after f returned: commit, or roll back.
        XBUFFER_DETAIL_NOINLINE XStatus tx_leave(detail::TxLog& log, bool keep) {
            XBUFFER_DETAIL_SCOPE_END(*this, "a transact()");
            if (this->tx_log() != &log) {
                tx_free(&log);
                return detail::failure(XErrc::invalid_state,
                                       "transact(): the content was replaced or moved inside f; its writes stay");
            }
            if (const XErrc failed = this->error(); failed != XErrc::ok) [[unlikely]] {
                XError result = detail::failure(failed, "transact(): an operation inside f failed; rolled back: ",
                                                this->error_message());
                this->tx_rollback();
                tx_free(&log);
                return result;
            }
            if (!keep) {
                this->tx_rollback();
                tx_free(&log);
                return detail::failure(XErrc::aborted, "transact(): f returned false; rolled back");
            }
            this->tx_commit();
            tx_free(&log);
            return {};
        }
        // f threw: roll back (when the transaction is still this buffer's).
        XBUFFER_DETAIL_COLD void tx_unwind(detail::TxLog& log) noexcept {
            XBUFFER_DETAIL_SCOPE_END(*this, "a transact()");
            if (this->tx_log() == &log) this->tx_rollback();
            tx_free(&log);
        }
        static void tx_free(detail::TxLog* log) noexcept {
            if (log && log->heap) delete log;
        }

    public:

        // Pin scope: f(T& root) with plain references at plain speed. The
        // payload grows while it runs and no byte of it moves; the scope's end
        // may move it (a movable slot that was too small). A relocating
        // reservation cannot go past its end inside a scope (`borrowed`), so it
        // moves at the entry when more than half of it is used. The end of a
        // scope refused with `borrowed` moves the buffer to storage with the
        // room it asked for: the same scope works when it is run again. An
        // Explicit buffer does not grow inside a scope (`out_of_storage`). On
        // entry the buffer makes room for `expected_growth` bytes, on every kind of
        // storage. That, and the end of a scope that grew, lays the content out
        // again when half of the used bytes are free (XBufferCore::layout_pays:
        // plain references from before dangle). False when an operation inside failed (the first failure is
        // error()); that operation has no effect, and with exceptions the rest
        // of f is skipped. f may not return a pointer, reference, string_view or
        // span.
        template<typename T, typename F>
        [[nodiscard("edit() returns false when a change in it failed, or when an earlier failure kept it from "
                    "running: see error_message() and clear_error()")]]
        XBUFFER_DETAIL_INLINE bool edit(F&& f, size_type expected_growth = 0) {
            using R = std::invoke_result_t<F&, T&>;
            static_assert(std::is_void_v<R>,
                "edit(f): f must return void (a value made inside may point into the payload; "
                "use read(f) to compute a value)");
            XBUFFER_DETAIL_CHANGE(*this, "edit()");
            // Fast entry: no growth asked, the root key is T's and nothing
            // has to happen first (edit_quiet: no block, no open scope, a
            // payload that stays put). The scope is bare.
            ScopeEntry<T> entry;
            if (expected_growth == 0 && this->template root_is<T>() && this->edit_quiet()) [[likely]] {
                entry = {detail::image_root<std::remove_cv_t<T>>(*this), nullptr};
                this->pin_open_bare();
            } else {
                entry = edit_enter<T>(expected_growth);
                if (!entry.root) return false;
            }
#if XBUFFER_NO_EXCEPTIONS
            PinScope scope(*this, entry.ctl, entry.ctl == nullptr);
            detail::run_fail_soft([&] { f(*entry.root); },
                                  [&](XErrc code, const char* text) { record_error(code, text); });
            XBUFFER_DETAIL_SCOPE_END(*this, "an edit() scope");
            return scope.close();
#else
            try {
                f(*entry.root);
            } catch (...) {
                return edit_catch_and_close(entry.ctl);
            }
            XBUFFER_DETAIL_SCOPE_END(*this, "an edit() scope");
            if (entry.ctl == nullptr) [[likely]] return this->pin_close_bare();
            return PinScope::close_counted(this, entry.ctl);
#endif
        }

    private:
#if !XBUFFER_NO_EXCEPTIONS
        XBUFFER_DETAIL_COLD bool edit_catch_and_close(detail::XCtl* ctl) {
            XBUFFER_DETAIL_SCOPE_END(*this, "an edit() scope");
            try {
                throw;
            } catch (const XException& e) {
                record_error(e.code() == XErrc::unspecified ? XErrc::out_of_storage : e.code(), e.what());
            } catch (const std::bad_alloc&) {
                record_error(XErrc::host_allocation_failed);
            } catch (...) {
                if (ctl == nullptr) (void)this->pin_close_bare();
                else (void)PinScope::close_counted(this, ctl);
                throw;
            }
            if (ctl == nullptr) return this->pin_close_bare();
            return PinScope::close_counted(this, ctl);
        }
#endif
        // An entered scope of edit or build: the root, and the block the
        // scope counts on (null: a bare scope). A null root: nothing entered.
        template<typename T>
        struct ScopeEntry {
            T* root;
            detail::XCtl* ctl;
        };
        // edit's entry when something has to happen first: a failed buffer
        // refuses, a payload that may move moves (pin_root), a nested scope
        // counts on the lineage's block.
        template<typename T>
        XBUFFER_DETAIL_NOINLINE ScopeEntry<T> edit_enter(size_type expected_growth) {
            if (!ok()) return {nullptr, nullptr};
            if (this->tx_log()) [[unlikely]] return refuse_in_transaction<T>();
            T* root_ptr = pin_root<T>(expected_growth);
            if (!root_ptr) return {nullptr, nullptr};
            detail::XCtl* const ctl = pin_enter();
            if (!ctl) return {nullptr, nullptr};
            return {root_ptr, ctl};
        }

    public:

        // A message in one step, for senders that fill a new one each time:
        // reset<T>(), then f(T& root) in a pin scope on the fresh root (no
        // root lookup, and no entry move: the emptied payload is at its
        // smallest). Otherwise as edit<T>(f, expected_growth); f must return
        // void. A failed buffer starts over (reset clears the failure).
        //
        // A Relocating buffer whose reservation proves too small is built
        // again: reset, a reservation of at least twice the size reached,
        // and f once more, until it fits or the buffer is at its maximum. So
        // f may run more than once and must only write into the buffer. The
        // larger reservation stays, so a reused buffer pays once.
        template<typename T, typename F>
        [[nodiscard("build() returns false when the message was not built: see error_message()")]]
        XBUFFER_DETAIL_INLINE bool build(F&& f, size_type expected_growth = 0) {
            using R = std::invoke_result_t<F&, T&>;
            static_assert(std::is_void_v<R>,
                "build(f): f must return void (a value made inside may point into the payload; "
                "use read(f) to compute a value)");
            XBUFFER_DETAIL_CHANGE(*this, "build()");
            // Each message of a stream: the root key is T's and a bare scope
            // may open (no block, so no end of lineage either).
            ScopeEntry<T> entry;
            if (expected_growth == 0 && this->pin_bare_free() && this->template root_is<T>()) [[likely]] {
                entry = {&reset_same_root<T, false>(), nullptr};
                this->pin_open_bare();
            } else {
                entry = build_enter<T>(expected_growth);
                if (!entry.root) return build_again<T>(f);
            }
            PinScope scope(*this, entry.ctl, entry.ctl == nullptr);
            detail::run_fail_soft([&] { f(*entry.root); },
                                  [&](XErrc code, const char* text) { record_error(code, text); });
            XBUFFER_DETAIL_SCOPE_END(*this, "a build() scope");
            if (scope.close()) [[likely]] return true;
            return build_again<T>(f);
        }

    private:
        // A reset<T>() for the cold paths below, out of line.
        template<typename T>
        XBUFFER_DETAIL_NOINLINE T& reset_cold() {
            return reset<T>();
        }
        // build's entry after reset<T>(): a bare scope when one may open and
        // no growth is asked, else edit's. The fresh root, or null with
        // nothing entered.
        template<typename T>
        XBUFFER_DETAIL_NOINLINE ScopeEntry<T> build_enter(size_type expected_growth) {
            if (this->tx_log()) [[unlikely]] return refuse_in_transaction<T>();
            T* fresh = &reset_cold<T>();
            if (expected_growth == 0 && this->pin_bare_free()) {
                this->pin_open_bare();
                return {fresh, nullptr};
            }
            return edit_enter<T>(expected_growth);
        }
        // edit or build inside a transaction (plain references write
        // without saving): refused, and the transaction rolls back.
        template<typename T>
        XBUFFER_DETAIL_COLD ScopeEntry<T> refuse_in_transaction() noexcept {
            this->record_error(XErrc::invalid_state);
            return {nullptr, nullptr};
        }
        // A failure a larger reservation can cure: the scope could not move
        // the payload, and its close did (`moved`) or the buffer can still
        // grow.
        bool build_outgrew(bool moved) const noexcept {
            const XErrc e = error();
            if ((e != XErrc::out_of_storage && e != XErrc::borrowed) || this->pinned()) return false;
            return moved || (!this->address_stable() && reservation_limit() < maximum_capacity());
        }
        // build's later attempts (at most 16) while a larger reservation can
        // cure the failure: the one the scope's close moved to, else one of
        // at least twice the size reached, then build's entry and f again
        // (its one other copy).
        template<typename T, typename F>
        XBUFFER_DETAIL_NOINLINE bool build_again(F& f) {
            for (int attempt = 0; attempt < 16; ++attempt) {
                const bool moved = this->take_refused_room();
                if (!build_outgrew(moved)) return false;
                const size_type limit = reservation_limit();
                const size_type reached = arena() ? static_cast<size_type>(arena()->used_end) : 0;
                (void)reset_cold<T>();
                const size_type target = std::min<size_type>(std::max(limit, reached) * 2u, maximum_capacity());
                const size_type used = arena() ? static_cast<size_type>(arena()->used_end) : 0;
                if (!moved && (target <= used || make_room(target - used) != XErrc::ok || reservation_limit() <= limit)) {
                    record_error(XErrc::out_of_storage);
                    return false;
                }
                const ScopeEntry<T> entry = build_enter<T>(0);
                if (!entry.root) continue;
                PinScope scope(*this, entry.ctl, entry.ctl == nullptr);
                detail::run_fail_soft([&] { f(*entry.root); },
                                      [&](XErrc code, const char* text) { record_error(code, text); });
                XBUFFER_DETAIL_SCOPE_END(*this, "a build() scope");
                if (scope.close()) return true;
            }
            return false;
        }

    public:

        // Read-only pin scope: returns f(const T& root). The result may not
        // be (or hold) a pointer, reference, string_view or span.
        template<typename T, typename F>
        decltype(auto) read(F&& f) { return read_as<T, false>(std::forward<F>(f)); }

        // read(f) through a const buffer: it writes nothing in the buffer, so
        // several threads may read one at the same time while none changes it.
        // Not a pin scope, so f must not change the buffer another way either.
        template<typename T, typename F>
        auto read(F&& f) const { return read_as<T, false>(std::forward<F>(f)); }

    private:
        template<typename T, bool Typed, typename F>
        decltype(auto) read_as(F&& f) {
            using R = std::invoke_result_t<F&, const T&>;
            static_assert(!proxy_detail::escapes<std::remove_cv_t<R>>::value && !std::is_reference_v<R>,
                "read(f): f may not return a pointer, reference, string_view or span "
                "(it would point into the payload after the scope)");
            const T& root_ref = root_as<T, Typed>();
            const bool bare = this->pin_bare_free();
            detail::XCtl* entered = nullptr;
            if (bare) [[likely]] this->pin_open_bare();
            else entered = read_enter();
            PinScope scope(*this, entered, bare);
            if constexpr (std::is_void_v<R>) {
                f(root_ref);
            } else {
                return R(f(root_ref));
            }
        }

        template<typename T, bool Typed, typename F>
        auto read_as(F&& f) const {
            using R = std::invoke_result_t<F&, const T&>;
            static_assert(!proxy_detail::escapes<std::remove_cv_t<R>>::value && !std::is_reference_v<R>,
                "read(f): f may not return a pointer, reference, string_view or span "
                "(it would point into the payload after the read)");
            XBUFFER_DETAIL_READ_HOLD(*this);
            return static_cast<R>(f(const_cast<XUntypedBuffer*>(this)->template root_as<T, Typed>()));  // also for void
        }

        // read's scope on a lineage with a block, or nested in another
        // scope: counted on the block (null: not entered).
        XBUFFER_DETAIL_NOINLINE detail::XCtl* read_enter() noexcept {
            return pin_enter();
        }

    public:

        template<typename T>
        bool has_root() const {
            if (this->root_named() && !matches_schema<T>()) return false;
            return detail::find_root<T>(const_cast<XUntypedBuffer&>(*this)) != nullptr;  // it writes nothing
        }

        template<typename T>
        XArenaAllocator<T> allocator() {
            static_assert(detail::member_types_explained_v<T> && is_byte_copy_safe_v<T>,
                "Type is not byte-copy safe.");
            return XArenaAllocator<T>(this->arena());
        }

        // The binding is T's: a root of a type with a schema name was made or
        // loaded, and the image header holds T's fingerprint.
        template <typename T>
        bool matches_schema() const {
            if (!this->root_named()) return false;
            if constexpr (!has_schema_name_v<T>) {
                return false;
            } else {
                return holds_fingerprint<T>();
            }
        }

        std::span<const std::byte> bytes() const noexcept {
            const auto image = this->image_bytes();
            return std::span<const std::byte>(reinterpret_cast<const std::byte*>(image.data()), image.size());
        }

        // Serialize with normalized transport semantics: preserve the live object graph,
        // but compact away spare tail capacity before emitting bytes.
        // Inside a transaction the length stays (a rollback writes the old
        // image into it): the image is the used bytes all the same.
        std::string save() {
            this->refuse_pinned_emit("save()");
            const XBufferCore::WholeImage whole(*this);
            XBUFFER_VREQUIRE(whole.status());
            const bool in_tx = this->tx_log() != nullptr;
            if (!in_tx) [[likely]] this->shrink_to_fit();
            const char* base = static_cast<const char*>(this->get_address());
            std::size_t exact_size = this->raw_size();
            if (in_tx) [[unlikely]] exact_size = (std::min)(exact_size, std::size_t(this->arena()->used_end));
            return exact_size == 0 ? std::string{} : std::string(base, exact_size);
        }

        template <typename T>
        void save_verified_into(std::string& out, XSaveOptions options = {}) {
            this->refuse_pinned_emit("save_verified<T>()", &out);
            if (refuse_block_failure(out)) return;
            detail::VerifiedPathsAccess::save_into<T>(*this, out, options);
        }

        /// Non-throwing save_verified_into (safe in -fno-exceptions builds).
        template <typename T>
        XStatus try_save_verified_into(std::string& out, XSaveOptions options = {}) {
            return detail::try_v([&]() -> detail::vstatus {
                XBUFFER_VTRY(this->refuse_pinned_emit_v("save_verified<T>()", &out));
                if (this->block_failed()) [[unlikely]] return this->refuse_failed_emit_v_slow(out);
                return detail::VerifiedPathsAccess::save_into_v<T>(*this, out, options);
            });
        }

        /// Non-throwing save_verified (safe in -fno-exceptions builds).
        template <typename T>
        XResult<std::string> try_save_verified(XSaveOptions options = {}) {
            std::string out;
            return detail::try_v_into(out, [&]() -> detail::vstatus {
                XBUFFER_VTRY(this->refuse_pinned_emit_v("save_verified<T>()", &out));
                if (this->block_failed()) [[unlikely]] return this->refuse_failed_emit_v_slow(out);
                return detail::VerifiedPathsAccess::save_into_v<T>(*this, out, options);
            });
        }

        // The buffer's own bytes, when they are the wire save_verified<T>(options)
        // would write now; nullopt when that wire is not the image as it
        // stands (it would be compacted or skip a free run, the free state is
        // incomplete), without a root of T, with a recorded failure, on a
        // big-endian host, inside a pin scope of a quarantine build, and inside
        // one that grew past the buffer's slot (its image lies in parts). Never
        // allocates, moves, writes or reports. The common case reads the owner's
        // first cache line, its control block pointer and the image header, all
        // in line; the rest is image_is_wire.
        template <typename T>
        [[nodiscard]] XBUFFER_DETAIL_INLINE std::optional<XBorrowedWire> borrow_wire(XSaveOptions options = {}) noexcept {
            static_assert(::xbuffer::detail::explain_wire_admission<std::remove_cvref_t<T>>(),
                "borrow_wire<T>() requires an admitted fixed-schema wire type.");
            XBUFFER_DETAIL_CHECK_SENT_IMAGE(T);
            XBUFFER_DETAIL_THREAD_USE(*this, "borrow_wire()");
            if constexpr (detail::host_big_endian) {
                (void)options;
                return std::nullopt;
            } else {
                if constexpr (detail::pin_quarantine)
                    if (this->pinned()) return std::nullopt;
                this->release_held();
                if (this->block_failed() || !this->template root_is<T>()) [[unlikely]] return std::nullopt;
                const auto* image = static_cast<const char*>(this->get_address());
                const auto* arena = std::launder(reinterpret_cast<const arena_header*>(image));
                const std::size_t used = arena->used_end;
                if constexpr (detail::save_self_check)
                    if (arena->magic != image_magic || used < root_at || used > this->get_size()) return std::nullopt;
                if ((this->send_flags_clear() && arena->free_bytes < detail::wire_auto_compact_min_free &&
                     used < detail::wire_spare_scan_min) ||
                    detail::VerifiedPathsAccess::image_is_wire<T>(*this, options.emission)) [[likely]]
                    return XBorrowedWire(*this, image, used);
                return std::nullopt;
            }
        }

        // The same bytes always, for a caller with a string to spare: borrowed
        // when possible, else saved into `scratch` by save_verified_into (its
        // results and errors).
        template <typename T>
        [[nodiscard]] XBorrowedWire borrow_wire(std::string& scratch, XSaveOptions options = {}) {
            if (auto wire = borrow_wire<T>(options)) [[likely]] return std::move(*wire);
            save_verified_into<T>(scratch, options);
            return XBorrowedWire(*this, scratch.data(), scratch.size());
        }

        /// Non-throwing borrow_wire(scratch) (safe in -fno-exceptions builds).
        template <typename T>
        [[nodiscard]] XResult<XBorrowedWire> try_borrow_wire(std::string& scratch, XSaveOptions options = {}) {
            if (auto wire = borrow_wire<T>(options)) [[likely]] return XResult<XBorrowedWire>(std::move(*wire));
            if (XStatus saved = try_save_verified_into<T>(scratch, options); !saved) [[unlikely]] return std::move(saved).error();
            return XResult<XBorrowedWire>(XBorrowedWire(*this, scratch.data(), scratch.size()));
        }

        // Compacted wire by direct traversal: preorder blocks, strings of at
        // most 10 bytes inline, no holes, capacity == size except the bounded
        // slack of XCompactOptions (slack_div = 0: the canonical, smallest
        // wire). Same checks as save_verified; the source is unchanged. Every
        // receiver accepts it.
        template <typename T>
        XBUFFER_DETAIL_INLINE void save_compact_into(std::string& out, XCompactOptions options = {}) {
            XBUFFER_DETAIL_THREAD_USE(*this, "save_compact()");
            if (refuse_failed_emit(out)) return;
            if (detail::VerifiedPathsAccess::try_save_compact_into<T>(*this, out, options.slack_div)) [[likely]]
                return;
            save_compact_into_checked<T>(out, options);
        }

        /// Non-throwing save_compact_into (safe in -fno-exceptions builds).
        template <typename T>
        XStatus try_save_compact_into(std::string& out, XCompactOptions options = {}) {
            XBUFFER_DETAIL_THREAD_USE(*this, "save_compact()");
            return detail::try_v([&]() -> detail::vstatus {
                XBUFFER_VTRY(refuse_failed_emit_v(out));
                if (detail::VerifiedPathsAccess::try_save_compact_into<T>(*this, out, options.slack_div)) [[likely]]
                    return detail::vok();
                return save_compact_into_checked_v<T>(out, options);
            });
        }

        // Composes a wire from parts: the wire save_compact_into would write
        // after `*a.target = *a.source` for every assignment (sources read as
        // they were), without changing this buffer or any source. Targets are
        // distinct, non-overlapping member subobjects of the root (not inside
        // a container); their padding is written as zero. Throws XException
        // on a bad or missing target or source, or past the wire limit; out
        // is then empty. With XBUFFER_SAVE_SELF_CHECK it also refuses an
        // output that meets an input, untouched, and reads the inputs before
        // growing the output.
        template <typename T, typename A0, typename... A>
        void save_compact_into(std::string& out, XCompactOptions options, const XAssign<A0>& first,
                               const XAssign<A>&... rest) {
            if constexpr (detail::save_self_check) {
                XBUFFER_VREQUIRE(save_compact_at_checked_v<false, T>(out, 0, options, first, rest...));
            } else {
                if (refuse_failed_emit(out)) return;
                XBUFFER_VREQUIRE(save_composed_into_checked_v<T>(out, options, first, rest...));
            }
        }

        /// Non-throwing composed save_compact_into (safe in -fno-exceptions builds).
        template <typename T, typename A0, typename... A>
        XStatus try_save_compact_into(std::string& out, XCompactOptions options, const XAssign<A0>& first,
                                      const XAssign<A>&... rest) {
            return detail::try_v([&]() -> detail::vstatus {
                if constexpr (detail::save_self_check) {
                    return save_compact_at_checked_v<false, T>(out, 0, options, first, rest...);
                } else {
                    XBUFFER_VTRY(refuse_failed_emit_v(out));
                    return save_composed_into_checked_v<T>(out, options, first, rest...);
                }
            });
        }

        /// Writes the compact wire save_compact_into would write (after the
        /// assignments, if any) into caller storage and returns its size. A
        /// larger wire leaves `out` untouched and returns the size it
        /// needs; an empty span asks for the size. An output that meets
        /// this buffer or an input is refused (invalid_state), untouched.
        /// Experimental (USER_GUIDE section 9).
        template <typename T, typename... M>
        [[nodiscard]] std::size_t save_compact_into(std::span<char> out, XCompactOptions options = {},
                                                    const XAssign<M>&... assigns) {
            std::size_t size = 0;
            XBUFFER_VREQUIRE(save_compact_span_checked_v<T>(out, options, size, assigns...));
            return size;
        }

        /// Non-throwing span save_compact_into (safe in -fno-exceptions builds).
        template <typename T, typename... M>
        [[nodiscard]] XResult<std::size_t> try_save_compact_into(std::span<char> out, XCompactOptions options = {},
                                                                 const XAssign<M>&... assigns) {
            std::size_t size = 0;
            return detail::try_v_into(size, [&]() -> detail::vstatus {
                return save_compact_span_checked_v<T>(out, options, size, assigns...);
            });
        }

        /// The same at `offset` of `out`, after the caller's bytes (offset
        /// == out.size() appends); returns the wire's size and out ends
        /// with the wire. An offset past the end or an output meeting an
        /// input leaves out untouched; any other failure cuts out to
        /// `offset`. Inputs are read before out grows. Experimental
        /// (USER_GUIDE section 9).
        template <typename T, typename... M>
        [[nodiscard]] std::size_t save_compact_at(std::string& out, std::size_t offset, XCompactOptions options = {},
                                                  const XAssign<M>&... assigns) {
            XBUFFER_VREQUIRE(save_compact_at_checked_v<true, T>(out, offset, options, assigns...));
            return out.size() - offset;
        }

        /// Non-throwing save_compact_at (safe in -fno-exceptions builds).
        template <typename T, typename... M>
        [[nodiscard]] XResult<std::size_t> try_save_compact_at(std::string& out, std::size_t offset,
                                                               XCompactOptions options = {},
                                                               const XAssign<M>&... assigns) {
            std::size_t size = 0;
            return detail::try_v_into(size, [&]() -> detail::vstatus {
                XBUFFER_VTRY(save_compact_at_checked_v<true, T>(out, offset, options, assigns...));
                size = out.size() - offset;
                return detail::vok();
            });
        }

        template <typename T>
        std::string save_compact(XCompactOptions options = {}) {
            std::string out;
            save_compact_into<T>(out, options);
            return out;
        }

        /// Non-throwing save_compact (safe in -fno-exceptions builds).
        template <typename T>
        XResult<std::string> try_save_compact(XCompactOptions options = {}) {
            XBUFFER_DETAIL_THREAD_USE(*this, "save_compact()");
            std::string out;
            return detail::try_v_into(out, [&]() -> detail::vstatus {
                XBUFFER_VTRY(refuse_failed_emit_v(out));
                if (detail::VerifiedPathsAccess::try_save_compact_into<T>(*this, out, options.slack_div)) [[likely]]
                    return detail::vok();
                return save_compact_into_checked_v<T>(out, options);
            });
        }

        // If a host allocation failure (or an unverified load) left the free
        // state incomplete, recompute it exactly from the live graph.
        template <typename T>
        void ensure_hole_table(const T& root) {
            XBUFFER_VREQUIRE(ensure_hole_table_v(root));
        }

        template <typename T>
        detail::vstatus ensure_hole_table_v(const T& root, bool* listed = nullptr) {
            if (this->free_table_complete() || this->split()) return detail::vok();
            std::vector<WireHole> holes;
            XBUFFER_VTRY(detail::verify_structural_wire_graph(root, *this, default_memory_resource(),
                                                              nullptr, 0, false, &holes));
            return this->replace_free_blocks_v(holes, listed);
        }

        // The wire header of this image as T's: the image's own header with
        // T's fingerprint.
        template <typename T>
        XWireHeader image_wire_header() const {
            // The used extent: used_end, at least the header, at most the
            // logical length.
            const auto* sm = this->arena();
            const auto used = std::min<std::uint64_t>(
                std::max<std::uint64_t>(sm->used_end, sizeof(arena_header)), this->raw_size());
            return detail::make_wire_header<T>(used, sm->free_dir, sm->free_bytes);
        }

        template <typename T>
        XBUFFER_DETAIL_INLINE std::string save_verified(XSaveOptions options = {}) {
            static_assert(::xbuffer::detail::explain_wire_admission<std::remove_cvref_t<T>>(),
                "save_verified<T>() requires an admitted fixed-schema wire type.");
            XBUFFER_DETAIL_CHECK_SENT_IMAGE(T);
            this->refuse_pinned_emit("save_verified<T>()");
            if (!this->block_failed() && this->template root_is<T>() && this->send_flags_clear()) [[likely]] {
                const auto* image = static_cast<const char*>(this->get_address());
                const auto* arena = std::launder(reinterpret_cast<const arena_header*>(image));
                const std::size_t used = arena->used_end;
                constexpr std::size_t fast_max = std::size_t(1) << 20;
                bool direct = used < fast_max;
                if (direct) {
                    if (options.emission == XWireEmission::automatic) {
                        direct = arena->free_bytes < detail::wire_auto_compact_min_free;
                        if (direct && used >= detail::wire_spare_scan_min) {
                            if constexpr (detail::compact_direct_supported<T>()) {
                                if (detail::VerifiedPathsAccess::auto_compact(*this, detail::root_type_ops<T>, true)) [[unlikely]]
                                    direct = false;
                            }
                        }
                    } else if (options.emission == XWireEmission::free_runs) {
                        direct = arena->free_bytes < detail::wire_auto_compact_min_free;
                    }
                }
                if (direct) [[likely]] {
                    if constexpr (detail::save_self_check) {
                        if (arena->magic != image_magic || used < root_at || used > this->raw_size())
                            XBUFFER_THROW(XException(XErrc::invalid_payload_header,
                                                     "save_verified<T>(): payload header mismatch"));
                    }
                    return std::string(image, used);
                }
            }
            return save_verified_general<T>(options);
        }

        template <typename T>
        static XUntypedBuffer load(XByteView data, std::optional<MaximumCapacity> cap = std::nullopt) {
            return load_verified<T>(data, cap);
        }

        // `upstream` gives the validation bitmaps of a payload above 32 KiB
        // (one block per call; a fresh context and bitmaps every call). It
        // must be non-null and outlive this synchronous call.
        template <typename T>
        static XUntypedBuffer load_verified(XByteView data,
                                     std::optional<MaximumCapacity> cap = std::nullopt,
                                     XMemoryResource* upstream = default_memory_resource()) {
            XUntypedBuffer xbuf;
            XBUFFER_VREQUIRE(xbuf.load_verified_v<T>(data, cap, upstream));
            return xbuf;
        }

        /// load_verified without exceptions: the buffer, or the code and
        /// message load_verified would have thrown, with the same
        /// admission and verification. Also in builds without exceptions.
        template <typename T>
        static XResult<XUntypedBuffer> try_load_verified(XByteView data,
                                                  std::optional<MaximumCapacity> cap = std::nullopt,
                                                  XMemoryResource* upstream = default_memory_resource()) {
            return detail::try_v_emplace<XUntypedBuffer>([&](XUntypedBuffer& xbuf) {
                return xbuf.load_verified_v<T>(data, cap, upstream);
            });
        }

        /// Verified load INTO this buffer, reusing its mapping, maximum
        /// capacity and owner registration. Admission and verification are
        /// those of load_verified<T>(wire, this buffer's MaximumCapacity).
        /// Every reference, pointer and span into the previous content is
        /// invalidated; proxies re-resolve. On failure the exception
        /// propagates and the buffer is left empty without typed root access
        /// (root<T>() throws) until a successful reload_verified or
        /// reset<T>(). Committed pages are kept (reclaim_tail_pages()).
        /// Validation scratch for payloads above 32 KiB stays with this
        /// buffer (or release_reload_scratch()), so a reload loop does not
        /// allocate per message; a non-null `upstream` gives it instead, one
        /// block per call.
        template <typename T>
        void reload_verified(XByteView data, XMemoryResource* upstream = nullptr) {
            XBUFFER_VREQUIRE(reload_into<T>(data, upstream));
        }

        /// reload_verified without exceptions: ok, or the code and message it
        /// would have thrown; the buffer is left as reload_verified leaves
        /// it.
        template <typename T>
        XStatus try_reload_verified(XByteView data, XMemoryResource* upstream = nullptr) {
            return detail::try_v([&] { return reload_into<T>(data, upstream); });
        }

        /// Returns the retained reload scratch words to the host allocator.
        void release_reload_scratch() noexcept {
            if (reload_scratch_) reload_scratch_->release();
        }

    private:
        template <typename T>
        XBUFFER_DETAIL_NOINLINE std::string save_verified_general(XSaveOptions options) {
            {
                std::string refused;
                if (refuse_failed_emit(refused)) return refused;
            }
            require_typed_root_access("save_verified<T>(): unverified payload cannot be relabeled as verified");
            require_schema_match<T>("save_verified<T>(): schema mismatch for requested root type");
            XBufferCore::WholeImage whole(*this);
            XBUFFER_VREQUIRE(whole.status());
            bool listed = true;
            if (this->incomplete_in_scope()) [[unlikely]]
                XBUFFER_VREQUIRE(detail::VerifiedPathsAccess::complete_in_scope_v(*this, whole, detail::root_type_ops<T>, &listed));
            auto* root_ptr = detail::find_root<T>(*this);
            if (!root_ptr) {
                XBUFFER_THROW(XException(XErrc::no_root, "save_verified<T>(): no root object of requested type"));
            }
            if constexpr (detail::compact_direct_supported<T>()) {
                // Free blocks that cannot be listed (no room for the directory
                // at the maximum): the compact wire has none.
                XBUFFER_VREQUIRE(ensure_hole_table_v(*root_ptr, &listed));
                if (!listed) [[unlikely]] return save_compact<T>(XCompactOptions{.slack_div = 0});
            } else {
                ensure_hole_table(*root_ptr);
            }
            const char* base = static_cast<const char*>(this->get_address());
            const auto header = image_wire_header<T>();
            if (options.emission == XWireEmission::automatic) {
                // The free bytes alone, or the whole choice (watched heads,
                // the root's own spare from wire_spare_scan_min used bytes).
                if constexpr (detail::compact_direct_supported<T>())
                    if (detail::wire_prefers_compact(header.used_bytes, header.free_bytes) ||
                        ((spare_watched() || header.used_bytes >= detail::wire_spare_scan_min) &&
                         detail::VerifiedPathsAccess::auto_compact(*this, detail::root_type_ops<T>,
                                                                   this->template root_is<T>())))
                        return save_compact<T>();
                options.emission = XWireEmission::free_runs;
            }
            detail::WireGaps gaps;
            if (options.emission == XWireEmission::free_runs) gaps = detail::wire_free_runs(*this, header.used_bytes);
            const auto output_size = detail::wire_free_run_size(header.used_bytes, gaps);
            std::string out;
            if (output_size > out.max_size())
                XBUFFER_THROW(std::length_error("save_verified<T>(): output size exceeds string limit"));
#if defined(__cpp_lib_string_resize_and_overwrite) && __cpp_lib_string_resize_and_overwrite >= 202110L
            out.resize_and_overwrite(output_size, [&](char* output, std::size_t) noexcept {
                return detail::write_wire(output, header, base, options.emission, gaps);
            });
#else
            detail::write_wire_string_cxx20(out, output_size, header, base, options.emission, gaps);
#endif
            return out;
        }

        // save_compact_into past its reused-output path: the full checks,
        // then the general writer (measure, reserve, write).
        template <typename T>
        XBUFFER_DETAIL_NOINLINE void save_compact_into_checked(std::string& out, XCompactOptions options) {
            XBUFFER_VREQUIRE(save_compact_into_checked_v<T>(out, options));
        }

        template <typename T>
        XBUFFER_DETAIL_NOINLINE detail::vstatus save_compact_into_checked_v(std::string& out, XCompactOptions options) {
            XBUFFER_VTRY(require_typed_root_access_v("save_compact<T>(): unverified payload cannot be relabeled as verified"));
            XBUFFER_VTRY(require_schema_match_v<T>("save_compact<T>(): schema mismatch for requested root type"));
            if (!detail::find_root<T>(*this))
                XBUFFER_VFAIL(XException, XErrc::no_root, "save_compact<T>(): no root object of requested type");
            return detail::VerifiedPathsAccess::save_compact_into_v<T>(*this, out, options);
        }

        // The typed-root checks of save_compact<T>(), past the fast test.
        template <typename T>
        XBUFFER_DETAIL_INLINE detail::vstatus compact_root_v() {
            if (this->template root_is<T>()) [[likely]] return detail::vok();
            XBUFFER_VTRY(require_typed_root_access_v("save_compact<T>(): unverified payload cannot be relabeled as verified"));
            XBUFFER_VTRY(require_schema_match_v<T>("save_compact<T>(): schema mismatch for requested root type"));
            if (!detail::find_root<T>(*this))
                XBUFFER_VFAIL(XException, XErrc::no_root, "save_compact<T>(): no root object of requested type");
            return detail::vok();
        }

        // The recorded failure, without touching any output.
        XBUFFER_DETAIL_NOINLINE detail::vstatus recorded_emit_failure_v() {
            std::string discard;
            return refuse_failed_emit_v(discard);
        }

        template <typename T, typename... M>
        XBUFFER_DETAIL_NOINLINE detail::vstatus save_compact_span_checked_v(std::span<char> out, XCompactOptions options,
                                                                            std::size_t& size, const XAssign<M>&... assigns) {
            if (this->emit_failed()) [[unlikely]] return recorded_emit_failure_v();
            XBUFFER_VTRY(compact_root_v<T>());
            return detail::VerifiedPathsAccess::save_compact_span_v<T>(*this, sizeof(*this), out, options, size, assigns...);
        }

        // At: save_compact_at (its messages); else the composing
        // save_compact_into of self-check builds (offset 0).
        template <bool At, typename T, typename... M>
        XBUFFER_DETAIL_NOINLINE detail::vstatus save_compact_at_checked_v(std::string& out, std::size_t offset,
                                                                          XCompactOptions options,
                                                                          const XAssign<M>&... assigns) {
            if (offset > out.size())
                XBUFFER_VFAIL(XException, XErrc::invalid_argument, "save_compact_at: offset past the end of the string");
            XBUFFER_VTRY(detail::VerifiedPathsAccess::compact_output_disjoint_v<At>(*this, sizeof(*this), out, assigns...));
            XBUFFER_ROLLBACK_BEGIN
                if (this->emit_failed()) [[unlikely]] XBUFFER_VTRY(recorded_emit_failure_v());
                XBUFFER_VTRY(compact_root_v<T>());
                XBUFFER_VTRY(detail::VerifiedPathsAccess::save_compact_at_v<At, T>(*this, out, offset, options, assigns...));
            XBUFFER_ROLLBACK_END(out.resize(offset))
            return detail::vok();
        }

        template <typename T, typename A0, typename... A>
        XBUFFER_DETAIL_NOINLINE detail::vstatus save_composed_into_checked_v(
            std::string& out, XCompactOptions options, const XAssign<A0>& first, const XAssign<A>&... rest) {
            XBUFFER_ROLLBACK_BEGIN
                XBUFFER_VTRY(require_typed_root_access_v("save_compact<T>(): unverified payload cannot be relabeled as verified"));
                XBUFFER_VTRY(require_schema_match_v<T>("save_compact<T>(): schema mismatch for requested root type"));
                if (!detail::find_root<T>(*this))
                    XBUFFER_VFAIL(XException, XErrc::no_root, "save_compact<T>(): no root object of requested type");
            XBUFFER_ROLLBACK_END(out.clear())
            return detail::VerifiedPathsAccess::save_composed_into_v<T>(*this, out, options, first, rest...);
        }

        // upstream == nullptr: this buffer's reload scratch. The small
        // image's in-place path is inline at the caller (a receive loop);
        // any other wire takes reload_into_general. `fresh`: the
        // XReceiver's capacity, used only when this buffer has no storage.
        template <typename T, typename... Fresh>
        XBUFFER_DETAIL_INLINE detail::vstatus reload_into(std::span<const std::byte> data,
                                                          XMemoryResource* upstream, const Fresh&... fresh) {
            XBUFFER_DETAIL_CHANGE(*this, "a reload");
            constexpr const char* who = "reload_verified<T>()";
            const std::size_t size = data.size_bytes();
            if (admit_image<T>(data) && size <= small_reload_max && detail::small_reload_fast_path &&
                this->can_reload_image_in_place(size)) [[likely]] {
                // An image <= small_reload_max: the inline bitmaps suffice, so
                // neither upstream nor the retained scratch is touched.
                if (!this->reload_image_in_place(reinterpret_cast<const char*>(data.data()), size)) [[unlikely]]
                    return reload_storage_failed();
                XBUFFER_ROLLBACK_BEGIN
                    auto* root_ptr = detail::image_root<T>(*this);
                    XBUFFER_VTRY(detail::verify_loaded_image(*root_ptr, *this,
                                                             upstream ? upstream : detail::default_wire_upstream(),
                                                             nullptr, who));
                    publish_loaded_root<T>(root_ptr);
                XBUFFER_ROLLBACK_END(reset_arena(0))
                return detail::vok();
            }
            return reload_into_general<T>(data, upstream, fresh...);
        }
        // An XReceiver's reload: a buffer that has storage keeps its own
        // limit; one without storage takes reload_into_empty.
        template <typename T>
        XBUFFER_DETAIL_NOINLINE detail::vstatus reload_into_general(std::span<const std::byte> data,
                                                                    XMemoryResource* upstream,
                                                                    const MaximumCapacity& fresh) {
            if (this->data() == nullptr) [[unlikely]] return reload_into_empty<T>(data, upstream, fresh);
            return reload_into_general<T>(data, upstream);
        }
        // An XReceiver's reload into a buffer without storage: storage with
        // the receiver's MaximumCapacity, as its load gives, then the
        // existing path. On failure the buffer is as before (a wire above
        // the limit: capacity_exceeded).
        template <typename T>
        XBUFFER_DETAIL_COLD detail::vstatus reload_into_empty(std::span<const std::byte> data,
                                                              XMemoryResource* upstream,
                                                              const MaximumCapacity& fresh) {
            const XGrowPolicy own = this->growth_policy();
            XBUFFER_ROLLBACK_BEGIN
                XBUFFER_VTRY(this->create_receiver_storage(std::min<size_type>(data.size_bytes(), fresh.value),
                                                           fresh));
                XBUFFER_VTRY(reload_into_general<T>(data, upstream));
            XBUFFER_ROLLBACK_END(this->drop_receiver_storage(own))
            return detail::vok();
        }
        template <typename T>
        XBUFFER_DETAIL_NOINLINE detail::vstatus reload_into_general(std::span<const std::byte> data,
                                                                    XMemoryResource* upstream) {
            constexpr const char* who = "reload_verified<T>()";
            bool refused = false;
            XBUFFER_ROLLBACK_BEGIN
                detail::WireValidationScratch* retained = nullptr;
                if (!upstream) {
                    if (!reload_scratch_) reload_scratch_ = std::make_unique<detail::WireValidationScratch>();
                    retained = reload_scratch_.get();
                    upstream = detail::default_wire_upstream();
                }
                XWireHeader header{};
                detail::WireLayout layout;
                XBUFFER_VTRY(admit_wire_header<T>(data, header, who, layout));
                refused = this->scope_refuses(header.used_bytes);
                if (refused) XBUFFER_VFAIL(XException, XErrc::borrowed, scope_refused_message);
                XBUFFER_VTRY(reinit_from_wire({layout.stored, layout.extents, layout.extent_count}, header.used_bytes));
                XBUFFER_VTRY(finish_verified_load<T>(header.used_bytes, upstream, who, retained));
            XBUFFER_ROLLBACK_END(if (!refused) reset_arena(0))
            return detail::vok();
        }

        // load_verified into this default-constructed buffer: dense
        // slot-sized images take the direct slot path with in-place
        // verification; the rest load_verified_general.
        template <typename T>
        XBUFFER_DETAIL_INLINE detail::vstatus load_verified_v(std::span<const std::byte> data,
                                                              std::optional<MaximumCapacity> cap,
                                                              XMemoryResource* upstream,
                                                              const char* who = "load_verified<T>()") {
            if (!upstream) [[unlikely]]
                XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument, "validation scratch: null upstream");
            const std::size_t size = data.size_bytes();
            const auto capacity = cap ? *cap : MaximumCapacity{DEFAULT_MAXIMUM_CAPACITY};
            if (admit_image<T>(data) && size <= capacity.value && capacity.value <= MAX_PAYLOAD &&
                capacity.growth == XGrowPolicy::InPlace && !capacity.pool.enabled() &&
                capacity.storage != XStorage::Pinned && detail::SlotGeometry::enabled &&
                size <= SLOT_MAX) [[likely]] {
                if (!this->init_slot_image_direct(detail::SlotGeometry::class_for(size), capacity.value,
                                                  reinterpret_cast<const char*>(data.data()), size)) [[unlikely]] {
                    XBUFFER_VFAIL(XBadAlloc, XErrc::out_of_storage, detail::arena_failure_message);
                }
                auto* root_ptr = detail::image_root<T>(*this);
                XBUFFER_VTRY(detail::verify_loaded_image(*root_ptr, *this, upstream, nullptr, who));
                publish_loaded_root<T>(root_ptr);
                return detail::vok();
            }
            return load_verified_general<T>(data, cap, upstream, who);
        }

        template <typename T>
        XBUFFER_DETAIL_NOINLINE detail::vstatus load_verified_general(std::span<const std::byte> data,
                                                                      std::optional<MaximumCapacity> cap,
                                                                      XMemoryResource* upstream, const char* who) {
            std::size_t used = 0;
            XBUFFER_VTRY(load_image_general(data, cap, detail::root_type_id_of<T>(*this), detail::root_schema_hash<T>(*this),
                                            used, who));
            return finish_verified_load<T>(used, upstream, who);
        }
        XBUFFER_DETAIL_NOINLINE detail::vstatus load_image_general(std::span<const std::byte> data,
                                                                   const std::optional<MaximumCapacity>& cap,
                                                                   std::uint64_t root_type_id, std::uint64_t schema_hash,
                                                                   std::size_t& used_out, const char* who) {
            XWireHeader header{};
            detail::WireLayout layout;
            XBUFFER_VTRY(admit_wire_header_of(data, header, who, layout, root_type_id, schema_hash));
            const auto used = static_cast<std::size_t>(header.used_bytes);
            // M1: without an explicit limit a wire may claim at most the
            // default maximum; a sparse wire of a few hundred bytes could
            // otherwise make the receiver reserve up to MAX_PAYLOAD.
            const auto capacity = cap ? *cap : MaximumCapacity{DEFAULT_MAXIMUM_CAPACITY};
            XBUFFER_VTRY(detail::require_wire_within_capacity(used, capacity.value, cap.has_value(), who));
            used_out = used;
            return init_wire_v(WirePayload{layout.stored, layout.extents, layout.extent_count}, used, capacity);
        }

        detail::WireValidationScratch& retained_reload_scratch() {
            if (!reload_scratch_) reload_scratch_ = std::make_unique<detail::WireValidationScratch>();
            return *reload_scratch_;
        }

        std::unique_ptr<detail::WireValidationScratch> reload_scratch_;
        template <typename> friend class XBuffer;
        friend class XCompactor;
        friend struct detail::DeltaAccess;
        friend struct detail::ReceiverAccess;
        friend class detail::RuntimeBuffer;

    public:
        // ---- Delta sync (xbuffer_delta.hpp, docs/DELTA_SYNC.md) ----------
        // Writes into `out` a delta that turns the state `baseline` records
        // (what one receiver holds) into this buffer's current state, and
        // advances `baseline`. Only differing payload bytes are sent; an
        // empty baseline gives a key delta, which applies to any buffer. When
        // nothing changed `out` is empty and the version does not advance.
        // The buffer is unchanged (beyond recomputing an incomplete free
        // table, as save_verified does).
        template <typename T>
        XDeltaStats save_delta_into(std::string& out, XDeltaBaseline& baseline, XDeltaOptions options = {});
        /// The same into caller memory: returns the delta's size (0: nothing
        /// changed). A delta larger than `out` is not written: its size is
        /// returned, `baseline` keeps it and the next save_delta_into writes
        /// it first. A recorded buffer failure leaves the queued delta for
        /// retry after clear_error().
        template <typename T>
        std::size_t save_delta_into(std::span<char> out, XDeltaBaseline& baseline, XDeltaOptions options = {});
        template <typename T>
        std::string save_delta(XDeltaBaseline& baseline, XDeltaOptions options = {});
        /// Non-throwing delta emission (safe in -fno-exceptions builds).
        template <typename T>
        XResult<XDeltaStats> try_save_delta_into(std::string& out, XDeltaBaseline& baseline, XDeltaOptions options = {});
        template <typename T>
        XResult<std::size_t> try_save_delta_into(std::span<char> out, XDeltaBaseline& baseline, XDeltaOptions options = {});
        template <typename T>
        XResult<std::string> try_save_delta(XDeltaBaseline& baseline, XDeltaOptions options = {});
    private:
        // save_delta_into(std::string&) past its short path.
        template <typename T>
        XDeltaStats save_delta_into_general(std::string& out, XDeltaBaseline& baseline, XDeltaOptions options);
        template <typename T>
        detail::vstatus save_delta_into_general_v(std::string& out, XDeltaBaseline& baseline, XDeltaOptions options,
                                                  XDeltaStats& out_stats);
    public:
        /// For touched_only deltas: records that `value` (an object in this
        /// payload) and everything it reaches may have changed. Call it after
        /// the change: a container that moved is marked where it is now (the
        /// old block becomes a hole, which the delta finds itself).
        template <typename T>
        void touch(const T& value) noexcept;
        /// The same for the payload bytes [p, p + bytes) alone.
        void touch(const void* p, std::size_t bytes) noexcept;
        /// Assigns `value` to `field` only when they differ, then touches it
        /// (a scalar: only its changed bytes); returns whether it assigned.
        /// Touches then name exactly what an XDeltaRecord::touches delta
        /// sends.
        template <typename T, typename V>
        bool touch_set(T& field, const V& value);
        /// Experimental: ends delta tracking. The touch log and its memory
        /// go, so touch(), touch_set(), a record's touches and the allocator
        /// record nothing again (one null check each). For a buffer that will
        /// not send deltas again, such as a replica handed to a new primary.
        /// A later delta is one after a lost touch (a paired baseline
        /// compares everything, a touches one sends a key delta) and the next
        /// pairing starts a new log. Content and baselines stay valid. Cold;
        /// repeatable.
        void stop_delta_tracking() noexcept;

        /// Applies a delta of save_delta_into to this buffer, which holds the
        /// state `cursor` records (any buffer for a key delta). The result is
        /// verified as load_verified<T> verifies a wire; on success the
        /// buffer holds the sender's payload byte for byte and `cursor`
        /// advances. A rejected non-key delta leaves both as they were; a key
        /// delta rejected after its header leaves the buffer empty and
        /// `cursor` cleared. Either way ask the sender for a key delta
        /// (XDeltaBaseline::reset). Element pointers are invalidated (the
        /// root keeps its address while the root offset and storage stay;
        /// proxies re-resolve).
        template <typename T>
        void apply_delta_verified(XByteView delta, XDeltaCursor& cursor);
        /// apply_delta_verified without exceptions: ok, or the code and
        /// message it would have thrown (same buffer and cursor state).
        template <typename T>
        XStatus try_apply_delta_verified(XByteView delta, XDeltaCursor& cursor);

    private:

    public:

        /// Empties this buffer and constructs a fresh root of T, reusing
        /// the mapping and owner registration, like `*this =
        /// create<T>(get_size(), this buffer's MaximumCapacity)`. A size
        /// below T's root (a failed reload leaves the 40-byte header) grows
        /// to hold it, whatever the growth policy. Invalidates references
        /// like reload_verified.
        template <typename T>
        XBUFFER_DETAIL_INLINE T& reset() {
            XBUFFER_DETAIL_CHANGE(*this, "reset()");
            // The same root type again (each message of a stream): the root
            // key and the fingerprint already are what make<T>() would write.
            if (this->template root_is<T>()) [[likely]] return reset_same_root<T, true>();
            return reset_general<T>();
        }

    private:
        // reset<T>() of a buffer whose root key is T's: an empty root in
        // place of the old one (XBufferCore::reset_keeping_root). Without
        // MayHaveBlock the caller knows the lineage has no block.
        template<typename T, bool MayHaveBlock>
        XBUFFER_DETAIL_INLINE T& reset_same_root() {
            using U = std::remove_cv_t<T>;
            using S = detail::root_storage_t<U>;
            char* const raw = this->template reset_keeping_root<MayHaveBlock>(
                arena_header::block_size(static_cast<std::uint32_t>(sizeof(S))));
            if constexpr (std::is_nothrow_constructible_v<S, fixed_detail::allocator_ref>) {
                return *detail::construct_root_at<U>(*this, raw);
            } else {
                U* result = nullptr;
                XBUFFER_TRY {
                    result = detail::construct_root_at<U>(*this, raw);
                } XBUFFER_CATCH(...) {
                    this->forget_root();
                    XBUFFER_RETHROW;
                }
                return *result;
            }
        }
        template<typename T>
        XBUFFER_DETAIL_NOINLINE T& reset_general() {
            using S = detail::root_storage_t<std::remove_cv_t<T>>;
            if (this->scope_refuses(root_at + arena_header::block_size(static_cast<std::uint32_t>(sizeof(S)))))
                XBUFFER_THROW(XException(XErrc::borrowed, XBufferCore::scope_refused_message));
            reset_arena(this->home_size());
            if (!this->arena()) XBUFFER_THROW(XException(XErrc::invalid_state, "reset<T>(): buffer has no arena"));
            // After a failed reload only the header is left: room for the
            // root first, as a proxy's write makes it (an Explicit buffer
            // grows too). No room: make_inline reports it.
            if constexpr (sizeof(S) <= MAX_PAYLOAD)
                (void)this->make_room(arena_header::block_size(static_cast<std::uint32_t>(sizeof(S))));
            return *this->template make_inline<T>();
        }

    public:

        /// An independent copy in the same process: one copy of the used
        /// payload into a new owner with this buffer's size, maximum capacity,
        /// growth policy and pool. Free table, typed root access and schema
        /// binding come along, so the copy behaves the same (same allocations,
        /// same save_verified bytes); no wire, no verification. Throws
        /// XException without an arena and XBadAlloc when the owner cannot be
        /// created; this buffer is not modified.
        XUntypedBuffer clone() const {
            this->refuse_pinned_emit("clone()");
            const XBufferCore::WholeImage whole(*this);
            XBUFFER_VREQUIRE(whole.status());
            const auto* sm = this->arena();
            if (!sm) XBUFFER_THROW(XException(XErrc::invalid_state, "clone(): buffer has no arena"));
            XUntypedBuffer out(reinterpret_cast<const char*>(sm), static_cast<std::size_t>(sm->used_end),
                        this->clone_capacity());
            out.copy_clone_state(*this);
            return out;
        }

        /// The same copy into an existing buffer, reusing its mapping, address,
        /// registration, maximum capacity and growth policy; dst's size becomes
        /// this buffer's, at most its maximum. References into dst are
        /// invalidated and dst.epoch() advances. Throws XException when dst is
        /// this buffer (nothing changes) and XBadAlloc when the used bytes exceed
        /// dst's maximum; on any other failure dst is an empty arena without a
        /// root.
        void clone_into(XUntypedBuffer& dst) const {
            this->refuse_pinned_emit("clone_into()");
            const XBufferCore::WholeImage whole(*this);
            XBUFFER_VREQUIRE(whole.status());
            dst.clone_state_from(*this);
        }

        /// Non-throwing counterparts of clone() and clone_into() (safe without exceptions).
        XResult<XUntypedBuffer> try_clone() const {
            XUntypedBuffer out;
            return detail::try_v_into(out, [&]() -> detail::vstatus {
                XBUFFER_VTRY(this->refuse_pinned_emit_v("clone()"));
                const XBufferCore::WholeImage whole(*this);
                XBUFFER_VTRY(whole.status());
                const auto* sm = this->arena();
                if (!sm) XBUFFER_VFAIL(XException, XErrc::invalid_state, "clone(): buffer has no arena");
                XBUFFER_VTRY(out.init_bytes_v(reinterpret_cast<const char*>(sm),
                                              static_cast<std::size_t>(sm->used_end), this->clone_capacity()));
                XBUFFER_VTRY(out.copy_clone_state_v(*this));
                return detail::vok();
            });
        }

        XStatus try_clone_into(XUntypedBuffer& dst) const {
            return detail::try_v([&]() -> detail::vstatus {
                XBUFFER_VTRY(this->refuse_pinned_emit_v("clone_into()"));
                const XBufferCore::WholeImage whole(*this);
                XBUFFER_VTRY(whole.status());
                return dst.clone_state_from_v(*this);
            });
        }

        /// Relayout of a sender that edits in place across ticks: the content
        /// is rewritten in place, same values, as the image save_compact
        /// writes (preorder, no holes, short strings inline, XCompactOptions{}
        /// slack). It sheds freed blocks and spare capacity, which every
        /// per-used-byte path pays for: delta compares, key deltas, touches,
        /// clone and replica memory. Call it between ticks, after the sends;
        /// relayout_advised() says when. Never for a replica that applies
        /// deltas (its layout must stay its sender's). The library does the
        /// same by itself, later, when the storage would get longer and half of
        /// the used bytes are free (USER_GUIDE 3.4).
        ///
        /// Afterwards used_end is the image's size with no free block. root()
        /// and proxies stay valid; plain references, pointers, spans and
        /// string_views are invalid (epoch() advances). Each delta stream
        /// sends one larger delta next (a copy baseline compares everything, a
        /// touches one sends a key delta). Length and committed pages stay.
        ///
        /// ok also when the image would not be smaller (content left as is).
        /// Refused with nothing changed and no failure recorded: in a pin
        /// scope (borrowed), with a recorded failure, without a verified root
        /// of T (no_root), on a storage failure (out_of_storage), when the
        /// scratch cannot be allocated (host_allocation_failed; without
        /// exceptions std::string terminates). The thread's scratch is kept up
        /// to 256 KiB.
        template <typename T>
        [[nodiscard]] XStatus relayout() {
            using U = std::remove_cv_t<T>;
            static_assert(detail::compact_direct_supported<U>(),
                "relayout<T>(): every stored type must be at most 8-byte aligned");
            return relayout_image(this->template root_is<U>(), detail::compact_image_ops<U>);
        }

    private:
        // relayout<T>(), compiled once: `keyed` is root_is<T>(), `image` T's
        // compact_image_ops.
        XBUFFER_DETAIL_NOINLINE XStatus relayout_image(bool keyed, const detail::CompactImageOps& image) {
            if (this->tx_log()) [[unlikely]] {
                this->record_error(XErrc::invalid_state);
                return XError{XErrc::invalid_state, "relayout<T>(): a transaction is open (it rolls back)"};
            }
            XBUFFER_DETAIL_CHANGE(*this, "relayout()");
            if (!this->ok()) [[unlikely]]
                return XError{this->error(), "relayout<T>(): the buffer has a recorded failure (see clear_error())"};
            if (this->pinned())
                return XError{XErrc::borrowed, "relayout<T>(): a pin scope (edit, read, build) is open"};
            if (!keyed)
                return XError{XErrc::no_root, "relayout<T>(): no verified root object of type T"};
            std::string own;
            std::string* scratch = detail::relayout_thread_scratch();
            if (!scratch) scratch = &own;
            XStatus status = relayout_through(*scratch, image);
            if (scratch->capacity() > detail::relayout_scratch_keep_max) std::string().swap(*scratch);
            return status;
        }

    public:

        /// True when relayout<T>() pays: used_end is at least twice the used
        /// size of the last relayout of this content, or of the image a
        /// relayout would write. That size is measured (one walk) on the
        /// first call after the content changed hands (make, reset, load,
        /// reload, clone_into, a move or swap, a payload move); after that a
        /// compare and a few loads. After a known large shrink call
        /// relayout() directly. False without a verified root of T.
        template <typename T>
        XBUFFER_DETAIL_INLINE bool relayout_advised() noexcept {
            using U = std::remove_cv_t<T>;
            if (!this->template root_is<U>()) [[unlikely]] return false;
            if (this->relayout_mark_current()) [[likely]] return this->relayout_mark_reached();
            return relayout_advised_measure<U>();
        }

        MemoryStats stats() {
            return memory_stats(*this);
        }

    private:
        // The relayout that makes a write's room: the content dense, the
        // block and bytes `request` asks for, and part of what is left shared
        // among the containers (xbuffer_verified_paths.hpp). Compiled once:
        // `keyed` is root_is<T>(), `ops` T's growth_ops.
        template <typename T>
        friend XErrc detail::relayout_root(XBufferCore& core, const detail::GrowthRequest& request) noexcept;
        XErrc relayout_growing(const detail::GrowthRequest& request, bool keyed, const detail::GrowthOps& ops) noexcept;

        // Past admission: the image with slack into `scratch`, the plain
        // one when that is not smaller than used_end, nothing when neither
        // is; then the image replaces the content in place.
        XStatus relayout_through(std::string& scratch, const detail::CompactImageOps& image) {
            const std::uint32_t used = this->arena_unchecked()->used_end;
            XBUFFER_TRY {
                if (!write_relayout_image(scratch, detail::relayout_slack_div, image) || scratch.size() >= used) {
                    if (!write_relayout_image(scratch, 0, image))
                        return XError{XErrc::capacity_exceeded, "relayout<T>(): the content exceeds its payload"};
                    if (scratch.size() >= used) {
                        this->set_relayout_mark(used);
                        return {};
                    }
                }
            } XBUFFER_CATCH(...) {
#if !XBUFFER_NO_EXCEPTIONS
                return detail::current_exception_error();
#endif
            }
            if (!this->relayout_in_place(scratch.data(), scratch.size())) [[unlikely]]
                return XError{XErrc::out_of_storage, "relayout<T>(): the storage failed; the content is unchanged"};
            return {};
        }
        // save_compact's image into `out`, which keeps its storage for the
        // next relayout. False: past the format limit, or (slack_div != 0)
        // the image with slack would not shrink used_end.
        bool write_relayout_image(std::string& out, std::uint32_t slack_div, const detail::CompactImageOps& image) {
            if (detail::VerifiedPathsAccess::try_compact(*this, out, slack_div, image)) [[likely]] return true;
            // The writer wants room for used_end bytes without slack (the plain
            // image is never larger) and for the measured image with it.
            const std::size_t used = this->arena_unchecked()->used_end;
            std::size_t bound = used;
            if (slack_div != 0) {
                bound = image.measure(*this, slack_div);
                if (bound == 0 || bound >= used) return false;
            }
            out.reserve(bound + bound / 8);
            return detail::VerifiedPathsAccess::try_compact(*this, out, slack_div, image);
        }
        // relayout_advised() on the first call for this content: the size of
        // the image a relayout would write becomes the mark.
        template <typename T>
        XBUFFER_DETAIL_NOINLINE bool relayout_advised_measure() noexcept {
            if (!this->template root_is<T>()) return false;
            const auto size = detail::measure_compact(*detail::image_root<T>(*this),
                                                      (std::numeric_limits<std::uint32_t>::max)(),
                                                      detail::relayout_slack_div);
            // Past the format's limit (0): never advised.
            this->set_relayout_mark(size != 0 ? size : (std::numeric_limits<std::uint32_t>::max)());
            return this->relayout_mark_reached();
        }

        // Small dense reload (reload_verified): an image of at most
        // small_reload_max bytes, which the inline bitmaps validate.
        static constexpr std::size_t small_reload_max = detail::WireGranuleIndex::inline_extent;

        // The smallest image of T: the header and the root object.
        template <typename T>
        static constexpr std::size_t root_end = XWIRE_PAYLOAD_BEGIN + sizeof(detail::root_storage_t<T>);
        // Whether `used` bytes are fewer, for a root type known only at run
        // time: its callers compare with root_end<T> too, a constant that the
        // compilers place as they did.
        template <typename T>
        XBUFFER_DETAIL_INLINE bool below_runtime_root([[maybe_unused]] std::size_t used) const noexcept {
            if constexpr (detail::runtime_root_v<T>) return used < XWIRE_PAYLOAD_BEGIN + detail::root_bytes_of<T>(*this);
            else return false;
        }

        // A dense image of T: the wire is T's image alone, copied as it is
        // (header fixed words T's, used_bytes and a one-word extent count
        // equal to the wire's size, holds the root, ends on a word). Any
        // other wire takes admit_wire_header, which reports the first error.
        template <typename T>
        XBUFFER_DETAIL_INLINE bool admit_image(std::span<const std::byte> data) const noexcept {
            static_assert(offsetof(XWireHeader, used_bytes) == 24 && offsetof(XWireHeader, extent_count) == 28);
            static_assert(root_end<T> >= sizeof(XWireHeader));
            const std::uint64_t size = data.size_bytes();
            if (size < root_end<T> || (size & 7u) != 0) return false;
            if (below_runtime_root<T>(static_cast<std::size_t>(size))) return false;
            const std::byte* at = data.data();
            XBUFFER_DETAIL_OPAQUE(at);
            std::uint64_t words[4];
            std::memcpy(words, at, sizeof(words));
            // Compared word by word with T's constants (immediates): the
            // magic and header size, then the fingerprint.
            // (Big-endian: used_bytes is the high half of the host-order word.)
            return words[0] == image_magic && words[1] == detail::root_schema_hash<T>(*this) &&
                   words[2] == detail::root_type_id_of<T>(*this) &&
                   words[3] == (detail::host_big_endian ? detail::word_of(static_cast<std::uint32_t>(size), 0) : size);
        }

        // Wire admission shared by load_verified and reload_verified.
        template <typename T>
        detail::vstatus admit_wire_header(std::span<const std::byte> data, XWireHeader& header,
                                          const char* who, detail::WireLayout& layout) const {
            static_assert(::xbuffer::detail::explain_wire_admission<std::remove_cvref_t<T>>(),
                "load_verified<T>() requires an admitted fixed-schema wire type.");
            return admit_wire_header_of(data, header, who, layout, detail::root_type_id_of<T>(*this),
                                        detail::root_schema_hash<T>(*this));
        }
        XBUFFER_DETAIL_NOINLINE static detail::vstatus admit_wire_header_of(
                std::span<const std::byte> data, XWireHeader& header, const char* who, detail::WireLayout& layout,
                std::uint64_t root_type_id, std::uint64_t schema_hash) {
            XBUFFER_VTRY(detail::read_wire_header(data.data(), data.size_bytes(), who, header));
            if (header.root_type_id != root_type_id) {
                XBUFFER_VFAIL(XException, XErrc::root_type_mismatch, std::string(who) + ": root type id mismatch");
            }
            if (header.schema_hash != schema_hash) {
                XBUFFER_VFAIL(XException, XErrc::schema_mismatch, std::string(who) + ": schema hash mismatch");
            }
            return detail::parse_wire_layout(header, reinterpret_cast<const char*>(data.data()), data.size_bytes(),
                                             who, layout);
        }

        // The root of a loaded image of `used` bytes (T's, or its reflected
        // wrapper's, at offset 40), or null when the image cannot hold it.
        template <typename T>
        T* loaded_root(std::size_t used) noexcept {
            if (this->arena()->used_end != used || used < root_end<T>) return nullptr;
            if (below_runtime_root<T>(used)) return nullptr;
            return detail::find_root<T>(*this);
        }

        // Typed access to the root of T that a load admitted (at root_at).
        template <typename T>
        XBUFFER_DETAIL_INLINE void publish_loaded_root(T*) noexcept {
            flags_.typed_root_access_allowed = true;
            this->template bind_root<T>();
        }

        // Post-copy verification of load_verified and reload_verified: the
        // graph walk, with the image's free blocks (directory and stacks,
        // checked as registered) tiling the image with the live blocks.
        template <typename T>
        detail::vstatus finish_verified_load(std::size_t used, XMemoryResource* upstream, const char* who,
                                             detail::WireValidationScratch* retained = nullptr) {
            auto* root_ptr = loaded_root<T>(used);
            if (!root_ptr) {
                XBUFFER_VFAIL(XException, XErrc::root_mismatch, std::string(who) + ": root not found");
            }
            XBUFFER_VTRY(detail::verify_loaded_image(*root_ptr, *this, upstream, retained, who));
            publish_loaded_root<T>(root_ptr);
            return detail::vok();
        }

        // ---- Trust tier admit (xbuffer_receiver.hpp, XCheck::admit) ------
        // The parse, admission and copy of reload_verified / load_verified
        // without the graph walk: only that the image holds the root is
        // checked. The rest, free blocks included, is the sender's promise:
        // trusted links only.
        template <typename T>
        XBUFFER_DETAIL_INLINE detail::vstatus finish_admitted_load(std::size_t used, const char* who) {
            auto* root_ptr = loaded_root<T>(used);
            if (!root_ptr) [[unlikely]] {
                XBUFFER_VFAIL(XException, XErrc::root_mismatch, std::string(who) + ": root not found");
            }
            publish_loaded_root<T>(root_ptr);
            return detail::vok();
        }

        // A dense image of T in place (each message of a stream): the header
        // compare, one copy and the stores that publish T's root at offset
        // 40, inline in the caller. Everything else takes the general path.
        template <typename T>
        XBUFFER_DETAIL_INLINE detail::vstatus reload_admit_v(std::span<const std::byte> data, const MaximumCapacity& fresh) {
            XBUFFER_DETAIL_CHANGE(*this, "a reload");
            const std::size_t size = data.size_bytes();
            if (admit_image<T>(data) && this->can_reload_image_in_place(size)) [[likely]] {
                if (!this->reload_image_in_place(reinterpret_cast<const char*>(data.data()), size)) [[unlikely]]
                    return reload_storage_failed();
                publish_loaded_root<T>(detail::image_root<T>(*this));
                return detail::vok();
            }
            return reload_admit_general<T>(data, fresh);
        }

        // An injected storage failure of reload_image_in_place: the buffer
        // is left empty, as after any failed reload.
        XBUFFER_DETAIL_COLD detail::vstatus reload_storage_failed() {
            reset_arena(0);
            XBUFFER_VFAIL(XBadAlloc, XErrc::out_of_storage, detail::arena_failure_message);
        }

        // A buffer with storage keeps its own limit; one without takes the
        // existing path with the receiver's MaximumCapacity
        // (reload_into_empty).
        template <typename T>
        XBUFFER_DETAIL_NOINLINE detail::vstatus reload_admit_general(std::span<const std::byte> data,
                                                                     const MaximumCapacity& fresh) {
            if (this->data() == nullptr) [[unlikely]] return reload_admit_into_empty<T>(data, fresh);
            return reload_admit_general<T>(data);
        }
        template <typename T>
        XBUFFER_DETAIL_COLD detail::vstatus reload_admit_into_empty(std::span<const std::byte> data,
                                                                    const MaximumCapacity& fresh) {
            const XGrowPolicy own = this->growth_policy();
            XBUFFER_ROLLBACK_BEGIN
                XBUFFER_VTRY(this->create_receiver_storage(std::min<size_type>(data.size_bytes(), fresh.value),
                                                           fresh));
                XBUFFER_VTRY(reload_admit_general<T>(data));
            XBUFFER_ROLLBACK_END(this->drop_receiver_storage(own))
            return detail::vok();
        }

        template <typename T>
        XBUFFER_DETAIL_NOINLINE detail::vstatus reload_admit_general(std::span<const std::byte> data) {
            constexpr const char* who = "XReceiver::reload<T, admit>()";
            bool refused = false;
            XBUFFER_ROLLBACK_BEGIN
                XWireHeader header{};
                detail::WireLayout layout;
                XBUFFER_VTRY(admit_wire_header<T>(data, header, who, layout));
                refused = this->scope_refuses(header.used_bytes);
                if (refused) XBUFFER_VFAIL(XException, XErrc::borrowed, scope_refused_message);
                XBUFFER_VTRY(reinit_from_wire({layout.stored, layout.extents, layout.extent_count}, header.used_bytes));
                XBUFFER_VTRY(finish_admitted_load<T>(header.used_bytes, who));
            XBUFFER_ROLLBACK_END(if (!refused) reset_arena(0))
            return detail::vok();
        }

        // ---- Receive in place (XReceiver::prepare / commit) --------------
        // prepare: `bytes` bytes of this storage for the caller to write; the
        // content is dropped and the length is 0 until commit
        // (XBufferCore::open_overwrite). A failure leaves the buffer as a
        // failed reload does; inside a pin scope it is unchanged (borrowed).
        // The storage already holding them is the steady state: one straight
        // run of code that touches this object only, everything else is cold.
        // `Raise`: on a trusted link (XReceiver::raises) a maximum below
        // `bytes` is raised, and put back when that fails.
        template <bool Raise>
        XBUFFER_DETAIL_INLINE detail::vstatus prepare_v(std::size_t bytes, const MaximumCapacity& fresh,
                                                        std::span<std::byte>& out) {
            XBUFFER_DETAIL_CHANGE(*this, "prepare()");
            if (!this->can_open_overwrite_in_place(bytes)) [[unlikely]] return prepare_general(bytes, fresh, Raise, out);
            if (!this->open_overwrite_in_place(bytes)) [[unlikely]] return reload_storage_failed();
            out = {reinterpret_cast<std::byte*>(this->data()), bytes};
            return detail::vok();
        }
        XBUFFER_DETAIL_COLD detail::vstatus prepare_general(std::size_t bytes, const MaximumCapacity& fresh, bool raise,
                                                            std::span<std::byte>& out) {
            if (this->pinned())
                XBUFFER_VFAIL(XException, XErrc::borrowed,
                              "XReceiver::prepare(): an edit(), read() or build() of the destination is running");
            if (this->data() == nullptr) {
                // As reload_into_empty: storage with the receiver's
                // MaximumCapacity, none again on failure.
                MaximumCapacity cap = fresh;
                if (raise) (void)raise_cap(bytes, cap);
                const XGrowPolicy own = this->growth_policy();
                XBUFFER_ROLLBACK_BEGIN
                    XBUFFER_VTRY(this->create_receiver_storage(bytes, cap));
                    XBUFFER_VTRY(this->open_overwrite(bytes));
                XBUFFER_ROLLBACK_END(this->drop_receiver_storage(own))
            } else {
                const size_type own = this->maximum_capacity();
                if (raise && bytes > own) {
                    reset_arena(0);   // ends an open receive
                    (void)this->raise_maximum_for(bytes);
                }
                XBUFFER_ROLLBACK_BEGIN
                    XBUFFER_VTRY(this->open_overwrite(bytes));
                XBUFFER_ROLLBACK_END(reset_arena(0); if (this->maximum_capacity() > own) (void)this->maximum_to(own))
            }
            out = {reinterpret_cast<std::byte*>(this->data()), bytes};
            return detail::vok();
        }

        // commit: the first `bytes` of what prepare gave, checked where they
        // are, become the content: reload's checks, codes and result. A dense
        // image is admitted (and, up to small_reload_max bytes, verified)
        // inline; a larger one is verified in commit_checked. `Raise`: as
        // reload on a trusted link (XReceiver::raises).
        template <typename T, bool Admit, bool Raise>
        XBUFFER_DETAIL_INLINE detail::vstatus commit_v(std::size_t bytes, const MaximumCapacity& fresh) {
            if (!this->overwrite_open(bytes) || !admit_image<T>(received(bytes))) [[unlikely]]
                return commit_general<T, Admit, Raise>(bytes, fresh);
            if constexpr (!Admit) {
                if (bytes > small_reload_max || !detail::small_reload_fast_path) return commit_checked<T>(bytes);
            }
            this->close_overwrite(bytes);
            auto* root_ptr = detail::image_root<T>(*this);
            if constexpr (!Admit) {
                XBUFFER_ROLLBACK_BEGIN
                    XBUFFER_VTRY(detail::verify_loaded_image(*root_ptr, *this, detail::default_wire_upstream(), nullptr,
                                                             "XReceiver::commit<T>()"));
                XBUFFER_ROLLBACK_END(reset_arena(0))
            }
            publish_loaded_root<T>(root_ptr);
            return detail::vok();
        }
        // An admitted image of any size: the full check, with the retained scratch.
        template <typename T>
        XBUFFER_DETAIL_NOINLINE detail::vstatus commit_checked(std::size_t bytes) {
            XBUFFER_ROLLBACK_BEGIN
                if (!reload_scratch_) reload_scratch_ = std::make_unique<detail::WireValidationScratch>();
                this->close_overwrite(bytes);
                XBUFFER_VTRY(finish_verified_load<T>(bytes, detail::default_wire_upstream(), "XReceiver::commit<T>()",
                                                     reload_scratch_.get()));
            XBUFFER_ROLLBACK_END(reset_arena(0))
            return detail::vok();
        }
        // Without an open receive of that many bytes: invalid_state, the
        // buffer unchanged. Otherwise a wire that is no dense image of T (one
        // with an extent table, a malformed one) is copied out and reloaded:
        // its bytes cannot be spread, or the first error reported, where they
        // lie. Spread, it may pass the maximum that held the wire: raised
        // for the reload, and put back when that fails.
        template <typename T, bool Admit, bool Raise>
        XBUFFER_DETAIL_COLD detail::vstatus commit_general(std::size_t bytes, const MaximumCapacity& fresh) {
            if (!this->overwrite_open(bytes))
                XBUFFER_VFAIL(XException, XErrc::invalid_state,
                              "XReceiver::commit(): no prepare() of at least this many bytes precedes it");
            const std::unique_ptr<std::byte[]> copy(new (std::nothrow) std::byte[bytes]);
            if (!copy) {
                reset_arena(0);
                XBUFFER_VFAIL_BAD_ALLOC();
            }
            if (bytes != 0) std::memcpy(copy.get(), this->data(), bytes);
            const std::span<const std::byte> wire(copy.get(), bytes);
            [[maybe_unused]] const size_type own = this->maximum_capacity();
            if constexpr (Raise) {
                if (const size_type used = detail::wire_raise_to(wire); used > own) {
                    reset_arena(0);   // ends the receive
                    (void)this->raise_maximum_for(used);
                }
            }
            XBUFFER_ROLLBACK_BEGIN
                if constexpr (Admit) XBUFFER_VTRY(reload_admit_v<T>(wire, fresh));
                else XBUFFER_VTRY(reload_into<T>(wire, nullptr, fresh));
            XBUFFER_ROLLBACK_END(if (this->maximum_capacity() > own) (void)this->maximum_to(own))
            return detail::vok();
        }
        std::span<const std::byte> received(std::size_t bytes) const noexcept {
            return {reinterpret_cast<const std::byte*>(this->data()), bytes};
        }

        // load_verified_v with the admit check into this default-constructed buffer:
        // dense slot-sized images take the direct slot path; the rest
        // load_admit_general.
        template <typename T>
        XBUFFER_DETAIL_INLINE detail::vstatus load_admit_v(std::span<const std::byte> data, MaximumCapacity cap) {
            const std::size_t size = data.size_bytes();
            if (admit_image<T>(data) && size <= cap.value && cap.value <= MAX_PAYLOAD &&
                cap.growth == XGrowPolicy::InPlace && !cap.pool.enabled() &&
                cap.storage != XStorage::Pinned && detail::SlotGeometry::enabled &&
                size <= SLOT_MAX) [[likely]] {
                if (!this->init_slot_image_direct(detail::SlotGeometry::class_for(size), cap.value,
                                                  reinterpret_cast<const char*>(data.data()), size)) [[unlikely]] {
                    XBUFFER_VFAIL(XBadAlloc, XErrc::out_of_storage, detail::arena_failure_message);
                }
                publish_loaded_root<T>(detail::image_root<T>(*this));
                return detail::vok();
            }
            return load_admit_general<T>(data, cap);
        }

        template <typename T>
        XBUFFER_DETAIL_NOINLINE detail::vstatus load_admit_general(std::span<const std::byte> data, MaximumCapacity cap) {
            constexpr const char* who = "XReceiver::load<T, admit>()";
            XWireHeader header{};
            detail::WireLayout layout;
            XBUFFER_VTRY(admit_wire_header<T>(data, header, who, layout));
            const auto used = static_cast<std::size_t>(header.used_bytes);
            XBUFFER_VTRY(detail::require_wire_within_capacity(used, cap.value, true, who));
            XBUFFER_VTRY(init_wire_v(WirePayload{layout.stored, layout.extents, layout.extent_count}, used, cap));
            return finish_admitted_load<T>(used, who);
        }

        // XBufferCore::raise_maximum_for, for a buffer yet to be made: false
        // when `needed` is no matter of the maximum `cap` (nothing changed).
        static bool raise_cap(std::size_t needed, MaximumCapacity& cap) noexcept {
            if (needed == 0 || needed > MAX_PAYLOAD || needed <= cap.value) return false;
            const std::size_t doubled = cap.value > MAX_PAYLOAD / 2 ? std::size_t(MAX_PAYLOAD) : cap.value * 2;
            cap.value = needed > doubled ? needed : doubled;
            return true;
        }

        void require_typed_root_access(const char* message) const {
            if (!flags_.typed_root_access_allowed) {
                XBUFFER_THROW(XException(XErrc::no_root, message));
            }
        }

        detail::vstatus require_typed_root_access_v(const char* message) const {
            if (!flags_.typed_root_access_allowed) {
                XBUFFER_VFAIL(XException, XErrc::no_root, message);
            }
            return detail::vok();
        }

        // T's fingerprint in the image header (only a type with a schema name
        // has one). make<T>() writes it and a buffer whose root key is such a
        // T holds it, so a save copies the image as it is.
        template <typename T>
        void write_fingerprint() noexcept {
            auto* sm = this->arena();
            sm->schema_hash = detail::root_schema_hash<T>(*this);
            sm->root_type_id = detail::root_type_id_of<T>(*this);
        }
        template <typename T>
        bool holds_fingerprint() const noexcept {
            using U = std::remove_cv_t<T>;
            if constexpr (has_schema_name_v<U>) {
                const auto* sm = this->arena();
                return sm && sm->schema_hash == detail::root_schema_hash<U>(*this) &&
                       sm->root_type_id == detail::root_type_id_of<U>(*this);
            } else {
                return true;
            }
        }

        template <typename T>
        void require_schema_match(const char* message) const {
            if (this->root_named() && !matches_schema<T>()) {
                XBUFFER_THROW(XException(XErrc::schema_mismatch, message));
            }
        }

        template <typename T>
        detail::vstatus require_schema_match_v(const char* message) const {
            if (this->root_named() && !matches_schema<T>()) {
                XBUFFER_VFAIL(XException, XErrc::schema_mismatch, message);
            }
            return detail::vok();
        }

    };

    // XUntypedBuffer adds two pointers to XBufferCore and nothing else (new flags go
    // into XBufferCore's padding), so vectors and optionals of it keep their size.
    // Itanium puts the pointers in the 64-byte aligned core's tail padding; MSVC
    // takes one more 64-byte unit. XBUFFER_USE_CHECK's member may take one more line.
    static_assert(alignof(XBufferCore) == 64 &&
                      (sizeof(void*) != 8 || sizeof(XBufferCore) == 256 ||
                       (detail::use_check && sizeof(XBufferCore) == 320)),
                  "XBufferCore: four 64-byte lines");
    static_assert(sizeof(XUntypedBuffer) == sizeof(XBufferCore) || sizeof(XUntypedBuffer) == sizeof(XBufferCore) + 64,
                  "XUntypedBuffer grew: put the new field into XBufferCore's padding");

    namespace detail {
        // A root key's relayout (XBufferCore::relayout_for_growth). Every
        // XBufferCore that binds a root is an XUntypedBuffer. None for a type
        // relayout<T>() does not take (no schema name, or one save_compact does
        // not admit).
        // The two conditions are nested so that compact_direct_supported<T>
        // is not instantiated for a type without a schema name: a fresh root
        // first binds the key of its construction wrapper (ReflectRoot<T>),
        // which the field-list backend has no field list for.
        template <class T>
        XErrc relayout_root(XBufferCore& core, const GrowthRequest& request) noexcept {
            return static_cast<XUntypedBuffer&>(core).relayout_growing(request, core.template root_is<T>(), growth_ops<T>);
        }
        template <class T>
        constexpr RelayoutRoot relayout_of() noexcept {
            if constexpr (has_schema_name_v<T>) {
                if constexpr (compact_direct_supported<T>()) return &relayout_root<T>;
                else return nullptr;
            } else return nullptr;
        }

        // Whether every record reached from T has its description, so that its
        // heads can be found. `Heads`: the containers on the way to T; one of
        // them again is a recursive type (a node that holds nodes), which no
        // trait of a wire type can be asked about: no.
        template <class T, class... Heads>
        consteval bool heads_described() {
            using CleanT = std::remove_cv_t<T>;
            if constexpr (std::is_array_v<CleanT>) {
                return heads_described<std::remove_extent_t<CleanT>, Heads...>();
            } else if constexpr (is_fixed_string_v<CleanT> || is_xvariant_v<CleanT>) {
                return true;
            } else if constexpr (fixed_detail::is_owning_head<CleanT>::value) {
                if constexpr ((std::is_same_v<CleanT, Heads> || ...)) return false;
                else return heads_described<typename CleanT::value_type, CleanT, Heads...>();
            } else if constexpr (std::is_union_v<CleanT>) {
                return false;
            } else if constexpr (std::is_class_v<CleanT>) {
                if constexpr (schema::is_undescribable_v<CleanT> || !schema::is_described_v<CleanT>) return false;
                else
                    return []<std::size_t... Bs, std::size_t... Ms>(std::index_sequence<Bs...>, std::index_sequence<Ms...>) {
                        return (heads_described<schema::base_t<CleanT, Bs>, Heads...>() && ...) &&
                               (heads_described<typename schema::member_t<CleanT, Ms>::type, Heads...>() && ...);
                    }(std::make_index_sequence<schema::base_count_v<CleanT>>{},
                      std::make_index_sequence<schema::member_count_v<CleanT>>{});
            } else {
                return true;
            }
        }
        // Whether a T holds a container's head (whose elements may hold more).
        template <class T>
        consteval bool holds_heads() {
            using CleanT = std::remove_cv_t<T>;
            if constexpr (!wire_value_needs_validation_v<CleanT> || is_xvariant_v<CleanT>) {
                return false;
            } else if constexpr (fixed_detail::is_owning_head<CleanT>::value) {
                return true;
            } else if constexpr (std::is_array_v<CleanT>) {
                return holds_heads<std::remove_extent_t<CleanT>>();
            } else if constexpr (std::is_class_v<CleanT>) {
                return []<std::size_t... Bs, std::size_t... Ms>(std::index_sequence<Bs...>, std::index_sequence<Ms...>) {
                    return (holds_heads<schema::base_t<CleanT, Bs>>() || ...) ||
                           (holds_heads<typename schema::member_t<CleanT, Ms>::type>() || ...);
                }(std::make_index_sequence<schema::base_count_v<CleanT>>{},
                  std::make_index_sequence<schema::member_count_v<CleanT>>{});
            } else {
                return false;
            }
        }
        // Every head reached from `value`, in a split buffer's parts, gets in
        // `copy` the distance it has there. The parts are only read; when the
        // copy lies over the last one a head is read before it is written, and
        // each is read once.
        template <class T>
        void merge_heads(const T& value, const SplitCopy& copy) noexcept {
            using CleanT = std::remove_cv_t<T>;
            if constexpr (is_fixed_string_v<CleanT>) {
                const auto& str = static_cast<const XString&>(value);
                if (!str.is_inline())
                    if (const char* const data = str.data()) copy.set_head(&value, data);
            } else if constexpr (fixed_detail::is_owning_head<CleanT>::value) {
                using Elem = typename CleanT::value_type;
                const auto& vec = static_cast<const XVectorCore<Elem>&>(value);
                const Elem* const data = vec.data();
                if (!data) return;
                if constexpr (holds_heads<Elem>())
                    for (std::size_t i = 0, n = vec.size(); i < n; ++i) merge_heads(data[i], copy);
                copy.set_head(&value, data);
            } else if constexpr (std::is_array_v<CleanT>) {
                for (const auto& elem : value) merge_heads(elem, copy);
            } else {
                for_each_reflected_subobject<CleanT>(
                    [&](auto index) {
                        using Base = schema::base_t<CleanT, decltype(index)::value>;
                        if constexpr (holds_heads<Base>()) merge_heads(static_cast<const Base&>(value), copy);
                    },
                    [&](auto index) {
                        using member = schema::member_t<CleanT, decltype(index)::value>;
                        if constexpr (holds_heads<typename member::type>()) merge_heads(member::get(value), copy);
                    });
            }
        }
        // A root key's merge.
        template <class T>
        void merge_root([[maybe_unused]] const SplitCopy& copy) noexcept {
            if constexpr (holds_heads<T>())
                merge_heads(*std::launder(reinterpret_cast<const T*>(copy.base + XBufferCore::root_at)), copy);
        }
        template <class T>
        constexpr MergeHeads merge_of() noexcept {
            if constexpr (heads_described<T>()) return &merge_root<T>;
            else return nullptr;
        }
    } // namespace detail

    // The capacity of a buffer (tier 1 code never names the low-level classes):
    // xbuffer::maximum_capacity(bytes) and xbuffer::relocating(maximum), each
    // with .with_growth / .with_pool / .with_storage / .with_reserve.
    using MaximumCapacity = XBufferCore::MaximumCapacity;
    inline MaximumCapacity maximum_capacity(std::size_t bytes) noexcept { return XBufferCore::maximum_capacity(bytes); }
    inline MaximumCapacity relocating(std::size_t maximum = XBufferCore::MAX_PAYLOAD) noexcept {
        return XBufferCore::relocating(maximum);
    }
    // Storage tuning (experimental): the process-wide slot storage
    // (xbuffer_slot_storage.hpp).
    inline void trim_slot_storage() noexcept { XBufferCore::trim_slot_storage(); }
    inline XSlotStorageStats slot_storage_stats() noexcept { return XBufferCore::slot_storage_stats(); }

    // XBuffer<T>: the buffer of one root type, the one public buffer class
    // (docs/USER_GUIDE.md). Every member forwards to XUntypedBuffer (raw()),
    // which carries no compatibility promise.
    template<typename T>
    class XBuffer : private XUntypedBuffer {
        // XUntypedBuffer's constructors, for create() only. Forced inline,
        // capacity copied once into the base's parameter, so create()'s machine
        // code is what the inherited constructors gave.
        struct construct_tag {};
        XBUFFER_DETAIL_INLINE XBuffer(construct_tag, std::size_t size) : XUntypedBuffer(size) {}
        XBUFFER_DETAIL_INLINE XBuffer(construct_tag, std::size_t size, const MaximumCapacity& cap)
            : XUntypedBuffer(size, cap) {}

    public:
        using MaximumCapacity = xbuffer::MaximumCapacity;

        /// An empty buffer (no root): the destination of XReceiver::reload.
        XBuffer() = default;
        XBuffer(XBuffer&&) noexcept = default;
        XBuffer& operator=(XBuffer&&) noexcept = default;
        /// A typed buffer over a low-level one (tests, benchmarks, tools).
        explicit XBuffer(XUntypedBuffer&& other) noexcept
            : XUntypedBuffer(std::move(other)) {}

        void swap(XBuffer& other) noexcept { XUntypedBuffer::swap(other); }
        friend void swap(XBuffer& a, XBuffer& b) noexcept { a.swap(b); }

        // ---- Create -------------------------------------------------------
        static XBuffer create(std::size_t reserve_bytes = 4096) {
            static_assert(detail::not_recursive_v<T>, "T cannot be the root of an XBuffer");
            XBuffer xbuf(construct_tag{}, reserve_bytes);
            (void)xbuf.XUntypedBuffer::template make<T>();
            return xbuf;
        }

        static XBuffer create(std::size_t initial_bytes, MaximumCapacity cap) {
            static_assert(detail::not_recursive_v<T>, "T cannot be the root of an XBuffer");
            XBuffer xbuf(construct_tag{}, initial_bytes, cap);
            (void)xbuf.XUntypedBuffer::template make<T>();
            return xbuf;
        }

        /// Non-throwing buffer creation (safe in -fno-exceptions builds).
        static XResult<XBuffer> try_create(std::size_t reserve_bytes = 4096) {
            static_assert(detail::not_recursive_v<T>, "T cannot be the root of an XBuffer");
            auto created = XUntypedBuffer::try_create<T>(reserve_bytes);
            if (!created) return std::move(created).error();
            return XResult<XBuffer>(XBuffer(std::move(*created)));
        }

        static XResult<XBuffer> try_create(std::size_t initial_bytes, MaximumCapacity cap) {
            static_assert(detail::not_recursive_v<T>, "T cannot be the root of an XBuffer");
            auto created = XUntypedBuffer::try_create<T>(initial_bytes, cap);
            if (!created) return std::move(created).error();
            return XResult<XBuffer>(XBuffer(std::move(*created)));
        }

        // ---- Limits -------------------------------------------------------
        /// This buffer's limit (the payload never grows past it).
        size_type maximum_capacity() const noexcept { return XUntypedBuffer::maximum_capacity(); }
        using XUntypedBuffer::growth_policy;
        using XUntypedBuffer::set_growth_policy;
        using XUntypedBuffer::set_maximum_capacity;  // experimental
        using XUntypedBuffer::grow;
        using XUntypedBuffer::shrink_to_fit;
        using XUntypedBuffer::get_size;
        using XUntypedBuffer::address_stable;
        using XUntypedBuffer::prefetch_for_update;
        /// Storage tuning (experimental): the reservation, its enabled part,
        /// returning a VM reservation's tail pages, and prefault() (every page
        /// made resident and writable before a latency-critical period, no
        /// byte changed; USER_GUIDE section 9).
        using XUntypedBuffer::reserved_bytes;
        using XUntypedBuffer::accessible_bytes;
        using XUntypedBuffer::reclaim_tail_pages;
        using XUntypedBuffer::prefault;

        // ---- Access -------------------------------------------------------
        // A proxy of the root: valid across moves of the payload and of this
        // buffer, fail-soft (xbuffer_proxy.hpp). With a field list its fields
        // have named accessors: buf.root().units().emplace_back().hp() = 5.
        XRef<T> root() noexcept { return XUntypedBuffer::ref<T>(); }

        /// A plain reference to the root with no protection: it dangles when
        /// the payload moves: on a movable slot or a Relocating buffer, a proxy
        /// operation that needs room, the end of a scope that grew past the
        /// storage, edit() with an expected_growth, grow() past the
        /// reservation, or a reload that does not fit. On every storage but
        /// XStorage::Pinned the first three may also lay the content out again
        /// (USER_GUIDE 3.4). Prefer root(), or a pin
        /// scope (edit / read), inside which it cannot move.
        T& plain_root() { return this->template root_as<T, true>(); }
        const T& plain_root() const { return const_cast<XBuffer*>(this)->plain_root(); }  // it writes nothing
        /// Pin scopes: f gets a plain reference to the root that cannot dangle.
        template <typename F>
        [[nodiscard("edit() returns false when a change in it failed, or when an earlier failure kept it from "
                    "running: see error_message() and clear_error()")]]
        bool edit(F&& f, size_type expected_growth = 0) { return XUntypedBuffer::edit<T>(std::forward<F>(f), expected_growth); }
        template <typename F>
        decltype(auto) read(F&& f) { return this->template read_as<T, true>(std::forward<F>(f)); }
        /// read(f) and plain_root() through a const buffer write nothing in
        /// it: several threads may read one buffer this way at the same time
        /// while none changes it (std::as_const(buf).read(f)). Nothing pins the
        /// content, so f must not change the buffer either.
        template <typename F>
        auto read(F&& f) const { return this->template read_as<T, true>(std::forward<F>(f)); }
        /// Proxy transaction: f(XRef<T> root) -> void or bool; its proxy
        /// writes all stay or are all rolled back (see XUntypedBuffer).
        template <typename F>
        [[nodiscard]] XStatus transact(F&& f) { return XUntypedBuffer::transact<T>(std::forward<F>(f)); }
        /// Empties the buffer and makes a new root; a proxy of it (proxies
        /// of the old content become stale).
        XRef<T> reset() {
            (void)XUntypedBuffer::reset<T>();
            return XUntypedBuffer::ref<T>();
        }
        /// Returns true if a root object exists.
        bool has_root() const { return XUntypedBuffer::has_root<T>(); }

        // ---- Errors -------------------------------------------------------
        using XUntypedBuffer::ok;
        using XUntypedBuffer::error;
        using XUntypedBuffer::error_message;
        using XUntypedBuffer::clear_error;

        // ---- Send ---------------------------------------------------------
        XBUFFER_DETAIL_INLINE std::string save_verified(XSaveOptions options = {}) { return XUntypedBuffer::save_verified<T>(options); }
        void save_verified_into(std::string& out, XSaveOptions options = {}) {
            XUntypedBuffer::save_verified_into<T>(out, options);
        }
        XResult<std::string> try_save_verified(XSaveOptions options = {}) {
            return XUntypedBuffer::try_save_verified<T>(options);
        }
        XStatus try_save_verified_into(std::string& out, XSaveOptions options = {}) {
            return XUntypedBuffer::try_save_verified_into<T>(out, options);
        }
        /// The wire without the copy: the bytes save_verified(options) would write now, in the buffer's own
        /// memory (USER_GUIDE 4.6). While the XBorrowedWire exists the buffer must not change: read(), the
        /// saves, clone() and queries are allowed, edit(), writes, a move or the destruction are not.
        /// With `scratch` (reused by the caller) always a wire: borrowed when possible, else saved there as
        /// save_verified_into does, with its errors.
        [[nodiscard]] XBorrowedWire borrow_wire(std::string& scratch, XSaveOptions options = {}) {
            return XUntypedBuffer::borrow_wire<T>(scratch, options);
        }
        [[nodiscard]] XResult<XBorrowedWire> try_borrow_wire(std::string& scratch, XSaveOptions options = {}) {
            return XUntypedBuffer::try_borrow_wire<T>(scratch, options);
        }
        /// Without one: nullopt when the bytes cannot be borrowed (a normal result: any state may give it).
        [[nodiscard]] XBUFFER_DETAIL_INLINE std::optional<XBorrowedWire> borrow_wire(XSaveOptions options = {}) noexcept {
            return XUntypedBuffer::borrow_wire<T>(options);
        }
        std::string save_compact(XCompactOptions options = {}) { return XUntypedBuffer::save_compact<T>(options); }
        void save_compact_into(std::string& out, XCompactOptions options = {}) { XUntypedBuffer::save_compact_into<T>(out, options); }
        /// Composed save (experimental): the compact wire with fields assigned on the way (xassign).
        template <typename A0, typename... A>
        void save_compact_into(std::string& out, XCompactOptions options, const XAssign<A0>& first,
                               const XAssign<A>&... rest) {
            XUntypedBuffer::save_compact_into<T>(out, options, first, rest...);
        }
        XResult<std::string> try_save_compact(XCompactOptions options = {}) {
            return XUntypedBuffer::try_save_compact<T>(options);
        }
        XStatus try_save_compact_into(std::string& out, XCompactOptions options = {}) {
            return XUntypedBuffer::try_save_compact_into<T>(out, options);
        }
        template <typename... M>
        [[nodiscard]] std::size_t save_compact_into(std::span<char> out, XCompactOptions options = {},
                                                    const XAssign<M>&... assigns) {
            return XUntypedBuffer::save_compact_into<T>(out, options, assigns...);
        }
        template <typename... M>
        [[nodiscard]] XResult<std::size_t> try_save_compact_into(std::span<char> out, XCompactOptions options = {},
                                                                 const XAssign<M>&... assigns) {
            return XUntypedBuffer::try_save_compact_into<T>(out, options, assigns...);
        }
        template <typename... M>
        [[nodiscard]] std::size_t save_compact_at(std::string& out, std::size_t offset, XCompactOptions options = {},
                                                  const XAssign<M>&... assigns) {
            return XUntypedBuffer::save_compact_at<T>(out, offset, options, assigns...);
        }
        template <typename... M>
        [[nodiscard]] XResult<std::size_t> try_save_compact_at(std::string& out, std::size_t offset,
                                                               XCompactOptions options = {},
                                                               const XAssign<M>&... assigns) {
            return XUntypedBuffer::try_save_compact_at<T>(out, offset, options, assigns...);
        }
        template <typename A0, typename... A>
        XStatus try_save_compact_into(std::string& out, XCompactOptions options, const XAssign<A0>& first,
                                      const XAssign<A>&... rest) {
            return XUntypedBuffer::try_save_compact_into<T>(out, options, first, rest...);
        }

        // ---- Receive into a new buffer (full validation) ------------------
        /// A new buffer holding `data` (at most `cap`, default the default
        /// maximum capacity), with the full check; throws XException on a
        /// rejected wire. Receivers that reuse one buffer use XReceiver.
        static XBuffer load(XByteView data, std::optional<MaximumCapacity> cap = std::nullopt) {
            XBuffer xbuf;
            XBUFFER_VREQUIRE(xbuf.load_verified_v<T>(data, cap, default_memory_resource(), "XBuffer<T>::load()"));
            return xbuf;
        }
        /// load without exceptions: the buffer, or the code and message load would have thrown.
        static XResult<XBuffer> try_load(XByteView data, std::optional<MaximumCapacity> cap = std::nullopt) {
            return detail::try_v_emplace<XBuffer>([&](XBuffer& xbuf) {
                return xbuf.load_verified_v<T>(data, cap, default_memory_resource(), "XBuffer<T>::try_load()");
            });
        }

        // ---- Deltas (docs/DELTA_SYNC.md) ----------------------------------
        XBUFFER_DETAIL_INLINE XDeltaStats save_delta_into(std::string& out, XDeltaBaseline& baseline,
                                                          XDeltaOptions options = {}) {
            return XUntypedBuffer::save_delta_into<T>(out, baseline, options);
        }
        XBUFFER_DETAIL_INLINE std::size_t save_delta_into(std::span<char> out, XDeltaBaseline& baseline,
                                                          XDeltaOptions options = {}) {
            return XUntypedBuffer::save_delta_into<T>(out, baseline, options);
        }
        std::string save_delta(XDeltaBaseline& baseline, XDeltaOptions options = {}) {
            return XUntypedBuffer::save_delta<T>(baseline, options);
        }
        XResult<XDeltaStats> try_save_delta_into(std::string& out, XDeltaBaseline& baseline,
                                                 XDeltaOptions options = {}) {
            return XUntypedBuffer::try_save_delta_into<T>(out, baseline, options);
        }
        XResult<std::size_t> try_save_delta_into(std::span<char> out, XDeltaBaseline& baseline,
                                                 XDeltaOptions options = {}) {
            return XUntypedBuffer::try_save_delta_into<T>(out, baseline, options);
        }
        XResult<std::string> try_save_delta(XDeltaBaseline& baseline, XDeltaOptions options = {}) {
            return XUntypedBuffer::try_save_delta<T>(baseline, options);
        }
        using XUntypedBuffer::touch;
        using XUntypedBuffer::touch_set;
        using XUntypedBuffer::stop_delta_tracking;

        // ---- Copies and layout --------------------------------------------
        XBuffer clone() const { return XBuffer(XUntypedBuffer::clone()); }
        void clone_into(XBuffer& dst) const { XUntypedBuffer::clone_into(dst); }
        XResult<XBuffer> try_clone() const {
            auto cloned = XUntypedBuffer::try_clone();
            if (!cloned) return std::move(cloned).error();
            return XResult<XBuffer>(XBuffer(std::move(*cloned)));
        }
        XStatus try_clone_into(XBuffer& dst) const { return XUntypedBuffer::try_clone_into(dst); }
        /// Relayout of a sender's content in place (see XUntypedBuffer::relayout).
        [[nodiscard]] XStatus relayout() { return XUntypedBuffer::relayout<T>(); }
        bool relayout_advised() noexcept { return XUntypedBuffer::relayout_advised<T>(); }

        // ---- Low level (USER_GUIDE "Low-level interface": no promise) -----
        XUntypedBuffer& raw() noexcept { return *this; }
        const XUntypedBuffer& raw() const noexcept { return *this; }
    };
} // namespace xbuffer

#endif // XBUFFER_BUFFER_HPP
