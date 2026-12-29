// Every call of the core, as a program writes it. Compiled only.
#include <xbuffer/xbuffer.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace xbuffer;

namespace game {

enum class Slot : std::uint8_t { head, hand, foot };
struct Pos {
    float x;
    float y;
};
struct Cell {
    std::int16_t x;
    std::int16_t y;
};
struct Hero {
    std::uint32_t id;
    std::int32_t hp = 100;
    XString name;
    XVector<std::uint32_t> skills;
    XMap<Slot, std::uint32_t> gear;
};
struct Unit {
    std::uint64_t id;
    Pos pos;
    XOptional<Pos> target;
    XOptional<XString> title;
    XOptional<Hero> captain;
    XVector<Hero> heroes;
    std::array<Hero, 2> reserve;
    XSpare<16> spare;
};
struct World {
    std::uint64_t tick;
    XVector<Unit> units;
    XVector<XString> log;
    XVector<XVector<std::uint32_t>> groups;
    XMap<std::uint32_t, std::int32_t> stock;
    XMap<XString, Hero> heroes;
    XMap<Cell, XString> places;
};
}  // namespace game
XBUFFER_RECORD(game::Pos, x, y)
XBUFFER_RECORD(game::Cell, x, y)
XBUFFER_RECORD(game::Hero, id, hp, name, skills, gear)
XBUFFER_RECORD(game::Unit, id, pos, target, title, captain, heroes, reserve, spare)
XBUFFER_RECORD(game::World, tick, units, log, groups, stock, heroes, places)
XBUFFER_MESSAGE(game::World, "game.World")

using namespace game;

// ---------------------------------------------------------------- reading and writing

// A function that works on a part of any message.
void rename(XSpace& in, Hero& hero, std::string_view name) {
    in[hero.name] = name;
}
std::size_t length(XConstSpace in, const Hero& hero) {
    return in[hero.name].size();
}

void numbers(XBuffer<World>& world) {
    world->tick += 1;
    (*world).tick = 7;
    const XBuffer<World>& same = world;
    static_cast<void>(same->tick + (*same).tick);
}

void texts(XBuffer<World>& world, Hero& hero, const std::string& name) {
    const XStringAccess text = world[hero.name];
    text = "Archer";
    text = name;
    text = std::string_view(name).substr(1);
    text = world[world[world->log][0]];   // the text of another string
    text.assign("Ada");
    text.append(" II");
    if (!text.empty() && text.size() < 8 && text == "Ada II" && text < name && text != world[world[world->log][0]]) {
        text.clear();
    }
    const std::string_view view = text;
    std::printf("%.*s\n", static_cast<int>(view.size()), text.view().data());
    rename(world, hero, "Bob");
    static_cast<void>(length(world, hero));
}

