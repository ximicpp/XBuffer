#ifndef XBUFFER_BUFFER_HPP
#define XBUFFER_BUFFER_HPP

// XUntypedBuffer (one root object per buffer), XBuffer<T> and XByteView. Part of
// xbuffer.hpp; include that. API: docs/USER_GUIDE.md.

#include "xbuffer_schema_hash.hpp"

namespace xbuffer {
    namespace detail {
        template <class U> consteval bool compact_direct_supported();
        template <class T> std::size_t measure_compact(const T& root, std::size_t limit, std::uint32_t slack_div) noexcept;

        // The slack relayout writes and relayout_advised measures with.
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
        // Null once it is destroyed: a relayout from a later thread_local destructor uses
        // its own.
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
        // The thread's transaction undo log; null once it is destroyed.
        inline TxLog* tx_thread_log() noexcept {
            if (!tx_log_available()) return nullptr;
            static thread_local ThreadTxLog local;
            return &local.log;
        }
#else
        // No per-thread caches (XBUFFER_THREAD_CACHES).
        constexpr std::string* relayout_thread_scratch() noexcept { return nullptr; }
        constexpr TxLog* tx_thread_log() noexcept { return nullptr; }
#endif

        // The send and relayout paths outside the per-message fast ones are compiled once:
        // what they need of a root type T is in these tables.

        // The compact wire of an image's T root (null: save_compact does not admit T), without
        // the slack that would pass the buffer's maximum.
        struct CompactImageOps {
            std::size_t (*write)(XBufferCore&, char* out, std::size_t limit, std::uint32_t slack_div) noexcept;
            // slack_div becomes 0 when the slack is left out.
            std::size_t (*measure)(XBufferCore&, std::uint32_t& slack_div) noexcept;
        };
        // A table of its own: every root key has it and must not bring in the walks of a send.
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
        const RootTypeOps& runtime_root_ops(const XBufferCore& core) noexcept;
        template <class T>
        XBUFFER_DETAIL_INLINE const RootTypeOps& root_ops_of([[maybe_unused]] const XBufferCore& core) noexcept {
            if constexpr (runtime_root_v<T>) return runtime_root_ops(core);
            else return root_type_ops<T>;
        }

        struct VerifiedPathsAccess {
            // Compiled once (the _in forms: inline in another of these). `listed`: see
            // XBufferCore::replace_free_blocks_v (null: no room for the free directory is a failure).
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
            // A compact wire writes its own free state: its header check does not recompute the
            // free directory, which inside a scope would make held blocks reusable.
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
            template<class... M> static vstatus compact_output_disjoint_v(const XBufferCore&, std::size_t,
                                                                          const std::string&, const XAssign<M>&...);
            template<class T, class... M> static vstatus save_compact_span_v(XBufferCore&, std::size_t, std::span<char>,
                                                                             XCompactOptions, std::size_t&, const XAssign<M>&...);
        };
    }
} // namespace xbuffer

#include "xbuffer_proxy.hpp"

namespace xbuffer {
    // The bytes of a wire or delta as the load, reload and apply entries take them. A
    // view: the bytes must outlive the call.
    class XByteView {
    public:
        template <typename S>
            requires std::is_convertible_v<const S&, std::string_view>
        XByteView(const S& text) noexcept : bytes_(bytes_of(text)) {}

        template <typename R>
            requires (std::is_convertible_v<const R&, std::span<const std::byte>> &&
                      !std::is_convertible_v<const R&, std::string_view>)
        XByteView(const R& bytes) noexcept : bytes_(bytes) {}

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

    // A wire given by borrow_wire(): the buffer's own bytes, or the caller's string when they
    // had to be saved there. It owns nothing. While it exists, neither the buffer nor that
    // string may change (USER_GUIDE 4.6; nothing checks it).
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
        XBUFFER_DETAIL_INLINE XBorrowedWire(const char* data, std::size_t size) noexcept : data_(data), size_(size) {}

        const char* data_ = nullptr;
        std::size_t size_ = 0;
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

        XUntypedBuffer(const char* data, std::size_t size, MaximumCapacity cap)
            : XBufferCore(data, size, cap) {
            flags_.typed_root_access_allowed = false;
        }

        XUntypedBuffer(WirePayload wire, std::size_t size, MaximumCapacity cap)
            : XBufferCore(wire, size, cap) {
            flags_.typed_root_access_allowed = false;
        }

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

