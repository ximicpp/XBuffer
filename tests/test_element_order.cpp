// XVector::sort, swap, reverse and rotate and xbuffer::swap: elements change
// places, what they own stays where it is. Random operations against std models
// for records with nested containers, strings, containers and plain elements;
// no allocation in the buffer; a throwing comparison changes nothing. Without
// exceptions: after the first failure of a scope no assignment replaces live
// contents, and loops that wait for an element to go still end.
#include "xbuffer.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace xo = xbuffer;

namespace eo {
struct Kid {
    std::int32_t id{};
    xo::XString name;
};
struct Node {
    std::int64_t id{};
    xo::XString name;
    xo::XVector<std::int32_t> numbers;
    xo::XVector<Kid> kids;
    xo::XOptional<xo::XString> note;
    xo::XMap<xo::XString, std::int32_t> tags;
    std::array<std::int32_t, 2> at{};
};
template <class T>
struct Named {
    T name;
};
struct Plain {
    std::int32_t id{};
    float weight{};
    bool operator==(const Plain&) const = default;
};
struct Root {
    xo::XVector<Node> nodes;
    xo::XVector<xo::XString> lines;
    xo::XVector<xo::XVector<std::int32_t>> lists;
    xo::XVector<Plain> plain;
    xo::XVector<std::int32_t> numbers;
};
struct KidModel {
    std::int32_t id = 0;
    std::string name;
};
struct NodeModel {
    std::int64_t id = 0;
    std::string name;
    std::vector<std::int32_t> numbers;
    std::vector<KidModel> kids;
    std::string note;   // empty: absent
    std::map<std::string, std::int32_t> tags;
    std::array<std::int32_t, 2> at{};
};
struct Model {
    std::vector<NodeModel> nodes;
    std::vector<std::string> lines;
    std::vector<std::vector<std::int32_t>> lists;
    std::vector<Plain> plain;
    std::vector<std::int32_t> numbers;
};
} // namespace eo
XBUFFER_RECORD(eo::Kid, id, name)
XBUFFER_RECORD(eo::Node, id, name, numbers, kids, note, tags, at)
XBUFFER_RECORD(eo::Plain, id, weight)
XBUFFER_RECORD(eo::Named<xo::XString>, name)
XBUFFER_RECORD(eo::Root, nodes, lines, lists, plain, numbers)
XBUFFER_REGISTER_SCHEMA_NAME(eo::Root, "test.element_order.Root")

