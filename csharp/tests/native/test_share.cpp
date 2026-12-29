// xbuffer/ext/share.hpp: C++ and C# change one buffer in the same memory. C# is this program too, through xbuffer_core.h and with
// what C# does without a call, so the test needs no .NET; and it is another library than the C++ side, with a list of open
// scopes of its own. csharp/tests/Shared.cs is the same with C# itself.
//   test_share [SEEDS]
//   test_share destroy        has to end with an error message
#include "world.hpp"

#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/share.hpp>
#include <xbuffer/ext/transact.hpp>

#include <array>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using xbuffer::XErrc;
using Buffer = xbuffer::XBuffer<World>;
using Shared = xbuffer::XShared<World>;
constexpr std::uint32_t BUSY = static_cast<std::uint32_t>(XErrc::busy);

const XMessage* const message = describe();   // for good, as the types: static, so that no tool takes it for a leak

XCtl* attach(Shared& shared, std::uint32_t checks = 0) {
    std::uint32_t error = 0;
    XCtl* const c = xc_attach(message, shared.handle(), checks, &error);
    require(c != nullptr && error == 0, "xc_attach");
    return c;
}
// XBuffer<R>.Live: before C# does anything else with a buffer.
XCtl* live(XCtl* c) {
    if (c->ask != 0) {
        require(c->core != nullptr, "the buffer is there");
        xc_look(c);
    }
    return c;
}
bool begin(XCtl* c) {
    live(c);
    require(c->writing == 0, "an Edit inside an Edit is no call");
    if (c->quiet != 0) {
        begin_quietly(c);
        return true;
    }
    return xc_begin(c) == 0;
}

// ---------------------------------------------------------------- random changes

struct Known {
    std::uint32_t id;
    std::int32_t hp;
    std::string name;
    bool operator==(const Known&) const = default;
};
struct Model {
    std::uint64_t tick = 0;
    std::vector<Known> units;
    std::map<std::string, Known> named;
    std::vector<std::int32_t> scores;
    bool operator==(const Model&) const = default;
};
Known known(const Unit& unit) { return {unit.id, unit.hp, std::string(std::string_view(unit.name))}; }
Model model_of(const World& world) {
    Model model{world.tick, {}, {}, {world.scores.begin(), world.scores.end()}};
    for (const Unit& unit : world.units) {
        model.units.push_back(known(unit));
    }
    for (const auto& [name, unit] : world.named) {
        model.named.emplace(std::string(std::string_view(name)), known(unit));
    }
    return model;
}

// One buffer with what has to be in it. The shared one is reached from both sides, the others from one.
struct Place {
    Model model;
    int open = 0;   // edits, of both sides
};

class Play {
public:
    explicit Play(std::uint32_t seed) : mRandom(seed), mC(attach(mShared, seed % 3 == 0)), mOwn(xc_new(message, UINT32_MAX, 0)) {}
    Play(const Play&) = delete;
    Play& operator=(const Play&) = delete;
    ~Play() {
        xc_free(mC);
        xc_free(mOwn);
        xc_free_sender(mCsharpSender);
    }

    void run(int steps) {
        for (int i = 0; i != steps; ++i) {
            step(0);
            look();
        }
    }
    std::uint64_t changes() const { return mChanges; }

private:
    std::uint32_t below(std::uint32_t end) { return static_cast<std::uint32_t>(mRandom() % end); }

    void step(int depth) {
        if (below(2) == 0) {
            cpp_step(depth);
        } else {
            csharp_step(depth);
        }
    }
    // Inside a change: one or a few more, or calls of the other side, which can do the same.
    template <class Change>
    void inside(int depth, Change change) {
        for (std::uint32_t i = below(4); i-- != 0;) {
            change();
            if (depth < 4 && below(3) == 0) {
                step(depth + 1);
                look();
            }
        }
    }

    // ---- C++

