// Random operations on three messages and, at the same time, on the same messages in std containers. After every round both have
// the same content, whichever way it is read or sent, and what the library made of its memory is right, as
// tests/format/checker.hpp sees it. Between two rounds records go from one message to another, and whole messages through every
// call that takes or gives one.
//
//   test_model [SEED [ROUNDS [EACH]]]
//
// With EACH the content is compared after each single change, to see which one goes wrong.
#include "random_change.hpp"
#include "verify.hpp"

#include <xbuffer/space.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace {

using test::LARGE_LIMIT;
using test::Random;
using test::Trusted;
using test::Untrusted;
using Model = game::Unit<game::Std>;

template <class Message>
struct Pair {
    Model model{};
    lib::XBuffer<Message> buffer{LARGE_LIMIT};
    bool counts_all = true;   // that is dead. Not after a dropped record, or an image whose sender did not
};

int gCounted = 0;

// The dead bytes that the buffer knows of when it has just given its image: docs/DESIGN.md, "Tidying".
void verify_room(const checker::Image& seen, std::size_t size, bool& counts_all) {
    const bool too_much = seen.dead > size / 4 || (seen.dead > size / 8 && seen.dead >= 1024);
    EXPECT_THAT(!too_much, std::to_string(seen.dead) + " dead of " + std::to_string(size));
    if (counts_all) {
        ++gCounted;
        EXPECT_THAT(seen.live + seen.dead == size,
                    std::to_string(seen.live) + " alive and " + std::to_string(seen.dead) + " dead of " + std::to_string(size));
    }
    counts_all = seen.live + seen.dead == size;   // it may have been laid out anew
}

// A record goes from one message to another, or to another place in its own.
template <class Message>
void trade(Pair<Message>& from, Pair<Message>& to, Random& random) {
    if (from.model.items.empty()) {
        return;
    }
    const std::size_t index = random() % from.model.items.size();
    const std::uint64_t kind = random() % 3;
    const std::uint64_t place = random();
    const auto move = [&](auto& in, auto& unit, auto& target, auto& other) {
        if (kind == 0) {
            auto&& list = target[other.items];
            auto taken = test::extract(in[unit.items], index);
            list.insert(test::position(list, place % (list.size() + 1)), std::move(taken));
        } else if (kind == 1) {
            target[other.items].push_back(test::extract(in[unit.items], index));
        } else {
            auto& copy = target[other.bag][static_cast<std::uint32_t>(place % 40)];
            target.copy(copy, in, in[unit.items][index]);
        }
    };
    const game::Direct direct;
    move(direct, from.model, direct, to.model);
    move(from.buffer, *from.buffer, to.buffer, *to.buffer);
}

