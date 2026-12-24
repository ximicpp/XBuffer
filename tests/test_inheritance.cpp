// Records with base classes in a buffer that is never sent: one base, a chain of three, and several, with their own
// members and members that are records, alone and as elements. Types with virtual functions or with a base that cannot
// be copied as bytes are refused (and refused/wire_admission.cpp: a record with a base cannot be sent).
#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>

#include "../xbuffer.hpp"
#include "raw_root.hpp"           // load_raw, raw_root (tests/support)
#include "xbuffer_compactor.hpp"  // the tests' oracle (tests/support)

using namespace xbuffer;

struct Entity {
    std::int32_t id{0};
    XString name;
};
struct Character : Entity {
    std::int32_t hp{0}, mp{0};
};
struct Warrior : Character {
    std::int32_t strength{0};
    XVector<XString> skills;
};
struct HasId {
    std::int32_t id{0};
};
struct HasName {
    XString name;
};
struct Stats {
    std::int32_t attack{0}, defense{0};
};
struct Mixed : HasId, HasName {
    Stats stats;
    XVector<std::int32_t> items;
};
struct Team {
    XString name;
    XVector<Warrior> warriors;
    XVector<Mixed> mixed;
};
XBUFFER_RECORD_DERIVED(Entity, (), id, name)
XBUFFER_RECORD_DERIVED(Character, (Entity), hp, mp)
XBUFFER_RECORD_DERIVED(Warrior, (Character), strength, skills)
XBUFFER_RECORD_DERIVED(HasId, (), id)
XBUFFER_RECORD_DERIVED(HasName, (), name)
XBUFFER_RECORD_DERIVED(Stats, (), attack, defense)
XBUFFER_RECORD_DERIVED(Mixed, (HasId, HasName), stats, items)
XBUFFER_RECORD_DERIVED(Team, (), name, warriors, mixed)
static_assert(is_byte_copy_safe_v<Character> && is_byte_copy_safe_v<Warrior> && is_byte_copy_safe_v<Mixed>);

struct HasVirtual {
    virtual void foo() {}
    int x;
};
struct DerivedVirtual : HasVirtual {
    int y;
};
struct BadBase {
    std::string name;
};
struct DerivedBad : BadBase {
    int x;
};
XBUFFER_RECORD_DERIVED(BadBase, (), name)
XBUFFER_RECORD_DERIVED(DerivedBad, (BadBase), x)
static_assert(!is_byte_copy_safe_v<HasVirtual> && !is_byte_copy_safe_v<DerivedVirtual> && !is_byte_copy_safe_v<DerivedBad>);

namespace {
void fill(Warrior& w, int i) {
    w.id = i;
    w.name = "warrior number " + std::to_string(i);
    w.hp = 500 + i;
    w.mp = 50 + i;
    w.strength = 99 + i;
    for (int s = 0; s <= i; ++s) w.skills.push_back("skill number " + std::to_string(s));
}
void check(const Warrior& w, int i) {
    assert(w.id == i && w.name == ("warrior number " + std::to_string(i)).c_str());
    assert(w.hp == 500 + i && w.mp == 50 + i && w.strength == 99 + i && int(w.skills.size()) == i + 1);
    assert(w.skills.back() == ("skill number " + std::to_string(i)).c_str());
}
void fill(Mixed& m, int i) {
    m.id = -i;
    m.name = "mixed";
    m.stats = {i, 2 * i};
    m.items.push_back(i);
}
void check(const Mixed& m, int i) {
    assert(m.id == -i && m.name == "mixed" && m.stats.attack == i && m.stats.defense == 2 * i);
    assert(m.items.size() == 1 && m.items[0] == i);
}

// As a root, after a copy of the bytes, and in a copy member by member.
template <class T, class Check>
void every_way(XUntypedBuffer& buffer, Check check_root) {
    check_root(buffer.root<T>());
    auto copy = xbuffer_test::load_raw(buffer.save());
    check_root(xbuffer_test::raw_root<T>(copy));
    XUntypedBuffer compacted = XCompactor::compact<T>(buffer);
    check_root(compacted.root<T>());
}

template <class T>
void as_a_root() {
    XUntypedBuffer buffer(16384);
    fill(*buffer.make<T>(), 5);
    every_way<T>(buffer, [](const T& r) { check(r, 5); });
}

void as_elements() {
    XUntypedBuffer buffer(65536);
    auto& team = *buffer.make<Team>();
    team.name = "team";
    for (int i = 0; i < 12; ++i) {
        fill(team.warriors.emplace_back(), i);
        fill(team.mixed.emplace_back(), i);
    }
    every_way<Team>(buffer, [](const Team& t) {
        assert(t.name == "team" && t.warriors.size() == 12 && t.mixed.size() == 12);
        for (int i = 0; i < 12; ++i) {
            check(t.warriors[i], i);
            check(t.mixed[i], i);
        }
    });
}
}  // namespace

int main() {
    as_a_root<Warrior>();
    as_a_root<Mixed>();
    as_elements();
    std::cout << "OK\n";
}
