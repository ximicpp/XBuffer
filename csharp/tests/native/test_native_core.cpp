// The C interface of the C# version (csharp/native) against XBuffer<T>:
//   - random edits through both, at small maxima too: the same image after
//     each, and every view finds its element or that it is gone;
//   - the same wires, and deltas that differ in their stream id only;
//   - each side receives the other's messages, by load, by prepare and commit
//     and by apply, admitted and fully checked;
//   - after each delta, the same elements and fields changed as XDeltaChanges
//     says; over several deltas, those of each;
//   - damaged messages: the same verdict, and the same content where one is
//     accepted.
// And the log of moves alone, against a model of where the elements lie.
#define XBUFFER_SCRUB_PADDING 1   // the C++ side; C# never leaves anything in padding
#include "../messages.hpp"
#include "receive.hpp"
#include "changes.hpp"
#include "../../native/moves.hpp"

#include <array>
#include <cstdlib>
#include <iterator>
#include <new>
#include <thread>

using namespace edits;

// No host memory while `refuse` is set.
static bool refuse = false;
void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept {
    return refuse ? nullptr : std::malloc(bytes != 0 ? bytes : 1u);
}
void* operator new(std::size_t bytes) {
    void* const at = operator new(bytes, std::nothrow);
    if (!at) throw std::bad_alloc();
    return at;
}
void operator delete(void* at) noexcept { std::free(at); }
void operator delete(void* at, std::size_t) noexcept { std::free(at); }

namespace tests {
    // Elements with containers inside elements with containers.
    struct Leaf {
        std::uint32_t id{};
        std::uint16_t kind{};
        XString text;
    };
    struct Node {
        std::uint32_t id{};
        XVector<Leaf> leaves;
        XString name;
        XMap<XString, Leaf> named;
        XOptional<Leaf> best;
        XVector<std::uint8_t> raw;
    };
    struct Row {
        std::uint32_t id{};
        std::array<XString, 9> cells;
    };
    struct Tree {
        std::uint64_t tick{};
        XVector<Node> nodes;
        XMap<std::uint32_t, Node> by_id;
        XVector<XVector<XString>> tables;
        XSet<XString> words;
        XString title;
        XVector<Row> rows;
    };
}
XBUFFER_RECORD(tests::Leaf, id, kind, text)
XBUFFER_RECORD(tests::Node, id, leaves, name, named, best, raw)
XBUFFER_RECORD(tests::Row, id, cells)
XBUFFER_RECORD(tests::Tree, tick, nodes, by_id, tables, words, title, rows)
XBUFFER_REGISTER_SCHEMA_NAME(tests::Tree, "tests.Tree")

