// Writes whose argument lies in the buffer being written, and XOptional writes
// that fail.
//
// The argument of a proxy write may be part of the same buffer: a view of a
// string in it, a record, a key, the old value of the optional it is assigned
// to. The write may move the buffer, and moves elements, before it reads the
// argument. Every case runs on a received compact message whose storage is then
// filled, so an insertion moves the buffer, with strings inline in their heads and in a
// block, 1 to 9 elements, on a slot buffer and on a large relocating one,
// whose old address is unmapped after a move.
//
// The same writes run at the maximum, where room comes from inside the payload:
// the container takes a smaller block, or the content is laid out again, so the
// argument has gone from its place when it is read. And inside an edit() scope,
// where nothing may move: there a write at the maximum may fail, and one that
// passes the storage of an Explicit buffer.
//
// Every write also runs on a buffer that records what it touches (a delta
// carries only the touched bytes to a replica, so a write that did not touch
// what it changed is missing there), and in a transaction, committed and
// rolled back, with a delta after each.
//
// A write to an XOptional that fails leaves the value and the state as they
// were. Built with and without exceptions (tests/CMakeLists.txt).
#undef NDEBUG
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "experimental/xbuffer_hash_map.hpp"
#include "xbuffer_receiver.hpp"
#include "support/checked_delta.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace args_test {

namespace xo = xbuffer;

struct Item {
    std::int32_t id{};
    xo::XString name;
    xo::XVector<std::int32_t> values;
};
struct Root {
    xo::XOptional<std::int32_t> hp;
    xo::XOptional<xo::XString> tag;
    xo::XOptional<xo::XVector<std::int32_t>> nums;
    xo::XOptional<Item> item;
    xo::XString text;
    xo::XVector<xo::XString> names;
    xo::XVector<Item> rows;
    xo::XVector<std::int32_t> ints;
    xo::XSet<xo::XString> words;
    xo::XMap<std::int32_t, xo::XString> by_id;
    xo::XMap<xo::XString, xo::XString> by_name;
    xo::XMap<xo::XString, std::int32_t> counts;
    xo::XMap<std::int32_t, Item> items;
    xo::XHashMap<xo::XString, xo::XString> hashed;
    xo::XOptional<std::int32_t> no_hp;
    xo::XOptional<xo::XString> no_tag;
    xo::XVector<std::uint8_t> padding;
    xo::XVector<std::uint8_t> filler;
};

} // namespace args_test

XBUFFER_RECORD(args_test::Item, id, name, values)
XBUFFER_RECORD(args_test::Root, hp, tag, nums, item, text, names, rows, ints, words, by_id, by_name, counts, items,
               hashed, no_hp, no_tag, padding, filler)
XBUFFER_REGISTER_SCHEMA_NAME(args_test::Root, "test.write_arguments.Root")

using namespace args_test;
using Buffer = xo::XBuffer<Root>;

