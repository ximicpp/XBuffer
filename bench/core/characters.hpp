// The two characters of the benchmark: the simple one of the CppCon 2024 talk (3 KB, bench/cppcon2024/common.hpp) and a
// rich one (16 KB). For both: the message type, the data in std containers, how it is filled in, a sum over all fields.
#pragma once

#include "../cppcon2024/common.hpp"

#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace plain {
using String = std::string;
template <class T>
using Vector = std::vector<T>;
template <class K, class V>
using Map = std::vector<std::pair<K, V>>;  // sorted by its key, as XMap is
#include "rich_records.inc"
}  // namespace plain

namespace model {
using String = xbuffer::XString;
template <class T>
using Vector = xbuffer::XVector<T>;
template <class K, class V>
using Map = xbuffer::XMap<K, V>;
#include "rich_records.inc"

struct Item {
    std::uint32_t id, number;
    std::uint64_t uuid, timestamp;
};
struct Equip {
    std::uint32_t id, number;
    std::uint64_t uuid, timestamp;
    std::uint32_t level;
    Vector<float> attributes;
    ONLY_NEW(std::uint32_t reserved;)
};
struct Skill {
    std::uint32_t id, level;
};
struct Character {
    std::uint64_t id;
    String name;
    std::uint32_t level;
    float healthpoint, manapoint, speed;
    Position pos;
    Map<std::uint64_t, Item> items;
    Vector<Position> path;
    Vector<float> attributes;
    Vector<Equip> equips;
    Vector<Skill> skills;
    std::uint32_t reserved;
};
}  // namespace model

XBUFFER_RECORD(model::Position, x, y, z)
XBUFFER_RECORD(model::Affix, attribute, value)
XBUFFER_RECORD(model::Gem, id, tier, name, bonuses)
XBUFFER_RECORD(model::RichItem, id, number, uuid, timestamp, name, affixes, flags ONLY_2X(, reserved))
XBUFFER_RECORD(model::RichEquip, id, number, uuid, timestamp, level, name, creator, attributes, gems, reserved)
XBUFFER_RECORD(model::Effect, id, magnitude, duration, tag)
XBUFFER_RECORD(model::RichSkill, id, level, cooldown, name, effects)
XBUFFER_RECORD(model::Objective, target, current, required, text)
XBUFFER_RECORD(model::Quest, id, status, accepted_at, title, objectives)
XBUFFER_RECORD(model::RichCharacter, id, name, guild, title, level, health, mana, speed, position, items, path, attributes,
               equips, skills, quests ONLY_NEW(, reserved))
XBUFFER_RECORD(model::Item, id, number, uuid, timestamp)
XBUFFER_RECORD(model::Equip, id, number, uuid, timestamp, level, attributes ONLY_NEW(, reserved))
XBUFFER_RECORD(model::Skill, id, level)
XBUFFER_RECORD(model::Character, id, name, level, healthpoint, manapoint, speed, pos, items, path, attributes, equips,
               skills, reserved)
#if BENCH_MARKED
BENCH_CLIENT_MESSAGE(model::RichCharacter, "bench.RichCharacter")
BENCH_CLIENT_MESSAGE(model::Character, "bench.Character")
#else
BENCH_MESSAGE(model::RichCharacter, "bench.RichCharacter")
BENCH_MESSAGE(model::Character, "bench.Character")
#endif

namespace bench {

// ---------------------------------------------------------------- the data

class RichGenerator {
public:
    explicit RichGenerator(std::uint64_t seed) : mRandom(seed) {}