        /// The address is stable until this buffer's storage is replaced or destroyed.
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
            // The smallest slot may not hold the root: move to one that does.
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
        // XBufferCore::pin_bare_free): a block made while it is open takes it over and the close
        // exits that block. Counted: entered on the lineage's block (ctl; null when the entry
        // failed), which follows the content if this object moves.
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
            // False: a failure was recorded inside it.
            XBUFFER_DETAIL_INLINE bool close() noexcept {
                open = false;
                if (bare) [[likely]] return core->pin_close_bare();
                return close_counted(core, ctl);
            }
            XBUFFER_DETAIL_NOINLINE static bool close_counted(XBufferCore* core, detail::XCtl* ctl) noexcept {
                const bool ok = core->ok();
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

        // The root for a pin scope, after room for `expected_growth`. A relocating reservation
        // more than half full moves now, as it cannot inside the scope. Room that cannot be made
        // is left to the operation inside.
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
        // When the root key is T's the root is at root_at, read with one compare. Anything else
        // takes the checked path.
        template<typename T>
        T& root() { return root_as<T, false>(); }

        template<typename T>
        const T& root() const { return const_cast<XUntypedBuffer*>(this)->template root<T>(); }  // it writes nothing

    private:
        // `Typed`: for XBuffer<T>, whose errors speak of that interface.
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

        // Out of line so the inlined compare stays a compare and a load: a root read through
        // another type (same fingerprint, or any type when the root type has no schema name),
        // or a failure.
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
        // A proxy of the root: valid across moves of the payload and of this object; fail-soft.
        // When the buffer has no root of type T a write through it records no_root.
        template<typename T>
        XRef<T> ref() noexcept {
            const proxy_detail::RootPath path{root_at};
            if (this->template root_is<T>()) [[likely]]
                if (auto* const ctl = control()) [[likely]] return XRef<T>(proxy_detail::Anchor(ctl), path);
            return XRef<T>(anchor_checked<T>(), path);
        }

    private:
        template<typename T>
        XBUFFER_DETAIL_NOINLINE proxy_detail::Anchor anchor_checked() noexcept {
            auto* const ctl = control();
            if (!ctl) return proxy_detail::Anchor();
            return find_verified_root_ptr<T>() ? proxy_detail::Anchor(ctl) : proxy_detail::Anchor::no_root(ctl);
        }

    public:
        // Proxy transaction: f(XRef<T> root) runs once, and either all of its writes through
        // proxies of this buffer stay or none do. f returns void or bool. Rolled back: f returned
        // false (aborted), an operation inside failed (its code), or f threw (rethrown). Refused
        // before f: a recorded failure (its code), no root of T (no_root), a pin scope open
        // (borrowed), a replica that follows deltas or a transaction already open
        // (invalid_state), no host memory (host_allocation_failed).
        //
        // Plain references from proxies write without saving: write through proxies only. Inside
        // f, edit, build, relayout and a delta of this buffer are refused and roll back. A reset,
        // reload or clone_into of it, or a move or swap of this object, ends the transaction with
        // its writes kept: invalid_state. A transaction on another buffer inside f is not atomic
        // together with this one.
        template<typename T, typename F>
        [[nodiscard]] XBUFFER_DETAIL_INLINE XStatus transact(F&& f) {
            using R = std::invoke_result_t<F&, XRef<T>&>;
            static_assert(std::is_void_v<R> || std::is_same_v<R, bool>,
                          "transact(f): f must return void or bool (false rolls back)");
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
                this->clear_error();  // nothing is lost: the caller has the failure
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
        XBUFFER_DETAIL_NOINLINE XStatus tx_leave(detail::TxLog& log, bool keep) {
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
        // f threw: roll back, when the transaction is still this buffer's.
        XBUFFER_DETAIL_COLD void tx_unwind(detail::TxLog& log) noexcept {
            if (this->tx_log() == &log) this->tx_rollback();
            tx_free(&log);
        }
        static void tx_free(detail::TxLog* log) noexcept {
            if (log && log->heap) delete log;
        }

    public:
        // Pin scope: f(T& root) with plain references at plain speed. No byte of the payload moves
        // while it runs; the entry and the end may move it. A relocating reservation cannot go past
        // its end inside a scope (`borrowed`): it moves at the entry when more than half used, and
        // after such a failure at the end, so the same scope works when it is run again. An
        // Explicit buffer does not grow inside a scope (`out_of_storage`). False when an operation
        // inside failed (the first failure is error()); that operation has no effect, and with
        // exceptions the rest of f is skipped. f may not return a pointer, reference, string_view
        // or span.
        template<typename T, typename F>
        [[nodiscard("edit() returns false when a change in it failed, or when an earlier failure kept it from "
                    "running: see error_message() and clear_error()")]]
        XBUFFER_DETAIL_INLINE bool edit(F&& f, size_type expected_growth = 0) {
            using R = std::invoke_result_t<F&, T&>;
            static_assert(std::is_void_v<R>,
                "edit(f): f must return void (a value made inside may point into the payload; "
                "use read(f) to compute a value)");
            // No growth asked, the root key is T's and nothing has to happen first (edit_quiet).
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
            return scope.close();
#else
            try {
                f(*entry.root);
            } catch (...) {
                return edit_catch_and_close(entry.ctl);
            }
            if (entry.ctl == nullptr) [[likely]] return this->pin_close_bare();
            return PinScope::close_counted(this, entry.ctl);
#endif
        }

    private:
#if !XBUFFER_NO_EXCEPTIONS
        XBUFFER_DETAIL_COLD bool edit_catch_and_close(detail::XCtl* ctl) {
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
        // The root (null: nothing entered) and the block the scope counts on (null: a bare scope).
        template<typename T>
        struct ScopeEntry {
            T* root;
            detail::XCtl* ctl;
        };
        // edit's entry when something has to happen first: a failed buffer refuses, a payload
        // that may move moves, a nested scope counts on the lineage's block.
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
        // A message in one step: reset<T>(), then f(T& root) in a pin scope on the fresh root,
        // otherwise as edit<T>(). A failed buffer starts over (reset clears the failure).
        //
        // A Relocating buffer whose reservation proves too small is built again with at least
        // twice the size, until it fits or the buffer is at its maximum. So f may run more than
        // once and must only write into the buffer. The larger reservation stays.
        template<typename T, typename F>
        [[nodiscard("build() returns false when the message was not built: see error_message()")]]
        XBUFFER_DETAIL_INLINE bool build(F&& f, size_type expected_growth = 0) {
            using R = std::invoke_result_t<F&, T&>;
            static_assert(std::is_void_v<R>,
                "build(f): f must return void (a value made inside may point into the payload; "
                "use read(f) to compute a value)");
            // Each message of a stream: the root key is T's and a bare scope may open.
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
            if (scope.close()) [[likely]] return true;
            return build_again<T>(f);
        }

    private:
        template<typename T>
        XBUFFER_DETAIL_NOINLINE T& reset_cold() {
            return reset<T>();
        }
        // A bare scope when one may open and no growth is asked, else edit's entry.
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
        // edit or build inside a transaction (plain references write without saving): refused,
        // and the transaction rolls back.
        template<typename T>
        XBUFFER_DETAIL_COLD ScopeEntry<T> refuse_in_transaction() noexcept {
            this->record_error(XErrc::invalid_state);
            return {nullptr, nullptr};
        }
        // A failure a larger reservation can cure: the scope could not move the payload, and its
        // close did (`moved`) or the buffer can still grow.
        bool build_outgrew(bool moved) const noexcept {
            const XErrc e = error();
            if ((e != XErrc::out_of_storage && e != XErrc::borrowed) || this->pinned()) return false;
            return moved || (!this->address_stable() && reservation_limit() < maximum_capacity());
        }
        // build's later attempts (at most 16), with the reservation the scope's close moved to or
        // one of at least twice the size reached.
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
                if (scope.close()) return true;
            }
            return false;
        }

    public:
        // Read-only pin scope: returns f(const T& root), which may not be (or hold) a pointer,
        // reference, string_view or span.
        template<typename T, typename F>
        decltype(auto) read(F&& f) { return read_as<T, false>(std::forward<F>(f)); }

        // Through a const buffer: writes nothing, so several threads may read at the same time
        // while none changes the buffer. Not a pin scope: f must not change it another way either.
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
            return static_cast<R>(f(const_cast<XUntypedBuffer*>(this)->template root_as<T, Typed>()));  // also for void
        }

        // read's scope on a lineage with a block, or nested in another scope: counted on the
        // block (null: not entered).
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

        // The image holds T's fingerprint: a root of a type with a schema name was made or loaded.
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

        // Compacts away spare tail capacity first, but not inside a transaction, whose rollback
        // writes the old image into this length.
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

        template <typename T>
        XStatus try_save_verified_into(std::string& out, XSaveOptions options = {}) {
            return detail::try_v([&]() -> detail::vstatus {
                XBUFFER_VTRY(this->refuse_pinned_emit_v("save_verified<T>()", &out));
                if (this->block_failed()) [[unlikely]] return this->refuse_failed_emit_v_slow(out);
                return detail::VerifiedPathsAccess::save_into_v<T>(*this, out, options);
            });
        }

        template <typename T>
        XResult<std::string> try_save_verified(XSaveOptions options = {}) {
            std::string out;
            if (XStatus saved = try_save_verified_into<T>(out, options); !saved) [[unlikely]] return std::move(saved).error();
            return out;
        }

        // The buffer's own bytes, when they are the wire save_verified<T>(options) would write now,
        // else nullopt (it would be compacted, no root of T, a recorded failure, a scope that grew
        // past the slot, ...). Never allocates, moves, writes or reports.
        template <typename T>
        [[nodiscard]] XBUFFER_DETAIL_INLINE std::optional<XBorrowedWire> borrow_wire(XSaveOptions options = {}) noexcept {
            static_assert(::xbuffer::detail::explain_wire_admission<std::remove_cvref_t<T>>(),
                "borrow_wire<T>() requires an admitted fixed-schema wire type.");
            XBUFFER_DETAIL_CHECK_SENT_IMAGE(T);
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
                    return XBorrowedWire(image, used);
                return std::nullopt;
            }
        }