// Edits, wires and deltas; `maximum`: of the sender.
template <class T>
static void run(std::uint32_t seed, std::uint32_t maximum, int steps) {
    Rng rng(seed);
    Both<T> from(maximum), to(large);
    XDeltaBaseline cpp_base;
    XDeltaCursor cpp_cursor;
    XBase* base = xc_base_new();
    std::string cpp_wire, cpp_delta;
    Changed changed;
    int deltas = 0;
    for (int i = 0; i < steps; ++i) {
        ++step;
        change(from, from.cpp.root(), rng);
        CHECK(from.same());
        CHECK(xc_verify(from.c) == 0);
        if (rng() % 16 == 0) check_views(from, rng);
        if (rng() % 128 == 0) {
            CHECK(code(from.cpp.relayout()) == xc_relayout(from.c));
            CHECK(from.same());
            check_views(from, rng);
        }
        if (rng() % 1024 == 0) {
            (void)from.cpp.reset();
            CHECK(xc_reset(from.c) == 0 && from.same());
            for (const auto& view : from.views) CHECK(xc_follow(from.c, view.offset, view.version) == XC_FAILED);
            from.views.clear();
        }
        if (rng() % 8 == 0) {
            const auto borrowed = from.cpp.try_borrow_wire(cpp_wire);
            std::uint32_t bytes = 0;
            const void* const wire = xc_wire(from.c, &bytes);
            CHECK(bool(borrowed) == (wire != nullptr) && (borrowed || code(borrowed) == from.c->error));
            CHECK(from.same());
            if (borrowed) {
                const std::string sent(static_cast<const char*>(wire), bytes);
                CHECK(std::string_view(*borrowed) == sent);
                CHECK(receive(to, sent, rng() % 2, rng() % 2) == 0);
                cpp_base = XDeltaBaseline();
                xc_base_free(base);
                base = xc_base_new();
                changed.replaced(to);
                CHECK(xc_shrink(to.c) == 0);
                to.cpp.shrink_to_fit();
            }
        }
        if (rng() % 2 == 0) {
            const bool digest = rng() % 2 != 0;
            const auto saved = xbuffer::try_save_delta_into(from.cpp, cpp_delta, cpp_base, {digest});
            std::uint32_t bytes = 0;
            const void* const theirs = xc_save_delta(from.c, base, digest, &bytes);
            CHECK(bool(saved) == (theirs != nullptr) && (saved || code(saved) == from.c->error));
            CHECK(from.same());
            if (!saved || saved->empty) {
                CHECK(bytes == 0);
                continue;
            }
            // Each baseline names its own stream (bytes 4 to 12).
            const std::string delta(static_cast<const char*>(theirs), bytes);
            std::string mine = cpp_delta;
            CHECK(mine.size() == bytes);
            std::memcpy(mine.data() + 4, delta.data() + 4, 8);
            CHECK(mine == delta);
            const std::uint32_t version = to.c->version;
            CHECK(apply(to, delta, cpp_delta, cpp_cursor) == 0);
            CHECK(xc_follow(to.c, XWIRE_PAYLOAD_BEGIN, version) == (saved->key ? XC_FAILED : XWIRE_PAYLOAD_BEGIN));
            CHECK(xc_follow(to.c, to.c->rootEnd, version) == (saved->key ? XC_FAILED : XC_REMOVED));
            changed.check(to, delta, cpp_cursor, rng);
            ++deltas;
        }
    }
    CHECK(deltas > steps / 8 && changed.exact > deltas / 4 && changed.together > deltas / 32);
    xc_base_free(base);
}

// Damaged wires, fully checked, and damaged deltas: what one that is accepted leaves is not read.
template <class T>
static int run_damaged(std::uint32_t seed, int rounds) {
    Rng rng(seed);
    Both<T> from(large), to(large);
    for (int i = 0; i < 400; ++i) change(from, from.cpp.root(), rng);
    std::string wire, key, delta;
    XDeltaBaseline base;
    CHECK(xbuffer::try_save_delta_into(from.cpp, key, base));
    for (int i = 0; i < 6; ++i) change(from, from.cpp.root(), rng);
    CHECK(xbuffer::try_save_delta_into(from.cpp, delta, base));
    from.cpp.save_verified_into(wire, {XWireEmission::dense});
    const auto damage = [&](std::string bytes) {
        for (std::uint32_t n = 1 + rng() % 3; n != 0; --n) {
            char& byte = bytes[rng() % bytes.size()];
            byte = rng() % 4 == 0 ? char(byte ^ (1 << rng() % 8)) : char(rng());
        }
        if (rng() % 16 == 0) bytes.resize(rng() % bytes.size());
        return bytes;
    };
    int refused = 0;
    for (int i = 0; i < rounds; ++i) {
        ++step;
        refused += receive(to, damage(wire), true, i % 2 != 0) != 0;
        if (i % 4 != 0) continue;
        CHECK(receive(to, wire, true, false) == 0);
        XDeltaCursor cursor;
        const std::string bad_key = damage(key), bad_delta = damage(delta);
        (void)apply(to, bad_key, bad_key, cursor);
        CHECK(apply(to, key, key, cursor) == 0);
        (void)apply(to, bad_delta, bad_delta, cursor);
    }
    CHECK(refused > rounds / 4 && refused < rounds);
    return refused;
}

