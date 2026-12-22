// std::array and C array fields whose elements hold strings, containers or
// records of them, and the proxies of such fields:
//   - spellings: [i], size(), iteration, a whole array of plain values, an
//     array copied, an index past the end, an absent optional, a stale proxy;
//   - random writes against std: through proxies, inside edit() and in
//     transactions (some refused), with relayouts and with buffers replaced by
//     what they saved; deltas of both record kinds bring a replica along, for
//     a trusting and for a checking receiver;
//   - elements with such arrays sorted, swapped, reversed, rotated and erased;
//   - a corrupted string inside an array is refused by the full check;
//   - two versions of a type, and the bodies a shared delta sends for a record;
//   - with reflection, the same type without a field list.
// No try/catch: also built as test_array_fields_noexc.
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_delta.hpp"
#include "xbuffer_receiver.hpp"
#include "xbuffer_shared_delta.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace xo = xbuffer;

namespace array_fields {
struct Kid {
    std::int32_t n{};
    xo::XString s;
    xo::XVector<std::int32_t> v;
};
struct Row {
    std::uint32_t id{};
    std::array<xo::XString, 3> names;
    std::array<Kid, 2> kids;
    xo::XString labels[2];
    std::array<std::int32_t, 4> hp{};
};
struct State {
    Row row;
    std::array<std::array<xo::XString, 2>, 2> grid;
    xo::XVector<std::array<xo::XString, 2>> pairs;
    xo::XOptional<std::array<xo::XString, 2>> maybe;
    xo::XMap<std::int32_t, std::array<xo::XVector<std::int32_t>, 2>> lists;
};
struct Rows {
    xo::XVector<Row> rows;
};
namespace v1 {
struct Unit {
    std::array<xo::XString, 2> names;
    std::array<Kid, 2> kids;
    xo::XSpare<8> spare{};
};
} // namespace v1
namespace v2 {
struct Unit {
    std::array<xo::XString, 2> names;
    std::array<Kid, 2> kids;
    std::int32_t level{};
    xo::XSpare<4> spare{};
};
} // namespace v2
#if XBUFFER_SCHEMA_REFLECTION
struct Unlisted {
    std::array<xo::XString, 2> names;
    std::array<Kid, 2> kids;
};
#endif
} // namespace array_fields
XBUFFER_RECORD(array_fields::Kid, n, s, v)
XBUFFER_RECORD(array_fields::Row, id, names, kids, labels, hp)
XBUFFER_RECORD(array_fields::State, row, grid, pairs, maybe, lists)
XBUFFER_RECORD(array_fields::Rows, rows)
XBUFFER_RECORD(array_fields::v1::Unit, names, kids, spare)
XBUFFER_RECORD(array_fields::v2::Unit, names, kids, level, spare)
XBUFFER_REGISTER_SCHEMA_NAME(array_fields::State, "test.array_fields.State")
XBUFFER_REGISTER_SCHEMA_NAME(array_fields::Rows, "test.array_fields.Rows")
XBUFFER_REGISTER_SCHEMA_NAME(array_fields::v1::Unit, "test.array_fields.Unit")
XBUFFER_REGISTER_SCHEMA_NAME(array_fields::v2::Unit, "test.array_fields.Unit")
XBUFFER_SCHEMA_FAMILY(array_fields::v2::Unit, array_fields::v1::Unit)
#if XBUFFER_SCHEMA_REFLECTION
XBUFFER_REGISTER_SCHEMA_NAME(array_fields::Unlisted, "test.array_fields.Unlisted")
#endif

