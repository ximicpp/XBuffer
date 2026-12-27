// transact() with declarations as fine as they can be: single fields, single elements, keys. A committed transaction leaves
// the content that the same changes give in std containers. One that is refused, throws, goes over the limit or gets no
// memory at its end leaves the image byte for byte as it was.
//
//   test_transactions [SEED [ROUNDS]]
#include "heap.hpp"
#include "random_change.hpp"
#include "verify.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using lib::XErrc;
using test::Random;
using Model = game::Unit<game::Std>;

struct Thrown {};

// XWriter for the model.
class ModelWriter {
public:
    template <class T>
    T& write(const T& value) {
        return const_cast<T&>(value);
    }
    template <class T>
    T& append(const std::vector<T>& vector) {
        return write(vector).emplace_back();
    }
    template <class T>
    T& insert(const std::vector<T>& vector, typename std::vector<T>::const_iterator at) {
        return *write(vector).emplace(at);
    }
    template <class T>
    void erase(const std::vector<T>& vector, typename std::vector<T>::const_iterator at) {
        write(vector).erase(at);
    }
    template <class T, class P>
    std::size_t erase_if(const std::vector<T>& vector, P predicate) {
        return std::erase_if(write(vector), predicate);
    }
    template <class K, class V>
    V& entry(const std::map<K, V>& map, const K& key) {
        return write(map)[key];
    }
    template <class K, class V>
    bool erase(const std::map<K, V>& map, const K& key) {
        return write(map).erase(key) != 0;
    }
};

// One change with its declarations. Called with the same generator for the model and for the message; returns what the writer
// returned.
template <class U, class W>
std::size_t change(const U& u, W& w, Random random) {
    const auto below = [&](std::size_t n) { return static_cast<std::size_t>(random() % n); };
    const auto text = [&] { return checker::random_text(random); };
    const auto at = [&](const auto& list) { return list.begin() + static_cast<std::ptrdiff_t>(below(list.size())); };
    const auto pick = [&](const auto& list) -> const auto& { return list[below(list.size())]; };
    const auto fill = [&](auto& item) {
        item.id = static_cast<std::uint32_t>(random());
        item.name = text();
        item.marks.resize(below(5));
        item.price = 5;
    };
    const std::uint32_t key = static_cast<std::uint32_t>(below(30));
    const std::int16_t small_key = static_cast<std::int16_t>(static_cast<int>(below(40)) - 20);
    const std::string word = "n" + std::to_string(below(20)) + (below(3) == 0 ? " with a longer name" : "");
    switch (below(38)) {
        case 0:
            w.write(u.level) += 1;
            w.write(u.weight) = 1.5;
            break;
        case 1:
            w.write(u.name) = text();
            break;
        case 2:
            w.write(u.name).append(text());
            break;
        case 3:
        case 4:
            fill(w.append(u.items));
            break;
        case 5:
            if (!u.items.empty()) {
                fill(w.insert(u.items, at(u.items)));
            } else {
                fill(w.insert(u.items, u.items.end()));
            }
            break;
        case 6:
        case 7:
            if (!u.items.empty()) {
                w.erase(u.items, at(u.items));
            }
            break;
        case 8:
            w.erase_if(u.items, [](const auto& item) { return item.id % 3 == 0; });
            break;
        case 9:
            if (!u.items.empty()) {
                w.write(pick(u.items).id) += 1;
                w.write(pick(u.items).rank) = game::Rank::captain;
            }
            break;
        case 10:
            if (!u.items.empty()) {
                w.write(pick(u.items).name) = text();
            }
            break;
        case 11:
            if (!u.items.empty()) {
                const auto& marks = pick(u.items).marks;
                for (std::size_t n = below(20); n != 0; --n) {
                    w.append(marks) = static_cast<std::uint32_t>(n);
                }
            }
            break;
        case 12:
            if (!u.items.empty()) {
                auto& marks = w.write(pick(u.items).marks);
                marks.push_back(1);
                marks.resize(below(9));
            }
            break;
        case 13:
            if (!u.items.empty()) {
                fill(w.write(pick(u.items)));
            }
            break;
        case 14:
        case 15:
            fill(w.entry(u.bag, key));
            break;
        case 16:
        case 17:
            return w.erase(u.bag, key);
        case 18:
            w.entry(u.notes, word) += 1;
            break;
        case 19:
            return w.erase(u.notes, word);
        case 20:
            w.entry(u.counts, small_key) = static_cast<std::int64_t>(random());
            break;
        case 21:
            return w.erase(u.counts, small_key);
        case 22:
            for (std::size_t n = below(30); n != 0; --n) {
                w.append(u.steps) = static_cast<std::uint16_t>(n);
            }
            break;
        case 23:
            if (!u.steps.empty()) {
                w.write(pick(u.steps)) = 4;
                w.erase(u.steps, at(u.steps));
                w.insert(u.steps, u.steps.begin()) = 9;
            }
            break;
        case 24:
            w.write(u.steps).resize(below(200));
            break;
        case 25:
            w.append(u.lines) = text();
            break;
        case 26:
            if (!u.lines.empty()) {
                w.write(pick(u.lines)) = text();
                w.erase(u.lines, at(u.lines));
            }
            break;
        case 27:
            w.append(u.rows).resize(below(30));
            w.append(pick(u.rows)) = 7;
            break;
        case 28:
            w.write(u.title).emplace() = text();
            break;
        case 29:
            w.write(u.title).reset();
            w.write(u.place).emplace().x = 3;
            break;
        case 30:
            w.write(pick(u.tags)) = text();
            break;
        case 31:
            if (const auto found = u.bag.find(key); found != u.bag.end()) {
                w.write(found->second.name) = text();
                w.append(found->second.marks) = 8;
            }
            break;
        case 32:
            if (below(4) == 0) {
                w.write(u.items).clear();
            }
            break;
        case 33: {
            const Random same(random());
            test::change(w.write(u), same);  // everything named at once
            break;
        }
        case 34:
            if (u.items.size() > 1) {
                w.write(u.items.front()) = u.items.back();
            }
            break;
        case 35:
            if (!u.lines.empty()) {
                w.write(u.name) = u.lines[0];
                w.write(u.lines[0]) = u.tags[1];
            }
            break;
        case 36: {
            // Content that this transaction added needs no declaration of its own.
            auto& item = w.append(u.items);
            for (std::uint32_t n = 0; n != 5; ++n) {
                item.marks.push_back(n);
                item.name.append("more ");
            }
            item.marks.erase(item.marks.begin());
            break;
        }
        default:
            w.write(u.bag).clear();
    }
    return 0;
}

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
            ModelWriter writer;
            expected.push_back(change(std::as_const(mModel), writer, random));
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
                           returned.push_back(change(unit, writer, random));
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
        ModelWriter writer;
        change(std::as_const(after), writer, each);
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
                                       change(unit, writer, each);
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
