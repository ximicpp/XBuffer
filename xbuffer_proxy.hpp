#ifndef XBUFFER_PROXY_HPP
#define XBUFFER_PROXY_HPP

// Proxies (XRef) and pin scopes (read / edit) for buffers that move
// (docs/USER_GUIDE.md section 3.5). A proxy holds the control block, a cached
// base and version, and a path (root offset; container + index; map + key);
// every access compares one version word, and an allocating operation that
// would outgrow the reservation moves the buffer first. Failure is soft: no
// effect, false or an empty proxy, and the buffer records the first failure and
// refuses to emit until clear_error(). With exceptions an allocating operation
// runs in place first and makes room only when the arena throws; without, it
// checks the room first.

namespace xbuffer {

namespace detail {
    // Defined in xbuffer_delta.hpp: a proxy wrote [p, p + bytes) of core's
    // payload, or a value whose strings and containers own blocks it wrote;
    // the buffer's touch log records them (proxy_detail::touch below).
    inline void proxy_touch(XBufferCore& core, const void* p, std::size_t bytes) noexcept;
    template <typename T>
    void proxy_touch_reached(XBufferCore& core, const T& value) noexcept;
    inline void proxy_touch_lost(XBufferCore& core) noexcept;
    template <typename T>
    void tx_save_reached(XBufferCore& core, const T& value) noexcept;
} // namespace detail

namespace proxy_detail {
    // The block of every empty proxy: odd version, never live.
    inline detail::XCtl* dead_ctl() noexcept {
        static detail::XCtl ctl;
        return &ctl;
    }

    // Byte offset of a data member, folded to a constant by the compiler.
    template <class C, class M>
    XBUFFER_DETAIL_INLINE std::uint32_t member_offset(M C::*mp) noexcept {
        constexpr std::uintptr_t probe = 4096u * alignof(C);
        return static_cast<std::uint32_t>(
            reinterpret_cast<std::uintptr_t>(&(reinterpret_cast<C*>(probe)->*mp)) - probe);
    }

    template <class T> struct member_traits;
    template <class C, class M> struct member_traits<M C::*> {
        using class_type = C;
        using type = M;
    };

    // Extra arena bytes an argument can need when it is copied in (an upper
    // bound), and the bytes of one more element.
    using fixed_detail::deep_bytes;
    template <class E>
    XBUFFER_DETAIL_INLINE std::size_t grow_bytes(std::uint32_t capacity) noexcept {
        return fixed_detail::grow_bytes<E>(capacity);
    }

    // The payload lineage a proxy belongs to, with the base and version it
    // last saw. A default Anchor is empty (the dead block): always stale.
    struct Anchor {
        detail::XCtl* ctl = dead_ctl();
        std::uint64_t version = 0;

        Anchor() noexcept = default;
        explicit Anchor(detail::XCtl* c) noexcept : ctl(c ? c : dead_ctl()), version(c ? c->version : 0) {}
        XBUFFER_DETAIL_INLINE static Anchor make(detail::XCtl* c, std::uint64_t v) noexcept {
            Anchor a;
            a.ctl = c;
            a.version = v;
            return a;
        }
        // Of a buffer without a root object: it names nothing, and a write
        // records no_root. No block's version has the top bit.
        static constexpr std::uint64_t rootless = std::uint64_t{1} << 63;
        static Anchor no_root(detail::XCtl* c) noexcept { return make(c, c->version | rootless); }
        // A copy built from the fields (see copy() of the paths).
        XBUFFER_DETAIL_INLINE Anchor copy() const noexcept { return make(ctl, version); }

        // Two words, passed and returned in registers. Out-of-line helpers
        // take anchor and path by value and return values, never `this` or a
        // member's address: a proxy whose address never escapes lives in
        // registers (GCC keeps a whole proxy in memory once a member's
        // address reaches a call). The base is read from the block (the
        // version's cache line), so a loop carries only the version.

        // The payload base, or null when the lineage is gone or replaced
        // (or the proxy is empty).
        // One compare on the common path: the plain version matches only
        // while the lineage lives and no hook is on, and a write's hooks
        // test (hooked) is the same compare, which the compiler drops. A
        // hooked buffer compares the version too.
        XBUFFER_DETAIL_INLINE char* sync() noexcept {
            if (ctl->plain_version != version) [[unlikely]] {
                if (ctl->version != version) {
                    const std::uint64_t now = resync_of(ctl, version);
                    if (now & 1u) return nullptr;
                    version = now;
                }
            }
            char* const base = ctl->base;
            // A live lineage always has a payload (resync_of refuses a null
            // base, and a version match means it was seen live).
            XBUFFER_DETAIL_ASSUME(base != nullptr);
            return base;
        }
        // The current version, or 1 (odd: stale) when the proxy's lineage
        // is gone or replaced.
        static XBUFFER_DETAIL_NOINLINE std::uint64_t resync_of(const detail::XCtl* ctl, std::uint64_t version) noexcept {
            const std::uint64_t now = ctl->version;
            return live_at(ctl, version) ? now : 1u;
        }
        // The object at `path` now, or null (stale, out of range, missing;
        // unless Read: in an absent optional).
        template <class T, bool Read = false, class P>
        XBUFFER_DETAIL_INLINE T* at(const P& path) noexcept {
            char* const base = sync();
            return base ? reinterpret_cast<T*>(path.template resolve<Read>(base)) : nullptr;
        }
        // The payload base for a write that needs nothing more (the
        // version is current and plain: no hook is on), or null, and the
        // caller takes its other path out of line. No path rejoins this
        // one before the write, so a loop of writes is one compare.
        XBUFFER_DETAIL_INLINE char* write_base() const noexcept {
            if (ctl->plain_version != version) [[unlikely]] return nullptr;
            char* const base = ctl->base;
            XBUFFER_DETAIL_ASSUME(base != nullptr);
            return base;
        }
        // (Signed: a rootless version is below every birth.)
        static bool live_at(const detail::XCtl* ctl, std::uint64_t version) noexcept {
            return !(ctl->version & 1u) && ctl->base &&
                   static_cast<std::int64_t>(version) >= static_cast<std::int64_t>(ctl->birth);
        }
        bool live() const noexcept { return live_at(ctl, version); }
        // Records a failure in the buffer (the first one stays), with its
        // sentence (null: the code's): no_root for a proxy of a buffer without
        // a root, stale for one of content the buffer has since replaced (so a
        // dropped write is not silent), nothing when the buffer is gone.
        static XBUFFER_DETAIL_NOINLINE void fail_at(detail::XCtl* ctl, std::uint64_t version, XErrc code,
                                                    const char* text = nullptr) noexcept {
            const std::uint64_t seen = version & ~rootless;
            if ((ctl->version & 1u) || seen < ctl->acquired) return;
            if (seen == version && !ctl->base) return;
            if (seen < ctl->birth) code = XErrc::stale, text = nullptr;
            else if (seen != version) code = XErrc::no_root, text = nullptr;
            XBufferCore::record_in(*ctl, code, text);
        }
        // A write through a proxy that names nothing.
        static XBUFFER_DETAIL_NOINLINE void miss_at(detail::XCtl* ctl, std::uint64_t version) noexcept {
            fail_at(ctl, version, XErrc::out_of_range);
        }
        XBUFFER_DETAIL_INLINE void fail(XErrc code, const char* text = nullptr) const noexcept {
            fail_at(ctl, version, code, text);
        }
        // An out-of-line write's result: the anchor's version after it (a
        // resync may have moved it on) and whether it wrote.
        struct Wrote {
            std::uint64_t version;
            bool ok;
        };
        XBUFFER_DETAIL_INLINE bool take(const Wrote& w) noexcept {
            version = w.version;
            return w.ok;
        }
        // An allocation of up to `bytes` can run in place now: no recorded
        // failure, and the committed payload has the room (so the operation
        // can neither fail nor move the payload).
        // (Callers resolved the anchor first, so its buffer is live; a size
        // past the format's limit is past the payload's too.)
        XBUFFER_DETAIL_INLINE bool room(std::size_t bytes) const noexcept {
            return ctl->sticky == XErrc::ok && ctl->core->has_room(static_cast<XBufferCore::size_type>(bytes));
        }
        XBUFFER_DETAIL_INLINE void miss() const noexcept { miss_at(ctl, version); }

        // Reads through an old proxy just give an empty result. An
        // attempted write must also report stale to the surviving owner.
        XBUFFER_DETAIL_INLINE char* sync_write() noexcept {
            auto* base = sync();
            if (!base) [[unlikely]] miss();
            return base;
        }

        // The allocating slow path: room for `bytes` more (the buffer may
        // move), then `op(base)` with the new base. When the maximum refuses
        // `bytes`, or laying the content out comes before longer storage,
        // `at_maximum()` makes the room the write needs at least
        // (room_at_maximum). False (and a recorded error) when the room cannot
        // be made or the operation fails.
        template <class Op, class AtMaximum>
        bool run_allocating(std::size_t bytes, Op&& op, AtMaximum&& at_maximum) noexcept {
            if (!sync_write()) return false;
            if (ctl->sticky != XErrc::ok) return false;
            auto* core = ctl->core;
            if (!core) return false;
            XBUFFER_DETAIL_THREAD_HOLD(*core, "a proxy write that allocates");
            XBUFFER_DETAIL_CHANGE(*core, "a proxy write that allocates");
            XErrc room = bytes > XBufferCore::MAX_PAYLOAD
                ? XErrc::capacity_exceeded
                : core->make_write_room(static_cast<XBufferCore::size_type>(bytes));
            if (room != XErrc::ok) [[unlikely]] {
                if (room == XErrc::capacity_exceeded) {
                    room = at_maximum();
                    if (room != XErrc::ok) room = core->make_room_instead(bytes, room);
                }
                // `bytes` bounds the need from above (a block may grow in
                // place, or a free block fit): at the maximum the operation
                // is tried as it is, and what it reports, if it has no room,
                // is the failure.
                if (room != XErrc::ok && room != XErrc::capacity_exceeded) {
                    fail(room);
                    return false;
                }
            }
            version = ctl->version;
            const XErrc code = run_guarded(op, false);
            if (code == XErrc::ok) [[likely]] return true;
            return code == XErrc::out_of_storage && run_again(core, bytes, op);
        }
        // The operation failed (and changed nothing) with the room it asked
        // for. The free directory can have taken some of it: splitting a free
        // block may add an entry the directory has to grow for. It has grown
        // now, so the operation runs again, then with more room.
        template <class Op>
        XBUFFER_DETAIL_COLD bool run_again(XBufferCore* core, std::size_t bytes, Op& op) noexcept {
            constexpr int attempts = 3;
            for (int attempt = 1; attempt <= attempts; ++attempt) {
                if (attempt != 1) bytes *= 2u;
                const XErrc room = bytes > XBufferCore::MAX_PAYLOAD
                    ? XErrc::capacity_exceeded : core->make_proxy_room(static_cast<XBufferCore::size_type>(bytes));
                if (room != XErrc::ok) {
                    fail(room);
                    return false;
                }
                version = ctl->version;
                const XErrc code = run_guarded(op, attempt == attempts);
                if (code != XErrc::out_of_storage) return code == XErrc::ok;
            }
            return false;
        }

        // Room for `need` elements (characters) in the container C at `path`,
        // and `extra` bytes besides its block, without longer storage. The
        // content is laid out again with that room when that pays
        // (XBufferCore::layout_pays, relayout_for_growth). Otherwise this is
        // the maximum: the smaller block C's own growth takes there
        // (refit_capacity) when it is left, taken here, so the operation finds
        // the capacity, else a layout as well.
        template <class C, class Path>
        XBUFFER_DETAIL_NOINLINE XErrc room_at_maximum(const Path& path, std::size_t need, std::size_t extra) noexcept {
            auto* const core = ctl->core;
            C* c = reinterpret_cast<C*>(path.resolve(ctl->base));
            if (!c || need > XBufferCore::MAX_PAYLOAD || extra > XBufferCore::MAX_PAYLOAD) return XErrc::capacity_exceeded;
            const auto head = static_cast<std::size_t>(reinterpret_cast<const char*>(c) - ctl->base);
            const detail::GrowthRequest request{head, fixed_detail::capacity_block<C>(need), extra};
            if (request.block != 0 && core->layout_pays() && core->relayout_for_growth(request) == XErrc::ok)
                return XErrc::ok;
            if (need > c->capacity()) {
                const auto fit = fixed_detail::refit_capacity(*core, *c, need, extra);
                if (fit.capacity != 0) {
                    const auto bytes = fixed_detail::refit_bytes(*core, *c, fit) + extra;
                    const XErrc room = core->make_proxy_room(static_cast<XBufferCore::size_type>(bytes));
                    if (room == XErrc::ok) reinterpret_cast<C*>(path.resolve(ctl->base))->reserve_refit(fit.capacity);
                    return room;
                }
            } else if (extra == 0 || core->make_proxy_room(static_cast<XBufferCore::size_type>(extra)) == XErrc::ok) {
                return XErrc::ok;
            }
            return request.block == 0 ? XErrc::capacity_exceeded : core->relayout_for_growth(request);
        }

        // Runs op(base): ok, or the code of its failure, recorded unless the
        // caller runs op again (out_of_storage, not `last`).
        template <class Op>
        XErrc run_guarded(Op& op, bool last) noexcept {
            const auto failed = [&](XErrc code, const char* text) {
                if (last || code != XErrc::out_of_storage) fail(code, text);
                return code;
            };
#if XBUFFER_NO_EXCEPTIONS
            return detail::run_fail_soft([&] { op(ctl->base); }, failed);
#else
            // (run_fail_soft's two and a third in one block: GCC spends two
            // instructions per call on a second one around it.)
            try {
                op(ctl->base);
                return XErrc::ok;
            } catch (const XException& e) {
                const XErrc code = e.code() == XErrc::unspecified ? XErrc::out_of_storage : e.code();
                return failed(code, e.what());
            } catch (const std::bad_alloc&) {
                return failed(XErrc::host_allocation_failed, nullptr);
            } catch (...) {
                return failed(XErrc::unspecified, nullptr);
            }
#endif
        }
    };

    // ---- write hooks -------------------------------------------------------
    // A buffer that keeps a touch log (a touched_only sender) has every proxy
    // write touch what it wrote, so its next delta carries the change. The
    // block's hooks word says so; a hooked write takes an out-of-line path
    // that touches the bytes the operation wrote (the allocator records its
    // own: links, directory, header words).
    // A write must take its hooked path: the anchor was just synced, and its
    // version is not the plain version. This is the compare sync made, so a
    // write without hooks costs nothing more. (On an anchor not synced it
    // may say true for nothing: every hooked path tests the hooks again.)
    XBUFFER_DETAIL_INLINE bool hooked(const Anchor& a) noexcept { return a.ctl->plain_version != a.version; }
    // The buffer whose touch log records the anchor's writes, or null.
    XBUFFER_DETAIL_INLINE XBufferCore* touching(const Anchor& a) noexcept {
        return (a.ctl->hooks & detail::XCtl::hook_touch) ? a.ctl->core : nullptr;
    }
    // Defined in xbuffer_delta.hpp, like the detail functions it calls: a file
    // that includes only xbuffer_buffer.hpp uses neither, and compiles without
    // a warning about them.
    inline void touch(const Anchor& a, const void* p, std::size_t bytes) noexcept;
    // The blocks value's strings and containers own (not value's own bytes).
    template <class V>
    void touch_reached(const Anchor& a, const V& value) noexcept {
        if (XBufferCore* core = touching(a)) detail::proxy_touch_reached(*core, value);
    }
    // value's bytes and the blocks it reaches.
    template <class V>
    void touch_value(const Anchor& a, const V& value) noexcept {
        if (XBufferCore* core = touching(a)) {
            detail::proxy_touch(*core, &value, sizeof(V));
            detail::proxy_touch_reached(*core, value);
        }
    }
    // A hooked operation failed after it may have written: the next delta
    // compares everything. Defined in xbuffer_delta.hpp.
    inline void touches_lost(const Anchor& a) noexcept;
    // A transaction on the anchor's buffer (XUntypedBuffer::transact):
    // its undo log, which saves image bytes before a write (null: none).
    // While one runs the touch bit is off: its commit touches the write set.
    XBUFFER_DETAIL_INLINE detail::TxLog* tx_of(const Anchor& a) noexcept {
        return (a.ctl->hooks & detail::XCtl::hook_tx) ? a.ctl->core->tx_log() : nullptr;
    }
    // Before a hooked write of [p, p + bytes): saved for a rollback.
    XBUFFER_DETAIL_INLINE void save_in_tx(const detail::XCtl* ctl, const void* p, std::size_t bytes) noexcept {
        if (detail::TxLog* tx = ctl->core->tx_log())
            tx->save(ctl->base, reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(ctl->base), bytes);
    }
    XBUFFER_DETAIL_NOINLINE inline void save_tx(const detail::XCtl* ctl, const void* p, std::size_t bytes) noexcept {
        save_in_tx(ctl, p, bytes);
    }
    XBUFFER_DETAIL_INLINE void save(const Anchor& a, const void* p, std::size_t bytes) noexcept {
        if (a.ctl->hooks & detail::XCtl::hook_tx) [[unlikely]] save_tx(a.ctl, p, bytes);
    }
    // Before a hooked write of `value` in place (a plain reference, or an
    // assignment that may rewrite its strings' and containers' blocks):
    // its bytes and every block it reaches.
    template <class V>
    XBUFFER_DETAIL_NOINLINE void save_value_tx(const detail::XCtl* ctl, const V& value) noexcept {
        save_in_tx(ctl, &value, sizeof(V));
        if constexpr (!std::is_trivially_copyable_v<V>) detail::tx_save_reached(*ctl->core, value);
    }
    template <class V>
    XBUFFER_DETAIL_INLINE void save_value(const Anchor& a, const V& value) noexcept {
        if (a.ctl->hooks & detail::XCtl::hook_tx) [[unlikely]] save_value_tx(a.ctl, value);
    }
    // A write of a whole object that cannot move the payload, hooked.
    // (A transaction takes a path of its own, so a buffer that only keeps
    // a touch log runs the lean one.)
    // A small trivially copyable value goes by value (in registers): a
    // reference would make a caller's loop keep it in memory.
    template <class T>
    using arg_t = std::conditional_t<std::is_trivially_copyable_v<T> && sizeof(T) <= 2 * sizeof(void*), T, const T&>;
    template <class T>
    XBUFFER_DETAIL_NOINLINE bool tx_store(Anchor a, T* p, arg_t<T> value) noexcept {
        save_in_tx(a.ctl, p, sizeof(T));
        *p = value;
        return true;
    }
    // (Hooked, live, no transaction: the hooks word is hook_touch. The
    // _in forms are for an out-of-line caller.)
    template <class T>
    XBUFFER_DETAIL_INLINE bool hooked_store_in(const Anchor& a, T* p, arg_t<T> value) noexcept {
        if (a.ctl->hooks & detail::XCtl::hook_tx) [[unlikely]] return tx_store<T>(a.copy(), p, value);
        *p = value;
        detail::proxy_touch(*a.ctl->core, p, sizeof(T));
        return true;
    }
    template <class T>
    XBUFFER_DETAIL_NOINLINE bool hooked_store(Anchor a, T* p, arg_t<T> value) noexcept {
        return hooked_store_in<T>(a, p, value);
    }
    template <class T, class F>
    XBUFFER_DETAIL_NOINLINE bool tx_update(Anchor a, T* p, F& f) noexcept {
        save_in_tx(a.ctl, p, sizeof(T));
        f(*p);
        return true;
    }
    template <class T, class F>
    XBUFFER_DETAIL_INLINE bool hooked_update_in(const Anchor& a, T* p, F& f) noexcept {
        if (a.ctl->hooks & detail::XCtl::hook_tx) [[unlikely]] return tx_update(a.copy(), p, f);
        f(*p);
        detail::proxy_touch(*a.ctl->core, p, sizeof(T));
        return true;
    }
    template <class T, class F>
    XBUFFER_DETAIL_NOINLINE bool hooked_update(Anchor a, T* p, F& f) noexcept {
        return hooked_update_in(a, p, f);
    }

    // ---- paths: where the object is, given the payload base ----------------

    // Path fields are word-sized: a compiler passes two 32-bit fields of a
    // struct in one register and keeps them packed, unpacking on every
    // access.
    // resolve<Read>(base): the object, or null when there is none. The value of
    // an absent optional is there for a read only (PresentPath).

    // A fixed payload offset: the root and the members of fixed objects.
    struct RootPath {
        std::size_t off = 0;
        template <bool Read = false>
        XBUFFER_DETAIL_INLINE char* resolve(char* base) const noexcept { return base + off; }
        RootPath plus(std::uint32_t bytes) const noexcept { return {off + bytes}; }
        // A copy built from the fields: what the proxies hand to an
        // out-of-line call. (GCC passes a member copied as a whole from the
        // proxy's own storage, and then keeps the whole proxy in memory.)
        XBUFFER_DETAIL_INLINE RootPath copy() const noexcept { return {off}; }
    };

