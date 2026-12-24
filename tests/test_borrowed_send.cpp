// Borrowed send (USER_GUIDE 4.6): XBuffer<T>::borrow_wire(), borrow_wire(scratch)
// and try_borrow_wire(scratch).
//   - random edits on every kind of storage, with each XWireEmission: the
//     borrowed bytes are the buffer's own and equal what save_verified writes
//     at that moment; a refusal has one of the documented reasons;
//   - every operation allowed while an XBorrowedWire exists leaves the
//     borrowed bytes, and their address, as they are;
//   - the states that refuse a borrow, and what the scratch forms do then.
// Also built without exceptions and with XBUFFER_HARDENED=1. No try/catch outside
// XBUFFER_NO_EXCEPTIONS tests.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"

using namespace xbuffer;

struct Hit { std::int32_t amount{}; std::int32_t source{}; };
struct Heal { std::int32_t amount{}; };
struct Item {
    std::uint32_t id{};
    XOptional<std::int32_t> charge;
    XString name;
    XVector<std::int32_t> values;
};
struct Unit {
    std::uint64_t id{};
    std::int32_t x{};
    std::int32_t y{};
    XVector<Item> items;
    XMap<std::uint32_t, Item> by_id;
    XString note;
    XOptional<XString> nick;
    XVariant<Hit, Heal> last;
    XSpare<20> spare{};
};
// No container in the root object: automatic emission reads no spare there.
struct Flat {
    std::int64_t a{};
    std::array<std::int64_t, 3000> cells{};
};
XBUFFER_RECORD(Hit, amount, source)
XBUFFER_RECORD(Heal, amount)
XBUFFER_RECORD(Item, id, charge, name, values)
XBUFFER_RECORD(Unit, id, x, y, items, by_id, note, nick, last, spare)
XBUFFER_RECORD(Flat, a, cells)
XBUFFER_REGISTER_SCHEMA_NAME(Unit, "test.borrowed_send.Unit")
XBUFFER_REGISTER_SCHEMA_NAME(Flat, "test.borrowed_send.Flat")

#define CHECK(c)                                                              \
    do {                                                                      \
        if (!(c)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            return false;                                                     \
        }                                                                     \
    } while (0)

// The type: a pointer and a length, made only by a buffer.
static_assert(sizeof(XBorrowedWire) == sizeof(const char*) + sizeof(std::size_t));
static_assert(std::is_trivially_copyable_v<XBorrowedWire> && std::is_trivially_destructible_v<XBorrowedWire>);
static_assert(std::is_nothrow_default_constructible_v<XBorrowedWire>);
static_assert(!std::is_constructible_v<XBorrowedWire, const char*, std::size_t>);
static_assert(std::is_convertible_v<const XBorrowedWire&, std::string_view>);
static_assert(std::is_convertible_v<const XBorrowedWire&, std::span<const std::byte>>);
static_assert(noexcept(std::declval<XBuffer<Unit>&>().borrow_wire()));