    void cpp_step(int depth) {
        const std::uint32_t version = mC->version;
        const bool edited_by_csharp = mC->writing != 0;   // then the views stay, except those of elements that C# removes
        switch (below(6)) {
        case 0:
        case 1:
        case 2:
            require(bool(mShared.edit([&](World& world) {
                ++mBoth.open;
                inside(depth, [&] { change(world, mBoth.model); });
                --mBoth.open;
            })), "edit() of the shared buffer");
            break;
        case 3:
            require(bool(mCpp.edit([&](World& world) {
                ++mOnlyCpp.open;
                inside(depth, [&] { change(world, mOnlyCpp.model); });
                --mOnlyCpp.open;
            })), "edit() of a buffer of C++");
            return;
        case 4:
            mShared.use([&](Buffer& buffer) { whole(buffer, depth); });
            break;
        case 5:
            mShared.use([&](Buffer& buffer) {
                require(bool(buffer.edit([&](World& world) {
                    ++mBoth.open;
                    inside(depth, [&] { change(world, mBoth.model); });
                    --mBoth.open;
                })), "edit() in use()");
                whole(buffer, depth);
            });
            break;
        }
        require(edited_by_csharp ? mC->writing == mC->version : mC->version != version, "the views of C#");
    }
    // What needs a closed buffer.
    void whole(Buffer& buffer, int depth) {
        std::string packed;
        const XErrc expected = mBoth.open != 0 ? XErrc::busy : XErrc::ok;
        require(buffer.pack(packed).code() == expected, "pack()");
        require(buffer.borrow().status().code() == expected, "borrow()");
        require(mSender.next(buffer, mFrame).status().code() == expected, "next()");
        if (expected == XErrc::ok) {
            require(bool(mReceiver.apply(mFollower, mFrame, 1 << 24)), "apply()");
            require(mFollower.read([&](const World& world) { return model_of(world) == mBoth.model; }), "what the deltas brought");
        }
        if (below(8) == 0) {
            require(buffer.clear().code() == expected, "clear()");
            if (expected == XErrc::ok) {
                mBoth.model = {};
            }
        }
        if (depth < 4 && below(3) == 0) {
            step(depth + 1);
            look();
        }
    }
    void change(World& world, Model& model) {
        ++mChanges;
        const std::uint32_t id = below(1000);
        const std::string name = text();
        const std::uint32_t count = world.units.size();
        const std::uint32_t at = count != 0 ? below(count) : 0;
        switch (count > 60 ? 2 + below(2) : below(9)) {
        case 0:
            set(world.units.emplace_back(), id, name);
            model.units.push_back({id, 100, name});
            break;
        case 1:
            set(*world.units.emplace(world.units.begin() + at), id, name);
            model.units.insert(model.units.begin() + at, {id, 100, name});
            break;
        case 2:
        case 3:
            if (count != 0) {
                world.units.erase(world.units.begin() + at);
                model.units.erase(model.units.begin() + at);
            }
            break;
        case 4:
            if (count != 0) {
                world.units[at].name = name;
                world.units[at].hp -= 7;
                model.units[at].name = name;
                model.units[at].hp -= 7;
            }
            break;
        case 5:
            world.named[key(id)] = Unit{};
            set(world.named[key(id)], id, name);
            model.named[key(id)] = {id, 100, name};
            break;
        case 6:
            world.named.erase(key(id));
            model.named.erase(key(id));
            break;
        case 7:
            world.scores.push_back(static_cast<std::int32_t>(id));
            model.scores.push_back(static_cast<std::int32_t>(id));
            break;
        case 8:
            ++world.tick;
            ++model.tick;
            break;
        }
    }

    // ---- C#

