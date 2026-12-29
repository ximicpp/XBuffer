// transact() with names as fine as they can be: single fields, single elements, keys. A committed transaction leaves the content
// that the same changes give in std containers. One that is refused, throws, goes over the limit or gets no memory leaves the
// message byte for byte as it was, and its change numbers too.
//
//   test_transactions [SEED [ROUNDS]]
#include "heap.hpp"
#include "random_transaction.hpp"
#include "verify.hpp"

#include <xbuffer/ext/transact.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace {

using lib::XErrc;
using test::Random;
using Model = game::Unit<game::Std>;

struct Thrown {};

[[maybe_unused]] bool gives_memory(std::size_t) {
    test::gNoMemory = false;
    return true;
}

// The bytes as they are, without the borrow() that would lay them out anew. Not in a debug build, which keeps dead blocks for a
// while and gives them back when the transaction begins.
template <class Message>
std::string raw(const lib::XBuffer<Message>& buffer) {
    const lib::image::Space& space = lib::image::space_of(buffer);
    return space.ledger != nullptr || space.pieces != nullptr ? "" : std::string(reinterpret_cast<const char*>(space.windows.first), space.end);
}
struct Numbers {
    explicit Numbers(const lib::image::Space& space)
        : change(static_cast<std::uint64_t>(space.change)), base(static_cast<std::uint64_t>(space.base)),
          enter(static_cast<std::uint32_t>(space.enter)), end(space.end), dead(space.dead) {}
    bool operator==(const Numbers&) const = default;
    std::string text() const {
        return "change " + std::to_string(change) + " base " + std::to_string(base) + " enter " + std::to_string(enter) + " end " +
               std::to_string(end) + " dead " + std::to_string(dead);
    }
    std::uint64_t change, base;
    std::uint32_t enter, end, dead;
};
template <class Message>
Numbers numbers(const lib::XBuffer<Message>& buffer) {
    return Numbers(lib::image::space_of(buffer));
}

template <class Message>
class Transactions {
public:
    explicit Transactions(std::uint64_t seed) : mRandom(seed) {}

    void run(int rounds) {
        lib::set_memory_handler(&gives_memory);
        for (int i = 0; i != rounds && test::gFailures == 0; ++i) {
            test::gWhere = "round " + std::to_string(i) + (test::IS_MARKED<Message> ? ", marked" : "");
            round();
        }
        test::gNoMemory = false;
        test::gWhere.clear();
        lib::set_memory_handler(nullptr);
        EXPECT_THAT(mPutBack > rounds / 10 && mOverLimit > 0,
                    std::to_string(mPutBack) + " put back, " + std::to_string(mOverLimit) + " over the limit");
        EXPECT_THAT(mWithoutMemory > 0 || !TEST_HEAP, "no transaction was without memory");
    }

private:
    enum class End { commit, refuse, throws, limit, no_memory };

    static std::size_t compact_size(const Model& model) {
        static const checker::Message TYPE = game::unit_type();
        return checker::pack(TYPE, 0, test::content_of(model)).size();
    }

