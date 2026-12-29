// The untrusted link against the checker of tests/format, which shares no code with the library: both take the same
// messages and refuse the same ones with the same code, a refused message changes nothing, and what is taken packs to the
// same bytes again. view() only makes sure that the content can be read: it takes every message that load() takes, and
// what it takes besides can be read to its end, searched, and copied into a buffer. Each rule for compact messages in
// docs/FORMAT.md is broken alone.
//
//   test_damaged_messages [SEED [MESSAGES]]     best with the address and undefined behaviour sanitizers
#include "../format/random_messages.hpp"
#include "samples.hpp"
#include "verify.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <string>

namespace game {

// It ends 4 bytes in front of the first block.
template <class In>
struct Odd {
    std::uint32_t id;
    typename In::template Map<std::uint16_t, std::uint8_t> small;
    typename In::template Map<typename In::String, std::int16_t> texts;
    typename In::template Vector<std::uint16_t> list;
};
GAME_FIELDS(Odd, a, b, c, d)

template <class In>
checker::Message describe(const Odd<In>*) {
    return checker::parse("test.Odd {id u32, small <u16 u8>, texts <string i16>, list [u16]}");
}

}  // namespace game

GAME_RECORD(game::Odd, id, small, texts, list)
XBUFFER_MESSAGE(game::Odd<game::Lib>, "test.Odd")
XBUFFER_CLIENT_MESSAGE(game::Odd<game::Marked>, "test.Odd")

namespace {

using checker::Verdict;
using test::Random;

constexpr std::size_t LIMIT = std::size_t{1} << 26;
const lib::XReceiver<lib::XLink::untrusted> UNTRUSTED(LIMIT);
const lib::XReceiver<lib::XLink::trusted> TRUSTED(LIMIT);

// What was wrong with the damaged messages in which nothing else is, and how often.
std::map<std::string, int> gFaults;

// The bytes in memory of just their size, so that a sanitizer sees a read behind them.
class Bytes {
public:
    explicit Bytes(std::string_view bytes) : mBytes(new std::byte[bytes.size()]), mSize(bytes.size()) {
        std::copy_n(reinterpret_cast<const std::byte*>(bytes.data()), mSize, mBytes.get());
    }
    operator lib::XBytes() const { return {mBytes.get(), mSize}; }

private:
    std::unique_ptr<std::byte[]> mBytes;
    std::size_t mSize;
};

bool same(lib::XErrc code, Verdict verdict) {
    switch (verdict) {
        case Verdict::ok:
            return code == lib::XErrc::ok;
        case Verdict::damaged:
            return code == lib::XErrc::damaged;
        case Verdict::wrong_type:
            return code == lib::XErrc::wrong_type;
        case Verdict::over_limit:
            return code == lib::XErrc::over_limit;
        case Verdict::not_compact:
            return code == lib::XErrc::not_compact;
        case Verdict::damaged_or_not_compact:
            return code == lib::XErrc::damaged || code == lib::XErrc::not_compact;
    }
    return false;
}

template <class Message>
class Test {
public:
    explicit Test(std::uint64_t seed) : mRandom(seed) {
        EXPECT(checker::fingerprint(TYPE) == FINGERPRINT);
        mBefore = checker::pack(TYPE, FINGERPRINT, checker::random_value(*TYPE.root, mRandom, 3));   // what was there before
        EXPECT(UNTRUSTED.load(mTarget, Bytes(mBefore)));
    }

