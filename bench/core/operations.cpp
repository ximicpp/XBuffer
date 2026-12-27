// The operations of the containers one by one, in a message that a program keeps and changes: the time of one edit() with
// the operations that the name says, or of one read(). Every cell leaves the sizes as they were.
#include "frame.hpp"

#include <algorithm>
#include <array>
#include <numeric>

namespace model {
struct Unit {
    std::uint32_t id;
    std::int32_t hp;
    xbuffer::XString name;
};
struct Squad {
    std::uint32_t id;
    xbuffer::XVector<std::uint32_t> members;
    xbuffer::XVector<Unit> units;
};
struct Army {
    std::uint64_t id;
    xbuffer::XString lead;                         // moves the rest: a buffer of 2.x begins with a page
    xbuffer::XVector<Unit> units;                  // 100
    xbuffer::XVector<std::uint32_t> log;           // 1,000
    xbuffer::XMap<std::uint32_t, std::int32_t> numbers;  // 1,000
    xbuffer::XMap<std::uint32_t, Unit> bag;        // 100
    xbuffer::XMap<xbuffer::XString, std::int32_t> texts;  // 100
    xbuffer::XVector<Squad> squads;                // 20 with 8 members and 4 units
    xbuffer::XString text;
    std::uint32_t reserved;  // no padding, as marked types need it
};
}  // namespace model

XBUFFER_RECORD(model::Unit, id, hp, name)
XBUFFER_RECORD(model::Squad, id, members, units)
XBUFFER_RECORD(model::Army, id, lead, units, log, numbers, bag, texts, squads, text, reserved)
#if BENCH_MARKED
BENCH_CLIENT_MESSAGE(model::Army, "bench.Army")
#else
BENCH_MESSAGE(model::Army, "bench.Army")
#endif

