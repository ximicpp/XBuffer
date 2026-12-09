// Cross-compiler wire corpus.
//
// Builds a fixed set of V2 wires from deterministic inputs: every container
// kind, inline and heap strings, holes left by mutation, a zero-run-elided
// (sparse) wire, compact wires (save_compact, slack 0 and 8, and the default
// automatic emission of a churned buffer), enum keys ordered only by
// operator<=>, nested records, arrays, bool and floating point fields. The
// same source must produce byte-identical wires with every supported compiler
// (P2996 Clang with libc++, GCC 16 with libstdc++, the client compilers), and
// each compiler must accept the other's wires through load_verified.
//
// Each case also has two edited wires: the case's wire loaded, changed by the
// fixed steps of edit() (scalars, container inserts and erases, short strings
// made long), then saved with save_verified, free-run emission
// (<case>.edit.xwire), and with save_compact, slack 0
// (<case>.edit-compact.xwire). A receiver that edits a wire written elsewhere
// must write the same bytes as the writer would.
//
// usage:
//   test_cross_compiler_wire                  write and read in memory, also
//                                             through contrib/portable (the
//                                             wire in little-endian and back)
//   test_cross_compiler_wire --write <dir>    write <dir>/<case>.xwire and the
//                                             two edited wires of each case
//   test_cross_compiler_wire --read <dir>     load each case from <dir>, then
//                                             require it to equal this build's
//                                             wire byte for byte; edit the
//                                             loaded wire and require both
//                                             results to equal <dir>'s
//   test_cross_compiler_wire --mutate-ref <ref> <out>
//                                             load each case from <ref>, edit
//                                             it and write the two edited
//                                             wires to <out> (diff with <ref>)
//   test_cross_compiler_wire --write-portable <dir>
//                                             --write, plus each case's dense
//                                             image in both byte orders
//                                             (<case>.image-le, .image-be: the
//                                             wire reversed by
//                                             contrib/portable) and a schema
//                                             hello and this build's ack to it
//   test_cross_compiler_wire --portable <dir>
//                                             through contrib/portable (any
//                                             host, the point being a
//                                             big-endian one): load each case
//                                             of <dir>, require the image in
//                                             memory to equal <dir>'s image in
//                                             this host's order, the re-save to
//                                             equal the wire and the edits to
//                                             equal <dir>'s (a sparse wire as
//                                             its dense image: a big-endian
//                                             host sends dense); the hello and
//                                             ack must be byte-identical
//
// Each case also has two delta streams from its wire, loaded through
// contrib/portable: "cmp", deltas found by comparing (block frames), and
// "touch", a touched_only baseline (run frames, the root touched whole after
// each edit). Each is a key delta, then the fixed edits twice (the second
// grows, moves and frees blocks), every delta with the digest.
// --write-portable also writes each delta (<case>.delta-<stream>-<k>) and
// the sender's dense image after it, little-endian (.image); --portable
// applies the writer's deltas in order to an empty replica, whose image must
// then equal the writer's, little-endian, byte for byte, and makes the same
// deltas itself, which must equal the writer's byte for byte.
//
// A second root holds optional values (XOptional of scalars, a string, a
// record and a vector, and vectors of records and of optionals), present and
// absent, written, reset and written again. A third holds one-of values
// (XVariant of records, scalars and an enum with a reserve, in a vector and
// an optional too), empty and held, switched between alternatives.
//
// Inputs come from std::mt19937_64 raw output only: its sequence is fixed by
// the standard, while the distributions differ between standard libraries.
// Each draw is a separate statement, never two arguments of one call.
#include "../contrib/portable/xbuffer_portable.hpp"  // first: it includes the library
#include "zero_run_wire.hpp"

#include <array>
#include <bit>
#include <compare>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xo = xbuffer;

namespace cw {
enum class Kind : std::uint8_t { none = 0, sword = 1, bow = 2, staff = 3 };
// Order defined only by an ADL operator<=> (reverse of the underlying value).
enum class Rank : std::uint32_t { r1 = 1, r2, r3, r4, r5, r6, r7, r8 };
std::strong_ordering operator<=>(Rank a, Rank b) noexcept {
    return std::uint32_t(b) <=> std::uint32_t(a);
}

struct Vec3 { float x{}, y{}, z{}; };
struct Item {
    std::uint32_t id{};
    bool equipped{};
    Kind kind{};
    double weight{};
    xo::XString name;
    xo::XVector<std::uint16_t> stats;
};
struct Unit {
    std::int64_t hp{};
    Vec3 pos;
    std::array<std::int16_t, 5> slots{};
    xo::XString tag;
};
struct Root {
    std::uint64_t epoch{};
    xo::XString title;
    xo::XVector<Item> items;
    xo::XVector<Unit> units;
    xo::XVector<xo::XString> labels;
    xo::XSet<std::int32_t> keys;
    xo::XMap<xo::XString, std::uint64_t> attrs;
    xo::XMap<Rank, xo::XString> ranks;
    xo::XSet<Rank> rank_set;
};

struct OptUnit {
    std::int32_t id{};
    xo::XOptional<std::int32_t> hp;
    xo::XOptional<xo::XString> nick;
    xo::XOptional<Vec3> pos;
};
struct OptRoot {
    std::uint64_t epoch{};
    xo::XOptional<std::int64_t> boss;
    xo::XOptional<xo::XString> motd;
    xo::XVector<OptUnit> units;
    xo::XVector<xo::XOptional<std::uint16_t>> marks;
    xo::XOptional<xo::XVector<std::int32_t>> list;
    xo::XOptional<bool> flag;
    std::uint16_t level{};
    std::uint32_t tail{};
};

using Event = xo::XVariant<Vec3, std::int64_t, Kind, xo::XVariantSpare<16, 8>>;
struct VarRoot {
    std::uint64_t epoch{};
    Event ev;
    xo::XVector<Event> log;
    xo::XVector<xo::XVariant<std::uint16_t, std::int32_t>> marks;
    xo::XOptional<xo::XVariant<std::int32_t, double>> last;
    xo::XString note;
    std::uint32_t tail{};
};
} // namespace cw
XBUFFER_RECORD_DERIVED(cw::Vec3, (), x, y, z)
XBUFFER_RECORD_DERIVED(cw::Item, (), id, equipped, kind, weight, name, stats)
XBUFFER_RECORD_DERIVED(cw::Unit, (), hp, pos, slots, tag)
XBUFFER_RECORD_DERIVED(cw::Root, (), epoch, title, items, units, labels, keys, attrs, ranks, rank_set)