        // The same bytes always: borrowed when possible, else saved into `scratch` by
        // save_verified_into.
        template <typename T>
        [[nodiscard]] XBorrowedWire borrow_wire(std::string& scratch, XSaveOptions options = {}) {
            if (auto wire = borrow_wire<T>(options)) [[likely]] return std::move(*wire);
            save_verified_into<T>(scratch, options);
            return XBorrowedWire(scratch.data(), scratch.size());
        }

        template <typename T>
        [[nodiscard]] XResult<XBorrowedWire> try_borrow_wire(std::string& scratch, XSaveOptions options = {}) {
            if (auto wire = borrow_wire<T>(options)) [[likely]] return XResult<XBorrowedWire>(std::move(*wire));
            if (XStatus saved = try_save_verified_into<T>(scratch, options); !saved) [[unlikely]] return std::move(saved).error();
            return XResult<XBorrowedWire>(XBorrowedWire(scratch.data(), scratch.size()));
        }

        // Compacted wire by direct traversal: preorder blocks, short strings inline, no holes,
        // capacity == size except the bounded slack of XCompactOptions (slack_div = 0: the
        // canonical, smallest wire). The source is unchanged.
        template <typename T>
        XBUFFER_DETAIL_INLINE void save_compact_into(std::string& out, XCompactOptions options = {}) {
            if (refuse_failed_emit(out)) return;
            if (detail::VerifiedPathsAccess::try_save_compact_into<T>(*this, out, options.slack_div)) [[likely]]
                return;
            save_compact_into_checked<T>(out, options);
        }

        template <typename T>
        XStatus try_save_compact_into(std::string& out, XCompactOptions options = {}) {
            return detail::try_v([&]() -> detail::vstatus {
                XBUFFER_VTRY(refuse_failed_emit_v(out));
                if (detail::VerifiedPathsAccess::try_save_compact_into<T>(*this, out, options.slack_div)) [[likely]]
                    return detail::vok();
                return save_compact_into_checked_v<T>(out, options);
            });
        }

        // The wire save_compact_into would write after `*a.target = *a.source` for every
        // assignment (sources read as they were), without changing this buffer or any source.
        // Targets are distinct, non-overlapping member subobjects of the root (not inside a
        // container). Throws XException on a bad target or source, or past the wire limit; out
        // is then empty.
        template <typename T, typename A0, typename... A>
        void save_compact_into(std::string& out, XCompactOptions options, const XAssign<A0>& first,
                               const XAssign<A>&... rest) {
            if constexpr (detail::save_self_check)
                XBUFFER_VREQUIRE(detail::VerifiedPathsAccess::compact_output_disjoint_v(*this, sizeof(*this), out, first, rest...));
            if (refuse_failed_emit(out)) return;
            XBUFFER_VREQUIRE(save_composed_into_checked_v<T>(out, options, first, rest...));
        }

        template <typename T, typename A0, typename... A>
        XStatus try_save_compact_into(std::string& out, XCompactOptions options, const XAssign<A0>& first,
                                      const XAssign<A>&... rest) {
            return detail::try_v([&]() -> detail::vstatus {
                if constexpr (detail::save_self_check)
                    XBUFFER_VTRY(detail::VerifiedPathsAccess::compact_output_disjoint_v(*this, sizeof(*this), out, first, rest...));
                XBUFFER_VTRY(refuse_failed_emit_v(out));
                return save_composed_into_checked_v<T>(out, options, first, rest...);
            });
        }

        /// Writes the wire into caller storage and returns its size. A larger wire leaves `out`
        /// untouched and returns the size it needs; an empty span asks for the size. An output
        /// that meets this buffer or an input is refused (invalid_state), untouched.
        /// Experimental (USER_GUIDE section 9).
        template <typename T, typename... M>
        [[nodiscard]] std::size_t save_compact_into(std::span<char> out, XCompactOptions options = {},
                                                    const XAssign<M>&... assigns) {
            std::size_t size = 0;
            XBUFFER_VREQUIRE(save_compact_span_checked_v<T>(out, options, size, assigns...));
            return size;
        }

