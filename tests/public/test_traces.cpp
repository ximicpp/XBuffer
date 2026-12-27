// No message brings along what is not its content. Every value that is written is used once, all memory that the library gets
// is filled with one byte before, and so is the stack. Then
//   - no message contains this byte: nothing comes from elsewhere in the process;
//   - no message of a type that is exchanged with players contains a value that was removed.
//
//   test_traces [SEED [SCOPES]]
#include "heap.hpp"
#include "verify.hpp"

#include <bit>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <string_view>

namespace {

using Model = game::Unit<game::Std>;

constexpr int DIRT = 0xa5;             // in no value below
constexpr std::string_view SIGN = "#T";  // begins every text, with seven digits behind it
constexpr std::size_t TEXT = 9;
constexpr std::uint32_t NUMBER = 0x71000000;  // the first byte of every number

#if defined(_MSC_VER) && !defined(__clang__)
__declspec(noinline)
#else
[[gnu::noinline]]
#endif
void make_stack_dirty() {
    volatile unsigned char bytes[20000];
    for (volatile unsigned char& byte : bytes) {
        byte = DIRT;
    }
}

class Values {
public:
    explicit Values(std::uint64_t seed) : random(seed) {}

    std::size_t below(std::size_t n) { return static_cast<std::size_t>(random() % n); }
    std::string text() {
        std::string digits = std::to_string(++mCount);
        digits.insert(0, TEXT - SIGN.size() - digits.size(), '0');
        const std::size_t sizes[] = {0, 1, 1, 5, 20, 60, 300};
        return std::string(SIGN) + digits + std::string(sizes[below(7)], '.');
    }
    std::uint32_t number() { return NUMBER + ++mCount % 0x7f0000; }

    test::Random random;

private:
    std::uint32_t mCount = 0;
};

void fill(auto& item, Values& values) {
    item.id = values.number();
    item.name = values.text();
    item.marks.resize(values.below(6));
    for (auto& mark : item.marks) {
        mark = values.number();
    }
    if (values.below(2) != 0) {
        item.price = static_cast<std::int32_t>(values.number());
    } else {
        item.price.reset();
    }
}

// Called twice with a copy of the same generator, for the model and for the message.
template <class U>
void change(U& u, Values& values) {
    const auto below = [&](std::size_t n) { return values.below(n); };
    const std::uint32_t key = static_cast<std::uint32_t>(below(12));
    switch (below(20)) {
        case 0:
            u.name = values.text();
            break;
        case 1:
            u.name.append(values.text());
            if (u.name.size() > 1000) {
                u.name = values.text();
            }
            break;
        case 2:
            u.name.clear();
            break;
        case 3:
        case 4:
            fill(u.items.emplace_back(), values);
            break;
        case 5:
            fill(test::emplace_at(u.items, below(u.items.size() + 1)), values);
            break;
        case 6:
            if (!u.items.empty()) {
                u.items.erase(u.items.begin() + static_cast<std::ptrdiff_t>(below(u.items.size())));
            }
            break;
        case 7:
            if (!u.items.empty()) {
                u.items.pop_back();
            }
            break;
        case 8:
            u.items.resize(below(8));
            break;
        case 9:
            if (u.items.size() > 1) {
                u.items.back() = u.items.front();
            }
            break;
        case 10:
        case 11:
            fill(u.bag[key], values);
            break;
        case 12:
        case 13:
            u.bag.erase(key);
            break;
        case 14: {
            const std::string text = values.text();
            u.notes[text] = static_cast<std::int32_t>(values.number());
            if (u.notes.size() > 10) {
                u.notes.erase(u.notes.begin()->first);
            }
            break;
        }
        case 15:
            if (below(2) != 0) {
                u.title.emplace() = values.text();
            } else {
                u.title.reset();
            }
            break;
        case 16:
            u.lines.emplace_back() = values.text();
            if (u.lines.size() > 9) {
                u.lines.erase(u.lines.begin(), u.lines.begin() + 5);
            }
            break;
        case 17: {
            std::vector<std::string> texts(below(4));
            for (std::string& text : texts) {
                text = values.text();
            }
            test::assign(u.lines, texts);
            break;
        }
        case 18:
            test::remove_if(u.items, [](const auto& item) { return item.id % 2 == 0; });
            break;
        default:
            u.tags[below(2)] = values.text();
            u.counts[static_cast<std::int16_t>(key)] = values.number();
            if (below(3) == 0) {
                u.counts.clear();
            }
    }
}

// The texts and numbers of change() that are somewhere in these bytes.
std::set<std::string> values_in(std::string_view bytes) {
    std::set<std::string> found;
    for (std::size_t at = 0; (at = bytes.find(SIGN, at)) != std::string_view::npos; ++at) {
        found.emplace(bytes.substr(at, TEXT));
    }
    for (std::size_t at = 0; at + 4 <= bytes.size(); at += 4) {
        std::uint32_t number;
        std::memcpy(&number, bytes.data() + at, 4);
        // Not those that end in 00 or ff: on a host with the highest byte first a distance can look like one.
        if (number >> 24 == NUMBER >> 24 && (number + 1) % 256 > 1) {
            found.insert(std::to_string(number));
        }
    }
    return found;
}

template <class Message>
class Traces {
public:
    explicit Traces(std::uint64_t seed) : mValues(seed) {}

