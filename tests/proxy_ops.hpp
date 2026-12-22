// Shared by test_proxy_touch and test_transact: a schema with every kind of
// field (segmented vectors included), a source with three delta streams that
// check each delta, and random proxy operations of every kind.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
    // Small extents (64 ints, 32 items, 4 players) so that a few
    // operations cross extents, promote, add extents and double the
    // directory.
    XSegVector<std::int32_t, 256> segs;
    XSegVector<Item, 256> seg_bag;
    XSegVector<Player, 512> seg_players;
};
} // namespace ptouch
XBUFFER_RECORD(ptouch::Item, id, qty)
XBUFFER_RECORD(ptouch::Hit, dmg, src)
XBUFFER_RECORD(ptouch::Heal, hp)
XBUFFER_RECORD(ptouch::Player, id, level, name, items, rank, tag, last)
XBUFFER_RECORD(ptouch::Root, ints, bag, players, notes, scores, names, by_name, ids, words, title, counter, best, ev, segs,
               seg_bag, seg_players)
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
// On a failed comparison: where two images first differ.
void describe_diff(const Buffer& a, const Buffer& b) {
    const std::string pa = payload_of(a), pb = payload_of(b);
    std::size_t i = 0;
    while (i < pa.size() && i < pb.size() && pa[i] == pb[i]) ++i;
    std::fprintf(stderr, "  used %zu vs %zu, first difference at %zu, holes %zu vs %zu\n", pa.size(), pb.size(), i,
                 holes_of(a).size(), holes_of(b).size());
    for (std::size_t k = i & ~std::size_t(7); k < std::min(pa.size(), (i & ~std::size_t(7)) + 48); k += 8) {
        unsigned long long x = 0, y = 0;
        std::memcpy(&x, pa.data() + k, 8);
        std::memcpy(&y, pb.data() + k, 8);
        std::fprintf(stderr, "    %6zu: %016llx %016llx\n", k, x, y);
    }
}

Buffer replica() {
    return Buffer{XUntypedBuffer(4096, XUntypedBuffer::maximum_capacity(kReplicaMax).with_growth(XGrowPolicy::Automatic))};
}

struct Totals {
    std::size_t steps = 0, ops = 0, failed = 0, touches_deltas = 0, touched_deltas = 0, shorter = 0, table_relayouts = 0;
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

    // A buffer at its maximum can lose its free table (a retired block it
    // had no room to record) and then lack the room to rebuild it, so its
    // delta refuses (capacity_exceeded). An application compacts it then,
    // and so does the test: the streams compare everything next, as after
    // op_whole_buffer.
    void settle_free_table() {
        if (src.raw().free_table_complete()) return;
        Root* const root = detail::image_root<Root>(src.raw());
#if XBUFFER_NO_EXCEPTIONS
        if (src.raw().ensure_hole_table_v(*root)) return;
#else
        try {
            src.raw().ensure_hole_table(*root);
            return;
        } catch (const XException&) {
        }
#endif
        ++totals.table_relayouts;
        REQUIRE(src.relayout());
    }

