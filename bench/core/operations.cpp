// The operations of the containers one by one, in a message that a program keeps and changes: the time of one edit() with
// the operations that the name says, or of one read(). Every cell leaves the sizes as they were.
#include "frame.hpp"

#include <algorithm>
#include <array>
#include <numeric>
#include <random>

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
};
struct Roster {
    std::uint32_t id;
    xbuffer::XMap<std::uint32_t, Unit> units;
};
}  // namespace model

XBUFFER_RECORD(model::Unit, id, hp, name)
XBUFFER_RECORD(model::Squad, id, members, units)
XBUFFER_RECORD(model::Army, id, lead, units, log, numbers, bag, texts, squads, text)
XBUFFER_RECORD(model::Roster, id, units)
#if BENCH_MARKED
BENCH_CLIENT_MESSAGE(model::Army, "bench.Army")
BENCH_CLIENT_MESSAGE(model::Roster, "bench.Roster")
#else
BENCH_MESSAGE(model::Army, "bench.Army")
BENCH_MESSAGE(model::Roster, "bench.Roster")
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

void fill(bench::Space& m, Army& a) {
    for (std::uint32_t i = 0; i != 100; ++i) {
        for (Unit* unit : {&m[a.units].emplace_back(), &m[a.bag][scattered(i)]}) {
            unit->id = i;
            unit->hp = 100;
            m[unit->name] = i % 2 == 0 ? NAME : "Archer";
        }
        m[a.texts]["player_" + std::to_string(scattered(i))] = 1;
    }
    m[a.log].resize(1000);
    std::iota(m[a.log].begin(), m[a.log].end(), 0u);
    for (std::uint32_t i = 0; i != 1000; ++i) {
        m[a.numbers][scattered(i)] = 1;
    }
    for (std::uint32_t i = 0; i != 20; ++i) {
        model::Squad& squad = m[a.squads].emplace_back();
        squad.id = i;
        m[squad.members].resize(8);
        for (std::uint32_t k = 0; k != 4; ++k) {
            Unit& unit = m[squad.units].emplace_back();
            unit.id = k;
            m[unit.name] = "Archer";
        }
    }
    m[a.text] = NAMES[0];
}

// One edit() per run.
template <class Message, class F>
void edit(Object<Message>& object, const std::string& name, F change) {
    cell(name, [&](std::size_t i) {
        object.edit([&](auto& m, Message& a) { change(m, a, static_cast<std::uint32_t>(i)); });
        keep(&object);
    });
}
// One read() per run, for a number.
template <class Message, class F>
void read(const Object<Message>& object, const std::string& name, F look) {
    cell(name, [&](std::size_t i) {
        gSum += object.read([&](const auto& m, const Message& a) { return look(m, a, static_cast<std::uint32_t>(i)); });
    });
    keep(&gSum);
}

// Every record of the map goes and comes again, in no order, as in the course of time in a server. After a single edit() on an
// empty buffer the records lie in the order of their keys, in whichever order they came.
template <class Message, class Map>
void exchange_all(Object<Message>& object, Map Message::*map) {
    std::vector<std::uint32_t> keys;
    object.read([&](const auto& m, const Message& r) {
        for (const auto& [key, unit] : m[r.*map]) {
            keys.push_back(key);
        }
        return 0;
    });
    std::shuffle(keys.begin(), keys.end(), std::mt19937(1));
    for (const std::uint32_t key : keys) {
        object.round([&](auto& m, Message& r) {
            const Unit& old = m[r.*map].find(key)->second;
            const std::uint32_t id = old.id;
            const std::string name{std::string_view(m[old.name])};
            m[r.*map].erase(key);
            Unit& unit = m[r.*map][key];
            unit.id = id;
            unit.hp = 100;
            m[unit.name] = name;
        });
    }
}

void vectors(Object<Army>& object) {
    edit(object, "vector.set", [](auto& m, Army& a, std::uint32_t i) { m[a.log][i % 1000] = i; });
    edit(object, "vector.insert_number", [](auto& m, Army& a, std::uint32_t i) {
        m[a.log].insert(m[a.log].begin() + 500, i);
        m[a.log].pop_back();
    });
    edit(object, "vector.erase_number", [](auto& m, Army& a, std::uint32_t i) {
        m[a.log].erase(m[a.log].begin() + 500);
        m[a.log].push_back(i);
    });
    edit(object, "vector.erase_record", [](auto& m, Army& a, std::uint32_t i) {
        m[a.units].erase(m[a.units].begin() + 50);
        Unit& unit = m[a.units].emplace_back();
        unit.id = i;
        m[unit.name] = NAME;
    });
    edit(object, "vector.erase_if", [](auto& m, Army& a, std::uint32_t) {
        using xbuffer::erase_if;
        erase_if(m[a.log], [](std::uint32_t n) { return n % 4 == 0; });
        m[a.log].resize(1000);
    });
    const std::vector<std::uint32_t> numbers(1000, 7);
    edit(object, "vector.assign", [&](auto& m, Army& a, std::uint32_t) { m[a.log].assign(numbers); });
    edit(object, "vector.append", [&](auto& m, Army& a, std::uint32_t) {
        m[a.log].resize(500);
        bench::append(m[a.log], std::span(numbers).first(500));
    });
    edit(object, "vector.resize", [](auto& m, Army& a, std::uint32_t i) { m[a.log].resize(500 + i % 2 * 500); });
    edit(object, "vector.refill", [](auto& m, Army& a, std::uint32_t) {
        m[a.log].clear();
        for (std::uint32_t n = 0; n != 1000; ++n) {
            m[a.log].push_back(n);
        }
    });
    edit(object, "vector.refill_records", [](auto& m, Army& a, std::uint32_t) {
        m[a.units].clear();
        for (std::uint32_t n = 0; n != 100; ++n) {
            Unit& unit = m[a.units].emplace_back();
            unit.id = n;
            unit.hp = 100;
            m[unit.name] = n % 2 == 0 ? NAME : "Archer";
        }
    });
}

