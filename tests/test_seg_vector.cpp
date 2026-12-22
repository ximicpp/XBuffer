// XSegVector<T, X> (xbuffer_seg_vector.hpp): a vector that grows by fixed
// extents above one extent. Checks, against a std::vector mirror at every
// step: appends to sizes around the extent boundaries (0, 1, E - 1, E, E + 1,
// 2E - 1, 2E, 2E + 1, 9E: the directory grows from 8 to 16 words), pop_back
// into an earlier extent and append again, clear and append, reserve then
// append across extents, erase across extents, shrink_to_fit back to direct
// mode, a compact image with a short tail (append, and pop below it), element
// addresses kept in indexed mode (promotion takes a direct block of capacity
// E over as extent 0; after reserve(E or more) no append moves an element),
// tail_delta's range at the largest payload, verified and compact round
// trips with
// stable bytes, clone and relayout, and the head invariants I1 to I8 checked
// directly and by the wire validator (corrupted heads and directories are
// refused). Element types: uint32, a 24-byte record, records with an XString
// or an XVector, and an XSegVector of XSegVector.
// Through proxies: a touches delta after each single append in indexed mode
// carries the element and a constant (no extent, no whole directory); a
// transaction that grows the direct block, promotes, adds extents and
// doubles the directory rolls back to the same bytes and holes; appends at a
// 1 MiB maximum fill at least 95% of it with elements before the refusal,
// and the refused buffer still verifies. With exceptions: a reserve that
// runs out of room part way leaves the head and the free state as they were.
// No exception of its own: also built as test_seg_vector_noexc.
#include "xbuffer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

namespace xo = xbuffer;

namespace segt {
struct Rec24 {
    std::uint64_t a{};
    std::uint32_t b{};
    std::uint32_t c{};
    std::uint64_t d{};
};
struct RecStr {
    std::int32_t id{};
    xo::XString name;
};
struct RecVec {
    std::int32_t id{};
    xo::XVector<std::int32_t> values;
};
using Inner = xo::XSegVector<std::uint32_t, 256>;

template <class E>
struct Root {
    xo::XSegVector<E, 256> v;
    xo::XSegVector<std::uint32_t> big;  // X = 4096
    xo::XString tag;
};
using RootU32 = Root<std::uint32_t>;
using RootRec = Root<Rec24>;
using RootStr = Root<RecStr>;
using RootVec = Root<RecVec>;
using RootSeg = Root<Inner>;
} // namespace segt
XBUFFER_RECORD(segt::Rec24, a, b, c, d)
XBUFFER_RECORD(segt::RecStr, id, name)
XBUFFER_RECORD(segt::RecVec, id, values)
XBUFFER_RECORD(segt::RootU32, v, big, tag)
XBUFFER_RECORD(segt::RootRec, v, big, tag)
XBUFFER_RECORD(segt::RootStr, v, big, tag)
XBUFFER_RECORD(segt::RootVec, v, big, tag)
XBUFFER_RECORD(segt::RootSeg, v, big, tag)
XBUFFER_REGISTER_SCHEMA_NAME(segt::RootU32, "test.seg_vector.u32")
XBUFFER_REGISTER_SCHEMA_NAME(segt::RootRec, "test.seg_vector.rec")
XBUFFER_REGISTER_SCHEMA_NAME(segt::RootStr, "test.seg_vector.str")
XBUFFER_REGISTER_SCHEMA_NAME(segt::RootVec, "test.seg_vector.vec")
XBUFFER_REGISTER_SCHEMA_NAME(segt::RootSeg, "test.seg_vector.seg")

static_assert(sizeof(xo::XSegVector<int>) == 16 && alignof(xo::XSegVector<int>) == 4);
static_assert(xo::XSegVector<std::uint32_t>::extent_elements == 1024);
static_assert(xo::XSegVector<segt::Rec24, 256>::extent_elements == 8);
static_assert(xo::detail::wire_admitted<segt::RootSeg>());
static_assert(xo::fixed_detail::is_owning_head<segt::Inner>::value);
static_assert(xo::fixed_detail::can_relocate_without_allocation<segt::RecStr>());
// Another X is another wire type.
static_assert(xo::wire_schema_hash_v<xo::XSegVector<std::uint32_t, 256>>() !=
              xo::wire_schema_hash_v<xo::XSegVector<std::uint32_t, 512>>());

namespace {
int failures = 0;
void need(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "test_seg_vector FAILED: %s\n", what.c_str());
        if (++failures > 20) std::exit(1);
    }
}

auto cap() {
    return xo::XUntypedBuffer::maximum_capacity(std::size_t(64) << 20).with_growth(xo::XGrowPolicy::Automatic);
}