    // Element `index` of the vector at `parent` (+ `sub` bytes into it).
    template <class Parent, class Vec>
    struct IndexPath {
        Parent parent;
        std::size_t index = 0;
        std::size_t sub = 0;
        template <bool Read = false>
        XBUFFER_DETAIL_INLINE char* resolve(char* base) const noexcept {
            char* at = parent.template resolve<Read>(base);
            if (!at) [[unlikely]] return nullptr;
            auto* vec = reinterpret_cast<Vec*>(at);
            if (index >= vec->size_) [[unlikely]] return nullptr;
            using E = typename Vec::value_type;
            char* const r = reinterpret_cast<char*>(
                                fixed_detail::resolve_rel32_live<E>(&vec->data_delta, vec->data_delta) + index) + sub;
            // An element is never at null: said, so that GCC drops the
            // caller's null test from a write loop.
            XBUFFER_DETAIL_ASSUME(r != nullptr);
            return r;
        }
        IndexPath plus(std::uint32_t bytes) const noexcept { return {parent, index, sub + bytes}; }
        XBUFFER_DETAIL_INLINE IndexPath copy() const noexcept { return {parent.copy(), index, sub}; }
    };

    // Where a container proxy's container is now. One at a fixed payload
    // offset (a root member) caches its address with the version, so a
    // loop compares one word and keeps the address in a register; other
    // paths resolve per access. Anchor::miss() distinguishes an
    // absent path from a stale lineage on a failed write.
    template <class T, class Path>
    struct Head {
        XBUFFER_DETAIL_INLINE T* find(Anchor& a, const Path& path) noexcept {
            char* const base = a.sync();
            return base ? reinterpret_cast<T*>(path.resolve(base)) : nullptr;
        }
        XBUFFER_DETAIL_INLINE Anchor anchor(const Anchor& a) const noexcept { return a.copy(); }
        // After find: a write must take its hooked path (find synced `a`).
        XBUFFER_DETAIL_INLINE bool hooked(const Anchor& a) const noexcept { return proxy_detail::hooked(a); }
        // True when a plain write can use result. A dynamic path can
        // disappear even while the payload is current.
        XBUFFER_DETAIL_INLINE bool write_find(const Anchor& a, const Path& path, T*& result) const noexcept {
            char* const base = a.write_base();
            result = base ? reinterpret_cast<T*>(path.resolve(base)) : nullptr;
            return result != nullptr;
        }
        XBUFFER_DETAIL_INLINE void forget() noexcept {}
    };
    template <class T>
    struct Head<T, RootPath> {
        T* at = nullptr;
        std::uint64_t version = 0;   // never a block's version: the first use resolves

        XBUFFER_DETAIL_INLINE T* find(Anchor& a, const RootPath& path) noexcept {
            if (a.ctl->plain_version == version) [[likely]] {
                T* const p = at;
                XBUFFER_DETAIL_ASSUME(p != nullptr);
                return p;
            }
            if (a.ctl->version == version) {  // a hooked buffer
                T* const p = at;
                XBUFFER_DETAIL_ASSUME(p != nullptr);
                return p;
            }
            // Both fields are set on every path (a stale proxy gets version
            // 0, which never matches), so a loop carries them without copies.
            const Found f = refind(a.copy(), path.off);
            at = f.at;
            version = f.version;
            return f.at;
        }
        // The anchor to hand to an out-of-line path: the newer of the two
        // versions seen live. (find does not update the proxy's own anchor,
        // so a loop on this container carries one version, not two.)
        XBUFFER_DETAIL_INLINE Anchor anchor(const Anchor& a) const noexcept {
            return Anchor::make(a.ctl, version > a.version ? version : a.version);
        }
        // After find: a write must take its hooked path (the compare find
        // made with this cache's version, which the compiler reuses).
        XBUFFER_DETAIL_INLINE bool hooked(const Anchor& a) const noexcept { return a.ctl->plain_version != version; }
        // Only a resolved head has a matching plain version. An empty
        // cache has version zero, and hooks and dead lineages use no_version.
        // Return the match directly: MSVC tests a nullable pointer again
        // on every push even with the non-null assumption used by find().
        // The first write of a new proxy resolves here too: its cache is
        // known to be empty when it is compiled, so it is one compare.
        XBUFFER_DETAIL_INLINE bool write_find(const Anchor& a, const RootPath& path, T*& result) noexcept {
            if (a.ctl->plain_version != version) [[unlikely]] {
                if (version != 0 || a.ctl->plain_version != a.version) return false;
                at = reinterpret_cast<T*>(a.ctl->base + path.off);
                version = a.version;
            }
            result = at;
            return true;
        }
        // The out-of-line path may have moved the payload: resolve again.
        XBUFFER_DETAIL_INLINE void forget() noexcept {
            at = nullptr;
            version = 0;
        }

    private:
        struct Found {
            T* at;
            std::uint64_t version;
        };
        static XBUFFER_DETAIL_NOINLINE Found refind(Anchor a, std::size_t off) noexcept {
            // A version this cache saw live is as good as the proxy's own.
            char* const base = a.sync();
            if (!base) return {nullptr, 0};
            return {reinterpret_cast<T*>(base + off), a.version};
        }
    };

    // The string key a proxy of a map's value keeps: up to 31 characters in
    // place, more in a host block that every copy of the proxy shares. So
    // only the first copy can fail, for lack of host memory (failed()).
    class TextKey {
    public:
        TextKey() noexcept = default;
        explicit TextKey(std::string_view text) noexcept {
            const std::size_t count = text.size();
            if (count > in_place) {
                keep(text);
                return;
            }
            if (count > 16) {
                std::memcpy(rep_.bytes, text.data(), 16);
                std::memcpy(rep_.bytes + count - 16, text.data() + count - 16, 16);
            } else if (count != 0) {
                fixed_detail::move_short_bytes(rep_.bytes, text.data(), count);
            }
            rep_.size = static_cast<unsigned char>(count);
        }
        TextKey(const TextKey& other) noexcept : rep_(other.rep_) {
            if (rep_.size == shared) block()->owners.fetch_add(1, std::memory_order_relaxed);
        }
        TextKey(TextKey&& other) noexcept : rep_(other.rep_) { other.rep_.size = 0; }
        TextKey& operator=(TextKey other) noexcept {
            std::swap(rep_, other.rep_);
            return *this;
        }
        ~TextKey() {
            if (rep_.size == shared) [[unlikely]] release();
        }
        bool failed() const noexcept { return rep_.size == no_memory; }
        std::string_view view() const noexcept {
            if (rep_.size <= in_place) [[likely]] return {rep_.bytes, rep_.size};
            if (rep_.size == no_memory) return {};
            const Block* const b = block();
            return {reinterpret_cast<const char*>(b + 1), b->count};
        }

    private:
        static constexpr std::size_t in_place = 31;
        static constexpr unsigned char shared = 32, no_memory = 33;   // sizes no text in place has
        struct Block {   // and the characters after it
            std::atomic<std::uint32_t> owners;
            std::size_t count;
        };
        struct Rep {
            alignas(8) char bytes[in_place] = {};   // the characters, or a Block*
            unsigned char size = 0;
        };
        Rep rep_;
        Block* block() const noexcept {
            Block* b;
            std::memcpy(&b, rep_.bytes, sizeof b);
            return b;
        }
        XBUFFER_DETAIL_NOINLINE void keep(std::string_view text) noexcept {
            void* const raw = ::operator new(sizeof(Block) + text.size(), std::nothrow);
            rep_.size = raw ? shared : no_memory;
            if (!raw) return;
            Block* const b = ::new (raw) Block{1, text.size()};
            std::memcpy(static_cast<void*>(b + 1), text.data(), text.size());
            std::memcpy(rep_.bytes, &b, sizeof b);
        }
        XBUFFER_DETAIL_NOINLINE void release() noexcept {
            Block* const b = block();
            if (b->owners.fetch_sub(1, std::memory_order_acq_rel) == 1) ::operator delete(static_cast<void*>(b));
        }
    };
    static_assert(sizeof(TextKey) == 32);

    template <class K> inline constexpr bool text_key = std::is_base_of_v<XString, K>;
    // A key of a map with keys K, kept outside the payload.
    template <class K>
    using lookup_key_t = std::conditional_t<text_key<K>, TextKey, K>;
    struct ToTextKey {
        TextKey operator()(std::string_view text) const noexcept { return TextKey(text); }
    };
    template <class K, class Key>
    lookup_key_t<K> kept_key(const Key& key) noexcept {
        if constexpr (!text_key<K>) {
            return K(key);
        } else if constexpr (fixed_detail::ordered_string_like<const Key&>) {
            return TextKey(fixed_detail::ordered_view(key));
        } else if constexpr (requires { key.with_view(ToTextKey{}); }) {   // the proxy of a string
            return key.with_view(ToTextKey{});
        } else {
            return TextKey(std::string(key));
        }
    }
    template <class K> const K& key_value(const K& key) noexcept { return key; }
    inline std::string_view key_value(const TextKey& key) noexcept { return key.view(); }
    template <class K> constexpr bool key_failed(const K&) noexcept { return false; }
    inline bool key_failed(const TextKey& key) noexcept { return key.failed(); }
    // A key argument for one operation: a string's characters where they are
    // (Origin finds them again), any other key by value.
    template <class K, class Key>
    auto key_argument(const Key& key) noexcept {
        if constexpr (text_key<K>) return fixed_detail::ordered_view(key);
        else return K(key);
    }

    // The value of `key` in the map at `parent` (+ `sub` bytes into the
    // entry). The index is a hint, checked against the key on every access;
    // `absent`: no entry (find() of a missing key), and it stays so.
    template <class Parent, class Map>
    struct KeyPath {
        using K = typename Map::key_type;
        using Entry = typename Map::value_type;
        static constexpr std::uint32_t absent = ~std::uint32_t(0);
        Parent parent;
        lookup_key_t<K> key{};
        mutable std::uint32_t hint = 0;
        std::uint32_t sub = 0;

        template <bool Read = false>
        XBUFFER_DETAIL_INLINE char* resolve(char* base) const noexcept {
            char* at = parent.template resolve<Read>(base);
            if (!at) [[unlikely]] return nullptr;
            auto* map = reinterpret_cast<Map*>(at);
            const std::uint32_t n = map->size_;
            if (n == 0) return nullptr;
            Entry* items = fixed_detail::resolve_rel32_live<Entry>(&map->data_delta, map->data_delta);
            const auto& sought = key_value(key);
            if (hint >= n || !(items[hint].first == sought)) [[unlikely]] {
                if (hint == absent) return nullptr;
                auto it = map->find(sought);
                if (it == map->end()) return nullptr;
                hint = static_cast<std::uint32_t>(std::to_address(it) - items);
            }
            return reinterpret_cast<char*>(items + hint) + sub;
        }
        KeyPath plus(std::uint32_t bytes) const noexcept { return {parent, key, hint, sub + bytes}; }
        KeyPath copy() const noexcept { return {parent.copy(), key, hint, sub}; }
    };

    // Arguments that name characters or elements stored elsewhere.
    template <class V> inline constexpr bool is_view_v = false;
    template <> inline constexpr bool is_view_v<std::string_view> = true;
    template <> inline constexpr bool is_view_v<const char*> = true;
    template <> inline constexpr bool is_view_v<char*> = true;
    template <class E, std::size_t N> inline constexpr bool is_view_v<std::span<E, N>> = true;

    // The most elements a container of E can hold (XVectorCore::max_size).
    template <class E>
    inline constexpr std::size_t max_elements = (XBufferCore::MAX_PAYLOAD - 8u) / sizeof(E);

    // A batch source that lives in the payload is copied out first (the
    // payload may move or the block be retired by the batch itself), into
    // `keep`: the source to read, or null (host_allocation_failed recorded).
    template <class X>
    class Kept {
    public:
        Kept() noexcept = default;
        Kept(const Kept&) = delete;
        Kept& operator=(const Kept&) = delete;
        ~Kept() {
            std::destroy_n(at_, count_);
            ::operator delete(static_cast<void*>(at_), std::align_val_t(alignment));
        }
        const X* copy(const X* src, std::size_t count) noexcept {
            at_ = static_cast<X*>(::operator new(count * sizeof(X), std::align_val_t(alignment), std::nothrow));
            if (!at_) return nullptr;
            std::uninitialized_copy_n(src, count, at_);
            count_ = count;
            return at_;
        }

    private:
        static constexpr std::size_t alignment = (std::max)(alignof(X), alignof(std::max_align_t));
        X* at_ = nullptr;
        std::size_t count_ = 0;
    };
    template <class X>
    const X* outside_payload(const Anchor& a, const X* src, std::size_t count, Kept<X>& keep) noexcept {
        auto* core = a.ctl->core;
        if (!src || count == 0 || !core) return src;
        const auto lo = reinterpret_cast<std::uintptr_t>(a.ctl->base);
        const auto at = reinterpret_cast<std::uintptr_t>(src);
        if (at < lo || at - lo >= core->raw_size()) return src;
        const X* const copy = keep.copy(src, count);
        if (!copy) a.fail(XErrc::host_allocation_failed);
        return copy;
    }

    // The arguments of an allocating write may lie in the payload, or be views
    // of it. The operation runs after the buffer made room, and moved for it:
    // Origin is taken before that, and at(base) gives the arguments at their
    // place in the payload that now starts at `base` (host arguments as they
    // are). Containers build an element before they change, so an argument is
    // read while it is still there.
    // At the maximum the room comes from moving blocks inside the payload
    // (Anchor::room_at_maximum), so arguments that lie there are read from a
    // copy of the payload made before (at_maximum).
    struct Origin {
        std::uintptr_t base = 0;
        std::size_t size = 0;
        std::unique_ptr<char[]> kept;
        explicit Origin(const Anchor& a) noexcept : base(reinterpret_cast<std::uintptr_t>(a.ctl->base)) {
            if (const auto* core = a.ctl->core) size = core->raw_size();
        }
        struct At {
            std::uintptr_t from;
            std::size_t size;
            char* to;
            char* place(const void* p) const noexcept {
                const std::uintptr_t at = reinterpret_cast<std::uintptr_t>(p) - from;
                return at < size ? to + at : const_cast<char*>(static_cast<const char*>(p));
            }
            // A view: one of the same characters or elements.
            template <class U> requires is_view_v<std::remove_cvref_t<U>>
            std::remove_cvref_t<U> operator()(U&& u) const noexcept {
                using V = std::remove_cvref_t<U>;
                if constexpr (std::is_pointer_v<V>) return static_cast<V>(place(u));
                else if constexpr (std::is_same_v<V, std::string_view>) return V(place(u.data()), u.size());
                else return V(reinterpret_cast<typename V::pointer>(place(u.data())), u.size());
            }
            // Anything else: the object itself. (The return type is written
            // out: MSVC deduces an array for a string literal.)
            template <class U> requires (!is_view_v<std::remove_cvref_t<U>>)
            U&& operator()(U&& u) const noexcept {
                return static_cast<U&&>(
                    *reinterpret_cast<std::remove_reference_t<U>*>(place(std::addressof(u))));
            }
        };
        At at(char* now) const noexcept { return {base, size, kept ? kept.get() : now}; }

        // Whether an argument, or what a view names, lies in the payload.
        template <class U>
        bool holds(const U& u) const noexcept {
            const void* p;
            if constexpr (std::is_pointer_v<U>) p = u;
            else if constexpr (is_view_v<U>) p = u.data();
            else p = std::addressof(u);
            return reinterpret_cast<std::uintptr_t>(p) - base < size;
        }
        // room() for the write that reads `args`. Where the content may not be
        // laid out again (a pin scope, a pinned buffer), the operation is run
        // as it is when they lie in it: it reads them before its container
        // takes the smaller block.
        template <class Room, class... Args>
        XErrc at_maximum(const Anchor& a, Room&& room, const Args&... args) noexcept {
            if ((holds(args) || ...)) {
                const XBufferCore& core = *a.ctl->core;
                if (!core.content_may_move()) return XErrc::ok;
                const std::size_t used = core.arena()->used_end;
                kept.reset(new (std::nothrow) char[used]);
                if (!kept) return XErrc::host_allocation_failed;
                std::memcpy(kept.get(), a.ctl->base, used);
            }
            return room();
        }
    };

    // Where a key goes in a sorted container: it is there (`at`: its index),
    // or a new element goes before the last one or after it.
    enum class Spot { present, inside, end };
    template <class C, class Key, class KeyOf>
    Spot spot_of(const C& c, const Key& key, KeyOf key_of, std::uint32_t* at = nullptr) noexcept {
        if (c.size_ == 0 || fixed_detail::ordered_less(key_of(c.back()), key)) return Spot::end;
        const auto it = c.find(key);
        if (it == c.end()) return Spot::inside;
        if (at) *at = static_cast<std::uint32_t>(it - c.begin());
        return Spot::present;
    }
    // Room for the container's own blocks when it takes one more element at
    // `spot` (deep_bytes: for the element's); present: when it replaces one.
    template <class C>
    std::size_t insert_bytes(const C& c, Spot spot) noexcept {
        using E = typename C::value_type;
        if (spot == Spot::present) return fixed_detail::array_bytes<E>(1);
        const bool staged = spot == Spot::inside && c.size_ == c.capacity_;
        return grow_bytes<E>(c.capacity_) + (staged ? fixed_detail::stage_bytes<E>(c.capacity_) : 0u);
    }

    // Capacity for `need` elements in the container at `path` (one regrow,
    // to at least twice the old capacity). False (error recorded) when it
    // cannot be had.
    template <class C, class Path>
    bool reserve_at(Anchor& a, const Path& path, std::size_t need) noexcept {
        char* const base = a.sync_write();
        if (!base) return false;
        const C* c = reinterpret_cast<const C*>(path.resolve(base));
        if (!c) {
            a.miss();
            return false;
        }
        if (need <= c->capacity_) return true;
        if (need > max_elements<typename C::value_type>) {
            a.fail(XErrc::capacity_exceeded);
            return false;
        }
        using E = typename C::value_type;
        const std::size_t new_cap =
            std::max(need, std::min<std::size_t>(max_elements<typename C::value_type>, std::size_t(c->capacity_) * 2u));
        return a.run_allocating(new_cap * sizeof(E) + alignof(E) + 24u, [&](char* now) {
            if (C* w = reinterpret_cast<C*>(path.resolve(now)); w && w->capacity_ < need) w->reserve(new_cap);
        }, [&] { return a.room_at_maximum<C>(path, need, 0); });
    }

    // Element `index` of the C array of N elements E at `parent` (+ `sub`
    // bytes into it); an index past the end names nothing.
    template <class Parent, class E, std::uint32_t N>
    struct ArrayPath {
        Parent parent;
        std::size_t index = 0;
        std::size_t sub = 0;
        template <bool Read = false>
        XBUFFER_DETAIL_INLINE char* resolve(char* base) const noexcept {
            if (index >= N) [[unlikely]] return nullptr;
            char* at = parent.template resolve<Read>(base);
            if (!at) [[unlikely]] return nullptr;
            return at + index * sizeof(E) + sub;
        }
        ArrayPath plus(std::uint32_t bytes) const noexcept { return {parent, index, sub + bytes}; }
        ArrayPath copy() const noexcept { return {parent.copy(), index, sub}; }
    };

    // The alternative A of the variant at `parent` (+ `sub` bytes into it),
    // while A is held.
    template <class Parent, class Variant, class A>
    struct HeldPath {
        Parent parent;
        std::size_t sub = 0;
        template <bool Read = false>
        XBUFFER_DETAIL_INLINE char* resolve(char* base) const noexcept {
            char* const at = parent.template resolve<Read>(base);
            if (!at || !reinterpret_cast<const Variant*>(at)->template holds<A>()) [[unlikely]] return nullptr;
            return at + sub;
        }
        HeldPath plus(std::uint32_t bytes) const noexcept { return {parent, sub + bytes}; }
        XBUFFER_DETAIL_INLINE HeldPath copy() const noexcept { return {parent.copy(), sub}; }
    };

    // The value of the optional at `parent` (+ `sub` bytes into it): for a read
    // always, for a write while it is present.
    template <class Parent, class Optional>
    struct PresentPath {
        Parent parent;
        std::size_t sub = 0;
        template <bool Read = false>
        XBUFFER_DETAIL_INLINE char* resolve(char* base) const noexcept {
            char* const at = parent.template resolve<Read>(base);
            if (!at) [[unlikely]] return nullptr;
            if constexpr (!Read)
                if (!reinterpret_cast<const Optional*>(at)->has_value()) [[unlikely]] return nullptr;
            return at + sub;
        }
        PresentPath plus(std::uint32_t bytes) const noexcept { return {parent, sub + bytes}; }
        XBUFFER_DETAIL_INLINE PresentPath copy() const noexcept { return {parent.copy(), sub}; }
    };

    enum class Kind { value, record, string, vector, set, map, array, optional, variant };

    template <class E> std::true_type is_vec_test(const XVectorCore<E>*);
    std::false_type is_vec_test(...);
    template <class E> std::true_type is_set_test(const XSet<E>*);
    std::false_type is_set_test(...);
    template <class K, class V> std::true_type is_map_test(const XMap<K, V>*);
    std::false_type is_map_test(...);

    template <class E, std::size_t N> std::bool_constant<(N != 0)> is_std_array_test(const std::array<E, N>*);
    std::false_type is_std_array_test(...);

