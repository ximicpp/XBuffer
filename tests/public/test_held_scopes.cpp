// Scopes that can be put back, the hook of image.hpp under transact(): begin(), end(), give_up(). The core itself writes no
// byte that was in the message before; end() reports each one that it writes; and after give_up() everything is as it was.
//
//   test_held_scopes [SEED [ROUNDS]]
#include "heap.hpp"
#include "random_change.hpp"
#include "verify.hpp"

#include <xbuffer/image.hpp>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace image = lib::image;
using lib::XErrc;
using test::Random;
using Model = game::Unit<game::Std>;

std::string image_of(const image::Buffer& buffer) { return std::string(test::text_of(image::bytes_of(buffer))); }

// Which bytes of the old message may differ.
class Bytes {
public:
    explicit Bytes(std::size_t size) : mMarks(size) {}
    void add(std::size_t offset, std::size_t size) {
        REQUIRE(offset + size <= mMarks.size());
        std::fill_n(mMarks.begin() + static_cast<std::ptrdiff_t>(offset), size, true);
    }
    bool has(std::size_t offset) const { return mMarks[offset]; }

    static void report(void* bytes, std::uint32_t offset, std::uint32_t size) noexcept {
        static_cast<Bytes*>(bytes)->add(offset, size);
    }

private:
    std::vector<bool> mMarks;
};

// The bytes that are in use: elements, and all that is below them.
void add_content(Bytes& bytes, const image::Buffer& buffer, const std::byte* elements, std::uint32_t count,
                 const image::Table& table, bool below) {
    for (; count != 0; --count, elements += table.size) {
        for (const image::Slot* slot = table.slots; slot != table.slots + table.slot_count; ++slot) {
            image::Head& head = *const_cast<image::Head*>(image::object_at<image::Head>(elements + slot->offset));
            if (head.in_block()) {
                const image::Extent block = image::extent_of(head, slot->stride, slot->text);
                bytes.add(static_cast<std::size_t>(block.start - buffer.data), block.bytes);
                if (below) {
                    add_content(bytes, buffer, head.data(), head.size, *slot->element, true);
                }
            }
        }
    }
}

template <class Message>
class Subject {
public:
    explicit Subject(std::uint64_t seed) : mRandom(seed) {}

    void run(int rounds) {
        for (int round = 0; round != rounds; ++round) {
            test::gWhere = "round " + std::to_string(round);
            std::vector<Random> changes;
            for (std::size_t n = below(12) + 1; n != 0; --n) {
                changes.emplace_back(mRandom());
            }
            if (below(3) == 0) {
                EXPECT(mBuffer.edit([&](Message& unit) { apply(unit, changes); }));
                apply(mModel, changes);
            } else {
                hold(changes);
            }
            test::verify(mBuffer, mModel);
            if (below(200) == 0) {
                EXPECT(mBuffer.clear());
                mModel = test::EMPTY<Model>;
            }
        }
        EXPECT(mPutBack > rounds / 20);
        EXPECT(mKept > rounds / 5);
        EXPECT(mKeptInPlace > rounds / 20);
    }

private:
    std::size_t below(std::size_t n) { return static_cast<std::size_t>(mRandom() % n); }
    template <class U>
    static void apply(U& unit, const std::vector<Random>& changes) {
        for (const Random& random : changes) {
            test::change(unit, random);
        }
    }

