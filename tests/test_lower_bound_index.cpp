// Scalar keys take the branch-free lower_bound_index, string keys compare
// their first 8 bytes as a number first. Every index must equal
// std::lower_bound on the same sorted data (duplicates, empty and one-element
// ranges, keys below/above/between), and XMap/XSet must match
// std::map/std::set after random insert/find/erase.
#include "xbuffer.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace xo = xbuffer;

namespace lbi {
enum class Kind : std::uint8_t { a = 1, b = 3, c = 7, d = 200 };
struct Root {
    xo::XMap<std::int64_t, std::int64_t> wide;
    xo::XMap<std::int32_t, std::int32_t> narrow;
    xo::XMap<std::uint8_t, std::int32_t> tiny;
    xo::XSet<std::uint64_t> ids;
    xo::XSet<std::int16_t> small;
    xo::XMap<Kind, std::int32_t> kinds;
    xo::XSet<double> reals;
    xo::XMap<xo::XString, std::int32_t> named;
};
struct Texts {
    xo::XMap<xo::XString, std::int32_t> map;
    xo::XSet<xo::XString> set;
    xo::XVector<xo::XString> list;
};
} // namespace lbi
XBUFFER_RECORD_DERIVED(lbi::Root, (), wide, narrow, tiny, ids, small, kinds, reals, named)

XBUFFER_RECORD(lbi::Texts, map, set, list)

XBUFFER_REGISTER_SCHEMA_NAME(lbi::Root, "test.lower_bound_index.root")
XBUFFER_REGISTER_SCHEMA_NAME(lbi::Texts, "test.lower_bound_index.texts")