    template <class T>
    consteval Kind kind_of() {
        if constexpr (std::is_base_of_v<XString, T>) return Kind::string;
        else if constexpr (decltype(is_map_test(static_cast<T*>(nullptr)))::value) return Kind::map;
        else if constexpr (decltype(is_set_test(static_cast<T*>(nullptr)))::value) return Kind::set;
        else if constexpr (decltype(is_vec_test(static_cast<T*>(nullptr)))::value) return Kind::vector;
        else if constexpr (detail::is_xoptional_v<T>) return Kind::optional;
        else if constexpr (detail::is_xvariant_v<T>) return Kind::variant;
        else if constexpr (decltype(is_std_array_test(static_cast<T*>(nullptr)))::value) return Kind::array;
        else if constexpr (std::is_class_v<T> && schema::is_described_v<T>) return Kind::record;
        else if constexpr (std::is_array_v<T> && std::extent_v<T> != 0) return Kind::array;
        else return Kind::value;
    }

    // A type that may not leave a pin scope: it can point into the payload.
    template <class R> struct escapes : std::false_type {};
    template <class R> struct escapes<R*> : std::true_type {};
    template <class R> struct escapes<R&> : std::true_type {};
    template <class R> struct escapes<R&&> : std::true_type {};
    template <class C, class Tr> struct escapes<std::basic_string_view<C, Tr>> : std::true_type {};
    template <class E, std::size_t N> struct escapes<std::span<E, N>> : std::true_type {};
} // namespace proxy_detail

template <class T, class Path = proxy_detail::RootPath,
          proxy_detail::Kind K = proxy_detail::kind_of<std::remove_cv_t<T>>()>
class XRef;

// Named field accessors (xbuffer_schema_describe.hpp): XBUFFER_RECORD and
// XBUFFER_RECORD_DERIVED specialize XRecordAccess<T, Self, Next> with one
// accessor per field; without a field list use field<&T::m>().
template <class T, class Self, class Next>
struct XRecordAccess : Next {
    using Next::Next;
};

namespace proxy_detail {
    // An element outside the buffer: std::string for a string, std::pair for a
    // map entry, a plain value as it is; none for what owns blocks.
    template <class T> struct outside {};
    template <class T> requires std::is_trivially_copyable_v<T> struct outside<T> { using type = T; };
    template <> struct outside<XString> { using type = std::string; };
    template <class K, class V> requires requires { typename outside<K>::type; typename outside<V>::type; }
    struct outside<XKeyValue<K, V>> { using type = std::pair<typename outside<K>::type, typename outside<V>::type>; };
    template <class E, class V>
    typename outside<E>::type copy_outside(const V& v) {
        if constexpr (requires { v.first; v.second; }) return typename outside<E>::type(v.first, v.second);
        else return static_cast<typename outside<E>::type>(v);
    }
    // An upper bound of the bytes that `value` takes as a T beyond the T
    // itself; a container's block may double while it grows.
    template <class T, class V>
    std::size_t range_bytes(V& value) {
        if constexpr (std::is_trivially_copyable_v<T>) return 0;
        else if constexpr (std::is_same_v<T, std::remove_cv_t<V>> || std::is_convertible_v<const V&, std::string_view>)
            return fixed_detail::deep_bytes(value);
        else if constexpr (requires { value.first; value.second; })
            return range_bytes<std::remove_cv_t<decltype(T::first)>>(value.first) +
                   range_bytes<std::remove_cv_t<decltype(T::second)>>(value.second);
        else if constexpr (std::ranges::range<V&>) {
            using E = typename T::value_type;
            std::size_t count = 0, bytes = 64;
            for (auto&& v : value) {
                ++count;
                bytes += range_bytes<E>(v);
            }
            return bytes + count * 4u * sizeof(E);
        } else return 0;
    }

    // Common state of every proxy: the lineage and the path.
    template <class T, class Path>
    struct RefBase {
        Anchor a;
        Path path;

        RefBase() noexcept = default;
        RefBase(const Anchor& anchor, const Path& p) noexcept : a(anchor), path(p) {}
        RefBase(const Anchor& anchor, Path&& p) noexcept : a(anchor), path(std::move(p)) {}

        // The object, or null (stale, out of range, missing key): for a write,
        // and from the const functions for a read.
        XBUFFER_DETAIL_INLINE T* get_ptr() noexcept {
            return a.template at<T>(path);
        }
        XBUFFER_DETAIL_INLINE const T* get_ptr() const noexcept {
            return const_cast<RefBase*>(this)->a.template at<T, true>(path);
        }
        // The object for a write that needs nothing more, or null (then
        // the write's other path: see Anchor::write_base).
        XBUFFER_DETAIL_INLINE T* write_ptr() const noexcept {
            char* const base = a.write_base();
            return base ? reinterpret_cast<T*>(path.resolve(base)) : nullptr;
        }

        // Proxy present: names an object now.
        bool valid() const noexcept { return get_ptr() != nullptr; }
        explicit operator bool() const noexcept { return valid(); }
        // The buffer's first recorded failure.
        XErrc error() const noexcept { return a.live() ? a.ctl->sticky : XErrc::stale; }

        // A member of a read-only object (a set's element) is read-only.
        template <class M>
        auto member_at(std::uint32_t offset) const noexcept {
            return XRef<std::conditional_t<std::is_const_v<T>, const M, M>, Path>(a, path.plus(offset));
        }

        // Batch scope: f(T&) with a plain reference, the path resolved once.
        // Room for `expected_growth` is made first (the buffer may move then,
        // while no reference exists); while f runs the payload is pinned as in
        // XUntypedBuffer::edit. False when the proxy names nothing, the buffer
        // has a recorded failure, or an operation inside failed (error()). f
        // must return void.
        template <class F>
        bool batch(F&& f, std::size_t expected_growth = 0) {
            static_assert(std::is_void_v<std::invoke_result_t<F&, T&>>,
                          "batch(f): f must return void (a value made inside may point into the payload)");
            T* p = batch_enter(expected_growth);
            if (!p) [[unlikely]] return false;
            // In a transaction: the object and its blocks saved first.
            if (hooked(a)) [[unlikely]] save_value(a, *p);
#if XBUFFER_USE_CHECK
            BatchExit exit{a.ctl, detail::ThreadGate::Exit(a.ctl->core->thread_gate())};
#else
            BatchExit exit{a.ctl};
#endif
            detail::run_fail_soft([&] { f(*p); }, [&](XErrc code, const char* text) { a.fail(code, text); });
            // f wrote through a plain reference: a touch log gets the whole
            // object and every block it reaches.
            if (hooked(a)) [[unlikely]] touch_value(a, *p);
            return a.ctl->sticky == XErrc::ok;
        }

        // batch for a write of a range: f(T&, values), which changes nothing
        // when it fails (or can be repeated: a set's or map's insert). A scope
        // inside a transaction has only the storage that is there, so room for
        // the values is made before it opens. At the maximum the content is
        // laid out again and f runs once more. Both move the buffer: strings
        // and plain values are copied out first; for records that lie in the
        // buffer neither is done (the write fails with borrowed or
        // capacity_exceeded if it needs the room).
        template <class R, class F>
        bool batch_range(R& values, F&& f) {
            using E = typename T::value_type;
            const auto run = [&](auto& from) { return batch([&](T& c) { f(c, from); }); };
            const auto run_after = [&](auto&& make_room) {
                if constexpr (requires { typename outside<E>::type; }) {
                    std::vector<typename outside<E>::type> kept;
                    for (auto&& v : values) kept.push_back(copy_outside<E>(v));
                    make_room();
                    return run(kept);
                } else {
                    bool within = false;
                    for (auto&& v : values) within |= Origin(a).holds(v);
                    if (!within) make_room();
                    return run(values);
                }
            };
            // (The elements that are there may move to a larger block.)
            const auto bytes = [&] {
                const T* const now = get_ptr();
                return range_bytes<T>(values) + (now ? now->size_ * std::size_t(2) * sizeof(E) : 0u);
            };
            if (!a.live() || a.ctl->sticky != XErrc::ok) return run(values);
            XBufferCore& core = *a.ctl->core;
            if (tx_of(a) && !core.pinned() && !a.room(bytes()) ? run_after([&] { make_some_room(bytes()); }) : run(values))
                return true;
            if (!a.live() || a.ctl->sticky != XErrc::capacity_exceeded || !core.content_may_move()) return false;
            return run_after([&] {
                a.ctl->sticky = XErrc::ok;
                if (core.relayout_for_growth({0, 0, bytes()}) != XErrc::ok) (void)core.relayout_for_growth({0, 0, 0});
            });
        }

        // The whole object becomes a copy of what `other` names, in this
        // buffer or another. False (the object as it was, the error recorded)
        // when it cannot, or when `other` names nothing.
        template <class P2>
        bool copy_in(const RefBase<T, P2>& other) noexcept {
            const T* const from = other.get_ptr();
            T* const mine = get_ptr();
            if (!from || !mine) [[unlikely]] {
                a.miss();
                return false;
            }
            if (hooked(a)) [[unlikely]] save_value(a, *mine);
            bool ok = true;
            if constexpr (std::is_trivially_copyable_v<T>) {
                fixed_detail::replace_with_copy(*mine, *from);
            } else {
                // Both are found again: making room may move this buffer.
                const std::size_t bytes = deep_bytes(*from) + fixed_detail::array_bytes<T>(1);
                ok = a.run_allocating(bytes, [&](char* base) {
                    T* const to = reinterpret_cast<T*>(path.resolve(base));
                    if (const T* now = other.get_ptr(); to && now) fixed_detail::replace_with_copy(*to, *now);
                }, [&] { return a.ctl->core->relayout_for_growth({0, 0, bytes}); });
            }
            if (hooked(a)) [[unlikely]] {
                if (const T* now = get_ptr(); ok && now) touch_value(a, *now);
                else touches_lost(a);
            }
            return ok;
        }

    private:
        struct BatchExit {
            detail::XCtl* ctl;
#if XBUFFER_USE_CHECK
            // Ends batch_enter's thread hold, after the body below.
            detail::ThreadGate::Exit hold;
#endif
            ~BatchExit() { XBufferCore::pin_exit(ctl); }
        };
        // Up to `bytes` of room, less at the maximum.
        void make_some_room(std::size_t bytes) noexcept {
            XBufferCore& core = *a.ctl->core;
            const std::size_t left = core.maximum_capacity() - core.arena()->used_end;
            (void)core.make_room(static_cast<XBufferCore::size_type>(std::min(bytes, left)));
        }
        // Resolves, makes room, pins: the object, or null (nothing pinned).
        XBUFFER_DETAIL_NOINLINE T* batch_enter(std::size_t expected_growth) noexcept {
            char* const base = a.sync_write();
            if (!base || a.ctl->sticky != XErrc::ok) return nullptr;
            auto* core = a.ctl->core;
            if (!core || !path.resolve(base)) {
                a.miss();
                return nullptr;
            }
            XBUFFER_DETAIL_CHANGE(*core, "a proxy batch");
            if (expected_growth != 0 && !core->pinned() && !a.room(expected_growth)) {
                XErrc room = expected_growth > XBufferCore::MAX_PAYLOAD
                    ? XErrc::capacity_exceeded
                    : core->make_scope_room(static_cast<XBufferCore::size_type>(expected_growth));
                if (room == XErrc::capacity_exceeded && expected_growth <= XBufferCore::MAX_PAYLOAD)
                    room = core->relayout_for_growth({0, 0, expected_growth});
                if (room != XErrc::ok) {
                    a.fail(room);
                    return nullptr;
                }
                a.version = a.ctl->version;
            }
            T* p = reinterpret_cast<T*>(path.resolve(a.ctl->base));
            if (!p || !core->pin_enter()) return nullptr;
            return p;
        }
    };
} // namespace proxy_detail

namespace proxy_detail {
    // The accessor chain of a record proxy: T's accessors, then those of
    // T's bases (depth first, in declaration order), then the proxy state.
    template <class T, class Self, class Next>
    struct access_chain;
    template <class T, class Self, class Next, std::size_t I, std::size_t N>
    struct base_access_chain {
        using B = schema::base_t<T, I>;
        using rest = typename base_access_chain<T, Self, Next, I + 1, N>::type;
        using type = std::conditional_t<schema::is_described_v<B>,
                                        typename access_chain<B, Self, rest>::type, rest>;
    };
    template <class T, class Self, class Next, std::size_t N>
    struct base_access_chain<T, Self, Next, N, N> {
        using type = Next;
    };
    template <class T, class Self, class Next>
    struct access_chain {
        using type = XRecordAccess<
            T, Self, typename base_access_chain<T, Self, Next, 0, schema::base_count_v<T>>::type>;
    };

    // The object of a proxy, through its state (never a field accessor of
    // the same name).
    template <class T, class Path, Kind K>
    XBUFFER_DETAIL_INLINE const T* ptr_of(const XRef<T, Path, K>& ref) noexcept {
        return static_cast<const RefBase<T, Path>&>(ref).get_ptr();
    }

    // ---- hooked container writes (vector, set, map) -----------------------
    // A container before a hooked operation: its block's payload offset (0:
    // none) and its size.
    struct Shape {
        std::size_t block = 0;
        std::uint32_t size = 0;
    };
    template <class C>
    Shape shape_of(const C* c, const char* base) noexcept {
        using E = typename C::value_type;
        if (!c) return {};
        if (c->data_delta == 0) return {0, static_cast<std::uint32_t>(c->size_)};
        const E* items = fixed_detail::resolve_rel32_live<const E>(&c->data_delta, c->data_delta);
        return {static_cast<std::size_t>(reinterpret_cast<const char*>(items) - base), static_cast<std::uint32_t>(c->size_)};
    }
    // The elements a hooked operation rewrote: bytes [first, end) and the
    // blocks of the new ones [fresh, fresh_end). old_size and new_size stand
    // for the sizes before and after; an `end` of new_size means the larger.
    struct Rewritten {
        static constexpr std::uint32_t old_size = ~std::uint32_t(0) - 1u;
        static constexpr std::uint32_t new_size = ~std::uint32_t(0);
        std::uint32_t first, end, fresh, fresh_end;

        // Added at the end.
        static Rewritten appended() noexcept { return {old_size, new_size, old_size, new_size}; }
        // One inserted at i, the rest shifted up.
        static Rewritten inserted(std::uint32_t i) noexcept { return {i, new_size, i, i + 1u}; }
        // From i on removed or shifted down.
        static Rewritten removed(std::uint32_t i) noexcept { return {i, new_size, 0, 0}; }
        // Element i written in place.
        static Rewritten assigned(std::uint32_t i) noexcept { return {i, i + 1u, i, i + 1u}; }
        // Every element.
        static Rewritten all() noexcept { return {0, new_size, 0, new_size}; }
        // No element (the head only, and the block if it moved).
        static Rewritten none() noexcept { return {new_size, new_size, 0, 0}; }
    };
    // After a hooked operation: the head, the rewritten elements and the
    // blocks of the new ones; every element when they moved to another
    // block (and every block they reach when moving them may allocate).
    template <class C, class P>
    XBUFFER_DETAIL_NOINLINE void touch_elements(Anchor a, P path, Shape was, Rewritten r) noexcept {
        using E = typename C::value_type;
        if (!touching(a)) return;
        char* const base = a.sync();
        const C* c = base ? reinterpret_cast<const C*>(path.resolve(base)) : nullptr;
        if (!c) return;
        touch(a, c, sizeof(C));
        if (c->data_delta == 0) return;
        const E* const items = fixed_detail::resolve_rel32_live<const E>(&c->data_delta, c->data_delta);
        const std::uint32_t n = static_cast<std::uint32_t>(c->size_);
        const auto at = [&](std::uint32_t i, std::uint32_t larger) noexcept {
            return i == Rewritten::old_size ? was.size : i == Rewritten::new_size ? larger : i;
        };
        const bool moved = static_cast<std::size_t>(reinterpret_cast<const char*>(items) - base) != was.block;
        std::uint32_t first = moved ? 0u : at(r.first, n);
        std::uint32_t end = moved ? n : at(r.end, std::max(was.size, n));
        if (end > c->capacity_) end = static_cast<std::uint32_t>(c->capacity_);
        if (end > first) touch(a, items + first, std::size_t(end - first) * sizeof(E));
        if constexpr (!std::is_trivially_copyable_v<E>) {
            std::uint32_t fresh = at(r.fresh, n), fresh_end = at(r.fresh_end, n);
            if constexpr (!fixed_detail::can_relocate_without_allocation<E>()) {
                fresh = first;  // moved elements were copied: new blocks
                fresh_end = n;
            }
            for (std::uint32_t i = fresh; i < fresh_end && i < n; ++i) touch_reached(a, items[i]);
        }
    }
    // Before a hooked container write inside a transaction: the head and
    // elements [first, end) of the current block (end at most the
    // capacity). An operation that may regrow saves from element 0: the
    // move empties the old block, and a block grown in place at the
    // payload's end writes past the old size.
    // Compiled once: `head` is the container's XVectorCore, whose three words
    // are the same for every element type.
    XBUFFER_DETAIL_NOINLINE inline void save_head_tx(const detail::XCtl* ctl, const void* head, std::size_t elem_bytes,
                                                     std::size_t first, std::size_t end, bool regrow) noexcept {
        detail::TxLog* const tx = ctl->core->tx_log();
        if (!tx) return;
        char* const base = ctl->base;
        const auto at = [base](const void* p) noexcept {  // payload offset
            return reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(base);
        };
        struct Head {
            std::int32_t data_delta;
            std::uint32_t size, capacity;
        } h;
        std::memcpy(&h, head, sizeof(h));
        tx->save(base, at(head), sizeof(h));
        if (h.data_delta == 0) return;
        if (regrow) {
            first = 0;
            end = (std::max)(end, std::size_t(h.size));
        }
        end = (std::min)(end, std::size_t(h.capacity));
        if (end > first)
            tx->save(base, at(static_cast<const char*>(head) + h.data_delta) + first * elem_bytes, (end - first) * elem_bytes);
    }
    template <class C>
    XBUFFER_DETAIL_INLINE void save_elements_tx(const Anchor& a, const C* c, std::size_t first, std::size_t end,
                                                bool regrow) noexcept {
        using E = typename C::value_type;
        using Head = XVectorCore<E>;
        static_assert(sizeof(C) == 12 && sizeof(Head) == 12 && offsetof(Head, data_delta) == 0 &&
                      offsetof(Head, size_) == 4 && offsetof(Head, capacity_) == 8);
        if (c) save_head_tx(a.ctl, static_cast<const Head*>(c), sizeof(E), first, end, regrow);
    }
    template <class C>
    XBUFFER_DETAIL_INLINE void save_elements(const Anchor& a, const C* c, std::size_t first, std::size_t end,
                                             bool regrow) noexcept {
        if (a.ctl->hooks & detail::XCtl::hook_tx) [[unlikely]] save_elements_tx(a, c, first, end, regrow);
    }
    // Before elements [first, last) are removed inside a transaction: the
    // elements from first on, and every block the removed ones reach. An
    // element that is destroyed destroys what its containers hold, which
    // empties the string and container heads in those blocks before the
    // allocator saves and frees them. (A string's block holds no heads.)
    template <class C>
    XBUFFER_DETAIL_NOINLINE void save_removed_tx(Anchor a, const C* c, std::size_t first, std::size_t last) noexcept {
        using E = typename C::value_type;
        save_elements_tx(a.copy(), c, first, c->size_, false);
        if constexpr (!std::is_trivially_copyable_v<E> && !std::is_base_of_v<XString, E>) {
            if (first >= last) return;
            const E* const items = fixed_detail::resolve_rel32_live<const E>(&c->data_delta, c->data_delta);
            for (std::size_t i = first; i < last; ++i) detail::tx_save_reached(*a.ctl->core, items[i]);
        }
    }
    template <class C>
    XBUFFER_DETAIL_INLINE void save_removed(const Anchor& a, const C* c, std::size_t first, std::size_t last) noexcept {
        if (a.ctl->hooks & detail::XCtl::hook_tx) [[unlikely]] save_removed_tx(a.copy(), c, first, last);
    }
} // namespace proxy_detail

namespace proxy_detail {
    // X is a proxy of a T, whatever its path.
    template <class T, class X> inline constexpr bool names_a = false;
    template <class T, class P, Kind K> inline constexpr bool names_a<T, XRef<T, P, K>> = true;

    // A range that vector C copies as one block of bytes.
    template <class C, class R>
    concept one_block = kind_of<C>() == Kind::vector && std::is_trivially_copyable_v<typename C::value_type> &&
                        std::is_convertible_v<R, std::span<const typename C::value_type>>;