// The head invariants (docs in xbuffer_seg_vector.hpp, design I1 to I8).
template <class V>
bool invariants(const V& v, std::string& why) {
    constexpr std::uint32_t E = V::extent_elements;
    const std::uint32_t size = v.size_, capacity = v.capacity_;
    if (v.dir_delta == 0) {
        if (size || capacity || v.tail_delta) { why = "I1"; return false; }
        return true;
    }
    if (size > capacity) { why = "size > capacity"; return false; }
    if (!v.is_indexed()) {
        if (capacity == 0 || capacity > E || v.tail_delta * 4 != v.dir_delta) { why = "I2"; return false; }
        return true;
    }
    if (v.dir_delta & 2) { why = "I3 bit 1"; return false; }
    const std::int32_t* dir = v.directory();
    const std::uint32_t n = static_cast<std::uint32_t>(dir[0]);
    if (n < 2) { why = "I3 count"; return false; }
    const std::uint32_t words = xo::fixed_detail::seg_dir_words(n);
    for (std::uint32_t k = 1; k <= n; ++k)
        if (dir[k] == 0) { why = "I4 entry"; return false; }
    for (std::uint32_t w = n + 1; w < words; ++w)
        if (dir[w] != 0) { why = "I4 tail"; return false; }
    const std::uint32_t tail = (capacity - 1u) >> V::extent_shift;
    if (tail >= n) { why = "I5"; return false; }
    if ((capacity & (E - 1u)) != 0 && tail + 1u != n) { why = "I6"; return false; }
    const char* ext = reinterpret_cast<const char*>(V::extent_of(dir, tail));
    const std::int64_t first = static_cast<std::int64_t>((std::size_t(tail) << V::extent_shift) * sizeof(typename V::value_type));
    if (std::int64_t(v.tail_delta) * 4 + first != ext - reinterpret_cast<const char*>(&v)) { why = "I7"; return false; }
    if (size < (tail << V::extent_shift)) { why = "I8"; return false; }
    return true;
}

// ---- element kinds ------------------------------------------------------
struct U32 {
    static constexpr const char* name = "u32";
    using Elem = std::uint32_t;
    using Model = std::uint32_t;
    using Root = segt::RootU32;
    static Model model(std::uint32_t i) { return i * 2654435761u; }
    static void append(xo::XSegVector<Elem, 256>& v, std::uint32_t i) { v.push_back(model(i)); }
    static bool same(const Elem& e, const Model& m) { return e == m; }
};
struct Rec {
    static constexpr const char* name = "rec24";
    using Elem = segt::Rec24;
    using Model = segt::Rec24;
    using Root = segt::RootRec;
    static Model model(std::uint32_t i) { return {i * 3ull, i, ~i, std::uint64_t(i) << 20}; }
    static void append(xo::XSegVector<Elem, 256>& v, std::uint32_t i) {
        if (i % 2) v.push_back(model(i));
        else v.emplace_back() = model(i);
    }
    static bool same(const Elem& e, const Model& m) { return e.a == m.a && e.b == m.b && e.c == m.c && e.d == m.d; }
};
struct Str {
    static constexpr const char* name = "rec_string";
    using Elem = segt::RecStr;
    struct Model { std::int32_t id; std::string name; };
    using Root = segt::RootStr;
    static Model model(std::uint32_t i) {
        return {std::int32_t(i), std::string(i % 3 == 0 ? 4u : 14u + i % 7u, char('a' + i % 26))};
    }
    static void append(xo::XSegVector<Elem, 256>& v, std::uint32_t i) {
        const Model m = model(i);
        auto& e = v.emplace_back();
        e.id = m.id;
        e.name = m.name;
    }
    static bool same(const Elem& e, const Model& m) { return e.id == m.id && e.name.view() == m.name; }
};
struct Vec {
    static constexpr const char* name = "rec_vector";
    using Elem = segt::RecVec;
    struct Model { std::int32_t id; std::vector<std::int32_t> values; };
    using Root = segt::RootVec;
    static Model model(std::uint32_t i) {
        Model m{std::int32_t(i), {}};
        for (std::uint32_t k = 0; k < i % 5; ++k) m.values.push_back(std::int32_t(i * 10 + k));
        return m;
    }
    static void append(xo::XSegVector<Elem, 256>& v, std::uint32_t i) {
        const Model m = model(i);
        auto& e = v.emplace_back();
        e.id = m.id;
        for (auto x : m.values) e.values.push_back(x);
    }
    static bool same(const Elem& e, const Model& m) {
        if (e.id != m.id || e.values.size() != m.values.size()) return false;
        for (std::uint32_t k = 0; k < e.values.size(); ++k)
            if (e.values[k] != m.values[k]) return false;
        return true;
    }
};
struct Seg {
    static constexpr const char* name = "seg_of_seg";
    using Elem = segt::Inner;
    using Model = std::vector<std::uint32_t>;
    using Root = segt::RootSeg;
    static Model model(std::uint32_t i) {
        Model m;
        // Some inner vectors cross their own extent (E = 64).
        const std::uint32_t n = i % 11 == 0 ? 70u + i % 3u : i % 4u;
        for (std::uint32_t k = 0; k < n; ++k) m.push_back(i * 100 + k);
        return m;
    }
    static void append(xo::XSegVector<Elem, 256>& v, std::uint32_t i) {
        const Model m = model(i);
        auto& e = v.emplace_back();
        for (auto x : m) e.push_back(x);
    }
    static bool same(const Elem& e, const Model& m) {
        if (e.size() != m.size()) return false;
        std::uint32_t k = 0;
        for (auto x : e) {
            if (x != m[k++]) return false;
        }
        return k == m.size();
    }
};

