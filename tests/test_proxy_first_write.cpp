// The first write of a new proxy (xbuffer_proxy.hpp). A proxy resolves its
// container inline on its first push when its buffer needs nothing else; map
// proxies return m[key] from the place their insertion found; pop_back(),
// erase(i), clear(), emplace_back(text) and a string's append() have such a
// short way too. Every write here is a proxy's first, in each state in which
// that way is wrong:
//   - plain: the short way itself, on a new object and on a filled one;
//   - hooked: the buffer keeps a touch log, so the write is touched (a
//     touched_only delta brings a replica to the source);
//   - in a transaction: a refused one leaves the bytes as they were;
//   - moved: the payload moved after the proxy was made, so the write lands in
//     the new one;
//   - stale: the buffer loaded other content since, or is gone: the write is
//     refused, records XErrc::stale (nothing for a buffer that is gone) and
//     changes nothing. A removal counts as a write; one that finds nothing to
//     remove through a valid proxy records nothing.
// Then random texts, of every type and from the buffer itself, against std.
// No try/catch: also built as test_proxy_first_write_noexc.
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "contrib/delta/xbuffer_delta.hpp"
#include "experimental/xbuffer_hash_map.hpp"
#include "support/checked_delta.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <type_traits>
#include <vector>

namespace xo = xbuffer;

namespace first_write {
struct State {
    xo::XVector<std::int64_t> n;
    xo::XVector<xo::XString> lines;
    xo::XMap<std::int32_t, std::int32_t> ints;
    xo::XMap<xo::XString, std::int32_t> names;
    xo::XHashMap<std::int32_t, std::int32_t> hashed;
    xo::XMap<std::int32_t, xo::XString> texts;
    xo::XString title;
    xo::XSet<std::int32_t> ids;
    xo::XVector<xo::XVector<std::int32_t>> rows;
    xo::XVector<xo::XSet<std::int32_t>> sets;
    xo::XVector<xo::XMap<std::int32_t, std::int32_t>> maps;
    xo::XVector<xo::XHashMap<std::int32_t, std::int32_t>> hashes;
    std::int32_t last{};
};
} // namespace first_write
XBUFFER_RECORD(first_write::State, n, lines, ints, names, hashed, texts, title, ids, rows, sets, maps, hashes, last)
XBUFFER_REGISTER_SCHEMA_NAME(first_write::State, "test.first_write.State")

namespace {
using first_write::State;
using Buffer = xo::XBuffer<State>;
const char* g_where = "";

#define REQUIRE(cond)                                                                      \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            std::fprintf(stderr, "%s, line %d: %s\n", g_where, __LINE__, #cond);          \
            std::exit(1);                                                                  \
        }                                                                                  \
    } while (0)

std::string word(int i) { return "a word past the inline length, " + std::to_string(i); }
std::string title(int entries) { return entries == 0 ? "" : entries < 3 ? "title" : word(entries); }

