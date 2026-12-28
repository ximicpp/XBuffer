// edit() on several buffers at once, one inside the other, with content copied between them; functions that throw in the
// middle of an operation; and one edit() that rewrites the same content many times.
// With TEST_WITH_TRANSACT some of the scopes are transactions, committed or refused.
//
//   test_scopes [SEED [ROUNDS]]
#include "random_change.hpp"
#include "verify.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scopes {

struct Thrown {};

// A range whose elements are made when they are read. Reading the last of them throws.
class Throwing {
public:
    class Iterator {
    public:
        using value_type = std::string;
        using difference_type = std::ptrdiff_t;
        using iterator_concept = std::forward_iterator_tag;
        using iterator_category = std::forward_iterator_tag;
        using reference = std::string;
        using pointer = void;

        Iterator() = default;
        explicit Iterator(int at) : mAt(at) {}
        std::string operator*() const {
            if (mAt == 6) {
                throw Thrown{};
            }
            return "line number " + std::to_string(mAt);
        }
        Iterator& operator++() {
            ++mAt;
            return *this;
        }
        Iterator operator++(int) {
            Iterator before = *this;
            ++mAt;
            return before;
        }
        friend bool operator==(const Iterator&, const Iterator&) = default;

    private:
        int mAt = 0;
    };

    Iterator begin() const { return Iterator(0); }
    Iterator end() const { return Iterator(7); }
};

}  // namespace scopes

namespace {

using lib::XErrc;
using scopes::Throwing;
using scopes::Thrown;
using test::Random;
using Model = game::Unit<game::Std>;

// Three buffers and what is in them.
template <class Message>
class Nested {
public:
    explicit Nested(std::uint64_t seed) : mRandom(seed) {}

    void run(int rounds) {
        for (int i = 0; i != rounds && test::gFailures == 0; ++i) {
            test::gWhere = "round " + std::to_string(i) + (test::IS_MARKED<Message> ? ", marked" : "");
            scope(0);
            for (Object& object : mObjects) {
                test::verify(object.buffer, object.model);
            }
        }
        test::gWhere.clear();
        EXPECT_THAT(mCopies > 20, "few copies between buffers");
        EXPECT_THAT(!test::WITH_TRANSACT || mRefused > 20, "few refused transactions");
    }

private:
    struct Object {
        lib::XBuffer<Message> buffer{test::LARGE_LIMIT};
        Model model{};
        Message* open = nullptr;  // the content while a scope is open
        bool in_transact = false;
    };

    std::size_t below(std::size_t n) { return static_cast<std::size_t>(mRandom() % n); }

    void body(int depth, Object& object, Message& unit) {
        for (std::size_t n = 1 + below(4); n != 0; --n) {
            switch (below(5)) {
                case 0:
                    if (depth != 4) {
                        scope(depth + 1);
                    }
                    break;
                case 1:
                    copy(object, unit, mObjects[below(mObjects.size())]);
                    break;
                default: {
                    const Random random(mRandom());
                    test::change(unit, random);
                    test::change(object.model, random);
                }
            }
        }
    }

    // Containers are assigned from another buffer, whose own scope may be open or not, or from the same one.
    void copy(Object& object, Message& unit, Object& from) {
        ++mCopies;
        const std::size_t what = below(5);
        const Model source = from.model;
        const auto assign = [&](auto& to, const auto& other) {
            switch (what) {
                case 0:
                    to.items = other.items;
                    break;
                case 1:
                    to.name = other.name;
                    to.title = other.title;
                    break;
                case 2:
                    to.bag = other.bag;
                    to.notes = other.notes;
                    break;
                case 3:
                    to.lines = other.lines;
                    to.rows = other.rows;
                    to.steps = other.steps;
                    break;
                default:
                    if (!to.items.empty() && !other.items.empty()) {
                        to.items.back() = other.items.front();
                    }
                    if (to.items.size() < 100) {
                        test::append(to.items, other.items);
                    }
            }
        };
        if (from.open != nullptr) {
            assign(unit, std::as_const(*from.open));
        } else {
            from.buffer.read([&](const Message& other) { assign(unit, other); return 0; });
        }
        assign(object.model, &from == &object ? object.model : source);
    }

