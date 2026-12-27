// The untrusted link against the checker of tests/format, which shares no code with the library: both take the same
// messages and refuse the same ones with the same code, a refused message changes nothing, and what is taken packs to the
// same bytes again.
//
//   test_damaged_messages [SEED [MESSAGES]]     best with the address and undefined behaviour sanitizers
#include "../format/random_messages.hpp"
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
    return out;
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
        std::printf("%8d taken by a view alone\n", mOnlyRead);
    }

private:
    void taken(const std::string& message, const checker::Value& content) {
        const Bytes bytes(message);
        lib::XBuffer<Message> buffer;
        EXPECT(UNTRUSTED.load(buffer, bytes));
        EXPECT(buffer.read([](const Message& unit) { return test::content_of(unit); }) == content);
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
        const Bytes bytes(damaged);
        const auto check = [&](const char* call, lib::XErrc code) {
            const std::string more = std::string(call) + " returns " + std::to_string(static_cast<int>(code)) +
                                     ", the checker says " + name_of(expected.verdict) + ": " + expected.reason;
            EXPECT_THAT(same(code, expected.verdict), more);
        };
        read_where_it_lies(bytes, expected, check);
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
            EXPECT(packed(mTarget) == damaged);
            EXPECT(packed(arrived) == damaged);
            mBefore = damaged;
        } else {
            EXPECT(packed(mTarget) == mBefore);
            EXPECT(packed(arrived) == packed(lib::XBuffer<Message>()));
        }
        // The trusted link looks at the header alone.
        if (const Verdict header = checker::check_header(TYPE, FINGERPRINT, damaged); header != Verdict::ok) {
            EXPECT(same(TRUSTED.load(mTarget, bytes).code(), header));
            EXPECT(same(TRUSTED.template view<Message>(bytes).status().code(), header));
            EXPECT(packed(mTarget) == mBefore);
        }
    }

    // A view on the untrusted link takes more than load() does, but only what a program can read completely. It passes over
    // some faults, so it can stop at a later one for another reason.
    template <class F>
    void read_where_it_lies(const Bytes& bytes, const checker::Result& expected, F check) {
        const auto view = UNTRUSTED.template view<Message>(bytes);
        const lib::XErrc code = view.status().code();
        if (view) {
            EXPECT(expected.verdict != Verdict::wrong_type && expected.verdict != Verdict::over_limit);
            EXPECT(!(test::content_of(*view) == checker::Value{}));  // a sanitizer looks at every byte that this reads
            for (const auto& item : view->bag) {
                (void)view->bag.find(item.first);
            }
            for (const auto& note : view->notes) {
                (void)view->notes.find(note.first);
            }
            mOnlyRead += expected.verdict != Verdict::ok;
        } else if (expected.verdict != Verdict::damaged || code != lib::XErrc::not_compact) {
            check("view", code);
        }
    }

    static constexpr std::uint64_t FINGERPRINT = lib::fingerprint<Message>();
    const checker::Message TYPE = game::unit_type();

    Random mRandom;
    lib::XBuffer<Message> mTarget;
    std::string mBefore;
    std::map<Verdict, int> mCounts;
    int mOnlyRead = 0;  // messages that a view takes and load() refuses
};

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int messages = static_cast<int>(test::argument(argc, argv, 2, 400));
    Test<game::Unit<game::Lib>>(seed).run(messages);
    Test<game::Unit<game::Marked>>(seed).run(messages);
    return test::finish("test_damaged_messages");
}
