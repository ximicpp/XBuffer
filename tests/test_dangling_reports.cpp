// AddressSanitizer builds hold the blocks retired in a pin scope, poisoned,
// until the scope ends (XBufferCore::hold_block): a plain reference kept past
// the change that retired its block is reported where it is used. Checked here:
//  - `test_dangling_reports N` keeps a reference too long in one of seven ways
//    and uses it (use_kept): CTest expects the report, in AddressSanitizer
//    builds only;
//  - the same seven without the use: the kept address is poisoned in the scope,
//    nothing of the payload is after it, and the content is right;
//  - no false report and no refusal: what reads the image as a whole inside a
//    scope (bytes, copies, saves, a clone, a borrow, a delta), prefault(), a
//    reset, a reload and a move of the buffer there, and small maxima, whose
//    blocks have to be used again;
//  - random scopes on small and large buffers against a std model, with whole
//    reads inside; every wire loads with the full check.
// The parts without a report run in every build.
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#  define DANGLING_NOINLINE __attribute__((noinline))
#else
#  define DANGLING_NOINLINE __declspec(noinline)
#endif

namespace xo = xbuffer;

namespace dr {
struct Unit {
    std::uint64_t hp{};
    xo::XString name;
    xo::XVector<std::uint64_t> marks;
};
struct World {
    std::uint64_t tick{};
    xo::XVector<Unit> units;
    xo::XVector<std::uint64_t> tail;
    xo::XString title;
    xo::XMap<std::uint64_t, Unit> by_id;
};
// One vector: its block is the last one, which grows where it lies.
struct Row {
    std::uint64_t rows{};
    xo::XVector<std::uint64_t> values;
};
} // namespace dr
XBUFFER_RECORD(dr::Unit, hp, name, marks)
XBUFFER_RECORD(dr::World, tick, units, tail, title, by_id)
XBUFFER_RECORD(dr::Row, rows, values)
XBUFFER_REGISTER_SCHEMA_NAME(dr::World, "test.dangling_reports.World")
XBUFFER_REGISTER_SCHEMA_NAME(dr::Row, "test.dangling_reports.Row")