        template <typename T, typename... M>
        [[nodiscard]] XResult<std::size_t> try_save_compact_into(std::span<char> out, XCompactOptions options = {},
                                                                 const XAssign<M>&... assigns) {
            std::size_t size = 0;
            return detail::try_v_into(size, [&]() -> detail::vstatus {
                return save_compact_span_checked_v<T>(out, options, size, assigns...);
            });
        }

        template <typename T>
        std::string save_compact(XCompactOptions options = {}) {
            std::string out;
            save_compact_into<T>(out, options);
            return out;
        }

        template <typename T>
        XResult<std::string> try_save_compact(XCompactOptions options = {}) {
            std::string out;
            if (XStatus saved = try_save_compact_into<T>(out, options); !saved) [[unlikely]] return std::move(saved).error();
            return out;
        }

        // A host allocation failure can leave the free state incomplete: recompute it from the
        // live graph.
        template <typename T>
        void ensure_hole_table(const T& root) {
            XBUFFER_VREQUIRE(ensure_hole_table_v(root));
        }

        template <typename T>
        detail::vstatus ensure_hole_table_v(const T& root, bool* listed = nullptr) {
            if (this->free_table_complete() || this->split()) return detail::vok();
            std::vector<WireHole> holes;
            XBUFFER_VTRY(detail::verify_structural_wire_graph(root, *this, nullptr, 0, false, &holes));
            return this->replace_free_blocks_v(holes, listed);
        }

