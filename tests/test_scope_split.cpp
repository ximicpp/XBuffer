// A pin scope on a movable slot grows past the slot without moving a byte the
// scope's plain references may point at: later blocks lie in a window, and the
// scope's end makes the buffer one piece again (XBufferCore::open_window).
// Checks: random scopes against a std model (every container and inline type,
// nested scopes, references held across growth); every reader of the image
// inside a split scope (bytes, save, save_verified, borrow_wire, save_compact, clone,
// deltas of both baselines) and after it; the maximum, exceptions, proxies;
// the content moved, swapped, replaced or destroyed while split; and where the
// content ends up.
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace xo = xbuffer;

// Refuses the pool's requests for new control blocks (XCtlPool::refill).
static bool g_no_blocks = false;
void* operator new(std::size_t bytes, std::align_val_t align, const std::nothrow_t&) noexcept {
    if (g_no_blocks) return nullptr;
#if XBUFFER_NO_EXCEPTIONS
    return ::operator new(bytes, align);
#else
    try {
        return ::operator new(bytes, align);
    } catch (...) {
        return nullptr;
    }
#endif
}

namespace sp {
struct Stat {
    std::int32_t kind;
    std::int32_t value;
};
struct Rec {
    std::int32_t id;
    std::uint32_t hp;
    xo::XString name;
    xo::XVector<std::int32_t> items;
    xo::XOptional<xo::XString> nick;
};
struct Titles {
    xo::XString main, sub, note;
};
struct Doc {
    std::uint64_t tick;
    xo::XVector<Rec> recs;
    xo::XMap<std::int32_t, xo::XString> names;
    xo::XSet<std::int32_t> ids;
    xo::XVector<std::int64_t> log;
    Titles titles;
    xo::XVector<xo::XVector<xo::XString>> deep;
    xo::XOptional<xo::XVector<std::int32_t>> extra;
    xo::XVariant<std::int32_t, Stat> last;
    xo::XSpare<16> spare;
};
// A root without a schema name, for local use only.
struct Local {
    xo::XVector<Titles> rows;
    xo::XVector<std::int64_t> log;
};
// A root that contains itself, for local use only: its scopes do not split.
struct Tree {
    std::int64_t id;
    xo::XString name;
    xo::XVector<Tree> children;
};
} // namespace sp
template<>
struct xbuffer::is_byte_copy_safe<sp::Tree> : std::true_type {};
XBUFFER_RECORD_DERIVED(sp::Tree, (), id, name, children)
XBUFFER_RECORD(sp::Stat, kind, value)
XBUFFER_RECORD(sp::Rec, id, hp, name, items, nick)
XBUFFER_RECORD(sp::Titles, main, sub, note)
XBUFFER_RECORD(sp::Doc, tick, recs, names, ids, log, titles, deep, extra, last, spare)
XBUFFER_RECORD(sp::Local, rows, log)
XBUFFER_REGISTER_SCHEMA_NAME(sp::Stat, "test.scope_split.stat")
XBUFFER_REGISTER_SCHEMA_NAME(sp::Rec, "test.scope_split.rec")
XBUFFER_REGISTER_SCHEMA_NAME(sp::Titles, "test.scope_split.titles")
XBUFFER_REGISTER_SCHEMA_NAME(sp::Doc, "test.scope_split.doc")