namespace {
using Buffer = xo::XBuffer<eo::Root>;

[[noreturn]] void fail(const std::string& message) {
    std::cerr << "test_element_order FAILED: " << message << "\n";
    std::exit(1);
}
void check(bool condition, const std::string& message) {
    if (!condition) fail(message);
}

// xbuffer::swap takes what owns blocks in a buffer, and answers for any other
// type without an error, for generic code.
template <class T>
concept swappable_in_place = requires(T& a, T& b) { xo::swap(a, b); };
struct NoFieldList {
    std::string text;
};
static_assert(swappable_in_place<eo::Node> && swappable_in_place<xo::XString>);
static_assert(swappable_in_place<xo::XVector<std::int32_t>> && swappable_in_place<xo::XMap<xo::XString, std::int32_t>>);
static_assert(!swappable_in_place<eo::Plain> && !swappable_in_place<std::int32_t>);
static_assert(!swappable_in_place<std::string> && !swappable_in_place<std::vector<xo::XString>>);
static_assert(!swappable_in_place<NoFieldList>);

// `using std::swap; swap(a, b);`, which the std algorithms do, finds one best
// function. MSVC's std::swap has a second template parameter, as here, so
// constraints alone would not order a template of ours before it.
namespace msvc {
template <class T, std::enable_if_t<std::is_move_constructible_v<T>, int> = 0>
void swap(T&, T&) noexcept;
template <class T>
concept swaps = requires(T& a, T& b) { swap(a, b); };
static_assert(swaps<xo::XString> && swaps<xo::XVector<eo::Node>> && swaps<xo::XSet<std::int32_t>>);
static_assert(swaps<xo::XMap<xo::XString, std::int32_t>>);
static_assert(!swaps<eo::Node> && !swaps<eo::Named<xo::XString>> && !swaps<xo::XOptional<xo::XString>>);
} // namespace msvc

// Nothing that owns blocks is held outside its buffer: what std::sort, reverse,
// rotate and a local copy would do does not compile.
template <class T>
constexpr bool held_outside = std::is_copy_constructible_v<T> || std::is_move_constructible_v<T> ||
                              std::permutable<T*> || std::sortable<T*>;
static_assert(!held_outside<xo::XString> && !held_outside<xo::XVector<std::int32_t>> && !held_outside<xo::XSet<std::int32_t>>);
static_assert(!held_outside<xo::XMap<xo::XString, std::int32_t>> && !held_outside<eo::Kid> && !held_outside<eo::Node>);
static_assert(std::is_copy_assignable_v<eo::Node> && std::permutable<eo::Plain*> && std::sortable<std::int32_t*>);

bool same(const eo::Node& a, const eo::NodeModel& b) {
    if (a.id != b.id || a.at != b.at || a.name.view() != b.name || a.note.has_value() != !b.note.empty()) return false;
    if (a.note && a.note->view() != b.note) return false;
    if (!std::equal(a.numbers.begin(), a.numbers.end(), b.numbers.begin(), b.numbers.end())) return false;
    if (!std::equal(a.kids.begin(), a.kids.end(), b.kids.begin(), b.kids.end(),
                    [](const eo::Kid& x, const eo::KidModel& y) { return x.id == y.id && x.name.view() == y.name; }))
        return false;
    return std::equal(a.tags.begin(), a.tags.end(), b.tags.begin(), b.tags.end(),
                      [](const auto& x, const auto& y) { return x.first.view() == y.first && x.second == y.second; });
}
bool same(const eo::Root& r, const eo::Model& m) {
    return std::equal(r.nodes.begin(), r.nodes.end(), m.nodes.begin(), m.nodes.end(),
                      [](const eo::Node& a, const eo::NodeModel& b) { return same(a, b); }) &&
           std::equal(r.lines.begin(), r.lines.end(), m.lines.begin(), m.lines.end(),
                      [](const xo::XString& a, const std::string& b) { return a.view() == b; }) &&
           std::equal(r.lists.begin(), r.lists.end(), m.lists.begin(), m.lists.end(),
                      [](const auto& a, const auto& b) { return std::equal(a.begin(), a.end(), b.begin(), b.end()); }) &&
           std::equal(r.plain.begin(), r.plain.end(), m.plain.begin(), m.plain.end()) &&
           std::equal(r.numbers.begin(), r.numbers.end(), m.numbers.begin(), m.numbers.end());
}

struct Random {
    std::mt19937 engine;
    std::uint32_t below(std::size_t n) { return n ? static_cast<std::uint32_t>(engine() % n) : 0u; }
    // Inline strings, strings with a block, empty strings.
    std::string word() {
        return std::string(below(3) == 0 ? 0 : below(30), static_cast<char>('a' + below(26))) + std::to_string(below(50));
    }
};

void add_elements(eo::Root& r, eo::Model& m, Random& random, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        eo::NodeModel n;
        n.id = random.below(20);   // repeats: the order of equal elements shows
        n.name = random.word();
        n.at = {static_cast<std::int32_t>(n.id), static_cast<std::int32_t>(i)};
        for (auto k = random.below(4); k--;) n.numbers.push_back(static_cast<std::int32_t>(random.below(100)));
        for (auto k = random.below(3); k--;) n.kids.push_back({static_cast<std::int32_t>(random.below(9)), random.word()});
        if (random.below(2)) n.note = random.word();
        for (auto k = random.below(3); k--;) n.tags[random.word()] = static_cast<std::int32_t>(k);
        eo::Node& x = r.nodes.emplace_back();
        x.id = n.id;
        x.name = std::string_view(n.name);
        x.at = n.at;
        for (const auto v : n.numbers) x.numbers.push_back(v);
        for (const auto& k : n.kids) {
            eo::Kid& kid = x.kids.emplace_back();
            kid.id = k.id;
            kid.name = std::string_view(k.name);
        }
        if (!n.note.empty()) x.note.emplace(std::string_view(n.note));
        for (const auto& [k, v] : n.tags) x.tags.try_emplace(k, v);
        m.nodes.push_back(n);

        m.lines.push_back(random.word());
        r.lines.emplace_back(m.lines.back());
        m.lists.push_back(n.numbers);
        auto& list = r.lists.emplace_back();
        for (const auto v : n.numbers) list.push_back(v);
        const eo::Plain p{static_cast<std::int32_t>(random.below(20)), static_cast<float>(i)};
        m.plain.push_back(p);
        r.plain.push_back(p);
        m.numbers.push_back(static_cast<std::int32_t>(random.below(1000)));
        r.numbers.push_back(m.numbers.back());
    }
}

