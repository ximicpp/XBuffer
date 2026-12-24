#ifndef XBUFFER_HASH_MAP_HPP
#define XBUFFER_HASH_MAP_HPP

// XHashMap<K, V> (experimental; not included by xbuffer.hpp): a map whose
// inserts and erases cost the same at any size, where XMap moves the entries
// after the key. Not in key order. It is a record of two vectors, so checks,
// compact saves, deltas, clones and the schema hash take the paths of any
// record. Rules: docs/USER_GUIDE.md section 3.8.

#include "../xbuffer.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <string_view>

namespace xbuffer {
    template <class K, class V>
    struct XHashMap {
        static constexpr bool text = std::is_same_v<K, XString>;
        static_assert(text || ((std::is_integral_v<K> || std::is_enum_v<K>) && sizeof(K) <= 8),
                      "XHashMap: the key must be an integer, an enum or an XString");
        using key_type = K;
        using mapped_type = V;
        using value_type = XKeyValue<K, V>;
        using size_type = std::uint32_t;
        using iterator = typename XVector<value_type>::iterator;
        using const_iterator = typename XVector<value_type>::const_iterator;
        using key_arg = std::conditional_t<text, std::string_view, K>;  // how a key is passed

        // Goes before the wire signature: another hash function is another type.
        static constexpr char xbuffer_signature_tag[] = "xhashmap[h:fib64]";
        // Up to this many entries there is no index: a scan is as fast.
        static constexpr std::uint32_t scan_limit = 8;

        XVector<value_type> entries_;   // in insertion order, but an erase moves the last one into the hole
        // Open addressing, linear probing, no tombstones; a slot holds a
        // position + 1, 0 is empty. A power of two long, at most 3/4 full. Any
        // bytes are safe: a position is compared with the entry count, a probe
        // ends after one turn, another length uses its power of two below.
        XVector<std::uint32_t> index_;

        XHashMap() = default;
        XHashMap(const XHashMap&) = delete;  // cannot leave its buffer: read it there (const auto&) or copy it into std types; order with XVector::sort(), swap(); add with emplace_back()
        XHashMap(XHashMap&&) = delete;       // cannot leave its buffer: read it there (const auto&) or copy it into std types; order with XVector::sort(), swap(); add with emplace_back()
        XHashMap& operator=(const XHashMap& other) { return assign(other); }
        XHashMap& operator=(XHashMap&& other) { return assign(std::move(other)); }

        size_type size() const noexcept { return entries_.size(); }
        bool empty() const noexcept { return entries_.empty(); }
        iterator begin() noexcept { return entries_.data(); }
        iterator end() noexcept { return entries_.data() + size(); }
        const_iterator begin() const noexcept { return entries_.data(); }
        const_iterator end() const noexcept { return entries_.data() + size(); }

        iterator find(key_arg key) noexcept {
            return begin() + static_cast<std::ptrdiff_t>((std::min)(locate(key).position, size()));   // none: end()
        }
        const_iterator find(key_arg key) const noexcept { return const_cast<XHashMap*>(this)->find(key); }
        bool contains(key_arg key) const noexcept { return locate(key).position != none; }
        size_type count(key_arg key) const noexcept { return contains(key) ? 1u : 0u; }
        // The value of a key that is there, or XException (out_of_range).
        V& at(key_arg key) {
            const std::uint32_t at = locate(key).position;
            if (at != none) [[likely]] return entries_.data()[at].second;
            constexpr const char* message = "XHashMap::at: no such key; ask contains() or find() first";
#if XBUFFER_NO_EXCEPTIONS
            if (detail::soft_fail(XErrc::out_of_range, message)) return fixed_detail::soft_sink<V>();
#endif
            XBUFFER_THROW(XException(XErrc::out_of_range, message));
        }
        const V& at(key_arg key) const { return const_cast<XHashMap*>(this)->at(key); }