XBUFFER_RECORD(cw::OptUnit, id, hp, nick, pos)
XBUFFER_RECORD(cw::OptRoot, epoch, boss, motd, units, marks, list, flag, level, tail)
XBUFFER_RECORD(cw::VarRoot, epoch, ev, log, marks, last, note, tail)

XBUFFER_REGISTER_SCHEMA_NAME(cw::Root, "cross_compiler.v2.root")
XBUFFER_REGISTER_SCHEMA_NAME(cw::OptRoot, "cross_compiler.v2.optional_root")
XBUFFER_REGISTER_SCHEMA_NAME(cw::VarRoot, "cross_compiler.v2.variant_root")

namespace {
using Buffer = xo::XBuffer<cw::Root>;
constexpr std::size_t kCapacity = 32u << 20;
xo::XBufferCore::MaximumCapacity cap() {
    return xo::XUntypedBuffer::maximum_capacity(kCapacity).with_growth(xo::XGrowPolicy::Automatic);
}

[[noreturn]] void fail(const std::string& message) {
    std::cerr << "test_cross_compiler_wire FAILED: " << message << "\n";
    std::exit(1);
}

struct Source {
    std::mt19937_64 engine;
    explicit Source(std::uint64_t seed) : engine(seed) {}
    std::uint64_t next() { return engine(); }
    std::uint64_t below(std::uint64_t n) { return next() % n; }
    std::string text(std::size_t max_len) {
        std::string s(static_cast<std::size_t>(below(max_len + 1)), ' ');
        for (auto& c : s) c = static_cast<char>('a' + below(26));
        return s;
    }
};

void fill(cw::Root& r, Source& in, std::size_t scale) {
    r.epoch = in.next();
    r.title = in.text(40);
    for (std::size_t i = 0; i < scale; ++i) {
        auto& item = r.items.emplace_back();
        item.id = static_cast<std::uint32_t>(in.next());
        item.equipped = in.below(2) == 1;
        item.kind = static_cast<cw::Kind>(in.below(4));
        item.weight = static_cast<double>(in.below(1u << 20)) / 64.0;
        item.name = in.text(i % 2 ? 8 : 30); // both inline and heap strings
        for (std::size_t k = 0, n = in.below(6); k < n; ++k)
            item.stats.push_back(static_cast<std::uint16_t>(in.next()));
    }
    for (std::size_t i = 0; i < scale / 2 + 1; ++i) {
        auto& unit = r.units.emplace_back();
        unit.hp = static_cast<std::int64_t>(in.next());
        unit.pos = {static_cast<float>(in.below(4096)) / 8.0f, -1.5f, static_cast<float>(i)};
        for (auto& s : unit.slots) s = static_cast<std::int16_t>(in.next());
        unit.tag = in.text(12);
    }
    for (std::size_t i = 0; i < scale; ++i) {
        r.labels.emplace_back(in.text(20));
        r.keys.insert(static_cast<std::int32_t>(in.next()));
        // Two draws in one call would run in an unspecified order (GCC and
        // Clang differ), so every draw is its own statement.
        auto key = in.text(16);
        const auto value = in.next();
        r.attrs.insert_or_assign(std::move(key), value);
    }
    for (std::uint32_t v = 1; v <= 8; ++v) {
        if (in.below(3) == 0) continue;
        r.ranks.insert_or_assign(static_cast<cw::Rank>(v), in.text(14));
        r.rank_set.insert(static_cast<cw::Rank>(v));
    }
}

// Mutations that leave holes: shrink, erase, relocate, string replace.
void churn(cw::Root& r, Source& in) {
    if (r.items.size() > 3) r.items.erase(r.items.begin() + 1);
    for (auto& item : r.items) if (in.below(2)) item.stats.clear();
    if (!r.labels.empty()) r.labels[0] = "a label long enough to need a heap block";
    r.title = "t";
    for (std::size_t i = 0; i < 3 && !r.keys.empty(); ++i) r.keys.erase(*r.keys.begin());
    r.units.reserve(r.units.capacity() * 2 + 1); // relocates: old block becomes a hole
}

// Fixed edits of a received wire: scalars, inserts and erases in every
// container kind, a short (inline) string made long (heap), a new map key.
void edit(cw::Root& r) {
    Source in(0x5eed00ed);
    fill(r, in, 3); // appends (and sets epoch and title, edited again below)
    r.epoch ^= 0x00ff00ff00ff00ffull;
    r.title = "a title edited by the receiver, long enough for a heap block";
    if (!r.items.empty()) {
        auto& first = r.items.front();
        first.weight = first.weight * 2.0 + 0.25;
        first.equipped = !first.equipped;
        first.name = "renamed by the receiver to need a heap block";
        first.stats.push_back(0xbeef);
    }
    if (r.items.size() > 2) r.items.erase(r.items.begin() + 2);
    if (!r.units.empty()) {
        r.units.back().hp = -1;
        r.units.back().tag = "u";
    }
    if (!r.labels.empty()) r.labels.pop_back();
    r.keys.insert(-7);
    if (r.keys.size() > 1) r.keys.erase(*std::next(r.keys.begin()));
    r.attrs.insert_or_assign(std::string("edited-key"), std::uint64_t{42});
    r.ranks.insert_or_assign(cw::Rank::r3, "rank three, edited");
    r.rank_set.erase(cw::Rank::r1);
}

void fill(cw::OptRoot& r, Source& in, std::size_t scale) {
    r.epoch = in.next();
    if (in.below(2)) r.boss = static_cast<std::int64_t>(in.next());
    r.motd = in.text(30);
    for (std::size_t i = 0; i < scale; ++i) {
        auto& u = r.units.emplace_back();
        u.id = static_cast<std::int32_t>(in.next());
        if (in.below(3) != 0) u.hp = static_cast<std::int32_t>(in.next());
        if (in.below(2)) u.nick = in.text(i % 2 ? 8 : 30);   // inline and heap strings
        if (in.below(2)) u.pos = cw::Vec3{static_cast<float>(in.below(4096)) / 8.0f, 2.5f, static_cast<float>(i)};
        if (in.below(2)) {
            xo::XOptional<std::uint16_t> m;
            if (in.below(2)) m = static_cast<std::uint16_t>(in.next());
            r.marks.push_back(m);
        }
    }
    if (in.below(4) != 0) {
        auto& list = r.list.emplace();
        for (std::size_t k = 0, n = in.below(20); k < n; ++k) list.push_back(static_cast<std::int32_t>(in.next()));
    }
    r.flag = in.below(2) == 1;
    r.level = static_cast<std::uint16_t>(in.next());
}

// Resets free blocks and leave holes; writes after a reset reuse them.
void churn(cw::OptRoot& r, Source& in) {
    for (auto& u : r.units)
        if (in.below(3) == 0) u.nick.reset();
    if (r.units.size() > 3) r.units.erase(r.units.begin() + 1);
    r.motd.reset();
    r.list.reset();
    r.units.reserve(r.units.capacity() * 2 + 1);
    r.motd = "a message of the day long enough for a heap block";
}

void edit(cw::OptRoot& r) {
    Source in(0x5eed0ff0);
    fill(r, in, 3);
    r.epoch ^= 0x00ff00ff00ff00ffull;
    r.boss = std::int64_t{-5};
    r.flag.reset();
    if (!r.units.empty()) {
        auto& first = r.units.front();
        first.hp.reset();
        first.nick = "renamed by the receiver to need a heap block";
        first.pos.emplace().x = 1.25f;
    }
    if (r.units.size() > 2) r.units.erase(r.units.begin() + 2);
    if (!r.marks.empty()) r.marks.pop_back();
    r.list.emplace().push_back(42);
}

void set_event(cw::Event& e, Source& in) {
    switch (in.below(4)) {
    case 0: e.reset(); break;
    case 1: e = cw::Vec3{static_cast<float>(in.below(4096)) / 8.0f, -1.5f, static_cast<float>(in.below(64))}; break;
    case 2: e = static_cast<std::int64_t>(in.next()); break;
    default: e = cw::Kind(in.below(4)); break;
    }
}

void fill(cw::VarRoot& r, Source& in, std::size_t scale) {
    r.epoch = in.next();
    set_event(r.ev, in);
    for (std::size_t i = 0; i < scale; ++i) {
        set_event(r.log.emplace_back(), in);
        auto& m = r.marks.emplace_back();
        if (in.below(2)) m = static_cast<std::uint16_t>(in.next());
        else m = static_cast<std::int32_t>(in.next());
    }
    if (in.below(3) != 0) {
        auto& last = r.last.emplace();
        if (in.below(2)) last = static_cast<std::int32_t>(in.next());
        else last = static_cast<double>(in.below(1000)) / 4.0;
    }
    r.note = in.text(30);
}

// Switches alternatives (a smaller one zeroes the rest of the storage) and
// leaves holes in the vectors.
void churn(cw::VarRoot& r, Source& in) {
    for (auto& e : r.log)
        if (in.below(3) == 0) set_event(e, in);
    if (r.log.size() > 3) r.log.erase(r.log.begin() + 1);
    if (r.marks.size() > 2) r.marks.erase(r.marks.begin());
    r.last.reset();
    r.log.reserve(r.log.capacity() * 2 + 1);
    r.note = "a note long enough for a heap block, written again";
}

void edit(cw::VarRoot& r) {
    Source in(0x5eed0ff1);
    fill(r, in, 3);
    r.epoch ^= 0x0f0f0f0f0f0f0f0full;
    r.ev.emplace<cw::Vec3>(1.0f, 2.0f, 3.0f);
    if (!r.log.empty()) r.log.front() = std::int64_t{-9};
    if (r.log.size() > 2) r.log.erase(r.log.begin() + 2);
    if (!r.marks.empty()) r.marks.back().reset();
    r.last.emplace() = 0.5;
}

constexpr xo::XSaveOptions kRuns{.emission = xo::XWireEmission::free_runs};
constexpr xo::XSaveOptions kDense{.emission = xo::XWireEmission::dense};
constexpr xo::XCompactOptions kTight{.slack_div = 0};
constexpr xo::XCompactOptions kSlack8{.slack_div = 8};

struct Edited {
    std::string verified;
    std::string compact;
};

template <class R>
Edited edited_as(const std::string& wire) {
    auto b = xo::XBuffer<R>::load(wire, cap());
    edit(b.plain_root());
    return {b.save_verified(kRuns), b.save_compact(kTight)};
}

// The same steps through contrib/portable: the loaded image in host order (a
// dense save, not converted), the re-save of the case and the two edited
// wires, converted to the wire.
struct Portable {
    std::string image;
    std::string resaved;
    Edited edited;
};

template <class R>
void to_wire_or_fail(std::string& image) {
    if (auto s = xo::portable::to_wire<R>(image); !s) fail("portable::to_wire: " + s.error().message);
}

template <class R>
Portable portable_as(const std::string& wire, const std::function<std::string(xo::XBuffer<R>&)>& resave) {
    auto loaded = xo::portable::try_load<R>(wire, cap());
    if (!loaded) fail("portable::try_load rejected the wire: " + loaded.error().message);
    auto& b = *loaded;
    Portable out;
    out.image = b.save_verified(kDense);
    out.resaved = resave ? resave(b) : b.save_verified(kRuns);
    to_wire_or_fail<R>(out.resaved);
    edit(b.plain_root());
    out.edited = {b.save_verified(kRuns), b.save_compact(kTight)};
    to_wire_or_fail<R>(out.edited.verified);
    to_wire_or_fail<R>(out.edited.compact);
    return out;
}

// A dense image of a wire (densify on a little-endian header) in byte order
// `order`. The big-endian one must reverse back to the little-endian one.
template <class R>
std::string image_in(const std::string& wire, std::endian order) {
    auto dense = xo::portable::densify(
        std::span<const std::byte>(reinterpret_cast<const std::byte*>(wire.data()), wire.size()));
    if (!dense) fail("portable::densify: " + dense.error().message);
    const std::string little(reinterpret_cast<const char*>(dense->data()), dense->size());
    if (order == std::endian::little) return little;
    if (auto s = xo::portable::detail::reverse_image<R>(*dense, std::endian::little); !s)
        fail("portable reverse: " + s.error().message);
    std::string big(reinterpret_cast<const char*>(dense->data()), dense->size());
    if (auto s = xo::portable::detail::reverse_image<R>(*dense, std::endian::big); !s)
        fail("portable reverse back: " + s.error().message);
    if (std::memcmp(dense->data(), little.data(), little.size()) != 0) fail("reversing twice changed the image");
    return big;
}

// A core save of this host as the wire (nothing on a little-endian host).
template <class R>
std::string wire_of(std::string image) {
    to_wire_or_fail<R>(image);
    return image;
}

// ---- Delta corpus ------------------------------------------------------------
constexpr std::uint64_t kDeltaStream = 0x0102030405060708ull;
constexpr const char* kDeltaStreams[] = {"cmp", "touch"};
constexpr std::size_t kDeltaSteps = 3;

struct DeltaRun {
    std::vector<std::string> deltas;  // kDeltaSteps per stream, in stream order
    std::vector<std::string> images;  // the sender's dense image after each, little-endian
};

template <class R>
DeltaRun delta_run_as(const std::string& wire) {
    DeltaRun out;
    std::uint64_t stream = kDeltaStream;
    for (const char* name : kDeltaStreams) {
        const bool touched = std::string_view(name) == "touch";
        auto loaded = xo::portable::try_load<R>(wire, cap());
        if (!loaded) fail("portable::try_load rejected the wire: " + loaded.error().message);
        auto& b = *loaded;
        xo::XDeltaBaseline base(stream++);
        xo::XDeltaOptions opt;
        opt.digest = true;
        opt.touched_only = touched;
        for (std::size_t k = 0; k < kDeltaSteps; ++k) {
            if (k != 0 && !b.edit([&](R& r) {
                    edit(r);
                    if (touched) b.touch(r);
                }))
                fail(std::string("delta stream ") + name + ": edit failed");
            out.deltas.push_back(b.save_delta(base, opt));
            std::string image = b.save_verified(kDense);
            to_wire_or_fail<R>(image);
            out.images.push_back(std::move(image));
        }
    }
    return out;
}

// The deltas of each stream applied in order to an empty replica (the full
// check): its dense image after each, little-endian.
template <class R>
std::vector<std::string> applied_as(const std::vector<std::string>& deltas) {
    std::vector<std::string> images;
    for (std::size_t s = 0; s < deltas.size() / kDeltaSteps; ++s) {
        xo::XBuffer<R> rep(xo::XUntypedBuffer(4096, cap()));
        xo::XDeltaCursor cur;
        for (std::size_t k = 0; k < kDeltaSteps; ++k) {
            const auto status = rep.raw().template try_apply_delta_verified<R>(deltas[s * kDeltaSteps + k], cur);
            if (!status)
                fail(std::string("delta stream ") + kDeltaStreams[s] + " step " + std::to_string(k) +
                     " rejected: " + status.error().message);
            std::string image = rep.save_verified(kDense);
            to_wire_or_fail<R>(image);
            images.push_back(std::move(image));
        }
    }
    return images;
}

struct Case {
    const char* name;
    std::function<std::string()> make;
    // Re-save of a loaded wire that must give the same bytes; empty: free-run
    // emission, or zero-run elision for a wire it cannot be.
    std::function<std::string(Buffer&)> resave;
    // The case's root type: load_verified + the re-save above (false: the
    // bytes differ), the fixed edits, and a load that throws on rejection.
    // Empty: cw::Root.
    std::function<bool(const std::string&)> resaves_identically;
    std::function<Edited(const std::string&)> edited;
    std::function<void(const std::string&)> load;
    // portable_as, image_in and wire_of for the case's root type. Empty:
    // cw::Root.
    std::function<Portable(const std::string&)> portable;
    std::function<std::string(const std::string&, std::endian)> image;
    std::function<std::string(const std::string&)> wire;
    // delta_run_as and applied_as for the case's root type. Empty: cw::Root.
    std::function<DeltaRun(const std::string&)> delta_run;
    std::function<std::vector<std::string>(const std::vector<std::string>&)> applied;
};

template <class R>
bool resaves_identically(const std::string& wire, const std::function<std::string(xo::XBuffer<R>&)>& resave) {
    xo::XWireHeader header{};
    std::memcpy(&header, wire.data(), sizeof(header));
    auto loaded = xo::XBuffer<R>::load(wire, cap());
    if (resave) return resave(loaded) == wire;
    return loaded.save_verified(kRuns) == wire ||
           (header.extent_count != 0 &&
            xbuffer_test::save_zero_runs(loaded) == wire);
}

// A case of another root type R.
template <class R>
Case root_case(const char* name, std::function<std::string()> make,
               std::function<std::string(xo::XBuffer<R>&)> resave = {}) {
    Case c{name, std::move(make), {}, {}, {}, {}};
    c.resaves_identically = [resave](const std::string& wire) { return resaves_identically<R>(wire, resave); };
    c.edited = [](const std::string& wire) { return edited_as<R>(wire); };
    c.load = [](const std::string& wire) { (void)xo::XBuffer<R>::load(wire, cap()); };
    c.portable = [resave](const std::string& wire) { return portable_as<R>(wire, resave); };
    c.image = [](const std::string& wire, std::endian order) { return image_in<R>(wire, order); };
    c.wire = [](const std::string& image) { return wire_of<R>(image); };
    c.delta_run = [](const std::string& wire) { return delta_run_as<R>(wire); };
    c.applied = [](const std::vector<std::string>& deltas) { return applied_as<R>(deltas); };
    return c;
}

Edited edited(const Case& c, const std::string& wire) {
    return c.edited ? c.edited(wire) : edited_as<cw::Root>(wire);
}

Portable portable(const Case& c, const std::string& wire) {
    return c.portable ? c.portable(wire) : portable_as<cw::Root>(wire, c.resave);
}

std::string image(const Case& c, const std::string& wire, std::endian order) {
    return c.image ? c.image(wire, order) : image_in<cw::Root>(wire, order);
}

std::string as_wire(const Case& c, const std::string& image) {
    return c.wire ? c.wire(image) : wire_of<cw::Root>(image);
}

std::vector<Case> cases() {
    using OptBuffer = xo::XBuffer<cw::OptRoot>;
    using VarBuffer = xo::XBuffer<cw::VarRoot>;
    return {
        {"empty", [] {
            auto b = Buffer::create(4096, cap());
            return b.save_verified(kRuns);
        }},
        {"small", [] {
            Source in(0x5eed0001);
            auto b = Buffer::create(65536, cap());
            fill(b.plain_root(), in, 4);
            return b.save_verified(kRuns);
        }},
        {"medium_holes", [] {
            Source in(0x5eed0002);
            auto b = Buffer::create(1u << 20, cap());
            fill(b.plain_root(), in, 200);
            churn(b.plain_root(), in);
            return b.save_verified(kRuns);
        }},
        {"reloaded_mutated", [] {
            Source in(0x5eed0003);
            auto b = Buffer::create(1u << 20, cap());
            fill(b.plain_root(), in, 60);
            auto again = Buffer::load(b.save_verified(kRuns), cap());
            churn(again.plain_root(), in);
            fill(again.plain_root(), in, 10); // reuses holes from the hole table
            return again.save_verified(kRuns);
        }},
        {"sparse", [] {
            Source in(0x5eed0004);
            auto b = Buffer::create(1u << 20, cap());
            auto& r = b.plain_root();
            fill(r, in, 8);
            r.labels.emplace_back(std::string(64 * 1024, 'x'));
            r.items.emplace_back().name = "after the large block";
            r.labels.pop_back(); // frees a 64 KiB run: free-run emission skips it
            return b.save_verified(kRuns);
        }},
        {"elided", [] {
            Source in(0x5eed0005);
            auto b = Buffer::create(1u << 20, cap());
            auto& r = b.plain_root();
            fill(r, in, 8);
            r.labels.emplace_back(std::string(64 * 1024, 'x'));
            r.items.emplace_back().name = "after the large block";
            r.labels.pop_back();
            r.items.reserve(r.items.size() * 4); // zero slack outside holes too
            return xbuffer_test::save_zero_runs(b); // a 2.0.0 sender's zero-run form
        }},
        {"automatic", [] { // the default emission of a churned buffer: compact
            Source in(0x5eed0008);
            auto b = Buffer::create(1u << 20, cap());
            fill(b.plain_root(), in, 120);
            churn(b.plain_root(), in);
            auto wire = b.save_verified();
            if (wire != b.save_compact()) fail("automatic: the default emission of a churned buffer is not compact");
            return wire;
        }},
        {"compact_slack0", [] {
            Source in(0x5eed0006);
            auto b = Buffer::create(1u << 20, cap());
            fill(b.plain_root(), in, 120);
            churn(b.plain_root(), in);
            return b.save_compact(kTight);
        }, [](Buffer& b) { return b.save_compact(kTight); }},
        {"compact_slack8", [] {
            Source in(0x5eed0007);
            auto b = Buffer::create(1u << 20, cap());
            fill(b.plain_root(), in, 120);
            churn(b.plain_root(), in);
            return b.save_compact(kSlack8);
        }, [](Buffer& b) { return b.save_compact(kSlack8); }},
        root_case<cw::OptRoot>("optional", [] {
            Source in(0x5eed0009);
            auto b = OptBuffer::create(65536, cap());
            fill(b.plain_root(), in, 40);
            churn(b.plain_root(), in);
            fill(b.plain_root(), in, 5);
            return b.save_verified(kRuns);
        }),
        root_case<cw::OptRoot>("optional_compact", [] {
            Source in(0x5eed000a);
            auto b = OptBuffer::create(65536, cap());
            fill(b.plain_root(), in, 60);
            churn(b.plain_root(), in);
            return b.save_compact(kTight);
        }, [](OptBuffer& b) { return b.save_compact(kTight); }),
        root_case<cw::VarRoot>("variant", [] {
            Source in(0x5eed000b);
            auto b = VarBuffer::create(65536, cap());
            fill(b.plain_root(), in, 50);
            churn(b.plain_root(), in);
            fill(b.plain_root(), in, 5);
            return b.save_verified(kRuns);
        }),
    };
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) fail("cannot read " + path.string());
    return std::string((std::istreambuf_iterator<char>(f)), {});
}

