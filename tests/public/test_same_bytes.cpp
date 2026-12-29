// The same program sends the same bytes on every platform, and each platform goes on with a message of any other.
//
//   test_same_bytes               the packed messages of this platform have the bytes that are written down here
//   test_same_bytes --write FILE  writes the messages of this platform, packed and as they lie in memory
//   test_same_bytes --read FILE   reads those of another platform and does with them what that one did
#include "random_change.hpp"
#include "verify.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace {

using Model = game::Unit<game::Std>;
using Random = test::Random;

// The hash of all packed messages. It changes with the format and with random_change.hpp.
constexpr std::uint64_t PACKED = 0x2e049c5ff8865c09;
constexpr int MESSAGES = 60;   // of each of the two types
constexpr int CHANGES = 40;    // from one message to the next

constexpr std::uint64_t START = 0xcbf29ce484222325;
std::uint64_t hash_of(std::string_view bytes, std::uint64_t hash) {
    for (const char c : bytes) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001b3;
    }
    return hash;
}

// Lengths have four bytes, lowest first.
void append(std::string& file, std::string_view message) {
    for (int shift = 0; shift != 32; shift += 8) {
        file.push_back(static_cast<char>(message.size() >> shift));
    }
    file.append(message);
}
std::string_view take(std::string_view& file) {
    REQUIRE(file.size() >= 4);
    const auto size = static_cast<std::size_t>(checker::read(reinterpret_cast<const unsigned char*>(file.data()), 4));
    REQUIRE(file.size() - 4 >= size);
    const std::string_view message = file.substr(4, size);
    file.remove_prefix(4 + size);
    return message;
}

// A buffer that changes from message to message. With `theirs` the messages of another platform take its place in turn.
template <class Message>
void run(std::uint64_t& packed, std::string& written, std::string_view* theirs) {
    lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
    Model model{};
    Random random(7);
    for (int i = 0; i != MESSAGES; ++i) {
        test::gWhere = "message " + std::to_string(i) + (test::IS_MARKED<Message> ? ", marked" : "");
        EXPECT(buffer.edit([&](Message& unit) {
            for (int change = 0; change != CHANGES; ++change) {
                const Random same(random());
                test::change(unit, same);
                test::change(model, same);
            }
        }));
        test::verify(buffer, model);
        const std::string message = test::to_wire<Message>(test::packed(buffer));
        packed = hash_of(message, packed);
        append(written, message);
        append(written, test::to_wire<Message>(std::string(test::text_of(buffer.borrow()))));
        if (theirs != nullptr) {
            std::string their_message(take(*theirs)), their_image(take(*theirs));
            EXPECT(their_message == message);
            lib::XBuffer<Message> other(test::LARGE_LIMIT);
            for (std::string* const each : {&their_message, &their_image}) {
                const lib::XReceiver<lib::XLink::trusted> receiver(test::LARGE_LIMIT);
                EXPECT(test::from_wire<Message>(receiver, *each));
                EXPECT(receiver.load(other, *each));
                test::verify(other, model);
                EXPECT(test::to_wire<Message>(test::packed(other)) == message);
            }
            EXPECT(lib::XReceiver<lib::XLink::untrusted>(test::LARGE_LIMIT).load(i % 2 == 0 ? buffer : other, their_message));
            if (i % 2 != 0) {
                EXPECT(lib::XReceiver<lib::XLink::trusted>(test::LARGE_LIMIT).load(buffer, their_image));
            }
            test::verify(buffer, model);
        }
    }
    test::gWhere.clear();
}

}  // namespace

int main(int argc, char** argv) {
    const std::string_view what = argc == 3 ? argv[1] : "";
    std::string theirs, written;
    if (what == "--read") {
        std::ifstream file(argv[2], std::ios::binary);
        theirs.assign(std::istreambuf_iterator<char>(file), {});
        REQUIRE(!theirs.empty());
    }
    std::string_view rest = theirs;
    std::string_view* const messages = what == "--read" ? &rest : nullptr;
    std::uint64_t packed = START;
    run<game::Unit<game::Lib>>(packed, written, messages);
    run<game::Unit<game::Marked>>(packed, written, messages);
    EXPECT(packed == PACKED);
    EXPECT(rest.empty());
    if (what == "--write") {
        std::ofstream file(argv[2], std::ios::binary);
        file.write(written.data(), static_cast<std::streamsize>(written.size()));
        EXPECT(file.good());
    }
    std::printf("%zu bytes, hash of the packed messages 0x%016llx, with the images 0x%016llx\n", written.size(),
                static_cast<unsigned long long>(packed), static_cast<unsigned long long>(hash_of(written, START)));
    return test::finish("test_same_bytes");
}
