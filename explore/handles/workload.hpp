// The two characters of bench/core for the prototypes: the same data, the same operations in the same order, written for
// Message<Root>. characters.hpp gives the data (namespace plain) and, for the rewrite, the message types (namespace model).
#pragma once

#include "message.hpp"

#include "characters.hpp"

namespace proto {
using String = mim::Text;
template <class T>
using Vector = mim::List<T>;
template <class K, class V>
using Map = mim::Map<K, V>;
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
};
struct Unit {
    std::uint32_t id;
    std::int32_t hp;
    String name;
};
struct World {
    std::uint64_t tick;
    Vector<Unit> units;
};
struct Table {
    std::uint64_t id;
    Vector<Unit> units;
    Vector<std::uint32_t> log;
    Map<std::uint32_t, std::int32_t> numbers;
};
struct Army {
    std::uint64_t id;
    Vector<Unit> units;
    Vector<std::uint32_t> log;
    Map<std::uint32_t, std::int32_t> numbers;
    Map<std::uint32_t, Unit> bag;
    String text;
};
}  // namespace proto

MIM_RECORD(proto::Gem, name, bonuses)
MIM_RECORD(proto::RichItem, name, affixes, flags)
MIM_RECORD(proto::RichEquip, name, creator, attributes, gems)
MIM_RECORD(proto::Effect, tag)
MIM_RECORD(proto::RichSkill, name, effects)
MIM_RECORD(proto::Objective, text)
MIM_RECORD(proto::Quest, title, objectives)
MIM_RECORD(proto::RichCharacter, name, guild, title, items, path, attributes, equips, skills, quests)
MIM_RECORD(proto::Equip, attributes)
MIM_RECORD(proto::Character, name, items, path, attributes, equips, skills)
MIM_RECORD(proto::Unit, name)
MIM_RECORD(proto::World, units)
MIM_RECORD(proto::Table, units, log, numbers)
MIM_RECORD(proto::Army, units, log, numbers, bag, text)

