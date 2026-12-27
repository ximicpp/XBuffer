// The cells of bench/core that show where the prototypes differ, with the same names, data and operations, so that the
// numbers stand beside those of 2.x and the rewrite. An edit() of the library is here only the change itself: a message with
// handles needs no scope, what a scope does at its end happens in send().
#include "frame.hpp"

#include "workload.hpp"

#include <array>
#include <memory>
#include <random>

namespace {

using bench::cell;
using bench::keep;
using bench::need;
using mim::u32;
using namespace proto;

constexpr std::size_t COUNT = 16;
constexpr u32 ROOM = 256 * 1024;
constexpr const char* NAME = "a name of some length";

template <class M, class Data>
void whole(const std::string& name, const std::vector<Data>& data) {
    std::vector<std::unique_ptr<M>> objects;
    std::vector<std::string> packed(COUNT);
    M held(ROOM);
    std::string out;
    std::size_t image_bytes = 0, packed_bytes = 0;
    for (std::size_t i = 0; i != COUNT; ++i) {
        const std::uint64_t sum = bench::sum_of(data[i]);
        M& object = *objects.emplace_back(std::make_unique<M>(ROOM));
        fill(object, data[i], true);
        need(sum_of(object) == sum, "the filled character");
        object.pack(packed[i]);
        need(held.load_checked(packed[i]) && sum_of(held) == sum, "the packed character");
        need(object.load(packed[i]) && sum_of(object) == sum, "the received character");
        object.send(out);
        need(held.load(out) && sum_of(held) == sum, "the image");
        image_bytes += out.size();
        packed_bytes += packed[i].size();
    }
    bench::size(name + ".image", image_bytes / COUNT);
    bench::size(name + ".packed", packed_bytes / COUNT);
    cell(name + ".send_recv", [&](std::size_t i) {
        objects[i % COUNT]->send(out);
        need(held.load(out), "load");
        keep(&held);
    });
    cell(name + ".pack", [&](std::size_t i) {
        objects[i % COUNT]->pack(out);
        keep(out.data());
    });
    cell(name + ".recv_full", [&](std::size_t i) {
        need(held.load_checked(packed[i % COUNT]), "load_checked");
        keep(&held);
    });
    for (const bool reserve : {true, false}) {
        cell(name + (reserve ? ".fill" : ".fill_grow"), [&](std::size_t i) {
            held.clear();
            fill(held, data[i % COUNT], reserve);
            keep(&held);
        });
    }
    cell(name + ".new_fill_send", [&](std::size_t i) {
        M object;
        fill(object, data[i % COUNT], true);
        object.send(out);
        keep(out.data());
    });
}

// ---------------------------------------------------------------- the rich character on its way through servers

constexpr const char* TITLES[] = {"Title_RaidVictor_Season07", "Title_MythicSlayer_Tier09", "Title_ArenaChampion_Rank1",
                                  "Title_WorldBreaker_Epoch4"};
constexpr const char* OBJECTIVES[] = {"Obj_Defeated_Boss_Phase02", "Obj_Secured_Citadel_Gate4", "Obj_Cleared_Dungeon_Wing3",
                                      "Obj_Harvested_Core_Shards"};
constexpr const char* ITEMS[] = {"Item_Mythic_Blade_Drop099", "Item_Arcane_Relic_Drop104", "Item_Dragon_Scale_Drop211",
                                 "Item_Astral_Crown_Drop308"};

std::uint64_t dropped_key(std::size_t step) { return 0x8000000000000000ull + (step & 1023); }

// The key is a new one, so the texts and lists of its item are empty.
void drop_item(Rich& m, std::uint64_t key, std::size_t step) {
    const auto start = [&](RichItem& item) {
        item.id = 9001 + static_cast<std::uint32_t>(step & 15);
        item.number = 1;
        item.uuid = key;
        item.timestamp = 1795660000 + step;
    };
#ifdef MIM_SPLICE   // no reference outlives a change of a size
    RichItem item{};
    start(item);
#else
    RichItem& item = m.entry(m.root().items, key);
    start(item);
#endif
    m.set(item.name, ITEMS[step & 3]);
    m.reserve(item.affixes, 2);
    m.add(item.affixes, Affix{101, 42.5f});
    m.add(item.affixes, Affix{202, 18.25f});
    m.reserve(item.flags, 2);
    m.add(item.flags, std::uint32_t{1});
    m.add(item.flags, std::uint32_t{4});
#ifdef MIM_SPLICE
    m.entry(m.root().items, key) = item;
#endif
}

void change(Rich& m, std::size_t step, std::uint64_t key, std::uint64_t gone) {
    RichCharacter& c = m.root();
    c.level += 1;
    c.health -= 12.5f;
    c.mana -= 8.0f;
    c.position.x += 1.5f;
    c.position.y -= 0.75f;
    m.set(c.title, TITLES[step & 3]);
    Objective& objective = m[m[c.quests][0].second.objectives][0];
    objective.current += 1;
    m.set(objective.text, OBJECTIVES[step & 3]);
    RichEquip& equip = m[c.equips][0];
    equip.level += 1;
    m[equip.attributes][0] += 5.0f;
    m[equip.gems][0].tier += 1;
    m.add(c.path) = {c.position.x, c.position.y, c.position.z};
    drop_item(m, key, step);
    m.erase_key(c.items, gone);
}

std::uint64_t change_and_restore(Rich& m, std::size_t step, const char* title, const char* text) {
    RichCharacter& c = m.root();
    const auto objective = [&]() -> Objective& { return m[m[c.quests][0].second.objectives][0]; };
    const auto equip = [&]() -> RichEquip& { return m[c.equips][0]; };
    c.level += 1;
    c.health += 1.0f;
    c.position.x += 1.0f;
    m.set(c.title, TITLES[step & 3]);
    objective().current += 1;
    m.set(objective().text, OBJECTIVES[step & 3]);
    equip().level += 1;
    m[equip().attributes][0] += 1.0f;
    m.add(c.path) = {c.position.x, c.position.y, c.position.z};
    const std::uint64_t key = dropped_key(step);
    drop_item(m, key, step);
    const std::uint64_t seen = m[c.items].size() ^ c.level ^ m[c.path].size();
    m.erase_key(c.items, key);
    m.pop(c.path);
    equip().level -= 1;
    m[equip().attributes][0] -= 1.0f;
    objective().current -= 1;
    m.set(objective().text, text);
    m.set(c.title, title);
    c.position.x -= 1.0f;
    c.health -= 1.0f;
    c.level -= 1;
    return seen;
}

void rich_edits(const std::vector<plain::RichCharacter>& data) {
    Rich held(ROOM);
    std::string out;
    std::vector<std::string> images(COUNT);
    std::size_t bytes = 0;
    for (std::size_t i = 0; i != COUNT; ++i) {
        held.clear();
        fill(held, data[i], true);
        held.pack(images[i]);
        std::uint64_t gone = data[i].items[0].first;
        for (std::size_t round = 0; round != 8; ++round) {
            const std::uint64_t key = dropped_key(0) - 1 - round;
            need(held.load(images[i]), "load");
            change(held, round, key, gone);
            held.send(images[i]);
            gone = key;
        }
        bytes += images[i].size();
    }
    bench::size("rich.hop_image", bytes / COUNT);
    cell("rich.hop", [&](std::size_t i) {
        const std::size_t k = i % COUNT;
        need(held.load(images[k]), "load");
        change(held, i, dropped_key(i), data[k].items[1].first);
        held.send(out);
        keep(out.data());
    });
    Rich object(ROOM);
    fill(object, data[0], true);
    object.pack(out);
    need(held.load(out), "load");
    const std::string title = data[0].title, text = data[0].quests[0].second.objectives[0].text;
    std::uint64_t seen = 0;
    cell("rich.rw", [&](std::size_t i) { seen += change_and_restore(held, i, title.c_str(), text.c_str()); });
    keep(&seen);
    RichCharacter& c = held.root();
    c.health = data[0].health;
    c.position.x = data[0].position.x;
    held[held[c.equips][0].attributes][0] = data[0].equips[0].attributes[0];
    need(sum_of(held) == bench::sum_of(data[0]), "the character after its edits");
}

// The read and write loop of the CppCon 2024 talk, cc24::rw_once.
void rw_once(Flat& m, const cc24::OpSet& o) {
    Character& r = m.root();
    r.level += 1, r.healthpoint += 1, r.manapoint += 1, r.speed += 1;
    r.pos = {o.pos[0], o.pos[1], o.pos[2]};
    for (const auto& from : o.equip) {
#ifdef MIM_SPLICE
        Equip e{from.id, from.number, from.uuid, from.timestamp, from.level, {}};
        for (const float a : from.attr) {
            m.add(e.attributes, a);
        }
        m.add(r.equips, e);
#else
        Equip& e = m.add(r.equips);
        e.id = from.id, e.uuid = from.uuid, e.number = from.number, e.timestamp = from.timestamp, e.level = from.level;
        for (const float a : from.attr) {
            m.add(e.attributes, a);
        }
        keep(&e);
#endif
        m.pop(r.equips);
    }
    for (const auto& p : o.path) {
        Position& b = m.add(r.path);
        b.x = p[0], b.y = p[1], b.z = p[2];
    }
    m.add(r.attributes, o.attribute);
    m.entry(r.items, o.key) = Item{o.item_id, o.item_number, o.item_uuid, o.item_timestamp};
    keep(&r);
    m.erase_key(r.items, o.key);
    m.pop(r.attributes);
    for (int i = 0; i != 8; ++i) {
        m.pop(r.path);
    }
    r.speed -= 1, r.manapoint -= 1, r.healthpoint -= 1, r.level -= 1;
}

void flat_edits(const cc24::stdm::Character& data) {
    const auto ops = cc24::make_ops();
    Flat object(ROOM);
    fill(object, data, true);
    cell("flat.rw", [&](std::size_t i) { rw_once(object, ops[i & 1023]); });
    Character& c = object.root();
    c.healthpoint = data.healthpoint;
    c.manapoint = data.manapoint;
    c.speed = data.speed;
    c.pos = {data.pos.x, data.pos.y, data.pos.z};
    need(sum_of(object) == bench::sum_of(data), "the character after its edits");
}

// ---------------------------------------------------------------- small messages and single operations

std::uint64_t gSum = 0;
constexpr u32 scattered(u32 i) { return i * 2654435761u; }

template <class Root>
void add_unit(mim::Message<Root>& m, mim::List<Unit> Root::*units, std::size_t id, std::int32_t hp, std::string_view name) {
#ifdef MIM_SPLICE
    Unit unit{static_cast<u32>(id), hp, {}};
    m.set(unit.name, name);
    m.add(m.root().*units, unit);
#else
    Unit& unit = m.add(m.root().*units);
    unit.id = static_cast<u32>(id);
    unit.hp = hp;
    m.set(unit.name, name);
#endif
}

void small() {
    mim::Message<World> object(4096);
    for (u32 i = 0; i != 20; ++i) {
        add_unit(object, &World::units, i, 100, "Archer");
    }
    std::string message;
    object.send(message);
    bench::size("small.image", message.size());
    cell("small.edit_scalar", [&](std::size_t i) {
        object.root().tick += i;
        keep(&object);
    });
    cell("small.edit_push_pop", [&](std::size_t i) {
        object.add(object.root().units).id = static_cast<u32>(i);
        object.pop(object.root().units);
        keep(&object);
    });
    cell("small.rename_long", [&](std::size_t i) {
        object.set(object[object.root().units][i % 20].name, i & 32 ? "A much longer name for this unit" : "Archer");
        keep(&object);
    });
    struct Link {
        mim::Message<World> sender = (bench::move_heap(), mim::Message<World>(4096)),
                            receiver = (bench::move_heap(), mim::Message<World>(4096));
        std::string message;
    };
    std::array<Link, 8> links;
    for (Link& link : links) {
        need(link.sender.load(message), "load");
    }
    cell("small.send_recv", [&](std::size_t i) {
        Link& link = links[i / 1024 % links.size()];
        link.sender.send(link.message);
        need(link.receiver.load(link.message), "load");
        keep(&link);
    });
    cell("small.create", [&](std::size_t i) {
        mim::Message<World> fresh;
        fresh.root().tick = i;
        add_unit(fresh, &World::units, 1, 0, "Archer");
        static_cast<void>(fresh.bytes());
        keep(&fresh);
    });
    cell("small.grow_100k", 100000, [&](std::size_t) {
        mim::Message<World> fresh;
        for (u32 i = 0; i != 100000; ++i) {
            fresh.add(fresh.root().units).id = i;
        }
        static_cast<void>(fresh.bytes());
        keep(&fresh);
    });
}

void lookups(u32 count) {
    const std::string suffix = "_" + std::to_string(count);
    std::mt19937_64 random(5);
    std::vector<u32> keys(count);
    mim::Message<Table> object(256 * 1024);
    for (u32 i = 0; i != count; ++i) {
        keys[i] = static_cast<u32>(random());
        static_cast<void>(random());
        object.entry(object.root().numbers, keys[i]) = 1;
        add_unit(object, &Table::units, i, 0, i % 2 == 0 ? "short" : NAME);
    }
    std::vector<u32> asked(4096);
    for (u32& i : asked) {
        i = static_cast<u32>(random() % count);
    }
    cell("keys.find" + suffix, [&](std::size_t i) {
        gSum += static_cast<u32>(*object.find(object.root().numbers, keys[asked[i & 4095]]));
        keep(&object);
    });
    cell("keys.add" + suffix, [&](std::size_t i) {
        object.entry(object.root().numbers, keys[asked[i & 4095]]) += 1;
        keep(&object);
    });
    const mim::Message<Table>& all = object;
    cell("read.numbers" + suffix, [&](std::size_t) {
        std::uint64_t sum = 0;
        for (const Unit& unit : all[all.root().units]) {
            sum += static_cast<u32>(unit.hp) + unit.id;
        }
        gSum += sum;
        keep(&object);
    });
    cell("read.texts" + suffix, [&](std::size_t) {
        std::uint64_t sum = 0;
        for (const Unit& unit : all[all.root().units]) {
            const std::string_view name = all[unit.name];
            sum += name.size() + static_cast<unsigned char>(name.back());
        }
        gSum += sum;
        keep(&object);
    });
    keep(&gSum);
}

template <class F>
void one_per_edit(const std::string& name, std::size_t count, F change) {
    cell(name, count, [&](std::size_t) {
        mim::Message<Table> object;
        for (std::size_t i = 0; i != count; ++i) {
            change(object, i);
            keep(&object);
        }
        static_cast<void>(object.bytes());
        keep(&object);
    });
}

void operations() {
    mim::Message<Army> m;
    for (u32 i = 0; i != 100; ++i) {
        const char* const name = i % 2 == 0 ? NAME : "Archer";
        add_unit(m, &Army::units, i, 100, name);
        m.entry(m.root().bag, scattered(i)) = {i, 100, {}};
        m.set(m.find(m.root().bag, scattered(i))->name, name);
    }
    for (u32 i = 0; i != 1000; ++i) {
        m.add(m.root().log, i);
        m.entry(m.root().numbers, scattered(i)) = 1;
    }
    m.set(m.root().text, "the name of a unit in the first form");
    static_cast<void>(m.bytes());
    cell("vector.insert_number", [&](std::size_t i) {
        m.insert(m.root().log, 500) = static_cast<u32>(i);
        m.pop(m.root().log);
        keep(&m);
    });
    cell("vector.erase_record", [&](std::size_t i) {
        m.erase(m.root().units, 50);
        add_unit(m, &Army::units, i, 0, NAME);
        keep(&m);
    });
    cell("vector.refill", [&](std::size_t) {
        m.clear(m.root().log);
        for (u32 n = 0; n != 1000; ++n) {
            m.add(m.root().log, n);
        }
        keep(&m);
    });
    cell("vector.refill_records", [&](std::size_t) {
        m.clear(m.root().units);
        for (u32 n = 0; n != 100; ++n) {
            add_unit(m, &Army::units, n, 100, n % 2 == 0 ? NAME : "Archer");
        }
        keep(&m);
    });
    cell("map.erase_add", [&](std::size_t i) {
        m.erase_key(m.root().numbers, scattered(static_cast<u32>(i % 1000)));
        m.entry(m.root().numbers, scattered(static_cast<u32>(i % 1000))) = 1;
        keep(&m);
    });
    cell("map.erase_add_record", [&](std::size_t i) {
        const u32 key = scattered(static_cast<u32>(i % 100));
        m.erase_key(m.root().bag, key);
        m.entry(m.root().bag, key).id = static_cast<u32>(i);
        m.set(m.find(m.root().bag, key)->name, NAME);
        keep(&m);
    });
    cell("string.assign", [&](std::size_t i) {
        m.set(m.root().text, i % 2 ? "the name of a unit in another form!" : "the name of a unit in the first form");
        keep(&m);
    });
}

}  // namespace