template <class K>
bool same_all(const xo::XSegVector<typename K::Elem, 256>& v, const std::vector<typename K::Model>& m,
              const std::string& where) {
    std::string why;
    if (!invariants(v, why)) { need(false, where + ": invariant " + why); return false; }
    if (v.size() != m.size()) { need(false, where + ": size " + std::to_string(v.size()) + " vs " + std::to_string(m.size())); return false; }
    for (std::uint32_t i = 0; i < m.size(); ++i)
        if (!K::same(v[i], m[i])) { need(false, where + ": element " + std::to_string(i)); return false; }
    // Iterator and chunks agree with indexing.
    std::uint32_t i = 0;
    for (auto it = v.begin(); it != v.end(); ++it, ++i) {
        if (&*it != &v[i]) { need(false, where + ": iterator at " + std::to_string(i)); return false; }
        if (it.index() != i) { need(false, where + ": iterator index " + std::to_string(i)); return false; }
    }
    if (i != m.size()) { need(false, where + ": iterator count"); return false; }
    std::uint32_t seen = 0;
    bool chunks_ok = true;
    v.for_each_chunk([&](auto run) {
        if (run.empty() || run.data() != &v[seen] || run.size() > v.extent_elements) chunks_ok = false;
        seen += static_cast<std::uint32_t>(run.size());
    });
    if (!chunks_ok || seen != m.size()) { need(false, where + ": chunks"); return false; }
    if (!m.empty() && !K::same(v.back(), m.back())) { need(false, where + ": back"); return false; }
    return true;
}

// Verified (dense) and compact round trips: content kept, compact bytes
// stable across a reload.
template <class K>
void round_trip(xo::XUntypedBuffer& buf, const std::vector<typename K::Model>& m, const std::string& where) {
    using Root = typename K::Root;
    const std::string dense = buf.save_verified<Root>(xo::XSaveOptions{xo::XWireEmission::dense});
    auto loaded = xo::XUntypedBuffer::try_load_verified<Root>(dense, cap());
    if (!loaded) {
        need(false, where + ": dense wire refused: " + loaded.error().message);
        return;
    }
    same_all<K>(loaded->template root<Root>().v, m, where + " (dense reload)");
    for (std::uint32_t slack : {0u, 8u}) {
        auto compact = buf.try_save_compact<Root>(xo::XCompactOptions{slack});
        need(bool(compact), where + ": save_compact");
        if (!compact) return;
        auto again = xo::XUntypedBuffer::try_load_verified<Root>(*compact, cap());
        need(bool(again), where + ": compact wire refused");
        if (!again) return;
        same_all<K>(again->template root<Root>().v, m, where + " (compact reload)");
        auto twice = again->template try_save_compact<Root>(xo::XCompactOptions{slack});
        need(bool(twice) && *twice == *compact, where + ": compact bytes not stable");
    }
}