    void round() {
        const End end = static_cast<End>(mRandom() % (TEST_HEAP ? 5 : 4));
        const bool in_pieces = end == End::no_memory || mRandom() % 4 == 0;
        std::string image;
        if (in_pieces) {   // the transaction has to join them
            const auto grow = [](auto&& in, auto& unit) {
                const std::size_t size = in[unit.steps].size();
                in[unit.steps].resize(size > 8000 ? 10 : size + 4000);
            };
            grow(game::Direct{}, mModel);
            grow(mBuffer, *mBuffer);
        } else {
            image = test::borrowed(mBuffer);
        }
        std::vector<Random> changes;
        for (std::uint64_t n = 1 + mRandom() % 6; n != 0; --n) {
            changes.emplace_back(mRandom());
        }
        const Model before = mModel;
        std::vector<std::size_t> expected, returned;
        game::Direct direct;
        for (const Random& random : changes) {
            test::ModelWriter writer;
            expected.push_back(test::change_named(direct, writer, std::as_const(mModel), random));
        }
        XErrc right = end == End::refuse || end == End::throws ? XErrc::refused : XErrc::ok;
        if (end == End::limit) {
            const std::size_t was = compact_size(before), is = compact_size(mModel);
            const std::size_t limit = was + 64 - mRandom() % 128;
            mBuffer.set_limit(limit);
            right = is <= limit || is <= was ? XErrc::ok : XErrc::over_limit;
        }
        const std::string bytes = raw(mBuffer);
        const Numbers old = numbers(mBuffer);
        XErrc code = XErrc::refused;
        bool thrown = false, ran = false;
        void* const last = end == End::no_memory ? lib::image::take_reserve(1) : nullptr;   // the library's own last 64 KB
        test::gNoMemory = end == End::no_memory;
        try {
            code = transact(mBuffer, [&](const Message& unit, lib::XWriter& writer) {
                       ran = true;
                       for (const Random& random : changes) {
                           returned.push_back(test::change_named(mBuffer, writer, unit, random));
                       }
                       if (end == End::throws) {
                           throw Thrown{};
                       }
                       return end != End::refuse;
                   }).code();
        } catch (const Thrown&) {
            thrown = true;
        }
        test::gNoMemory = false;
        if (last != nullptr) {
            lib::image::give_to_heap(last);
        }
        mBuffer.set_limit(test::LARGE_LIMIT);
        EXPECT(thrown == (end == End::throws));
        if (end == End::no_memory && code == XErrc::no_memory) {
            ++mWithoutMemory;
            right = XErrc::no_memory;
        }
        EXPECT(code == right);
        EXPECT(returned == expected || !ran);
        if (right != XErrc::ok) {
            ++mPutBack;
            mOverLimit += right == XErrc::over_limit;
            mModel = before;
            EXPECT_THAT(bytes.empty() || raw(mBuffer) == bytes, test::difference(raw(mBuffer), bytes));
            // An empty buffer keeps the memory that it took.
            EXPECT_THAT(bytes.empty() || numbers(mBuffer) == old || old.enter == static_cast<std::uint32_t>(lib::image::EMPTY_BUFFER),
                        old.text() + ", now " + numbers(mBuffer).text());
            EXPECT(in_pieces || test::borrowed(mBuffer) == image);
        } else {
            EXPECT(numbers(mBuffer).change != old.change && numbers(mBuffer).base != old.base);
        }
        test::verify(mBuffer, mModel);
        // Now and then a change outside, a new layout, or a content that starts again.
        switch (mRandom() % 16) {
            case 0: {
                const Random random(mRandom());
                test::change(mBuffer, *mBuffer, random);
                test::change(direct, mModel, random);
                break;
            }
            case 1:
                EXPECT(test::Untrusted(test::LARGE_LIMIT).load(mBuffer, test::packed(mBuffer)));
                break;
            case 2:
                EXPECT(mBuffer.reserve(mRandom() % 50000));
                break;
            case 3:
                if (mRandom() % 4 == 0) {
                    mBuffer = lib::XBuffer<Message>(test::LARGE_LIMIT);
                    mModel = {};
                }
                break;
            default:
                break;
        }
    }

    Random mRandom;
    lib::XBuffer<Message> mBuffer{test::LARGE_LIMIT};
    Model mModel{};
    int mPutBack = 0, mWithoutMemory = 0, mOverLimit = 0;
};

// ---------------------------------------------------------------- memory

// Without memory to note down what is dead a transaction cannot succeed: nobody would find these blocks again.
template <class Message>
void dead_without_memory() {
    lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
    Model model{};
    for (std::uint32_t i = 0; i != 300; ++i) {
        buffer[buffer[buffer->items].emplace_back().name] = "a name that needs a block of its own";
        model.items.emplace_back().name = "a name that needs a block of its own";
    }
    const std::string image = test::borrowed(buffer);
    const auto clear = [&](const Message&, lib::XWriter&) {
        buffer->level = 1;   // the whole message is saved, and nothing else needs memory
        void* const last = lib::image::take_reserve(1);
        {
            const test::NoMemory none;
            buffer[buffer->items].clear();
        }
        lib::image::give_to_heap(last);
        return true;
    };
    EXPECT(transact(buffer, clear).code() == XErrc::no_memory);
    EXPECT(test::borrowed(buffer) == image);
    test::verify(buffer, model);
}

