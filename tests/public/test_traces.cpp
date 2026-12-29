// No message that leaves our own servers brings along what is not its content: what pack() writes, and the images of a type that
// is exchanged with players. Every value that is written is used once, all memory that the library gets is filled with one byte
// before, and so is the stack. Then
//   - none of these messages contains this byte: nothing comes from elsewhere in the process;
//   - and none contains a value that was removed.
//
//   test_traces [SEED [ROUNDS]]
#include "heap.hpp"
#include "verify.hpp"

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

void fill(auto&& in, auto& item, Values& values) {
    item.id = values.number();
    in[item.name] = values.text();
    in[item.marks].resize(values.below(6));
    for (auto& mark : in[item.marks]) {
        mark = values.number();
    }
    if (values.below(2) != 0) {
        item.price = static_cast<std::int32_t>(values.number());
    } else {
        item.price.reset();
    }
}

// Called twice with a copy of the same generator, for the model and for the message.
template <class In, class U>
void change(In&& in, U& u, Values& values) {
    const auto below = [&](std::size_t n) { return values.below(n); };
    const std::uint32_t key = static_cast<std::uint32_t>(below(12));
    auto&& items = in[u.items];
    switch (below(22)) {
        case 0:
            in[u.name] = values.text();
            break;
        case 1:
            in[u.name].append(values.text());
            if (in[u.name].size() > 1000) {
                in[u.name] = values.text();
            }
            break;
        case 2:
            in[u.name].clear();
            break;
        case 3:
        case 4:
            fill(in, items.emplace_back(), values);
            break;
        case 5:
            fill(in, test::emplace_at(items, below(items.size() + 1)), values);
            break;
        case 6:
            if (!items.empty()) {
                test::erase_at(items, below(items.size()));
            }
            break;
        case 7:
            if (!items.empty()) {
                items.pop_back();
            }
            break;
        case 8:
            items.resize(below(8));
            break;
        case 9:
            if (items.size() > 1) {
                in.copy(items.back(), in, items.front());
            }
            break;
        case 10:
        case 11:
            fill(in, in[u.bag][key], values);
            break;
        case 12:
        case 13:
            in[u.bag].erase(key);
            break;
        case 14: {
            const std::string text = values.text();
            in[u.notes][text] = static_cast<std::int32_t>(values.number());
            if (in[u.notes].size() > 10) {
                const std::string first(in[u.notes].begin()->first);
                in[u.notes].erase(first);
            }
            break;
        }
        case 15:
            if (below(2) != 0) {
                in[u.title] = values.text();
            } else {
                in[u.title].reset();
            }
            break;
        case 16:
            in[u.lines].emplace_back(values.text());
            if (in[u.lines].size() > 9) {
                in[u.lines].erase(in[u.lines].begin(), in[u.lines].begin() + 5);
            }
            break;
        case 17: {
            std::vector<std::string> texts(below(4));
            for (std::string& text : texts) {
                text = values.text();
            }
            test::assign(in[u.lines], texts);
            break;
        }
        case 18:
            test::remove_if(items, [](const auto& item) { return item.id % 2 == 0; });
            break;
        case 19:   // records that are dropped with all that is below them: nobody tells the message
            if (!items.empty()) {
                items[below(items.size())] = {};
            }
            break;
        case 20:
            if (!items.empty()) {
                [[maybe_unused]] const auto dropped = test::extract(items, below(items.size()));
            }
            break;
        default:
            in[u.tags[below(2)]] = values.text();
            in[u.counts][static_cast<std::int16_t>(key)] = values.number();
            if (below(3) == 0) {
                in[u.counts].clear();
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
        if (number >> 24 == NUMBER >> 24) {
            found.insert(std::to_string(number));
        }
    }
    return found;
}

template <class Message>
class Traces {
public:
    explicit Traces(std::uint64_t seed) : mValues(seed) {}

    void run(int rounds) {
        test::gFill = DIRT;
        for (int i = 0; i != rounds && test::gFailures == 0; ++i) {
            test::gWhere = "round " + std::to_string(i) + (test::IS_MARKED<Message> ? ", marked" : "");
            step();
            const lib::XWire wire = mBuffer.borrow();
            REQUIRE(wire);
            if (test::IS_MARKED<Message>) {
                check(test::text_of(wire));
            }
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
            case 4:
                EXPECT(mBuffer.tidy());
                break;
            case 5: {   // from a program without the mark
                lib::XBuffer<game::Unit<game::Lib>> other(test::LARGE_LIMIT);
                EXPECT(test::Trusted(test::LARGE_LIMIT).load(other, test::packed(mBuffer)));
                Values same = mValues;
                for (std::size_t n = 0; n != count; ++n) {
                    change(other, *other, same);
                    change(game::Direct{}, mModel, mValues);
                }
                EXPECT(test::Trusted(test::LARGE_LIMIT).load(mBuffer, other.borrow()));
                break;
            }
            default: {
                Values same = mValues;
                for (std::size_t n = 0; n != count; ++n) {
                    change(mBuffer, *mBuffer, same);
                    change(game::Direct{}, mModel, mValues);
                }
            }
        }
    }

    void check(std::string_view message) {
        // One such byte can be a part of an offset or a size, two cannot in a message this small.
        EXPECT(message.size() < DIRT * 256);
        EXPECT_THAT(message.find(std::string(2, static_cast<char>(DIRT))) == std::string_view::npos,
                    "bytes from elsewhere in the process");
        static const checker::Message TYPE = game::unit_type();
        const std::string clean = checker::pack(TYPE, checker::fingerprint(TYPE), test::content_of(mModel));
        const std::set<std::string> content = values_in(clean);
        for (const std::string& value : values_in(message)) {
            EXPECT_THAT(content.contains(value), value + " was removed");
        }
        mFound += content.size();
    }

    Values mValues;
    lib::XBuffer<Message> mBuffer{test::LARGE_LIMIT};
    Model mModel{};
    std::size_t mFound = 0;
};

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int rounds = static_cast<int>(test::argument(argc, argv, 2, 3000));
    Traces<game::Unit<game::Lib>>(seed).run(rounds);
    Traces<game::Unit<game::Marked>>(seed).run(rounds);
    return test::finish("test_traces");
}