void maps(Object<Army>& object) {
    edit(object, "map.erase_add", [](auto& m, Army& a, std::uint32_t i) {
        m[a.numbers].erase(scattered(i % 1000));
        m[a.numbers][scattered(i % 1000)] = 1;
    });
    edit(object, "map.erase_add_record", [](auto& m, Army& a, std::uint32_t i) {
        m[a.bag].erase(scattered(i % 100));
        Unit& unit = m[a.bag][scattered(i % 100)];
        unit.id = i;
        m[unit.name] = NAME;
    });
    edit(object, "map.change_record", [](auto& m, Army& a, std::uint32_t i) { m[a.bag].find(scattered(i % 100))->second.hp -= 1; });
    // Half of the keys are there, in no order: a search whose branches can be guessed tells nothing.
    read(object, "map.contains", [](const auto& m, const Army& a, std::uint32_t i) {
        return std::uint64_t{m[a.numbers].contains(scattered(i * 7919u % 2000))};
    });
    read(object, "map.walk", [](const auto& m, const Army& a, std::uint32_t) {
        std::uint64_t sum = 0;
        for (const auto& [key, value] : m[a.numbers]) {
            sum += key ^ static_cast<std::uint32_t>(value);
        }
        return sum;
    });
    if (bench::measures({"map.walk_records"})) {
        exchange_all(object, &Army::bag);
    }
    read(object, "map.walk_records", [](const auto& m, const Army& a, std::uint32_t) {
        std::uint64_t sum = 0;
        for (const auto& [key, unit] : m[a.bag]) {
            sum += key + static_cast<std::uint32_t>(unit.hp) + static_cast<std::uint32_t>(m[unit.name].size());
        }
        return sum;
    });
    read(object, "map.walk_texts", [](const auto& m, const Army& a, std::uint32_t) {
        std::uint64_t sum = 0;
        for (const auto& [key, value] : m[a.texts]) {
            sum += static_cast<unsigned char>(std::string_view(key).back()) + static_cast<std::uint32_t>(value);
        }
        return sum;
    });
}

// Maps of records with containers, small to large: as they are after changes in the middle, and `ordered`, as they arrive.
// The new library does not move such records, so that the first kind has them in no order.
// A function of its own: within the loop of a cell the compilers have too few registers left, for one library or the other.
// And four times, at different places within a cache line: two loops of the same instructions differ by up to 1.6 there.
[[gnu::always_inline]] inline std::uint64_t walk_units_here(bench::ConstSpace m, const model::Roster& r) {
    std::uint64_t sum = 0;
    for (const auto& [key, unit] : m[r.units]) {
        sum += key + static_cast<std::uint32_t>(unit.hp) + static_cast<std::uint32_t>(m[unit.name].size());
    }
    return sum;
}
#define WALK_AT(place) gnu::noinline, gnu::hot, gnu::patchable_function_entry(place, place)
[[WALK_AT(0)]] std::uint64_t walk_units_0(bench::ConstSpace m, const model::Roster& r) { return walk_units_here(m, r); }
[[WALK_AT(16)]] std::uint64_t walk_units_16(bench::ConstSpace m, const model::Roster& r) { return walk_units_here(m, r); }
[[WALK_AT(32)]] std::uint64_t walk_units_32(bench::ConstSpace m, const model::Roster& r) { return walk_units_here(m, r); }
[[WALK_AT(48)]] std::uint64_t walk_units_48(bench::ConstSpace m, const model::Roster& r) { return walk_units_here(m, r); }

