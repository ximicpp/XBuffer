// Proxy writes and the touch log (xbuffer_proxy.hpp, docs/DELTA_SYNC.md).
//
// Once a buffer keeps a touch log (its first touched_only delta, or a
// baseline with XDeltaRecord::touches), every proxy write touches what it
// changed: the bytes it wrote, a container's head, the elements it wrote or
// shifted, a block that replaced the old one, the blocks a fresh non-plain
// element reaches. Random proxy operations of every kind (scalars,
// optionals, variants, strings, plain and non-plain vectors, sets and maps,
// element and keyed proxies, batch scopes) run on buffers of several
// storage kinds: relocating from 4 KiB, a movable slot, a pinned VM range, a
// tight maximum (failures, relayout at the maximum), the default and fitted
// (a slot by content, moved as it grows). After
// every step:
//   - a touches delta (it carries only the touched bytes, no copy is kept)
//     brings its replica to the source's payload and holes: a write that
//     was not touched would be missing there;
//   - a touched_only delta equals the delta of a whole comparison over the
//     same stream, compares no more, and brings its replica to the source.
// Over the run the touched_only deltas compare far less than the whole
// comparisons (the log is kept across growth moves). Fixed cases: a proxy
// made before the log existed touches; a growth move keeps the log (the next
// touched_only delta compares less than a whole comparison); batch touches
// the whole object; after stop_delta_tracking proxy writes still work and the
// next log starts over. No try/catch: also built as test_proxy_touch_noexc.
//
//   test_proxy_touch [steps] [first-seed]     (default 700 steps per storage kind)
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include "xbuffer.hpp"
using namespace xbuffer;

namespace ptouch {
struct Item {
    std::int32_t id{0};
    std::int32_t qty{0};
};
struct Hit {
    std::int32_t dmg{0};
    std::int32_t src{0};
};
struct Heal {
    std::int64_t hp{0};
};
struct Player {
    std::int32_t id{0};
    std::int32_t level{0};
    XString name;
    XVector<std::int32_t> items;
    XOptional<std::int32_t> rank;
    XOptional<XString> tag;
    XVariant<Hit, Heal> last;
};
struct Root {
    XVector<std::int32_t> ints;
    XVector<Item> bag;
    XVector<Player> players;
    XVector<XString> notes;
    XMap<std::int32_t, std::int32_t> scores;
    XMap<std::int32_t, XString> names;
    XMap<XString, std::int32_t> by_name;
    XSet<std::int32_t> ids;
    XSet<XString> words;
    XString title;
    std::int64_t counter{0};
    XOptional<std::int64_t> best;
    XVariant<Hit, Heal> ev;
};
} // namespace ptouch
XBUFFER_RECORD(ptouch::Item, id, qty)
XBUFFER_RECORD(ptouch::Hit, dmg, src)
XBUFFER_RECORD(ptouch::Heal, hp)
XBUFFER_RECORD(ptouch::Player, id, level, name, items, rank, tag, last)
XBUFFER_RECORD(ptouch::Root, ints, bag, players, notes, scores, names, by_name, ids, words, title, counter, best, ev)
XBUFFER_REGISTER_SCHEMA_NAME(ptouch::Root, "test.proxy_touch.Root")

