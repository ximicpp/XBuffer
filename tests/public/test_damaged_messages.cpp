// The untrusted link against the checker of tests/format, which shares no code with the library: both take the same
// messages and refuse the same ones with the same code, a refused message changes nothing, and what is taken packs to the
// same bytes again. view() only makes sure that the content can be read: it takes every message that load() takes, and
// what it takes besides can be read to its end, searched, and copied into a buffer.
//
//   test_damaged_messages [SEED [MESSAGES]]     best with the address and undefined behaviour sanitizers
#include "../format/random_messages.hpp"
#include "byte_order.hpp"
#include "game.hpp"
#include "support.hpp"

#include <algorithm>
#include <map>
#include <memory>

namespace {

using checker::Verdict;
using test::Random;

constexpr std::size_t LIMIT = std::size_t{1} << 26;
const lib::XReceiver<lib::XLink::untrusted> UNTRUSTED(LIMIT);
const lib::XReceiver<lib::XLink::trusted> TRUSTED(LIMIT);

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
std::string packed(const lib::XBuffer<Message>& buffer) {
    std::string out;
    EXPECT(buffer.pack(out));
    return test::to_wire<Message>(out);
}

template <class Message>
checker::Value content_in(const lib::XBuffer<Message>& buffer) {
    return buffer.read([](const Message& message) { return test::content_of(message); });
}

template <class Message>
class Test {
public:
    explicit Test(std::uint64_t seed) : mRandom(seed) {
        EXPECT(checker::fingerprint(TYPE) == FINGERPRINT);
        EXPECT(mTarget.edit([](Message& unit) { unit.name = "what was there before"; }));
        mBefore = packed(mTarget);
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
        }
        test::gWhere.clear();
        for (const auto& [verdict, count] : mCounts) {
            std::printf("%8d %s\n", count, name_of(verdict));
        }
        std::printf("%8d damaged ones that view() takes\n", mViews[0]);
    }

private:
    void taken(const std::string& message, const checker::Value& content) {
        const Bytes bytes(test::from_wire<Message>(message));
        lib::XBuffer<Message> buffer;
        EXPECT(UNTRUSTED.load(buffer, bytes));
        EXPECT(content_in(buffer) == content);
        EXPECT(packed(buffer) == message);
        const auto view = UNTRUSTED.template view<Message>(bytes);
        EXPECT(view && test::content_of(*view) == content);
        EXPECT(TRUSTED.load(buffer, bytes));
        EXPECT(packed(buffer) == message);
        EXPECT(lib::XReceiver<lib::XLink::untrusted>(message.size()).load(buffer, bytes));
        EXPECT(lib::XReceiver<lib::XLink::untrusted>(message.size() - 1).load(buffer, bytes).code() ==
               lib::XErrc::over_limit);
        EXPECT(packed(buffer) == message);
    }

