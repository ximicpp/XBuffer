// The cells of bench/core/small.cpp. What is one edit() there is only the change here: a message with handles has no scope.
#include "characters.hpp"

#include <random>

namespace proto {
struct Unit {
    std::uint32_t id;
    std::int32_t hp;
    off::Text name;
};
struct World {
    std::uint64_t tick;
    off::List<Unit> units;
};
struct Numbers {
    std::uint64_t tick;
    off::List<std::uint32_t> list;
};
struct Table {
    std::uint64_t id;
    off::List<Unit> units;
    off::List<std::uint32_t> log;
    off::Map<std::uint32_t, std::int32_t> numbers;
    off::Map<off::Text, std::int32_t> texts;
};
struct Padded {
    std::uint64_t id;
    std::uint32_t number;
};
struct PaddedList {
    off::List<Padded> list;
};
}  // namespace proto
OFF_RECORD(proto::Unit, id, hp, name)
OFF_RECORD(proto::World, tick, units)
OFF_RECORD(proto::Numbers, tick, list)
OFF_RECORD(proto::Table, id, units, log, numbers, texts)
OFF_RECORD(proto::Padded, id, number)
OFF_RECORD(proto::PaddedList, list)

namespace {

using bench::cell;
using bench::keep;
using bench::need;
using namespace proto;

constexpr const char* NAME = "a name of some length";
std::uint64_t gSum = 0;

template <class M>
void add_unit(M& m, std::size_t id) {
    Unit& unit = m[m->units].emplace_back();
    unit.id = static_cast<std::uint32_t>(id);
    m[unit.name] = NAME;
}

template <class T>
off::Message<T> at_another_place() {
    bench::move_heap();
    off::Message<T> m;
    m.reserve(4096);
    return m;
}
template <class T>
struct Link {
    off::Message<T> sender = at_another_place<T>(), receiver = at_another_place<T>();
    std::string message;
};
template <class T>
class Links {
public:
    explicit Links(std::size_t bytes) {
        for (std::size_t i = 0; i != mLinks.size(); ++i) {
            mLinks[i].message = bench::message_at(bytes, i % 4 * 16);
        }
    }
    Link<T>& of_run(std::size_t i) { return mLinks[i / 1024 % mLinks.size()]; }
    auto begin() { return mLinks.begin(); }
    auto end() { return mLinks.end(); }

private:
    std::array<Link<T>, 8> mLinks;
};
template <class T>
void pack_cell(const char* name, Links<T>& links) {
    cell(name, [&](std::size_t i) {
        Link<T>& link = links.of_run(i);
        link.sender.pack(link.message);
        keep(link.message.data());
    });
}

void small() {
    off::Message<World> object;
    object.reserve(4096);
    for (std::uint32_t i = 0; i != 20; ++i) {
        Unit& unit = object[object->units].emplace_back();
        unit.id = i;
        unit.hp = 100;
        object[unit.name] = "Archer";
    }
    std::string message;
    send(object, message);
    bench::size("small.image", message.size());
    Links<World> links(1024);
    for (Link<World>& link : links) {
        need(receive(link.sender, message), "load");
    }
    cell("small.edit_scalar", [&](std::size_t i) {
        object->tick += i;
        keep(&object);
    });
    cell("small.edit_push_pop", [&](std::size_t i) {
        object[object->units].emplace_back().id = static_cast<std::uint32_t>(i);
        object[object->units].pop_back();
        keep(&object);
    });
    cell("small.rename_long", [&](std::size_t i) {
        object[object[object->units][i % 20].name] = i & 32 ? "A much longer name for this unit" : "Archer";
        keep(&object);
    });
    cell("small.send_recv", [&](std::size_t i) {
        Link<World>& link = links.of_run(i);
        send(link.sender, link.message);
        need(receive(link.receiver, link.message), "load");
        keep(&link);
    });
    pack_cell("small.pack", links);
    Links<Numbers> numbers(1024);
    for (Link<Numbers>& link : numbers) {
        for (std::uint32_t i = 0; i != 20; ++i) {
            link.sender[link.sender->list].push_back(i);
        }
    }
    pack_cell("numbers.pack", numbers);
    cell("small.create", [&](std::size_t i) {
        off::Message<World> fresh;
        fresh->tick = i;
        Unit& unit = fresh[fresh->units].emplace_back();
        unit.id = 1;
        fresh[unit.name] = "Archer";
        keep(&fresh);
    });
    cell("small.load_new", [&](std::size_t) {
        off::Message<World> fresh;
        need(receive(fresh, message), "load");
        keep(&fresh);
    });
    cell("small.grow_100k", 100000, [&](std::size_t) {
        off::Message<World> fresh;
        for (std::uint32_t i = 0; i != 100000; ++i) {
            fresh[fresh->units].emplace_back().id = i;
        }
        static_cast<void>(fresh.bytes());   // here the pieces are joined, there at the end of edit()
        keep(&fresh);
    });
}

[[gnu::noinline, gnu::hot]] std::uint64_t read_numbers(const off::Message<Table>& m) {
    std::uint64_t sum = 0;
    for (const Unit& unit : m[m->units]) {
        sum += static_cast<std::uint32_t>(unit.hp) + unit.id;
    }
    return sum;
}
[[gnu::noinline, gnu::hot]] std::uint64_t read_texts(const off::Message<Table>& m) {
    std::uint64_t sum = 0;
    for (const Unit& unit : m[m->units]) {
        const std::string_view name = m[unit.name];
        sum += name.size() + static_cast<unsigned char>(name.back());
    }
    return sum;
}

void lookups(std::size_t count) {
    const std::string suffix = "_" + std::to_string(count);
    std::mt19937_64 random(5);
    std::vector<std::uint32_t> keys(count);
    std::vector<std::string> texts(count);
    for (std::size_t i = 0; i != count; ++i) {
        keys[i] = static_cast<std::uint32_t>(random());
        texts[i] = "player_" + std::to_string(random());
    }
    off::Message<Table> object;
    object.reserve(256 * 1024);
    for (std::size_t i = 0; i != count; ++i) {
        object[object->numbers][keys[i]] = 1;
        object[object->texts][texts[i]] = 1;
        add_unit(object, i);
        if (i % 2 == 0) {
            object[object[object->units].back().name] = "short";
        }
    }
    static_cast<void>(object.bytes());
    std::vector<std::uint32_t> asked(4096);
    for (std::uint32_t& i : asked) {
        i = static_cast<std::uint32_t>(random() % count);
    }
    const off::Message<Table>& all = object;
    cell("keys.find" + suffix, [&](std::size_t i) { gSum += *all[all->numbers].find(keys[asked[i & 4095]]); });
    cell("keys.find_text" + suffix, [&](std::size_t i) { gSum += *all[all->texts].find(texts[asked[i & 4095]]); });
    cell("keys.add" + suffix, [&](std::size_t i) { object[object->numbers][keys[asked[i & 4095]]] += 1; });
    cell("read.numbers" + suffix, [&](std::size_t) { gSum += read_numbers(object); });
    cell("read.texts" + suffix, [&](std::size_t) { gSum += read_texts(object); });
    keep(&gSum);
}

template <class F>
void one_per_edit(const std::string& name, std::size_t count, F change) {
    cell(name, count, [&](std::size_t) {
        off::Message<Table> object;
        for (std::size_t i = 0; i != count; ++i) {
            change(object, i);
            keep(&object);
        }
        static_cast<void>(object.bytes());
        keep(&object);
    });
}

void padded() {
    off::Message<PaddedList> object;
    object.reserve(16 * 1024);
    object[object->list].reserve(512);
    for (std::uint32_t i = 0; i != 512; ++i) {
        object[object->list].push_back({i, i});
    }
    bench::Messages out(8256);
    object.pack(out.of_run(0));
    bench::size("padded.packed", out.of_run(0).size());
    cell("padded.pack", [&](std::size_t i) {
        std::string& message = out.of_run(i);
        object.pack(message);
        keep(message.data());
    });
}

}  // namespace

void cells() {
    small();
    for (const std::size_t count : {std::size_t{16}, std::size_t{64}, std::size_t{1024}}) {
        lookups(count);
    }
    const auto number = [](off::Message<Table>& m, std::size_t i) { m[m->log].push_back(static_cast<std::uint32_t>(i)); };
    const auto record = [](off::Message<Table>& m, std::size_t i) { add_unit(m, i); };
    one_per_edit("one.numbers_1k", 1000, number);
    one_per_edit("one.numbers_10k", 10000, number);
    one_per_edit("one.records_1k", 1000, record);
    one_per_edit("one.records_10k", 10000, record);
    one_per_edit("one.keys_1k", 1000, [](off::Message<Table>& m, std::size_t i) {
        m[m->numbers][static_cast<std::uint32_t>(i) * 2654435761u] = static_cast<std::int32_t>(i);
    });
    one_per_edit("one.up_down_1k", 20000, [](off::Message<Table>& m, std::size_t i) {
        if (i % 2000 < 1000) {
            add_unit(m, i);
        } else {
            m[m->units].pop_back();
        }
    });
    padded();
}