namespace {
using ptouch::Heal;
using ptouch::Hit;
using ptouch::Item;
using ptouch::Player;
using ptouch::Root;
using Buffer = XBuffer<Root>;

int g_failures = 0;
std::uint64_t g_seed = 0;
int g_step = 0;
const char* g_kind = "";
const char* g_op = "";
#define REQUIRE(c)                                                                                       \
    do {                                                                                                 \
        if (!(c)) {                                                                                      \
            std::fprintf(stderr, "FAIL %s seed %llu step %d op %s: %s:%d: %s\n", g_kind,                \
                         (unsigned long long)g_seed, g_step, g_op, __FILE__, __LINE__, #c);              \
            ++g_failures;                                                                                \
            return;                                                                                      \
        }                                                                                                \
    } while (0)

constexpr std::size_t kReplicaMax = std::size_t(1) << 23;

std::string payload_of(const Buffer& b) {
    const auto* sm = b.raw().arena();
    return std::string(static_cast<const char*>(b.raw().get_address()), static_cast<std::size_t>(sm->used_end));
}
std::vector<std::pair<std::uint32_t, std::uint32_t>> holes_of(const Buffer& b) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    b.raw().for_each_free_block([&](XBufferCore::WireHole h) { out.emplace_back(h.offset, h.bytes); });
    std::sort(out.begin(), out.end());
    return out;
}
bool same_image(const Buffer& a, const Buffer& b) { return payload_of(a) == payload_of(b) && holes_of(a) == holes_of(b); }

Buffer replica() {
    return Buffer{XUntypedBuffer(4096, XUntypedBuffer::maximum_capacity(kReplicaMax).with_growth(XGrowPolicy::Automatic))};
}

struct Totals {
    std::size_t steps = 0, ops = 0, failed = 0, touches_deltas = 0, touched_deltas = 0, shorter = 0;
    std::uint64_t compared_touched = 0, compared_whole = 0, touches_bytes = 0;
} totals;

// One source and its three receivers: a touches stream (xb -> rx), a
// touched_only stream (tb -> rt) and a whole comparison of the same stream
// (wb, whose deltas must equal tb's).
struct Stream {
    Buffer src;
    XDeltaBaseline xb{XDeltaRecord::touches}, tb, wb;
    Buffer rx = replica(), rt = replica();
    XDeltaCursor xcur, tcur;

    Stream(Buffer b, std::uint64_t seed) : src(std::move(b)), tb(seed * 2 + 1), wb(seed * 2 + 1) {}

    // Sends and applies both streams; the replicas must equal the source.
    void sync() {
        if (!src.ok()) src.clear_error();
        std::string dx = "stale";
        const auto sx = src.save_delta_into(dx, xb);
        REQUIRE(src.ok());
        if (!sx.empty) {
            ++totals.touches_deltas;
            totals.touches_bytes += dx.size();
            const auto r = rx.raw().template try_apply_delta_verified<Root>(dx, xcur);
            if (!r) std::fprintf(stderr, "  touches delta rejected: %s\n", r.error().message.c_str());
            REQUIRE(bool(r));
        }
        REQUIRE(same_image(src, rx));

        XDeltaOptions whole;
        XDeltaOptions touched;
        touched.touched_only = true;
        std::string dt = "stale", dw = "stale";
        const auto st = src.save_delta_into(dt, tb, touched);
        const auto sw = src.save_delta_into(dw, wb, whole);
        REQUIRE(dt == dw && st.empty == sw.empty && st.key == sw.key && st.blocks == sw.blocks);
        REQUIRE(st.compared_bytes <= sw.compared_bytes);
        totals.compared_touched += st.compared_bytes;
        totals.compared_whole += sw.compared_bytes;
        totals.shorter += st.compared_bytes < sw.compared_bytes;
        if (!st.empty) {
            ++totals.touched_deltas;
            const auto r = rt.raw().template try_apply_delta_verified<Root>(dt, tcur);
            if (!r) std::fprintf(stderr, "  touched_only delta rejected: %s\n", r.error().message.c_str());
            REQUIRE(bool(r));
        }
        REQUIRE(same_image(src, rt));
    }
};

std::string text(std::mt19937_64& rng) {
    // Short (inline) and long (a block of their own).
    const std::size_t len = rng() % 4 == 0 ? rng() % 300 : rng() % 20;
    std::string s(len, 'a');
    for (auto& c : s) c = char('a' + rng() % 26);
    return s;
}

class Fuzz {
public:
    Fuzz(Stream& s, std::uint64_t seed) : s_(s), rng_(seed) {}

