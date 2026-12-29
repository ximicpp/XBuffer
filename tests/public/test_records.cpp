// Records on their way: moved within a message, taken out of it, traded to another one, dropped. What is below them goes along,
// or is given back, and a message does not grow because nobody has told it. Then what tidy() and borrow() do about dead blocks,
// lists so long that they grow with realloc(), and the change numbers.
#include "random_change.hpp"
#include "verify.hpp"

#include <xbuffer/ext/changes.hpp>
#include <xbuffer/message.hpp>

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

using game::Direct;
using test::LARGE_LIMIT;
using test::Random;
using test::Trusted;
using Model = game::Unit<game::Std>;

template <class Message>
struct Pair {
    lib::XBuffer<Message> buffer{LARGE_LIMIT};
    Model model{};

    template <class F>
    void change(F&& f) {
        f(buffer, *buffer);
        f(Direct{}, model);
    }
    // Items as those of the tests that the review of the design wrote.
    void fill(std::uint32_t items, const std::string& owner) {
        change([&](auto&& in, auto& unit) {
            in[unit.name] = owner;
            for (std::uint32_t i = 0; i != items; ++i) {
                auto& item = in[unit.items].emplace_back();
                item.id = i;
                in[item.name] = owner + " has the item number " + std::to_string(i);
                in[item.marks].resize(3 + i % 5);
            }
        });
    }
    std::size_t borrow() {
        const lib::XWire wire = buffer.borrow();
        EXPECT(wire);
        return wire.size();
    }
};

std::uint32_t drops() { return lib::image::dropped.load(); }

// Everything that a program does with records within their message, and no record is dropped.
template <class Message>
void no_false_drops() {
    Pair<Message> pair;
    const std::uint32_t before = drops();
    pair.fill(50, "Ada");
    pair.change([](auto&& in, auto& unit) {
        auto&& items = in[unit.items];
        std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.id * 7 % 50 < b.id * 7 % 50; });
        std::reverse(items.begin(), items.end());
        std::rotate(items.begin(), items.begin() + 13, items.end());
        std::swap(items[0], items[49]);
        std::iter_swap(items.begin() + 5, items.begin() + 6);
        auto first = std::move(items[3]);
        items[3] = std::move(items[4]);
        items[4] = std::move(first);
        std::partial_sort(items.begin(), items.begin() + 5, items.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
        test::remove_if(items, [](const auto& item) { return item.id % 7 == 0; });
        items.erase(items.begin() + 3, items.begin() + 5);
        items.pop_back();
        items.resize(30);
        test::emplace_at(items, 0).id = 1;
        auto taken = test::extract(items, 4);
        items.push_back(std::move(taken));
        in.copy(items[2], in, items[8]);
        in.copy(in[unit.bag][3], in, items[8]);
        in.copy(in[unit.bag][3], in, items[9]);
        in[unit.bag].erase(3);
    });
    test::verify(pair.buffer, pair.model);
    lib::XBuffer<Message> other;
    EXPECT(other.copy_from(pair.buffer));
    lib::XBuffer<Message> moved(std::move(other));
    EXPECT(Trusted(LARGE_LIMIT).load(other, moved.borrow()));
    std::swap(moved, other);
    other[other->items].clear();
    EXPECT(moved.clear());
    EXPECT_THAT(drops() == before, std::to_string(drops() - before));
}