    void csharp_step(int depth) {
        switch (below(6)) {
        case 0:
        case 1:
        case 2:
            edit(mC, mBoth, depth);
            break;
        case 3:
            edit(mOwn, mOnlyCsharp, depth);
            break;
        case 4: {
            std::uint32_t bytes = 0;
            const std::uint32_t expected = mBoth.open != 0 ? BUSY : 0;
            live(mC);
            require(mC->sendable == 0 || mC->writing != 0 || expected == 0, "sendable");
            for (const auto send : below(2) == 0 ? std::array{xc_pack, xc_borrow} : std::array{xc_borrow, xc_pack}) {
                require((send(mC, &bytes) == nullptr) == (expected != 0) && mC->error == expected, "xc_pack and xc_borrow");
            }
            require(xc_copy(mOwn, mC) == (mOnlyCsharp.open != 0 ? BUSY : expected), "xc_copy");
            if (mOnlyCsharp.open == 0 && expected == 0) {
                mOnlyCsharp.model = mBoth.model;
            }
            break;
        }
        case 5:
            csharp_whole(live(mC), mBoth.open != 0 ? BUSY : 0);
            break;
        }
    }
    void csharp_whole(XCtl* c, std::uint32_t expected) {
        std::uint32_t bytes = 0;
        XFrame frame{};
        switch (below(8)) {
        case 0:
            require(xc_clear(c) == expected, "xc_clear");
            if (expected == 0) {
                mBoth.model = {};
            }
            break;
        case 1:
            require(xc_reserve(c, below(20000)) == expected, "xc_reserve");
            break;
        case 2:
        case 3:
            // What the buffer of C# holds, received by the shared one.
            if (mOnlyCsharp.open == 0) {
                const void* const sent = xc_pack(mOwn, &bytes);
                void* room = nullptr;
                if (below(2) == 0) {
                    require(xc_load(c, sent, bytes, 2, UINT32_MAX) == expected, "xc_load");
                } else {
                    XCtl* const memory = xc_new(message, UINT32_MAX, 0);
                    require(xc_prepare(memory, bytes, UINT32_MAX, &room) == 0, "xc_prepare");
                    std::memcpy(room, sent, bytes);
                    require(xc_commit(memory, c, bytes, 2) == expected, "xc_commit");
                    xc_free(memory);
                }
                if (expected == 0) {
                    mBoth.model = mOnlyCsharp.model;
                }
            }
            break;
        default:
            require(xc_next(mCsharpSender, c, &frame) == expected, "xc_next");
            if (expected == 0) {
                const xbuffer::XBytes sent(static_cast<const std::byte*>(frame.start), frame.bytes);
                require(bool(mCsharpReceiver.apply(mCsharpFollower, sent, 1 << 24)), "apply() of a frame of C#");
                require(mCsharpFollower.read([&](const World& world) { return model_of(world) == mBoth.model; }),
                        "what the deltas of C# brought");
            }
            break;
        }
    }
    void edit(XCtl* c, Place& place, int depth) {
        live(c);
        const bool outermost = c->writing == 0;
        if (outermost) {
            require(begin(c), "an Edit");
        }
        ++place.open;
        inside(depth, [&] { change(c, place.model); });
        --place.open;
        if (outermost) {
            require(end(c) == 0, "the end of an Edit");
        }
    }
    void change(XCtl* c, Model& model) {
        ++mChanges;
        World& world = world_of(c);
        const std::uint32_t id = below(1000);
        const std::string name = text();
        const std::uint32_t count = world.units.size();
        const std::uint32_t at = count != 0 ? below(count) : 0;
        const auto length = [](const std::string& of) { return static_cast<std::uint32_t>(of.size()); };
        switch (count > 60 ? 2 + below(2) : below(9)) {
        case 0:
            set(c, xc_add(c, UNITS, &world.units), id, name);
            model.units.push_back({id, 100, name});
            break;
        case 1:
            set(c, xc_insert(c, UNITS, &world.units, at), id, name);
            model.units.insert(model.units.begin() + at, {id, 100, name});
            break;
        case 2:
        case 3:
            if (count != 0) {
                xc_erase(c, UNITS, &world.units, at, 1);
                model.units.erase(model.units.begin() + at);
            }
            break;
        case 4:
            if (count != 0) {
                xc_set_text(c, &world.units[at].name, name.data(), length(name));
                world.units[at].hp -= 7;
                model.units[at].name = name;
                model.units[at].hp -= 7;
            }
            break;
        case 5: {
            const std::string where = key(id);
            const auto next = model.named.lower_bound(where);
            const std::uint32_t index = static_cast<std::uint32_t>(std::distance(model.named.begin(), next));
            if (next == model.named.end() || next->first != where) {
                XEntry entry;
                xc_entry(NAMED, &entry);
                void* const added = xc_insert_entry(c, NAMED, &world.named, index, where.data(), length(where));
                set(c, static_cast<std::byte*>(added) + entry.value, id, name);
                model.named[where] = {id, 100, name};
            }
            break;
        }
        case 6: {
            const auto found = model.named.find(key(id));
            if (found != model.named.end()) {
                xc_erase_entry(c, NAMED, &world.named, static_cast<std::uint32_t>(std::distance(model.named.begin(), found)));
                model.named.erase(found);
            }
            break;
        }
        case 7: {
            const std::int32_t score = static_cast<std::int32_t>(id);
            xc_append(c, NUMBERS, &world.scores, &score, 1);
            model.scores.push_back(score);
            break;
        }
        case 8:
            ++world.tick;
            ++model.tick;
            break;
        }
    }