    void scope(int depth) {
        Object& object = mObjects[below(mObjects.size())];
        const bool joins = object.open != nullptr;
        const std::size_t kind = below(test::WITH_TRANSACT ? 8 : 4);
        if (kind >= 4) {
#if TEST_WITH_TRANSACT
            const bool keep = kind < 6, throws = kind == 7;
            const Model before = object.model;
            const std::string image = joins || test::ON_2X ? std::string() : std::string(test::text_of(object.buffer.borrow()));
            XErrc code = XErrc::refused;
            try {
                code = transact(object.buffer, [&](const Message& unit, lib::XWriter& writer) {
                           Message& all = writer.write(unit);
                           object.open = &all;
                           object.in_transact = true;
                           body(depth, object, all);
                           object.open = nullptr;
                           object.in_transact = false;
                           if (throws) {
                               throw Thrown{};
                           }
                           return keep;
                       }).code();
            } catch (const Thrown&) {
                EXPECT(throws && !joins);
            }
            EXPECT(code == (joins ? XErrc::busy : keep ? XErrc::ok : XErrc::refused));
            if (!joins && !keep) {
                ++mRefused;
                object.model = before;
                EXPECT(test::ON_2X || image.empty() || test::text_of(object.buffer.borrow()) == image);
            }
#endif
            return;
        }
        const bool throws = kind == 3;
        bool ran = false;
        XErrc code = XErrc::ok;
        try {
            code = object.buffer.edit([&](Message& unit) {
                ran = true;
                object.open = &unit;
                body(depth, object, unit);
                if (!joins) {
                    object.open = nullptr;
                }
                if (throws) {
                    throw Thrown{};
                }
            }).code();
        } catch (const Thrown&) {
            EXPECT(throws);
        }
        const bool busy = joins && object.in_transact && !test::ON_2X;
        EXPECT(ran == !busy);
        EXPECT(code == (busy ? XErrc::busy : XErrc::ok));
    }