        template <typename T>
        XWireHeader image_wire_header() const {
            // The used extent: used_end, at least the header, at most the logical length.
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

        template <typename T>
        static XUntypedBuffer load_verified(XByteView data,
                                     std::optional<MaximumCapacity> cap = std::nullopt) {
            XUntypedBuffer xbuf;
            XBUFFER_VREQUIRE(xbuf.load_verified_v<T>(data, cap));
            return xbuf;
        }

        /// The code and message load_verified would have thrown, also in builds without exceptions.
        template <typename T>
        static XResult<XUntypedBuffer> try_load_verified(XByteView data,
                                                  std::optional<MaximumCapacity> cap = std::nullopt) {
            return detail::try_v_emplace<XUntypedBuffer>([&](XUntypedBuffer& xbuf) {
                return xbuf.load_verified_v<T>(data, cap);
            });
        }

        /// Verified load INTO this buffer, reusing its mapping, maximum capacity and owner
        /// registration. Every reference, pointer and span into the previous content is
        /// invalidated; proxies re-resolve. On failure the buffer is left empty without typed root
        /// access until a successful reload_verified or reset<T>().
        template <typename T>
        void reload_verified(XByteView data) {
            XBUFFER_VREQUIRE(reload_into<T>(data));
        }

        /// The buffer is left as reload_verified leaves it.
        template <typename T>
        XStatus try_reload_verified(XByteView data) {
            return detail::try_v([&] { return reload_into<T>(data); });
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
                // Free blocks that cannot be listed (no room for the directory at the maximum): the
                // compact wire has none.
                XBUFFER_VREQUIRE(ensure_hole_table_v(*root_ptr, &listed));
                if (!listed) [[unlikely]] return save_compact<T>(XCompactOptions{.slack_div = 0});
            } else {
                ensure_hole_table(*root_ptr);
            }
            const char* base = static_cast<const char*>(this->get_address());
            const auto header = image_wire_header<T>();
            if (options.emission == XWireEmission::automatic) {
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

        // save_compact_into past its reused-output path: the full checks, then the general writer.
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

        template <typename T>
        XBUFFER_DETAIL_INLINE detail::vstatus compact_root_v() {
            if (this->template root_is<T>()) [[likely]] return detail::vok();
            XBUFFER_VTRY(require_typed_root_access_v("save_compact<T>(): unverified payload cannot be relabeled as verified"));
            XBUFFER_VTRY(require_schema_match_v<T>("save_compact<T>(): schema mismatch for requested root type"));
            if (!detail::find_root<T>(*this))
                XBUFFER_VFAIL(XException, XErrc::no_root, "save_compact<T>(): no root object of requested type");
            return detail::vok();
        }

        // Without touching any output.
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

        // The small image's in-place path is inline at the caller (a receive loop). `fresh`: the
        // XReceiver's capacity, used only when this buffer has no storage.
        template <typename T, typename... Fresh>
        XBUFFER_DETAIL_INLINE detail::vstatus reload_into(std::span<const std::byte> data,
                                                          const Fresh&... fresh) {
            constexpr const char* who = "reload_verified<T>()";
            const std::size_t size = data.size_bytes();
            if (admit_image<T>(data) && size <= small_reload_max && detail::small_reload_fast_path &&
                this->can_reload_image_in_place(size)) [[likely]] {
                // At most small_reload_max: the inline bitmaps suffice.
                if (!this->reload_image_in_place(reinterpret_cast<const char*>(data.data()), size)) [[unlikely]]
                    return reload_storage_failed();
                XBUFFER_ROLLBACK_BEGIN
                    auto* root_ptr = detail::image_root<T>(*this);
                    XBUFFER_VTRY(detail::verify_loaded_image(*root_ptr, *this, nullptr, who));
                    publish_loaded_root<T>(root_ptr);
                XBUFFER_ROLLBACK_END(reset_arena(0))
                return detail::vok();
            }
            return reload_into_general<T>(data, fresh...);
        }
        // A buffer that has storage keeps its own limit.
        template <typename T>
        XBUFFER_DETAIL_NOINLINE detail::vstatus reload_into_general(std::span<const std::byte> data,
                                                                    const MaximumCapacity& fresh) {
            if (this->data() == nullptr) [[unlikely]] return reload_into_empty<T>(data, fresh);
            return reload_into_general<T>(data);
        }
        // Storage with the receiver's MaximumCapacity, as its load gives. On failure the buffer is
        // as before (a wire above the limit: capacity_exceeded).
        template <typename T>
        XBUFFER_DETAIL_COLD detail::vstatus reload_into_empty(std::span<const std::byte> data,
                                                              const MaximumCapacity& fresh) {
            const XGrowPolicy own = this->growth_policy();
            XBUFFER_ROLLBACK_BEGIN
                XBUFFER_VTRY(this->create_receiver_storage(std::min<size_type>(data.size_bytes(), fresh.value),
                                                           fresh));
                XBUFFER_VTRY(reload_into_general<T>(data));
            XBUFFER_ROLLBACK_END(this->drop_receiver_storage(own))
            return detail::vok();
        }
        template <typename T>
        XBUFFER_DETAIL_NOINLINE detail::vstatus reload_into_general(std::span<const std::byte> data) {
            constexpr const char* who = "reload_verified<T>()";
            bool refused = false;
            XBUFFER_ROLLBACK_BEGIN
                auto& retained = retained_reload_scratch();
                XWireHeader header{};
                detail::WireLayout layout;
                XBUFFER_VTRY(admit_wire_header<T>(data, header, who, layout));
                refused = this->scope_refuses(header.used_bytes);
                if (refused) XBUFFER_VFAIL(XException, XErrc::borrowed, scope_refused_message);
                XBUFFER_VTRY(reinit_from_wire({layout.stored, layout.extents, layout.extent_count}, header.used_bytes));
                XBUFFER_VTRY(finish_verified_load<T>(header.used_bytes, who, &retained));
            XBUFFER_ROLLBACK_END(if (!refused) reset_arena(0))
            return detail::vok();
        }

        // Into a default-constructed buffer: dense slot-sized images take the direct slot path with
        // in-place verification.
        template <typename T>
        XBUFFER_DETAIL_INLINE detail::vstatus load_verified_v(std::span<const std::byte> data,
                                                              std::optional<MaximumCapacity> cap,
                                                              const char* who = "load_verified<T>()") {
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
                XBUFFER_VTRY(detail::verify_loaded_image(*root_ptr, *this, nullptr, who));
                publish_loaded_root<T>(root_ptr);
                return detail::vok();
            }
            return load_verified_general<T>(data, cap, who);
        }

        template <typename T>
        XBUFFER_DETAIL_NOINLINE detail::vstatus load_verified_general(std::span<const std::byte> data,
                                                                      std::optional<MaximumCapacity> cap,
                                                                      const char* who) {
            std::size_t used = 0;
            XBUFFER_VTRY(load_image_general(data, cap, detail::root_type_id_of<T>(*this), detail::root_schema_hash<T>(*this),
                                            used, who));
            return finish_verified_load<T>(used, who);
        }
        XBUFFER_DETAIL_NOINLINE detail::vstatus load_image_general(std::span<const std::byte> data,
                                                                   const std::optional<MaximumCapacity>& cap,
                                                                   std::uint64_t root_type_id, std::uint64_t schema_hash,
                                                                   std::size_t& used_out, const char* who) {
            XWireHeader header{};
            detail::WireLayout layout;
            XBUFFER_VTRY(admit_wire_header_of(data, header, who, layout, root_type_id, schema_hash));
            const auto used = static_cast<std::size_t>(header.used_bytes);
            // M1: without an explicit limit a wire may claim at most the default maximum; a sparse
            // wire of a few hundred bytes could otherwise make the receiver reserve up to MAX_PAYLOAD.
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
        // Delta sync (xbuffer_delta.hpp, docs/DELTA_SYNC.md). Writes a delta that turns the state
        // `baseline` records (what one receiver holds) into this buffer's current state, and
        // advances `baseline`. An empty baseline gives a key delta, which applies to any buffer.
        // When nothing changed `out` is empty and the version does not advance.
        template <typename T>
        XDeltaStats save_delta_into(std::string& out, XDeltaBaseline& baseline, XDeltaOptions options = {});
        /// Into caller memory: returns the delta's size (0: nothing changed). A delta larger than
        /// `out` is not written: its size is returned, `baseline` keeps it and the next
        /// save_delta_into writes it first.
        template <typename T>
        std::size_t save_delta_into(std::span<char> out, XDeltaBaseline& baseline, XDeltaOptions options = {});
        template <typename T>
        std::string save_delta(XDeltaBaseline& baseline, XDeltaOptions options = {});
        template <typename T>
        XResult<XDeltaStats> try_save_delta_into(std::string& out, XDeltaBaseline& baseline, XDeltaOptions options = {});
        template <typename T>
        XResult<std::size_t> try_save_delta_into(std::span<char> out, XDeltaBaseline& baseline, XDeltaOptions options = {});
        template <typename T>
        XResult<std::string> try_save_delta(XDeltaBaseline& baseline, XDeltaOptions options = {});
    private:
        template <typename T>
        XDeltaStats save_delta_into_general(std::string& out, XDeltaBaseline& baseline, XDeltaOptions options);
        template <typename T>
        detail::vstatus save_delta_into_general_v(std::string& out, XDeltaBaseline& baseline, XDeltaOptions options,
                                                  XDeltaStats& out_stats);
    public:
        /// For touched_only deltas: `value` (an object in this payload) and everything it reaches
        /// may have changed. Call it after the change: a container that moved is marked where it is
        /// now.
        template <typename T>
        void touch(const T& value) noexcept;
        /// The payload bytes [p, p + bytes) alone.
        void touch(const void* p, std::size_t bytes) noexcept;
        /// Assigns `value` to `field` only when they differ, then touches it; returns whether it
        /// assigned.
        template <typename T, typename V>
        bool touch_set(T& field, const V& value);
        /// Experimental: ends delta tracking and frees the touch log, for a buffer that will not send
        /// deltas again. A later delta compares everything (a touches one sends a key delta) and
        /// the next pairing starts a new log. Content and baselines stay valid.
        void stop_delta_tracking() noexcept;

        /// Applies a delta to this buffer, which holds the state `cursor` records (any buffer for a
        /// key delta). The result is verified as load_verified<T> verifies a wire. A rejected
        /// non-key delta leaves both as they were; a key delta rejected after its header leaves the
        /// buffer empty and `cursor` cleared. Either way ask the sender for a key delta
        /// (XDeltaBaseline::reset). Element pointers are invalidated; proxies re-resolve.
        template <typename T>
        void apply_delta_verified(XByteView delta, XDeltaCursor& cursor);
        template <typename T>
        XStatus try_apply_delta_verified(XByteView delta, XDeltaCursor& cursor);

    private:
    public:
        /// Empties this buffer and constructs a fresh root of T, reusing the mapping and owner
        /// registration. A size below T's root grows to hold it, whatever the growth policy.
        /// Invalidates references like reload_verified.
        template <typename T>
        XBUFFER_DETAIL_INLINE T& reset() {
            // The same root type again: the root key and the fingerprint already are what make<T>()
            // would write.
            if (this->template root_is<T>()) [[likely]] return reset_same_root<T, true>();
            return reset_general<T>();
        }

    private:
        // Without MayHaveBlock the caller knows the lineage has no block.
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
            // After a failed reload only the header is left: room for the root first (an Explicit
            // buffer grows too). No room: make_inline reports it.
            if constexpr (sizeof(S) <= MAX_PAYLOAD)
                (void)this->make_room(arena_header::block_size(static_cast<std::uint32_t>(sizeof(S))));
            return *this->template make_inline<T>();
        }

    public:
        /// An independent copy in the same process: one copy of the used payload into a new owner
        /// with this buffer's size, maximum capacity, growth policy and pool. No verification.
        /// Throws XException without an arena and XBadAlloc when the owner cannot be created.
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

        /// The same copy into an existing buffer, reusing its mapping, address, registration,
        /// maximum capacity and growth policy. References into dst are invalidated and dst.epoch()
        /// advances. Throws XException when dst is this buffer (nothing changes) and XBadAlloc when
        /// the used bytes exceed dst's maximum; on any other failure dst has no root.
        void clone_into(XUntypedBuffer& dst) const {
            this->refuse_pinned_emit("clone_into()");
            const XBufferCore::WholeImage whole(*this);
            XBUFFER_VREQUIRE(whole.status());
            dst.clone_state_from(*this);
        }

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

        /// Rewrites the content in place as the image save_compact writes, shedding freed blocks
        /// and spare capacity: for a sender that edits in place across ticks. Call it between
        /// ticks, after the sends; relayout_advised() says when. Never for a replica that applies
        /// deltas (its layout must stay its sender's). root() and proxies stay valid; plain
        /// references, pointers, spans and string_views do not (epoch() advances). Each delta
        /// stream sends one larger delta next.
        ///
        /// ok also when the image would not be smaller. Refused, with nothing changed: in a pin
        /// scope (borrowed), with a recorded failure, without a verified root of T (no_root), on a
        /// storage failure (out_of_storage), when the scratch cannot be allocated.
        template <typename T>
        [[nodiscard]] XStatus relayout() {
            using U = std::remove_cv_t<T>;
            static_assert(detail::compact_direct_supported<U>(),
                "relayout<T>(): every stored type must be at most 8-byte aligned");
            return relayout_image(this->template root_is<U>(), detail::compact_image_ops<U>);
        }

    private:
        // Compiled once: `keyed` is root_is<T>(), `image` T's compact_image_ops.
        XBUFFER_DETAIL_NOINLINE XStatus relayout_image(bool keyed, const detail::CompactImageOps& image) {
            if (this->tx_log()) [[unlikely]] {
                this->record_error(XErrc::invalid_state);
                return XError{XErrc::invalid_state, "relayout<T>(): a transaction is open (it rolls back)"};
            }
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
        /// True when used_end is at least twice the used size of the last relayout of this content,
        /// or of the image a relayout would write (measured by one walk on the first call after the
        /// content changed hands). After a known large shrink call relayout() directly.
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
        // The relayout that makes a write's room (xbuffer_verified_paths.hpp).
        template <typename T>
        friend XErrc detail::relayout_root(XBufferCore& core, const detail::GrowthRequest& request) noexcept;
        XErrc relayout_growing(const detail::GrowthRequest& request, bool keyed, const detail::GrowthOps& ops) noexcept;

        // Past admission: the image with slack into `scratch`, the plain one when that is not
        // smaller than used_end, nothing when neither is.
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
        // False: past the format limit, or (slack_div != 0) the image with slack would not shrink
        // used_end.
        bool write_relayout_image(std::string& out, std::uint32_t slack_div, const detail::CompactImageOps& image) {
            if (detail::VerifiedPathsAccess::try_compact(*this, out, slack_div, image)) [[likely]] return true;
            // The writer wants room for used_end bytes without slack (the plain image is never
            // larger) and for the measured image with it.
            const std::size_t used = this->arena_unchecked()->used_end;
            std::size_t bound = used;
            if (slack_div != 0) {
                bound = image.measure(*this, slack_div);
                if (bound == 0 || bound >= used) return false;
            }
            out.reserve(bound + bound / 8);
            return detail::VerifiedPathsAccess::try_compact(*this, out, slack_div, image);
        }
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

        // An image of at most this size is validated with the inline bitmaps.
        static constexpr std::size_t small_reload_max = detail::WireGranuleIndex::inline_extent;

        // The smallest image of T: the header and the root object.
        template <typename T>
        static constexpr std::size_t root_end = XWIRE_PAYLOAD_BEGIN + sizeof(detail::root_storage_t<T>);
        // For a root type known only at run time: its callers compare with root_end<T> too, a
        // constant that the compilers place as they did.
        template <typename T>
        XBUFFER_DETAIL_INLINE bool below_runtime_root([[maybe_unused]] std::size_t used) const noexcept {
            if constexpr (detail::runtime_root_v<T>) return used < XWIRE_PAYLOAD_BEGIN + detail::root_bytes_of<T>(*this);
            else return false;
        }

        // The wire is T's image alone, copied as it is (no holes, holds the root, ends on a word).
        // Any other wire takes admit_wire_header, which reports the first error.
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
            // Big-endian: used_bytes is the high half of the host-order word.
            return words[0] == image_magic && words[1] == detail::root_schema_hash<T>(*this) &&
                   words[2] == detail::root_type_id_of<T>(*this) &&
                   words[3] == (detail::host_big_endian ? detail::word_of(static_cast<std::uint32_t>(size), 0) : size);
        }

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

        // T's root, or its reflected wrapper's, at offset 40; null when the image cannot hold it.
        template <typename T>
        T* loaded_root(std::size_t used) noexcept {
            if (this->arena()->used_end != used || used < root_end<T>) return nullptr;
            if (below_runtime_root<T>(used)) return nullptr;
            return detail::find_root<T>(*this);
        }

        template <typename T>
        XBUFFER_DETAIL_INLINE void publish_loaded_root(T*) noexcept {
            flags_.typed_root_access_allowed = true;
            this->template bind_root<T>();
        }

        // The graph walk, with the image's free blocks tiling the image with the live blocks.
        template <typename T>
        detail::vstatus finish_verified_load(std::size_t used, const char* who,
                                             detail::WireValidationScratch* retained = nullptr) {
            auto* root_ptr = loaded_root<T>(used);
            if (!root_ptr) {
                XBUFFER_VFAIL(XException, XErrc::root_mismatch, std::string(who) + ": root not found");
            }
            XBUFFER_VTRY(detail::verify_loaded_image(*root_ptr, *this, retained, who));
            publish_loaded_root<T>(root_ptr);
            return detail::vok();
        }

        // XCheck::admit: the parse, admission and copy without the graph walk; only that the image
        // holds the root is checked. The rest is the sender's promise: trusted links only.
        template <typename T>
        XBUFFER_DETAIL_INLINE detail::vstatus finish_admitted_load(std::size_t used, const char* who) {
            auto* root_ptr = loaded_root<T>(used);
            if (!root_ptr) [[unlikely]] {
                XBUFFER_VFAIL(XException, XErrc::root_mismatch, std::string(who) + ": root not found");
            }
            publish_loaded_root<T>(root_ptr);
            return detail::vok();
        }

        // A dense image of T in place (each message of a stream), inline in the caller. Everything
        // else takes the general path.
        template <typename T>
        XBUFFER_DETAIL_INLINE detail::vstatus reload_admit_v(std::span<const std::byte> data, const MaximumCapacity& fresh) {
            const std::size_t size = data.size_bytes();
            if (admit_image<T>(data) && this->can_reload_image_in_place(size)) [[likely]] {
                if (!this->reload_image_in_place(reinterpret_cast<const char*>(data.data()), size)) [[unlikely]]
                    return reload_storage_failed();
                publish_loaded_root<T>(detail::image_root<T>(*this));
                return detail::vok();
            }
            return reload_admit_general<T>(data, fresh);
        }

        // The buffer is left empty, as after any failed reload.
        XBUFFER_DETAIL_COLD detail::vstatus reload_storage_failed() {
            reset_arena(0);
            XBUFFER_VFAIL(XBadAlloc, XErrc::out_of_storage, detail::arena_failure_message);
        }

        // A buffer with storage keeps its own limit; one without takes the receiver's.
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

        // XReceiver::prepare: `bytes` bytes of this storage for the caller to write. The content is
        // dropped and the length is 0 until commit. A failure leaves the buffer as a failed reload
        // does; inside a pin scope it is unchanged (borrowed). `Raise`: on a trusted link a maximum
        // below `bytes` is raised, and put back when that fails.
        template <bool Raise>
        XBUFFER_DETAIL_INLINE detail::vstatus prepare_v(std::size_t bytes, const MaximumCapacity& fresh,
                                                        std::span<std::byte>& out) {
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
                // As reload_into_empty.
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

        // XReceiver::commit: the first `bytes` of what prepare gave, checked where they are, become
        // the content, with reload's checks, codes and result.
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
                    XBUFFER_VTRY(detail::verify_loaded_image(*root_ptr, *this, nullptr, "XReceiver::commit<T>()"));
                XBUFFER_ROLLBACK_END(reset_arena(0))
            }
            publish_loaded_root<T>(root_ptr);
            return detail::vok();
        }
        template <typename T>
        XBUFFER_DETAIL_NOINLINE detail::vstatus commit_checked(std::size_t bytes) {
            XBUFFER_ROLLBACK_BEGIN
                auto& retained = retained_reload_scratch();
                this->close_overwrite(bytes);
                XBUFFER_VTRY(finish_verified_load<T>(bytes, "XReceiver::commit<T>()", &retained));
            XBUFFER_ROLLBACK_END(reset_arena(0))
            return detail::vok();
        }
        // Without an open receive of that many bytes: invalid_state, the buffer unchanged. Otherwise
        // a wire that is no dense image of T is copied out and reloaded: it cannot be spread, or its
        // first error reported, where it lies. Spread, it may pass the maximum that held the wire.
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
                else XBUFFER_VTRY(reload_into<T>(wire, fresh));
            XBUFFER_ROLLBACK_END(if (this->maximum_capacity() > own) (void)this->maximum_to(own))
            return detail::vok();
        }
        std::span<const std::byte> received(std::size_t bytes) const noexcept {
            return {reinterpret_cast<const std::byte*>(this->data()), bytes};
        }