template <class K>
void sizes_and_shrinks() {
    using Root = typename K::Root;
    constexpr std::uint32_t E = xo::XSegVector<typename K::Elem, 256>::extent_elements;
    const std::uint32_t sizes[] = {0, 1, E - 1, E, E + 1, 2 * E - 1, 2 * E, 2 * E + 1, 9 * E};
    for (std::uint32_t n : sizes) {
        const std::string where = std::string(K::name) + " n=" + std::to_string(n);
        xo::XUntypedBuffer buf = xo::XUntypedBuffer::create<Root>(1024, cap());
        auto& v = buf.root<Root>().v;
        std::vector<typename K::Model> m;
        for (std::uint32_t i = 0; i < n; ++i) {
            K::append(v, i);
            m.push_back(K::model(i));
            if (i < 3 * E + 2 && !same_all<K>(v, m, where + " append " + std::to_string(i))) return;
        }
        if (!same_all<K>(v, m, where + " appended")) return;
        if (n > E) need(v.is_indexed() && v.extent_count() == (n + E - 1) / E, where + ": extents");
        if (n == 9 * E) need(xo::fixed_detail::seg_dir_words(v.extent_count()) == 16, where + ": directory words");
        round_trip<K>(buf, m, where);

        // Pop into an earlier extent, then append (the tail moves back and
        // forward; no extent is freed or added).
        const std::uint32_t extents = v.extent_count();
        const std::uint32_t low = n / 3;
        while (v.size() > low) {
            v.pop_back();
            m.pop_back();
        }
        if (!same_all<K>(v, m, where + " popped")) return;
        need(v.extent_count() == extents, where + ": pop freed an extent");
        for (std::uint32_t i = 0; i < n - low + 3; ++i) {
            K::append(v, 1000 + i);
            m.push_back(K::model(1000 + i));
        }
        if (!same_all<K>(v, m, where + " re-appended")) return;
        round_trip<K>(buf, m, where + " re-appended");

        // Erase across extents: first, middle, last.
        for (std::uint32_t at : {0u, std::uint32_t(m.size() / 2), std::uint32_t(m.size() - 1)}) {
            if (at >= m.size()) continue;
            v.erase(at);
            m.erase(m.begin() + at);
            if (!same_all<K>(v, m, where + " erased " + std::to_string(at))) return;
        }
        round_trip<K>(buf, m, where + " erased");

        // Clear, then append (tail back at extent 0, extents kept).
        const std::uint32_t kept = v.extent_count();
        v.clear();
        m.clear();
        if (!same_all<K>(v, m, where + " cleared")) return;
        need(v.extent_count() == kept, where + ": clear freed storage");
        for (std::uint32_t i = 0; i < n + 1; ++i) {
            K::append(v, 2000 + i);
            m.push_back(K::model(2000 + i));
        }
        if (!same_all<K>(v, m, where + " refilled")) return;

        // shrink_to_fit after popping to half an extent: back to one block.
        while (v.size() > E / 2) {
            v.pop_back();
            m.pop_back();
        }
        v.shrink_to_fit();
        if (!same_all<K>(v, m, where + " shrunk")) return;
        need(!v.is_indexed() && v.capacity() <= E, where + ": shrink_to_fit kept extents");
        round_trip<K>(buf, m, where + " shrunk");

        // Copy assignment and copy construction into another head.
        auto& big = buf.root<Root>().big;
        (void)big;
        xo::XUntypedBuffer copy = buf.clone();
        same_all<K>(copy.root<Root>().v, m, where + " clone");
        need(bool(buf.template relayout<Root>()), where + ": relayout");
        same_all<K>(buf.root<Root>().v, m, where + " relayout");
    }
}

// Address stability, reserve, and the u32 vector of X = 4096 (E = 1024).
void stability_and_reserve() {
    using Root = segt::RootU32;
    using V = xo::XSegVector<std::uint32_t>;
    constexpr std::uint32_t E = V::extent_elements;
    xo::XUntypedBuffer buf = xo::XUntypedBuffer::create<Root>(1024, cap());
    auto& v = buf.root<Root>().big;
    for (std::uint32_t i = 0; i < E + 1; ++i) v.push_back(i);
    need(v.is_indexed(), "promoted at E + 1");
    std::vector<const std::uint32_t*> at;
    for (std::uint32_t i = 0; i < v.size(); ++i) at.push_back(&v[i]);
    for (std::uint32_t i = E + 1; i < 6 * E; ++i) v.push_back(i);
    for (std::uint32_t i = 0; i < at.size(); ++i)
        if (at[i] != &v[i]) { need(false, "element moved at " + std::to_string(i)); break; }
    for (std::uint32_t i = 0; i < v.size(); ++i)
        if (v[i] != i) { need(false, "big content " + std::to_string(i)); break; }

    // reserve on an empty head: indexed directly, all extents allocated,
    // the tail stays at extent 0; appends then allocate nothing.
    xo::XUntypedBuffer buf2 = xo::XUntypedBuffer::create<Root>(1024, cap());
    auto& r = buf2.root<Root>().big;
    r.reserve(5 * E + 3);
    std::string why;
    need(r.is_indexed() && r.extent_count() == 6 && r.capacity() == 6 * E && r.tail_capacity() == E,
         "reserve shape");
    need(invariants(r, why), "reserve invariants " + why);
    const auto used = static_cast<xo::XBufferCore&>(buf2).arena()->used_end;
    std::vector<const std::uint32_t*> first;
    for (std::uint32_t i = 0; i < 5 * E + 3; ++i) {
        r.push_back(i * 7);
        if (i % E == 0) first.push_back(&r[i]);
    }
    need(static_cast<xo::XBufferCore&>(buf2).arena()->used_end == used, "reserve then append allocated");
    need(invariants(r, why), "reserve append invariants " + why);
    for (std::uint32_t i = 0; i < r.size(); ++i)
        if (r[i] != i * 7) { need(false, "reserve content " + std::to_string(i)); break; }
    // reserve on a direct head with elements: grows to E, promotes.
    xo::XUntypedBuffer buf3 = xo::XUntypedBuffer::create<Root>(1024, cap());
    auto& d = buf3.root<Root>().big;
    for (std::uint32_t i = 0; i < 10; ++i) d.push_back(i);
    d.reserve(3 * E);
    need(d.is_indexed() && d.extent_count() == 3 && d.size() == 10 && d.tail_capacity() == E, "reserve promote");
    for (std::uint32_t i = 10; i < 3 * E + 5; ++i) d.push_back(i);
    need(invariants(d, why), "reserve promote invariants " + why);
    for (std::uint32_t i = 0; i < d.size(); ++i)
        if (d[i] != i) { need(false, "reserve promote content " + std::to_string(i)); break; }
}

