// What an image holds besides the content: free blocks that the next scope finds again, no addresses, and in a message for
// players nothing that was removed. test_model and test_maps look at every image in the same way; here are the few states that
// random changes of small messages do not reach.
#include "heap.hpp"
#include "verify.hpp"

#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/transact.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace images {

// Large enough that the upper bits of its size look like the size of a free block.
template <class In>
struct Archive {
    typename In::String first;
    typename In::String second;
    typename In::String third;
    typename In::template Vector<std::uint8_t> data;
};
template <class In>
struct Table {
    typename In::template Vector<typename In::template Vector<std::uint64_t>> rows;
    typename In::template Vector<std::uint64_t> last;
};

}  // namespace images
GAME_RECORD(images::Archive, first, second, third, data)
GAME_RECORD(images::Table, rows, last)
XBUFFER_MESSAGE(images::Archive<game::Lib>, "images.Archive")
XBUFFER_MESSAGE(images::Table<game::Lib>, "images.Table")

namespace {

using game::Lib, game::Marked;
using lib::XErrc;
using Archive = images::Archive<Lib>;
using Table = images::Table<Lib>;
using Trusted = lib::XReceiver<lib::XLink::trusted>;

std::string_view image_of(lib::XBuffer<Archive>& buffer) { return test::text_of(buffer.borrow()); }

// A message of more than 16 MiB, or 32, with one free block of 16 bytes, in a buffer that has not looked at its free blocks yet.
void load_archive(lib::XBuffer<Archive>& buffer, std::uint32_t bytes) {
    lib::XBuffer<Archive> first(test::LARGE_LIMIT);
    EXPECT(first.edit([&](Archive& a) {
        a.first = "twelve chars";
        a.data.resize(bytes);
    }));
    EXPECT(first.edit([](Archive& a) { a.first.clear(); }));
    EXPECT(Trusted(test::LARGE_LIMIT).load(buffer, first.borrow()));
}
void expect_texts(lib::XBuffer<Archive>& buffer, std::string_view first, std::string_view second, std::string_view third) {
    lib::XBuffer<Archive> other(test::LARGE_LIMIT);
    EXPECT(Trusted(test::LARGE_LIMIT).load(other, image_of(buffer)));
    for (lib::XBuffer<Archive>* const each : {&buffer, &other}) {
        each->read([&](const Archive& a) { EXPECT(a.first == first && a.second == second && a.third == third); });
    }
}

// A scope that looks at the free blocks and takes none has to leave them as it found them.
void untouched_free_blocks() {
    lib::XBuffer<Archive> buffer(test::LARGE_LIMIT);
    load_archive(buffer, 0x1100000);
    EXPECT(buffer.edit([](Archive& a) {
        a.second = "a text that needs a block of its own, and goes again";
        a.second.clear();
    }));
    EXPECT(buffer.edit([](Archive& a) { a.third = "eleven char"; }));
    EXPECT(buffer.edit([](Archive& a) { a.second = "twelve chars"; }));
    expect_texts(buffer, "", "twelve chars", "eleven char");
}

// After the last free block is taken the buffer does not look for a larger one.
void no_larger_free_blocks() {
    lib::XBuffer<Archive> buffer(test::LARGE_LIMIT);
    load_archive(buffer, 0x2100000);
    EXPECT(buffer.edit([](Archive& a) { a.second = "twelve chars"; }));
    EXPECT(buffer.edit([](Archive& a) { a.third = "twenty characters..."; }));
    expect_texts(buffer, "", "twelve chars", "twenty characters...");
}

// While a scope is open its larger free blocks are linked by their addresses. None of them stays, also when it is put back.
void no_addresses() {
    lib::XBuffer<Table> buffer;
    EXPECT(buffer.reserve(1u << 16));
    EXPECT(buffer.edit([](Table& t) { t.rows.resize(4); }));
    const lib::XStatus put_back = lib::transact(buffer, [](const Table& t, lib::XWriter& w) {
        auto& rows = w.write(t.rows);
        for (std::uint64_t i = 0; i != 600; ++i) {
            for (auto& row : rows) {   // each of them leaves its block to grow
                row.push_back(i);
            }
        }
        return false;
    });
    EXPECT(put_back.code() == XErrc::refused);
    EXPECT(buffer.edit([](Table& t) {
        t.last.reserve(1500);   // what is behind its elements is in the image as it is
        t.last.push_back(7);
    }));
    const lib::XWire image = buffer.borrow();
    const std::string_view bytes = test::text_of(image);
    const auto here = reinterpret_cast<std::uintptr_t>(bytes.data());
    for (std::size_t at = 0; at + sizeof here <= bytes.size(); at += sizeof here) {
        std::uintptr_t word;
        std::memcpy(&word, bytes.data() + at, sizeof word);
        EXPECT_THAT(word - here + (1u << 20) > (2u << 20), "an address at byte " + std::to_string(at));
    }
}

bool shows_a_secret(std::string_view bytes) { return bytes.find("SECR") != bytes.npos || bytes.find("CRET") != bytes.npos; }

// The server's type is not marked, so its deltas bring removed bytes that no player may see. Without memory to pack the content
// borrow() must not give them away.
void removed_content_without_memory() {
#if TEST_HEAP
    lib::XBuffer<game::Unit<Lib>> server;
    EXPECT(server.edit([](game::Unit<Lib>& u) {
        u.name = "a text with a SECRET that is removed again";
        u.steps.resize(200000);   // more than any memory that the thread has kept
    }));
    EXPECT(server.edit([](game::Unit<Lib>& u) { u.name.clear(); }));
    lib::XBuffer<game::Unit<Marked>> players;
    lib::XDeltaSender<game::Unit<Lib>> sender;
    lib::XDeltaReceiver<game::Unit<Marked>> receiver;
    std::string frame;
    EXPECT(shows_a_secret(test::text_of(server.borrow())));   // else this test says nothing
    EXPECT(sender.next(server, frame));
    EXPECT(receiver.apply(players, frame, test::LARGE_LIMIT));
    lib::XDeltaSender<game::Unit<Marked>> to_players;
    {
        const test::NoMemory none;
        const lib::XWire image = players.borrow();
        EXPECT(image.status().code() == XErrc::no_memory && !shows_a_secret(test::text_of(image)));
        EXPECT(to_players.next(players, frame).status().code() == XErrc::no_memory);
    }
    EXPECT(!shows_a_secret(test::text_of(players.borrow())));
    EXPECT(to_players.next(players, frame) && !shows_a_secret(frame));
#endif
}

// A buffer of players takes such an image. The copy of a short block reads and writes up to 32 bytes; what is not of the block
// must not stay where the message grows later.
void removed_content_behind_a_copy() {
    for (std::size_t length = 0; length != 80; ++length) {
        test::gWhere = "a text of " + std::to_string(length);
        lib::XBuffer<game::Unit<Lib>> first, server;
        EXPECT(first.edit([&](game::Unit<Lib>& u) {
            u.tags[0] = std::string(length, 't');
            u.tags[1] = "SECRET SECRET SECRET SECRET SECRET";
        }));
        EXPECT(Trusted(test::LARGE_LIMIT).load(server, test::packed(first)));   // so there is no room between the two
        EXPECT(server.edit([](game::Unit<Lib>& u) {
            u.name = "a name behind them, or the end of the message would go";
            u.tags[1].clear();
        }));
        EXPECT(shows_a_secret(test::text_of(server.borrow())));
        lib::XBuffer<game::Unit<Marked>> players;
        EXPECT(players.edit([](game::Unit<Marked>& u) { u.steps.resize(1000); }));
        EXPECT(players.clear());   // its memory has been in use, and all of it is 0
        EXPECT(Trusted(test::LARGE_LIMIT).load(players, server.borrow()));
        EXPECT(players.edit([](game::Unit<Marked>& u) {
            u.steps.reserve(100);
            u.steps.push_back(1);
        }));
        test::verify_itself(players);   // finds each byte that is neither content nor 0
    }
    test::gWhere.clear();
}

}  // namespace

int main() {
    untouched_free_blocks();
    no_larger_free_blocks();
    no_addresses();
    removed_content_without_memory();
    removed_content_behind_a_copy();
    return test::finish("test_images");
}