// Every allocation of a transaction fails once; the handler helps where it is asked.
template <class Message>
void every_allocation() {
    lib::set_memory_handler(&gives_memory);
    Random random(11);
    std::vector<Random> start, changes;
    for (int i = 0; i != 40; ++i) {
        start.emplace_back(random());
        changes.emplace_back(random());
    }
    lib::XBuffer<Message> source(test::LARGE_LIMIT);
    game::Direct direct;
    Model model{};
    for (const Random& each : start) {
        test::change(source, *source, each);
        test::change(direct, model, each);
    }
    Model after = model;
    for (const Random& each : changes) {
        test::ModelWriter writer;
        test::change_named(direct, writer, std::as_const(after), each);
    }
    for (const bool keep : {true, false}) {
        for (long number = 0;; ++number) {
            test::gWhere = "allocation " + std::to_string(number) + (keep ? "" : ", refused");
            lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
            EXPECT(buffer.copy_from(source));
            const std::string image = test::borrowed(buffer);
            test::fail_at(number);
            const XErrc code = transact(buffer, [&](const Message& unit, lib::XWriter& writer) {
                                   for (const Random& each : changes) {
                                       test::change_named(buffer, writer, unit, each);
                                   }
                                   return keep;
                               }).code();
            const bool failed = test::gAllocations > number;
            test::gFailAt = -1;
            EXPECT(code == XErrc::no_memory || code == (keep ? XErrc::ok : XErrc::refused));
            if (code != XErrc::ok) {
                EXPECT(test::borrowed(buffer) == image);
            }
            test::verify(buffer, code == XErrc::ok ? after : model);
            if (!failed || test::gFailures != 0) {
                break;
            }
        }
    }
    lib::set_memory_handler(nullptr);
    test::gWhere.clear();
}

// The handler throws. The program can catch that inside the transaction and go on; whatever it does then, putting back works.
template <class Message>
void a_handler_throws() {
    lib::set_memory_handler([](std::size_t) -> bool { throw Thrown{}; });
    void* const last = lib::image::take_reserve(1);   // the library's own last 64 KB, which would help
    Random random(12);
    lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
    game::Direct direct;
    Model model{};
    for (int i = 0; i != 60; ++i) {
        const Random each(random());
        test::change(buffer, *buffer, each);
        test::change(direct, model, each);
    }
    const std::string image = test::borrowed(buffer);
    int caught = 0;
    for (int round = 0; round != 60; ++round) {
        test::gWhere = "round " + std::to_string(round) + ", the handler throws";
        std::vector<Random> changes;
        for (int i = 0; i != 30; ++i) {
            changes.emplace_back(random());
        }
        EXPECT(transact(buffer, [&](const Message& unit, lib::XWriter& writer) {
                   for (const Random& each : changes) {
                       test::gNoMemory = random() % 3 == 0;
                       try {
                           test::change_named(buffer, writer, unit, each);
                       } catch (const Thrown&) {
                           ++caught;
                       }
                       test::gNoMemory = false;
                   }
                   return false;
               }).code() == XErrc::refused);
        EXPECT(test::borrowed(buffer) == image);
        test::verify(buffer, model);
    }
    EXPECT_THAT(last != nullptr && caught > 20, std::to_string(caught));
    lib::image::give_to_heap(last);
    lib::set_memory_handler(nullptr);
    test::gWhere.clear();
}

// The function catches what the handler throws, goes on and succeeds. A change that has ended in the middle because the old bytes
// could not be saved must not stay: then transact() says no_memory and puts everything back.
template <class Message>
void a_handler_throws_and_it_goes_on() {
    lib::set_memory_handler([](std::size_t) -> bool { throw Thrown{}; });
    void* const last = lib::image::take_reserve(1);
    Random random(7);
    int caught = 0, kept = 0, refused = 0;
    for (int round = 0; round != 100; ++round) {
        test::gWhere = "round " + std::to_string(round) + ", the handler throws and the function goes on";
        lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
        for (int i = 0; i != 60; ++i) {
            test::change(buffer, *buffer, Random(random()));
        }
        for (int again = 0; again != 4; ++again) {
            const std::string image = test::borrowed(buffer);
            const lib::XStatus status = transact(buffer, [&](const Message& unit, lib::XWriter& writer) {
                for (int i = 0; i != 30; ++i) {
                    const Random each(random());
                    test::gNoMemory = random() % 3 == 0;
                    try {
                        test::change_named(buffer, writer, unit, each, [](std::size_t change) {
                            test::gNoMemory = test::gNoMemory && !test::uses_the_buffer(change);
                        });
                    } catch (const Thrown&) {
                        ++caught;
                    }
                    test::gNoMemory = false;
                }
                return true;
            });
            ++(status ? kept : refused);
            EXPECT(status || (status.code() == XErrc::no_memory && test::borrowed(buffer) == image));
            test::verify_itself(buffer);
        }
    }
    EXPECT_THAT(last != nullptr && caught > 200 && kept > 50 && refused > 50,
                std::to_string(caught) + " " + std::to_string(kept) + " " + std::to_string(refused));
    lib::image::give_to_heap(last);
    lib::set_memory_handler(nullptr);
    test::gWhere.clear();
}

