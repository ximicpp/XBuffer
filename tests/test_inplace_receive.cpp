// XReceiver::prepare() / commit(): a receive written into the buffer's own
// storage, against reload() of the same bytes.
//
//   1. equal: for every kind of storage, wire form and check, with room asked
//      for the wire or for more: the same verdict and content as reload, also
//      after further edits; nothing nonzero is left past the content.
//   2. broken: corrupted and cut wires get reload's verdict and code.
//   3. short: 0 to 64 bytes, with and without storage in the destination.
//   4. limits: past the maximum, and injected storage failures: the
//      destination ends as a failed reload leaves it.
//   5. misuse: commit() without a prepare() of that many bytes is refused
//      and changes nothing.
//   6. between: every entry of a buffer that is waiting for its bytes, with
//      garbage in the storage: none reads it, and the buffer works again.
//   7. residue: bytes a peer sent that never became content do not come back
//      in a later message.
//   8. scopes: prepare() inside edit() and read() is refused.
// The same with and without exceptions, with the hardening switches (a scrubbing
// reset keeps no dirty mark), with every check forced full and with the
// client uplink unchecked (tests/CMakeLists.txt).
#if !defined(XBUFFER_FORCE_FULL_CHECK)
#define XBUFFER_FORCE_FULL_CHECK 0
#endif
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xo = xbuffer;

namespace ipr {
struct Item {
    std::uint32_t id{};
    xo::XString name;
    xo::XVector<std::int32_t> values;
};
struct Unit {
    std::uint64_t id{};
    std::int32_t x{};
    std::int32_t y{};
    xo::XVector<Item> items;
    xo::XMap<std::uint32_t, Item> by_id;
    xo::XString note;
};
struct Other {
    std::uint32_t x{};
    std::uint32_t y{};
};
} // namespace ipr
XBUFFER_RECORD(ipr::Item, id, name, values)
XBUFFER_RECORD(ipr::Unit, id, x, y, items, by_id, note)
XBUFFER_REGISTER_SCHEMA_NAME(ipr::Unit, "test.inplace_receive.Unit")
XBUFFER_RECORD(ipr::Other, x, y)
XBUFFER_REGISTER_SCHEMA_NAME(ipr::Other, "test.inplace_receive.Other")

