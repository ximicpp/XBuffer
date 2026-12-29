// Transactions and deltas. Where the two libraries differ in how a program writes them, changes_2x.hpp and changes_new.hpp
// have the functions: 2.x with its proxies and `touched_only`, the new library with XWriter and XDeltaSender::transact().
#include "frame.hpp"

#include <algorithm>
#include <memory>
#include <numeric>
#include <random>

// A container has 12 bytes in 2.x and 8 bytes here, and marked types must not have padding.
#if BENCH_2X
#define PADDING std::uint32_t reserved;
#define RESERVED , reserved
#else
#define PADDING
#define RESERVED
#endif

namespace model {
struct Hero {
    std::uint32_t id;
    std::int32_t level;
    xbuffer::XString name;
    PADDING
    std::int64_t power;
};
struct Player {
    std::uint64_t id;
    std::int64_t gold, food;
    std::int32_t level;
    xbuffer::XString name;
    xbuffer::XVector<Hero> heroes;
    xbuffer::XMap<std::uint32_t, std::int64_t> items;
    xbuffer::XVector<std::uint32_t> log;
    std::uint32_t reserved;
};
struct Item {
    std::uint32_t id, count;
    std::uint64_t uid;
    xbuffer::XString name;
    xbuffer::XVector<std::uint32_t> affixes;
};
struct Bag {
    std::uint64_t id;
    std::int64_t gold;
    std::uint32_t level, mode;
    xbuffer::XString name;
    xbuffer::XMap<std::uint64_t, Item> items;
    xbuffer::XVector<std::uint32_t> skills;
    PADDING
};
}  // namespace model

XBUFFER_RECORD(model::Hero, id, level, name RESERVED, power)
XBUFFER_RECORD(model::Player, id, gold, food, level, name, heroes, items, log, reserved)
XBUFFER_RECORD(model::Item, id, count, uid, name, affixes)
XBUFFER_RECORD(model::Bag, id, gold, level, mode, name, items, skills RESERVED)
#if BENCH_MARKED
BENCH_CLIENT_MESSAGE(model::Player, "bench.Player")
BENCH_CLIENT_MESSAGE(model::Bag, "bench.Bag")
#else
BENCH_MESSAGE(model::Player, "bench.Player")
BENCH_MESSAGE(model::Bag, "bench.Bag")
#endif

#if BENCH_2X
#include "changes_2x.hpp"
#else
#include "changes_new.hpp"
#endif

