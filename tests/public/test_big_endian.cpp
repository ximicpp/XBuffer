// The conversion of messages for hosts with the highest byte first. It can go both ways on every host, so this test turns
// messages into those of a host with the other byte order and back: also on x86, where the sanitizers see what damaged bytes
// could do. That a program on such a host gets along with all others show the other tests there, by way of byte_order.hpp.
//
//   test_big_endian [SEED [MESSAGES]]
#include "../format/random_messages.hpp"
#include "byte_order.hpp"
#include "random_change.hpp"
#include "verify.hpp"

#include <xbuffer/ext/big_endian.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace shelf {

// Signposts with every size of number, and with the first characters of a text.
struct Shelf {
    lib::XMap<lib::XString, lib::XVector<std::uint16_t>> by_name;
    lib::XMap<std::uint8_t, lib::XString> by_byte;
    lib::XMap<std::int16_t, lib::XString> by_short;
    lib::XMap<std::uint64_t, lib::XVector<double>> by_long;
};

}  // namespace shelf

XBUFFER_RECORD(shelf::Shelf, by_name, by_byte, by_short, by_long)
XBUFFER_MESSAGE(shelf::Shelf, "test.Shelf")

namespace {

using lib::XErrc, lib::XLink;
using test::Random;
namespace image = lib::image;

const lib::XReceiver<XLink::untrusted> UNTRUSTED(test::LARGE_LIMIT);
const lib::XReceiver<XLink::trusted> TRUSTED(test::LARGE_LIMIT);

// The hash of the packed messages below on a host with the highest byte first. Such a host has written them itself.
constexpr std::uint64_t HIGHEST_FIRST = 0xb381622b0a21cf88;
std::uint64_t gHash = 0xcbf29ce484222325;
void add_to_hash(std::string_view bytes) {
    for (const char c : bytes) {
        gHash = (gHash ^ static_cast<unsigned char>(c)) * 0x100000001b3;
    }
}

// Bytes at any address, in memory that ends with them, so that a sanitizer sees an access behind them.
class Bytes {
public:
    Bytes(std::string_view text, std::size_t offset)
        : mBytes(new std::byte[offset + text.size()]), mOffset(offset), mSize(text.size()) {
        std::copy_n(reinterpret_cast<const std::byte*>(text.data()), text.size(), mBytes.get() + offset);
    }
    std::span<std::byte> span() const { return {mBytes.get() + mOffset, mSize}; }
    std::string_view text() const { return {reinterpret_cast<const char*>(mBytes.get() + mOffset), mSize}; }

private:
    std::unique_ptr<std::byte[]> mBytes;
    std::size_t mOffset;
    std::size_t mSize;
};

void change_shelf(shelf::Shelf& shelf, Random& random) {
    const auto number = [&](std::uint64_t below) { return random() % below; };
    const std::string name = checker::random_text(random);
    const std::uint64_t key = number(40);
    switch (number(10)) {
        case 0:
            shelf.by_name.erase(name);
            shelf.by_byte.erase(static_cast<std::uint8_t>(key));
            break;
        case 1:
            shelf.by_short.erase(static_cast<std::int16_t>(key));
            shelf.by_long.erase(key << 40);
            break;
        case 2:
        case 3:
            shelf.by_name[name].push_back(static_cast<std::uint16_t>(key));
            break;
        case 4:
        case 5:
            shelf.by_byte[static_cast<std::uint8_t>(key)] = name;
            break;
        case 6:
        case 7:
            shelf.by_short[static_cast<std::int16_t>(key)] = name;
            break;
        default:
            shelf.by_long[key << 40].push_back(static_cast<double>(key) / 8);
    }
}
template <class Unit>
void change_shelf(Unit& unit, Random& random) {
    test::change(unit, Random(random()));
}

template <class T>
class Test {
public:
    explicit Test(std::uint64_t seed) : mRandom(seed) {}

    void run(int messages) {
        for (int i = 0; i != messages && test::gFailures == 0; ++i) {
            test::gWhere = "message " + std::to_string(i);
            EXPECT(mBuffer.edit([&](T& root) {
                for (int change = 0; change != 25; ++change) {
                    change_shelf(root, mRandom);
                }
            }));
            const std::string packed = test::packed(mBuffer);
            const std::string theirs = there_and_back(packed, true);
            add_to_hash(std::endian::native == std::endian::big ? packed : theirs);
            const std::string lies_here(test::text_of(mBuffer.borrow()));
            const std::string lies_there = there_and_back(lies_here, false);
            for (int k = 0; k != 20; ++k) {
                test::gWhere = "message " + std::to_string(i) + ", damage " + std::to_string(k);
                damaged_arrives(theirs);
                damaged_arrives(lies_there);
                damaged_leaves(k % 2 != 0 ? packed : lies_here);
            }
        }
        test::gWhere.clear();
        EXPECT_THAT(mTaken != 0 && mRefused != 0, "damage that shows nothing");
    }

private:
    static XErrc leaves(std::span<std::byte> message) { return image::convert_leaving<T>(message); }
    template <XLink L>
    static XErrc arrives(std::span<std::byte> message, std::size_t limit = test::LARGE_LIMIT) {
        return image::convert_arriving<L, T>(message, limit);
    }
    Bytes copy(std::string_view text) { return Bytes(text, static_cast<std::size_t>(mRandom() % 8)); }