        // Insertions: one that fails leaves the map as it was, and the
        // arguments may lie in this map.
        template <class... Args>
        std::pair<iterator, bool> try_emplace(key_arg key, Args&&... args) {
            const Spot s = locate(key);
            if (s.position != none) return {begin() + static_cast<std::ptrdiff_t>(s.position), false};
            return append(s, key, std::forward<Args>(args)...);
        }
        template <class Value>
        std::pair<iterator, bool> insert_or_assign(key_arg key, Value&& value) {
            const Spot s = locate(key);
            if (s.position == none) return append(s, key, std::forward<Value>(value));
            const iterator at = begin() + static_cast<std::ptrdiff_t>(s.position);
            if constexpr (std::is_nothrow_assignable_v<V&, Value&&>) {
                at->second = std::forward<Value>(value);
            } else {
                auto build = [&](value_type* dst) { construct(dst, at->first, std::forward<Value>(value)); };
                tracked([&] { Entries::replace(entries_, s.position, build); });
            }
            touched([&](XBufferCore& core) { Touch::touch_owned_value(core, *at); });
            return {at, false};
        }
        V& operator[](key_arg key) {
            const iterator at = try_emplace(key).first;
#if XBUFFER_NO_EXCEPTIONS
            if (at == end()) [[unlikely]] return fixed_detail::soft_sink<V>();
#endif
            return at->second;
        }

        size_type erase(key_arg key) {
            const Spot s = locate(key);
            if (s.position == none) return 0;
            remove(s);
            return 1;
        }
        // Returns the same position: the last entry moved there, so a loop
        // `it = map.erase(it)` visits every entry.
        iterator erase(const_iterator pos) {
            const auto at = static_cast<std::uint32_t>(pos - const_iterator(begin()));
            if (at < size()) remove({at, slot_of(at)});
            return begin() + static_cast<std::ptrdiff_t>(at);
        }
        void clear() noexcept {
            touched([&](XBufferCore& core) { touch_block(core, entries_); touch_block(core, index_); });
            entries_.clear();
            index_.clear();
        }
        // Until the map holds n entries no insert moves one.
        void reserve(size_type n) {
            if (n > limit() && !rehash(n)) return;
            if (n <= entries_.capacity()) return;
            entries_.reserve(n);
            touched([&](XBufferCore& core) { touch_block(core, entries_); });
        }
        // Makes the index again from the entries, no longer than they need:
        // for content from an untrusted sender, whose index no check reads (a
        // wrong one hides keys). False: a key is there twice (find gives the
        // first). No room is a failure as in an insertion, and false.
        bool rebuild() {
            index_.clear();
            touched([](XBufferCore&) {});
            if (size() > scan_limit && !rehash(size())) return false;
            for (std::uint32_t i = 0; i < size(); ++i)
                if (locate(entries_.data()[i].first).position != i) return false;
            return true;
        }

        // The hash, part of the wire content: an integer without its sign
        // extension, a string's length and zero-padded little-endian words.
        static std::uint64_t hash(key_arg key) noexcept {
            constexpr std::uint64_t multiplier = 0x9e3779b97f4a7c15ull;
            if constexpr (text) {
                std::uint64_t h = key.size() * multiplier;
                const auto mix = [&](const char* p, std::size_t bytes) {
                    std::uint64_t word = 0;
                    std::memcpy(&word, p, bytes);
                    h = (h ^ (detail::host_big_endian ? detail::byteswap64(word) : word)) * multiplier;
                    h ^= h >> 32;
                };
                const char* p = key.data();
                std::size_t left = key.size();
                for (; left >= 8; left -= 8, p += 8) mix(p, 8);
                if (left != 0) mix(p, left);
                return h;
            } else {
                constexpr unsigned unused = 64u - 8u * sizeof(K);
                return (static_cast<std::uint64_t>(key) << unused >> unused) * multiplier;
            }
        }

    private:
        template <class, class, proxy_detail::Kind> friend class XRef;
        using Touch = detail::DeltaAccess;
        static constexpr std::uint32_t none = 0xFFFFFFFFu;
        static constexpr std::size_t no_slot = ~std::size_t(0);