// The memory for the old bytes ends at each point of one change. What throws comes before the first byte of a container changes, so
// the function can go on reading.
template <class Message>
void a_change_without_memory_to_save() {
    lib::set_memory_handler([](std::size_t) -> bool { throw Thrown{}; });
    void* const last = lib::image::take_reserve(1);
    lib::XBuffer<Message> buffer(test::LARGE_LIMIT), other(test::LARGE_LIMIT);
    for (std::uint32_t i = 0; i != 8; ++i) {
        for (lib::XBuffer<Message>* const each : {&buffer, &other}) {
            lib::XBuffer<Message>& to = *each;
            to[to[to->bag][10 * i].name] = "a name that needs a block " + std::to_string(i);
            to[to->counts][static_cast<std::int16_t>(each == &other ? 3 * i : 5 * i)] = i;
        }
        auto& item = buffer[buffer->items].emplace_back();
        for (std::uint32_t n = 0; i % 2 == 0 && n != 40; ++n) {
            buffer[item.marks].push_back(n);
        }
    }
    buffer[buffer->bag].erase(40);   // its value is where the next one goes
    const checker::Value before = test::content_in(buffer);
    int caught[3] = {};
    for (int change = 0; change != 3; ++change) {
        for (int at = 0; at != 140; ++at) {
            const int saved = at / 2;   // entries of 16 bytes, and one of 24 or not: so the memory ends at each multiple of 8
            test::gWhere = "change " + std::to_string(change) + ", " + std::to_string(at) + " halves saved before";
            const std::string image = test::borrowed(buffer);
            const lib::XStatus status = transact(buffer, [&](const Message& unit, lib::XWriter& writer) {
                const lib::XConstSpace reading(writer);
                const std::uint32_t level = unit.level;
                if (at % 2 != 0) {
                    writer.write(unit.tags);
                }
                for (int i = 0; i != saved; ++i) {
                    writer.write(unit.level) = level;
                }
                const auto one = [&] {
                    if (change == 0) {
                        writer[unit.bag][15].id = 1;
                    } else if (change == 1) {
                        writer.copy(unit.counts, other, other->counts);
                    } else {
                        writer.copy(*reading[unit.items].begin(), writer, reading[unit.items].begin()[1]);   // which has no marks
                    }
                };
                test::gNoMemory = true;
                try {
                    one();
                } catch (const Thrown&) {
                    ++caught[change];
                    test::gNoMemory = false;
                    const bool same = test::content_of(reading, unit) == before;
                    EXPECT(same || change == 2);   // a record is copied one container after the other
                    one();
                }
                test::gNoMemory = false;
                static_cast<void>(test::content_of(reading, unit));
                return false;
            });
            EXPECT(status.code() == XErrc::refused);
            EXPECT(test::borrowed(buffer) == image);
            test::verify_itself(buffer);
        }
    }
    EXPECT(last != nullptr && caught[0] > 0 && caught[1] > 0 && caught[2] > 0);
    lib::image::give_to_heap(last);
    lib::set_memory_handler(nullptr);
    test::gWhere.clear();
}

// ---------------------------------------------------------------- one rule after the other

template <class In, class Unit>
void fill(In&& in, Unit& unit, std::uint32_t items) {
    in[unit.items].clear();
    for (std::uint32_t i = 0; i != items; ++i) {
        auto& item = in[unit.items].emplace_back();
        item.id = i;
        in[item.name] = "item number " + std::to_string(i);
        in[in[unit.bag][3 * i].name] = "in the bag";
        in[unit.counts][static_cast<std::int16_t>(i)] = i;
    }
}
template <class Message>
Model filled(lib::XBuffer<Message>& buffer, std::uint32_t items) {
    Model model{};
    fill(game::Direct{}, model, items);
    fill(buffer, *buffer, items);
    return model;
}