// A program keeps the view of the root for good, through more moves than the
// core remembers; it ends with the content. A view of an element may end sooner.
static void run_long_lived() {
    XCtl* const c = xc_new(&tables::table_of<tests::Tree>(), detail::wire_schema_hash<tests::Tree>(),
                           detail::wire_root_type_id<tests::Tree>(), 1u << 16);
    CHECK(c && xc_reset(c) == 0);
    const std::uint32_t before = c->version;
    CHECK(xc_reset(c) == 0);
    const XType& nodes = tables::table_of<decltype(tests::Tree::nodes)>();
    const std::uint32_t at = XWIRE_PAYLOAD_BEGIN + std::uint32_t(schema::member_t<tests::Tree, 1>::offset);
    const std::uint32_t root = c->version;
    const std::uint32_t first = xc_open(c, &nodes, at, 0), taken = c->version;
    CHECK(first != XC_FAILED);
    for (std::uint32_t i = 0; c->version - taken < 200000; ++i) {
        CHECK(xc_open(c, &nodes, at, 1) != XC_FAILED && xc_remove(c, &nodes, at, 1) == 0);
        if (i % 1024 != 0) continue;
        CHECK(xc_follow(c, at, root) == at && xc_follow(c, at, before) == XC_FAILED);
        std::int32_t delta;
        std::memcpy(&delta, c->image + at, sizeof delta);     // of the data, from the head of the list
        const std::uint32_t now = at + std::uint32_t(delta), found = xc_follow(c, first, taken);
        CHECK(found == now || (found == XC_FAILED && c->version - taken >= 32768));
    }
    CHECK(xc_follow(c, first, taken) == XC_FAILED);
    CHECK(xc_reset(c) == 0 && xc_follow(c, at, root) == XC_FAILED);
    xc_free(c);
}

