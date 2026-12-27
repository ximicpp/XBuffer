// Where the time of a character's way through a server goes: receive, change, send. The steps of rich.hop in bench/core, one
// more in each cell; the same with characters that are in no cache; and changes to a character of a server that holds many.
#include "frame.hpp"

#include "characters.hpp"

#include <cstring>
#include <random>

namespace {

using bench::cell;
using bench::keep;
using bench::need;
using bench::Object;
using Character = model::RichCharacter;

constexpr std::size_t DATA = 16;          // different characters
constexpr std::size_t MANY = 2048;        // that a server holds: far more than its second cache
constexpr std::size_t ROOM = 256 * 1024;

constexpr const char* TITLES[] = {"Title_RaidVictor_Season07", "Title_MythicSlayer_Tier09", "Title_ArenaChampion_Rank1",
                                  "Title_WorldBreaker_Epoch4"};
constexpr const char* ITEMS[] = {"Item_Mythic_Blade_Drop099", "Item_Arcane_Relic_Drop104", "Item_Dragon_Scale_Drop211",
                                 "Item_Astral_Crown_Drop308"};

std::uint64_t dropped_key(std::size_t step) { return 0x8000000000000000ull + (step & 1023); }

void drop_item(Character& c, std::uint64_t key, std::size_t step) {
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

enum Step { copy_in, scope, numbers, texts, path, item_in, item_out, copy_out };
constexpr const char* STEP_NAMES[] = {"copy_in", "scope", "numbers", "texts", "path", "item_in", "item_out", "copy_out"};

template <int LAST>
void change(Character& c, std::size_t step, std::uint64_t gone) {
    if constexpr (LAST >= numbers) {
        c.level += 1;
        c.health -= 12.5f;
        c.mana -= 8.0f;
        c.position.x += 1.5f;
        c.position.y -= 0.75f;
        c.quests.begin()->second.objectives[0].current += 1;
        model::RichEquip& equip = c.equips[0];
        equip.level += 1;
        equip.attributes[0] += 5.0f;
        equip.gems[0].tier += 1;
    }
    if constexpr (LAST >= texts) {
        c.title = TITLES[step & 3];
        c.quests.begin()->second.objectives[0].text = TITLES[(step + 1) & 3];
    }
    if constexpr (LAST >= path) {
        c.path.emplace_back();
        c.path.back() = {c.position.x, c.position.y, c.position.z};
    }
    if constexpr (LAST >= item_in) {
        drop_item(c, dropped_key(step), step);
    }
    if constexpr (LAST >= item_out) {
        c.items.erase(gone);
    }
}

// Characters that have come through eight servers, as in rich.hop.
struct Images {
    std::vector<plain::RichCharacter> data;
    std::vector<std::string> bytes;

    Images() : bytes(DATA) {
        Object<Character> held(ROOM);
        for (std::uint64_t seed = 0; seed != DATA; ++seed) {
            data.push_back(bench::RichGenerator(9000 + seed).make());
            held.clear();
            held.edit([&](Character& c) { bench::fill(c, data[seed], true); });
            held.pack(bytes[seed]);
            std::uint64_t gone = data[seed].items[0].first;
            for (std::size_t round = 0; round != 8; ++round) {
                need(held.load(bytes[seed]), "load");
                held.edit([&](Character& c) {
                    change<item_in>(c, round, 0);
                    c.items.erase(gone);
                    c.items[dropped_key(0) - 1 - round] = c.items[dropped_key(round)];
                    c.items.erase(dropped_key(round));
                });
                held.send(bytes[seed]);
                gone = dropped_key(0) - 1 - round;
            }
        }
    }
};

struct Turns {
    std::vector<std::uint32_t> order;
    explicit Turns(std::size_t count) : order(4 * count) {
        std::mt19937 random(5);
        for (std::uint32_t& i : order) {
            i = random() % static_cast<std::uint32_t>(count);
        }
    }
    std::size_t operator()(std::size_t i) const { return order[i % order.size()]; }
};

template <int LAST>
void step_cell(const Images& images, const std::string& prefix, const std::vector<std::string>& messages, const Turns& turn) {
    Object<Character> held(ROOM);
    std::string out;
    cell(prefix + STEP_NAMES[LAST], [&](std::size_t i) {
        const std::size_t k = turn(i);
        need(held.load(messages[k]), "load");
        if constexpr (LAST >= scope) {
            held.edit([&](Character& c) { change<LAST>(c, i, images.data[k % DATA].items[1].first); });
        }
        if constexpr (LAST >= copy_out) {
            held.send(out);
            keep(out.data());
        }
        keep(&held);
    });
}

void warm(const Images& images) {
    const Turns turn(DATA);
    step_cell<copy_in>(images, "warm.", images.bytes, turn);
    step_cell<scope>(images, "warm.", images.bytes, turn);
    step_cell<numbers>(images, "warm.", images.bytes, turn);
    step_cell<texts>(images, "warm.", images.bytes, turn);
    step_cell<path>(images, "warm.", images.bytes, turn);
    step_cell<item_in>(images, "warm.", images.bytes, turn);
    step_cell<item_out>(images, "warm.", images.bytes, turn);
    step_cell<copy_out>(images, "warm.", images.bytes, turn);
    // The bytes only: in and out again, and what no library can avoid.
    std::vector<char> held(ROOM);
    std::string out;
    cell("warm.bytes", [&](std::size_t i) {
        const std::string& message = images.bytes[turn(i)];
        std::memcpy(held.data(), message.data(), message.size());
        keep(held.data());
        out.assign(held.data(), message.size());
        keep(out.data());
    });
}

void cold(const Images& images) {
    std::vector<std::string> messages;
    for (std::size_t i = 0; i != MANY; ++i) {
        messages.push_back(images.bytes[i % DATA]);
    }
    const Turns turn(MANY);
    step_cell<copy_in>(images, "cold.", messages, turn);
    step_cell<item_out>(images, "cold.", messages, turn);
    step_cell<copy_out>(images, "cold.", messages, turn);
}

// The map of stable_map.hpp has the values alone.
model::RichItem& item_of(auto& found) {
    if constexpr (requires { found.second; }) {
        return found.second;
    } else {
        return found;
    }
}

// A server that holds many characters and changes a little in one of them.
void server(const Images& images) {
    std::vector<Object<Character>> objects;
    objects.reserve(MANY);
    for (std::size_t i = 0; i != MANY; ++i) {
        need(objects.emplace_back().load(images.bytes[i % DATA]), "load");
    }
    const auto exchange = [&](std::size_t k, std::size_t i) {
        objects[k].edit([&](Character& c) {
            drop_item(c, dropped_key(i), i);
            c.items.erase(dropped_key(i));
        });
    };
    for (std::size_t i = 0; i != 2 * MANY; ++i) {
        exchange(i % MANY, i);   // the first one can need more room, which stays
    }
    for (std::size_t k = 0; k != MANY; ++k) {   // after some time the records of a map are in no order
        objects[k].edit([&](Character& c) {
            for (std::size_t i = 1; i != 9; ++i) {
                const std::uint64_t key = images.data[k % DATA].items[i * 5 % 9 + 1].first;
                c.items.erase(key);
                drop_item(c, key, i);
            }
        });
    }
    const Turns turn(MANY);
    cell("server.numbers", [&](std::size_t i) {
        objects[turn(i)].edit([&](Character& c) {
            c.level += 1;
            c.position.x += 1.5f;
        });
    });
    cell("server.find_item", [&](std::size_t i) {
        const std::size_t k = turn(i);
        objects[k].edit([&](Character& c) {
            item_of(*c.items.find(images.data[k % DATA].items[1 + i % 8].first)).number += 1;
        });
    });
    cell("server.exchange_item", [&](std::size_t i) { exchange(turn(i), i); });
    std::uint64_t sum = 0;
    cell("server.walk_items", [&](std::size_t i) {
        sum += objects[turn(i)].read([](const Character& c) {
            std::uint64_t count = 0;
            for (const auto& [key, item] : c.items) {
                count += item.number ^ key;
            }
            return count;
        });
    });
    keep(&sum);
}

}  // namespace

void cells() {
    const Images images;
    std::size_t bytes = 0;
    for (const std::string& image : images.bytes) {
        bytes += image.size();
    }
    bench::size("hop.image", bytes / DATA);
    if (bench::gMode == bench::Mode::list || bench::gCell.starts_with("warm.")) {
        warm(images);
    }
    if (bench::gMode == bench::Mode::list || bench::gCell.starts_with("cold.")) {
        cold(images);
    }
    if (bench::gMode == bench::Mode::list || bench::gCell.starts_with("server.")) {
        server(images);
    }
}