namespace {

int failures = 0;
int cases = 0;
int moves = 0;
int refused = 0;
int undelivered = 0;

void check(bool ok, const std::string& what) {
    ++cases;
    if (ok) return;
    ++failures;
    std::printf("FAILED: %s\n", what.c_str());
}

// ---- arguments in the same buffer ----------------------------------------------

// A type of the program that views characters, as a string library's own view does.
struct Text {
    std::string_view chars;
    operator std::string_view() const noexcept { return chars; }
};

struct Setup {
    std::uint32_t count;   // elements of every container
    bool inlined;          // strings that fit in their heads
    bool large;            // a relocating buffer above the slot sizes
    int left = -1;         // at the maximum: the bytes left under it (-1: far from it)
    std::string label() const {
        return std::to_string(count) + " elements, " + (inlined ? "inline" : "long") + " strings, " +
               (large ? "relocating" : "slot") + (left < 0 ? "" : ", " + std::to_string(left) + " bytes left");
    }
    // Text i: "b0ab", "b1ab", ... Its tail from 1 sorts before every text, so
    // a new key made of it goes to the front and moves the others.
    std::string text(std::uint32_t i) const {
        return "b" + std::to_string(i) + (inlined ? "ab" : "ab, a string too long for its head");
    }
};

void fill(Item& item, const Setup& s, std::uint32_t i) {
    item.id = std::int32_t(i);
    item.name.assign(s.text(i));
    item.values.assign(3, std::int32_t(i));
}
bool is(const Item& item, const Setup& s, std::uint32_t i) {
    return item.id == std::int32_t(i) && item.name.view() == s.text(i) && item.values.size() == 3 &&
           item.values[2] == std::int32_t(i);
}

std::string message(const Setup& s) {
    Buffer b = Buffer::create(std::size_t(64) << 10, xo::maximum_capacity(std::size_t(4) << 20)
                                                         .with_growth(xo::XGrowPolicy::Automatic));
    const bool ok = b.edit([&](Root& r) {
        r.hp = 7;
        r.tag = std::string_view(s.text(0));
        r.nums.emplace().assign(6, 4);
        r.nums->push_back(5);
        fill(r.item.emplace(), s, 0);
        r.text.assign(s.text(0));
        for (std::uint32_t i = 0; i < s.count; ++i) {
            const std::string text = s.text(i);
            r.names.emplace_back(text);
            fill(r.rows.emplace_back(), s, i);
            r.ints.push_back(std::int32_t(i));
            r.words.insert(text);
            r.by_id.insert_or_assign(std::int32_t(i) + 10, text);
            r.by_name.insert_or_assign(text, text);
            r.hashed.insert_or_assign(text, text);
            r.counts.insert_or_assign(text, std::int32_t(i));
            fill(r.items[std::int32_t(i) + 10], s, i);
        }
        if (s.large) r.padding.resize(std::size_t(600) << 10);
    }, std::size_t(1) << 20);
    if (!ok || !b.ok()) {
        std::printf("setup failed: %s\n", xo::to_string(b.error()));
        std::exit(1);
    }
    return b.save_compact();
}

// How a write runs: by itself, in a buffer that records its touches, in a
// transaction of such a buffer, or in an edit() scope.
enum class Run { plain, tracked, committed, rolled_back, scoped };
constexpr std::array<const char*, 5> kRuns = {"", ", tracked", ", committed", ", rolled back", ", in edit()"};

// The receiver of a buffer's deltas, which carry only what was touched.
struct Replica {
    xo::XDeltaBaseline baseline{xo::XDeltaRecord::touches};
    xo::XDeltaCursor cursor;
    Buffer buffer = Buffer::create(4096, xo::maximum_capacity(std::size_t(4) << 20).with_growth(xo::XGrowPolicy::Automatic));

