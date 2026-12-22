// Whole objects through proxies: `=` and set() copy records, containers,
// optionals, variants and arrays, rebind() re-aims; containers take std ranges
// and give copies; XVector's own operations; iteration over sets and maps; the
// proxies of optionals and strings as values. And the writes that have nowhere
// to go: a missing key, an alternative that is not held, a buffer without a
// root. test_proxy_touch and test_transact run the same operations at random on
// every storage, against deltas and rollbacks.
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace xo = xbuffer;

namespace pc {
struct Hit {
    std::int32_t dmg{};
};
struct Heal {
    std::int32_t who{};
    std::int32_t left{};
};
struct Item {
    std::int32_t id{};
    xo::XString name;
    xo::XVector<std::int32_t> values;
};
struct Unit {
    std::int32_t id{};
    xo::XString name;
    xo::XVector<Item> items;
    xo::XSet<std::int32_t> tags;
    xo::XSet<xo::XString> words;
    xo::XMap<xo::XString, std::int32_t> stats;
    xo::XMap<std::int32_t, Item> bag;
    xo::XOptional<xo::XString> note;
    xo::XOptional<Item> best;
    xo::XVariant<Hit, Heal> last;
    std::int32_t slots[3]{};
};
struct Root {
    xo::XVector<Unit> units;
    Unit hero;
    xo::XVector<std::int32_t> numbers;
    xo::XVector<xo::XString> lines;
    std::int32_t counter{};
    Heal spot{};
    std::array<std::int32_t, 2> pair{};
};
struct Other {
    std::int32_t x{};
};
} // namespace pc
XBUFFER_RECORD(pc::Hit, dmg)
XBUFFER_RECORD(pc::Heal, who, left)
XBUFFER_RECORD(pc::Item, id, name, values)
XBUFFER_RECORD(pc::Unit, id, name, items, tags, words, stats, bag, note, best, last, slots)
XBUFFER_RECORD(pc::Root, units, hero, numbers, lines, counter, spot, pair)
XBUFFER_RECORD(pc::Other, x)
XBUFFER_REGISTER_SCHEMA_NAME(pc::Root, "test.proxy_copy.Root")
XBUFFER_REGISTER_SCHEMA_NAME(pc::Other, "test.proxy_copy.Other")