Buffer make(int entries) {
    // At most 256 KiB: a slot by content, so growing moves the payload.
    auto b = Buffer::create(1024, xo::maximum_capacity(std::size_t(256) << 10));
    REQUIRE(b.edit([&](State& s) {
        s.n.reserve(std::uint32_t(entries + 4));
        s.ints.reserve(std::uint32_t(entries + 4));
        for (int i = 0; i < entries; ++i) {
            s.n.push_back(i);
            s.lines.emplace_back(word(i));
            s.ints[i * 2] = i;
            s.names[word(i * 2)] = i;
            s.hashed[i * 2] = i;
            s.texts[i * 2] = word(i);
        }
        s.title = title(entries);
    }));
    return b;
}
// A container's proxy, taken from the root, and its first write.
struct Push {
    static auto proxy(auto root) { return root.n(); }
    static bool write(auto& p, int i) { return p.push_back(i); }
    static bool done(const State& s, int i, std::uint32_t before) { return s.n.size() == before + 1 && s.n.back() == i; }
    static std::uint32_t size(const State& s) { return s.n.size(); }
};
struct Emplace {
    static auto proxy(auto root) { return root.lines(); }
    static bool write(auto& p, int i) {
        auto e = p.emplace_back();
        return e.valid() && e.assign(word(i));
    }
    static bool done(const State& s, int i, std::uint32_t before) {
        return s.lines.size() == before + 1 && s.lines.back() == word(i);
    }
    static std::uint32_t size(const State& s) { return s.lines.size(); }
};
// emplace_back(text): inline, or with a block of its own.
struct Text {
    static std::string of(int i) { return i % 2 ? word(i) : std::to_string(i); }
    static auto proxy(auto root) { return root.lines(); }
    static bool write(auto& p, int i) { return p.emplace_back(of(i)).valid(); }
    static bool done(const State& s, int i, std::uint32_t before) { return s.lines.size() == before + 1 && s.lines.back() == of(i); }
    static std::uint32_t size(const State& s) { return s.lines.size(); }
};
// title().append(text), or assign(text).
template <bool append>
struct Title {
    static auto proxy(auto root) { return root.title(); }
    static bool write(auto& p, int i) { return append ? p.append(Text::of(i)) : p.assign(Text::of(i)); }
    static bool done(const State& s, int i, std::uint32_t before) {
        if (!append) return s.title == Text::of(i);
        return s.title.size() >= before && s.title.view().substr(before) == Text::of(i) &&
               s.title.view().substr(0, before) == title(before == 0 ? 0 : before == 5 ? 1 : 40);
    }
    static std::uint32_t size(const State& s) { return s.title.size(); }
};
// texts.insert_or_assign(i, text): i is there when even and below twice the entries.
struct AssignText {
    static auto proxy(auto root) { return root.texts(); }
    static bool write(auto& p, int i) {
        (void)p.insert_or_assign(i, std::string_view(Text::of(i + 1)));
        return p.find(i) == Text::of(i + 1);
    }
    static bool done(const State& s, int i, std::uint32_t before) {
        const auto at = s.texts.find(i);
        const bool present = i % 2 == 0 && std::uint32_t(i / 2) < before;
        return at != s.texts.end() && (*at).second == Text::of(i + 1) && s.texts.size() == before + (present ? 0u : 1u);
    }
    static std::uint32_t size(const State& s) { return s.texts.size(); }
};
// pop_back(), erase(i), clear() of the numbers or the lines.
enum class Op { pop, erase, clear };
template <Op op, class V>
struct Remove {
    static auto proxy(auto root) { return V::at(root); }
    static bool write(auto& p, int i) {
        const std::uint32_t n = p.size();
        if (op == Op::erase) return p.erase(std::uint32_t(i)) == (std::uint32_t(i) < n) && p.valid();
        if (op == Op::pop) p.pop_back();
        else p.clear();
        return p.valid();
    }
    static bool done(const State& s, int i, std::uint32_t before) {
        const auto& v = V::of(s);
        const std::uint32_t gone = op == Op::pop ? before - 1 : std::uint32_t(i);   // (its index)
        if (v.size() != (op == Op::clear ? 0u : before - (gone < before ? 1u : 0u))) return false;
        for (std::uint32_t k = 0; k < v.size(); ++k)
            if (!(v[k] == V::value(int(k < gone ? k : k + 1)))) return false;
        return true;
    }
    static std::uint32_t size(const State& s) { return V::of(s).size(); }
};
struct Numbers {
    static auto& of(auto& s) { return s.n; }
    static auto at(auto r) { return r.n(); }
    static std::int64_t value(int i) { return i; }
};
struct Lines {
    static auto& of(auto& s) { return s.lines; }
    static auto at(auto r) { return r.lines(); }
    static std::string value(int i) { return word(i); }
};
// m[key] = i: a present key (even i below the entries) or a new one.
template <class Map, class Key>
struct Index {
    static auto proxy(auto root) { return Map::at(root); }
    static bool write(auto& p, int i) {
        auto v = p[Key::of(i)];
        v = i;
        return v.valid();
    }
    static bool done(const State& s, int i, std::uint32_t before) {
        const auto& m = Map::of(s);
        const auto at = m.find(Key::of(i));
        return at != m.end() && (*at).second == i && m.size() == before + (Index::present(i, before) ? 0u : 1u);
    }
    static bool present(int i, std::uint32_t before) { return i % 2 == 0 && std::uint32_t(i / 2) < before; }
    static std::uint32_t size(const State& s) { return Map::of(s).size(); }
};
struct Int { static std::int32_t of(int i) { return i; } };
struct Word { static std::string of(int i) { return word(i); } };
struct Ints { static auto& of(auto& s) { return s.ints; } static auto at(auto r) { return r.ints(); } };
struct Names { static auto& of(auto& s) { return s.names; } static auto at(auto r) { return r.names(); } };
struct Hashed { static auto& of(auto& s) { return s.hashed; } static auto at(auto r) { return r.hashed(); } };

template <class W>
std::uint32_t size_of(Buffer& b) {
    return b.read([](const State& s) { return W::size(s); });
}
template <class W>
bool done(Buffer& b, int i, std::uint32_t before) {
    return b.read([&](const State& s) { return W::done(s, i, before); });
}
std::string bytes(const Buffer& b) { return {b.raw().data(), std::size_t(b.raw().arena()->used_end)}; }