void lists(XBuffer<World>& world, const std::vector<std::string>& lines) {
    Unit& unit = world[world->units].emplace_back();
    unit.pos = {1, 2};
    for (Unit& u : world[world->units]) {
        u.pos.x += 1;
    }

    const XVectorAccess heroes = world[unit.heroes];
    heroes.reserve(8);
    heroes.resize(5);
    if (!heroes.try_resize(1'000'000)) {
        heroes.clear();
    }
    Hero& hero = *heroes.emplace(heroes.begin());
    static_cast<void>(heroes.data() == &heroes.front() && &heroes.back() == &heroes[heroes.size() - 1] && heroes.capacity() > 3);

    // A record with containers can be taken out and put into another list.
    XTaken<Hero> taken = heroes.extract(heroes.begin());
    taken->hp += (*taken).hp;
    world[world[world->units].emplace_back().heroes].push_back(std::move(taken));
    heroes.push_back(heroes.extract(heroes.begin()));
    heroes.insert(heroes.begin(), heroes.extract(heroes.end() - 1));
    std::ranges::sort(heroes, {}, &Hero::id);
    std::swap(heroes[0], heroes[1]);
    heroes.erase(heroes.begin());
    heroes.erase(heroes.begin(), heroes.end());
    heroes.pop_back();
    erase_if(heroes, [](const Hero& h) { return h.hp <= 0; });

    const XVectorAccess skills = world[hero.skills];
    const std::uint32_t skill = 7;
    skills.push_back(skill);
    skills.push_back(8);
    skills.emplace_back(9);
    skills.emplace_back() = 10;
    skills.insert(skills.begin(), 11);
    skills.insert(skills.begin() + 1, skill);
    skills.push_back(skills.extract(skills.begin()));
    skills.insert(skills.end(), skills.begin(), skills.begin() + 2);
    skills.assign(std::array{1u, 2u, 3u});
    skills.append(std::views::iota(4u, 9u));
    skills.append(skills);
    std::span<std::uint32_t> all = skills;
    all[0] = 5;
    if (std::ranges::find(world[hero.skills], skill) != skills.end()) {
        skills.clear();
    }

    const XVectorAccess log = world[world->log];
    log.emplace_back("started");
    log.emplace_back(lines[0]);
    log.emplace_back(world[log[0]]);
    log.assign(lines);
    log.append(lines);
    log.insert(log.begin(), "first");
    log.push_back(log.extract(log.begin()));
    log.insert(log.begin(), lines.begin(), lines.end());
    for (const XString& line : std::as_const(world)[world->log]) {
        std::printf("%zu\n", std::as_const(world)[line].size());
    }
    world[world[world->groups].emplace_back()].push_back(1);
}

void maps(XBuffer<World>& world, Hero& hero) {
    const XMapAccess stock = world[world->stock];
    stock.reserve(100);
    stock[7] += 3;
    if (const auto it = stock.find(7); it != stock.end()) {
        it->second -= 1;
        (*it).second -= 1;
        stock.erase(it);
    }
    if (stock.contains(8) && stock.erase(8) && !stock.empty() && stock.size() > 1) {
        stock.clear();
    }
    for (auto [id, count] : stock) {
        count += static_cast<std::int32_t>(id);
    }
    static_cast<void>(stock.begin()[1].second + (stock.end() - 1)->second);

    world[hero.gear][Slot::hand] = 12;
    Hero& ada = world[world->heroes]["Ada"];
    world[ada.name] = "Ada";
    for (const auto [name, h] : world[world->heroes]) {
        std::printf("%.*s %d\n", static_cast<int>(name.size()), name.data(), h.hp);
    }
    world[world[world->places][{1, 2}]] = "castle";
}

void optionals(XBuffer<World>& world, Unit& unit) {
    // One without containers is a plain value.
    unit.target = Pos{1, 2};
    unit.target.emplace().x = 3;
    if (unit.target && unit.target.has_value()) {
        unit.target->y = (*unit.target).x;
    }
    XOptional<Pos> copy = unit.target;
    unit.target.reset();
    unit.target = copy;

    // One with containers is changed through the message.
    world[unit.title] = "General";
    const XOptionalAccess captain = world[unit.captain];
    world[captain.emplace().name] = "Ada";
    if (captain && captain.has_value()) {
        captain->hp += (*captain).hp;
        captain.reset();
    }
    if (unit.title) {
        std::printf("%zu\n", std::as_const(world)[*std::as_const(unit).title].size());
    }
    world[world[unit.captain]->name] = "Eve";
}

void constant_content(const XBuffer<World>& world) {
    const std::span<const Unit> units = world[world->units];
    if (units.empty()) {
        return;
    }
    const std::string_view name = world[units[0].reserve[1].name];
    const XMapView stock = world[world->stock];
    if (const auto it = stock.find(7); it != stock.end() && it->first == 7 && !name.empty()) {
        std::printf("%d of %u\n", it->second, stock.size());
    }
    if (const XMapView places = world[world->places]; places.contains({1, 2}) && !places.empty()) {
        for (const auto [cell, place] : places) {
            std::printf("%d %zu\n", cell.x, world[place].size());
        }
    }
    static_cast<void>(world[world->heroes].contains("Ada") && std::ranges::count(world[world->stock], 7, [](auto e) { return e.second; }));
}