namespace {
using array_fields::Row;
using array_fields::Rows;
using array_fields::State;
using Buffer = xo::XBuffer<State>;

unsigned g_seed = 0;
int g_step = 0;
#define REQUIRE(cond)                                                                                  \
    do {                                                                                               \
        if (!(cond)) {                                                                                 \
            std::fprintf(stderr, "line %d (seed %u, step %d): %s\n", __LINE__, g_seed, g_step, #cond); \
            std::exit(1);                                                                              \
        }                                                                                              \
    } while (0)

constexpr const char* kLong = "a text that needs a block of its own";

void spellings() {
    auto b = Buffer::create(1024);
    auto row = b.root().row();
    row.names()[1] = kLong;
    row.labels()[1] = "a C array field";
    row.kids()[1].s() = kLong;
    row.kids()[1].v().push_back(7);
    b.root().grid()[1][0] = "row 1, column 0";
    b.root().pairs().emplace_back()[1] = kLong;
    b.root().maybe().emplace()[0] = "present";
    b.root().lists()[5][1].push_back(8);
    REQUIRE(b.ok() && row.names().size() == 3 && row.kids().size() == 2 && row.labels().size() == 2 && row.hp().size() == 4);
    REQUIRE(row.names()[1] == kLong && row.labels()[1] == "a C array field" && row.kids()[1].v()[0].get() == 7);

    std::uint32_t characters = 0;
    for (auto name : row.names()) characters += name.size();
    REQUIRE(characters == std::strlen(kLong));
    row.hp() = std::array<std::int32_t, 4>{1, 2, 3, 4};
    row.hp()[2] = 30;
    std::int32_t total = 0;
    for (auto hp : row.hp()) total += hp.get();
    REQUIRE(total == 37 && row.hp().get()[3] == 4 && row.hp().set({5, 6, 7, 8}) && row.hp()[0].get() == 5);
    REQUIRE(row.hp().batch([](auto& hp) { hp[1] = 60; }) && row.hp()[1].get() == 60);

    // Copies are deep, from an array of the same type anywhere.
    b.root().grid()[0] = b.root().grid()[1];
    b.root().pairs()[0] = b.root().grid()[1];
    row.kids()[0] = row.kids()[1];
    row.kids()[1].s().clear();
    REQUIRE(b.root().pairs()[0][0] == "row 1, column 0" && row.kids()[0].s() == kLong && row.kids()[0].v().size() == 1);

    b.root().row().names()[3] = "past the end";
    REQUIRE(b.error() == xo::XErrc::out_of_range);
    b.clear_error();
    // An array in an absent optional: reads give empty elements, writes record.
    auto held = b.root().maybe().value();
    b.root().maybe().reset();
    REQUIRE(held[1] == "" && held.size() == 2 && b.ok());
    held[1] = kLong;
    REQUIRE(b.error() == xo::XErrc::out_of_range && held[1] == "");
    b.clear_error();
    held[0].clear();
    REQUIRE(b.error() == xo::XErrc::out_of_range);
    b.clear_error();
    b.root().maybe().emplace();
    held[1] = kLong;
    REQUIRE(b.ok() && (*b.root().maybe())[1] == kLong);

    const std::string other = Buffer::create(1024).save_verified();
    REQUIRE(bool(b.raw().try_reload_verified<State>(xo::XByteView(other))));
    row.names()[0] = "the content is another one";
    REQUIRE(b.error() == xo::XErrc::stale && b.read([](const State& s) { return s.row.names[0].empty(); }));
}

// ---- random writes against std ---------------------------------------------------

struct StdKid {
    std::int32_t n = 0;
    std::string s;
    std::vector<std::int32_t> v;
};
struct Model {
    std::string names[3], labels[2], grid[2][2];
    StdKid kids[2];
    std::array<std::int32_t, 4> hp{};
    std::vector<std::array<std::string, 2>> pairs;
    bool present = false;
    std::string maybe[2];
    std::map<std::int32_t, std::array<std::vector<std::int32_t>, 2>> lists;
};

bool same(const xo::XVector<std::int32_t>& a, const std::vector<std::int32_t>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end());
}
bool same(const State& s, const Model& m) {
    bool ok = s.row.hp == m.hp && s.pairs.size() == m.pairs.size() && s.lists.size() == m.lists.size() &&
              s.maybe.has_value() == m.present;
    for (std::size_t i = 0; i < 3; ++i) ok = ok && s.row.names[i] == m.names[i];
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& kid = s.row.kids[i];
        ok = ok && kid.n == m.kids[i].n && kid.s == m.kids[i].s && same(kid.v, m.kids[i].v);
        ok = ok && s.row.labels[i] == m.labels[i] && (!m.present || (*s.maybe)[i] == m.maybe[i]);
        for (std::size_t j = 0; j < 2; ++j) ok = ok && s.grid[i][j] == m.grid[i][j];
    }
    for (std::uint32_t i = 0; ok && i < s.pairs.size(); ++i)
        ok = s.pairs[i][0] == m.pairs[i][0] && s.pairs[i][1] == m.pairs[i][1];
    for (const auto& [key, lists] : m.lists) {
        const auto at = s.lists.find(key);
        ok = ok && at != s.lists.end() && same(at->second[0], lists[0]) && same(at->second[1], lists[1]);
    }
    return ok;
}