void require_same(const std::string& name, const std::string& wire, const std::string& expected) {
    if (wire != expected) {
        std::size_t at = 0;
        while (at < wire.size() && at < expected.size() && wire[at] == expected[at]) ++at;
        fail(name + ": accepted, but differs from this build's wire at byte " +
             std::to_string(at) + " (sizes " + std::to_string(wire.size()) + " vs " +
             std::to_string(expected.size()) + ")");
    }
}

DeltaRun delta_run(const Case& c, const std::string& wire) {
    return c.delta_run ? c.delta_run(wire) : delta_run_as<cw::Root>(wire);
}

std::vector<std::string> applied(const Case& c, const std::vector<std::string>& deltas) {
    return c.applied ? c.applied(deltas) : applied_as<cw::Root>(deltas);
}

std::filesystem::path delta_path(const std::filesystem::path& dir, const Case& c, std::size_t i, bool image) {
    return dir / (std::string(c.name) + ".delta-" + kDeltaStreams[i / kDeltaSteps] + "-" +
                  std::to_string(i % kDeltaSteps) + (image ? ".image" : ""));
}

// A delta run against the writer's (or this host's own): the deltas applied
// give its images, and a run made here gives its deltas and images.
void check_delta_run(const Case& c, const std::string& wire, const DeltaRun& expected) {
    const std::string name = c.name;
    const auto images = applied(c, expected.deltas);
    for (std::size_t i = 0; i < images.size(); ++i)
        require_same(name + " replica image after delta " + std::to_string(i), images[i], expected.images[i]);
    const auto mine = delta_run(c, wire);
    for (std::size_t i = 0; i < mine.deltas.size(); ++i) {
        require_same(name + " delta " + std::to_string(i), mine.deltas[i], expected.deltas[i]);
        require_same(name + " sender image after delta " + std::to_string(i), mine.images[i], expected.images[i]);
    }
}

