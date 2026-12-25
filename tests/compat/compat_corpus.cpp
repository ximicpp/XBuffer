// Cross-version corpus of XBuffer 2.x (docs/RELEASING.md sections 1.1 and 3,
// tests/compat/README.md).
//
// One source for every release from 2.0.0 on. Built against a release's
// headers it writes that release's corpus; built against any release it reads
// the corpus of any other. A corpus holds, for fixed inputs:
//   w.*  whole wires of one root in every send form: automatic (a fresh buffer
//        and a churned one), dense, free_runs (a sparse wire), zero_runs (2.0.0
//        only), save_compact with the default slack and with slack 0;
//   d.*  image delta streams, a key delta and four deltas each: by compare,
//        touched_only, a touches baseline (run frames), with the digest, with
//        whole blocks (written by the 2.x releases, read by all); and a late
//        joiner's key delta (key_delta_into);
//   f.*  an add-only family (XSpare, XBUFFER_SCHEMA_FAMILY): whole wires of both
//        versions, a delta stream from the newer version, and the handshake
//        hello and ack of both versions;
//   m.*  fixed messages: one record, a batch, and a batch of each version of an
//        add-only family;
//   h.*  a root with hash maps (XHashMap, xbuffer_hash_map.hpp): a compact wire
//        and a delta stream. Written and read by releases that have the header
//        (2.3.0 on); earlier ones skip these entries.
// Each entry carries what the writer's library made of it: the digest of the
// content (every field the types name, read through the public API) and, for
// wires and image deltas, the hash of the image the entry loads as (its dense
// save). A reader takes each entry every way the stable API offers (load with
// the full check; XReceiver reload admit and full; the bounds-tier view of a
// dense wire; apply_delta; the other version of the family) and requires the writer's digest and image. It also
// edits each whole wire and requires the writer's digest after the same edit.
//
// The corpora in tests/compat/corpus are frozen: they are read by whatever
// revision of this file is current. So:
//   - never change what an existing case writes or how its digest is formed;
//     add new cases under new names;
//   - use only interfaces that 2.0.0 has; guard anything newer with
//     XBUFFER_VERSION_AT_LEAST, so that every release still builds this file.
//
// usage:
//   compat_corpus                     write a corpus in memory, twice (the same
//                                     bytes), and read it; with
//                                     COMPAT_CORPUS_EMBEDDED (the CTest build)
//                                     also read the frozen corpora
//   compat_corpus --write FILE        write this build's corpus
//   compat_corpus --read FILE...      read corpora written by any 2.x build
//   compat_corpus --compare OLD NEW   every entry of OLD is in NEW with the same
//                                     bytes and digests (a frozen corpus against
//                                     a fresh one from the same release)
//   compat_corpus --version           the library version this build sees
// Exit status 0 when every check passed.
#define XBUFFER_FORCE_FULL_CHECK 0   // admit is the real admit path; full is asked for explicitly
#include "xbuffer.hpp"
#if __has_include("contrib/handshake/xbuffer_handshake.hpp")
#  include "contrib/handshake/xbuffer_handshake.hpp"
#else   // up to 2.5
#  include "xbuffer_handshake.hpp"
#endif
#include "xbuffer_receiver.hpp"
#if __has_include("contrib/delta/xbuffer_delta.hpp")
#  include "contrib/delta/xbuffer_delta.hpp"
#else   // up to 2.5: member functions
namespace xbuffer {
template <class T, class... Options>
void save_delta_into(XBuffer<T>& b, std::string& out, XDeltaBaseline& base, const Options&... options) {
    b.save_delta_into(out, base, options...);
}
template <XLink L, class T>
XStatus apply_delta(XReceiver<L>& rx, XBuffer<T>& b, const std::string& delta, XDeltaCursor& cursor) {
    return rx.apply_delta(b, delta, cursor);
}
} // namespace xbuffer
#endif
#if __has_include("xbuffer_fixed_message.hpp")
#  include "xbuffer_fixed_message.hpp"
#else   // 2.1.0 and 2.1.1 keep it here
#  include "contrib/trading/xbuffer_fixed_message.hpp"
#endif
#if __has_include("experimental/xbuffer_hash_map.hpp")
#  include "experimental/xbuffer_hash_map.hpp"
#  define COMPAT_HASH_MAP 1
#elif __has_include(<xbuffer_hash_map.hpp>)   // 2.3.0 to 2.5.0
#  include <xbuffer_hash_map.hpp>
#  define COMPAT_HASH_MAP 1
#else
#  define COMPAT_HASH_MAP 0
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <map>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xo = xbuffer;

// ---- types ------------------------------------------------------------------
// No implicit padding anywhere (checked below), so every byte of a wire is a
// field's and the corpus is the same on every compiler.

namespace cc {
enum class Kind : std::uint8_t { none = 0, sword = 1, bow = 2, staff = 3 };
struct Vec3 {
    float x{};
    float y{};
    float z{};
};
struct Item {
    std::uint32_t id{};
    bool equipped{};
    Kind kind{};
    std::uint16_t count{};
    double weight{};
    xo::XString name;
    xo::XVector<std::uint16_t> stats;
};
struct Unit {
    std::int64_t hp{};
    Vec3 pos;
    std::array<std::int16_t, 6> slots{};
    xo::XString tag;
    std::uint32_t flags{};
};
struct World {
    std::uint64_t seed{};
    std::int8_t i8{};
    std::uint8_t u8{};
    std::int16_t i16{};
    std::int32_t i32{};
    std::uint32_t u32{};
    float f32{};
    std::int64_t i64{};
    double f64{};
    bool flag{};
    Kind kind{};
    std::uint16_t u16{};
    xo::XString title;
    xo::XString code;
    xo::XVector<Unit> units;
    xo::XVector<Item> items;
    xo::XMap<std::int64_t, Item> by_id;
    xo::XSet<std::uint32_t> tags;
    xo::XMap<xo::XString, std::uint32_t> counters;
    xo::XVector<xo::XString> names;
    xo::XVector<std::uint64_t> big;
    xo::XOptional<xo::XString> motd;
    xo::XOptional<std::int32_t> level;
};
} // namespace cc

// Fixed messages: every scalar width, an array, an enum and bools.
namespace ccm {
struct Tick {
    std::uint64_t seq{};
    double price{};
    std::int32_t qty{};
    float ratio{};
    std::array<std::int16_t, 3> levels{};
    cc::Kind kind{};
    bool firm{};
};
} // namespace ccm

// The add-only family: version 2 takes star and vip from version 1's spare
// (rank from Move's, a fixed message).
namespace fam1 {
struct Move {
    std::uint32_t unit{};
    std::int32_t x{};
    std::int32_t y{};
    xo::XSpare<4> spare{};
};
struct Hero {
    std::int32_t id{};
    std::int32_t level{};
    xo::XString name;
    xo::XSpare<8> spare{};
};
struct Player {
    std::uint64_t uid{};
    std::int32_t gold{};
    std::int32_t gems{};
    xo::XString nick;
    xo::XVector<Hero> heroes;
    xo::XSpare<16> spare{};
};
} // namespace fam1
namespace fam2 {
struct Move {
    std::uint32_t unit{};
    std::int32_t x{};
    std::int32_t y{};
    std::int32_t rank{};
};
struct Hero {
    std::int32_t id{};
    std::int32_t level{};
    xo::XString name;
    std::int32_t star{};
    xo::XSpare<4> spare{};
};
struct Player {
    std::uint64_t uid{};
    std::int32_t gold{};
    std::int32_t gems{};
    xo::XString nick;
    xo::XVector<Hero> heroes;
    std::int64_t vip{};
    xo::XSpare<8> spare{};
};
} // namespace fam2