    plain::RichCharacter make() {
        plain::RichCharacter c{};
        c.id = mRandom();
        c.name = text("Hero_", 18, 28);
        c.guild = text("Guild_", 18, 28);
        c.title = text("Title_", 18, 28);
        c.level = u32();
        c.health = real();
        c.mana = real();
        c.speed = real();
        c.position = {real(), real(), real()};
        for (std::size_t n = around(48, 8); n != 0; --n) {
            const std::uint64_t key = mRandom();
            cc24::items_set(c.items, key, item());
        }
        for (std::size_t n = around(16, 4); n != 0; --n) {
            c.path.push_back({real(), real(), real()});
        }
        for (std::size_t n = around(16, 4); n != 0; --n) {
            c.attributes.push_back(real());
        }
        for (std::size_t n = around(10, 2); n != 0; --n) {
            c.equips.push_back(equip());
        }
        for (std::size_t n = around(10, 2); n != 0; --n) {
            c.skills.push_back(skill());
        }
        const std::size_t quests = around(14, 3);
        for (std::size_t i = 0; i != quests; ++i) {
            const auto key = static_cast<std::uint32_t>(1000 + i * 7 + mRandom() % 5);
            cc24::items_set(c.quests, key, quest(key));
        }
        return c;
    }

private:
    std::uint32_t u32() { return static_cast<std::uint32_t>(mRandom()); }
    float real() { return mReal(mRandom); }
    std::size_t around(std::size_t base, std::size_t delta) { return base - delta + mRandom() % (2 * delta + 1); }
    std::string text(std::string_view prefix, std::size_t shortest, std::size_t longest) {
        static constexpr std::string_view LETTERS = "abcdefghijklmnopqrstuvwxyz0123456789_";
        std::string result(prefix);
        const std::size_t size = shortest + mRandom() % (longest - shortest + 1);
        while (result.size() < size) {
            result.push_back(LETTERS[mRandom() % LETTERS.size()]);
        }
        return result;
    }
    std::vector<plain::Affix> affixes(std::size_t count) {
        std::vector<plain::Affix> result(count);
        for (plain::Affix& a : result) {
            a = {u32(), real()};
        }
        return result;
    }
    plain::RichItem item() {
        plain::RichItem result{u32(), u32(), mRandom(), mRandom(), text("Item_", 18, 28), affixes(around(3, 1)), {} ONLY_2X(, 0)};
        result.flags.resize(around(3, 1));
        for (std::uint32_t& flag : result.flags) {
            flag = u32();
        }
        return result;
    }
    plain::RichEquip equip() {
        plain::RichEquip result{u32(), u32(), mRandom(), mRandom(), u32(), text("Equip_", 18, 28), text("Smith_", 16, 24),
                                {},    {},    0};
        result.attributes.resize(around(8, 2));
        for (float& a : result.attributes) {
            a = real();
        }
        for (std::size_t n = around(3, 1); n != 0; --n) {
            result.gems.push_back({u32(), u32(), text("Gem_", 16, 24), affixes(around(2, 1))});
        }
        return result;
    }
    plain::RichSkill skill() {
        plain::RichSkill result{u32(), u32(), u32(), text("Skill_", 16, 24), {}};
        for (std::size_t n = around(3, 1); n != 0; --n) {
            result.effects.push_back({u32(), real(), real(), text("Eff_", 16, 22)});
        }
        return result;
    }
    plain::Quest quest(std::uint32_t key) {
        plain::Quest result{key, u32(), mRandom(), text("Quest_", 20, 30), {}};
        for (std::size_t n = around(3, 1); n != 0; --n) {
            result.objectives.push_back({u32(), u32(), u32(), text("Obj_", 18, 28)});
        }
        return result;
    }