namespace proto {

using Rich = mim::Message<RichCharacter>;
using Flat = mim::Message<Character>;

// ---------------------------------------------------------------- filling a message


template <class M, class To, class From>
void append_all(M& m, To& to, const From& from, bool reserve) {
    if (reserve) {
        m.reserve(to, static_cast<std::uint32_t>(from.size()));
    }
    for (const auto& x : from) {
        if constexpr (std::is_arithmetic_v<std::remove_cvref_t<decltype(x)>>) {
            m.add(to, x);
        } else {
            m.add(to, Affix{x.attribute, x.value});
        }
    }
}

#ifndef MIM_SPLICE
inline void fill(Rich& m, const plain::RichCharacter& from, bool reserve) {
    RichCharacter& to = m.root();
    to.id = from.id;
    m.set(to.name, from.name);
    m.set(to.guild, from.guild);
    m.set(to.title, from.title);
    to.level = from.level;
    to.health = from.health;
    to.mana = from.mana;
    to.speed = from.speed;
    to.position = {from.position.x, from.position.y, from.position.z};
    if (reserve) {
        m.reserve(to.items, static_cast<std::uint32_t>(from.items.size()));
        m.reserve(to.path, static_cast<std::uint32_t>(from.path.size()));
        m.reserve(to.equips, static_cast<std::uint32_t>(from.equips.size()));
        m.reserve(to.skills, static_cast<std::uint32_t>(from.skills.size()));
        m.reserve(to.quests, static_cast<std::uint32_t>(from.quests.size()));
    }
    for (const auto& [key, item] : from.items) {
        RichItem& x = m.entry(to.items, key);
        x.id = item.id;
        x.number = item.number;
        x.uuid = item.uuid;
        x.timestamp = item.timestamp;
        m.set(x.name, item.name);
        append_all(m, x.affixes, item.affixes, reserve);
        append_all(m, x.flags, item.flags, reserve);
    }
    for (const plain::Position& p : from.path) {
        m.add(to.path, Position{p.x, p.y, p.z});
    }
    append_all(m, to.attributes, from.attributes, reserve);
    for (const plain::RichEquip& equip : from.equips) {
        RichEquip& x = m.add(to.equips);
        x.id = equip.id;
        x.number = equip.number;
        x.uuid = equip.uuid;
        x.timestamp = equip.timestamp;
        x.level = equip.level;
        m.set(x.name, equip.name);
        m.set(x.creator, equip.creator);
        append_all(m, x.attributes, equip.attributes, reserve);
        if (reserve) {
            m.reserve(x.gems, static_cast<std::uint32_t>(equip.gems.size()));
        }
        for (const plain::Gem& gem : equip.gems) {
            Gem& y = m.add(x.gems);
            y.id = gem.id;
            y.tier = gem.tier;
            m.set(y.name, gem.name);
            append_all(m, y.bonuses, gem.bonuses, reserve);
        }
    }
    for (const plain::RichSkill& skill : from.skills) {
        RichSkill& x = m.add(to.skills);
        x.id = skill.id;
        x.level = skill.level;
        x.cooldown = skill.cooldown;
        m.set(x.name, skill.name);
        if (reserve) {
            m.reserve(x.effects, static_cast<std::uint32_t>(skill.effects.size()));
        }
        for (const plain::Effect& effect : skill.effects) {
            Effect& y = m.add(x.effects);
            y.id = effect.id;
            y.magnitude = effect.magnitude;
            y.duration = effect.duration;
            m.set(y.tag, effect.tag);
        }
    }
    for (const auto& [key, quest] : from.quests) {
        Quest& x = m.entry(to.quests, key);
        x.id = quest.id;
        x.status = quest.status;
        x.accepted_at = quest.accepted_at;
        m.set(x.title, quest.title);
        if (reserve) {
            m.reserve(x.objectives, static_cast<std::uint32_t>(quest.objectives.size()));
        }
        for (const plain::Objective& objective : quest.objectives) {
            Objective& y = m.add(x.objectives);
            y.target = objective.target;
            y.current = objective.current;
            y.required = objective.required;
            m.set(y.text, objective.text);
        }
    }
}
#else
// No reference outlives a change of a size, so a record is made on the stack, with its containers, and added when it is
// complete: a handle is the number of a slot, and stays valid. This order also moves the least.
inline void fill(Rich& m, const plain::RichCharacter& from, bool reserve) {
    const auto text = [&](const std::string& s) {
        mim::Text t;
        m.set(t, s);
        return t;
    };
    const auto list = [&]<class T, class From>(mim::List<T>, const From& all) {
        mim::List<T> l;
        append_all(m, l, all, reserve);
        return l;
    };
    {
        const mim::Text name = text(from.name), guild = text(from.guild), title = text(from.title);
        RichCharacter& to = m.root();
        to.id = from.id;
        to.name = name;
        to.guild = guild;
        to.title = title;
        to.level = from.level;
        to.health = from.health;
        to.mana = from.mana;
        to.speed = from.speed;
        to.position = {from.position.x, from.position.y, from.position.z};
    }
    mim::Map<std::uint64_t, RichItem> items;
    for (const auto& [key, item] : from.items) {
        const RichItem x{item.id, item.number, item.uuid, item.timestamp, text(item.name),
                         list(mim::List<Affix>(), item.affixes), list(mim::List<std::uint32_t>(), item.flags), 0};
        m.entry(items, key) = x;
    }
    mim::List<Position> path;
    for (const plain::Position& p : from.path) {
        m.add(path, Position{p.x, p.y, p.z});
    }
    const mim::List<float> attributes = list(mim::List<float>(), from.attributes);
    mim::List<RichEquip> equips;
    for (const plain::RichEquip& equip : from.equips) {
        mim::List<Gem> gems;
        for (const plain::Gem& gem : equip.gems) {
            const Gem y{gem.id, gem.tier, text(gem.name), list(mim::List<Affix>(), gem.bonuses)};
            m.add(gems, y);
        }
        const RichEquip x{equip.id, equip.number, equip.uuid, equip.timestamp, equip.level, text(equip.name),
                          text(equip.creator), list(mim::List<float>(), equip.attributes), gems, 0};
        m.add(equips, x);
    }
    mim::List<RichSkill> skills;
    for (const plain::RichSkill& skill : from.skills) {
        mim::List<Effect> effects;
        for (const plain::Effect& effect : skill.effects) {
            const Effect y{effect.id, effect.magnitude, effect.duration, text(effect.tag)};
            m.add(effects, y);
        }
        const RichSkill x{skill.id, skill.level, skill.cooldown, text(skill.name), effects};
        m.add(skills, x);
    }
    mim::Map<std::uint32_t, Quest> quests;
    for (const auto& [key, quest] : from.quests) {
        mim::List<Objective> objectives;
        for (const plain::Objective& o : quest.objectives) {
            const Objective y{o.target, o.current, o.required, text(o.text)};
            m.add(objectives, y);
        }
        const Quest x{quest.id, quest.status, quest.accepted_at, text(quest.title), objectives};
        m.entry(quests, key) = x;
    }
    RichCharacter& to = m.root();
    to.items = items;
    to.path = path;
    to.attributes = attributes;
    to.equips = equips;
    to.skills = skills;
    to.quests = quests;
}
#endif

inline void fill(Flat& m, const cc24::stdm::Character& from, bool reserve) {
    const auto to = [&]() -> Character& { return m.root(); };
    to().id = from.id;
    m.set(to().name, from.name.c_str());
    to().level = from.level;
    to().healthpoint = from.healthpoint;
    to().manapoint = from.manapoint;
    to().speed = from.speed;
    to().pos = {from.pos.x, from.pos.y, from.pos.z};
    if (reserve) {
        m.reserve(to().items, static_cast<std::uint32_t>(from.items.size()));
        m.reserve(to().path, static_cast<std::uint32_t>(from.path.size()));
        m.reserve(to().attributes, static_cast<std::uint32_t>(from.attributes.size()));
        m.reserve(to().equips, static_cast<std::uint32_t>(from.equips.size()));
        m.reserve(to().skills, static_cast<std::uint32_t>(from.skills.size()));
    }
    for (const auto& [key, item] : from.items) {
        Item& x = m.entry(to().items, key);
        x.id = item.id;
        x.number = item.number;
        x.uuid = item.uuid;
        x.timestamp = item.timestamp;
    }
    for (const auto& p : from.path) {
        m.add(to().path, Position{p.x, p.y, p.z});
    }
    for (const float a : from.attributes) {
        m.add(to().attributes, a);
    }
    for (const auto& equip : from.equips) {
        Equip x{equip.id, equip.number, equip.uuid, equip.timestamp, equip.level, {}};
        if (reserve) {
            m.reserve(x.attributes, static_cast<std::uint32_t>(equip.attributes.size()));
        }
        for (const float a : equip.attributes) {
            m.add(x.attributes, a);
        }
        m.add(to().equips, x);
    }
    for (const auto& skill : from.skills) {
        m.add(to().skills, Skill{skill.id, skill.level});
    }
}

// ---------------------------------------------------------------- the sums of characters.hpp

inline std::uint64_t sum_of(const Rich& m) {
    const RichCharacter& c = m.root();
    bench::Sum s;
    const auto affix = [&](const auto& a) { s.all(a.attribute, a.value); };
    const auto number = [&](const auto& x) { s.add(x); };
    s.all(c.id, m[c.name], m[c.guild], m[c.title], c.level, c.health, c.mana, c.speed);
    s.all(c.position.x, c.position.y, c.position.z);
    s.each(m[c.items], [&](const auto& entry) {
        const auto& item = entry.second;
        s.all(entry.first, item.id, item.number, item.uuid, item.timestamp, m[item.name]);
        s.each(m[item.affixes], affix);
        s.each(m[item.flags], number);
    });
    s.each(m[c.path], [&](const auto& p) { s.all(p.x, p.y, p.z); });
    s.each(m[c.attributes], number);
    s.each(m[c.equips], [&](const auto& equip) {
        s.all(equip.id, equip.number, equip.uuid, equip.timestamp, equip.level, m[equip.name], m[equip.creator]);
        s.each(m[equip.attributes], number);
        s.each(m[equip.gems], [&](const auto& gem) {
            s.all(gem.id, gem.tier, m[gem.name]);
            s.each(m[gem.bonuses], affix);
        });
    });
    s.each(m[c.skills], [&](const auto& skill) {
        s.all(skill.id, skill.level, skill.cooldown, m[skill.name]);
        s.each(m[skill.effects], [&](const auto& e) { s.all(e.id, e.magnitude, e.duration, m[e.tag]); });
    });
    s.each(m[c.quests], [&](const auto& entry) {
        const auto& quest = entry.second;
        s.all(entry.first, quest.id, quest.status, quest.accepted_at, m[quest.title]);
        s.each(m[quest.objectives], [&](const auto& o) { s.all(o.target, o.current, o.required, m[o.text]); });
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
    for (const auto& kv : m[c.items]) {
        const Item& it = kv.second;
        items += mix(mix(mix(mix(mix(1, kv.first), it.id), it.uuid), it.number), it.timestamp);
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

}  // namespace proto