        // Where a key is or goes. No slot: no index, or one (any bytes)
        // without an empty slot.
        struct Spot {
            std::uint32_t position;
            std::size_t slot;
        };
        // XVector's append and replacement that build the element in place: a
        // failure leaves the vector as it was, arguments may lie in it.
        struct Entries : XVectorCore<value_type> {
            using Core = XVectorCore<value_type>;
            template <class Build>
            static XBUFFER_DETAIL_INLINE void append(Core& v, Build& build) {
                (void)(v.*static_cast<iterator (Core::*)(Build&)>(&Entries::template append_after_last_construct<Build&>))(build);
            }
            template <class Build>
            static void replace(Core& v, std::uint32_t at, Build& build) {
                (v.*static_cast<void (Core::*)(std::uint32_t, Build&)>(&Entries::template replace_construct<Build&>))(at, build);
            }
        };

        // The most entries before the index has to grow.
        std::uint32_t limit() const noexcept {
            const std::uint32_t slots = std::bit_floor(std::uint32_t(index_.size()));
            return slots < 2 ? scan_limit : slots - slots / 4;
        }
        // For 2^b to 2^(b+1) - 1 slots 64 - b: a hash's own slot is its top b
        // bits, hash >> shift, and the mask is ~0 >> shift.
        unsigned shift() const noexcept { return unsigned(std::countl_zero(std::uint64_t(index_.size()))) + 1u; }
        std::size_t mask() const noexcept { return std::size_t(~std::uint64_t(0) >> shift()); }
        // The first slot from the hash's own that stops the probe, or no_slot
        // after one turn. (Two slots or more.)
        template <class Stop>
        XBUFFER_DETAIL_INLINE std::size_t probe(std::uint64_t h, Stop stop) const noexcept {
            const std::uint32_t* const t = index_.data();
            const std::size_t m = mask();
            std::size_t i = std::size_t(h >> shift());
            for (std::size_t left = m + 1; left != 0; --left, i = (i + 1) & m)
                if (stop(t[i])) return i;
            return no_slot;
        }
        XBUFFER_DETAIL_INLINE Spot locate(key_arg key) const noexcept {
            const value_type* const e = entries_.data();
            const std::uint32_t n = size();
            if (index_.size() < 2) {
                for (std::uint32_t i = 0; i < n; ++i)
                    if (key_arg(e[i].first) == key) return {i, no_slot};
                return {none, no_slot};
            }
            const std::size_t slot = probe(hash(key), [&](std::uint32_t p) {
                return p == 0 || (p <= n && key_arg(e[p - 1u].first) == key);
            });
            return {slot == no_slot ? none : index_.data()[slot] - 1u, slot};
        }
        std::size_t slot_of(std::uint32_t position) const noexcept {
            if (index_.size() < 2) return no_slot;
            const std::size_t slot = probe(hash(entries_.data()[position].first),
                                           [&](std::uint32_t p) { return p == 0 || p == position + 1u; });
            return slot == no_slot || index_.data()[slot] == 0 ? no_slot : slot;
        }
        // The slots of a new index for n entries: enough for those that are
        // there (the index of a received map may be too short for them), and
        // never fewer than now. More than 2^31 is as impossible as 2^31.
        std::size_t slots_for(std::uint32_t n) const noexcept {
            const std::uint64_t entries = (std::max)(n, std::uint32_t(size()));
            const std::uint64_t least = (std::max)(std::bit_floor(std::uint32_t(index_.size())), 16u);
            return std::size_t(std::clamp(std::bit_ceil((entries * 4u + 2u) / 3u), least, std::uint64_t(1) << 31));
        }
        // An index for n entries, made from the entries. False: no room,
        // nothing changed.
        XBUFFER_DETAIL_NOINLINE bool rehash(std::uint32_t n) {
            const std::size_t slots = slots_for(n);
            index_.resize(slots);
#if XBUFFER_NO_EXCEPTIONS
            if (index_.size() != slots) return false;
#endif
            std::uint32_t* const t = index_.data();
            std::memset(t, 0, slots * sizeof *t);
            for (std::uint32_t i = 0; i < size(); ++i)
                t[probe(hash(entries_.data()[i].first), [](std::uint32_t p) { return p == 0; })] = i + 1u;
            touched([&](XBufferCore& core) { touch_block(core, index_); });
            return true;
        }
        // Empties a slot. Each later one of its run moves back, unless that
        // is before its hash's own. Returns the slot left empty.
        std::size_t unlink(std::size_t hole) noexcept {
            std::uint32_t* const t = index_.data();
            const value_type* const e = entries_.data();
            const std::uint32_t n = size();
            const unsigned sh = shift();
            const std::size_t first = hole, m = mask();
            for (std::size_t j = (first + 1) & m; j != first && t[j] != 0 && t[j] <= n; j = (j + 1) & m) {
                const auto own = std::size_t(hash(e[t[j] - 1u].first) >> sh);
                if (((j - own) & m) < ((j - hole) & m)) continue;
                t[hole] = t[j];
                hole = j;
            }
            t[hole] = 0;
            return hole;
        }

