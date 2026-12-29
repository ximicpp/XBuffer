// The library against tests/format, which is written from docs/FORMAT.md alone: the examples of that page, fixed messages,
// hellos and the frames of deltas. Both sides write the same, read the same, and refuse the same damaged bytes.
// test_damaged_messages.cpp, test_model.cpp and others do this for messages and images.
#include "../format/frames.hpp"
#include "samples.hpp"
#include "verify.hpp"

#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/fixed.hpp>
#include <xbuffer/ext/handshake.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The types of the examples in docs/FORMAT.md
namespace example {

struct Unit {
    std::uint32_t id;
    xbuffer::XString name;
    xbuffer::XVector<std::uint16_t> path;
    xbuffer::XMap<std::uint8_t, xbuffer::XString> notes;
    xbuffer::XOptional<std::uint32_t> target;
};
struct Place1 {
    std::int32_t x, y;
    bool safe;
    xbuffer::XSpare<3> rest;
};
struct Place {
    std::int32_t x, y;
    bool safe;
    std::uint8_t level;
    xbuffer::XSpare<2> rest;
};

}  // namespace example
XBUFFER_RECORD(example::Unit, id, name, path, notes, target)
XBUFFER_MESSAGE(example::Unit, "example.Unit")
XBUFFER_RECORD(example::Place1, x, y, safe, rest)
XBUFFER_RECORD(example::Place, x, y, safe, level, rest)
XBUFFER_EVOLVES(example::Place, example::Place1)
XBUFFER_MESSAGE(example::Place, "example.Place")