    void run(int steps) {
        for (g_step = 0; g_step < steps && g_failures == 0; ++g_step) {
            const int ops = 1 + int(pick(3));
            for (int i = 0; i < ops && g_failures == 0; ++i) {
                op();
                ++totals.ops;
                if (!s_.src.ok()) {
                    ++totals.failed;
                    s_.src.clear_error();
                }
            }
            g_op = "sync";
            s_.sync();
            ++totals.steps;
        }
    }

private:
    Stream& s_;
    std::mt19937_64 rng_;
    std::vector<std::int32_t> scratch_;

    std::uint32_t pick(std::uint32_t n) { return n ? std::uint32_t(rng_() % n) : 0u; }
    bool chance(int percent) { return int(rng_() % 100) < percent; }
    std::int32_t value() { return std::int32_t(rng_() % 2000000) - 1000000; }
    void fill_scratch(std::uint32_t n) {
        scratch_.resize(n);
        for (auto& v : scratch_) v = value();
    }

    void op() {
        const std::uint32_t k = pick(100);
        if (k < 8) return op_ints_grow();
        if (k < 14) return op_ints_change();
        if (k < 19) return op_bag();
        if (k < 30) return op_player_add();
        if (k < 44) return op_player_change();
        if (k < 49) return op_players_shape();
        if (k < 56) return op_notes();
        if (k < 63) return op_scores();
        if (k < 70) return op_names();
        if (k < 75) return op_ids_words();
        if (k < 80) return op_title();
        if (k < 87) return op_scalars();
        if (k < 92) return op_batch();
        if (k < 94) return op_whole_buffer();
        return op_ints_grow();
    }

    void op_ints_grow() {
        g_op = "ints_grow";
        auto ints = s_.src.root().ints();
        switch (pick(4)) {
            case 0:
                for (std::uint32_t n = 1 + pick(60); n > 0; --n) (void)ints.push_back(value());
                break;
            case 1:
                fill_scratch(pick(chance(10) ? 6000 : 300));
                (void)ints.append(std::span<const std::int32_t>(scratch_));
                break;
            case 2:
                (void)ints.append(pick(400), value());
                break;
            default:
                fill_scratch(pick(chance(10) ? 6000 : 300));
                (void)ints.assign(std::span<const std::int32_t>(scratch_));
                break;
        }
    }

    void op_ints_change() {
        g_op = "ints_change";
        auto ints = s_.src.root().ints();
        const std::uint32_t n = ints.size();
        switch (pick(8)) {
            case 0: if (n) (void)ints.set(pick(n), value()); break;
            case 1: if (n) (void)ints.erase(pick(n)); break;
            case 2: (void)ints.insert(pick(n + 1), value()); break;
            case 3: ints.pop_back(); break;
            case 4: (void)ints.resize(pick(n + 200)); break;
            case 5: (void)ints.reserve(n + pick(500)); break;
            case 6: if (chance(20)) ints.clear(); break;
            default: if (n) ints[pick(n)] += 3; break;
        }
    }

    void op_bag() {
        g_op = "bag";
        auto bag = s_.src.root().bag();
        const std::uint32_t n = bag.size();
        switch (pick(5)) {
            case 0: {
                auto it = bag.emplace_back();
                (void)it.id().set(value());
                it.qty() += 2;
                break;
            }
            case 1: if (n) (void)bag.set(pick(n), Item{value(), value()}); break;
            case 2: if (n) (void)bag.erase(pick(n)); break;
            case 3: (void)bag.push_back(Item{value(), 1}); break;
            default: (void)bag.emplace_n(pick(30)); break;
        }
    }

    void op_player_add() {
        g_op = "player_add";
        auto players = s_.src.root().players();
        auto p = players.emplace_back();
        if (!p.valid()) return;
        (void)p.id().set(value());
        p.level() += 1;
        (void)p.name().assign(text(rng_));
        auto items = p.items();
        for (std::uint32_t k = pick(20); k > 0; --k) (void)items.push_back(value());
        if (chance(50)) (void)p.rank().set(value());
        if (chance(40)) (void)p.tag().emplace().assign(text(rng_));
        if (chance(50)) (void)p.last().emplace<Hit>(value(), value());
    }