namespace {
using Buffer = xo::XBuffer<pc::Root>;
using Strings = std::vector<std::string>;
using Ints = std::vector<std::int32_t>;

[[noreturn]] void fail(const std::string& message) {
    std::cerr << "test_proxy_copy FAILED: " << message << "\n";
    std::exit(1);
}
void check(bool condition, const std::string& message) {
    if (!condition) fail(message);
}
void ok(const Buffer& b, const std::string& what) { check(b.ok(), what + ": " + to_string(b.error())); }
// The write before this recorded `code`; the failure is taken back.
void recorded(Buffer& b, xo::XErrc code, const std::string& what) {
    check(b.error() == code, what + ": " + to_string(b.error()) + " instead of " + to_string(code));
    check(std::string_view(b.error_message()).size() > 20, "a failure without a sentence");
    b.clear_error();
}

const std::string kLong = "a name with a block of its own ";

template <class ItemRef>
void fill_item(ItemRef item, int seed) {
    item.id() = seed;
    item.name() = seed % 2 ? kLong + std::to_string(seed) : std::to_string(seed);
    item.values() = Ints{seed, seed + 1, seed + 2};
}
template <class UnitRef>
void fill(UnitRef u, int seed) {
    u.id() = seed;
    u.name() = kLong + std::to_string(seed);
    for (int i = 0; i < 3; ++i) fill_item(u.items().emplace_back(), seed + i);
    u.tags() = {seed, seed + 2, seed + 1};
    u.words() = Strings{"b" + std::to_string(seed), kLong};
    u.stats() = {{"hp", seed}, {"a rather long key", seed + 1}};
    fill_item(u.bag()[seed], seed);
    u.note() = kLong + "note " + std::to_string(seed);
    fill_item(u.best().emplace(), seed + 7);
    u.last().template emplace<pc::Heal>(seed, seed + 1);
    u.slots()[1] = seed;
}
std::string text(const pc::Item& i) {
    std::string out = std::to_string(i.id) + ":" + std::string(i.name) + "[";
    for (int v : i.values) out += std::to_string(v) + ",";
    return out + "]";
}
std::string text(const pc::Unit& u) {
    std::string out = std::to_string(u.id) + "/" + std::string(u.name) + "/";
    for (const auto& i : u.items) out += text(i);
    for (int t : u.tags) out += "#" + std::to_string(t);
    for (const auto& w : u.words) out += "'" + std::string(w);
    for (const auto& [k, v] : u.stats) out += std::string(k) + "=" + std::to_string(v) + ";";
    for (const auto& [k, v] : u.bag) out += std::to_string(k) + "=" + text(v) + ";";
    if (u.note) out += "note " + std::string(*u.note);
    if (u.best) out += "best " + text(*u.best);
    if (u.last.holds<pc::Hit>()) out += "hit";
    if (const auto* h = u.last.get_if<pc::Heal>()) out += "heal " + std::to_string(h->who);
    for (int s : u.slots) out += "," + std::to_string(s);
    return out;
}
template <class Ref>
std::string text_of(Ref ref) {
    std::string out;
    (void)ref.batch([&](auto& object) { out = text(object); });
    return out;
}
std::string all(Buffer& b) {
    return b.read([](const pc::Root& r) {
        std::string out = text(r.hero);
        for (const auto& u : r.units) out += "\n" + text(u);
        for (int n : r.numbers) out += " " + std::to_string(n);
        for (const auto& l : r.lines) out += " " + std::string(l);
        return out;
    });
}
void whole(Buffer& b, const std::string& what) {
    ok(b, what);
    check(b.try_clone().has_value(), what + ": the content is not whole");
}

// ---- copies ------------------------------------------------------------------------
void copies() {
    // Starts small, so the copies move the buffer again and again.
    Buffer b = Buffer::create(512);
    auto units = b.root().units();
    fill(b.root().hero(), 100);
    const std::string hero = text_of(b.root().hero());
    for (int i = 0; i < 12; ++i) {
        units.emplace_back();
        units[static_cast<std::uint32_t>(i)] = b.root().hero();   // from another kind of path
        check(text_of(units[static_cast<std::uint32_t>(i)]) == hero, "record from the root");
    }
    fill(units.emplace_back(), 200);
    const std::string last = text_of(units[12]);
    units[3] = units[12];
    check(text_of(units[3]) == last && text_of(units[4]) == hero && text_of(units[12]) == last, "record = record");
    units[3] = units[3];
    check(text_of(units[3]) == last, "a record to itself");
    check(b.root().hero().set(units[3]) && text_of(b.root().hero()) == last, "set(proxy)");

    // Each kind on its own.
    auto to = units[5], from = units[12];
    to.items() = from.items();
    to.tags() = from.tags();
    to.words() = from.words();
    to.stats() = from.stats();
    to.bag() = from.bag();
    to.note() = from.note();
    to.best() = from.best();
    to.last() = from.last();
    to.slots() = from.slots();
    to.id() = from.id();
    to.name() = from.name();
    check(text_of(to) == last, "every field on its own: " + text_of(to));
    to.note().reset();
    from.note() = to.note();
    check(!from.note().has_value(), "an absent optional");
    units[0].items()[1] = units[12].bag().find(200);
    check(text_of(units[0].items()[1]) == text_of(units[12].bag()[200]), "a map's value into a vector");
    units[0].best() = units[1].best();
    whole(b, "copies");

    // From another buffer.
    Buffer other = Buffer::create();
    other.root().hero() = b.root().units()[3];
    other.root().units().push_back(b.root().units()[3]);
    check(text_of(other.root().hero()) == last && text_of(other.root().units()[0]) == last, "from another buffer");
    whole(other, "from another buffer");
}

void rebinding() {
    Buffer b = Buffer::create();
    auto units = b.root().units();
    for (int i = 0; i < 3; ++i) units.emplace_back().id() = i;
    auto u = units[0];
    u.rebind(units[2]);
    u.id() = 20;
    auto id = units[0].id();
    id.rebind(units[1].id());
    id = 10;
    check(units[0].id() == 0 && units[1].id() == 10 && units[2].id() == 20, "rebind");
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    u = units[1];
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif
    u.id() = 11;
    check(units[1].id() == 11 && units[2].id() == 20, "a named record proxy still re-aims");
    whole(b, "rebinding");
}

void refusals() {
    Buffer b = Buffer::create(4096, xo::maximum_capacity(24576));
    auto root = b.root();
    fill(root.hero(), 1);
    fill(root.units().emplace_back(), 2);
    const std::string before = all(b);
    check(!root.hero().set(root.units()[9]), "a source that is not there");
    recorded(b, xo::XErrc::out_of_range, "a source that is not there");
    root.units()[9] = root.hero();
    recorded(b, xo::XErrc::out_of_range, "a target that is not there");
    check(!root.units().push_back(root.units()[9]), "push_back of nothing");
    recorded(b, xo::XErrc::out_of_range, "push_back of nothing");
    check(!root.numbers().sort() || b.ok(), "sort of an empty vector");
    check(!root.numbers().erase(0, 1), "erase past the end");
    recorded(b, xo::XErrc::out_of_range, "erase past the end");
    check(!root.numbers().swap(0, 0), "swap past the end");
    recorded(b, xo::XErrc::out_of_range, "swap past the end");
    check(all(b) == before, "a refused operation changed something");

    // No room: the target stays as it was.
    Buffer big = Buffer::create();
    fill(big.root().hero(), 3);
    big.root().hero().name() = std::string(30000, 'x');
    root.hero() = big.root().hero();
    recorded(b, xo::XErrc::capacity_exceeded, "a record that does not fit");
    root.lines() = Strings(300, std::string(100, 'y'));
    recorded(b, xo::XErrc::capacity_exceeded, "a range that does not fit");
    check(all(b) == before, "a copy without room changed something");
    root.hero() = root.units()[0];
    whole(b, "after the failures");
}

// ---- containers -----------------------------------------------------------------------
void containers() {
    Buffer b = Buffer::create(512);
    auto root = b.root();
    auto numbers = root.numbers();
    numbers = Ints{5, 3, 4, 1};
    numbers = numbers.copy();
    check(numbers.sort() && numbers.copy() == Ints{1, 3, 4, 5}, "sort");
    check(numbers.reverse() && numbers.rotate(1) && numbers.swap(0, 3) && numbers.copy() == Ints{5, 3, 1, 4}, "order");
    check(numbers.append_range(std::set<int>{8, 7}) && numbers.erase(1, 3) && numbers.copy() == Ints{5, 4, 7, 8}, "ranges");
    check(numbers.stable_erase_if([](int v) { return v == 4; }) == 1 && erase_if(numbers, [](int v) { return v > 7; }) == 1,
          "erase_if");
    root.numbers() = {9, 8};
    check(root.numbers().copy() == Ints{9, 8} && numbers.push_back(7) && numbers.size() == 3, "= {...}");

    root.lines() = Strings{"b", kLong};
    root.lines().push_back("c");
    root.lines().push_back(std::string("d"));
    root.lines().insert(1, kLong + "1");
    check(root.lines().copy() == Strings{"b", kLong + "1", kLong, "c", "d"}, "strings");
    root.lines() = {"x", "y"};
    check(root.lines().sort([](const auto& x, const auto& y) { return y < x; }) && root.lines()[0] == "y", "strings in descending order");

    check(root.lines().sort() && root.lines()[0] == "x", "strings in order");
    check(root.lines().sort(std::greater<>{}) && root.lines()[0] == "y", "strings in std::greater order");

    auto hero = root.hero();
    fill_item(hero.items().emplace_back(), 5);
    fill_item(hero.items().emplace_back(), 3);
    check(hero.items().sort({}, &pc::Item::id) && hero.items()[0].id() == 3 && hero.items()[1].name() == kLong + "5",
          "records in order");
    check(hero.items().sort({}, &pc::Item::name) && hero.items()[0].id() == 3, "records in the order of a string");
    hero.tags() = Ints{5, 1, 5};
    check(hero.tags().insert(std::set<int>{1, 2, 3}) == 2 && hero.tags().copy() == Ints{1, 2, 3, 5}, "set");
    hero.words() = {"b", "a"};
    check(hero.words().insert({"a"}) == 0 && hero.words().insert(Strings{"c", "a"}) == 1 && hero.words().copy() == Strings{"a", "b", "c"}, "set of strings");
    const std::map<std::string, int> more{{"hp", 1}, {"mp", 2}};
    hero.stats() = more;
    check(hero.stats().insert(std::map<std::string, int>{{"hp", 5}, {kLong, 3}}) == 1, "map insert");
    check(!hero.stats().insert({"hp", 5}) && hero.stats().insert({{"hp", 5}, {"a", 1}, {"b", 1}}) == 2, "map insert {...}");
    check(hero.stats().erase("a") && hero.stats().erase("b"), "map erase");
    check(hero.stats().copy() == std::vector<std::pair<std::string, int>>{{kLong, 3}, {"hp", 1}, {"mp", 2}}, "map copy");

    int sum = 0;
    std::string words;
    for (int t : hero.tags()) sum += t;
    for (auto w : hero.words()) words += w.copy();
    for (auto [key, value] : hero.stats()) {
        words += key.copy();
        value += 10;
    }
    for (auto e : hero.stats()) sum += e.value();
    check(sum == 11 + 36 && words == "abc" + kLong + "hpmp", "iteration: " + words + std::to_string(sum));
    auto it = hero.tags().begin();
    ++it;
    auto second = hero.tags().begin();
    second = it;
    check(*second == 2 && second.index() == 1, "an iterator is a value");
    whole(b, "containers");
}

// [key] finds or inserts at one place, also with a key that lies in the map.
void subscripts() {
    Buffer b = Buffer::create(512);
    auto stats = b.root().hero().stats();
    std::map<std::string, int> model;
    for (int i = 0; i < 400; ++i) {
        const std::string key = i % 3 ? std::to_string(i * 7919 % 211) : kLong + std::to_string(i * 31 % 97);
        stats[key] += i;
        model[key] += i;
        if (i % 50 == 0) {
            std::string_view inside;
            (void)stats.batch([&](auto& m) { inside = m.begin()->first.view(); });
            const std::string name(inside);
            stats[inside] = i;
            model[name] = i;
        }
    }
    check(stats.size() == model.size(), "subscript size");
    for (auto [key, value] : stats) check(model.at(key) == value, "subscript value");
    whole(b, "subscripts");
}

// ---- ranges inside a transaction ----------------------------------------------------------
// Each needs more storage than there is, and at the maximum fails as a whole.
void transactions() {
    Buffer from = Buffer::create();
    fill(from.root().hero(), 5);
    const Strings many(100, kLong + kLong + kLong);
    Strings names;
    std::map<std::string, int> entries;
    for (const auto& s : many) names.push_back(s + std::to_string(names.size()));
    for (const auto& s : names) entries.emplace(s, 1);
    using Ref = decltype(from.root());
    const std::pair<const char*, std::function<void(Ref)>> writes[] = {
        {"vector =", [&](Ref r) { r.lines() = many; }},
        {"vector append_range", [&](Ref r) { (void)r.lines().append_range(many); }},
        {"vector append_range of a filtered range", [&](Ref r) {
            (void)r.lines().append_range(many | std::views::filter([](const auto& s) { return !s.empty(); }));
        }},
        {"set =", [&](Ref r) { r.hero().words() = names; }},
        {"set insert", [&](Ref r) { (void)r.hero().words().insert(names); }},
        {"map =", [&](Ref r) { r.hero().stats() = entries; }},
        {"map insert", [&](Ref r) { (void)r.hero().stats().insert(entries); }},
        {"records of another buffer", [&](Ref r) {
            from.read([&](const pc::Root& o) {
                for (int i = 0; i < 40; ++i) (void)r.hero().items().append_range(o.hero.items);
            });
        }},
        {"strings of the same buffer", [&](Ref r) {
            for (int i = 0; i < 9; ++i) (void)r.lines().append_range(r.lines().copy());
        }},
    };
    for (const auto& [what, write] : writes) {
        Buffer plain = Buffer::create(1024, xo::maximum_capacity(1u << 20));
        Buffer small = Buffer::create(1024, xo::maximum_capacity(4096));
        for (Buffer* b : {&plain, &small}) {
            fill(b->root().hero(), 3);
            b->root().lines() = {kLong + "x", "y"};
        }
        Buffer changed = plain.try_clone().value();
        const auto apply = [&, &write = write](Ref r) { write(r); };
        write(plain.root());
        check(changed.transact(apply) && all(changed) == all(plain), std::string(what) + " in a transaction");
        whole(changed, what);
        const std::string before = all(small);
        check(!small.transact(apply) && all(small) == before, std::string(what) + " past the maximum");
        whole(small, what);
    }
}

// At the maximum a range write lays the content out again when that makes the
// room, as every proxy write does.
void at_the_maximum() {
    for (const bool transaction : {false, true}) {
        Buffer b = Buffer::create(1024, xo::maximum_capacity(16384));
        b.root().hero().words() = Strings{kLong, "a"};
        // Every round's strings are longer than the holes the last one left.
        for (std::size_t i = 0; i < 10; ++i) {
            const auto write = [&](auto r) {
                r.lines().clear();
                (void)r.lines().append_range(Strings(40, std::string(100 + 16 * i, 'x')));
            };
            if (transaction) check(bool(b.transact(write)), "a range at the maximum, in a transaction");
            else write(b.root());
            check(b.ok(), "a range at the maximum: " + std::string(to_string(b.error())) + ", round " + std::to_string(i));
        }
        check(b.root().lines().size() == 40 && b.root().hero().words().size() == 2, "after the ranges");
        whole(b, "at the maximum");
        // What does not fit at all.
        const std::string before = all(b);
        const bool grown = b.root().lines().append_range(Strings(400, kLong + kLong));
        check(!grown && b.error() == xo::XErrc::capacity_exceeded, "24 KB in 16 KiB");
        b.clear_error();
        check(all(b) == before, "a refused range changed something");
    }
}

// ---- optionals and strings --------------------------------------------------------------
void values() {
    Buffer b = Buffer::create();
    auto root = b.root();
    auto hero = root.hero();
    hero.note() = "text";
    check(hero.note()->copy() == "text" && (*hero.note()).size() == 4, "optional -> and *");
    hero.note() = std::nullopt;
    check(!hero.note(), "= nullopt");
    root.counter() = 4;
    check(root.counter()++ == 4 && root.counter()-- == 5 && root.counter() == 4, "postfix");
    hero.name() = "bob";
    const std::string name = hero.name();
    std::string again;
    again = hero.name();
    std::ostringstream out;
    out << hero.name() << 1;
    check(name == "bob" && again == "bob" && out.str() == "bob1", "a string proxy as std::string");
    root.spot() = pc::Heal{4, 5};
    root.pair() = {7, 8};
    check(root.spot().left() == 5 && root.pair().get()[1] == 8, "a whole plain value");
    whole(b, "values");
}

// A string proxy takes a string that lies in a buffer: another one, or its own,
// which may move while the string is written.
void strings_of_a_buffer() {
    Buffer from = Buffer::create();
    fill(from.root().hero(), 3);
    from.root().lines().push_back(kLong + "a line");
    const xo::XString& name = from.plain_root().hero.name;
    Buffer b = Buffer::create();
    auto hero = b.root().hero();
    hero.name() = name;
    b.root().lines().resize(2);
    b.root().lines()[0] = name;
    b.root().lines()[1] = from.plain_root().lines[0];
    hero.items().emplace_back().name() = name;
    hero.items().emplace_back();
    hero.items()[1].name() = from.plain_root().hero.items[1].name;
    hero.bag()[3].name() = name;
    hero.bag()[4].name() = from.plain_root().hero.bag.at(3).name;
    hero.note() = *from.plain_root().hero.note;
    *hero.note() = *from.plain_root().hero.note;
    ok(b, "strings of another buffer");
    const pc::Root& got = b.plain_root();
    check(got.hero.name == name && got.lines[0] == name && got.lines[1] == from.plain_root().lines[0] &&
              got.hero.items[0].name == name && got.hero.items[1].name == from.plain_root().hero.items[1].name &&
              got.hero.bag.at(3).name == name && got.hero.bag.at(4).name == from.plain_root().hero.bag.at(3).name &&
              *got.hero.note == *from.plain_root().hero.note,
          "strings of another buffer");

    const std::string text = name;
    for (int i = 0; i < 400; ++i) {
        auto line = b.root().lines().emplace_back();  // (moves the buffer: before the reference)
        line = b.plain_root().hero.name;
    }
    ok(b, "a string of the same buffer");
    check(b.read([&](const pc::Root& r) {
        std::size_t same = 0;
        for (const auto& line : r.lines) same += line == text;
        return same == 401;
    }), "a string of the same buffer");
    whole(b, "strings of a buffer");
}

// ---- writes that have nowhere to go -------------------------------------------------------
void missing_keys() {
    Buffer b = Buffer::create();
    auto hero = b.root().hero();
    fill(hero, 1);
    auto no = hero.stats().find("no");
    check(!no.valid() && no == 0 && !hero.bag().find(9).valid() && hero.bag().find(9).name() == "", "reads");
    check(b.root().units()[4].stats().find("hp") == 0, "a read of a map that is not there");
    ok(b, "reads of a missing key");
    no = 5;
    recorded(b, xo::XErrc::out_of_range, "find(missing) = v");
    hero.bag().find(9).id() = 1;
    recorded(b, xo::XErrc::out_of_range, "find(missing).field() = v");
    hero.bag().find(9) = hero.bag().find(1);
    recorded(b, xo::XErrc::out_of_range, "find(missing) = record");
    b.root().units()[4].stats().find("hp") = 1;
    recorded(b, xo::XErrc::out_of_range, "a write to a map that is not there");
    hero.stats()["no"] = 3;
    check(!no.valid() && hero.stats().find("no") == 3, "a proxy of a missing key stays without one");
    hero.stats().find("no") = 4;
    check(hero.stats()["no"] == 4, "find(present) = v");
    whole(b, "missing keys");
}

void alternatives() {
    Buffer b = Buffer::create();
    auto last = b.root().hero().last();
    auto heal = last.get<pc::Heal>();
    check(!heal.valid() && heal.who() == 0, "a read of an alternative that is not held");
    ok(b, "reads of an alternative");
    heal.who() = 1;
    recorded(b, xo::XErrc::out_of_range, "a write to an empty variant");
    last.emplace<pc::Heal>(7, 8);
    check(heal.valid() && heal.who() == 7, "the proxy follows the variant");
    heal.left() = 9;
    last.emplace<pc::Hit>().dmg() = 5;
    heal.who() = 6;
    recorded(b, xo::XErrc::out_of_range, "a write to the old alternative");
    check(last.get<pc::Hit>().dmg() == 5, "the old alternative wrote into the new one");
    whole(b, "alternatives");
}

// The value of an absent optional: reads give the T{} that is there, each write
// records out_of_range and changes nothing.
void absent_optionals() {
    using Ref = decltype(Buffer::create().root().hero());
    const std::string longer = kLong + kLong;
    Buffer other = Buffer::create();
    fill(other.root().hero(), 5);
    const std::pair<const char*, std::function<void(Ref)>> writes[] = {
        {"->id = ", [](Ref u) { u.best()->id() = 5; }},
        {"->id +=", [](Ref u) { u.best()->id() += 5; }},
        {"->id update", [](Ref u) { (void)u.best()->id().update([](std::int32_t& id) { id = 5; }); }},
        {"(*o).id =", [](Ref u) { (*u.best()).id() = 5; }},
        {"value() =", [&](Ref u) { u.best().value() = other.root().hero().items()[0]; }},
        {"value().batch", [](Ref u) { (void)u.best().value().batch([](pc::Item& i) { i.id = 5; }); }},
        {"->name = short", [](Ref u) { u.best()->name() = "x"; }},
        {"->name = long", [&](Ref u) { u.best()->name() = longer; }},
        {"->name append", [&](Ref u) { (void)u.best()->name().append(longer); }},
        {"->name = string of a buffer", [&](Ref u) { u.best()->name() = other.plain_root().hero.name; }},
        {"->name = proxy", [&](Ref u) { u.best()->name() = other.root().hero().name(); }},
        {"->values push_back", [](Ref u) { (void)u.best()->values().push_back(5); }},
        {"->values emplace_back", [](Ref u) { (void)u.best()->values().emplace_back(5); }},
        {"->values insert", [](Ref u) { (void)u.best()->values().insert(0, 5); }},
        {"->values resize", [](Ref u) { (void)u.best()->values().resize(5); }},
        {"->values reserve", [](Ref u) { (void)u.best()->values().reserve(5); }},
        {"->values =", [](Ref u) { u.best()->values() = Ints{1, 2}; }},
        {"->values append_range", [](Ref u) { (void)u.best()->values().append_range(Ints{1, 2}); }},
        {"->values = proxy", [&](Ref u) { u.best()->values() = other.root().numbers(); }},
        {"*string = short", [](Ref u) { *u.note() = "x"; }},
        {"*string = long", [&](Ref u) { *u.note() = longer; }},
        {"*string append", [&](Ref u) { (void)u.note()->append("x"); }},
        {"value().assign", [&](Ref u) { (void)u.note().value().assign(longer); }},
    };
    enum Way { plain, transaction, tracked };
    for (const auto& [what, write] : writes) {
        for (const Way way : {plain, transaction, tracked}) {
            const std::string name = std::string("an absent optional: ") + what + (way == plain ? "" : way == transaction ? ", transaction" : ", tracked");
            Buffer b = Buffer::create();
            fill(b.root().hero(), 3);
            b.root().hero().best().reset();
            b.root().hero().note().reset();
            xo::XDeltaBaseline base;
            std::string delta;
            if (way == tracked) check(bool(b.try_save_delta_into(delta, base)), name + ": the first delta");
            const std::string before = *b.try_save_verified();
            if (way == transaction) {
                const auto done = b.transact([&, &write = write](auto root) {
                    root.counter() = 9;
                    write(root.hero());
                    return true;
                });
                check(done.code() == xo::XErrc::out_of_range && b.ok(), name + ": committed");
            } else {
                write(b.root().hero());
                recorded(b, xo::XErrc::out_of_range, name);
            }
            check(*b.try_save_verified() == before, name + ": the content changed");
            // Present, the same write works.
            b.root().hero().best().emplace();
            b.root().hero().note().emplace();
            write(b.root().hero());
            ok(b, name + ", present");
            check(*b.try_save_verified() != before, name + ": no write to a present value");
            whole(b, name);
        }
    }

    // Through every kind of path, and read-only elements stay read-only.
    Buffer b = Buffer::create();
    fill(b.root().units().emplace_back(), 3);
    auto unit = b.root().units()[0];
    unit.best().reset();
    auto id = unit.best()->id();   // (made while absent)
    check(id.valid() && id == 0 && unit.best()->values().size() == 0 && unit.best()->name().copy().empty(),
          "reads of an absent value");
    b.root().hero().bag()[3].set(unit.best().value());
    ok(b, "a copy of an absent value");
    id = 6;
    recorded(b, xo::XErrc::out_of_range, "a proxy made while absent");
    unit.best().emplace();
    id = 6;
    check(id == 6 && b.ok(), "the proxy follows the optional");
    unit.best() = std::nullopt;
    id = 7;
    recorded(b, xo::XErrc::out_of_range, "absent again");
    check(id == 0, "absent again: a read");
    // Removals too; from an empty container they are no failure.
    const std::pair<const char*, std::function<void()>> removals[] = {
        {"->values clear", [&] { unit.best()->values().clear(); }},
        {"->values pop_back", [&] { unit.best()->values().pop_back(); }},
        {"->values erase", [&] { (void)unit.best()->values().erase(0); }},
        {"->name clear", [&] { unit.best()->name().clear(); }},
    };
    for (const auto& [what, remove] : removals) {
        remove();
        recorded(b, xo::XErrc::out_of_range, std::string("an absent optional: ") + what);
    }
    unit.best().emplace();
    for (const auto& [what, remove] : removals) {
        remove();
        ok(b, std::string("a present optional: ") + what);
    }
    whole(b, "absent optionals");
}

void no_root() {
    Buffer empty;
    auto early = empty.root();
    check(empty.root().counter() == 0 && !early.valid() && empty.root().units().size() == 0, "reads without a root");
    check(empty.ok(), "a read without a root is no failure");
    empty.root().counter() = 1;
    recorded(empty, xo::XErrc::no_root, "a scalar without a root");
    empty.root().numbers().push_back(1);
    recorded(empty, xo::XErrc::no_root, "push_back without a root");
    empty.root().hero().name() = "x";
    recorded(empty, xo::XErrc::no_root, "a string without a root");
    empty.root().hero() = early.hero();
    recorded(empty, xo::XErrc::no_root, "a record without a root");

    Buffer full = Buffer::create();
    full.root().counter() = 3;
    auto kept = full.root();
    Buffer taken = std::move(full);
    full.root().counter() = 4;   // NOLINT: the moved-from buffer is empty
    recorded(full, xo::XErrc::no_root, "a moved-from buffer");
    kept.counter() += 1;
    check(taken.root().counter() == 4 && taken.ok() && full.ok(), "the proxy follows the content");

    // A buffer that has got its content since: the early proxy still names
    // nothing.
    empty = std::move(taken);
    early.counter() = 9;
    check(empty.ok() && empty.root().counter() == 4, "the proxy of a buffer that is gone");
    empty.raw().ref<pc::Other>().x() = 1;
    recorded(empty, xo::XErrc::no_root, "another root type");
    whole(empty, "no root");
}

// A buffer without storage gets its content from each entry that gives it
// some, after a proxy of it was read and a write through it recorded no_root.
void content_after_a_proxy() {
    Buffer src = Buffer::create();
    src.root().counter() = 7;
    fill(src.root().hero(), 3);
    xo::XReceiver<xo::XLink::server_peer> peer(xo::maximum_capacity(1u << 20));
    xo::XReceiver<xo::XLink::from_client> uplink(xo::maximum_capacity(1u << 20));
    const std::string wire = *src.try_save_verified();
    const auto in_place = [&](auto& rx, Buffer& b) -> xo::XStatus {
        const auto room = rx.prepare(b, wire.size());
        if (!room) return room.error();
        std::memcpy(room->data(), wire.data(), wire.size());
        return rx.commit(b, wire.size());
    };
    const std::pair<const char*, std::function<bool(Buffer&)>> entries[] = {
        {"reload, server peer", [&](Buffer& b) { return bool(peer.reload(b, wire)); }},
        {"reload, client", [&](Buffer& b) { return bool(uplink.reload(b, wire)); }},
        {"commit, server peer", [&](Buffer& b) { return bool(in_place(peer, b)); }},
        {"commit, client", [&](Buffer& b) { return bool(in_place(uplink, b)); }},
        {"a key delta", [&](Buffer& b) {
             xo::XDeltaCursor cursor;
             xo::XDeltaBaseline base;
             std::string key;
             return src.try_save_delta_into(key, base) && peer.apply_delta(b, key, cursor);
         }},
        {"clone_into", [&](Buffer& b) { return bool(src.try_clone_into(b)); }},
    };
    for (const auto& [name, give] : entries) {
        const std::string what = std::string(name) + " after a proxy";
        for (const bool wrote : {false, true}) {
            Buffer b;
            auto early = b.root();
            check(early.counter() == 0, what + ": a read of nothing");
            if (wrote) early.counter() = 1;
            check(give(b), what + ": refused");
            ok(b, what);
            check(b.root().counter() == 7 && b.root().hero().items().size() == src.root().hero().items().size(),
                  what + ": the content");
            check(!early.valid(), what + ": the early proxy names something");
            early.counter() = 2;
            recorded(b, xo::XErrc::stale, what + ": a write through the early proxy");
            b.root().counter() += 1;
            b.root().hero().items().emplace_back().name() = std::string(200, 'n');
            check(b.root().counter() == 8, what + ": a write");
            whole(b, what);
        }
    }
}
} // namespace

int main() {
    copies();
    rebinding();
    refusals();
    containers();
    subscripts();
    transactions();
    at_the_maximum();
    values();
    strings_of_a_buffer();
    missing_keys();
    alternatives();
    absent_optionals();
    no_root();
    content_after_a_proxy();
    std::cout << "test_proxy_copy passed\n";
    return 0;
}
