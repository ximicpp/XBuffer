// Records with more containers and flags than Clang folds in one expression: an array of a few hundred texts is enough.
#include "library.hpp"
#include "support.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace {

struct Wide {
    std::array<lib::XString, 300> names;
    std::array<lib::XOptional<std::int32_t>, 300> values;
};

struct Message {
    lib::XVector<Wide> wides;
    lib::XMap<std::int32_t, Wide> by_number;
};

}  // namespace

XBUFFER_RECORD(Wide, names, values)
XBUFFER_RECORD(Message, wides, by_number)
XBUFFER_MESSAGE(Message, "test.Wide")

namespace {

std::string name_of(std::size_t i) { return std::string(i % 40, static_cast<char>('a' + i % 26)); }

void fill(Wide& wide) {
    for (std::size_t i = 0; i != 300; ++i) {
        wide.names[i] = name_of(i);
        if (i % 3 == 0) {
            wide.values[i] = static_cast<std::int32_t>(i);
        }
    }
}
bool is_filled(const Wide& wide) {
    for (std::size_t i = 0; i != 300; ++i) {
        if (wide.names[i] != name_of(i) || wide.values[i].has_value() != (i % 3 == 0) ||
            (i % 3 == 0 && *wide.values[i] != static_cast<std::int32_t>(i))) {
            return false;
        }
    }
    return true;
}

bool is_whole(const Message& message) {
    return message.wides.size() == 2 && is_filled(message.wides[0]) && is_filled(message.wides[1]) &&
           message.by_number.size() == 1 && message.by_number.contains(5) && is_filled(message.by_number.find(5)->second);
}
template <lib::XLink LINK>
void arrives(lib::XBytes message) {
    const lib::XReceiver<LINK> receiver(1u << 20);
    lib::XBuffer<Message> copy(1u << 20);
    EXPECT(receiver.load(copy, message) && copy.read(is_whole));
    const auto view = receiver.template view<Message>(message);
    EXPECT(view && is_whole(*view));
}

// The last text and the last flag are checked like the first ones.
void damage_is_found(lib::XBytes message) {
    const lib::XReceiver<lib::XLink::untrusted> receiver(1u << 20);
    std::vector<std::uint64_t> words((message.size() + 7) / 8);
    std::byte* const bytes = reinterpret_cast<std::byte*>(words.data());
    std::memcpy(bytes, message.data(), message.size());
    const lib::XBytes damaged(bytes, message.size());
    const auto view = receiver.view<Message>(damaged);
    REQUIRE(view);
    const Message& root = *view;
    for (const std::size_t i : {0u, 127u, 128u, 255u, 256u, 299u}) {
        // Of a text the state, of an optional the flag behind its value.
        for (const std::byte* const place : {reinterpret_cast<const std::byte*>(&root.wides[1].names[i]),
                                             reinterpret_cast<const std::byte*>(&root.wides[1].values[i]) + sizeof(std::int32_t)}) {
            const std::size_t at = static_cast<std::size_t>(place - bytes);
            const std::byte old = std::exchange(bytes[at], std::byte{0xff});
            lib::XBuffer<Message> copy(1u << 20);
            EXPECT(!receiver.load(copy, damaged));
            EXPECT(!receiver.view<Message>(damaged));
            bytes[at] = old;
        }
    }
    EXPECT(receiver.view<Message>(damaged));
}

}  // namespace

int main() {
    lib::XBuffer<Message> buffer(1u << 20);
    EXPECT(buffer.edit([](Message& message) {
        for (int i = 0; i != 3; ++i) {
            fill(message.wides.emplace_back());
        }
        message.wides.insert(message.wides.begin(), Wide{});
        message.wides.erase(message.wides.begin(), message.wides.begin() + 2);
        fill(message.by_number[5]);
        fill(message.by_number[4]);
        message.by_number.erase(4);
    }));
    EXPECT(buffer.read(is_whole));
    std::vector<std::byte> packed;
    EXPECT(buffer.pack(packed));
    arrives<lib::XLink::trusted>(packed);
    arrives<lib::XLink::untrusted>(packed);
    damage_is_found(packed);
    return test::finish("test_wide_records");
}
