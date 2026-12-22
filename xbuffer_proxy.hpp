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
            const auto now = ctl->version;
            if ((now & 1u) || version < ctl->birth || !ctl->base) return 1;
            return now;
        }
        // The object at `path` now, or null (stale, out of range, missing).
        template <class T, class P>
        XBUFFER_DETAIL_INLINE T* at(const P& path) noexcept {
            char* const base = sync();
            return base ? reinterpret_cast<T*>(path.resolve(base)) : nullptr;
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
        static bool live_at(const detail::XCtl* ctl, std::uint64_t version) noexcept {
            return !(ctl->version & 1u) && version >= ctl->birth && ctl->base;
        }
        bool live() const noexcept { return live_at(ctl, version); }
        // Records a failure in the buffer (the first one stays).
        static XBUFFER_DETAIL_NOINLINE void fail_at(detail::XCtl* ctl, std::uint64_t version, XErrc code) noexcept {
            if (!live_at(ctl, version)) {
                if (!stale_of_live(ctl, version)) return;
                code = XErrc::stale;
            }
            if (ctl->sticky == XErrc::ok) {
                ctl->sticky = code;
                if (ctl->core) ctl->core->failure_recorded();
            }
        }
        // The proxy is of content its buffer has since replaced (reload,
        // reset, clone_into), and that buffer is still alive.
        static bool stale_of_live(const detail::XCtl* ctl, std::uint64_t version) noexcept {
            return !(ctl->version & 1u) && ctl->base && version >= ctl->acquired && version < ctl->birth;
        }
        // A write through a proxy that names nothing: out_of_range; stale
        // for replaced content (so the dropped write is not silent);
        // nothing recorded when the buffer is gone.
        static XBUFFER_DETAIL_NOINLINE void miss_at(detail::XCtl* ctl, std::uint64_t version) noexcept {
            XErrc code;
            if (live_at(ctl, version)) code = XErrc::out_of_range;
            else if (stale_of_live(ctl, version)) code = XErrc::stale;
            else return;
            if (ctl->sticky == XErrc::ok) {
                ctl->sticky = code;
                if (ctl->core) ctl->core->failure_recorded();
            }
        }
        XBUFFER_DETAIL_INLINE void fail(XErrc code) const noexcept { fail_at(ctl, version, code); }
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
        // move; at the maximum it is relayouted once first, see
        // XBufferCore::relayout_for_room), then `op(base)` with the new base.
        // False (and a recorded error) when the room cannot be made or the
        // operation fails. `Relayout` false: `op` uses a payload offset taken
        // before the call, which a relayout would not keep.
        template <bool Relayout = true, class Op>
        bool run_allocating(std::size_t bytes, Op&& op) noexcept {
            if (!sync_write()) return false;
            if (ctl->sticky != XErrc::ok) return false;
            auto* core = ctl->core;
            if (!core) return false;
            if (bytes > XBufferCore::MAX_PAYLOAD) {
                fail(XErrc::capacity_exceeded);
                return false;
            }
            XErrc room = core->make_proxy_room(static_cast<XBufferCore::size_type>(bytes));
            if (room != XErrc::ok) [[unlikely]] {
                if (Relayout && room == XErrc::capacity_exceeded)
                    room = core->relayout_for_room(static_cast<XBufferCore::size_type>(bytes));
#if !XBUFFER_NO_EXCEPTIONS
                // `bytes` bounds the need from above (a block may grow in
                // place, or a free block fit): at the maximum the operation
                // is tried as it is, and its exception, if it has no room,
                // is the failure.
                if (room == XErrc::capacity_exceeded) room = XErrc::ok;
#endif
                if (room != XErrc::ok) {
                    fail(room);
                    return false;
                }
            }
            version = ctl->version;
            return run_guarded(op);
        }

        template <class Op>
        bool run_guarded(Op& op) noexcept {
#if XBUFFER_NO_EXCEPTIONS
            detail::SoftFailScope soft;
            op(ctl->base);
            if (soft.failed()) [[unlikely]] {
                fail(soft.code());
                return false;
            }
            return true;
#else
            try {
                op(ctl->base);
                return true;
            } catch (const XException& e) {
                fail(e.code() == XErrc::unspecified ? XErrc::out_of_storage : e.code());
            } catch (const std::bad_alloc&) {
                fail(XErrc::host_allocation_failed);
            } catch (...) {
                fail(XErrc::unspecified);
            }
            return false;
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
    inline void touch(const Anchor& a, const void* p, std::size_t bytes) noexcept {
        if (XBufferCore* core = touching(a)) detail::proxy_touch(*core, p, bytes);
    }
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
    void save_value(const Anchor& a, const V& value) noexcept {
        if (tx_of(a)) {
            save(a, &value, sizeof(V));
            if constexpr (!std::is_trivially_copyable_v<V>) detail::tx_save_reached(*a.ctl->core, value);
        }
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

    // A fixed payload offset: the root and the members of fixed objects.
    struct RootPath {
        std::size_t off = 0;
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
        XBUFFER_DETAIL_INLINE char* resolve(char* base) const noexcept {
            char* at = parent.resolve(base);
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

    // Element `index` of the segmented vector at `parent` (+ `sub` bytes
    // into it): the head, the index checked, then the element (XSegVector
    // slot_of: through the directory in indexed mode).
    template <class Parent, class Seg>
    struct SegIndexPath {
        Parent parent;
        std::size_t index = 0;
        std::size_t sub = 0;
        XBUFFER_DETAIL_INLINE char* resolve(char* base) const noexcept {
            char* at = parent.resolve(base);
            if (!at) [[unlikely]] return nullptr;
            auto* seg = reinterpret_cast<Seg*>(at);
            if (index >= seg->size_) [[unlikely]] return nullptr;
            char* const r = reinterpret_cast<char*>(seg->slot_of(static_cast<std::uint32_t>(index))) + sub;
            XBUFFER_DETAIL_ASSUME(r != nullptr);
            return r;
        }
        SegIndexPath plus(std::uint32_t bytes) const noexcept { return {parent, index, sub + bytes}; }
        XBUFFER_DETAIL_INLINE SegIndexPath copy() const noexcept { return {parent.copy(), index, sub}; }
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
        XBUFFER_DETAIL_INLINE bool write_find(const Anchor& a, const RootPath&, T*& result) const noexcept {
            if (a.ctl->plain_version != version) [[unlikely]] return false;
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

    template <class K>
    using lookup_key_t = std::conditional_t<std::is_base_of_v<XString, K>, std::string, K>;

    // The value of `key` in the map at `parent` (+ `sub` bytes into the
    // entry). The index is a hint, checked against the key on every access.
    template <class Parent, class Map>
    struct KeyPath {
        using K = typename Map::key_type;
        using Entry = typename Map::value_type;
        Parent parent;
        lookup_key_t<K> key{};
        mutable std::uint32_t hint = 0;
        std::uint32_t sub = 0;

        XBUFFER_DETAIL_INLINE char* resolve(char* base) const noexcept {
            char* at = parent.resolve(base);
            if (!at) [[unlikely]] return nullptr;
            auto* map = reinterpret_cast<Map*>(at);
            const std::uint32_t n = map->size_;
            if (n == 0) return nullptr;
            Entry* items = fixed_detail::resolve_rel32_live<Entry>(&map->data_delta, map->data_delta);
            if (hint >= n || !(items[hint].first == key)) [[unlikely]] {
                auto it = map->find(key);
                if (it == map->end()) return nullptr;
                hint = static_cast<std::uint32_t>(std::to_address(it) - items);
            }
            return reinterpret_cast<char*>(items + hint) + sub;
        }
        KeyPath plus(std::uint32_t bytes) const noexcept { return {parent, key, hint, sub + bytes}; }
        KeyPath copy() const noexcept { return {parent.copy(), key, hint, sub}; }
    };

    // The most elements a container of E can hold (XVectorCore::max_size).
    template <class E>
    inline constexpr std::size_t max_elements = (XBufferCore::MAX_PAYLOAD - 8u) / sizeof(E);

    // A batch source that lives in the payload is copied out first (the
    // payload may move or the block be retired by the batch itself): the
    // source to read, or null (host_allocation_failed recorded).
    template <class X>
    const X* outside_payload(const Anchor& a, const X* src, std::size_t count, std::vector<X>& keep) noexcept {
        auto* core = a.ctl->core;
        if (!src || count == 0 || !core) return src;
        const auto lo = reinterpret_cast<std::uintptr_t>(a.ctl->base);
        const auto at = reinterpret_cast<std::uintptr_t>(src);
        if (at < lo || at - lo >= core->get_buffer().size()) return src;
        XBUFFER_TRY {
            keep.assign(src, src + count);
        } XBUFFER_CATCH(...) {
            a.fail(XErrc::host_allocation_failed);
            return nullptr;
        }
        return keep.data();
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
        return a.run_allocating(new_cap * sizeof(E) + alignof(E) + 24u, [&](char* base) {
            if (C* w = reinterpret_cast<C*>(path.resolve(base))) w->reserve(new_cap);
        });
    }

    // Element `index` of the C array of N elements E at `parent` (+ `sub`
    // bytes into it); an index past the end names nothing.
    template <class Parent, class E, std::uint32_t N>
    struct ArrayPath {
        Parent parent;
        std::size_t index = 0;
        std::size_t sub = 0;
        XBUFFER_DETAIL_INLINE char* resolve(char* base) const noexcept {
            if (index >= N) [[unlikely]] return nullptr;
            char* at = parent.resolve(base);
            if (!at) [[unlikely]] return nullptr;
            return at + index * sizeof(E) + sub;
        }
        ArrayPath plus(std::uint32_t bytes) const noexcept { return {parent, index, sub + bytes}; }
        ArrayPath copy() const noexcept { return {parent.copy(), index, sub}; }
    };

    enum class Kind { value, record, string, vector, set, map, array, optional, variant, seg_vector };

    template <class E> std::true_type is_vec_test(const XVectorCore<E>*);
    std::false_type is_vec_test(...);
    template <class E> std::true_type is_set_test(const XSet<E>*);
    std::false_type is_set_test(...);
    template <class K, class V> std::true_type is_map_test(const XMap<K, V>*);
    std::false_type is_map_test(...);

    template <class T>
    consteval Kind kind_of() {
        if constexpr (std::is_base_of_v<XString, T>) return Kind::string;
        else if constexpr (detail::is_seg_vector_v<T>) return Kind::seg_vector;
        else if constexpr (decltype(is_map_test(static_cast<T*>(nullptr)))::value) return Kind::map;
        else if constexpr (decltype(is_set_test(static_cast<T*>(nullptr)))::value) return Kind::set;
        else if constexpr (decltype(is_vec_test(static_cast<T*>(nullptr)))::value) return Kind::vector;
        else if constexpr (detail::is_xoptional_v<T>) return Kind::optional;
        else if constexpr (detail::is_xvariant_v<T>) return Kind::variant;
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
    // Common state of every proxy: the lineage and the path.
    template <class T, class Path>
    struct RefBase {
        Anchor a;
        Path path;

        RefBase() noexcept = default;
        RefBase(const Anchor& anchor, const Path& p) noexcept : a(anchor), path(p) {}

        // The object, or null (stale, out of range, missing key).
        XBUFFER_DETAIL_INLINE T* get_ptr() noexcept {
            return a.template at<T>(path);
        }
        XBUFFER_DETAIL_INLINE const T* get_ptr() const noexcept {
            return const_cast<RefBase*>(this)->get_ptr();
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

        template <class M>
        XRef<M, Path> member_at(std::uint32_t offset) const noexcept {
            return XRef<M, Path>(a, path.plus(offset));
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
            BatchExit exit{a.ctl};
            if (const XErrc e = detail::run_fail_soft([&] { f(*p); }); e != XErrc::ok) [[unlikely]] a.fail(e);
            // f wrote through a plain reference: a touch log gets the whole
            // object and every block it reaches.
            if (hooked(a)) [[unlikely]] touch_value(a, *p);
            return a.ctl->sticky == XErrc::ok;
        }

    private:
        struct BatchExit {
            detail::XCtl* ctl;
            ~BatchExit() { XBufferCore::pin_exit(ctl); }
        };
        // Resolves, makes room, pins: the object, or null (nothing pinned).
        XBUFFER_DETAIL_NOINLINE T* batch_enter(std::size_t expected_growth) noexcept {
            char* const base = a.sync_write();
            if (!base || a.ctl->sticky != XErrc::ok) return nullptr;
            auto* core = a.ctl->core;
            if (!core || !path.resolve(base)) {
                a.miss();
                return nullptr;
            }
            if (expected_growth != 0 && !core->pinned() && !a.room(expected_growth)) {
                XErrc room = expected_growth > XBufferCore::MAX_PAYLOAD
                    ? XErrc::capacity_exceeded
                    : core->make_room(static_cast<XBufferCore::size_type>(expected_growth));
                if (room == XErrc::capacity_exceeded && expected_growth <= XBufferCore::MAX_PAYLOAD)
                    room = core->relayout_for_room(static_cast<XBufferCore::size_type>(expected_growth));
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
    // A hooked operation failed after it may have written: the next delta
    // compares everything.
    inline void touches_lost(const Anchor& a) noexcept {
        if (XBufferCore* core = touching(a)) detail::proxy_touch_lost(*core);
    }
    // Before a hooked container write inside a transaction: the head and
    // elements [first, end) of the current block (end at most the
    // capacity). An operation that may regrow saves from element 0: the
    // move empties the old block, and a block grown in place at the
    // payload's end writes past the old size.
    template <class C>
    XBUFFER_DETAIL_NOINLINE void save_elements_tx(Anchor a, const C* c, std::size_t first, std::size_t end,
                                                  bool regrow) noexcept {
        using E = typename C::value_type;
        if (!c) return;
        save_in_tx(a.ctl, c, sizeof(C));
        if (c->data_delta == 0) return;
        if (regrow) {
            first = 0;
            end = (std::max)(end, std::size_t(c->size_));
        }
        end = (std::min)(end, std::size_t(c->capacity_));
        if (end > first)
            save_in_tx(a.ctl, fixed_detail::resolve_rel32_live<const E>(&c->data_delta, c->data_delta) + first,
                       (end - first) * sizeof(E));
    }
    template <class C>
    XBUFFER_DETAIL_INLINE void save_elements(const Anchor& a, const C* c, std::size_t first, std::size_t end,
                                             bool regrow) noexcept {
        if (a.ctl->hooks & detail::XCtl::hook_tx) [[unlikely]] save_elements_tx(a.copy(), c, first, end, regrow);
    }
} // namespace proxy_detail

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
    XRef(const XRef&) noexcept = default;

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
// and returns the value proxy; emplace(v), set(v) and `= v` assign through it.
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
    using value_ref = XRef<V, Path>;
    using Base::Base;
    XRef(const XRef&) noexcept = default;

    bool has_value() const noexcept {
        const T* p = Base::get_ptr();
        return p && p->has_value();
    }
    // The state, not whether the proxy names an object (that is valid()).
    explicit operator bool() const noexcept { return has_value(); }
    // The value (T{} when absent); never changes the state.
    XBUFFER_DETAIL_INLINE value_ref value() const noexcept {
        return Base::template member_at<V>(value_offset);
    }
    // Present with a fresh T{}: the value's proxy.
    value_ref emplace() noexcept {
        if (T* p = Base::get_ptr()) [[likely]] {
            const bool hooked = proxy_detail::hooked(Base::a);
            if (hooked) [[unlikely]] proxy_detail::save(Base::a, p, sizeof(T));
            p->emplace();
            if (hooked) [[unlikely]] proxy_detail::touch(Base::a, p, sizeof(T));
        } else {
            Base::a.miss();
        }
        return value();
    }
    template <class U>
        requires(!std::is_base_of_v<proxy_detail::RefBase<T, Path>, std::remove_cvref_t<U>>)
    value_ref emplace(U&& u) noexcept {
        value_ref v = emplace();
        (void)assign_value(v, std::forward<U>(u));
        return v;
    }
    // emplace(u): false (no effect on the value, error recorded) when the
    // proxy names nothing or the value cannot be written.
    template <class U>
        requires(!std::is_base_of_v<proxy_detail::RefBase<T, Path>, std::remove_cvref_t<U>>)
    bool set(U&& u) noexcept {
        if (!Base::get_ptr()) [[unlikely]] {
            Base::a.miss();
            return false;
        }
        value_ref v = emplace();
        return assign_value(v, std::forward<U>(u));
    }
    template <class U>
        requires(!std::is_base_of_v<proxy_detail::RefBase<T, Path>, std::remove_cvref_t<U>>)
    XRef& operator=(U&& u) noexcept {
        (void)set(std::forward<U>(u));
        return *this;
    }
    // Absent, the value a fresh T{} (a container frees its block).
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

// ---- XVariant -----------------------------------------------------------------
// index(), empty() and holds<A>() read the index; get<A>() is the proxy of A when
// held, else one naming nothing. emplace<A>() holds A{args...} and returns its
// proxy; reset() empties. An XVariant owns no block, so none of these allocates
// or moves the buffer.
template <class T, class Path>
class XRef<T, Path, proxy_detail::Kind::variant> : public proxy_detail::RefBase<T, Path> {
    using Base = proxy_detail::RefBase<T, Path>;

public:
    using value_type = T;
    template <class A>
    using alternative_ref = XRef<A, Path>;
    using Base::Base;
    XRef(const XRef&) noexcept = default;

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
    // The alternative A, or a proxy that names nothing when A is not held.
    template <class A>
    alternative_ref<A> get() const noexcept {
        const T* p = Base::get_ptr();
        if (!p || !p->template holds<A>()) return alternative_ref<A>();
        return Base::template member_at<A>(0);
    }
    // Holds A{args...}: its proxy (one that names nothing, with the miss
    // recorded, when this proxy names nothing).
    template <class A, class... Args>
    alternative_ref<A> emplace(Args&&... args) noexcept {
        if (T* p = Base::get_ptr()) [[likely]] {
            const bool hooked = proxy_detail::hooked(Base::a);
            if (hooked) [[unlikely]] proxy_detail::save(Base::a, p, sizeof(T));
            p->template emplace<A>(std::forward<Args>(args)...);
            if (hooked) [[unlikely]] proxy_detail::touch(Base::a, p, sizeof(T));
            return Base::template member_at<A>(0);
        }
        Base::a.miss();
        return alternative_ref<A>();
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
    // small_block_max). Match block_growth_bytes: only Stable gives
    // credit for holes. Otherwise a tight tail must go through the same
    // growth/relayout preflight as a transactional or tracked writer.
    XBUFFER_DETAIL_NOINLINE inline void* first_block_slow(XBufferCore& owner, std::uint32_t bytes) noexcept {
        if (owner.growth_policy() != XGrowPolicy::Stable && !owner.has_room(bytes)) return nullptr;
        return owner.try_allocate_small(bytes);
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
    XRef(const XRef&) noexcept = default;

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
        const Done done = assign_other(Base::a.copy(), Base::path.copy(), value);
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
    template <class P2>
    XRef& operator=(const XRef<T, P2>& other) noexcept {
        // Copy first: the source may be in this buffer, which may move.
        const std::string value = other.copy();
        assign(value);
        return *this;
    }
    XRef& operator=(const XRef& other) noexcept {
        const std::string value = other.copy();
        assign(value);
        return *this;
    }
    bool append(std::string_view value) noexcept {
        if (T* p = Base::get_ptr()) [[likely]] {
            if (proxy_detail::hooked(Base::a)) [[unlikely]] {
                const Done done = write_hooked(Base::a.copy(), Base::path.copy(), value, true);
                Base::a.version = done.version;
                return done.ok;
            }
            const std::size_t total = std::size_t(p->size()) + value.size();
            if (fits(*p, total) || Base::a.room(append_bytes(*p, total))) [[likely]] {
                p->append(value);
                return true;
            }
        }
        const Done done = append_slow(Base::a.copy(), Base::path.copy(), value);
        Base::a.version = done.version;
        return done.ok;
    }
    XRef& operator+=(std::string_view value) noexcept {
        append(value);
        return *this;
    }
    void clear() noexcept {
        if (T* p = Base::get_ptr()) {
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
    }

private:
    template <typename> friend class XBuffer;
    static XBUFFER_DETAIL_INLINE bool fits(const T& s, std::size_t n) noexcept {
        return n <= (s.is_inline() || s.data_delta == 0 ? std::size_t(XString::inline_max)
                                                         : std::size_t(s.capacity()));
    }
    // Ordinary growth to n characters. Stable may spend more only if
    // already committed, or less when a single extent is tight.
    static XBUFFER_DETAIL_INLINE std::size_t append_capacity(const T& s, std::size_t n) noexcept {
        return (std::max)(n, 2u * std::size_t(s.capacity()));
    }
    // One zero and at most seven alignment bytes. Keep the tail check off
    // the fast path when a whole fresh block fits.
    static XBUFFER_DETAIL_INLINE std::size_t append_bytes(const T& s, std::size_t n) noexcept {
        return append_capacity(s, n) + 8u;
    }
    // A view into this payload is rebased when the payload moves (by its
    // offset, which a relayout does not keep: such an assignment is not
    // relayouted at the maximum).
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
        if (at >= base && at - base < core->get_buffer().size()) {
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
    static XBUFFER_DETAIL_NOINLINE Done assign_other(proxy_detail::Anchor a, Path path,
                                                     std::string_view value) noexcept {
        T* const p = a.template at<T>(path);
        if (!p) {
            a.miss();
            return {a.version, false};
        }
        if (proxy_detail::hooked(a)) return write_hooked(a, path, value, false);
        if (fits(*p, value.size()) || a.room(value.size() + 8u)) {
            p->assign(value);
            return {a.version, true};
        }
        return assign_slow(a, path, value);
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
        const Source src = locate(a, value);
        const auto op = [&](char* base) {
            if (T* p = reinterpret_cast<T*>(path.resolve(base))) p->assign(rebase(src, base));
        };
        const bool ok = src.inside ? a.run_allocating<false>(bytes, op) : a.run_allocating(bytes, op);
        return {a.version, ok};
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
        const std::size_t n = at_end ? std::size_t(was.size) + value.size() : value.size();
        if constexpr (Tx) save_chars_tx(a.copy(), *p, at_end ? was.size : 0u, (std::max)(std::size_t(was.size), n) + 1u);
        bool ok = true;
        if (fits(*p, n) || a.room(at_end ? append_bytes(*p, n) : n + 8u)) {
            if (at_end) p->append(value);
            else p->assign(value);
        } else {
            const Done done = at_end ? append_slow(a, path, value) : assign_slow(a, path, value);
            a.version = done.version;
            ok = done.ok;
        }
        if constexpr (!Tx)
            if (ok) touch_written(a, path, was, at_end ? was.size : 0u);
        return {a.version, ok};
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
        const auto target = fixed_detail::append_target(owner, *now, total, append_capacity(*now, total));
        const auto bytes = fixed_detail::growth_bytes(owner, *now, target);
        if (a.room(bytes)) {
            now->append(value);
            return {a.version, true};
        }
        const Source src = locate(a, value);
        const auto op = [&](char* base) {
            if (T* p = reinterpret_cast<T*>(path.resolve(base))) p->append(rebase(src, base));
        };
        const bool ok = src.inside ? a.run_allocating<false>(bytes, op) : a.run_allocating(bytes, op);
        return {a.version, ok};
    }
};

namespace proxy_detail {
    struct IterEnd {};
    // Iterator over a proxied vector or set: element `i` of the container,
    // valid across moves; it ends when `i` reaches the current size.
    template <class C, class Path, class Elem>
    class Iter {
    public:
        using value_type = Elem;
        using difference_type = std::ptrdiff_t;
        Iter() noexcept = default;
        Iter(const XRef<C, Path>& c, std::uint32_t i) noexcept : c_(c), i_(i) {}
        Elem operator*() const noexcept { return c_[i_]; }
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

// ---- C arrays (a field `int slots[2][3]`: u.slots()[1][2] = 5) ----------------
template <class T, class Path>
class XRef<T, Path, proxy_detail::Kind::array> : public proxy_detail::RefBase<T, Path> {
    using Base = proxy_detail::RefBase<T, Path>;
    using E = std::remove_extent_t<T>;
    static constexpr std::uint32_t N = static_cast<std::uint32_t>(std::extent_v<T>);
    using ElemPath = proxy_detail::ArrayPath<Path, E, N>;

public:
    using value_type = T;
    using element_ref = XRef<E, ElemPath>;
    using iterator = proxy_detail::Iter<T, Path, element_ref>;
    using Base::Base;

    static constexpr std::uint32_t size() noexcept { return N; }
    // Element i (an empty proxy past the end: reads give E{}, writes fail
    // with out_of_range).
    XBUFFER_DETAIL_INLINE element_ref operator[](std::uint32_t i) const noexcept {
        return element_ref(Base::a, ElemPath{Base::path, i, 0});
    }
    iterator begin() const noexcept { return iterator(*this, 0); }
    proxy_detail::IterEnd end() const noexcept { return {}; }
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
    // Makes no access: the cached size starts at 0 and, as always, is
    // compared with memory before it is used.
    XRef(const proxy_detail::Anchor& anchor, const Path& p) noexcept : Base(anchor, p) {}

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
    // Appends a copy of a record (strings and containers copied deeply).
    // `value` must not live in this buffer: pass a proxy for that.
    bool push_back(const E& value) noexcept requires (!plain) {
        return take(append_slow(head_.anchor(Base::a), Base::path.copy(), proxy_detail::deep_bytes(value),
                                [&](T& v) { v.push_back(value); }));
    }
    // Appends a copy of another proxy's element (it may live in this buffer).
    template <class P2>
    bool push_back(const XRef<E, P2>& value) noexcept {
        if constexpr (plain) {
            return push_back(value.get());
        } else {
            const E* src = proxy_detail::ptr_of(value);
            if (!src) return false;
            auto source = value;
            return take(append_slow(head_.anchor(Base::a), Base::path.copy(), proxy_detail::deep_bytes(*src), [&](T& v) {
                if (const E* s = proxy_detail::ptr_of(source)) v.push_back(*s);
            }));
        }
    }
    // Appends a value-initialized element and returns its proxy. Inside
    // the capacity this allocates nothing (an empty record owns no blocks).
    XBUFFER_DETAIL_INLINE element_ref emplace_back() noexcept {
        T* v;
        if (head_.write_find(Base::a, Base::path, v)) [[likely]] {
            if (v->size_ != csize_) [[unlikely]] csize_ = reload_size(v);
            if (csize_ < v->capacity_) [[likely]] {
                v->size_ = csize_;
                (void)v->emplace_back();
                ++csize_;
                return element_ref(head_.anchor(Base::a), ElemPath{Base::path, csize_ - 1u, 0});
            }
        }
        return emplace_other();
    }
    // emplace_back() off its plain path (see push_other).
    XBUFFER_DETAIL_INLINE element_ref emplace_other() noexcept {
        T* const v = head_.find(Base::a, Base::path);
        if (!v) [[unlikely]] {
            missing();
            return element_ref();
        }
        if (head_.hooked(Base::a)) [[unlikely]] {
            if (!take(emplace_hooked(head_.anchor(Base::a), Base::path.copy()))) return element_ref();
        } else {
            if (v->size_ != csize_) [[unlikely]] csize_ = reload_size(v);
            if (csize_ < v->capacity_) [[likely]] {
                v->size_ = csize_;
                (void)v->emplace_back();
                ++csize_;
            } else if (!try_first(*v) && !grow_emplace()) {
                return element_ref();
            }
        }
        return element_ref(head_.anchor(Base::a), ElemPath{Base::path, csize_ - 1u, 0});
    }
    template <class... Args>
    element_ref emplace_back(Args&&... args) noexcept requires (sizeof...(Args) > 0) {
        const std::size_t extra = (std::size_t(0) + ... + proxy_detail::deep_bytes(args));
        if (!take(append_slow(head_.anchor(Base::a), Base::path.copy(), extra,
                              [&](T& v) { (void)v.emplace_back(std::forward<Args>(args)...); })))
            return element_ref();
        return (*this)[csize_ - 1u];
    }
    void pop_back() noexcept {
        if (T* v = Base::get_ptr(); v && v->size_ != 0) {
            if (proxy_detail::hooked(Base::a)) [[unlikely]] return pop_back_hooked(v);
            v->pop_back();
            csize_ = v->size_;
        }
    }
    void clear() noexcept {
        if (T* v = Base::get_ptr()) {
            const Hook hook = hook_of(v);
            hook.save(Base::a, v, 0, v->size_, false);
            v->clear();
            csize_ = 0;
            hook.done(Base::a.copy(), Base::path.copy(), true, proxy_detail::Rewritten::removed(0));
        }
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
            hook.save(Base::a, v, n, v->size_, false);
            v->resize(n);
            csize_ = v->size_;
            hook.done(Base::a.copy(), Base::path.copy(), true, proxy_detail::Rewritten::removed(n));
            return true;
        }
        hook.save(Base::a, v, v->size_, n, n > v->capacity_);
        // Scalar resize can extend in place. Record construction
        // stages a fresh run. Both grow to the requested count.
        std::size_t bytes = 0;
        if (n > v->capacity_) {
            auto& owner = *Base::a.ctl->core;
            if constexpr (std::is_scalar_v<E>) bytes = fixed_detail::growth_bytes(owner, *v, n);
            else bytes = fixed_detail::replacement_bytes(owner, *v, n);
        }
        const bool ok = Base::a.run_allocating(bytes, [&](char* base) {
            if (T* w = reinterpret_cast<T*>(Base::path.resolve(base))) w->resize(n);
        });
        csize_ = size();
        hook.done(Base::a.copy(), Base::path.copy(), ok, proxy_detail::Rewritten::appended());
        return ok;
    }
    // Removes element i (false past the end).
    bool erase(std::uint32_t i) noexcept {
        T* v = Base::get_ptr();
        if (!v || i >= v->size_) return false;
        const Hook hook = hook_of(v);
        hook.save(Base::a, v, i, v->size_, false);
        v->erase(v->begin() + i);
        csize_ = v->size_;
        hook.done(Base::a.copy(), Base::path.copy(), true, proxy_detail::Rewritten::removed(i));
        return true;
    }
    // Inserts before element i (i <= size).
    bool insert(std::uint32_t i, const E& value) noexcept {
        T* v = Base::get_ptr();
        if (!v) return missing();
        if (i > v->size_) {
            Base::a.fail(XErrc::out_of_range);
            return false;
        }
        const E copy = value_copy(value);
        return take(append_slow(head_.anchor(Base::a), Base::path.copy(), proxy_detail::deep_bytes(value), [&](T& w) {
            w.insert(w.begin() + i, copy);
        }, proxy_detail::Rewritten::inserted(i)));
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
    // Appends copies of records (strings and containers copied deeply). The
    // values must not live in this buffer.
    bool append(std::span<const E> values) noexcept requires (!plain) {
        std::size_t extra = std::size_t(values.size()) * sizeof(E);
        for (const E& value : values) extra += proxy_detail::deep_bytes(value);
        return take(append_slow(head_.anchor(Base::a), Base::path.copy(), extra, [&](T& w) {
            w.reserve(std::size_t(w.size_) + values.size());
            for (const E& value : values) w.push_back(value);
        }, proxy_detail::Rewritten::appended(), values.size()));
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

    static E value_copy(const E& value) noexcept requires plain { return value; }
    static const E& value_copy(const E& value) noexcept requires (!plain) { return value; }

    static XBUFFER_DETAIL_NOINLINE char32_t reload_size(const T* v) noexcept { return v->size_; }

    XBUFFER_DETAIL_INLINE bool missing() const noexcept {
        Base::a.miss();
        return false;
    }
    struct Grow {
        std::uint64_t version;
        char32_t csize;
        bool ok;
    };
    // Unhooked and full. Only install first storage when construction
    // cannot fail or need a binding. No growth or callback during allocation,
    // so v stays live. Use the same count and array lifetime as reserve.
    XBUFFER_DETAIL_NOINLINE bool try_first(T& v) noexcept {
        if constexpr (alignof(E) <= 8 && sizeof(E) <= XBufferCore::small_block_max / 4 &&
                      !fixed_detail::default_construct_reads_binding<E>() &&
                      detail::reflect_default_init_nothrow<E, fixed_detail::allocator_ref>()) {
            if (v.capacity_) return false;
            constexpr auto count = fixed_detail::first_capacity<E>();
            const auto bytes = fixed_detail::block_bytes_of(count * sizeof(E));
            void* raw = proxy_detail::first_block(Base::a, bytes);
            if (!raw) return false;
            auto* fresh = detail::begin_dynamic_array<E>(raw, count);
            fixed_detail::set_rel32_in_payload(v.data_delta, &v.data_delta, fresh);
            v.capacity_ = count;
            (void)v.emplace_back();
            csize_ = 1;
            return true;
        }
        return false;
    }
    // All remaining cases preflight growth, including possible relocation.
    XBUFFER_DETAIL_INLINE bool grow_emplace() noexcept {
        return take(append_slow<true>(head_.anchor(Base::a), Base::path.copy(), 0, [](T& w) { (void)w.emplace_back(); }));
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
            if (tx) [[unlikely]] proxy_detail::save_elements_tx(a.copy(), v, first, end, regrow);
        }
        XBUFFER_DETAIL_INLINE void done(proxy_detail::Anchor a, Path path, bool ok, proxy_detail::Rewritten r) const noexcept {
            if (!on) [[likely]] return;
            if (ok) proxy_detail::touch_elements<T>(a, path, was, r);
            else proxy_detail::touches_lost(a);
        }
    };
    // pop_back() with hooks (one test on the path without them).
    XBUFFER_DETAIL_NOINLINE void pop_back_hooked(T* v) noexcept {
        const Hook hook = hook_of(v);
        hook.save(Base::a, v, v->size_ - 1u, v->size_, false);
        v->pop_back();
        csize_ = v->size_;
        hook.done(Base::a.copy(), Base::path.copy(), true, proxy_detail::Rewritten::removed(csize_));
    }
    static XBUFFER_DETAIL_INLINE Hook hook_at(const proxy_detail::Anchor& a, const T* v) noexcept {
        if (!proxy_detail::hooked(a)) [[likely]] return {};
        const std::uint16_t hooks = a.ctl->hooks;
        if (!hooks) return {};
        if (hooks & detail::XCtl::hook_tx) [[unlikely]] return {false, true, {}};
        return {true, false, proxy_detail::shape_of(v, a.ctl->base)};
    }
    XBUFFER_DETAIL_INLINE Hook hook_of(const T* v) const noexcept { return hook_at(Base::a, v); }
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
        if (v->size_ >= v->capacity_) return append_slow<true>(a, path, 0, [](T& w) { (void)w.emplace_back(); });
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
        });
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
        });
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
        std::vector<E> copy;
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
            w->reserve(new_cap);
            E* at = fixed_detail::resolve_rel32_live<E>(&w->data_delta, w->data_delta) + w->size_;
            if (src) std::memcpy(at, src, count * sizeof(E));
            else std::fill_n(at, count, value);
            w->size_ = static_cast<char32_t>(std::size_t(w->size_) + count);
        });
        hook.done(a, path, ok, replace ? proxy_detail::Rewritten::all() : proxy_detail::Rewritten::appended());
        const T* w = a.template at<const T>(path);
        return {a.version, w ? w->size_ : char32_t(0), ok};
    }
    template <bool DefaultEmplace = false, class Op>
    static XBUFFER_DETAIL_NOINLINE Grow append_slow(proxy_detail::Anchor a, Path path, std::size_t extra, Op&& op,
                                                    proxy_detail::Rewritten rewritten =
                                                        proxy_detail::Rewritten::appended(),
                                                    std::size_t count = 1) noexcept {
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
        const bool ok = a.run_allocating(bytes, [&](char* base) {
            if (T* w = reinterpret_cast<T*>(path.resolve(base))) op(*w);
        });
        hook.done(a, path, ok, rewritten);
        const T* w = a.template at<const T>(path);
        return {a.version, w ? w->size_ : char32_t(0), ok};
    }
};

// ---- XSegVector ----------------------------------------------------------------
namespace proxy_detail {
    // A segmented vector before a hooked operation: payload offsets of its
    // first block (the direct block or extent 0), its tail extent and its
    // directory, the tail's index, the extent count and the size (offsets
    // 0: none).
    struct SegShape {
        std::size_t first = 0;
        std::size_t tail = 0;
        std::size_t dir = 0;
        std::uint32_t tail_index = 0;
        std::uint32_t extents = 0;
        std::uint32_t size = 0;
    };
    template <class C>
    SegShape seg_shape_of(const C* c, const char* base) noexcept {
        if (!c) return {};
        SegShape s;
        s.size = static_cast<std::uint32_t>(c->size_);
        if (c->dir_delta == 0) return s;
        auto* const v = const_cast<C*>(c);
        const auto offset = [&](const void* p) noexcept {
            return static_cast<std::size_t>(static_cast<const char*>(p) - base);
        };
        if (!c->is_indexed()) {
            s.first = offset(v->block());
            return s;
        }
        const std::int32_t* const dir = v->directory();
        s.dir = offset(dir);
        s.extents = C::count_of(dir);
        s.first = offset(C::extent_of(dir, 0));
        s.tail_index = c->tail_index();
        s.tail = offset(C::extent_of(dir, s.tail_index));
        return s;
    }
    // f(p, bytes) for each contiguous run of elements [first, end) (end at
    // most the allocated capacity), extent by extent.
    template <class C, class F>
    void seg_runs(const C* c, std::size_t first, std::size_t end, F&& f) noexcept {
        using E = typename C::value_type;
        if (c->dir_delta == 0) return;
        end = (std::min)(end, std::size_t(c->capacity()));
        if (first >= end) return;
        auto* const v = const_cast<C*>(c);
        if (!c->is_indexed()) {
            f(static_cast<const void*>(v->block() + first), (end - first) * sizeof(E));
            return;
        }
        const std::int32_t* const dir = v->directory();
        while (first < end) {
            const std::size_t k = first >> C::extent_shift;
            const std::size_t run_end = (std::min)(end, (k + 1u) << C::extent_shift);
            const E* const p = C::extent_of(dir, static_cast<std::uint32_t>(k)) + (first & (C::extent_elements - 1u));
            f(static_cast<const void*>(p), (run_end - first) * sizeof(E));
            first = run_end;
        }
    }
    // Before a hooked write inside a transaction: the head, elements
    // [first, end) and, for an operation that may change the layout
    // (`structural`), the directory and the block or tail extent it may
    // regrow, move or release. The allocator saves its own writes.
    template <class C>
    XBUFFER_DETAIL_NOINLINE void save_seg_tx(Anchor a, const C* c, std::size_t first, std::size_t end,
                                             bool structural) noexcept {
        if (!c) return;
        save_in_tx(a.ctl, c, sizeof(C));
        if (c->dir_delta == 0) return;
        seg_runs(c, first, end, [&](const void* p, std::size_t bytes) noexcept { save_in_tx(a.ctl, p, bytes); });
        if (!structural) return;
        auto* const v = const_cast<C*>(c);
        if (!c->is_indexed()) {
            save_in_tx(a.ctl, v->block(), C::bytes_for(static_cast<std::uint32_t>(c->capacity_)));
            return;
        }
        const std::int32_t* const dir = v->directory();
        const std::uint32_t n = C::count_of(dir);
        save_in_tx(a.ctl, dir, C::dir_bytes_for(n));
        const std::uint32_t tail = c->tail_index();
        save_in_tx(a.ctl, C::extent_of(dir, tail), c->extent_bytes_at(tail, n));
    }
    // After a hooked operation: the head, the rewritten elements, the
    // blocks of the new ones and, after a layout change, the directory (a
    // new one whole; else its count and the entries between the old and
    // the new last one, which a growth step, a completed or released tail
    // and shrink_to_fit rewrite) and the live elements of any block that
    // moved. An append that adds an extent touches a few words, not the
    // directory.
    template <class C, class P>
    XBUFFER_DETAIL_NOINLINE void touch_seg(Anchor a, P path, SegShape was, Rewritten r, bool structural) noexcept {
        using E = typename C::value_type;
        if (!touching(a)) return;
        char* const base = a.sync();
        const C* c = base ? reinterpret_cast<const C*>(path.resolve(base)) : nullptr;
        if (!c) return;
        touch(a, c, sizeof(C));
        if (c->dir_delta == 0) return;
        auto* const v = const_cast<C*>(c);
        const std::uint32_t n = static_cast<std::uint32_t>(c->size_);
        const auto at = [&](std::uint32_t i, std::uint32_t larger) noexcept {
            return i == Rewritten::old_size ? was.size : i == Rewritten::new_size ? larger : i;
        };
        const auto touch_run = [&](const void* p, std::size_t bytes) noexcept { touch(a, p, bytes); };
        const auto offset = [&](const void* p) noexcept {
            return static_cast<std::size_t>(static_cast<const char*>(p) - base);
        };
        std::uint32_t first = at(r.first, n);
        std::uint32_t end = at(r.end, (std::max)(was.size, n));
        if (structural) {
            if (!c->is_indexed()) {
                // The block moved: every element.
                if (offset(v->block()) != was.first) {
                    first = 0;
                    end = (std::max)(end, n);
                }
            } else {
                const std::int32_t* const dir = v->directory();
                const std::uint32_t count = C::count_of(dir);
                if (offset(dir) != was.dir || was.extents == 0) {
                    touch(a, dir, C::dir_bytes_for(count));
                } else {
                    const std::uint32_t lo = (std::min)(count, was.extents) - 1u;
                    const std::uint32_t hi = (std::max)(count, was.extents);
                    touch(a, dir, 4u);
                    touch(a, dir + 1 + lo, std::size_t(hi - lo) * 4u);
                }
                const auto moved_extent = [&](std::uint32_t k) noexcept {
                    const std::uint32_t lo = k << C::extent_shift;
                    if (lo < n) seg_runs(c, lo, (std::min)(n, lo + C::extent_elements), touch_run);
                };
                // The direct block moved before it became extent 0, or a
                // short tail was completed into a fresh extent.
                if (was.first != 0 && offset(C::extent_of(dir, 0)) != was.first) moved_extent(0);
                if (was.tail != 0 && was.tail_index != 0 && was.tail_index < count &&
                    offset(C::extent_of(dir, was.tail_index)) != was.tail)
                    moved_extent(was.tail_index);
            }
        }
        seg_runs(c, first, end, touch_run);
        if constexpr (!std::is_trivially_copyable_v<E>) {
            const std::uint32_t fresh = at(r.fresh, n), fresh_end = at(r.fresh_end, n);
            for (std::uint32_t i = fresh; i < fresh_end && i < n; ++i) touch_reached(a, *v->slot_of(i));
        }
    }
} // namespace proxy_detail

// A segmented vector (XSegVector): the interface of the XVector proxy.
// Element i resolves through the head (and the directory in indexed mode)
// on every access; push_back's plain path writes at the tail like XVector's.
template <class T, class Path>
class XRef<T, Path, proxy_detail::Kind::seg_vector> : public proxy_detail::RefBase<T, Path> {
    using Base = proxy_detail::RefBase<T, Path>;
    using E = typename T::value_type;
    using ElemPath = proxy_detail::SegIndexPath<Path, T>;
    static constexpr bool plain = std::is_trivially_copyable_v<E>;

public:
    using value_type = T;
    using element_ref = XRef<E, ElemPath>;
    using iterator = proxy_detail::Iter<T, Path, element_ref>;

    XRef() noexcept = default;
    XRef(const proxy_detail::Anchor& anchor, const Path& p) noexcept : Base(anchor, p) {}

    std::uint32_t size() const noexcept {
        const T* v = Base::get_ptr();
        return v ? static_cast<std::uint32_t>(v->size_) : 0u;
    }
    std::uint32_t capacity() const noexcept {
        const T* v = Base::get_ptr();
        return v ? v->capacity() : 0u;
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
        if (v && i < v->size_) [[likely]] return (*v)[i];
        return E{};
    }
    XBUFFER_DETAIL_INLINE bool set(std::uint32_t i, const E& value) noexcept requires plain {
        T* v = Base::write_ptr();
        if (v && i < v->size_) [[likely]] {
            *v->slot_of(i) = value;
            return true;
        }
        return Base::a.take(set_other(Base::a.copy(), Base::path.copy(), i, value));
    }

    iterator begin() const noexcept { return iterator(*this, 0); }
    proxy_detail::IterEnd end() const noexcept { return {}; }

    // As XVector's push_back: one compare of the cached head, the size
    // checked against the tail's fill limit, the write at the tail.
    XBUFFER_DETAIL_INLINE bool push_back(E value) noexcept requires plain {
        T* v;
        if (!head_.write_find(Base::a, Base::path, v)) [[unlikely]]
            return take(push_other_of(Base::a.copy(), Base::path.copy(), head_, value));
        if (v->size_ != csize_) [[unlikely]] csize_ = reload_size(v);
        const auto i = csize_;
        if (i >= v->capacity_) [[unlikely]] {
            if (!v->is_indexed() || !push_next_extent(v, Base::a.ctl, value))
                return take(push_other_of(Base::a.copy(), Base::path.copy(), head_, value));
            csize_ = i + 1;
            return true;
        }
        *v->tail_slot(i) = value;
        v->size_ = csize_ = i + 1;
        return true;
    }
    // A full tail whose next extent is at hand (once per extent): nothing
    // moves, so the cached head stays. False: push_other decides.
    static XBUFFER_DETAIL_NOINLINE bool push_next_extent(T* v, detail::XCtl* ctl, E value) noexcept requires plain {
        if (ctl->sticky != XErrc::ok || !v->try_next_extent(*ctl->core)) return false;
        const auto i = v->size_;
        *v->tail_slot(i) = value;
        v->size_ = i + 1;
        return true;
    }
    struct Pushed {
        std::uint64_t version;
        T* at;
        char32_t csize;
        bool ok;
    };
    static XBUFFER_DETAIL_NOINLINE Pushed push_other_of(proxy_detail::Anchor a, Path path, proxy_detail::Head<T, Path> head,
                                                        E value) noexcept requires plain {
        XRef self(a, path);
        self.head_ = head;
        const bool ok = self.push_other(value);
        if constexpr (std::is_same_v<Path, proxy_detail::RootPath>) {
            if (auto* v = self.head_.find(self.Base::a, self.Base::path))
                return {self.head_.version, v, self.csize_, ok};
        }
        return {self.Base::a.version, nullptr, self.csize_, ok};
    }
    XBUFFER_DETAIL_INLINE bool push_other(E value) noexcept requires plain {
        T* const v = head_.find(Base::a, Base::path);
        if (!v) [[unlikely]] return missing();
        if (head_.hooked(Base::a)) [[unlikely]] return take(push_hooked(head_.anchor(Base::a), Base::path.copy(), value));
        csize_ = v->size_;
        if (csize_ < v->capacity_) [[likely]] {
            *v->tail_slot(csize_) = value;
            v->size_ = ++csize_;
            return true;
        }
        // Full, with the room in the committed payload: grown here.
        if (Base::a.room(v->next_growth_bytes())) [[likely]] {
            v->push_back(value);
            csize_ = v->size_;
            return true;
        }
        return take(push_slow(head_.anchor(Base::a), Base::path.copy(), value));
    }
    // Appends a copy of a record (strings and containers copied deeply).
    // `value` must not live in this buffer: pass a proxy for that.
    bool push_back(const E& value) noexcept requires (!plain) {
        return take(append_slow(head_.anchor(Base::a), Base::path.copy(), proxy_detail::deep_bytes(value),
                                [&](T& v) { v.push_back(value); }));
    }
    // Appends a copy of another proxy's element (it may live in this buffer).
    template <class P2>
    bool push_back(const XRef<E, P2>& value) noexcept {
        if constexpr (plain) {
            return push_back(value.get());
        } else {
            const E* src = proxy_detail::ptr_of(value);
            if (!src) return false;
            auto source = value;
            return take(append_slow(head_.anchor(Base::a), Base::path.copy(), proxy_detail::deep_bytes(*src), [&](T& v) {
                if (const E* s = proxy_detail::ptr_of(source)) v.push_back(*s);
            }));
        }
    }
    // Appends a value-initialized element and returns its proxy.
    XBUFFER_DETAIL_INLINE element_ref emplace_back() noexcept {
        T* v;
        if (head_.write_find(Base::a, Base::path, v)) [[likely]] {
            if (v->size_ != csize_) [[unlikely]] csize_ = reload_size(v);
            if (csize_ < v->capacity_) [[likely]] {
                (void)v->emplace_back();
                ++csize_;
                return element_ref(head_.anchor(Base::a), ElemPath{Base::path, csize_ - 1u, 0});
            }
        }
        return emplace_other();
    }
    XBUFFER_DETAIL_INLINE element_ref emplace_other() noexcept {
        T* const v = head_.find(Base::a, Base::path);
        if (!v) [[unlikely]] {
            missing();
            return element_ref();
        }
        if (head_.hooked(Base::a)) [[unlikely]] {
            if (!take(emplace_hooked(head_.anchor(Base::a), Base::path.copy()))) return element_ref();
        } else if (v->size_ < v->capacity_) {
            (void)v->emplace_back();
            csize_ = v->size_;
        } else if (!take(append_slow<true>(head_.anchor(Base::a), Base::path.copy(), 0,
                                           [](T& w) { (void)w.emplace_back(); }))) {
            return element_ref();
        }
        return element_ref(head_.anchor(Base::a), ElemPath{Base::path, csize_ - 1u, 0});
    }
    template <class... Args>
    element_ref emplace_back(Args&&... args) noexcept requires (sizeof...(Args) > 0) {
        const std::size_t extra = (std::size_t(0) + ... + proxy_detail::deep_bytes(args));
        if (!take(append_slow(head_.anchor(Base::a), Base::path.copy(), extra,
                              [&](T& v) { (void)v.emplace_back(std::forward<Args>(args)...); })))
            return element_ref();
        return (*this)[csize_ - 1u];
    }
    void pop_back() noexcept {
        if (T* v = Base::get_ptr(); v && v->size_ != 0) {
            if (proxy_detail::hooked(Base::a)) [[unlikely]] return pop_back_hooked(v);
            v->pop_back();
            csize_ = v->size_;
        }
    }
    void clear() noexcept { (void)resize(0); }
    // Room for n elements (above one extent: every extent allocated now).
    bool reserve(std::uint32_t n) noexcept {
        T* v = Base::get_ptr();
        if (!v) return missing();
        if (n <= v->capacity()) return true;
        if (n > T::max_size()) {
            Base::a.fail(XErrc::capacity_exceeded);
            return false;
        }
        return take(grow_to(Base::a.copy(), Base::path.copy(), n));
    }
    bool resize(std::uint32_t n) noexcept {
        T* v = Base::get_ptr();
        if (!v) return missing();
        if (n <= v->size_) {
            const Hook hook = hook_of(v);
            hook.save(Base::a, v, n, v->size_, true);
            v->truncate(n);
            csize_ = v->size_;
            hook.done(Base::a.copy(), Base::path.copy(), true, proxy_detail::Rewritten::removed(n), true);
            return true;
        }
        if (n > T::max_size()) {
            Base::a.fail(XErrc::capacity_exceeded);
            return false;
        }
        return take(resize_slow(Base::a.copy(), Base::path.copy(), n));
    }
    // Releases the extents after the tail (see XSegVector::shrink_to_fit).
    void shrink_to_fit() noexcept {
        if (T* v = Base::get_ptr()) {
            const Hook hook = hook_of(v);
            hook.save(Base::a, v, 0, 0, true);
            v->shrink_to_fit();
            csize_ = v->size_;
            hook.done(Base::a.copy(), Base::path.copy(), true, proxy_detail::Rewritten::none(), true);
        }
    }
    // Removes element i (false past the end).
    bool erase(std::uint32_t i) noexcept {
        T* v = Base::get_ptr();
        if (!v || i >= v->size_) return false;
        const Hook hook = hook_of(v);
        hook.save(Base::a, v, i, v->size_, true);
        v->erase(i);
        csize_ = v->size_;
        hook.done(Base::a.copy(), Base::path.copy(), true, proxy_detail::Rewritten::removed(i), true);
        return true;
    }

    // ---- batch operations: one resolve, at most one make_room.

    // Appends `values` (they may live in this buffer, even in this vector).
    bool append(std::span<const E> values) noexcept requires plain {
        return take(fill_slow(Base::a.copy(), Base::path.copy(), values.data(), values.size(), E{}, false));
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
        return take(fill_slow(Base::a.copy(), Base::path.copy(), nullptr, count, value, false));
    }
    // Replaces the elements with `values` (they may live in this buffer).
    bool assign(std::span<const E> values) noexcept requires plain {
        return take(fill_slow(Base::a.copy(), Base::path.copy(), values.data(), values.size(), E{}, true));
    }
    bool assign(std::initializer_list<E> values) noexcept requires plain {
        return assign(std::span<const E>(values.begin(), values.size()));
    }
    // Appends `count` value-initialized elements: the index of the first,
    // or npos on failure.
    static constexpr std::uint32_t npos = ~std::uint32_t(0);
    std::uint32_t emplace_n(std::uint32_t count) noexcept {
        const T* v = Base::get_ptr();
        if (!v) {
            missing();
            return npos;
        }
        const std::uint32_t first = v->size_;
        if (std::size_t(first) + count > T::max_size()) {
            Base::a.fail(XErrc::capacity_exceeded);
            return npos;
        }
        return resize(first + count) ? first : npos;
    }

private:
    char32_t csize_ = 0;
    proxy_detail::Head<T, Path> head_;

    static XBUFFER_DETAIL_NOINLINE char32_t reload_size(const T* v) noexcept { return v->size_; }

    XBUFFER_DETAIL_INLINE bool missing() const noexcept {
        Base::a.miss();
        return false;
    }
    struct Grow {
        std::uint64_t version;
        char32_t csize;
        bool ok;
    };
    XBUFFER_DETAIL_INLINE bool take(const Pushed& r) noexcept {
        Base::a.version = r.version;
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

    // A hooked operation: the shape before, the saves before (in a
    // transaction) and the touches after (or a touch log that no longer
    // knows, when it failed).
    struct Hook {
        bool on = false;
        bool tx = false;
        proxy_detail::SegShape was;
        XBUFFER_DETAIL_INLINE void save(const proxy_detail::Anchor& a, const T* v, std::size_t first, std::size_t end,
                                        bool structural) const noexcept {
            if (tx) [[unlikely]] proxy_detail::save_seg_tx(a.copy(), v, first, end, structural);
        }
        XBUFFER_DETAIL_INLINE void done(proxy_detail::Anchor a, Path path, bool ok, proxy_detail::Rewritten r,
                                        bool structural) const noexcept {
            if (!on) [[likely]] return;
            if (ok) proxy_detail::touch_seg<T>(a, path, was, r, structural);
            else proxy_detail::touches_lost(a);
        }
    };
    static XBUFFER_DETAIL_INLINE Hook hook_at(const proxy_detail::Anchor& a, const T* v) noexcept {
        if (!proxy_detail::hooked(a)) [[likely]] return {};
        const std::uint16_t hooks = a.ctl->hooks;
        if (!hooks) return {};
        if (hooks & detail::XCtl::hook_tx) [[unlikely]] return {false, true, {}};
        return {true, false, proxy_detail::seg_shape_of(v, a.ctl->base)};
    }
    XBUFFER_DETAIL_INLINE Hook hook_of(const T* v) const noexcept { return hook_at(Base::a, v); }

    XBUFFER_DETAIL_NOINLINE void pop_back_hooked(T* v) noexcept {
        const Hook hook = hook_of(v);
        hook.save(Base::a, v, v->size_ - 1u, v->size_, true);
        v->pop_back();
        csize_ = v->size_;
        hook.done(Base::a.copy(), Base::path.copy(), true, proxy_detail::Rewritten::removed(csize_), true);
    }
    // push_back / emplace_back() when hooked: in place or grown, touched.
    static XBUFFER_DETAIL_NOINLINE Grow push_hooked(proxy_detail::Anchor a, Path path, E value) noexcept {
        char* const base = a.sync();
        T* const v = base ? reinterpret_cast<T*>(path.resolve(base)) : nullptr;
        if (!v) return {a.version, 0, false};
        const Hook hook = hook_at(a, v);
        const bool full = v->size_ >= v->capacity_;
        hook.save(a, v, v->size_, std::size_t(v->size_) + 1u, full);
        bool ok = true;
        // Full: the next extent first, as push_back without hooks takes it
        // (the same image either way).
        if (!full || (a.ctl->sticky == XErrc::ok && v->try_next_extent(*a.ctl->core))) {
            *v->tail_slot(v->size_) = value;
            v->size_ = v->size_ + 1u;
        } else {
            const Grow g = push_slow(a, path, value);
            a.version = g.version;
            ok = g.ok;
        }
        hook.done(a, path, ok, proxy_detail::Rewritten::appended(), full);
        const T* w = a.template at<const T>(path);
        return {a.version, w ? w->size_ : char32_t(0), ok};
    }
    static XBUFFER_DETAIL_NOINLINE Grow emplace_hooked(proxy_detail::Anchor a, Path path) noexcept {
        char* const base = a.sync();
        T* const v = base ? reinterpret_cast<T*>(path.resolve(base)) : nullptr;
        if (!v) return {a.version, 0, false};
        if (v->size_ >= v->capacity_) return append_slow<true>(a, path, 0, [](T& w) { (void)w.emplace_back(); });
        const Hook hook = hook_at(a, v);
        hook.save(a, v, v->size_, std::size_t(v->size_) + 1u, false);
        (void)v->emplace_back();
        hook.done(a, path, true, proxy_detail::Rewritten::appended(), false);
        return {a.version, v->size_, true};
    }
    static XBUFFER_DETAIL_NOINLINE proxy_detail::Anchor::Wrote set_other(proxy_detail::Anchor a, Path path, std::uint32_t i,
                                                                         proxy_detail::arg_t<E> value) noexcept {
        T* const v = a.template at<T>(path);
        if (!v || i >= v->size_) [[unlikely]] {
            a.miss();
            return {a.version, false};
        }
        E* const slot = v->slot_of(i);
        if (proxy_detail::hooked(a)) return {a.version, proxy_detail::hooked_store_in<E>(a, slot, value)};
        *slot = value;
        return {a.version, true};
    }
    static XBUFFER_DETAIL_NOINLINE Grow push_slow(proxy_detail::Anchor a, Path path, E value) noexcept {
        T* v = a.template at<T>(path);
        if (!v) return {a.version, 0, false};
        const bool ok = a.run_allocating(v->next_growth_bytes(), [&](char* base) {
            if (T* w = reinterpret_cast<T*>(path.resolve(base))) w->push_back(value);
        });
        const T* w = a.template at<const T>(path);
        return {a.version, w ? w->size_ : char32_t(0), ok};
    }
    // reserve(n) past the capacity.
    static XBUFFER_DETAIL_NOINLINE Pushed grow_to(proxy_detail::Anchor a, Path path, std::uint32_t n) noexcept {
        T* const v = a.template at<T>(path);
        if (!v) return {a.version, nullptr, 0, false};
        const Hook hook = hook_at(a, v);
        hook.save(a, v, 0, 0, true);
        const bool ok = a.run_allocating(v->reserve_bytes(n), [&](char* base) {
            if (T* w = reinterpret_cast<T*>(path.resolve(base))) w->reserve(n);
        });
        hook.done(a.copy(), path.copy(), ok, proxy_detail::Rewritten::none(), true);
        T* const w = a.template at<T>(path);
        return {a.version, ok ? w : nullptr, w ? w->size_ : char32_t(0), ok};
    }
    // resize(n) above the size: value-initialized elements appended.
    static XBUFFER_DETAIL_NOINLINE Grow resize_slow(proxy_detail::Anchor a, Path path, std::uint32_t n) noexcept {
        T* const v = a.template at<T>(path);
        if (!v) return {a.version, 0, false};
        const Hook hook = hook_at(a, v);
        hook.save(a, v, v->size_, n, true);
        const bool ok = a.run_allocating(v->reserve_bytes(n), [&](char* base) {
            if (T* w = reinterpret_cast<T*>(path.resolve(base))) w->resize(n);
        });
        hook.done(a, path, ok, proxy_detail::Rewritten::appended(), true);
        const T* w = a.template at<const T>(path);
        return {a.version, w ? w->size_ : char32_t(0), ok};
    }
    // append / assign: `count` values from `src` (or copies of `value`
    // when src is null), appended or (replace) replacing. A source inside
    // the payload is copied out first: the payload may move.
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
        if (count > T::max_size() - n) {
            a.fail(XErrc::capacity_exceeded);
            return {a.version, v->size_, false};
        }
        std::vector<E> copy;
        if (src) {
            src = proxy_detail::outside_payload(a, src, count, copy);
            if (!src) return {a.version, v->size_, false};
        }
        const std::size_t target = n + count;
        const Hook hook = hook_at(a, v);
        hook.save(a, v, n, replace ? (std::max)(std::size_t(v->size_), target) : target, true);
        const bool ok = a.run_allocating(v->reserve_bytes(target), [&](char* base) {
            T* w = reinterpret_cast<T*>(path.resolve(base));
            if (!w) return;
            if (replace) w->truncate(0);
            w->reserve(target);
            // Run by run: each extent's part is one copy.
            std::size_t done = 0;
            while (done < count) {
                std::uint32_t at = w->size_;
                if (at == w->capacity_) {
                    w->push_back(src ? src[done] : value);  // moves the tail (no allocation: reserved)
                    ++done;
                    continue;
                }
                const std::size_t run = (std::min)(count - done, std::size_t(w->capacity_ - at));
                E* const slot = w->tail_slot(at);
                if (src) std::memcpy(static_cast<void*>(slot), src + done, run * sizeof(E));
                else std::fill_n(slot, run, value);
                w->size_ = static_cast<char32_t>(at + run);
                done += run;
            }
        });
        hook.done(a, path, ok, replace ? proxy_detail::Rewritten::all() : proxy_detail::Rewritten::appended(), true);
        const T* w = a.template at<const T>(path);
        return {a.version, w ? w->size_ : char32_t(0), ok};
    }
    template <bool DefaultEmplace = false, class Op>
    static XBUFFER_DETAIL_NOINLINE Grow append_slow(proxy_detail::Anchor a, Path path, std::size_t extra, Op&& op) noexcept {
        char* const base0 = a.sync_write();
        if (!base0) return {a.version, 0, false};
        T* v = reinterpret_cast<T*>(path.resolve(base0));
        if (!v) {
            a.miss();
            return {a.version, 0, false};
        }
        const std::size_t grow = v->size_ < v->capacity_ ? 0 : v->next_growth_bytes();
        const std::size_t bytes = DefaultEmplace ? grow : grow + extra;
        const Hook hook = hook_at(a, v);
        const bool full = v->size_ >= v->capacity_;
        hook.save(a, v, v->size_, std::size_t(v->size_) + 1u, full);
        const bool ok = a.run_allocating(bytes, [&](char* base) {
            if (T* w = reinterpret_cast<T*>(path.resolve(base))) op(*w);
        });
        hook.done(a, path, ok, proxy_detail::Rewritten::appended(), full);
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
    using Base::Base;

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
        bool inserted = false;
        const auto copy = value_copy(value);
        const std::size_t bytes = proxy_detail::grow_bytes<E>(s->capacity_) + proxy_detail::deep_bytes(value);
        (void)Base::a.run_allocating(bytes, [&](char* base) {
            if (T* w = reinterpret_cast<T*>(Base::path.resolve(base))) inserted = w->insert(copy).second;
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
        std::vector<E> keep;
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
    template <class Key>
    bool erase(const Key& key) noexcept {
        T* s = Base::get_ptr();
        if (!s) return false;
        if (proxy_detail::hooked(Base::a)) [[unlikely]] return erase_hooked(Base::a.copy(), Base::path.copy(), key);
        return s->erase(key) != 0;
    }
    void clear() noexcept {
        if (T* s = Base::get_ptr()) {
            if (proxy_detail::hooked(Base::a)) [[unlikely]] {
                const proxy_detail::Shape was = proxy_detail::shape_of(s, Base::a.ctl->base);
                proxy_detail::save_elements(Base::a, s, 0, s->size_, false);
                s->clear();
                proxy_detail::touch_elements<T>(Base::a.copy(), Base::path.copy(), was, proxy_detail::Rewritten::removed(0));
                return;
            }
            s->clear();
        }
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
        const proxy_detail::Shape was = proxy_detail::shape_of(s, base);
        if (proxy_detail::tx_of(a))
            proxy_detail::save_elements(a, s, index_of(s, value), std::size_t(s->size_) + 1u, s->size_ >= s->capacity_);
        bool inserted = false, ok = true, in_place = false;
        if constexpr (plain) {
            if (s->size_ < s->capacity_) {
                inserted = s->insert(E(value)).second;
                in_place = true;
            }
        }
        if (!in_place) {
            const auto copy = value_copy(value);
            const std::size_t bytes = proxy_detail::grow_bytes<E>(s->capacity_) + proxy_detail::deep_bytes(value);
            ok = a.run_allocating(bytes, [&](char* at) {
                if (T* w = reinterpret_cast<T*>(path.resolve(at))) inserted = w->insert(copy).second;
            });
        }
        if (!ok) {
            proxy_detail::touches_lost(a);
        } else if (inserted) {
            const T* w = a.template at<const T>(path);
            if (w) proxy_detail::touch_elements<T>(a, path, was, proxy_detail::Rewritten::inserted(index_of(w, value)));
        }
        return inserted;
    }
    template <class Key>
    static XBUFFER_DETAIL_NOINLINE bool erase_hooked(proxy_detail::Anchor a, Path path, const Key& key) noexcept {
        char* const base = a.sync();
        T* s = base ? reinterpret_cast<T*>(path.resolve(base)) : nullptr;
        if (!s) return false;
        const proxy_detail::Shape was = proxy_detail::shape_of(s, base);
        const std::uint32_t at = index_of(s, key);
        if (proxy_detail::tx_of(a) && s->contains(key)) proxy_detail::save_elements(a, s, at, s->size_, false);
        const bool erased = s->erase(key) != 0;
        if (erased) proxy_detail::touch_elements<T>(a, path, was, proxy_detail::Rewritten::removed(at));
        return erased;
    }
    template <class Arg>
    static auto value_copy(const Arg& value) noexcept {
        if constexpr (plain) return E(value);
        else if constexpr (std::is_convertible_v<const Arg&, std::string_view>) return std::string(std::string_view(value));
        else return std::cref(value);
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

    XRef() noexcept = default;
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
    // The value of `key`, or an empty proxy.
    template <class Key>
    mapped_ref find(const Key& key) const noexcept {
        const T* m = Base::get_ptr();
        if (!m) return mapped_ref();
        auto it = m->find(key);
        if (it == m->end()) return mapped_ref();
        return value_ref(LookupKey(key), static_cast<std::uint32_t>(std::to_address(it) - std::to_address(m->begin())));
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
        const Inserted r = emplace_slow(head_.anchor(Base::a), Base::path.copy(), key, std::forward<Args>(args)...);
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
            const std::size_t bytes = proxy_detail::grow_bytes<Entry>(m->capacity_) +
                                      proxy_detail::deep_bytes(key) + proxy_detail::deep_bytes(value);
            const LookupKey k(key);
            const bool hooked = proxy_detail::hooked(Base::a);
            const proxy_detail::Shape was = hooked ? proxy_detail::shape_of(m, Base::a.ctl->base) : proxy_detail::Shape{};
            if (hooked && proxy_detail::tx_of(Base::a)) [[unlikely]] {
                // Assigned: the value and its blocks; inserted: the entries
                // from the key's place.
                auto it = m->find(k);
                if (it != m->end()) proxy_detail::save_value(Base::a, it->second);
                else proxy_detail::save_elements(Base::a, m, index_of(m, k), std::size_t(m->size_) + 1u,
                                                 m->size_ >= m->capacity_);
            }
            const bool ok = Base::a.run_allocating(bytes, [&](char* base) {
                if (T* w = reinterpret_cast<T*>(Base::path.resolve(base)))
                    inserted = w->insert_or_assign(k, value).second;
            });
            csize_ = size();
            if (hooked) [[unlikely]] touch_keyed(Base::a.copy(), Base::path.copy(), was, ok, k, inserted, true);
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
        std::vector<Pair> keep;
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
        (void)try_emplace(key);
        return find(key);
    }
    template <class Key>
    bool erase(const Key& key) noexcept {
        T* m = Base::get_ptr();
        if (!m) return false;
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
        if (T* m = Base::get_ptr()) {
            const bool hooked = proxy_detail::hooked(Base::a);
            const proxy_detail::Shape was = hooked ? proxy_detail::shape_of(m, Base::a.ctl->base) : proxy_detail::Shape{};
            if (hooked) [[unlikely]] proxy_detail::save_elements(Base::a, m, 0, m->size_, false);
            m->clear();
            csize_ = 0;
            if (hooked) [[unlikely]]
                proxy_detail::touch_elements<T>(Base::a.copy(), Base::path.copy(), was, proxy_detail::Rewritten::removed(0));
        }
    }

    // Entry i in key order: key() and value() proxies.
    struct EntryRef {
        XRef<Entry, proxy_detail::IndexPath<Path, T>> entry;
        auto key() const noexcept { return entry.template member_at<K>(offsetof_first()); }
        auto value() const noexcept { return entry.template member_at<V>(offsetof_second()); }
        static std::uint32_t offsetof_first() noexcept { return proxy_detail::member_offset(&Entry::first); }
        static std::uint32_t offsetof_second() noexcept { return proxy_detail::member_offset(&Entry::second); }
    };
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
    // After a hooked insertion or assignment of `key`: the entries it
    // rewrote (or, when it failed, a touch log that no longer knows).
    template <class Key>
    static void touch_keyed(proxy_detail::Anchor a, Path path, const proxy_detail::Shape& was, bool ok, const Key& key,
                            bool inserted, bool assigned) noexcept {
        if (!ok) return proxy_detail::touches_lost(a);
        if (!inserted && !assigned) return;
        const T* m = a.template at<const T>(path);
        if (!m) return;
        const std::uint32_t at = index_of(m, key);
        proxy_detail::touch_elements<T>(a, path, was, inserted ? proxy_detail::Rewritten::inserted(at)
                                                               : proxy_detail::Rewritten::assigned(at));
    }
    template <class Key>
    static XBUFFER_DETAIL_NOINLINE bool erase_hooked(proxy_detail::Anchor a, Path path, const Key& key) noexcept {
        T* const m = a.template at<T>(path);
        if (!m) return false;
        const proxy_detail::Shape was = proxy_detail::shape_of(m, a.ctl->base);
        const std::uint32_t at = index_of(m, key);
        if (proxy_detail::tx_of(a) && m->contains(key)) proxy_detail::save_elements(a, m, at, m->size_, false);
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
        const proxy_detail::Shape was = proxy_detail::shape_of(m, a.ctl->base);
        if (proxy_detail::tx_of(a) && !m->contains(key))
            proxy_detail::save_elements(a, m, index_of(m, key), std::size_t(m->size_) + 1u, false);
        const bool inserted = m->try_emplace(key, value).second;
        touch_keyed(a, path, was, true, key, inserted, false);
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
        if (m->contains(key)) return {a.version, m->size_, false};
        const std::size_t bytes = proxy_detail::grow_bytes<Entry>(m->capacity_) + proxy_detail::deep_bytes(key) +
                                  (std::size_t(0) + ... + proxy_detail::deep_bytes(args));
        const bool hooked = proxy_detail::hooked(a);
        const proxy_detail::Shape was = hooked ? proxy_detail::shape_of(m, base0) : proxy_detail::Shape{};
        if (hooked && proxy_detail::tx_of(a)) [[unlikely]]
            proxy_detail::save_elements(a, m, index_of(m, key), std::size_t(m->size_) + 1u, m->size_ >= m->capacity_);
        bool inserted = false;
        const bool ok = a.run_allocating(bytes, [&](char* base) {
            if (T* w = reinterpret_cast<T*>(path.resolve(base)))
                inserted = w->try_emplace(key, std::forward<Args>(args)...).second;
        });
        if (hooked) [[unlikely]] touch_keyed(a, path, was, ok, key, inserted, false);
        const T* w = a.template at<const T>(path);
        return {a.version, w ? w->size_ : char32_t(0), inserted};
    }
};

} // namespace xbuffer

#endif