void check_wire(const Case& c, const std::string& wire, const std::string& expected) {
    const std::string name = c.name;
    try {
        const bool same = c.resaves_identically ? c.resaves_identically(wire)
                                                : resaves_identically<cw::Root>(wire, c.resave);
        if (!same) fail(name + ": load_verified -> re-save is not byte-identical");
    } catch (const std::exception& e) {
        fail(name + ": load_verified rejected the wire: " + e.what());
    }
    require_same(name, wire, expected);
}

// The edited wires of a received case must load and equal `expected`.
void check_edited(const Case& c, const Edited& got, const Edited& expected) {
    const std::string name = c.name;
    try {
        if (c.load) {
            c.load(got.verified);
            c.load(got.compact);
        } else {
            (void)Buffer::load(got.verified, cap());
            (void)Buffer::load(got.compact, cap());
        }
    } catch (const std::exception& e) {
        fail(name + ": an edited wire does not load: " + e.what());
    }
    require_same(name + ".edit", got.verified, expected.verified);
    require_same(name + ".edit-compact", got.compact, expected.compact);
}

void write_file(const std::filesystem::path& path, const std::string& wire) {
    std::ofstream f(path, std::ios::binary);
    f.write(wire.data(), static_cast<std::streamsize>(wire.size()));
    if (!f) fail("cannot write " + path.string());
}

