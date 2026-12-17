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
#else
        // No per-thread caches (XBUFFER_THREAD_CACHES): each relayout uses
        // its own scratch.
        constexpr std::string* relayout_thread_scratch() noexcept { return nullptr; }
#endif

        // Internal friend bridge; no Core/container/wire field is added.
        struct VerifiedPathsAccess {
            using Identity = XBufferCore::OwnerRecordPtr;
            static Identity identity(XBufferCore& source) { return source.owner_identity(); }
            static XBufferCore& owner(const Identity& value) { return XBufferCore::require_record_owner(value); }
            static vstatus owner_v(const Identity& value, XBufferCore*& out) {
                return XBufferCore::require_record_owner_v(value, out);
            }
            template<class T> static XWireHeader header(XBufferCore&);
            template<class T, bool ImageDirectory = true> static vstatus header_v(XBufferCore&, XWireHeader&);
            // A compact wire writes its own free state, so with pin
            // quarantine its header check does not recompute the free
            // directory (inside a scope that would make held blocks
            // reusable).
            static constexpr bool compact_rebuilds_directory = !pin_quarantine;
            template<class T> static void save_into(XBufferCore&, std::string&, XSaveOptions);
            template<class T> static vstatus save_into_v(XBufferCore&, std::string&, XSaveOptions);
            template<class T, bool Band> static bool save_small_into(XBufferCore&, std::string&, XWireEmission);
            template<class T> static void save_into_general(XBufferCore&, std::string&, XSaveOptions);
            template<class T> static vstatus save_into_general_v(XBufferCore&, std::string&, XSaveOptions);
            template<class T> static bool save_watched_into(XBufferCore&, std::string&);
            template<class T> static vstatus save_watched_into_v(XBufferCore&, std::string&, bool&);
            template<class T> static bool save_root_spare_into(XBufferCore&, std::string&);
            template<class T> static vstatus save_root_spare_into_v(XBufferCore&, std::string&, bool&);
            template<class T> static bool auto_compact(XBufferCore&);
            template<class T> static void rebuild_free_table(T&, XBufferCore&);
            template<class T> static vstatus rebuild_free_table_v(T&, XBufferCore&);
            template<class T> static bool try_save_compact_into(XBufferCore&, std::string&, std::uint32_t);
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
    // them: a std::string, a std::string_view or anything that converts to
    // std::span<const std::byte>. A view: the bytes must outlive the call.
    class XByteView {
    public:
        template <typename S>
            requires std::is_convertible_v<const S&, std::string_view>
        XByteView(const S& text) noexcept : bytes_(bytes_of(text)) {}

        template <typename R>
            requires std::is_convertible_v<const R&, std::span<const std::byte>>
        XByteView(const R& bytes) noexcept : bytes_(bytes) {}

        operator std::span<const std::byte>() const noexcept { return bytes_; }

    private:
        static std::span<const std::byte> bytes_of(std::string_view text) noexcept {
            return {reinterpret_cast<const std::byte*>(text.data()), text.size()};
        }

        std::span<const std::byte> bytes_;
    };

    namespace detail {
        template <class Buffer, class Root> struct UpdateSlot;
        struct UpdateAccess;
    }

    class XUntypedBuffer : public XBufferCore {
    public:
        XUntypedBuffer() = default;

        explicit XUntypedBuffer(std::size_t size)
            : XBufferCore(size) {}

        XUntypedBuffer(const char* data, std::size_t size)
            : XBufferCore(data, size)
        {
            typed_root_access_allowed_ = false;
        }

        XUntypedBuffer(const char* data, std::size_t size, std::size_t max_reserved)
            : XBufferCore(data, size, max_reserved)
        {
            typed_root_access_allowed_ = false;
        }

        XUntypedBuffer(const char* data, std::size_t size, MaximumCapacity cap)
            : XBufferCore(data, size, cap) {
            typed_root_access_allowed_ = false;
        }

        XUntypedBuffer(WirePayload wire, std::size_t size, MaximumCapacity cap)
            : XBufferCore(wire, size, cap) {
            typed_root_access_allowed_ = false;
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
            const XErrc room = (this->growth_policy() == XGrowPolicy::Relocating ||
                                this->growth_policy() == XGrowPolicy::Fitted)
                ? this->make_room(root_block)
                : this->reserve_in_place(root_block);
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
            typed_root_access_allowed_ = true;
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
            auto* result = detail::construct_root<T>(*this);
            typed_root_access_allowed_ = true;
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
                XBufferCore::pin_exit(ctl);
                return ok;
            }
        };
        template<typename T>
        T* find_verified_root_ptr() noexcept {
            if (this->template root_is<T>()) [[likely]] return detail::image_root<std::remove_cv_t<T>>(*this);
            if (!typed_root_access_allowed_) return nullptr;
            if (this->root_named() && !matches_schema<T>()) return nullptr;
            return detail::find_root<T>(*this);
        }

        // The root for a pin scope, after the entry move and room for
        // `expected_growth`. A payload that may move moves now, as it cannot
        // inside the scope; one that does not (or an open scope) grows in
        // place up to the limit, as an Explicit buffer does not grow inside
        // the scope. Room that cannot be made is left to the operation
        // inside.
        template<typename T>
        T* pin_root(size_type expected_growth) {
            size_type want = expected_growth;
            if (!pinned() && moves_at_edit()) {
                const size_type used = arena() ? static_cast<size_type>(arena()->used_end) : 0;
                const size_type limit = reservation_limit();
                if (used > limit / 2) want = std::max(want, limit - used + 1u);
            }
            if (want != 0) (void)make_room(want);
            T* root_ptr = find_verified_root_ptr<T>();
            if (!root_ptr) record_error(XErrc::no_root);
            return root_ptr;
        }

    public:
        // The root: when the root key is T's (make<T>(), a verified load of
        // T, reset<T>(), a clone of such a buffer) it is at root_at, read
        // with one compare. Anything else takes the checked path.
        template<typename T>
        T& root() {
            if (this->template root_is<T>()) [[likely]] return *detail::image_root<std::remove_cv_t<T>>(*this);
            return root_checked<T>();
        }

    private:
        // root<T>()'s checked path, out of line so the inlined compare
        // stays a compare and a load: a root read through another type
        // (same fingerprint, or any type when the root type has no schema
        // name), or a failure.
        template<typename T>
        XBUFFER_DETAIL_NOINLINE T& root_checked() {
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
        // XUntypedBuffer object); fail-soft. An empty proxy when the buffer has no
        // root of type T.
        template<typename T>
        XRef<T> ref() noexcept {
            T* root_ptr = find_verified_root_ptr<T>();
            auto* ctl = root_ptr ? control() : nullptr;
            if (!ctl) return XRef<T>();
            return XRef<T>(proxy_detail::Anchor(ctl),
                           proxy_detail::RootPath{static_cast<std::uint32_t>(
                               reinterpret_cast<char*>(root_ptr) - data())});
        }

        // Pin scope: f(T& root) with plain references at plain speed. The
        // payload does not move while it runs (an operation that would need to
        // fails with `borrowed`; an Explicit buffer, which does not grow inside
        // it, with `out_of_storage`), and retired blocks are reused only after
        // it. On entry the buffer makes room for `expected_growth` bytes on
        // every kind of storage, and a buffer that may move (a movable slot,
        // Relocating) moves first when more than half of its reservation is
        // used. False when an operation inside failed (the first failure is
        // error()); that operation has no effect, and with exceptions the rest
        // of f is skipped. f may not return a pointer, reference, string_view or
        // span.
        template<typename T, typename F>
        XBUFFER_DETAIL_INLINE bool edit(F&& f, size_type expected_growth = 0) {
            using R = std::invoke_result_t<F&, T&>;
            static_assert(std::is_void_v<R>,
                "edit(f): f must return void (a value made inside may point into the payload; "
                "use read(f) to compute a value)");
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
            record_error(detail::run_fail_soft([&] { f(*entry.root); }));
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
                record_error(e.code() == XErrc::unspecified ? XErrc::out_of_storage : e.code());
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
            if (this->lent()) [[unlikely]] {
                record_error(XErrc::borrowed);  // inside update's f: the update fails
                return {nullptr, nullptr};
            }
            T* root_ptr = pin_root<T>(expected_growth);
            if (!root_ptr || !pin_enter()) return {nullptr, nullptr};
            return {root_ptr, control()};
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
        XBUFFER_DETAIL_INLINE bool build(F&& f, size_type expected_growth = 0) {
            using R = std::invoke_result_t<F&, T&>;
            static_assert(std::is_void_v<R>,
                "build(f): f must return void (a value made inside may point into the payload; "
                "use read(f) to compute a value)");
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
            record_error(detail::run_fail_soft([&] { f(*entry.root); }));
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
            T* fresh = &reset_cold<T>();
            if (expected_growth == 0 && this->pin_bare_free()) {
                this->pin_open_bare();
                return {fresh, nullptr};
            }
            return edit_enter<T>(expected_growth);
        }
        // A failure a larger reservation can cure: the scope could not move
        // the payload, and the buffer can still grow.
        bool build_outgrew() const noexcept {
            const XErrc e = error();
            if (e != XErrc::out_of_storage && e != XErrc::borrowed) return false;
            return !this->pinned() && !this->address_stable() && reservation_limit() < maximum_capacity();
        }
        // build's later attempts (at most 16) while a larger reservation can
        // cure the failure: a reservation of at least twice the size
        // reached, then build's entry and f again (its one other copy).
        template<typename T, typename F>
        XBUFFER_DETAIL_NOINLINE bool build_again(F& f) {
            for (int attempt = 0; attempt < 16 && build_outgrew(); ++attempt) {
                const size_type limit = reservation_limit();
                const size_type reached = arena() ? static_cast<size_type>(arena()->used_end) : 0;
                (void)reset_cold<T>();
                const size_type target = std::min<size_type>(std::max(limit, reached) * 2u, maximum_capacity());
                const size_type used = arena() ? static_cast<size_type>(arena()->used_end) : 0;
                if (target <= used || make_room(target - used) != XErrc::ok || reservation_limit() <= limit) {
                    record_error(XErrc::out_of_storage);
                    return false;
                }
                const ScopeEntry<T> entry = build_enter<T>(0);
                if (!entry.root) continue;
                PinScope scope(*this, entry.ctl, entry.ctl == nullptr);
                record_error(detail::run_fail_soft([&] { f(*entry.root); }));
                if (scope.close()) return true;
            }
            return false;
        }

    public:

        // Read-only pin scope: returns f(const T& root). The result may not
        // be (or hold) a pointer, reference, string_view or span.
        template<typename T, typename F>
        decltype(auto) read(F&& f) {
            using R = std::invoke_result_t<F&, const T&>;
            static_assert(!proxy_detail::escapes<std::remove_cv_t<R>>::value && !std::is_reference_v<R>,
                "read(f): f may not return a pointer, reference, string_view or span "
                "(it would point into the payload after the scope)");
            const T& root_ref = root<T>();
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

    private:
        // read's scope on a lineage with a block, or nested in another
        // scope: counted on the block (null: not entered).
        XBUFFER_DETAIL_NOINLINE detail::XCtl* read_enter() noexcept {
            return pin_enter() ? control() : nullptr;
        }

    public:
        /// Experimental: a change that takes effect whole or not at all. f(T&)
        /// runs once, on a copy of the content in the thread's workspace, where
        /// it can grow past this buffer's storage and maximum; then the content
        /// is committed here, or the buffer stays as it was. f returns void, or
        /// bool (false: abort). Committed: ok (the buffer may have moved, as
        /// grow() moves it; at most the words that changed are written, and a
        /// touch log gets them as touches). Otherwise the code, nothing
        /// changed and nothing recorded:
        ///   aborted            f returned false
        ///   capacity_exceeded  the content needs more than the maximum, even
        ///                      relayouted (needed_bytes(): the bytes), or f
        ///                      ran out of the workspace's reservation
        ///                      (needed_bytes(): that reservation, a lower bound)
        ///   out_of_storage, host_allocation_failed
        ///                      the storage or a host allocation failed (in f,
        ///                      or when making room here)
        ///   borrowed           a pin scope or another update has this buffer,
        ///                      or f used it other than through its argument
        ///                      (edit, a proxy's write, a reset or reload)
        ///   no_root, or the recorded failure (error())
        /// While f runs, this buffer's proxies read nothing and write nothing,
        /// and edit() is refused; either use makes the update fail (borrowed).
        /// touch() of f's argument is ignored (the commit touches what
        /// changed). An XException or
        /// std::bad_alloc from f is its code; any other exception aborts the
        /// update and propagates. Without exceptions a failed operation in f
        /// has no effect and f runs on (update_failed() tells it); the update
        /// then fails. f must not keep pointers into its argument (a build
        /// without NDEBUG fills the workspace with 0xDB afterwards), nor do
        /// anything that cannot be undone, as the commit can still fail.
        template <typename T, typename F>
        XUpdateResult update(F&& f) {
            using U = std::remove_cv_t<T>;
            using R = std::invoke_result_t<F&, U&>;
            static_assert(std::is_void_v<R> || std::is_same_v<R, bool>,
                "update(f): f returns void, or bool (false aborts the update)");
            if (!this->ok()) [[unlikely]] return XUpdateResult(this->error());
            if (this->pinned()) [[unlikely]] return XUpdateResult(XErrc::borrowed);
            U* const root = find_verified_root_ptr<U>();
            if (!root) [[unlikely]] return XUpdateResult(XErrc::no_root);
            const std::size_t root_offset = static_cast<std::size_t>(reinterpret_cast<char*>(root) - this->data());
            detail::UpdateSlot<XUntypedBuffer, U> slot;
            XUntypedBuffer* const ws = slot.open(update_reservation(), *this);
            if (!ws) [[unlikely]] return XUpdateResult(slot.failure);
            UpdateLoan loan(*this, *ws);
            if (!loan.open) [[unlikely]] return XUpdateResult(XErrc::host_allocation_failed);
            bool keep = true;
            U& copy = *std::launder(reinterpret_cast<U*>(ws->data() + root_offset));
            const XErrc failed = detail::run_fail_soft([&] {
                if constexpr (std::is_void_v<R>) f(copy);
                else keep = static_cast<bool>(f(copy));
            });
            if (!loan.end()) return XUpdateResult(XErrc::borrowed);
            if (failed != XErrc::ok)
                return XUpdateResult(failed, failed == XErrc::capacity_exceeded ? ws->maximum_capacity() : 0u);
            if (!keep) return XUpdateResult(XErrc::aborted);
            return update_commit_from<U>(*ws);
        }

    private:
        // update's reservation for its workspace: a multiple of the used
        // bytes, at least a floor, at most a multiple of the maximum (and the
        // format limit). 64-bit: min(4 x maximum, max(4 x used, 64 MiB));
        // 32-bit: 2 x and 16 MiB.
        std::size_t update_reservation() const noexcept {
            constexpr std::uint64_t times = sizeof(void*) == 8 ? 4u : 2u;
            constexpr std::uint64_t floor = (sizeof(void*) == 8 ? 64u : 16u) * std::uint64_t(1) << 20;
            const std::uint64_t used = this->update_used();
            const std::uint64_t maximum = this->maximum_capacity();
            std::uint64_t want = std::max(times * used, floor);
            want = std::min(want, times * maximum);
            want = std::min<std::uint64_t>(std::max(want, used), MAX_PAYLOAD);
            return static_cast<std::size_t>(want);
        }

        // The home lent to an update while f runs on the workspace (a bare pin
        // scope there). end(): both scopes close; true when nothing used the
        // home meanwhile. Ends itself if f throws.
        struct UpdateLoan {
            XUntypedBuffer& home;
            XUntypedBuffer& ws;
            detail::XCtl* ctl = nullptr;  // the home's block (counted loan); null: a bare loan
            std::uint64_t version = 0;
            std::uint64_t epoch;
            bool open;  // false: the home could not be lent (nothing to end)
            UpdateLoan(XUntypedBuffer& h, XUntypedBuffer& w) noexcept
                : home(h), ws(w), epoch(h.epoch()), open(h.update_lend(ctl)) {
                if (!open) return;
                if (ctl) version = ctl->version;
                ws.pin_open_bare();
            }
            UpdateLoan(const UpdateLoan&) = delete;
            UpdateLoan& operator=(const UpdateLoan&) = delete;
            bool end() noexcept {
                open = false;
                (void)ws.pin_close_bare();
                return home.update_return(ctl, version, epoch);
            }
            ~UpdateLoan() {
                if (open) (void)end();
            }
        };
        // The thread's workspace for the next nesting depth, `depth` its
        // counter (raised); null past update_workspace_depths or without the
        // cache.
        static XUntypedBuffer* update_workspace_cache(std::uint32_t*& depth) noexcept;
        template <class, class> friend struct detail::UpdateSlot;

        // update's commit (f done, nothing failed): a workspace over the
        // maximum is relayouted (with slack when that fits, else without);
        // still over, capacity_exceeded with the size it needs. Then
        // update_commit writes it here.
        template <typename U>
        XUpdateResult update_commit_from(XUntypedBuffer& ws) noexcept {
            bool compacted = false;
            if (ws.update_used() > this->maximum_capacity()) [[unlikely]] {
                const size_type needed = update_fit<U>(ws, compacted);
                if (needed != 0) return XUpdateResult(XErrc::capacity_exceeded, needed);
            }
            const XErrc room = this->update_commit(ws, compacted);
            if (room != XErrc::ok) [[unlikely]] return XUpdateResult(room);
            return XUpdateResult();
        }
        // A workspace over this buffer's maximum, relayouted (`compacted`)
        // to fit: 0, or the bytes it needs when it still does not.
        template <typename U>
        XBUFFER_DETAIL_NOINLINE size_type update_fit(XUntypedBuffer& ws, bool& compacted) noexcept {
            const size_type maximum = this->maximum_capacity();
            if (ws.update_used() <= maximum) return 0;
            const size_type size = ws.update_compact<U>(maximum);
            if (size == 0 || size > maximum) return size != 0 ? size : ws.update_used();
            compacted = true;
            return 0;
        }

        // update(a, b, f) (detail::UpdateAccess): both contents copied to
        // workspaces, f once on the two copies, then room made in both homes
        // (relayouted to their maximums where needed) before either is
        // written, so that the writes cannot fail: both commit or neither
        // changes. A home whose room was made can have moved when the other's
        // failed; its bytes are the same.
        template <typename A, typename B, typename F>
        static XUpdateResult update_two(XUntypedBuffer& a, XUntypedBuffer& b, F& f) {
            using UA = std::remove_cv_t<A>;
            using UB = std::remove_cv_t<B>;
            using R = std::invoke_result_t<F&, UA&, UB&>;
            static_assert(std::is_void_v<R> || std::is_same_v<R, bool>,
                "update(a, b, f): f returns void, or bool (false aborts the update)");
            constexpr std::size_t none = XUpdateResult::npos;
            if (&a == &b) return XUpdateResult(XErrc::invalid_argument, 0, none);
            if (!a.ok()) [[unlikely]] return XUpdateResult(a.error(), 0, 0);
            if (!b.ok()) [[unlikely]] return XUpdateResult(b.error(), 0, 1);
            if (a.pinned()) [[unlikely]] return XUpdateResult(XErrc::borrowed, 0, 0);
            if (b.pinned()) [[unlikely]] return XUpdateResult(XErrc::borrowed, 0, 1);
            UA* const root_a = a.find_verified_root_ptr<UA>();
            if (!root_a) [[unlikely]] return XUpdateResult(XErrc::no_root, 0, 0);
            UB* const root_b = b.find_verified_root_ptr<UB>();
            if (!root_b) [[unlikely]] return XUpdateResult(XErrc::no_root, 0, 1);
            const auto at_a = static_cast<std::size_t>(reinterpret_cast<char*>(root_a) - a.data());
            const auto at_b = static_cast<std::size_t>(reinterpret_cast<char*>(root_b) - b.data());
            detail::UpdateSlot<XUntypedBuffer, UA> slot_a;
            XUntypedBuffer* const ws_a = slot_a.open(a.update_reservation(), a);
            if (!ws_a) [[unlikely]] return XUpdateResult(slot_a.failure, 0, 0);
            detail::UpdateSlot<XUntypedBuffer, UB> slot_b;
            XUntypedBuffer* const ws_b = slot_b.open(b.update_reservation(), b);
            if (!ws_b) [[unlikely]] return XUpdateResult(slot_b.failure, 0, 1);
            UpdateLoan loan_a(a, *ws_a);
            if (!loan_a.open) [[unlikely]] return XUpdateResult(XErrc::host_allocation_failed, 0, 0);
            UpdateLoan loan_b(b, *ws_b);
            if (!loan_b.open) [[unlikely]] return XUpdateResult(XErrc::host_allocation_failed, 0, 1);
            bool keep = true;
            UA& copy_a = *std::launder(reinterpret_cast<UA*>(ws_a->data() + at_a));
            UB& copy_b = *std::launder(reinterpret_cast<UB*>(ws_b->data() + at_b));
            const XErrc failed = detail::run_fail_soft([&] {
                if constexpr (std::is_void_v<R>) f(copy_a, copy_b);
                else keep = static_cast<bool>(f(copy_a, copy_b));
            });
            const bool kept_a = loan_a.end();
            const bool kept_b = loan_b.end();
            if (!kept_a) return XUpdateResult(XErrc::borrowed, 0, 0);
            if (!kept_b) return XUpdateResult(XErrc::borrowed, 0, 1);
            if (failed != XErrc::ok) return XUpdateResult(failed, 0, none);
            if (!keep) return XUpdateResult(XErrc::aborted, 0, none);
            bool compacted_a = false, compacted_b = false;
            if (const size_type needed = a.update_fit<UA>(*ws_a, compacted_a); needed != 0)
                return XUpdateResult(XErrc::capacity_exceeded, needed, 0);
            if (const size_type needed = b.update_fit<UB>(*ws_b, compacted_b); needed != 0)
                return XUpdateResult(XErrc::capacity_exceeded, needed, 1);
            if (const XErrc room = a.update_prepare(*ws_a, compacted_a); room != XErrc::ok)
                return XUpdateResult(room, 0, 0);
            if (const XErrc room = b.update_prepare(*ws_b, compacted_b); room != XErrc::ok)
                return XUpdateResult(room, 0, 1);
            a.update_write(*ws_a, compacted_a);
            b.update_write(*ws_b, compacted_b);
            return XUpdateResult(XErrc::ok, 0, none);
        }
        // This workspace as save_compact's image (relayout<T>()'s, with slack
        // when that fits `maximum`, else without): the image's size, 0 when
        // there is none (no verified root of U, or past the format limit). An
        // image over `maximum` is measured only.
        template <typename U>
        size_type update_compact(size_type maximum) noexcept {
            if constexpr (has_schema_name_v<U> && detail::compact_direct_supported<U>()) {
                if (!this->template root_is<U>()) return 0;
                std::string own;
                std::string* scratch = detail::relayout_thread_scratch();
                if (!scratch) scratch = &own;
                size_type size = 0;
                XBUFFER_TRY {
                    if (!write_relayout_image<U>(*scratch, detail::relayout_slack_div) || scratch->size() > maximum)
                        if (!write_relayout_image<U>(*scratch, 0)) scratch->clear();
                    size = static_cast<size_type>(scratch->size());
                    if (size != 0 && size <= maximum && size < this->update_used() &&
                        !this->relayout_in_place(scratch->data(), size))
                        size = 0;
                } XBUFFER_CATCH(...) {
                    size = 0;
                }
                if (scratch->capacity() > detail::relayout_scratch_keep_max) std::string().swap(*scratch);
                return size;
            } else {
                (void)maximum;
                return 0;
            }
        }

    public:

        template<typename T>
        bool has_root() {
            if (this->root_named() && !matches_schema<T>()) return false;
            return detail::find_root<T>(*this) != nullptr;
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
            auto* base = reinterpret_cast<const std::byte*>(this->get_address());
            return std::span<const std::byte>(base, this->get_size());
        }

        // Serialize with normalized transport semantics: preserve the live object graph,
        // but compact away spare tail capacity before emitting bytes.
        std::string save() {
            this->refuse_pinned_emit("save()");
            this->shrink_to_fit();
            const char* base = static_cast<const char*>(this->get_address());
            std::size_t exact_size = this->get_size();
            return exact_size == 0 ? std::string{} : std::string(base, exact_size);
        }

        template <typename T>
        void save_verified_into(std::string& out, XSaveOptions options = {}) {
            this->refuse_pinned_emit("save_verified<T>()", &out);
            if (refuse_failed_emit(out)) return;
            detail::VerifiedPathsAccess::save_into<T>(*this, out, options);
        }

        /// Non-throwing save_verified_into (safe in -fno-exceptions builds).
        template <typename T>
        XStatus try_save_verified_into(std::string& out, XSaveOptions options = {}) {
            return detail::try_v([&]() -> detail::vstatus {
                XBUFFER_VTRY(this->refuse_pinned_emit_v("save_verified<T>()", &out));
                XBUFFER_VTRY(refuse_failed_emit_v(out));
                return detail::VerifiedPathsAccess::save_into_v<T>(*this, out, options);
            });
        }

        /// Non-throwing save_verified (safe in -fno-exceptions builds).
        template <typename T>
        XResult<std::string> try_save_verified(XSaveOptions options = {}) {
            std::string out;
            return detail::try_v_into(out, [&]() -> detail::vstatus {
                XBUFFER_VTRY(this->refuse_pinned_emit_v("save_verified<T>()", &out));
                XBUFFER_VTRY(refuse_failed_emit_v(out));
                return detail::VerifiedPathsAccess::save_into_v<T>(*this, out, options);
            });
        }

        // Compacted wire by direct traversal: preorder blocks, strings of at
        // most 10 bytes inline, no holes, capacity == size except the bounded
        // slack of XCompactOptions (slack_div = 0: the canonical, smallest
        // wire). Same checks as save_verified; the source is unchanged. Every
        // receiver accepts it.
        template <typename T>
        XBUFFER_DETAIL_INLINE void save_compact_into(std::string& out, XCompactOptions options = {}) {
            if (refuse_failed_emit(out)) return;
            if (detail::VerifiedPathsAccess::try_save_compact_into<T>(*this, out, options.slack_div)) [[likely]]
                return;
            save_compact_into_checked<T>(out, options);
        }

        /// Non-throwing save_compact_into (safe in -fno-exceptions builds).
        template <typename T>
        XStatus try_save_compact_into(std::string& out, XCompactOptions options = {}) {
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
        detail::vstatus ensure_hole_table_v(const T& root) {
            if (this->free_table_complete()) return detail::vok();
            std::vector<WireHole> holes;
            XBUFFER_VTRY(detail::verify_structural_wire_graph(root, *this, default_memory_resource(),
                                                              nullptr, 0, false, &holes));
            return this->replace_free_blocks_v(holes);
        }

        // The wire header of this image as T's: the image's own header with
        // T's fingerprint.
        template <typename T>
        XWireHeader image_wire_header() const {
            // The used extent: used_end, at least the header, at most the
            // logical length.
            const auto* sm = this->arena();
            const auto used = std::min<std::uint64_t>(
                std::max<std::uint64_t>(sm->used_end, sizeof(arena_header)), this->get_size());
            return detail::make_wire_header<T>(used, sm->free_dir, sm->free_bytes);
        }

        template <typename T>
        XBUFFER_DETAIL_INLINE std::string save_verified(XSaveOptions options = {}) {
            static_assert(::xbuffer::detail::explain_wire_admission<std::remove_cvref_t<T>>(),
                "save_verified<T>() requires an admitted fixed-schema wire type.");
#ifdef XBUFFER_REJECT_IMPLICIT_PADDING
            static_assert(!has_implicit_padding_v<T>,
                "XBUFFER_REJECT_IMPLICIT_PADDING: the wire type has implicit padding (threat model T5/P3)");
#endif
            this->refuse_pinned_emit("save_verified<T>()");
            if (!this->emit_failed() && this->template root_is<T>() && this->send_flags_clear()) [[likely]] {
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
                                if (detail::VerifiedPathsAccess::auto_compact<T>(*this)) [[unlikely]] direct = false;
                            }
                        }
                    } else if (options.emission == XWireEmission::free_runs) {
                        direct = arena->free_bytes < detail::wire_auto_compact_min_free;
                    }
                }
                if (direct) [[likely]] {
                    if constexpr (detail::save_self_check) {
                        if (arena->magic != image_magic || used < root_at || used > this->get_size())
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
            auto* root_ptr = detail::find_root<T>(*this);
            if (!root_ptr) {
                XBUFFER_THROW(XException(XErrc::no_root, "save_verified<T>(): no root object of requested type"));
            }
            ensure_hole_table(*root_ptr);
            const char* base = static_cast<const char*>(this->get_address());
            const auto header = image_wire_header<T>();
            if (options.emission == XWireEmission::automatic) {
                // The free bytes alone, or the whole choice (watched heads,
                // the root's own spare from wire_spare_scan_min used bytes).
                if constexpr (detail::compact_direct_supported<T>())
                    if (detail::wire_prefers_compact(header.used_bytes, header.free_bytes) ||
                        ((spare_watched() || header.used_bytes >= detail::wire_spare_scan_min) &&
                         detail::VerifiedPathsAccess::auto_compact<T>(*this)))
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
                XBUFFER_VTRY(reinit_from_wire({layout.stored, layout.extents, layout.extent_count}, header.used_bytes));
                XBUFFER_VTRY(finish_verified_load<T>(header.used_bytes, upstream, who, retained));
            XBUFFER_ROLLBACK_END(reset_arena(0))
            return detail::vok();
        }

        // load_verified into this default-constructed buffer: dense
        // slot-sized images take the direct slot path with in-place
        // verification; the rest load_verified_general.
        template <typename T>
        XBUFFER_DETAIL_INLINE detail::vstatus load_verified_v(std::span<const std::byte> data,
                                                              std::optional<MaximumCapacity> cap,
                                                              XMemoryResource* upstream) {
            constexpr const char* who = "load_verified<T>()";
            if (!upstream) [[unlikely]]
                XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument, "validation scratch: null upstream");
            const std::size_t size = data.size_bytes();
            const auto capacity = cap ? *cap : MaximumCapacity{DEFAULT_MAXIMUM_CAPACITY};
            if (admit_image<T>(data) && size <= capacity.value && capacity.value <= MAX_PAYLOAD &&
                capacity.growth == XGrowPolicy::Explicit && !capacity.pool.enabled() &&
                capacity.storage != XStorage::Pinned && detail::SlotGeometry::enabled &&
                size <= SLOT_MAX) [[likely]] {
                const bool movable = capacity.value > detail::SlotGeometry::max_payload;
                const std::size_t cls = detail::SlotGeometry::class_for(movable ? size : capacity.value);
                if (!this->init_slot_image_direct(cls, capacity.value, movable,
                                                  reinterpret_cast<const char*>(data.data()), size)) [[unlikely]] {
                    XBUFFER_VFAIL(XBadAlloc, XErrc::out_of_storage, detail::arena_failure_message);
                }
                auto* root_ptr = detail::image_root<T>(*this);
                XBUFFER_VTRY(detail::verify_loaded_image(*root_ptr, *this, upstream, nullptr, who));
                publish_loaded_root<T>(root_ptr);
                return detail::vok();
            }
            return load_verified_general<T>(data, cap, upstream);
        }

        template <typename T>
        XBUFFER_DETAIL_NOINLINE detail::vstatus load_verified_general(std::span<const std::byte> data,
                                                                      std::optional<MaximumCapacity> cap,
                                                                      XMemoryResource* upstream) {
            constexpr const char* who = "load_verified<T>()";
            XWireHeader header{};
            detail::WireLayout layout;
            XBUFFER_VTRY(admit_wire_header<T>(data, header, who, layout));
            const auto used = static_cast<std::size_t>(header.used_bytes);
            // M1: without an explicit limit a wire may claim at most the
            // default maximum; a sparse wire of a few hundred bytes could
            // otherwise make the receiver reserve up to MAX_PAYLOAD.
            const auto capacity = cap ? *cap : MaximumCapacity{DEFAULT_MAXIMUM_CAPACITY};
            XBUFFER_VTRY(detail::require_wire_within_capacity(used, capacity.value, cap.has_value(),
                                                              "load_verified<T>()"));
            XBUFFER_VTRY(init_wire_v(WirePayload{layout.stored, layout.extents, layout.extent_count}, used, capacity));
            return finish_verified_load<T>(used, upstream, who);
        }

        detail::WireValidationScratch& retained_reload_scratch() {
            if (!reload_scratch_) reload_scratch_ = std::make_unique<detail::WireValidationScratch>();
            return *reload_scratch_;
        }

        std::unique_ptr<detail::WireValidationScratch> reload_scratch_;
        template <typename> friend class XBuffer;
        friend class XCompactor;
        friend struct detail::DeltaAccess;
        friend struct detail::UpdateAccess;
        friend struct detail::ReceiverAccess;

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
        /// create<T>(get_size(), this buffer's MaximumCapacity)`.
        /// Invalidates references like reload_verified.
        template <typename T>
        XBUFFER_DETAIL_INLINE T& reset() {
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
            reset_arena(this->get_size());
            if (!this->arena()) XBUFFER_THROW(XException(XErrc::invalid_state, "reset<T>(): buffer has no arena"));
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
            dst.clone_state_from(*this);
        }

        /// Non-throwing counterparts of clone() and clone_into() (safe without exceptions).
        XResult<XUntypedBuffer> try_clone() const {
            XUntypedBuffer out;
            return detail::try_v_into(out, [&]() -> detail::vstatus {
                XBUFFER_VTRY(this->refuse_pinned_emit_v("clone()"));
                const auto* sm = this->arena();
                if (!sm) XBUFFER_VFAIL(XException, XErrc::invalid_state, "clone(): buffer has no arena");
                XBUFFER_VTRY(out.init_bytes_v(reinterpret_cast<const char*>(sm),
                                              static_cast<std::size_t>(sm->used_end), this->clone_capacity()));
                out.copy_clone_state(*this);
                return detail::vok();
            });
        }

        XStatus try_clone_into(XUntypedBuffer& dst) const {
            return detail::try_v([&]() -> detail::vstatus {
                XBUFFER_VTRY(this->refuse_pinned_emit_v("clone_into()"));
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
        /// deltas (its layout must stay its sender's).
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
        [[nodiscard]] XBUFFER_DETAIL_NOINLINE XStatus relayout() {
            using U = std::remove_cv_t<T>;
            if (!this->ok()) [[unlikely]]
                return XError{this->error(), "relayout<T>(): the buffer has a recorded failure (see clear_error())"};
            if (this->pinned())
                return XError{XErrc::borrowed, "relayout<T>(): a pin scope (edit, read, build) is open"};
            if (!this->template root_is<U>())
                return XError{XErrc::no_root, "relayout<T>(): no verified root object of type T"};
            std::string own;
            std::string* scratch = detail::relayout_thread_scratch();
            if (!scratch) scratch = &own;
            XStatus status = relayout_through<U>(*scratch);
            if (scratch->capacity() > detail::relayout_scratch_keep_max) std::string().swap(*scratch);
            return status;
        }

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
        // Past admission: the image with slack into `scratch`, the plain
        // one when that is not smaller than used_end, nothing when neither
        // is; then the image replaces the content in place.
        template <typename T>
        XStatus relayout_through(std::string& scratch) {
            const std::uint32_t used = this->arena_unchecked()->used_end;
            XBUFFER_TRY {
                if (!write_relayout_image<T>(scratch, detail::relayout_slack_div) || scratch.size() >= used) {
                    if (!write_relayout_image<T>(scratch, 0))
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
        template <typename T>
        bool write_relayout_image(std::string& out, std::uint32_t slack_div) {
            if (detail::VerifiedPathsAccess::try_save_compact_into<T>(*this, out, slack_div)) [[likely]] return true;
            // The writer wants room for used_end bytes without slack (the plain
            // image is never larger) and for the measured image with it.
            const std::size_t used = this->arena_unchecked()->used_end;
            std::size_t bound = used;
            if (slack_div != 0) {
                bound = detail::measure_compact(*detail::image_root<T>(*this),
                                                (std::numeric_limits<std::uint32_t>::max)(), slack_div);
                if (bound == 0 || bound >= used) return false;
            }
            out.reserve(bound + bound / 8);
            return detail::VerifiedPathsAccess::try_save_compact_into<T>(*this, out, slack_div);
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

        // T's fixed header words: the magic and header size, then the
        // fingerprint.
        template <typename T>
        static constexpr std::array<std::uint64_t, 3> image_words() noexcept {
            return {XBufferCore::image_magic, detail::wire_schema_hash<T>(), detail::wire_root_type_id<T>()};
        }
        // The smallest image of T: the header and the root object.
        template <typename T>
        static constexpr std::size_t root_end = XWIRE_PAYLOAD_BEGIN + sizeof(detail::root_storage_t<T>);

        // A dense image of T: the wire is T's image alone, copied as it is
        // (header fixed words T's, used_bytes and a one-word extent count
        // equal to the wire's size, holds the root, ends on a word). Any
        // other wire takes admit_wire_header, which reports the first error.
        template <typename T>
        XBUFFER_DETAIL_INLINE static bool admit_image(std::span<const std::byte> data) noexcept {
            static_assert(offsetof(XWireHeader, used_bytes) == 24 && offsetof(XWireHeader, extent_count) == 28);
            static_assert(root_end<T> >= sizeof(XWireHeader));
            const std::uint64_t size = data.size_bytes();
            if (size < root_end<T> || (size & 7u) != 0) return false;
            const std::byte* at = data.data();
            XBUFFER_DETAIL_OPAQUE(at);
            std::uint64_t words[4];
            std::memcpy(words, at, sizeof(words));
            // Compared word by word with T's constants (immediates).
            constexpr auto image = image_words<T>();
            // (Big-endian: used_bytes is the high half of the host-order word.)
            return words[0] == image[0] && words[1] == image[1] && words[2] == image[2] &&
                   words[3] == (detail::host_big_endian ? detail::word_of(static_cast<std::uint32_t>(size), 0) : size);
        }

        // Wire admission shared by load_verified and reload_verified.
        template <typename T>
        static detail::vstatus admit_wire_header(std::span<const std::byte> data, XWireHeader& header,
                                                 const char* who, detail::WireLayout& layout) {
            static_assert(::xbuffer::detail::explain_wire_admission<std::remove_cvref_t<T>>(),
                "load_verified<T>() requires an admitted fixed-schema wire type.");
            XBUFFER_VTRY(detail::read_wire_header(data.data(), data.size_bytes(), who, header));
            if (header.root_type_id != detail::wire_root_type_id<T>()) {
                XBUFFER_VFAIL(XException, XErrc::root_type_mismatch, std::string(who) + ": root type id mismatch");
            }
            if (header.schema_hash != detail::wire_schema_hash<T>()) {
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
            return detail::find_root<T>(*this);
        }

        // Typed access to the root of T that a load admitted (at root_at).
        template <typename T>
        XBUFFER_DETAIL_INLINE void publish_loaded_root(T*) noexcept {
            typed_root_access_allowed_ = true;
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
            XBUFFER_ROLLBACK_BEGIN
                XWireHeader header{};
                detail::WireLayout layout;
                XBUFFER_VTRY(admit_wire_header<T>(data, header, who, layout));
                XBUFFER_VTRY(reinit_from_wire({layout.stored, layout.extents, layout.extent_count}, header.used_bytes));
                XBUFFER_VTRY(finish_admitted_load<T>(header.used_bytes, who));
            XBUFFER_ROLLBACK_END(reset_arena(0))
            return detail::vok();
        }

        // load_verified_v with the admit check into this default-constructed buffer:
        // dense slot-sized images take the direct slot path; the rest
        // load_admit_general.
        template <typename T>
        XBUFFER_DETAIL_INLINE detail::vstatus load_admit_v(std::span<const std::byte> data, MaximumCapacity cap) {
            const std::size_t size = data.size_bytes();
            if (admit_image<T>(data) && size <= cap.value && cap.value <= MAX_PAYLOAD &&
                cap.growth == XGrowPolicy::Explicit && !cap.pool.enabled() &&
                cap.storage != XStorage::Pinned && detail::SlotGeometry::enabled &&
                size <= SLOT_MAX) [[likely]] {
                const bool movable = cap.value > detail::SlotGeometry::max_payload;
                const std::size_t cls = detail::SlotGeometry::class_for(movable ? size : cap.value);
                if (!this->init_slot_image_direct(cls, cap.value, movable,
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

        void require_typed_root_access(const char* message) const {
            if (!typed_root_access_allowed_) {
                XBUFFER_THROW(XException(XErrc::no_root, message));
            }
        }

        detail::vstatus require_typed_root_access_v(const char* message) const {
            if (!typed_root_access_allowed_) {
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
            sm->schema_hash = detail::wire_schema_hash<T>();
            sm->root_type_id = detail::wire_root_type_id<T>();
        }
        template <typename T>
        bool holds_fingerprint() const noexcept {
            using U = std::remove_cv_t<T>;
            if constexpr (has_schema_name_v<U>) {
                const auto* sm = this->arena();
                return sm && sm->schema_hash == detail::wire_schema_hash<U>() &&
                       sm->root_type_id == detail::wire_root_type_id<U>();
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
    // takes one more 64-byte unit.
    static_assert(alignof(XBufferCore) == 64 && (sizeof(void*) != 8 || sizeof(XBufferCore) == 256),
                  "XBufferCore: four 64-byte lines");
    static_assert(sizeof(XUntypedBuffer) == sizeof(XBufferCore) || sizeof(XUntypedBuffer) == sizeof(XBufferCore) + 64,
                  "XUntypedBuffer grew: put the new field into XBufferCore's padding");

    namespace detail {
        // The workspace of one update: the thread's for its nesting depth
        // (XUntypedBuffer::update_workspace_cache), or one of its own past
        // those depths or without XBUFFER_THREAD_CACHES. It holds a copy of
        // the home's content once open() returns it. (A template on the root
        // type only so that it is made where the buffer class is complete.)
        template <class Buffer, class Root>
        struct UpdateSlot {
            Buffer* ws = nullptr;
            std::uint32_t* depth = nullptr;  // the thread's depth counter, when its workspace is used
            Buffer own;
            XErrc failure = XErrc::ok;
            UpdateSlot() = default;
            UpdateSlot(const UpdateSlot&) = delete;
            UpdateSlot& operator=(const UpdateSlot&) = delete;
            Buffer* open(std::size_t reservation, const Buffer& home) noexcept {
                using size_type = typename Buffer::size_type;
                ws = Buffer::update_workspace_cache(depth);
                if (!ws) ws = &own;
                if (ws->get_size() == 0 || ws->maximum_capacity() < reservation) {
                    Buffer fresh;
                    const typename Buffer::MaximumCapacity cap{static_cast<size_type>(reservation),
                                                               XGrowPolicy::Automatic, {}, XStorage::Pinned};
                    const XStatus made = try_v([&]() -> vstatus {
                        return fresh.init_fresh_v(static_cast<size_type>(reservation < 4096 ? reservation : 4096), cap);
                    });
                    if (!made) {
                        failure = made.code();
                        return nullptr;
                    }
                    *ws = std::move(fresh);
                }
                if (!ws->update_take(home)) {
                    failure = XErrc::out_of_storage;
                    return nullptr;
                }
                return ws;
            }
            ~UpdateSlot() {
                if (ws && failure == XErrc::ok) ws->update_release();
                if (depth) --*depth;
            }
        };
#if XBUFFER_THREAD_CACHES
        // update()'s workspaces, one per nesting depth; deeper updates use
        // their own. The trivial flag outlives the cache, so an update from a
        // later thread_local destructor uses its own.
        inline constexpr std::uint32_t update_workspace_depths = 4;
        inline bool& update_workspaces_available() noexcept {
            static thread_local bool available = true;
            return available;
        }
        struct UpdateWorkspaces {
            std::uint32_t depth = 0;
            XUntypedBuffer ws[update_workspace_depths];
            ~UpdateWorkspaces() { update_workspaces_available() = false; }
        };
        inline UpdateWorkspaces* update_thread_workspaces() noexcept {
            if (!update_workspaces_available()) return nullptr;
            static thread_local UpdateWorkspaces cache;
            return &cache;
        }
#endif
    } // namespace detail

    inline XUntypedBuffer* XUntypedBuffer::update_workspace_cache(std::uint32_t*& depth) noexcept {
#if XBUFFER_THREAD_CACHES
        detail::UpdateWorkspaces* const cache = detail::update_thread_workspaces();
        if (!cache || cache->depth >= detail::update_workspace_depths) return nullptr;
        depth = &cache->depth;
        return &cache->ws[cache->depth++];
#else
        (void)depth;
        return nullptr;
#endif
    }

    /// Experimental: inside update()'s f, in a build without exceptions, true
    /// once an operation failed (it had no effect, and the update will fail).
    inline bool update_failed() noexcept { return detail::soft_fail_failed(); }
    /// Experimental: gives back this thread's update() workspaces (their
    /// storage is kept between updates). Does nothing inside an update.
    inline void trim_update_workspaces() noexcept {
#if XBUFFER_THREAD_CACHES
        detail::UpdateWorkspaces* const cache = detail::update_thread_workspaces();
        if (!cache || cache->depth != 0) return;
        for (XUntypedBuffer& ws : cache->ws) ws = XUntypedBuffer();
#endif
    }

    namespace detail {
        // A root key's relayout (XBufferCore::relayout_for_room): relayout<T>()
        // of the buffer, as a code. Every XBufferCore that binds a root is an
        // XUntypedBuffer. A type relayout<T>() does not take (no schema name, or
        // one save_compact does not admit) is not relayouted (capacity_exceeded,
        // the failure the caller had).
        // The two conditions are nested so that compact_direct_supported<T>
        // is not instantiated for a type without a schema name: a fresh root
        // first binds the key of its construction wrapper (ReflectRoot<T>),
        // which the field-list backend has no field list for.
        template <class T>
        XErrc relayout_root(XBufferCore& core) noexcept {
            if constexpr (has_schema_name_v<T>) {
                if constexpr (compact_direct_supported<T>()) {
                    XBUFFER_TRY {
                        return static_cast<XUntypedBuffer&>(core).template relayout<T>().code();
                    } XBUFFER_CATCH(...) {
                    }
                    return XErrc::host_allocation_failed;  // a refusal's message could not be made
                }
            }
            (void)core;
            return XErrc::capacity_exceeded;
        }
    } // namespace detail

    // The capacity of a buffer (tier 1 code never names the low-level classes):
    // xbuffer::maximum_capacity(bytes), xbuffer::relocating(maximum) and
    // xbuffer::fitted(maximum) (experimental), each with .with_growth /
    // .with_pool / .with_storage / .with_reserve.
    using MaximumCapacity = XBufferCore::MaximumCapacity;
    inline MaximumCapacity maximum_capacity(std::size_t bytes) noexcept { return XBufferCore::maximum_capacity(bytes); }
    inline MaximumCapacity relocating(std::size_t maximum = XBufferCore::MAX_PAYLOAD) noexcept {
        return XBufferCore::relocating(maximum);
    }
    inline MaximumCapacity fitted(std::size_t maximum = XBufferCore::DEFAULT_MAXIMUM_CAPACITY) noexcept {
        return XBufferCore::fitted(maximum);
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
            XBuffer xbuf(construct_tag{}, reserve_bytes);
            (void)xbuf.XUntypedBuffer::template make<T>();
            return xbuf;
        }

        static XBuffer create(std::size_t initial_bytes, MaximumCapacity cap) {
            XBuffer xbuf(construct_tag{}, initial_bytes, cap);
            (void)xbuf.XUntypedBuffer::template make<T>();
            return xbuf;
        }

        /// Non-throwing buffer creation (safe in -fno-exceptions builds).
        static XResult<XBuffer> try_create(std::size_t reserve_bytes = 4096) {
            auto created = XUntypedBuffer::try_create<T>(reserve_bytes);
            if (!created) return created.error();
            return XResult<XBuffer>(XBuffer(std::move(*created)));
        }

        static XResult<XBuffer> try_create(std::size_t initial_bytes, MaximumCapacity cap) {
            auto created = XUntypedBuffer::try_create<T>(initial_bytes, cap);
            if (!created) return created.error();
            return XResult<XBuffer>(XBuffer(std::move(*created)));
        }

        // ---- Limits -------------------------------------------------------
        /// This buffer's limit (the payload never grows past it).
        size_type maximum_capacity() const noexcept { return XUntypedBuffer::maximum_capacity(); }
        using XUntypedBuffer::growth_policy;
        using XUntypedBuffer::set_growth_policy;
        using XUntypedBuffer::set_maximum_capacity;  // experimental (update())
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
        /// operation or edit() entry that needs room, grow() past the
        /// reservation, or a reload that does not fit. Prefer root(), or a pin
        /// scope (edit / read), inside which it cannot move.
        T& plain_root() { return XUntypedBuffer::root<T>(); }
        /// Pin scopes: f gets a plain reference to the root that cannot dangle.
        template <typename F>
        bool edit(F&& f, size_type expected_growth = 0) { return XUntypedBuffer::edit<T>(std::forward<F>(f), expected_growth); }
        template <typename F>
        decltype(auto) read(F&& f) { return XUntypedBuffer::read<T>(std::forward<F>(f)); }
        /// Experimental: a change that takes effect whole or not at all, which
        /// can grow past the storage and, relayouted, up to the maximum
        /// (XUntypedBuffer::update; docs/USER_GUIDE.md).
        template <typename F>
        [[nodiscard]] XUpdateResult update(F&& f) { return XUntypedBuffer::update<T>(std::forward<F>(f)); }
        /// Empties the buffer and makes a new root; a proxy of it (proxies
        /// of the old content become stale).
        XRef<T> reset() {
            (void)XUntypedBuffer::reset<T>();
            return XUntypedBuffer::ref<T>();
        }
        /// Returns true if a root object exists.
        bool has_root() { return XUntypedBuffer::has_root<T>(); }

        // ---- Errors -------------------------------------------------------
        using XUntypedBuffer::ok;
        using XUntypedBuffer::error;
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
            XBUFFER_VREQUIRE(xbuf.load_verified_v<T>(data, cap, default_memory_resource()));
            return xbuf;
        }
        /// load without exceptions: the buffer, or the code and message load would have thrown.
        static XResult<XBuffer> try_load(XByteView data, std::optional<MaximumCapacity> cap = std::nullopt) {
            return detail::try_v_emplace<XBuffer>([&](XBuffer& xbuf) {
                return xbuf.load_verified_v<T>(data, cap, default_memory_resource());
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
            if (!cloned) return cloned.error();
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

    namespace detail {
        struct UpdateAccess {
            template <typename A, typename B, typename F>
            static XUpdateResult two(XUntypedBuffer& a, XUntypedBuffer& b, F& f) {
                return XUntypedBuffer::update_two<A, B>(a, b, f);
            }
        };
    } // namespace detail

    /// Experimental: update() on two buffers at once, whole or not at all:
    /// f(A&, B&) runs once on copies of both contents (as update(f) does for
    /// one), then room is made in both buffers before either is written, so
    /// both commit or neither content changes (a buffer whose room was made
    /// may have moved, as grow() moves it, when the other's failed). For
    /// content that does not fit one object: move the rest into another
    /// (a mailbox, a warehouse) in one change. The result is update(f)'s;
    /// which() names the buffer a failure is about (0: a, 1: b; npos for
    /// aborted and for failures inside f, with needed_bytes() 0). a and b
    /// must be different buffers (invalid_argument).
    template <typename A, typename B, typename F>
    [[nodiscard]] XUpdateResult update(XBuffer<A>& a, XBuffer<B>& b, F&& f) {
        return detail::UpdateAccess::two<A, B>(a.raw(), b.raw(), f);
    }
} // namespace xbuffer

#endif // XBUFFER_BUFFER_HPP
