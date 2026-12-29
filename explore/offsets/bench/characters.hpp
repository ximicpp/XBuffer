// The two characters of bench/core for off::Message: the same data, and the same operations in the same order. From
// bench/core/characters.hpp comes the data (namespace plain).
#pragma once

#include "frame.hpp"

#include "../../../bench/core/characters.hpp"

#include "../message.hpp"

namespace proto {
using String = off::Text;
template <class T>
using Vector = off::List<T>;
template <class K, class V>
using Map = off::Map<K, V>;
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
    std::uint32_t reserved;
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
}  // namespace proto

OFF_RECORD(proto::Position, x, y, z)
OFF_RECORD(proto::Affix, attribute, value)
OFF_RECORD(proto::Gem, id, tier, name, bonuses)
OFF_RECORD(proto::RichItem, id, number, uuid, timestamp, name, affixes, flags, reserved)
OFF_RECORD(proto::RichEquip, id, number, uuid, timestamp, level, name, creator, attributes, gems, reserved)
OFF_RECORD(proto::Effect, id, magnitude, duration, tag)
OFF_RECORD(proto::RichSkill, id, level, cooldown, name, effects)
OFF_RECORD(proto::Objective, target, current, required, text)
OFF_RECORD(proto::Quest, id, status, accepted_at, title, objectives)
OFF_RECORD(proto::RichCharacter, id, name, guild, title, level, health, mana, speed, position, items, path, attributes, equips,
           skills, quests)
OFF_RECORD(proto::Item, id, number, uuid, timestamp)
OFF_RECORD(proto::Equip, id, number, uuid, timestamp, level, attributes, reserved)
OFF_RECORD(proto::Skill, id, level)
OFF_RECORD(proto::Character, id, name, level, healthpoint, manapoint, speed, pos, items, path, attributes, equips, skills,
           reserved)

namespace proto {

using Rich = off::Message<RichCharacter>;
using Flat = off::Message<Character>;

template <class To, class From>
void append_all(const To& to, const From& from, bool reserve) {
    if (reserve) {
        to.reserve(from.size());
    }
    for (const auto& x : from) {
        if constexpr (std::is_arithmetic_v<typename To::value_type>) {
            to.push_back(x);
        } else {
            to.push_back({x.attribute, x.value});
        }
    }
}

inline void fill(Rich& m, const plain::RichCharacter& from, bool reserve) {
    RichCharacter& to = m.root();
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
        RichItem& x = m[to.items][key];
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
        RichEquip& x = m[to.equips].emplace_back();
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
            Gem& y = m[x.gems].emplace_back();
            y.id = gem.id;
            y.tier = gem.tier;
            m[y.name] = gem.name;
            append_all(m[y.bonuses], gem.bonuses, reserve);
        }
    }
    for (const plain::RichSkill& skill : from.skills) {
        RichSkill& x = m[to.skills].emplace_back();
        x.id = skill.id;
        x.level = skill.level;
        x.cooldown = skill.cooldown;
        m[x.name] = skill.name;
        if (reserve) {
            m[x.effects].reserve(skill.effects.size());
        }
        for (const plain::Effect& effect : skill.effects) {
            Effect& y = m[x.effects].emplace_back();
            y.id = effect.id;
            y.magnitude = effect.magnitude;
            y.duration = effect.duration;
            m[y.tag] = effect.tag;
        }
    }
    for (const auto& [key, quest] : from.quests) {
        Quest& x = m[to.quests][key];
        x.id = quest.id;
        x.status = quest.status;
        x.accepted_at = quest.accepted_at;
        m[x.title] = quest.title;
        if (reserve) {
            m[x.objectives].reserve(quest.objectives.size());
        }
        for (const plain::Objective& objective : quest.objectives) {
            Objective& y = m[x.objectives].emplace_back();
            y.target = objective.target;
            y.current = objective.current;
            y.required = objective.required;
            m[y.text] = objective.text;
        }
    }
}

