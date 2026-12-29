// Running out of memory: every allocation of the library fails once, then the heap is empty for longer times. No content is
// lost, every call that returns a status says no_memory, a change of the content asks the handler, and everything works again
// once there is memory. What happens without a handler is in test_ends_program.cpp.
//
//   test_no_memory [SEED [ROUNDS]]
#include "heap.hpp"
#include "random_change.hpp"
#include "verify.hpp"

#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

using game::Direct;
using lib::XErrc;
using test::LARGE_LIMIT;
using test::Random;
using test::Trusted;
using test::Untrusted;
using Model = game::Unit<game::Std>;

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

// While one exists, the 64 KB that the library has from the start are in use.
template <class Message>
class NoReserve {
public:
    NoReserve() {
        const bool before = std::exchange(test::gNoMemory, true);
        EXPECT(mUser.reserve(100));
        test::gNoMemory = before;
    }

private:
    lib::XBuffer<Message> mUser;
};

// A buffer and what is in it, with calls that report either their work or no_memory.
template <class Message>
struct Pair {
    lib::XBuffer<Message> buffer{LARGE_LIMIT};
    Model model{};

    void change(const std::vector<Random>& changes) {
        for (const Random& random : changes) {
            test::change(buffer, *buffer, random);
            test::change(Direct{}, model, random);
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
        const auto view = Untrusted(LARGE_LIMIT).template view<Message>(wire);
        EXPECT(view && test::content_in(view) == content);
        EXPECT(buffer.size_bytes() >= wire.size());
    }
    bool borrow() {
        const lib::XWire wire = buffer.borrow();
        EXPECT(wire || wire.status().code() == XErrc::no_memory);
        if (wire) {
            EXPECT(wire.size() == buffer.size_bytes());
            test::verify_image<Message>(test::text_of(wire), test::content_of(model));
        }
        return bool(wire);
    }
    bool tidy() {
        const lib::XStatus status = buffer.tidy();
        EXPECT(status || status.code() == XErrc::no_memory);
        return bool(status);
    }
};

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
    first.change(changes(30));
    first.tidy();
    first.change(changes(60));
    first.borrow();
    first.change(changes(5));
    first.read();
    first.borrow();
    const std::string message = test::packed(first.buffer);
    second.take(Untrusted(LARGE_LIMIT).load(second.buffer, message), first.model);
    second.change(changes(40));
    second.borrow();
    const Model before = first.model;
    if (auto incoming = Trusted(LARGE_LIMIT).prepare(first.buffer, message.size() + 1000)) {
        std::copy(message.begin(), message.end(), reinterpret_cast<char*>(incoming.data()));
        first.model = {};
        first.take(incoming.commit(first.buffer, message.size()), before);
    } else {
        EXPECT(incoming.status().code() == XErrc::no_memory);
    }
    first.change(changes(20));
    first.take(first.buffer.copy_from(second.buffer), second.model);
    const lib::XStatus reserved = second.buffer.reserve(200000);
    EXPECT(reserved || reserved.code() == XErrc::no_memory);
    second.change(changes(30));
    first.change(changes(20));
    first.take(first.buffer.clear(), {});
    first.change(changes(10));
    Pair<Message> third;
    third.change(changes(20));
    third.borrow();
    third.change(changes(60));
    third.tidy();
    third.borrow();
    third.take(third.buffer.copy_from(second.buffer), second.model);
    third.change(changes(40));
    // With memory again.
    test::gFailAt = -1;
    first.change(changes(1));
    test::verify(first.buffer, first.model);
    test::verify(second.buffer, second.model);
    test::verify(third.buffer, third.model);
}

// Once with the 64 KB of the library behind the heap, once without them.
template <class Message>
void every_allocation() {
    lib::set_memory_handler(&gives_memory);
    long number = 0;
    for (;; ++number) {
        test::gWhere = "allocation " + std::to_string(number) + (test::IS_MARKED<Message> ? ", marked" : "");
        test::fail_at(number);
        script<Message>();
        if (test::gAllocations <= number || test::gFailures != 0) {
            break;   // there were not so many
        }
        test::gFailAt = -1;
        const NoReserve<Message> no_reserve;
        test::fail_at(number);
        script<Message>();
    }
    EXPECT_THAT(number > 10, "the script allocates too little to test anything");
    test::gFailAt = -1;
    test::gWhere.clear();
    lib::set_memory_handler(nullptr);
}