namespace {
using dr::Row;
using dr::Unit;
using dr::World;
using Buffer = xo::XBuffer<World>;

#if defined(XBUFFER_DETAIL_SLOT_ASAN)
constexpr bool kReports = true;
bool poisoned(const void* p) { return __asan_address_is_poisoned(p) != 0; }
bool any_poisoned(const void* p, std::size_t n) { return __asan_region_is_poisoned(const_cast<void*>(p), n) != nullptr; }
#else
constexpr bool kReports = false;
bool poisoned(const void*) { return false; }
bool any_poisoned(const void*, std::size_t) { return false; }
#endif

void need(bool ok, const std::string& what) {
    if (ok) return;
    std::fprintf(stderr, "test_dangling_reports FAILED: %s\n", what.c_str());
    std::exit(1);
}

constexpr const char* kLong = "a string longer than ten bytes";

// ---- seven references kept too long ---------------------------------------

DANGLING_NOINLINE void use_kept(const void* p) {
    (void)*static_cast<const volatile unsigned char*>(p);
}
// What a pattern does with the address it kept.
struct Kept {
    bool use;
    const void* at = nullptr;
    void operator()(const void* p) {
        at = p;
        if (use) use_kept(p);
        need(poisoned(p) == kReports, "a kept reference into a retired block");
    }
};

template <class T>
void finish(xo::XBuffer<T>& b, bool ok, const std::string& what) {
    need(ok && b.ok(), what + ": " + b.error_message());
    need(!any_poisoned(b.raw().data(), b.raw().raw_size()), what + ": poisoned bytes after the scope");
    const auto wire = b.save_verified();
    need(xo::XBuffer<T>::try_load(wire, xo::maximum_capacity(16u << 20)).has_value(), what + ": the full check");
}

Buffer world() {
    auto b = Buffer::create(512, xo::maximum_capacity(16u << 20));
    need(b.edit([](World& w) {
        for (std::uint64_t i = 0; i < 4; ++i) {
            Unit& u = w.units.emplace_back();
            u.name = "a name longer than ten";
            u.marks.push_back(i);
            w.by_id[i].hp = 1;
        }
        w.tail.push_back(1);
        w.title = kLong;
        w.tail.push_back(2);
    }), "world");
    return b;
}

#if defined(XBUFFER_STRESS_SPLIT)
constexpr int kPatterns = 6;  // (the last one's block grows past what a scope holds in the first window)
#else
constexpr int kPatterns = 7;
#endif
void pattern(int which, bool use) {
    Kept kept{use};
    const std::string what = "pattern " + std::to_string(which);
    if (which == 7) {
        // The last block grows where it lies until the storage of the scope is
        // full; then it goes on elsewhere.
        auto b = xo::XBuffer<Row>::create(512, xo::maximum_capacity(16u << 20));
        const bool ok = b.edit([&](Row& r) {
            const auto* const first = &r.values.emplace_back(std::uint64_t(5));
            while (r.values.data() == first) r.values.push_back(5);
            kept(first);
        });
        finish(b, ok, what);
        return;
    }
    auto b = world();
    const bool ok = b.edit([&](World& w) {
        switch (which) {
        case 1: {  // an element, and its vector grew
            const Unit& u = w.units[0];
            while (&w.units[0] == &u) w.units.emplace_back();
            kept(&u.hp);
            break;
        }
        case 2: {  // the storage of an element that was erased
            const auto* const mark = &w.units[1].marks[0];
            w.units.erase(w.units.begin() + 1);
            kept(mark);
            break;
        }
        case 3: {  // a string's characters, and the string grew
            w.tail.reserve(64);
            const char* const text = w.title.data();
            w.title = std::string(200, 'x');
            kept(text);
            break;
        }
        case 4: {  // a map's value, and the map grew
            const Unit& u = w.by_id[2];
            for (std::uint64_t id = 10; &w.by_id[2] == &u; ++id) w.by_id[id].hp = 1;
            kept(&u.hp);
            break;
        }
        case 5: {  // an element, and the object outgrew its storage
            const Unit& u = w.units[0];
            for (int i = 0; i < 20000; ++i) w.units.emplace_back();
            kept(&u.hp);
            break;
        }
        case 6: {  // the element a loop is at, and the loop appends
            const Unit* const at = &w.units[2];
            const std::size_t room = w.units.capacity();
            while (w.units.size() <= room) w.units.emplace_back();
            kept(&at->name);
            break;
        }
        }
    });
    finish(b, ok, what);
}

// ---- whole reads and replacements inside a scope ----------------------------

// Retires a few blocks, so the scope holds some.
void churn(World& w, std::uint64_t k) {
    w.title = std::string(40 + k % 50, 'a');
    w.units[k % w.units.size()].name = std::string(30 + k % 70, 'n');
    for (std::uint64_t i = 0; i < 9; ++i) w.units[0].marks.push_back(i);
    w.units[0].marks = {};
    w.units.emplace_back();
    w.units.erase(w.units.begin());
}

void whole_reads() {
#if !XBUFFER_PIN_QUARANTINE  // (hardened builds emit only outside scopes)
    auto b = world();
    std::string wire, scratch;
    std::uint64_t k = 0;
    const auto loads = [](const std::string& bytes, const char* what) {
        need(Buffer::try_load(bytes, xo::maximum_capacity(16u << 20)).has_value(), what);
    };
    for (int round = 0; round < 40; ++round) {
        const bool ok = b.edit([&](World& w) {
            churn(w, ++k);
            loads(b.save_verified(), "save_verified() in a scope");
            churn(w, ++k);
            loads(b.save_compact(), "save_compact() in a scope");
            churn(w, ++k);
            b.raw().inband_lose();  // (this save recomputes the free blocks)
            loads(b.save_compact(), "save_compact() with an incomplete free state");
            churn(w, ++k);
            const auto bytes = b.raw().bytes();
            need(!any_poisoned(bytes.data(), bytes.size()), "bytes() in a scope");
            churn(w, ++k);
            need(b.raw().copy_bytes().size() == b.raw().get_size(), "copy_bytes() in a scope");
            churn(w, ++k);
            {
                const auto view = b.borrow_wire(scratch);
                loads(std::string(view.data(), view.size()), "borrow_wire() in a scope");
            }
            churn(w, ++k);
            auto copy = b.clone();
            loads(copy.save_verified(), "clone() in a scope");
            churn(w, ++k);
            b.raw().prefault();
        });
        finish(b, ok, "whole reads");
    }
#endif
}

void replaced_content() {
    const auto other = world().save_verified();
    for (int which = 0; which < 4; ++which) {
        auto b = world();
        Buffer target;
        xo::XReceiver<xo::XLink::server_peer> rx(xo::maximum_capacity(16u << 20));
        const bool ok = b.edit([&](World& w) {
            churn(w, 7);
            churn(w, 8);
            switch (which) {
            case 0: b.reset(); break;
            case 1: (void)rx.reload(b, other); break;
            case 2: target = std::move(b); break;
            case 3: { Buffer gone = std::move(b); break; }
            }
        });
        const std::string what = "content replaced in a scope, " + std::to_string(which);
        if (which == 3) continue;
        Buffer& now = which == 2 ? target : b;
        finish(now, ok || which == 2, what);
        need(now.edit([](World& w) {
            if (w.units.empty()) w.units.emplace_back();
            churn(w, 9);
        }), what + ": the next scope");
        finish(now, true, what);
    }
}

// A maximum that holds the content only when blocks are used again.
void small_maximum() {
    auto b = Buffer::create(512, xo::maximum_capacity(4096));
    const bool ok = b.edit([](World& w) {
        for (int round = 0; round < 3000; ++round) {
            w.units.emplace_back().name = std::string(200, 'n');
            w.units.pop_back();  // retires the name's block
        }
        w.tail.reserve(240);  // half of the maximum
    });
#if XBUFFER_PIN_QUARANTINE
    need(!ok, "a scope that holds every block at a maximum of 4 KiB");
#else
    finish(b, ok, "a maximum of 4 KiB");
#endif
}

// ---- random scopes --------------------------------------------------------

struct MUnit {
    std::uint64_t hp = 0;
    std::string name;
    std::vector<std::uint64_t> marks;
    bool operator==(const MUnit&) const = default;
};
struct Model {
    std::vector<MUnit> units;
    std::string title;
    std::map<std::uint64_t, MUnit> by_id;
    bool operator==(const Model&) const = default;
};
MUnit model_of(const Unit& u) { return {u.hp, std::string(u.name.view()), {u.marks.begin(), u.marks.end()}}; }
Model model_of(const World& w) {
    Model m;
    for (const Unit& u : w.units) m.units.push_back(model_of(u));
    m.title = std::string(w.title.view());
    for (const auto& [id, u] : w.by_id) m.by_id.emplace(id, model_of(u));
    return m;
}

void random_scopes() {
    std::mt19937 rng(20);
    for (int object = 0; object < 60; ++object) {
        const std::uint32_t maximum = object % 3 == 0 ? 64u << 10 : 16u << 20;
        auto b = Buffer::create(object % 2 ? 512 : 8192, xo::maximum_capacity(maximum));
        Model m;
        std::uint64_t next = 0;
        for (int scope = 0; scope < 60; ++scope) {
            const bool ok = b.edit([&](World& w) {
                const auto change = [&](Unit& u, MUnit& mu) {
                    switch (rng() % 3) {
                    case 0: u.hp = mu.hp = ++next; break;
                    case 1: mu.name.assign(rng() % 60, static_cast<char>('a' + next++ % 26)); u.name = mu.name; break;
                    case 2:
                        if (mu.marks.size() > 12) { u.marks = {}; mu.marks.clear(); }
                        else { u.marks.push_back(++next); mu.marks.push_back(next); }
                        break;
                    }
                };
                const int steps = static_cast<int>(rng() % 60);
                for (int step = 0; step < steps; ++step) {
                    const auto at = m.units.empty() ? 0u : static_cast<std::uint32_t>(rng() % m.units.size());
                    switch (rng() % 8) {
                    case 0:
                        if (m.units.size() < 40) { w.units.emplace_back(); m.units.emplace_back(); }
                        break;
                    case 1:
                        if (m.units.size() < 30) break;
                        w.units.erase(w.units.begin() + at);
                        m.units.erase(m.units.begin() + at);
                        break;
                    case 2: {
                        const std::uint64_t id = rng() % 30;
                        change(w.by_id[id], m.by_id[id]);
                        break;
                    }
                    case 3: {
                        const std::uint64_t id = rng() % 30;
                        w.by_id.erase(id);
                        m.by_id.erase(id);
                        break;
                    }
                    case 4:
                        m.title.assign(rng() % 300, static_cast<char>('A' + next++ % 26));
                        w.title = m.title;
                        break;
                    default:
                        if (!m.units.empty()) change(w.units[at], m.units[at]);
                    }
                }
#if !XBUFFER_PIN_QUARANTINE
                if (rng() % 6 == 0) {
                    auto copy = Buffer::try_load(b.save_verified(), xo::maximum_capacity(16u << 20));
                    need(copy.has_value() && model_of(copy->plain_root()) == m, "a save in a random scope");
                }
#endif
            });
            const std::string what = "random scope " + std::to_string(object) + "/" + std::to_string(scope);
            finish(b, ok, what);
            need(model_of(b.plain_root()) == m, what + ": content");
        }
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc > 1) {
        pattern(std::atoi(argv[1]), true);
        std::printf("no report\n");
        return 0;
    }
    for (int which = 1; which <= kPatterns; ++which) pattern(which, false);
    whole_reads();
    replaced_content();
    small_maximum();
    random_scopes();
    std::printf("test_dangling_reports: PASS\n");
    return 0;
}
