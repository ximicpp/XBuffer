// A write that needs longer storage lays the content out first when free
// blocks are at least half of the used bytes (XBufferCore::layout_pays), so an
// object of steady size stays within a few times its content however long it is
// changed.
//   - steady churn (lists of up to 20, 200 and 1,000 ids, strings of up to
//     2,000 characters), through proxies, edit() and edit(f, growth): over the
//     second half of the writes at most 3 times the content on average (4 for
//     the short lists) and 4 times at the peak; the content is a std model's;
//   - a 128 KiB maximum takes 100,000 writes without a failure;
//   - a proxy write does it from half free on and not below, on every storage;
//     proxies stay valid, arguments may lie in the buffer, and the storage's
//     length goes back to about twice the content;
//   - not on a buffer created with XStorage::Pinned, on a replica that
//     follows deltas, and for a root type relayout() does not take;
//   - edit(f, growth) and a proxy batch do it at the entry; a scope that grew
//     at its end, never inside, where plain references stay; a scope on a slot
//     it outgrew goes back into the slot;
//   - a transaction that grew does it at the commit, never inside, and a
//     rollback leaves the image as it was;
//   - when the layout fails (no host memory, a storage failure) the storage
//     grows and nothing is lost;
//   - delta streams across it give every receiver the sender's content.
// Built with and without exceptions, and with XBUFFER_STRESS_LAYOUT, where any
// free block is enough (test_layout_before_growth_layout).
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"
#include "support/checked_delta.hpp"

#if !XBUFFER_NO_EXCEPTIONS
#include "host_failpoint.hpp"
#endif

#include <algorithm>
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

namespace lg {
struct Unit {
    std::int32_t id{};
    xo::XString text;
    xo::XVector<std::int32_t> ids;
};
struct World {
    std::int64_t tick{};
    xo::XVector<Unit> units;
};
// The same without a schema name: relayout() does not take it.
struct Local {
    std::int64_t tick{};
    xo::XVector<Unit> units;
};
} // namespace lg
XBUFFER_RECORD(lg::Unit, id, text, ids)
XBUFFER_RECORD(lg::World, tick, units)
XBUFFER_RECORD(lg::Local, tick, units)
XBUFFER_REGISTER_SCHEMA_NAME(lg::World, "test.layout_before_growth.World")