struct Writer {
    std::mt19937 rng;
    std::uint32_t pick(std::uint32_t n) { return std::uint32_t(rng() % n); }
    std::string text() { return std::string(pick(60), char('a' + pick(26))); }

    // One write, through a root proxy and in the model.
    void through_proxy(auto root, Model& m) {
        const std::uint32_t i = pick(2), j = pick(2);
        const std::string t = text(), u = text();
        const auto n = std::int32_t(pick(100));
        switch (pick(13)) {
            case 0: root.row().names()[i + j] = t; m.names[i + j] = t; break;
            case 1: root.row().labels()[i] = t; m.labels[i] = t; break;
            case 2: {
                auto kid = root.row().kids()[i];
                kid.n() = n;
                kid.s() = t;
                kid.v().push_back(n);
                m.kids[i].n = n;
                m.kids[i].s = t;
                m.kids[i].v.push_back(n);
                break;
            }
            case 3: root.row().kids()[i] = root.row().kids()[j]; m.kids[i] = m.kids[j]; break;
            case 4: root.row().hp()[i + j] += n; m.hp[i + j] += n; break;
            case 5: root.row().hp() = std::array<std::int32_t, 4>{n, 1, 2, 3}; m.hp = {n, 1, 2, 3}; break;
            case 6: root.grid()[i][j] = t; m.grid[i][j] = t; break;
            case 7:
                root.grid()[i] = root.grid()[j];
                for (int k = 0; k < 2; ++k) m.grid[i][k] = m.grid[j][k];
                break;
            case 8: {
                auto pair = root.pairs().emplace_back();
                pair[0] = t;
                pair[1] = u;
                m.pairs.push_back({t, u});
                break;
            }
            case 9:
                if (const auto size = std::uint32_t(m.pairs.size()); size != 0) {
                    const std::uint32_t at = pick(size);
                    REQUIRE(root.pairs().erase(at));
                    m.pairs.erase(m.pairs.begin() + at);
                }
                break;
            case 10:
                if (pick(3) == 0) {
                    root.maybe().reset();
                    m.present = false;
                } else {
                    root.maybe().emplace()[i] = t;
                    m.present = true;
                    m.maybe[i] = t;
                    m.maybe[1 - i].clear();
                }
                break;
            case 11: root.lists()[n % 6][i].push_back(n); m.lists[n % 6][i].push_back(n); break;
            default: (void)root.lists().erase(n % 6); m.lists.erase(n % 6); break;
        }
    }
    // One write, through plain references.
    void inside_edit(Buffer& b, Model& m) {
        const std::uint32_t i = pick(2), j = pick(2);
        const std::string t = text();
        const auto n = std::int32_t(pick(100));
        const std::uint32_t what = pick(5), at = m.pairs.empty() ? 0 : pick(std::uint32_t(m.pairs.size()));
        REQUIRE(b.edit([&](State& s) {
            switch (what) {
                case 0: s.row.names[i + j] = t; break;
                case 1: s.row.kids[i].s = t; s.row.kids[i].v.push_back(n); break;
                case 2: s.pairs.emplace_back()[j] = t; break;
                case 3: if (!s.pairs.empty()) s.pairs.erase(s.pairs.begin() + at); break;
                default: s.lists[n % 6][j].push_back(n); break;
            }
        }));
        switch (what) {
            case 0: m.names[i + j] = t; break;
            case 1: m.kids[i].s = t; m.kids[i].v.push_back(n); break;
            case 2: m.pairs.emplace_back()[j] = t; break;
            case 3: if (!m.pairs.empty()) m.pairs.erase(m.pairs.begin() + at); break;
            default: m.lists[n % 6][j].push_back(n); break;
        }
    }
};

