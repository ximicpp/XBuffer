// Random operations on a message and, at the same time, on the same message in std containers. After every scope both have
// the same content, whichever way it is read or sent, and what the library made of its memory is right, as
// tests/format/checker.hpp sees it.
//
//   test_model [SEED [SCOPES]]
#include "../format/random_messages.hpp"
#include "game.hpp"
#include "support.hpp"

#include <functional>
#include <stdexcept>
#include <utility>

namespace {

using test::Random;
using Model = game::Unit<game::Std>;

struct Thrown {};

std::string random_text(Random& random) { return checker::random_text(random); }

// One random operation. It is called twice with the same generator, once for the model and once for the message, so what it
// draws must not depend on which of the two it has.
template <class U>
void change(U& u, Random random) {
    const auto below = [&](std::size_t n) { return static_cast<std::size_t>(random() % n); };
    const auto pick = [&](auto& list) -> auto& { return list[below(list.size())]; };
    const auto fill = [&](auto& item) {
        item.id = static_cast<std::uint32_t>(random());
        item.name = random_text(random);
        item.marks.clear();
        for (std::size_t n = below(5); n != 0; --n) {
            item.marks.push_back(static_cast<std::uint32_t>(random()));
        }
        if (below(2) != 0) {
            item.price = static_cast<std::int32_t>(random());
        } else {
            item.price.reset();
        }
        item.rank = static_cast<game::Rank>(below(3));
    };
    const std::uint32_t key = static_cast<std::uint32_t>(below(40));
    const std::int16_t small_key = static_cast<std::int16_t>(static_cast<int>(below(60)) - 30);
    const std::string word = "n" + std::to_string(below(30)) + (below(3) == 0 ? " with a longer name" : "");
    switch (below(50)) {
        // Numbers and texts.
        case 0:
            u.id = random();
            u.weight = static_cast<double>(below(1000)) / 8;
            u.level += 1;
            u.alive = !u.alive;
            u.team = static_cast<std::uint16_t>(random());
            break;
        case 1:
        case 2:
            u.name = random_text(random);
            break;
        case 3:
            u.name.append(random_text(random));
            break;
        case 4:
            u.name.clear();
            break;
        case 5:
            pick(u.tags) = random_text(random);
            break;
        case 6:
            u.tags[0] = u.tags[1];
            break;
        // Records with containers in a list.
        case 7:
        case 8:
        case 9:
            fill(u.items.emplace_back());
            break;
        case 10:
            fill(test::emplace_at(u.items, below(u.items.size() + 1)));
            break;
        case 11:
            if (!u.items.empty()) {
                u.items.erase(u.items.begin() + static_cast<std::ptrdiff_t>(below(u.items.size())));
            }
            break;
        case 12:
            if (!u.items.empty()) {
                u.items.pop_back();
            }
            break;
        case 13:
        case 14:
            if (!u.items.empty()) {
                fill(pick(u.items));
            }
            break;
        case 15:
            if (!u.items.empty()) {
                auto& marks = pick(u.items).marks;
                for (std::size_t n = below(40); n != 0; --n) {
                    marks.push_back(static_cast<std::uint32_t>(n));
                }
            }
            break;
        case 16:
            u.items.resize(below(12));
            break;
        case 17:
            test::remove_if(u.items, [](const auto& item) { return item.id % 3 == 0; });
            break;
        case 18:
            if (u.items.size() > 1) {
                const std::size_t first = below(u.items.size()), last = first + below(u.items.size() - first);
                u.items.erase(u.items.begin() + static_cast<std::ptrdiff_t>(first),
                              u.items.begin() + static_cast<std::ptrdiff_t>(last));
            }
            break;
        // Arguments that are parts of the container itself.
        case 19:
            if (!u.items.empty() && u.items.size() < 40) {
                u.items.push_back(pick(u.items));
            }
            break;
        case 20:
            if (!u.items.empty() && u.items.size() < 40) {
                const std::size_t at = below(u.items.size() + 1);
                u.items.insert(u.items.begin() + static_cast<std::ptrdiff_t>(at), pick(u.items));
            }
            break;
        case 21:
            if (u.items.size() > 1) {
                auto& to = pick(u.items);
                to = pick(u.items);
            }
            break;
        case 22:
            if (!u.steps.empty() && u.steps.size() < 4000) {
                test::append(u.steps, u.steps);
            }
            break;
        case 23:
            if (!u.lines.empty()) {
                u.lines.push_back(u.lines[0]);
            }
            break;
        case 24:
            if (u.name.size() > 2) {
                const std::string_view name = u.name;
                u.name.assign(name.substr(below(3)));
            }
            break;
        case 25:
            if (u.name.size() < 2000) {
                u.name.append(u.name);
            }
            break;
        // Numbers in a list.
        case 26:
            for (std::size_t n = below(200); n != 0; --n) {
                u.steps.push_back(static_cast<std::uint16_t>(n));
            }
            break;
        case 27:
            for (std::size_t n = std::min<std::size_t>(below(200), u.steps.size()); n != 0; --n) {
                u.steps.pop_back();
            }
            break;
        case 28:
            u.steps.resize(below(300));
            break;
        case 29:
            if (below(3) == 0) {
                u.steps.clear();
            }
            break;
        case 30: {
            const std::vector<std::uint16_t> more(below(60), static_cast<std::uint16_t>(random()));
            below(2) != 0 ? test::append(u.steps, more) : test::assign(u.steps, more);
            break;
        }
        case 31: {
            const std::vector<std::uint16_t> more{1, 2, 3};
            const std::size_t at = below(u.steps.size() + 1);
            u.steps.insert(u.steps.begin() + static_cast<std::ptrdiff_t>(at), more.begin(), more.end());
            break;
        }
        case 32:
            test::remove_if(u.steps, [&](std::uint16_t step) { return step % 7 == 1; });
            break;
        case 33:
            u.steps.reserve(below(600));
            break;
        // Texts and lists in lists.
        case 34: {
            std::vector<std::string> more(below(4));
            for (std::string& line : more) {
                line = random_text(random);
            }
            below(3) != 0 ? test::append(u.lines, more) : test::assign(u.lines, more);
            break;
        }
        case 35:
            if (!u.lines.empty()) {
                u.lines.erase(u.lines.begin());
            }
            break;
        case 36:
            u.rows.resize(below(6));
            break;
        case 37:
            if (!u.rows.empty()) {
                pick(u.rows).resize(below(50));
                pick(u.rows).push_back(7);
            }
            break;
        // Maps.
        case 38:
        case 39:
        case 40:
            fill(u.bag[key]);
            break;
        case 41:
        case 42:
            u.bag.erase(key);
            break;
        case 43:
            if (const auto at = u.bag.find(key); at != u.bag.end()) {
                at->second.name = random_text(random);
            }
            break;
        case 44:
            u.notes[word] += 1;
            break;
        case 45:
            u.notes.erase(word);
            break;
        case 46:
            u.counts[small_key] = static_cast<std::int64_t>(random());
            break;
        case 47:
            if (u.counts.erase(small_key) == 0 && below(8) == 0) {
                u.counts.clear();
            }
            break;
        // Optionals.
        case 48:
            if (below(3) == 0) {
                u.place.reset();
            } else {
                u.place.emplace() = {1.5f, static_cast<float>(below(100))};
            }
            break;
        default:
            if (below(3) == 0) {
                u.title.reset();
            } else {
                u.title.emplace() = random_text(random);
            }
    }
}

template <class Message>
class Pair {
public:
    Pair(std::uint64_t seed, bool marked) : mRandom(seed), mMarked(marked) {}