    template <class C>
    auto copy_out(const C* c) {
        std::vector<typename outside<typename C::value_type>::type> out;
        if (!c) return out;
        out.reserve(c->size());
        for (const auto& e : *c) {
            if constexpr (requires { typename C::mapped_type; }) out.emplace_back(e.first, e.second);
            else out.emplace_back(e);
        }
        return out;
    }
} // namespace proxy_detail

// A copy of a proxy names the same object. `=` writes the data, never the
// proxy: `u.items()[0] = u.items()[1]` copies the element. rebind(other) makes a
// named proxy name another object.
#define XBUFFER_PROXY_REBIND                                                                               \
    XRef(const XRef&) = default;                                                                           \
    XRef(XRef&&) = default;                                                                                \
    XRef& rebind(XRef other) noexcept {                                                                    \
        std::destroy_at(this);                                                                             \
        return *std::construct_at(this, std::move(other));                                                 \
    }
// Everything but scalars and strings: set(other) is `=` with a result. On a
// named proxy `=` used to name the other object; it still does, with a warning,
// until 3.0.
#define XBUFFER_PROXY_ASSIGN                                                                               \
    XBUFFER_PROXY_REBIND                                                                                   \
    [[deprecated("makes the proxy name another object: write a.rebind(b), or a.set(b) to copy the data")]] \
    XRef& operator=(const XRef& other) & noexcept { return rebind(other); }                                \
    XRef&& operator=(const XRef& other) && { (void)set(other); return std::move(*this); }                  \
    template <class P2>                                                                                    \
    XRef&& operator=(const XRef<T, P2>& other) && { (void)set(other); return std::move(*this); }           \
    template <class P2>                                                                                    \
    bool set(const XRef<T, P2>& other) { return Base::copy_in(other); }
// The containers also take a whole range or a braced list, give a copy as a
// std::vector (strings as std::string, map entries as std::pair), and erase by
// predicate (erase_if(proxy, f) works too).
#define XBUFFER_PROXY_RANGES                                                                               \
    template <class R>                                                                                     \
        requires (std::ranges::forward_range<R> && requires(T& c, R&& r) { c = std::forward<R>(r); })      \
    bool assign(R&& values) {                                                                              \
        if constexpr (proxy_detail::one_block<T, R>)                                                       \
            return assign(std::span<const typename T::value_type>(values));                                \
        else return Base::batch_range(values, [](T& c, auto& v) { c = v; });                               \
    }                                                                                                      \
    template <class R>                                                                                     \
        requires (std::ranges::forward_range<R> && requires(T& c, R&& r) { c = std::forward<R>(r); })      \
    XRef& operator=(R&& values) {                                                                          \
        (void)assign(std::forward<R>(values));                                                             \
        return *this;                                                                                      \
    }                                                                                                      \
    XRef& operator=(std::initializer_list<fixed_detail::listed_t<typename T::value_type>> values) {        \
        (void)assign(values);                                                                              \
        return *this;                                                                                      \
    }                                                                                                      \
    auto copy() const requires requires { typename proxy_detail::outside<typename T::value_type>::type; } { \
        return proxy_detail::copy_out(Base::get_ptr());                                                    \
    }                                                                                                      \
    template <class Predicate>                                                                             \
        requires requires(T& c, Predicate& p) { c.stable_erase_if(p); }                                    \
    std::uint32_t stable_erase_if(Predicate predicate) {                                                   \
        std::uint32_t erased = 0;                                                                          \
        (void)Base::batch([&](T& c) { erased = c.stable_erase_if(predicate); });                           \
        return erased;                                                                                     \
    }

// ---- scalars, enums and other trivially copyable values ---------------------
template <class T, class Path>
class XRef<T, Path, proxy_detail::Kind::value> : public proxy_detail::RefBase<T, Path> {
    using Base = proxy_detail::RefBase<T, Path>;
    static_assert(!std::is_class_v<T> || std::is_trivially_copyable_v<T>,
        "XRef<T>: T is a struct with library containers (XString, XVector, ...) but no field "
        "list: add XBUFFER_RECORD(T, members...) at global scope after its definition");
    static_assert(std::is_class_v<T> || std::is_trivially_copyable_v<T>,
        "XRef: a value proxy needs a trivially copyable type");

public:
    using value_type = T;
    using Base::Base;
    XBUFFER_PROXY_REBIND

    // Read: the value, or T{} when the proxy names nothing.
    XBUFFER_DETAIL_INLINE T get() const noexcept {
        if (const T* p = Base::get_ptr()) [[likely]] return *p;
        return T{};
    }
    XBUFFER_DETAIL_INLINE operator T() const noexcept { return get(); }

    // Write: false (and out_of_range / stale recorded) when the proxy
    // names nothing.
    XBUFFER_DETAIL_INLINE bool set(const T& value) noexcept {
        if (T* p = Base::write_ptr()) [[likely]] {
            *p = value;
            return true;
        }
        return Base::a.take(set_other(Base::a.copy(), Base::path.copy(), value));
    }
    XBUFFER_DETAIL_INLINE XRef& operator=(const T& value) noexcept {
        set(value);
        return *this;
    }
    // Assignment between proxies copies the value (reference semantics).
    XBUFFER_DETAIL_INLINE XRef& operator=(const XRef& other) noexcept {
        set(other.get());
        return *this;
    }
    template <class F>
    XBUFFER_DETAIL_INLINE bool update(F&& f) noexcept {
        if (T* p = Base::write_ptr()) [[likely]] {
            f(*p);
            return true;
        }
        return Base::a.take(update_other(Base::a.copy(), Base::path.copy(), f));
    }
#define XBUFFER_PROXY_COMPOUND(op)                                             \
    template <class U>                                                         \
    XBUFFER_DETAIL_INLINE XRef& operator op(const U& rhs) noexcept {            \
        update([&](T& v) { v op rhs; });                                       \
        return *this;                                                          \
    }
    XBUFFER_PROXY_COMPOUND(+=)
    XBUFFER_PROXY_COMPOUND(-=)
    XBUFFER_PROXY_COMPOUND(*=)
    XBUFFER_PROXY_COMPOUND(/=)
    XBUFFER_PROXY_COMPOUND(|=)
    XBUFFER_PROXY_COMPOUND(&=)
    XBUFFER_PROXY_COMPOUND(^=)
#undef XBUFFER_PROXY_COMPOUND
    XBUFFER_DETAIL_INLINE XRef& operator++() noexcept { update([](T& v) { ++v; }); return *this; }
    XBUFFER_DETAIL_INLINE XRef& operator--() noexcept { update([](T& v) { --v; }); return *this; }
    XBUFFER_DETAIL_INLINE T operator++(int) noexcept { const T was = get(); ++*this; return was; }
    XBUFFER_DETAIL_INLINE T operator--(int) noexcept { const T was = get(); --*this; return was; }

private:
    XBUFFER_DETAIL_INLINE void miss() const noexcept { Base::a.miss(); }
    using Wrote = proxy_detail::Anchor::Wrote;
    // A write off its plain path: the payload moved (resync), a hook is
    // on, or the proxy names nothing (miss recorded).
    static XBUFFER_DETAIL_NOINLINE Wrote set_other(proxy_detail::Anchor a, Path path,
                                                   proxy_detail::arg_t<T> value) noexcept {
        T* const p = a.template at<T>(path);
        if (!p) [[unlikely]] {
            a.miss();
            return {a.version, false};
        }
        if (proxy_detail::hooked(a)) return {a.version, proxy_detail::hooked_store_in<T>(a, p, value)};
        *p = value;
        return {a.version, true};
    }
    template <class F>
    static XBUFFER_DETAIL_NOINLINE Wrote update_other(proxy_detail::Anchor a, Path path, F& f) noexcept {
        T* const p = a.template at<T>(path);
        if (!p) [[unlikely]] {
            a.miss();
            return {a.version, false};
        }
        if (proxy_detail::hooked(a)) return {a.version, proxy_detail::hooked_update_in(a, p, f)};
        f(*p);
        return {a.version, true};
    }
};

// ---- records: members by member pointer or by name ------------------------
// With a field list each field has an accessor: u.hp() is
// u.field<&Unit::hp>(). The proxy's own functions (get, set, field, member,
// valid, error) keep their meaning; a field named like one is reached with
// field<&T::m>().
template <class T, class Path>
class XRef<T, Path, proxy_detail::Kind::record>
    : public proxy_detail::access_chain<T, XRef<T, Path, proxy_detail::Kind::record>,
                                        proxy_detail::RefBase<T, Path>>::type {
    using Base = proxy_detail::RefBase<T, Path>;
    using Chain = typename proxy_detail::access_chain<T, XRef, Base>::type;

public:
    using value_type = T;
    using Chain::Chain;
    XRef() noexcept = default;
    XBUFFER_PROXY_ASSIGN
    using Base::valid;
    using Base::error;

    // The member `MP` of this record: buf.ref<Unit>().field<&Unit::hp>() = 5.
    template <auto MP>
    XBUFFER_DETAIL_INLINE auto field() const noexcept {
        using Traits = proxy_detail::member_traits<decltype(MP)>;
        static_assert(std::is_base_of_v<typename Traits::class_type, T>, "field<MP>: not a member of this record");
        using M = typename Traits::type;
        // As a member of T: a member of a base sits at the base's offset.
        return Base::template member_at<M>(proxy_detail::member_offset(static_cast<M T::*>(MP)));
    }
    // Member I of the schema (declaration order).
    template <std::size_t I>
    XBUFFER_DETAIL_INLINE auto member() const noexcept {
        using F = schema::member_t<T, I>;
        return Base::template member_at<typename F::type>(static_cast<std::uint32_t>(F::offset));
    }

    // A whole record of plain values: u.pos() = Pos{1, 2}.
    XRef& operator=(const T& value) noexcept requires std::is_trivially_copyable_v<T> {
        (void)set(value);
        return *this;
    }
    // A record with strings or containers has them in a buffer only. GCC and
    // Clang quote the deleted line in their error.
    template <std::same_as<T> R> requires (!std::is_trivially_copyable_v<R>)
    XRef& operator=(const R&) = delete;  // a record with strings or containers lives in a buffer: write its fields (u.name() = "x"), or build it in an XBuffer and copy it with u.set(other.root())
    // A copy of a record of plain values.
    T get() const noexcept requires std::is_trivially_copyable_v<T> {
        if (const T* p = Base::get_ptr()) return *p;
        return T{};
    }
    bool set(const T& value) noexcept requires std::is_trivially_copyable_v<T> {
        if (T* p = Base::get_ptr()) {
            if (proxy_detail::hooked(Base::a)) [[unlikely]] return proxy_detail::hooked_store(Base::a.copy(), p, value);
            *p = value;
            return true;
        }
        Base::a.miss();
        return false;
    }
};

// ---- XOptional ----------------------------------------------------------------
// has_value() and `if (proxy)` read the state; value() is the value's proxy (T{}
// when absent) and never changes the state. emplace() makes it present with T{}
// and returns the value proxy; emplace(v), set(v) and `= v` assign through it
// (`v` may be part of the old value) and then make it present: a write that
// fails leaves the value and the state as they were.
// The optional proxy never allocates (the value proxy does, handling moves as
// usual). A proxy naming nothing reports has_value() == false and its writes
// record the miss.
template <class T, class Path>
class XRef<T, Path, proxy_detail::Kind::optional> : public proxy_detail::RefBase<T, Path> {
    using Base = proxy_detail::RefBase<T, Path>;
    using V = typename T::value_type;
    // offsetof(XOptional<V>, value_): the head is alignof(V) bytes.
    static constexpr std::uint32_t value_offset = static_cast<std::uint32_t>(alignof(V));

    template <class R, class U>
    static bool assign_value(R& value, U&& u) noexcept {
        if constexpr (requires { { value.set(std::forward<U>(u)) } -> std::same_as<bool>; }) {
            return value.set(std::forward<U>(u));
        } else if constexpr (requires { { value.assign(std::forward<U>(u)) } -> std::same_as<bool>; }) {
            return value.assign(std::forward<U>(u));
        } else {
            static_assert(sizeof(U) == 0,
                "XRef<XOptional<T>>: this value cannot be assigned in one step; call emplace() and "
                "write through the returned value proxy");
            return false;
        }
    }

public:
    using value_type = T;
    using value_ref = XRef<std::conditional_t<std::is_const_v<T>, const V, V>, proxy_detail::PresentPath<Path, T>>;
    using Base::Base;
    XBUFFER_PROXY_ASSIGN

    bool has_value() const noexcept {
        const T* p = Base::get_ptr();
        return p && p->has_value();
    }
    // The state, not whether the proxy names an object (that is valid()).
    explicit operator bool() const noexcept { return has_value(); }
    // The value; never changes the state. While absent (checked on each
    // access) it reads T{}, and a write records out_of_range.
    XBUFFER_DETAIL_INLINE value_ref value() const noexcept {
        return value_ref(Base::a, {Base::path, value_offset});
    }
    // Present with a fresh T{}: the value's proxy.
    value_ref emplace() noexcept {
        if (T* p = Base::get_ptr()) [[likely]] {
            const bool hooked = proxy_detail::hooked(Base::a);
            if (hooked) [[unlikely]] proxy_detail::save_value(Base::a, *p);
            p->emplace();
            if (hooked) [[unlikely]] proxy_detail::touch(Base::a, p, sizeof(T));
        } else {
            Base::a.miss();
        }
        return value();
    }
    template <class U>
        requires(!proxy_detail::names_a<T, std::remove_cvref_t<U>>)
    value_ref emplace(U&& u) noexcept {
        (void)set(std::forward<U>(u));
        return value();
    }
    // emplace(u): false (no effect, error recorded) when the proxy names
    // nothing or the value cannot be written.
    template <class U>
        requires(!proxy_detail::names_a<T, std::remove_cvref_t<U>>)
    bool set(U&& u) noexcept {
        if (!Base::get_ptr()) [[unlikely]] {
            Base::a.miss();
            return false;
        }
        auto v = Base::template member_at<V>(value_offset);   // written before it is present
        if (!assign_value(v, std::forward<U>(u))) return false;
        Base::a.version = v.a.version;   // the value's write may have moved the buffer
        T* const p = Base::get_ptr();
        if (!p) [[unlikely]] return false;
        const bool hooked = proxy_detail::hooked(Base::a);   // the value's write recorded only the value
        if (hooked) [[unlikely]] proxy_detail::save(Base::a, p, value_offset);
        p->head_[0] = std::remove_reference_t<decltype(p->head_[0])>::present;
        if (hooked) [[unlikely]] proxy_detail::touch(Base::a, p, value_offset);
        return true;
    }
    template <class U>
        requires(!proxy_detail::names_a<T, std::remove_cvref_t<U>>)
    XRef& operator=(U&& u) noexcept {
        (void)set(std::forward<U>(u));
        return *this;
    }
    XRef& operator=(std::nullopt_t) noexcept {
        reset();
        return *this;
    }
    // o()->name() is o().value().name().
    struct Arrow {
        value_ref ref;
        value_ref* operator->() noexcept { return &ref; }
    };
    Arrow operator->() const noexcept { return {value()}; }
    value_ref operator*() const noexcept { return value(); }
    // Absent, the value a fresh T{} (a container frees its block).
    void reset() noexcept {
        if (T* p = Base::get_ptr()) [[likely]] {
            const bool hooked = proxy_detail::hooked(Base::a);
            if (hooked) [[unlikely]] proxy_detail::save_value(Base::a, *p);
            p->reset();
            if (hooked) [[unlikely]] proxy_detail::touch(Base::a, p, sizeof(T));
        } else {
            Base::a.miss();
        }
    }
};

// ---- XVariant -----------------------------------------------------------------
// index(), empty() and holds<A>() read the index; get<A>() is the proxy of A: it
// names nothing while A is not held. emplace<A>() holds A{args...} and returns its
// proxy; reset() empties. An XVariant owns no block, so none of these allocates
// or moves the buffer.
template <class T, class Path>
class XRef<T, Path, proxy_detail::Kind::variant> : public proxy_detail::RefBase<T, Path> {
    using Base = proxy_detail::RefBase<T, Path>;

public:
    using value_type = T;
    template <class A>
    using alternative_ref = XRef<A, proxy_detail::HeldPath<Path, T, A>>;
    using Base::Base;
    XBUFFER_PROXY_ASSIGN

    // 0 when empty or when the proxy names nothing.
    std::uint8_t index() const noexcept {
        const T* p = Base::get_ptr();
        return p ? p->index() : std::uint8_t{0};
    }
    bool empty() const noexcept { return index() == 0; }
    template <class A>
    bool holds() const noexcept {
        const T* p = Base::get_ptr();
        return p && p->template holds<A>();
    }
    // The alternative A. While A is not held (checked on each access) it
    // names nothing: reads give A{}'s values, a write records out_of_range.
    template <class A>
    alternative_ref<A> get() const noexcept {
        return alternative_ref<A>(Base::a, {Base::path, 0});
    }
    // Holds A{args...}: its proxy (the miss is recorded when this proxy names
    // nothing).
    template <class A, class... Args>
    alternative_ref<A> emplace(Args&&... args) noexcept {
        if (T* p = Base::get_ptr()) [[likely]] {
            const bool hooked = proxy_detail::hooked(Base::a);
            if (hooked) [[unlikely]] proxy_detail::save(Base::a, p, sizeof(T));
            p->template emplace<A>(std::forward<Args>(args)...);
            if (hooked) [[unlikely]] proxy_detail::touch(Base::a, p, sizeof(T));
        } else {
            Base::a.miss();
        }
        return get<A>();
    }
    // Empty: every byte 0.
    void reset() noexcept {
        if (T* p = Base::get_ptr()) [[likely]] {
            const bool hooked = proxy_detail::hooked(Base::a);
            if (hooked) [[unlikely]] proxy_detail::save(Base::a, p, sizeof(T));
            p->reset();
            if (hooked) [[unlikely]] proxy_detail::touch(Base::a, p, sizeof(T));
        } else {
            Base::a.miss();
        }
    }
};

// ---- XString -----------------------------------------------------------------
namespace proxy_detail {
    // A live, unhooked head needs a first block (8-aligned, at most
    // small_block_max). Without room for it at the tail nothing is taken from
    // a free block either: the write goes through the same growth/relayout
    // preflight as a transactional or tracked one (block_growth_bytes), so
    // both leave the same image.
    XBUFFER_DETAIL_NOINLINE inline void* first_block_slow(XBufferCore& owner, std::uint32_t bytes) noexcept {
        return owner.has_room(bytes) ? owner.try_allocate_small(bytes) : nullptr;
    }
    XBUFFER_DETAIL_INLINE void* first_block(const Anchor& a, std::uint32_t bytes) noexcept {
        if (a.ctl->sticky != XErrc::ok) return nullptr;
        auto& owner = *a.ctl->core;
        if (void* fresh = owner.try_bump_first<false>(bytes)) return fresh;
        return first_block_slow(owner, bytes);
    }

    XBUFFER_DETAIL_INLINE bool try_first_chars(const Anchor& a, XString& s,
                                              std::string_view value) noexcept {
        const auto n = static_cast<std::uint32_t>(value.size());
        void* raw = first_block(a, fixed_detail::block_bytes_of(n + 1u));
        if (!raw) return false;
        fixed_detail::publish_first_chars(s, raw, value.data(), n, n);
        return true;
    }
} // namespace proxy_detail

template <class T, class Path>
class XRef<T, Path, proxy_detail::Kind::string> : public proxy_detail::RefBase<T, Path> {
    using Base = proxy_detail::RefBase<T, Path>;

public:
    using value_type = T;
    using Base::Base;
    XBUFFER_PROXY_REBIND

    std::uint32_t size() const noexcept {
        const T* p = Base::get_ptr();
        return p ? static_cast<std::uint32_t>(p->size()) : 0u;
    }
    bool empty() const noexcept { return size() == 0; }
    // A copy of the characters (a view would dangle when the buffer moves).
    std::string copy() const {
        const T* p = Base::get_ptr();
        return p ? std::string(p->view()) : std::string();
    }
    std::string str() const { return copy(); }
    operator std::string() const { return copy(); }
    friend std::ostream& operator<<(std::ostream& out, const XRef& s) {
        return s.with_view([&](std::string_view chars) -> std::ostream& { return out << chars; });
    }
    // Calls f(std::string_view) with the characters; the view is valid only
    // during the call.
    template <class F>
    decltype(auto) with_view(F&& f) const {
        const T* p = Base::get_ptr();
        return f(p ? p->view() : std::string_view());
    }
    bool operator==(std::string_view rhs) const noexcept {
        const T* p = Base::get_ptr();
        return p ? p->view() == rhs : rhs.empty();
    }