void random_writes(unsigned seed) {
    g_seed = seed;
    Writer w{std::mt19937(seed)};
    auto b = Buffer::create(1024);
    auto replica = Buffer::create(1024);
    Model m;
    xo::XReceiver<xo::XLink::server_peer> receiver(xo::XUntypedBuffer::maximum_capacity(std::size_t(1) << 20));
    const bool touches = seed % 2 != 0;
    xo::XDeltaBaseline baseline(touches ? xo::XDeltaRecord::touches : xo::XDeltaRecord::copy);
    xo::XDeltaCursor cursor;
    std::string bytes;
    for (g_step = 0; g_step < 150; ++g_step) {
        switch (w.pick(10)) {
            case 0: case 1: case 2: w.through_proxy(b.root(), m); break;
            case 3: case 4:   // (a touching baseline does not see plain writes)
                if (touches) w.through_proxy(b.root(), m);
                else w.inside_edit(b, m);
                break;
            case 5: case 6: {
                Model after = m;
                const bool commit = w.pick(3) != 0;
                const xo::XStatus status = b.transact([&](auto root) {
                    for (std::uint32_t n = 1 + w.pick(4); n != 0; --n) w.through_proxy(root, after);
                    return commit;
                });
                REQUIRE(bool(status) == commit);
                if (commit) m = after;
                break;
            }
            case 7: (void)b.relayout(); break;
            case 8: {   // go on with what the buffer saved
                if (touches) break;   // (its baseline follows one buffer)
                auto loaded = Buffer::try_load(w.pick(2) ? b.save_verified() : b.save_compact());
                REQUIRE(bool(loaded));
                b = std::move(*loaded);
                break;
            }
            default: {
                const auto saved = b.try_save_delta_into(bytes, baseline, xo::XDeltaOptions{});
                REQUIRE(bool(saved));
                if (bytes.empty()) break;
                const xo::XStatus applied = seed % 3 ? receiver.apply_delta(replica, bytes, cursor)
                                                     : receiver.apply_delta<xo::XCheck::full>(replica, bytes, cursor);
                REQUIRE(applied && replica.read([&](const State& s) { return same(s, m); }));
                break;
            }
        }
        REQUIRE(b.ok() && b.read([&](const State& s) { return same(s, m); }));
    }
}

// ---- elements that change places -------------------------------------------------