    void run(int scopes) {
        for (int i = 0; i != scopes && test::gFailures == 0; ++i) {
            test::gWhere = std::string(mMarked ? "marked" : "unmarked") + ", scope " + std::to_string(i);
            scope();
            verify();
            if (mRandom() % 4 == 0) {
                move_on();
                verify();
            }
        }
        test::gWhere.clear();
    }

private:
    void scope() {
        std::vector<Random> changes;
        for (std::uint64_t n = mRandom() % 8; n != 0; --n) {
            changes.emplace_back(mRandom());
        }
        const auto all = [&](auto& unit) {
            for (const Random& random : changes) {
                change(unit, random);
            }
        };
        switch (mRandom() % 8) {
            case 0:  // the function throws; what was done so far stays
                try {
                    EXPECT(mObject.edit([&](Message& unit) {
                        all(unit);
                        throw Thrown{};
                    }));
                    EXPECT_THAT(false, "the exception did not come through");
                } catch (const Thrown&) {
                }
                break;
            case 1:  // an edit() inside an edit() of the same buffer
                EXPECT(mObject.edit([&](Message& unit) {
                    EXPECT(mObject.edit(all));
                    unit.level += 1;
                }));
                mModel.level += 1;
                break;
            default:
                EXPECT(mObject.edit(all));
        }
        all(mModel);
    }

