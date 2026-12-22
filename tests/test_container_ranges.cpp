// The common ways to use the containers on plain references: whole ranges
// (= range, = {...}, assign, insert, append_range, erase), the std::set and
// std::map operations of XSet and XMap, at(), erase_if, XOptional and XString
// as values, and loading from any run of bytes. test_received_mutation runs
// the ranges against std models on every storage; here: results, sources inside
// the container itself, failures that change nothing, and what is refused at
// compile time.
#include "xbuffer.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <list>
#include <map>
#include <optional>
#include <random>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace xo = xbuffer;

namespace cr {
struct Item {
    std::int32_t id{};
    xo::XString name;
    xo::XVector<std::int32_t> values;
};
// Not listed as ordinary: elements move one by one or are rebuilt.
struct Floats {
    xo::XSet<float> keys;
};
struct Root {
    xo::XVector<std::int32_t> numbers;
    xo::XVector<xo::XString> lines;
    xo::XVector<Item> items;
    xo::XVector<xo::XVector<std::int32_t>> lists;
    xo::XVector<Floats> floats;
    xo::XSet<std::int32_t> ids;
    xo::XSet<xo::XString> words;
    xo::XSet<double> reals;
    xo::XMap<xo::XString, std::int32_t> counts;
    xo::XMap<std::int32_t, xo::XVector<std::int32_t>> groups;
    xo::XMap<std::int32_t, Item> by_id;
    xo::XOptional<xo::XString> note;
    xo::XOptional<std::int32_t> level;
    xo::XVector<char> chars;
    xo::XString text;
};
} // namespace cr
XBUFFER_RECORD(cr::Item, id, name, values)
XBUFFER_RECORD(cr::Floats, keys)
XBUFFER_RECORD(cr::Root, numbers, lines, items, lists, floats, ids, words, reals, counts, groups, by_id, note, level, chars, text)
XBUFFER_REGISTER_SCHEMA_NAME(cr::Root, "test.container_ranges.Root")