        // load_verified_v with the admit check.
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

        // XBufferCore::raise_maximum_for, for a buffer yet to be made: false when `needed` is no
        // matter of the maximum `cap`.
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

        // T's fingerprint in the image header (only a type with a schema name has one).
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

    // XUntypedBuffer adds two pointers to XBufferCore and nothing else (new flags go into
    // XBufferCore's padding), so vectors and optionals of it keep their size. Itanium puts them
    // in the aligned core's tail padding; MSVC takes one more 64-byte unit.
    static_assert(alignof(XBufferCore) == 64 &&
                      (sizeof(void*) != 8 || sizeof(XBufferCore) == 256),
                  "XBufferCore: four 64-byte lines");
    static_assert(sizeof(XUntypedBuffer) == sizeof(XBufferCore) || sizeof(XUntypedBuffer) == sizeof(XBufferCore) + 64,
                  "XUntypedBuffer grew: put the new field into XBufferCore's padding");

    namespace detail {
        // A root key's relayout. Every XBufferCore that binds a root is an XUntypedBuffer. The
        // conditions are nested so that compact_direct_supported<T> is not instantiated for a type
        // without a schema name: ReflectRoot<T> has no field list.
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

        // Whether every record reached from T has its description, so that its heads can be found.
        // `Heads`: the containers on the way to T; one of them again is a recursive type, which no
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
        // Every head reached from `value`, in a split buffer's parts, gets in `copy` the distance it
        // has there. When the copy lies over the last part a head is read before it is written.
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