// A record that is dropped takes its blocks along, and no call tells the message.
template <class Message>
void dropped() {
    const auto start = [](std::size_t limit) {
        Pair<Message> pair;
        pair.fill(10, "Ada");
        pair.buffer.set_limit(limit);
        return pair;
    };
    const auto rounds = [&](const char* what, std::size_t limit, bool only_tidy, auto&& drop) {
        test::gWhere = what;
        auto pair = start(limit);
        const std::size_t content = pair.borrow();
        for (int i = 0; i != 20000; ++i) {
            drop(pair, i);
            if (only_tidy) {
                EXPECT(pair.buffer.tidy());
            } else {
                EXPECT(pair.buffer.borrow());   // never over the limit
            }
        }
        // docs/DESIGN.md, "Records that are dropped": it counts when it is 1 KB above 5/4 of the last count, and tidy() waits until
        // three quarters are dead.
        const std::size_t most = only_tidy ? 5 * content + 2048 : 2 * content + 1024;
        const std::size_t size = pair.buffer.size_bytes();
        EXPECT_THAT(size <= most, std::to_string(size) + " bytes, before " + std::to_string(content));
        test::verify(pair.buffer, pair.model);
        test::gWhere.clear();
    };
    const auto new_one = [](auto& pair, int i) {
        pair.change([&](auto&& in, auto& unit) {
            in[unit.items][3] = {};
            in[in[unit.items][3].name] = "a new item with the number " + std::to_string(i);
        });
    };
    const auto taken = [](auto& pair, int i) {
        pair.change([&](auto&& in, auto& unit) {
            { [[maybe_unused]] const auto gone = test::extract(in[unit.items], 3); }
            in[test::emplace_at(in[unit.items], 3).name] = "another item with the number " + std::to_string(i);
        });
    };
    const auto of_a_map = [](auto& pair, int i) {
        pair.change([&](auto&& in, auto& unit) {
            in[unit.bag][5] = {};
            in[in[unit.bag][5].name] = "in the bag, with the number " + std::to_string(i);
        });
    };
    const auto after_borrow = [](auto& pair, int i) {
        pair.change([&](auto&& in, auto& unit) {
            [[maybe_unused]] const auto gone = test::extract(in[unit.items], 3);
            (void)pair.buffer.borrow();   // it is dropped when nobody can give its blocks back any more
        });
        pair.change([&](auto&& in, auto& unit) {
            in[test::emplace_at(in[unit.items], 3).name] = "yet another item with the number " + std::to_string(i);
        });
    };
    rounds("a new record in its place", LARGE_LIMIT, false, new_one);
    rounds("a new record in its place, only tidy()", LARGE_LIMIT, true, new_one);
    rounds("a new record in its place, 8 KB", 8192, false, new_one);
    rounds("taken out and dropped", LARGE_LIMIT, false, taken);
    rounds("a value of a map", LARGE_LIMIT, false, of_a_map);
    rounds("taken out, and dropped after borrow()", LARGE_LIMIT, false, after_borrow);
    if (test::IS_MARKED<Message>) {   // no form of it has the old content, not even once
        auto pair = start(LARGE_LIMIT);
        pair.borrow();
        for (int i = 0; i != 50; ++i) {
            const std::string secret = "a secret with the number " + std::to_string(i);
            pair.change([&](auto&& in, auto& unit) { in[in[unit.items][3].name] = secret; });
            pair.borrow();
            pair.change([&](auto&&, auto& unit) { (void)unit; });
            pair.buffer[pair.buffer->items][3] = {};
            pair.model.items[3] = {};
            EXPECT(test::borrowed(pair.buffer).find("secret") == std::string::npos);
            EXPECT(test::packed(pair.buffer).find("secret") == std::string::npos);
        }
        test::verify(pair.buffer, pair.model);
    }
}

// The two messages have the same type and the same history, so a handle of one leads to a block of the other as well.
template <class Message>
void trades() {
    Pair<Message> alice, bob;
    alice.fill(10, "Alice");
    bob.fill(10, "Bob..");
    const std::size_t sizes[] = {alice.borrow(), bob.borrow()};
    Random random(1);
    for (int i = 0; i != 5000 && test::gFailures == 0; ++i) {
        test::gWhere = "trade " + std::to_string(i);
        const bool alice_gives = alice.model.items.size() > random() % 20;   // so none of them runs out of items
        auto& from = alice_gives ? alice : bob;
        auto& to = alice_gives ? bob : alice;
        const std::size_t what = random() % from.model.items.size(), where = random() % (to.model.items.size() + 1);
        const bool returns = random() % 8 == 0;
        const auto trade = [&](auto&& in, auto& unit, auto&& other, auto& other_unit) {
            auto taken = test::extract(in[unit.items], what);
            if (returns) {   // the other one does not want it
                in[unit.items].push_back(std::move(taken));
            } else {
                other[other_unit.items].insert(test::position(other[other_unit.items], where), std::move(taken));
            }
        };
        trade(from.buffer, *from.buffer, to.buffer, *to.buffer);
        trade(Direct{}, from.model, Direct{}, to.model);
        if (i % 16 == 0) {
            from.borrow();
        }
        if (i % 64 == 0) {
            test::verify(alice.buffer, alice.model);
            test::verify(bob.buffer, bob.model);
        }
    }
    test::gWhere.clear();
    test::verify(alice.buffer, alice.model);
    test::verify(bob.buffer, bob.model);
    EXPECT(alice.buffer.size_bytes() + bob.buffer.size_bytes() < 2 * (sizes[0] + sizes[1]));
}

