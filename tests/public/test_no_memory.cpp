// Running out of memory: every allocation of the library fails once, then the heap is empty for longer times. No content is
// lost, every call returns what docs/API.md says, and everything works again once there is memory.
//
//   test_no_memory [SEED [SCOPES]]
#include "heap.hpp"
#include "random_change.hpp"
#include "verify.hpp"

#include <functional>
#include <limits>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using lib::XErrc;
using test::Random;
using Model = game::Unit<game::Std>;
using Trusted = lib::XReceiver<lib::XLink::trusted>;
using Untrusted = lib::XReceiver<lib::XLink::untrusted>;

// Handlers of set_memory_handler(). Not used where the heap cannot be replaced.
int gCalls = 0;
[[maybe_unused]] bool gives_memory(std::size_t bytes) {
    EXPECT(bytes != 0);
    ++gCalls;
    test::gNoMemory = false;
    return true;
}
struct Thrown {};
[[maybe_unused]] bool throws(std::size_t) {
    ++gCalls;
    throw Thrown{};
}

// A buffer and what is in it, with calls that report either their work or no_memory.
template <class Message>
struct Pair {
    lib::XBuffer<Message> buffer{test::LARGE_LIMIT};
    Model model{};

    void edit(const std::vector<Random>& changes) {
        bool ran = false;
        const lib::XStatus status = buffer.edit([&](Message& unit) {
            ran = true;
            for (const Random& random : changes) {
                test::change(unit, random);
            }
        });
        // Only an empty buffer that gets no memory at all does not run the function: main() has run edit() before.
        EXPECT(status.code() == (ran ? XErrc::ok : XErrc::no_memory));
        EXPECT(status.applied() == ran);
        EXPECT(ran || buffer.memory_bytes() == 0);
        if (ran) {
            for (const Random& random : changes) {
                test::change(model, random);
            }
        }
    }
    bool take(lib::XStatus status, const Model& from) {
        EXPECT(status.code() == XErrc::ok || status.code() == XErrc::no_memory);
        if (status) {
            model = from;
        }
        return bool(status);
    }
    // Everything that does not need memory from the heap.
    void read() {
        const checker::Value content = test::content_of(model);
        EXPECT(test::content_in(buffer) == content);
        std::vector<std::byte> room(buffer.pack_room());
        const lib::XWire wire = buffer.pack_into(room);
        EXPECT(wire);
        const auto view = Untrusted(test::LARGE_LIMIT).template view<Message>(wire);
        EXPECT(view && test::content_of(*view) == content);
        EXPECT(buffer.size_bytes() >= wire.size());
    }
    void borrow() {
        const lib::XWire wire = buffer.borrow();
        EXPECT(wire || wire.status().code() == XErrc::no_memory);
        if (wire) {
            EXPECT(wire.size() == buffer.size_bytes());
            test::verify_image<Message>(test::text_of(wire), test::content_of(model));
        }
    }
};

// The first edit() of a thread takes memory for itself and three more inside it. The next one inside them needs some too. Each
// reports it if there is none, does not run the function, and works the next time.
template <class Message>
void scopes_inside() {
    std::vector<Pair<Message>> pairs(6);
    const std::function<void(std::size_t, std::size_t)> scope = [&](std::size_t i, std::size_t most) {
        bool ran = false;
        const lib::XStatus status = pairs[i].buffer.edit([&](Message& unit) {
            ran = true;
            unit.level += 1;
            if (i + 1 != pairs.size()) {
                scope(i + 1, most);
            }
            unit.level += 1;
        });
        const bool has_memory = i < most;
        EXPECT(status.code() == (has_memory ? XErrc::ok : XErrc::no_memory));
        EXPECT(ran == has_memory && status.applied() == ran);
        pairs[i].model.level += ran ? 2 : 0;
    };
    for (Pair<Message>& pair : pairs) {
        EXPECT(pair.buffer.reserve(1000));
    }
    for (const std::size_t most : {std::size_t{0}, pairs.size(), std::size_t{4}, pairs.size()}) {
        test::gNoMemory = most != pairs.size();
        scope(0, most);
        test::gNoMemory = false;
        for (Pair<Message>& pair : pairs) {
            test::verify(pair.buffer, pair.model);
        }
    }
}