    // The content goes to another buffer, or through a message.
    void move_on() {
        lib::XBuffer<Message> other;
        std::string message;
        switch (mRandom() % 8) {
            case 0:
                EXPECT(mObject.pack(message));
                EXPECT(lib::XReceiver<lib::XLink::untrusted>(LIMIT).load(mObject, message));
                break;
            case 1:
                EXPECT(mObject.pack(message));
                EXPECT(lib::XReceiver<lib::XLink::trusted>(LIMIT).load(other, message));
                mObject = std::move(other);
                break;
            case 2: {
                const lib::XWire wire = mObject.borrow();
                REQUIRE(wire);
                EXPECT(lib::XReceiver<lib::XLink::trusted>(LIMIT).load(other, wire));
                std::swap(mObject, other);
                break;
            }
            case 3:
                EXPECT(other.copy_from(mObject));
                mObject = std::move(other);
                break;
            case 4: {
                lib::XBuffer<Message> moved(std::move(mObject));
                EXPECT(mObject.read([](const Message& unit) { return unit.name.empty() && unit.items.empty(); }));
                mObject = std::move(moved);
                break;
            }
            case 5: {
                EXPECT(mObject.pack(message));
                auto incoming = lib::XReceiver<lib::XLink::untrusted>(LIMIT).prepare(mObject, message.size() + 64);
                REQUIRE(incoming);
                std::copy_n(reinterpret_cast<const std::byte*>(message.data()), message.size(), incoming.data());
                EXPECT(incoming.commit(mObject, message.size()));
                break;
            }
            case 6:
                EXPECT(mObject.reserve(mRandom() % 20000));
                break;
            default:
                if (mRandom() % 4 == 0) {
                    EXPECT(mObject.clear());
                    mModel = {};
                }
        }
    }

    void verify() {
        const checker::Value content = test::content_of(mModel);
        EXPECT(mObject.read([](const Message& unit) { return test::content_of(unit); }) == content);
        std::string packed;
        EXPECT(mObject.pack(packed));
        EXPECT(packed.size() <= mObject.pack_room());
        std::vector<std::uint64_t> aligned(packed.size() / 8);
        std::copy(packed.begin(), packed.end(), reinterpret_cast<char*>(aligned.data()));
        const std::span<const std::byte> bytes = std::as_bytes(std::span(aligned));
        const auto view = lib::XReceiver<lib::XLink::untrusted>(LIMIT).template view<Message>(bytes);
        EXPECT(view && test::content_of(*view) == content);
#if !TEST_ON_2X
        static const checker::Message TYPE = game::unit_type();
        static constexpr std::uint64_t FINGERPRINT = lib::fingerprint<Message>();
        EXPECT(checker::pack(TYPE, FINGERPRINT, content) == packed);
        const lib::XWire wire = mObject.borrow();
        REQUIRE(wire);
        EXPECT(wire.size() == mObject.size_bytes());
        const std::string_view image(reinterpret_cast<const char*>(wire.data()), wire.size());
        const checker::Image seen = checker::check_image(TYPE, FINGERPRINT, image, mMarked);
        EXPECT_THAT(seen.faults.empty(), seen.faults.empty() ? "" : seen.faults[0]);
        EXPECT(seen.content == content);
#endif
    }

    static constexpr std::size_t LIMIT = std::size_t{1} << 26;

    Random mRandom;
    bool mMarked;
    Model mModel{};
    lib::XBuffer<Message> mObject{LIMIT};
};

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int scopes = static_cast<int>(test::argument(argc, argv, 2, 3000));
    Pair<game::Unit<game::Lib>>(seed, false).run(scopes);
    Pair<game::Unit<game::Marked>>(seed, true).run(scopes);
    return test::finish("test_model");
}
