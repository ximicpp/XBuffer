// The cells of bench/core/characters.cpp.
#include "characters.hpp"

#include <memory>

namespace {

using bench::cell;
using bench::dropped_key;
using bench::keep;
using bench::need;
using namespace proto;

constexpr std::size_t COUNT = 16;
constexpr std::size_t ROOM = 256 * 1024;
constexpr std::size_t MESSAGE = 32 * 1024;

template <class M, class Data>
void whole(const std::string& name, const std::vector<Data>& data) {
    std::vector<std::unique_ptr<M>> objects;
    std::vector<std::string> packed;
    M held;
    held.reserve(ROOM);
    bench::Messages outs(MESSAGE);
    std::size_t image_bytes = 0, packed_bytes = 0;
    for (std::size_t i = 0; i != COUNT; ++i) {
        const std::uint64_t sum = bench::sum_of(data[i]);
        M& object = *objects.emplace_back(std::make_unique<M>());
        object.reserve(ROOM);
        fill(object, data[i], true);
        need(sum_of(object) == sum, "the filled character");
        need(object.pack(packed.emplace_back(bench::message_at(MESSAGE, i % 4 * 16))), "pack");
        need(receive_checked(held, packed[i]) && sum_of(held) == sum, "the packed character");
        need(receive(object, packed[i]) && sum_of(object) == sum, "the received character");
        std::string& out = outs.of_run(0);
        send(object, out);
        need(receive(held, out) && sum_of(held) == sum, "the image");
        image_bytes += out.size();
        packed_bytes += packed[i].size();
    }
    bench::size(name + ".image", image_bytes / COUNT);
    bench::size(name + ".packed", packed_bytes / COUNT);
    if (bench::gMode == bench::Mode::sizes && std::getenv("OUT")) {
        std::FILE* f = std::fopen((std::string(std::getenv("OUT")) + "/" + name + ".packed").c_str(), "wb");
        for (const std::string& p : packed) std::fwrite(p.data(), 1, p.size(), f);
        std::fclose(f);
    }
    cell(name + ".send_recv", [&](std::size_t i) {
        std::string& out = outs.of_run(i);
        send(*objects[i % COUNT], out);
        need(receive(held, out), "load");
        keep(&held);
    });
    cell(name + ".pack", [&](std::size_t i) {
        std::string& out = outs.of_run(i);
        objects[i % COUNT]->pack(out);
        keep(out.data());
    });
    cell(name + ".recv_full", [&](std::size_t i) {
        need(receive_checked(held, packed[i % COUNT]), "load_checked");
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
        std::string& out = outs.of_run(i);
        send(object, out);
        keep(out.data());
    });
}

constexpr const char* TITLES[] = {"Title_RaidVictor_Season07", "Title_MythicSlayer_Tier09", "Title_ArenaChampion_Rank1",
                                  "Title_WorldBreaker_Epoch4"};
constexpr const char* OBJECTIVES[] = {"Obj_Defeated_Boss_Phase02", "Obj_Secured_Citadel_Gate4", "Obj_Cleared_Dungeon_Wing3",
                                      "Obj_Harvested_Core_Shards"};
void change(Rich& m, std::size_t step, std::uint64_t key, std::uint64_t gone) {
    RichCharacter& c = m.root();
    c.level += 1;
    c.health -= 12.5f;
    c.mana -= 8.0f;
    c.position.x += 1.5f;
    c.position.y -= 0.75f;
    m[c.title] = TITLES[step & 3];
    Objective& objective = m[m[c.quests].front().value.objectives][0];
    objective.current += 1;
    m[objective.text] = OBJECTIVES[step & 3];
    RichEquip& equip = m[c.equips][0];
    equip.level += 1;
    m[equip.attributes][0] += 5.0f;
    m[equip.gems][0].tier += 1;
    m[c.path].emplace_back() = {c.position.x, c.position.y, c.position.z};
    drop_item(m, key, step);
    m[c.items].erase(gone);
}

std::uint64_t change_and_restore(Rich& m, std::size_t step, const char* title, const char* text) {
    RichCharacter& c = m.root();
    Objective& objective = m[m[c.quests].front().value.objectives][0];
    RichEquip& equip = m[c.equips][0];
    c.level += 1;
    c.health += 1.0f;
    c.position.x += 1.0f;
    m[c.title] = TITLES[step & 3];
    objective.current += 1;
    m[objective.text] = OBJECTIVES[step & 3];
    equip.level += 1;
    m[equip.attributes][0] += 1.0f;
    m[c.path].emplace_back() = {c.position.x, c.position.y, c.position.z};
    const std::uint64_t key = dropped_key(step);
    drop_item(m, key, step);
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
    Rich held;
    held.reserve(ROOM);
    bench::Messages outs(MESSAGE);
    std::vector<std::string> images;
    std::size_t bytes = 0;
    for (std::size_t i = 0; i != COUNT; ++i) {
        held.clear();
        fill(held, data[i], true);
        held.pack(images.emplace_back(bench::message_at(MESSAGE, i % 4 * 16)));
        std::uint64_t gone = data[i].items[0].first;
        for (std::size_t round = 0; round != 8; ++round) {
            const std::uint64_t key = dropped_key(0) - 1 - round;
            need(receive(held, images[i]), "load");
            change(held, round, key, gone);
            send(held, images[i]);
            gone = key;
        }
        bytes += images[i].size();
    }
    bench::size("rich.hop_image", bytes / COUNT);
    cell("rich.hop", [&](std::size_t i) {
        const std::size_t k = i % COUNT;
        need(receive(held, images[k]), "load");
        change(held, i, dropped_key(i), data[k].items[1].first);
        std::string& out = outs.of_run(i);
        send(held, out);
        keep(out.data());
    });
    Rich object;
    object.reserve(ROOM);
    fill(object, data[0], true);
    object.pack(outs.of_run(0));
    need(receive(held, outs.of_run(0)), "load");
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
        Equip& e = m[r.equips].emplace_back();
        e.id = from.id, e.uuid = from.uuid, e.number = from.number, e.timestamp = from.timestamp, e.level = from.level;
        for (const float a : from.attr) {
            m[e.attributes].push_back(a);
        }
        keep(&e);
        m[r.equips].pop_back();
    }
    for (const auto& p : o.path) {
        Position& b = m[r.path].emplace_back();
        b.x = p[0], b.y = p[1], b.z = p[2];
    }
    m[r.attributes].push_back(o.attribute);
    m[r.items][o.key] = Item{o.item_id, o.item_number, o.item_uuid, o.item_timestamp};
    keep(&r);
    m[r.items].erase(o.key);
    m[r.attributes].pop_back();
    for (int i = 0; i != 8; ++i) {
        m[r.path].pop_back();
    }
    r.speed -= 1, r.manapoint -= 1, r.healthpoint -= 1, r.level -= 1;
}

void flat_edits(cc24::stdm::Character data) {
    data.name.append(bench::distance(8), 'x');
    const auto ops = cc24::make_ops();
    Flat object;
    object.reserve(ROOM);
    fill(object, data, true);
    cell("flat.rw", [&](std::size_t i) { rw_once(object, ops[i & 1023]); });
    Character& c = object.root();
    c.healthpoint = data.healthpoint;
    c.manapoint = data.manapoint;
    c.speed = data.speed;
    c.pos = {data.pos.x, data.pos.y, data.pos.z};
    need(sum_of(object) == bench::sum_of(data), "the character after its edits");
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
}