// The heap is empty at random times, also between two changes. The handler brings it back.
template <class Message>
void random_outages(std::uint64_t seed, int rounds) {
    lib::set_memory_handler(&gives_memory);
    Random random(seed);
    std::vector<Pair<Message>> pairs(3);
    int refused = 0, in_pieces = 0;
    gCalls = 0;
    for (int i = 0; i != rounds && test::gFailures == 0; ++i) {
        test::gWhere = "round " + std::to_string(i) + (test::IS_MARKED<Message> ? ", marked" : "");
        test::gNoMemory = random() % 3 != 0;
        auto& pair = pairs[random() % pairs.size()];
        auto& other = pairs[random() % pairs.size()];
        if (random() % 4 != 0) {
            std::vector<Random> changes;
            for (std::uint64_t n = random() % 12; n != 0; --n) {
                changes.emplace_back(random());
            }
            pair.change(changes);
        } else {
            // Content that is too large for the memory that the buffer has, and sometimes for the reserve of the library.
            const std::string text(random() % (std::size_t{1} << (random() % 19)), 'x');
            const auto grow = [&](auto&& in, auto& unit) {
                in[unit.items].clear();
                in[unit.name] = text;
                in[unit.name].append(in[unit.name]);
                in[unit.rows].resize(text.size() % 100);
            };
            grow(pair.buffer, *pair.buffer);
            grow(Direct{}, pair.model);
        }
        pair.read();
        const bool no_memory = test::gNoMemory;
        in_pieces += !pair.tidy() && no_memory;
        switch (random() % 10) {
            case 0:
            case 1:
                pair.borrow();
                break;
            case 2:
                pair.take(pair.buffer.copy_from(other.buffer), Model(other.model));
                break;
            case 3:
                pair.take(Untrusted(LARGE_LIMIT).load(pair.buffer, test::packed(other.buffer)), Model(other.model));
                break;
            case 4: {
                const lib::XStatus status = pair.buffer.reserve(random() % 300000);
                EXPECT(status || status.code() == XErrc::no_memory);
                refused += !status;
                break;
            }
            case 5:
                if (random() % 2 == 0) {
                    EXPECT(pair.take(pair.buffer.clear(), {}));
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
    EXPECT_THAT(refused > 0 && gCalls > 0 && in_pieces > 0,
                std::to_string(refused) + " refused, " + std::to_string(gCalls) + " asked, " + std::to_string(in_pieces) +
                    " in pieces");
    test::gWhere.clear();
    lib::set_memory_handler(nullptr);
}

template <class In, class U>
void fill(In&& in, U& unit) {
    in[unit.name] = "a name that is longer than its handle";
    in[unit.steps].resize(100);
}

// Who asks the handler, and when.
template <class Message>
void handler() {
    test::gWhere = test::IS_MARKED<Message> ? "handler, marked" : "handler";
    EXPECT(lib::set_memory_handler(&gives_memory) == nullptr);
    EXPECT(lib::set_memory_handler(&gives_memory) == &gives_memory);
    Pair<Message> pair;
    fill(pair.buffer, *pair.buffer);
    fill(Direct{}, pair.model);
    const std::string message = test::packed(pair.buffer);
    gCalls = 0;

    // The first memory of an empty buffer comes from the reserve, and of the next one from the handler. Reading takes none.
    {
        const test::NoMemory no_memory;
        lib::XBuffer<Message> one, two;
        EXPECT(std::as_const(one)->level == 0 && one.borrow() && one.tidy() && one.clear());
        EXPECT(one.memory_bytes() == 0);
        one->level = 1;
        EXPECT(gCalls == 0);
        EXPECT(std::as_const(two)->level == 0 && two.borrow() && two.tidy() && two.clear());
        two->level = 2;
        EXPECT(gCalls == 1 && one->level == 1 && two->level == 2);
    }
    // Calls that report no_memory do not ask it, and change nothing.
    gCalls = 0;
    {
        const NoReserve<Message> no_reserve;
        const test::NoMemory no_memory;
        lib::XBuffer<Message> empty;
        EXPECT(empty.reserve(100).code() == XErrc::no_memory);
        EXPECT(empty.copy_from(pair.buffer).code() == XErrc::no_memory);
        EXPECT(Trusted(10000).load(empty, message).code() == XErrc::no_memory);
        EXPECT(Untrusted(10000).load(empty, message).code() == XErrc::no_memory);
        EXPECT(Trusted(10000).prepare(empty, message.size()).status().code() == XErrc::no_memory);
        EXPECT(empty.memory_bytes() == 0);
        EXPECT(pair.buffer.reserve(100000).code() == XErrc::no_memory);
        pair.read();
        EXPECT(gCalls == 0);
    }

    // A little more content fits into the reserve. The content is then in pieces, which only borrow() and tidy() mind.
    {
        const test::NoMemory no_memory;
        const auto little = [](auto&& in, auto& unit) { in[unit.steps].resize(5000); };
        little(pair.buffer, *pair.buffer);
        little(Direct{}, pair.model);
        EXPECT(!pair.borrow() && !pair.tidy());
        pair.read();
        pair.buffer->level = 6;
        pair.model.level = 6;
        pair.read();
    }
    EXPECT(gCalls == 0);
    test::verify(pair.buffer, pair.model);

    // More than that needs the handler.
    {
        const test::NoMemory no_memory;
        const auto much = [](auto&& in, auto& unit) { in[unit.steps].resize(100000); };
        much(pair.buffer, *pair.buffer);
        much(Direct{}, pair.model);
        EXPECT(gCalls != 0);
    }
    test::verify(pair.buffer, pair.model);
    lib::set_memory_handler(nullptr);
    test::gWhere.clear();
}

// An exception of the handler comes out of the operation, and the content is as it was before.
template <class In, class U>
void much_content(In&& in, U& unit) {
    const std::string text(20000, 'x');
    in[unit.name] = text;
    in[unit.steps].resize(10000);
    in[unit.lines].resize(2000);
    in[in[unit.lines][3]] = text;
    for (std::uint32_t i = 0; i != 500; ++i) {
        in[in[unit.bag][i].name] = "a name in the bag, number " + std::to_string(i);
        in[unit.notes]["note number " + std::to_string(i)] = 5;
    }
    for (int i = 0; i != 2000; ++i) {
        in[unit.counts][static_cast<std::int16_t>(i)] = i;
    }
    for (std::uint32_t i = 0; i != 300; ++i) {
        in[unit.items].emplace_back().id = i;
    }
    in[in[unit.items][1].marks].resize(10000);
    in[in[unit.items][1].name] = "with many marks";
    in[in[unit.items][2].name] = "will have another content";
}
template <class M>
void reserve(M&& map, std::size_t count) {
    if constexpr (requires { map.reserve(count); }) {   // std::map has no such thing
        map.reserve(count);
    }
}
template <class In, class U>
void growing(int number, In&& in, U& unit) {
    static const std::string TEXT(20000, 't');
    static const std::vector<std::uint16_t> STEPS(15000, 7);
    static const std::vector<std::string> LINES(3000, "a line that does not fit into a handle");
    switch (number) {
        case 0: return in[unit.steps].resize(50000);
        case 1: return in[unit.steps].reserve(50000);
        case 2: return test::insert(in[unit.steps], 0, in[unit.steps]);
        case 3: return test::append(in[unit.steps], in[unit.steps]);
        case 4: return test::assign(in[unit.steps], STEPS);
        case 5: return void(in[unit.name] = TEXT + "0123456789");
        case 6: return void(in[unit.name].append(TEXT));
        case 7: return void(in[unit.name].append(in[unit.name]));
        case 8: return void(in[in[unit.lines][3]].append(TEXT));
        case 9: return in[unit.lines].resize(10000);
        case 10: return void(in[unit.lines].emplace_back(TEXT));
        case 11: return void(in[unit.lines].insert(test::position(in[unit.lines], 5), TEXT));
        case 12: return test::append(in[unit.lines], LINES);
        case 13: return test::assign(in[unit.lines], LINES);
        case 14: return test::insert(in[unit.lines], 7, LINES);
        case 15: return reserve(in[unit.bag], 10000);
        case 16: return reserve(in[unit.notes], 10000);
        case 17: return void(in[unit.notes][TEXT] = 9);
        case 18: return void(in[unit.title] = TEXT);
        case 19: return in.copy(in[unit.items][2], in, in[unit.items][1]);
        case 20: return in.copy(in[unit.lines][4], in, in[unit.lines][3]);
        case 21: return in.copy(in[unit.bag][7], in, in[unit.items][1]);
        case 22: return in[in[unit.items][0].marks].resize(10000);
        case 23: return in[unit.rows].resize(10000);
        case 24: return void(in[unit.tags[1]] = TEXT);
        // These only need memory in a message as it arrived, where nothing has room.
        case 25: return in[unit.steps].push_back(3);
        case 26: return void(in[unit.steps].insert(test::position(in[unit.steps], 9), std::uint16_t{3}));
        case 27: return void(in[unit.items].emplace_back());
        case 28: return void(test::emplace_at(in[unit.items], 4));
        case 29: return void(in[unit.lines].emplace_back());
        case 30: return void(in[unit.lines].emplace_back("a line that does not fit into a handle"));
        case 31: return void(in[unit.bag][10000]);
        case 32: return void(in[unit.counts][-7]);
        case 33: return void(in[unit.notes]["a new key, first of all"]);
        case 34: return void(in[unit.name].append("!"));
        default: return;
    }
}
inline constexpr int ONLY_AS_IT_ARRIVED = 25, GROWING = 35;

// These work without memory.
template <class In, class U>
void not_growing(In&& in, U& unit) {
    in[unit.bag].erase(17);
    in[unit.counts].erase(std::int16_t{17});
    in[unit.notes].erase("note number 17");
    for (std::uint32_t i = 0; i < 500; i += 5) {
        in[unit.bag].erase(i);
    }
    test::remove_if(in[unit.items], [](const auto& item) { return item.id % 5 == 3; });
    in[unit.steps].pop_back();
    in[unit.steps].resize(17);
    in[unit.steps].push_back(3);   // there is room now
    test::erase_at(in[unit.lines], 5);
    in[in[unit.lines][3]] = "less than before";
    in[in[unit.lines][9]] = "seven c";
    in[unit.name] = "a shorter name than before";
    in[in[unit.items][1].marks].clear();
    std::swap(in[unit.items][1], in[unit.items][2]);
    in[unit.title].reset();
    in[unit.rows].clear();
    unit.place = {};
}

template <class Message>
void exceptions() {
    lib::set_memory_handler(&throws);
    Pair<Message> source;
    much_content(source.buffer, *source.buffer);
    much_content(Direct{}, source.model);
    const checker::Value before = test::content_of(source.model);
    const std::string message = test::packed(source.buffer);
    const NoReserve<Message> no_reserve;
    for (const bool as_it_arrived : {false, true}) {
        for (int i = 0; i != (as_it_arrived ? GROWING : ONLY_AS_IT_ARRIVED); ++i) {
            test::gWhere = "operation " + std::to_string(i) + (as_it_arrived ? ", as it arrived" : "") +
                           (test::IS_MARKED<Message> ? ", marked" : "");
            Pair<Message> pair;   // without any room behind its content
            if (as_it_arrived) {
                EXPECT(pair.buffer.reserve(message.size()));
                EXPECT(Trusted(LARGE_LIMIT).load(pair.buffer, message));
            } else {
                much_content(pair.buffer, *pair.buffer);
                EXPECT(pair.buffer.reserve(pair.buffer.size_bytes()));
            }
            EXPECT(pair.buffer.memory_bytes() < pair.buffer.size_bytes() + 1000);
            gCalls = 0;
            bool thrown = false;
            {
                const test::NoMemory no_memory;
                try {
                    growing(i, pair.buffer, *pair.buffer);
                } catch (const Thrown&) {
                    thrown = true;
                }
            }
            EXPECT_THAT(thrown && gCalls == 1, std::to_string(gCalls));
            if (thrown) {
                EXPECT(test::content_in(pair.buffer) == before);
                test::verify_image<Message>(test::borrowed(pair.buffer), before);
                growing(i, pair.buffer, *pair.buffer);   // with memory it works
            }
            pair.model = source.model;
            growing(i, Direct{}, pair.model);
            test::verify(pair.buffer, pair.model);
        }
    }

    test::gWhere = test::IS_MARKED<Message> ? "not growing, marked" : "not growing";
    for (const bool as_it_arrived : {false, true}) {
        Pair<Message> pair;
        EXPECT(as_it_arrived ? Trusted(LARGE_LIMIT).load(pair.buffer, message) : pair.buffer.copy_from(source.buffer));
        pair.model = source.model;
        gCalls = 0;
        const test::NoMemory no_memory;
        not_growing(pair.buffer, *pair.buffer);
        EXPECT(gCalls == 0);
        test::gNoMemory = false;
        not_growing(Direct{}, pair.model);
        test::verify(pair.buffer, pair.model);
    }

    // Between two messages. The record that was taken out stays with its XTaken, and can go back.
    test::gWhere = test::IS_MARKED<Message> ? "two messages, marked" : "two messages";
    Pair<Message> target;
    fill(target.buffer, *target.buffer);
    fill(Direct{}, target.model);
    EXPECT(target.buffer.borrow());
    auto taken = source.buffer[source.buffer->items].extract(source.buffer[source.buffer->items].begin() + 1);
    for (int i = 0; i != 3; ++i) {
        const test::NoMemory no_memory;
        bool thrown = false;
        gCalls = 0;
        try {
            switch (i) {
                case 0:
                    target.buffer[target.buffer->items].push_back(std::move(taken));
                    break;
                case 1:
                    target.buffer[target.buffer->items].insert(target.buffer[target.buffer->items].begin(), std::move(taken));
                    break;
                default:
                    target.buffer.copy(target.buffer->bag, source.buffer, source.buffer->bag);
            }
        } catch (const Thrown&) {
            thrown = true;
        }
        EXPECT(thrown && gCalls == 1);
        target.read();
    }
    auto&& items = source.buffer[source.buffer->items];
    items.insert(items.begin() + 1, std::move(taken));
    test::verify(target.buffer, target.model);
    EXPECT(test::content_in(source.buffer) == before);
    test::verify_image<Message>(test::borrowed(source.buffer), before);
    lib::set_memory_handler(nullptr);
    test::gWhere.clear();
}

// try_resize() returns false instead, and does nothing.
template <class Message>
void counts_from_outside() {
    lib::set_memory_handler(&gives_memory);
    gCalls = 0;
    Pair<Message> pair;
    constexpr std::size_t SIZE = 100000;
    pair.buffer[pair.buffer->steps].resize(SIZE);
    pair.model.steps.resize(SIZE);
    pair.buffer.set_limit(4 * SIZE);
    Message& unit = *pair.buffer;
    auto&& steps = pair.buffer[unit.steps];
    for (const std::size_t count : {2 * SIZE + 1000, std::size_t{0x40000000}, std::size_t{0x7fffffff}, std::size_t{0x80000000},
                                    std::size_t{0xffffffff}, std::size_t{0xffffffff} + 1, std::size_t{0xffffffff} + 10,
                                    std::numeric_limits<std::size_t>::max() / 2 + 2, std::numeric_limits<std::size_t>::max()}) {
        if (count < SIZE) {
            continue;   // a number of more than 32 bits on a 32-bit host
        }
        EXPECT(!steps.try_resize(count));
        EXPECT(!pair.buffer[unit.lines].try_resize(count));
        EXPECT(!pair.buffer[unit.items].try_resize(count));
        EXPECT(!pair.buffer[unit.rows].try_resize(count));
    }
    {
        const test::NoMemory no_memory;
        EXPECT(!steps.try_resize(SIZE + 90000));   // the limit would allow it
    }
    EXPECT(steps.size() == SIZE);
    EXPECT(pair.buffer[unit.lines].try_resize(3) && steps.try_resize(SIZE - 1) && pair.buffer[unit.rows].try_resize(0));
    EXPECT(steps.try_resize(SIZE + 1000));
    EXPECT(gCalls == 0);
    pair.model.lines.resize(3);
    pair.model.steps.resize(SIZE - 1);
    pair.model.steps.resize(SIZE + 1000);
    test::verify(pair.buffer, pair.model);
    lib::set_memory_handler(nullptr);
}

template <class Message>
void all(std::uint64_t seed, int rounds) {
    handler<Message>();
    exceptions<Message>();
    counts_from_outside<Message>();
    every_allocation<Message>();
    random_outages<Message>(seed, rounds);
}

}  // namespace

int main(int argc, char** argv) {
#if TEST_HEAP
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int rounds = static_cast<int>(test::argument(argc, argv, 2, 2000));
    all<game::Unit<game::Lib>>(seed, rounds);
    all<game::Unit<game::Marked>>(seed, rounds);
#else
    (void)argc, (void)argv;
#endif
    return test::finish("test_no_memory");
}