        // A whole map. The index goes first and comes back last: a failure in
        // between hides no entry.
        template <class From>
        XHashMap& assign(From&& other) {
            if (this == &other) return *this;
            const value_type* const block = other.entries_.data();
            tracked([&] {
                index_.clear();
                entries_ = std::forward<From>(other).entries_;
                if (block != nullptr && entries_.data() == block) {   // moved: both maps lie in one payload
                    index_ = std::move(other.index_);
                    other.touched([](XBufferCore&) {});
                } else if (size() > scan_limit) {
                    (void)rehash(size());
                }
            });
            touched([&](XBufferCore& core) { Touch::touch_owned_value(core, *this); });
            return *this;
        }
        template <class Key, class... Args>
        void construct(value_type* dst, const Key& key, Args&&... args) {
            const auto alloc = entries_.element_binding();
            fixed_detail::construct_bound(&dst->first, alloc, key);
            XBUFFER_TRY {
                fixed_detail::construct_bound(&dst->second, alloc, std::forward<Args>(args)...);
            } XBUFFER_CATCH(...) {
                std::destroy_at(&dst->first);
                XBUFFER_RETHROW;
            }
            detail::scrub_implicit_padding(dst);
        }
        template <class... Args>
        std::pair<iterator, bool> append(Spot s, key_arg key, Args&&... args) {
            const std::uint32_t n = size();
            // The index first: grown without the new entry it is still right.
            if (n >= limit() || (s.slot == no_slot && index_.size() >= 2)) [[unlikely]] {
                if (!rehash(n + 1u)) return {end(), false};
                s = locate(key);
            }
            XBUFFER_SOFT_GROWTH_IF(n >= entries_.capacity(), &entries_,
                fixed_detail::grow_bytes<value_type>(entries_.capacity()) + fixed_detail::insert_extra<value_type>(key, args...),
                n + 1u, fixed_detail::insert_extra<value_type>(key, args...), {end(), false});
            const value_type* const before = entries_.data();
            auto build = [&](value_type* dst) { construct(dst, key, std::forward<Args>(args)...); };
            tracked([&] { Entries::append(entries_, build); });
#if XBUFFER_NO_EXCEPTIONS
            if (size() == n) return {end(), false};
#endif
            if (s.slot != no_slot) index_.data()[s.slot] = n + 1u;
            touched([&](XBufferCore& core) {
                if (entries_.data() != before) touch_block(core, entries_);
                Touch::touch_owned_value(core, entries_.data()[n]);
                if (s.slot != no_slot) Touch::touch_owned(core, index_.data() + s.slot, sizeof(std::uint32_t));
            });
            return {begin() + static_cast<std::ptrdiff_t>(n), true};
        }
        void remove(Spot s) {
            value_type* const e = entries_.data();
            const std::uint32_t last = size() - 1u;
            const std::size_t emptied = s.slot == no_slot ? no_slot : unlink(s.slot);
            const std::size_t moved = s.position == last ? no_slot : slot_of(last);
            if (moved != no_slot) index_.data()[moved] = s.position + 1u;
            if (s.position != last) {
                std::destroy_at(e + s.position);
                fixed_detail::relocate_construct(e + s.position, e[last]);
            }
            entries_.erase(begin() + static_cast<std::ptrdiff_t>(last));
            touched([&](XBufferCore& core) {
                const std::uint32_t* const t = index_.data();
                Touch::touch_owned(core, e + s.position, sizeof *e);
                Touch::touch_owned(core, e + last, sizeof *e);
                if (moved != no_slot) Touch::touch_owned(core, t + moved, sizeof *t);
                if (emptied == no_slot) return;
                if (emptied < s.slot) touch_block(core, index_);   // the run goes round the end
                else Touch::touch_owned(core, t + s.slot, (emptied + 1u - s.slot) * sizeof *t);
            });
        }

