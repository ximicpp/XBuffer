// The blocks of a message in sizes that random changes of small messages do not reach: each size finds its dead block again, also
// those of many megabytes. And two rules about what an image holds besides the content: nothing that depends on where the message
// lies, and in a message for players nothing that was dropped, also when there is no memory to lay it out anew.
#include "verify.hpp"

#include <xbuffer/message.hpp>

#include "heap.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace game {

template <class In>
struct Archive {
    typename In::template Vector<typename In::String> texts;
    typename In::template Vector<std::uint64_t> numbers;
};
GAME_FIELDS(Archive, a, b)

template <class In>
checker::Message describe(const Archive<In>*) {
    return checker::parse("test.Archive {texts [string], numbers [u64]}");
}

}  // namespace game

GAME_RECORD(game::Archive, texts, numbers)
XBUFFER_MESSAGE(game::Archive<game::Lib>, "test.Archive")
XBUFFER_CLIENT_MESSAGE(game::Archive<game::Marked>, "test.Archive")

namespace {

using test::LARGE_LIMIT;
using test::Trusted;

constexpr std::uint32_t MB = 1u << 20;

// A text whose block has this many bytes: it is written once, so there is no room in it.
std::string text(std::uint32_t block, char letter) { return std::string(block - 3, letter); }

template <class Message>
struct Pair {
    lib::XBuffer<Message> buffer;
    std::vector<std::string> model;