    void op_player_change() {
        g_op = "player_change";
        auto players = s_.src.root().players();
        const std::uint32_t n = players.size();
        if (!n) return op_player_add();
        auto p = players[pick(n)];
        switch (pick(12)) {
            case 0: (void)p.name().assign(text(rng_)); break;
            case 1: (void)p.name().append(text(rng_)); break;
            case 2: p.name().clear(); break;
            case 3: {
                fill_scratch(pick(chance(10) ? 2000 : 100));
                (void)p.items().append(std::span<const std::int32_t>(scratch_));
                break;
            }
            case 4: {
                auto items = p.items();
                if (items.size()) (void)items.erase(pick(items.size()));
                else (void)items.insert(0, value());
                break;
            }
            case 5: {
                auto rank = p.rank();
                if (chance(30)) rank.reset();
                else if (rank.has_value()) rank.value() += 7;
                else rank = value();
                break;
            }
            case 6: {
                auto tag = p.tag();
                if (chance(35)) tag.reset();
                else if (tag.has_value() && chance(50)) (void)tag.value().append(text(rng_));
                else (void)tag.emplace().assign(text(rng_));
                break;
            }
            case 7: {
                auto last = p.last();
                if (chance(25)) last.reset();
                else if (chance(50)) (void)last.emplace<Heal>(std::int64_t(value()));
                else {
                    auto hit = last.emplace<Hit>();
                    (void)hit.dmg().set(value());
                }
                break;
            }
            case 8: p.level() = value(); break;
            case 9: (void)p.items().assign(std::span<const std::int32_t>(scratch_.data(), std::min<std::size_t>(scratch_.size(), pick(50)))); break;
            case 10: p.items().clear(); break;
            default: {
                auto last = p.last();
                if (last.holds<Hit>()) last.get<Hit>().src() += 1;
                else (void)last.emplace<Hit>();
                break;
            }
        }
    }

    void op_players_shape() {
        g_op = "players_shape";
        auto players = s_.src.root().players();
        const std::uint32_t n = players.size();
        switch (pick(6)) {
            case 0: if (n) (void)players.erase(pick(n)); break;
            case 1: players.pop_back(); break;
            case 2: (void)players.resize(pick(n + 8)); break;
            case 3: (void)players.reserve(n + pick(40)); break;
            case 4: if (chance(15)) players.clear(); break;
            default: {
                // A copy of another element of the same buffer.
                if (n) (void)players.push_back(players[pick(n)]);
                break;
            }
        }
    }

    void op_notes() {
        g_op = "notes";
        auto notes = s_.src.root().notes();
        const std::uint32_t n = notes.size();
        switch (pick(6)) {
            case 0:
            case 1: (void)notes.emplace_back(std::string_view(text(rng_))); break;
            case 2: if (n) (void)notes[pick(n)].assign(text(rng_)); break;
            case 3: if (n) (void)notes.erase(pick(n)); break;
            case 4: notes.pop_back(); break;
            default: if (chance(20)) notes.clear(); else (void)notes.resize(pick(n + 4)); break;
        }
    }

    void op_scores() {
        g_op = "scores";
        auto scores = s_.src.root().scores();
        switch (pick(6)) {
            case 0:
                for (std::uint32_t k = 1 + pick(30); k > 0; --k) (void)scores.try_emplace(std::int32_t(pick(5000)), value());
                break;
            case 1: {
                std::vector<std::pair<std::int32_t, std::int32_t>> kv(pick(chance(10) ? 4000 : 200));
                for (auto& e : kv) e = {std::int32_t(pick(60000)), value()};
                (void)scores.insert(kv);
                break;
            }
            case 2: (void)scores.erase(std::int32_t(pick(5000))); break;
            case 3: (void)scores.insert_or_assign(std::int32_t(pick(5000)), value()); break;
            case 4: {
                auto v = scores.find(std::int32_t(pick(5000)));
                if (v.valid()) (void)v.set(value());
                break;
            }
            default: if (chance(20)) scores.clear(); else (void)scores.reserve(scores.size() + pick(300)); break;
        }
    }