namespace {
using sp::Doc;
using sp::Rec;

std::uint64_t g_seed = 0;  // the running random case's, named by a failure

[[noreturn]] void fail(const std::string& message) {
    std::cerr << "test_scope_split FAILED: " << message;
    if (g_seed != 0) std::cerr << " (rerun: test_scope_split 1 " << g_seed << ")";
    std::cerr << "\n";
    std::exit(1);
}
void check(bool ok, const char* what) {
    if (!ok) fail(what);
}

struct MRec {
    std::int32_t id = 0;
    std::uint32_t hp = 0;
    std::string name;
    std::vector<std::int32_t> items;
    std::optional<std::string> nick;
    bool operator==(const MRec&) const = default;
};
struct Model {
    std::uint64_t tick = 0;
    std::vector<MRec> recs;
    std::map<std::int32_t, std::string> names;
    std::set<std::int32_t> ids;
    std::vector<std::int64_t> log;
    std::array<std::string, 3> titles;
    std::vector<std::vector<std::string>> deep;
    std::optional<std::vector<std::int32_t>> extra;
    std::int32_t last = -1;  // Stat::value, or -1: the int alternative
    bool operator==(const Model&) const = default;
};

Model model_of(const Doc& d) {
    Model m;
    m.tick = d.tick;
    for (const Rec& r : d.recs) {
        MRec x{r.id, r.hp, std::string(r.name.view()), {r.items.begin(), r.items.end()}, {}};
        if (r.nick.has_value()) x.nick = std::string(r.nick->view());
        m.recs.push_back(std::move(x));
    }
    for (const auto& entry : d.names) m.names.emplace(entry.first, std::string(entry.second.view()));
    for (const std::int32_t id : d.ids) m.ids.insert(id);
    m.log.assign(d.log.begin(), d.log.end());
    m.titles = {std::string(d.titles.main.view()), std::string(d.titles.sub.view()), std::string(d.titles.note.view())};
    for (const auto& row : d.deep) {
        m.deep.emplace_back();
        for (const auto& s : row) m.deep.back().emplace_back(s.view());
    }
    if (d.extra.has_value()) m.extra = std::vector<std::int32_t>(d.extra->begin(), d.extra->end());
    if (const auto* stat = d.last.get_if<sp::Stat>()) m.last = stat->value;
    return m;
}

using Rng = std::mt19937;
std::string text(Rng& r) {
    std::string s(r() % 60, 'a');
    for (char& c : s) c = static_cast<char>('a' + r() % 26);
    return s;
}

// One random change of both. `big`: long appends.
void change(Doc& d, Model& m, Rng& r, bool big) {
    const auto pick = [&](std::size_t n) { return static_cast<std::size_t>(r() % n); };
    switch (r() % 18) {
    case 0: {
        const std::string name = text(r);
        Rec& x = d.recs.emplace_back();
        x.id = static_cast<std::int32_t>(r());
        x.hp = r();
        x.name = name;
        m.recs.push_back({x.id, x.hp, name, {}, {}});
        break;
    }
    case 1:
        if (m.recs.empty()) break;
        for (std::size_t i = pick(m.recs.size()), n = pick(12); n != 0; --n) {
            const auto v = static_cast<std::int32_t>(r());
            m.recs[i].items.push_back(v);
            d.recs[i].items.push_back(v);
        }
        break;
    case 2: {
        if (m.recs.empty()) break;
        const std::size_t i = pick(m.recs.size());
        m.recs[i].name = text(r);
        d.recs[i].name = m.recs[i].name;
        break;
    }
    case 3: {
        const auto key = static_cast<std::int32_t>(r() % 300);
        m.names[key] = text(r);
        d.names[key] = m.names[key];
        break;
    }
    case 4: {
        const auto key = static_cast<std::int32_t>(r() % 300);
        m.names.erase(key);
        d.names.erase(key);
        break;
    }
    case 5:
        for (std::size_t n = pick(big ? 6000 : 40); n != 0; --n) {
            const std::int64_t v = r();
            m.log.push_back(v);
            d.log.push_back(v);
        }
        break;
    case 6: {
        const std::size_t i = pick(3);
        m.titles[i] = text(r);
        (i == 0 ? d.titles.main : i == 1 ? d.titles.sub : d.titles.note) = m.titles[i];
        break;
    }
    case 7: {
        if (m.recs.empty()) break;
        const auto i = static_cast<std::ptrdiff_t>(pick(m.recs.size()));
        m.recs.erase(m.recs.begin() + i);
        d.recs.erase(d.recs.begin() + i);
        break;
    }
    case 8: {
        m.deep.emplace_back();
        auto& row = d.deep.emplace_back();
        for (std::size_t n = pick(5); n != 0; --n) {
            m.deep.back().push_back(text(r));
            row.emplace_back() = m.deep.back().back();
        }
        break;
    }
    case 9: {
        if (m.deep.empty()) break;
        const std::size_t i = pick(m.deep.size());
        m.deep[i].push_back(text(r));
        d.deep[i].emplace_back() = m.deep[i].back();
        break;
    }
    case 10:
        if (m.log.size() <= 2000 && r() % 8 != 0) break;
        m.log.clear();
        d.log.clear();
        break;
    case 11: {  // moves between two heads of the buffer
        if (m.recs.size() < 2) break;
        const std::size_t a = pick(m.recs.size()), b = pick(m.recs.size());
        if (a == b) break;
        m.recs[a].name = std::exchange(m.recs[b].name, {});
        d.recs[a].name = std::move(d.recs[b].name);
        d.recs[b].name.clear();
        m.recs[a].items = std::exchange(m.recs[b].items, {});
        d.recs[a].items = std::move(d.recs[b].items);
        d.recs[b].items.clear();
        break;
    }
    case 12: {  // references held while another container grows
        if (m.recs.empty()) break;
        const std::size_t i = pick(m.recs.size());
        Rec& ref = d.recs[i];
        char* const name = ref.name.empty() ? nullptr : ref.name.data();
        for (std::size_t n = pick(big ? 6000 : 60); n != 0; --n) {
            const std::int64_t v = r();
            m.log.push_back(v);
            d.log.push_back(v);
        }
        check(&ref == &d.recs[i], "a reference moved inside its scope");
        m.recs[i].hp = ref.hp = r();
        if (name) m.recs[i].name[0] = name[0] = 'Z';
        ref.items.push_back(77);
        m.recs[i].items.push_back(77);
        break;
    }
    case 13:
        if (m.deep.size() <= 20) break;
        m.deep.clear();
        d.deep.clear();
        break;
    case 14: {
        const auto id = static_cast<std::int32_t>(r() % 500);
        if (r() % 3 == 0) {
            m.ids.erase(id);
            d.ids.erase(id);
        } else {
            m.ids.insert(id);
            d.ids.insert(id);
        }
        break;
    }
    case 15: {
        if (m.recs.empty()) break;
        const std::size_t i = pick(m.recs.size());
        if (r() % 3 == 0) {
            m.recs[i].nick.reset();
            d.recs[i].nick.reset();
        } else {
            m.recs[i].nick = text(r);
            d.recs[i].nick.emplace() = *m.recs[i].nick;
        }
        break;
    }
    case 16: {
        if (m.extra && r() % 4 == 0) {
            m.extra.reset();
            d.extra.reset();
            break;
        }
        if (!m.extra) {
            m.extra.emplace();
            d.extra.emplace();
        }
        for (std::size_t n = pick(20); n != 0; --n) {
            const auto v = static_cast<std::int32_t>(r());
            m.extra->push_back(v);
            d.extra->push_back(v);
        }
        break;
    }
    default:
        if (r() % 2 == 0) {
            m.last = static_cast<std::int32_t>(r() % 1000);
            d.last.emplace<sp::Stat>(sp::Stat{1, m.last});
        } else {
            m.last = -1;
            d.last.emplace<std::int32_t>(5);
        }
        break;
    }
}

struct Counts {
    std::uint64_t scopes = 0, splits = 0, reads = 0, replaced = 0, refused = 0;
    std::size_t largest = 0;
};

// Receivers of a buffer's two delta streams.
struct Stream {
    xo::XDeltaBaseline baseline;
    xo::XDeltaCursor cursor;
    xo::XBuffer<Doc> replica = xo::XBuffer<Doc>::create();
    bool touched_only = false;
    bool all_touched = true;
    std::uint64_t compared = 0, image = 0;