namespace {

using namespace sample;
using game::Lib;
using lib::XErrc, lib::XLink;

const std::string UNIT = "example.Unit {id u32, name string, path [u16], notes <u8 string>, target ?u32}";
const std::string PLACE = "example.Place {x i32, y i32, safe bool, level u8, rest spare2} "
                          "from {x i32, y i32, safe bool, rest spare3}";

template <class T>
const T* const NO_OBJECT = nullptr;

std::string bytes_of(std::string_view hex) {
    std::string bytes;
    for (std::size_t i = 0; i < hex.size(); i += 3) {
        bytes += static_cast<char>(std::stoi(std::string(hex.substr(i, 2)), nullptr, 16));
    }
    return bytes;
}

// Every way to change one byte that makes a difference somewhere, each shorter message, and a longer one.
template <class F>
void damage(const std::string& message, F&& check) {
    std::string damaged = message;
    for (std::size_t at = 0; at != message.size(); ++at) {
        const auto was = static_cast<unsigned char>(message[at]);
        for (const int byte : {0, 1, 2, 0x20, 0x7f, 0x80, 0xff, was ^ 1, was ^ 2, was ^ 4, was ^ 8, was ^ 0x40, was ^ 0x80}) {
            if (byte != was) {
                damaged[at] = static_cast<char>(byte);
                test::gWhere = "byte " + std::to_string(at) + " is " + std::to_string(byte);
                check(damaged);
            }
        }
        damaged[at] = message[at];
        test::gWhere = "the first " + std::to_string(at) + " bytes";
        check(message.substr(0, at));
    }
    test::gWhere = "one byte more";
    check(message + '\0');
    test::gWhere.clear();
}

void same_answer(XErrc got, XErrc expected) {
    const auto text = [](XErrc code) { return std::to_string(static_cast<int>(code)); };
    EXPECT_THAT(got == expected, text(got) + " instead of " + text(expected));
}

// ---------------------------------------------------------------- the hello

// What the page says about a hello that arrives, with the words of handshake_check().
XErrc judge(const std::vector<checker::Message>& mine, std::string_view hello) {
    const std::optional<checker::Hello> theirs = checker::read_hello(hello);
    return !theirs ? XErrc::damaged : checker::can_exchange(checker::hello_of(mine), *theirs) ? XErrc::ok : XErrc::wrong_type;
}

template <class... Ts>
void hello() {
    const std::vector<checker::Message> types{describe(NO_OBJECT<Ts>)...};
    const std::string hello = lib::handshake_hello<Ts...>();
    EXPECT(hello == checker::write_hello(checker::hello_of(types)));
    EXPECT(judge(types, hello) == XErrc::ok);
    const auto check = [&](const std::string& bytes) {
        same_answer(lib::handshake_check<Ts...>(bytes).code(), judge(types, bytes));
    };
    damage(hello, check);
    // Hellos that are right in themselves, or nearly so.
    std::mt19937_64 random(types.size());
    for (int i = 0; i != 2000; ++i) {
        checker::Hello other = checker::hello_of(types);
        other.format += random() % 16 == 0;
        std::shuffle(other.messages.begin(), other.messages.end(), random);
        other.messages.resize(random() % (types.size() + 1));
        for (checker::Hello::Known& message : other.messages) {
            message.fingerprint += random() % 16 == 0;
            if (random() % 16 == 0) {
                message.name += static_cast<char>(random());
            }
            for (std::uint64_t changes = random() % 3; changes != 0; --changes) {
                if (random() % 2 == 0 || message.added.empty()) {
                    message.added.push_back(random());
                } else {
                    message.added.erase(message.added.begin() + static_cast<std::ptrdiff_t>(random() % message.added.size()));
                }
            }
            if (random() % 8 != 0) {
                std::sort(message.added.begin(), message.added.end());
            }
            if (random() % 16 == 0 && !message.added.empty()) {
                message.added.push_back(message.added.back());
            }
        }
        if (random() % 8 == 0 && !other.messages.empty()) {
            other.messages.push_back(other.messages.front());   // the same name twice
            other.messages.back().fingerprint += random() % 2;
        }
        test::gWhere = "hello " + std::to_string(i);
        check(checker::write_hello(other));
    }
    test::gWhere.clear();
}

void hellos() {
    const std::string example = bytes_of(
        "58 48 01 01 02 00 00 00 "
        "0d 65 78 61 6d 70 6c 65 2e 50 6c 61 63 65 13 3d 04 31 63 9b de 65 01 00 00 00 5d c5 e0 46 84 e7 03 e8 "
        "0c 65 78 61 6d 70 6c 65 2e 55 6e 69 74 fd 60 45 5c 8e 5e d7 a6 00 00 00 00");
    EXPECT(checker::write_hello(checker::hello_of({checker::parse(PLACE), checker::parse(UNIT)})) == example);
    EXPECT((lib::handshake_hello<example::Place, example::Unit>()) == example);
    hello<Kinds<Lib>>();
    hello<Player1<Lib>, Town<Lib>, Move1<Lib>>();
    hello<Player3<Lib>, Hit<Lib>, Move2<Lib>>();
}

// ---------------------------------------------------------------- the message of the example

const std::string UNIT_MESSAGE = bytes_of(
    "58 4f 01 01 80 00 00 00 fd 60 45 5c 8e 5e d7 a6 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 "
    "07 00 00 00 0e 41 64 61 00 00 00 00 49 00 00 00 03 00 00 00 51 00 00 00 02 00 00 00 09 00 00 00 01 00 00 00 00 00 00 00 "
    "01 00 02 00 00 03 00 00 01 02 00 00 00 00 00 00 16 73 68 6f 72 74 00 00 69 00 00 00 13 00 00 00 "
    "61 20 6e 6f 74 65 20 74 68 61 74 20 69 73 20 6c 6f 6e 67 00 00 00 00 00");

void messages() {
    const checker::Message type = checker::parse(UNIT);
    EXPECT(checker::fingerprint(type) == 0xa6d75e8e5c4560fd && lib::fingerprint<example::Unit>() == 0xa6d75e8e5c4560fd);
    const checker::Result seen = checker::check_compact(type, checker::fingerprint(type), UNIT_MESSAGE);
    EXPECT_THAT(seen.verdict == checker::Verdict::ok, seen.reason);
    EXPECT(checker::pack(type, checker::fingerprint(type), seen.content) == UNIT_MESSAGE);
    lib::XBuffer<example::Unit> unit;
    unit->id = 7;
    unit[unit->name] = "Ada";
    unit[unit->path].append(std::array<std::uint16_t, 3>{1, 2, 768});
    unit[unit[unit->notes][1]] = "short";
    unit[unit[unit->notes][2]] = "a note that is long";
    unit->target = 9U;
    EXPECT(test::packed(unit) == UNIT_MESSAGE);
}

// ---------------------------------------------------------------- fixed messages

template <class T>
void fixed(const T& value) {
    const checker::Message type = describe(NO_OBJECT<T>);
    const checker::u64 fingerprint = checker::fingerprint(type);
    alignas(8) std::array<std::byte, lib::fixed_size<T>> bytes;
    EXPECT(lib::write_fixed(std::span(bytes), value) == bytes.size());
    const std::string message(test::text_of(bytes));
    const checker::Result read = checker::check_fixed(type, fingerprint, message);
    EXPECT_THAT(read.verdict == checker::Verdict::ok, read.reason);
    EXPECT(read.content == test::content_of(value));
    EXPECT(checker::write_fixed(type, fingerprint, read.content) == message);
    damage(message, [&](const std::string& damaged) {
        const test::Aligned aligned(damaged);
        const T* const seen = lib::view_fixed<XLink::untrusted, T>(aligned.bytes());
        const checker::Result expected = checker::check_fixed(type, fingerprint, damaged);
        EXPECT_THAT((seen != nullptr) == (expected.verdict == checker::Verdict::ok), expected.reason);
        if (seen != nullptr) {
            EXPECT(test::content_of(*seen) == expected.content);
        }
    });
}
template <class T>
void fixed() {
    T value{};
    fixed(value);
    fill(value);
    fixed(value);
}

void fixed_messages() {
    const std::string example = bytes_of("58 46 01 00 0c 00 00 00 13 3d 04 31 63 9b de 65 ff ff ff ff 02 00 00 00 01 04 00 00");
    std::array<std::byte, lib::fixed_size<example::Place>> bytes;
    EXPECT(lib::write_fixed(std::span(bytes), example::Place{-1, 2, true, 4, {}}) == bytes.size());
    EXPECT(test::text_of(bytes) == example);
    const checker::Message type = checker::parse(PLACE);
    const checker::Result read = checker::check_fixed(type, checker::fingerprint(type), example);
    EXPECT_THAT(read.verdict == checker::Verdict::ok, read.reason);
    EXPECT(read.content.parts[1].bytes[0] == 2 && read.content.parts[3].bytes[0] == 4);
    fixed<Hit<Lib>>();
    fixed<Move1<Lib>>();
    fixed<Move2<Lib>>();
}

// ---------------------------------------------------------------- deltas

using Answer = checker::DeltaReader::Answer;
XErrc code(Answer answer) {
    return answer == Answer::ok ? XErrc::ok : answer == Answer::damaged ? XErrc::damaged
                                          : answer == Answer::wrong_type ? XErrc::wrong_type : XErrc::need_whole;
}

// Frames for the message of the example, one after the other, without the first 12 bytes. Its block 0 has the header, the root and
// the value 1 of the path; block 1 has the path from byte 72 on, the keys, the values and the long note.
struct ByHand {
    const char* what;
    int flags;
    const char* bytes;
    XErrc answer;
};
const ByHand FRAMES[] = {
    {"the example of the page: the second number of the path becomes 0x0405", 4, "01 02 02 0c 05 04", XErrc::ok},
    {"nothing", 0, "02", XErrc::ok},
    {"nothing, and a flag that says nothing without a size", 8, "02", XErrc::ok},
    {"nothing, but something follows", 0, "02 00", XErrc::damaged},
    {"nothing, after a frame that is missing", 0, "03", XErrc::need_whole},
    {"a frame that came before", 4, "01 02 02 0c 05 04", XErrc::need_whole},
    {"a flag that no version has", 16, "02", XErrc::wrong_type},
    {"a whole frame without a size", 5, "00 fd 60 45 5c 8e 5e d7 a6 02 02 0c 05 04", XErrc::damaged},
    {"numbers of 5 bytes", 4, "82 80 80 80 00 82 80 80 80 00 02 0c 06 04", XErrc::ok},
    {"a number of 6 bytes", 4, "83 80 80 80 80 00 02 02 0c 06 04", XErrc::damaged},
    {"a number that is too large", 4, "83 80 80 80 10 02 02 0c 06 04", XErrc::damaged},
    {"the largest number", 4, "03 ff ff ff ff 0f 02 0c 06 04", XErrc::damaged},
    {"no blocks, but the flag", 4, "03", XErrc::damaged},
    {"a mask without bytes", 4, "03 02 02 00", XErrc::ok},
    {"a whole word", 4, "04 02 02 ff 01 00 07 04 00 03 00 00", XErrc::ok},
    {"a byte of it is missing", 4, "05 02 02 ff 01 00 07 04 00 03 00", XErrc::damaged},
    {"one byte too many", 4, "05 02 02 04 07 00", XErrc::damaged},
    {"two blocks: the id becomes 8", 4, "05 01 10 01 08 00 02 04 07", XErrc::ok},
    {"a block that is missing", 4, "06 01 10 01 09", XErrc::damaged},
    {"two words: all masks come first", 4, "06 02 06 0c 01 07 04 01", XErrc::ok},
    {"bytes 16 to 23, which are 0", 4, "07 00 04 01 00", XErrc::ok},
    {"bytes 8 to 15", 4, "08 00 02 01 ca", XErrc::damaged},
    {"bytes 0 to 7", 4, "08 00 01 80 01", XErrc::damaged},
    {"the last word", 4, "08 02 80 80 00", XErrc::ok},
    {"a word behind it", 4, "09 04 01 01 00", XErrc::damaged},
    {"all of block 1", 4,
     "09 02 00 01 00 00 00 00 00 00 00 01 00 07 04 00 03 00 00 01 02 00 00 00 00 00 00 16 73 68 6f 72 74 00 00 69 00 00 00 13 "
     "00 00 00 61 20 6e 6f 74 65 20 74 68 61 74 20 69 73 20 6c 6f 6e 67 00 00 00 00 00", XErrc::ok},
    {"nearly all of it", 4,
     "0a 02 00 01 00 00 00 00 00 00 00 01 00 07 04 00 03 00 00 01 02 00 00 00 00 00 00 16 73 68 6f 72 74 00 00 69 00 00 00 13 "
     "00 00 00 61 20 6e 6f 74 65 20 74 68 61 74 20 69 73 20 6c 6f 6e 67 00 00 00 00", XErrc::damaged},
    {"all of block 0", 4,
     "0a 00 00 58 4f 01 01 80 00 00 00 fd 60 45 5c 8e 5e d7 a6 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 08 00 00 00 0e "
     "41 64 61 00 00 00 00 49 00 00 00 03 00 00 00 51 00 00 00 02 00 00 00 09 00 00 00", XErrc::damaged},
    {"a larger image", 2, "0a 14", XErrc::ok},
    {"the size that it has", 10, "0b 14", XErrc::ok},
    {"a word that is new", 6, "0c 15 04 10 ff 00 00 00 00 00 00 00 00", XErrc::ok},
    {"a word behind the new end", 4, "0d 04 20 01 00", XErrc::damaged},
    {"all of the last block, which is shorter", 4,
     "0d 04 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 "
     "00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00", XErrc::damaged},
    {"the size from before", 10, "0d 10", XErrc::ok},
    {"no room for the record", 2, "0e 08", XErrc::damaged},
    {"a size that is too large", 2, "0e 80 80 80 80 01", XErrc::over_limit},
};

void the_example() {
    const checker::Message type = checker::parse(UNIT);
    const checker::u64 fingerprint = checker::fingerprint(type);
    const std::string start = bytes_of("58 44 01 04 a1 31 40 3f 59 2a 29 b6");
    // A whole frame with the message, as two blocks: the words 0 and 1 of the first one are not in it.
    std::string whole = start + '\0';
    checker::append_number(whole, fingerprint, 8);
    whole += '\x10';
    whole += bytes_of("01 fc ff ff ff ff ff ff") + UNIT_MESSAGE.substr(16, 48) + bytes_of("00 00") + UNIT_MESSAGE.substr(64);
    whole[3] = 15;
    checker::DeltaReader reader(type, fingerprint);
    EXPECT(reader.apply(whole) == Answer::ok && reader.image() == UNIT_MESSAGE);
    lib::XBuffer<example::Unit> buffer;
    lib::XDeltaReceiver<example::Unit> receiver;
    EXPECT(receiver.apply(buffer, whole, checker::MAX_USED) && test::packed(buffer) == UNIT_MESSAGE);
    for (const ByHand& frame : FRAMES) {
        test::gWhere = frame.what;
        std::string bytes = start + bytes_of(frame.bytes);
        bytes[3] = static_cast<char>(frame.flags);
        same_answer(receiver.apply(buffer, bytes, checker::MAX_USED).code(), frame.answer);
        same_answer(code(reader.apply(bytes)), frame.answer == XErrc::over_limit ? XErrc::damaged : frame.answer);
    }
    test::gWhere.clear();
    std::string message = UNIT_MESSAGE;
    message[32] = 8;   // what these frames have changed: the id and the second number of the path
    message[74] = 7;
    message[75] = 4;
    EXPECT(reader.image() == message && test::packed(buffer) == message);

    // What the library writes for the example.
    lib::XBuffer<example::Unit> unit;
    lib::XDeltaSender<example::Unit> sender;
    std::string frame;
    EXPECT(lib::XReceiver<XLink::trusted>(UNIT_MESSAGE.size()).load(unit, UNIT_MESSAGE) && sender.next(unit, frame));
    unit[unit->path][1] = 0x0405;
    EXPECT(sender.next(unit, frame));
    EXPECT(frame.size() == 18 && frame.substr(0, 4) == start.substr(0, 4) && frame.substr(12) == bytes_of(FRAMES[0].bytes));
}

// Two images from the same frames, for all that happens to a town.
template <class In>
void deltas(std::uint32_t seed) {
    using T = Town<In>;
    const checker::Message type = describe(NO_OBJECT<T>);
    checker::DeltaReader reader(type, checker::fingerprint(type)), late = reader;
    lib::XBuffer<T> town, received;
    lib::XDeltaSender<T> sender;
    lib::XDeltaReceiver<T> receiver;
    std::mt19937 random(seed);
    std::uint32_t step = 0;
    std::string frame, whole;
    EXPECT(sender.next(town, frame));
    EXPECT(reader.apply(frame) == Answer::ok && receiver.apply(received, frame, test::LARGE_LIMIT));
    for (std::uint32_t i = 0; i != 120; ++i) {
        const std::uint32_t steps = random() % 4, numbers = random() % 4;
        test::gWhere = "seed " + std::to_string(seed) + ", frame " + std::to_string(i);
        if (i % 3 == 0) {   // next() looks only at the places that this has named
            EXPECT(sender.transact(town, [&](const T& root, lib::XWriter& writer) {
                writer[root.name] = std::string(i, 'n');
                writer[root.log].push_back(i);
                for (std::uint32_t k = 0; k != steps; ++k) {
                    writer[writer[root.by_row][static_cast<std::int16_t>(random() % 60)]] = "row " + std::to_string(i);
                }
                writer[root.counts].erase(numbers);
                return true;
            }));
        } else {
            for (std::uint32_t k = 0; k != steps; ++k) {
                change(town, *town, step++);
            }
            if (numbers == 0) {
                for (auto&& entry : town[town->counts]) {
                    entry.second = -entry.second;
                }
            }
            if (i % 40 == 38) {
                town[town->by_text].clear();
                town[town->parts].clear();
            }
        }
        if (i % 50 == 49) {
            sender.restart();
        }
        EXPECT(sender.next(town, frame));
        if (i % 30 == 17) {   // small enough for this
            damage(frame.size() < 1500 ? frame : frame.substr(0, 40), [&](const std::string& damaged) {
                checker::DeltaReader reader_copy = reader;
                lib::XBuffer<T> copy;
                EXPECT(copy.copy_from(received));
                lib::XDeltaReceiver<T> receiver_copy = receiver;
                const XErrc got = receiver_copy.apply(copy, damaged, checker::MAX_USED).code();
                same_answer(got, code(reader_copy.apply(damaged)));
            });
            test::gWhere = "after damaged frames";
        }
        const auto send = [&] {
            EXPECT(reader.apply(frame) == Answer::ok && receiver.apply(received, frame, test::LARGE_LIMIT));
            same_answer(code(late.apply(frame)), i < 10 ? XErrc::need_whole : XErrc::ok);   // it has no frame yet
        };
        send();
        const std::string image = test::borrowed(town);   // which can move everything
        EXPECT(sender.next(town, frame));
        send();
        const checker::Image seen = checker::check_image(type, checker::fingerprint(type), reader.image(), test::IS_MARKED<T>);
        EXPECT_THAT(seen.faults.empty(), seen.faults.empty() ? "" : seen.faults[0]);
        EXPECT(seen.content == test::content_in(town) && test::content_in(received) == seen.content);
        // borrow() of a debug build fills what has died since next() with its pattern, and that is not a change.
        EXPECT(XBUFFER_DEBUG || reader.image() == image);
        if (i % 25 == 9) {   // one that joins later
            EXPECT(sender.whole(whole) && late.apply(whole) == Answer::ok);
        }
        EXPECT(i < 9 || late.image() == reader.image());
    }
    test::gWhere.clear();
}

}  // namespace

int main() {
    messages();
    hellos();
    fixed_messages();
    the_example();
    for (std::uint32_t seed = 1; seed != 4; ++seed) {
        deltas<Lib>(seed);
        deltas<game::Marked>(seed);
    }
    return test::finish("test_format");
}
