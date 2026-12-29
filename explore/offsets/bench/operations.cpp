// The cells of bench/core/operations.cpp.
#include "characters.hpp"

#include <numeric>
#include <random>

namespace proto {
struct Unit {
    std::uint32_t id;
    std::int32_t hp;
    off::Text name;
};
struct Squad {
    std::uint32_t id;
    off::List<std::uint32_t> members;
    off::List<Unit> units;
};
struct Army {
    std::uint64_t id;
    off::Text lead;
    off::List<Unit> units;
    off::List<std::uint32_t> log;
    off::Map<std::uint32_t, std::int32_t> numbers;
    off::Map<std::uint32_t, Unit> bag;
    off::Map<off::Text, std::int32_t> texts;
    off::List<Squad> squads;
    off::Text text;
};
struct Roster {
    std::uint32_t id;
    off::Map<std::uint32_t, Unit> units;
};
}  // namespace proto
OFF_RECORD(proto::Unit, id, hp, name)
OFF_RECORD(proto::Squad, id, members, units)
OFF_RECORD(proto::Army, id, lead, units, log, numbers, bag, texts, squads, text)
OFF_RECORD(proto::Roster, id, units)

namespace {

using bench::cell;
using bench::keep;
using bench::need;
using namespace proto;
using Big = off::Message<Army>;
using Units = off::Message<Roster>;

constexpr const char* NAME = "a name of some length";
constexpr std::array<const char*, 2> NAMES{"the name of a unit in the first form", "the name of a unit in another form!"};
std::uint64_t gSum = 0;
constexpr std::uint32_t scattered(std::uint32_t i) { return i * 2654435761u; }

void fill(Big& m) {
    for (std::uint32_t i = 0; i != 100; ++i) {
        for (Unit* unit : {&m[m->units].emplace_back(), &m[m->bag][scattered(i)]}) {
            unit->id = i;
            unit->hp = 100;
            m[unit->name] = i % 2 == 0 ? NAME : "Archer";
        }
        m[m->texts]["player_" + std::to_string(scattered(i))] = 1;
    }
    m[m->log].resize(1000);
    std::iota(m[m->log].begin(), m[m->log].end(), 0u);
    for (std::uint32_t i = 0; i != 1000; ++i) {
        m[m->numbers][scattered(i)] = 1;
    }
    for (std::uint32_t i = 0; i != 20; ++i) {
        Squad& squad = m[m->squads].emplace_back();
        squad.id = i;
        m[squad.members].resize(8);
        for (std::uint32_t k = 0; k != 4; ++k) {
            Unit& unit = m[squad.units].emplace_back();
            unit.id = k;
            m[unit.name] = "Archer";
        }
    }
    m[m->text] = NAMES[0];
}

template <class M, class F>
void edit(M& object, const std::string& name, F change) {
    cell(name, [&](std::size_t i) {
        change(object, static_cast<std::uint32_t>(i));
        keep(&object);
    });
}
template <class M, class F>
void read(const M& object, const std::string& name, F look) {
    cell(name, [&](std::size_t i) { gSum += look(object, static_cast<std::uint32_t>(i)); });
    keep(&gSum);
}

template <class M, class Map>
void exchange_all(M& m, Map& map) {
    std::vector<std::uint32_t> keys;
    for (auto [key, unit] : m[map]) {
        keys.push_back(key);
    }
    std::shuffle(keys.begin(), keys.end(), std::mt19937(1));
    for (const std::uint32_t key : keys) {
        const Unit& old = *m[map].find(key);
        const std::uint32_t id = old.id;
        const std::string name(m[old.name]);
        m[map].erase(key);
        Unit& unit = m[map][key];
        unit.id = id;
        unit.hp = 100;
        m[unit.name] = name;
    }
}

void vectors(Big& object) {
    edit(object, "vector.set", [](Big& m, std::uint32_t i) { m[m->log][i % 1000] = i; });
    edit(object, "vector.insert_number", [](Big& m, std::uint32_t i) {
        m[m->log].insert(m[m->log].begin() + 500, std::uint32_t{i});
        m[m->log].pop_back();
    });
    edit(object, "vector.erase_number", [](Big& m, std::uint32_t i) {
        m[m->log].erase(m[m->log].begin() + 500);
        m[m->log].push_back(i);
    });
    edit(object, "vector.erase_record", [](Big& m, std::uint32_t i) {
        m[m->units].erase(m[m->units].begin() + 50);
        Unit& unit = m[m->units].emplace_back();
        unit.id = i;
        m[unit.name] = NAME;
    });
    edit(object, "vector.erase_if", [](Big& m, std::uint32_t) {
        m[m->log].erase_if([](std::uint32_t n) { return n % 4 == 0; });
        m[m->log].resize(1000);
    });
    const std::vector<std::uint32_t> numbers(1000, 7);
    edit(object, "vector.assign", [&](Big& m, std::uint32_t) { m[m->log].assign(numbers); });
    edit(object, "vector.append", [&](Big& m, std::uint32_t) {
        m[m->log].resize(500);
        m[m->log].append(std::span(numbers).first(500));
    });
    edit(object, "vector.resize", [](Big& m, std::uint32_t i) { m[m->log].resize(500 + i % 2 * 500); });
    edit(object, "vector.refill", [](Big& m, std::uint32_t) {
        m[m->log].clear();
        for (std::uint32_t n = 0; n != 1000; ++n) {
            m[m->log].push_back(n);
        }
    });
    edit(object, "vector.refill_records", [](Big& m, std::uint32_t) {
        m[m->units].clear();
        for (std::uint32_t n = 0; n != 100; ++n) {
            Unit& unit = m[m->units].emplace_back();
            unit.id = n;
            unit.hp = 100;
            m[unit.name] = n % 2 == 0 ? NAME : "Archer";
        }
    });
}

void maps(Big& object) {
    edit(object, "map.erase_add", [](Big& m, std::uint32_t i) {
        m[m->numbers].erase(scattered(i % 1000));
        m[m->numbers][scattered(i % 1000)] = 1;
    });
    edit(object, "map.erase_add_record", [](Big& m, std::uint32_t i) {
        m[m->bag].erase(scattered(i % 100));
        Unit& unit = m[m->bag][scattered(i % 100)];
        unit.id = i;
        m[unit.name] = NAME;
    });
    edit(object, "map.change_record", [](Big& m, std::uint32_t i) { m[m->bag].find(scattered(i % 100))->hp -= 1; });
    read(object, "map.contains", [](const Big& m, std::uint32_t i) {
        return std::uint64_t{m[m->numbers].contains(scattered(i * 7919u % 2000))};
    });
    read(object, "map.walk", [](const Big& m, std::uint32_t) {
        std::uint64_t sum = 0;
        for (const auto [key, value] : m[m->numbers]) {
            sum += key ^ static_cast<std::uint32_t>(value);
        }
        return sum;
    });
    if (bench::measures({"map.walk_records"})) {
        exchange_all(object, object->bag);
    }
    read(object, "map.walk_records", [](const Big& m, std::uint32_t) {
        std::uint64_t sum = 0;
        for (const auto [key, unit] : m[m->bag]) {
            sum += key + static_cast<std::uint32_t>(unit.hp) + m[unit.name].size();
        }
        return sum;
    });
    read(object, "map.walk_texts", [](const Big& m, std::uint32_t) {
        std::uint64_t sum = 0;
        for (const auto [key, value] : m[m->texts]) {
            sum += static_cast<unsigned char>(key.back()) + static_cast<std::uint32_t>(value);
        }
        return sum;
    });
}

[[gnu::always_inline]] inline std::uint64_t walk_units_here(const Units& m) {
    std::uint64_t sum = 0;
    for (const auto [key, unit] : m[m->units]) {
        sum += key + static_cast<std::uint32_t>(unit.hp) + m[unit.name].size();
    }
    return sum;
}
#define WALK_AT(place) gnu::noinline, gnu::hot, gnu::patchable_function_entry(place, place)
[[WALK_AT(0)]] std::uint64_t walk_units_0(const Units& r) { return walk_units_here(r); }
[[WALK_AT(16)]] std::uint64_t walk_units_16(const Units& r) { return walk_units_here(r); }
[[WALK_AT(32)]] std::uint64_t walk_units_32(const Units& r) { return walk_units_here(r); }
[[WALK_AT(48)]] std::uint64_t walk_units_48(const Units& r) { return walk_units_here(r); }

void rosters(std::uint32_t count) {
    const std::string size = "_" + std::to_string(count);
    std::vector<std::uint32_t> keys(count);
    for (std::uint32_t i = 0; i != count; ++i) {
        keys[i] = scattered(i);
    }
    const auto fill = [&](Units& m) {
        for (std::uint32_t i = 0; i != count; ++i) {
            Unit& unit = m[m->units][keys[i]];
            unit.id = i;
            unit.hp = 100;
            m[unit.name] = NAME;
        }
        static_cast<void>(m.bytes());
    };
    const auto any = [count](std::uint32_t i) {
        i *= 2654435761u;
        i = (i ^ i >> 15) * 2246822519u;
        return scattered((i ^ i >> 13) % count);
    };
    const auto find = [&](const Units& m, std::uint32_t i) { return static_cast<std::uint64_t>(m[m->units].find(any(i))->hp); };
    const auto walk = [](const Units& r, std::uint32_t i) {
        switch (i % 4) {
        case 0: return walk_units_0(r);
        case 1: return walk_units_16(r);
        case 2: return walk_units_32(r);
        default: return walk_units_48(r);
        }
    };
    Units changed;
    fill(changed);
    if (bench::measures({"records.find" + size, "records.walk" + size, "records.change" + size, "records.erase_add" + size})) {
        exchange_all(changed, changed->units);
    }
    read(changed, "records.find" + size, find);
    read(changed, "records.walk" + size, walk);
    edit(changed, "records.change" + size, [&](Units& m, std::uint32_t i) { m[m->units].find(any(i))->hp -= 1; });
    edit(changed, "records.erase_add" + size, [&](Units& m, std::uint32_t i) {
        m[m->units].erase(any(i));
        Unit& unit = m[m->units][any(i)];
        unit.id = i;
        m[unit.name] = NAME;
    });
    std::sort(keys.begin(), keys.end());
    Units ordered;
    fill(ordered);
    read(ordered, "records.find_ordered" + size, find);
    read(ordered, "records.walk_ordered" + size, walk);
    keep(&gSum);
}

void strings(Big& object) {
    edit(object, "string.assign", [](Big& m, std::uint32_t i) { m[m->text] = NAMES[i % 2]; });
    edit(object, "string.assign_short", [](Big& m, std::uint32_t i) {
        m[m[m->units][i % 50 * 2 + 1].name] = i & 64 ? "Rider" : "Archer";
    });
    edit(object, "string.append", [](Big& m, std::uint32_t i) {
        if (i % 64 == 0) {
            m[m->text] = NAMES[0];
        }
        m[m->text].append("and more");
    });
    read(object, "string.compare", [](const Big& m, std::uint32_t i) {
        return std::uint64_t{m[m[m->units][i % 50 * 2].name] == NAME};
    });
}

void whole_messages(Big& object) {
    read(object, "nested.walk", [](const Big& m, std::uint32_t) {
        std::uint64_t sum = 0;
        for (const Squad& squad : m[m->squads]) {
            for (const std::uint32_t member : m[squad.members]) {
                sum += member;
            }
            for (const Unit& unit : m[squad.units]) {
                sum += static_cast<std::uint32_t>(unit.hp) + unit.id;
            }
        }
        return sum;
    });
    edit(object, "nested.change", [](Big& m, std::uint32_t i) { m[m[m->squads][i % 20].units][i % 4].hp += 1; });
    edit(object, "nested.refill", [](Big& m, std::uint32_t) {
        m[m->squads].clear();
        for (std::uint32_t i = 0; i != 20; ++i) {
            Squad& squad = m[m->squads].emplace_back();
            squad.id = i;
            m[squad.members].resize(8);
            for (std::uint32_t k = 0; k != 4; ++k) {
                Unit& unit = m[squad.units].emplace_back();
                unit.id = k;
                m[unit.name] = "Archer";
            }
        }
    });
    Big again;
    cell("buffer.clear_fill", [&](std::size_t) {
        again.clear();
        fill(again);
        static_cast<void>(again.bytes());
        keep(&again);
    });
    std::string image, packed;
    send(object, image);
    object.pack(packed);
    bench::size("army.image", image.size());
    bench::size("army.packed", packed.size());
    cell("message.view", [&](std::size_t) {
        const auto v = off::View<Army>::open<off::From::our_servers>(image);
        need(bool(v), "view");
        gSum += v->id + v[v->units][3].id;
    });
    cell("message.view_checked", [&](std::size_t) {
        const auto v = off::View<Army>::open<off::From::anyone>(packed);
        need(bool(v), "view");
        gSum += v->id + v[v->units][3].id;
    });
    Big other;
    cell("message.load_checked", [&](std::size_t) {
        need(receive_checked(other, packed), "load");
        keep(&other);
    });
    keep(&gSum);
}

}  // namespace

void cells() {
    for (void (*group)(Big&) : {&vectors, &maps, &strings, &whole_messages}) {
        Big object;
        if (group != &whole_messages) {
            object[object->lead] = std::string(bench::distance(8), 'x');
        }
        fill(object);
        static_cast<void>(object.bytes());
        group(object);
    }
    for (const std::uint32_t count : {20u, 100u, 1000u, 10000u}) {
        rosters(count);
    }
}