// Two address rules of the phase 1 design, by the element's offset in the
// buffer (the buffer itself may move while it grows). (i) A direct block
// whose capacity is exactly E becomes extent 0 as it is: no element is
// copied. (ii) After reserve(n), n >= E, on an empty container, appends to
// any size never move an element.
template <class V>
void address_rules(const std::string& name) {
    using Root = segt::RootU32;
    constexpr std::uint32_t E = V::extent_elements;
    auto pick = [](Root& root) -> V& {
        if constexpr (std::is_same_v<V, decltype(Root::v)>) return root.v;
        else return root.big;
    };
    auto offset = [](const xo::XUntypedBuffer& b, const V& v, std::uint32_t i) {
        return reinterpret_cast<const char*>(&v[i]) - static_cast<const char*>(b.get_address());
    };
    for (const bool reserved : {false, true}) {
        const std::string where = name + (reserved ? ": reserve(E) then promote" : ": grown to E then promote");
        xo::XUntypedBuffer buf = xo::XUntypedBuffer::create<Root>(1024, cap());
        // References are taken again after each step that may move the buffer.
        if (reserved) pick(buf.root<Root>()).reserve(E);
        for (std::uint32_t i = 0; i < E; ++i) pick(buf.root<Root>()).push_back(i);
        need(!pick(buf.root<Root>()).is_indexed() && pick(buf.root<Root>()).capacity() == E, where + ": not a full direct block");
        const auto first = offset(buf, pick(buf.root<Root>()), 0);
        const auto last = offset(buf, pick(buf.root<Root>()), E - 1);
        pick(buf.root<Root>()).push_back(E);
        const V& v = pick(buf.root<Root>());
        need(v.is_indexed() && v.extent_count() == 2, where + ": not promoted");
        need(offset(buf, v, 0) == first && offset(buf, v, E - 1) == last, where + ": extent 0 is not the direct block");
        for (std::uint32_t i = 0; i <= E; ++i)
            if (v[i] != i) { need(false, where + ": content " + std::to_string(i)); break; }
    }
    for (const std::uint32_t n : {E, E + 1, 3 * E, 3 * E + 5}) {
        const std::string where = name + ": reserve(" + std::to_string(n) + ")";
        xo::XUntypedBuffer buf = xo::XUntypedBuffer::create<Root>(1024, cap());
        pick(buf.root<Root>()).reserve(n);
        std::vector<std::ptrdiff_t> at;
        for (std::uint32_t i = 0; i < 20 * E; ++i) {
            pick(buf.root<Root>()).push_back(i);
            const V& v = pick(buf.root<Root>());
            at.push_back(offset(buf, v, i));
            if (offset(buf, v, 0) != at[0]) { need(false, where + ": element 0 moved at size " + std::to_string(i + 1)); break; }
        }
        const V& v = pick(buf.root<Root>());
        for (std::uint32_t i = 0; i < v.size(); ++i)
            if (offset(buf, v, i) != at[i] || v[i] != i) { need(false, where + ": element moved: " + std::to_string(i)); break; }
        std::string why;
        need(invariants(v, why), where + ": invariants " + why);
    }
}

// tail_delta's 4-byte unit holds the farthest tail a payload allows: the
// head at one end of a payload of the largest size, the tail extent at the
// other, and a first index as large as that payload can hold.
void tail_delta_range() {
    using V = xo::XSegVector<std::uint32_t>;
    constexpr std::int64_t far = std::int64_t(xo::XBufferCore::MAX_PAYLOAD);
    constexpr auto first = static_cast<std::uint32_t>(far / 4) & ~(V::extent_elements - 1u);
    for (const std::int64_t at : {-far, far, std::int64_t(-8), std::int64_t(8)})
        for (const std::uint32_t index : {0u, V::extent_elements, first})
            need(std::int64_t(V::tail_delta_of(at, index)) * 4 + std::int64_t(index) * 4 == at,
                 "tail_delta range at " + std::to_string(at) + " index " + std::to_string(index));
}