    // Assign: in place when it fits or the committed payload has the room
    // (so the assignment can neither fail nor move the payload), else make
    // room (the buffer may move) and assign. False (no effect, error
    // recorded) when it cannot be done. Builds with and without exceptions
    // take the same path: nothing is thrown and caught inside the library.
    XBUFFER_DETAIL_INLINE bool assign(std::string_view value) noexcept {
        if (T* p = Base::write_ptr()) [[likely]] {
            if (p->try_assign_in_place(value)) return true;
            if (value.size() > T::inline_max && value.size() < XBufferCore::small_block_max &&
                (p->is_inline() || p->data_delta == 0) && proxy_detail::try_first_chars(Base::a, *p, value)) return true;
            if (value.empty() || Base::a.room(value.size() + 8u)) [[likely]] {
                p->assign(value);
                return true;
            }
        }
        const Done done = write_other(Base::a.copy(), Base::path.copy(), value, false);
        Base::a.version = done.version;
        return done.ok;
    }
    XBUFFER_DETAIL_INLINE XRef& operator=(std::string_view value) noexcept {
        assign(value);
        return *this;
    }
    XBUFFER_DETAIL_INLINE XRef& operator=(const char* value) noexcept {
        assign(std::string_view(value));
        return *this;
    }
    XBUFFER_DETAIL_INLINE XRef& operator=(const std::string& value) noexcept {
        assign(std::string_view(value));
        return *this;
    }
    XBUFFER_DETAIL_INLINE XRef& operator=(const T& value) noexcept {
        assign(value.view());
        return *this;
    }
    // (The source may be in this buffer: assign() finds it again when the
    // buffer moves.)
    template <class U, class P2> requires std::is_same_v<std::remove_const_t<U>, T>
    XRef& operator=(const XRef<U, P2>& other) noexcept {
        other.with_view([this](std::string_view value) { assign(value); });
        return *this;
    }
    XRef& operator=(const XRef& other) noexcept {
        other.with_view([this](std::string_view value) { assign(value); });
        return *this;
    }
    XBUFFER_DETAIL_INLINE bool append(std::string_view value) noexcept {
        if (T* p = Base::write_ptr()) [[likely]] {
            if (p->try_append_in_place(value) || value.empty()) [[likely]] return true;
        }
        const Done done = write_other(Base::a.copy(), Base::path.copy(), value, true);
        Base::a.version = done.version;
        return done.ok;
    }
    XRef& operator+=(std::string_view value) noexcept {
        append(value);
        return *this;
    }
    void clear() noexcept {
        T* const p = Base::get_ptr();
        if (!p) [[unlikely]] return Base::a.miss();
        if (proxy_detail::hooked(Base::a)) [[unlikely]] {
            const Chars was = chars_of(*p, Base::a.ctl->base);
            // (The terminator, or every character where clear zeroes them.)
            save_chars(Base::a, *p, 0, detail::scrub_erased ? std::size_t(was.size) + 1u : 1u);
            p->clear();
            touch_written(Base::a.copy(), Base::path.copy(), was, 0);
            return;
        }
        p->clear();
    }

private:
    template <typename> friend class XBuffer;
    static XBUFFER_DETAIL_INLINE bool fits(const T& s, std::size_t n) noexcept {
        return n <= (s.is_inline() || s.data_delta == 0 ? std::size_t(XString::inline_max)
                                                         : std::size_t(s.capacity()));
    }
    // The capacity append() grows to for n characters.
    static XBUFFER_DETAIL_INLINE std::size_t append_capacity(const T& s, std::size_t n) noexcept {
        return (std::max)(n, 2u * std::size_t(s.capacity()));
    }
    // One zero and at most seven alignment bytes. Keep the tail check off
    // the fast path when a whole fresh block fits.
    static XBUFFER_DETAIL_INLINE std::size_t append_bytes(const T& s, std::size_t n) noexcept {
        return append_capacity(s, n) + 8u;
    }
    // A view into this payload is rebased, by its offset, when the payload
    // moves (a relayout keeps no offset: write_allocating).
    struct Source {
        std::string_view view;
        std::uintptr_t offset = 0;
        bool inside = false;
    };
    static Source locate(const proxy_detail::Anchor& a, std::string_view value) noexcept {
        Source s{value};
        auto* core = a.ctl->core;
        if (!core || value.empty()) return s;
        const auto base = reinterpret_cast<std::uintptr_t>(a.ctl->base);
        const auto at = reinterpret_cast<std::uintptr_t>(value.data());
        if (at >= base && at - base < core->raw_size()) {
            s.inside = true;
            s.offset = at - base;
        }
        return s;
    }
    static std::string_view rebase(const Source& s, char* base) noexcept {
        return s.inside ? std::string_view(base + s.offset, s.view.size()) : s.view;
    }
    struct Done {
        std::uint64_t version;
        bool ok;
    };
    // A plain write can miss on version, path or capacity. Recheck hooks
    // after resync. An in-place overwrite remains legal with a sticky error.
    static XBUFFER_DETAIL_NOINLINE Done write_other(proxy_detail::Anchor a, Path path, std::string_view value,
                                                     bool at_end) noexcept {
        T* const p = a.template at<T>(path);
        if (!p) {
            a.miss();
            return {a.version, false};
        }
        if (proxy_detail::hooked(a)) return write_hooked(a, path, value, at_end);
        // The first characters, as assign() writes them (from this length on
        // append() too takes a block of exactly the characters).
        if (at_end && p->empty() && value.size() >= 2u * T::inline_max && value.size() < XBufferCore::small_block_max &&
            (p->is_inline() || p->data_delta == 0) && proxy_detail::try_first_chars(a, *p, value)) return {a.version, true};
        return write_now(a, path, *p, value, at_end);
    }
    // assign, or append (`at_end`), to the current string s.
    static XBUFFER_DETAIL_INLINE Done write_now(const proxy_detail::Anchor& a, const Path& path, T& s,
                                                std::string_view value, bool at_end) noexcept {
        const std::size_t n = at_end ? std::size_t(s.size()) + value.size() : value.size();
        if (!fits(s, n) && !a.room(at_end ? append_bytes(s, n) : n + 8u))
            return at_end ? append_slow(a.copy(), path.copy(), value) : assign_slow(a.copy(), path.copy(), value);
        if (at_end) s.append(value);
        else s.assign(value);
        return {a.version, true};
    }
    static XBUFFER_DETAIL_NOINLINE Done assign_slow(proxy_detail::Anchor a, Path path, std::string_view value) noexcept {
        char* const base0 = a.sync_write();
        if (!base0) return {a.version, false};
        T* now = reinterpret_cast<T*>(path.resolve(base0));
        if (!now) {
            a.miss();
            return {a.version, false};
        }
        const auto bytes = fixed_detail::growth_bytes(*a.ctl->core, *now, value.size());
        if (a.room(bytes)) {
            now->assign(value);
            return {a.version, true};
        }
        return write_allocating(a, path, bytes, value.size(), value, [](T& s, std::string_view text) { s.assign(text); });
    }
    // Where the characters were before a hooked write: the payload offset
    // of the heap block (0: inline or none) and the size.
    struct Chars {
        std::size_t block;
        std::uint32_t size;
    };
    static Chars chars_of(const T& s, const char* base) noexcept {
        if (s.is_inline() || s.data_delta == 0) return {0, s.size()};
        return {static_cast<std::size_t>(s.data() - base), s.size()};
    }
    // After a hooked write: the head, and the characters from `from` to the
    // longer of the old and new terminators; the whole block when the
    // string got a new one.
    static void touch_written(proxy_detail::Anchor a, const Path& path, const Chars& was, std::uint32_t from) noexcept {
        char* const base = a.sync();
        const T* p = base ? reinterpret_cast<const T*>(path.resolve(base)) : nullptr;
        if (!p) return;
        proxy_detail::touch(a, p, sizeof(T));
        if (p->is_inline() || p->data_delta == 0) return;
        const char* const chars = p->data();
        if (static_cast<std::size_t>(chars - base) != was.block) {
            proxy_detail::touch(a, chars, fixed_detail::block_bytes_of(p->capacity() + 1u));
            return;
        }
        const std::uint32_t end = std::max(was.size, p->size()) + 1u;
        if (end > from) proxy_detail::touch(a, chars + from, end - from);
    }
    // Before a hooked write inside a transaction: the head, and characters
    // [from, end) of the current block (a block grown in place at the
    // payload's end writes past its old capacity).
    static XBUFFER_DETAIL_INLINE void save_chars(const proxy_detail::Anchor& a, const T& s, std::size_t from,
                                                 std::size_t end) noexcept {
        if (a.ctl->hooks & detail::XCtl::hook_tx) [[unlikely]] save_chars_tx(a.copy(), s, from, end);
    }
    static XBUFFER_DETAIL_NOINLINE void save_chars_tx(proxy_detail::Anchor a, const T& s, std::size_t from,
                                                      std::size_t end) noexcept {
        proxy_detail::save_in_tx(a.ctl, &s, sizeof(T));
        if (!s.is_inline() && s.data_delta != 0 && end > from) proxy_detail::save_in_tx(a.ctl, s.data() + from, end - from);
    }
    // assign, or append (`at_end`), when hooked: written as above, then
    // touched for a touch log; inside a transaction (a path of its own)
    // saved first, and the commit touches.
    static XBUFFER_DETAIL_NOINLINE Done write_hooked(proxy_detail::Anchor a, Path path, std::string_view value,
                                                      bool at_end) noexcept {
        if (a.ctl->hooks & detail::XCtl::hook_tx) [[unlikely]] return write_tx(a, path, value, at_end);
        return write_with<false>(a, path, value, at_end);
    }
    static XBUFFER_DETAIL_NOINLINE Done write_tx(proxy_detail::Anchor a, Path path, std::string_view value,
                                                  bool at_end) noexcept {
        return write_with<true>(a, path, value, at_end);
    }
    template <bool Tx>
    static XBUFFER_DETAIL_INLINE Done write_with(proxy_detail::Anchor& a, const Path& path, std::string_view value,
                                                 bool at_end) noexcept {
        char* const base0 = a.sync_write();
        T* const p = base0 ? reinterpret_cast<T*>(path.resolve(base0)) : nullptr;
        if (!p) {
            if (base0) a.miss();
            return {a.version, false};
        }
        const Chars was = chars_of(*p, base0);
        if constexpr (Tx) {
            const std::size_t n = at_end ? std::size_t(was.size) + value.size() : value.size();
            save_chars_tx(a.copy(), *p, at_end ? was.size : 0u, (std::max)(std::size_t(was.size), n) + 1u);
        }
        const Done done = write_now(a, path, *p, value, at_end);
        a.version = done.version;
        if constexpr (!Tx)
            if (done.ok) touch_written(a, path, was, at_end ? was.size : 0u);
        return done;
    }
    static XBUFFER_DETAIL_NOINLINE Done append_slow(proxy_detail::Anchor a, Path path, std::string_view value) noexcept {
        char* const base0 = a.sync_write();
        if (!base0) return {a.version, false};
        T* now = reinterpret_cast<T*>(path.resolve(base0));
        if (!now) {
            a.miss();
            return {a.version, false};
        }
        const std::size_t total = std::size_t(now->size()) + value.size();
        auto& owner = *a.ctl->core;
        const auto bytes = fixed_detail::growth_bytes(owner, *now, append_capacity(*now, total));
        if (a.room(bytes)) {
            now->append(value);
            return {a.version, true};
        }
        return write_allocating(a, path, bytes, total, value, [](T& s, std::string_view text) { s.append(text); });
    }
    // write(string, text) in a buffer without room for `bytes`: `total`
    // characters at least. At the maximum the content may be laid out again,
    // so a text inside the payload is copied out first.
    template <class Write>
    static XBUFFER_DETAIL_INLINE Done write_allocating(proxy_detail::Anchor& a, const Path& path, std::size_t bytes,
                                                       std::size_t total, std::string_view value, Write write) noexcept {
        Source src = locate(a, value);
        std::unique_ptr<char[]> copy;
        const bool ok = a.run_allocating(bytes, [&](char* base) {
            if (T* p = reinterpret_cast<T*>(path.resolve(base))) write(*p, rebase(src, base));
        }, [&]() -> XErrc {
            if (src.inside) {
                copy.reset(new (std::nothrow) char[value.size()]);
                if (!copy) return XErrc::host_allocation_failed;
                const std::string_view text = rebase(src, a.ctl->base);
                std::memcpy(copy.get(), text.data(), text.size());
                src = Source{{copy.get(), text.size()}};
            }
            return a.room_at_maximum<T>(path, total, 0);
        });
        return {a.version, ok};
    }
};

namespace proxy_detail {
    struct IterEnd {};
    // Entry i of a proxied map in key order: key(), read-only, and value(), or
    // `auto [key, value]`.
    template <class T, class Path>
    struct EntryRef {
        using Entry = typename T::value_type;
        XRef<Entry, IndexPath<Path, T>> entry;
        auto key() const noexcept {
            return entry.template member_at<const typename T::key_type>(member_offset(&Entry::first));
        }
        auto value() const noexcept {
            return entry.template member_at<typename T::mapped_type>(member_offset(&Entry::second));
        }
        template <std::size_t I>
        auto get() const noexcept {
            if constexpr (I == 0) return key();
            else return value();
        }
    };
    // Iterator over a proxied vector, set or map: element `i` of the container,
    // valid across moves; it ends when `i` reaches the current size.
    template <class C, class Path, class Elem>
    class Iter {
    public:
        using value_type = Elem;
        using difference_type = std::ptrdiff_t;
        Iter() noexcept = default;
        Iter(const XRef<C, Path>& c, std::uint32_t i) noexcept : c_(c), i_(i) {}
        Iter(const Iter&) noexcept = default;
        Iter& operator=(const Iter& other) noexcept {
            c_.rebind(other.c_);
            i_ = other.i_;
            return *this;
        }
        Elem operator*() const noexcept {
            if constexpr (requires { c_.entry(i_); }) return c_.entry(i_);  // a set, a map
            else return c_[i_];
        }
        Iter& operator++() noexcept { ++i_; return *this; }
        Iter operator++(int) noexcept { auto t = *this; ++i_; return t; }
        friend bool operator==(const Iter& it, IterEnd) noexcept { return it.i_ >= it.c_.size(); }
        friend bool operator!=(const Iter& it, IterEnd e) noexcept { return !(it == e); }
        std::uint32_t index() const noexcept { return i_; }

    private:
        XRef<C, Path> c_;
        std::uint32_t i_ = 0;
    };
} // namespace proxy_detail

// ---- std::array and C arrays (`std::array<Slot, 8> slots`: u.slots()[1].id() = 5) ----
template <class T, class Path>
class XRef<T, Path, proxy_detail::Kind::array> : public proxy_detail::RefBase<T, Path> {
    using Base = proxy_detail::RefBase<T, Path>;
    using E = std::remove_reference_t<decltype(std::declval<T&>()[0])>;
    static constexpr std::uint32_t N = static_cast<std::uint32_t>(sizeof(T) / sizeof(E));
    using ElemPath = proxy_detail::ArrayPath<Path, E, N>;

public:
    using value_type = T;
    using element_ref = XRef<E, ElemPath>;
    using iterator = proxy_detail::Iter<T, Path, element_ref>;
    using Base::Base;
    XRef() noexcept = default;
    XBUFFER_PROXY_ASSIGN

    static constexpr std::uint32_t size() noexcept { return N; }
    // Element i (an empty proxy past the end: reads give E{}, writes fail
    // with out_of_range).
    XBUFFER_DETAIL_INLINE element_ref operator[](std::uint32_t i) const noexcept {
        return element_ref(Base::a, ElemPath{Base::path, i, 0});
    }
    iterator begin() const noexcept { return iterator(*this, 0); }
    proxy_detail::IterEnd end() const noexcept { return {}; }

    // The elements as one C array: schema member 0 of std::array.
    template <std::size_t I> requires (std::is_class_v<T> && I == 0)
    auto member() const noexcept { return Base::template member_at<E[N]>(0u); }
    // A whole std::array of plain values, as for a record of them.
    XRef& operator=(const T& value) noexcept requires (std::is_class_v<T> && std::is_trivially_copyable_v<T>) {
        (void)set(value);
        return *this;
    }
    auto get() const noexcept requires (std::is_class_v<T> && std::is_trivially_copyable_v<T>) {
        if (const T* p = Base::get_ptr()) return *p;
        return T{};
    }
    bool set(const T& value) noexcept requires (std::is_class_v<T> && std::is_trivially_copyable_v<T>) {
        if (T* p = Base::get_ptr()) {
            if (proxy_detail::hooked(Base::a)) [[unlikely]] return proxy_detail::hooked_store(Base::a.copy(), p, value);
            *p = value;
            return true;
        }
        Base::a.miss();
        return false;
    }
};

// ---- XVector -------------------------------------------------------------------
template <class T, class Path>
class XRef<T, Path, proxy_detail::Kind::vector> : public proxy_detail::RefBase<T, Path> {
    using Base = proxy_detail::RefBase<T, Path>;
    using E = typename T::value_type;
    using ElemPath = proxy_detail::IndexPath<Path, T>;
    // A plain element: stored with one copy, no arena allocation.
    static constexpr bool plain = std::is_trivially_copyable_v<E>;

public:
    using value_type = T;
    using element_ref = XRef<E, ElemPath>;
    using iterator = proxy_detail::Iter<T, Path, element_ref>;

    XRef() noexcept = default;
    XBUFFER_PROXY_ASSIGN
    XBUFFER_PROXY_RANGES
    // Makes no access: the cached size starts at 0 and, as always, is
    // compared with memory before it is used.
    XRef(const proxy_detail::Anchor& anchor, const Path& p) noexcept : Base(anchor, p) {}

    // ---- XVector's own operations, run on it in a pin scope (batch): the
    // same names, results and rules. False when nothing was done (error()).
    template <class Compare = fixed_detail::element_less, class Projection = std::identity>
    bool sort(Compare comp = {}, Projection proj = {}) { return Base::batch([&](T& v) { v.sort(comp, proj); }); }
    bool reverse() { return Base::batch([](T& v) { v.reverse(); }); }
    bool rotate(std::uint32_t n) { return within(0, n, [&](T& v) { v.rotate(n); }); }
    bool swap(std::uint32_t i, std::uint32_t j) {
        return within(0, std::size_t(std::max(i, j)) + 1u, [&](T& v) { v.swap(i, j); });
    }
    // Elements [first, last).
    bool erase(std::uint32_t first, std::uint32_t last) {
        return within(first, last, [&](T& v) { v.erase(v.begin() + first, v.begin() + last); });
    }
    template <class R>
        requires requires(T& v, R&& r) { v.append_range(std::forward<R>(r)); }
    bool append_range(R&& values) { return Base::batch_range(values, [](T& v, auto& r) { v.append_range(r); }); }

    std::uint32_t size() const noexcept {
        const T* v = Base::get_ptr();
        return v ? static_cast<std::uint32_t>(v->size_) : 0u;
    }
    std::uint32_t capacity() const noexcept {
        const T* v = Base::get_ptr();
        return v ? static_cast<std::uint32_t>(v->capacity_) : 0u;
    }
    bool empty() const noexcept { return size() == 0; }

    // Element i (an empty proxy past the end).
    XBUFFER_DETAIL_INLINE element_ref operator[](std::uint32_t i) const noexcept {
        return element_ref(Base::a, ElemPath{Base::path, i, 0});
    }
    element_ref at(std::uint32_t i) const noexcept { return (*this)[i]; }
    element_ref front() const noexcept { return (*this)[0]; }
    element_ref back() const noexcept {
        const auto n = size();
        return (*this)[n ? n - 1u : ~0u];
    }
    // A copy of element i of a plain vector (E{} past the end).
    XBUFFER_DETAIL_INLINE E get(std::uint32_t i) const noexcept requires plain {
        const T* v = Base::get_ptr();
        if (v && i < v->size_) [[likely]]
            return fixed_detail::resolve_rel32_live<E>(&v->data_delta, v->data_delta)[i];
        return E{};
    }
    XBUFFER_DETAIL_INLINE bool set(std::uint32_t i, const E& value) noexcept requires plain {
        T* v = Base::write_ptr();
        if (v && i < v->size_) [[likely]] {
            fixed_detail::resolve_rel32_live<E>(&v->data_delta, v->data_delta)[i] = value;
            return true;
        }
        return Base::a.take(set_other(Base::a.copy(), Base::path.copy(), i, value));
    }

    iterator begin() const noexcept { return iterator(*this, 0); }
    proxy_detail::IterEnd end() const noexcept { return {}; }