    void run(int messages) {
        for (int i = 0; i != messages && test::gFailures == 0; ++i) {
            const checker::Value content = checker::random_value(*TYPE.root, mRandom, mRandom() % 8 == 0 ? 12 : 3);
            const std::string message = checker::pack(TYPE, FINGERPRINT, content);
            const checker::Result result = checker::check_compact(TYPE, FINGERPRINT, message);
            REQUIRE(result.verdict == Verdict::ok);
            test::gWhere = "message " + std::to_string(i);
            taken(message, content);
            for (int k = 0; k != 24; ++k) {
                test::gWhere = "message " + std::to_string(i) + ", damage " + std::to_string(k);
                std::string damaged = message;
                checker::damage(damaged, result.spots, mRandom);
                if (mRandom() % 32 == 0) {
                    damaged.resize(mRandom() % damaged.size());  // cut off anywhere
                }
                compare(damaged);
            }
            test::gWhere = "message " + std::to_string(i) + ", keys";
            damage_keys(content);
        }
        test::gWhere.clear();
        for (const auto& [verdict, count] : mCounts) {
            std::printf("%8d %s\n", count, name_of(verdict));
        }
        std::printf("%8d damaged ones that view() takes\n", mViews[0]);
    }

private:
    void taken(const std::string& message, const checker::Value& content) {
        const Bytes bytes(message);
        lib::XBuffer<Message> buffer;
        EXPECT(UNTRUSTED.load(buffer, bytes));
        EXPECT(test::content_in(buffer) == content);
        EXPECT(test::packed(buffer) == message);
        const auto view = UNTRUSTED.template view<Message>(bytes);
        EXPECT(view && test::content_in(view) == content);
        EXPECT(TRUSTED.load(buffer, bytes));
        EXPECT(test::packed(buffer) == message);
        EXPECT(lib::XReceiver<lib::XLink::untrusted>(message.size()).load(buffer, bytes));
        EXPECT(lib::XReceiver<lib::XLink::untrusted>(message.size() - 1).load(buffer, bytes).code() ==
               lib::XErrc::over_limit);
        EXPECT(test::packed(buffer) == message);
    }

    // Two neighbours in a map have the same key, or stand in the wrong order: nothing else about the message is wrong.
    void damage_keys(const checker::Value& content) {
        for (std::size_t i = 0; i != content.parts.size(); ++i) {
            const std::size_t size = content.parts[i].parts.size();
            if (TYPE.root->fields[i].type->kind != checker::Kind::map || size < 2) {
                continue;
            }
            const std::size_t first = mRandom() % (size - 1);
            for (const bool equal : {true, false}) {
                checker::Value other = content;
                checker::Value& key = other.parts[i].parts[first].parts[0];
                checker::Value& next = other.parts[i].parts[first + 1].parts[0];
                equal ? void(next = key) : std::swap(key, next);
                const std::string damaged = checker::pack(TYPE, FINGERPRINT, other);
                EXPECT(checker::check_compact(TYPE, FINGERPRINT, damaged).verdict == Verdict::damaged);
                compare(damaged);
            }
        }
    }

    void compare(const std::string& damaged) {
        const checker::Result expected = checker::check_compact(TYPE, FINGERPRINT, damaged);
        ++mCounts[expected.verdict];
        if (expected.faults <= 1) {
            ++gFaults[expected.reason.substr(0, expected.reason.find(" at "))];
        }
        const auto check = [&](const char* call, lib::XErrc code) {
            const std::string more = std::string(call) + " returns " + std::to_string(static_cast<int>(code)) +
                                     ", the checker says " + name_of(expected.verdict) + ": " + expected.reason;
            EXPECT_THAT(same(code, expected.verdict), more);
        };
        // The trusted link looks at the header alone.
        const Bytes bytes(damaged);
        if (const Verdict header = checker::check_header(TYPE, FINGERPRINT, damaged); header != Verdict::ok) {
            EXPECT(same(TRUSTED.load(mTarget, bytes).code(), header));
            EXPECT(same(TRUSTED.template view<Message>(bytes).status().code(), header));
            EXPECT(test::packed(mTarget) == mBefore);
        }
        look_at(bytes, expected);
        check("load", UNTRUSTED.load(mTarget, bytes).code());
        lib::XBuffer<Message> arrived;
        {
            lib::XBuffer<Message> reused;
            auto incoming = UNTRUSTED.prepare(reused, damaged.size());
            REQUIRE(incoming);
            std::copy_n(reinterpret_cast<const std::byte*>(damaged.data()), damaged.size(), incoming.data());
            check("commit", incoming.commit(arrived).code());
        }
        if (expected.verdict == Verdict::ok) {
            EXPECT(test::packed(mTarget) == damaged);
            EXPECT(test::packed(arrived) == damaged);
            mBefore = damaged;
        } else {
            EXPECT(test::packed(mTarget) == mBefore);
            EXPECT(test::packed(arrived) == test::packed(lib::XBuffer<Message>()));
        }
    }