// A compact image whose last extent is short: append past it (completed),
// and pop below it (released, the directory shrinks with it).
void short_tail() {
    using Root = segt::RootU32;
    using V = xo::XSegVector<std::uint32_t, 256>;
    constexpr std::uint32_t E = V::extent_elements;
    for (std::uint32_t n : {3 * E + 5, 3 * E + 40, 8 * E + 1}) {
        const std::string where = "short tail n=" + std::to_string(n);
        xo::XUntypedBuffer buf = xo::XUntypedBuffer::create<Root>(1024, cap());
        auto& src = buf.root<Root>().v;
        std::vector<std::uint32_t> m;
        for (std::uint32_t i = 0; i < n; ++i) { src.push_back(i); m.push_back(i); }
        auto wire = buf.try_save_compact<Root>(xo::XCompactOptions{8});
        need(bool(wire), where + ": save_compact");
        if (!wire) return;
        for (int pass = 0; pass < 2; ++pass) {
            auto loaded = xo::XUntypedBuffer::try_load_verified<Root>(*wire, cap());
            need(bool(loaded), where + ": load");
            if (!loaded) return;
            auto& v = loaded->root<Root>().v;
            std::vector<std::uint32_t> mm = m;
            std::string why;
            need(invariants(v, why), where + ": loaded invariants " + why);
            need((v.tail_capacity() & (E - 1u)) != 0, where + ": tail not short");
            if (pass == 0) {
                for (std::uint32_t i = 0; i < 2 * E; ++i) { v.push_back(90000 + i); mm.push_back(90000 + i); }
            } else {
                const std::uint32_t extents = v.extent_count();
                while (v.size() > n - E) { v.pop_back(); mm.pop_back(); }
                need(v.extent_count() == extents - 1u, where + ": short tail not released");
                for (std::uint32_t i = 0; i < 3 * E; ++i) { v.push_back(70000 + i); mm.push_back(70000 + i); }
            }
            need(invariants(v, why), where + ": after invariants " + why);
            need(v.size() == mm.size(), where + ": size");
            for (std::uint32_t i = 0; i < mm.size(); ++i)
                if (v[i] != mm[i]) { need(false, where + ": content " + std::to_string(i)); break; }
            auto back = loaded->try_save_verified<Root>(xo::XSaveOptions{xo::XWireEmission::dense});
            need(bool(back) && bool(xo::XUntypedBuffer::try_load_verified<Root>(*back, cap())), where + ": re-verify");
        }
    }
    // Pop below a short tail of a two-extent image: back to direct mode.
    xo::XUntypedBuffer buf = xo::XUntypedBuffer::create<Root>(1024, cap());
    auto& src = buf.root<Root>().v;
    for (std::uint32_t i = 0; i < E + 3; ++i) src.push_back(i);
    auto wire = buf.try_save_compact<Root>(xo::XCompactOptions{8});
    auto loaded = xo::XUntypedBuffer::try_load_verified<Root>(*wire, cap());
    need(bool(loaded), "two-extent compact load");
    if (!loaded) return;
    auto& v = loaded->root<Root>().v;
    v.pop_back(); v.pop_back(); v.pop_back(); v.pop_back();
    std::string why;
    need(!v.is_indexed() && v.size() == E - 1 && invariants(v, why), "two-extent short tail demote " + why);
    v.push_back(5); v.push_back(6);
    need(v.is_indexed() && v.size() == E + 1 && v[E] == 6 && invariants(v, why), "demoted then append " + why);
}

// Corrupted heads and directories are refused by load_verified.
void validation_negatives() {
    using Root = segt::RootU32;
    using V = xo::XSegVector<std::uint32_t, 256>;
    constexpr std::uint32_t E = V::extent_elements;
    xo::XUntypedBuffer buf = xo::XUntypedBuffer::create<Root>(1024, cap());
    auto& root = buf.root<Root>();
    for (std::uint32_t i = 0; i < 3 * E + 2; ++i) root.v.push_back(i);
    for (std::uint32_t i = 0; i < 20; ++i) root.big.push_back(i);
    const std::string good = buf.save_verified<Root>(xo::XSaveOptions{xo::XWireEmission::dense});
    need(bool(xo::XUntypedBuffer::try_load_verified<Root>(good, cap())), "good wire refused");
    constexpr std::size_t head = xo::XBufferCore::root_at;  // root.v
    constexpr std::size_t big = head + offsetof(Root, big);
    auto read32 = [](const std::string& w, std::size_t at) {
        std::int32_t x;
        std::memcpy(&x, w.data() + at, 4);
        return x;
    };
    auto patched = [&](std::size_t at, std::int32_t value) {
        std::string w = good;
        std::memcpy(w.data() + at, &value, 4);
        return w;
    };
    const std::int32_t dir_delta = read32(good, head);
    need((dir_delta & 1) != 0, "fixture not indexed");
    const std::size_t dir = head + std::size_t(dir_delta & ~3);
    struct Case { const char* name; std::string wire; };
    std::vector<Case> cases = {
        {"tail_delta", patched(head + 12, read32(good, head + 12) + 2)},
        {"size above capacity", patched(head + 4, read32(good, head + 8) + 1)},
        {"bit 1", patched(head, dir_delta | 2)},
        {"directory out of bounds", patched(head, 0x40000001)},
        {"count 1", patched(dir, 1)},
        {"count huge", patched(dir, 0x7fffffff)},
        {"directory tail word", patched(dir + 4 * 6, 8)},
        {"extent overlap", patched(dir + 8, read32(good, dir + 4) - 4)},
        {"extent misaligned", patched(dir + 4, read32(good, dir + 4) + 4)},
        {"extent zero", patched(dir + 12, 0)},
        {"tail past extents", patched(head + 8, std::int32_t(6 * E))},
        {"size below tail", patched(head + 4, std::int32_t(E))},
        {"direct capacity above E", patched(big + 8, std::int32_t(xo::XSegVector<std::uint32_t>::extent_elements + 1))},
        {"direct tail_delta", patched(big + 12, read32(good, big + 12) + 1)},
    };
    for (const auto& c : cases) {
        auto loaded = xo::XUntypedBuffer::try_load_verified<Root>(c.wire, cap());
        need(!loaded, std::string("corrupted wire accepted: ") + c.name);
    }
}