// What changed, in cases that random edits seldom make.
static void run_changes() {
    using tests::Tree;
    XBuffer<Tree> from = XBuffer<Tree>::create(4096, maximum_capacity(large));
    Both<Tree> to(large);
    XDeltaBaseline base;
    XDeltaCursor cursor;
    XDeltaChanges mine;
    const auto pass = [&](auto&& change) {
        CHECK(from.edit(change));
        std::string delta;
        CHECK(xbuffer::try_save_delta_into(from, delta, base));
        CHECK(apply(to, delta, delta, cursor) == 0);
        CHECK(mine.read(to.cpp, delta, cursor));
    };
    const auto says = [&](const auto& value, bool changed) {
        std::uint32_t end = 0;
        return mine.touches(value) == changed && (xc_changed(to.c, to.offset(&value), sizeof value, 1, 0, &end) == 0) == changed;
    };
    pass([](Tree& t) {
        for (int i = 0; i < 3; ++i) {
            auto& node = t.nodes.emplace_back();
            node.raw.reserve(600);
            node.raw.resize(255);
            node.name = std::string(200, 'n');
            node.leaves.emplace_back().text = std::string(300, 'l');
        }
        t.nodes[0].name = std::string(5000, 'n');
        for (int i = 0; i < 2; ++i) t.rows.emplace_back().cells[8] = std::string(20, 'c');
    });
    // A new element whose byte was 0 before, and a size whose low byte becomes 0.
    xc_clear_changes(to.c);
    pass([](Tree& t) { t.nodes[1].raw.push_back(0); });
    const Tree* t = &to.cpp.plain_root();
    CHECK(says(t->nodes[1], true) && says(t->nodes[1].raw, true) && says(t->nodes[1].raw[255], true) &&
          says(t->nodes[0], false) && says(t->nodes[1].name, false));
    // The end of a long string.
    xc_clear_changes(to.c);
    pass([](Tree& t) { t.nodes[2].name = std::string(199, 'n') + '!'; });
    t = &to.cpp.plain_root();
    CHECK(says(t->nodes[2], true) && says(t->nodes[2].name, true) && says(t->nodes[2].raw, false) && says(t->nodes[1], false));
    // A string of an element of an element, the middle of a string of many
    // blocks, and the last of many strings.
    xc_clear_changes(to.c);
    pass([](Tree& t) {
        t.nodes[2].leaves[0].text = std::string(150, 'l') + '!' + std::string(149, 'l');
        t.nodes[0].name = std::string(2500, 'n') + '!' + std::string(2499, 'n');
        t.rows[1].cells[8] = std::string(19, 'c') + '!';
    });
    t = &to.cpp.plain_root();
    CHECK(says(t->nodes[2], true) && says(t->nodes[2].leaves[0], true) && says(t->nodes[2].name, false));
    CHECK(says(t->nodes[0], true) && says(t->nodes[0].raw, false) && says(t->nodes[1], false) && says(t->rows[1], true) &&
          says(t->rows[1].cells[8], true) && says(t->rows[1].cells[7], false) && says(t->rows[0], false));
    // The receiver moved elements itself, though all are back.
    xc_clear_changes(to.c);
    const std::uint32_t nodes = to.offset(&t->nodes);
    const XType& type = tables::table_of<decltype(Tree::nodes)>();
    CHECK(xc_open(to.c, &type, nodes, 0) != XC_FAILED && xc_remove(to.c, &type, nodes, 0) == 0);
    CHECK(from.edit([](Tree& t) { ++t.tick; }));
    std::string delta;
    CHECK(xbuffer::try_save_delta_into(from, delta, base));
    CHECK(xc_apply(to.c, delta.data(), std::uint32_t(delta.size())) == 0);
    std::uint32_t end = 0;
    CHECK(xc_changed(to.c, nodes, sizeof t->nodes, 1, 0, &end) == 0);
}