// The same reordering of every vector of the root and of the model.
void change_order(eo::Root& r, eo::Model& m, Random& random) {
    const std::uint32_t n = r.nodes.size();
    switch (random.below(7)) {
    case 0:
        r.nodes.sort({}, &eo::Node::id);
        std::stable_sort(m.nodes.begin(), m.nodes.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
        r.lines.sort();
        std::sort(m.lines.begin(), m.lines.end());
        r.lists.sort({}, [](const xo::XVector<std::int32_t>& v) { return v.size(); });
        std::stable_sort(m.lists.begin(), m.lists.end(), [](const auto& a, const auto& b) { return a.size() < b.size(); });
        r.plain.sort({}, &eo::Plain::id);
        std::stable_sort(m.plain.begin(), m.plain.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
        r.numbers.sort();
        std::sort(m.numbers.begin(), m.numbers.end());
        break;
    case 1:
        r.nodes.sort([](const eo::Node& a, const eo::Node& b) { return b.name < a.name; });
        std::stable_sort(m.nodes.begin(), m.nodes.end(), [](const auto& a, const auto& b) { return b.name < a.name; });
        r.lines.sort(std::greater<>{}, &xo::XString::view);
        std::sort(m.lines.rbegin(), m.lines.rend());
        r.plain.sort([](const eo::Plain& a, const eo::Plain& b) { return b.weight < a.weight; });
        std::stable_sort(m.plain.begin(), m.plain.end(), [](const auto& a, const auto& b) { return b.weight < a.weight; });
        r.numbers.sort(std::greater<>{});
        std::sort(m.numbers.rbegin(), m.numbers.rend());
        break;
    case 2:
        r.nodes.reverse();
        std::reverse(m.nodes.begin(), m.nodes.end());
        r.lines.reverse();
        std::reverse(m.lines.begin(), m.lines.end());
        r.lists.reverse();
        std::reverse(m.lists.begin(), m.lists.end());
        r.plain.reverse();
        std::reverse(m.plain.begin(), m.plain.end());
        r.numbers.reverse();
        std::reverse(m.numbers.begin(), m.numbers.end());
        break;
    case 3: {
        const std::uint32_t k = random.below(n + 1u);
        const auto rotate = [k](auto& mine, auto& model) {
            mine.rotate(k);
            std::rotate(model.begin(), model.begin() + k, model.end());
        };
        rotate(r.nodes, m.nodes);
        rotate(r.lines, m.lines);
        rotate(r.lists, m.lists);
        rotate(r.plain, m.plain);
        rotate(r.numbers, m.numbers);
        break;
    }
    case 4: {
        if (n == 0) break;
        const std::uint32_t i = random.below(n), j = random.below(n);
        r.nodes.swap(i, j);
        std::swap(m.nodes[i], m.nodes[j]);
        r.lines.swap(i, j);
        std::swap(m.lines[i], m.lines[j]);
        r.lists.swap(i, j);
        std::swap(m.lists[i], m.lists[j]);
        r.plain.swap(i, j);
        std::swap(m.plain[i], m.plain[j]);
        r.numbers.swap(i, j);
        std::swap(m.numbers[i], m.numbers[j]);
        break;
    }
    case 5: {
        if (n == 0) break;
        const std::uint32_t i = random.below(n), j = random.below(n);
        xo::swap(r.nodes[i], r.nodes[j]);
        std::swap(m.nodes[i], m.nodes[j]);
        xo::swap(r.nodes[i].name, r.lines[j]);
        std::swap(m.nodes[i].name, m.lines[j]);
        xo::swap(r.nodes[i].numbers, r.lists[j]);
        std::swap(m.nodes[i].numbers, m.lists[j]);
        break;
    }
    default:
        if (n == 0) break;
        const std::uint32_t i = random.below(n);
        r.nodes[i].kids.sort({}, &eo::Kid::name);
        std::stable_sort(m.nodes[i].kids.begin(), m.nodes[i].kids.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
        r.nodes[i].kids.reverse();
        std::reverse(m.nodes[i].kids.begin(), m.nodes[i].kids.end());
        break;
    }
}

void random_orders() {
    // Around the 64 positions sort() keeps on the stack, and above them.
    for (const std::size_t size : {std::size_t(0), std::size_t(1), std::size_t(2), std::size_t(7), std::size_t(63),
                                   std::size_t(64), std::size_t(65), std::size_t(300)}) {
        Random random{std::mt19937(static_cast<unsigned>(size) + 1u)};
        for (int round = 0; round < 6; ++round) {
            Buffer b = Buffer::create();
            eo::Model m;
            check(b.edit([&](eo::Root& r) { add_elements(r, m, random, size); }), "build");
            const auto used = b.raw().arena()->used_end;
            for (int step = 0; step < 12; ++step) {
                check(b.edit([&](eo::Root& r) { change_order(r, m, random); }), "reorder");
                check(b.read([&](const eo::Root& r) { return same(r, m); }),
                      "contents differ from the std model, size " + std::to_string(size));
            }
            check(b.raw().arena()->used_end == used, "reordering took room in the buffer");
            // Everything is still owned once: the full check covers the tiling.
            std::string wire;
            check(b.try_save_verified_into(wire).has_value(), "save");
            auto in = Buffer::try_load(wire);
            check(in.has_value(), "load");
            check(in->read([&](const eo::Root& r) { return same(r, m); }), "contents differ after a send");
            // The elements still grow and shrink in their new places.
            check(b.edit([&](eo::Root& r) {
                add_elements(r, m, random, 3);
                while (r.nodes.size() > 1) {
                    r.nodes.erase(r.nodes.begin());
                    m.nodes.erase(m.nodes.begin());
                }
            }), "change after reordering");
            check(b.read([&](const eo::Root& r) { return same(r, m); }), "contents differ after later changes");
        }
    }
}

#if !XBUFFER_NO_EXCEPTIONS
void throwing_comparison() {
    Random random{std::mt19937(5)};
    Buffer b = Buffer::create();
    eo::Model m;
    check(b.edit([&](eo::Root& r) { add_elements(r, m, random, 100); }), "edit()");
    int calls = 0;
    bool thrown = false;
    try {
        check(b.edit([&](eo::Root& r) {
            r.nodes.sort([&](const eo::Node& a, const eo::Node& c) {
                if (++calls == 200) throw 7;
                return a.name < c.name;
            });
        }), "edit()");
    } catch (int) {
        thrown = true;
    }
    check(thrown, "the comparison did not throw");
    check(b.read([&](const eo::Root& r) { return same(r, m); }), "a throwing comparison moved an element");
}
#endif

// Two objects of different buffers: refused, both unchanged.
void swap_across_buffers() {
    Buffer a = Buffer::create(), b = Buffer::create();
    check(a.edit([](eo::Root& r) { r.lines.emplace_back("a line of the first buffer"); }), "edit()");
    check(b.edit([](eo::Root& r) { r.lines.emplace_back("a line of the second buffer"); }), "edit()");
    check(!a.edit([&](eo::Root& x) { (void)b.edit([&](eo::Root& y) { xo::swap(x.lines[0], y.lines[0]); }); }) || !b.ok(),
          "swap across buffers was not refused");
    check((a.ok() ? b.error() : a.error()) == xo::XErrc::invalid_argument, "swap across buffers: wrong code");
    a.clear_error();
    b.clear_error();
    check(a.read([](const eo::Root& r) { return r.lines[0] == "a line of the first buffer"; }) &&
              b.read([](const eo::Root& r) { return r.lines[0] == "a line of the second buffer"; }),
          "a refused swap changed something");
}

// Outside every buffer a string holds what fits inline and owns no block:
// std::reverse and std::rotate find the string's own swap there too.
void outside_every_buffer() {
    std::vector<xo::XString> v(5);
    for (int i = 0; i < 5; ++i) v[static_cast<std::size_t>(i)] = "name " + std::to_string(i);
    std::reverse(v.begin(), v.end());
    for (int i = 0; i < 5; ++i)
        check(v[static_cast<std::size_t>(i)] == std::string_view("name " + std::to_string(4 - i)), "std::reverse outside a buffer");
    eo::Kid a, b;
    a.name = "a";
    a.id = 1;
    b.name = "b";
    xo::swap(a, b);
    check(a.name == "b" && a.id == 0 && b.name == "a" && b.id == 1, "swap outside a buffer");

    // One inside and one outside: refused.
    Buffer x = Buffer::create();
    check(x.edit([](eo::Root& r) { r.lines.emplace_back("a line of the buffer"); }), "edit()");
    bool refused = false;
    XBUFFER_TRY {
        refused = !x.edit([&](eo::Root& r) { xo::swap(r.lines[0], v[0]); });
    } XBUFFER_CATCH(...) {
        refused = true;
    }
    x.clear_error();
    check(refused && v[0] == "name 4" && x.read([](const eo::Root& r) { return r.lines[0] == "a line of the buffer"; }),
          "a swap with an object outside the buffer changed something");
}

// Ways to reorder by hand that hold an element outside the buffer: refused with
// invalid_state, and what was there stays. (Not for a record taken out and then
// erased or cleared: those go on, see XBUFFER_SOFT_STOP.)
template <class F>
void refused(const char* what, F change) {
    Buffer b = Buffer::create();
    check(b.edit([](eo::Root& r) {
        for (int i = 0; i < 4; ++i) {
            eo::Node& x = r.nodes.emplace_back();
            x.id = 3 - i;
            x.name = std::string_view("a long name number " + std::to_string(i));
            x.numbers.push_back(i);
            r.lines.emplace_back("a long line number " + std::to_string(i));
        }
    }), "build");
    bool ok = true;
    XBUFFER_TRY {
        ok = b.edit([&](eo::Root& r) { change(r); });
    } XBUFFER_CATCH(...) {
        ok = false;
    }
    check(!ok, std::string(what) + ": not refused");
    b.clear_error();
    for (int i = 0; i < 4; ++i) {
        const std::string name = "a long name number " + std::to_string(i), line = "a long line number " + std::to_string(i);
        check(b.read([&](const eo::Root& r) {
            return std::any_of(r.nodes.begin(), r.nodes.end(), [&](const eo::Node& x) { return x.name == std::string_view(name); }) &&
                   std::any_of(r.lines.begin(), r.lines.end(), [&](const xo::XString& x) { return x == std::string_view(line); });
        }), std::string(what) + ": lost a string");
    }
}
void nothing_lost() {
    refused("a local record assigned over an element", [](eo::Root& r) {
        eo::Node t;
        t.name = "a new long name for it";
        r.nodes[0] = t;
    });
    refused("swap by hand, copies", [](eo::Root& r) {
        eo::Node t;
        t = r.nodes[0];
        r.nodes[0] = r.nodes[1];
        r.nodes[1] = t;
    });
    refused("swap by hand, moves", [](eo::Root& r) {
        eo::Node t;
        t = std::move(r.nodes[0]);
        r.nodes[0] = std::move(r.nodes[1]);
        r.nodes[1] = std::move(t);
    });
    refused("string swap by hand", [](eo::Root& r) {
        xo::XString s;
        s = std::move(r.lines[0]);
        r.lines[0] = std::move(r.lines[1]);
        r.lines[1] = std::move(s);
    });
    refused("vector over a vector", [](eo::Root& r) {
        xo::XVector<std::int32_t> t;
        t = r.nodes[0].numbers;
        r.nodes[0].numbers = t;
        check(r.nodes[0].numbers.size() == 1, "an empty vector replaced a live one");
    });
}

#if XBUFFER_NO_EXCEPTIONS
// After a failure the scope runs on: loops that wait for a size, an order or a
// front element end.
void loops_end() {
    Buffer b = Buffer::create();
    check(b.edit([](eo::Root& r) {
        for (int i = 0; i < 8; ++i) {
            r.numbers.push_back(7 - i);
            r.nodes.emplace_back().id = 7 - i;
        }
    }), "edit()");
    int steps = 0;
    const auto more = [&] { check(++steps < 1000, "a loop does not end after a failure"); return true; };
    check(!b.edit([&](eo::Root& r) {
        eo::Node t;
        t.name = "a string too long for the stack";
        while (r.nodes[0].id != 3 && more()) r.nodes.rotate(1);
        for (bool again = true; again && more();) {
            again = false;
            for (std::uint32_t i = 0; i + 1 < r.nodes.size(); ++i)
                if (r.nodes[i + 1].id < r.nodes[i].id) {
                    r.nodes.swap(i, i + 1);
                    again = true;
                }
        }
        while (r.numbers.size() > 2 && more()) r.numbers.erase(r.numbers.begin());
        while (!r.numbers.empty() && more()) r.numbers.clear();
    }), "the failure was not reported");
}
#endif
} // namespace

int main() {
    random_orders();
#if !XBUFFER_NO_EXCEPTIONS
    throwing_comparison();
#endif
    swap_across_buffers();
    outside_every_buffer();
    nothing_lost();
#if XBUFFER_NO_EXCEPTIONS
    loops_end();
#endif
    std::cout << "test_element_order passed\n";
    return 0;
}