XBUFFER_RECORD(cc::Vec3, x, y, z)
XBUFFER_RECORD(cc::Item, id, equipped, kind, count, weight, name, stats)
XBUFFER_RECORD(cc::Unit, hp, pos, slots, tag, flags)
XBUFFER_RECORD(cc::World, seed, i8, u8, i16, i32, u32, f32, i64, f64, flag, kind, u16, title, code, units, items,
               by_id, tags, counters, names, big, motd, level)
XBUFFER_RECORD(ccm::Tick, seq, price, qty, ratio, levels, kind, firm)
XBUFFER_RECORD(fam1::Move, unit, x, y, spare)
XBUFFER_RECORD(fam2::Move, unit, x, y, rank)
XBUFFER_RECORD(fam1::Hero, id, level, name, spare)
XBUFFER_RECORD(fam1::Player, uid, gold, gems, nick, heroes, spare)
XBUFFER_RECORD(fam2::Hero, id, level, name, star, spare)
XBUFFER_RECORD(fam2::Player, uid, gold, gems, nick, heroes, vip, spare)

XBUFFER_REGISTER_SCHEMA_NAME(cc::World, "compat.world")
XBUFFER_REGISTER_SCHEMA_NAME(fam1::Player, "compat.family.player")
XBUFFER_REGISTER_SCHEMA_NAME(fam2::Player, "compat.family.player")
XBUFFER_REGISTER_SCHEMA_NAME(ccm::Tick, "compat.fixed.tick")
XBUFFER_REGISTER_SCHEMA_NAME(fam1::Move, "compat.family.move")
XBUFFER_REGISTER_SCHEMA_NAME(fam2::Move, "compat.family.move")

#if COMPAT_HASH_MAP
namespace cch {
struct Tables {
    std::uint64_t seed{};
    xo::XHashMap<std::int64_t, cc::Item> by_id;
    xo::XHashMap<xo::XString, std::uint32_t> counters;
};
}  // namespace cch
XBUFFER_RECORD(cch::Tables, seed, by_id, counters)
XBUFFER_REGISTER_SCHEMA_NAME(cch::Tables, "compat.hash.tables")
static_assert(!xo::has_implicit_padding_v<cch::Tables>);
#endif

XBUFFER_SCHEMA_FAMILY(fam2::Player, fam1::Player)
XBUFFER_SCHEMA_FAMILY(fam2::Hero, fam1::Hero)
XBUFFER_SCHEMA_FAMILY(fam2::Move, fam1::Move)

static_assert(!xo::has_implicit_padding_v<cc::World>);
static_assert(!xo::has_implicit_padding_v<fam1::Player> && !xo::has_implicit_padding_v<fam2::Player>);