void rosters(std::uint32_t count) {
    using model::Roster;
    const std::string size = "_" + std::to_string(count);
    std::vector<std::uint32_t> keys(count);
    for (std::uint32_t i = 0; i != count; ++i) {
        keys[i] = scattered(i);
    }
    const auto fill = [&](Object<Roster>& object) {
        object.round([&](auto& m, Roster& r) {
            for (std::uint32_t i = 0; i != count; ++i) {
                Unit& unit = m[r.units][keys[i]];
                unit.id = i;
                unit.hp = 100;
                m[unit.name] = NAME;  // for all: else a walk takes as long as the processor needs to guess which come next
            }
        });
    };
    // Without a pattern: the branches of a search among 20 keys that take turns are soon all guessed.
    const auto any = [count](std::uint32_t i) {
        i *= 2654435761u;
        i = (i ^ i >> 15) * 2246822519u;
        return scattered((i ^ i >> 13) % count);
    };
    const auto find = [&](const auto& m, const Roster& r, std::uint32_t i) {
        return static_cast<std::uint64_t>(m[r.units].find(any(i))->second.hp);
    };
    const auto walk = [](const auto& m, const Roster& r, std::uint32_t i) {
        switch (i % 4) {
        case 0: return walk_units_0(m, r);
        case 1: return walk_units_16(m, r);
        case 2: return walk_units_32(m, r);
        default: return walk_units_48(m, r);
        }
    };
    Object<Roster> changed;
    fill(changed);
    if (bench::measures({"records.find" + size, "records.walk" + size, "records.change" + size, "records.erase_add" + size})) {
        exchange_all(changed, &Roster::units);
    }
    read(changed, "records.find" + size, find);
    read(changed, "records.walk" + size, walk);
    edit(changed, "records.change" + size, [&](auto& m, Roster& r, std::uint32_t i) { m[r.units].find(any(i))->second.hp -= 1; });
    edit(changed, "records.erase_add" + size, [&](auto& m, Roster& r, std::uint32_t i) {
        m[r.units].erase(any(i));
        Unit& unit = m[r.units][any(i)];
        unit.id = i;
        m[unit.name] = NAME;
    });
    std::sort(keys.begin(), keys.end());
    Object<Roster> ordered;
    fill(ordered);
    read(ordered, "records.find_ordered" + size, find);
    read(ordered, "records.walk_ordered" + size, walk);
    keep(&gSum);
}

void strings(Object<Army>& object) {
    edit(object, "string.assign", [](auto& m, Army& a, std::uint32_t i) { m[a.text] = NAMES[i % 2]; });
    edit(object, "string.assign_short", [](auto& m, Army& a, std::uint32_t i) {
        m[m[a.units][i % 50 * 2 + 1].name] = i & 64 ? "Rider" : "Archer";
    });
    edit(object, "string.append", [](auto& m, Army& a, std::uint32_t i) {
        if (i % 64 == 0) {
            m[a.text] = NAMES[0];
        }
        m[a.text].append("and more");
    });
    read(object, "string.compare", [](const auto& m, const Army& a, std::uint32_t i) {
        return std::uint64_t{std::string_view(m[m[a.units][i % 50 * 2].name]) == NAME};
    });
}

void whole_messages(Object<Army>& object) {
    read(object, "nested.walk", [](const auto& m, const Army& a, std::uint32_t) {
        std::uint64_t sum = 0;
        for (const model::Squad& squad : m[a.squads]) {
            for (const std::uint32_t member : m[squad.members]) {
                sum += member;
            }
            for (const Unit& unit : m[squad.units]) {
                sum += static_cast<std::uint32_t>(unit.hp) + unit.id;
            }
        }
        return sum;
    });
    edit(object, "nested.change", [](auto& m, Army& a, std::uint32_t i) { m[m[a.squads][i % 20].units][i % 4].hp += 1; });
    edit(object, "nested.refill", [](auto& m, Army& a, std::uint32_t) {
        m[a.squads].clear();
        for (std::uint32_t i = 0; i != 20; ++i) {
            model::Squad& squad = m[a.squads].emplace_back();
            squad.id = i;
            m[squad.members].resize(8);
            for (std::uint32_t k = 0; k != 4; ++k) {
                Unit& unit = m[squad.units].emplace_back();
                unit.id = k;
                m[unit.name] = "Archer";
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
        again.round([](auto& m, Army& a) { fill(m, a); });
        keep(&again);
    });
    std::string image, packed;
    object.send(image);
    object.pack(packed);
    bench::size("army.image", image.size());
    bench::size("army.packed", packed.size());
    cell("message.view", [&](std::size_t) {
        gSum += bench::view_image<Army>(image, [](const auto& m, const Army& a) { return a.id + m[a.units][3].id; });
    });
    cell("message.view_checked", [&](std::size_t) {
        gSum += bench::view_packed<Army>(packed, [](const auto& m, const Army& a) { return a.id + m[a.units][3].id; });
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
        object.round([&](auto& m, Army& a) {
            if (group != &whole_messages) {  // these are all of one size
                m[a.lead] = std::string(bench::distance(8), 'x');
            }
            fill(m, a);
        });
        group(object);
    }
    for (const std::uint32_t count : {20u, 100u, 1000u, 10000u}) {
        rosters(count);
    }
}