    void send(xo::XBuffer<Doc>& b, const Doc& d, const Model& m, const char* where) {
        // Plain references wrote everything: touches name it all.
        if (all_touched) b.raw().touch(d);
        std::string delta;
        xo::XDeltaOptions options;
        options.touched_only = touched_only;
        const auto stats = b.raw().try_save_delta_into<Doc>(delta, baseline, options);
        if (!stats) fail(std::string(where) + ": save_delta: " + stats.error().message);
        compared += stats->compared_bytes;
        image += b.raw().bytes().size();
        if (!delta.empty()) {
            const auto applied = replica.raw().try_apply_delta_verified<Doc>(xo::XByteView(delta), cursor);
            if (!applied) fail(std::string(where) + ": apply_delta: " + applied.error().message);
        }
        if (!(model_of(replica.plain_root()) == m)) fail(std::string(where) + ": a replica differs");
    }
};

void load_and_compare(const std::string& wire, const Model& m, const char* what) {
    auto loaded = xo::XBuffer<Doc>::try_load(wire);
    if (!loaded) fail(std::string(what) + ": " + loaded.error().message);
    if (!(model_of(loaded->plain_root()) == m)) fail(std::string(what) + ": content differs");
}

// Every reader of the image, on a buffer that may be split. A wire of the
// image and one of its copy agree, and the buffer goes on as it was.
void read_image(xo::XBuffer<Doc>& b, const Model& m, Rng& r) {
#if !(defined(XBUFFER_PIN_QUARANTINE) && XBUFFER_PIN_QUARANTINE)
    if (b.raw().split()) {
        // The image lies in parts: no wire to borrow, whatever the emission.
        check(!b.borrow_wire() && !b.borrow_wire({xo::XWireEmission::dense}), "borrow_wire in a split scope");
        std::string scratch;
        {
            const xo::XBorrowedWire wire = b.borrow_wire(scratch, {xo::XWireEmission::dense});
            check(wire.data() == scratch.data(), "borrow_wire(scratch) in a split scope");
        }
        load_and_compare(scratch, m, "borrow_wire(scratch) in a split scope");
    }
    switch (r() % 7) {
    case 0: {
        const auto wire = b.try_save_verified();
        check(static_cast<bool>(wire), "save_verified in a scope");
        load_and_compare(*wire, m, "save_verified in a scope");
        break;
    }
    case 1: {
        std::string wire(r() % 3 == 0 ? 3u << 20 : 0u, 'x');
        xo::XSaveOptions options;
        constexpr xo::XWireEmission emissions[] = {xo::XWireEmission::dense, xo::XWireEmission::free_runs,
                                                   xo::XWireEmission::automatic};
        options.emission = emissions[r() % 3];
        check(static_cast<bool>(b.try_save_verified_into(wire, options)), "save_verified_into in a scope");
        const auto same = b.try_save_verified(options);
        check(same && *same == wire, "save_verified_into and save_verified in a scope: other bytes");
        load_and_compare(wire, m, "save_verified_into in a scope");
        break;
    }
    case 2: {
        const auto wire = b.try_save_compact();
        check(static_cast<bool>(wire), "save_compact in a scope");
        load_and_compare(*wire, m, "save_compact in a scope");
        break;
    }
    case 3: {
        auto copy = b.try_clone();
        check(static_cast<bool>(copy), "clone in a scope");
        check(model_of(copy->plain_root()) == m, "clone in a scope: content");
        // The copy goes on by itself.
        check(copy->edit([&](Doc& d) { d.log.push_back(1); }), "edit of a clone made in a scope");
        break;
    }
    case 4: {
        auto copy = xo::XBuffer<Doc>::create();
        check(static_cast<bool>(b.try_clone_into(copy)), "clone_into in a scope");
        check(model_of(copy.plain_root()) == m, "clone_into in a scope: content");
        break;
    }
    case 5: {
        const std::string wire = b.raw().save();
        load_and_compare(wire, m, "save in a scope");
        break;
    }
    default: {
        const auto bytes = b.raw().bytes();
        const std::size_t used = b.get_size();
        check(bytes.size() >= 40 && used <= bytes.size(), "bytes in a scope");
        const auto* const chars = reinterpret_cast<const char*>(bytes.data());
        std::uint32_t used_end = 0;
        std::memcpy(&used_end, chars + 24, 4);
        load_and_compare(std::string(chars, used_end), m, "bytes in a scope");
        break;
    }
    }
#else
    (void)b, (void)m, (void)r;
#endif
}

// A buffer whose scope is split when f runs, and what it holds. `fill` more
// bytes than a 4 KiB slot has.
xo::XBuffer<Doc> small_buffer(Model& m) {
    auto b = xo::XBuffer<Doc>::create(1024);
    m = Model{};
    check(b.edit([&](Doc& d) {
        d.tick = m.tick = 7;
        Rec& x = d.recs.emplace_back();
        x.id = 1;
        x.name = "a name that needs a block of its own";
        m.recs.push_back({1, 0, "a name that needs a block of its own", {}, {}});
    }), "small_buffer");
    return b;
}
void outgrow(Doc& d, Model& m, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        m.log.push_back(static_cast<std::int64_t>(i));
        d.log.push_back(static_cast<std::int64_t>(i));
    }
}

// The content replaced inside the scope by the image of `from`, five ways: ok,
// or borrowed with nothing changed.
xo::XErrc replace(xo::XBuffer<Doc>& b, xo::XBuffer<Doc>& from, unsigned how) {
    if (how == 4) {
        xo::XDeltaBaseline baseline;
        xo::XDeltaCursor cursor;
        std::string key;
        check(static_cast<bool>(from.raw().try_save_delta_into<Doc>(key, baseline)), "a key delta");
        const auto applied = b.raw().try_apply_delta_verified<Doc>(xo::XByteView(key), cursor);
        return applied ? xo::XErrc::ok : applied.error().code;
    }
    if (how == 3) {
        const auto cloned = from.try_clone_into(b);
        return cloned ? xo::XErrc::ok : cloned.error().code;
    }
    if (how == 2) {
        xo::XReceiver<xo::XLink::server_peer> receiver(xo::maximum_capacity(1u << 20));
        const std::string wire = from.save_compact();
        const auto loaded = receiver.reload(b, wire);
        return loaded ? xo::XErrc::ok : loaded.error().code;
    }
    xo::XSaveOptions options;
    options.emission = how == 1 ? xo::XWireEmission::free_runs : xo::XWireEmission::dense;
    std::string wire;
    check(static_cast<bool>(from.try_save_verified_into(wire, options)), "a wire to reload");
    const auto loaded = b.raw().try_reload_verified<Doc>(wire);
    return loaded ? xo::XErrc::ok : loaded.error().code;
}
constexpr unsigned replacements = 5;

// Addresses in a scope stay through every size a scope reaches, and the end
// puts the content where its size says.
void sizes() {
    // (The last one within the default maximum: 64 MiB, on a 32-bit host 16 MiB.)
    for (const std::size_t count : {std::size_t(200), std::size_t(3000), std::size_t(30000), std::size_t(400000),
                                    std::size_t(sizeof(void*) == 8 ? 3000000 : 750000)}) {
        Model m;
        auto b = small_buffer(m);
        std::size_t used = 0;
        check(b.edit([&](Doc& d) {
            Rec* const rec = &d.recs[0];
            const char* const name = rec->name.data();
            std::uint32_t* const hp = &rec->hp;
            outgrow(d, m, count);
            check(b.raw().split(), "the scope split");
            check(&d.recs[0] == rec && rec->name.data() == name, "addresses in a scope");
            *hp = m.recs[0].hp = 99;
            used = b.get_size();
            check(b.maximum_capacity() == xo::XBufferCore::DEFAULT_MAXIMUM_CAPACITY, "maximum_capacity in a split scope");
            check(b.raw().stats().total_size == used, "stats in a split scope");
        }), "a scope that outgrows its slot");
        check(!b.raw().split() && b.ok(), "one piece after the scope");
#if defined(XBUFFER_DETAIL_SLOT_ASAN) && defined(XBUFFER_STRESS_LAYOUT)
        // The blocks an AddressSanitizer build held in the scope are free now,
        // and stress mode lays the content out for any free block.
        used = b.get_size();
#endif
        check(b.get_size() >= used, "the size counts the image");
        check(model_of(b.plain_root()) == m, "content after a large scope");
        load_and_compare(b.save_verified(), m, "wire after a large scope");
        // (Retired blocks of the scope count: they were in use until its end.)
        check((b.raw().storage_kind() == xo::XStorageKind::Vm) == (used > xo::XBufferCore::SLOT_MAX),
              "above 256 KiB a mapping of its own, else a slot");
        if (used <= xo::XBufferCore::SLOT_MAX)
            check(b.raw().reservation_limit() < 2 * used + 1024, "the smallest slot that holds the content");
        // Outside scopes the buffer grows as any other.
        b.root().log().push_back(5);
        m.log.push_back(5);
        check(model_of(b.plain_root()) == m && b.ok(), "a proxy write after a split scope");
    }
}

