// A buffer that is moved inside its own edit(), read(), build(), batch() or
// transact(), and whose object is then destroyed: what a std::vector of buffers
// does when it grows in the edit() of one of them (detail::OrphanScopes). The
// scope goes with the content and ends there, and nothing reads the object that
// is gone, which AddressSanitizer checks here.
//   - scopes that are bare, counted (proxies exist), nested, and that outgrew
//     the slot before or after the move;
//   - a failure inside is the content's, and build() is not run again;
//   - an exception of f's own leaves no open scope behind;
//   - another buffer at the address of the one that is gone, also when that one
//     goes the same way, and other threads meanwhile.
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace xo = xbuffer;

namespace bl {
struct Unit {
    std::uint64_t id{};
    xo::XString name;
    xo::XVector<std::uint32_t> items;
};
} // namespace bl
XBUFFER_RECORD(bl::Unit, id, name, items)
XBUFFER_REGISTER_SCHEMA_NAME(bl::Unit, "test.BufferLeavesScope")
using bl::Unit;
using Buffer = xo::XBuffer<Unit>;

static const char* g_case = "";
static void need(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "test_buffer_leaves_scope FAILED: %s: %s\n", g_case, what);
    std::exit(1);
}

static Buffer unit(std::uint64_t id, std::size_t maximum = std::size_t(1) << 20) {
    auto b = Buffer::create(256, xo::maximum_capacity(maximum));
    need(b.edit([&](Unit& u) { u.id = id; }), "a new unit");
    return b;
}
// One unit in storage that the next emplace_back() replaces.
static std::vector<Buffer> one(std::uint64_t id, std::size_t maximum = std::size_t(1) << 20) {
    std::vector<Buffer> units;
    units.push_back(unit(id, maximum));
    units.shrink_to_fit();
    return units;
}
static void grow(std::vector<Buffer>& units) {
    const Buffer* const before = units.data();
    units.push_back(unit(1000 + units.size()));
    need(units.data() != before, "the std::vector did not move");
}
static void fill(Unit& u, std::uint32_t n) {
    u.name = "a name that does not fit into the string itself";
    for (std::uint32_t i = 0; i < n; ++i) u.items.push_back(i);
}
static bool filled(Buffer& b, std::uint64_t id, std::uint32_t n) {
    return b.read([&](const Unit& u) {
        bool same = u.id == id && u.name == "a name that does not fit into the string itself" && u.items.size() == n;
        for (std::uint32_t i = 0; same && i < n; ++i) same = u.items[i] == i;
        return same;
    });
}
// No scope is left open: the buffer takes writes, grows and sends.
static void closed(Buffer& b) {
    need(b.ok() && !b.raw().pinned(), "a scope stayed open");
    need(b.root().items().push_back(1), "a write after the scope");
    need(!b.save_verified().empty(), "a send after the scope");
    need(!xo::detail::OrphanScopes::any(), "an entry stayed behind");
}

static void edit() {
    for (const std::uint32_t n : {std::uint32_t(3), std::uint32_t(20000)}) {  // the second outgrows the slot
        g_case = "edit(), then filled";
        auto units = one(7);
        need(units[0].edit([&](Unit& u) { grow(units); fill(u, n); }), "failed");
        need(filled(units[0], 7, n), "content");
        closed(units[0]);

        g_case = "filled, then moved";
        units = one(8);
        need(units[0].edit([&](Unit& u) { fill(u, n); grow(units); u.id = 9; }), "failed");
        need(filled(units[0], 9, n), "content");
        closed(units[0]);

        g_case = "moved again and again";
        units = one(10);
        need(units[0].edit([&](Unit& u) {
            for (int i = 0; i < 40; ++i) units.push_back(unit(i));
            fill(u, n);
        }), "failed");
        need(filled(units[0], 10, n), "content");
        closed(units[0]);

        g_case = "a buffer with proxies";
        units = one(11);
        units[0].root().id() = 12;
        need(units[0].edit([&](Unit& u) { grow(units); fill(u, n); }), "failed");
        need(filled(units[0], 12, n), "content");
        closed(units[0]);

        g_case = "a proxy made inside";
        units = one(13);
        need(units[0].edit([&](Unit& u) {
            auto root = units[0].root();
            grow(units);
            fill(u, n);
            root.id() = 14;
        }), "failed");
        need(filled(units[0], 14, n), "content");
        closed(units[0]);

        g_case = "with room asked for";
        units = one(15);
        need(units[0].edit([&](Unit& u) { grow(units); fill(u, n); }, 4096), "failed");
        need(filled(units[0], 15, n), "content");
        closed(units[0]);
    }

    g_case = "nested scopes";
    auto units = one(20);
    need(units[0].edit([&](Unit& u) {
        need(units[0].edit([&](Unit&) { grow(units); }), "the inner one failed");
        need(units[0].raw().pinned(), "the outer one ended too");
        fill(u, 100);
    }), "failed");
    need(filled(units[0], 20, 100), "content");
    closed(units[0]);

    g_case = "erase() moves the elements down";
    units.clear();
    for (int i = 0; i < 3; ++i) units.push_back(unit(30 + i));
    need(units[2].edit([&](Unit& u) { units.erase(units.begin()); fill(u, 100); }), "failed");
    need(units.size() == 2 && filled(units[1], 32, 100), "content");
    closed(units[1]);
}