    // ---- both see the same, also in the middle of a change

    void look() {
        require(mShared.read([&](const World& world) { return model_of(world) == mBoth.model; }), "the shared buffer in C++");
        require(model_of(world_of(live(mC))) == mBoth.model, "the shared buffer in C#");
        require(mCpp.read([&](const World& world) { return model_of(world) == mOnlyCpp.model; }), "the buffer of C++");
        require(model_of(world_of(live(mOwn))) == mOnlyCsharp.model, "the buffer of C#");
    }
    std::string text() { return std::string(below(3) == 0 ? below(9) : 9 + below(60), static_cast<char>('a' + below(26))); }
    static std::string key(std::uint32_t id) { return "unit " + std::to_string(id % 23); }

    std::mt19937 mRandom;
    Shared mShared;
    Buffer mCpp, mFollower, mCsharpFollower;
    XCtl* const mC;
    XCtl* const mOwn;
    Place mBoth, mOnlyCpp, mOnlyCsharp;
    xbuffer::XDeltaSender<World> mSender;
    xbuffer::XDeltaReceiver<World> mReceiver, mCsharpReceiver;
    XSender* const mCsharpSender = xc_new_sender();
    std::string mFrame;
    std::uint64_t mChanges = 0;
};

// ---------------------------------------------------------------- the rules one by one

void coming_and_going() {
    auto shared = std::make_unique<Shared>();
    require(bool(shared->edit([](World& world) { world.tick = 5; })), "a buffer that nobody attached to");
    XCtl* const a = attach(*shared);
    XCtl* const b = attach(*shared);
    require(a == b && a->quiet == 1 && a->ask == 0 && world_of(a).tick == 5, "attached twice");
    xc_free(a);
    require(bool(shared->edit([](World& world) { ++world.tick; })) && world_of(b).tick == 6, "one of them has gone");

    // Attached and gone while C++ is at work.
    Shared other;
    require(bool(other.edit([&](World& world) {
        set(world.units.emplace_back(), 1, LONG);
        XCtl* const c = attach(other);
        require(c->ask == 1 && begin(c), "attached inside an edit()");
        for (std::uint32_t i = 0; i != 50; ++i) {
            set(c, xc_add(c, UNITS, &world_of(c).units), i, LONG);
        }
        require(end(c) == 0 && world.units.size() == 51, "an Edit inside it");
        xc_free(c);
        set(world.units.emplace_back(), 2, LONG);
    })), "edit()");
    require(other.read([](const World& world) { return world.units.size() == 52 && world.units[51].name == LONG; }), "after it");

    // An edit without a call, and then the end: C++ hears of it.
    XCtl* const last = attach(other);
    xbuffer::XDeltaSender<World> sender;
    std::string frame;
    const auto next = [&] { return other.use([&](Buffer& buffer) { return sender.next(buffer, frame).empty(); }); };
    require(!next() && next(), "nothing new");
    begin_quietly(last);
    world_of(last).tick = 9;
    require(end(last) == 0 && last->untold == 1, "an edit that nobody has heard of");
    xc_free(last);
    require(!next(), "a change that C# made just before it went");

    // C++ destroys the buffer first.
    const std::uint32_t version = b->version;
    shared.reset();
    require(b->core == nullptr && b->ask == 1 && b->version != version && b->quiet == 0, "a destroyed buffer");
    xc_free(b);
}