        // Marks for deltas with touched_only (docs/DELTA_SYNC.md section 1):
        // the heads and what `write` marks, when the buffer keeps a touch log.
        template <class Write>
        XBUFFER_DETAIL_INLINE void touched(Write write) const noexcept {
            if (XBufferCore* const core = Touch::touch_owner(this)) [[unlikely]] {
                Touch::touch_owned(*core, this, sizeof *this);
                write(*core);
            }
        }
        template <class E>
        static void touch_block(XBufferCore& core, const XVector<E>& v) noexcept {
            if (v.capacity() != 0) Touch::touch_owned(core, v.data(), std::size_t(v.capacity()) * sizeof(E));
        }
        // When op fails it may have written bytes that nobody marks: the next
        // delta then compares everything.
        template <class Op>
        void tracked(Op op) {
            const auto lost = [this] { if (auto* const core = Touch::touch_owner(this)) Touch::proxy_touch_lost(*core); };
            XBUFFER_TRY { op(); } XBUFFER_CATCH(...) { lost(); XBUFFER_RETHROW; }
#if XBUFFER_NO_EXCEPTIONS
            if (detail::soft_fail_failed()) [[unlikely]] lost();
#endif
        }
    };

    namespace proxy_detail {
        // The value of `key` in the XHashMap at `parent` (+ `sub` bytes into
        // the entry). The position is a hint, as in KeyPath.
        template <class Parent, class Map>
        struct HashPath {
            Parent parent;
            lookup_key_t<typename Map::key_type> key{};
            mutable std::uint32_t hint = 0;
            std::uint32_t sub = 0;

            template <bool Read = false>
            XBUFFER_DETAIL_INLINE char* resolve(char* base) const noexcept {
                auto* const map = reinterpret_cast<Map*>(parent.template resolve<Read>(base));
                if (!map) [[unlikely]] return nullptr;
                const auto& sought = key_value(key);
                if (hint >= map->size() || !(map->entries_.data()[hint].first == sought)) [[unlikely]] {
                    const auto it = map->find(sought);
                    if (it == map->end()) return nullptr;
                    hint = std::uint32_t(it - map->begin());
                }
                return reinterpret_cast<char*>(map->entries_.data() + hint) + sub;
            }
            HashPath plus(std::uint32_t bytes) const noexcept { return {parent, key, hint, sub + bytes}; }
            HashPath copy() const noexcept { return {parent.copy(), key, hint, sub}; }
        };
    } // namespace proxy_detail

    // The proxy, with the names of XMap's (docs/USER_GUIDE.md section 3.5), but
    // no get(key, fallback).
    template <class K, class V, class Path>
    class XRef<XHashMap<K, V>, Path, proxy_detail::Kind::record> : public proxy_detail::RefBase<XHashMap<K, V>, Path> {
        using T = XHashMap<K, V>;
        using Base = proxy_detail::RefBase<T, Path>;
        using Entry = typename T::value_type;
        using ValuePath = proxy_detail::HashPath<Path, T>;
        using LookupKey = proxy_detail::lookup_key_t<K>;
        using key_arg = typename T::key_arg;

    public:
        using value_type = T;
        using mapped_ref = XRef<V, ValuePath>;
        using Base::Base;
        // `a = b` makes `a` name b's map; on a temporary it would do nothing.
        XRef(const XRef&) = default;
        XRef(XRef&&) = default;
        XRef& operator=(const XRef&) & = default;
        XRef& operator=(const XRef&) && = delete;