// An XTaken that outlives a call of rule 1: its blocks can be in other hands by then, so it must not touch them.
template <class Message>
void taken_too_long() {
    const auto after = [](const char* what, auto&& call) {
        test::gWhere = what;
        Pair<Message> pair, other;
        pair.fill(10, "Ada");
        other.fill(3, "somebody else");
        EXPECT(pair.buffer.borrow());
        {
            auto taken = pair.buffer[pair.buffer->items].extract(pair.buffer[pair.buffer->items].begin() + 2);
            pair.model.items.erase(pair.model.items.begin() + 2);
            call(pair, other);
            // Something new where the record had its blocks.
            for (int i = 0; i != 20; ++i) {
                pair.change([&](auto&& in, auto& unit) {
                    in[in[unit.items].emplace_back().name] = "new after that call, number " + std::to_string(i);
                });
            }
        }
        pair.change([&](auto&& in, auto& unit) { in[unit.lines].emplace_back("and more, after it has been dropped"); });
        test::verify(pair.buffer, pair.model);
        test::verify(other.buffer, other.model);
        test::gWhere.clear();
    };
    after("borrow", [](auto& pair, auto&) { EXPECT(pair.buffer.borrow()); });
    after("tidy", [](auto& pair, auto&) { EXPECT(pair.buffer.tidy()); });
    after("reserve", [](auto& pair, auto&) { EXPECT(pair.buffer.reserve(50000)); });
    after("clear", [](auto& pair, auto&) {
        EXPECT(pair.buffer.clear());
        pair.model = {};
    });
    after("copy_from", [](auto& pair, auto& other) {
        EXPECT(pair.buffer.copy_from(other.buffer));
        pair.model = other.model;
    });
    after("load", [](auto& pair, auto& other) {
        EXPECT(Trusted(LARGE_LIMIT).load(pair.buffer, test::packed(other.buffer)));
        pair.model = other.model;
    });
    after("commit", [](auto& pair, auto& other) {
        const std::string message = test::packed(other.buffer);
        lib::XBuffer<Message> memory;
        auto incoming = Trusted(LARGE_LIMIT).prepare(memory, message.size());
        std::copy_n(message.data(), message.size(), reinterpret_cast<char*>(incoming.data()));
        EXPECT(incoming.commit(pair.buffer));
        pair.model = other.model;
    });
    after("prepare", [](auto& pair, auto&) {
        EXPECT(Trusted(LARGE_LIMIT).prepare(pair.buffer, 300));
        pair.model = {};
    });
    after("move", [](auto& pair, auto& other) {
        other.buffer = std::move(pair.buffer);
        other.model = std::exchange(pair.model, {});
    });
    after("move into it", [](auto& pair, auto& other) {
        pair.buffer = std::move(other.buffer);
        pair.model = std::exchange(other.model, {});
    });
    after("swap", [](auto& pair, auto& other) {
        std::swap(pair.buffer, other.buffer);
        std::swap(pair.model, other.model);
    });
}

