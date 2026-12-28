// Random operations on a message and, at the same time, on the same message in std containers. After every scope both have
// the same content, whichever way it is read or sent, and what the library made of its memory is right, as
// tests/format/checker.hpp sees it.
//
//   test_model [SEED [SCOPES]]
#include "random_change.hpp"
#include "verify.hpp"

#include <string>
#include <utility>
#include <vector>

namespace {

using test::Random;
using Model = game::Unit<game::Std>;

struct Thrown {};

template <class Message>
class Pair {
public:
    Pair(std::uint64_t seed, bool marked) : mRandom(seed), mMarked(marked) {}

    void run(int scopes) {
        for (int i = 0; i != scopes && test::gFailures == 0; ++i) {
            test::gWhere = std::string(mMarked ? "marked" : "unmarked") + ", scope " + std::to_string(i);
            scope();
            test::verify(mObject, mModel);
            if (mRandom() % 4 == 0) {
                move_on();
                test::verify(mObject, mModel);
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
                test::change(unit, random);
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
        switch (mRandom() % 10) {
#if !TEST_ON_2X
            case 8:
            case 9:
                test::take_any_image(mObject, test::content_of(mModel), mRandom);
                break;
#endif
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

    static constexpr std::size_t LIMIT = test::LARGE_LIMIT;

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