// The log of moves alone: two lists of 8-byte elements that change, grow and
// are laid out anew, through more moves than it keeps and past the wrap of the
// version. Views of elements that lie side by side find each of them.
static void run_moves(std::uint32_t seed) {
    using Moves = csharp::Moves;
    constexpr std::uint32_t root_end = 100, size = 8;
    struct List {
        std::uint32_t at;
        std::vector<std::uint32_t> ids;
        std::uint32_t bytes() const { return std::uint32_t(ids.size()) * size; }
    };
    struct View {
        std::uint32_t offset, version;
        std::uint64_t step;
        std::vector<std::uint32_t> ids;
    };
    Rng rng(seed);
    XCtl c{};
    Moves moves;
    c.version = 0u - 40000u;
    moves.replaced(c);
    std::array<List, 2> lists{{{1000, {}}, {101000, {}}}};
    std::vector<View> views;
    std::uint32_t last_id = 0;
    for (List& each : lists)
        for (int i = 0; i < 1000; ++i) each.ids.push_back(++last_id);
    std::uint64_t steps = 0, content = 0;       // what the log counts; and before this content
    int alone = 0, old = 0, together = 0, whole = 0;
    const auto moved = [&](std::uint32_t from, std::uint32_t bytes, std::int32_t shift) {
        moves.moved(c, from, bytes, shift);
        steps += bytes != 0;
    };
    for (int i = 0; i < 100000; ++i) {
        ++step;
        List& list = lists[rng() % 2];
        const std::uint32_t count = std::uint32_t(list.ids.size()), op = rng() % 1000;
        if (op < 480 || count == 0) {
            const std::uint32_t k = rng() % (count + 1);
            moved(list.at + k * size, (count - k) * size, size);
            list.ids.insert(list.ids.begin() + k, ++last_id);
        } else if (op < 960) {
            const std::uint32_t k = rng() % count;
            moved(list.at + k * size, size, Moves::gone);
            moved(list.at + (k + 1) * size, (count - k - 1) * size, -std::int32_t(size));
            list.ids.erase(list.ids.begin() + k);
        } else if (op < 990) {      // a block of its own, or back
            const std::uint32_t to = &list == &lists[0] ? 1000u + rng() % 2 * 50000 : 101000u + rng() % 2 * 50000;
            if (to != list.at) moved(list.at, count * size, std::int32_t(to - list.at));
            list.at = to;
        } else {                    // a relayout: the lists after each other, in either order
            std::uint32_t to = 1000 + rng() % 4 * 500;
            const std::uint32_t first = rng() % 2;
            moves.begin();
            for (List* each : {&lists[first], &lists[1 - first]}) {
                if (each->ids.empty()) continue;
                moves.collect(each->at, each->bytes(), to);
                ++steps;
                each->at = to;
                to += each->bytes();
            }
            moves.relaid(c);
            ++steps;
            moved(lists[1].at, lists[1].bytes(), std::int32_t(151000u - lists[1].at));   // both have room again
            lists[1].at = 151000;
        }
        if (i == 20000) {
            moves.replaced(c);
            content = steps;
            for (const View& v : views) CHECK(moves.follow({v.offset, size}, v.version, root_end).offset == XC_FAILED);
            views.clear();
        }
        const List& seen = lists[rng() % 2];
        if (i % 64 == 0 && !seen.ids.empty()) {
            const std::uint32_t k = rng() % std::uint32_t(seen.ids.size());
            const std::uint32_t n = 1 + rng() % (std::min)(std::uint32_t(seen.ids.size()) - k, 1u << rng() % 6);
            View v{seen.at + k * size, c.version, steps, {seen.ids.begin() + k, seen.ids.begin() + k + n}};
            if (views.size() < 400) views.push_back(std::move(v));
            else views[rng() % 400] = std::move(v);
        }
        if (i % 1000 != 0) continue;
        std::map<std::uint32_t, std::uint32_t> now;     // where each element lies
        for (const List& each : lists)
            for (std::uint32_t k = 0; k < each.ids.size(); ++k) now[each.ids[k]] = each.at + k * size;
        for (const View& v : views) {
            const std::uint32_t bytes = std::uint32_t(v.ids.size()) * size;
            refuse = rng() % 2 != 0;    // then it walks where it would make a list
            const Moves::Run run = moves.follow({v.offset, bytes}, v.version, root_end);
            refuse = false;
            CHECK(run.offset == moves.follow({v.offset, 1}, v.version, root_end).offset);
            CHECK(moves.follow({40, size}, v.version, root_end).offset == 40);
            if (run.offset == XC_FAILED) {
                CHECK(steps - v.step > 32768);
                ++old;
                continue;
            }
            const auto first = now.find(v.ids[0]);
            CHECK(run.offset == (first == now.end() ? XC_REMOVED : first->second));
            if (first == now.end()) continue;
            CHECK(run.bytes != 0 && run.bytes % size == 0 && run.bytes <= bytes);
            std::uint32_t side_by_side = 1;
            while (side_by_side < v.ids.size()) {
                const auto next = now.find(v.ids[side_by_side]);
                if (next == now.end() || next->second != first->second + side_by_side * size) break;
                ++side_by_side;
            }
            CHECK(run.bytes <= side_by_side * size);
            ++alone;
            together += side_by_side > 1;
            whole += side_by_side > 1 && run.bytes == side_by_side * size;
        }
    }
    CHECK(steps - content > 65536 && old != 0 && alone > 1000);
    CHECK(whole > together / 2);
}