// A server that only packs calls tidy() at the end of each round. Then its message stays at a few times its content.
template <class Message>
void only_packs() {
    Pair<Message> pair;
    Random random(1);
    std::size_t largest = 0;
    std::string out;
    for (int i = 0; i != 60000; ++i) {
        const Random same(random());
        test::change(pair.buffer, *pair.buffer, same);
        test::change(Direct{}, pair.model, same);
        if (i % 10 == 9) {
            EXPECT(pair.buffer.tidy() && pair.buffer.pack(out));
            // A quarter of it is alive, and most of that can be room: a long list keeps its room when it gets shorter.
            largest = std::max(largest, out.size());
            EXPECT_THAT(pair.buffer.size_bytes() <= 12 * largest,
                        std::to_string(pair.buffer.size_bytes()) + " bytes, never more content than " + std::to_string(largest));
        }
    }
    test::verify(pair.buffer, pair.model);
    // Blocks of which nobody wants another one: all texts are longer than those before.
    Pair<Message> growing;
    growing.fill(200, "Ada");
    for (std::size_t length = 8; length != 1000; length += 8) {
        growing.change([&](auto&& in, auto& unit) {
            for (auto& item : in[unit.items]) {
                in[item.name] = std::string(length, 'x');
            }
        });
        EXPECT(growing.buffer.tidy());
        const std::size_t size = growing.buffer.size_bytes(), content = test::packed(growing.buffer).size();
        EXPECT_THAT(size <= 5 * content, std::to_string(size) + " bytes for " + std::to_string(content));
    }
    test::verify(growing.buffer, growing.model);
}

// tidy() and borrow() do nothing to a message that is in order, and leave room for the next round.
template <class Message>
void in_order() {
    Pair<Message> pair;
    pair.fill(200, "Ada");
    const std::string message = test::packed(pair.buffer);
    EXPECT(Trusted(LARGE_LIMIT).load(pair.buffer, message));
    const std::size_t memory = pair.buffer.memory_bytes();
    EXPECT(memory >= message.size() + message.size() / 8 && memory <= message.size() + message.size() / 4);
    for (int round = 0; round != 5; ++round) {
        for (std::size_t i = 0; i < 200; i += 10) {
            pair.change([&](auto&& in, auto& unit) {
                in[in[unit.items][i].name] = "renamed in round " + std::to_string(round) + ", the item " + std::to_string(i);
            });
        }
        EXPECT(pair.buffer.tidy() && pair.buffer.borrow());
        const std::size_t now = pair.buffer.memory_bytes();
        EXPECT_THAT(now == memory, std::to_string(now) + " after " + std::to_string(memory));
    }
    test::verify(pair.buffer, pair.model);
#if !XBUFFER_DEBUG   // there all calls of rule 1 move the message
    const std::byte* const place = pair.buffer.borrow().data();
    EXPECT(pair.buffer.tidy());
    EXPECT(pair.buffer.borrow().data() == place);
#endif
}

// Lists of 64 KB and more grow with realloc() if they are alone at the end, and are copied if they are not.
template <class Message>
void long_lists() {
    Pair<Message> pair;
    pair.fill(3, "Ada");
    pair.change([](auto&& in, auto& unit) {
        auto&& steps = in[unit.steps];
        for (std::uint32_t i = 0; i != 300000; ++i) {   // alone
            steps.push_back(static_cast<std::uint16_t>(i * 7));
        }
        for (std::uint32_t i = 0; i != 40000; ++i) {   // two of them, in turns
            in[in[unit.items][0].marks].push_back(i);
            in[in[unit.items][1].marks].push_back(~i);
        }
        for (std::uint32_t i = 0; i != 200000; ++i) {   // and again, with much in front of it
            steps.push_back(static_cast<std::uint16_t>(i * 5));
        }
        steps.insert(steps.begin() + 100000, std::uint16_t{1});
        test::append(steps, steps);
        std::string text(100000, 'x');
        for (int i = 0; i != 6; ++i) {
            in[unit.name].append(text);
        }
        in[unit.name].append(in[unit.name]);
        for (std::uint32_t i = 0; i != 20000; ++i) {
            in[unit.items].emplace_back().id = i;
        }
    });
    test::verify(pair.buffer, pair.model);
}