    // Another proxy can change the length without changing the version.
    // Validate the cached index against the live size before using it.
    // Reload only on a mismatch so the next index can stay in a register.
    // On MSVC a shared fallback puts a jump over the slow path on every
    // successful push (see bench/varlen/G12.md).
    XBUFFER_DETAIL_INLINE bool push_back(E value) noexcept requires plain {
        T* v;
        if (!head_.write_find(Base::a, Base::path, v)) [[unlikely]]
            return take(push_other_of(Base::a.copy(), Base::path.copy(), head_, value));
        if (v->size_ != csize_) [[unlikely]] csize_ = reload_size(v);
        const auto i = csize_;
        if (i >= v->capacity_) [[unlikely]]
            return take(push_other_of(Base::a.copy(), Base::path.copy(), head_, value));
        fixed_detail::resolve_rel32_live<E>(&v->data_delta, v->data_delta)[i] = value;
        v->size_ = csize_ = i + 1;
        return true;
    }
    // Return the refreshed cache without exposing the proxy's address.
    // A resolved root and its anchor can share the version observed at
    // lookup. Without a root, keep the anchor for future stale checks.
    struct Pushed {
        std::uint64_t version;
        T* at;
        char32_t csize;
        bool ok;
    };
    // Resolve the live length after finding the vector again. The caller
    // passes the head and value by copy, without exposing the proxy address.
    static XBUFFER_DETAIL_NOINLINE Pushed push_other_of(proxy_detail::Anchor a, Path path, proxy_detail::Head<T, Path> head,
                                                        E value) noexcept requires plain {
        XRef self(a, path);
        self.head_ = head;
        const bool ok = self.push_other(value);
        if constexpr (std::is_same_v<Path, proxy_detail::RootPath>) {
            // A push that grew the vector forgot where it is: find it now,
            // so the next push takes the plain path.
            if (auto* v = self.head_.find(self.Base::a, self.Base::path))
                return {self.head_.version, v, self.csize_, ok};
        }
        return {self.Base::a.version, nullptr, self.csize_, ok};
    }
    // push_back off its plain path (no rejoin before the plain path's
    // write): found again, then hooked, missing, or full.
    XBUFFER_DETAIL_INLINE bool push_other(E value) noexcept requires plain {
        T* const v = head_.find(Base::a, Base::path);
        if (!v) [[unlikely]] return missing();
        if (head_.hooked(Base::a)) [[unlikely]] return take(push_hooked(head_.anchor(Base::a), Base::path.copy(), value));
        csize_ = v->size_;
        if (csize_ < v->capacity_) [[likely]] {
            fixed_detail::resolve_rel32_live<E>(&v->data_delta, v->data_delta)[csize_] = value;
            v->size_ = ++csize_;
            return true;
        }
        // Past the capacity, with the room in the committed payload: grown
        // here (the payload cannot move, and the growth cannot fail).
        if (Base::a.room(proxy_detail::grow_bytes<E>(v->capacity_))) [[likely]] {
            v->push_back(value);
            csize_ = v->size_;
            return true;
        }
        // Else out of line, which makes room first (the buffer may move),
        // in every build.
        return take(push_slow(head_.anchor(Base::a), Base::path.copy(), value));
    }
    // Appends a copy of a record (strings and containers copied deeply); it
    // may live in this buffer.
    bool push_back(const E& value) noexcept requires (!plain) {
        return take(append_slow(head_.anchor(Base::a), Base::path.copy(), proxy_detail::deep_bytes(value),
                                [&](T& v, const auto& at) { v.push_back(at(value)); },
                                proxy_detail::Rewritten::appended(), 1, value));
    }
    bool push_back(std::string_view value) noexcept requires std::is_same_v<E, XString> { return append_text(value); }
    // Appends a copy of another proxy's element (it may live in this buffer).
    template <class P2>
    bool push_back(const XRef<E, P2>& value) noexcept {
        if constexpr (plain) {
            return push_back(value.get());
        } else {
            const E* src = proxy_detail::ptr_of(value);
            if (!src) return missing();
            auto source = value;
            return take(append_slow(head_.anchor(Base::a), Base::path.copy(), proxy_detail::deep_bytes(*src),
                                    [&](T& v, const auto&) {
                if (const E* s = proxy_detail::ptr_of(source)) v.push_back(*s);
            }, proxy_detail::Rewritten::appended(), 1));
        }
    }
    // Appends a value-initialized element and returns its proxy. Inside
    // the capacity this allocates nothing (an empty record owns no blocks).
    XBUFFER_DETAIL_INLINE element_ref emplace_back() noexcept {
        T* v;
        if (!head_.write_find(Base::a, Base::path, v)) [[unlikely]] return emplace_other();
        return emplace_at(*v);
    }
    // emplace_back() off its plain path: found again, then missing or hooked.
    XBUFFER_DETAIL_INLINE element_ref emplace_other() noexcept {
        T* const v = head_.find(Base::a, Base::path);
        if (!v) [[unlikely]] {
            missing();
            return element_ref();
        }
        if (!head_.hooked(Base::a)) return emplace_at(*v);
        if (!take(emplace_hooked(head_.anchor(Base::a), Base::path.copy()))) return element_ref();
        return element_ref(head_.anchor(Base::a), ElemPath{Base::path, csize_ - 1u, 0});
    }
    // Unhooked. Another proxy can change the length without changing the
    // version, so the vector supplies the index.
    XBUFFER_DETAIL_INLINE element_ref emplace_at(T& v) noexcept {
        if (v.size_ < v.capacity_) [[likely]] {
            (void)v.emplace_back();
            csize_ = v.size_;
        } else if (!emplace_full(v)) {
            return element_ref();
        }
        return element_ref(head_.anchor(Base::a), ElemPath{Base::path, csize_ - 1u, 0});
    }
    template <class... Args>
    element_ref emplace_back(Args&&... args) noexcept requires (sizeof...(Args) > 0) {
        if constexpr (std::is_same_v<E, XString> && sizeof...(Args) == 1 && (fixed_detail::string_view_like<Args> && ...)) {
            if (!append_text(std::string_view(args...))) return element_ref();
        } else {
            const std::size_t extra = (std::size_t(0) + ... + proxy_detail::deep_bytes(args));
            if (!take(append_slow(head_.anchor(Base::a), Base::path.copy(), extra,
                                  [&](T& v, const auto& at) { (void)v.emplace_back(at(std::forward<Args>(args))...); },
                                  proxy_detail::Rewritten::appended(), 1, args...)))
                return element_ref();
        }
        return element_ref(head_.anchor(Base::a), ElemPath{Base::path, csize_ - 1u, 0});
    }
    // pop_back(), clear() and erase(i) test once, as push_back does: the
    // vector is current and no hook is on. Else remove_other.
    void pop_back() noexcept {
        T* const v = Base::write_ptr();
        if (!v) [[unlikely]] return (void)remove_other<Remove::last>();
        v->pop_back();
        csize_ = v->size_;
    }
    void clear() noexcept {
        T* const v = Base::write_ptr();
        if (!v) [[unlikely]] return (void)remove_other<Remove::all>();
        v->clear();
        csize_ = 0;
    }
    // Keep the resolved root head for the first push. Cache the vector
    // header only. Other writers can still change its size or storage.
    XBUFFER_DETAIL_INLINE bool reserve(std::uint32_t n) noexcept {
        T* v = Base::get_ptr();
        if (!v) return missing();
        if (n <= v->capacity_) {
            if constexpr (plain && std::is_same_v<Path, proxy_detail::RootPath>) {
                head_ = {v, Base::a.version};
                csize_ = v->size_;
            }
            return true;
        }
        return take(reserve_slow(Base::a.copy(), Base::path.copy(), n));
    }
    bool resize(std::uint32_t n) noexcept {
        T* v = Base::get_ptr();
        if (!v) return missing();
        const Hook hook = hook_of(v);
        if (n <= v->size_) {
            hook.save_removed(Base::a, v, n, v->size_);
            v->resize(n);
            csize_ = v->size_;
            hook.done(Base::a.copy(), Base::path.copy(), true, proxy_detail::Rewritten::removed(n));
            return true;
        }
        hook.save(Base::a, v, v->size_, n, n > v->capacity_);
        // Scalar resize can extend in place. Record construction
        // stages a fresh run. Both grow to the requested count, a small step
        // as push_back does.
        std::size_t bytes = 0;
        if (n > v->capacity_) {
            auto& owner = *Base::a.ctl->core;
            if (fixed_detail::small_step<E>(v->capacity_, n))
                bytes = fixed_detail::growth_bytes(owner, *v, fixed_detail::next_capacity<E>(v->capacity_));
            else if constexpr (std::is_scalar_v<E>) bytes = fixed_detail::growth_bytes(owner, *v, n);
            else bytes = fixed_detail::replacement_bytes(owner, *v, n);
        }
        const bool ok = Base::a.run_allocating(bytes, [&](char* base) {
            if (T* w = reinterpret_cast<T*>(Base::path.resolve(base))) w->resize(n);
        }, [&] { return Base::a.template room_at_maximum<T>(Base::path, n, 0); });
        csize_ = size();
        hook.done(Base::a.copy(), Base::path.copy(), ok, proxy_detail::Rewritten::appended());
        return ok;
    }
    // Removes element i (false past the end).
    bool erase(std::uint32_t i) noexcept {
        T* const v = Base::write_ptr();
        if (!v) [[unlikely]] return remove_other<Remove::one>(i);
        if (i >= v->size_) return false;
        v->erase(v->begin() + i);
        csize_ = v->size_;
        return true;
    }
    // Inserts before element i (i <= size).
    bool insert(std::uint32_t i, const E& value) noexcept { return insert_value(i, value); }
    bool insert(std::uint32_t i, std::string_view value) noexcept requires std::is_same_v<E, XString> {
        return insert_value(i, value);
    }

    // ---- batch operations: one resolve, at most one
    // make_room and one regrow per call, then a plain copy.

    // Appends `values` (they may live in this buffer, even in this vector).
    XBUFFER_DETAIL_INLINE bool append(std::span<const E> values) noexcept requires plain {
        char* const base = Base::a.sync_write();
        if (!base) [[unlikely]] return false;
        T* v = reinterpret_cast<T*>(Base::path.resolve(base));
        if (!v) [[unlikely]] return missing();
        const std::size_t n = v->size_;
        const std::size_t count = values.size();
        if (count <= std::size_t(v->capacity_) - n) [[likely]] {
            if (proxy_detail::hooked(Base::a)) [[unlikely]] proxy_detail::save_elements(Base::a, v, n, n + count, false);
            if (count != 0)
                std::memmove(fixed_detail::resolve_rel32_live<E>(&v->data_delta, v->data_delta) + n,
                             values.data(), count * sizeof(E));
            v->size_ = static_cast<char32_t>(n + count);
            csize_ = v->size_;
            if (proxy_detail::hooked(Base::a)) [[unlikely]]
                touch_appended(Base::a.copy(), v, static_cast<std::uint32_t>(n), static_cast<std::uint32_t>(n + count));
            return true;
        }
        return take(fill_slow(head_.anchor(Base::a), Base::path.copy(), values.data(), count, E{}, false));
    }
    template <std::size_t N>
    bool append(const E (&values)[N]) noexcept requires plain {
        return append(std::span<const E>(values, N));
    }
    bool append(std::initializer_list<E> values) noexcept requires plain {
        return append(std::span<const E>(values.begin(), values.size()));
    }
    // Appends `count` copies of `value`.
    bool append(std::uint32_t count, const E& value) noexcept requires plain {
        char* const base = Base::a.sync_write();
        if (!base) [[unlikely]] return false;
        T* v = reinterpret_cast<T*>(Base::path.resolve(base));
        if (!v) [[unlikely]] return missing();
        const std::size_t n = v->size_;
        if (count <= std::size_t(v->capacity_) - n) [[likely]] {
            if (proxy_detail::hooked(Base::a)) [[unlikely]] proxy_detail::save_elements(Base::a, v, n, n + count, false);
            std::fill_n(fixed_detail::resolve_rel32_live<E>(&v->data_delta, v->data_delta) + n, count, value);
            v->size_ = static_cast<char32_t>(n + count);
            csize_ = v->size_;
            if (proxy_detail::hooked(Base::a)) [[unlikely]]
                touch_appended(Base::a.copy(), v, static_cast<std::uint32_t>(n), static_cast<std::uint32_t>(n + count));
            return true;
        }
        return take(fill_slow(head_.anchor(Base::a), Base::path.copy(), nullptr, count, value, false));
    }
    // Appends copies of records (strings and containers copied deeply); they
    // may live in this buffer, even in this vector.
    bool append(std::span<const E> values) noexcept requires (!plain) {
        std::size_t extra = std::size_t(values.size()) * sizeof(E);
        for (const E& value : values) extra += proxy_detail::deep_bytes(value);
        return take(append_slow(head_.anchor(Base::a), Base::path.copy(), extra,
                                [&](T& w, const auto& at) { w.append_copies(at(values)); },
                                proxy_detail::Rewritten::appended(), values.size(), values));
    }
    // Replaces the elements with `values` (they may live in this buffer).
    bool assign(std::span<const E> values) noexcept requires plain {
        char* const base = Base::a.sync_write();
        if (!base) [[unlikely]] return false;
        T* v = reinterpret_cast<T*>(Base::path.resolve(base));
        if (!v) [[unlikely]] return missing();
        if (values.size() <= v->capacity_) [[likely]] {
            const Hook hook = hook_of(v);
            hook.save(Base::a, v, 0, (std::max)(std::size_t(v->size_), values.size()), false);
            v->assign_range(values);
            csize_ = v->size_;
            hook.done(Base::a.copy(), Base::path.copy(), true, proxy_detail::Rewritten::all());
            return true;
        }
        return take(fill_slow(head_.anchor(Base::a), Base::path.copy(), values.data(), values.size(), E{}, true));
    }
    bool assign(std::initializer_list<E> values) noexcept requires plain {
        return assign(std::span<const E>(values.begin(), values.size()));
    }
    // Appends `count` value-initialized elements (records own no blocks
    // then): the index of the first, or npos on failure. Fill them with
    // (*this)[i] or a batch scope.
    static constexpr std::uint32_t npos = ~std::uint32_t(0);
    std::uint32_t emplace_n(std::uint32_t count) noexcept {
        const T* v = Base::get_ptr();
        if (!v) {
            missing();
            return npos;
        }
        const std::uint32_t first = v->size_;
        if (std::size_t(first) + count > proxy_detail::max_elements<E>) {
            Base::a.fail(XErrc::capacity_exceeded);
            return npos;
        }
        return resize(first + count) ? first : npos;
    }

private:
    char32_t csize_ = 0;
    proxy_detail::Head<T, Path> head_;

    template <class Arg>
    bool insert_value(std::uint32_t i, const Arg& value) noexcept {
        T* v = Base::get_ptr();
        if (!v) return missing();
        if (i > v->size_) {
            Base::a.fail(XErrc::out_of_range);
            return false;
        }
        const Arg& copy = value_copy(value);   // read once: a plain value may lie in this vector
        std::size_t extra = proxy_detail::deep_bytes(value);
        if (i < v->size_ && v->size_ == v->capacity_) extra += fixed_detail::stage_bytes<E>(v->capacity_);
        return take(append_slow(head_.anchor(Base::a), Base::path.copy(), extra, [&](T& w, const auto& at) {
            w.insert(w.begin() + i, at(copy));
        }, proxy_detail::Rewritten::inserted(i), 1, copy));
    }
    // f(vector) in a batch when [first, last) is a range of its positions,
    // else out_of_range.
    template <class F>
    bool within(std::size_t first, std::size_t last, F&& f) {
        return Base::batch([&](T& v) {
            if (first > last || last > v.size()) return Base::a.fail(XErrc::out_of_range);
            f(v);
        });
    }

    static E value_copy(const E& value) noexcept requires plain { return value; }
    template <class Arg>
    static const Arg& value_copy(const Arg& value) noexcept requires (!plain) { return value; }

    static XBUFFER_DETAIL_NOINLINE char32_t reload_size(const T* v) noexcept { return v->size_; }

    // emplace_back(text), once for every type of text.
    bool append_text(std::string_view text) noexcept requires std::is_same_v<E, XString> {
        T* v;
        if (head_.write_find(Base::a, Base::path, v) && place_text(Base::a, *v, text)) [[likely]] {
            csize_ = v->size_;
            return true;
        }
        return take(append_text_other(head_.anchor(Base::a), Base::path.copy(), text));
    }
    // Within the capacity, a string that fits inline or in a first block:
    // made in place, as emplace_back() = text does. Else false, and nothing
    // changed. Hooked writes ask here too, so that a transaction leaves the
    // image that the same write leaves without one.
    static XBUFFER_DETAIL_INLINE bool place_text(const proxy_detail::Anchor& a, T& v, std::string_view text) noexcept {
        if (v.size_ >= v.capacity_) return false;
        const auto n = static_cast<std::uint32_t>(text.size());
        void* raw = nullptr;
        if (text.size() > XString::inline_max) {
            if (text.size() < XBufferCore::small_block_max) raw = proxy_detail::first_block(a, fixed_detail::block_bytes_of(n + 1u));
            if (!raw) return false;
        }
        XString& s = v.emplace_back();
        if (raw) fixed_detail::publish_first_chars(s, raw, text.data(), n, n);
        else (void)s.try_assign_in_place(text);
        return true;
    }
    XBUFFER_DETAIL_INLINE bool missing() const noexcept {
        Base::a.miss();
        return false;
    }
    struct Grow {
        std::uint64_t version;
        char32_t csize;
        bool ok;
    };
    // Unhooked and full. When construction cannot fail or need a binding: the
    // first storage (the same count and array lifetime as reserve), or a growth
    // that has its room in the committed payload, so v stays where it is.
    // Everything else goes through grow_emplace, which makes room first.
    XBUFFER_DETAIL_NOINLINE bool emplace_full(T& v) noexcept {
        if constexpr (alignof(E) <= 8 && sizeof(E) <= XBufferCore::small_block_max / 4 &&
                      !fixed_detail::default_construct_reads_binding<E>() &&
                      detail::reflect_default_init_nothrow<E, fixed_detail::allocator_ref>()) {
            if (!v.capacity_) {
                constexpr auto count = fixed_detail::first_capacity<E>();
                const auto bytes = fixed_detail::block_bytes_of(count * sizeof(E));
                void* raw = proxy_detail::first_block(Base::a, bytes);
                if (!raw) return grow_emplace();
                auto* fresh = detail::begin_dynamic_array<E>(raw, count);
                fixed_detail::set_rel32_in_payload(v.data_delta, &v.data_delta, fresh);
                v.capacity_ = count;
            } else if constexpr (fixed_detail::can_relocate_without_allocation<E>()) {
                if (!Base::a.room(proxy_detail::grow_bytes<E>(v.capacity_))) return grow_emplace();
            } else {
                return grow_emplace();
            }
            (void)v.emplace_back();
            csize_ = v.size_;
            return true;
        }
        return grow_emplace();
    }
    // append_slow's operation of emplace_back(): one type, so that its two
    // callers share one append_slow.
    struct EmplaceBack {
        void operator()(T& w, const auto&) const { (void)w.emplace_back(); }
    };
    // All remaining cases preflight growth, including possible relocation.
    XBUFFER_DETAIL_INLINE bool grow_emplace() noexcept {
        return take(append_slow<true>(head_.anchor(Base::a), Base::path.copy(), 0, EmplaceBack{},
                                      proxy_detail::Rewritten::appended(), 1));
    }

    XBUFFER_DETAIL_INLINE bool take(const Pushed& r) noexcept {
        Base::a.version = r.version;
        // A failed reserve can leave a live anchor but no cached address.
        if constexpr (plain && std::is_same_v<Path, proxy_detail::RootPath>)
            head_ = {r.at, r.at ? r.version : 0};
        else
            head_.forget();
        csize_ = r.csize;
        return r.ok;
    }

    XBUFFER_DETAIL_INLINE bool take(const Grow& g) noexcept {
        Base::a.version = g.version;
        head_.forget();
        csize_ = g.csize;
        return g.ok;
    }