namespace {
using ipr::Unit;
using xo::XCheck;
using xo::XErrc;
using xo::XGrowPolicy;
using xo::XLink;
using xo::XWireEmission;
using Buffer = xo::XBuffer<Unit>;
using Peer = xo::XReceiver<XLink::server_peer>;
using Uplink = xo::XReceiver<XLink::from_client>;

[[noreturn]] void fail(const std::string& message) {
    std::fprintf(stderr, "test_inplace_receive FAILED: %s\n", message.c_str());
    std::exit(1);
}
void need(bool ok, const std::string& what) {
    if (!ok) fail(what);
}

struct Store {
    const char* name;
    xo::MaximumCapacity cap;
};
std::vector<Store> stores() {
    return {
        {"pinned slot", xo::maximum_capacity(16320).with_growth(XGrowPolicy::Automatic)},
        {"explicit slot", xo::maximum_capacity(16320)},
        {"movable slot", xo::maximum_capacity(1u << 20)},
        {"VM, automatic", xo::maximum_capacity(1u << 20).with_growth(XGrowPolicy::Automatic)},
        {"VM, pinned", xo::maximum_capacity(1u << 20).with_storage(xo::XStorage::Pinned)},
        {"relocating", xo::relocating(1u << 21)},
    };
}

// Random edits through proxies: false when the buffer had no room for one.
bool mutate(Buffer& b, std::mt19937& r, int count) {
    auto u = b.root();
    for (int k = 0; k < count; ++k) {
        if (b.raw().make_room(4096) != XErrc::ok) return false;
        const std::uint32_t items = u.items().size();
        switch (r() % 9) {
            case 0: u.x() += 1; break;
            case 1: {
                auto item = u.items().emplace_back();
                item.id() = static_cast<std::uint32_t>(r() % 1000);
                item.name() = std::string(r() % 60, 'a');
                item.values().resize(r() % 40);
                break;
            }
            case 2: if (items != 0) u.items().erase(r() % items); break;
            case 3: {
                const std::uint32_t key = r() % 32;
                u.by_id().try_emplace(key);
                auto item = u.by_id().find(key);
                const std::uint32_t id = r() % 1000, size = r() % 60;
                if (item) {
                    item.id() = id;
                    item.values().resize(size);
                }
                break;
            }
            case 4: u.by_id().erase(r() % 32); break;
            case 5: u.note() = std::string(r() % 900, 'n'); break;
            case 6: if (items != 0) u.items()[r() % items].values().resize(r() % 200); break;
            case 7: if (r() % 12 == 0) u.items().clear(); break;
            default: if (items != 0) u.items()[0].values().pop_back(); break;
        }
    }
    return b.ok();
}

// A big-endian host sends every image dense.
constexpr bool kSendsExtents = std::endian::native == std::endian::little;
bool has_extents(const std::string& wire) {
    std::uint32_t count = 0;
    std::memcpy(&count, wire.data() + 28, sizeof(count));
    return count != 0;
}
std::string dense(Buffer& b) {
    auto out = b.try_save_verified({.emission = XWireEmission::dense});
    need(bool(out), "fixture: a dense save failed");
    return *out;
}
std::string compact(Buffer& b) {
    auto out = b.try_save_compact();
    need(bool(out), "fixture: save_compact failed");
    return *out;
}
// Every logical byte past the content reads zero, as after a reload.
void need_clean_tail(Buffer& b, const std::string& what) {
    const char* const p = b.raw().data();
    for (std::size_t i = b.raw().arena()->used_end; i < b.get_size(); ++i)
        need(p[i] == 0, what + ": a nonzero byte past the content");
}

// Trusted links raise a maximum the sender outgrew, unless the check is full.
constexpr bool kRaises =
    xo::default_mutable_check<XLink::server_peer> == XCheck::admit && !xo::detail::force_full_check;

// prepare() of `room` bytes, the wire written in two parts, garbage after
// it, commit().
template <XCheck C, XLink L>
xo::XStatus receive(xo::XReceiver<L>& rx, Buffer& dst, const std::string& wire, std::size_t room) {
    auto space = rx.template prepare<C>(dst, room);
    if (!space) return space.error();
    need(space->size() == room, "prepare() gave another size than asked for");
    need(reinterpret_cast<std::uintptr_t>(space->data()) % 8 == 0, "the prepared bytes are not aligned to 8");
    need(!dst.has_root() && dst.get_size() == 0, "a prepared buffer has a root or a length");
    std::memset(space->data(), 0xab, room);
    const std::size_t half = wire.size() / 2;
    std::memcpy(space->data(), wire.data(), half);
    std::memcpy(space->data() + half, wire.data() + half, wire.size() - half);
    return rx.template commit<C>(dst, wire.size());
}

template <XCheck C, XLink L>
void same_as_reload(xo::XReceiver<L>& rx, Buffer& in_place, Buffer& reloaded, const std::string& wire,
                    std::size_t extra, const std::string& what) {
    // Here every maximum stays as it was; raises() is about the others.
    if (kRaises && C == XCheck::admit && wire.size() + extra > rx.maximum_capacity().value) extra = 0;
    auto stale = in_place.root();
    const auto epoch = in_place.raw().epoch();
    const xo::XStatus a = receive<C>(rx, in_place, wire, wire.size() + extra);
    const xo::XStatus b = rx.template reload<XCheck::full>(reloaded, wire);
    if (!a && extra != 0 && a.error().code == XErrc::capacity_exceeded) return;  // room asked past the maximum
    need(bool(a) && bool(b), what + ": refused");
    need(!stale.valid() && in_place.raw().epoch() != epoch, what + ": old references still count as valid");
    need(in_place.has_root() && in_place.ok(), what + ": no root after commit()");
    need(dense(in_place) == dense(reloaded), what + ": the content differs from reload's");
    need(in_place.get_size() == reloaded.get_size(), what + ": the length differs from reload's");
    need_clean_tail(in_place, what);
}

void equal() {
    std::mt19937 r(11);
    std::size_t received = 0, sparse = 0;
    for (const auto& store : stores()) {
        Peer rx(store.cap);
        Uplink up(store.cap);
        for (int round = 0; round < 24; ++round) {
            auto src = Buffer::create(1024, store.cap);
            Buffer in_place, reloaded;  // without storage in a third of the rounds
            if (round % 3 != 0) in_place = Buffer::create(round % 3 == 1 ? 1024 : 16000, store.cap);
            for (int step = 0; step < 24; ++step) {
                if (!mutate(src, r, round % 5 == 0 ? 40 : 6)) src.clear_error();
                // A large block that comes and goes leaves the free runs an
                // extent table skips.
                if (round % 4 == 0 && store.cap.value > 16320) {
                    if (step % 2) src.root().by_id().erase(100);
                    else if (src.root().by_id().try_emplace(100)) src.root().by_id().find(100).values().resize(3000);
                    if (!src.ok()) src.clear_error();
                }
                const auto emission = std::array{XWireEmission::automatic, XWireEmission::free_runs,
                                                 XWireEmission::dense}[r() % 3];
                const auto saved = src.try_save_verified({.emission = emission});
                need(bool(saved), "fixture: a save failed");
                const std::string& wire = *saved;
                const std::string what = std::string(store.name) + ", round " + std::to_string(round) + "." +
                                         std::to_string(step);
                const std::size_t extra = std::array<std::size_t, 4>{0, 8, 256, 5000}[r() % 4];
                switch (r() % 3) {
                    case 0: same_as_reload<xo::default_mutable_check<XLink::server_peer>>(rx, in_place, reloaded, wire, extra, what + ", admit"); break;
                    case 1: same_as_reload<XCheck::full>(rx, in_place, reloaded, wire, extra, what + ", full"); break;
                    default: same_as_reload<xo::default_mutable_check<XLink::from_client>>(up, in_place, reloaded, wire, extra, what + ", uplink"); break;
                }
                if (!in_place.has_root()) continue;
                ++received;
                sparse += has_extents(wire);
                // Edited on, both the same way.
                const auto seed = r();
                std::mt19937 ra(seed), rb(seed);
                const bool ea = mutate(in_place, ra, 5), eb = mutate(reloaded, rb, 5);
                need(ea == eb, what + ": one of two equal buffers could be edited");
                if (ea) {
                    need(compact(in_place) == compact(reloaded), what + ": the content differs after the same edits");
                    need_clean_tail(in_place, what + ", edited");
                    const auto again = in_place.try_save_verified();
                    need(bool(again) && bool(Buffer::try_load(*again, store.cap)), what + ": an edited buffer sends a bad wire");
                } else {
                    in_place.clear_error();
                    reloaded.clear_error();
                }
            }
        }
    }
    need(received > 2000 && (sparse > 50 || !kSendsExtents), "too few receives (" + std::to_string(received) + ") or wires with an extent table (" +
                                             std::to_string(sparse) + ")");
}

struct Pair {
    Buffer in_place, reloaded;
};

void broken() {
    std::mt19937 r(12);
    std::size_t rejected = 0, accepted = 0;
    const auto cap = xo::maximum_capacity(1u << 20);
    Peer rx(cap);
    Uplink up(cap);
    auto src = Buffer::create(1024, cap.with_growth(XGrowPolicy::Automatic));
    // A small wire, one above the size the fast path verifies, and one with
    // an extent table.
    std::vector<std::string> wires;
    need(mutate(src, r, 60), "fixture");
    wires.push_back(dense(src));
    need(src.edit([](Unit& u) { u.items.resize(40); for (auto& i : u.items) i.values.resize(1000); }, 400000), "fixture");
    wires.push_back(dense(src));
    need(src.edit([](Unit& u) { u.items.resize(3); }), "fixture");
    wires.push_back(*src.try_save_verified({.emission = XWireEmission::free_runs}));
    need(has_extents(wires.back()) == kSendsExtents, "fixture: no extent table");
    auto other = xo::XBuffer<ipr::Other>::create(256);
    wires.push_back(*other.try_save_verified());

    Pair full{Buffer::create(1024, cap), Buffer::create(1024, cap)};
    Pair admit{Buffer::create(1024, cap), Buffer::create(1024, cap)};
    for (int i = 0; i < 24000; ++i) {
        std::string w = wires[i % 16 == 1 ? 1 : i % 16 == 2 ? 3 : i % 3 == 0 ? 2 : 0];
        if (r() % 10 == 0) w.resize(r() % (w.size() + 1));
        if (r() % 40 == 0) w += std::string(8 * (r() % 4), '\0');
        // The words an admit check reads, for the admit pair; any byte for full.
        std::string h = w;
        for (std::size_t k = 0, flips = 1 + r() % 3; k < flips && !w.empty(); ++k) {
            w[r() % 3 ? r() % std::min<std::size_t>(w.size(), 48) : r() % w.size()] = static_cast<char>(r());
            h[r() % std::min<std::size_t>(h.size(), 32)] ^= static_cast<char>(r() % 4 == 0 ? r() : 0);
        }
        const std::size_t extra = r() % 4 == 0 ? r() % 100 : 0;
        const auto a = receive<xo::default_mutable_check<XLink::from_client>>(up, full.in_place, w, w.size() + extra);
        const auto b = up.reload(full.reloaded, w);
        const std::string what = "broken wire " + std::to_string(i) + " of " + std::to_string(w.size()) + " bytes";
        if (xo::default_mutable_check<XLink::from_client> == XCheck::full) {
            need(bool(a) == bool(b), what + ": another verdict than reload's");
            if (a) {
                ++accepted;
                need(compact(full.in_place) == compact(full.reloaded), what + ": another content than reload's");
            } else {
                ++rejected;
                need(a.error().code == b.error().code, what + ": " + xo::to_string(a.error().code) + ", reload " +
                                                           xo::to_string(b.error().code));
                need(!full.in_place.has_root() && full.in_place.get_size() == full.reloaded.get_size(),
                     what + ": the buffer is not as a failed reload leaves it");
            }
        }
        const auto c = receive<xo::default_mutable_check<XLink::server_peer>>(rx, admit.in_place, h, h.size() + extra);
        const auto d = rx.reload(admit.reloaded, h);
        // A trusted link reserves the size the header names, broken here to as
        // much as 2 GiB: a 32-bit host may have addresses for one buffer only.
        const auto no_addresses = [](const auto& status) {
            return sizeof(void*) == 4 && !status && status.error().code == XErrc::out_of_storage;
        };
        if (no_addresses(c) != no_addresses(d)) {
            need(admit.in_place.has_root() == bool(c) && admit.reloaded.has_root() == bool(d),
                 what + ": admit, a buffer without addresses is not empty");
            continue;
        }
        need(bool(c) == bool(d), what + ": admit, another verdict than reload's");
        if (c) continue;
        need(c.error().code == d.error().code, what + ": admit, another code than reload's");
        need(!admit.in_place.has_root() && admit.in_place.get_size() == admit.reloaded.get_size(),
             what + ": admit, the buffer is not as a failed reload leaves it");
    }
    need(xo::default_mutable_check<XLink::from_client> != XCheck::full || (rejected > 5000 && accepted > 100),
         "too few rejected or accepted wires");
}

void short_wires() {
    auto src = Buffer::create(1024);
    src.root().note() = "short";
    const std::string good = *src.try_save_verified({.emission = XWireEmission::dense});
    for (const auto& store : stores()) {
        Peer rx(store.cap);
        for (std::size_t n = 0; n <= 64; ++n) {
            for (const bool with_storage : {false, true}) {
                const std::string what = std::string(store.name) + ", " + std::to_string(n) + " bytes" +
                                         (with_storage ? "" : ", no storage");
                Pair p;
                if (with_storage) p = {Buffer::create(1024, store.cap), Buffer::create(1024, store.cap)};
                const std::string wire = good.substr(0, n);
                const auto a = receive<XCheck::full>(rx, p.in_place, wire, n);
                const auto b = rx.reload<XCheck::full>(p.reloaded, wire);
                need(!a && !b && a.error().code == b.error().code, what + ": another verdict than reload's");
                need(!p.in_place.has_root(), what + ": a root");
                // It is a buffer to receive into again, either way.
                need(bool(receive<XCheck::full>(rx, p.in_place, good, good.size())) && dense(p.in_place) == good,
                     what + ": the next receive");
                p.in_place = Buffer{};
                need(bool(rx.prepare(p.in_place, n)) && bool(rx.reload(p.in_place, good)) && dense(p.in_place) == good,
                     what + ": a reload after an abandoned prepare()");
            }
        }
    }
}

void limits() {
    auto src = Buffer::create(1024, xo::maximum_capacity(1u << 20).with_growth(XGrowPolicy::Automatic));
    std::mt19937 r(13);
    need(mutate(src, r, 200), "fixture");
    const std::string wire = dense(src);
    const std::size_t small = xo::XUntypedBuffer::DEFAULT_MAXIMUM_CAPACITY < 4096 ? 1024 : 4096;
    need(wire.size() > small, "fixture: the wire fits the small maximum");

    // A destination keeps its own maximum (raises() is about the admit check).
    Peer rx(xo::maximum_capacity(1u << 20));
    auto dst = Buffer::create(1024, xo::maximum_capacity(small));
    dst.root().x() = 5;
    auto refused = rx.prepare<XCheck::full>(dst, wire.size());
    need(!refused && refused.error().code == XErrc::capacity_exceeded, "past the destination's maximum");
    need(!dst.has_root() && dst.get_size() == 40, "past the maximum: the buffer is not empty");
    need(!rx.commit(dst, 0), "commit() after a failed prepare()");
    dst.reset().x() = 6;
    need(dst.ok() && dst.root().x() == 6, "reset() after a failed prepare()");
    for (const std::uint64_t absurd : {(std::uint64_t(1) << 32) + 64, std::uint64_t(1) << 40, std::uint64_t(1) << 31,
                                       std::uint64_t(static_cast<std::size_t>(-1))})
        if (absurd <= static_cast<std::size_t>(-1))
            need(!rx.prepare(dst, static_cast<std::size_t>(absurd)), "prepared " + std::to_string(absurd) + " bytes");

    // Without storage: the receiver's maximum; refused, none is kept.
    Peer tight(xo::maximum_capacity(small));
    auto bare = Buffer{};
    refused = tight.prepare<XCheck::full>(bare, wire.size());
    need(!refused && refused.error().code == XErrc::capacity_exceeded, "past the receiver's maximum");
    need(bare.raw().data() == nullptr, "a refused destination got storage");
    need(!tight.commit(bare, 0) && !tight.commit(bare, 40), "commit() without storage");
    need(bool(rx.prepare(bare, wire.size())) && bare.maximum_capacity() == rx.maximum_capacity().value,
         "storage with the receiver's capacity");

    // Injected storage failures, in place and with growth, and without
    // storage: out_of_storage as from reload, and the same state.
    using xo::detail::VmOperation;
    for (const auto& store : stores()) {
        for (const auto operation : {VmOperation::Reserve, VmOperation::Enable, VmOperation::Prepare}) {
            for (const std::size_t start : {std::size_t(0), std::size_t(256), std::size_t(12000)}) {
                Peer any(store.cap);
                Pair p;
                if (start != 0) p = {Buffer::create(start, store.cap), Buffer::create(start, store.cap)};
                const std::string what = std::string(store.name) + ", injected failure " +
                                         std::to_string(int(operation)) + ", start " + std::to_string(start);
                std::string w = wire;
                if (w.size() > store.cap.value) {
                    auto less = Buffer::create(1024);
                    w = dense(less);
                }
                xo::detail::fail_next_vm_operation(operation);
                const auto space = any.prepare(p.in_place, w.size());
                xo::detail::clear_vm_failures();
                xo::detail::fail_next_vm_operation(operation);
                const auto status = any.reload(p.reloaded, w);
                xo::detail::clear_vm_failures();
                need(bool(space) == bool(status), what + ": another verdict than reload's");
                if (!space) {
                    need(space.error().code == status.error().code, what + ": another code than reload's");
                    need(p.in_place.get_size() == p.reloaded.get_size() &&
                             (p.in_place.raw().data() == nullptr) == (p.reloaded.raw().data() == nullptr),
                         what + ": another state than reload's");
                }
                need(bool(receive<XCheck::full>(any, p.in_place, w, w.size())), what + ": the next receive");
            }
        }
    }
}

// A trusted receiver takes what its sender sent, in place too: the maximum it
// outgrew is raised as reload() raises it, by prepare() for the wire's length
// and by commit() for a wire with an extent table, whose image is larger. The
// full check keeps every maximum.
void raises() {
    if constexpr (kRaises) {
        const auto large = xo::maximum_capacity(1u << 20).with_growth(XGrowPolicy::Automatic);
        auto src = Buffer::create(1024, large);
        std::mt19937 r(14);
        need(mutate(src, r, 200), "fixture");
        const std::string whole = dense(src);
        need(bool(src.root().by_id().try_emplace(100)), "fixture");
        need(src.root().by_id().find(100).values().resize(20000), "fixture");
        need(src.root().by_id().try_emplace(101) && src.root().by_id().erase(100), "fixture");
        const std::string sparse = *src.try_save_verified({.emission = XWireEmission::free_runs});
        need(has_extents(sparse) == kSendsExtents, "fixture: no extent table");
        const std::size_t image = src.raw().arena()->used_end;
        struct Case {
            const char* name;
            const std::string& wire;
            std::size_t maximum;
        };
        for (const Case& c : {Case{"a wire above the maximum", whole, whole.size() - 8},
                              Case{"a sparse wire below it", sparse, sparse.size()}}) {
            if (c.maximum >= (&c.wire == &whole ? whole.size() : image)) continue;  // (sent dense: big-endian)
            for (const bool with_storage : {true, false}) {
                const std::string what = std::string(c.name) + (with_storage ? "" : ", no storage");
                const auto cap = xo::maximum_capacity(c.maximum);
                Peer rx(cap);
                Pair p;
                if (with_storage) p = {Buffer::create(1024, cap), Buffer::create(1024, cap)};
                need(!receive<XCheck::full>(rx, p.in_place, c.wire, c.wire.size()) &&
                         !rx.reload<XCheck::full>(p.reloaded, c.wire),
                     what + ": taken with the full check");
                need(!with_storage || p.in_place.maximum_capacity() == cap.value, what + ": the full check raised the maximum");
                for (int round = 0; round < 2; ++round) {
                    need(bool(receive<XCheck::admit>(rx, p.in_place, c.wire, c.wire.size())), what + ": refused");
                    need(bool(rx.reload(p.reloaded, c.wire)), what + ": refused by reload()");
                    need(dense(p.in_place) == dense(p.reloaded), what + ": the content differs from reload's");
                    need(p.in_place.maximum_capacity() == p.reloaded.maximum_capacity() &&
                             p.in_place.maximum_capacity() > c.maximum,
                         what + ": another maximum than reload's");
                }
                // A failure after the raise: commit() puts back what it raised.
                std::string bad = c.wire;
                bad[bad.size() / 2] = '\x7f';
                bad.resize(bad.size() - 8);
                Pair q = {Buffer::create(1024, cap), Buffer::create(1024, cap)};
                const auto a = receive<XCheck::admit>(rx, q.in_place, bad, bad.size());
                const auto b = rx.reload(q.reloaded, bad);
                need(!a && !b && a.error().code == b.error().code, what + ", cut short: another verdict than reload's");
                need(q.in_place.maximum_capacity() == cap.value && q.reloaded.maximum_capacity() == cap.value,
                     what + ", cut short: the maximum stayed raised");
            }
        }
    }
}

void misuse() {
    auto src = Buffer::create(1024);
    src.root().note() = std::string(200, 'm').c_str();
    const std::string good = dense(src);
    for (const auto& store : stores()) {
        Peer rx(store.cap);
        const std::string name = store.name;
        auto fresh = [&] {
            auto b = Buffer::create(4096, store.cap);
            b.root().x() = 77;
            return b;
        };
        // Refused, and the buffer as it was.
        auto refuse = [&](Buffer& b, std::size_t n, const std::string& what) {
            const std::string before = b.has_root() ? dense(b) : std::string();
            const auto epoch = b.raw().epoch();
            const auto size = b.get_size();
            for (int tier = 0; tier < 2; ++tier) {
                const auto status = tier == 0 ? rx.commit(b, n) : rx.commit<XCheck::full>(b, n);
                need(!status && status.error().code == XErrc::invalid_state, name + ", " + what + ": not invalid_state");
            }
            need(b.raw().epoch() == epoch && b.get_size() == size && (b.has_root() ? dense(b) : std::string()) == before,
                 name + ", " + what + ": the refused commit() changed the buffer");
        };
        auto b = fresh();
        refuse(b, 0, "commit(0) without prepare()");
        refuse(b, good.size(), "commit() without prepare()");
        Buffer none;
        refuse(none, 0, "commit(0) without storage");
        refuse(none, 100, "commit() without storage");

        // More bytes than prepared: refused, the receive stays open.
        auto space = rx.prepare(b, good.size());
        need(bool(space), name + ": prepare()");
        std::memcpy(space->data(), good.data(), good.size());
        refuse(b, good.size() + 1, "more than prepared");
        need(bool(rx.commit(b, good.size())) && dense(b) == good, name + ": commit() after a refused one");
        refuse(b, good.size(), "a second commit()");

        // Ended by what gives the buffer a content again.
        const auto ended = [&](auto&& act, const std::string& what) {
            auto c = fresh();
            need(bool(rx.prepare(c, 3000)), name + ": prepare()");
            act(c);
            refuse(c, 40, "after " + what);
        };
        ended([](Buffer& c) { c.reset(); }, "reset()");
        ended([&](Buffer& c) { need(bool(rx.reload(c, good)), "reload()"); }, "reload()");
        ended([&](Buffer& c) { need(!rx.reload(c, good.substr(0, 60)), "a failed reload()"); }, "a failed reload()");
        ended([&](Buffer& c) { need(bool(src.try_clone_into(c)), "clone_into()"); }, "clone_into()");
        ended([&](Buffer& c) { need(!rx.commit(c, 3000), "a failed commit()"); }, "a failed commit()");
        ended([&](Buffer& c) { c = Buffer::create(4096, store.cap); }, "an assignment");
    }
}

// read() and plain_root() have no way to report: they throw, or stop a
// program without exceptions.
void need_no_plain_access([[maybe_unused]] Buffer& b, [[maybe_unused]] const std::string& what) {
#if !XBUFFER_NO_EXCEPTIONS
    int refused = 0;
    try { b.read([](const Unit&) { fail("read() ran on received bytes"); }); } catch (const xo::XException& e) { refused += e.code() == XErrc::no_root; }
    try { (void)b.plain_root(); } catch (const xo::XException& e) { refused += e.code() == XErrc::no_root; }
    need(refused == 2, what + ": read() or plain_root() on received bytes");
#endif
}

void between() {
    std::mt19937 r(14);
    auto src = Buffer::create(1024, xo::maximum_capacity(1u << 20).with_growth(XGrowPolicy::Automatic));
    need(mutate(src, r, 12), "fixture");
    const std::string good = dense(src);
    xo::XDeltaBaseline sender;
    const std::string key = *src.try_save_delta(sender);
    for (const auto& store : stores()) {
        Peer rx(store.cap);
        for (int act = 0; act < 26; ++act) {
            for (int round = 0; round < 6; ++round) {
                auto b = Buffer::create(1024, store.cap);
                if (!mutate(b, r, 6)) b.clear_error();
                const std::size_t room = std::min<std::size_t>(2048 + 8 * (r() % 1500), 14000);
                auto space = rx.prepare(b, room);
                need(bool(space), std::string(store.name) + ": prepare()");
                // Garbage, or the header of an image that claims all of it, so
                // that whoever trusts the bytes walks out of the storage.
                for (auto& c : *space) c = std::byte(r());
                if (round % 2) {
                    std::memcpy(space->data(), good.data(), 40);
                    const std::uint32_t claims[2] = {0x7ffffff8u, 0u};
                    std::memcpy(space->data() + 24, claims, sizeof(claims));
                }
                const std::string what = std::string(store.name) + ", action " + std::to_string(act);
                need(!b.has_root() && !b.raw().has_root<ipr::Other>() && b.raw().arena() == nullptr, what + ": a root");
                const char* const at = b.raw().data();
                bool open = true;  // commit() of the garbage is a rejected wire, not invalid_state
                switch (act) {
                    case 0: need(!b.grow(1 + r() % 9000) && b.get_size() == 0, what); break;
                    case 1: b.raw().shrink_to_fit(); break;
                    case 2: need(!b.edit([](Unit&) { fail("edit() ran on received bytes"); }), what); break;
                    case 3: need_no_plain_access(b, what); break;
                    case 4: need(!b.try_save_verified(), what); break;
                    case 5: need(!b.try_save_compact(), what); break;
                    case 6: need(!b.try_clone(), what); break;
                    case 7: { auto to = Buffer::create(1024, store.cap); need(!b.try_clone_into(to) && !to.has_root(), what); break; }
                    case 8: need(bool(src.try_clone_into(b)) && compact(b) == compact(src), what); open = false; break;
                    case 9: { Buffer moved = std::move(b); need(!moved.has_root(), what); b = std::move(moved); break; }
                    case 10: { Buffer to = Buffer::create(1024, store.cap); swap(b, to); need(to.get_size() == 0 && b.has_root(), what); swap(b, to); break; }
                    case 11: b.reset(); need(b.has_root() && b.ok(), what); open = false; break;
                    case 12: need(bool(rx.reload(b, good)) && dense(b) == good, what); open = false; break;
                    case 13: { xo::XDeltaBaseline base; need(!b.try_save_delta(base), what); break; }
                    case 14: { xo::XDeltaCursor cursor; need(bool(rx.apply_delta(b, key, cursor)) && compact(b) == compact(src), what); open = false; break; }
                    case 15: { xo::XDeltaCursor cursor; need(!rx.apply_delta(b, key.substr(0, key.size() - 8 * (r() % 6)  - 1), cursor) && !b.has_root(), what); open = b.get_size() == 0; break; }
                    case 16: { auto root = b.root(); need(!root.valid(), what); root.x() = 4; break; }
                    case 17: (void)b.relayout(); need(!b.relayout_advised(), what); break;
                    case 18: (void)b.reclaim_tail_pages(); open = b.accessible_bytes() >= 496; break;
                    case 19: b.prefault(); b.prefetch_for_update(); break;
                    case 20: b.set_growth_policy(XGrowPolicy::Automatic); open = b.raw().data() == at; break;
                    case 21: (void)b.raw().get_free_memory(); (void)b.raw().free_region_count(); (void)b.raw().stats(); break;
                    case 22: b.stop_delta_tracking(); b.raw().touch(space->data(), 8); break;
                    case 23: need(b.raw().reserve_in_place(100) == XErrc::invalid_state && b.raw().make_room(100) == XErrc::invalid_state, what); break;
                    case 24: { need(bool(rx.prepare(b, 500)), what); need(!rx.commit(b, 501), what); break; }
                    default: break;  // dropped as it is
                }
                if (act == 25) continue;
                // Whatever it was, the bytes are not content: a commit() is
                // refused, and the buffer takes the next message.
                if (open) {
                    const auto status = rx.commit<XCheck::full>(b, 496);
                    need(!status && status.error().code != XErrc::invalid_state, what + ": the receive was closed");
                    need(!b.has_root() && b.get_size() == 40, what + ": not as a failed reload leaves it");
                } else {
                    const auto status = rx.commit(b, 496);
                    need(!status && status.error().code == XErrc::invalid_state, what + ": the receive is still open");
                }
                b.clear_error();
                if (r() % 2) {
                    need(bool(receive<XCheck::full>(rx, b, good, good.size())), what + ": the next receive");
                } else {
                    need(bool(rx.reload(b, good)), what + ": the next reload");
                }
                need(b.ok() && dense(b) == good, what + ": the next message's content");
                need_clean_tail(b, what);
            }
        }
    }
}

// The object may move between the calls: storage and receive move with it.
void moved_destination() {
    auto src = Buffer::create(1024);
    src.root().note() = std::string(300, 'v').c_str();
    const std::string good = dense(src);
    for (const auto& store : stores()) {
        Peer rx(store.cap);
        auto b = Buffer::create(4096, store.cap);
        auto space = rx.prepare(b, good.size() + 100);
        need(bool(space), "prepare()");
        std::vector<Buffer> list;
        list.push_back(std::move(b));
        need(!rx.commit(b, good.size()), std::string(store.name) + ": commit() on the moved-from buffer");
        std::memcpy(space->data(), good.data(), good.size());
        Buffer last;
        swap(last, list[0]);
        need(bool(rx.commit(last, good.size())) && dense(last) == good, std::string(store.name) + ": a moved receive");
    }
}

// A failure recorded between the calls (a proxy of the waiting buffer) is
// the old content's: commit() ends it as reload() does.
void recorded_failure_ends() {
    auto src = Buffer::create(1024);
    const std::string good = dense(src);
    Peer rx(xo::maximum_capacity(1u << 20));
    auto b = Buffer::create(4096);
    auto space = rx.prepare(b, good.size());
    need(!b.edit([](Unit&) {}), "edit() of a waiting buffer");
    need(!b.ok(), "edit() of a waiting buffer recorded nothing");
    std::memcpy(space->data(), good.data(), good.size());
    need(bool(rx.commit(b, good.size())) && b.ok() && bool(b.try_save_verified()), "commit() kept an old failure");
}

bool holds_residue(std::string_view s) { return s.find(std::string(8, '\xab')) != std::string_view::npos; }

void residue() {
    auto tiny = Buffer::create(1024);
    tiny.root().x() = 1;
    const std::string good = dense(tiny);
    for (const auto& store : stores()) {
        Peer rx(store.cap);
        for (int end = 0; end < 5; ++end) {
            for (const std::size_t start : {std::size_t(1024), std::size_t(9000)}) {
                const std::string what = std::string(store.name) + ", residue " + std::to_string(end);
                auto b = Buffer::create(start, store.cap);
                auto space = rx.prepare(b, 6000);
                need(bool(space), what + ": prepare()");
                std::memset(space->data(), 0xab, 6000);
                switch (end) {
                    case 0: b.reset(); break;
                    case 1: std::memcpy(space->data(), good.data(), good.size()); need(bool(rx.commit(b, good.size())), what); break;
                    case 2: need(!rx.commit(b, 6000), what); b.reset(); break;
                    case 3: need(bool(rx.reload(b, good)), what); break;
                    default: need(bool(tiny.try_clone_into(b)), what); break;
                }
                need(b.has_root() && !holds_residue({b.raw().data(), b.get_size()}), what + ": in the buffer");
                // Blocks with bytes nobody writes: spare capacity and padding.
                need(b.grow(9000), what + ": grow()");
                need(b.edit([](Unit& u) {
                    u.note.reserve(900);
                    u.note = "n";
                    u.items.reserve(20);
                    u.items.emplace_back().values.reserve(700);
                    u.by_id[3].name.reserve(500);
                }), what + ": edit()");
                need(!holds_residue({b.raw().data(), b.get_size()}), what + ": in the edited buffer");
                for (const auto emission : {XWireEmission::dense, XWireEmission::free_runs, XWireEmission::automatic}) {
                    const auto out = b.try_save_verified({.emission = emission});
                    need(bool(out) && !holds_residue(*out), what + ": in a sent wire");
                }
                need(!holds_residue(compact(b)), what + ": in a compact wire");
                // The slot or mapping goes back and is taken again.
                b = Buffer{};
                auto next = Buffer::create(16000, store.cap);
                need(!holds_residue({next.raw().data(), next.get_size()}), what + ": in the next buffer's storage");
            }
        }
    }
}

void scopes() {
    auto src = Buffer::create(1024);
    const std::string good = dense(src);
    for (const auto& store : stores()) {
        Peer rx(store.cap);
        auto b = Buffer::create(4096, store.cap);
        b.root().x() = 9;
        const std::string before = dense(b);
        const std::string name = store.name;
        for (const std::size_t n : {std::size_t(64), good.size(), std::size_t(100000)}) {
            need(b.edit([&](Unit& u) {
                const auto space = rx.prepare(b, n);
                need(!space && space.error().code == XErrc::borrowed, name + ": prepare() inside edit()");
                need(!rx.commit(b, n), name + ": commit() inside edit()");
                need(u.x == 9, name + ": the content inside edit()");
            }), name + ": edit()");
            b.read([&](const Unit& u) {
                const auto space = rx.prepare(b, n);
                need(!space && space.error().code == XErrc::borrowed && u.x == 9, name + ": prepare() inside read()");
            });
        }
        need(b.ok() && dense(b) == before, name + ": a refused prepare() changed the buffer");
        need(bool(receive<XCheck::full>(rx, b, good, good.size())), name + ": after the scopes");
    }
}
} // namespace

int main() {
    equal();
    broken();
    short_wires();
    limits();
    raises();
    misuse();
    between();
    moved_destination();
    recorded_failure_ends();
    residue();
    scopes();
    std::puts("test_inplace_receive passed");
    return 0;
}