namespace {
using Buf = XBuffer<Unit>;
constexpr XWireEmission kEmissions[] = {XWireEmission::automatic, XWireEmission::free_runs, XWireEmission::dense};
constexpr const char* kEmissionNames[] = {"automatic", "free_runs", "dense"};

std::string_view text(const XBorrowedWire& wire) { return wire; }

// The image as it stands: [0, used_end) of the payload.
template <class T>
std::string image_of(XBuffer<T>& b) {
    return std::string(b.raw().data(), b.raw().arena()->used_end);
}
template <class T>
std::size_t free_bytes_of(XBuffer<T>& b) { return b.raw().free_block_bytes(); }

struct Storage {
    const char* name;
    std::size_t initial;
    MaximumCapacity cap;
    XStorageKind kind;
};
const std::vector<Storage>& storages() {
    static const std::vector<Storage> all = {
        {"VM", 1024, maximum_capacity(8u << 20).with_growth(XGrowPolicy::Automatic), XStorageKind::Vm},
        {"pinned slot", 1024, maximum_capacity(20000).with_growth(XGrowPolicy::Automatic), XStorageKind::PinnedSlot},
        {"movable slot", 4096, maximum_capacity(8u << 20), XStorageKind::MovableSlot},
        {"relocating", 1024, relocating(8u << 20), XStorageKind::MovableSlot},
    };
    return all;
}

std::string letters(std::size_t n, char c) { return std::string(n, c); }

void random_edit(Unit& u, std::mt19937& rng, int ops) {
    for (int k = 0; k < ops; ++k) {
        switch (rng() % 13) {
            case 0: u.x += 1; break;
            case 1: {
                Item& it = u.items.emplace_back();
                it.id = rng();
                it.name = letters(rng() % 60, 'a').c_str();
                it.values.resize(rng() % 40);
                break;
            }
            case 2:
                if (!u.items.empty()) u.items.erase(u.items.begin() + std::ptrdiff_t(rng() % u.items.size()));
                break;
            case 3: {
                Item& it = u.by_id[rng() % 64];
                it.id = rng();
                it.values.resize(rng() % 100);
                break;
            }
            case 4: u.by_id.erase(rng() % 64); break;
            case 5: u.note = letters(rng() % 900, 'n').c_str(); break;
            case 6:
                if (!u.items.empty()) u.items[std::uint32_t(rng() % u.items.size())].values.resize(rng() % 300);
                break;
            case 7:
                if (rng() % 20 == 0) u.items.clear();
                break;
            case 8:
                if (!u.items.empty() && !u.items[0].values.empty()) u.items[0].values.pop_back();
                break;
            case 9:
                if (rng() % 3) u.nick.emplace() = rng() % 2 ? "again" : "a nickname that takes a block of its own";
                else u.nick.reset();
                break;
            case 10:
                if (rng() % 2) u.last = Hit{std::int32_t(rng() % 100), std::int32_t(rng() % 9)};
                else if (rng() % 2) u.last = Heal{std::int32_t(rng() % 100)};
                else u.last.reset();
                break;
            case 11:
                if (!u.items.empty()) {
                    Item& it = u.items[std::uint32_t(rng() % u.items.size())];
                    if (it.charge) it.charge.reset();
                    else it.charge = std::int32_t(rng() % 1000);
                }
                break;
            default: u.y = std::int32_t(rng()); break;
        }
    }
}

// Same bytes, one compare: a borrow for `emission` against save_verified at
// the same moment. A refusal must have a reason the manual gives.
struct Count {
    long borrowed = 0;
    long total = 0;
};
template <class T>
bool compare_once(XBuffer<T>& b, XWireEmission emission, Count& count, std::string& scratch) {
    const XSaveOptions options{emission};
    const bool complete = b.raw().free_table_complete();
    const std::string before = image_of(b);
    std::string copied;
    bool gave = false;
    ++count.total;
    {
        const std::optional<XBorrowedWire> wire = b.borrow_wire(options);
        gave = wire.has_value();
        // The optional form writes nothing.
        CHECK(image_of(b) == before && b.raw().free_table_complete() == complete);
        if (wire) copied.assign(wire->data(), wire->size());
        const std::string saved = b.save_verified(options);
        if (wire) {
            ++count.borrowed;
            CHECK(wire->data() == b.raw().data());
            CHECK(text(*wire) == saved && copied == saved && saved == before);
        } else {
            const bool big_endian = XBUFFER_DETAIL_BIG_ENDIAN;
            const bool may_skip = emission != XWireEmission::dense && free_bytes_of(b) >= 4096;
            CHECK(big_endian || !complete || may_skip || saved != before);
        }
    }
    {
        const XBorrowedWire wire = b.borrow_wire(scratch, options);
        CHECK(text(wire) == b.save_verified(options));
        CHECK(!gave || wire.data() == b.raw().data());
        const std::span<const std::byte> bytes = wire;
        CHECK(bytes.size() == wire.size() && reinterpret_cast<const char*>(bytes.data()) == wire.data());
    }
    {
        const XResult<XBorrowedWire> wire = b.try_borrow_wire(scratch, options);
        CHECK(wire && text(*wire) == b.save_verified(options));
    }
    return true;
}

bool random_edits() {
    std::mt19937 rng(20261222);
    std::string scratch;
    long failed_edits = 0;
    for (const Storage& storage : storages()) {
        Count counts[3];
        for (int round = 0; round < 40; ++round) {
            Buf b = Buf::create(storage.initial, storage.cap);
            CHECK(b.raw().storage_kind() == storage.kind);
            const int ops = round % 4 == 0 ? 40 : 6;
            for (int step = 0; step < 30; ++step) {
                // A full pinned slot refuses an operation: the buffer goes on.
                if (!b.edit([&](Unit& u) { random_edit(u, rng, ops); }, 16384)) {
                    ++failed_edits;
                    b.clear_error();
                }
                if (step % 10 == 9) b.raw().inband_lose();  // the free state is recomputed by the next save
                for (int e = 0; e < 3; ++e) CHECK(compare_once(b, kEmissions[(e + step) % 3], counts[(e + step) % 3], scratch));
                if (step % 7 == 6) CHECK(b.relayout() || !b.ok());
            }
        }
        std::printf("  %-12s", storage.name);
        for (int e = 0; e < 3; ++e) {
            std::printf(" %s %ld/%ld", kEmissionNames[e], counts[e].borrowed, counts[e].total);
            CHECK(XBUFFER_DETAIL_BIG_ENDIAN ? counts[e].borrowed == 0
                                            : counts[e].borrowed > 0 && counts[e].borrowed <= counts[e].total);
        }
        std::printf("\n");
    }
    std::printf("  random edits: borrowed bytes equal save_verified (%ld full buffers went on)\n", failed_edits);
    return true;
}

// Fixed sizes around the choice's limits: free bytes near 512 and 4096, an
// image near 16 KiB and past 1 MiB, watched spare, a root without containers.
bool shapes() {
    std::string scratch;
    Count count;
    for (const std::uint32_t freed : {0u, 480u, 504u, 512u, 520u, 2048u, 4080u, 4096u, 4104u, 9000u, 60000u}) {
        for (const std::uint32_t kept : {100u, 15000u, 16300u, 40000u, 300000u, 1200000u}) {
            Buf b = Buf::create(4096, maximum_capacity(8u << 20).with_growth(XGrowPolicy::Automatic));
            CHECK(b.edit([&](Unit& u) {
                u.items.reserve(4);
                u.items.emplace_back().values.reserve(freed / 4);
                u.items.emplace_back().values.resize(kept / 4);
                u.items.erase(u.items.begin());
            }));
            for (const XWireEmission emission : kEmissions) CHECK(compare_once(b, emission, count, scratch));
            // A grown and shrunk vector: its spare is remembered.
            CHECK(b.edit([&](Unit& u) { u.items[0].values.resize(kept / 40); }));
            for (const XWireEmission emission : kEmissions) CHECK(compare_once(b, emission, count, scratch));
        }
    }
    XBuffer<Flat> flat = XBuffer<Flat>::create(32768);
    flat.root().a() = 5;
    for (const XWireEmission emission : kEmissions) CHECK(compare_once(flat, emission, count, scratch));
    CHECK(flat.borrow_wire().has_value() == !XBUFFER_DETAIL_BIG_ENDIAN);
    std::printf("  shapes: %ld of %ld borrowed\n", count.borrowed, count.total);
    return true;
}

Buf sample(XGrowPolicy growth = XGrowPolicy::Automatic) {
    Buf b = Buf::create(8192, maximum_capacity(1u << 20).with_growth(growth));
    (void)b.edit([](Unit& u) {
        u.id = 77;
        u.x = 1;
        for (int i = 0; i < 5; ++i) {
            Item& it = u.items.emplace_back();
            it.id = std::uint32_t(i);
            it.name = "an item name long enough for a block";
            it.values.resize(20);
        }
        u.by_id[3].id = 9;
        u.note = "short";
        u.last = Heal{4};
    });
    return b;
}

// Everything allowed while an XBorrowedWire exists: the borrowed bytes stay,
// at their address. `relocating` buffers too (read() must not move them).
bool allowed_operations() {
    long operations = 0;
    for (const Storage& storage : storages()) {
        for (int churn = 0; churn < 3; ++churn) {
            std::mt19937 rng(std::uint32_t(churn) + 5);
            Buf b = Buf::create(storage.initial, storage.cap);
            for (int i = 0; i < 1 + churn * 12; ++i)
                if (!b.edit([&](Unit& u) { random_edit(u, rng, 12); }, 16384)) b.clear_error();
            XDeltaBaseline warm;
            (void)b.save_delta(warm);  // the key delta: its next delta is incremental
            Buf dst = Buf::create(1024, storage.cap);
            std::string out, scratch;
            std::vector<char> span_out(1u << 20);
            const XSaveOptions dense{XWireEmission::dense};

            const XBorrowedWire wire = b.borrow_wire(scratch, dense);
            const std::string sent(text(wire));
            const char* const at = wire.data();
            const std::pair<const char*, std::function<void()>> list[] = {
                {"read", [&] { (void)b.read([](const Unit& u) { return u.items.size(); }); }},
                {"read by a proxy", [&] {
                     auto root = b.root();
                     std::int64_t sum = root.x();
                     for (std::uint32_t i = 0; i < root.items().size(); ++i) sum += root.items()[i].id();
                     sum += root.by_id().contains(3u) ? 1 : 0;
                     (void)sum;
                 }},
                {"read by a plain reference", [&] {
                     const Unit& u = b.plain_root();
                     (void)(u.x + int(u.note.size()));
                 }},
                {"save_verified", [&] { for (auto e : kEmissions) (void)b.save_verified({e}); }},
                {"save_verified_into", [&] { for (auto e : kEmissions) b.save_verified_into(out, {e}); }},
                {"try_save_verified", [&] {
                     (void)b.try_save_verified();
                     (void)b.try_save_verified_into(out);
                 }},
                {"save_compact", [&] {
                     (void)b.save_compact();
                     (void)b.save_compact({.slack_div = 0});
                     b.save_compact_into(out);
                 }},
                {"try_save_compact", [&] {
                     (void)b.try_save_compact();
                     (void)b.try_save_compact_into(out);
                     (void)b.try_save_compact_into(std::span<char>(span_out));
                     out.resize(16);
                     (void)b.save_compact_at(out, 16);
                 }},
                {"save_delta (key)", [&] {
                     XDeltaBaseline fresh;
                     (void)b.save_delta(fresh);
                 }},
                {"save_delta (incremental)", [&] {
                     (void)b.save_delta_into(out, warm);
                     (void)b.try_save_delta(warm);
                 }},
                {"borrow_wire", [&] {
                     std::string more;
                     for (auto e : kEmissions) {
                         (void)b.borrow_wire({e});
                         (void)b.borrow_wire(more, {e});
                     }
                 }},
                {"a copy and a move of the wire", [&] {
                     XBorrowedWire copy = wire;
                     XBorrowedWire moved = std::move(copy);
                     copy = wire;
                     moved = copy;
                 }},
                {"clone", [&] {
                     (void)b.clone();
                     (void)b.try_clone();
                 }},
                {"clone_into as the source", [&] {
                     (void)b.try_clone_into(dst);
                     (void)b.try_clone_into(dst);
                 }},
                {"the queries", [&] {
                     (void)b.ok();
                     (void)b.error();
                     (void)b.has_root();
                     (void)b.get_size();
                     (void)b.maximum_capacity();
                     (void)b.growth_policy();
                     (void)b.address_stable();
                     (void)b.reserved_bytes();
                     (void)b.accessible_bytes();
                     (void)b.relayout_advised();
                     b.prefetch_for_update();
                 }},
            };
            for (const auto& [name, run] : list) {
                run();
                ++operations;
                if (wire.data() != at || text(wire) != sent || !b.ok()) {
                    std::fprintf(stderr, "FAIL: '%s' changed borrowed bytes (%s)\n", name, storage.name);
                    return false;
                }
                // Borrowed again right after: the same bytes, not moved.
                if (const auto again = b.borrow_wire(dense); again && (again->data() != b.raw().data() || text(*again) != sent)) {
                    std::fprintf(stderr, "FAIL: '%s' moved or changed the image (%s)\n", name, storage.name);
                    return false;
                }
            }
        }
    }
    std::printf("  allowed operations: %ld runs leave the borrowed bytes as they are\n", operations);
    return true;
}

// The states that give no borrow, and what the scratch forms do then.
bool refusals() {
    std::string scratch = "previous";
    constexpr bool little = !XBUFFER_DETAIL_BIG_ENDIAN;

    // No storage, no root.
    Buf empty;
    CHECK(!empty.borrow_wire() && !empty.borrow_wire({XWireEmission::dense}));
    {
        const auto r = empty.try_borrow_wire(scratch);
        CHECK(!r && r.code() == empty.try_save_verified().code() && r.code() == XErrc::no_root);
    }
    XBuffer<Unit> rootless(XUntypedBuffer(4096));
    CHECK(!rootless.borrow_wire({XWireEmission::dense}));
    CHECK(rootless.try_borrow_wire(scratch).code() == rootless.try_save_verified().code());

    // A recorded failure: refused until clear_error().
    Buf failed = Buf::create(4096, maximum_capacity(8192));
    CHECK(!failed.edit([](Unit& u) { u.items.emplace_back().values.resize(100000); }));
    CHECK(!failed.ok() && !failed.borrow_wire({XWireEmission::dense}));
    {
        const auto r = failed.try_borrow_wire(scratch, {XWireEmission::dense});
        const auto s = failed.try_save_verified({XWireEmission::dense});
        CHECK(!r && !s && r.code() == s.code() && r.error().message == s.error().message);
    }
    failed.clear_error();
    CHECK(failed.borrow_wire({XWireEmission::dense}).has_value() == little);

#if !XBUFFER_NO_EXCEPTIONS
    // The throwing scratch form throws what save_verified_into throws.
    for (int which = 0; which < 2; ++which) {
        XErrc borrowed = XErrc::ok, saved = XErrc::ok;
        Buf broken;
        if (which == 1) {
            broken = Buf::create(4096, maximum_capacity(8192));
            (void)broken.edit([](Unit& u) { u.items.emplace_back().values.resize(100000); });
        }
        try { (void)broken.borrow_wire(scratch); } catch (const XException& e) { borrowed = e.code(); }
        try { broken.save_verified_into(scratch); } catch (const XException& e) { saved = e.code(); }
        CHECK(borrowed == saved && borrowed != XErrc::ok);
    }
#endif

    // An incomplete free state: refused, not rebuilt; the scratch form
    // rebuilds it and saves, and the next borrow works.
    Buf lost = sample();
    lost.raw().inband_lose();
    CHECK(!lost.borrow_wire({XWireEmission::dense}) && !lost.raw().free_table_complete());
    CHECK(text(lost.borrow_wire(scratch, {XWireEmission::dense})) == lost.save_verified({XWireEmission::dense}));
    CHECK(lost.raw().free_table_complete() && lost.borrow_wire().has_value() == little);

    // Many free blocks: automatic emission saves a compact wire, free_runs
    // may skip a run; dense borrows the image, free blocks included.
    Buf churned = Buf::create(1024, maximum_capacity(1u << 20).with_growth(XGrowPolicy::Automatic));
    CHECK(churned.edit([](Unit& u) {
        u.items.emplace_back().values.resize(5000);
        u.note = "stays, in a block of its own, behind the hole";
        u.items.clear();
    }));
    CHECK(!churned.borrow_wire() && !churned.borrow_wire({XWireEmission::free_runs}));
    CHECK(churned.borrow_wire({XWireEmission::dense}).has_value() == little);
    {
        const XBorrowedWire wire = churned.borrow_wire(scratch);
        CHECK(wire.data() == scratch.data() && text(wire) == churned.save_compact());
        const XBorrowedWire image = churned.borrow_wire(scratch, {XWireEmission::dense});
        CHECK(image.size() > 20000 && image.size() == churned.raw().arena()->used_end);
    }

    // Inside a scope: the state as it is there; refused by the pin quarantine
    // (XBUFFER_HARDENED, XBUFFER_PIN_QUARANTINE).
    Buf scoped = sample();
    bool inside = false;
    XErrc code = XErrc::ok;
    CHECK(scoped.edit([&](Unit& u) {
        u.x = 1234;
        inside = scoped.borrow_wire().has_value();
        const auto r = scoped.try_borrow_wire(scratch);
        code = r.code();
        if (r) inside = inside && text(*r) == scoped.save_verified();
    }));
    CHECK(inside == (little && !detail::pin_quarantine));
    CHECK(code == (detail::pin_quarantine ? XErrc::borrowed : XErrc::ok));
    CHECK(scoped.read([&](const Unit&) { return scoped.borrow_wire().has_value(); }) == (little && !detail::pin_quarantine));
    CHECK(scoped.borrow_wire().has_value() == little);
    std::printf("  refusals: as the manual's table says\n");
    return true;
}

// What the wire is for: every receive entry takes it, and it goes with its
// buffer to another thread and back.
bool uses() {
    Buf b = sample();
    std::string scratch;
    {
        const XBorrowedWire wire = b.borrow_wire(scratch);
        Buf copy = Buf::load(wire);
        CHECK(copy.root().x() == 1 && copy.save_compact() == b.save_compact());
        CHECK(Buf::try_load(wire).has_value());
        XReceiver<XLink::from_server> rx(maximum_capacity(1u << 20));
        CHECK(rx.reload(copy, wire) && copy.root().id() == 77u);
        CHECK(rx.load<Unit>(wire).has_value());
#if !XBUFFER_DETAIL_BIG_ENDIAN
        const auto view = rx.view<Unit>(wire);  // reads the sender's memory in place
        CHECK(view && view->root().items.size() == 5u);
#endif
    }
    // Many objects in one send: borrowed where possible, saved elsewhere. The
    // strings go before the wires here (the reverse of their declaration).
    std::vector<Buf> units;
    for (int i = 0; i < 40; ++i) {
        units.push_back(sample());
        if (i % 3 == 0)
            CHECK(units.back().edit([](Unit& u) {
                u.items.emplace_back().values.resize(5000);
                u.items.clear();
            }));
    }
    {
        std::vector<XBorrowedWire> rows;
        std::deque<std::string> saved;
        for (Buf& unit : units) {
            if (auto wire = unit.borrow_wire()) rows.push_back(*wire);
            else rows.push_back(unit.borrow_wire(saved.emplace_back()));
        }
        CHECK(rows.size() == units.size() && saved.size() == (XBUFFER_DETAIL_BIG_ENDIAN ? 40u : 14u));
        for (std::size_t i = 0; i < rows.size(); ++i) CHECK(text(rows[i]) == units[i].save_verified());
    }
    for (Buf& unit : units) CHECK(unit.edit([](Unit& u) { u.x = 9; }));

    // A moved-from wire holds nothing: its buffer may change while it exists.
    {
        XBorrowedWire first = b.borrow_wire(scratch);
        std::vector<XBorrowedWire> queue;
        queue.push_back(std::move(first));
        CHECK(text(queue.front()) == b.save_verified());
        queue.clear();
        CHECK(b.edit([](Unit& u) { u.x = 2; }));
        first = b.borrow_wire(scratch);  // and can be given another
        CHECK(text(first) == b.save_verified());
    }

    // The whole buffer, with its borrow, goes to a sending thread and back.
    std::string sent;
    const std::string expected = b.save_verified();
    std::optional<XBorrowedWire> wire = b.borrow_wire(scratch);
    std::thread sender([&] {
        sent.assign(wire->data(), wire->size());
        wire.reset();
    });
    sender.join();
    CHECK(sent == expected && b.edit([](Unit& u) { u.x = 3; }));
    std::printf("  uses: receivers, a gathered send, a hand-over to a sending thread\n");
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = refusals() && ok;
    ok = shapes() && ok;
    ok = allowed_operations() && ok;
    ok = uses() && ok;
    ok = random_edits() && ok;
    std::printf("test_borrowed_send: %s\n", ok ? "passed" : "FAILED");
    return ok ? 0 : 1;
}