namespace {
using lg::Unit;
using lg::World;
using Buffer = xo::XBuffer<World>;

#if defined(XBUFFER_STRESS_LAYOUT)
constexpr bool kStress = true;
#else
constexpr bool kStress = false;
#endif

[[noreturn]] void fail(const std::string& message) {
    std::fprintf(stderr, "test_layout_before_growth FAILED: %s\n", message.c_str());
    std::exit(1);
}
void need(bool ok, const std::string& what) {
    if (!ok) fail(what);
}

struct MUnit {
    std::int32_t id = 0;
    std::string text;
    std::vector<std::int32_t> ids;
    bool operator==(const MUnit&) const = default;
};
using Model = std::vector<MUnit>;
template <class Root>
Model model_of(const Root& w) {
    Model m;
    for (const Unit& u : w.units) m.push_back({u.id, std::string(u.text.view()), {u.ids.begin(), u.ids.end()}});
    return m;
}
template <class B>
void same(B& b, const Model& m, const std::string& what) {
    need(b.ok(), what + ": " + xo::to_string(b.error()));
    need(model_of(b.plain_root()) == m, what + ": content");
    need(b.raw().arena()->used_end <= b.raw().get_size(), what + ": used bytes past the length");
}

template <class B>
std::uint32_t used_of(const B& b) { return b.raw().arena()->used_end; }
template <class B>
std::uint32_t free_of(const B& b) { return b.raw().inband_free_bytes(); }
std::size_t content_of(Buffer& b) { return b.try_save_compact(xo::XCompactOptions{.slack_div = 0})->size(); }

// ---- objects of steady size -------------------------------------------

struct Kind {
    const char* name;
    unsigned ids, text;  // the longest list and string
    double mean;         // the bound of used bytes over content
};
constexpr Kind kKinds[] = {{"lists of 0-20 ids", 20, 0, 4.0},
                           {"lists of 0-200 ids", 200, 0, 3.0},
                           {"lists of 0-1000 ids", 1000, 0, 3.0},
                           {"strings of 0-2000 characters", 0, 2000, 3.0}};
enum class How { proxies, edits, edits_with_growth };
constexpr How kHow[] = {How::proxies, How::edits, How::edits_with_growth};
constexpr const char* kHowNames[] = {"proxies", "edit()", "edit(f, growth)"};

struct Churn {
    Kind kind;
    std::mt19937 rng;
    std::string text;
    std::vector<std::int32_t> ids;
    // One write: a unit's list or string replaced, one time in four a unit
    // replaced by a new one before it.
    void step(Buffer& b, Model& m, How how, int k) {
        const auto i = rng() % m.size();
        const bool replace = rng() % 4 == 0;
        if (kind.text != 0) text.assign(rng() % kind.text, static_cast<char>('a' + k % 26));
        else ids.assign(rng() % kind.ids, k);
        if (how == How::proxies) {
            auto units = b.root().units();
            if (replace) {
                units.erase(i);
                units.emplace_back();
            }
            if (kind.text != 0) units[i].text() = text;
            else units[i].ids().assign(ids);
        } else {
            if (replace) need(b.edit([&](World& w) {
                w.units.erase(w.units.begin() + static_cast<std::ptrdiff_t>(i));
                w.units.emplace_back();
            }), "edit()");
            need(b.edit([&](World& w) {
                if (kind.text != 0) w.units[i].text = text;
                else w.units[i].ids.assign(ids.begin(), ids.end());
            }, how == How::edits ? 0 : text.size() + ids.size() * 4 + 64), "edit()");
        }
        if (replace) {
            m.erase(m.begin() + static_cast<std::ptrdiff_t>(i));
            m.emplace_back();
        }
        if (kind.text != 0) m[i].text = text;
        else m[i].ids = ids;
    }
};
Buffer world_of(std::size_t units, std::size_t maximum, Model& m) {
    auto b = Buffer::create(std::size_t(4096), xo::maximum_capacity(maximum));
    auto list = b.root().units();
    for (std::size_t i = 0; i < units; ++i) list.emplace_back();
    m.assign(units, {});
    return b;
}

void steady() {
    constexpr int writes = 40000;
    for (const Kind& kind : kKinds) {
        for (const How how : kHow) {
            const std::string what = std::string(kind.name) + ", " + kHowNames[static_cast<int>(how)];
            Model m;
            auto b = world_of(64, std::size_t(256) << 20, m);
            Churn churn{kind, std::mt19937(5), {}, {}};
            double sum = 0;
            std::size_t peak = 0, content = 0;
            for (int k = 0; k < writes; ++k) {
                churn.step(b, m, how, k);
                if (k < writes / 2) continue;
                sum += used_of(b);
                peak = std::max<std::size_t>(peak, used_of(b));
                if (k % 500 == 0) content = std::max(content, content_of(b));
            }
            same(b, m, what);
            const double mean = sum / (writes / 2) / static_cast<double>(content);
            const double top = static_cast<double>(peak) / static_cast<double>(content);
            std::printf("  %-28s %-15s content %6zu, used %.2f times on average, %.2f at the peak\n", kind.name,
                        kHowNames[static_cast<int>(how)], content, mean, top);
            need(mean <= kind.mean && top <= 4.0, what + ": used bytes over the bound");
        }
    }
}

void small_maximum() {
    Model m;
    auto b = world_of(64, std::size_t(128) << 10, m);
    Churn churn{kKinds[1], std::mt19937(3), {}, {}};
    for (int k = 0; k < 100000; ++k) {
        churn.step(b, m, How::proxies, k);
        need(b.ok(), "a 128 KiB maximum: write " + std::to_string(k) + ": " + xo::to_string(b.error()));
    }
    same(b, m, "a 128 KiB maximum");
}

// ---- one write ---------------------------------------------------------

constexpr std::size_t kUnits = 40;
std::string text_of(std::size_t i) { return std::string(500, static_cast<char>('a' + i % 26)); }
// Bytes no free block of a prepared buffer holds.
const std::string kLong(3000, 'L');

// 40 units of 500 characters, then the last `gone` erased, and the length cut
// to the used bytes: the next block needs longer storage. The free blocks are
// under a third of the used bytes at 10 gone and over two thirds at 32.
template <class B>
Model prepare(B& b, std::size_t gone) {
    auto units = b.root().units();
    need(units.reserve(kUnits), "prepare: units");
    for (std::size_t i = 0; i < kUnits; ++i) {
        auto u = units.emplace_back();
        u.id() = static_cast<std::int32_t>(i);
        need(u.text().assign(text_of(i)), "prepare: text");
    }
    for (std::size_t i = 0; i < gone; ++i) units.erase(units.size() - 1);
    b.raw().shrink_to_fit();
    const auto free = free_of(b), used = used_of(b);
    need(gone == 10 ? free != 0 && free * 3 < used : free * 3 > used * 2, "prepare: free blocks");
    return model_of(b.plain_root());
}
xo::MaximumCapacity roomy() { return xo::maximum_capacity(std::size_t(4) << 20); }

void one_write() {
    const struct {
        const char* name;
        std::size_t initial;
        xo::MaximumCapacity cap;
    } storages[] = {{"default", 4096, roomy()},
                    {"default, past the largest slot", xo::XBufferCore::SLOT_MAX + 1, roomy()},
                    {"Automatic", 4096, roomy().with_growth(xo::XGrowPolicy::Automatic)},
                    {"Explicit", 4096, roomy().with_growth(xo::XGrowPolicy::Explicit)},
                    {"Relocating", 4096, xo::relocating(std::size_t(4) << 20)}};
    for (const auto& s : storages) {
        for (const std::size_t gone : {std::size_t(10), std::size_t(32)}) {
            const std::string what = std::string(s.name) + ", " + std::to_string(gone) + " units erased";
            auto b = Buffer::create(s.initial, s.cap);
            Model m = prepare(b, gone);
            const auto before = used_of(b);
            auto kept = b.root().units()[3];
            need(b.root().units()[1].text().assign(kLong), what + ": the write");
            m[1].text = kLong;
            same(b, m, what);
            need(kept.id().get() == 3 && kept.text().copy() == text_of(3), what + ": a proxy taken before");
            if (gone == 32 || kStress) {
                need(free_of(b) == 0 && (gone == 10 || used_of(b) < before), what + ": not laid out");
                need(b.raw().get_size() <= used_of(b) * 2u + kLong.size() + 8u, what + ": the length");
            } else {
                need(free_of(b) != 0 && used_of(b) > before, what + ": laid out");
            }
            // An argument in the buffer, read from where it was.
            b.root().units().erase(4);
            m.erase(m.begin() + 4);
            for (int i = 0; i < 3; ++i) {
                auto units = b.root().units();
                need(units.emplace_back().text().assign(std::string(9000, 'x')), what + ": free blocks again");
                units.erase(units.size() - 1);
                b.raw().shrink_to_fit();
                need(b.root().units()[2].text().append(b.plain_root().units[2].text.view()),
                     what + ": a string appended to itself");
                m[2].text += m[2].text;
                same(b, m, what + ": arguments in the buffer");
            }
        }
    }
}

// A plain reference taken outside scopes, or the sender's layout, would break.
void not_there() {
    auto pinned = Buffer::create(4096, roomy().with_storage(xo::XStorage::Pinned));
    Model m = prepare(pinned, 32);
    const Unit& plain = pinned.plain_root().units[3];
    const auto freed = free_of(pinned);
    const auto epoch = pinned.raw().epoch();
    need(pinned.root().units()[1].text().assign(kLong), "Pinned: the write");
    m[1].text = kLong;
    same(pinned, m, "Pinned");
    need(plain.text.view() == text_of(3) && free_of(pinned) >= freed && pinned.raw().epoch() == epoch,
         "Pinned: laid out");
    need(pinned.edit([&](World& w) { w.units[2].text.assign(kLong + kLong); }) && free_of(pinned) >= freed,
         "Pinned: laid out by a scope");

    auto local = xo::XBuffer<lg::Local>::create(4096, roomy());
    Model l = prepare(local, 32);
    need(local.root().units()[1].text().assign(kLong), "no schema name: the write");
    l[1].text = kLong;
    same(local, l, "no schema name");
    need(free_of(local) != 0, "no schema name: laid out");

    // The first delta carries the whole image, holes included; the replica
    // then grows by a write of its own.
    auto sender = Buffer::create(4096, roomy()), replica = Buffer::create(4096, roomy());
    Model s = prepare(sender, 32);
    xo::XDeltaBaseline baseline;
    xo::XDeltaCursor cursor;
    for (int i = 0; i < 2; ++i) {
        sender.root().tick() = i;
        const auto delta = xo::try_save_delta(sender, baseline);
        need(delta && xbuffer_test::apply_checked(replica, xo::XByteView(*delta), cursor).has_value(),
             "replica: a delta");
    }
    replica.raw().shrink_to_fit();
    const auto holes = free_of(replica);
    need(holes * 2 >= used_of(replica), "replica: its sender's free blocks");
    need(replica.root().units()[1].text().assign(kLong), "replica: the write");
    s[1].text = kLong;
    same(replica, s, "replica");
    need(free_of(replica) >= holes, "replica: laid out");
}

// ---- scopes ------------------------------------------------------------

void scopes() {
    for (const std::size_t gone : {std::size_t(10), std::size_t(32)}) {
        const bool lays_out = gone == 32 || kStress;
        const std::string what = "a scope, " + std::to_string(gone) + " units erased";
        auto b = Buffer::create(4096, roomy());
        Model m = prepare(b, gone);
        const auto epoch = b.raw().epoch();
        // It does not grow: nothing to ask.
        need(b.edit([&](World& w) { w.units[0].id = 0; }) && b.raw().epoch() == epoch && free_of(b) != 0,
             what + ": without growth");
        // It grows, in the slot or past it (the second round): nothing moves
        // until its end, a nested scope's end included.
        for (int round = 0; round < 2; ++round) {
            const std::size_t text = round == 0 ? 3000 : 60000;
            auto slot = Buffer::create(4096, roomy());
            Model before = prepare(slot, gone);
            const char* const home = slot.raw().data();
            const auto reach = slot.raw().reservation_limit();
            bool split = false;
            need(slot.edit([&](World& w) {
                const Unit& third = w.units[3];
                const char* const chars = third.text.data();
                w.units[1].text.assign(std::string(3000, 'g'));
                need(slot.edit([&](World& inner) { inner.units[2].text.assign(std::string(text, 'h')); }),
                     what + ": nested");
                need(free_of(slot) != 0 && slot.raw().data() == home, what + ": laid out inside");
                need(third.text.data() == chars && third.text.view() == text_of(3), what + ": a plain reference");
                split = slot.raw().split();
                w.units.erase(w.units.begin() + 2);
            }), what + ": edit");
            need(split == (round == 1), what + ": split");
            before[1].text = std::string(3000, 'g');
            before.erase(before.begin() + 2);
            same(slot, before, what);
            if (gone == 32 || kStress || round == 1) {
                need(free_of(slot) == 0, what + ": not laid out at its end");
                need(!slot.raw().split() && slot.raw().reservation_limit() <= reach &&
                         (slot.raw().data() == home || slot.raw().reservation_limit() < reach),
                     what + ": not in its slot");
            } else {
                need(free_of(slot) != 0, what + ": laid out");
            }
        }
        // The growth named at the entry: laid out before the scope.
        need(b.edit([&](World& w) {
            need((free_of(b) == 0) == lays_out, what + ": the entry");
            w.units[1].text.assign(kLong);
        }, kLong.size() + 64), what + ": edit(f, growth)");
        m[1].text = kLong;
        same(b, m, what + ": edit(f, growth)");
        auto p = Buffer::create(4096, roomy());
        Model q = prepare(p, gone);
        need(p.root().units()[1].batch([&](Unit& u) {
            need((free_of(p) == 0) == lays_out, what + ": a batch's entry");
            u.text.assign(kLong);
        }, kLong.size() + 64), what + ": batch");
        q[1].text = kLong;
        same(p, q, what + ": batch");
        // A proxy's writes in a read() scope.
        auto r = Buffer::create(4096, roomy());
        Model n = prepare(r, gone);
        r.read([&](const World& w) {
            need(r.root().units()[1].text().assign(kLong), what + ": a write in read()");
            need(w.units[3].text.view() == text_of(3) && free_of(r) != 0, what + ": laid out inside read()");
        });
        n[1].text = kLong;
        same(r, n, what + ": read()");
        need((free_of(r) == 0) == lays_out, what + ": the end of read()");
    }
}

// ---- transactions ------------------------------------------------------

void transactions() {
    auto b = Buffer::create(4096, roomy());
    Model m = prepare(b, 32);
    const std::string image(b.raw().data(), used_of(b));
    const auto write = [&](bool keep) {
        return b.transact([&](auto root) {
            root.units()[1].text().assign(kLong);
            need(b.ok() && free_of(b) != 0, "transact: laid out inside");
            return keep;
        });
    };
    need(write(false).code() == xo::XErrc::aborted, "transact: abort");
    need(std::string(b.raw().data(), used_of(b)) == image, "transact: the image after a rollback");
    same(b, m, "transact: rolled back");
    // The growth went with it: a commit without any does not ask.
    need(b.transact([&](auto root) { root.tick() = 1; }) && free_of(b) != 0, "transact: without growth");
    b.raw().shrink_to_fit();
    need(bool(write(true)), "transact: commit");
    m[1].text = kLong;
    same(b, m, "transact: committed");
    need(free_of(b) == 0, "transact: not laid out by the commit");
}

// ---- failures ----------------------------------------------------------

// The layout fails: the storage grows as it did.
void failures() {
    using xo::detail::VmOperation;
    for (int how = 0; how < 2; ++how) {
#if XBUFFER_NO_EXCEPTIONS
        if (how == 1) break;
#endif
        const std::string cause = how == 0 ? "a storage failure" : "no host memory";
        for (int scope = 0; scope < 3; ++scope) {
            const std::string what = cause + (scope == 0 ? ", a proxy write" : scope == 1 ? ", a scope" : ", a split scope");
            auto b = Buffer::create(4096, roomy());
            Model m = prepare(b, 32);
            const auto freed = free_of(b);
            const std::string long_text = scope == 2 ? std::string(60000, 'S') : kLong;
            if (scope == 2) b.raw().shrink_to_fit();
            const auto run = [&](auto&& arm) {
                if (scope == 0) {
                    arm();
                    return b.root().units()[1].text().assign(long_text);
                }
                return b.edit([&](World& w) {
                    w.units[1].text.assign(long_text);
                    if (scope == 2) {
                        need(b.raw().split(), what + ": split");
                        w.units.erase(w.units.begin() + 1);
                    }
                    arm();
                });
            };
            bool ok = false;
            if (how == 0) {
                ok = run([] { xo::detail::fail_next_vm_operation(VmOperation::Prepare); });
                xo::detail::clear_vm_failures();
            } else {
#if !XBUFFER_NO_EXCEPTIONS
                index_host::Arm none(-1);
                ok = run([] { index_host::fail_after = 0; });
                index_host::fail_after = -1;
                need(index_host::failures == 1, what + ": not reached");
#endif
            }
            need(ok, what + ": the write");
            if (scope == 2) m.erase(m.begin() + 1);
            else m[1].text = long_text;
            same(b, m, what);
            // (The end of a split scope asks again once the parts are merged,
            // and one failure is injected.)
            const bool laid_out = free_of(b) == 0;
            need(!b.raw().split() && (kStress || scope == 2 || free_of(b) >= freed), what + ": laid out after all");
            // The next one does it.
            b.raw().shrink_to_fit();
            need(b.root().units()[2].text().assign(std::string(70000, 'n')), what + ": the next write");
            m[2].text = std::string(70000, 'n');
            same(b, m, what + ": the next write");
            need(laid_out || free_of(b) == 0, what + ": the next write lays it out");
        }
    }
}

// ---- deltas ------------------------------------------------------------

void streams() {
    for (const How how : {How::proxies, How::edits}) {
        for (const auto record : {xo::XDeltaRecord::copy, xo::XDeltaRecord::touches}) {
            // (A touches baseline needs every write recorded: proxies are.)
            if (record == xo::XDeltaRecord::touches && how != How::proxies) continue;
            Model m;
            auto b = world_of(32, std::size_t(16) << 20, m);
            Churn churn{kKinds[1], std::mt19937(9), {}, {}};
            xo::XDeltaBaseline baseline(record);
            xo::XDeltaCursor cursor;
            xo::XReceiver<xo::XLink::server_peer> rx(xo::maximum_capacity(std::size_t(16) << 20));
            Buffer replica;
            std::string delta;
            for (int k = 0; k < 6000; ++k) {
                churn.step(b, m, how, k);
                if (k % 10 != 9) continue;
                need(xo::try_save_delta_into(b, delta, baseline).has_value(), "stream: send");
                need(delta.empty() || xo::apply_delta(rx, replica, delta, cursor).has_value(), "stream: apply");
                need(model_of(replica.plain_root()) == m, "stream: content");
            }
            same(b, m, "stream: the sender");
        }
    }
}
} // namespace

int main() {
    one_write();
    not_there();
    scopes();
    transactions();
    failures();
    streams();
    small_maximum();
    steady();
    std::printf("test_layout_before_growth OK\n");
    return 0;
}