template <class W>
void states(int entries, int i) {
    {   // plain
        auto b = make(entries);
        const auto before = size_of<W>(b);
        auto p = W::proxy(b.root());
        REQUIRE(W::write(p, i) && b.ok() && done<W>(b, i, before));
    }
    {   // hooked: the third delta carries the write only when it was touched
        auto b = make(entries);
        const auto before = size_of<W>(b);
        Buffer replica{xo::XUntypedBuffer(4096, xo::maximum_capacity(std::size_t(4) << 20).with_growth(xo::XGrowPolicy::Automatic))};
        xo::XDeltaBaseline baseline;
        xo::XDeltaCursor cursor;
        xo::XDeltaOptions touched;
        touched.touched_only = true;
        std::string delta;
        for (int round = 0; round < 3; ++round) {
            if (round == 2) {
                auto p = W::proxy(b.root());
                REQUIRE(W::write(p, i) && b.ok());
            }
            const auto stats = xo::save_delta_into(b, delta, baseline, touched);
            REQUIRE(b.ok() && stats.key == (round == 0));
            REQUIRE(stats.empty || bool(xbuffer_test::apply_checked(replica, delta, cursor)));
        }
        REQUIRE(done<W>(b, i, before) && done<W>(replica, i, before));
    }
    {   // in a transaction, refused and then accepted
        auto b = make(entries);
        const auto before = size_of<W>(b);
        const std::string was = bytes(b);
        for (const bool accept : {false, true}) {
            bool wrote = false;
            const xo::XStatus status = b.transact([&](auto root) {
                auto p = W::proxy(root);
                wrote = W::write(p, i);
                return accept;
            });
            REQUIRE(wrote && bool(status) == accept && b.ok());
            if (!accept) REQUIRE(bytes(b) == was);
        }
        REQUIRE(done<W>(b, i, before));
    }
    {   // moved after the proxy was made
        auto b = make(entries);
        const auto before = size_of<W>(b);
        auto p = W::proxy(b.root());
        const void* const from = b.raw().get_address();
        auto lines = b.root().lines();
        std::uint32_t added = 0;
        while (b.raw().get_address() == from) REQUIRE(lines.emplace_back(word(int(added++))).valid());
        for (; added; --added) lines.pop_back();
        REQUIRE(W::write(p, i) && b.ok() && done<W>(b, i, before));
    }
    {   // the buffer loaded other content since
        auto b = make(entries);
        const std::string other = make(entries + 1).save_verified();
        auto p = W::proxy(b.root());
        REQUIRE(bool(b.raw().template try_reload_verified<State>(xo::XByteView(other))));
        const std::string was = bytes(b);
        REQUIRE(!W::write(p, i) && b.error() == xo::XErrc::stale && bytes(b) == was);
    }
    {   // the buffer is gone, or gave its content away
        std::optional<Buffer> b(make(entries));
        auto p = W::proxy(b->root());
        b.reset();
        REQUIRE(!W::write(p, i));
        auto from = make(entries);
        const auto before = size_of<W>(from);
        auto q = W::proxy(from.root());
        auto to = std::move(from);
        const bool wrote = W::write(q, i);   // the proxy follows the content or refuses
        REQUIRE(to.ok() && (wrote ? done<W>(to, i, before) : size_of<W>(to) == before));
    }
}

// Removals from the other containers, each through a stale proxy, one that
// names nothing (an element past the end) and a valid one that finds nothing.
void removals() {
    const auto each = [](auto root, std::uint32_t line, auto&& f) {
        f([=] { root.title().clear(); }, false);
        f([=] { root.lines()[line].clear(); }, true);
        f([=] { root.lines().pop_back(); }, false);
        f([=] { root.lines().clear(); }, false);
        f([=] { return root.lines().erase(line); }, false);
        f([=] { return root.ids().erase(-1); }, false);
        f([=] { root.ids().clear(); }, false);
        f([=] { return root.ints().erase(-1); }, false);
        f([=] { root.ints().clear(); }, false);
        f([=] { return root.names().erase("none"); }, false);
        f([=] { return root.hashed().erase(-1); }, false);
        f([=] { root.hashed().clear(); }, false);
        f([=] { root.rows()[line].clear(); }, true);
        f([=] { root.rows()[line].pop_back(); }, true);
        f([=] { return root.rows()[line].erase(0); }, true);
        f([=] { root.sets()[line].clear(); }, true);
        f([=] { return root.sets()[line].erase(1); }, true);
        f([=] { root.maps()[line].clear(); }, true);
        f([=] { return root.maps()[line].erase(1); }, true);
        f([=] { root.hashes()[line].clear(); }, true);
        f([=] { return root.hashes()[line].erase(1); }, true);
    };
    const auto refuses = [](auto&& removal) {   // a removal that tells returns false
        if constexpr (std::is_void_v<decltype(removal())>) return removal(), true;
        else return !removal();
    };
    auto b = make(3);
    each(b.root(), 99, [&](auto&& removal, bool names_nothing) {
        REQUIRE(refuses(removal) && b.error() == (names_nothing ? xo::XErrc::out_of_range : xo::XErrc::ok));
        b.clear_error();
    });
    REQUIRE(b.read([](const State& s) { return s.lines.empty() && s.ints.empty() && s.hashed.empty() && s.names.size() == 3; }));
    b = make(3);
    const auto old = b.root();
    REQUIRE(bool(b.raw().template try_reload_verified<State>(xo::XByteView(make(4).save_verified()))));
    const std::string was = bytes(b);
    each(old, 0, [&](auto&& removal, bool) {
        REQUIRE(refuses(removal) && b.error() == xo::XErrc::stale && bytes(b) == was);
        b.clear_error();
    });
}