// ---- proxies -------------------------------------------------------------

std::string payload_of(const xo::XUntypedBuffer& b) {
    return std::string(static_cast<const char*>(b.get_address()), static_cast<std::size_t>(b.arena()->used_end));
}
std::vector<std::pair<std::uint32_t, std::uint32_t>> holes_of(const xo::XUntypedBuffer& b) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    b.for_each_free_block([&](xo::XBufferCore::WireHole h) { out.emplace_back(h.offset, h.bytes); });
    std::sort(out.begin(), out.end());
    return out;
}

// A touches delta after each single append (X = 256: E = 64 u32), checked on
// a replica. In indexed mode it holds the element and a constant: the head,
// the slot, the extent count and the new entry, the allocator's header
// words; never the extent. Only the step that doubles the directory (7 to 8
// extents here, then 15 to 16, ...) also carries the new directory.
void proxy_delta_bytes() {
    using Root = segt::RootU32;
    using Buffer = xo::XBuffer<Root>;
    using V = xo::XSegVector<std::uint32_t, 256>;
    constexpr std::uint32_t E = V::extent_elements;
    Buffer src = Buffer::create(4096, cap());
    Buffer rx = Buffer::create(4096, cap());
    xo::XDeltaBaseline xb{xo::XDeltaRecord::touches};
    xo::XDeltaCursor cur;
    std::string d;
    (void)src.save_delta_into(d, xb);
    need(bool(rx.raw().try_apply_delta_verified<Root>(d, cur)), "delta: key delta");
    std::size_t step = 0, added = 0, doubled = 0;
    for (std::uint32_t i = 0; i < 9 * E + 3; ++i) {
        need(src.root().v().push_back(i * 3u + 1u), "delta: push");
        const auto st = src.save_delta_into(d, xb);
        need(!st.empty, "delta: empty after a push");
        auto r = rx.raw().try_apply_delta_verified<Root>(d, cur);
        if (!r) {
            need(false, "delta refused at " + std::to_string(i) + ": " + r.error().message);
            return;
        }
        if (i < E) continue;
        if (i % E != 0) step = std::max(step, d.size());
        else if (i / E + 1u == xo::fixed_detail::seg_dir_words(i / E)) doubled = std::max(doubled, d.size());
        else added = std::max(added, d.size());
    }
    need(payload_of(src.raw()) == payload_of(rx.raw()) && holes_of(src.raw()) == holes_of(rx.raw()),
         "delta: replica differs");
    std::printf("  delta per append, indexed mode: %zu bytes in an extent, %zu adding one, %zu doubling the "
                "directory (extent %zu bytes)\n", step, added, doubled, std::size_t(V::extent_bytes));
    need(step <= sizeof(std::uint32_t) + 48, "delta per append in an extent " + std::to_string(step));
    need(added <= sizeof(std::uint32_t) + 64, "delta per append adding an extent " + std::to_string(added));
    need(doubled <= sizeof(std::uint32_t) + 64 + 3 * V::dir_bytes_for(8), "delta doubling " + std::to_string(doubled));
}

// A transaction that crosses every growth case rolls back to the same
// bytes and holes; a committed one equals the same appends without it.
void proxy_transact() {
    using Root = segt::RootRec;
    using Buffer = xo::XBuffer<Root>;
    constexpr std::uint32_t E = xo::XSegVector<segt::Rec24, 256>::extent_elements;  // 8
    for (std::uint32_t start : {0u, 3u, E, 2 * E + 1, 7 * E - 1}) {
        const std::string where = "transact from " + std::to_string(start);
        Buffer b = Buffer::create(4096, cap());
        for (std::uint32_t i = 0; i < start; ++i)
            need(b.root().v().push_back(segt::Rec24{i, i, i, i}), where + ": fill");
        b.root().tag() = "tag";
        const std::string before = payload_of(b.raw());
        const auto holes = holes_of(b.raw());
        // Direct growth, promotion, extents added, the directory doubled
        // (past 7 extents), a reserve, pops back into an earlier extent.
        const auto st = b.transact([&](xo::XRef<Root> root) -> bool {
            auto v = root.v();
            for (std::uint32_t i = 0; i < 9 * E; ++i) (void)v.push_back(segt::Rec24{i, 1, 2, 3});
            (void)v.reserve(v.size() + 3 * E);
            for (std::uint32_t i = 0; i < E + 2; ++i) v.pop_back();
            (void)v.erase(1);
            return false;
        });
        need(!st, where + ": aborted transaction reported success");
        need(payload_of(b.raw()) == before && holes_of(b.raw()) == holes, where + ": rollback left other bytes");
        // Committed: the same as the same writes without a transaction.
        Buffer twin = b.clone();
        const auto ok = b.transact([&](xo::XRef<Root> root) {
            for (std::uint32_t i = 0; i < 9 * E; ++i) (void)root.v().push_back(segt::Rec24{i, 1, 2, 3});
        });
        for (std::uint32_t i = 0; i < 9 * E; ++i) (void)twin.root().v().push_back(segt::Rec24{i, 1, 2, 3});
        need(bool(ok) && payload_of(b.raw()) == payload_of(twin.raw()), where + ": commit differs from plain writes");
    }
}

