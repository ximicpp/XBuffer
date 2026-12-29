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
#ifndef BENCH_MAP
#define BENCH_MAP xbuffer::XMap   // explore/native measures another one
#endif
template <class K, class V>
using Map = BENCH_MAP<K, V>;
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
XBUFFER_RECORD(model::RichItem, id, number, uuid, timestamp, name, affixes, flags, reserved)
XBUFFER_RECORD(model::RichEquip, id, number, uuid, timestamp, level, name, creator, attributes, gems, reserved)
XBUFFER_RECORD(model::Effect, id, magnitude, duration, tag)
XBUFFER_RECORD(model::RichSkill, id, level, cooldown, name, effects)
XBUFFER_RECORD(model::Objective, target, current, required, text)
XBUFFER_RECORD(model::Quest, id, status, accepted_at, title, objectives)
#ifdef BENCH_MAP_RECORDS
BENCH_MAP_RECORDS
#endif
XBUFFER_RECORD(model::RichCharacter, id, name, guild, title, level, health, mana, speed, position, items, path, attributes,
               equips, skills, quests)
XBUFFER_RECORD(model::Item, id, number, uuid, timestamp)
XBUFFER_RECORD(model::Equip, id, number, uuid, timestamp, level, attributes)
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
        plain::RichItem result{u32(), u32(), mRandom(), mRandom(), text("Item_", 18, 28), affixes(around(3, 1)), {}, 0};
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
void append_all(To& to, const From& from, bool reserve) {
    if (reserve) {
        to.reserve(from.size());
    }
    for (const auto& x : from) {
        if constexpr (std::is_arithmetic_v<typename To::value_type>) {
            to.push_back(x);
        } else {
            to.push_back(typename To::value_type{x.attribute, x.value});
        }
    }
}

inline void fill(model::RichCharacter& to, const plain::RichCharacter& from, bool reserve) {
    to.id = from.id;
    to.name = from.name;
    to.guild = from.guild;
    to.title = from.title;
    to.level = from.level;
    to.health = from.health;
    to.mana = from.mana;
    to.speed = from.speed;
    to.position = {from.position.x, from.position.y, from.position.z};
    if (reserve) {
        to.items.reserve(from.items.size());
        to.path.reserve(from.path.size());
        to.equips.reserve(from.equips.size());
        to.skills.reserve(from.skills.size());
        to.quests.reserve(from.quests.size());
    }
    for (const auto& [key, item] : from.items) {
        auto& x = to.items[key];
        x.id = item.id;
        x.number = item.number;
        x.uuid = item.uuid;
        x.timestamp = item.timestamp;
        x.name = item.name;
        append_all(x.affixes, item.affixes, reserve);
        append_all(x.flags, item.flags, reserve);
    }
    for (const plain::Position& p : from.path) {
        to.path.push_back({p.x, p.y, p.z});
    }
    append_all(to.attributes, from.attributes, reserve);
    for (const plain::RichEquip& equip : from.equips) {
        auto& x = to.equips.emplace_back();
        x.id = equip.id;
        x.number = equip.number;
        x.uuid = equip.uuid;
        x.timestamp = equip.timestamp;
        x.level = equip.level;
        x.name = equip.name;
        x.creator = equip.creator;
        append_all(x.attributes, equip.attributes, reserve);
        if (reserve) {
            x.gems.reserve(equip.gems.size());
        }
        for (const plain::Gem& gem : equip.gems) {
            auto& y = x.gems.emplace_back();
            y.id = gem.id;
            y.tier = gem.tier;
            y.name = gem.name;
            append_all(y.bonuses, gem.bonuses, reserve);
        }
    }
    for (const plain::RichSkill& skill : from.skills) {
        auto& x = to.skills.emplace_back();
        x.id = skill.id;
        x.level = skill.level;
        x.cooldown = skill.cooldown;
        x.name = skill.name;
        if (reserve) {
            x.effects.reserve(skill.effects.size());
        }
        for (const plain::Effect& effect : skill.effects) {
            auto& y = x.effects.emplace_back();
            y.id = effect.id;
            y.magnitude = effect.magnitude;
            y.duration = effect.duration;
            y.tag = effect.tag;
        }
    }
    for (const auto& [key, quest] : from.quests) {
        auto& x = to.quests[key];
        x.id = quest.id;
        x.status = quest.status;
        x.accepted_at = quest.accepted_at;
        x.title = quest.title;
        if (reserve) {
            x.objectives.reserve(quest.objectives.size());
        }
        for (const plain::Objective& objective : quest.objectives) {
            auto& y = x.objectives.emplace_back();
            y.target = objective.target;
            y.current = objective.current;
            y.required = objective.required;
            y.text = objective.text;
        }
    }
}