    void op_names() {
        g_op = "names";
        auto names = s_.src.root().names();
        auto by_name = s_.src.root().by_name();
        switch (pick(7)) {
            case 0: (void)names.try_emplace(std::int32_t(pick(300)), std::string_view(text(rng_))); break;
            case 1: (void)names.insert_or_assign(std::int32_t(pick(300)), std::string_view(text(rng_))); break;
            case 2: (void)names.erase(std::int32_t(pick(300))); break;
            case 3: {
                auto v = names.find(std::int32_t(pick(300)));
                if (v.valid()) (void)(chance(50) ? v.assign(text(rng_)) : v.append(text(rng_)));
                break;
            }
            case 4: (void)by_name.try_emplace(std::string_view(text(rng_)), value()); break;
            case 5: {
                const std::string key = text(rng_);
                (void)by_name.insert_or_assign(std::string_view(key), value());
                if (chance(50)) (void)by_name.erase(std::string_view(key));
                break;
            }
            default: if (chance(15)) names.clear(); else if (chance(15)) by_name.clear(); break;
        }
    }

    void op_ids_words() {
        g_op = "ids_words";
        auto ids = s_.src.root().ids();
        auto words = s_.src.root().words();
        switch (pick(6)) {
            case 0: (void)ids.insert(std::int32_t(pick(30000))); break;
            case 1: {
                fill_scratch(pick(chance(10) ? 4000 : 100));
                for (auto& v : scratch_) v = std::int32_t(std::uint32_t(v) % 30000u);
                (void)ids.insert(std::span<const std::int32_t>(scratch_));
                break;
            }
            case 2: (void)ids.erase(std::int32_t(pick(30000))); break;
            case 3: (void)words.insert(std::string_view(text(rng_))); break;
            case 4: {
                const std::string w = text(rng_);
                (void)words.insert(std::string_view(w));
                (void)words.erase(std::string_view(w));
                break;
            }
            default: if (chance(20)) ids.clear(); else if (chance(20)) words.clear(); break;
        }
    }

    void op_title() {
        g_op = "title";
        auto title = s_.src.root().title();
        switch (pick(3)) {
            case 0: (void)title.assign(text(rng_)); break;
            case 1: (void)title.append(text(rng_)); break;
            default: title.clear(); break;
        }
    }

    void op_scalars() {
        g_op = "scalars";
        auto r = s_.src.root();
        switch (pick(6)) {
            case 0: r.counter() += value(); break;
            case 1: (void)r.counter().update([&](std::int64_t& c) { c ^= 0x5a5a; }); break;
            case 2: (void)r.best().set(std::int64_t(value())); break;
            case 3: r.best().reset(); break;
            case 4: (void)r.ev().emplace<Heal>(std::int64_t(value())); break;
            default: if (r.ev().holds<Heal>()) r.ev().get<Heal>().hp() += 1; else r.ev().reset(); break;
        }
    }

    // A plain reference under a pin scope: the whole object is touched.
    void op_batch() {
        g_op = "batch";
        auto players = s_.src.root().players();
        const std::uint32_t n = players.size();
        const std::string name = text(rng_);
        const std::int32_t v = value();
        if (n && chance(70)) {
            (void)players[pick(n)].batch([&](Player& p) {
                p.level += 1;
                p.name = name;
                if (p.items.size() < p.items.capacity()) p.items.push_back(v);
            }, name.size() + 64);
        } else {
            (void)s_.src.root().batch([&](Root& r) {
                r.counter += 1;
                if (!r.ints.empty()) r.ints[0] = v;
                r.title = name;
            }, name.size() + 64);
        }
    }