namespace {

using bench::cell;
using bench::keep;
using bench::need;
using bench::Object;
using model::Bag;
using model::Player;

void fill(Object<Player>& object, std::uint32_t heroes) {
    object.change([&](auto& in, Player& p) {
        in[p.name] = "a player with a long name";
        for (std::uint32_t i = 0; i != heroes; ++i) {
            model::Hero& hero = in[p.heroes].emplace_back();
            hero.id = i;
            hero.level = 1;
            in[hero.name] = "hero with a name";
            in[p.items][i] = i;
            in[p.items][i + heroes] = i;
        }
        in[p.log].reserve(64);
    });
}

// Two or three changes as one, in messages of 1 KB, 17 KB and 3 MB: the time must not depend on the size.
void transactions(std::uint32_t heroes) {
    const std::string size = std::to_string(heroes);
    Object<Player> object;
    fill(object, heroes);
    bench::size("transact.image_" + size, object.image_bytes());
    const auto run = [&](const char* name, auto change, bool keeps) {
        cell(std::string("transact.") + name + "_" + size, [&](std::size_t i) {
            need(change(object, static_cast<std::uint32_t>(i), heroes) == keeps, "transact");
            keep(&object);
        });
    };
    run("numbers", [](auto&&... args) { return changes::numbers(args..., true); }, true);
    run("rename", [](auto&&... args) { return changes::rename(args...); }, true);
    run("append", [](auto&&... args) { return changes::append(args...); }, true);
    run("exchange", [](auto&&... args) { return changes::exchange(args...); }, true);
    run("refused", [](auto&&... args) { return changes::numbers(args..., false); }, false);
}

constexpr const char* NAME = "a sword of some length";

// A bag whose player sees every change: two numbers in each step, and in every fourth step one item for another.
class Sent {
public:
    Sent(std::uint32_t items, bool swaps, bool declared) : mSwaps(swaps), mDeclared(declared) {
        mObject.change([&](auto& in, Bag& b) {
            in[b.name] = "a player with a long name";
            for (std::uint32_t i = 0; i != items; ++i) {
                model::Item& item = in[b.items][mRandom() % 100000];
                in[item.name] = NAME;
                in[item.affixes].push_back(1);
                in[item.affixes].push_back(2);
            }
            in[b.skills].resize(20);
        });
        mSender.next(mObject, mFrame, false);
    }
    const std::string& step() {
        const std::uint64_t at = mRandom(), other = mRandom() % 100000;
        const bool swap = mSwaps && mStep++ % 4 == 0;
        if (mDeclared) {
            mSender.change(mObject, at, swap, other);
        } else {
            mObject.change([&](auto& in, Bag& b) {
                b.gold -= 1;
                auto&& items = in[b.items];
                const auto place = items.begin() + static_cast<std::ptrdiff_t>(at % items.size());
                place->second.count += 1;
                if (swap) {
                    const std::uint64_t key = place->first;
                    items.erase(key);
                    model::Item& item = items[other];
                    in[item.name] = "a sword of other length";
                    in[item.affixes].push_back(3);
                }
            });
        }
        mSender.next(mObject, mFrame, mDeclared);
        return mFrame;
    }
    // Nobody has changed the object since the last frame.
    const std::string& nothing() {
        mSender.next(mObject, mFrame, false);
        return mFrame;
    }
    const std::string& frame() const { return mFrame; }
    std::size_t image_bytes() const { return mObject.image_bytes(); }

private:
    std::mt19937_64 mRandom{1};
    Object<Bag> mObject;
    changes::Sender mSender;
    std::string mFrame;
    std::size_t mStep = 0;
    bool mSwaps, mDeclared;
};

void deltas(std::uint32_t items) {
    constexpr std::size_t STEPS = 1000;
    const std::string size = "_" + std::to_string(items);
    if (bench::gMode == bench::Mode::sizes) {
        bench::size("delta.image" + size, Sent(items, false, false).image_bytes());
    }
    struct Way {
        const char* name;
        bool swaps, declared;
    };
    for (const auto& [name, swaps, declared] : {Way{"numbers", false, false}, Way{"swap", true, false},
                                                Way{"numbers_declared", false, true}, Way{"swap_declared", true, true}}) {
        const std::string send = std::string("delta.send_") + name + size;
        if (bench::gMode == bench::Mode::sizes) {
            Sent sent(items, swaps, declared);
            std::size_t bytes = 0;
            for (std::size_t i = 0; i != STEPS; ++i) {
                bytes += sent.step().size();
            }
            bench::size(send, bytes / STEPS);
        }
        // The change is part of the time.
        Sent sent(items, swaps, declared);
        cell(send, [&](std::size_t) { keep(sent.step().data()); });
        if (!swaps && !declared) {
            cell("delta.send_nothing" + size, [&](std::size_t) { keep(sent.nothing().data()); });
        }
        if (declared) {
            continue;
        }
        // A receiver starts with the whole message, which is a thousandth of the time, and takes the frames behind it.
        const std::string apply = std::string("delta.apply_") + name + size;
        std::vector<std::string> frames;
        if (bench::gCell == apply) {
            Sent source(items, swaps, declared);
            frames.push_back(source.frame());
            for (std::size_t i = 0; i != STEPS; ++i) {
                frames.push_back(source.step());
            }
        }
        Object<Bag> held(256 * 1024);
        changes::Receiver receiver;
        cell(apply, STEPS, [&](std::size_t) {
            for (const std::string& frame : frames) {
                need(receiver.apply(held, frame), "apply");
            }
            keep(&held);
        });
    }
}

// A server changes one player after another, far more than its caches hold.
void crowd() {
    constexpr std::size_t MANY = 8192;
    constexpr std::uint32_t HEROES = 40;
    static std::vector<Object<Player>> players;
    static std::vector<std::unique_ptr<Sent>> bags;
    std::vector<std::uint32_t> order(MANY);
    std::iota(order.begin(), order.end(), 0u);
    std::shuffle(order.begin(), order.end(), std::mt19937{3});
    if (bench::gCell.starts_with("transact.crowd")) {
        players.reserve(MANY);
        for (std::size_t i = 0; i != MANY; ++i) {
            fill(players.emplace_back(), HEROES);
        }
    }
    cell("transact.crowd_numbers", [&](std::size_t i) {
        need(changes::numbers(players[order[i % MANY]], static_cast<std::uint32_t>(i / 64), HEROES, true), "transact");
    });
    cell("transact.crowd_append", [&](std::size_t i) {
        need(changes::append(players[order[i % MANY]], static_cast<std::uint32_t>(i), HEROES), "transact");
    });
    for (const bool swaps : {false, true}) {
        const std::string name = swaps ? "delta.send_swap_declared_crowd" : "delta.send_numbers_declared_crowd";
        if (bench::gCell == name) {
            for (std::size_t i = 0; i != MANY; ++i) {
                bags.push_back(std::make_unique<Sent>(20, swaps, true));
            }
        }
        cell(name, [&](std::size_t i) { keep(bags[order[i % MANY]]->step().data()); });
    }
}

}  // namespace

void cells() {
    crowd();
    for (const std::uint32_t heroes : {10u, 200u, 40000u}) {
        transactions(heroes);
    }
    for (const std::uint32_t items : {5u, 20u, 100u, 400u}) {
        deltas(items);
    }
}