    // Returns the message as it is on the other host.
    std::string there_and_back(const std::string& message, bool is_packed) {
        const Bytes bytes = copy(message);
        EXPECT(leaves(bytes.span()) == XErrc::ok);
        const std::string theirs(bytes.text());
        // Without the conversion it is a message of another type, and a second one changes nothing.
        EXPECT(leaves(bytes.span()) == XErrc::wrong_type && bytes.text() == theirs);
        lib::XBuffer<T> buffer(test::LARGE_LIMIT);
        EXPECT(TRUSTED.load(buffer, theirs).code() == XErrc::wrong_type);
        EXPECT(UNTRUSTED.load(buffer, theirs).code() == XErrc::wrong_type);

        EXPECT(arrives<XLink::trusted>(bytes.span()) == XErrc::ok);
        EXPECT(bytes.text() == message);
        // The untrusted link says the same about it on both hosts, here in two steps.
        const Bytes again = copy(theirs);
        const XErrc first = arrives<XLink::untrusted>(again.span());
        const XErrc code = first != XErrc::ok ? first : UNTRUSTED.load(buffer, again.span()).code();
        EXPECT(code == UNTRUSTED.load(buffer, message).code());
        EXPECT(code == XErrc::ok || !is_packed);
        EXPECT(code != XErrc::ok || again.text() == message);

        EXPECT(arrives<XLink::trusted>(copy(theirs).span(), message.size()) == XErrc::ok);
        EXPECT(arrives<XLink::trusted>(copy(theirs).span(), message.size() - 1) == XErrc::over_limit);
        EXPECT(arrives<XLink::untrusted>(copy(theirs).span(), message.size() - 1) == XErrc::over_limit);
        return theirs;
    }

    void damaged_arrives(const std::string& theirs) {
        std::string damaged = theirs;
        checker::damage(damaged, {}, mRandom);
        const Bytes trusted = copy(damaged);
        (void)arrives<XLink::trusted>(trusted.span());  // whatever is in it, nothing else is touched
        const Bytes untrusted = copy(damaged);
        if (arrives<XLink::untrusted>(untrusted.span()) != XErrc::ok) {
            ++mRefused;
            return;
        }
        lib::XBuffer<T> buffer(test::LARGE_LIMIT);
        if (UNTRUSTED.load(buffer, untrusted.span())) {
            ++mTaken;
            EXPECT(leaves(untrusted.span()) == XErrc::ok && untrusted.text() == damaged);
        }
    }
    void damaged_leaves(std::string message) {
        checker::damage(message, {}, mRandom);
        const Bytes bytes = copy(message);
        (void)leaves(bytes.span());
    }

    Random mRandom;
    lib::XBuffer<T> mBuffer{test::LARGE_LIMIT};
    int mTaken = 0;
    int mRefused = 0;
};

// The two calls of a program. Where nothing has to be converted they look at nothing.
void calls() {
    lib::XBuffer<shelf::Shelf> buffer;
    EXPECT(buffer.edit([](shelf::Shelf& shelf) { shelf.by_name["a"].push_back(1); }));
    std::string message;
    EXPECT(buffer.pack(message));
    const std::string before = message;
    constexpr bool CONVERTS = std::endian::native == std::endian::big;
    EXPECT(lib::to_little_endian<shelf::Shelf>(message));
    EXPECT((message != before) == CONVERTS);
    EXPECT(message[4] == static_cast<char>(message.size()));  // the lowest byte of `used`
    EXPECT(lib::to_little_endian<shelf::Shelf>(message).code() == (CONVERTS ? XErrc::wrong_type : XErrc::ok));
    EXPECT(lib::to_host_order<shelf::Shelf>(UNTRUSTED, std::span(message)));
    EXPECT(message == before);
    // In the memory that the buffer gives for it.
    EXPECT(lib::to_little_endian<shelf::Shelf>(message));
    auto incoming = UNTRUSTED.prepare(buffer, message.size());
    REQUIRE(incoming);
    std::copy_n(message.data(), message.size(), reinterpret_cast<char*>(incoming.data()));
    EXPECT(lib::to_host_order<shelf::Shelf>(UNTRUSTED, std::span(incoming.data(), incoming.size())));
    EXPECT(incoming.commit(buffer));
    EXPECT(test::packed(buffer) == before);
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int messages = static_cast<int>(test::argument(argc, argv, 2, 150));
    Test<game::Unit<game::Lib>>(seed).run(messages);
    Test<game::Unit<game::Marked>>(seed).run(messages);
    Test<shelf::Shelf>(seed).run(messages);
    EXPECT_THAT(argc > 1 || gHash == HIGHEST_FIRST, std::to_string(gHash));
    calls();
    return test::finish("test_big_endian");
}