    // Whole-buffer operations: the log starts over (the next touched_only
    // delta compares everything) and the next proxy writes touch again.
    void op_whole_buffer() {
        g_op = "whole_buffer";
        if (chance(60)) {
            (void)s_.src.relayout();
        } else {
            Buffer copy = s_.src.clone();
            s_.src.raw().swap(copy.raw());
        }
    }
};

// ---- fixed cases ----------------------------------------------------------------

// A proxy made before the buffer had a touch log touches once there is one.
void case_proxy_before_log() {
    g_kind = "fixed";
    g_op = "proxy_before_log";
    Stream s(Buffer::create(4096, XUntypedBuffer::maximum_capacity(std::size_t(1) << 22).with_growth(XGrowPolicy::Automatic)), 7);
    auto ints = s.src.root().ints();
    auto title = s.src.root().title();
    REQUIRE(ints.push_back(1) && title.assign("before"));
    s.sync();  // the first deltas make the log (key deltas)
    REQUIRE(ints.push_back(2) && title.assign("a title long enough for a block of its own, after the log"));
    s.sync();
    REQUIRE(ints.size() == 2u && s.rx.root().ints().size() == 2u && s.rx.root().title() == title.copy());
}

// A growth move keeps the log: the delta right after a proxy write that moved
// the storage compares only what was touched (and equals a whole comparison).
void case_move_keeps_log() {
    g_kind = "fixed";
    g_op = "move_keeps_log";
    Stream s(Buffer::create(4096, relocating()), 9);
    auto notes = s.src.root().notes();
    REQUIRE(notes.reserve(4000));
    s.sync();
    s.sync();
    const std::string note(300, 'n');
    std::size_t moves = 0;
    for (int i = 0; i < 4000 && moves < 3; ++i) {
        const void* before = s.src.raw().get_address();
        REQUIRE(notes.emplace_back(std::string_view(note)).valid());
        if (s.src.raw().get_address() == before) {
            if (i % 50 == 0) s.sync();
            continue;
        }
        ++moves;
        XDeltaOptions touched;
        touched.touched_only = true;
        std::string dt, dw;
        const auto st = s.src.save_delta_into(dt, s.tb, touched);
        const auto sw = s.src.save_delta_into(dw, s.wb);
        REQUIRE(dt == dw && !st.empty && !st.key);
        if (!(st.compared_bytes * 8 < sw.compared_bytes))
            std::fprintf(stderr, "  after the move: touched_only compared %llu, whole %llu\n",
                         (unsigned long long)st.compared_bytes, (unsigned long long)sw.compared_bytes);
        REQUIRE(st.compared_bytes * 8 < sw.compared_bytes);
        REQUIRE(bool(s.rt.raw().template try_apply_delta_verified<Root>(dt, s.tcur)) && same_image(s.src, s.rt));
        std::string dx;
        const auto sx = s.src.save_delta_into(dx, s.xb);
        REQUIRE(!sx.empty && !sx.key);
        REQUIRE(bool(s.rx.raw().template try_apply_delta_verified<Root>(dx, s.xcur)) && same_image(s.src, s.rx));
    }
    REQUIRE(moves == 3);
}

// batch touches the object and every block it reaches.
void case_batch() {
    g_kind = "fixed";
    g_op = "batch";
    Stream s(Buffer::create(4096, XUntypedBuffer::maximum_capacity(std::size_t(1) << 22).with_growth(XGrowPolicy::Automatic)), 11);
    auto players = s.src.root().players();
    for (int i = 0; i < 5; ++i) REQUIRE(players.emplace_back().name().assign("player " + std::to_string(i)));
    s.sync();
    s.sync();
    REQUIRE(players[2].batch([](Player& p) {
        p.level = 42;
        p.name = "a name long enough to take a block of its own inside the batch scope";
    }, 256));
    s.sync();
    REQUIRE(s.rx.root().players()[2].level().get() == 42);
}

// After stop_delta_tracking proxies write without touching; the next
// touched_only delta makes a new log and compares everything.
void case_stop_tracking() {
    g_kind = "fixed";
    g_op = "stop_tracking";
    Stream s(Buffer::create(4096, XUntypedBuffer::maximum_capacity(std::size_t(1) << 22).with_growth(XGrowPolicy::Automatic)), 13);
    auto ints = s.src.root().ints();
    REQUIRE(ints.push_back(1));
    s.sync();
    s.src.stop_delta_tracking();
    REQUIRE(ints.push_back(2) && s.src.root().title().assign("after stop"));
    XDeltaOptions touched;
    touched.touched_only = true;
    std::string dt, dw;
    const auto st = s.src.save_delta_into(dt, s.tb, touched);
    const auto sw = s.src.save_delta_into(dw, s.wb);
    REQUIRE(dt == dw && st.compared_bytes == sw.compared_bytes);
    REQUIRE(bool(s.rt.raw().template try_apply_delta_verified<Root>(dt, s.tcur)) && same_image(s.src, s.rt));
    REQUIRE(ints.push_back(3));
    s.xb.reset();  // its stream ended with the log: a key delta next
    s.sync();
    REQUIRE(s.rx.root().ints().size() == 3u);
}

struct Kind {
    const char* name;
    Buffer (*make)();
};
const Kind kKinds[] = {
    {"relocating", [] { return Buffer::create(4096, relocating()); }},
    {"movable", [] {
         return Buffer::create(4096, XUntypedBuffer::maximum_capacity(std::size_t(1) << 22)
                                         .with_growth(XGrowPolicy::Explicit)
                                         .with_storage(XStorage::Movable));
     }},
    {"pinned", [] {
         return Buffer::create(4096, XUntypedBuffer::maximum_capacity(std::size_t(1) << 22)
                                         .with_growth(XGrowPolicy::Automatic)
                                         .with_storage(XStorage::Pinned));
     }},
    {"tight", [] {
         return Buffer::create(4096, XUntypedBuffer::maximum_capacity(24 * 1024).with_growth(XGrowPolicy::Automatic));
     }},
    {"default", [] { return Buffer::create(4096); }},
    {"fitted", [] { return Buffer::create(4096, fitted(std::size_t(1) << 22)); }},
};

} // namespace