    void compare(const std::string& damaged) {
        const checker::Result expected = checker::check_compact(TYPE, FINGERPRINT, damaged);
        ++mCounts[expected.verdict];
        const auto check = [&](const char* call, lib::XErrc code) {
            const std::string more = std::string(call) + " returns " + std::to_string(static_cast<int>(code)) +
                                     ", the checker says " + name_of(expected.verdict) + ": " + expected.reason;
            EXPECT_THAT(same(code, expected.verdict), more);
        };
        // The trusted link looks at the header alone.
        std::string received = damaged;
        const lib::XStatus trusted = test::from_wire<Message>(TRUSTED, received);
        if (const Verdict header = checker::check_header(TYPE, FINGERPRINT, damaged); header != Verdict::ok) {
            const Bytes bytes(received);
            EXPECT(same(trusted ? TRUSTED.load(mTarget, bytes).code() : trusted.code(), header));
            EXPECT(same(trusted ? TRUSTED.template view<Message>(bytes).status().code() : trusted.code(), header));
            EXPECT(packed(mTarget) == mBefore);
        }
        received = damaged;
        if (const lib::XStatus status = test::from_wire<Message>(UNTRUSTED, received); !status) {
            EXPECT(expected.verdict != Verdict::ok);
            check("the first step", status.code());
            return;
        }
        const Bytes bytes(received);
        look_at(bytes, expected);
        check("load", UNTRUSTED.load(mTarget, bytes).code());
        lib::XBuffer<Message> arrived;
        {
            lib::XBuffer<Message> reused;
            auto incoming = UNTRUSTED.prepare(reused, received.size());
            REQUIRE(incoming);
            std::copy_n(reinterpret_cast<const std::byte*>(received.data()), received.size(), incoming.data());
            check("commit", incoming.commit(arrived).code());
        }
        if (expected.verdict == Verdict::ok) {
            EXPECT(packed(mTarget) == damaged);
            EXPECT(packed(arrived) == damaged);
            mBefore = damaged;
        } else {
            EXPECT(packed(mTarget) == mBefore);
            EXPECT(packed(arrived) == packed(lib::XBuffer<Message>()));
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
        const checker::Value content = test::content_of(*view);
        if (expected.verdict == Verdict::ok) {
            EXPECT(content == expected.content);
        }
        // Into new blocks, and into those that the messages before have left.
        lib::XBuffer<Message> made;
        for (lib::XBuffer<Message>* const to : {&made, &mCopy}) {
            EXPECT(to->edit([&](Message& unit) { unit = *view; }));
            EXPECT(content_in(*to) == content);
        }
        // Keys in the wrong order may not be found, but nobody looks for them outside the message.
        for (const auto& item : view->bag) {
            EXPECT(view->bag.contains(item.first) || expected.verdict != Verdict::ok);
        }
        std::size_t found = 0;
        for (const auto& note : view->notes) {
            found += view->notes.contains(note.first);
        }
        EXPECT(found <= view->notes.size() && (found == view->notes.size() || expected.verdict != Verdict::ok));
    }

    static constexpr std::uint64_t FINGERPRINT = lib::fingerprint<Message>();
    const checker::Message TYPE = game::unit_type();

    Random mRandom;
    lib::XBuffer<Message> mTarget;
    lib::XBuffer<Message> mCopy;
    std::string mBefore;
    std::map<Verdict, int> mCounts;
    int mViews[2] = {};  // taken by view(): damaged ones, and those without a fault
};

// Many heads that name the block of one long string would turn a short message into a very large content. view() does not
// look for blocks that share bytes, but takes no more of them than the message is long.
template <class Message>
void one_block_for_many_strings() {
    const std::string text(5000, 'n');
    const auto line = [](int i) { return "line " + std::to_string(100 + i); };
    lib::XBuffer<Message> buffer;
    EXPECT(buffer.edit([&](Message& unit) {
        unit.name = text;
        for (int i = 0; i != 100; ++i) {
            unit.lines.emplace_back() = line(i);
        }
    }));
    std::string message = packed(buffer);
    const std::size_t block = message.find(text);
    for (int i = 0; i != 100; ++i) {
        const std::size_t head = message.find(line(i)) - 1;  // these lie in their heads
        checker::write_exact_head(message, head, block, static_cast<std::uint32_t>(text.size()));
    }
    const lib::XStatus status = test::from_wire<Message>(UNTRUSTED, message);
    EXPECT((status ? UNTRUSTED.load(buffer, Bytes(message)).code() : status.code()) == lib::XErrc::damaged);
    EXPECT((status ? UNTRUSTED.template view<Message>(Bytes(message)).status().code() : status.code()) == lib::XErrc::damaged);
}

// A string without a block, with every value in its first byte that says so, and one more byte that is wrong: view() takes only
// those that load() takes. A copy of another one would keep its size and lead out of the buffer.
template <class Message>
void strings_without_a_block() {
    const auto fill = [](Message& unit, std::string_view name) {
        unit.name = name;
        auto& item = unit.items.emplace_back();
        item.name = name;
        item.marks.push_back(1);
    };
    lib::XBuffer<Message> target;  // which has blocks for all of them
    EXPECT(target.edit([&](Message& unit) { fill(unit, "a name that needs a block"); }));
    int taken = 0;
    for (const std::string_view name : {"", "a", "1234567", "12345678", "1234567890", "a name that needs a block"}) {
        lib::XBuffer<Message> buffer;
        EXPECT(buffer.edit([&](Message& unit) { fill(unit, name); }));
        const std::string message = packed(buffer);
        const Bytes bytes(test::from_wire<Message>(message));
        const auto whole = UNTRUSTED.template view<Message>(bytes);
        REQUIRE(whole);
        for (const auto* const string : {&whole->name, &whole->items[0].name}) {
            const auto head = static_cast<std::size_t>(reinterpret_cast<const std::byte*>(string) - lib::XBytes(bytes).data());
            for (int change = 0; change != 128 * 12 * 3; ++change) {
                const std::size_t at = static_cast<std::size_t>(change / 3 % 12);
                std::string damaged = message;
                damaged[head + at] = "\0\1\x80"[change % 3];
                damaged[head] = static_cast<char>(change / 36 * 2);
                test::gWhere = "\"" + std::string(name) + "\", change " + std::to_string(change);
                if (!test::from_wire<Message>(UNTRUSTED, damaged)) {
                    continue;
                }
                const Bytes given(damaged);
                const auto view = UNTRUSTED.template view<Message>(given);
                const lib::XErrc code = UNTRUSTED.load(buffer, given).code();
                EXPECT(view.status().code() == code || name.size() > 10);  // load() also refuses a block of no string
                if (view) {
                    EXPECT(target.edit([&](Message& unit) { unit = *view; }));
                    EXPECT(content_in(target) == test::content_of(*view));
                    ++taken;
                }
            }
        }
    }
    test::gWhere.clear();
    EXPECT(taken > 1000);
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int messages = static_cast<int>(test::argument(argc, argv, 2, 400));
    Test<game::Unit<game::Lib>>(seed).run(messages);
    Test<game::Unit<game::Marked>>(seed).run(messages);
    one_block_for_many_strings<game::Unit<game::Lib>>();
    one_block_for_many_strings<game::Unit<game::Marked>>();
    strings_without_a_block<game::Unit<game::Lib>>();
    strings_without_a_block<game::Unit<game::Marked>>();
    return test::finish("test_damaged_messages");
}
