// Records appended to a vector through proxies, and first blocks in a payload
// that has free ones (xbuffer_proxy.hpp, emplace_full; xbuffer_arena.hpp,
// try_bump_first_at):
//   - aliases: two proxies of one vector append in turn, each with an outdated
//     length, over first storage and growth, with and without room in the
//     payload. In a transaction (every growth preflighted) the same steps leave
//     the same bytes;
//   - free_bytes: a first block with a little less, exactly and a little more
//     free than it needs: from the tail, or from the free block. A proxy, a
//     transaction and edit() leave the same bytes;
//   - windows: an edit() that outgrows its slot goes on in a window, whose
//     header names free bytes that are not there, so that a vector's first
//     block asks the owner (open_window). Blocks of every small size;
//   - missing: a write through a proxy of an element that is gone;
//   - then random steps against std.
// No try/catch: also built as test_proxy_records_noexc.
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

namespace xo = xbuffer;

namespace records {
struct Item {
    std::int32_t id{};
    std::int32_t count{};
    xo::XString note;
};
struct Unit {
    xo::XString name;
    xo::XVector<Item> items;
};
struct Texts {
    xo::XVector<xo::XString> text;
};
struct Groups {
    xo::XVector<Texts> rows;
};
struct Row {
    std::uint32_t id{};
    xo::XVector<std::uint32_t> values;
    xo::XString note;
};
struct Table {
    xo::XVector<Row> rows;
};
} // namespace records
XBUFFER_RECORD(records::Item, id, count, note)
XBUFFER_RECORD(records::Unit, name, items)
XBUFFER_REGISTER_SCHEMA_NAME(records::Unit, "test.records.Unit")
XBUFFER_RECORD(records::Texts, text)
XBUFFER_REGISTER_SCHEMA_NAME(records::Texts, "test.records.Texts")
XBUFFER_RECORD(records::Groups, rows)
XBUFFER_REGISTER_SCHEMA_NAME(records::Groups, "test.records.Groups")
XBUFFER_RECORD(records::Row, id, values, note)
XBUFFER_RECORD(records::Table, rows)
XBUFFER_REGISTER_SCHEMA_NAME(records::Table, "test.records.Table")