template <class W>
void run(const char* name) {
    g_where = name;
    for (const int entries : {0, 1, 40})
        for (const int i : {0, 1, 24, 78, 200}) states<W>(entries, i);
}

// Random texts added, appended to, replaced and removed: the content equals std's. A write
// that fails (at the maximum) changes nothing.
void random_texts(unsigned seed) {
    std::mt19937 rng(seed);
    const auto pick = [&](std::size_t n) { return std::uint32_t(rng() % (n ? n : 1)); };
    auto b = Buffer::create(1024, xo::maximum_capacity(seed % 2 ? std::size_t(8) << 10 : std::size_t(1) << 20));
    std::vector<std::string> lines;
    std::map<std::int32_t, std::string> texts;
    auto held = b.root().lines();
    for (int step = 0; step < 2000; ++step) {
        std::string t(pick(pick(8) ? 40 : 600), char('a' + pick(26)));
        auto fresh = b.root().lines();
        auto& p = pick(2) ? held : fresh;
        const std::uint32_t at = pick(lines.size());
        switch (const std::uint32_t op = pick(16)) {
            case 0: case 1: if (p.emplace_back(t).valid()) lines.push_back(t); break;
            case 2: if (p.push_back(std::string_view(t))) lines.push_back(t); break;
            case 3: if (p.emplace_back(t.c_str()).valid()) lines.push_back(t); break;
            case 4: if (p.emplace_back("a literal, not inline").valid()) lines.push_back("a literal, not inline"); break;
            case 5: case 6: {   // a view of the buffer's own characters
                const std::string_view own = lines.empty() ? std::string_view() : b.plain_root().lines[at].view();
                t = std::string(own);
                if (op == 5 ? p.emplace_back(own).valid() : (b.root().texts().insert_or_assign(7, own), b.ok()))
                    op == 5 ? lines.push_back(t) : void(texts[7] = t);
                break;
            }
            case 7: case 8: {
                const std::int32_t key = std::int32_t(pick(20));
                (void)b.root().texts().insert_or_assign(key, t);
                if (b.ok()) texts[key] = t;
                break;
            }
            case 9: case 11: case 12: case 13: {   // append, a few characters or its own
                if (lines.empty()) break;
                if (op != 9) t.resize(pick(7));
                const std::string_view own = b.plain_root().lines[at].view().substr(0, lines[at].size() / 2);
                if (op == 11) t = std::string(own);
                if (p[at].append(op == 11 ? own : std::string_view(t))) lines[at] += t;
                break;
            }
            case 14: if (p.erase(at)) lines.erase(lines.begin() + at); break;
            case 10: p.pop_back(); if (!lines.empty()) lines.pop_back(); break;
            default: if (pick(20) == 0) p.clear(), lines.clear(); break;
        }
        b.clear_error();
        REQUIRE(b.read([&](const State& s) {
            bool same = s.lines.size() == lines.size() && s.texts.size() == texts.size();
            for (std::uint32_t i = 0; same && i < lines.size(); ++i) same = s.lines[i] == lines[i];
            for (const auto& [key, value] : texts) same = same && s.texts.find(key)->second == value;
            return same;
        }));
    }
}
} // namespace

int main() {
    run<Push>("vector.push_back");
    run<Emplace>("vector.emplace_back");
    run<Index<Ints, Int>>("map[int]");
    run<Index<Names, Word>>("map[string]");
    run<Index<Hashed, Int>>("hash map[int]");
    run<Text>("vector.emplace_back(text)");
    run<Title<true>>("string.append");
    run<Title<false>>("string.assign");
    run<AssignText>("map.insert_or_assign(text)");
    run<Remove<Op::pop, Numbers>>("numbers.pop_back");
    run<Remove<Op::erase, Numbers>>("numbers.erase");
    run<Remove<Op::clear, Numbers>>("numbers.clear");
    run<Remove<Op::pop, Lines>>("lines.pop_back");
    run<Remove<Op::erase, Lines>>("lines.erase");
    run<Remove<Op::clear, Lines>>("lines.clear");
    g_where = "removals";
    removals();
    g_where = "random texts";
    for (unsigned seed = 0; seed < 8; ++seed) random_texts(seed);
    std::printf("ok\n");
    return 0;
}