namespace {

constexpr int kCorpusFormat = 1;
constexpr const char* kMagic = "XBUFFER-COMPAT-CORPUS";

auto cap() { return xo::maximum_capacity(std::size_t(8) << 20).with_growth(xo::XGrowPolicy::Automatic); }

template <class T>
xo::XBuffer<T> make() {
    return xo::XBuffer<T>::create(4096, cap());
}

constexpr xo::XSaveOptions kDense{.emission = xo::XWireEmission::dense};
constexpr xo::XSaveOptions kRuns{.emission = xo::XWireEmission::free_runs};
constexpr xo::XCompactOptions kTight{.slack_div = 0};

// splitmix64: the inputs are the same on every platform and standard library.
struct Rng {
    std::uint64_t s;
    std::uint64_t next() {
        std::uint64_t z = (s += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
    std::uint64_t below(std::uint64_t n) { return next() % n; }
    std::string text(std::size_t lo, std::size_t hi) {
        const std::size_t n = lo + std::size_t(below(hi - lo + 1));
        std::string out(n, ' ');
        for (auto& c : out) c = char('a' + below(26));
        return out;
    }
};

// ---- digests ------------------------------------------------------------------

struct Fnv {
    std::uint64_t h = 0xcbf29ce484222325ull;
    Fnv& bytes(const void* p, std::size_t n) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (std::size_t i = 0; i < n; ++i) {
            h ^= b[i];
            h *= 0x100000001b3ull;
        }
        return *this;
    }
    Fnv& u(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= std::uint8_t(v >> (8 * i));
            h *= 0x100000001b3ull;
        }
        return *this;
    }
    Fnv& f(float v) { return u(std::bit_cast<std::uint32_t>(v)); }
    Fnv& d(double v) { return u(std::bit_cast<std::uint64_t>(v)); }
    Fnv& s(std::string_view v) {
        u(v.size());
        return bytes(v.data(), v.size());
    }
};

std::uint64_t hash_bytes(std::string_view b) { return Fnv{}.bytes(b.data(), b.size()).h; }

template <class V>
void add_u16s(Fnv& f, const V& v) {
    f.u(v.size());
    for (const auto x : v) f.u(x);
}

void add(Fnv& f, const cc::Item& it) {
    f.u(it.id).u(it.equipped).u(std::uint8_t(it.kind)).u(it.count).d(it.weight).s(it.name.view());
    add_u16s(f, it.stats);
}
void add(Fnv& f, const cc::Unit& u) {
    f.u(std::uint64_t(u.hp)).f(u.pos.x).f(u.pos.y).f(u.pos.z);
    for (const auto s : u.slots) f.u(std::uint64_t(std::int64_t(s)));
    f.s(u.tag.view()).u(u.flags);
}

std::uint64_t digest(const cc::World& w) {
    Fnv f;
    f.u(w.seed).u(std::uint64_t(std::int64_t(w.i8))).u(w.u8).u(std::uint64_t(std::int64_t(w.i16)));
    f.u(std::uint64_t(std::int64_t(w.i32))).u(w.u32).f(w.f32).u(std::uint64_t(w.i64)).d(w.f64);
    f.u(w.flag).u(std::uint8_t(w.kind)).u(w.u16).s(w.title.view()).s(w.code.view());
    f.u(w.units.size());
    for (const auto& u : w.units) add(f, u);
    f.u(w.items.size());
    for (const auto& it : w.items) add(f, it);
    f.u(w.by_id.size());
    for (const auto& kv : w.by_id) {
        f.u(std::uint64_t(kv.first));
        add(f, kv.second);
    }
    f.u(w.tags.size());
    for (const auto t : w.tags) f.u(t);
    f.u(w.counters.size());
    for (const auto& kv : w.counters) f.s(kv.first.view()).u(kv.second);
    f.u(w.names.size());
    for (const auto& n : w.names) f.s(n.view());
    f.u(w.big.size());
    for (const auto b : w.big) f.u(b);
    f.u(w.motd.has_value());
    if (w.motd.has_value()) f.s(w.motd->view());
    f.u(w.level.has_value());
    if (w.level.has_value()) f.u(std::uint64_t(std::int64_t(*w.level)));
    return f.h;
}

// The fields of each family version; version 1 does not read its spare bytes.
void add(Fnv& f, const fam1::Hero& h) {
    f.u(std::uint64_t(std::int64_t(h.id))).u(std::uint64_t(std::int64_t(h.level))).s(h.name.view());
}
void add(Fnv& f, const fam2::Hero& h) {
    f.u(std::uint64_t(std::int64_t(h.id))).u(std::uint64_t(std::int64_t(h.level))).s(h.name.view());
    f.u(std::uint64_t(std::int64_t(h.star)));
}
std::uint64_t digest(const fam1::Player& p) {
    Fnv f;
    f.u(p.uid).u(std::uint64_t(std::int64_t(p.gold))).u(std::uint64_t(std::int64_t(p.gems))).s(p.nick.view());
    f.u(p.heroes.size());
    for (const auto& h : p.heroes) add(f, h);
    return f.h;
}
std::uint64_t digest(const fam2::Player& p) {
    Fnv f;
    f.u(p.uid).u(std::uint64_t(std::int64_t(p.gold))).u(std::uint64_t(std::int64_t(p.gems))).s(p.nick.view());
    f.u(p.heroes.size());
    for (const auto& h : p.heroes) add(f, h);
    f.u(std::uint64_t(p.vip));
    return f.h;
}

// ---- the corpus file ------------------------------------------------------------
// XBUFFER-COMPAT-CORPUS 1
// version <XBUFFER_VERSION_STRING of the writer>
// entry <name> <bytes> [<key>=<16 hex digits>]...
// <bytes>
// ...
// end

struct Entry {
    std::string name;
    std::string bytes;
    std::map<std::string, std::uint64_t> meta;
    std::uint64_t at(const char* key) const {
        const auto it = meta.find(key);
        return it == meta.end() ? 0 : it->second;
    }
    bool has(const char* key) const { return meta.count(key) != 0; }
};
struct Corpus {
    std::string version;
    std::vector<Entry> entries;
    const Entry* find(std::string_view name) const {
        for (const auto& e : entries)
            if (e.name == name) return &e;
        return nullptr;
    }
    Entry& add(std::string name, std::string bytes) {
        entries.push_back(Entry{std::move(name), std::move(bytes), {}});
        return entries.back();
    }
};

std::string hex16(std::uint64_t v) {
    char b[17];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
    return b;
}

std::string serialize(const Corpus& c) {
    std::string out = std::string(kMagic) + " " + std::to_string(kCorpusFormat) + "\nversion " + c.version + "\n";
    for (const auto& e : c.entries) {
        out += "entry " + e.name + " " + std::to_string(e.bytes.size());
        for (const auto& [k, v] : e.meta) out += " " + k + "=" + hex16(v);
        out += "\n";
        out += e.bytes;
        out += "\n";
    }
    out += "end\n";
    return out;
}

bool parse(std::string_view in, Corpus& c, std::string& error) {
    std::size_t pos = 0;
    auto line = [&](std::string& out) {
        const std::size_t nl = in.find('\n', pos);
        if (nl == std::string_view::npos) return false;
        out.assign(in.substr(pos, nl - pos));
        pos = nl + 1;
        return true;
    };
    std::string l;
    if (!line(l) || l != std::string(kMagic) + " " + std::to_string(kCorpusFormat)) {
        error = "not a corpus of format " + std::to_string(kCorpusFormat);
        return false;
    }
    if (!line(l) || l.rfind("version ", 0) != 0) {
        error = "no version line";
        return false;
    }
    c.version = l.substr(8);
    for (;;) {
        if (!line(l)) {
            error = "no end line";
            return false;
        }
        if (l == "end") break;
        std::istringstream words(l);
        std::string word, name;
        std::size_t size = 0;
        if (!(words >> word >> name >> size) || word != "entry") {
            error = "bad entry line: " + l;
            return false;
        }
        Entry e{name, {}, {}};
        while (words >> word) {
            const std::size_t eq = word.find('=');
            if (eq == std::string::npos || word.size() - eq - 1 != 16) {
                error = "bad entry value: " + word;
                return false;
            }
            e.meta[word.substr(0, eq)] = std::stoull(word.substr(eq + 1), nullptr, 16);
        }
        if (in.size() - pos < size + 1 || in[pos + size] != '\n') {
            error = "entry " + name + " is cut short";
            return false;
        }
        e.bytes.assign(in.substr(pos, size));
        pos += size + 1;
        c.entries.push_back(std::move(e));
    }
    if (c.entries.empty()) {
        error = "no entries";
        return false;
    }
    return true;
}

// ---- checks -------------------------------------------------------------------

struct Report {
    std::string corpus;   // what is being read
    std::string entry;
    int checks = 0;
    int failures = 0;
    void fail(const std::string& what) {
        ++failures;
        std::fprintf(stderr, "FAIL %s %s: %s\n", corpus.c_str(), entry.c_str(), what.c_str());
    }
    void expect(bool ok, const std::string& what) {
        ++checks;
        if (!ok) fail(what);
    }
    void same(std::uint64_t got, std::uint64_t want, const std::string& what) {
        ++checks;
        if (got != want) fail(what + ": " + hex16(got) + ", writer " + hex16(want));
    }
    void status(const xo::XStatus& st, const std::string& what) {
        ++checks;
        if (!st) fail(what + ": " + st.error().message);
    }
};

std::uint32_t le32(std::string_view b, std::size_t at) {
    std::uint32_t v = 0;
    for (int i = 3; i >= 0; --i) v = v << 8 | static_cast<unsigned char>(b[at + std::size_t(i)]);
    return v;
}
// Wire 3.0 header: extent_count at byte 28; nonzero: a sparse wire.
bool sparse(std::string_view wire) { return wire.size() >= 40 && le32(wire, 28) != 0; }

template <class T>
std::string dense_image(xo::XBuffer<T>& b) {
    return b.save_verified(kDense);
}

// ---- whole wires (w.*) ------------------------------------------------------------

void set_item(cc::Item& it, Rng& in, int i) {
    it.id = std::uint32_t(in.next());
    it.equipped = in.below(2) == 1;
    it.kind = cc::Kind(in.below(4));
    it.count = std::uint16_t(in.next());
    it.weight = double(in.below(1u << 20)) / 64.0;
    it.name = in.text(i % 2 ? 0 : 12, i % 2 ? 10 : 30);   // inline and heap strings
    const std::size_t n = std::size_t(in.below(6));
    for (std::size_t k = 0; k < n; ++k) it.stats.push_back(std::uint16_t(in.next()));
}

void fill(cc::World& w, Rng& in) {
    w.seed = in.next();
    w.i8 = std::int8_t(in.next());
    w.u8 = std::uint8_t(in.next());
    w.i16 = std::int16_t(in.next());
    w.i32 = std::int32_t(in.next());
    w.u32 = std::uint32_t(in.next());
    w.f32 = float(in.below(1u << 20)) / 16.0f;
    w.i64 = std::int64_t(in.next());
    w.f64 = double(in.below(1u << 30)) / 1024.0;
    w.flag = in.below(2) == 1;
    w.kind = cc::Kind(in.below(4));
    w.u16 = std::uint16_t(in.next());
    w.title = in.text(24, 40);
    w.code = in.text(3, 10);
    for (int i = 0; i < 12; ++i) {
        auto& u = w.units.emplace_back();
        u.hp = std::int64_t(in.next());
        u.pos.x = float(in.below(4096)) / 8.0f;
        u.pos.y = -1.5f;
        u.pos.z = float(i);
        for (auto& s : u.slots) s = std::int16_t(in.next());
        u.tag = in.text(0, 16);
        u.flags = std::uint32_t(in.next());
    }
    for (int i = 0; i < 16; ++i) set_item(w.items.emplace_back(), in, i);
    for (int i = 0; i < 10; ++i) {
        const auto key = std::int64_t(in.below(100000));
        set_item(w.by_id[key], in, i);
    }
    for (int i = 0; i < 20; ++i) w.tags.insert(std::uint32_t(in.next()));
    for (int i = 0; i < 10; ++i) {
        auto key = in.text(4, 20);
        const auto value = std::uint32_t(in.next());
        w.counters.insert_or_assign(std::move(key), value);
    }
    for (int i = 0; i < 6; ++i) w.names.emplace_back(in.text(0, 30));
    for (int i = 0; i < 64; ++i) w.big.push_back(in.next());
    w.motd = in.text(12, 30);
    w.level = std::int32_t(in.below(1000));
}

xo::XBuffer<cc::World> make_world() {
    auto b = make<cc::World>();
    Rng in{0x00c0ffee12345678ull};
    fill(b.plain_root(), in);
    return b;
}

// Holes: an erase, cleared vectors, a relocated vector and one large deletion
// (eight heap strings of 1.5 KiB side by side, freed after the vector behind
// them moved past them), so free_runs skips a run and the automatic emission
// sends the compact wire.
void churn(cc::World& w) {
    Rng in{0x0c4a11ce5eed0001ull};
    for (int i = 0; i < 8; ++i) w.names.emplace_back(std::string(1500 + 8 * std::size_t(i), char('A' + i)));
    for (int i = 0; i < 200; ++i) w.big.push_back(in.next());
    for (int i = 0; i < 8; ++i) w.names.pop_back();
    w.items.erase(w.items.begin() + 1);
    for (auto& it : w.items)
        if (in.below(2)) it.stats.clear();
    w.title = "t";
    w.units.reserve(w.units.capacity() * 2 + 1);
    w.by_id.erase(w.by_id.begin()->first);
    w.motd.reset();
}

// The fixed edits of a received wire: scalars, inserts and erases in every
// container, an inline string made long, a reset optional.
void edit(cc::World& w) {
    Rng in{0x5eed00ed5eed00edull};
    w.seed ^= 0x00ff00ff00ff00ffull;
    w.f64 = w.f64 * 2.0 + 0.25;
    w.title = "a title edited by the receiver, long enough for a heap block";
    w.code = "short";
    auto& first = w.items.front();
    first.equipped = !first.equipped;
    first.name = "renamed by the receiver to need a heap block";
    first.stats.push_back(0xbeef);
    w.items.erase(w.items.begin() + 2);
    set_item(w.items.emplace_back(), in, 3);
    w.units.back().hp = -1;
    w.units.back().tag = "u";
    w.units.pop_back();
    w.tags.insert(7u);
    w.tags.erase(*w.tags.begin());
    w.counters.insert_or_assign(std::string("edited-key"), std::uint32_t{42});
    set_item(w.by_id[-1], in, 1);
    if (!w.names.empty()) w.names.pop_back();
    for (int i = 0; i < 40; ++i) w.big.push_back(in.next());
    if (w.motd.has_value()) w.motd.reset();
    else w.motd = std::string("a message of the day from the receiver");
    w.level = std::int32_t(5);
}

void put_wire(Corpus& c, const char* name, std::string wire) {
    auto loaded = xo::XBuffer<cc::World>::load(wire, cap());
    Entry& e = c.add(name, std::move(wire));
    e.meta["content"] = digest(loaded.plain_root());
    e.meta["image"] = hash_bytes(dense_image(loaded));
    e.meta["sparse"] = sparse(e.bytes) ? 1 : 0;
    edit(loaded.plain_root());
    e.meta["edited"] = digest(loaded.plain_root());
}

void write_wires(Corpus& c) {
    auto fresh = make_world();
    put_wire(c, "w.auto", fresh.save_verified());
    auto churned = make_world();
    churn(churned.plain_root());
    put_wire(c, "w.dense", churned.save_verified(kDense));
    put_wire(c, "w.free_runs", churned.save_verified(kRuns));
    put_wire(c, "w.auto_churned", churned.save_verified());
    put_wire(c, "w.compact", churned.save_compact());
    put_wire(c, "w.compact0", churned.save_compact(kTight));
#if !XBUFFER_VERSION_AT_LEAST(2, 1, 0)
    // Removed from senders in 2.1.0; every 2.x receiver still takes it.
    put_wire(c, "w.zero_runs", churned.save_verified(xo::XSaveOptions{.emission = xo::XWireEmission::zero_runs}));
#endif
}

void read_wire(Report& r, const Entry& e) {
    const std::uint64_t content = e.at("content"), image = e.at("image"), edited = e.at("edited");
    auto loaded = xo::XBuffer<cc::World>::try_load(e.bytes, cap());
    r.expect(bool(loaded), "load (full check)");
    if (!loaded) {
        r.fail(loaded.error().message);
        return;
    }
    r.same(digest(loaded->plain_root()), content, "load: content");
    r.same(hash_bytes(dense_image(*loaded)), image, "load: image");

    xo::XReceiver<xo::XLink::from_server> rx(cap());
    xo::XBuffer<cc::World> admit, full;
    r.status(rx.reload(admit, e.bytes), "reload admit");
    if (admit.has_root()) {
        r.same(digest(admit.plain_root()), content, "reload admit: content");
        r.same(hash_bytes(dense_image(admit)), image, "reload admit: image");
    }
    r.status(rx.template reload<xo::XCheck::full>(full, e.bytes), "reload full");
    if (full.has_root()) r.same(digest(full.plain_root()), content, "reload full: content");

    if (e.at("sparse") == 0) {
        // The bounds tier reads a dense wire in place, from 8-byte aligned bytes.
        std::vector<std::uint64_t> words((e.bytes.size() + 7) / 8);
        std::memcpy(words.data(), e.bytes.data(), e.bytes.size());
        const std::span<const std::byte> bytes(reinterpret_cast<const std::byte*>(words.data()), e.bytes.size());
        xo::XReceiver<xo::XLink::from_client> up(cap());
        auto v = up.view<cc::World>(bytes);
        r.expect(bool(v), "view (bounds tier)");
        if (v) r.same(digest(v->root()), content, "view: content");
    }

    // A received wire edited and sent again (K5).
    edit(loaded->plain_root());
    r.same(digest(loaded->plain_root()), edited, "edited: content");
    auto again = xo::XBuffer<cc::World>::try_load(loaded->save_compact(), cap());
    r.expect(bool(again), "edited, compact, loaded again");
    if (again) r.same(digest(again->plain_root()), edited, "edited, compact, loaded again: content");
}

// ---- image deltas (d.*) -------------------------------------------------------------

struct Stream {
    const char* name;
    xo::XDeltaRecord record;
    xo::XDeltaOptions options;
    std::uint64_t id;
};
// Only the 2.x releases can send whole blocks; every receiver takes them.
template <class Options>
concept SendsWholeBlocks = requires(Options o) { o.whole_blocks = true; };
template <class Options = xo::XDeltaOptions>
Options whole_blocks() {
    Options o;
    if constexpr (SendsWholeBlocks<Options>) o.whole_blocks = true;
    return o;
}
const std::array<Stream, 5> kStreams{{
    {"d.cmp", xo::XDeltaRecord::copy, {}, 0x0101010101010101ull},
    {"d.touch", xo::XDeltaRecord::copy, xo::XDeltaOptions{.touched_only = true}, 0x0202020202020202ull},
    {"d.touches", xo::XDeltaRecord::touches, {}, 0x0303030303030303ull},
    {"d.digest", xo::XDeltaRecord::copy, xo::XDeltaOptions{.digest = true}, 0x0404040404040404ull},
    {"d.whole", xo::XDeltaRecord::copy, whole_blocks(), 0x0505050505050505ull},
}};
constexpr int kDeltaSteps = 5;   // the key delta, then steps 1 to 4

// Step k's changes, each touched after it is made.
void delta_step(xo::XBuffer<cc::World>& b, int k) {
    cc::World& w = b.plain_root();
    Rng in{0xde17a000ull + std::uint64_t(k)};
    switch (k) {
    case 1:   // one scalar: a run frame
        w.i32 += 7;
        b.touch(w.i32);
        break;
    case 2:   // strings and inserts
        w.title = "a title long enough for a heap block, written by a delta";
        b.touch(w.title);
        set_item(w.items.emplace_back(), in, 0);
        b.touch(w.items);
        set_item(w.by_id[123456], in, 1);
        b.touch(w.by_id);
        w.tags.insert(0xabcdu);
        b.touch(w.tags);
        w.counters.insert_or_assign(std::string("delta-key"), std::uint32_t{9});
        b.touch(w.counters);
        break;
    case 3:   // an erase, a relocation, frees
        w.items.erase(w.items.begin() + 1);
        b.touch(w.items);
        w.units.reserve(w.units.capacity() * 2 + 1);
        b.touch(w.units);
        w.names.clear();
        b.touch(w.names);
        break;
    case 4:   // growth past the used size, an optional
        for (int i = 0; i < 300; ++i) w.big.push_back(in.next());
        b.touch(w.big);
        w.motd.reset();
        b.touch(w.motd);
        w.level = std::int32_t(77);
        b.touch(w.level);
        break;
    default:
        break;
    }
}

std::string entry_name(const char* stream, int k) { return std::string(stream) + "." + std::to_string(k); }

void write_deltas(Corpus& c) {
    for (const Stream& s : kStreams) {
        if (s.name == std::string_view("d.whole") && !SendsWholeBlocks<xo::XDeltaOptions>) continue;
        auto snd = make_world();
        xo::XDeltaBaseline base(s.record, s.id);
        for (int k = 0; k < kDeltaSteps; ++k) {
            delta_step(snd, k);
            std::string d;
            (void)save_delta_into(snd, d, base, s.options);
            Entry& e = c.add(entry_name(s.name, k), std::move(d));
            e.meta["content"] = digest(snd.plain_root());
            e.meta["image"] = hash_bytes(dense_image(snd));
            if (k == 2 && s.name == std::string_view("d.cmp")) {
                // A late joiner of d.cmp: the key delta at version 3, then d.cmp.3 and d.cmp.4.
                std::string key;
                base.key_delta_into(key);
                Entry& j = c.add("d.join", std::move(key));
                j.meta["content"] = digest(snd.plain_root());
                j.meta["image"] = hash_bytes(dense_image(snd));
            }
        }
    }
}

void read_chain(Report& r, const std::vector<const Entry*>& chain) {
    xo::XReceiver<xo::XLink::from_server> rx(cap());
    xo::XBuffer<cc::World> replica;
    xo::XDeltaCursor cursor;
    for (const Entry* e : chain) {
        r.entry = e->name;
        const xo::XStatus st = apply_delta(rx, replica, e->bytes, cursor);
        r.status(st, "apply_delta");
        if (!st || !replica.has_root()) continue;
        r.same(digest(replica.plain_root()), e->at("content"), "apply_delta: content");
        r.same(hash_bytes(dense_image(replica)), e->at("image"), "apply_delta: image");
    }
}

void read_deltas(Report& r, const Corpus& c) {
    for (const Stream& s : kStreams) {
        std::vector<const Entry*> chain;
        for (int k = 0; k < kDeltaSteps; ++k)
            if (const Entry* e = c.find(entry_name(s.name, k))) chain.push_back(e);
        if (chain.empty()) continue;
        r.entry = s.name;
        r.expect(chain.size() == std::size_t(kDeltaSteps), "stream is complete");
        read_chain(r, chain);
    }
    const Entry* join = c.find("d.join");
    const Entry* d3 = c.find("d.cmp.3");
    const Entry* d4 = c.find("d.cmp.4");
    if (join && d3 && d4) read_chain(r, {join, d3, d4});
}

// ---- the family (f.*) ----------------------------------------------------------------

template <class P>
void fill_player(P& p, Rng& in) {
    p.uid = in.next();
    p.gold = std::int32_t(in.below(1u << 20));
    p.gems = std::int32_t(in.below(1000));
    p.nick = in.text(4, 20);
    for (int i = 0; i < 5; ++i) {
        auto& h = p.heroes.emplace_back();
        h.id = std::int32_t(in.next());
        h.level = std::int32_t(in.below(100));
        h.name = in.text(i % 2 ? 0 : 12, i % 2 ? 10 : 24);
        if constexpr (requires { h.star; }) h.star = std::int32_t(1 + in.below(5));
    }
    if constexpr (requires { p.vip; }) p.vip = std::int64_t(in.next());
}

// What a program of the other version does with a wire it relays: common
// fields edited, a hero added, sent on compact.
template <class P>
void relay_edit(P& p) {
    p.gold += 1;
    p.nick = "relayed by the other version";
    p.heroes.front().level += 1;
    auto& h = p.heroes.emplace_back();
    h.id = 4242;
    h.name = "added";
}

template <class Own, class Other>
void put_family_wire(Corpus& c, const char* name, Rng& in) {
    auto b = make<Own>();
    fill_player(b.plain_root(), in);
    Entry& e = c.add(name, b.save_verified());
    auto own = xo::XBuffer<Own>::load(e.bytes, cap());
    e.meta["content"] = digest(own.plain_root());
    e.meta["image"] = hash_bytes(dense_image(own));
    auto other = xo::XBuffer<Other>::load(e.bytes, cap());
    e.meta["other"] = digest(other.plain_root());
    if (hash_bytes(dense_image(other)) != e.meta["image"])
        throw std::runtime_error(std::string(name) + ": the other version loads another image");
    relay_edit(other.plain_root());
    e.meta["relay"] = digest(xo::XBuffer<Own>::load(other.save_compact(), cap()).plain_root());
}

template <class Own, class Other>
void read_family_wire(Report& r, const Entry& e) {
    auto own = xo::XBuffer<Own>::try_load(e.bytes, cap());
    r.expect(bool(own), "load as the written version");
    if (own) {
        r.same(digest(own->plain_root()), e.at("content"), "written version: content");
        r.same(hash_bytes(dense_image(*own)), e.at("image"), "written version: image");
    }
    auto other = xo::XBuffer<Other>::try_load(e.bytes, cap());
    r.expect(bool(other), "load as the other version");
    if (!other) return;
    r.same(digest(other->plain_root()), e.at("other"), "other version: content");
    r.same(hash_bytes(dense_image(*other)), e.at("image"), "other version: image");
    xo::XReceiver<xo::XLink::from_server> rx(cap());
    xo::XBuffer<Other> admit;
    r.status(rx.reload(admit, e.bytes), "other version: reload admit");
    if (admit.has_root()) r.same(digest(admit.plain_root()), e.at("other"), "other version, admit: content");
    relay_edit(other->plain_root());
    auto back = xo::XBuffer<Own>::try_load(other->save_compact(), cap());
    r.expect(bool(back), "relayed by the other version, loaded as the written version");
    if (back) r.same(digest(back->plain_root()), e.at("relay"), "relayed: content");
}

void family_step(xo::XBuffer<fam2::Player>& b, int k) {
    fam2::Player& p = b.plain_root();
    if (k == 1) {   // fields of version 2 and an old one
        p.vip = -3;
        p.heroes[1].star = 4;
        p.heroes[2].level += 10;
    } else if (k == 2) {   // a hero added, the nick made long
        auto& h = p.heroes.emplace_back();
        h.id = 77;
        h.star = 2;
        h.name = "a new hero";
        p.nick = "a nickname long enough for a heap block";
    }
}

void write_family(Corpus& c) {
    Rng in{0xfa111e5000000001ull};
    put_family_wire<fam1::Player, fam2::Player>(c, "f.v1.wire", in);
    put_family_wire<fam2::Player, fam1::Player>(c, "f.v2.wire", in);

    // An image delta stream from a version-2 sender.
    auto snd = make<fam2::Player>();
    fill_player(snd.plain_root(), in);
    xo::XDeltaBaseline base(0x0606060606060606ull);
    xo::XReceiver<xo::XLink::from_server> rx(cap());
    xo::XBuffer<fam1::Player> v1;
    xo::XDeltaCursor cursor;
    for (int k = 0; k < 3; ++k) {
        family_step(snd, k);
        std::string d;
        (void)save_delta_into(snd, d, base);
        if (xo::XStatus st = apply_delta(rx, v1, d, cursor); !st)
            throw std::runtime_error("family delta: the writer's own version-1 replica refused it: " +
                                     st.error().message);
        Entry& e = c.add("f.d." + std::to_string(k), std::move(d));
        e.meta["content"] = digest(snd.plain_root());
        e.meta["other"] = digest(v1.plain_root());
        e.meta["image"] = hash_bytes(dense_image(snd));
    }

    // Handshake: hellos of both versions, and this version's ack to each.
    for (const int v : {1, 2}) {
        std::string hello = v == 1 ? xo::make_schema_hello<cc::World, fam1::Player>("compat")
                                   : xo::make_schema_hello<cc::World, fam2::Player>("compat");
        std::string ack;
        const auto res = v == 1 ? xo::accept_schema_hello<cc::World, fam1::Player>(hello, ack)
                                : xo::accept_schema_hello<cc::World, fam2::Player>(hello, ack);
        if (!res.accepted()) throw std::runtime_error("handshake: the writer refused its own hello");
        c.add("f.hello.v" + std::to_string(v), std::move(hello));
        c.add("f.ack.v" + std::to_string(v), std::move(ack));
    }
}

template <class Own, class Other>
void read_family_delta(Report& r, const Corpus& c) {
    xo::XReceiver<xo::XLink::from_server> rx(cap());
    xo::XBuffer<Own> own;
    xo::XBuffer<Other> other;
    xo::XDeltaCursor own_cursor, other_cursor;
    for (int k = 0;; ++k) {
        const Entry* e = c.find("f.d." + std::to_string(k));
        if (!e) {
            r.entry = "f.d";
            r.expect(k == 3, "family delta stream is complete");
            break;
        }
        r.entry = e->name;
        r.status(apply_delta(rx, own, e->bytes, own_cursor), "version 2 apply_delta");
        r.status(apply_delta(rx, other, e->bytes, other_cursor), "version 1 apply_delta");
        if (own.has_root()) {
            r.same(digest(own.plain_root()), e->at("content"), "version 2 apply_delta: content");
            r.same(hash_bytes(dense_image(own)), e->at("image"), "version 2 apply_delta: image");
        }
        if (other.has_root()) {
            r.same(digest(other.plain_root()), e->at("other"), "version 1 apply_delta: content");
            r.same(hash_bytes(dense_image(other)), e->at("image"), "version 1 apply_delta: image");
        }
    }
}

template <class P>
void read_hello(Report& r, const Entry& e, const char* how) {
    std::string ack;
    const auto res = xo::accept_schema_hello<cc::World, P>(e.bytes, ack);
    r.expect(res.valid, std::string("accept_schema_hello ") + how + ": valid" + (res.valid ? "" : ": " + res.message));
    r.expect(res.accepted(), std::string("accept_schema_hello ") + how + ": every root same");
    const auto back = xo::read_schema_ack<cc::World, P>(ack);
    (void)back;   // our own ack to their hello: read by them, checked when they read this side's corpus
}

template <class P>
void read_ack(Report& r, const Entry& e) {
    const auto res = xo::read_schema_ack<cc::World, P>(e.bytes);
    r.expect(bool(res), "read_schema_ack: ok" + (res ? std::string() : ": " + res.message));
}

void read_family(Report& r, const Corpus& c) {
    if (const Entry* e = c.find("f.v1.wire")) {
        r.entry = e->name;
        read_family_wire<fam1::Player, fam2::Player>(r, *e);
    }
    if (const Entry* e = c.find("f.v2.wire")) {
        r.entry = e->name;
        read_family_wire<fam2::Player, fam1::Player>(r, *e);
    }
    if (c.find("f.d.0")) read_family_delta<fam2::Player, fam1::Player>(r, c);
    for (const char* v : {"v1", "v2"}) {
        if (const Entry* e = c.find(std::string("f.hello.") + v)) {
            r.entry = e->name;
            read_hello<fam1::Player>(r, *e, "by version 1");
            read_hello<fam2::Player>(r, *e, "by version 2");
        }
        if (const Entry* e = c.find(std::string("f.ack.") + v)) {
            r.entry = e->name;
            if (std::string_view(v) == "v1") read_ack<fam1::Player>(r, *e);
            else read_ack<fam2::Player>(r, *e);
        }
    }
}

// ---- fixed messages (m.*) --------------------------------------------------------------

void add(Fnv& f, const ccm::Tick& t) {
    f.u(t.seq).d(t.price).u(std::uint64_t(std::int64_t(t.qty))).f(t.ratio);
    for (const auto v : t.levels) f.u(std::uint64_t(std::int64_t(v)));
    f.u(std::uint8_t(t.kind)).u(t.firm);
}
// The fields of each family version; version 1 does not read its spare bytes.
void add(Fnv& f, const fam1::Move& m) {
    f.u(m.unit).u(std::uint64_t(std::int64_t(m.x))).u(std::uint64_t(std::int64_t(m.y)));
}
void add(Fnv& f, const fam2::Move& m) {
    f.u(m.unit).u(std::uint64_t(std::int64_t(m.x))).u(std::uint64_t(std::int64_t(m.y)));
    f.u(std::uint64_t(std::int64_t(m.rank)));
}

template <class T>
std::uint64_t digest(std::span<const T> records) {
    Fnv f;
    f.u(records.size());
    for (const T& v : records) add(f, v);
    return f.h;
}

// The bytes of a corpus entry where a view may read them: 8-byte aligned.
struct AlignedBytes {
    std::vector<std::uint64_t> words;
    std::size_t size;
    explicit AlignedBytes(std::size_t n) : words(n / 8 + 1), size(n) {}
    explicit AlignedBytes(std::string_view b) : AlignedBytes(b.size()) { std::memcpy(words.data(), b.data(), b.size()); }
    std::span<std::byte> bytes() { return {reinterpret_cast<std::byte*>(words.data()), size}; }
    std::string text() const { return {reinterpret_cast<const char*>(words.data()), size}; }
};

template <class T>
Entry& put_batch(Corpus& c, const char* name, const std::vector<T>& records) {
    AlignedBytes out(xo::fixed_batch_bytes<T>(std::uint32_t(records.size())));
    if (xo::write_fixed_batch<T>(out.bytes(), records) != out.size)
        throw std::runtime_error(std::string(name) + ": the batch was not written");
    Entry& e = c.add(name, out.text());
    e.meta["content"] = digest<T>(records);
    return e;
}

// A batch as the other version of the family reads it.
template <class Other>
std::uint64_t read_as(const Entry& e) {
    AlignedBytes in(e.bytes);
    const auto view = xo::view_fixed_batch<Other>(in.bytes());
    if (!view) throw std::runtime_error(e.name + ": the writer's other version refused it");
    return digest<Other>(view.records);
}

void write_fixed(Corpus& c) {
    Rng in{0xf1edf1ed00000001ull};
    std::vector<ccm::Tick> ticks(5);
    for (auto& t : ticks) {
        t.seq = in.next();
        t.price = double(in.below(1u << 30)) / 256.0;
        t.qty = std::int32_t(in.next());
        t.ratio = float(in.below(1u << 20)) / 8.0f;
        for (auto& v : t.levels) v = std::int16_t(in.next());
        t.kind = cc::Kind(in.below(4));
        t.firm = in.below(2) == 1;
    }
    AlignedBytes one(sizeof(ccm::Tick));
    if (xo::write_fixed_message(one.bytes(), ticks.front()) != one.size)
        throw std::runtime_error("m.one: the message was not written");
    c.add("m.one", one.text()).meta["content"] = digest(std::span<const ccm::Tick>(ticks).first(1));
    put_batch(c, "m.batch", ticks);

    std::vector<fam1::Move> m1(4);
    std::vector<fam2::Move> m2(4);
    for (auto& m : m1) m = {std::uint32_t(in.next()), std::int32_t(in.next()), std::int32_t(in.next()), {}};
    for (auto& m : m2)
        m = {std::uint32_t(in.next()), std::int32_t(in.next()), std::int32_t(in.next()), std::int32_t(in.below(9))};
    Entry& v1 = put_batch(c, "m.v1", m1);
    v1.meta["other"] = read_as<fam2::Move>(v1);
    Entry& v2 = put_batch(c, "m.v2", m2);
    v2.meta["other"] = read_as<fam1::Move>(v2);
}

template <class T>
void read_batch(Report& r, const Entry& e, const char* key, const std::string& how) {
    AlignedBytes in(e.bytes);
    r.expect(xo::peek_fixed_batch_tag(in.bytes()) == xo::fixed_message_tag_v<T>, how + "tag");
    const auto view = xo::view_fixed_batch<T>(in.bytes());
    r.expect(bool(view), how + "view_fixed_batch");
    if (!view) return;
    r.same(digest<T>(view.records), e.at(key), how + "content");
    // The same records written by this build are the same bytes.
    AlignedBytes again(e.bytes.size());
    r.expect(xo::write_fixed_batch<T>(again.bytes(), view.records) == e.bytes.size() && again.text() == e.bytes,
             how + "written again");
}

void read_fixed(Report& r, const Corpus& c) {
    if (const Entry* e = c.find("m.one")) {
        r.entry = e->name;
        AlignedBytes in(e->bytes);
        const auto view = xo::view_fixed_message<ccm::Tick>(in.bytes());
        r.expect(bool(view), "view_fixed_message");
        if (view) r.same(digest(std::span<const ccm::Tick>(view.record, 1)), e->at("content"), "content");
    }
    if (const Entry* e = c.find("m.batch")) {
        r.entry = e->name;
        read_batch<ccm::Tick>(r, *e, "content", "");
    }
    if (const Entry* e = c.find("m.v1")) {
        r.entry = e->name;
        read_batch<fam1::Move>(r, *e, "content", "version 1 ");
        read_batch<fam2::Move>(r, *e, "other", "version 2 ");
    }
    if (const Entry* e = c.find("m.v2")) {
        r.entry = e->name;
        read_batch<fam2::Move>(r, *e, "content", "version 2 ");
        read_batch<fam1::Move>(r, *e, "other", "version 1 ");
    }
}

// ---- hash maps (h.*) --------------------------------------------------------------------

constexpr int kHashSteps = 3;   // the key delta, then steps 1 and 2

#if COMPAT_HASH_MAP
// The entries in their order, each with the position its key is found at: the
// index and the hash function are part of the wire.
std::uint64_t digest(const cch::Tables& t) {
    Fnv f;
    f.u(t.seed).u(t.by_id.size());
    for (const auto& kv : t.by_id) {
        f.u(std::uint64_t(kv.first)).u(std::uint64_t(t.by_id.find(kv.first) - t.by_id.begin()));
        add(f, kv.second);
    }
    f.u(t.counters.size());
    for (const auto& kv : t.counters)
        f.s(kv.first.view()).u(std::uint64_t(t.counters.find(kv.first.view()) - t.counters.begin())).u(kv.second);
    return f.h;
}

// Inserts and erases on both sides of the size that has no index.
void hash_step(cch::Tables& t, int k) {
    Rng in{0x4a54ab1e00000000ull + std::uint64_t(k)};
    t.seed = in.next();
    for (int i = 0; i < 40; ++i) set_item(t.by_id[std::int64_t(in.next())], in, i);
    for (int i = 0; i < 10; ++i) t.by_id.erase(t.by_id.begin() + std::uint32_t(in.below(t.by_id.size())));
    for (int i = 0; i < 5; ++i) {
        const auto key = in.text(0, 20);
        t.counters.insert_or_assign(key, std::uint32_t(in.next()));
    }
    t.counters.erase(t.counters.begin());
}

void write_hash(Corpus& c) {
    auto snd = make<cch::Tables>();
    xo::XDeltaBaseline base(xo::XDeltaRecord::copy, 0x0606060606060606ull);
    for (int k = 0; k < kHashSteps; ++k) {
        hash_step(snd.plain_root(), k);
        std::string d;
        (void)save_delta_into(snd, d, base);
        c.add(entry_name("h.d", k), std::move(d)).meta["content"] = digest(snd.plain_root());
    }
    Entry& e = c.add("h.wire", snd.save_compact());
    e.meta["content"] = digest(snd.plain_root());
    hash_step(snd.plain_root(), kHashSteps);
    e.meta["edited"] = digest(snd.plain_root());
}

void read_hash(Report& r, const Corpus& c) {
    xo::XReceiver<xo::XLink::from_server> rx(cap());
    if (const Entry* e = c.find("h.wire")) {
        r.entry = e->name;
        auto full = xo::XBuffer<cch::Tables>::try_load(e->bytes, cap());
        r.expect(bool(full), "load (full check)");
        xo::XBuffer<cch::Tables> admit;
        r.status(rx.reload(admit, e->bytes), "reload admit");
        for (auto* b : {full ? &*full : nullptr, &admit}) {
            if (!b || !b->has_root()) continue;
            r.same(digest(b->plain_root()), e->at("content"), "content");
            hash_step(b->plain_root(), kHashSteps);
            r.same(digest(b->plain_root()), e->at("edited"), "edited: content");
        }
    }
    xo::XBuffer<cch::Tables> replica;
    xo::XDeltaCursor cursor;
    for (int k = 0; k < kHashSteps; ++k) {
        const Entry* e = c.find(entry_name("h.d", k));
        if (!e) continue;
        r.entry = e->name;
        const xo::XStatus st = apply_delta(rx, replica, e->bytes, cursor);
        r.status(st, "apply_delta");
        if (st) r.same(digest(replica.plain_root()), e->at("content"), "content");
    }
}
#endif

// ---- writing and reading a corpus --------------------------------------------------------

Corpus write_corpus() {
    Corpus c;
    c.version = XBUFFER_VERSION_STRING;
    write_wires(c);
    write_deltas(c);
    write_family(c);
    write_fixed(c);
#if COMPAT_HASH_MAP
    write_hash(c);
#endif
    return c;
}

bool known_entry(const std::string& n) {
    static const char* const fixed[] = {"w.auto", "w.dense", "w.free_runs", "w.auto_churned", "w.compact",
                                        "w.compact0", "w.zero_runs", "d.join", "f.v1.wire", "f.v2.wire",
                                        "f.hello.v1", "f.hello.v2", "f.ack.v1", "f.ack.v2", "m.one", "m.batch",
                                        "m.v1", "m.v2", "h.wire"};
    for (const char* f : fixed)
        if (n == f) return true;
    for (const Stream& s : kStreams)
        for (int k = 0; k < kDeltaSteps; ++k)
            if (n == entry_name(s.name, k)) return true;
    for (int k = 0; k < 3; ++k)
        if (n == "f.d." + std::to_string(k)) return true;
    for (int k = 0; k < kHashSteps; ++k)
        if (n == entry_name("h.d", k)) return true;
    return false;
}

// Reads every entry of c; returns the number of failures.
int read_corpus(const Corpus& c, const std::string& label) {
    Report r;
    r.corpus = label + " (written by " + c.version + ")";
    for (const auto& e : c.entries) {
        r.entry = e.name;
        r.expect(known_entry(e.name), "an entry this program does not know");
    }
    // The entries every writer from 2.0.0 on writes.
    for (const char* need : {"w.auto", "w.dense", "w.free_runs", "w.auto_churned", "w.compact", "w.compact0",
                             "d.cmp.0", "d.join", "f.v1.wire", "f.v2.wire", "f.d.0", "f.hello.v1", "f.ack.v2"}) {
        r.entry = need;
        r.expect(c.find(need) != nullptr, "missing");
    }
    try {
        for (const auto& e : c.entries) {
            if (e.name.rfind("w.", 0) != 0) continue;
            r.entry = e.name;
            read_wire(r, e);
        }
        read_deltas(r, c);
        read_family(r, c);
        read_fixed(r, c);
#if COMPAT_HASH_MAP
        read_hash(r, c);
#endif
    } catch (const std::exception& ex) {
        r.fail(std::string("exception: ") + ex.what());
    }
    std::printf("%s: %zu entries, %d checks, %d failures\n", r.corpus.c_str(), c.entries.size(), r.checks,
                r.failures);
    return r.failures;
}

bool read_file(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

int read_path(const std::string& path) {
    std::string bytes, error;
    Corpus c;
    if (!read_file(path, bytes)) {
        std::fprintf(stderr, "FAIL %s: cannot read\n", path.c_str());
        return 1;
    }
    if (!parse(bytes, c, error)) {
        std::fprintf(stderr, "FAIL %s: %s\n", path.c_str(), error.c_str());
        return 1;
    }
    return read_corpus(c, path);
}

// Every entry of `old` is in `fresh` with the same bytes and values.
int compare(const std::string& old_path, const std::string& new_path) {
    std::string a, b, error;
    Corpus oc, nc;
    if (!read_file(old_path, a) || !parse(a, oc, error) || !read_file(new_path, b) || !parse(b, nc, error)) {
        std::fprintf(stderr, "FAIL compare: %s\n", error.empty() ? "cannot read" : error.c_str());
        return 1;
    }
    int failures = 0;
    if (oc.version != nc.version) {
        std::fprintf(stderr, "FAIL compare: written by %s and %s\n", oc.version.c_str(), nc.version.c_str());
        ++failures;
    }
    for (const auto& e : oc.entries) {
        const Entry* n = nc.find(e.name);
        if (!n || n->bytes != e.bytes || n->meta != e.meta) {
            std::fprintf(stderr, "FAIL compare %s: %s\n", e.name.c_str(), n ? "differs" : "missing");
            ++failures;
        }
    }
    std::printf("compare %s with %s: %zu entries, %d differ\n", old_path.c_str(), new_path.c_str(), oc.entries.size(),
                failures);
    return failures;
}

#ifdef COMPAT_CORPUS_EMBEDDED
struct Embedded {
    const char* name;
    const unsigned char* data;
    std::size_t size;
};
#include "compat_corpus_embedded.inc"   // kEmbedded[]: generated by tests/CMakeLists.txt
#endif

int self_test() {
    int failures = 0;
    const std::string first = serialize(write_corpus());
    const std::string second = serialize(write_corpus());
    if (first != second) {
        std::fprintf(stderr, "FAIL self-test: two corpora from the same inputs differ\n");
        ++failures;
    }
    Corpus c;
    std::string error;
    if (!parse(first, c, error)) {
        std::fprintf(stderr, "FAIL self-test: %s\n", error.c_str());
        return failures + 1;
    }
    // The cases are what they say they are.
    const Entry* runs = c.find("w.free_runs");
    if (!runs || runs->at("sparse") != 1) {
        std::fprintf(stderr, "FAIL self-test: w.free_runs is not a sparse wire\n");
        ++failures;
    }
    const Entry* dense = c.find("w.dense");
    const Entry* churned = c.find("w.auto_churned");
    const Entry* compact = c.find("w.compact");
    if (!dense || !churned || !compact || churned->bytes != compact->bytes || dense->bytes == compact->bytes) {
        std::fprintf(stderr, "FAIL self-test: the automatic emission of the churned buffer is not its compact wire\n");
        ++failures;
    }
    return failures + read_corpus(c, "this build");
}

} // namespace

int main(int argc, char** argv) {
    try {
        const std::vector<std::string> args(argv + 1, argv + argc);
        if (args.size() == 1 && args[0] == "--version") {
            std::printf("%s\n", XBUFFER_VERSION_STRING);
            return 0;
        }
        if (args.size() == 2 && args[0] == "--write") {
            std::ofstream out(args[1], std::ios::binary);
            const std::string bytes = serialize(write_corpus());
            out.write(bytes.data(), std::streamsize(bytes.size()));
            if (!out) {
                std::fprintf(stderr, "cannot write %s\n", args[1].c_str());
                return 1;
            }
            std::printf("wrote %s: %zu bytes, XBuffer %s\n", args[1].c_str(), bytes.size(), XBUFFER_VERSION_STRING);
            return 0;
        }
        if (args.size() >= 2 && args[0] == "--read") {
            int failures = 0;
            for (std::size_t i = 1; i < args.size(); ++i) failures += read_path(args[i]);
            return failures == 0 ? 0 : 1;
        }
        if (args.size() == 3 && args[0] == "--compare") return compare(args[1], args[2]) == 0 ? 0 : 1;
        if (!args.empty()) {
            std::fprintf(stderr,
                         "usage: compat_corpus [--write FILE | --read FILE... | --compare OLD NEW | --version]\n");
            return 2;
        }
        int failures = self_test();
#ifdef COMPAT_CORPUS_EMBEDDED
        for (const Embedded& e : kEmbedded) {
            Corpus c;
            std::string error;
            if (!parse(std::string_view(reinterpret_cast<const char*>(e.data), e.size), c, error)) {
                std::fprintf(stderr, "FAIL %s: %s\n", e.name, error.c_str());
                ++failures;
                continue;
            }
            failures += read_corpus(c, std::string("frozen ") + e.name);
        }
#endif
        return failures == 0 ? 0 : 1;
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "FAIL: exception: %s\n", ex.what());
        return 1;
    }
}