    void run(int scopes) {
        test::gFill = DIRT;
        for (int i = 0; i != scopes && test::gFailures == 0; ++i) {
            test::gWhere = "scope " + std::to_string(i) + (test::IS_MARKED<Message> ? ", marked" : "");
            step();
            const lib::XWire wire = mBuffer.borrow();
            REQUIRE(wire);
            check(test::text_of(wire));
            check(test::packed(mBuffer));
        }
        test::gFill = -1;
        test::verify(mBuffer, mModel);
        test::gWhere.clear();
        EXPECT_THAT(mFound > 1000, "too few values were ever sent");
    }

private:
    void step() {
        make_stack_dirty();
        std::vector<Values> before;
        const std::size_t count = mValues.below(6);
        switch (mValues.below(12)) {
            case 0: {
                lib::XBuffer<Message> other(test::LARGE_LIMIT);
                EXPECT(other.copy_from(mBuffer));
                mBuffer = std::move(other);
                break;
            }
            case 1: {
                const std::string message = test::packed(mBuffer);
                EXPECT(lib::XReceiver<lib::XLink::untrusted>(test::LARGE_LIMIT).load(mBuffer, message));
                break;
            }
            case 2:
                if (mValues.below(5) == 0) {
                    EXPECT(mBuffer.clear());
                    mModel = {};
                }
                break;
            case 3:
                EXPECT(mBuffer.reserve(mValues.below(20000)));
                break;
#if TEST_WITH_TRANSACT
            case 4:
            case 5: {
                Values discarded = mValues;
                const lib::XStatus status = transact(mBuffer, [&](const Message& unit, lib::XWriter& writer) {
                    for (std::size_t n = 0; n != count; ++n) {
                        change(writer.write(unit), discarded);
                    }
                    return false;
                });
                EXPECT(status.code() == lib::XErrc::refused);
                mValues = discarded;  // these values are never part of the content
                break;
            }
            case 6:
                EXPECT(transact(mBuffer, [&](const Message& unit, lib::XWriter& writer) {
                    Values same = mValues;
                    for (std::size_t n = 0; n != count; ++n) {
                        change(writer.write(unit), same);
                    }
                    return true;
                }));
                for (std::size_t n = 0; n != count; ++n) {
                    change(mModel, mValues);
                }
                break;
#endif
            default:
                EXPECT(mBuffer.edit([&](Message& unit) {
                    Values same = mValues;
                    for (std::size_t n = 0; n != count; ++n) {
                        change(unit, same);
                    }
                }));
                for (std::size_t n = 0; n != count; ++n) {
                    change(mModel, mValues);
                }
        }
    }

    void check(std::string_view message) {
        // One such byte can be a part of a distance or a size, two cannot in a message this small. With the highest byte first
        // the last one of a number and the first one of a distance can stand side by side.
        constexpr std::size_t TOO_MANY = std::endian::native == std::endian::big ? 3 : 2;
        EXPECT(message.size() < DIRT * 256);
        EXPECT_THAT(message.find(std::string(TOO_MANY, static_cast<char>(DIRT))) == std::string_view::npos,
                    "bytes from elsewhere in the process");
        if (!test::IS_MARKED<Message>) {
            return;
        }
        static const checker::Message TYPE = game::unit_type();
        const std::string clean = checker::pack(TYPE, checker::fingerprint(TYPE), test::content_of(mModel));
        const std::set<std::string> content = values_in(test::from_wire<Message>(clean));
        for (const std::string& value : values_in(message)) {
            EXPECT_THAT(content.contains(value), value + " was removed");
        }
        mFound += content.size();
    }

    Values mValues;
    lib::XBuffer<Message> mBuffer{test::LARGE_LIMIT};
    Model mModel{};
    std::size_t mFound = test::IS_MARKED<Message> ? 0 : 1001;
};

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int scopes = static_cast<int>(test::argument(argc, argv, 2, 3000));
    if (!test::ON_2X) {  // where an image can have bytes from elsewhere
        Traces<game::Unit<game::Lib>>(seed).run(scopes);
    }
    Traces<game::Unit<game::Marked>>(seed).run(scopes);
    return test::finish("test_traces");
}