void unnamed_root() {
    auto b = xo::XBuffer<sp::Local>::create(1024);
    check(b.edit([&](sp::Local& d) {
        for (int i = 0; i < 300; ++i) {
            d.rows.emplace_back().sub = "row " + std::to_string(i) + " of a buffer that is never sent";
            d.log.push_back(i);
        }
        check(b.raw().split(), "a buffer of an unnamed root type splits");
    }), "a scope of an unnamed root type");
    const sp::Local& d = b.plain_root();
    bool same = !b.raw().split() && d.rows.size() == 300 && d.log.size() == 300;
    for (int i = 0; same && i < 300; ++i)
        same = d.log[i] == i && d.rows[i].sub.view() == "row " + std::to_string(i) + " of a buffer that is never sent";
    check(same, "content of an unnamed root type");
}

// Whether the open scope refused an operation: without exceptions it goes on,
// and the model is no longer its content.
bool refused() {
#if XBUFFER_NO_EXCEPTIONS
    return xo::detail::soft_fail_failed();
#else
    return false;
#endif
}

// A scope that needs more than its storage and cannot go on elsewhere is
// refused, and its end makes the room: the same scope works the next time.
void refused_then_done() {
    // A root that contains itself, filled by small scopes (their retired
    // blocks fit the default maximum: 64 MiB, on a 32-bit host 16 MiB).
    constexpr int many = sizeof(void*) == 8 ? 1200 : 800;
    auto b = xo::XUntypedBuffer::create<sp::Tree>(1024);
    const auto child = [](sp::Tree& t, int i) {
        t.children.resize(static_cast<std::size_t>(i) + 1);  // (also after a refused try)
        if (t.children.size() <= std::size_t(i)) return;  // refused (without exceptions)
        t.children[i].id = i;
        t.children[i].name = "the name of child " + std::to_string(i) + ", past the inline length";
    };
    int refused = 0;
    for (int i = 0; i < many; ++i) {
        const std::size_t before = b.reservation_limit();
        if (b.edit<sp::Tree>([&](sp::Tree& t) { child(t, i); })) continue;
        ++refused;
        check(b.error() == xo::XErrc::borrowed && !b.split(), "a scope of a recursive root is refused");
        check(b.reservation_limit() > before, "a refused scope makes room");
        b.clear_error();
        check(b.edit<sp::Tree>([&](sp::Tree& t) { child(t, i); }), "the scope after a refused one");
    }
    check(refused > 0 && refused < 12, "each refusal at least doubles the storage");
    const sp::Tree& t = b.root<sp::Tree>();
    check(t.children.size() == many, "the children of a recursive root");
    for (int i = 0; i < many; ++i)
        check(t.children[i].id == i &&
              t.children[i].name.view() == "the name of child " + std::to_string(i) + ", past the inline length",
              "a child of a recursive root");
    // One operation far past the storage: one refusal, then room for it.
    auto one = xo::XUntypedBuffer::create<sp::Tree>(1024);
    const std::string large(3 * 1000 * 1000, 'x');
    check(!one.edit<sp::Tree>([&](sp::Tree& tree) { tree.name = large; }), "a large string in a recursive root");
    check(one.error() == xo::XErrc::borrowed, "a large string is refused with borrowed");
    one.clear_error();
    check(one.edit<sp::Tree>([&](sp::Tree& tree) { tree.name = large; }) && one.root<sp::Tree>().name.view() == large,
          "the large string the next time");
    // build() runs f again by itself, on slots and past them.
    for (const int count : {10, 300, many}) {
        auto built = xo::XUntypedBuffer::create<sp::Tree>(1024);
        check(built.build<sp::Tree>([&](sp::Tree& tree) {
            for (int i = 0; i < count; ++i) child(tree, i);
        }), "build() of a recursive root");
        check(built.root<sp::Tree>().children.size() == std::size_t(count), "what build() of a recursive root made");
    }
    // So does a relocating reservation, which a scope does not leave either.
    auto world = xo::XBuffer<sp::Local>::create(1u << 20, xo::relocating());
    const std::uint32_t count = static_cast<std::uint32_t>(world.raw().reservation_limit() / 8);
    if (world.raw().reservation_limit() < world.maximum_capacity()) {
        check(!world.edit([&](sp::Local& d) { d.log.reserve(count); }), "past a relocating reservation");
        check(world.error() == xo::XErrc::borrowed, "a relocating reservation refuses with borrowed");
        world.clear_error();
        check(world.edit([&](sp::Local& d) { d.log.reserve(count); }), "a relocating reservation the next time");
    }
    // Past the maximum nothing moves.
    auto small = xo::XUntypedBuffer::create<sp::Tree>(1024, xo::maximum_capacity(8000));
    const std::size_t limit = small.reservation_limit();
    check(!small.edit<sp::Tree>([&](sp::Tree& tree) { tree.name = large; }), "past the maximum");
    check(small.error() == xo::XErrc::capacity_exceeded && small.reservation_limit() == limit,
          "past the maximum the buffer stays");
}

// Past the maximum a scope records capacity_exceeded, whatever lies between
// the parts, and what it left is a valid image.
void maximum() {
    unsigned failed = 0;
    for (unsigned seed = 1; seed <= 60; ++seed) {
        Rng r(seed);
        const std::size_t limit = 263000 + r() % 60000;
        auto b = xo::XBuffer<Doc>::create(1024, xo::maximum_capacity(limit));
        for (int s = 0; s < 12; ++s) {
            Model m;
            check(b.edit([&](Doc& d) { d = Doc{}; }), "clear");
            const bool ok = b.edit([&](Doc& d) {
                for (int k = 0; k < 400 && !refused(); ++k) change(d, m, r, r() % 4 == 0);
                // (The changes alone rarely pass it: a write fills up to the maximum.)
                for (std::size_t n = 0; s % 4 == 3 && n != d.log.size();) {
                    n = d.log.size();
                    d.log.push_back(1);
                }
            });
            if (!ok) {
                ++failed;
                if (b.error() != xo::XErrc::capacity_exceeded) fail(std::string("at the maximum: ") + xo::to_string(b.error()));
                b.clear_error();
            }
            check(b.get_size() <= limit && b.maximum_capacity() == limit, "the maximum counts the image");
            const auto wire = b.save_verified();
            auto loaded = xo::XBuffer<Doc>::load(wire, xo::maximum_capacity(limit));   // (it bounds save_compact's slack)
            check(loaded.save_compact() == b.save_compact(), "the image at the maximum");
            if (ok) check(model_of(loaded.plain_root()) == m, "content below the maximum");
        }
    }
    check(failed > 20, "too few scopes reached the maximum");
}