void refusals() {
    Shared shared;
    std::uint32_t error = 0;
    const std::uint32_t kind = static_cast<std::uint32_t>(Kind::record);
    const XField tick = field("tick", 0, type_of(Kind::unsigned_int, 8, 8));
    const XDescription description{kind, 8, 8, 1, nullptr, nullptr, &tick, nullptr, nullptr};
    std::uint64_t fingerprint = 0;
    static const XMessage* const another = xc_message("test.Another", 12, xc_type(&description), 0, &fingerprint);
    require(xc_attach(another, shared.handle(), 0, &error) == nullptr &&
                error == static_cast<std::uint32_t>(XErrc::wrong_type), "another message");
    alignas(8) std::byte nothing[64]{};
    require(xc_attach(message, nothing, 0, &error) == nullptr && error == static_cast<std::uint32_t>(XErrc::refused),
            "something else than a handle");

    // A transaction can be put back, so nobody else changes anything inside it.
    XCtl* const c = attach(shared);
    require(bool(shared.use([&](Buffer& buffer) {
        return xbuffer::transact(buffer, [&](const World& world, xbuffer::XWriter& writer) {
            require(xc_begin(live(c)) == BUSY && c->writing == 0 && c->ask == 1, "an Edit inside a transaction");
            writer.write(world.tick) = 7;
            return true;
        });
    })), "transact()");
    require(world_of(live(c)).tick == 7 && begin(c) && end(c) == 0, "after the transaction");

    // The limit is that of C++, and the outermost change reports it.
    shared.use([](Buffer& buffer) { buffer.set_limit(200); });
    require(begin(c), "an Edit");
    require(bool(shared.edit([](World& world) { set(world.units.emplace_back(), 1, std::string(500, 'x')); })), "a part of it");
    require(end(c) == static_cast<std::uint32_t>(XErrc::over_limit), "over the limit");
    require(shared.edit([&](World&) { require(begin(c) && end(c) == 0, "a part"); }).code() == XErrc::over_limit, "over the limit");
    xc_free(c);
}

// One thread is the C++ program and the other one C#. A lock hands the buffer over.
void two_threads() {
    Shared shared;
    XCtl* const c = attach(shared);
    std::mutex lock;
    constexpr std::uint32_t EACH = 5000;
    std::thread csharp([&] {
        for (std::uint32_t i = 0; i != EACH; ++i) {
            const std::lock_guard hold(lock);
            require(begin(c), "an Edit");
            if (world_of(c).units.size() < 100) {
                set(c, xc_add(c, UNITS, &world_of(c).units), i, LONG);
            }
            ++world_of(c).tick;
            require(end(c) == 0, "the end of an Edit");
        }
    });
    for (std::uint32_t i = 0; i != EACH; ++i) {
        const std::lock_guard hold(lock);
        require(bool(shared.edit([&](World& world) {
            if (!world.units.empty()) {
                world.units.erase(world.units.begin());
            }
            ++world.tick;
        })), "edit()");
    }
    csharp.join();
    require(shared.read([](const World& world) { return world.tick; }) == 2 * EACH, "the changes of both threads");
    xc_free(c);
}

[[noreturn]] void destroy_inside() {
    std::signal(SIGABRT, [](int) { std::_Exit(1); });   // CTest looks at the message, but not after a signal
    auto shared = std::make_unique<Shared>();
    XCtl* const c = attach(*shared);
    require(begin(c), "an Edit");
    shared.reset();
    std::printf("still here\n");
    std::exit(0);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "destroy") {
        destroy_inside();
    }
    const int seeds = argc == 2 ? std::atoi(argv[1]) : 100;
    coming_and_going();
    refusals();
    two_threads();
    std::uint64_t changes = 0;
    for (int seed = 0; seed != seeds; ++seed) {
        Play play(static_cast<std::uint32_t>(seed));
        play.run(300);
        changes += play.changes();
    }
    std::printf("test_share: passed, %llu changes by C++ and C# in turn and inside each other\n",
                static_cast<unsigned long long>(changes));
    return 0;
}