namespace {
[[noreturn]] void fail(const std::string& message) {
    std::cerr << "test_lower_bound_index FAILED: " << message << "\n";
    std::exit(1);
}

struct Rng {
    std::uint64_t s;
    std::uint64_t next() {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return s >> 17;
    }
    std::uint32_t below(std::uint32_t n) { return n ? std::uint32_t(next() % n) : 0; }
};

template <class T> std::uint32_t reference(const std::vector<T>& v, const T& key) {
    return std::uint32_t(std::lower_bound(v.begin(), v.end(), key) - v.begin());
}

template <class T, class Key> std::uint32_t tested_as(const std::vector<T>& v, const Key& key) {
    return xo::fixed_detail::lower_bound_index(v.data(), std::uint32_t(v.size()), key,
                                               [](const T& x) -> const T& { return x; });
}
template <class T> std::uint32_t tested(const std::vector<T>& v, const T& key) { return tested_as(v, key); }

// Every size 0..70 (all halving shapes), dense duplicates, every probe key
// from below the minimum to above the maximum.
template <class T> void exhaustive_sizes(Rng& rng, const char* name) {
    for (std::uint32_t n = 0; n <= 70; ++n) {
        for (int round = 0; round < 8; ++round) {
            std::vector<T> v(n);
            const std::uint32_t spread = round % 2 ? 4 : 1000;  // many duplicates on odd rounds
            for (auto& x : v) x = T(rng.below(spread));
            std::sort(v.begin(), v.end());
            const std::uint32_t top = spread + 2;
            for (std::uint32_t k = 0; k <= top; ++k) {
                const T key = T(k) - T(1);
                if (tested(v, key) != reference(v, key))
                    fail(std::string(name) + ": size " + std::to_string(n) + " key " + std::to_string(k));
            }
            for (const auto& key : v)
                if (tested(v, key) != reference(v, key)) fail(std::string(name) + ": member key");
        }
    }
}

void raw_index() {
    Rng rng{20261022};
    exhaustive_sizes<std::int64_t>(rng, "int64");
    exhaustive_sizes<std::int32_t>(rng, "int32");
    exhaustive_sizes<std::uint32_t>(rng, "uint32");
    exhaustive_sizes<std::uint8_t>(rng, "uint8");
    exhaustive_sizes<double>(rng, "double");
    // Extreme values of a signed key.
    std::vector<std::int64_t> v{INT64_MIN, -1, 0, 1, INT64_MAX};
    for (std::int64_t key : {INT64_MIN, std::int64_t(-2), std::int64_t(0), std::int64_t(2), INT64_MAX})
        if (tested(v, key) != reference(v, key)) fail("int64 extremes");
    // Mixed scalar probe type (int probe into int64 data) compares exactly as before.
    std::vector<std::int64_t> w{-5, -1, 3, 9, 9, 40};
    for (int key = -7; key < 45; ++key)
        if (xo::fixed_detail::lower_bound_index(w.data(), std::uint32_t(w.size()), key,
                [](const std::int64_t& x) -> const std::int64_t& { return x; }) !=
            std::uint32_t(std::lower_bound(w.begin(), w.end(), std::int64_t(key)) - w.begin()))
            fail("mixed int/int64 probe");
}

template <class X, class M> void same_map(const X& x, const M& m, const char* name) {
    if (x.size() != m.size()) fail(std::string(name) + ": size");
    auto it = m.begin();
    for (const auto& e : x) {
        if (!(e.first == it->first) || e.second != it->second) fail(std::string(name) + ": entry");
        ++it;
    }
}

template <class X, class S> void same_set(const X& x, const S& s, const char* name) {
    if (x.size() != s.size()) fail(std::string(name) + ": size");
    auto it = s.begin();
    for (const auto& e : x) {
        if (!(e == *it)) fail(std::string(name) + ": member");
        ++it;
    }
}

auto policy() {
    return xo::XUntypedBuffer::maximum_capacity(std::size_t(16) << 20).with_growth(xo::XGrowPolicy::Automatic);
}

void containers() {
    Rng rng{7};
    xo::XUntypedBuffer buf = xo::XUntypedBuffer::create<lbi::Root>(16 * 1024, policy());
    std::map<std::int64_t, std::int64_t> wide;
    std::map<std::int32_t, std::int32_t> narrow;
    std::map<std::uint8_t, std::int32_t> tiny;
    std::set<std::uint64_t> ids;
    std::set<std::int16_t> small;
    std::map<lbi::Kind, std::int32_t> kinds;
    std::set<double> reals;
    std::map<std::string, std::int32_t> named;
    constexpr lbi::Kind all_kinds[] = {lbi::Kind::a, lbi::Kind::b, lbi::Kind::c, lbi::Kind::d};

    for (int op = 0; op < 20000; ++op) {
        auto& r = buf.root<lbi::Root>();
        const auto pick = rng.below(3);  // 0 insert, 1 erase, 2 find
        const std::int64_t k64 = std::int64_t(rng.below(400)) - 200;
        const std::int32_t k32 = std::int32_t(rng.below(150));
        const std::uint8_t k8 = std::uint8_t(rng.below(256));
        const std::uint64_t ku = rng.next() % 300 * 0x100000001ull;
        const std::int16_t k16 = std::int16_t(std::int32_t(rng.below(80)) - 40);
        const lbi::Kind kk = all_kinds[rng.below(4)];
        const double kd = double(std::int32_t(rng.below(90)) - 45) / 4.0;
        const std::string ks = "k" + std::to_string(rng.below(60));
        const std::int32_t value = std::int32_t(rng.below(1000));
        if (pick == 0) {
            r.wide[k64] = value; wide[k64] = value;
            r.narrow.insert_or_assign(k32, value); narrow.insert_or_assign(k32, value);
            r.tiny.try_emplace(k8, value); tiny.try_emplace(k8, value);
            r.ids.insert(ku); ids.insert(ku);
            r.small.insert(k16); small.insert(k16);
            r.kinds[kk] = value; kinds[kk] = value;
            r.reals.insert(kd); reals.insert(kd);
            r.named[std::string_view(ks)] = value; named[ks] = value;
        } else if (pick == 1) {
            if (r.wide.erase(k64) != wide.erase(k64)) fail("wide erase");
            if (r.narrow.erase(k32) != narrow.erase(k32)) fail("narrow erase");
            if (r.tiny.erase(k8) != tiny.erase(k8)) fail("tiny erase");
            if (r.ids.erase(ku) != ids.erase(ku)) fail("ids erase");
            if (r.small.erase(k16) != small.erase(k16)) fail("small erase");
            if (r.kinds.erase(kk) != kinds.erase(kk)) fail("kinds erase");
            if (r.reals.erase(kd) != reals.erase(kd)) fail("reals erase");
            if (r.named.erase(std::string_view(ks)) != named.erase(ks)) fail("named erase");
        } else {
            if (r.wide.contains(k64) != wide.contains(k64)) fail("wide find");
            if (r.narrow.contains(k32) != narrow.contains(k32)) fail("narrow find");
            if (r.tiny.contains(k8) != tiny.contains(k8)) fail("tiny find");
            if (r.ids.contains(ku) != ids.contains(ku)) fail("ids find");
            if (r.small.contains(k16) != small.contains(k16)) fail("small find");
            if (r.kinds.contains(kk) != kinds.contains(kk)) fail("kinds find");
            if (r.reals.contains(kd) != reals.contains(kd)) fail("reals find");
            if (r.named.contains(std::string_view(ks)) != named.contains(ks)) fail("named find");
            auto it = r.wide.find(k64);
            if (it != r.wide.end() && it->second != wide.at(k64)) fail("wide value");
        }
        if (op % 1999 == 0) {
            std::string wire = buf.save_verified<lbi::Root>();
            buf = xo::XUntypedBuffer::load_verified<lbi::Root>(wire, policy());
        }
    }
    const auto& r = buf.root<lbi::Root>();
    same_map(r.wide, wide, "wide");
    same_map(r.narrow, narrow, "narrow");
    same_map(r.tiny, tiny, "tiny");
    same_set(r.ids, ids, "ids");
    same_set(r.small, small, "small");
    same_map(r.kinds, kinds, "kinds");
    same_set(r.reals, reals, "reals");
    if (r.named.size() != named.size()) fail("named size");
    for (const auto& [k, v] : named) {
        auto it = r.named.find(std::string_view(k));
        if (it == r.named.end() || it->second != v) fail("named entry");
    }
}

// Strings of 0 to 40 bytes that are easily confused: shared beginnings of
// 0 to 24 bytes, then few different bytes, '\0' and bytes above 0x7f among
// them, so that many differ only in length, after the 8th byte or in a '\0'.
std::string random_text(Rng& rng) {
    static constexpr char bytes[] = {'\0', '\0', 'a', 'b', '\x7f', '\x80', '\xff'};
    static constexpr std::uint32_t starts[] = {0, 0, 4, 7, 8, 9, 16, 24};
    std::string text(starts[rng.below(8)], 'k');
    if (rng.below(4) == 0) text.assign(text.size(), '\0');
    const std::uint32_t most = rng.below(3) ? 4u : 40u - std::uint32_t(text.size());
    for (std::uint32_t left = rng.below(most + 1); left > 0; --left) text.push_back(bytes[rng.below(sizeof bytes)]);
    return text;
}

// The stored keys as they come from a buffer: inline, in a block, and in a
// block with the characters of a longer value after their end.
void text_index() {
    Rng rng{20261223};
    const auto view = [](const xo::XString& x) { return x.view(); };
    for (int round = 0; round < 400; ++round) {
        auto buf = xo::XBuffer<lbi::Texts>::create(std::size_t(16) << 10, xo::maximum_capacity(std::size_t(1) << 20));
        std::vector<std::string> want(rng.below(60));
        for (auto& text : want) text = random_text(rng);
        std::sort(want.begin(), want.end());
        const bool edited = buf.edit([&](lbi::Texts& t) {
            for (const std::string& text : want) {
                xo::XString& stored = t.list.emplace_back();
                const std::uint32_t kind = rng.below(3);
                if (kind == 1) stored.reserve(48);
                if (kind == 2) stored = std::string(48, "\xff\x01z"[rng.below(3)]);
                stored = text;
            }
        });
        if (!edited) fail("texts: edit");
        const auto& list = buf.plain_root().list;
        const auto check = [&](const std::string& key) {
            const std::uint32_t index =
                std::uint32_t(std::lower_bound(want.begin(), want.end(), key) - want.begin());
            const auto stored = [](const xo::XString& x) -> const xo::XString& { return x; };
            const auto found = [&](const auto& k) {
                return xo::fixed_detail::lower_bound_index(list.data(), list.size(), k, stored);
            };
            if (found(std::string_view(key)) != index || found(key) != index) fail("texts: index");
            if (key.find('\0') == std::string::npos && found(key.c_str()) != index) fail("texts: index of a C string");
            // Keys that are not XStrings read through their views.
            if (tested(want, key) != index) fail("texts: index in std::strings");
        };
        for (const std::string& key : want) check(key);
        for (int i = 0; i < 60; ++i) check(random_text(rng));
        for (std::uint32_t i = 0; i < list.size(); ++i) {
            if (view(list[i]) != want[i]) fail("texts: content");
            if (xo::fixed_detail::lower_bound_index(list.data(), list.size(), list[i],
                    [](const xo::XString& x) -> const xo::XString& { return x; }) !=
                std::uint32_t(std::lower_bound(want.begin(), want.end(), want[i]) - want.begin()))
                fail("texts: index of a stored key");
        }
    }
}

void text_containers() {
    Rng rng{11};
    auto buf = xo::XBuffer<lbi::Texts>::create(std::size_t(16) << 10, xo::maximum_capacity(std::size_t(16) << 20));
    std::map<std::string, std::int32_t> map;
    std::set<std::string> set;
    for (int op = 0; op < 20000; ++op) {
        const std::string key = random_text(rng);
        const std::string_view k = key;
        const std::int32_t value = std::int32_t(rng.below(1000));
        const std::uint32_t pick = rng.below(5);
        const bool edited = buf.edit([&](lbi::Texts& t) {
            if (pick < 2) {
                if (t.map.try_emplace(k, value).second != map.try_emplace(key, value).second) fail("text map insert");
                if (t.set.insert(k).second != set.insert(key).second) fail("text set insert");
            } else if (pick == 2) {
                if (t.map.erase(k) != map.erase(key)) fail("text map erase");
                if (t.set.erase(k) != set.erase(key)) fail("text set erase");
            } else {
                const auto it = map.find(key);
                const auto x = t.map.find(k);
                if ((x != t.map.end()) != (it != map.end())) fail("text map find");
                if (it != map.end() && (x->first.view() != key || x->second != it->second)) fail("text map value");
                if (t.set.contains(k) != set.contains(key)) fail("text set find");
                if (t.map.lower_bound(k) - t.map.begin() != std::distance(map.begin(), map.lower_bound(key)))
                    fail("text map lower_bound");
            }
        });
        if (!edited) fail("text containers: edit");
        if (op % 1999 == 0) {
            const std::string wire = buf.save_verified();
            auto loaded = xo::XBuffer<lbi::Texts>::try_load(wire, xo::maximum_capacity(std::size_t(16) << 20));
            if (!loaded) fail("text containers: load");
            buf = std::move(*loaded);
        }
    }
    const auto& t = buf.plain_root();
    if (t.map.size() != map.size() || t.set.size() != set.size()) fail("text containers: size");
    auto x = t.map.begin();
    for (const auto& [key, value] : map) {
        if (x->first.view() != key || x->second != value) fail("text map entry");
        ++x;
    }
    auto y = t.set.begin();
    for (const auto& key : set) {
        if (y->view() != key) fail("text set member");
        ++y;
    }
}
} // namespace

int main() {
    raw_index();
    containers();
    text_index();
    text_containers();
    std::cout << "test_lower_bound_index passed\n";
    return 0;
}