namespace {
#define REQUIRE(cond)                                                             \
    do {                                                                          \
        if (!(cond)) {                                                            \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #cond);              \
            std::exit(1);                                                         \
        }                                                                         \
    } while (0)

using Units = xo::XBuffer<records::Unit>;
const std::string note(64, 'n');   // a block of 72 bytes

template <class T>
std::string image(xo::XBuffer<T>& b) {
    return std::string(b.raw().data(), b.raw().arena()->used_end);
}

void aliases() {
    for (const std::size_t initial : {256u, 4032u, 32768u}) {
        const auto run = [&](bool transaction) {
            auto b = Units::create(initial);
            auto one = b.root().items();
            auto two = one;
            const auto fill = [&](auto) {
                for (int i = 0; i < 40; ++i) {
                    auto item = (i % 2 ? one : two).emplace_back();
                    REQUIRE(item.valid() && item.id().get() == 0 && item.note().empty());
                    item.id() = i;
                    REQUIRE(item.note().assign(note));
                }
                return true;
            };
            REQUIRE(transaction ? bool(b.transact(fill)) : fill(b.root()));
            REQUIRE(b.ok() && one.size() == 40 && two.size() == 40);
            for (std::uint32_t i = 0; i < 40; ++i)
                REQUIRE(one[i].id().get() == std::int32_t(i) && two[i].note().copy() == note);
            return image(b);
        };
        REQUIRE(run(false) == run(true));
    }
}

void free_bytes() {
    for (const std::uint32_t hole : {64u, 72u, 80u}) {
        const auto run = [&](int how) {
            auto b = xo::XBuffer<records::Texts>::create(4032, xo::maximum_capacity(std::size_t(64) << 10));
            auto text = b.root().text();
            REQUIRE(text.reserve(3));
            auto old = text.emplace_back();
            auto guard = text.emplace_back();
            auto next = text.emplace_back();
            // The block that `old` leaves holds the free directory (72 bytes) and the hole.
            REQUIRE(old.assign(std::string(72 + hole - 1, 'a')) && guard.assign(note));
            REQUIRE(old.assign(std::string(511, 'b')) && b.raw().free_block_bytes() == hole);
            const auto used = b.raw().arena()->used_end;
            if (how == 0) REQUIRE(next.assign(note));
            if (how == 1) REQUIRE(b.transact([&](auto) { return next.assign(note); }));
            if (how == 2) REQUIRE(b.edit([&](records::Texts& t) { t.text[2] = note; }));
            const std::uint32_t reused = hole >= 72 ? 72 : 0;
            REQUIRE(b.ok() && next.copy() == note && guard.copy() == note && old.size() == 511);
            REQUIRE(b.raw().arena()->used_end == used + 72 - reused && b.raw().free_block_bytes() == hole - reused);
            return image(b);
        };
        const std::string plain = run(0);
        REQUIRE(plain == run(1) && plain == run(2));
    }
}

void windows() {
    for (const int before : {1, 3, 20, 60})
        for (const int added : {10, 100, 1000})
            for (const std::uint32_t length : {1u, 2u, 9u, 40u}) {
                auto b = xo::XBuffer<records::Table>::create(256);
                std::uint32_t next = 0;
                const auto fill = [&](records::Table& t, int count) {
                    for (int i = 0; i < count; ++i, ++next) {
                        auto& row = t.rows.emplace_back();
                        row.id = next;
                        row.values.reserve(length);
                        for (std::uint32_t k = 0; k < length; ++k) row.values.push_back(next * 100 + k);
                        if (next % 3 == 0) row.note = std::string(30 + next % 50, 'w');
                    }
                };
                REQUIRE(b.edit([&](records::Table& t) { fill(t, before); }));
                REQUIRE(b.edit([&](records::Table& t) { fill(t, added); }));
                const auto& rows = b.plain_root().rows;
                REQUIRE(rows.size() == next);
                for (std::uint32_t i = 0; i < next; ++i) {
                    REQUIRE(rows[i].id == i && rows[i].values.size() == length);
                    REQUIRE(rows[i].note.size() == (i % 3 == 0 ? 30 + i % 50 : 0));
                    for (std::uint32_t k = 0; k < length; ++k) REQUIRE(rows[i].values[k] == i * 100 + k);
                }
            }
}

void missing() {
    auto b = xo::XBuffer<records::Groups>::create();
    auto rows = b.root().rows();
    auto inner = rows.emplace_back().text();
    auto name = inner.emplace_back();
    REQUIRE(name.assign(note));
    for (int i = 0; i < 8; ++i) REQUIRE(rows.emplace_back().valid());
    REQUIRE(name.copy() == note && name.assign("short"));   // the rows moved
    REQUIRE(!b.transact([&](auto) {
        REQUIRE(name.assign(note) && inner.emplace_back().valid());
        return false;
    }));
    REQUIRE(name.copy() == "short" && inner.size() == 1);
    rows.clear();
    REQUIRE(!inner.emplace_back().valid() && b.error() == xo::XErrc::out_of_range);
    b.clear_error();
    REQUIRE(rows.emplace_back().valid() && inner.emplace_back().valid() && name.assign(note));
    b.reset();
    REQUIRE(!rows.emplace_back().valid() && b.error() == xo::XErrc::stale && b.plain_root().rows.empty());
}

struct Copy {
    std::int32_t id;
    std::string text;
};
void random_steps(unsigned seed) {
    std::mt19937 rng(seed);
    const auto below = [&](std::uint32_t n) { return std::uint32_t(rng() % n); };
    auto b = Units::create(below(2) ? 256 : 4032);
    auto one = b.root().items();
    auto two = one;
    std::vector<Copy> model;
    std::string name;
    for (int step = 0; step < 200; ++step) {
        const auto id = std::int32_t(below(1u << 30));
        const std::string text(below(3) ? below(100) : below(900), char('a' + below(26)));
        const std::uint32_t what = below(10);
        if (what < 4) {
            auto item = (below(2) ? one : two).emplace_back();
            item.id() = id;
            REQUIRE(item.note().assign(text));
            model.push_back({id, text});
        } else if (what == 4 && !model.empty()) {
            const std::uint32_t i = below(std::uint32_t(model.size()));
            REQUIRE(one[i].note().assign(text));
            model[i].text = text;
        } else if (what == 5 && !model.empty()) {
            two.pop_back();
            model.pop_back();
        } else if (what == 6) {
            const std::uint32_t count = 1 + below(24);
            REQUIRE(b.edit([&](records::Unit& u) {
                if (!u.items.empty()) u.items[0].note = "z";
                for (std::uint32_t i = 0; i < count; ++i) {
                    auto& item = u.items.emplace_back();
                    item.id = id;
                    item.note = text;
                }
                u.name = text;
            }));
            if (!model.empty()) model[0].text = "z";
            model.insert(model.end(), count, Copy{id, text});
            name = text;
        } else if (what == 7) {
            const bool keep = below(2) != 0;
            REQUIRE(bool(b.transact([&](auto root) {
                for (int i = 0; i < 2; ++i) {
                    auto item = root.items().emplace_back();
                    item.id() = id;
                    REQUIRE(item.note().assign(text));
                }
                return keep;
            })) == keep);
            if (keep) model.insert(model.end(), 2, Copy{id, text});
        } else if (what == 8) {
            REQUIRE(b.root().name().assign(text));
            name = text;
        } else if (what == 9 && below(8) == 0) {
            one.clear();
            model.clear();
        }
        const auto& u = b.plain_root();
        REQUIRE(b.ok() && u.name == name && u.items.size() == model.size());
        for (std::uint32_t i = 0; i < u.items.size(); ++i)
            REQUIRE(u.items[i].id == model[i].id && u.items[i].note == model[i].text);
    }
    REQUIRE(Units::load(b.save_verified()).plain_root().items.size() == model.size());
}
} // namespace

int main() {
    aliases();
    free_bytes();
    windows();
    missing();
    for (unsigned seed = 1; seed <= 60; ++seed) random_steps(seed);
    std::printf("test_proxy_records OK\n");
    return 0;
}