inline void fill(model::Character& to, const cc24::stdm::Character& from, bool reserve) {
    to.id = from.id;
    to.name = from.name.c_str();
    to.level = from.level;
    to.healthpoint = from.healthpoint;
    to.manapoint = from.manapoint;
    to.speed = from.speed;
    to.pos = {from.pos.x, from.pos.y, from.pos.z};
    if (reserve) {
        to.items.reserve(from.items.size());
        to.path.reserve(from.path.size());
        to.attributes.reserve(from.attributes.size());
        to.equips.reserve(from.equips.size());
        to.skills.reserve(from.skills.size());
    }
    for (const auto& [key, item] : from.items) {
        auto& x = to.items[key];
        x.id = item.id;
        x.number = item.number;
        x.uuid = item.uuid;
        x.timestamp = item.timestamp;
    }
    for (const auto& p : from.path) {
        to.path.push_back({p.x, p.y, p.z});
    }
    for (const float a : from.attributes) {
        to.attributes.push_back(a);
    }
    for (const auto& equip : from.equips) {
        auto& x = to.equips.emplace_back();
        x.id = equip.id;
        x.number = equip.number;
        x.uuid = equip.uuid;
        x.timestamp = equip.timestamp;
        x.level = equip.level;
        if (reserve) {
            x.attributes.reserve(equip.attributes.size());
        }
        for (const float a : equip.attributes) {
            x.attributes.push_back(a);
        }
    }
    for (const auto& skill : from.skills) {
        to.skills.push_back({skill.id, skill.level});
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

template <class C>
std::uint64_t sum_rich(const C& c) {
    Sum s;
    const auto text = [](const auto& t) { return std::string_view(t); };
    const auto affix = [&](const auto& a) { s.all(a.attribute, a.value); };
    const auto number = [&](const auto& x) { s.add(x); };
    s.all(c.id, text(c.name), text(c.guild), text(c.title), c.level, c.health, c.mana, c.speed);
    s.all(c.position.x, c.position.y, c.position.z);
    s.each(c.items, [&](const auto& entry) {
        const auto& item = entry.second;
        s.all(entry.first, item.id, item.number, item.uuid, item.timestamp, text(item.name));
        s.each(item.affixes, affix);
        s.each(item.flags, number);
    });
    s.each(c.path, [&](const auto& p) { s.all(p.x, p.y, p.z); });
    s.each(c.attributes, number);
    s.each(c.equips, [&](const auto& equip) {
        s.all(equip.id, equip.number, equip.uuid, equip.timestamp, equip.level, text(equip.name), text(equip.creator));
        s.each(equip.attributes, number);
        s.each(equip.gems, [&](const auto& gem) {
            s.all(gem.id, gem.tier, text(gem.name));
            s.each(gem.bonuses, affix);
        });
    });
    s.each(c.skills, [&](const auto& skill) {
        s.all(skill.id, skill.level, skill.cooldown, text(skill.name));
        s.each(skill.effects, [&](const auto& e) { s.all(e.id, e.magnitude, e.duration, text(e.tag)); });
    });
    s.each(c.quests, [&](const auto& entry) {
        const auto& quest = entry.second;
        s.all(entry.first, quest.id, quest.status, quest.accepted_at, text(quest.title));
        s.each(quest.objectives, [&](const auto& o) { s.all(o.target, o.current, o.required, text(o.text)); });
    });
    return s.value();
}

inline std::uint64_t sum_of(const model::RichCharacter& c) { return sum_rich(c); }
inline std::uint64_t sum_of(const plain::RichCharacter& c) { return sum_rich(c); }
inline std::uint64_t sum_of(const model::Character& c) { return cc24::checksum(c); }
inline std::uint64_t sum_of(const cc24::stdm::Character& c) { return cc24::checksum(c); }

// ---------------------------------------------------------------- an item that a character gets

inline constexpr const char* ITEMS[] = {"Item_Mythic_Blade_Drop099", "Item_Arcane_Relic_Drop104", "Item_Dragon_Scale_Drop211",
                                 "Item_Astral_Crown_Drop308"};

inline std::uint64_t dropped_key(std::size_t step) { return 0x8000000000000000ull + (step & 1023); }

inline void drop_item(model::RichCharacter& c, std::uint64_t key, std::size_t step) {
    model::RichItem& item = c.items[key];
    item.id = 9001 + static_cast<std::uint32_t>(step & 15);
    item.number = 1;
    item.uuid = key;
    item.timestamp = 1795660000 + step;
    item.name = ITEMS[step & 3];
    item.affixes.clear();
    item.affixes.reserve(2);
    item.affixes.push_back({101, 42.5f});
    item.affixes.push_back({202, 18.25f});
    item.flags.clear();
    item.flags.reserve(2);
    item.flags.push_back(1);
    item.flags.push_back(4);
}

}  // namespace bench
