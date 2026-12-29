// Whole messages: the two characters, sent, received, packed, checked, filled in and edited.
#include "frame.hpp"

#include "characters.hpp"

namespace {

using bench::cell;
using bench::drop_item;
using bench::dropped_key;
using bench::keep;
using bench::need;
using bench::Object;

constexpr std::size_t COUNT = 16;           // different characters, so that no cell measures a single layout
constexpr std::size_t ROOM = 256 * 1024;    // more than any of them needs
constexpr std::size_t MESSAGE = 32 * 1024;  // and than any of their messages takes

template <class Message>
std::uint64_t sum_in(const Object<Message>& object) {
    return object.read([](const auto& m, const Message& c) { return bench::sum_of(m, c); });
}

// What the design measures for both characters. `name` is the prefix of the cells.
template <class Message, class Data>
void whole(const std::string& name, const std::vector<Data>& data) {
    std::vector<Object<Message>> objects;
    std::vector<std::string> packed;
    objects.reserve(COUNT);
    Object<Message> held(ROOM);
    bench::Messages outs(MESSAGE);
    std::size_t image_bytes = 0, packed_bytes = 0;
    for (std::size_t i = 0; i != COUNT; ++i) {
        const std::uint64_t sum = bench::sum_of(data[i]);
        Object<Message>& object = objects.emplace_back(ROOM);
        object.round([&](auto& m, Message& c) { bench::fill(m, c, data[i], true); });
        need(sum_in(object) == sum, "the filled character");
        object.pack(packed.emplace_back(bench::message_at(MESSAGE, i % 4 * 16)));
        need(held.load_checked(packed[i]) && sum_in(held) == sum, "the packed character");
        // From here on the image is that of a character that has been received.
        need(object.load(packed[i]) && sum_in(object) == sum, "the received character");
        std::string& out = outs.of_run(0);
        object.send(out);
        need(held.load(out) && sum_in(held) == sum, "the image");
        image_bytes += out.size();
        packed_bytes += packed[i].size();
    }
    bench::size(name + ".image", image_bytes / COUNT);
    bench::size(name + ".packed", packed_bytes / COUNT);

    cell(name + ".send_recv", [&](std::size_t i) {
        std::string& out = outs.of_run(i);
        objects[i % COUNT].send(out);
        need(held.load(out), "load");
        keep(&held);
    });
    cell(name + ".pack", [&](std::size_t i) {
        std::string& out = outs.of_run(i);
        objects[i % COUNT].pack(out);
        keep(out.data());
    });
    cell(name + ".recv_full", [&](std::size_t i) {
        need(held.load_checked(packed[i % COUNT]), "load_checked");
        keep(&held);
    });
    // Into a buffer with room for it; the containers are told their sizes, or have to grow.
    for (const bool reserve : {true, false}) {
        cell(name + (reserve ? ".fill" : ".fill_grow"), [&](std::size_t i) {
            held.clear();
            held.round([&](auto& m, Message& c) { bench::fill(m, c, data[i % COUNT], reserve); });
            keep(&held);
        });
    }
    // A new object that nobody told how large it gets, filled in and sent once.
    cell(name + ".new_fill_send", [&](std::size_t i) {
        Object<Message> object;
        object.edit([&](auto& m, Message& c) { bench::fill(m, c, data[i % COUNT], true); });
        std::string& out = outs.of_run(i);
        object.send(out);
        keep(out.data());
    });
}

// ---------------------------------------------------------------- the rich character on its way through servers

constexpr const char* TITLES[] = {"Title_RaidVictor_Season07", "Title_MythicSlayer_Tier09", "Title_ArenaChampion_Rank1",
                                  "Title_WorldBreaker_Epoch4"};
constexpr const char* OBJECTIVES[] = {"Obj_Defeated_Boss_Phase02", "Obj_Secured_Citadel_Gate4", "Obj_Cleared_Dungeon_Wing3",
                                      "Obj_Harvested_Core_Shards"};
// What one server changes before the character moves on: numbers, two texts, a point of the path, one item for another.
void change(bench::Space& m, model::RichCharacter& c, std::size_t step, std::uint64_t key, std::uint64_t gone) {
    c.level += 1;
    c.health -= 12.5f;
    c.mana -= 8.0f;
    c.position.x += 1.5f;
    c.position.y -= 0.75f;
    m[c.title] = TITLES[step & 3];
    model::Objective& objective = m[m[c.quests].begin()->second.objectives][0];
    objective.current += 1;
    m[objective.text] = OBJECTIVES[step & 3];
    model::RichEquip& equip = m[c.equips][0];
    equip.level += 1;
    m[equip.attributes][0] += 5.0f;
    m[equip.gems][0].tier += 1;
    m[c.path].emplace_back();
    m[c.path].back() = {c.position.x, c.position.y, c.position.z};
    drop_item(m, c, key, step);
    m[c.items].erase(gone);
}

// Changes of the same kind, and then all of them back.
std::uint64_t change_and_restore(bench::Space& m, model::RichCharacter& c, std::size_t step, const char* title, const char* text) {
    model::Objective& objective = m[m[c.quests].begin()->second.objectives][0];
    model::RichEquip& equip = m[c.equips][0];
    c.level += 1;
    c.health += 1.0f;
    c.position.x += 1.0f;
    m[c.title] = TITLES[step & 3];
    objective.current += 1;
    m[objective.text] = OBJECTIVES[step & 3];
    equip.level += 1;
    m[equip.attributes][0] += 1.0f;
    m[c.path].emplace_back();
    m[c.path].back() = {c.position.x, c.position.y, c.position.z};
    const std::uint64_t key = dropped_key(step);
    drop_item(m, c, key, step);
    const std::uint64_t seen = m[c.items].size() ^ c.level ^ m[c.path].size();
    m[c.items].erase(key);
    m[c.path].pop_back();
    equip.level -= 1;
    m[equip.attributes][0] -= 1.0f;
    objective.current -= 1;
    m[objective.text] = text;
    m[c.title] = title;
    c.position.x -= 1.0f;
    c.health -= 1.0f;
    c.level -= 1;
    return seen;
}

void rich_edits(const std::vector<plain::RichCharacter>& data) {
    using Message = model::RichCharacter;
    Object<Message> held(ROOM);
    bench::Messages outs(MESSAGE);
    {
        // The images of characters that have come through eight servers already, with the room and the free blocks that the
        // edits there have left. A character that was only just filled in has neither.
        std::vector<std::string> images;
        std::size_t bytes = 0;
        for (std::size_t i = 0; i != COUNT; ++i) {
            held.clear();
            held.edit([&](auto& m, Message& c) { bench::fill(m, c, data[i], true); });
            held.pack(images.emplace_back(bench::message_at(MESSAGE, i % 4 * 16)));
            std::uint64_t gone = data[i].items[0].first;
            for (std::size_t round = 0; round != 8; ++round) {
                const std::uint64_t key = dropped_key(0) - 1 - round;
                need(held.load(images[i]), "load");
                held.edit([&](auto& m, Message& c) { change(m, c, round, key, gone); });
                held.send(images[i]);
                gone = key;
            }
            bytes += images[i].size();
        }
        bench::size("rich.hop_image", bytes / COUNT);
        cell("rich.hop", [&](std::size_t i) {
            const std::size_t k = i % COUNT;
            need(held.load(images[k]), "load");
            held.edit([&](auto& m, Message& c) { change(m, c, i, dropped_key(i), data[k].items[1].first); });
            std::string& out = outs.of_run(i);
            held.send(out);
            keep(out.data());
        });
    }
    Object<Message> object(ROOM);
    object.edit([&](auto& m, Message& c) { bench::fill(m, c, data[0], true); });
    object.pack(outs.of_run(0));
    need(held.load(outs.of_run(0)), "load");
    const std::string title = data[0].title, text = data[0].quests[0].second.objectives[0].text;
    std::uint64_t seen = 0;
    cell("rich.rw", [&](std::size_t i) {
        held.edit([&](auto& m, Message& c) { seen += change_and_restore(m, c, i, title.c_str(), text.c_str()); });
    });
    keep(&seen);
    held.edit([&](auto& m, Message& c) {  // adding one and taking it off again rounds
        c.health = data[0].health;
        c.position.x = data[0].position.x;
        m[m[c.equips][0].attributes][0] = data[0].equips[0].attributes[0];
    });
    need(sum_in(held) == bench::sum_of(data[0]), "the character after its edits");
}

// The read and write loop of the CppCon 2024 talk, cc24::rw_once.
void read_and_write(bench::Space& m, model::Character& c, const cc24::OpSet& o) {
    c.level += 1, c.healthpoint += 1, c.manapoint += 1, c.speed += 1;
    c.pos.x = o.pos[0], c.pos.y = o.pos[1], c.pos.z = o.pos[2];
    for (const auto& from : o.equip) {
        model::Equip& equip = m[c.equips].emplace_back();
        equip.id = from.id, equip.uuid = from.uuid, equip.number = from.number, equip.timestamp = from.timestamp;
        equip.level = from.level;
        for (const float a : from.attr) {
            m[equip.attributes].push_back(a);
        }
        keep(&equip);
        m[c.equips].pop_back();
    }
    for (const auto& p : o.path) {
        m[c.path].emplace_back();
        model::Position& back = m[c.path].back();
        back.x = p[0], back.y = p[1], back.z = p[2];
    }
    m[c.attributes].push_back(o.attribute);
    model::Item item{};
    item.id = o.item_id, item.uuid = o.item_uuid, item.number = o.item_number, item.timestamp = o.item_timestamp;
    m[c.items][o.key] = item;
    keep(&c);
    m[c.items].erase(o.key);
    m[c.attributes].pop_back();
    for (int i = 0; i != 8; ++i) {
        m[c.path].pop_back();
    }
    c.speed -= 1, c.manapoint -= 1, c.healthpoint -= 1, c.level -= 1;
}
void flat_edits(cc24::stdm::Character data) {
    data.name.append(bench::distance(8), 'x');   // moves all that comes behind it, also within a cache line
    using Message = model::Character;
    const auto ops = cc24::make_ops();
    Object<Message> object(ROOM);
    object.round([&](auto& m, Message& c) { bench::fill(m, c, data, true); });
    cell("flat.rw", [&](std::size_t i) {
        object.edit([&](auto& m, Message& c) { read_and_write(m, c, ops[i & 1023]); });
    });
    object.edit([&](auto&, Message& c) {  // the loop leaves another position, and adding one and taking it off again rounds
        c.healthpoint = data.healthpoint;
        c.manapoint = data.manapoint;
        c.speed = data.speed;
        c.pos = {data.pos.x, data.pos.y, data.pos.z};
    });
    need(sum_in(object) == bench::sum_of(data), "the character after its edits");
}

}  // namespace

void cells() {
    std::vector<plain::RichCharacter> rich;
    for (std::uint64_t seed = 0; seed != COUNT; ++seed) {
        rich.push_back(bench::RichGenerator(9000 + seed).make());
    }
    const std::vector<cc24::stdm::Character> flat(COUNT, cc24::make_character());
    whole<model::RichCharacter>("rich", rich);
    whole<model::Character>("flat", flat);
    rich_edits(rich);
    flat_edits(flat[0]);
}
