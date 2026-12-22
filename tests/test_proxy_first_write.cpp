// The first write of a new proxy (xbuffer_proxy.hpp). A proxy resolves its
// container inline on its first push when its buffer needs nothing else; map
// proxies return m[key] from the place their insertion found. Every write here
// is a proxy's first, in each state in which that short way is wrong:
//   - plain: the short way itself, on a new object and on a filled one;
//   - hooked: the buffer keeps a touch log, so the write is touched (a
//     touched_only delta brings a replica to the source);
//   - in a transaction: a refused one leaves the bytes as they were;
//   - moved: the payload moved after the proxy was made, so the write lands in
//     the new one;
//   - stale: the buffer loaded other content since, or is gone: the write is
//     refused, records XErrc::stale (nothing for a buffer that is gone) and
//     changes nothing.
// No try/catch: also built as test_proxy_first_write_noexc.
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_delta.hpp"
#include "xbuffer_hash_map.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>

namespace xo = xbuffer;

namespace first_write {
struct State {
    xo::XVector<std::int64_t> n;
    xo::XVector<xo::XString> lines;
    xo::XMap<std::int32_t, std::int32_t> ints;
    xo::XMap<xo::XString, std::int32_t> names;
    xo::XHashMap<std::int32_t, std::int32_t> hashed;
    std::int32_t last{};
};
} // namespace first_write
XBUFFER_RECORD(first_write::State, n, lines, ints, names, hashed, last)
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
        }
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
            const auto stats = b.save_delta_into(delta, baseline, touched);
            REQUIRE(b.ok() && stats.key == (round == 0));
            REQUIRE(stats.empty || bool(replica.raw().template try_apply_delta_verified<State>(delta, cursor)));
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

template <class W>
void run(const char* name) {
    g_where = name;
    for (const int entries : {0, 1, 40})
        for (const int i : {0, 1, 24, 78, 200}) states<W>(entries, i);
}
} // namespace

int main() {
    run<Push>("vector.push_back");
    run<Emplace>("vector.emplace_back");
    run<Index<Ints, Int>>("map[int]");
    run<Index<Names, Word>>("map[string]");
    run<Index<Hashed, Int>>("hash map[int]");
    std::printf("ok\n");
    return 0;
}