#if !XBUFFER_DEBUG && !XBUFFER_POISON
// Rule 2 is broken here: a reference is used after its list has grown. A debug build finds it. In others the write is lost, but it
// goes into memory of this message, not into that of somebody else.
template <class Message>
void write_after_growing() {
    std::vector<Pair<Message>> neighbours(20);
    Pair<Message> pair;
    pair.fill(2, "Ada");
    for (auto& each : neighbours) {
        each.fill(4, "a neighbour");
    }
    auto& old = pair.buffer[pair.buffer->items][0];
    pair.change([](auto&& in, auto& unit) { in[unit.items].resize(1000); });
    for (auto& each : neighbours) {
        each.fill(20, "a neighbour with more");
    }
    old.id = 0x12345678;
    test::verify(pair.buffer, pair.model);
    for (auto& each : neighbours) {
        test::verify(each.buffer, each.model);
    }
}
#endif

// The number that tells next() whether it has to look at a message at all: the same number, the same bytes.
template <class Message>
void change_numbers() {
    std::set<std::uint64_t> seen;
    const auto change_of = [](lib::XBuffer<Message>& buffer) { return lib::image::change_of(lib::image::space_of(buffer)); };
    const auto is_new = [&](lib::XBuffer<Message>& buffer) { return seen.insert(change_of(buffer)).second; };
    lib::XBuffer<Message> buffer, other;
    EXPECT(change_of(buffer) == 0 && change_of(other) == 0);   // nobody has changed them
    buffer->level = 1;
    EXPECT(is_new(buffer));
    // The same as long as nobody comes in.
    const std::uint64_t number = change_of(buffer);
    const lib::XBuffer<Message>& constant = buffer;
    EXPECT(constant->level == 1 && constant[constant->items].empty());
    (void)test::packed(buffer);
    EXPECT(buffer.borrow() && buffer.tidy());
    EXPECT(change_of(buffer) == number);
    // It goes along with the bytes.
    EXPECT(other.copy_from(buffer) && change_of(other) == number);
    lib::XBuffer<Message> moved(std::move(other));
    EXPECT(change_of(moved) == number && change_of(other) == 0);
    std::swap(moved, other);
    EXPECT(change_of(other) == number && change_of(moved) == 0);
    // Everything that can change the content gives a new one, also if it does not.
    *buffer;
    EXPECT(is_new(buffer) && change_of(other) == number);
    buffer[buffer->name] = "a name";
    EXPECT(other.copy_from(buffer));   // while somebody may still change it, so the two have different numbers
    EXPECT(is_new(buffer) && is_new(other));
    EXPECT(buffer.clear() && is_new(buffer));
    EXPECT(Trusted(LARGE_LIMIT).load(buffer, test::packed(other)) && is_new(buffer));
    {
        const std::string message = test::packed(other);
        auto incoming = Trusted(LARGE_LIMIT).prepare(buffer, message.size());
        std::copy_n(message.data(), message.size(), reinterpret_cast<char*>(incoming.data()));
        EXPECT(incoming.commit(buffer) && is_new(buffer));
    }
    buffer[buffer->steps].resize(1000);
    buffer[buffer->lines].resize(10);
    buffer[buffer->steps].resize(3000);   // in another block, and the old one is dead
    EXPECT(is_new(buffer) && !is_new(buffer));
    EXPECT(buffer.borrow() && is_new(buffer));   // it was tidied up
    EXPECT(buffer.borrow() && !is_new(buffer));
}

template <class Message>
void all() {
    no_false_drops<Message>();
    dropped<Message>();
    trades<Message>();
    taken_too_long<Message>();
    only_packs<Message>();
    in_order<Message>();
    long_lists<Message>();
#if !XBUFFER_DEBUG && !XBUFFER_POISON
    write_after_growing<Message>();
#endif
    change_numbers<Message>();
}

}  // namespace

int main() {
    all<game::Unit<game::Lib>>();
    all<game::Unit<game::Marked>>();
    return test::finish("test_records");
}