    // A hooked operation (the buffer keeps a touch log): the vector's shape
    // before, and the touches after (or, when it failed, a touch log that
    // no longer knows).
    struct Hook {
        bool on = false;  // a touch log: touches after the write
        bool tx = false;  // a transaction: saves before it
        proxy_detail::Shape was;
        // Before the write, inside a transaction: see save_elements_tx.
        XBUFFER_DETAIL_INLINE void save(const proxy_detail::Anchor& a, const T* v, std::size_t first, std::size_t end,
                                        bool regrow) const noexcept {
            if (tx) [[unlikely]] proxy_detail::save_elements_tx(a, v, first, end, regrow);
        }
        // Before elements [first, last) are removed: see save_removed_tx.
        XBUFFER_DETAIL_INLINE void save_removed(const proxy_detail::Anchor& a, const T* v, std::size_t first,
                                                std::size_t last) const noexcept {
            if (tx) [[unlikely]] proxy_detail::save_removed_tx(a.copy(), v, first, last);
        }
        XBUFFER_DETAIL_INLINE void done(proxy_detail::Anchor a, Path path, bool ok, proxy_detail::Rewritten r) const noexcept {
            if (!on) [[likely]] return;
            if (ok) proxy_detail::touch_elements<T>(a, path, was, r);
            else proxy_detail::touches_lost(a);
        }
    };
    static XBUFFER_DETAIL_INLINE Hook hook_at(const proxy_detail::Anchor& a, const T* v) noexcept {
        if (!proxy_detail::hooked(a)) [[likely]] return {};
        const std::uint16_t hooks = a.ctl->hooks;
        if (!hooks) return {};
        if (hooks & detail::XCtl::hook_tx) [[unlikely]] return {false, true, {}};
        return {true, false, proxy_detail::shape_of(v, a.ctl->base)};
    }
    XBUFFER_DETAIL_INLINE Hook hook_of(const T* v) const noexcept { return hook_at(Base::a, v); }
    // append_text() off its plain path: hooked, or growing.
    static XBUFFER_DETAIL_NOINLINE Grow append_text_other(proxy_detail::Anchor a, Path path, std::string_view text) noexcept {
        if (T* const v = a.template at<T>(path)) {
            const Hook hook = hook_at(a, v);
            hook.save(a, v, v->size_, std::size_t(v->size_) + 1u, false);
            if (place_text(a, *v, text)) {
                hook.done(a, path, true, proxy_detail::Rewritten::appended());
                return {a.version, v->size_, true};
            }
        }
        return append_slow(a, path, proxy_detail::deep_bytes(text),
                           [&](T& w, const auto& at) { (void)w.emplace_back(at(text)); },
                           proxy_detail::Rewritten::appended(), 1, text);
    }
    // pop_back(), erase(i) and clear() off their plain path: the vector is
    // found again (it may have moved, or be gone), and hooks may be on.
    enum class Remove : std::uint8_t { last, one, all };
    template <Remove what>
    XBUFFER_DETAIL_INLINE bool remove_other(std::uint32_t i = 0) noexcept {
        const Grow r = remove_other_of<what>(head_.anchor(Base::a), Base::path.copy(), i);
        Base::a.version = r.version;
        csize_ = r.csize;
        return r.ok;   // (nothing moved: head_ is as good as before)
    }
    template <Remove what>
    static XBUFFER_DETAIL_NOINLINE Grow remove_other_of(proxy_detail::Anchor a, Path path, std::uint32_t i) noexcept {
        T* const v = a.template at<T>(path);
        if (!v) {
            a.miss();
            return {a.version, 0, false};
        }
        const std::uint32_t n = v->size_;
        if constexpr (what == Remove::last) i = n - 1u;
        if constexpr (what != Remove::all)
            if (i >= n) return {a.version, n, false};
        const Hook hook = hook_at(a, v);
        hook.save_removed(a, v, i, what == Remove::all ? n : std::size_t(i) + 1u);
        if constexpr (what == Remove::last) v->pop_back();
        else if constexpr (what == Remove::one) v->erase(v->begin() + i);
        else v->clear();
        hook.done(a.copy(), path.copy(), true, proxy_detail::Rewritten::removed(i));
        return {a.version, v->size_, true};
    }
    // Elements [from, to) written in place, and the head.
    static XBUFFER_DETAIL_NOINLINE void touch_appended(proxy_detail::Anchor a, const T* v, std::uint32_t from,
                                                       std::uint32_t to) noexcept {
        proxy_detail::touch(a, v, sizeof(T));
        proxy_detail::touch(a, fixed_detail::resolve_rel32_live<const E>(&v->data_delta, v->data_delta) + from,
                            std::size_t(to - from) * sizeof(E));
    }
    // push_back / emplace_back() when hooked: in place or grown, touched.
    static XBUFFER_DETAIL_NOINLINE Grow push_hooked(proxy_detail::Anchor a, Path path, E value) noexcept {
        char* const base = a.sync();
        T* const v = base ? reinterpret_cast<T*>(path.resolve(base)) : nullptr;
        if (!v) return {a.version, 0, false};
        const Hook hook = hook_at(a, v);
        hook.save(a, v, v->size_, std::size_t(v->size_) + 1u, v->size_ >= v->capacity_);
        bool ok = true;
        if (v->size_ < v->capacity_) {
            fixed_detail::resolve_rel32_live<E>(&v->data_delta, v->data_delta)[v->size_] = value;
            v->size_ = v->size_ + 1u;
        } else {
            const Grow g = push_slow(a, path, value);
            a.version = g.version;
            ok = g.ok;
        }
        hook.done(a, path, ok, proxy_detail::Rewritten::appended());
        const T* w = a.template at<const T>(path);
        return {a.version, w ? w->size_ : char32_t(0), ok};
    }
    static XBUFFER_DETAIL_NOINLINE Grow emplace_hooked(proxy_detail::Anchor a, Path path) noexcept {
        char* const base = a.sync();
        T* const v = base ? reinterpret_cast<T*>(path.resolve(base)) : nullptr;
        if (!v) return {a.version, 0, false};
        if (v->size_ >= v->capacity_)
            return append_slow<true>(a, path, 0, EmplaceBack{}, proxy_detail::Rewritten::appended(), 1);
        const Hook hook = hook_at(a, v);
        hook.save(a, v, v->size_, std::size_t(v->size_) + 1u, false);
        (void)v->emplace_back();
        hook.done(a, path, true, proxy_detail::Rewritten::appended());
        return {a.version, v->size_, true};
    }
    // set(i, value) off its plain path (see XRef<value>::set_other).
    static XBUFFER_DETAIL_NOINLINE proxy_detail::Anchor::Wrote set_other(proxy_detail::Anchor a, Path path, std::uint32_t i,
                                                                         proxy_detail::arg_t<E> value) noexcept {
        T* const v = a.template at<T>(path);
        if (!v || i >= v->size_) [[unlikely]] {
            a.miss();
            return {a.version, false};
        }
        E* const slot = fixed_detail::resolve_rel32_live<E>(&v->data_delta, v->data_delta) + i;
        if (proxy_detail::hooked(a)) return {a.version, proxy_detail::hooked_store_in<E>(a, slot, value)};
        *slot = value;
        return {a.version, true};
    }
    static XBUFFER_DETAIL_NOINLINE Pushed reserve_slow(proxy_detail::Anchor a, Path path, std::uint32_t n) noexcept {
        T* const v = a.template at<T>(path);
        if (!v) return {a.version, nullptr, 0, false};
        const Hook hook = hook_at(a, v);
        hook.save(a, v, 0, v->size_, true);
        const auto bytes = fixed_detail::growth_bytes(*a.ctl->core, *v, n);
        const bool ok = a.run_allocating(bytes, [&](char* base) {
            if (T* w = reinterpret_cast<T*>(path.resolve(base))) w->reserve(n);
        }, [&] { return a.room_at_maximum<T>(path, n, 0); });
        hook.done(a.copy(), path.copy(), ok, proxy_detail::Rewritten::none());
        // Growth can move the payload. Only cache the head resolved
        // afterwards, with that version. write_find still checks for hooks.
        T* const w = a.template at<T>(path);
        return {a.version, ok ? w : nullptr, w ? w->size_ : char32_t(0), ok};
    }
    static XBUFFER_DETAIL_NOINLINE Grow push_slow(proxy_detail::Anchor a, Path path, E value) noexcept {
        T* v = a.template at<T>(path);
        if (!v) return {a.version, 0, false};
        const auto bytes = fixed_detail::growth_bytes(*a.ctl->core, *v, fixed_detail::next_capacity<E>(v->capacity_));
        const bool ok = a.run_allocating(bytes, [&](char* base) {
            if (T* w = reinterpret_cast<T*>(path.resolve(base))) w->push_back(value);
        }, [&] { return a.room_at_maximum<T>(path, std::size_t(v->size_) + 1u, 0); });
        const T* w = a.template at<const T>(path);
        return {a.version, w ? w->size_ : char32_t(0), ok};
    }
    // append / assign past the capacity: `count` values from `src` (or
    // copies of `value` when src is null), appended or (replace) replacing.
    // A source inside the payload is copied out first: the payload may move.
    static XBUFFER_DETAIL_NOINLINE Grow fill_slow(proxy_detail::Anchor a, Path path, const E* src, std::size_t count,
                                                  E value, bool replace) noexcept requires plain {
        char* const base0 = a.sync_write();
        if (!base0) return {a.version, 0, false};
        T* v = reinterpret_cast<T*>(path.resolve(base0));
        if (!v) {
            a.miss();
            return {a.version, 0, false};
        }
        const std::size_t n = replace ? 0 : std::size_t(v->size_);
        if (count > proxy_detail::max_elements<E> - n) {
            a.fail(XErrc::capacity_exceeded);
            return {a.version, v->size_, false};
        }
        proxy_detail::Kept<E> copy;
        if (src) {
            src = proxy_detail::outside_payload(a, src, count, copy);
            if (!src) return {a.version, v->size_, false};
        }
        const std::size_t target = n + count;
        const std::size_t doubled = std::min<std::size_t>(proxy_detail::max_elements<E>, std::size_t(v->capacity_) * 2u);
        const std::size_t new_cap = std::max(target, doubled);
        const Hook hook = hook_at(a, v);
        hook.save(a, v, replace ? 0u : n, replace ? (std::max)(std::size_t(v->size_), count) : target, true);
        auto& owner = *a.ctl->core;
        const auto bytes = replace ? fixed_detail::replacement_bytes(owner, *v, new_cap)
                                   : fixed_detail::growth_bytes(owner, *v, new_cap);
        const bool ok = a.run_allocating(bytes, [&](char* base) {
            T* w = reinterpret_cast<T*>(path.resolve(base));
            if (!w) return;
            if (replace && src) {
                w->assign_range(std::span<const E>(src, count));
                return;
            }
            if (replace) w->clear();
            if (w->capacity_ < target) w->reserve(new_cap);
            if (w->capacity_ < target) return;   // refused, without exceptions
            E* at = fixed_detail::resolve_rel32_live<E>(&w->data_delta, w->data_delta) + w->size_;
            if (src) std::memcpy(at, src, count * sizeof(E));
            else std::fill_n(at, count, value);
            w->size_ = static_cast<char32_t>(std::size_t(w->size_) + count);
        }, [&] { return a.room_at_maximum<T>(path, target, 0); });
        hook.done(a, path, ok, replace ? proxy_detail::Rewritten::all() : proxy_detail::Rewritten::appended());
        const T* w = a.template at<const T>(path);
        return {a.version, w ? w->size_ : char32_t(0), ok};
    }
    // (`args`: what `op` reads that may lie in the payload.)
    template <bool DefaultEmplace = false, class Op, class... Args>
    static XBUFFER_DETAIL_NOINLINE Grow append_slow(proxy_detail::Anchor a, Path path, std::size_t extra, Op&& op,
                                                    proxy_detail::Rewritten rewritten, std::size_t count,
                                                    const Args&... args) noexcept {
        char* const base0 = a.sync_write();
        if (!base0) return {a.version, 0, false};
        T* v = reinterpret_cast<T*>(path.resolve(base0));
        if (!v) {
            a.miss();
            return {a.version, 0, false};
        }
        const std::size_t bytes = DefaultEmplace
            ? fixed_detail::growth_bytes(*a.ctl->core, *v, fixed_detail::next_capacity<E>(v->capacity_))
            : proxy_detail::grow_bytes<E>(v->capacity_) + extra;
        const Hook hook = hook_at(a, v);
        // Appended (or one inserted at rewritten.first): elements from the
        // first written up to the new size, from 0 when it may regrow.
        const std::size_t first = rewritten.first == proxy_detail::Rewritten::old_size ? std::size_t(v->size_)
                                                                                         : std::size_t(rewritten.first);
        hook.save(a, v, first, std::size_t(v->size_) + count, std::size_t(v->size_) + count > v->capacity_);
        proxy_detail::Origin origin(a);
        const bool ok = a.run_allocating(bytes, [&](char* base) {
            if (T* w = reinterpret_cast<T*>(path.resolve(base))) op(*w, origin.at(base));
        }, [&] {
            return origin.at_maximum(a, [&] {
                return a.room_at_maximum<T>(path, std::size_t(v->size_) + count, fixed_detail::insert_extra<E>() + extra);
            }, args...);
        });
        hook.done(a, path, ok, rewritten);
        const T* w = a.template at<const T>(path);
        return {a.version, w ? w->size_ : char32_t(0), ok};
    }
};

// ---- XSet ----------------------------------------------------------------------
template <class T, class Path>
class XRef<T, Path, proxy_detail::Kind::set> : public proxy_detail::RefBase<T, Path> {
    using Base = proxy_detail::RefBase<T, Path>;
    using E = typename T::value_type;
    using ElemPath = proxy_detail::IndexPath<Path, T>;
    static constexpr bool plain = std::is_trivially_copyable_v<E>;

public:
    using value_type = T;
    using element_ref = XRef<const E, ElemPath>;
    using iterator = proxy_detail::Iter<T, Path, element_ref>;
    using Base::Base;
    XRef() noexcept = default;
    XBUFFER_PROXY_ASSIGN
    XBUFFER_PROXY_RANGES

    // Element i in order, read-only: its value decides its place.
    element_ref entry(std::uint32_t i) const noexcept { return element_ref(Base::a, ElemPath{Base::path, i, 0}); }
    iterator begin() const noexcept { return iterator(*this, 0); }
    proxy_detail::IterEnd end() const noexcept { return {}; }

    std::uint32_t size() const noexcept {
        const T* s = Base::get_ptr();
        return s ? static_cast<std::uint32_t>(s->size_) : 0u;
    }
    bool empty() const noexcept { return size() == 0; }
    template <class Key>
    bool contains(const Key& key) const noexcept {
        const T* s = Base::get_ptr();
        return s && s->contains(key);
    }
    // A copy of element i of a plain set, in order (E{} past the end).
    E get(std::uint32_t i) const noexcept requires plain {
        const T* s = Base::get_ptr();
        return s && i < s->size_ ? fixed_detail::resolve_rel32_live<E>(&s->data_delta, s->data_delta)[i] : E{};
    }
    // Inserts a value: true when it was not there. False also on failure
    // (error() tells).
    template <class Arg>
    bool insert(const Arg& value) noexcept {
        if constexpr (std::is_floating_point_v<E>)
            if (fixed_detail::nan_key<E>(value)) [[unlikely]] return refuse_nan();
        T* s = Base::get_ptr();
        if (!s) return missing();
        if (proxy_detail::hooked(Base::a)) [[unlikely]] return insert_hooked(Base::a.copy(), Base::path.copy(), value);
        if constexpr (plain) {
            if (s->size_ < s->capacity_) [[likely]] return s->insert(E(value)).second;
        }
        const auto& element = argument(value);
        const auto spot = proxy_detail::spot_of(*s, element, [](const E& item) -> const E& { return item; });
        if (spot == proxy_detail::Spot::present) return false;
        bool inserted = false;
        const std::size_t bytes = proxy_detail::insert_bytes(*s, spot) + proxy_detail::deep_bytes(element);
        proxy_detail::Origin origin(Base::a);
        (void)Base::a.run_allocating(bytes, [&](char* base) {
            T* w = reinterpret_cast<T*>(Base::path.resolve(base));
            if (w) inserted = w->insert(origin.at(base)(element)).second;
        }, [&] {
            return origin.at_maximum(Base::a, [&] {
                return Base::a.template room_at_maximum<T>(Base::path, std::size_t(s->size_) + 1u,
                                                           fixed_detail::insert_extra<E>(element));
            }, element);
        });
        return inserted;
    }
    // Batch insert: every value not yet present, one
    // resolve and at most one regrow. The number inserted; on failure
    // nothing is inserted (error() tells).
    std::uint32_t insert(std::span<const E> values) noexcept requires plain {
        if constexpr (std::is_floating_point_v<E>)
            for (const E& v : values)
                if (fixed_detail::nan_key<E>(v)) [[unlikely]] { (void)refuse_nan(); return 0; }
        proxy_detail::Kept<E> keep;
        const E* src = proxy_detail::outside_payload(Base::a, values.data(), values.size(), keep);
        if (!src && !values.empty()) return 0;
        const T* now = Base::get_ptr();
        if (!now) {
            missing();
            return 0;
        }
        const proxy_detail::Shape was = proxy_detail::hooked(Base::a) ? proxy_detail::shape_of(now, Base::a.ctl->base)
                                                                      : proxy_detail::Shape{};
        const std::size_t target = std::size_t(now->size_) + values.size();
        if (proxy_detail::hooked(Base::a)) [[unlikely]]
            proxy_detail::save_elements(Base::a, now, 0, target, target > now->capacity_);
        if (!proxy_detail::reserve_at<T>(Base::a, Base::path, target)) {
            if (proxy_detail::hooked(Base::a)) [[unlikely]] proxy_detail::touches_lost(Base::a);
            return 0;
        }
        T* s = reinterpret_cast<T*>(Base::path.resolve(Base::a.ctl->base));
        if (!s) [[unlikely]] return 0;
        std::uint32_t inserted = 0;
        for (std::size_t i = 0; i < values.size(); ++i) inserted += s->insert(src[i]).second ? 1u : 0u;
        if (proxy_detail::hooked(Base::a)) [[unlikely]]
            proxy_detail::touch_elements<T>(Base::a.copy(), Base::path.copy(), was, proxy_detail::Rewritten::all());
        return inserted;
    }
    std::uint32_t insert(std::initializer_list<E> values) noexcept requires plain {
        return insert(std::span<const E>(values.begin(), values.size()));
    }
    std::uint32_t insert(std::initializer_list<fixed_detail::listed_t<E>> values) requires (!plain) {
        return insert(std::span(values.begin(), values.size()));
    }
    // Any other range, value by value. The number inserted.
    template <std::ranges::forward_range R>
        requires (!std::is_convertible_v<const R&, E> && !std::is_convertible_v<const R&, std::string_view>)
    std::uint32_t insert(const R& values) {
        if constexpr (plain && std::is_convertible_v<const R&, std::span<const E>>) {
            return insert(std::span<const E>(values));
        } else {
            const std::uint32_t before = size();
            (void)Base::batch_range(values, [](T& s, auto& r) { s.insert(std::ranges::begin(r), std::ranges::end(r)); });
            return size() - before;
        }
    }
    template <class Key>
    bool erase(const Key& key) noexcept {
        T* s = Base::get_ptr();
        if (!s) return missing();
        if (proxy_detail::hooked(Base::a)) [[unlikely]] return erase_hooked(Base::a.copy(), Base::path.copy(), key);
        return s->erase(key) != 0;
    }
    void clear() noexcept {
        T* const s = Base::get_ptr();
        if (!s) return (void)missing();
        if (proxy_detail::hooked(Base::a)) [[unlikely]] {
            const proxy_detail::Shape was = proxy_detail::shape_of(s, Base::a.ctl->base);
            proxy_detail::save_removed(Base::a, s, 0, s->size_);
            s->clear();
            proxy_detail::touch_elements<T>(Base::a.copy(), Base::path.copy(), was, proxy_detail::Rewritten::removed(0));
            return;
        }
        s->clear();
    }

private:
    // The index of `key` (where it is or would go).
    template <class Key>
    static std::uint32_t index_of(const T* s, const Key& key) noexcept {
        if (s->size_ == 0) return 0;
        const E* items = fixed_detail::resolve_rel32_live<const E>(&s->data_delta, s->data_delta);
        return fixed_detail::lower_bound_index(items, static_cast<std::uint32_t>(s->size_), key,
                                               [](const E& value) -> const E& { return value; });
    }
    // insert / erase when the buffer keeps a touch log: as above, touched.
    template <class Arg>
    static XBUFFER_DETAIL_NOINLINE bool insert_hooked(proxy_detail::Anchor a, Path path, const Arg& value) noexcept {
        char* const base = a.sync();
        T* s = base ? reinterpret_cast<T*>(path.resolve(base)) : nullptr;
        if (!s) return false;
        const auto& element = argument(value);
        const auto spot = proxy_detail::spot_of(*s, element, [](const E& item) -> const E& { return item; });
        if (spot == proxy_detail::Spot::present) return false;
        const proxy_detail::Shape was = proxy_detail::shape_of(s, base);
        const std::uint32_t index = index_of(s, element);   // now: `value` may lie in the payload
        proxy_detail::save_elements(a, s, index, std::size_t(s->size_) + 1u, s->size_ >= s->capacity_);
        bool inserted = false, ok = true, in_place = false;
        if constexpr (plain) {
            if (s->size_ < s->capacity_) {
                inserted = s->insert(element).second;
                in_place = true;
            }
        }
        if (!in_place) {
            const std::size_t bytes = proxy_detail::insert_bytes(*s, spot) + proxy_detail::deep_bytes(element);
            proxy_detail::Origin origin(a);
            ok = a.run_allocating(bytes, [&](char* now) {
                if (T* w = reinterpret_cast<T*>(path.resolve(now))) inserted = w->insert(origin.at(now)(element)).second;
            }, [&] {
                return origin.at_maximum(a, [&] {
                    return a.room_at_maximum<T>(path, std::size_t(s->size_) + 1u, fixed_detail::insert_extra<E>(element));
                }, element);
            });
        }
        if (!ok) proxy_detail::touches_lost(a);
        else if (inserted) proxy_detail::touch_elements<T>(a, path, was, proxy_detail::Rewritten::inserted(index));
        return inserted;
    }
    template <class Key>
    static XBUFFER_DETAIL_NOINLINE bool erase_hooked(proxy_detail::Anchor a, Path path, const Key& key) noexcept {
        char* const base = a.sync();
        T* s = base ? reinterpret_cast<T*>(path.resolve(base)) : nullptr;
        if (!s) return false;
        const proxy_detail::Shape was = proxy_detail::shape_of(s, base);
        const std::uint32_t at = index_of(s, key);
        if (proxy_detail::tx_of(a) && s->contains(key)) proxy_detail::save_removed(a, s, at, std::size_t(at) + 1u);
        const bool erased = s->erase(key) != 0;
        if (erased) proxy_detail::touch_elements<T>(a, path, was, proxy_detail::Rewritten::removed(at));
        return erased;
    }
    // What an insertion reads: a plain element by value, a string's characters
    // or the value where they are (they may lie in the payload: Origin).
    template <class Arg>
    static decltype(auto) argument(const Arg& value) noexcept {
        if constexpr (plain || proxy_detail::text_key<E>) return proxy_detail::key_argument<E>(value);
        else return (value);
    }
    XBUFFER_DETAIL_INLINE bool missing() const noexcept {
        Base::a.miss();
        return false;
    }
    // A NaN key (floating-point sets): invalid_argument, nothing inserted.
    XBUFFER_DETAIL_NOINLINE bool refuse_nan() noexcept {
        if (Base::a.sync()) Base::a.fail(XErrc::invalid_argument);
        return false;
    }
};

// ---- XMap ----------------------------------------------------------------------
template <class T, class Path>
class XRef<T, Path, proxy_detail::Kind::map> : public proxy_detail::RefBase<T, Path> {
    using Base = proxy_detail::RefBase<T, Path>;
    using K = typename T::key_type;
    using V = typename T::mapped_type;
    using Entry = typename T::value_type;
    using ValuePath = proxy_detail::KeyPath<Path, T>;
    using LookupKey = proxy_detail::lookup_key_t<K>;
    static constexpr bool plain = std::is_trivially_copyable_v<K> && std::is_trivially_copyable_v<V>;

public:
    using value_type = T;
    using mapped_ref = XRef<V, ValuePath>;
    using EntryRef = proxy_detail::EntryRef<T, Path>;
    using iterator = proxy_detail::Iter<T, Path, EntryRef>;