    void hold(const std::vector<Random>& changes) {
        image::Buffer& buffer = image::buffer_of(mBuffer);
        const std::string before = image_of(buffer);
        const std::uint64_t change = image::change_of(buffer);
        Bytes used(before.size());
        used.add(0, sizeof(image::Header) + sizeof(Message));
        add_content(used, buffer, image::bytes_of(buffer).data() + sizeof(image::Header), 1, *buffer.table, true);

        image::Scope scope;
        image::Held held;
        REQUIRE(image::begin(scope, buffer, &held) == XErrc::ok);
        EXPECT(&image::buffer_of(scope) == &buffer);
        apply(*static_cast<Message*>(image::root_of(scope)), changes);
        const auto free_bytes_are_as_before = [&] {
            for (std::size_t i = 0; i != before.size(); ++i) {
                if (!used.has(i) && std::to_integer<char>(buffer.data[i]) != before[i]) {
                    return false;
                }
            }
            return true;
        };
        EXPECT(free_bytes_are_as_before());
        // Calls that are not possible now, and an edit() does not join.
        EXPECT(mBuffer.edit([](Message&) { EXPECT(false); }).code() == XErrc::busy);
        EXPECT(mBuffer.borrow().status().code() == XErrc::busy);
        EXPECT(mBuffer.clear().code() == XErrc::busy);

        bool put_back = below(4) == 0;
        if (!put_back) {
            const bool in_place = buffer.pieces == nullptr;
#if TEST_HEAP
            test::gNoMemory = below(2) == 0;
#endif
            const XErrc result = image::end(scope);
            test::gNoMemory = false;
            put_back = result == XErrc::no_memory;
            EXPECT(put_back ? TEST_HEAP && !in_place : result == XErrc::ok);
            EXPECT(!put_back || free_bytes_are_as_before());
            mKept += !put_back;
            mKeptInPlace += in_place;
        }
        if (put_back) {
            std::memcpy(buffer.data, before.data(), before.size());
            image::give_up(scope);
            EXPECT(image_of(buffer) == before);
            EXPECT(image::change_of(buffer) == change);
            ++mPutBack;
        } else {
            apply(mModel, changes);
            EXPECT(image::change_of(buffer) != change);
        }
    }

    Random mRandom;
    lib::XBuffer<Message> mBuffer{test::LARGE_LIMIT};
    Model mModel{};
    int mPutBack = 0, mKept = 0, mKeptInPlace = 0;
};

// Changes only containers of the root. Then the program writes the root and their blocks, and all other bytes that differ have
// to be in the report.
template <class Message>
void reports_what_it_writes(std::uint64_t seed) {
    Random random(seed);
    const auto below = [&](std::size_t n) { return static_cast<std::size_t>(random() % n); };
    lib::XBuffer<Message> object(test::LARGE_LIMIT);
    image::Buffer& buffer = image::buffer_of(object);
    int reports = 0;
    for (int round = 0; round != 3000; ++round) {
        test::gWhere = "report " + std::to_string(round);
        const auto change = [&](Message& unit) {
            for (std::size_t n = below(4) + 1; n != 0; --n) {
                switch (below(8)) {
                    case 0: unit.name = std::string(below(200), 'n'); break;
                    case 1: unit.items.clear(); break;
                    case 2:
                    case 3: {
                        auto& item = unit.items.emplace_back();
                        item.name = std::string(below(100), 'i');
                        item.marks.resize(below(200));
                        break;
                    }
                    case 4: unit.items.empty() ? void() : unit.items.pop_back(); break;
                    case 5: unit.lines.emplace_back() = std::string(below(60), 'l'); break;
                    case 6: unit.lines.empty() ? void() : static_cast<void>(unit.lines.erase(unit.lines.begin())); break;
                    default: unit.steps.resize(below(400)); break;
                }
            }
        };
        if (below(3) == 0) {
            EXPECT(object.edit(change));
            continue;
        }
        const std::string before = image_of(buffer);
        Bytes known(before.size());
        known.add(0, sizeof(image::Header) + sizeof(Message));
        const std::byte* const root = image::bytes_of(buffer).data() + sizeof(image::Header);
        add_content(known, buffer, root, 1, *buffer.table, false);
        image::Scope scope;
        image::Held held;
        REQUIRE(image::begin(scope, buffer, &held) == XErrc::ok);
        const auto all_known = [&] {
            for (std::size_t i = 0; i != before.size(); ++i) {
                if (!known.has(i) && std::to_integer<char>(buffer.data[i]) != before[i]) {
                    return false;
                }
            }
            return true;
        };
        change(*static_cast<Message*>(image::root_of(scope)));
        EXPECT(all_known());
        image::EndReport report{false, &Bytes::report, &known};
        EXPECT(image::end(scope, &report) == XErrc::ok);
        if (!report.laid_out) {
            EXPECT(all_known());
            ++reports;
        }
        test::verify_itself(object);
    }
    EXPECT(reports > 1000);
}