std::filesystem::path edit_path(const std::filesystem::path& dir, const Case& c, bool compact) {
    return dir / (std::string(c.name) + (compact ? ".edit-compact.xwire" : ".edit.xwire"));
}

std::filesystem::path image_path(const std::filesystem::path& dir, const Case& c, std::endian order) {
    return dir / (std::string(c.name) + (order == std::endian::big ? ".image-be" : ".image-le"));
}

bool is_sparse(const std::string& wire) {
    // extent_count, little-endian at byte 28
    return wire.size() >= 32 && (wire[28] != 0 || wire[29] != 0 || wire[30] != 0 || wire[31] != 0);
}

// A wire as its dense image when it is sparse (little-endian header).
std::string dense_form(const Case& c, const std::string& wire) {
    return is_sparse(wire) ? image(c, wire, std::endian::little) : wire;
}

// `got` came from this host through contrib/portable, `expected` from the
// writer: the same bytes, or the same dense image when either is sparse.
void require_same_wire(const Case& c, const std::string& name, const std::string& got, const std::string& expected) {
    if (is_sparse(got) || is_sparse(expected)) require_same(name + " (dense)", dense_form(c, got), dense_form(c, expected));
    else require_same(name, got, expected);
}

// A wire through contrib/portable: the image it loads as must equal `image`
// (this host's order), the re-save the wire and the edits `edits`.
void check_portable(const Case& c, const std::string& wire, const std::string& image, const Edited& edits) {
    const std::string name = c.name;
    const auto got = portable(c, wire);
    require_same(name + " portable image", got.image, image);
    require_same_wire(c, name + " portable re-save", got.resaved, wire);
    require_same_wire(c, name + " portable .edit", got.edited.verified, edits.verified);
    require_same(name + " portable .edit-compact", got.edited.compact, edits.compact);
}