    void look_at(const Bytes& bytes, const checker::Result& expected) {
        const auto view = UNTRUSTED.template view<Message>(bytes);
        const lib::XErrc code = view.status().code();
        if (!view) {
            // It passes over some faults, and what it stops at behind them can be a block with room to spare.
            const bool later = expected.verdict == Verdict::damaged && code == lib::XErrc::not_compact;
            const std::string more = std::string("view refuses, the checker says ") + name_of(expected.verdict);
            EXPECT_THAT(same(code, expected.verdict) || later, more + ": " + expected.reason);
            return;
        }
        EXPECT(expected.verdict != Verdict::wrong_type && expected.verdict != Verdict::over_limit);
        ++mViews[expected.verdict == Verdict::ok];
        const checker::Value content = test::content_in(view);
        if (expected.verdict == Verdict::ok) {
            EXPECT(content == expected.content);
        }
        // Into new blocks, and into those that the messages before have left.
        lib::XBuffer<Message> made;
        made.copy(*made, view, *view);
        EXPECT(test::content_in(made) == content);
        mCopy.copy(*mCopy, view, *view);
        EXPECT(test::content_in(mCopy) == content);
        // Keys in the wrong order may not be found, but nobody looks for them outside the message.
        const auto find_all = [&](const auto& map) {
            for (const auto& entry : view[map]) {
                EXPECT(view[map].contains(entry.first) || expected.verdict != Verdict::ok);
            }
        };
        if constexpr (requires { view->bag; }) {
            find_all(view->bag);
            find_all(view->notes);
        } else if constexpr (requires { view->small; }) {
            find_all(view->small);
            find_all(view->texts);
        } else {
            find_all(view->by_i16);
            find_all(view->by_level);
            find_all(view->by_key);
            find_all(view->by_text);
        }
    }

    static constexpr std::uint64_t FINGERPRINT = lib::fingerprint<Message>();
    const checker::Message& TYPE = test::type_of<Message>();