std::string text_of(std::uint32_t id, int field) {
    return std::to_string(id) + ", the text of field " + std::to_string(field);
}
bool whole(const Row& r) {
    bool ok = r.hp[3] == std::int32_t(r.id);
    for (int i = 0; i < 3; ++i) ok = ok && r.names[std::size_t(i)] == text_of(r.id, i);
    for (int i = 0; i < 2; ++i) {
        const auto& kid = r.kids[std::size_t(i)];
        ok = ok && r.labels[i] == text_of(r.id, 3 + i) && kid.s == text_of(r.id, 5 + i) && kid.v.size() == 1 && kid.v[0] == i;
    }
    return ok;
}
void moved_elements(unsigned seed) {
    g_seed = seed;
    Writer w{std::mt19937(seed)};
    auto b = xo::XBuffer<Rows>::create(1024, xo::maximum_capacity(std::size_t(4) << 20));
    std::vector<std::uint32_t> ids;
    REQUIRE(b.edit([&](Rows& r) {
        for (std::uint32_t n = 3 + w.pick(20); n != 0; --n) {
            Row& row = r.rows.emplace_back();
            ids.push_back(row.id = w.pick(1000));
            row.hp[3] = std::int32_t(row.id);
            for (int i = 0; i < 3; ++i) row.names[std::size_t(i)] = text_of(row.id, i);
            for (int i = 0; i < 2; ++i) {
                row.labels[i] = text_of(row.id, 3 + i);
                row.kids[std::size_t(i)].s = text_of(row.id, 5 + i);
                row.kids[std::size_t(i)].v.push_back(i);
            }
        }
    }));
    for (g_step = 0; g_step < 20 && !ids.empty(); ++g_step) {
        const auto size = std::uint32_t(ids.size());
        const std::uint32_t i = w.pick(size), j = w.pick(size), what = w.pick(7);
        const std::uint32_t factor = 5 + w.pick(5);
        const auto divisible = [factor](std::uint32_t id) { return id % factor == 0; };
        const auto change = [&](auto& rows) {
            switch (what) {
                case 0: rows.sort({}, &Row::id); break;
                case 1: rows.swap(i, j); break;
                case 2: rows.reverse(); break;
                case 3: rows.rotate(i); break;
                default: (void)rows.stable_erase_if([&](const Row& r) { return divisible(r.id); }); break;
            }
        };
        if (what == 5) {
            REQUIRE(b.root().rows().erase(i));
        } else if (what == 6) {
            REQUIRE(b.edit([&](Rows& r) { xo::swap(r.rows[i], r.rows[j]); }));
        } else if (w.pick(2) != 0) {
            auto rows = b.root().rows();
            change(rows);
        } else {
            REQUIRE(b.edit([&](Rows& r) { change(r.rows); }));
        }
        switch (what) {
            case 0: std::stable_sort(ids.begin(), ids.end()); break;
            case 1: case 6: std::swap(ids[i], ids[j]); break;
            case 2: std::reverse(ids.begin(), ids.end()); break;
            case 3: std::rotate(ids.begin(), ids.begin() + i, ids.end()); break;
            case 5: ids.erase(ids.begin() + i); break;
            default: std::erase_if(ids, divisible); break;
        }
        REQUIRE(b.ok() && b.read([&](const Rows& r) {
            bool ok = r.rows.size() == ids.size();
            for (std::uint32_t k = 0; ok && k < r.rows.size(); ++k) ok = r.rows[k].id == ids[k] && whole(r.rows[k]);
            return ok;
        }));
    }
    REQUIRE(bool(xo::XBuffer<Rows>::try_load(b.save_verified())));
}

// ---- the other ways through a type -------------------------------------------------

void corrupted() {
    auto b = Buffer::create(1024);
    b.root().row().names()[2] = kLong;
    b.root().row().kids()[1].v().push_back(1);
    b.root().grid()[1][1] = kLong;
    REQUIRE(b.ok());
    const std::string wire = b.save_verified();
    REQUIRE(bool(Buffer::try_load(wire)));
    const State& s = b.plain_root();
    const void* const heads[] = {&s.row.names[2], &s.row.kids[1].v, &s.grid[1][1]};
    for (const void* head : heads) {
        // The head's relative offset, sent far past the end.
        const auto at = std::size_t(static_cast<const char*>(head) - b.raw().data());
        REQUIRE(at + 16 <= wire.size());
        int refused = 0;
        for (std::size_t word = 0; word < 16; word += 4) {
            std::string bad = wire;
            const std::int32_t beyond = 0x7ffffff0;
            std::memcpy(bad.data() + at + word, &beyond, sizeof beyond);
            refused += !Buffer::try_load(bad);
        }
        REQUIRE(refused != 0);
    }
}