// While a transaction is open, all calls for the whole message say `busy`, and reading works.
template <class Message>
void inside() {
    lib::XBuffer<Message> buffer(test::LARGE_LIMIT), other(test::LARGE_LIMIT), empty(test::LARGE_LIMIT);
    Model model = filled(buffer, 20);
    const Model other_model = filled(other, 3);
    const std::string message = test::packed(other);
    const std::string image = test::borrowed(other);
    auto incoming = test::Untrusted(test::LARGE_LIMIT).prepare(empty, message.size());
    REQUIRE(incoming);
    std::copy_n(reinterpret_cast<const std::byte*>(message.data()), message.size(), incoming.data());
    const auto first = [](auto&& in, const auto& unit) {
        in[unit.name] = "changed before the calls";
        in.write(unit.level) += 1;
    };
    EXPECT(transact(buffer, [&](const Message& unit, lib::XWriter& writer) {
        first(writer, unit);
        first(test::ModelWriter{}, std::as_const(model));
        EXPECT(buffer.borrow().status().code() == XErrc::busy);
        std::string text = "earlier content";
        EXPECT(buffer.pack(text).code() == XErrc::busy);
        std::vector<std::byte> bytes(100000);
        EXPECT(buffer.pack_into(bytes).status().code() == XErrc::busy);
        EXPECT(transact(buffer, [](const Message&, lib::XWriter&) { return true; }).code() == XErrc::busy);
        EXPECT(test::Trusted(test::LARGE_LIMIT).load(buffer, image).code() == XErrc::busy);
        EXPECT(test::Untrusted(test::LARGE_LIMIT).load(buffer, message).code() == XErrc::busy);
        EXPECT(incoming.commit(buffer).code() == XErrc::busy);
        EXPECT(test::Trusted(test::LARGE_LIMIT).prepare(buffer, message.size()).status().code() == XErrc::busy);
        EXPECT(buffer.copy_from(other).code() == XErrc::busy);
        EXPECT(other.copy_from(buffer).code() == XErrc::busy);
        EXPECT(buffer.clear().code() == XErrc::busy);
        EXPECT(buffer.reserve(400).code() == XErrc::busy);
        EXPECT(buffer.limit() == test::LARGE_LIMIT && buffer.size_bytes() > 0 && buffer.memory_bytes() > 0);
        EXPECT(test::content_in(buffer) == test::content_of(model));
        // A record can be copied from here, and from there.
        writer.copy(unit.items, other, (*std::as_const(other)).items);
        return true;
    }));
    model.items = other_model.items;
    test::verify(buffer, model);
    test::verify(other, other_model);
}

// transact() refuses to make a message larger that is over its limit, and commits what makes it smaller.
template <class Message>
void limits() {
    lib::XBuffer<Message> buffer(4096);
    Model model = filled(buffer, 100);
    const std::string before = test::borrowed(buffer);
    EXPECT(buffer.borrow().status().code() == XErrc::over_limit);
    EXPECT(transact(buffer, [](const Message& unit, lib::XWriter& writer) {
               writer[unit.lines].emplace_back("one more line, longer than the record");
               return true;
           }).code() == XErrc::over_limit);
    EXPECT(test::borrowed(buffer) == before);
    EXPECT(transact(buffer, [](const Message& unit, lib::XWriter& writer) {
        writer[unit.items].erase(writer[unit.items].begin());
        writer.write(unit.level) = 4;
        return true;
    }));
    model.items.erase(model.items.begin());
    model.level = 4;
    test::verify(buffer, model);
    EXPECT(test::packed(buffer).size() > buffer.limit());
}