namespace {

using bench::cell;
using bench::keep;
using bench::need;
using bench::Object;
using model::Army;
using model::Unit;

constexpr const char* NAME = "a name of some length";
constexpr std::array<const char*, 2> NAMES{"the name of a unit in the first form", "the name of a unit in another form!"};

std::uint64_t gSum = 0;  // what the reads add up to

constexpr std::uint32_t scattered(std::uint32_t i) { return i * 2654435761u; }

void fill(Army& a) {
    for (std::uint32_t i = 0; i != 100; ++i) {
        for (Unit* unit : {&a.units.emplace_back(), &a.bag[scattered(i)]}) {
            unit->id = i;
            unit->hp = 100;
            unit->name = i % 2 == 0 ? NAME : "Archer";
        }
        a.texts["player_" + std::to_string(scattered(i))] = 1;
    }
    a.log.resize(1000);
    std::iota(a.log.begin(), a.log.end(), 0u);
    for (std::uint32_t i = 0; i != 1000; ++i) {
        a.numbers[scattered(i)] = 1;
    }
    for (std::uint32_t i = 0; i != 20; ++i) {
        model::Squad& squad = a.squads.emplace_back();
        squad.id = i;
        squad.members.resize(8);
        for (std::uint32_t k = 0; k != 4; ++k) {
            Unit& unit = squad.units.emplace_back();
            unit.id = k;
            unit.name = "Archer";
        }
    }
    a.text = NAMES[0];
}

// One edit() per run.
template <class F>
void edit(Object<Army>& object, const char* name, F change) {
    cell(name, [&](std::size_t i) {
        object.edit([&](Army& a) { change(a, static_cast<std::uint32_t>(i)); });
        keep(&object);
    });
}
// One read() per run, for a number.
template <class F>
void read(const Object<Army>& object, const char* name, F look) {
    cell(name, [&](std::size_t i) {
        gSum += object.read([&](const Army& a) { return look(a, static_cast<std::uint32_t>(i)); });
    });
    keep(&gSum);
}

void vectors(Object<Army>& object) {
    edit(object, "vector.set", [](Army& a, std::uint32_t i) { a.log[i % 1000] = i; });
    edit(object, "vector.insert_number", [](Army& a, std::uint32_t i) {
        a.log.insert(a.log.begin() + 500, i);
        a.log.pop_back();
    });
    edit(object, "vector.erase_number", [](Army& a, std::uint32_t i) {
        a.log.erase(a.log.begin() + 500);
        a.log.push_back(i);
    });
    edit(object, "vector.erase_record", [](Army& a, std::uint32_t i) {
        a.units.erase(a.units.begin() + 50);
        Unit& unit = a.units.emplace_back();
        unit.id = i;
        unit.name = NAME;
    });
    edit(object, "vector.erase_if", [](Army& a, std::uint32_t) {
        using xbuffer::erase_if;
        erase_if(a.log, [](std::uint32_t n) { return n % 4 == 0; });
        a.log.resize(1000);
    });
    const std::vector<std::uint32_t> numbers(1000, 7);
    edit(object, "vector.assign", [&](Army& a, std::uint32_t) { a.log.assign(numbers); });
    edit(object, "vector.append", [&](Army& a, std::uint32_t) {
        a.log.resize(500);
        bench::append(a.log, std::span(numbers).first(500));
    });
    edit(object, "vector.resize", [](Army& a, std::uint32_t i) { a.log.resize(500 + i % 2 * 500); });
    edit(object, "vector.refill", [](Army& a, std::uint32_t) {
        a.log.clear();
        for (std::uint32_t n = 0; n != 1000; ++n) {
            a.log.push_back(n);
        }
    });
    edit(object, "vector.refill_records", [](Army& a, std::uint32_t) {
        a.units.clear();
        for (std::uint32_t n = 0; n != 100; ++n) {
            Unit& unit = a.units.emplace_back();
            unit.id = n;
            unit.hp = 100;
            unit.name = n % 2 == 0 ? NAME : "Archer";
        }
    });
}

void maps(Object<Army>& object) {
    edit(object, "map.erase_add", [](Army& a, std::uint32_t i) {
        a.numbers.erase(scattered(i % 1000));
        a.numbers[scattered(i % 1000)] = 1;
    });
    edit(object, "map.erase_add_record", [](Army& a, std::uint32_t i) {
        a.bag.erase(scattered(i % 100));
        Unit& unit = a.bag[scattered(i % 100)];
        unit.id = i;
        unit.name = NAME;
    });
    edit(object, "map.change_record", [](Army& a, std::uint32_t i) { a.bag.find(scattered(i % 100))->second.hp -= 1; });
    // Half of the keys are there, in no order: a search whose branches can be guessed tells nothing.
    read(object, "map.contains", [](const Army& a, std::uint32_t i) {
        return std::uint64_t{a.numbers.contains(scattered(i * 7919u % 2000))};
    });
    read(object, "map.walk", [](const Army& a, std::uint32_t) {
        std::uint64_t sum = 0;
        for (const auto& [key, value] : a.numbers) {
            sum += key ^ static_cast<std::uint32_t>(value);
        }
        return sum;
    });
    read(object, "map.walk_records", [](const Army& a, std::uint32_t) {
        std::uint64_t sum = 0;
        for (const auto& [key, unit] : a.bag) {
            sum += key + static_cast<std::uint32_t>(unit.hp) + unit.name.size();
        }
        return sum;
    });
    read(object, "map.walk_texts", [](const Army& a, std::uint32_t) {
        std::uint64_t sum = 0;
        for (const auto& [key, value] : a.texts) {
            sum += static_cast<unsigned char>(std::string_view(key).back()) + static_cast<std::uint32_t>(value);
        }
        return sum;
    });
}

void strings(Object<Army>& object) {
    edit(object, "string.assign", [](Army& a, std::uint32_t i) { a.text = NAMES[i % 2]; });
    edit(object, "string.assign_short", [](Army& a, std::uint32_t i) {
        a.units[i % 50 * 2 + 1].name = i & 64 ? "Rider" : "Archer";
    });
    edit(object, "string.append", [](Army& a, std::uint32_t i) {
        if (i % 64 == 0) {
            a.text = NAMES[0];
        }
        a.text.append("and more");
    });
    read(object, "string.compare", [](const Army& a, std::uint32_t i) {
        return std::uint64_t{std::string_view(a.units[i % 50 * 2].name) == NAME};
    });
}

void whole_messages(Object<Army>& object) {
    read(object, "nested.walk", [](const Army& a, std::uint32_t) {
        std::uint64_t sum = 0;
        for (const model::Squad& squad : a.squads) {
            for (const std::uint32_t member : squad.members) {
                sum += member;
            }
            for (const Unit& unit : squad.units) {
                sum += static_cast<std::uint32_t>(unit.hp) + unit.id;
            }
        }
        return sum;
    });
    edit(object, "nested.change", [](Army& a, std::uint32_t i) { a.squads[i % 20].units[i % 4].hp += 1; });
    edit(object, "nested.refill", [](Army& a, std::uint32_t) {
        a.squads.clear();
        for (std::uint32_t i = 0; i != 20; ++i) {
            model::Squad& squad = a.squads.emplace_back();
            squad.id = i;
            squad.members.resize(8);
            for (std::uint32_t k = 0; k != 4; ++k) {
                Unit& unit = squad.units.emplace_back();
                unit.id = k;
                unit.name = "Archer";
            }
        }
    });
    Object<Army> other;
    cell("buffer.copy", [&](std::size_t) {
        other.copy_from(object);
        keep(&other);
    });
    Object<Army> again;
    cell("buffer.clear_fill", [&](std::size_t) {
        again.clear();
        again.edit([](Army& a) { fill(a); });
        keep(&again);
    });
    std::string image, packed;
    object.send(image);
    object.pack(packed);
    bench::size("army.image", image.size());
    bench::size("army.packed", packed.size());
    cell("message.view", [&](std::size_t) {
        gSum += bench::view_image<Army>(image, [](const Army& a) { return a.id + a.units[3].id; });
    });
    cell("message.view_checked", [&](std::size_t) {
        gSum += bench::view_packed<Army>(packed, [](const Army& a) { return a.id + a.units[3].id; });
    });
    cell("message.load_checked", [&](std::size_t) {
        need(other.load_checked(packed), "load");
        keep(&other);
    });
    keep(&gSum);
}

}  // namespace

void cells() {
    for (void (*group)(Object<Army>&) : {&vectors, &maps, &strings, &whole_messages}) {
        Object<Army> object;
        object.edit([&](Army& a) {
            if (group != &whole_messages) {  // these are all of one size
                a.lead = std::string(bench::distance(8), 'x');
            }
            fill(a);
        });
        group(object);
    }
}