void versions() {
    using array_fields::v1::Unit;
    using New = array_fields::v2::Unit;
    auto old = xo::XBuffer<Unit>::create(1024);
    old.root().names()[1] = kLong;
    old.root().kids()[1].v().push_back(4);
    auto now = xo::XBuffer<New>::try_load(old.save_verified());
    REQUIRE(now && now->read([](const New& u) { return u.names[1] == kLong && u.kids[1].v.size() == 1 && u.level == 0; }));
    now->root().level() = 3;
    now->root().names()[0] = "new";
    const auto back = xo::XBuffer<Unit>::try_load(now->save_verified());
    REQUIRE(back && back->read([](const Unit& u) { return u.names[0] == "new" && u.names[1] == kLong; }));
}

void shared_delta_bodies() {
    using Body = xo::xsync::XRecordBody<Row>;
    auto b = xo::XBuffer<Rows>::create(1024);
    REQUIRE(b.edit([](Rows& r) {
        r.rows.resize(4);   // now, before, a receiver's, and an empty one
        for (std::uint32_t i = 0; i < 2; ++i) {
            r.rows[i].id = 7;
            r.rows[i].names[1] = kLong;
            r.rows[i].labels[0] = "label";
            r.rows[i].kids[1].v.push_back(3);
        }
    }));
    REQUIRE(b.edit([](Rows& r) {
        Row &now = r.rows[0], &before = r.rows[1], &receiver = r.rows[2];
        char body[1024];
        REQUIRE(Body::whole_room(before) <= sizeof body && Body::same(now, before) && Body::changed(now, before) == 0);
        const char* end = Body::put_whole(body, before);
        REQUIRE(Body::check_whole(body, end) == end && Body::apply_whole(body, receiver) == end && Body::same(receiver, before));

        now.names[1] = "shorter";
        now.names[2] = kLong;
        now.kids[0].s = kLong;
        now.kids[1].v.push_back(9);
        now.labels[1] = kLong;
        now.hp[3] = 5;
        const std::uint64_t mask = Body::changed(now, before);
        REQUIRE(mask != 0 && !Body::same(now, before) && Body::change_room(now, mask) <= sizeof body);
        end = Body::put_change(body, now, mask);
        REQUIRE(Body::check_change(body, end) == end && Body::apply_change(body, receiver) == end && Body::same(receiver, now));
        Body::clear(receiver);
        REQUIRE(Body::same(receiver, r.rows[3]));
    }));
}

#if XBUFFER_SCHEMA_REFLECTION
void unlisted() {
    using array_fields::Kid;
    using array_fields::Unlisted;
    auto b = xo::XBuffer<Unlisted>::create(1024);
    b.root().field<&Unlisted::names>()[1] = kLong;
    b.root().field<&Unlisted::kids>()[1].field<&Kid::v>().push_back(5);
    REQUIRE(b.ok() && b.root().field<&Unlisted::names>().size() == 2);
    const auto loaded = xo::XBuffer<Unlisted>::try_load(b.save_verified());
    REQUIRE(loaded && loaded->read([](const Unlisted& u) { return u.names[1] == kLong && u.kids[1].v.size() == 1; }));
}
#endif
} // namespace

int main() {
    spellings();
    for (unsigned seed = 0; seed < 60; ++seed) random_writes(seed);
    for (unsigned seed = 0; seed < 100; ++seed) moved_elements(seed);
    corrupted();
    versions();
    shared_delta_bodies();
#if XBUFFER_SCHEMA_REFLECTION
    unlisted();
#endif
    std::printf("ok\n");
    return 0;
}