void copies(XBuffer<World>& to, const XBuffer<World>& from) {
    to.copy(to[to->units].emplace_back(), from, from[from->units][0]);   // a record
    to.copy(to->heroes, from, from->heroes);                             // a whole map
    to.copy(to->units, to, to->units);
    to.copy(*to, from, *from);
}

// ---------------------------------------------------------------- the life of a buffer

struct Server {
    XBuffer<World> world{256 << 10};
    std::string message;
};

bool lives(Server& server) {
    XBuffer<World> world;
    XBuffer<World> limited(64 << 10);
    XBuffer<World> moved(std::move(server.world));
    server.world = std::move(moved);
    limited.set_limit(limited.limit() * 2);
    const bool copied = bool(limited.copy_from(server.world)) && bool(limited.reserve(4096));
    XSpace& any = limited;
    static_cast<void>(any[limited->log].size());
    return copied && limited.clear() && limited.size_bytes() <= limited.memory_bytes() && !world.memory_bytes();
}

// ---------------------------------------------------------------- sending and receiving

XStatus send(Server& server, bool (*to_server)(const void*, std::size_t), bool (*to_player)(XBytes)) {
    const XWire wire = server.world.borrow();
    if (!wire) {
        std::printf("%s\n", wire.status().message());
        return wire.status();
    }
    if (!to_server(wire.data(), wire.size())) {
        return XErrc::damaged;
    }
    if (const XStatus status = server.world.pack(server.message); !status) {
        return status;
    }
    to_player(server.message);
    std::vector<std::byte> bytes;
    if (server.world.pack(bytes)) {
        to_player(bytes);
    }
    if (const XStatus status = server.world.tidy(); !status) {
        return status;
    }
    bytes.resize(server.world.pack_room());
    const XWire packed = std::as_const(server.world).pack_into(bytes);
    return to_player(packed) ? XStatus() : packed.status();
}

constexpr XReceiver<XLink::trusted> FROM_SERVERS(1 << 20);
constexpr XReceiver<XLink::untrusted> FROM_ANYBODY(64 << 10);

std::uint64_t receive(Server& server, const std::string& message) {
    if (!FROM_SERVERS.load(server.world, message) && !FROM_ANYBODY.load(server.world, message)) {
        return FROM_SERVERS.limit();
    }
    const XView view = FROM_ANYBODY.view<World>(message);
    if (!view || view.status().code() != XErrc::ok) {
        return 0;
    }
    std::uint64_t sum = view->tick + (*view).tick + view[view->stock].size();
    for (const Unit& unit : view[view->units]) {
        sum += unit.id + (unit.title ? view[*unit.title].size() : 0);
        for (const auto [slot, item] : view[unit.reserve[0].gear]) {
            sum += slot == Slot::head ? item : 0;
        }
    }
    if (!view[view->units].empty()) {
        const Unit& first = view[view->units][0];
        server.world.copy(server.world[server.world->units].emplace_back(), view, first);
        sum += length(view, first.reserve[0]);
    }
    return sum;
}

XStatus receive_in_place(Server& server, std::size_t (*read)(void*, std::size_t)) {
    XIncoming<World> incoming = FROM_SERVERS.prepare(server.world, 4096);
    if (!incoming) {
        return incoming.status();
    }
    const std::size_t bytes = read(incoming.data(), incoming.size());
    XIncoming<World> later = std::move(incoming);
    return bytes == later.size() ? later.commit(server.world) : later.commit(server.world, bytes);
}

// ---------------------------------------------------------------- the rest

static_assert(fingerprint<World>() != 0 && XBUFFER_VERSION_MAJOR >= 0);