    // (`full`: `from` is at its maximum and has no room for the directory of
    // its free blocks. A delta patches the image, so there is none.)
    bool take(Buffer& from, bool& full) {
        const auto delta = xo::try_save_delta<Root>(from.raw(), baseline);
        full = !delta && delta.error().code == xo::XErrc::capacity_exceeded;
        // (Empty: nothing was touched.)
        return delta && (delta->empty() ||
                         xbuffer_test::apply_checked(buffer, xo::XByteView(*delta), cursor).has_value());
    }
};

// write(proxy, plain root): the plain root is read for the arguments only.
// `spare`: the map `counts` has room, so the write only moves its entries.
template <class Write, class Good>
void in_the_buffer(const char* name, const Setup& s, const std::string& wire, bool spare, Run how, Write write, Good good) {
    const std::string what = std::string(name) + ", " + s.label() + kRuns[std::size_t(how)];
    // (At the maximum the content is less than a quarter of it: every write
    // fits once the filler has gone.)
    const std::size_t maximum = s.left < 0 ? std::size_t(4) << 20 : (wire.size() * 4 + 4096) & ~std::size_t(7);
    xo::XReceiver<xo::XLink::from_client> rx(
        s.large ? xo::relocating(maximum)
                : s.left < 0 ? xo::maximum_capacity(maximum).with_growth(xo::XGrowPolicy::Explicit)
                             : xo::maximum_capacity(maximum));
    auto got = rx.load<Root, xo::XCheck::full>(wire);
    if (!got) return check(false, what + ": message refused");
    Buffer& b = *got;
    // Take the rest of the storage, so a write that needs room moves the buffer.
    if (spare) check(b.root().counts().reserve(s.count + 4), what + ": reserve");
    if (s.left >= 0) {
        const std::size_t rest = maximum - b.raw().arena()->used_end - std::size_t(s.left);
        check(b.root().filler().reserve(std::uint32_t(rest)), what + ": filler");
#if !defined(XBUFFER_STRESS_LAYOUT)  // (which laid the content out for the filler)
        check(b.raw().arena()->used_end + std::size_t(s.left) == maximum, what + ": not at the maximum");
#endif
    } else if (const std::size_t room = b.raw().reservation_limit() - b.raw().arena()->used_end; !spare && room > 64) {
        check(b.root().filler().reserve(std::uint32_t(room - 48)), what + ": filler");
    }
    Replica replica;
    const bool delta = how != Run::plain && how != Run::scoped;
    bool full = false;
    if (delta) {
        // The second delta starts a period with nothing touched.
        check(replica.take(b, full) && replica.take(b, full), what + ": the first deltas");
    }
    const std::string old = how == Run::rolled_back ? b.save_verified({xo::XWireEmission::dense}) : std::string();
    const char* const before = b.raw().data();
    if (how == Run::plain || how == Run::tracked) {
        write(b.root(), b.plain_root());
    } else if (how == Run::scoped) {
        (void)b.edit([&](const Root& p) { write(b.root(), p); });
        if (!b.ok()) {
            ++refused;
            check(b.error() == (s.left < 0 && !s.large ? xo::XErrc::out_of_storage : xo::XErrc::capacity_exceeded), what + ": " + xo::to_string(b.error()));
            b.clear_error();
            return check(b.try_save_compact().has_value(), what + ": send refused after the failure");
        }
    } else {
        const auto status = b.raw().transact<Root>([&](xo::XRef<Root>& root) {
            write(root, b.plain_root());
            check(b.ok() && good(b.plain_root()), what + ": wrong content in the transaction");
            return how == Run::committed;
        });
        check(status.has_value() == (how == Run::committed), what + ": the transaction's result");
    }
    moves += b.raw().data() != before;
    check(b.ok(), what + ": " + xo::to_string(b.error()));
    if (how == Run::rolled_back)
        check(b.save_verified({xo::XWireEmission::dense}) == old, what + ": the content changed");
    else
        check(good(b.plain_root()), what + ": wrong content");
    check(b.try_save_compact().has_value(), what + ": send refused");
    if (delta) {
        const bool taken = replica.take(b, full);
        if (full && s.left >= 0) {
            ++undelivered;
            return;
        }
        check(taken, what + ": the delta after it");
        check(replica.buffer.save_verified({xo::XWireEmission::dense}) == b.save_verified({xo::XWireEmission::dense}),
              what + ": the replica differs");
    }
}
template <class Write, class Good>
void in_the_buffer(const char* name, const Setup& s, const std::string& wire, bool spare, Write write, Good good) {
    for (const Run how : {Run::plain, Run::tracked, Run::committed, Run::rolled_back, Run::scoped})
        in_the_buffer(name, s, wire, spare, how, write, good);
}

void arguments_in_the_buffer(const Setup& s) {
    const std::string wire = message(s);
    const std::uint32_t last = s.count - 1;
    const std::string text = s.text(0);
    const std::string tail = s.text(last).substr(1);
    const auto run = [&](const char* name, auto write, auto good) { in_the_buffer(name, s, wire, false, write, good); };

    // An optional's own value, and another field.
    run("optional = its own scalar", [](auto r, const Root& p) { r.hp() = p.hp.value_; },
        [](const Root& p) { return p.hp && *p.hp == 7; });
    run("optional = part of its own string", [](auto r, const Root& p) { r.tag() = p.tag->view().substr(1); },
        [&](const Root& p) { return p.tag && p.tag->view() == std::string_view(text).substr(1); });
    run("optional emplace(part of its own string)",
        [](auto r, const Root& p) { (void)r.tag().emplace(p.tag->view().substr(1)); },
        [&](const Root& p) { return p.tag && p.tag->view() == std::string_view(text).substr(1); });
    run("optional = part of its own vector",
        [](auto r, const Root& p) { r.nums() = std::span<const std::int32_t>(p.nums->data() + 1, 6); },
        [](const Root& p) { return p.nums && p.nums->size() == 6 && (*p.nums)[0] == 4 && (*p.nums)[5] == 5; });
    run("absent optional = another string",
        [](auto r, const Root& p) {
            r.tag().reset();
            r.tag() = p.text.view();
        },
        [&](const Root& p) { return p.tag && p.tag->view() == text; });
    run("absent optional = a scalar", [](auto r, const Root& p) { r.no_hp() = p.ints[0]; },
        [](const Root& p) { return p.no_hp && *p.no_hp == 0; });
    run("absent optional = part of another string", [](auto r, const Root& p) { r.no_tag() = p.text.view().substr(1); },
        [&](const Root& p) { return p.no_tag && p.no_tag->view() == std::string_view(text).substr(1); });
    run("string = part of itself", [](auto r, const Root& p) { r.text() = p.text.view().substr(1); },
        [&](const Root& p) { return p.text.view() == std::string_view(text).substr(1); });
    run("string = the proxy of another string", [&](auto r, const Root&) { r.text() = r.names()[last]; },
        [&](const Root& p) { return p.text.view() == s.text(last); });
    run("string = its own proxy", [](auto r, const Root&) { r.text() = r.text(); },
        [&](const Root& p) { return p.text.view() == text; });
    run("string = the proxy of a key", [&](auto r, const Root&) { r.text() = r.by_name().entry(last).key(); },
        [&](const Root& p) { return p.text.view() == s.text(last); });
    run("an empty string = the proxy of another string",
        [&](auto r, const Root&) {
            r.text().clear();
            r.text() = r.names()[last];
        },
        [&](const Root& p) { return p.text.view() == s.text(last); });

    // Vectors.
    run("names emplace_back(view)", [&](auto r, const Root& p) { (void)r.names().emplace_back(p.names[last].view()); },
        [&](const Root& p) { return p.names.size() == s.count + 1 && p.names[s.count].view() == s.text(last); });
    run("names push_back(own element)", [&](auto r, const Root& p) { (void)r.names().push_back(p.names[last]); },
        [&](const Root& p) { return p.names.size() == s.count + 1 && p.names[s.count].view() == s.text(last); });
    run("names insert(front, own element)", [&](auto r, const Root& p) { (void)r.names().insert(0, p.names[last]); },
        [&](const Root& p) {
            return p.names.size() == s.count + 1 && p.names[0].view() == s.text(last) && p.names[1].view() == text;
        });
    run("names append(own elements)",
        [](auto r, const Root& p) { (void)r.names().append(std::span<const xo::XString>(p.names.data(), p.names.size())); },
        [&](const Root& p) {
            bool ok = p.names.size() == 2 * s.count;
            for (std::uint32_t i = 0; ok && i < 2 * s.count; ++i) ok = p.names[i].view() == s.text(i % s.count);
            return ok;
        });
    run("rows push_back(own element)", [&](auto r, const Root& p) { (void)r.rows().push_back(p.rows[last]); },
        [&](const Root& p) { return p.rows.size() == s.count + 1 && is(p.rows[s.count], s, last); });
    run("rows insert(front, own element)", [&](auto r, const Root& p) { (void)r.rows().insert(0, p.rows[last]); },
        [&](const Root& p) { return p.rows.size() == s.count + 1 && is(p.rows[0], s, last) && is(p.rows[1], s, 0); });
    run("rows append(own elements)",
        [](auto r, const Root& p) { (void)r.rows().append(std::span<const Item>(p.rows.data(), p.rows.size())); },
        [&](const Root& p) {
            bool ok = p.rows.size() == 2 * s.count;
            for (std::uint32_t i = 0; ok && i < 2 * s.count; ++i) ok = is(p.rows[i], s, i % s.count);
            return ok;
        });
    run("ints insert(front, own element)", [&](auto r, const Root& p) { (void)r.ints().insert(0, p.ints[last]); },
        [&](const Root& p) { return p.ints.size() == s.count + 1 && p.ints[0] == std::int32_t(last); });

    // Sets and maps: a new key made of an old one goes to the front.
    run("words insert(part of its own element)",
        [&](auto r, const Root& p) { (void)r.words().insert((p.words.end() - 1)->view().substr(1)); },
        [&](const Root& p) { return p.words.size() == s.count + 1 && p.words.begin()->view() == tail; });
    run("words insert(a type that views part of its own element)",
        [&](auto r, const Root& p) { (void)r.words().insert(Text{(p.words.end() - 1)->view().substr(1)}); },
        [&](const Root& p) { return p.words.size() == s.count + 1 && p.words.begin()->view() == tail; });
    run("words insert(a string of the buffer)",
        [&](auto r, const Root& p) {
            check(r.words().erase(text), "words erase");   // (moves nothing)
            (void)r.words().insert(p.text);
        },
        [&](const Root& p) { return p.words.size() == s.count && p.words.begin()->view() == text; });
    run("by_id insert_or_assign(new, own value)",
        [&](auto r, const Root& p) { (void)r.by_id().insert_or_assign(1, p.by_id.find(10)->second); },
        [&](const Root& p) { return p.by_id.size() == s.count + 1 && p.by_id.begin()->second.view() == text; });
    run("by_id insert_or_assign(old, part of its value)",
        [&](auto r, const Root& p) { (void)r.by_id().insert_or_assign(10, p.by_id.find(10)->second.view().substr(1)); },
        [&](const Root& p) {
            return p.by_id.size() == s.count && p.by_id.begin()->second.view() == std::string_view(text).substr(1);
        });
    run("by_id try_emplace(new, view)",
        [&](auto r, const Root& p) { (void)r.by_id().try_emplace(1, p.by_id.find(10)->second.view()); },
        [&](const Root& p) { return p.by_id.size() == s.count + 1 && p.by_id.begin()->second.view() == text; });
    run("by_name insert_or_assign(part of its key, own value)",
        [&](auto r, const Root& p) {
            const auto& e = *(p.by_name.end() - 1);
            (void)r.by_name().insert_or_assign(e.first.view().substr(1), e.second);
        },
        [&](const Root& p) {
            return p.by_name.size() == s.count + 1 && p.by_name.begin()->first.view() == tail &&
                   p.by_name.begin()->second.view() == s.text(last);
        });
    run("by_name try_emplace(part of its key, view)",
        [&](auto r, const Root& p) {
            const auto& e = *(p.by_name.end() - 1);
            (void)r.by_name().try_emplace(e.first.view().substr(1), e.second.view());
        },
        [&](const Root& p) {
            return p.by_name.size() == s.count + 1 && p.by_name.begin()->first.view() == tail &&
                   p.by_name.begin()->second.view() == s.text(last);
        });
    run("by_name[part of its key] = view",
        [&](auto r, const Root& p) { r.by_name()[(p.by_name.end() - 1)->first.view().substr(1)] = "new"; },
        [&](const Root& p) {
            return p.by_name.size() == s.count + 1 && p.by_name.begin()->first.view() == tail &&
                   p.by_name.begin()->second.view() == "new";
        });
    run("by_name insert_or_assign(own key, another value)",
        [&](auto r, const Root& p) {
            (void)r.by_name().insert_or_assign(p.by_name.begin()->first, (p.by_name.end() - 1)->second.view().substr(1));
        },
        [&](const Root& p) {
            return p.by_name.size() == s.count && p.by_name.begin()->first.view() == text &&
                   p.by_name.begin()->second.view() == tail;
        });
    run("by_name insert_or_assign(a type that views part of its key, own value)",
        [&](auto r, const Root& p) {
            const auto& e = *(p.by_name.end() - 1);
            (void)r.by_name().insert_or_assign(Text{e.first.view().substr(1)}, e.second);
        },
        [&](const Root& p) {
            return p.by_name.size() == s.count + 1 && p.by_name.begin()->first.view() == tail &&
                   p.by_name.begin()->second.view() == s.text(last);
        });
    run("by_name try_emplace(a type that views part of its key, own value)",
        [&](auto r, const Root& p) {
            const auto& e = *(p.by_name.end() - 1);
            (void)r.by_name().try_emplace(Text{e.first.view().substr(1)}, e.second);
        },
        [&](const Root& p) {
            return p.by_name.size() == s.count + 1 && p.by_name.begin()->first.view() == tail &&
                   p.by_name.begin()->second.view() == s.text(last);
        });
    // The same in a map that keeps the order of insertion.
    const auto hashed_new = [&](const Root& p, std::string_view value) {
        const auto it = p.hashed.find(tail);
        return p.hashed.size() == s.count + 1 && it != p.hashed.end() && it->second.view() == value &&
               p.hashed.at(text).view() == text;
    };
    run("hashed try_emplace(part of its key, own value)",
        [&](auto r, const Root& p) {
            const auto& e = *(p.hashed.end() - 1);
            (void)r.hashed().try_emplace(e.first.view().substr(1), e.second);
        },
        [&](const Root& p) { return hashed_new(p, s.text(last)); });
    run("hashed insert_or_assign(part of its key, view)",
        [&](auto r, const Root& p) {
            const auto& e = *(p.hashed.end() - 1);
            (void)r.hashed().insert_or_assign(e.first.view().substr(1), e.second.view());
        },
        [&](const Root& p) { return hashed_new(p, s.text(last)); });
    run("hashed insert_or_assign(own key, another value)",
        [&](auto r, const Root& p) {
            (void)r.hashed().insert_or_assign(p.hashed.begin()->first.view(), (p.hashed.end() - 1)->second.view().substr(1));
        },
        [&](const Root& p) { return p.hashed.size() == s.count && p.hashed.at(text).view() == tail; });
    run("hashed[part of its key] = view",
        [&](auto r, const Root& p) { r.hashed()[(p.hashed.end() - 1)->first.view().substr(1)] = "new"; },
        [&](const Root& p) { return hashed_new(p, "new"); });
    // Present, and a value that is assigned in place.
    run("counts[the proxy of a string] = 9", [&](auto r, const Root&) { r.counts()[r.names()[last]] = 9; },
        [&](const Root& p) { return p.counts.size() == s.count && (p.counts.end() - 1)->second == 9; });
    run("counts insert_or_assign(old, 9)",
        [&](auto r, const Root& p) { (void)r.counts().insert_or_assign((p.counts.end() - 1)->first.view(), 9); },
        [&](const Root& p) { return p.counts.size() == s.count && (p.counts.end() - 1)->second == 9; });
    for (const bool spare : {false, true})
        in_the_buffer(spare ? "counts[part of its key] = 9, with room" : "counts[part of its key] = 9", s, wire, spare,
            [&](auto r, const Root& p) { r.counts()[(p.counts.end() - 1)->first.view().substr(1)] = 9; },
            [&](const Root& p) {
                return p.counts.size() == s.count + 1 && p.counts.begin()->first.view() == tail &&
                       p.counts.begin()->second == 9 && (p.counts.end() - 1)->second == std::int32_t(last);
            });
    run("items insert_or_assign(new, own value)",
        [&](auto r, const Root& p) { (void)r.items().insert_or_assign(1, p.items.find(10)->second); },
        [&](const Root& p) { return p.items.size() == s.count + 1 && is(p.items.begin()->second, s, 0); });
    run("items try_emplace(new, own value)",
        [&](auto r, const Root& p) { (void)r.items().try_emplace(1, p.items.find(10)->second); },
        [&](const Root& p) { return p.items.size() == s.count + 1 && is(p.items.begin()->second, s, 0); });

    // Plain references: no move, the same arguments.
    run("edit: optional = part of its own string",
        [](auto r, const Root&) { (void)r.batch([](Root& w) { w.tag = w.tag->view().substr(1); }); },
        [&](const Root& p) { return p.tag && p.tag->view() == std::string_view(text).substr(1); });
    run("edit: optional = itself", [](auto r, const Root&) { (void)r.batch([](Root& w) { w.item = *w.item; }, 1024); },
        [&](const Root& p) { return p.item && is(*p.item, s, 0); });
}

// ---- XOptional writes that fail --------------------------------------------------

// f(root) under edit(): whether it failed. The recorded failure is cleared.
template <class F>
bool edit_fails(Buffer& b, F&& f) {
    bool failed = false;
#if XBUFFER_NO_EXCEPTIONS
    failed = !b.edit(f);
#else
    try {
        failed = !b.edit(f);
    } catch (const xo::XException&) {
        failed = true;
    }
#endif
    b.clear_error();
    return failed;
}

void failed_writes(bool present) {
    const std::string state = present ? "present" : "absent";
    const std::string old = "the old value, longer than its head";
    Buffer b = Buffer::create(1024, xo::maximum_capacity(1024).with_growth(xo::XGrowPolicy::Explicit));
    Buffer donor = Buffer::create(16384);
    const bool made = donor.edit([&](Root& r) {
        r.rows.emplace_back().name.assign("fits in the space that is left");
        r.rows[0].values.assign(2000, 1);
        r.names.emplace_back(std::string(5000, 'x'));
        r.ints.assign(2000, 1);
    }, 32768);
    const Root& big = donor.plain_root();
    if (present) {
        auto r = b.root();
        r.tag() = old;
        r.nums().emplace().assign({1, 2, 3});
        r.item().emplace().name() = old;
    }
    check(made && donor.ok() && b.ok(), "failed writes: setup");
    const auto unchanged = [&](const std::string& what) {
        const Root& r = b.plain_root();
        check(r.tag.has_value() == present && r.tag.value_.view() == (present ? old : std::string()),
              what + ": string, " + state);
        check(r.nums.has_value() == present && r.nums.value_.size() == (present ? 3u : 0u), what + ": vector, " + state);
        check(r.item.has_value() == present, what + ": record state, " + state);
        // A record is assigned member by member; an absent one is T{} again.
        if (!present) check(r.item.value_.name.empty() && r.item.value_.values.empty(), what + ": record, " + state);
        check(b.try_save_verified().has_value(), what + ": send, " + state);
    };
    const auto recorded = [&](const std::string& what) {
        check(b.error() == xo::XErrc::capacity_exceeded, what + ": error, " + state);
        b.clear_error();
    };

    check(!b.root().tag().set(std::string(5000, 'x')), "set of a long string must fail, " + state);
    recorded("set string");
    unchanged("set string");
    b.root().tag() = std::string(5000, 'x');
    recorded("= string");
    unchanged("= string");
    (void)b.root().tag().emplace(std::string(5000, 'x'));
    recorded("emplace string");
    unchanged("emplace string");
    b.root().nums() = std::span<const std::int32_t>(big.ints.data(), big.ints.size());
    recorded("= vector");
    unchanged("= vector");

    check(edit_fails(b, [&](Root& r) { r.tag = std::string_view(std::string(5000, 'x')); }), "edit string must fail");
    unchanged("edit string");
    check(edit_fails(b, [&](Root& r) { r.tag.emplace(big.names[0]); }), "edit XString must fail");
    unchanged("edit XString");
    check(edit_fails(b, [&](Root& r) { r.nums = big.ints; }), "edit vector must fail");
    unchanged("edit vector");
    check(edit_fails(b, [&](Root& r) { r.item = big.rows[0]; }), "edit record must fail");
    unchanged("edit record");

    // The buffer takes writes afterwards.
    b.root().tag() = "short";
    check(b.ok() && b.plain_root().tag && b.plain_root().tag->view() == "short",
          "a write after a failed one, " + state);
}

// A named proxy names another object after rebind(); the objects stay as they
// were. Scalars and strings copy the value (the rest of `=`: test_proxy_copy).
void rebinding() {
    Buffer b = Buffer::create(4096);
    auto r = b.root();
    r.rows().emplace_back().id() = 1;
    r.rows().emplace_back().id() = 2;
    auto row = r.rows()[0];
    row.rebind(r.rows()[1]);
    row.id() = 3;
    auto names = r.names();
    const auto same = names;
    names.rebind(same);
    (void)names.emplace_back("one");
    auto tag = r.tag();
    tag.rebind(r.tag());
    tag = "two";
    r.rows()[0].name() = "three";
    r.rows()[1].name() = r.rows()[0].name();
    r.ints().append({4, 5});
    r.ints()[0] = r.ints()[1];
    const Root& p = b.plain_root();
    check(b.ok() && p.rows[0].id == 1 && p.rows[1].id == 3 && p.names.size() == 1 && p.tag && p.tag->view() == "two" &&
              p.rows[1].name.view() == "three" && p.ints[0] == 5,
          "a named proxy is made to name another object");
}

} // namespace

int main() {
    for (const bool large : {false, true})
        for (const bool inlined : {false, true})
            for (std::uint32_t count = 1; count <= 9; ++count) {
                const int before = moves;
                arguments_in_the_buffer({count, inlined, large});
                check(moves > before, "the buffer must move for some writes");
            }
    for (const int left : {0, 40, 160, 640})
        for (const bool inlined : {false, true})
            for (const std::uint32_t count : {1u, 2u, 4u, 5u, 8u, 9u}) arguments_in_the_buffer({count, inlined, false, left});
    failed_writes(true);
    failed_writes(false);
    rebinding();
    if (failures != 0) {
        std::printf("test_write_arguments: %d of %d checks failed\n", failures, cases);
        return 1;
    }
    std::printf("test_write_arguments ok: %d checks, %d moves, %d refused in a scope, %d without a delta\n",
                cases, moves, refused, undelivered);
    return 0;
}