    Random mRandom;
    std::array<Object, 3> mObjects;
    int mCopies = 0;
    int mRefused = 0;
};

// More edit() inside each other than a thread has memory for, each of another buffer. All change their content before and after
// the ones inside; `throwing` leaves all of them at once.
template <class Message>
void many_inside(std::vector<lib::XBuffer<Message>>& buffers, std::vector<Model>& models, std::size_t i, bool throwing) {
    if (i == buffers.size()) {
        if (throwing) {
            throw Thrown{};
        }
        return;
    }
    const auto fill = [i](auto& unit, const char* text) {
        unit.level += 1;
        unit.lines.emplace_back() = text + std::to_string(i);
        unit.bag[static_cast<std::uint32_t>(unit.bag.size())].name = text;
    };
    EXPECT(buffers[i].edit([&](Message& unit) {
        fill(unit, "a line of text before the others: ");
        fill(models[i], "a line of text before the others: ");
        many_inside(buffers, models, i + 1, throwing);
        fill(unit, "after");
        fill(models[i], "after");
        // This one is open again, and the memory of the one inside is free.
        if (i + 1 != buffers.size()) {
            EXPECT(buffers[i + 1].edit([&](Message& other) { fill(other, "and once more"); }));
            fill(models[i + 1], "and once more");
        }
        EXPECT(buffers[i].edit([&](Message& same) { fill(same, "the same buffer"); }));
        fill(models[i], "the same buffer");
    }));
}
template <class Message>
void many_scopes() {
    std::vector<Model> models(10);
    std::vector<lib::XBuffer<Message>> buffers;
    while (buffers.size() != models.size()) {
        buffers.emplace_back(test::LARGE_LIMIT);
    }
    for (int round = 0; round != 9; ++round) {
        bool thrown = false;
        try {
            many_inside(buffers, models, 0, round % 3 == 1);
        } catch (const Thrown&) {
            thrown = true;
        }
        EXPECT(thrown == (round % 3 == 1));
        for (std::size_t i = 0; i != buffers.size(); ++i) {
            test::verify(buffers[i], models[i]);
        }
    }
}

// The program's own function throws in the middle of an operation.
template <class Message>
void exceptions() {
    lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
    const auto start = [](auto& unit) {
        unit.steps.clear();
        unit.lines.clear();
        for (std::uint16_t i = 0; i != 10; ++i) {
            unit.steps.push_back(i);
            unit.lines.emplace_back() = "the text of line " + std::to_string(i);
        }
    };
    const auto throwing = [&](const char* name, auto f) {
        test::gWhere = std::string(name) + (test::IS_MARKED<Message> ? ", marked" : "");
        EXPECT(buffer.edit(start));
        bool thrown = false;
        try {
            EXPECT(buffer.edit([&](Message& unit) { f(unit); }));
        } catch (const Thrown&) {
            thrown = true;
        }
        EXPECT(thrown);
        test::verify_itself(buffer);
        test::gWhere.clear();
    };
    // The elements that were looked at are gone or not, the others are all there, and there is no gap.
    throwing("erase_if", [](Message& unit) {
        int count = 0;
        try {
            test::remove_if(unit.lines, [&](const auto&) {
                if (count == 7) {
                    throw Thrown{};
                }
                return count++ % 2 == 0;
            });
        } catch (const Thrown&) {
            const std::vector<std::string> left{"1", "3", "5", "7", "8", "9"};
            EXPECT(test::ON_2X || unit.lines.size() == left.size());
            for (std::size_t i = 0; i != left.size() && !test::ON_2X; ++i) {
                EXPECT(unit.lines[i] == "the text of line " + left[i]);
            }
            throw;
        }
    });
    if constexpr (!test::ON_2X) {  // 2.x takes texts as std::string_view only, which would dangle
        for (const bool room : {false, true}) {
            const auto operation = [&](const char* name, auto f) {
                throwing(name, [&](Message& unit) {
                    if (room) {
                        unit.lines.reserve(50);
                    }
                    try {
                        f(unit);
                    } catch (const Thrown&) {
                        const std::string_view first = unit.lines.empty() ? "the text of line 0" : unit.lines[0].view();
                        EXPECT(first == "the text of line 0" || first == "line number 0");
                        throw;
                    }
                });
            };
            operation("append", [](Message& unit) { unit.lines.append(Throwing()); });
            operation("assign", [](Message& unit) { unit.lines.assign(Throwing()); });
            operation("insert", [](Message& unit) {
                const Throwing range;
                unit.lines.insert(unit.lines.begin() + 4, range.begin(), range.end());
            });
        }
    }
}

// One edit() that writes the same content again and again finds the memory it gave up: the buffer never holds more than 16
// times the content, or 1 MB.
template <class Message>
void rewriting() {
#if !TEST_ON_2X
    constexpr int ROUNDS = 10000;
    Random random(9);
    const auto measure = [&](const char* name, std::size_t content, auto f) {
        test::gWhere = std::string(name) + (test::IS_MARKED<Message> ? ", marked" : "");
        lib::XBuffer<Message> buffer;
        std::size_t most = 0;
        EXPECT(buffer.edit([&](Message& unit) {
            unit.lines.resize(4);
            for (int i = 0; i != ROUNDS; ++i) {
                f(unit, static_cast<std::size_t>(i));
                most = std::max(most, buffer.memory_bytes());
            }
        }));
        EXPECT_THAT(most <= std::max<std::size_t>(16 * content, 1 << 20) + (std::size_t{128} << 20) * XBUFFER_DEBUG,
                    std::to_string(most) + " bytes for " + std::to_string(content));
        test::verify_itself(buffer);
        test::gWhere.clear();
    };
    const std::string text(200000, 't');
    const auto cut = [&](std::size_t size) { return std::string_view(text).substr(0, size); };
    measure("the same size", 80000, [&](Message& unit, std::size_t i) { unit.lines[i % 4] = cut(20000 - i % 2); });
    measure("a little longer each time", 2 * (100 + 8 * ROUNDS), [&](Message& unit, std::size_t i) {
        unit.lines[0] = cut(100 + 8 * i);
        unit.lines[1] = cut(100 + 8 * i);
    });
    measure("random sizes", 4 * 20000, [&](Message& unit, std::size_t) { unit.lines[random() % 4] = cut(random() % 20000); });
    measure("clear() and reserve()", 20000, [&](Message& unit, std::size_t) {
        unit.steps.clear();
        unit.steps.reserve(random() % 10000);
    });
    measure("a list that comes and goes", 40000, [&](Message& unit, std::size_t i) {
        unit.rows.resize(i % 50);
        for (auto& row : unit.rows) {
            row.resize(i % 800);
        }
    });
    measure("records", 40000, [&](Message& unit, std::size_t i) {
        if (i % 100 == 0) {
            unit.items.clear();
        }
        unit.items.emplace_back().name = cut(random() % 400);
    });
#endif
}

// A copy reads only the content of its source: a message in memory that ends with it (AddressSanitizer).
template <class Message>
void copies_from_messages() {
    const lib::XReceiver<lib::XLink::untrusted> receiver(test::LARGE_LIMIT);
    for (std::size_t size = 0; size != 70; ++size) {
        Model model{};
        lib::XBuffer<Message> source(test::LARGE_LIMIT), target(test::LARGE_LIMIT);
        const auto fill = [&](auto& unit) {
            unit.title.emplace() = std::string(size % 30, 'q');
            unit.items.emplace_back().name = std::string(size, 'n');
            unit.items[0].marks.resize(size % 7);
            if (size % 2 != 0) {
                unit.rows.resize(2);
                unit.rows[1].resize(size);
            }
        };
        fill(model);
        EXPECT(source.edit(fill));
        const std::string message = test::packed(source);
        const std::unique_ptr<std::uint64_t[]> exact(new std::uint64_t[message.size() / 8]);
        std::copy(message.begin(), message.end(), reinterpret_cast<char*>(exact.get()));
        const lib::XBytes bytes(reinterpret_cast<const std::byte*>(exact.get()), message.size());
        const auto view = receiver.template view<Message>(bytes);
        REQUIRE(view);
        EXPECT(target.edit([&](Message& unit) {
            unit.items = view->items;
            unit.rows = view->rows;
            unit.title = view->title;
        }));
        test::verify(target, model);
        EXPECT(target.edit([&](Message& unit) { unit = *view; }));
        test::verify(target, model);
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int rounds = static_cast<int>(test::argument(argc, argv, 2, 1500));
    using Unmarked = game::Unit<game::Lib>;
    using Marked = game::Unit<game::Marked>;
    Nested<Unmarked>(seed).run(rounds);
    Nested<Marked>(seed).run(rounds);
    many_scopes<Unmarked>();
    many_scopes<Marked>();
    exceptions<Unmarked>();
    exceptions<Marked>();
    rewriting<Unmarked>();
    rewriting<Marked>();
    copies_from_messages<Unmarked>();
    copies_from_messages<Marked>();
    return test::finish("test_scopes");
}