        std::uint32_t size() const noexcept {
            const T* const m = Base::get_ptr();
            return m ? m->size() : 0u;
        }
        bool empty() const noexcept { return size() == 0; }
        bool contains(key_arg key) const noexcept { return position_of(key) != T::none; }
        // The value of `key`, or an empty proxy.
        mapped_ref find(key_arg key) const noexcept {
            const std::uint32_t at = position_of(key);
            return at == T::none ? mapped_ref() : value_ref(proxy_detail::kept_key<K>(key), at);
        }
        // Both true when inserted.
        template <class... Args>
        bool try_emplace(key_arg key, Args&&... args) noexcept {
            return write<false>(key, std::forward<Args>(args)...).second;
        }
        template <class Value>
        bool insert_or_assign(key_arg key, Value&& value) noexcept {
            return write<true>(key, std::forward<Value>(value)).second;
        }
        // The value of `key`, inserted value-initialized when absent.
        mapped_ref operator[](key_arg key) noexcept {
            LookupKey k = proxy_detail::kept_key<K>(key);   // it may lie in this map, whose entries move
            const std::uint32_t at = proxy_detail::key_failed(k) ? 0u : write<false>(proxy_detail::key_value(k)).first;
            return value_ref(std::move(k), at);
        }
        bool erase(key_arg key) noexcept {
            T* const m = Base::get_ptr();
            if (!m) {
                Base::a.miss();
                return false;
            }
            if (proxy_detail::tx_of(Base::a)) [[unlikely]] save_erase(*m, m->locate(key));
            return m->erase(key) != 0;
        }
        void clear() noexcept {
            T* const m = Base::get_ptr();
            if (!m) return Base::a.miss();
            proxy_detail::save_removed(Base::a, &m->entries_, 0, m->size());
            proxy_detail::save_elements(Base::a, &m->index_, 0, m->index_.size(), false);
            m->clear();
        }
        // Room for n entries (one regrow).
        bool reserve(std::uint32_t n) noexcept {
            const T* const m = Base::get_ptr();
            const Growth growth = m ? save_growth(*m, {T::none, T::no_slot}, n) : Growth();
            return Base::a.run_allocating(growth.entries + growth.other, [&](char* base) {
                if (T* const w = reinterpret_cast<T*>(Base::path.resolve(base))) w->reserve(n);
            }, [&] { return room_at_maximum(growth); });
        }
        // Entry i below size(), in the order of the entries.
        struct EntryRef {
            XRef<Entry, proxy_detail::IndexPath<Path, XVector<Entry>>> entry;
            auto key() const noexcept { return entry.template member_at<K>(proxy_detail::member_offset(&Entry::first)); }
            auto value() const noexcept { return entry.template member_at<V>(proxy_detail::member_offset(&Entry::second)); }
        };
        EntryRef entry(std::uint32_t i) const noexcept {
            return {{Base::a, {Base::path.plus(proxy_detail::member_offset(&T::entries_)), i, 0}}};
        }

    private:
        using Spot = typename T::Spot;

        std::uint32_t position_of(key_arg key) const noexcept {
            const T* const m = Base::get_ptr();
            return m ? m->locate(key).position : T::none;
        }
        mapped_ref value_ref(LookupKey key, std::uint32_t at) const noexcept {
            if (proxy_detail::key_failed(key)) [[unlikely]] Base::a.fail(XErrc::host_allocation_failed);
            if (at == T::none || proxy_detail::key_failed(key)) return mapped_ref();
            return mapped_ref(Base::a, ValuePath{Base::path, std::move(key), at, proxy_detail::member_offset(&Entry::second)});
        }
        // An insertion, or with Assign also an assignment: saved for a
        // rollback, room made, then the operation itself. Returns where the key
        // is now (none: a failure) and whether it was inserted.
        template <bool Assign, class... Args>
        std::pair<std::uint32_t, bool> write(key_arg key, Args&&... args) noexcept {
            const T* const m = Base::get_ptr();
            const Spot spot = m ? m->locate(key) : Spot{T::none, 0};
            if (!m) Base::a.miss();
            const bool present = spot.position != T::none;
            if (!m || (present && !Assign)) return {spot.position, false};
            Growth growth{m->size()};
            if (!present) growth = save_growth(*m, spot, m->size() + 1u);
            else proxy_detail::save_value(Base::a, m->entries_.data()[spot.position]);
            if (!present || !(std::is_nothrow_assignable_v<V&, Args&&> && ...))
                growth.other += fixed_detail::insert_extra<Entry>(key, args...);
            proxy_detail::Origin origin(Base::a);
            bool inserted = false;
            (void)Base::a.run_allocating(growth.entries + growth.other, [&](char* base) {
                const auto at = origin.at(base);
                T* const w = reinterpret_cast<T*>(Base::path.resolve(base));
                if (!w) return;
                if constexpr (Assign) inserted = w->insert_or_assign(at(key), at(std::forward<Args>(args))...).second;
                else inserted = w->try_emplace(at(key), at(std::forward<Args>(args))...).second;
            }, [&] { return origin.at_maximum(Base::a, [&] { return room_at_maximum(growth); }, key, args...); });
            return {inserted ? std::uint32_t(growth.n) - 1u : spot.position, inserted};
        }

