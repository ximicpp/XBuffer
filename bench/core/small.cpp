// Single operations: small messages, one change per edit(), lookups and reads.
#include "frame.hpp"

#include <array>
#include <random>

namespace model {
struct Unit {
    std::uint32_t id;
    std::int32_t hp;
    xbuffer::XString name;
};
struct World {
    std::uint64_t tick;
    xbuffer::XVector<Unit> units;
    std::uint32_t reserved;  // no padding, as marked types need it
};
struct Numbers {
    std::uint64_t tick;
    xbuffer::XVector<std::uint32_t> list;
    std::uint32_t reserved;
};
struct Table {
    std::uint64_t id;
    xbuffer::XVector<Unit> units;
    xbuffer::XVector<std::uint32_t> log;
    xbuffer::XMap<std::uint32_t, std::int32_t> numbers;
    xbuffer::XMap<xbuffer::XString, std::int32_t> texts;
};
struct Padded {
    std::uint64_t id;
    std::uint32_t number;  // and four bytes of padding
};
struct PaddedList {
    xbuffer::XVector<Padded> list;
};
}  // namespace model

XBUFFER_RECORD(model::Unit, id, hp, name)
XBUFFER_RECORD(model::World, tick, units, reserved)
XBUFFER_RECORD(model::Numbers, tick, list, reserved)
XBUFFER_RECORD(model::Table, id, units, log, numbers, texts)
XBUFFER_RECORD(model::Padded, id, number)
XBUFFER_RECORD(model::PaddedList, list)
#if BENCH_MARKED
BENCH_CLIENT_MESSAGE(model::World, "bench.World")
BENCH_CLIENT_MESSAGE(model::Numbers, "bench.Numbers")
BENCH_CLIENT_MESSAGE(model::Table, "bench.Table")
#else
BENCH_MESSAGE(model::World, "bench.World")
BENCH_MESSAGE(model::Numbers, "bench.Numbers")
BENCH_MESSAGE(model::Table, "bench.Table")
#endif
BENCH_MESSAGE(model::PaddedList, "bench.PaddedList")