// The first edit() of a thread, of a buffer that is empty: there is memory for the content, but not for the scope.
template <class Message>
void only_the_content() {
    Pair<Message> pair;
    test::fail_at(1);
    bool ran = false;
    EXPECT(pair.buffer.edit([&](Message&) { ran = true; }).code() == XErrc::no_memory && !ran);
    EXPECT(test::gAllocations == 2 && pair.buffer.memory_bytes() != 0);
    test::gFailAt = -1;
    pair.borrow();
    pair.edit({Random(1), Random(2)});
    test::verify(pair.buffer, pair.model);
}

// The same calls every time. fail_at() makes the first, the second, ... allocation fail.
template <class Message>
void script() {
    Pair<Message> first, second;
    Random random(3);
    const auto changes = [&](int count) {
        std::vector<Random> result;
        while (count-- != 0) {
            result.emplace_back(random());
        }
        return result;
    };
    first.edit(changes(30));
    first.edit(changes(60));
    first.edit(changes(5));
    first.read();
    first.borrow();
    const std::string message = test::packed(first.buffer);
    second.take(Untrusted(test::LARGE_LIMIT).load(second.buffer, message), first.model);
    second.edit(changes(40));
    second.borrow();
    const Model before = first.model;
    if (auto incoming = Trusted(test::LARGE_LIMIT).prepare(first.buffer, message.size() + 1000)) {
        std::copy(message.begin(), message.end(), reinterpret_cast<char*>(incoming.data()));
        first.model = {};
        first.take(incoming.commit(first.buffer, message.size()), before);
    } else {
        EXPECT(incoming.status().code() == XErrc::no_memory);
    }
    first.edit(changes(20));
    first.take(first.buffer.copy_from(second.buffer), second.model);
    const lib::XStatus reserved = second.buffer.reserve(200000);
    EXPECT(reserved || reserved.code() == XErrc::no_memory);
    second.edit(changes(30));
    first.edit(changes(20));
    first.take(first.buffer.clear(), {});
    first.edit(changes(10));
    Pair<Message> third;
    third.edit(changes(20));
    third.borrow();
    third.edit(changes(60));
    third.borrow();
    third.take(third.buffer.copy_from(second.buffer), second.model);
    third.edit(changes(40));
    // With memory again.
    test::gFailAt = -1;
    first.edit(changes(1));
    test::verify(first.buffer, first.model);
    test::verify(second.buffer, second.model);
    test::verify(third.buffer, third.model);
}

template <class Message>
void every_allocation() {
    lib::set_memory_handler(&gives_memory);
    long number = 0;
    for (;; ++number) {
        test::gWhere = "allocation " + std::to_string(number) + (test::IS_MARKED<Message> ? ", marked" : "");
        test::fail_at(number);
        script<Message>();
        if (test::gAllocations <= number || test::gFailures != 0) {
            break;  // there were not so many
        }
    }
    EXPECT_THAT(number > 10, "the script allocates too little to test anything");
    test::gFailAt = -1;
    test::gWhere.clear();
    lib::set_memory_handler(nullptr);
}

// The heap is empty at random times, also in the middle of an edit(). The handler brings it back.
template <class Message>
void random_outages(std::uint64_t seed, int scopes) {
    lib::set_memory_handler(&gives_memory);
    Random random(seed);
    std::vector<Pair<Message>> pairs(3);
    int refused = 0, in_pieces = 0;
    gCalls = 0;
    for (int i = 0; i != scopes && test::gFailures == 0; ++i) {
        test::gWhere = "scope " + std::to_string(i) + (test::IS_MARKED<Message> ? ", marked" : "");
        test::gNoMemory = random() % 3 != 0;
        auto& pair = pairs[random() % pairs.size()];
        auto& other = pairs[random() % pairs.size()];
        std::vector<Random> changes;
        for (std::uint64_t n = random() % 12; n != 0; --n) {
            changes.emplace_back(random());
        }
        if (random() % 4 != 0) {
            pair.edit(changes);
        } else {
            // Content that is too large for the memory that the library keeps, and sometimes for its reserve.
            const std::string text(random() % (std::size_t{1} << (random() % 19)), 'x');
            const auto grow = [&](auto& unit) {
                unit.items.clear();
                unit.name = text;
                unit.name.append(unit.name);
                unit.rows.resize(text.size() % 100);
            };
            const lib::XStatus status = pair.buffer.edit(grow);
            EXPECT(status || status.code() == XErrc::no_memory);
            if (status) {
                grow(pair.model);
            }
        }
        pair.read();
        in_pieces += test::gNoMemory && pair.buffer.borrow().status().code() == XErrc::no_memory;
        switch (random() % 10) {
            case 0:
            case 1:
                pair.borrow();
                break;
            case 2:
                pair.take(pair.buffer.copy_from(other.buffer), Model(other.model));
                break;
            case 3:
                pair.take(Untrusted(test::LARGE_LIMIT).load(pair.buffer, test::packed(other.buffer)), Model(other.model));
                break;
            case 4: {
                const lib::XStatus status = pair.buffer.reserve(random() % 300000);
                EXPECT(status || status.code() == XErrc::no_memory);
                refused += !status;
                break;
            }
            case 5:
                if (random() % 2 == 0) {
                    pair.take(pair.buffer.clear(), {});
                } else {
                    pair = Pair<Message>();
                }
                break;
            case 6:
                std::swap(pair, other);
                break;
            case 7:
                test::gNoMemory = false;
                test::verify(pair.buffer, pair.model);
                break;
            default:
                break;
        }
        pair.read();
    }
    test::gNoMemory = false;
    for (auto& pair : pairs) {
        test::verify(pair.buffer, pair.model);
    }
    EXPECT_THAT(refused > 0 && gCalls > 0 && in_pieces > 0, std::to_string(refused) + " refused, " + std::to_string(gCalls) + " asked, " + std::to_string(in_pieces) + " in pieces");
    test::gWhere.clear();
    lib::set_memory_handler(nullptr);
}