        // An operation that makes n entries, and the bytes it allocates: for
        // the entries, and besides them.
        struct Growth {
            std::size_t n = 0, entries = 0, other = 0;
        };
        // When the maximum refuses them: the room it needs at least, as for
        // XMap (Anchor::room_at_maximum). The entries grow there, before the
        // map's own operation, so what that writes is marked here.
        XErrc room_at_maximum(const Growth& growth) noexcept {
            const T* m = Base::get_ptr();
            const Entry* const before = m ? m->entries_.data() : nullptr;
            const XErrc room = Base::a.template room_at_maximum<XVector<Entry>>(
                Base::path.plus(proxy_detail::member_offset(&T::entries_)), growth.n, growth.other);
            m = Base::get_ptr();
            if (m) m->touched([&](XBufferCore& core) { if (m->entries_.data() != before) T::touch_block(core, m->entries_); });
            return room;
        }
        // Before a map grows to n entries: saved for a rollback (the allocator
        // saves the blocks it takes and frees).
        Growth save_growth(const T& m, Spot spot, std::uint32_t n) const noexcept {
            const std::size_t now = m.entries_.capacity();
            const bool moves = n > now, rehashes = n > m.limit() || (spot.slot == T::no_slot && m.index_.size() >= 2);
            proxy_detail::save_elements(Base::a, &m.entries_, m.size(), n, moves);
            const std::size_t slots = m.slots_for(n);
            proxy_detail::save_elements(Base::a, &m.index_, spot.slot, rehashes ? slots : spot.slot + 1u, rehashes);
            return {n, moves ? fixed_detail::array_bytes<Entry>((std::max)(std::size_t(n), fixed_detail::next_capacity<Entry>(now))) : 0u,
                    rehashes && slots > m.index_.capacity() ? fixed_detail::array_bytes<std::uint32_t>(slots) : 0u};
        }
        void save_erase(const T& m, Spot spot) const noexcept {
            if (spot.position == T::none) return;
            const std::uint32_t last = m.size() - 1u;
            const std::uint32_t* const t = m.index_.data();
            const auto save_slot = [&](std::size_t i) { proxy_detail::save(Base::a, t + i, sizeof *t); };
            proxy_detail::save(Base::a, &m, sizeof m);
            proxy_detail::save_value(Base::a, m.entries_.data()[spot.position]);
            proxy_detail::save(Base::a, m.entries_.data() + last, sizeof(Entry));
            if (const std::size_t slot = m.slot_of(last); slot != T::no_slot) save_slot(slot);
            if (spot.slot == T::no_slot) return;
            // What moves back ends before the next empty slot.
            save_slot(spot.slot);
            for (std::size_t i = (spot.slot + 1) & m.mask(); i != spot.slot && t[i] != 0; i = (i + 1) & m.mask()) save_slot(i);
        }
    };
} // namespace xbuffer

namespace xbuffer::schema {
    namespace describe_detail {
        template <class K, class V>
        struct hash_map_fields {
            using C = XHashMap<K, V>;
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(C, entries_)
            XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(C, index_)
        };
    } // namespace describe_detail
    template <class K, class V> struct description<XHashMap<K, V>>
        : describe_detail::record<XHashMap<K, V>, false, describe_detail::bases<>,
              typename describe_detail::hash_map_fields<K, V>::field_entries_,
              typename describe_detail::hash_map_fields<K, V>::field_index_> {};
} // namespace xbuffer::schema

#endif // XBUFFER_HASH_MAP_HPP