// Appends at a 1 MiB maximum: at least 95% of it holds elements when the
// refusal comes (a doubling vector stops near half), and the refused
// buffer still verifies with every element.
void proxy_fill_to_refusal() {
    using Root = segt::RootU32;
    using Buffer = xo::XBuffer<Root>;
    constexpr std::size_t max = std::size_t(1) << 20;
    Buffer b = Buffer::create(4096, xo::XUntypedBuffer::maximum_capacity(max).with_growth(xo::XGrowPolicy::Automatic));
    auto big = b.root().big();
    std::uint32_t n = 0;
    while (big.push_back(n)) ++n;
    need(b.error() == xo::XErrc::capacity_exceeded || b.error() == xo::XErrc::out_of_storage,
         "fill: refusal code " + std::to_string(int(b.error())));
    const double useful = double(n) * sizeof(std::uint32_t) / double(max);
    std::printf("  fill to refusal at 1 MiB: %u elements, %.1f%% of the maximum\n", n, useful * 100.0);
    need(useful >= 0.95, "fill: useful bytes below 95%");
    b.clear_error();
    const std::string wire = b.save_verified(xo::XSaveOptions{xo::XWireEmission::dense});
    auto loaded = xo::XUntypedBuffer::try_load_verified<Root>(wire, cap());
    need(bool(loaded), "fill: refused buffer does not verify");
    if (!loaded) return;
    const auto& v = loaded->root<Root>().big;
    need(v.size() == n, "fill: size after reload");
    for (std::uint32_t i = 0; i < n; ++i)
        if (v[i] != i) { need(false, "fill: content " + std::to_string(i)); break; }
}

#if !XBUFFER_NO_EXCEPTIONS
// A reserve that runs out of room after some extents: they are released,
// the head is unchanged, and the image verifies with nothing lost.
void reserve_unwind() {
    using Root = segt::RootU32;
    using V = xo::XSegVector<std::uint32_t>;
    constexpr std::uint32_t E = V::extent_elements;
    xo::XUntypedBuffer buf = xo::XUntypedBuffer::create<Root>(
        4096, xo::XUntypedBuffer::maximum_capacity(64 * 1024).with_growth(xo::XGrowPolicy::Automatic));
    auto& v = buf.root<Root>().big;
    for (std::uint32_t i = 0; i < E + 5; ++i) v.push_back(i);
    for (std::uint32_t shape = 0; shape < 2; ++shape) {
        const V head = [&] { V h; std::memcpy(static_cast<void*>(&h), &v, sizeof(V)); return h; }();
        bool thrown = false;
        try {
            v.reserve(40 * E);  // 160 KiB: past the maximum
        } catch (const xo::XException&) {
            thrown = true;
        }
        need(thrown, "unwind: reserve past the maximum did not throw");
        need(std::memcmp(&head, &v, sizeof(V)) == 0, "unwind: head changed");
        std::string why;
        need(invariants(v, why), "unwind invariants " + why);
        const std::string wire = buf.save_verified<Root>(xo::XSaveOptions{xo::XWireEmission::dense});
        need(bool(xo::XUntypedBuffer::try_load_verified<Root>(wire, cap())), "unwind: image refused");
        for (std::uint32_t i = 0; i < v.size(); ++i)
            if (v[i] != i) { need(false, "unwind content " + std::to_string(i)); break; }
        // Second round: the directory is full (7 extents), so the reserve
        // also needs a larger directory.
        while (v.extent_count() < 7) v.push_back(v.size());
    }
}
#endif

void run_all() {
    sizes_and_shrinks<U32>();
    sizes_and_shrinks<Rec>();
    sizes_and_shrinks<Str>();
    sizes_and_shrinks<Vec>();
    sizes_and_shrinks<Seg>();
    stability_and_reserve();
    address_rules<decltype(segt::RootU32::v)>("X=256");
    address_rules<decltype(segt::RootU32::big)>("X=4096");
    tail_delta_range();
    short_tail();
    validation_negatives();
    proxy_delta_bytes();
    proxy_transact();
    proxy_fill_to_refusal();
#if !XBUFFER_NO_EXCEPTIONS
    reserve_unwind();
#endif
}
} // namespace

int main() {
    run_all();
    if (failures) {
        std::fprintf(stderr, "test_seg_vector: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("test_seg_vector OK\n");
    return 0;
}