constexpr const char* kHelloLabel = "cross_compiler";

std::string hello_of_corpus() {
    return xo::portable::make_schema_hello<cw::Root, cw::OptRoot, cw::VarRoot>(kHelloLabel, xo::XSchemaRole::client);
}

std::string ack_to(const std::string& hello) {
    std::string ack;
    const auto r = xo::portable::accept_schema_hello<cw::Root, cw::OptRoot, cw::VarRoot>(hello, ack, kHelloLabel);
    if (!r.accepted()) fail("portable::accept_schema_hello rejected the hello: " + r.message);
    return ack;
}
} // namespace

int main(int argc, char** argv) {
    const auto all = cases();
    if (argc == 3 && std::string_view(argv[1]) == "--write") {
        const std::filesystem::path dir = argv[2];
        std::filesystem::create_directories(dir);
        for (const auto& c : all) {
            const auto wire = c.make();
            const auto e = edited(c, wire);
            write_file(dir / (std::string(c.name) + ".xwire"), wire);
            write_file(edit_path(dir, c, false), e.verified);
            write_file(edit_path(dir, c, true), e.compact);
            std::cout << c.name << " " << wire.size() << " bytes, edited " << e.verified.size()
                      << " / compact " << e.compact.size() << " bytes\n";
        }
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--read") {
        const std::filesystem::path dir = argv[2];
        for (const auto& c : all) {
            const auto wire = read_file(dir / (std::string(c.name) + ".xwire"));
            check_wire(c, wire, c.make());
            check_edited(c, edited(c, wire),
                         {read_file(edit_path(dir, c, false)), read_file(edit_path(dir, c, true))});
            std::cout << c.name << " accepted and byte-identical, edits byte-identical\n";
        }
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--write-portable") {
        if constexpr (std::endian::native != std::endian::little)
            fail("--write-portable writes the little-endian reference: run it on a little-endian host");
        const std::filesystem::path dir = argv[2];
        std::filesystem::create_directories(dir);
        for (const auto& c : all) {
            const auto wire = c.make();
            const auto e = edited(c, wire);
            write_file(dir / (std::string(c.name) + ".xwire"), wire);
            write_file(edit_path(dir, c, false), e.verified);
            write_file(edit_path(dir, c, true), e.compact);
            write_file(image_path(dir, c, std::endian::little), image(c, wire, std::endian::little));
            write_file(image_path(dir, c, std::endian::big), image(c, wire, std::endian::big));
            const auto run = delta_run(c, wire);
            for (std::size_t i = 0; i < run.deltas.size(); ++i) {
                write_file(delta_path(dir, c, i, false), run.deltas[i]);
                write_file(delta_path(dir, c, i, true), run.images[i]);
            }
        }
        const auto hello = hello_of_corpus();
        write_file(dir / "hello.xwire", hello);
        write_file(dir / "ack.xwire", ack_to(hello));
        std::cout << all.size() << " cases, both image orders, delta streams, hello and ack written to " << dir.string()
                  << "\n";
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--portable") {
        const std::filesystem::path dir = argv[2];
        const char* order = std::endian::native == std::endian::big ? "big" : "little";
        for (const auto& c : all) {
            const std::string name = c.name;
            const auto wire = read_file(dir / (name + ".xwire"));
            check_portable(c, wire, read_file(image_path(dir, c, std::endian::native)),
                           {read_file(edit_path(dir, c, false)), read_file(edit_path(dir, c, true))});
            DeltaRun run;
            for (std::size_t i = 0; i < std::size(kDeltaStreams) * kDeltaSteps; ++i) {
                run.deltas.push_back(read_file(delta_path(dir, c, i, false)));
                run.images.push_back(read_file(delta_path(dir, c, i, true)));
            }
            check_delta_run(c, wire, run);
            std::cout << c.name << " loaded through contrib/portable on a " << order
                      << "-endian host: image, re-save, edits, deltas applied and made byte-identical\n";
        }
        const auto hello = read_file(dir / "hello.xwire");
        require_same("hello", hello_of_corpus(), hello);
        const auto ack = read_file(dir / "ack.xwire");
        require_same("ack", ack_to(hello), ack);
        if (!xo::portable::read_schema_ack<cw::Root, cw::OptRoot, cw::VarRoot>(ack))
            fail("portable::read_schema_ack rejected the writer's ack");
        std::cout << "handshake: hello and ack byte-identical, the writer's ack accepted\n";
        return 0;
    }
    if (argc == 4 && std::string_view(argv[1]) == "--mutate-ref") {
        const std::filesystem::path ref = argv[2], out = argv[3];
        std::filesystem::create_directories(out);
        for (const auto& c : all) {
            const auto e = edited(c, read_file(ref / (std::string(c.name) + ".xwire")));
            write_file(edit_path(out, c, false), e.verified);
            write_file(edit_path(out, c, true), e.compact);
            std::cout << c.name << " edited " << e.verified.size() << " / compact " << e.compact.size()
                      << " bytes\n";
        }
        return 0;
    }
    if (argc != 1)
        fail("usage: test_cross_compiler_wire [--write <dir> | --read <dir> | --mutate-ref <ref> <out> |"
             " --write-portable <dir> | --portable <dir>]");
    int sparse_seen = 0;
    for (const auto& c : all) {
        const auto wire = c.make();
        if (wire != c.make()) fail(std::string(c.name) + ": generation is not deterministic");
        check_wire(c, wire, wire);
        const auto e = edited(c, wire);
        check_edited(c, edited(c, wire), e);
        if (e.verified == wire) fail(std::string(c.name) + ": edit() changed nothing");
        xo::XWireHeader header{};
        std::memcpy(&header, wire.data(), sizeof(header));
        const std::string_view name(c.name);
        sparse_seen += (name == "sparse" || name == "elided") && header.extent_count != 0;
        // The same through contrib/portable, from this host's wire to the
        // little-endian one and back. to_wire takes dense images: a
        // big-endian host's sparse wire (the elided case, a cw::Root) goes as
        // its dense image.
        std::string host = wire;
        if (XBUFFER_DETAIL_BIG_ENDIAN && header.extent_count != 0) {
            if (name != "elided") fail(std::string(c.name) + ": a sparse wire on a big-endian host");
            host = Buffer::load(wire, cap()).save_verified(kDense);
        }
        const auto le = as_wire(c, host);
        check_portable(c, le, image(c, le, std::endian::native), {as_wire(c, e.verified), as_wire(c, e.compact)});
        // The delta streams: deterministic, and applied they give the sender's images.
        const auto run = delta_run(c, le);
        if (run.deltas != delta_run(c, le).deltas) fail(std::string(c.name) + ": delta generation is not deterministic");
        check_delta_run(c, le, run);
    }
    // A big-endian host emits free_runs dense (contrib/portable/README.md): only the elided case.
    if (sparse_seen != (XBUFFER_DETAIL_BIG_ENDIAN ? 1 : 2)) fail("the sparse or elided case produced a dense wire");
    std::cout << "cross-compiler wire corpus: " << all.size() << " cases deterministic and self-consistent\n";
    return 0;
}
