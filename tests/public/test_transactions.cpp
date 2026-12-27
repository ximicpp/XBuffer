// transact() with declarations as fine as they can be: single fields, single elements, keys. A committed transaction leaves
// the content that the same changes give in std containers. One that is refused, throws, goes over the limit or gets no
// memory at its end leaves the image byte for byte as it was.
//
//   test_transactions [SEED [ROUNDS]]
#include "heap.hpp"
#include "random_transaction.hpp"
#include "verify.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace {

using lib::XErrc;
using test::Random;
using Model = game::Unit<game::Std>;

struct Thrown {};

int gAsked = 0;
[[maybe_unused]] bool gives_memory(std::size_t) {
    ++gAsked;
    test::gNoMemory = false;
    return true;
}

template <class Message>
class Transactions {
public:
    explicit Transactions(std::uint64_t seed) : mRandom(seed) {}

    void run(int rounds) {
#if TEST_HEAP && !TEST_ON_2X
        lib::set_memory_handler(&gives_memory);
#endif
        for (int i = 0; i != rounds && test::gFailures == 0; ++i) {
            test::gWhere = "round " + std::to_string(i) + (test::IS_MARKED<Message> ? ", marked" : "");
            round();
        }
        test::gNoMemory = false;
        test::gWhere.clear();
        EXPECT_THAT(mPutBack > rounds / 10, "few transactions were put back");
#if TEST_HEAP && !TEST_ON_2X
        EXPECT_THAT(mWithoutMemory > 0 && mOverLimit > 0,
                    std::to_string(mWithoutMemory) + " without memory, " + std::to_string(mOverLimit) + " over the limit");
        lib::set_memory_handler(nullptr);
#endif
    }

private:
    enum class End { commit, refuse, throws, limit, no_memory };

    static std::size_t compact_size(const Model& model) {
        static const checker::Message TYPE = game::unit_type();
        return checker::pack(TYPE, 0, test::content_of(model)).size();
    }

    void round() {
        std::vector<Random> changes;
        for (std::uint64_t n = 1 + mRandom() % 6; n != 0; --n) {
            changes.emplace_back(mRandom());
        }
        End end = static_cast<End>(mRandom() % 5);
        if (test::ON_2X && end >= End::limit) {  // these leave what the change that failed has not done
            end = End::commit;
        }
        const Model before = mModel;
        const std::string image(test::text_of(mBuffer.borrow()));
        std::vector<std::size_t> expected, returned;
        for (const Random& random : changes) {
            test::ModelWriter writer;
            expected.push_back(test::change_named(std::as_const(mModel), writer, random));
        }
        XErrc right = end == End::refuse || end == End::throws ? XErrc::refused : XErrc::ok;
        if (end == End::limit) {
            const std::size_t was = compact_size(before), is = compact_size(mModel);
            const std::size_t limit = was + 64 - mRandom() % 128;
            mBuffer.set_limit(limit);
            right = is <= limit || is <= was ? XErrc::ok : XErrc::over_limit;
        }
        XErrc code = XErrc::refused;
        bool thrown = false;
        try {
            code = transact(mBuffer, [&](const Message& unit, lib::XWriter& writer) {
                       for (const Random& random : changes) {
                           returned.push_back(test::change_named(unit, writer, random));
                       }
                       if (end == End::throws) {
                           throw Thrown{};
                       }
                       test::gNoMemory = end == End::no_memory;
                       return end != End::refuse;
                   }).code();
        } catch (const Thrown&) {
            thrown = true;
        }
        test::gNoMemory = false;
        mBuffer.set_limit(test::LARGE_LIMIT);
        EXPECT(thrown == (end == End::throws));
        if (end == End::no_memory && code == XErrc::no_memory) {
            ++mWithoutMemory;
            right = XErrc::no_memory;
        }
        EXPECT(code == right);
        EXPECT(returned == expected);
        if (right != XErrc::ok) {
            ++mPutBack;
            mOverLimit += right == XErrc::over_limit;
            mModel = before;
            EXPECT(test::ON_2X || test::text_of(mBuffer.borrow()) == image);
        }
        test::verify(mBuffer, mModel);
        // Now and then an edit(), a new layout, or a content that starts again.
        switch (mRandom() % 16) {
            case 0: {
                const Random random(mRandom());
                EXPECT(mBuffer.edit([&](Message& unit) { test::change(unit, random); }));
                test::change(mModel, random);
                break;
            }
            case 1:
                EXPECT(lib::XReceiver<lib::XLink::untrusted>(test::LARGE_LIMIT).load(mBuffer, test::packed(mBuffer)));
                break;
            case 2:
                EXPECT(mBuffer.reserve(mRandom() % 50000));
                break;
            case 3:
                if (mRandom() % 4 == 0) {
                    mBuffer = lib::XBuffer<Message>(test::LARGE_LIMIT);
                    mModel = {};
                }
                break;
            default:
                break;
        }
    }

    Random mRandom;
    lib::XBuffer<Message> mBuffer{test::LARGE_LIMIT};
    Model mModel{};
    int mPutBack = 0, mWithoutMemory = 0, mOverLimit = 0;
};

#if TEST_HEAP && !TEST_ON_2X
// Every allocation inside and at the end of a transaction fails once; the handler helps where it is asked.
template <class Message>
void every_allocation() {
    lib::set_memory_handler(&gives_memory);
    Random random(11);
    std::vector<Random> start, changes;
    for (int i = 0; i != 40; ++i) {
        start.emplace_back(random());
        changes.emplace_back(random());
    }
    lib::XBuffer<Message> source(test::LARGE_LIMIT);
    Model model{};
    EXPECT(source.edit([&](Message& unit) {
        for (const Random& each : start) {
            test::change(unit, each);
        }
    }));
    for (const Random& each : start) {
        test::change(model, each);
    }
    Model after = model;
    for (const Random& each : changes) {
        test::ModelWriter writer;
        test::change_named(std::as_const(after), writer, each);
    }
    for (const bool keep : {true, false}) {
        for (long number = 0;; ++number) {
            test::gWhere = "allocation " + std::to_string(number) + (keep ? "" : ", refused");
            lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
            EXPECT(buffer.copy_from(source));
            const std::string image(test::text_of(buffer.borrow()));
            test::fail_at(number);
            const XErrc code = transact(buffer, [&](const Message& unit, lib::XWriter& writer) {
                                   for (const Random& each : changes) {
                                       test::change_named(unit, writer, each);
                                   }
                                   return keep;
                               }).code();
            const bool failed = test::gAllocations > number;
            test::gFailAt = -1;
            EXPECT(code == XErrc::no_memory || code == (keep ? XErrc::ok : XErrc::refused));
            if (code != XErrc::ok) {
                EXPECT(test::text_of(buffer.borrow()) == image);
            }
            test::verify(buffer, code == XErrc::ok ? after : model);
            if (!failed || test::gFailures != 0) {
                break;
            }
        }
    }
    lib::set_memory_handler(nullptr);
    test::gWhere.clear();
}
#endif

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int rounds = static_cast<int>(test::argument(argc, argv, 2, 3000));
    Transactions<game::Unit<game::Lib>>(seed).run(rounds);
    Transactions<game::Unit<game::Marked>>(seed).run(rounds);
#if TEST_HEAP && !TEST_ON_2X
    every_allocation<game::Unit<game::Lib>>();
    every_allocation<game::Unit<game::Marked>>();
#endif
    return test::finish("test_transactions");
}