    std::mt19937_64 mRandom;
    std::uniform_real_distribution<float> mReal{0.0f, 1000.0f};
};

// ---------------------------------------------------------------- filling a message

// Element by element, as a program does it that fills in what it reads somewhere. The simple character has a C string and
// plain loops because 2.x is faster with them (240 instead of 310 ns): the comparison is with its best.

template <class To, class From>
void append_all(To&& to, const From& from, bool reserve) {
    if (reserve) {
        to.reserve(from.size());
    }
    for (const auto& x : from) {
        if constexpr (std::is_arithmetic_v<typename std::remove_cvref_t<To>::value_type>) {
            to.push_back(x);
        } else {
            to.push_back(typename std::remove_cvref_t<To>::value_type{x.attribute, x.value});
        }
    }
}

inline void fill(Space& m, model::RichCharacter& to, const plain::RichCharacter& from, bool reserve) {
    to.id = from.id;
    m[to.name] = from.name;
    m[to.guild] = from.guild;
    m[to.title] = from.title;
    to.level = from.level;
    to.health = from.health;
    to.mana = from.mana;
    to.speed = from.speed;
    to.position = {from.position.x, from.position.y, from.position.z};
    if (reserve) {
        m[to.items].reserve(from.items.size());
        m[to.path].reserve(from.path.size());
        m[to.equips].reserve(from.equips.size());
        m[to.skills].reserve(from.skills.size());
        m[to.quests].reserve(from.quests.size());
    }
    for (const auto& [key, item] : from.items) {
        auto& x = m[to.items][key];
        x.id = item.id;
        x.number = item.number;
        x.uuid = item.uuid;
        x.timestamp = item.timestamp;
        m[x.name] = item.name;
        append_all(m[x.affixes], item.affixes, reserve);
        append_all(m[x.flags], item.flags, reserve);
    }
    for (const plain::Position& p : from.path) {
        m[to.path].push_back({p.x, p.y, p.z});
    }
    append_all(m[to.attributes], from.attributes, reserve);
    for (const plain::RichEquip& equip : from.equips) {
        auto& x = m[to.equips].emplace_back();
        x.id = equip.id;
        x.number = equip.number;
        x.uuid = equip.uuid;
        x.timestamp = equip.timestamp;
        x.level = equip.level;
        m[x.name] = equip.name;
        m[x.creator] = equip.creator;
        append_all(m[x.attributes], equip.attributes, reserve);
        if (reserve) {
            m[x.gems].reserve(equip.gems.size());
        }
        for (const plain::Gem& gem : equip.gems) {
            auto& y = m[x.gems].emplace_back();
            y.id = gem.id;
            y.tier = gem.tier;
            m[y.name] = gem.name;
            append_all(m[y.bonuses], gem.bonuses, reserve);
        }
    }
    for (const plain::RichSkill& skill : from.skills) {
        auto& x = m[to.skills].emplace_back();
        x.id = skill.id;
        x.level = skill.level;
        x.cooldown = skill.cooldown;
        m[x.name] = skill.name;
        if (reserve) {
            m[x.effects].reserve(skill.effects.size());
        }
        for (const plain::Effect& effect : skill.effects) {
            auto& y = m[x.effects].emplace_back();
            y.id = effect.id;
            y.magnitude = effect.magnitude;
            y.duration = effect.duration;
            m[y.tag] = effect.tag;
        }
    }
    for (const auto& [key, quest] : from.quests) {
        auto& x = m[to.quests][key];
        x.id = quest.id;
        x.status = quest.status;
        x.accepted_at = quest.accepted_at;
        m[x.title] = quest.title;
        if (reserve) {
            m[x.objectives].reserve(quest.objectives.size());
        }
        for (const plain::Objective& objective : quest.objectives) {
            auto& y = m[x.objectives].emplace_back();
            y.target = objective.target;
            y.current = objective.current;
            y.required = objective.required;
            m[y.text] = objective.text;
        }
    }
}

inline void fill(Space& m, model::Character& to, const cc24::stdm::Character& from, bool reserve) {
    to.id = from.id;
    m[to.name] = from.name.c_str();
    to.level = from.level;
    to.healthpoint = from.healthpoint;
    to.manapoint = from.manapoint;
    to.speed = from.speed;
    to.pos = {from.pos.x, from.pos.y, from.pos.z};
    if (reserve) {
        m[to.items].reserve(from.items.size());
        m[to.path].reserve(from.path.size());
        m[to.attributes].reserve(from.attributes.size());
        m[to.equips].reserve(from.equips.size());
        m[to.skills].reserve(from.skills.size());
    }
    for (const auto& [key, item] : from.items) {
        auto& x = m[to.items][key];
        x.id = item.id;
        x.number = item.number;
        x.uuid = item.uuid;
        x.timestamp = item.timestamp;
    }
    for (const auto& p : from.path) {
        m[to.path].push_back({p.x, p.y, p.z});
    }
    for (const float a : from.attributes) {
        m[to.attributes].push_back(a);
    }
    for (const auto& equip : from.equips) {
        auto& x = m[to.equips].emplace_back();
        x.id = equip.id;
        x.number = equip.number;
        x.uuid = equip.uuid;
        x.timestamp = equip.timestamp;
        x.level = equip.level;
        if (reserve) {
            m[x.attributes].reserve(equip.attributes.size());
        }
        for (const float a : equip.attributes) {
            m[x.attributes].push_back(a);
        }
    }
    for (const auto& skill : from.skills) {
        m[to.skills].push_back({skill.id, skill.level});
    }
}

// ---------------------------------------------------------------- a sum over all fields, equal for the data and the message

class Sum {
public:
    void add(std::uint64_t value) { mValue = cc24::mix(mValue, value); }
    void add(std::uint32_t value) { add(std::uint64_t{value}); }
    void add(float value) { add(cc24::fbits(value)); }
    void add(std::string_view text) {
        add(std::uint64_t{text.size()});
        for (const char c : text) {
            add(std::uint64_t{static_cast<unsigned char>(c)});
        }
    }
    template <class V, class F>
    void each(const V& list, F&& f) {
        add(std::uint64_t{list.size()});
        for (const auto& x : list) {
            f(x);
        }
    }
    template <class... Ts>
    void all(const Ts&... values) {
        (add(values), ...);
    }
    std::uint64_t value() const { return mValue; }

private:
    std::uint64_t mValue = 0;
};

template <class In, class C>
std::uint64_t sum_rich(const In& m, const C& c) {
    Sum s;
    const auto text = [](const auto& t) { return std::string_view(t); };
    const auto affix = [&](const auto& a) { s.all(a.attribute, a.value); };
    const auto number = [&](const auto& x) { s.add(x); };
    s.all(c.id, text(m[c.name]), text(m[c.guild]), text(m[c.title]), c.level, c.health, c.mana, c.speed);
    s.all(c.position.x, c.position.y, c.position.z);
    s.each(m[c.items], [&](const auto& entry) {
        const auto& item = entry.second;
        s.all(entry.first, item.id, item.number, item.uuid, item.timestamp, text(m[item.name]));
        s.each(m[item.affixes], affix);
        s.each(m[item.flags], number);
    });
    s.each(m[c.path], [&](const auto& p) { s.all(p.x, p.y, p.z); });
    s.each(m[c.attributes], number);
    s.each(m[c.equips], [&](const auto& equip) {
        s.all(equip.id, equip.number, equip.uuid, equip.timestamp, equip.level, text(m[equip.name]), text(m[equip.creator]));
        s.each(m[equip.attributes], number);
        s.each(m[equip.gems], [&](const auto& gem) {
            s.all(gem.id, gem.tier, text(m[gem.name]));
            s.each(m[gem.bonuses], affix);
        });
    });
    s.each(m[c.skills], [&](const auto& skill) {
        s.all(skill.id, skill.level, skill.cooldown, text(m[skill.name]));
        s.each(m[skill.effects], [&](const auto& e) { s.all(e.id, e.magnitude, e.duration, text(m[e.tag])); });
    });
    s.each(m[c.quests], [&](const auto& entry) {
        const auto& quest = entry.second;
        s.all(entry.first, quest.id, quest.status, quest.accepted_at, text(m[quest.title]));
        s.each(m[quest.objectives], [&](const auto& o) { s.all(o.target, o.current, o.required, text(m[o.text])); });
    });
    return s.value();
}

// cc24::checksum() for a message.
template <class In, class C>
std::uint64_t sum_simple(const In& m, const C& c) {
    Sum s;
    s.all(c.id, std::string_view(m[c.name]), c.level, c.healthpoint, c.manapoint, c.speed, c.pos.x, c.pos.y, c.pos.z);
    s.each(m[c.items], [&](const auto& entry) {
        s.all(entry.first, entry.second.id, entry.second.uuid, entry.second.number, entry.second.timestamp);
    });
    s.each(m[c.path], [&](const auto& p) { s.all(p.x, p.y, p.z); });
    s.each(m[c.attributes], [&](float a) { s.add(a); });
    s.each(m[c.equips], [&](const auto& e) {
        s.all(e.id, e.uuid, e.number, e.timestamp, e.level);
        s.each(m[e.attributes], [&](float a) { s.add(a); });
    });
    s.each(m[c.skills], [&](const auto& x) { s.all(x.id, x.level); });
    return s.value();
}

inline std::uint64_t sum_of(ConstSpace m, const model::RichCharacter& c) { return sum_rich(m, c); }
inline std::uint64_t sum_of(ConstSpace m, const model::Character& c) { return sum_simple(m, c); }
inline std::uint64_t sum_of(const plain::RichCharacter& c) { return sum_rich(Direct(), c); }
inline std::uint64_t sum_of(const cc24::stdm::Character& c) { return sum_simple(Direct(), c); }

// ---------------------------------------------------------------- an item that a character gets

inline constexpr const char* ITEMS[] = {"Item_Mythic_Blade_Drop099", "Item_Arcane_Relic_Drop104", "Item_Dragon_Scale_Drop211",
                                 "Item_Astral_Crown_Drop308"};

inline std::uint64_t dropped_key(std::size_t step) { return 0x8000000000000000ull + (step & 1023); }

inline void drop_item(Space& m, model::RichCharacter& c, std::uint64_t key, std::size_t step) {
    model::RichItem& item = m[c.items][key];
    item.id = 9001 + static_cast<std::uint32_t>(step & 15);
    item.number = 1;
    item.uuid = key;
    item.timestamp = 1795660000 + step;
    m[item.name] = ITEMS[step & 3];
    m[item.affixes].clear();
    m[item.affixes].reserve(2);
    m[item.affixes].push_back({101, 42.5f});
    m[item.affixes].push_back({202, 18.25f});
    m[item.flags].clear();
    m[item.flags].reserve(2);
    m[item.flags].push_back(1);
    m[item.flags].push_back(4);
}

}  // namespace bench