static void other_scopes() {
    g_case = "read()";
    auto units = one(1);
    need(units[0].read([&](const Unit& u) { grow(units); return u.id; }) == 1, "result");
    closed(units[0]);

    g_case = "batch()";
    units = one(2);
    need(units[0].root().batch([&](Unit& u) { grow(units); fill(u, 100); }), "failed");
    need(filled(units[0], 2, 100), "content");
    closed(units[0]);

    for (const bool counted : {false, true}) {
        g_case = "build()";
        units = one(3);
        if (counted) units[0].root().id() = 4;
        need(units[0].raw().build<Unit>([&](Unit& u) { grow(units); u.id = 5; fill(u, 100); }), "failed");
        need(filled(units[0], 5, 100), "content");
        closed(units[0]);
    }

    g_case = "transact()";
    units = one(6);
    const xo::XStatus st = units[0].transact([&](xo::XRef<Unit> root) {
        root.id() = 7;
        grow(units);
        (void)root.items().push_back(9);
    });
    need(!st && st.code() == xo::XErrc::invalid_state, "status");
    need(units[0].root().id().get() == 7 && units[0].root().items().size() == 1, "its writes stay");
    closed(units[0]);
}

static void failures() {
    const auto too_much = [](Unit& u) { for (std::uint32_t i = 0; i < 100000; ++i) u.items.push_back(i); };
    const auto refused = [](Buffer& b) {
        need(b.error() == xo::XErrc::capacity_exceeded || b.error() == xo::XErrc::out_of_storage, "the failure is not the content's");
        b.clear_error();
        b.root().items().clear();
        closed(b);
    };
    for (const bool counted : {false, true}) {
        g_case = "a failure in edit()";
        auto units = one(1, 4096);
        if (counted) units[0].root().id() = 2;
        need(!units[0].edit([&](Unit& u) { grow(units); too_much(u); }), "it was not reported");
        refused(units[0]);

        g_case = "a failure in build()";
        units = one(3, 4096);
        if (counted) units[0].root().id() = 4;
        int runs = 0;
        need(!units[0].raw().build<Unit>([&](Unit& u) { ++runs; grow(units); too_much(u); }), "it was not reported");
        need(runs == 1, "run again on an object that is gone");
        refused(units[0]);

#if !XBUFFER_NO_EXCEPTIONS
        g_case = "an exception of f's own";
        for (const int way : {0, 1, 2, 3}) {
            units = one(5);
            if (counted) units[0].root().id() = 6;
            const auto f = [&](auto&&) { grow(units); throw std::runtime_error("f"); };
            bool caught = false;
            try {
                if (way == 0) (void)units[0].edit(f);
                if (way == 1) units[0].read(f);
                if (way == 2) (void)units[0].raw().build<Unit>(f);
                if (way == 3) (void)units[0].transact(f);
            } catch (const std::runtime_error&) {
                caught = true;
            }
            need(caught, "swallowed");
            closed(units[0]);
        }
#endif
    }
}

// The next buffer in the same place, inside the scope of the one that was there.
static void same_address() {
    for (const int way : {0, 1, 2, 3}) {
        g_case = "another buffer at the same address";
        std::optional<Buffer> here(unit(1));
        std::vector<Buffer> kept;
        need(here->edit([&](Unit& u) {
            kept.push_back(std::move(*here));
            if (way == 0) here.emplace(unit(2));                                   // moved there
            if (way == 1) *here = unit(2);                                         // over what is left of the first
            if (way == 2) { here.reset(); here.emplace(); *here = unit(2); }       // into an empty one
            if (way == 3) here.emplace(Buffer::create(256));
            need(here->edit([&](Unit& v) { v.id = 3; fill(v, 5000); }), "the inner scope failed");
            need(!here->raw().pinned() && kept[0].raw().pinned(), "the wrong scope ended");
            need(here->read([](const Unit& v) { return v.id; }) == 3 && kept[0].raw().pinned(), "after read()");
            // It goes the same way.
            need(here->edit([&](Unit& v) { kept.push_back(std::move(*here)); here.reset(); v.id = 4; }), "the second one failed");
            need(!kept[1].raw().pinned() && kept[0].raw().pinned(), "the wrong scope ended, the second time");
            fill(u, 100);
        }), "failed");
        need(filled(kept[0], 1, 100) && filled(kept[1], 4, 5000), "content");
        closed(kept[0]);
        closed(kept[1]);
    }
}

// While the entry of one thread's scope stands, others open and end their own.
static void other_threads() {
    g_case = "other threads";
    auto units = one(1);
    std::atomic<bool> stop{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < 3; ++t)
        threads.emplace_back([&stop, t] {
            for (std::uint32_t n = 0; !stop; n = n % 50 + 1) {
                auto mine = one(t);
                bool ok = mine[0].edit([&](Unit& u) { if (n % 2) grow(mine); fill(u, n); });
                ok = ok && filled(mine[0], t, n) && !mine[0].raw().pinned();
                need(ok, "content");
            }
        });
    for (int i = 0; i < 300; ++i) {
        units = one(1);
        need(units[0].edit([&](Unit& u) { grow(units); fill(u, 50); }), "failed");
        need(filled(units[0], 1, 50), "content");
    }
    stop = true;
    for (auto& t : threads) t.join();
    closed(units[0]);
}

int main() {
    edit();
    other_scopes();
    failures();
    same_address();
    other_threads();
    std::puts("test_buffer_leaves_scope: all checks passed");
    return 0;
}