    // xbuffer::maximum_capacity(bytes) and xbuffer::relocating(maximum), each with
    // .with_growth / .with_pool / .with_storage / .with_reserve.
    using MaximumCapacity = XBufferCore::MaximumCapacity;
    inline MaximumCapacity maximum_capacity(std::size_t bytes) noexcept { return XBufferCore::maximum_capacity(bytes); }
    inline MaximumCapacity relocating(std::size_t maximum = XBufferCore::MAX_PAYLOAD) noexcept {
        return XBufferCore::relocating(maximum);
    }

    // The buffer of one root type, the one public buffer class (docs/USER_GUIDE.md). Every
    // member forwards to XUntypedBuffer (raw()), which carries no compatibility promise.
    template<typename T>
    class XBuffer : private XUntypedBuffer {
        // For create() only. Forced inline: the capacity is copied once.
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

        // This buffer's limit (the payload never grows past it).
        size_type maximum_capacity() const noexcept { return XUntypedBuffer::maximum_capacity(); }
        using XUntypedBuffer::growth_policy;
        using XUntypedBuffer::set_growth_policy;
        using XUntypedBuffer::set_maximum_capacity;  // experimental
        using XUntypedBuffer::grow;
        using XUntypedBuffer::shrink_to_fit;
        using XUntypedBuffer::get_size;
        using XUntypedBuffer::address_stable;
        using XUntypedBuffer::prefetch_for_update;
        /// Storage tuning (experimental). prefault(): every page made resident and writable before a
        /// latency-critical period (USER_GUIDE section 9).
        using XUntypedBuffer::reserved_bytes;
        using XUntypedBuffer::accessible_bytes;
        using XUntypedBuffer::prefault;