    void add(const std::string& text) {
        buffer[buffer->texts].emplace_back(text);
        model.push_back(text);
    }
    // Its block is dead then.
    void erase(std::size_t index) {
        buffer[buffer->texts].erase(buffer[buffer->texts].begin() + static_cast<std::ptrdiff_t>(index));
        model.erase(model.begin() + static_cast<std::ptrdiff_t>(index));
    }
    void check() {
        game::Archive<game::Std> expected;
        expected.texts = model;
        test::verify(buffer, expected);
    }
};

// A block of each size dies, and the next one of this size is in its place: the message does not grow.
template <class Message>
void every_size() {
    std::vector<std::uint32_t> sizes;
    for (std::uint32_t size = 16; size <= 1024; size += 8) {
        sizes.push_back(size);
    }
    for (std::uint32_t size = 1024; size <= 16 * MB; size *= 2) {   // on both sides of 2^n and 1.5 * 2^n
        for (const std::uint32_t middle : {size, size + size / 2}) {
            sizes.insert(sizes.end(), {middle - 8, middle, middle + 8});
        }
        size = size == 65536 ? 2 * MB : size;   // those between are no different
    }
    for (const std::uint32_t size : sizes) {
        test::gWhere = "a block of " + std::to_string(size);
        Pair<Message> pair;
        pair.buffer[pair.buffer->texts].reserve(8);
        pair.add(text(size, 'a'));
        pair.add("a text that stays behind it");
        const std::size_t before = pair.buffer.size_bytes();
        pair.erase(0);
        EXPECT(pair.buffer.size_bytes() == before);
#if !XBUFFER_DEBUG   // where dead blocks wait
        pair.add(text(size, 'b'));
        const std::size_t now = pair.buffer.size_bytes();
        EXPECT_THAT(now == before, std::to_string(now) + " after " + std::to_string(before));
        pair.erase(1);
        pair.add(text(size + 8, 'c'));   // does not fit
        EXPECT(pair.buffer.size_bytes() == before + size + 8);
#endif
        if (size < MB) {
            pair.check();
        } else {
            const auto texts = pair.buffer[pair.buffer->texts];
            EXPECT(pair.buffer[texts.front()] == pair.model.front() && pair.buffer[texts.back()] == pair.model.back());
        }
    }
    test::gWhere.clear();
}

// Everything from 12 MB on is in one chain. Only its first block is looked at, and one that is too small is not taken.
template <class Message>
void many_megabytes() {
    Pair<Message> pair;
    pair.buffer[pair.buffer->texts].reserve(16);
    for (const std::uint32_t size : {40 * MB, 13 * MB, 20 * MB}) {
        pair.add(text(size, 'a'));
        pair.add("between them");
    }
    [[maybe_unused]] const std::size_t before = pair.buffer.size_bytes();
    pair.erase(0);
    pair.erase(1);
    pair.erase(2);   // 20 MB is in front of the chain now, then 13, then 40
#if !XBUFFER_DEBUG   // where dead blocks wait
    pair.add(text(16 * MB, 'b'));   // from 20 MB, and the rest of 4 MB is a dead block of its own
    EXPECT(pair.buffer.size_bytes() == before);
    pair.add(text(3 * MB, 'c'));
    EXPECT(pair.buffer.size_bytes() == before);
    pair.add(text(12 * MB + 8, 'd'));   // from 13 MB
    EXPECT(pair.buffer.size_bytes() == before);
    pair.add(text(41 * MB, 'e'));
    EXPECT(pair.buffer.size_bytes() == before + 41 * MB);
#endif
    pair.check();   // the checker finds blocks that overlap
    pair.add("one more");
    pair.check();
}

// The same calls give the same image wherever the message lies. In what is not in use a message has what was in the memory before,
// so without a marked type or heap.hpp only the size is the same.
template <class Message>
void no_addresses() {
    const auto build = [](std::size_t reserve) {
        lib::XBuffer<Message> buffer(LARGE_LIMIT);
        EXPECT(buffer.reserve(reserve));
        for (std::uint32_t i = 0; i != 200; ++i) {
            buffer[buffer->texts].emplace_back(text(16 + i % 60 * 8, 'a'));
            buffer[buffer->numbers].push_back(i);
            if (i % 3 == 2) {
                buffer[buffer->texts].erase(buffer[buffer->texts].begin() + i / 3);
            }
        }
        const std::string image = test::borrowed(buffer);
        std::vector<lib::XBuffer<Message>> moved;
        moved.push_back(std::move(buffer));
        EXPECT(test::borrowed(moved[0]) == image);
        return image;
    };
#if TEST_HEAP
    test::gFill = 0x33;
#endif
    const std::string image = build(100000), other = build(200000);
    EXPECT(other.size() == image.size());
    if constexpr (TEST_HEAP || test::IS_MARKED<Message>) {
        EXPECT(other == image);
    }
#if TEST_HEAP
    if (test::IS_MARKED<Message>) {   // where it is all 0 otherwise
        test::gFill = 0x55;
        EXPECT(build(100000) == image);
    }
    test::gFill = -1;
#endif
}

// A record for players is dropped and no memory can be had: then the message is not given out at all.
void dropped_without_memory() {
#if TEST_HEAP
    lib::XBuffer<game::Unit<game::Marked>> buffer(LARGE_LIMIT);
    buffer[buffer[buffer->items].emplace_back().name] = "a SECRET that is dropped with its item";
    buffer[buffer->steps].resize(100000);   // more than the reserve of the library
    EXPECT(buffer.borrow());
    buffer[buffer->items][0] = {};
    {
        const test::NoMemory none;
        for (int i = 0; i != 2; ++i) {   // it does not forget why
            const lib::XWire image = buffer.borrow();
            EXPECT(image.status().code() == lib::XErrc::no_memory && image.size() == 0);
            EXPECT(buffer.tidy().code() == lib::XErrc::no_memory);
        }
        EXPECT(test::packed(buffer).find("SECRET") == std::string::npos);
    }
    EXPECT(test::borrowed(buffer).find("SECRET") == std::string::npos);
    test::verify_itself(buffer);
#endif
}

// The copy of a short text reads and writes up to 32 bytes. What is not of the text must not stay where the message grows later,
// when a buffer for players takes an image of a program without the mark.
void removed_content_behind_a_copy() {
    for (std::size_t length = 0; length != 80; ++length) {
        test::gWhere = "a text of " + std::to_string(length);
        lib::XBuffer<game::Unit<game::Lib>> first(LARGE_LIMIT), server(LARGE_LIMIT);
        first[first->tags[0]] = std::string(length, 't');
        first[first->tags[1]] = "SECRET SECRET SECRET SECRET SECRET";
        EXPECT(Trusted(LARGE_LIMIT).load(server, test::packed(first)));   // so there is no room between the two
        server[server->name] = "a name behind them, or the end of the message would go";
        server[server->tags[1]] = "";
        lib::XBuffer<game::Unit<game::Marked>> players(LARGE_LIMIT);
        players[players->steps].resize(1000);
        EXPECT(players.clear());   // its memory has been in use, and all of it is 0
        EXPECT(Trusted(LARGE_LIMIT).load(players, server.borrow()));
        players[players->steps].reserve(100);
        players[players->steps].push_back(1);
        test::verify_itself(players);   // finds each byte that is neither content nor 0
    }
    test::gWhere.clear();
}

template <class Message>
void all() {
    every_size<Message>();
    many_megabytes<Message>();
    no_addresses<Message>();
}

}  // namespace

int main() {
    all<game::Archive<game::Lib>>();
    all<game::Archive<game::Marked>>();
    dropped_without_memory();
    removed_content_behind_a_copy();
    return test::finish("test_blocks");
}