// Who asks the handler, and when.
template <class Message>
void handler() {
    test::gWhere = test::IS_MARKED<Message> ? "handler, marked" : "handler";
    EXPECT(lib::set_memory_handler(&gives_memory) == nullptr);
    EXPECT(lib::set_memory_handler(&gives_memory) == &gives_memory);
    Pair<Message> pair, other;
    const auto fill = [](auto& unit) {
        unit.name = "a name that is longer than the record";
        unit.steps.resize(100);
    };
    EXPECT(pair.buffer.edit(fill));
    fill(pair.model);
    EXPECT(other.buffer.edit(fill));
    const std::string message = test::packed(pair.buffer);

    // An empty buffer: the function does not run, and the handler is not asked.
    gCalls = 0;
    {
        const test::NoMemory no_memory;
        lib::XBuffer<Message> empty;
        bool ran = false;
        const lib::XStatus status = empty.edit([&](Message&) { ran = true; });
        EXPECT(status.code() == XErrc::no_memory && !status.applied() && !ran);
        EXPECT(empty.memory_bytes() == 0);
        EXPECT(test::content_in(empty) == test::content_of(test::EMPTY<Model>));
        EXPECT(empty.borrow());  // T{}, for which no memory is needed
        test::gNoMemory = false;
        EXPECT(empty.edit([&](Message&) { ran = true; }) && ran);
    }
    // Calls that report no_memory do not ask it either.
    {
        const test::NoMemory no_memory;
        lib::XBuffer<Message> empty;
        EXPECT(empty.reserve(100).code() == XErrc::no_memory);
        EXPECT(empty.copy_from(pair.buffer).code() == XErrc::no_memory);
        EXPECT(Trusted(10000).load(empty, message).code() == XErrc::no_memory);
        EXPECT(Untrusted(10000).load(empty, message).code() == XErrc::no_memory);
        EXPECT(Trusted(10000).prepare(empty, message.size()).status().code() == XErrc::no_memory);
        EXPECT(empty.memory_bytes() == 0);
    }
    EXPECT(gCalls == 0);

    // A little more content fits into the reserve. The content is then in pieces, which only borrow() minds.
    const auto little = [](auto& unit) { unit.steps.resize(5000); };
    {
        const test::NoMemory no_memory;
        EXPECT(pair.buffer.edit(little));
        little(pair.model);
        EXPECT(gCalls == 0);
        EXPECT(pair.buffer.borrow().status().code() == XErrc::no_memory);
        pair.read();
        EXPECT(pair.buffer.edit([](Message& unit) { unit.level = 6; }));
        pair.model.level = 6;
        pair.read();
    }
    EXPECT(gCalls == 0);
    test::verify(pair.buffer, pair.model);

    // More than that needs the handler. It runs before anything has changed.
    const auto much = [](auto& unit) { unit.steps.resize(100000); };
    {
        const test::NoMemory no_memory;
        EXPECT(pair.buffer.edit(much));
        much(pair.model);
        EXPECT(gCalls != 0);
    }
    test::verify(pair.buffer, pair.model);

    // An exception of the handler comes out of edit(), and the content is that before the operation.
    lib::set_memory_handler(&throws);
    const std::vector<std::function<void(Message&)>> growing{
        [](Message& unit) { unit.steps.resize(500000); },
        [](Message& unit) { unit.steps.reserve(500000); },
        [](Message& unit) { unit.steps.insert(unit.steps.begin(), unit.steps.begin(), unit.steps.end()); },
        [](Message& unit) { unit.steps.append(unit.steps); },
        [](Message& unit) { unit.steps.pop_back(); unit.steps.reserve(1000000); },
        [](Message& unit) { unit.name = std::string(200000, 'x'); },
        [](Message& unit) { unit.name.append(std::string(200000, 'x')); },
        [](Message& unit) { unit.lines.resize(100000); },
        [](Message& unit) { unit.bag.reserve(100000); },
        [](Message& unit) { unit.title.emplace() = std::string(200000, 'x'); },
    };
    for (std::size_t i = 0; i != growing.size(); ++i) {
        gCalls = 0;
        bool thrown = false;
        {
            const test::NoMemory no_memory;
            try {
                EXPECT(pair.buffer.edit([&](Message& unit) {
                    unit.level += 1;
                    growing[i](unit);
                }));
            } catch (const Thrown&) {
                thrown = true;
            }
        }
        EXPECT_THAT(thrown && gCalls == 1, "operation " + std::to_string(i));
        pair.model.level += 1;
        if (i == 4) {
            pair.model.steps.pop_back();   // it needs no memory
        }
        if (i == 9) {
            pair.model.title.emplace();
        }
        test::verify(pair.buffer, pair.model);
    }

    // try_resize() returns false instead, and does nothing.
    lib::set_memory_handler(&gives_memory);
    gCalls = 0;
    const std::size_t size = pair.model.steps.size();
    pair.buffer.set_limit(4 * size);
    EXPECT(pair.buffer.edit([&](Message& unit) {
        for (const std::size_t count : {2 * size + 1000, std::size_t{0x40000000}, std::size_t{0x7fffffff}, std::size_t{0x80000000},
                                        std::size_t{0xffffffff}, std::size_t{0xffffffff} + 1, std::size_t{0xffffffff} + 10,
                                        std::numeric_limits<std::size_t>::max() / 2 + 2, std::numeric_limits<std::size_t>::max()}) {
            if (count < size) {
                continue;  // a number of more than 32 bits on a 32-bit host
            }
            EXPECT(!unit.steps.try_resize(count));
            EXPECT(!unit.lines.try_resize(count));
            EXPECT(!unit.items.try_resize(count));
            EXPECT(!unit.rows.try_resize(count));
        }
        {
            const test::NoMemory no_memory;
            EXPECT(!unit.steps.try_resize(size + 60000));  // the limit would allow it
        }
        EXPECT(unit.steps.size() == size);
        EXPECT(unit.lines.try_resize(3) && unit.steps.try_resize(size - 1) && unit.rows.try_resize(0));
        EXPECT(unit.steps.try_resize(size + 1000));
    }));
    EXPECT(gCalls == 0);
    pair.model.lines.resize(3);
    pair.model.steps.resize(size - 1);
    pair.model.steps.resize(size + 1000);
    test::verify(pair.buffer, pair.model);
    lib::set_memory_handler(nullptr);
    test::gWhere.clear();
}

}  // namespace

int main(int argc, char** argv) {
#if TEST_HEAP && !TEST_ON_2X
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int scopes = static_cast<int>(test::argument(argc, argv, 2, 2000));
    using Unmarked = game::Unit<game::Lib>;
    using Marked = game::Unit<game::Marked>;
    // Each in a thread of its own, which has no memory left from what ran before.
    std::thread(handler<Unmarked>).join();
    std::thread(handler<Marked>).join();
    std::thread(only_the_content<Unmarked>).join();
    std::thread(only_the_content<Marked>).join();
    std::thread(scopes_inside<Unmarked>).join();
    std::thread(scopes_inside<Marked>).join();
    every_allocation<Unmarked>();
    every_allocation<Marked>();
    random_outages<Unmarked>(seed, scopes);
    random_outages<Marked>(seed, scopes);
#else
    (void)argc, (void)argv;
#endif
    return test::finish("test_no_memory");
}