void cells() {
    std::vector<plain::RichCharacter> rich;
    for (std::uint64_t seed = 0; seed != COUNT; ++seed) {
        rich.push_back(bench::RichGenerator(9000 + seed).make());
    }
    const std::vector<cc24::stdm::Character> flat(COUNT, cc24::make_character());
    whole<Rich>("rich", rich);
    whole<Flat>("flat", flat);
    rich_edits(rich);
    flat_edits(flat[0]);
    small();
    for (const u32 count : {16u, 64u, 1024u}) {
        lookups(count);
    }
    one_per_edit("one.numbers_1k", 1000,
                 [](auto& m, std::size_t i) { m.add(m.root().log, static_cast<u32>(i)); });
    one_per_edit("one.records_1k", 1000, [](auto& m, std::size_t i) { add_unit(m, &Table::units, i, 0, NAME); });
    one_per_edit("one.records_10k", 10000, [](auto& m, std::size_t i) { add_unit(m, &Table::units, i, 0, NAME); });
    one_per_edit("one.keys_1k", 1000, [](auto& m, std::size_t i) {
        m.entry(m.root().numbers, scattered(static_cast<u32>(i))) = static_cast<std::int32_t>(i);
    });
    one_per_edit("one.up_down_1k", 20000, [](auto& m, std::size_t i) {
        if (i % 2000 < 1000) {
            add_unit(m, &Table::units, i, 0, NAME);
        } else {
            m.pop(m.root().units);
        }
    });
    operations();
}