namespace {

using bench::cell;
using bench::keep;
using bench::need;
using bench::Object;
using model::Table;
using model::World;

constexpr const char* NAME = "a name of some length";

std::uint64_t gSum = 0;  // what the reads add up to

void add_unit(bench::Space& m, xbuffer::XVector<model::Unit>& units, std::size_t id) {
    model::Unit& unit = m[units].emplace_back();
    unit.id = static_cast<std::uint32_t>(id);
    m[unit.name] = NAME;
}

template <class T>
Object<T> at_another_place() {
    bench::move_heap();
    return Object<T>(4096);
}

// Half of the time that a short message needs depends on where it, its copy and the received one lie in their cache lines.
// So a process has eight of each, and works on one for a while before it takes the next: buffers of 2.x begin with a page
// and would drive each other out of the first cache.
template <class T>
struct Link {
    Object<T> sender = at_another_place<T>(), receiver = at_another_place<T>();
    std::string message;
};
template <class T>
class Links {
public:
    // For messages of up to `bytes`.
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
    Object<World> object(4096);
    object.round([](auto& m, World& w) {
        for (std::uint32_t i = 0; i != 20; ++i) {
            model::Unit& unit = m[w.units].emplace_back();
            unit.id = i;
            unit.hp = 100;
            m[unit.name] = "Archer";
        }
    });
    std::string message;
    object.send(message);
    bench::size("small.image", message.size());
    Links<World> links(1024);
    for (Link<World>& link : links) {
        link.sender.copy_from(object);
    }
    cell("small.edit_scalar", [&](std::size_t i) {
        object.edit([&](auto&, World& w) { w.tick += i; });
        keep(&object);
    });
    cell("small.edit_push_pop", [&](std::size_t i) {
        object.edit([&](auto& m, World& w) {
            m[w.units].emplace_back().id = static_cast<std::uint32_t>(i);
            m[w.units].pop_back();
        });
        keep(&object);
    });
    cell("small.rename_long", [&](std::size_t i) {
        object.edit([&](auto& m, World& w) { m[m[w.units][i % 20].name] = i & 32 ? "A much longer name for this unit" : "Archer"; });
        keep(&object);
    });
    cell("small.send_recv", [&](std::size_t i) {
        Link<World>& link = links.of_run(i);
        link.sender.send(link.message);
        need(link.receiver.load(link.message), "load");
        keep(&link);
    });
    pack_cell("small.pack", links);
    // No strings: most of the time is what pack() needs for any message, however short.
    Links<model::Numbers> numbers(1024);
    for (Link<model::Numbers>& link : numbers) {
        link.sender.round([](auto& m, model::Numbers& n) {
            for (std::uint32_t i = 0; i != 20; ++i) {
                m[n.list].push_back(i);
            }
        });
    }
    pack_cell("numbers.pack", numbers);
    cell("small.create", [&](std::size_t i) {
        Object<World> fresh;
        fresh.round([&](auto& m, World& w) {
            w.tick = i;
            model::Unit& unit = m[w.units].emplace_back();
            unit.id = 1;
            m[unit.name] = "Archer";
        });
        keep(&fresh);
    });
    cell("small.load_new", [&](std::size_t) {
        Object<World> fresh;
        need(fresh.load(message), "load");
        keep(&fresh);
    });
    cell("small.grow_100k", 100000, [&](std::size_t) {
        Object<World> fresh;
        fresh.round([](auto& m, World& w) {
            for (std::uint32_t i = 0; i != 100000; ++i) {
                m[w.units].emplace_back().id = i;
            }
        });
        keep(&fresh);
    });
}

// Functions of their own: within the loop of a cell the compilers have too few registers left, for one library or the other.
[[gnu::noinline, gnu::hot]] std::uint64_t read_numbers(bench::ConstSpace m, const Table& t) {
    std::uint64_t sum = 0;
    for (const model::Unit& unit : m[t.units]) {
        sum += static_cast<std::uint32_t>(unit.hp) + unit.id;
    }
    return sum;
}
[[gnu::noinline, gnu::hot]] std::uint64_t read_texts(bench::ConstSpace m, const Table& t) {
    std::uint64_t sum = 0;
    for (const model::Unit& unit : m[t.units]) {
        const std::string_view name = m[unit.name];
        sum += name.size() + static_cast<unsigned char>(name.back());
    }
    return sum;
}

// Lookups by key and reads, in tables of 16, 64 and 1,024 entries.
void lookups(std::size_t count) {
    const std::string suffix = "_" + std::to_string(count);
    std::mt19937_64 random(5);
    std::vector<std::uint32_t> keys(count);
    std::vector<std::string> texts(count);
    for (std::size_t i = 0; i != count; ++i) {
        keys[i] = static_cast<std::uint32_t>(random());
        texts[i] = "player_" + std::to_string(random());
    }
    Object<Table> object(256 * 1024);
    object.round([&](auto& m, Table& t) {
        for (std::size_t i = 0; i != count; ++i) {
            m[t.numbers][keys[i]] = 1;
            m[t.texts][texts[i]] = 1;
            add_unit(m, t.units, i);
            if (i % 2 == 0) {
                m[m[t.units].back().name] = "short";
            }
        }
    });
    std::vector<std::uint32_t> asked(4096);
    for (std::uint32_t& i : asked) {
        i = static_cast<std::uint32_t>(random() % count);
    }
    cell("keys.find" + suffix, [&](std::size_t i) {
        gSum += object.read([&](const auto& m, const Table& t) { return m[t.numbers].find(keys[asked[i & 4095]])->second; });
    });
    cell("keys.find_text" + suffix, [&](std::size_t i) {
        gSum += object.read([&](const auto& m, const Table& t) { return m[t.texts].find(std::string_view(texts[asked[i & 4095]]))->second; });
    });
    cell("keys.add" + suffix, [&](std::size_t i) {
        object.edit([&](auto& m, Table& t) { m[t.numbers][keys[asked[i & 4095]]] += 1; });
    });
    cell("read.numbers" + suffix, [&](std::size_t) { gSum += object.read(read_numbers); });
    cell("read.texts" + suffix, [&](std::size_t) { gSum += object.read(read_texts); });
    keep(&gSum);
}

// `count` edits with one change each, starting with an empty buffer; the time is that of one edit.
template <class F>
void one_per_edit(const std::string& name, std::size_t count, F change) {
    cell(name, count, [&](std::size_t) {
        Object<Table> object;
        for (std::size_t i = 0; i != count; ++i) {
            object.edit([&](auto& m, Table& t) { change(m, t, i); });
        }
        object.round([](auto&, Table&) {});
        keep(&object);
    });
}

void padded() {
    Object<model::PaddedList> object(16 * 1024);
    object.round([](auto& m, model::PaddedList& p) {
        m[p.list].reserve(512);
        for (std::uint32_t i = 0; i != 512; ++i) {
            m[p.list].push_back({i, i});
        }
    });
    bench::Messages out(8256);  // no larger than the message: 2.x fills the whole capacity with zeros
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
    const auto number = [](auto& m, Table& t, std::size_t i) { m[t.log].push_back(static_cast<std::uint32_t>(i)); };
    const auto record = [](auto& m, Table& t, std::size_t i) { add_unit(m, t.units, i); };
    one_per_edit("one.numbers_1k", 1000, number);
    one_per_edit("one.numbers_10k", 10000, number);
    one_per_edit("one.records_1k", 1000, record);
    one_per_edit("one.records_10k", 10000, record);
    one_per_edit("one.keys_1k", 1000, [](auto& m, Table& t, std::size_t i) {
        m[t.numbers][static_cast<std::uint32_t>(i) * 2654435761u] = static_cast<std::int32_t>(i);
    });
    one_per_edit("one.up_down_1k", 20000, [](auto& m, Table& t, std::size_t i) {
        if (i % 2000 < 1000) {
            add_unit(m, t.units, i);
        } else {
            m[t.units].pop_back();
        }
    });
    padded();
}
