// The library against tests/format, which is written from docs/FORMAT.md alone: the examples of that page, fixed messages and
// hellos. Both sides write the same, read the same, and refuse the same damaged bytes. test_damaged_messages.cpp,
// test_model.cpp and others do this for messages and images.
#include "../format/frames.hpp"
#include "samples.hpp"
#include "verify.hpp"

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

}  // namespace

int main() {
    messages();
    hellos();
    fixed_messages();
    return test::finish("test_format");
}