        // A proxy of the root: valid across moves of the payload and of this buffer, fail-soft. With a
        // field list its fields have accessors: buf.root().units().emplace_back().hp() = 5.
        XRef<T> root() noexcept { return XUntypedBuffer::ref<T>(); }

        /// A plain reference to the root with no protection: it dangles when the payload moves, as on
        /// a proxy operation that needs room, the end of a scope that grew, grow() or a reload
        /// (USER_GUIDE 3.4). Prefer root(), or a pin scope, inside which it cannot move.
        T& plain_root() { return this->template root_as<T, true>(); }
        const T& plain_root() const { return const_cast<XBuffer*>(this)->plain_root(); }  // it writes nothing
        /// Pin scopes: f gets a plain reference to the root that cannot dangle.
        template <typename F>
        [[nodiscard("edit() returns false when a change in it failed, or when an earlier failure kept it from "
                    "running: see error_message() and clear_error()")]]
        bool edit(F&& f, size_type expected_growth = 0) { return XUntypedBuffer::edit<T>(std::forward<F>(f), expected_growth); }
        template <typename F>
        decltype(auto) read(F&& f) { return this->template read_as<T, true>(std::forward<F>(f)); }
        /// Through a const buffer: several threads may read one buffer at the same time while none
        /// changes it (std::as_const(buf).read(f)). Nothing pins the content: f must not change it.
        template <typename F>
        auto read(F&& f) const { return this->template read_as<T, true>(std::forward<F>(f)); }
        /// f(XRef<T> root) -> void or bool; its proxy writes all stay or are all rolled back.
        template <typename F>
        [[nodiscard]] XStatus transact(F&& f) { return XUntypedBuffer::transact<T>(std::forward<F>(f)); }
        /// Empties the buffer and makes a new root; proxies of the old content become stale.
        XRef<T> reset() {
            (void)XUntypedBuffer::reset<T>();
            return XUntypedBuffer::ref<T>();
        }
        bool has_root() const { return XUntypedBuffer::has_root<T>(); }

        using XUntypedBuffer::ok;
        using XUntypedBuffer::error;
        using XUntypedBuffer::error_message;
        using XUntypedBuffer::clear_error;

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
        /// The bytes save_verified(options) would write now, in the buffer's own memory (USER_GUIDE
        /// 4.6). While the XBorrowedWire exists the buffer must not change. With `scratch` always a
        /// wire: borrowed when possible, else saved there as save_verified_into does.
        [[nodiscard]] XBorrowedWire borrow_wire(std::string& scratch, XSaveOptions options = {}) {
            return XUntypedBuffer::borrow_wire<T>(scratch, options);
        }
        [[nodiscard]] XResult<XBorrowedWire> try_borrow_wire(std::string& scratch, XSaveOptions options = {}) {
            return XUntypedBuffer::try_borrow_wire<T>(scratch, options);
        }
        /// nullopt when the bytes cannot be borrowed (a normal result: any state may give it).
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
        template <typename A0, typename... A>
        XStatus try_save_compact_into(std::string& out, XCompactOptions options, const XAssign<A0>& first,
                                      const XAssign<A>&... rest) {
            return XUntypedBuffer::try_save_compact_into<T>(out, options, first, rest...);
        }

        // A new buffer holding `data` (at most `cap`), with the full check; throws XException on a
        // rejected wire. Receivers that reuse one buffer use XReceiver.
        static XBuffer load(XByteView data, std::optional<MaximumCapacity> cap = std::nullopt) {
            XBuffer xbuf;
            XBUFFER_VREQUIRE(xbuf.load_verified_v<T>(data, cap, "XBuffer<T>::load()"));
            return xbuf;
        }
        static XResult<XBuffer> try_load(XByteView data, std::optional<MaximumCapacity> cap = std::nullopt) {
            return detail::try_v_emplace<XBuffer>([&](XBuffer& xbuf) {
                return xbuf.load_verified_v<T>(data, cap, "XBuffer<T>::try_load()");
            });
        }

        // Deltas (docs/DELTA_SYNC.md).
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

        // Low level (USER_GUIDE "Low-level interface": no promise).
        XUntypedBuffer& raw() noexcept { return *this; }
        const XUntypedBuffer& raw() const noexcept { return *this; }
    };
} // namespace xbuffer

#endif // XBUFFER_BUFFER_HPP