// Misuse, and what a freed buffer leaves behind.
static void run_lifetime() {
    CHECK(xc_abi() >> 32 == XC_INTERFACE);
    const XType& type = tables::table_of<tests::Tree>();
    const auto make = [&](std::uint32_t maximum) {
        return xc_new(&type, detail::wire_schema_hash<tests::Tree>(), detail::wire_root_type_id<tests::Tree>(), maximum);
    };
    XCtl* const c = make(1u << 16);
    CHECK(c && c->rootEnd == 0 && xc_verify(c) == std::uint32_t(XErrc::no_root));
    std::uint32_t bytes = 1;
    CHECK(xc_wire(c, &bytes) == nullptr && c->error != 0 && bytes == 0);
    CHECK(xc_reset(c) == 0);
    const std::uint32_t version = c->version, title = XWIRE_PAYLOAD_BEGIN + std::uint32_t(schema::member_t<tests::Tree, 5>::offset);
    CHECK(xc_follow(c, title, version) == title);
    const std::string much(1u << 17, 'x');
    CHECK(xc_set_text(c, title, much.data(), std::uint32_t(much.size())) == XC_FAILED);
    CHECK(c->error == std::uint32_t(XErrc::capacity_exceeded));
    CHECK(xc_set_text(c, title, much.data(), 100) == 0);
    // A write through an old pointer, into a block that is free by now.
    std::int32_t delta;
    std::memcpy(&delta, c->image + title, sizeof delta);
    const std::uint32_t nodes = XWIRE_PAYLOAD_BEGIN + std::uint32_t(schema::member_t<tests::Tree, 1>::offset);
    CHECK(xc_open(c, &tables::table_of<decltype(tests::Tree::nodes)>(), nodes, 0) != XC_FAILED);    // behind the title
    CHECK(xc_set_text(c, title, much.data(), 5000) == 0 && xc_verify(c) == 0);
    std::memset(c->image + title + delta, 0xFF, 8);
    CHECK(xc_verify(c) == std::uint32_t(XErrc::invalid_payload));
    CHECK(xc_load(c, much.data(), 10, 0) != 0 && c->rootEnd == 0 && xc_follow(c, title, version) == XC_FAILED);
    xc_free(c);
    CHECK(c->core == nullptr && c->version != version && xc_follow(c, title, version) == XC_FAILED);
    // The next buffer takes the block: the old view stays dead.
    XCtl* const next = make(1u << 16);
    CHECK(next == c && xc_reset(next) == 0 && xc_follow(next, title, version) == XC_FAILED);
    xc_free(next);
    // Buffers of several threads, each its own.
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&] {
            for (int i = 0; i < 200; ++i) {
                XCtl* const mine = make(1u << 16);
                if (!mine || xc_reset(mine) != 0 || xc_set_text(mine, title, much.data(), 50) != 0) std::abort();
                xc_free(mine);
            }
        });
    for (auto& t : threads) t.join();
}

// Steps for each type, 4000 unless given; a longer run by hand takes more.
int main(int argc, char** argv) {
    const int steps = argc > 1 ? std::atoi(argv[1]) : 4000;
    const std::uint32_t first = argc > 2 ? std::uint32_t(std::atoi(argv[2])) : 1;
    run_lifetime();
    run_long_lived();
    run_changes();
    for (std::uint32_t seed = first; seed < first + 4; ++seed) run_moves(seed);
    step = 0;
    for (std::uint32_t seed = first; seed < first + 4; ++seed) {
        run<tests::Tree>(seed, seed % 4 == 1 ? large : 2000u + 500u * (seed % 5), steps / 4);
        run<kitchen::Kitchen>(seed, seed % 4 == 1 ? large : 4000u + 1000u * (seed % 5), steps / 4);
    }
    const int edits = step;
    CHECK(refusals > edits / 100);   // the small maxima were reached
    const int refused = run_damaged<tests::Tree>(first, steps) + run_damaged<kitchen::Kitchen>(first, steps);
    std::printf("native core: %d edits (%d without room), %d damaged messages (%d refused) ok\n", edits,
                refusals, step - edits, refused);
    return 0;
}