// An empty buffer is empty again, a scope that did nothing leaves nothing, and places are told apart.
template <class Message>
void small_cases() {
    lib::XBuffer<Message> object(test::LARGE_LIMIT);
    image::Buffer& buffer = image::buffer_of(object);
    const std::string empty = image_of(buffer);
    {
        image::Scope scope;
        image::Held held;
        REQUIRE(image::begin(scope, buffer, &held) == XErrc::ok);
        EXPECT(image::begin(scope, buffer) == XErrc::busy);
        Message& unit = *static_cast<Message*>(image::root_of(scope));
        unit.name = "a name that is longer than the record";
        const Message* const old = &unit;
        EXPECT(image::place_of(scope, old, sizeof(Message)) == image::Place::old);
        EXPECT(image::place_of(scope, unit.name.view().data(), unit.name.size()) == image::Place::added);
        EXPECT(image::place_of(scope, old, sizeof(Message) + 8) == image::Place::elsewhere);
        EXPECT(image::place_of(scope, &held, sizeof(held)) == image::Place::elsewhere);
        unit.lines.resize(100000);
        EXPECT(image::place_of(scope, unit.lines.data(), 100000 * sizeof(unit.lines[0])) == image::Place::added);
        std::memcpy(buffer.data, empty.data(), empty.size());
        image::give_up(scope);
    }
    EXPECT(image_of(buffer) == empty);
    EXPECT(image::change_of(buffer) == 0);
    test::verify(object, test::EMPTY<Model>);
    // The last block of the message moves when it grows, or it would be old in front and new behind.
    EXPECT(object.reserve(1u << 14));
    for (const bool one_by_one : {true, false}) {
        EXPECT(object.edit([](Message& unit) {
            unit = Message{};
            unit.name = std::string(4000, 'n');  // so that there are zeros behind the message, at least of a marked type
            unit.name.clear();
            for (std::uint16_t i = 0; i != 200; ++i) {
                unit.steps.push_back(i);
            }
        }));
        image::Scope scope;
        image::Held held;
        REQUIRE(image::begin(scope, buffer, &held) == XErrc::ok);
        auto& steps = static_cast<Message*>(image::root_of(scope))->steps;
        const auto place = [&] { return image::place_of(scope, steps.data(), steps.size() * sizeof(steps[0])); };
        EXPECT(place() == image::Place::old);
        const std::size_t room = steps.capacity();
        for (std::size_t i = steps.size(); one_by_one && i <= room; ++i) {
            steps.push_back(1);
        }
        steps.resize(room + 1);
        EXPECT(place() == image::Place::added);
        EXPECT(image::end(scope) == XErrc::ok);
    }
    EXPECT(object.clear());
    // The message is opened for writing.
    std::byte* data = nullptr;
    EXPECT(image::open_image(buffer, 1u << 20, 1u << 19, data) == XErrc::over_limit);
    EXPECT(image::open_image(buffer, empty.size() + 800, test::LARGE_LIMIT, data) == XErrc::ok);
    EXPECT(std::memcmp(data, empty.data(), empty.size()) == 0);
    for (std::size_t i = empty.size(); i != empty.size() + 800; ++i) {
        EXPECT(data[i] == std::byte{0});
    }
    EXPECT(image::open_image(buffer, empty.size(), test::LARGE_LIMIT, data) == XErrc::ok);
    image::image_written(buffer, true);
    test::verify(object, test::EMPTY<Model>);
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int rounds = static_cast<int>(test::argument(argc, argv, 2, 3000));
    small_cases<game::Unit<game::Lib>>();
    small_cases<game::Unit<game::Marked>>();
    reports_what_it_writes<game::Unit<game::Lib>>(seed);
    reports_what_it_writes<game::Unit<game::Marked>>(seed + 1);
    Subject<game::Unit<game::Lib>>(seed).run(rounds);
    Subject<game::Unit<game::Marked>>(seed + 1).run(rounds);
    return test::finish("test_held_scopes");
}