// The last block grows past the slot as in storage that holds the maximum: the
// same image, byte for byte, up to the last element that fits. It goes on in the
// window at its place in the image, so what it had is not left behind.
// (AddressSanitizer builds leave a block behind that the scope can hold,
// poisoned: the same content there, up to 64 KiB before the maximum.)
void last_block() {
    using D = Doc;
    const auto fill = [](D& d, int how, std::uint32_t k) {
        xo::XString& s = d.titles.main;
        switch (how) {
        case 0: d.log.push_back(k); break;
        case 1: d.log.push_back(d.log.empty() ? 7 : d.log[d.log.size() / 2]); break;  // an element of its own
        case 2: d.log.resize(d.log.size() + 700); break;
        case 3: s.append("0123456789abcdefghijklmnopqrstuvwxyz"); break;
        case 4: s.append(std::string(s.view().substr(s.size() / 2)) + "xy"); break;
        case 5: s.append(s.empty() ? "a first text that needs a block" : s.view().substr(s.size() / 3)); break;
        case 6: s.assign(std::string(s.size() + 3000, static_cast<char>('a' + k % 26))); break;
        default: d.log.reserve(d.log.capacity() + 500 + k); break;
        }
    };
    for (const std::size_t limit : {std::size_t(8) << 10, std::size_t(64) << 10, std::size_t(300000), std::size_t(5) << 20}) {
        for (int how = 0; how < 8; ++how) {
            for (const std::uint32_t steps : {1000u, 0xFFFFFFFFu}) {  // operations per scope
                auto b = xo::XBuffer<D>::create(1024, xo::maximum_capacity(limit));
                auto twin = xo::XBuffer<D>::create(1024, xo::maximum_capacity(limit).with_growth(xo::XGrowPolicy::Automatic));
                std::uint32_t k = 0;
                bool split = false;
                const auto run = [&](xo::XBuffer<D>& x, std::uint32_t from, std::uint32_t most) {
                    std::uint32_t n = 0;
                    const bool ok = x.edit([&](D& d) {
                        for (std::size_t before = 0, now = 1; n < most && now != before; ++n) {
                            before = now;
                            if (&x == &b) split |= b.raw().split();
                            fill(d, how, from + n);
                            // (Without exceptions a refused operation does nothing.)
                            now = 1 + d.log.size() + d.log.capacity() + d.titles.main.size();
                        }
                    });
                    check(ok || x.error() == xo::XErrc::capacity_exceeded, "a last block at the maximum");
                    return ok ? n : 0u;
                };
#if defined(XBUFFER_DETAIL_SLOT_ASAN)
                constexpr xo::XCompactOptions canonical{.slack_div = 0};
                while (const std::uint32_t did = run(b, k, steps)) {
                    check(run(twin, k, did) == did, "storage of the maximum holds what the last block did");
                    check(b.save_compact(canonical) == twin.save_compact(canonical), "the content of a grown last block");
                    k += did;
                }
                b.clear_error();
#else
                for (;;) {
                    const std::uint32_t did = run(b, k, steps), same = run(twin, k, steps);
                    check(did == same, "the last block stops where storage of the maximum does");
                    b.clear_error();
                    twin.clear_error();
                    const std::string image = b.save_verified(), wanted = twin.save_verified();
                    if (image != wanted) {
                        std::size_t at = 0;
                        while (at < image.size() && at < wanted.size() && image[at] == wanted[at]) ++at;
                        fail("the image of a grown last block, how " + std::to_string(how) + " limit " + std::to_string(limit) +
                             " steps " + std::to_string(steps) + ": " + std::to_string(image.size()) + " bytes, wanted " +
                             std::to_string(wanted.size()) + ", first difference at " + std::to_string(at));
                    }
                    if (did == 0) break;
                    k += did;
                }
#endif
                if (!split) fail("the last block did not split the buffer, how " + std::to_string(how) + " limit " + std::to_string(limit) + " steps " + std::to_string(steps));
            }
        }
    }
}

// Proxies: one taken before the scope writes into the split buffer, and one
// taken inside goes on after it.
void proxies() {
    Model m;
    auto b = small_buffer(m);
    auto name = b.root().recs()[0].name();
    auto log = b.root().log();
    auto inside = log;
    check(b.edit([&](Doc& d) {
        outgrow(d, m, 3000);
        name.assign("written through a proxy while the buffer is split");
        m.recs[0].name = "written through a proxy while the buffer is split";
        log.push_back(3);
        m.log.push_back(3);
        inside.rebind(b.root().log());
        inside.push_back(4);
        m.log.push_back(4);
        check(model_of(d) == m, "proxy writes in a split scope");
    }), "a scope with proxies");
    inside.push_back(5);
    log.push_back(6);
    name.append("!");
    m.log.push_back(5);
    m.log.push_back(6);
    m.recs[0].name += "!";
    check(b.ok() && model_of(b.plain_root()) == m, "proxies after a split scope");
}