namespace {
using Buffer = xo::XBuffer<cr::Root>;
using Strings = std::vector<std::string>;
using Ints = std::vector<std::int32_t>;

[[noreturn]] void fail(const std::string& message) {
    std::cerr << "test_container_ranges FAILED: " << message << "\n";
    std::exit(1);
}
void check(bool condition, const std::string& message) {
    if (!condition) fail(message);
}
void edit(Buffer& b, const char* what, void (*change)(cr::Root&)) {
    const bool done = b.edit(change);
    check(done, std::string(what) + ": " + to_string(b.error()));
}

template <class C>
Strings strings(const C& c) {
    Strings out;
    for (const auto& s : c) out.emplace_back(s);
    return out;
}
Ints ints(const auto& c) { return Ints(c.begin(), c.end()); }

// ---- compile time --------------------------------------------------------------
template <class T, class U>
concept assigns = requires(T& t, U&& u) { t = std::forward<U>(u); };
static_assert(assigns<xo::XVector<std::int32_t>, Ints&> && assigns<xo::XVector<std::int32_t>, std::set<short>>);
static_assert(assigns<xo::XVector<xo::XString>, Strings> && assigns<xo::XVector<xo::XString>, std::array<const char*, 2>>);
static_assert(assigns<xo::XVector<xo::XVector<std::int32_t>>, std::vector<Ints>>);
static_assert(!assigns<xo::XVector<xo::XString>, Ints> && !assigns<xo::XVector<std::int32_t>, Strings>);
static_assert(!assigns<xo::XVector<char>, const char (&)[4]>);   // it would store the terminator
static_assert(assigns<xo::XSet<xo::XString>, Strings> && !assigns<xo::XSet<xo::XString>, Ints>);
static_assert(assigns<xo::XMap<xo::XString, std::int32_t>, std::map<std::string, int>>);
static_assert(!assigns<xo::XMap<xo::XString, std::int32_t>, Strings>);
static_assert(!std::is_constructible_v<xo::XString, int> && !std::is_constructible_v<xo::XVector<int>, Strings>);
template <class C>
concept appends = requires(xo::XString& s, C c) { s += c; };
static_assert(appends<char> && appends<const char*> && !appends<int>);   // 65 is not 'A'
static_assert(std::is_convertible_v<const xo::XString&, std::string> && std::is_convertible_v<const xo::XString&, std::string_view>);

// ---- vectors ---------------------------------------------------------------------
void vectors() {
    Buffer b = Buffer::create();
    edit(b, "vectors", [](cr::Root& r) {
        r.numbers = {5, 4, 3};
        check(ints(r.numbers) == Ints{5, 4, 3}, "= {...}");
        r.numbers = std::list<int>{1, 2};
        check(ints(r.numbers) == Ints{1, 2}, "= std::list");
        r.numbers.insert(r.numbers.begin() + 1, {7, 8, 9});
        r.numbers.append_range(std::vector<short>{6});
        r.numbers.append_range(Ints{0});
        check(ints(r.numbers) == Ints{1, 7, 8, 9, 2, 6, 0}, "insert and append_range");
        check(r.numbers.erase(r.numbers.begin() + 1, r.numbers.begin() + 4) - r.numbers.begin() == 1, "erase returns the next");
        r.numbers.erase(r.numbers.begin(), r.numbers.begin());
        check(ints(r.numbers) == Ints{1, 2, 6, 0}, "erase of a range");
        r.numbers.erase(std::remove_if(r.numbers.begin(), r.numbers.end(), [](int v) { return v < 2; }), r.numbers.end());
        check(ints(r.numbers) == Ints{2, 6} && r.numbers.at(1) == 6, "erase(remove_if)");
        check(erase_if(r.numbers, [](int v) { return v == 2; }) == 1 && r.numbers.size() == 1, "erase_if");
        r.numbers = {};
        check(r.numbers.empty(), "= {}");
        r.numbers.erase(r.numbers.begin(), r.numbers.end());
        r.numbers.insert(r.numbers.end(), r.numbers.begin(), r.numbers.end());

        const Strings names{"one", "a second line of some length", "", "the fourth line, also long"};
        r.lines = names;
        r.lines = r.lines;
        check(strings(r.lines) == names, "= std::vector<std::string>");
        r.lines.insert(r.lines.begin() + 1, names.begin(), names.begin() + 2);
        check(strings(r.lines) == Strings{names[0], names[0], names[1], names[1], names[2], names[3]}, "insert of strings");
        r.lines = {"x", "a braced string that is long"};
        check(strings(r.lines) == Strings{"x", "a braced string that is long"}, "= {strings}");
        r.lines.assign(names | std::views::transform([](const std::string& s) { return s + "!"; }));
        check(r.lines.size() == 4 && r.lines.back() == "the fourth line, also long!", "assign of a view");

        r.lists = std::vector<Ints>{{1, 2}, {}, {3}};
        check(r.lists.size() == 3 && ints(r.lists[0]) == Ints{1, 2} && ints(r.lists[2]) == Ints{3}, "nested ranges");
        r.chars = std::string("abc");
        check(r.chars.size() == 3, "characters");
    });
}

// The source lies in the container itself, and the insertion takes a new block.
void own_elements() {
    Buffer b = Buffer::create();
    edit(b, "own elements", [](cr::Root& r) {
        for (int i = 0; i < 5; ++i) {
            cr::Item& x = r.items.emplace_back();
            x.id = i;
            x.name = i % 2 ? "short" : "an item name with a block of its own";
            x.values = {i, i + 1};
            r.numbers.push_back(i);
        }
        r.lines.emplace_back("something behind them, so that no block grows in place");
        for (int round = 0; round < 3; ++round) {
            const auto n = r.items.size();
            r.items.insert(r.items.begin() + 1, r.items.begin(), r.items.end());
            r.numbers.insert(r.numbers.begin() + 1, r.numbers.begin(), r.numbers.end());
            check(r.items.size() == 2 * n && r.numbers.size() == 2 * n, "size");
            for (std::uint32_t i = 0; i < r.items.size(); ++i) {
                const auto id = r.items[i].id;
                check(id == r.numbers[i], "records and integers in the same order");
                check(r.items[i].name == (id % 2 ? "short" : "an item name with a block of its own") &&
                          ints(r.items[i].values) == Ints{id, id + 1}, "a copied record");
            }
        }
        r.items = r.items | std::views::filter([](const cr::Item& x) { return x.id == 3; });
        check(r.items.size() == 8 && r.items[7].name == "short", "= a view of itself");
        r.lines.append_range(r.lines);
        check(r.lines.size() == 2 && r.lines[0] == r.lines[1], "append_range of itself");
    });
    check(b.try_clone().has_value(), "the content is whole");
}

// Elements that cannot move as bytes (a set ordered by float keys inside).
void rebuilt_elements() {
    Buffer b = Buffer::create();
    edit(b, "rebuilt elements", [](cr::Root& r) {
        for (int i = 0; i < 6; ++i) r.floats.emplace_back().keys.insert(static_cast<float>(i));
        r.floats.insert(r.floats.begin() + 2, r.floats.begin(), r.floats.begin() + 2);
        r.floats.erase(r.floats.begin() + 4, r.floats.begin() + 6);
        std::string order;
        for (const auto& f : r.floats) order += std::to_string(static_cast<int>(*f.keys.begin()));
        check(order == "010145", "order " + order);
    });
}

// Repeated appends grow by doubling: the bytes moved stay linear.
void amortized() {
    Buffer b = Buffer::create();
    edit(b, "amortized", [](cr::Root& r) {
        int blocks = 0;
        std::uint32_t capacity = 0;
        for (int i = 0; i < 4000; ++i) {
            r.lines.append_range(std::array<const char*, 1>{"x"});
            blocks += r.lines.capacity() != capacity;
            capacity = r.lines.capacity();
        }
        check(blocks < 20, "append_range took " + std::to_string(blocks) + " blocks");
    });
}

// ---- sets and maps ------------------------------------------------------------------
void sets_and_maps() {
    Buffer b = Buffer::create();
    edit(b, "sets and maps", [](cr::Root& r) {
        r.ids = {4, 1, 9, 1};
        check(ints(r.ids) == Ints{1, 4, 9}, "set = {...}");
        r.ids.insert({3, 4});
        const Ints more{20, 2, 20};
        r.ids.insert(more.begin(), more.end());
        check(ints(r.ids) == Ints{1, 2, 3, 4, 9, 20} && r.ids.count(9) == 1 && r.ids.count(8) == 0, "set insert");
        check(*r.ids.lower_bound(5) == 9 && r.ids.lower_bound(21) == r.ids.end(), "set lower_bound");
        check(*r.ids.erase(r.ids.begin()) == 2, "set erase(it)");
        r.ids.erase(r.ids.begin(), r.ids.lower_bound(9));
        check(ints(r.ids) == Ints{9, 20} && r.ids.erase(9) == 1 && r.ids.erase(9) == 0, "set erase");
        r.ids = r.ids;
        r.ids = std::vector<long long>{(1ll << 32) + 1, 5, 1};   // compared as stored
        check(ints(r.ids) == Ints{1, 5}, "keys converted before they are ordered");

        r.words = Strings{"pear", "a rather long word for a set", "apple", "pear"};
        check(strings(r.words) == Strings{"a rather long word for a set", "apple", "pear"}, "set = strings");
        r.words.insert({"fig", "apple"});
        check(r.words.size() == 4 && r.words.contains("fig"), "set insert strings");
        r.words = std::array<const char*, 3>{"b", "a", "b"};
        check(strings(r.words) == Strings{"a", "b"}, "set = const char*");
        check(erase_if(r.words, [](const xo::XString& w) { return w == "a"; }) == 1, "set erase_if");
        r.lines = {"y", "x", "y"};
        r.words = r.lines;
        r.lines = r.words;
        check(strings(r.lines) == Strings{"x", "y"}, "a set and a vector from each other");

        r.counts = {{"two", 2}, {"one of the longer keys", 1}, {"two", 3}};
        check(r.counts.size() == 2 && r.counts.at("two") == 2, "map = {...} keeps the first of equal keys");
        r.counts.at("two") = 5;
        r.counts.insert({{"two", 9}, {"three", 3}});
        const std::map<std::string, int> model{{"four", 4}, {"five", 5}};
        r.counts.insert(model.begin(), model.end());
        check(r.counts.size() == 5 && r.counts.at("two") == 5 && r.counts.count("four") == 1, "map insert");
        const auto [at, added] = r.counts.insert({"six", 6});
        check(added && at->second == 6 && !r.counts.insert(std::pair("six", 7)).second, "map insert of one entry");
        check(!r.counts.insert(*at).second && r.counts.erase("six") == 1, "map insert of an entry that is there");
        check(r.counts.lower_bound("g")->first == "one of the longer keys", "map lower_bound");
        std::int32_t sum = 0;
        for (auto& [key, value] : r.counts) sum += value;
        check(sum == 18, "map iteration");
        check(erase_if(r.counts, [](const auto& e) { return e.second < 4; }) == 2, "map erase_if");
        check(r.counts.erase(r.counts.begin())->first == "four", "map erase(it)");
        r.counts.erase(r.counts.begin(), r.counts.end());
        check(r.counts.empty(), "map erase of a range");
        r.counts = model;
        check(r.counts.size() == 2 && r.counts.begin()->second == 5, "map = std::map");

        r.groups = std::map<int, Ints>{{2, {1, 2, 3}}, {1, {}}};
        check(r.groups.size() == 2 && ints(r.groups.at(2)) == Ints{1, 2, 3}, "map of ranges");
        r.by_id[3].name = "the third item has a long name";
        r.by_id[1].name = "one";
        r.by_id = r.by_id | std::views::filter([](const auto& e) { return e.first == 3; });
        check(r.by_id.size() == 1 && r.by_id.at(3).name == "the third item has a long name", "map = a view of itself");
        const auto& constant = r.by_id;
        check(constant.at(3).id == 0 && erase_if(r.by_id, [](const auto&) { return true; }) == 1, "records in a map");
    });
}

// Any order, repeated keys, against std::map; then sorted input.
void random_maps() {
    std::mt19937 random(7);
    Buffer b = Buffer::create();
    for (int round = 0; round < 200; ++round) {
        std::vector<std::pair<std::string, int>> entries;
        const std::size_t n = random() % 60;
        for (std::size_t i = 0; i < n; ++i) {
            const auto k = random() % 80;
            entries.emplace_back(k % 3 ? std::to_string(k) : "a key with a block of its own " + std::to_string(k), static_cast<int>(i));
        }
        const std::map<std::string, int> model(entries.begin(), entries.end());
        const auto same = [&](const cr::Root& r) {
            return r.counts.size() == model.size() &&
                   std::equal(r.counts.begin(), r.counts.end(), model.begin(),
                              [](const auto& x, const auto& y) { return x.first.view() == y.first && x.second == y.second; });
        };
        check(b.edit([&](cr::Root& r) { r.counts = entries; }) && b.read(same), "map = entries in any order");
        check(b.edit([&](cr::Root& r) { r.counts = model; }) && b.read(same), "map = sorted entries");
    }
    check(b.try_clone().has_value(), "the content is whole");
}

// A key of a wider type goes where the stored key belongs.
void converted_keys() {
    Buffer b = Buffer::create();
    edit(b, "converted keys", [](cr::Root& r) {
        const std::int64_t wide = std::int64_t(1) << 32;
        r.groups.try_emplace(5);
        r.groups.try_emplace(wide + 3);
        r.groups[wide + 1].push_back(1);
        r.groups[1u].push_back(2);
        r.groups.insert_or_assign(wide + 1, r.groups.at(3));
        r.groups.insert_or_assign(wide + 4, r.groups.at(3));
        std::string keys;
        for (auto& [k, v] : r.groups) keys += std::to_string(k);
        check(keys == "1345" && r.groups.at(1).empty() && !r.groups.contains(wide + 1), "keys " + keys);
        r.reals.insert(3);
        check(r.reals.contains(3.0), "an integer key of a set of double");
        auto& floats = r.floats.emplace_back().keys;
        floats = {0.5f, 0.25f};
        floats.insert(0.1);
        check(floats.contains(0.1) && floats.lower_bound(0.1) == floats.begin() && floats.erase(0.1) == 1, "0.1 as a float");
    });
}

// ---- optionals and strings -------------------------------------------------------------
void values() {
    Buffer b = Buffer::create();
    edit(b, "values", [](cr::Root& r) {
        check(r.note == std::nullopt && r.note.value_or("none") == "none" && !(r.note == ""), "an absent optional");
        r.note = "a note of a certain length";
        check(r.note == "a note of a certain length" && r.note != "b" && r.note.value() == "a note of a certain length", "==");
        check(r.note.value_or("none") == "a note of a certain length" && r.note != std::nullopt, "value_or");
        r.note = std::nullopt;
        check(!r.note && r.note->empty(), "= nullopt");
        r.level = 4;
        r.level.value() += 1;
        check(r.level == 5 && r.level.value_or(1) == 5, "a plain optional");

        r.text = "abc";
        r.text += 'd';
        const std::string copy = r.text;
        std::string other;
        other = r.text;
        other += r.text;
        const std::map<std::string, int> by_text{{"abcd", 1}};
        check(copy == "abcd" && other == "abcdabcd" && by_text.count(r.text) == 1, "a string as std::string");
        const std::string_view view = r.text;
        check(view.data() == r.text.data(), "a view is no copy");
    });
}

// ---- refusals ------------------------------------------------------------------------------
template <class F>
void refused(xo::XErrc code, const char* what, F change) {
    Buffer b = Buffer::create();
    edit(b, "build", [](cr::Root& r) {
        r.numbers = {1, 2, 3};
        r.counts = {{"a", 1}};
        r.reals = std::vector<double>{1.0, 2.0};
    });
    xo::XErrc got = xo::XErrc::ok;
    XBUFFER_TRY {
        (void)b.edit([&](cr::Root& r) { change(r); });
        got = b.error();
    } XBUFFER_CATCH(...) {
        got = b.error();
    }
    check(got == code, std::string(what) + ": " + to_string(got));
    b.clear_error();
    check(b.read([](const cr::Root& r) {
        return ints(r.numbers) == Ints{1, 2, 3} && r.counts.size() == 1 && r.counts.at("a") == 1 && r.reals.size() == 2;
    }), std::string(what) + ": something changed");
}
void refusals() {
    refused(xo::XErrc::out_of_range, "vector at", [](cr::Root& r) { r.numbers.at(3) = 7; });
    refused(xo::XErrc::out_of_range, "map at", [](cr::Root& r) { r.counts.at("b") = 7; });
    refused(xo::XErrc::out_of_range, "optional value", [](cr::Root& r) { r.note.value() = "x"; });
    refused(xo::XErrc::invalid_argument, "a NaN key", [](cr::Root& r) {
        r.reals = std::vector<double>{5.0, std::numeric_limits<double>::quiet_NaN()};
    });
}

// At the maximum: each operation fails as a whole or not at all.
void no_room() {
    for (int kind = 0; kind < 6; ++kind) {
        Buffer b = Buffer::create(4096, xo::maximum_capacity(16384));
        check(b.edit([](cr::Root& r) {
            r.lines = {"the first line, which has a block", "2", "the third line, which has a block"};
            r.words = {"a word that has a block of its own", "b"};
            r.counts = {{"a key that has a block of its own", 1}, {"k", 2}};
        }), "build");
        const auto state = [&] {
            return b.read([](const cr::Root& r) {
                std::string all;
                for (const auto& s : strings(r.lines)) all += s + "|";
                for (const auto& s : strings(r.words)) all += s + "|";
                for (const auto& [k, v] : r.counts) all += std::string(k) + "=" + std::to_string(v) + "|";
                return all;
            });
        };
        const std::string before = state();
        const Strings many(400, std::string(100, 'x'));   // 40 KB
        std::vector<std::pair<std::string, int>> entries;
        for (const auto& s : many) entries.emplace_back(s + std::to_string(entries.size()), 1);
        bool ok = true;
        XBUFFER_TRY {
            ok = b.edit([&](cr::Root& r) {
                switch (kind) {
                case 0: r.lines = many; break;
                case 1: r.lines.insert(r.lines.begin() + 1, many.begin(), many.end()); break;
                case 2: r.lines.append_range(many); break;
                case 3: r.counts = entries; break;
                case 4: r.counts = std::map<std::string, int>(entries.begin(), entries.end()); break;
                default: r.words = entries | std::views::transform([](const auto& e) { return e.first; }); break;
                }
                // Without exceptions the scope goes on, and its assignments
                // no longer replace anything.
                r.lines = Strings{};
                r.words = r.lines;
                r.counts = std::map<std::string, int>{};
                r.lines = {"new"};
            });
        } XBUFFER_CATCH(...) {
            ok = false;
        }
        check(!ok, "40 KB fit in 16 KiB, kind " + std::to_string(kind));
        b.clear_error();
        check(state() == before, "a failed operation changed something, kind " + std::to_string(kind));
        check(b.edit([](cr::Root& r) { r.lines[1] = "goes on"; }) &&
                  b.read([](const cr::Root& r) { return r.lines[1] == "goes on"; }), "a write after the failure");
        check(b.try_clone().has_value(), "the content is whole");
    }
}

// Growth by a range doubles, and takes less where the doubled block would
// pass the maximum: plain elements fill the buffer, records at least half of it
// (a block that no longer ends the storage of the scope leaves a hole).
void at_the_maximum() {
    const auto filled = [](auto member, std::size_t part, std::size_t least) {
        Buffer b = Buffer::create(4096, xo::maximum_capacity(16384));
        using T = typename std::remove_cvref_t<decltype(std::declval<cr::Root&>().*member)>::value_type;
        const std::vector<T> values(part);
        for (bool ok = true; ok;) {
            XBUFFER_TRY {
                ok = b.edit([&](cr::Root& r) {
                    if (part == 0) (r.*member).push_back(T{});
                    else (r.*member).insert((r.*member).end(), values.begin(), values.end());
                });
            } XBUFFER_CATCH(...) {
                ok = false;
            }
        }
        b.clear_error();
        const std::size_t bytes = b.read([&](const cr::Root& r) { return (r.*member).size() * sizeof(T); });
        check(bytes >= least, std::to_string(part) + " elements of " + std::to_string(sizeof(T)) + " bytes at a time end at " +
                                  std::to_string(bytes) + " of 16384 bytes");
    };
    for (const std::size_t part : {0u, 1u, 7u, 64u}) {
        filled(&cr::Root::numbers, part, 15800);
        filled(&cr::Root::chars, part, 15800);
        filled(&cr::Root::items, part, 7800);
    }
}

void any_bytes() {
    Buffer b = Buffer::create();
    edit(b, "build", [](cr::Root& r) { r.text = "a message in some bytes"; });
    std::string wire;
    check(b.try_save_verified_into(wire).has_value(), "save");
    const auto loads = [](const auto& bytes) {
        auto in = Buffer::try_load(bytes);
        return in.has_value() && in->read([](const cr::Root& r) { return r.text == "a message in some bytes"; });
    };
    const std::vector<char> chars(wire.begin(), wire.end());
    const std::vector<std::uint8_t> octets(wire.begin(), wire.end());
    check(loads(wire) && loads(chars) && loads(octets) && loads(std::span<const std::uint8_t>(octets)) &&
              loads(std::as_bytes(std::span(chars))), "load from any run of bytes");
}
} // namespace

int main() {
    vectors();
    own_elements();
    rebuilt_elements();
    amortized();
    sets_and_maps();
    random_maps();
    converted_keys();
    values();
    refusals();
    no_room();
    at_the_maximum();
    any_bytes();
    std::cout << "test_container_ranges passed\n";
    return 0;
}