inline void fill(Flat& m, const cc24::stdm::Character& from, bool reserve) {
    Character& to = m.root();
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
        Item& x = m[to.items][key];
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
        Equip& x = m[to.equips].emplace_back();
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

// ---------------------------------------------------------------- the sums of bench/core, equal for the data and the message

inline std::uint64_t sum_of(const Rich& m) {
    const RichCharacter& c = m.root();
    bench::Sum s;
    const auto affix = [&](const auto& a) { s.all(a.attribute, a.value); };
    const auto number = [&](const auto& x) { s.add(x); };
    s.all(c.id, m[c.name], m[c.guild], m[c.title], c.level, c.health, c.mana, c.speed);
    s.all(c.position.x, c.position.y, c.position.z);
    s.each(m[c.items], [&](const auto& entry) {
        const RichItem& item = entry.value;
        s.all(entry.key, item.id, item.number, item.uuid, item.timestamp, m[item.name]);
        s.each(m[item.affixes], affix);
        s.each(m[item.flags], number);
    });
    s.each(m[c.path], [&](const auto& p) { s.all(p.x, p.y, p.z); });
    s.each(m[c.attributes], number);
    s.each(m[c.equips], [&](const RichEquip& equip) {
        s.all(equip.id, equip.number, equip.uuid, equip.timestamp, equip.level, m[equip.name], m[equip.creator]);
        s.each(m[equip.attributes], number);
        s.each(m[equip.gems], [&](const Gem& gem) {
            s.all(gem.id, gem.tier, m[gem.name]);
            s.each(m[gem.bonuses], affix);
        });
    });
    s.each(m[c.skills], [&](const RichSkill& skill) {
        s.all(skill.id, skill.level, skill.cooldown, m[skill.name]);
        s.each(m[skill.effects], [&](const Effect& e) { s.all(e.id, e.magnitude, e.duration, m[e.tag]); });
    });
    s.each(m[c.quests], [&](const auto& entry) {
        const Quest& quest = entry.value;
        s.all(entry.key, quest.id, quest.status, quest.accepted_at, m[quest.title]);
        s.each(m[quest.objectives], [&](const Objective& o) { s.all(o.target, o.current, o.required, m[o.text]); });
    });
    return s.value();
}

inline std::uint64_t sum_of(const Flat& m) {
    using cc24::fbits, cc24::mix;
    const Character& c = m.root();
    std::uint64_t h = mix(0, c.id);
    h = mix(h, m[c.name].size());
    for (const char ch : m[c.name]) h = mix(h, std::uint8_t(ch));
    h = mix(h, c.level), h = mix(h, fbits(c.healthpoint)), h = mix(h, fbits(c.manapoint)), h = mix(h, fbits(c.speed));
    h = mix(h, fbits(c.pos.x)), h = mix(h, fbits(c.pos.y)), h = mix(h, fbits(c.pos.z));
    std::uint64_t items = 0;
    for (const auto [key, it] : m[c.items]) {
        items += mix(mix(mix(mix(mix(1, key), it.id), it.uuid), it.number), it.timestamp);
    }
    h = mix(h, items), h = mix(h, m[c.items].size());
    h = mix(h, m[c.path].size());
    for (const Position& p : m[c.path]) h = mix(h, fbits(p.x)), h = mix(h, fbits(p.y)), h = mix(h, fbits(p.z));
    h = mix(h, m[c.attributes].size());
    for (const float a : m[c.attributes]) h = mix(h, fbits(a));
    h = mix(h, m[c.equips].size());
    for (const Equip& e : m[c.equips]) {
        h = mix(mix(mix(mix(mix(h, e.id), e.uuid), e.number), e.timestamp), e.level);
        h = mix(h, m[e.attributes].size());
        for (const float a : m[e.attributes]) h = mix(h, fbits(a));
    }
    h = mix(h, m[c.skills].size());
    for (const Skill& s : m[c.skills]) h = mix(mix(h, s.id), s.level);
    return h;
}

inline void drop_item(Rich& m, std::uint64_t key, std::size_t step) {
    RichItem& item = m[m->items][key];
    item.id = 9001 + static_cast<std::uint32_t>(step & 15);
    item.number = 1;
    item.uuid = key;
    item.timestamp = 1795660000 + step;
    m[item.name] = bench::ITEMS[step & 3];
    m[item.affixes].clear();
    m[item.affixes].reserve(2);
    m[item.affixes].push_back({101, 42.5f});
    m[item.affixes].push_back({202, 18.25f});
    m[item.flags].clear();
    m[item.flags].reserve(2);
    m[item.flags].push_back(1);
    m[item.flags].push_back(4);
}

// ---------------------------------------------------------------- the calls of the subjects in bench/core

template <class M>
void send(M& m, std::string& out) {
    const std::string_view all = m.bytes();
    out.resize(all.size());
    std::memcpy(out.data(), all.data(), all.size());
}
template <class M>
bool receive(M& m, const std::string& message) {
    return m.template load<off::From::our_servers>(message) == off::Result::ok;
}
template <class M>
bool receive_checked(M& m, const std::string& message) {
    return m.template load<off::From::anyone>(message) == off::Result::ok;
}

}  // namespace proto