    XRef() noexcept = default;
    XBUFFER_PROXY_ASSIGN
    XBUFFER_PROXY_RANGES
    iterator begin() const noexcept { return iterator(*this, 0); }
    proxy_detail::IterEnd end() const noexcept { return {}; }
    // Makes no access (the cached size is compared before use).
    XRef(const proxy_detail::Anchor& anchor, const Path& p) noexcept : Base(anchor, p) {}

    std::uint32_t size() const noexcept {
        const T* m = Base::get_ptr();
        return m ? static_cast<std::uint32_t>(m->size_) : 0u;
    }
    bool empty() const noexcept { return size() == 0; }
    template <class Key>
    bool contains(const Key& key) const noexcept {
        const T* m = Base::get_ptr();
        return m && m->contains(key);
    }
    // The value of `key`, or a proxy that names nothing, also when the key
    // is inserted later: like end(), but a write through it is recorded as
    // out_of_range.
    template <class Key>
    mapped_ref find(const Key& key) const noexcept {
        const T* m = Base::get_ptr();
        if (!m) return value_ref({}, ValuePath::absent);
        auto it = m->find(key);
        if (it == m->end()) return value_ref({}, ValuePath::absent);
        LookupKey k = proxy_detail::kept_key<K>(key);
        if (proxy_detail::key_failed(k)) [[unlikely]] return key_lost();
        return value_ref(std::move(k), static_cast<std::uint32_t>(std::to_address(it) - std::to_address(m->begin())));
    }
    // A copy of the value of `key` in a plain map (`fallback` when absent).
    template <class Key>
    XBUFFER_DETAIL_INLINE V get(const Key& key, const V& fallback = V{}) const noexcept requires plain {
        const T* m = Base::get_ptr();
        if (!m) return fallback;
        auto it = m->find(key);
        return it == m->end() ? fallback : it->second;
    }

    // Inserts key -> V(args...) when the key is absent: true when inserted.
    // A plain map inside its capacity inserts directly (size kept in a
    // register, as push_back).
    template <class Key, class... Args>
    XBUFFER_DETAIL_INLINE bool try_emplace(const Key& key, Args&&... args) noexcept {
        if constexpr (std::is_floating_point_v<K>)
            if (fixed_detail::nan_key<K>(key)) [[unlikely]] return refuse_nan();
        if constexpr (plain) {
            T* const m = head_.find(Base::a, Base::path);
            if (!m) [[unlikely]] return missing();
            if (m->size_ != csize_) [[unlikely]] csize_ = reload_size(m);
            // Key and value by value: the full case is one out-of-line call
            // (growth is rare) and the caller's values keep no address.
            const K k(key);
            const V value(std::forward<Args>(args)...);
            if (head_.hooked(Base::a)) [[unlikely]] {
                const Inserted r = emplace_hooked_plain(head_.anchor(Base::a), Base::path.copy(), k, value);
                Base::a.version = r.version;
                head_.forget();
                csize_ = r.csize;
                return r.inserted;
            }
            if (csize_ < m->capacity_) [[likely]] {
                // Restated, so the inlined insertion sees the size in a
                // register; the new size is counted, not reloaded (a load
                // right after the store would chain the iterations).
                m->size_ = csize_;
                const bool inserted = m->try_emplace(k, value).second;
                csize_ += inserted ? 1u : 0u;
                return inserted;
            }
            const Inserted r = emplace_slow_plain(head_.anchor(Base::a), Base::path.copy(), k, value);
            Base::a.version = r.version;
            head_.forget();
            csize_ = r.csize;
            return r.inserted;
        }
        const Inserted r = [&] {
            if constexpr (proxy_detail::text_key<K>)
                return emplace_slow(head_.anchor(Base::a), Base::path.copy(), fixed_detail::ordered_view(key), std::forward<Args>(args)...);
            else
                return emplace_slow(head_.anchor(Base::a), Base::path.copy(), key, std::forward<Args>(args)...);
        }();
        Base::a.version = r.version;
        head_.forget();
        csize_ = r.csize;
        return r.inserted;
    }
    // Inserts or assigns: true when inserted.
    template <class Key, class Value>
    bool insert_or_assign(const Key& key, const Value& value) noexcept {
        if (T* m = Base::get_ptr()) {
            if constexpr (plain) {
                auto it = m->find(key);
                if (it != m->end()) {
                    if (proxy_detail::hooked(Base::a)) [[unlikely]] {
                        proxy_detail::save(Base::a, &it->second, sizeof(V));
                        it->second = value;
                        proxy_detail::touch(Base::a, &it->second, sizeof(V));
                        return false;
                    }
                    it->second = value;
                    return false;
                }
            }
        }
        bool inserted = false;
        if constexpr (plain) {
            inserted = try_emplace(key, value);
        } else {
            T* m = Base::get_ptr();
            if (!m) return missing();
            std::uint32_t at = 0;
            const auto k = proxy_detail::key_argument<K>(key);
            const auto spot = proxy_detail::spot_of(*m, k, [](const Entry& entry) -> const K& { return entry.first; }, &at);
            if constexpr (std::is_same_v<V, XString> && fixed_detail::string_view_like<const Value&>) {
                if (spot == proxy_detail::Spot::present) {
                    (void)entry(at).value().assign(std::string_view(value));
                    return false;
                }
            } else if constexpr (std::is_nothrow_assignable_v<V&, const Value&>) {
                if (spot == proxy_detail::Spot::present) {
                    V& held = (m->begin() + at)->second;
                    const bool hooked = proxy_detail::hooked(Base::a);
                    if (hooked) [[unlikely]] proxy_detail::save_value(Base::a, held);
                    held = value;
                    if (hooked) [[unlikely]] proxy_detail::touch_value(Base::a, held);
                    return false;
                }
            }
            const std::size_t bytes = proxy_detail::insert_bytes(*m, spot) +
                                      proxy_detail::deep_bytes(k) + proxy_detail::deep_bytes(value);
            const bool hooked = proxy_detail::hooked(Base::a);
            const proxy_detail::Shape was = hooked ? proxy_detail::shape_of(m, Base::a.ctl->base) : proxy_detail::Shape{};
            const std::uint32_t index = hooked ? index_of(m, k) : 0u;
            if (hooked) [[unlikely]] save_keyed(Base::a, m, index, spot);
            proxy_detail::Origin origin(Base::a);
            const bool ok = Base::a.run_allocating(bytes, [&](char* base) {
                const auto place = origin.at(base);
                if (T* w = reinterpret_cast<T*>(Base::path.resolve(base)))
                    inserted = w->insert_or_assign(place(k), place(value)).second;
            }, [&] {
                return origin.at_maximum(Base::a, [&] {
                    return Base::a.template room_at_maximum<T>(
                        Base::path, std::size_t(m->size_) + (spot == proxy_detail::Spot::present ? 0u : 1u),
                        fixed_detail::insert_extra<Entry>(k, value));
                }, k, value);
            });
            csize_ = size();
            if (hooked) [[unlikely]] touch_keyed(Base::a.copy(), Base::path.copy(), was, ok, index, inserted, true);
        }
        return inserted;
    }
    // Batch insert of every pair (.first, .second: std::pair, this map's
    // entries) whose key is absent; any order, ascending fastest. One
    // resolve, at most one regrow. Returns the number inserted; on failure
    // none (error()).
    template <class Pair>
    std::uint32_t insert(std::span<const Pair> entries) noexcept
        requires plain && requires(const Pair& e) { K(e.first); V(e.second); } {
        if constexpr (std::is_floating_point_v<K>)
            for (const Pair& e : entries)
                if (fixed_detail::nan_key<K>(e.first)) [[unlikely]] { (void)refuse_nan(); return 0; }
        proxy_detail::Kept<Pair> keep;
        const Pair* src = proxy_detail::outside_payload(Base::a, entries.data(), entries.size(), keep);
        if (!src && !entries.empty()) return 0;
        const T* now = Base::get_ptr();
        if (!now) {
            missing();
            return 0;
        }
        const bool hooked = proxy_detail::hooked(Base::a);
        const proxy_detail::Shape was = hooked ? proxy_detail::shape_of(now, Base::a.ctl->base) : proxy_detail::Shape{};
        const std::size_t target = std::size_t(now->size_) + entries.size();
        if (hooked) [[unlikely]] proxy_detail::save_elements(Base::a, now, 0, target, target > now->capacity_);
        const bool room = proxy_detail::reserve_at<T>(Base::a, Base::path, target);
        head_.forget();   // reserve_at may have moved the payload
        if (!room) {
            if (hooked) [[unlikely]] proxy_detail::touches_lost(Base::a);
            return 0;
        }
        T* m = reinterpret_cast<T*>(Base::path.resolve(Base::a.ctl->base));
        if (!m) [[unlikely]] return 0;
        std::uint32_t inserted = 0;
        for (std::size_t i = 0; i < entries.size(); ++i)
            inserted += m->try_emplace(K(src[i].first), V(src[i].second)).second ? 1u : 0u;
        csize_ = m->size_;
        if (hooked) [[unlikely]]
            proxy_detail::touch_elements<T>(Base::a.copy(), Base::path.copy(), was, proxy_detail::Rewritten::all());
        return inserted;
    }
    template <class Pair>
    std::uint32_t insert(const std::vector<Pair>& entries) noexcept
        requires plain && requires(const Pair& e) { K(e.first); V(e.second); } {
        return insert(std::span<const Pair>(entries));
    }
    // insert({key, value}): as by try_emplace.
    bool insert(const fixed_detail::listed_t<Entry>& entry) { return try_emplace(entry.first, entry.second); }
    std::uint32_t insert(std::initializer_list<fixed_detail::listed_t<Entry>> entries) {
        return insert(std::span(entries.begin(), entries.size()));
    }
    // Any other range (a std::map), entry by entry. The number inserted.
    template <std::ranges::forward_range R>
    std::uint32_t insert(const R& entries) {
        const std::uint32_t before = size();
        (void)Base::batch_range(entries, [](T& m, auto& r) { m.insert(std::ranges::begin(r), std::ranges::end(r)); });
        return size() - before;
    }
    // Capacity for n entries (one regrow).
    bool reserve(std::uint32_t n) noexcept {
        const T* now = Base::get_ptr();
        const bool hooked = now && proxy_detail::hooked(Base::a);
        const proxy_detail::Shape was = hooked ? proxy_detail::shape_of(now, Base::a.ctl->base) : proxy_detail::Shape{};
        if (hooked && n > now->capacity_) [[unlikely]] proxy_detail::save_elements(Base::a, now, 0, now->size_, true);
        const bool room = proxy_detail::reserve_at<T>(Base::a, Base::path, n);
        head_.forget();
        if (hooked) [[unlikely]] {
            if (room) proxy_detail::touch_elements<T>(Base::a.copy(), Base::path.copy(), was, proxy_detail::Rewritten::none());
            else proxy_detail::touches_lost(Base::a);
        }
        return room;
    }

    // The value of `key`, inserted value-initialized when absent.
    template <class Key>
    mapped_ref operator[](const Key& key) noexcept {
        // Copied first: the key may be part of this map, whose entries move.
        LookupKey k = proxy_detail::kept_key<K>(key);
        if (proxy_detail::key_failed(k)) [[unlikely]] return key_lost();
        // The entry is, or goes, where the key is found to belong.
        const T* const m = Base::get_ptr();
        const auto& sought = proxy_detail::key_value(k);
        const std::uint32_t at = m ? index_of(m, sought) : 0u;
        if (!m || at == m->size_ || !(m->data()[at].first == sought)) (void)try_emplace(sought);
        return value_ref(std::move(k), at);
    }
    template <class Key>
    bool erase(const Key& key) noexcept {
        T* m = Base::get_ptr();
        if (!m) return missing();
        if (proxy_detail::hooked(Base::a)) [[unlikely]] {
            const bool erased = erase_hooked(Base::a.copy(), Base::path.copy(), key);
            csize_ = size();
            return erased;
        }
        const bool erased = m->erase(key) != 0;
        csize_ = m->size_;
        return erased;
    }
    void clear() noexcept {
        T* const m = Base::get_ptr();
        if (!m) return (void)missing();
        const bool hooked = proxy_detail::hooked(Base::a);
        const proxy_detail::Shape was = hooked ? proxy_detail::shape_of(m, Base::a.ctl->base) : proxy_detail::Shape{};
        if (hooked) [[unlikely]] proxy_detail::save_removed(Base::a, m, 0, m->size_);
        m->clear();
        csize_ = 0;
        if (hooked) [[unlikely]]
            proxy_detail::touch_elements<T>(Base::a.copy(), Base::path.copy(), was, proxy_detail::Rewritten::removed(0));
    }

    // Entry i in key order: key() and value() proxies.
    EntryRef entry(std::uint32_t i) const noexcept {
        return EntryRef{XRef<Entry, proxy_detail::IndexPath<Path, T>>(Base::a, {Base::path, i, 0})};
    }

private:
    char32_t csize_ = 0;
    proxy_detail::Head<T, Path> head_;

    mapped_ref value_ref(LookupKey key, std::uint32_t index) const noexcept {
        return mapped_ref(Base::a, ValuePath{Base::path, std::move(key), index,
                                             proxy_detail::member_offset(&Entry::second)});
    }
    // The host has no memory for a long key: recorded, and a proxy that names nothing.
    XBUFFER_DETAIL_COLD mapped_ref key_lost() const noexcept {
        Base::a.fail(XErrc::host_allocation_failed);
        return value_ref({}, ValuePath::absent);
    }
    static XBUFFER_DETAIL_NOINLINE char32_t reload_size(const T* m) noexcept { return m->size_; }
    XBUFFER_DETAIL_INLINE bool missing() const noexcept {
        Base::a.miss();
        return false;
    }
    // The index of `key` (where it is or would go).
    template <class Key>
    static std::uint32_t index_of(const T* m, const Key& key) noexcept {
        if (m->size_ == 0) return 0;
        const Entry* items = fixed_detail::resolve_rel32_live<const Entry>(&m->data_delta, m->data_delta);
        return fixed_detail::lower_bound_index(items, static_cast<std::uint32_t>(m->size_), key,
                                               [](const Entry& item) -> const K& { return item.first; });
    }
    // Before a hooked insertion or assignment of the key at `index`, inside a
    // transaction. Assigned: the entry and its blocks (it is built again, the
    // key too); inserted: the entries from the key's place.
    static XBUFFER_DETAIL_NOINLINE void save_keyed(const proxy_detail::Anchor& a, const T* m, std::uint32_t index,
                                                   proxy_detail::Spot spot) noexcept {
        if (spot == proxy_detail::Spot::present)
            proxy_detail::save_value(a, fixed_detail::resolve_rel32_live<const Entry>(&m->data_delta, m->data_delta)[index]);
        else proxy_detail::save_elements(a, m, index, std::size_t(m->size_) + 1u, m->size_ >= m->capacity_);
    }
    // After a hooked insertion or assignment of the key at `index` (taken
    // before it: the key may lie in the payload): the entries it rewrote (or,
    // when it failed, a touch log that no longer knows).
    static void touch_keyed(proxy_detail::Anchor a, Path path, const proxy_detail::Shape& was, bool ok, std::uint32_t index,
                            bool inserted, bool assigned) noexcept {
        if (!ok) return proxy_detail::touches_lost(a);
        if (!inserted && !assigned) return;
        proxy_detail::touch_elements<T>(a, path, was, inserted ? proxy_detail::Rewritten::inserted(index)
                                                               : proxy_detail::Rewritten::assigned(index));
    }
    template <class Key>
    static XBUFFER_DETAIL_NOINLINE bool erase_hooked(proxy_detail::Anchor a, Path path, const Key& key) noexcept {
        T* const m = a.template at<T>(path);
        if (!m) return false;
        const proxy_detail::Shape was = proxy_detail::shape_of(m, a.ctl->base);
        const std::uint32_t at = index_of(m, key);
        if (proxy_detail::tx_of(a) && m->contains(key)) proxy_detail::save_removed(a, m, at, std::size_t(at) + 1u);
        const bool erased = m->erase(key) != 0;
        if (erased) proxy_detail::touch_elements<T>(a, path, was, proxy_detail::Rewritten::removed(at));
        return erased;
    }
    // A NaN key (floating-point keys): invalid_argument, nothing inserted.
    XBUFFER_DETAIL_NOINLINE bool refuse_nan() noexcept {
        if (Base::a.sync()) Base::a.fail(XErrc::invalid_argument);
        return false;
    }
    struct Inserted {
        std::uint64_t version;
        char32_t csize;
        bool inserted;
    };
    // try_emplace of a plain map when the buffer keeps a touch log.
    static XBUFFER_DETAIL_NOINLINE Inserted emplace_hooked_plain(proxy_detail::Anchor a, Path path, K key, V value) noexcept {
        T* const m = a.template at<T>(path);
        if (!m) return {a.version, 0, false};
        if (m->size_ >= m->capacity_) return emplace_slow(a, path, key, value);  // hooked there
        if (m->contains(key)) return {a.version, m->size_, false};
        const proxy_detail::Shape was = proxy_detail::shape_of(m, a.ctl->base);
        const std::uint32_t index = index_of(m, key);
        proxy_detail::save_elements(a, m, index, std::size_t(m->size_) + 1u, false);
        const bool inserted = m->try_emplace(key, value).second;
        touch_keyed(a, path, was, true, index, inserted, false);
        return {a.version, m->size_, inserted};
    }
    static XBUFFER_DETAIL_NOINLINE Inserted emplace_slow_plain(proxy_detail::Anchor a, Path path, K key, V value) noexcept {
        return emplace_slow(a, path, key, value);
    }
    template <class Key, class... Args>
    static XBUFFER_DETAIL_NOINLINE Inserted emplace_slow(proxy_detail::Anchor a, Path path, const Key& key,
                                                         Args&&... args) noexcept {
        char* const base0 = a.sync_write();
        if (!base0) return {a.version, 0, false};
        T* m = reinterpret_cast<T*>(path.resolve(base0));
        if (!m) {
            a.miss();
            return {a.version, 0, false};
        }
        const auto spot = proxy_detail::spot_of(*m, key, [](const Entry& entry) -> const K& { return entry.first; });
        if (spot == proxy_detail::Spot::present) return {a.version, m->size_, false};
        const std::size_t bytes = proxy_detail::insert_bytes(*m, spot) + proxy_detail::deep_bytes(key) +
                                  (std::size_t(0) + ... + proxy_detail::deep_bytes(args));
        const bool hooked = proxy_detail::hooked(a);
        const proxy_detail::Shape was = hooked ? proxy_detail::shape_of(m, base0) : proxy_detail::Shape{};
        const std::uint32_t index = hooked ? index_of(m, key) : 0u;
        if (hooked) [[unlikely]]
            proxy_detail::save_elements(a, m, index, std::size_t(m->size_) + 1u, m->size_ >= m->capacity_);
        bool inserted = false;
        proxy_detail::Origin origin(a);
        const bool ok = a.run_allocating(bytes, [&](char* base) {
            T* w = reinterpret_cast<T*>(path.resolve(base));
            if (!w) return;
            if constexpr (plain) {
                inserted = w->try_emplace(key, args...).second;   // both by value (emplace_slow_plain)
            } else {
                const auto at = origin.at(base);
                inserted = w->try_emplace(at(key), at(std::forward<Args>(args))...).second;
            }
        }, [&] {
            return origin.at_maximum(a, [&] {
                return a.room_at_maximum<T>(path, std::size_t(m->size_) + 1u, fixed_detail::insert_extra<Entry>(key, args...));
            }, key, args...);
        });
        if (hooked) [[unlikely]] touch_keyed(a, path, was, ok, index, inserted, false);
        const T* w = a.template at<const T>(path);
        return {a.version, w ? w->size_ : char32_t(0), inserted};
    }
};

#undef XBUFFER_PROXY_RANGES
#undef XBUFFER_PROXY_ASSIGN
#undef XBUFFER_PROXY_REBIND

} // namespace xbuffer

template <class T, class Path>
struct std::tuple_size<xbuffer::proxy_detail::EntryRef<T, Path>> : std::integral_constant<std::size_t, 2> {};
template <std::size_t I, class T, class Path>
struct std::tuple_element<I, xbuffer::proxy_detail::EntryRef<T, Path>> {
    using type = decltype(std::declval<const xbuffer::proxy_detail::EntryRef<T, Path>&>().template get<I>());
};

#endif