    // Sends and applies both streams; the replicas must equal the source.
    void sync() {
        if (!src.ok()) src.clear_error();
        settle_free_table();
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
        if (!same_image(src, rx)) describe_diff(src, rx);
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
        if (!same_image(src, rt)) describe_diff(src, rt);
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

// Random proxy operations of every kind on one buffer. The state (random
// engine, scratch) is copyable: a copy replays the same operations.
class Ops {
public:
    explicit Ops(std::uint64_t seed) : rng_(seed) {}

    // One random operation on b; whole-buffer ones (relayout, clone and
    // swap) only when whole_buffer is true.
    void op(Buffer& b, bool whole_buffer = true) {
        b_ = &b;
        whole_ok_ = whole_buffer;
        op_on();
    }
    std::mt19937_64& rng() { return rng_; }

private:
    Buffer* b_ = nullptr;
    bool whole_ok_ = true;
    std::mt19937_64 rng_;
    std::vector<std::int32_t> scratch_;

    std::uint32_t pick(std::uint32_t n) { return n ? std::uint32_t(rng_() % n) : 0u; }
    bool chance(int percent) { return int(rng_() % 100) < percent; }
    std::int32_t value() { return std::int32_t(rng_() % 2000000) - 1000000; }
    void fill_scratch(std::uint32_t n) {
        scratch_.resize(n);
        for (auto& v : scratch_) v = value();
    }

    void op_on() {
        const std::uint32_t k = pick(115);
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
        if (k < 94) return whole_ok_ ? op_whole_buffer() : op_scalars();
        if (k < 100) return op_ints_grow();
        if (k < 107) return op_segs();
        if (k < 111) return op_seg_bag();
        return op_seg_players();
    }

    void op_segs() {
        g_op = "segs";
        auto segs = (*b_).root().segs();
        const std::uint32_t n = segs.size();
        switch (pick(13)) {
            case 0:
                for (std::uint32_t k = 1 + pick(150); k > 0; --k) (void)segs.push_back(value());
                break;
            case 1:
                fill_scratch(pick(chance(10) ? 3000 : 200));
                (void)segs.append(std::span<const std::int32_t>(scratch_));
                break;
            case 2: (void)segs.append(pick(300), value()); break;
            case 3:
                fill_scratch(pick(chance(10) ? 3000 : 200));
                (void)segs.assign(std::span<const std::int32_t>(scratch_));
                break;
            case 4: if (n) (void)segs.set(pick(n), value()); break;
            case 5: if (n) (void)segs.erase(pick(n)); break;
            case 6:
                for (std::uint32_t k = pick(100); k > 0; --k) segs.pop_back();
                break;
            case 7: (void)segs.resize(pick(n + 200)); break;
            case 8: (void)segs.reserve(n + pick(500)); break;
            case 9:
                if (chance(30)) segs.clear();
                else segs.shrink_to_fit();
                break;
            case 10: if (n) segs[pick(n)] += 3; break;
            case 11: {
                const std::int32_t v = value();
                (void)segs.batch([&](XSegVector<std::int32_t, 256>& s) {
                    s.for_each_chunk([&](std::span<std::int32_t> run) {
                        for (auto& x : run) x ^= v;
                    });
                });
                break;
            }
            default: {
                auto e = segs.emplace_back();
                if (e.valid()) (void)e.set(value());
                break;
            }
        }
    }

    void op_seg_bag() {
        g_op = "seg_bag";
        auto bag = (*b_).root().seg_bag();
        const std::uint32_t n = bag.size();
        switch (pick(6)) {
            case 0: {
                auto it = bag.emplace_back();
                (void)it.id().set(value());
                it.qty() += 2;
                break;
            }
            case 1: if (n) (void)bag.set(pick(n), Item{value(), value()}); break;
            case 2: if (n) (void)bag.erase(pick(n)); break;
            case 3:
                for (std::uint32_t k = 1 + pick(40); k > 0; --k) (void)bag.push_back(Item{value(), 1});
                break;
            case 4: (void)bag.emplace_n(pick(30)); break;
            default:
                for (std::uint32_t k = pick(20); k > 0; --k) bag.pop_back();
                break;
        }
    }

    void op_seg_players() {
        g_op = "seg_players";
        auto ps = (*b_).root().seg_players();
        const std::uint32_t n = ps.size();
        switch (pick(8)) {
            case 0:
            case 1: {
                auto p = ps.emplace_back();
                if (!p.valid()) return;
                (void)p.id().set(value());
                (void)p.name().assign(text(rng_));
                auto items = p.items();
                for (std::uint32_t k = pick(10); k > 0; --k) (void)items.push_back(value());
                if (chance(40)) (void)p.tag().emplace().assign(text(rng_));
                break;
            }
            case 2: {
                // A copy of an element of the players vector (in this buffer).
                auto players = (*b_).root().players();
                if (players.size()) (void)ps.push_back(players[pick(players.size())]);
                break;
            }
            case 3: {
                Player p;
                p.id = value();
                (void)ps.push_back(p);
                break;
            }
            case 4: if (n) (void)ps[pick(n)].name().assign(text(rng_)); break;
            case 5: if (n) (void)ps.erase(pick(n)); break;
            case 6: ps.pop_back(); break;
            default:
                if (chance(20)) ps.clear();
                else (void)ps.resize(pick(n + 6));
                break;
        }
    }

    void op_ints_grow() {
        g_op = "ints_grow";
        auto ints = (*b_).root().ints();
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
        auto ints = (*b_).root().ints();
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
        auto bag = (*b_).root().bag();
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
        auto players = (*b_).root().players();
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
        auto players = (*b_).root().players();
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
        auto players = (*b_).root().players();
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
        auto notes = (*b_).root().notes();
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
        auto scores = (*b_).root().scores();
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
        auto names = (*b_).root().names();
        auto by_name = (*b_).root().by_name();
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
        auto ids = (*b_).root().ids();
        auto words = (*b_).root().words();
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
        auto title = (*b_).root().title();
        switch (pick(3)) {
            case 0: (void)title.assign(text(rng_)); break;
            case 1: (void)title.append(text(rng_)); break;
            default: title.clear(); break;
        }
    }

    void op_scalars() {
        g_op = "scalars";
        auto r = (*b_).root();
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
        auto players = (*b_).root().players();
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
            (void)(*b_).root().batch([&](Root& r) {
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
            (void)(*b_).relayout();
        } else {
            Buffer copy = (*b_).clone();
            (*b_).raw().swap(copy.raw());
        }
    }
};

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