// Scopes that write through proxies only: the touches the proxies and the
// allocator leave are all a touched_only delta compares, inside the split scope
// (where they name places in the parts) and after it.
void proxy_touches(int steps) {
    std::uint64_t splits = 0, compared = 0, scanned = 0;
    for (std::uint64_t seed = 1; steps > 0; ++seed) {
        g_seed = seed;
        Rng r(static_cast<std::uint32_t>(seed * 7919));
        Model m;
        auto b = small_buffer(m);
        Stream stream;
        if (seed % 2 == 0) stream.baseline = xo::XDeltaBaseline(xo::XDeltaRecord::touches);
        stream.touched_only = true;
        stream.send(b, b.plain_root(), m, "the first message");
        stream.all_touched = false;
        const auto write = [&](bool big) {
            const auto pick = [&](std::size_t n) { return static_cast<std::size_t>(r() % n); };
            auto root = b.root();
            const auto v = static_cast<std::int32_t>(r());
            switch (r() % 9) {
            case 0: {
                auto x = root.recs().emplace_back();
                x.id() = v;
                x.hp() = 9u;
                m.recs.push_back({v, 9u, text(r), {}, {}});
                x.name().assign(m.recs.back().name);
                break;
            }
            case 1: {
                const std::size_t i = pick(m.recs.size());
                for (std::size_t n = pick(20); n != 0; --n) {
                    root.recs()[i].items().push_back(v);
                    m.recs[i].items.push_back(v);
                }
                break;
            }
            case 2: {
                const std::size_t i = pick(m.recs.size());
                m.recs[i].name = text(r);
                root.recs()[i].name().assign(m.recs[i].name);
                break;
            }
            case 3:
                for (std::size_t n = pick(big ? 3000 : 30); n != 0; --n) {
                    root.log().push_back(v);
                    m.log.push_back(v);
                }
                break;
            case 4:
                root.tick() = m.tick = r();
                break;
            case 5:
                m.titles[1] += "+";
                root.titles().sub().append("+");
                break;
            case 6: {
                if (m.recs.size() < 3) break;
                const std::size_t i = pick(m.recs.size());
                root.recs().erase(i);
                m.recs.erase(m.recs.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
            case 7: {
                const auto id = static_cast<std::int32_t>(r() % 500);
                root.ids().insert(id);
                m.ids.insert(id);
                break;
            }
            default:
                if (m.log.empty()) break;
                const std::size_t i = pick(m.log.size());
                root.log()[i] = v;
                m.log[i] = v;
                break;
            }
        };
        for (int scopes = 0; scopes < 12 && steps > 0; ++scopes, --steps) {
            const bool big = r() % 4 == 0;
            bool split = false;
            check(b.edit([&](Doc& d) {
                for (std::size_t n = 1 + r() % 12; n != 0; --n) {
                    write(big);
                    split = split || b.raw().split();
#if !(defined(XBUFFER_PIN_QUARANTINE) && XBUFFER_PIN_QUARANTINE)
                    if (r() % 4 == 0) stream.send(b, d, m, "proxy writes in a scope");
#else
                    (void)d;
#endif
                }
            }), "a scope of proxy writes");
            splits += split;
            write(false);
            stream.send(b, b.plain_root(), m, "proxy writes after a scope");
            compared += stream.compared;
            scanned += stream.image;
            stream.compared = stream.image = 0;
        }
    }
    g_seed = 0;
    check(splits > 0 && compared < scanned / 2, "the touches did not narrow the deltas");
    std::cout << splits << " split scopes of proxy writes, " << compared << " of " << scanned << " bytes compared\n";
}

// The content leaves the object, or goes, while its scope is split.
void content_moves() {
    Model m, other;
    {  // Moved to another object: the scope follows and its end merges there.
        auto b = small_buffer(m);
        std::optional<xo::XBuffer<Doc>> taken;
        (void)b.edit([&](Doc& d) {
            outgrow(d, m, 3000);
            taken.emplace(std::move(b));
            check(taken->raw().split(), "a split buffer moves split");
            d.log.push_back(1);
            m.log.push_back(1);
            check(model_of(taken->plain_root()) == m, "content after a move inside the scope");
        });
        check(!taken->raw().split() && taken->ok(), "merged where it went");
        check(model_of(taken->plain_root()) == m, "content where it went");
        load_and_compare(taken->save_verified(), m, "wire where it went");
    }
    {  // Swapped with a buffer that is not split.
        auto a = small_buffer(m);
        auto b = small_buffer(other);
        (void)a.edit([&](Doc& d) {
            outgrow(d, m, 3000);
            std::swap(a, b);
            d.log.push_back(1);
            m.log.push_back(1);
            check(b.raw().split() && !a.raw().split(), "the split goes with the content");
        });
        check(!a.raw().split() && !b.raw().split(), "one piece each");
        check(model_of(b.plain_root()) == m && model_of(a.plain_root()) == other, "content after a swap");
    }
    for (const bool proxy : {true, false}) {  // Destroyed inside its scope.
        std::optional<xo::XBuffer<Doc>> b(small_buffer(m));
        if (proxy) (void)b->root().tick().get();
        auto keep = std::make_unique<xo::XBuffer<Doc>>(xo::XBuffer<Doc>::create());
        (void)b->edit([&](Doc& d) {
            outgrow(d, m, 3000);
            *keep = std::move(*b);
            keep.reset();
        });
    }
}

// The control block that the next proxy or counted scope gets; it goes back.
const xo::detail::XCtl* next_block() {
    auto* const ctl = xo::detail::XCtlPool::acquire();
    check(ctl != nullptr, "no control block");
    xo::detail::XCtlPool::release(ctl);
    return ctl;
}

// A split keeps no control block, so the scopes after it stay bare; a proxy
// made in the split scope keeps the one it takes.
void split_without_block() {
    {
        Model m;
        auto b = small_buffer(m);
        const auto* const free = next_block();
        for (const std::size_t count : {std::size_t(3000), std::size_t(40000)}) {
            check(b.edit([&](Doc& d) {
                outgrow(d, m, count);
                check(b.raw().split() || count > 3000, "the scope did not split");
            }), "a scope without proxies");
            check(next_block() == free, "a split scope kept a control block");
#if !(defined(XBUFFER_PIN_QUARANTINE) && XBUFFER_PIN_QUARANTINE)
            // Nor does a send inside one.
            check(b.edit([&](Doc& d) {
                outgrow(d, m, 2 * count);
                load_and_compare(b.save_verified(), m, "wire in a scope without proxies");
            }), "a scope that sends");
            check(next_block() == free, "a send in a split scope kept a control block");
#endif
        }
        check(model_of(b.plain_root()) == m, "content after scopes without proxies");
    }
    Model m;
    auto b = small_buffer(m);
    const auto* const free = next_block();
    std::optional<decltype(b.root())> kept;
    check(b.edit([&](Doc& d) {
        outgrow(d, m, 3000);
        kept = b.root();
        d.tick = m.tick = 77;
    }), "a scope with a proxy");
    check(next_block() != free, "the proxy has no control block");
    kept->log().push_back(9);
    m.log.push_back(9);
    check(b.ok() && kept->tick().get() == 77 && model_of(b.plain_root()) == m, "a proxy made in a split scope");
}

// A split buffer leaves its object while no control block can be had: the
// scope goes along all the same, and its plain references stay good.
void moved_without_block() {
    for (const int way : {0, 1, 2}) {
        Model m;
        auto from = small_buffer(m);
        auto to = xo::XBuffer<Doc>::create(1024);
        std::optional<xo::XBuffer<Doc>> made;
        std::vector<xo::detail::XCtl*> held;
        const auto now = [&]() -> xo::XBuffer<Doc>& { return way == 0 ? *made : to; };
        (void)from.edit([&](Doc& d) {
            outgrow(d, m, 3000);
            g_no_blocks = true;
            while (auto* ctl = xo::detail::XCtlPool::acquire()) held.push_back(ctl);
            std::int64_t& first = d.log[0];
            if (way == 0) made.emplace(std::move(from));
            else if (way == 1) to = std::move(from);
            else to.raw().swap(from.raw());
            check(now().raw().split(), "the split goes with the content");
            first = m.log[0] = -7;
            outgrow(d, m, 500);
        });
        g_no_blocks = false;
        for (auto* ctl : held) xo::detail::XCtlPool::release(ctl);
        check(now().ok() && !now().raw().split() && model_of(now().plain_root()) == m,
              "content moved without a control block");
        load_and_compare(now().save_verified(), m, "wire moved without a control block");
    }
    // No block when the scope would split: the growth is refused.
    Model m;
    auto b = small_buffer(m);
    std::vector<xo::detail::XCtl*> held;
    g_no_blocks = true;
    while (auto* ctl = xo::detail::XCtlPool::acquire()) held.push_back(ctl);
    bool refused = false;
    (void)b.edit([&](Doc& d) {
#if XBUFFER_NO_EXCEPTIONS
        d.log.reserve(3000);
        refused = d.log.capacity() < 3000;
#else
        try {
            d.log.reserve(3000);
        } catch (const xo::XException& e) {
            refused = e.code() == xo::XErrc::out_of_storage;
        }
#endif
        check(!b.raw().split(), "split without a control block");
    });
    g_no_blocks = false;
    for (auto* ctl : held) xo::detail::XCtlPool::release(ctl);
    b.clear_error();
    check(refused && model_of(b.plain_root()) == m, "a split without a control block was not refused");
}

// The content replaced inside a scope, split or not: in the slot when that
// holds the new one, else refused with borrowed and nothing changed.
void replaced_content() {
    Model small_model, large_model;
    auto small = small_buffer(small_model);
    auto large = small_buffer(large_model);
    check(large.edit([&](Doc& d) { outgrow(d, large_model, 2500); }), "a larger source");
    // Its free blocks and spare length are no reason to refuse it.
    auto roomy = small.clone();
    check(roomy.raw().grow(300000), "a longer source");
    for (const bool split : {true, false}) {
        for (unsigned how = 0; how <= replacements; ++how) {
            Model m;
            auto b = small_buffer(m);
            check(b.edit([&](Doc& d) {
                if (split) outgrow(d, m, 3000);
                check(b.raw().split() == split, "split before it is replaced");
                if (how == replacements) {
                    (void)b.reset();
                } else {
                    const std::uint64_t epoch = b.raw().epoch();
                    check(replace(b, large, how) == xo::XErrc::borrowed, "content too large for the slot");
                    check(b.raw().split() == split && b.raw().epoch() == epoch && model_of(d) == m,
                          "a refused replacement changes nothing");
                    check(replace(b, how == 3 ? roomy : small, how) == xo::XErrc::ok, "a replacement in a scope");
                }
                check(!b.raw().split(), "replaced content is one piece");
                Doc& fresh = b.plain_root();
                Model now = model_of(fresh);
                check(now == (how == replacements ? Model{} : small_model), "the new content");
                outgrow(fresh, now, 5000);
                check(b.raw().split() && model_of(fresh) == now, "another split in one scope");
                m = now;
            }), "a scope whose content is replaced");
            check(model_of(b.plain_root()) == m, "content after a replacement");
            load_and_compare(b.save_verified(), m, "wire after a replacement");
        }
    }
    // Past the maximum it is capacity_exceeded, as outside a scope.
    auto b = xo::XBuffer<Doc>::create(1024, xo::maximum_capacity(8192));
    check(b.edit([&](Doc& d) {
        d.log.resize(400);
        check(b.raw().split(), "split under a small maximum");
        check(replace(b, large, 0) == xo::XErrc::capacity_exceeded, "content past the maximum");
    }), "a scope with a wire past the maximum");
    check(b.ok() && !b.raw().split(), "one piece after a rejected wire");
}

// The bytes a scope reads stay while it goes on writing, until the next read.
void bytes_in_scope() {
#if !(defined(XBUFFER_PIN_QUARANTINE) && XBUFFER_PIN_QUARANTINE)
    Model m;
    auto b = small_buffer(m);
    check(b.edit([&](Doc& d) {
        outgrow(d, m, 3000);
        const auto bytes = b.raw().bytes();
        const std::string before(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        const Model then = m;
        outgrow(d, m, 3000);
        check(std::memcmp(bytes.data(), before.data(), before.size()) == 0, "bytes() changed under a write");
        load_and_compare(before, then, "bytes()");
        check(model_of(d) == m, "content after bytes()");
    }), "bytes in a scope");
#endif
}

// The system refuses storage: at the split the operation fails and nothing
// changed; at the scope's end the content stays in the window, and grows, moves
// and splits again from there; for a read inside the scope only the read fails.
void refusals() {
    using xo::detail::VmOperation;
    const auto refuse = [] { xo::detail::fail_next_vm_operation(VmOperation::Reserve); };
#if !defined(XBUFFER_STRESS_SPLIT)  // (stress mode asks twice)
    {
        Model m;
        auto b = small_buffer(m);
        check(!b.edit([&](Doc& d) {
            refuse();
            d.log.reserve(3000);
        }), "a refused split fails its scope");
        xo::detail::clear_vm_failures();
        check(b.error() == xo::XErrc::borrowed, "a refused split records borrowed");
        b.clear_error();
        check(!b.raw().split() && model_of(b.plain_root()) == m, "content after a refused split");
        // The scope's end made the room: no window is needed the next time.
        const char* const at = b.raw().data();
        check(b.edit([&](Doc& d) {
            refuse();
            d.log.reserve(3000);
            xo::detail::clear_vm_failures();
            check(b.raw().data() == at && !b.raw().split(), "the next scope has the room");
        }) && b.plain_root().log.capacity() >= 3000 && model_of(b.plain_root()) == m, "the scope after a refused split");
        // The content moves to another buffer inside the scope that was
        // refused (a proxy: it does not throw): the room is made where the
        // content is.
        for (const int way : {0, 1, 2}) {
            auto from = small_buffer(m);
            auto to = xo::XBuffer<Doc>::create(1024);
            const std::size_t limit = to.raw().reservation_limit();
            std::optional<xo::XBuffer<Doc>> made;
            (void)from.edit([&](Doc&) {
                refuse();
                check(!from.root().log().reserve(3000), "a refused proxy operation in a scope");
                xo::detail::clear_vm_failures();
                if (way == 0) made.emplace(std::move(from));
                else if (way == 1) to = std::move(from);
                else to.raw().swap(from.raw());
            });
            auto& now = way == 0 ? *made : to;
            check(now.error() == xo::XErrc::borrowed, "the failure goes with the content");
            now.clear_error();
            check(now.raw().reservation_limit() > 3000 * 8 && model_of(now.plain_root()) == m,
                  "the room is made where the content went");
            check(way != 2 || from.raw().reservation_limit() == limit, "the other buffer stays as it was");
        }
    }
#endif
    for (const std::size_t count : {std::size_t(3000), std::size_t(60000), std::size_t(sizeof(void*) == 8 ? 700000 : 200000)}) {
        Model m;
        auto b = small_buffer(m);
        auto log = b.root().log();
        for (int round = 0; round < 3; ++round) {
            check(b.edit([&](Doc& d) {
                outgrow(d, m, count);
                if (round != 1) refuse();
            }), "a scope whose end finds no storage");
            xo::detail::clear_vm_failures();
            check(!b.raw().split() && model_of(b.plain_root()) == m, "content after a refused merge");
            load_and_compare(b.save_verified(), m, "wire after a refused merge");
            log.push_back(5);
            m.log.push_back(5);
            check(b.ok() && model_of(b.plain_root()) == m, "a proxy after a refused merge");
            auto copy = b.raw().clone();
            check(model_of(copy.root<Doc>()) == m, "a clone after a refused merge");
        }
    }
#if !(defined(XBUFFER_PIN_QUARANTINE) && XBUFFER_PIN_QUARANTINE)
    {
        Model m;
        auto b = small_buffer(m);
        check(b.edit([&](Doc& d) {
            outgrow(d, m, 3000);
            refuse();
            const auto wire = b.try_save_verified();
            check(!wire && wire.error().code == xo::XErrc::out_of_storage, "a save without storage for its image");
            refuse();
            check(b.raw().bytes().empty(), "bytes() without storage for its image");
            xo::detail::clear_vm_failures();
            check(b.ok() && model_of(d) == m, "a refused read changes nothing");
            load_and_compare(*b.try_save_verified(), m, "the next save");
        }), "a scope with refused reads");
    }
#endif
}

#if !XBUFFER_NO_EXCEPTIONS
// What a scope that throws had written stays, in one piece.
void exceptions() {
    for (int how = 0; how < 3; ++how) {
        Model m;
        auto b = small_buffer(m);
        if (how == 1) (void)b.root().tick().get();
        bool caught = false;
        try {
            check(!b.edit([&](Doc& d) {
                outgrow(d, m, 3000);
                check(b.raw().split(), "split before the throw");
                if (how == 2) throw xo::XException(xo::XErrc::invalid_argument, "from f");
                throw std::runtime_error("from f");
            }), "a scope that fails");
        } catch (const std::runtime_error&) {
            caught = true;
        }
        check(caught == (how != 2), "another exception leaves edit()");
        check((b.error() == xo::XErrc::invalid_argument) == (how == 2), "a library exception is recorded");
        b.clear_error();
        check(!b.raw().split() && model_of(b.plain_root()) == m, "content after a throw");
        load_and_compare(b.save_verified(), m, "wire after a throw");
    }
}
#endif

// `steps` scopes on buffers of 40 scopes each, one seed a buffer.
Counts random_scopes(int steps, std::uint64_t first) {
    Counts n;
    for (std::uint64_t seed = first; n.scopes < static_cast<std::uint64_t>(steps); ++seed) {
        g_seed = seed;
        Rng r(static_cast<std::uint32_t>(seed ^ (seed >> 32)));
        Model m;
        auto b = xo::XBuffer<Doc>::create(seed % 3 == 0 ? 256 : 4096);
        if (seed % 5 == 0) b.raw().set_growth_policy(xo::XGrowPolicy::Automatic);
        Stream copies, touches;
        touches.baseline = xo::XDeltaBaseline(xo::XDeltaRecord::touches);
        copies.touched_only = seed % 2 == 0;
        const bool deltas = seed % 2 == 0;
        for (int s = 0; s < 40; ++s) {
            const unsigned steps = 1 + r() % (s % 7 == 3 ? 200 : 12);
            const bool big = r() % 40 == 0;
            if (r() % 4 == 0) (void)b.root().tick().get();  // a counted scope
            bool split = false;
            const bool ok = b.edit([&](Doc& d) {
                m.tick = d.tick = static_cast<std::uint64_t>(s);
                const Doc* const at = &d;
                for (unsigned k = 0; k < steps; ++k) {
                    change(d, m, r, big);
                    split = split || b.raw().split();
                    if (r() % 30 == 0)
                        check(b.edit([&](Doc& inner) { change(inner, m, r, false); }), "a nested scope");
                    if (r() % 200 == 0) {
                        Model next;
                        auto from = small_buffer(next);
                        check(from.edit([&](Doc& other) {
                            for (unsigned i = r() % 40; i != 0; --i) change(other, next, r, false);
                        }), "a source");
                        const xo::XErrc done = replace(b, from, r() % replacements);
                        check(done == xo::XErrc::ok || done == xo::XErrc::borrowed, "a replacement in a random scope");
                        if (done == xo::XErrc::ok) m = next;
                        n.replaced += done == xo::XErrc::ok;
                        n.refused += done == xo::XErrc::borrowed;
                    }
                    if (r() % (b.raw().split() ? 12 : 60) == 0) {
                        n.reads += b.raw().split();
                        read_image(b, m, r);
#if !(defined(XBUFFER_PIN_QUARANTINE) && XBUFFER_PIN_QUARANTINE)
                        if (deltas && r() % 2 == 0) (r() % 2 == 0 ? copies : touches).send(b, d, m, "in a scope");
#endif
                    }
                }
                check(at == &b.plain_root(), "the root moved inside its scope");
                check(model_of(d) == m, "content in a scope");
            });
            ++n.scopes;
            n.splits += split;
            if (!ok) fail(std::string("a scope failed: ") + xo::to_string(b.error()));
            check(!b.raw().split(), "the buffer stayed split");
            check(model_of(b.plain_root()) == m, "content after a scope");
            const auto wire = b.save_verified();
            n.largest = (std::max)(n.largest, wire.size());
            load_and_compare(wire, m, "save_verified after a scope");
            if (deltas) {
                copies.send(b, b.plain_root(), m, "after a scope");
                touches.send(b, b.plain_root(), m, "after a scope");
            }
            // The smallest storage again, so that a later scope outgrows it.
            if (r() % 4 == 0) b = xo::XBuffer<Doc>::load(b.save_compact());
        }
    }
    return n;
}
} // namespace

// test_scope_split [scopes] [first seed]
int main(int argc, char** argv) {
    const int steps = argc > 1 ? std::atoi(argv[1]) : 4800;
    const std::uint64_t first = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1;
    sizes();
    unnamed_root();
    maximum();
    last_block();
    proxies();
    proxy_touches(steps / 8);
    content_moves();
    split_without_block();
    moved_without_block();
    replaced_content();
    bytes_in_scope();
    refusals();
    refused_then_done();
#if !XBUFFER_NO_EXCEPTIONS
    exceptions();
#endif
    const Counts n = random_scopes(steps, first);
    std::cout << n.scopes << " scopes, " << n.splits << " split, " << n.reads << " reads inside one, " << n.replaced
              << " contents replaced and " << n.refused << " refused, largest image " << n.largest << "\n";
    g_seed = 0;
    check(steps < 4800 || n.splits > std::uint64_t(steps) / 10, "too few scopes split");
    std::cout << "test_scope_split OK\n";
    return 0;
}