int main(int argc, char** argv) {
    const int steps = argc > 1 ? std::atoi(argv[1]) : 700;
    const std::uint64_t first = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1;
    case_proxy_before_log();
    case_move_keeps_log();
    case_batch();
    case_stop_tracking();
    std::uint64_t seed = first;
    for (const Kind& k : kKinds) {
        if (g_failures) break;
        g_kind = k.name;
        g_seed = seed;
        Stream s(k.make(), seed);
        Fuzz(s, seed).run(steps);
        ++seed;
    }
    if (g_failures == 0) {
        // The log is kept and proxies touch precisely: touched_only deltas
        // compare far less than whole comparisons over the same stream.
        if (!(totals.compared_touched * 3 < totals.compared_whole && totals.shorter * 2 > totals.steps)) {
            std::fprintf(stderr, "FAIL touched_only compared %llu of %llu bytes, shorter in %zu of %zu steps\n",
                         (unsigned long long)totals.compared_touched, (unsigned long long)totals.compared_whole,
                         totals.shorter, totals.steps);
            ++g_failures;
        }
    }
    std::printf("test_proxy_touch: %zu steps, %zu ops (%zu failed), %zu touches deltas (%llu bytes), "
                "%zu touched_only deltas comparing %llu of %llu bytes (shorter in %zu steps)%s\n",
                totals.steps, totals.ops, totals.failed, totals.touches_deltas,
                (unsigned long long)totals.touches_bytes, totals.touched_deltas,
                (unsigned long long)totals.compared_touched, (unsigned long long)totals.compared_whole, totals.shorter,
                g_failures ? " FAILED" : "");
    return g_failures ? 1 : 0;
}