// Ten entries to a map of 1,000, in front of all others: what moves ten times is saved once, and comes back.
template <class Message>
void large_containers() {
    lib::XBuffer<Message> source(test::LARGE_LIMIT);
    Model model{};
    const auto start = [](auto&& in, auto& unit) {
        for (std::int16_t key = 0; key != 1000; ++key) {
            in[unit.counts][static_cast<std::int16_t>(key * 10)] = key;
            in[in[unit.bag][static_cast<std::uint32_t>(key) * 10].name] = "an item with a name";
            in[unit.steps].push_back(static_cast<std::uint16_t>(key));
        }
    };
    start(source, *source);
    start(game::Direct{}, model);
    const auto change = [](auto&& w, const auto& unit, Random& random) {
        const std::uint32_t number = static_cast<std::uint32_t>(random() % 10000);
        const std::int16_t key = static_cast<std::int16_t>(number);
        switch (random() % 6) {
            case 0:
                w[unit.counts][key] = key;
                break;
            case 1:
                w[unit.counts].erase(static_cast<std::int16_t>(key / 10 * 10));
                break;
            case 2:
                w[unit.bag][number].id = number;
                break;
            case 3:
                w[unit.bag].erase(number / 10 * 10);
                break;
            case 4:
                w[unit.steps].insert(w[unit.steps].begin() + number / 20, static_cast<std::uint16_t>(key));
                break;
            default:
                test::erase_at(w[unit.steps], number / 20);
        }
    };
    Random random(21);
    for (const bool room : {true, false}) {
        if (!room) {
            EXPECT(test::Trusted(test::LARGE_LIMIT).load(source, test::packed(source)));
        }
        for (int round = 0; round != 60; ++round) {
            test::gWhere = "round " + std::to_string(round) + (room ? "" : ", without room");
            const bool keep = round % 3 == 0;
            lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
            EXPECT(buffer.copy_from(source));
            const std::string image = test::borrowed(buffer);
            const Random same(random());
            Model after = model;
            EXPECT(transact(buffer, [&](const Message& unit, lib::XWriter& writer) {
                       Random each = same;
                       for (int i = 0; i != 30; ++i) {
                           change(writer, unit, each);
                       }
                       return keep;
                   }).code() == (keep ? XErrc::ok : XErrc::refused));
            if (keep) {
                Random each = same;
                for (int i = 0; i != 30; ++i) {
                    change(test::ModelWriter{}, std::as_const(after), each);
                }
            } else {
                EXPECT(test::borrowed(buffer) == image);
            }
            test::verify(buffer, after);
        }
    }
    test::gWhere.clear();
}

// Two buffers change together or not at all.
template <class Message>
void two_buffers() {
    lib::XBuffer<Message> player(test::LARGE_LIMIT), city(test::LARGE_LIMIT);
    Model player_now = filled(player, 40), city_now = filled(city, 9);
    for (const bool agrees : {false, true}) {
        XErrc inner = XErrc::ok;
        const XErrc outer = transact(player, [&](const Message& unit, lib::XWriter& writer) {
                                writer.write(unit.level) += 1;
                                inner = transact(city, [&](const Message& place, lib::XWriter& builder) {
                                            // A record goes over, and comes back with the two transactions.
                                            auto taken = writer[unit.items].extract(writer[unit.items].begin() + 2);
                                            builder[place.items].push_back(std::move(taken));
                                            builder.write(place.weight) = 7;
                                            return agrees;
                                        }).code();
                                return inner == XErrc::ok;
                            }).code();
        EXPECT(outer == inner && inner == (agrees ? XErrc::ok : XErrc::refused));
        if (agrees) {
            player_now.level += 1;
            city_now.items.push_back(player_now.items[2]);
            player_now.items.erase(player_now.items.begin() + 2);
            city_now.weight = 7;
        }
        test::verify(player, player_now);
        test::verify(city, city_now);
    }
}

// An empty buffer has a content like any other.
template <class Message>
void empty_buffers() {
    for (const bool keep : {false, true}) {
        lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
        Model model{};
        EXPECT(transact(buffer, [&](const Message& unit, lib::XWriter& writer) {
                   EXPECT(unit.level == 0 && writer[unit.items].empty());
                   writer.write(unit.level) = 3;
                   writer[unit.name] = "a name for a new object";
                   return keep;
               }).code() == (keep ? XErrc::ok : XErrc::refused));
        if (keep) {
            model.level = 3;
            model.name = "a name for a new object";
        }
        test::verify(buffer, model);
    }
}

template <class Message>
void all(std::uint64_t seed, int rounds) {
    inside<Message>();
    limits<Message>();
    large_containers<Message>();
    two_buffers<Message>();
    empty_buffers<Message>();
    if (TEST_HEAP) {
        every_allocation<Message>();
        dead_without_memory<Message>();
        a_handler_throws<Message>();
        a_handler_throws_and_it_goes_on<Message>();
        a_change_without_memory_to_save<Message>();
    }
    Transactions<Message>(seed).run(rounds);
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int rounds = static_cast<int>(test::argument(argc, argv, 2, 1000));
    all<game::Unit<game::Lib>>(seed, rounds);
    all<game::Unit<game::Marked>>(seed, rounds);
    return test::finish("test_transactions");
}