    Random mRandom;
    lib::XBuffer<Message> mTarget;
    lib::XBuffer<Message> mCopy;
    std::string mBefore;
    std::map<Verdict, int> mCounts;
    int mViews[2] = {};  // taken by view(): damaged ones, and those without a fault
};

// Many handles that name the block of one long string would turn a short message into a very large content. view() does not
// look for blocks that share bytes, but takes no more of them than the message is long.
template <class Message>
void one_block_for_many_strings() {
    const std::string text(5000, 'n');
    const auto line = [](int i) { return "row " + std::to_string(100 + i); };
    lib::XBuffer<Message> buffer;
    buffer[buffer->name] = text;
    for (int i = 0; i != 100; ++i) {
        buffer[buffer->lines].emplace_back(line(i));
    }
    std::string message = test::packed(buffer);
    const std::size_t block = message.find(text);
    for (int i = 0; i != 100; ++i) {
        const std::size_t handle = message.find(line(i)) - 1;  // these lie in their handles
        checker::write_handle(message, handle, checker::State::exact, block, text.size());
    }
    EXPECT(UNTRUSTED.load(buffer, Bytes(message)).code() == lib::XErrc::damaged);
    EXPECT(UNTRUSTED.template view<Message>(Bytes(message)).status().code() == lib::XErrc::damaged);
}

// In front of the first block lie the header and the root. A handle to a place there leads nowhere, and an offset below 8 is what
// the library itself takes for "no block": a copy of such a handle would keep the size and lead out of the buffer.
template <class Message>
void handles_in_front_of_the_blocks() {
    lib::XBuffer<Message> buffer;
    lib::XBuffer<Message> target;   // which has blocks for all of them
    for (lib::XBuffer<Message>* const each : {&buffer, &target}) {
        lib::XBuffer<Message>& to = *each;
        to[to->name] = std::string(5000, 'n');
        for (std::uint32_t i = 0; i != 20; ++i) {
            to[to->steps].push_back(static_cast<std::uint16_t>(i));
            to[to->counts][static_cast<std::int16_t>(i)] = i;
        }
        auto& item = to[to->items].emplace_back();
        to[item.name] = "a name that needs a block";
        to[item.marks].push_back(1);
    }
    const std::string message = test::packed(buffer);
    const test::Aligned bytes(message);
    const auto whole = UNTRUSTED.template view<Message>(bytes.bytes());
    REQUIRE(whole);
    const auto& item = whole[whole->items][0];
    const std::size_t blocks = message.find(std::string(5000, 'n'));
    for (const void* const container : {static_cast<const void*>(&whole->name), static_cast<const void*>(&whole->steps),
                                        static_cast<const void*>(&whole->counts), static_cast<const void*>(&whole->items),
                                        static_cast<const void*>(&item.name), static_cast<const void*>(&item.marks)}) {
        const std::size_t handle = static_cast<std::size_t>(static_cast<const std::byte*>(container) - bytes.bytes().data());
        for (std::size_t at = 0; at != blocks; at += 8) {
            for (const std::size_t size : {1u, 7u, 8u, 20u, 400u}) {
                std::string damaged = message;
                checker::write_handle(damaged, handle, checker::State::exact, at, size);
                const test::Aligned given(damaged);
                test::gWhere = "the handle at " + std::to_string(handle) + " leads to " + std::to_string(at) + ", size " +
                               std::to_string(size);
                EXPECT(UNTRUSTED.load(target, given.bytes()).code() == lib::XErrc::damaged);
                const auto view = UNTRUSTED.template view<Message>(given.bytes());
                EXPECT(view.status().code() == lib::XErrc::damaged);
                if (view) {
                    target.copy(*target, view, *view);
                    EXPECT(test::content_in(target) == test::content_in(view));
                }
            }
        }
    }
    test::gWhere.clear();
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int messages = static_cast<int>(test::argument(argc, argv, 2, 400));
    Test<game::Unit<game::Lib>>(seed).run(messages);
    Test<game::Unit<game::Marked>>(seed).run(messages);
    Test<sample::Kinds<game::Lib>>(seed).run(messages);
    Test<sample::Kinds<game::Marked>>(seed).run(messages);
    Test<game::Odd<game::Lib>>(seed).run(2 * messages);
    Test<game::Odd<game::Marked>>(seed).run(2 * messages);
    for (const auto& [fault, count] : gFaults) {
        std::printf("%8d %s\n", count, fault.c_str());
    }
    for (const char* const fault :
         {"header", "[B1] a handle that is none", "[B2] a block that ends outside the message",
          "[B2] a handle that leads outside the blocks", "[B3] an exact block without elements", "[B4] a capacity",
          "[C1] an image", "[C1] the flags or the reserved bytes of the header", "[C2] the bytes behind the root",
          "[C2] the bytes behind a string", "[C2] the bytes behind the elements", "[C2] the bytes behind the keys",
          "[C2] the bytes behind the values", "[C3] a short string outside its handle",
          "[C4] a block that is not where pack() puts it", "[C4] bytes behind the last block",
          "[C5] a bool that is neither 0 nor 1", "[C5] a value in an optional that has none",
          "[C5] the bytes behind an optional", "[P3] a key that is not greater than the one before"}) {
        EXPECT_THAT(gFaults.contains(fault), std::string("no message with this fault alone: ") + fault);
    }
    one_block_for_many_strings<game::Unit<game::Lib>>();
    one_block_for_many_strings<game::Unit<game::Marked>>();
    handles_in_front_of_the_blocks<game::Unit<game::Lib>>();
    handles_in_front_of_the_blocks<game::Unit<game::Marked>>();
    return test::finish("test_damaged_messages");
}