// The content of `from` arrives in `to`, or in `from` itself.
template <class Message>
void send(Pair<Message>& from, Pair<Message>& to, Random& random) {
    std::string message;
    const std::uint64_t way = random() % 11;
    switch (way) {
        case 0:
            EXPECT(from.buffer.pack(message));
            EXPECT(Untrusted(LARGE_LIMIT).load(to.buffer, message));
            break;
        case 1:
            EXPECT(from.buffer.pack(message));
            EXPECT(Trusted(LARGE_LIMIT).load(to.buffer, message));
            break;
        case 2: {
            message = test::borrowed(from.buffer);
            EXPECT(Trusted(LARGE_LIMIT).load(to.buffer, message));
            break;
        }
        case 3:
            EXPECT(to.buffer.copy_from(from.buffer));
            break;
        case 4: {
            message = random() % 2 != 0 ? test::packed(from.buffer) : test::borrowed(from.buffer);
            auto incoming = Trusted(LARGE_LIMIT).prepare(to.buffer, message.size() + 64);
            REQUIRE(incoming);
            EXPECT(test::content_in(to.buffer) == test::content_of(test::EMPTY<Model>) || &from == &to);
            std::copy_n(reinterpret_cast<const std::byte*>(message.data()), message.size(), incoming.data());
            EXPECT(incoming.commit(to.buffer, message.size()));
            break;
        }
        case 5: {
            EXPECT(from.buffer.pack(message));
            auto incoming = Untrusted(LARGE_LIMIT).prepare(to.buffer, message.size());
            REQUIRE(incoming);
            std::copy_n(reinterpret_cast<const std::byte*>(message.data()), message.size(), incoming.data());
            EXPECT(incoming.commit(to.buffer));
            break;
        }
        case 6:
            to.buffer.copy(*to.buffer, from.buffer, *from.buffer);   // as a record
            break;
        case 7: {
            const test::Aligned aligned(random() % 2 != 0 ? test::packed(from.buffer) : test::borrowed(from.buffer));
            const auto view = Trusted(LARGE_LIMIT).template view<Message>(aligned.bytes());
            REQUIRE(view);
            to.buffer.copy(*to.buffer, view, *view);
            break;
        }
        case 8: {
            lib::XBuffer<Message> moved(std::move(from.buffer));
            EXPECT(test::content_in(from.buffer) == test::content_of(test::EMPTY<Model>));
            const Model model = from.model;
            from.model = {};
            to.buffer = std::move(moved);
            to.model = model;
            to.counts_all = std::exchange(from.counts_all, true);
            return;
        }
        case 9:
            std::swap(from.buffer, to.buffer);
            std::swap(from.model, to.model);
            std::swap(from.counts_all, to.counts_all);
            return;
        default:
            test::take_any_image(to.buffer, test::content_of(from.model), random);
    }
    to.model = Model(from.model);
    if (way != 6 && way != 7) {
        to.counts_all = way == 0 || way == 5 || (way != 10 && from.counts_all);
    }
}

template <class Message>
void run(std::uint64_t seed, int rounds, bool each_change) {
    Random random(seed);
    std::array<Pair<Message>, 3> pairs;
    for (int i = 0; i != rounds && test::gFailures == 0; ++i) {
        test::gWhere = std::string(test::IS_MARKED<Message> ? "marked" : "unmarked") + ", round " + std::to_string(i);
        Pair<Message>& pair = pairs[random() % pairs.size()];
        Pair<Message>& other = pairs[random() % pairs.size()];
        for (std::uint64_t n = random() % 8; n != 0; --n) {
            const Random change(random());
            test::change(game::Direct{}, pair.model, change);
            const std::uint32_t drops = lib::image::dropped.load();
            test::change(pair.buffer, *pair.buffer, change);
            pair.counts_all = pair.counts_all && lib::image::dropped.load() == drops;
            if (each_change) {
                EXPECT_THAT(test::content_in(pair.buffer) == test::content_of(pair.model),
                            "change " + std::to_string(test::number_of_change(change)));
            }
        }
        switch (random() % 8) {
            case 0:
                send(pair, other, random);
                break;
            case 1:
                trade(pair, other, random);
                break;
            case 2:
                EXPECT(pair.buffer.tidy());
                break;
            case 3:
                EXPECT(pair.buffer.reserve(random() % 20000));
                break;
            case 4:
                if (random() % 8 == 0) {
                    EXPECT(pair.buffer.clear());
                    pair.model = {};
                }
                break;
            default:
                break;
        }
        // Not every time through borrow(), which puts all memory into one piece.
        for (Pair<Message>* each : {&pair, &other}) {
            if (random() % 3 == 0) {
                const checker::Image seen = test::verify(each->buffer, each->model);
                verify_room(seen, each->buffer.size_bytes(), each->counts_all);
            } else {
                test::verify_packed(each->buffer, test::content_of(each->model));
            }
        }
    }
    test::gWhere.clear();
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int rounds = static_cast<int>(test::argument(argc, argv, 2, 4000));
    const bool each = test::argument(argc, argv, 3, 0) != 0;
    run<game::Unit<game::Lib>>(seed, rounds, each);
    run<game::Unit<game::Marked>>(seed, rounds, each);
    EXPECT_THAT(gCounted > rounds / 2, std::to_string(gCounted));
    return test::finish("test_model");
}
