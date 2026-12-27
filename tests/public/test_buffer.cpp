// What every call does in every state of a buffer: the table "States" of docs/rewrite/API.md, one case for each cell. Then the
// limits, moving, and the sizes a buffer tells. What ends the program is in test_ends_program.cpp.
// The row and the column about transact() are there with TEST_WITH_TRANSACT; without it the program needs only the core.
#include "heap.hpp"
#include "verify.hpp"

#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using lib::XErrc;
using Model = game::Unit<game::Std>;
using Trusted = lib::XReceiver<lib::XLink::trusted>;
using Untrusted = lib::XReceiver<lib::XLink::untrusted>;

template <class U>
void fill(U& u, std::uint32_t items) {
    u.id = 1000 + items;
    u.name = "a name that is longer than the record";
    for (std::uint32_t i = 0; i != items; ++i) {
        auto& item = u.items.emplace_back();
        item.id = i;
        item.name = "item number " + std::to_string(i);
        item.marks.resize(i % 7);
        u.counts[static_cast<std::int16_t>(static_cast<int>(i) - 5)] = i;
    }
    u.title.emplace() = "title";
}

// What borrow() or pack() gave has the content of the model. The check itself gets memory.
template <class Message>
void check_message(lib::XBytes message, const Model& model) {
    struct Memory {
        bool before = std::exchange(test::gNoMemory, false);
        ~Memory() { test::gNoMemory = before; }
    } memory;
    lib::XBuffer<Message> other(test::LARGE_LIMIT);
    EXPECT(Trusted(test::LARGE_LIMIT).load(other, message));
    test::verify(other, model);
}

enum class State { empty, moved_from, with_content, in_edit, in_transact, in_pieces, without_memory, over_limit };

struct Row {
    const char* name;
    State state;
    XErrc edit, borrow, pack, transact;
    std::optional<XErrc> target;  // load(), commit(), prepare(), copy_from(), clear(), reserve(). None: ok or no_memory
};

constexpr XErrc ok = XErrc::ok, busy = XErrc::busy;
constexpr bool ON_2X = test::ON_2X;  // where edit() joins an open transact(), and refuses what is too large when it is made
constexpr Row TABLE[] = {
    //                                             edit               borrow            pack  transact          as a target
    {"empty", State::empty, ok, ok, ok, ok, ok},
    {"moved from", State::moved_from, ok, ok, ok, ok, ok},
    {"with content", State::with_content, ok, ok, ok, ok, ok},
    {"inside edit()", State::in_edit, ok, busy, busy, busy, busy},
#if TEST_WITH_TRANSACT
    {"inside transact()", State::in_transact, ON_2X ? ok : busy, busy, busy, busy, busy},
#endif
#if TEST_HEAP && !TEST_ON_2X
    {"in pieces", State::in_pieces, ok, ok, ok, ok, ok},
    {"in pieces, no memory", State::without_memory, ok, XErrc::no_memory, ok, XErrc::no_memory, std::nullopt},
#endif
    {"over its limit", State::over_limit, ON_2X ? ok : XErrc::over_limit, ok, ok, ok, ok},
};

template <class Message>
struct Subject {
    lib::XBuffer<Message> buffer{test::LARGE_LIMIT};
    Model model{};  // the content of `buffer`

    // Another message, made before the buffer comes into its state.
    lib::XBuffer<Message> other{test::LARGE_LIMIT};
    Model other_model{};
    std::string compact;
    std::vector<std::uint64_t> image;
    lib::XIncoming<Message> incoming = incoming_message();

private:
    lib::XIncoming<Message> incoming_message() {
        EXPECT(other.edit([](Message& unit) { fill(unit, 4); }));
        fill(other_model, 4);
        compact = test::packed(other);
        const lib::XWire wire = other.borrow();
        image.resize(wire.size() / 8);
        std::copy_n(wire.data(), wire.size(), reinterpret_cast<std::byte*>(image.data()));
        lib::XBuffer<Message> reuse(test::LARGE_LIMIT);
        auto result = Untrusted(test::LARGE_LIMIT).prepare(reuse, compact.size());
        REQUIRE(result);
        std::copy_n(reinterpret_cast<const std::byte*>(compact.data()), compact.size(), result.data());
        return result;
    }
};

// Brings the buffer into the state and calls f(): inside the function of edit() or transact(), or afterwards.
template <class Message>
void in_state(State state, Subject<Message>& subject, const std::function<void()>& f) {
    auto& buffer = subject.buffer;
    if (state == State::empty) {
        return f();
    }
    const auto start = [](auto& unit) { fill(unit, 20); };
    EXPECT(buffer.edit(start));
    start(subject.model);
    const auto first = [](auto& unit) { unit.name = "changed before the call"; };
    switch (state) {
        case State::moved_from: {
            const lib::XBuffer<Message> taken(std::move(buffer));
            EXPECT(test::content_in(taken) == test::content_of(subject.model));
            subject.model = {};
            return f();
        }
        case State::in_edit:
            EXPECT(buffer.edit([&](Message& unit) {
                first(unit);
                first(subject.model);
                f();
                unit.level += 5;  // the scope is still open
                subject.model.level += 5;
            }));
            return;
        case State::in_transact:
#if TEST_WITH_TRANSACT
            EXPECT(transact(buffer, [&](const Message& unit, lib::XWriter& writer) {
                writer.write(unit.name) = "changed before the call";
                first(subject.model);
                f();
                writer.write(unit.level) += 5;
                subject.model.level += 5;
                return true;
            }));
#endif
            return;
        case State::in_pieces:
        case State::without_memory: {
            const auto grow = [](auto& unit) { unit.title.emplace() = std::string(400000, 'g'); };
            grow(subject.model);
            EXPECT(buffer.edit([&](Message& unit) {
                grow(unit);
                test::gNoMemory = true;  // the pieces cannot be joined
            }));
            if (state == State::without_memory) {
                f();
                test::gNoMemory = false;
            } else {
                EXPECT_THAT(buffer.borrow().status().code() == XErrc::no_memory, "the content is not in pieces");
                test::gNoMemory = false;
                f();
            }
            return;
        }
        case State::over_limit:
            buffer.set_limit(500);
            return f();
        default:
            return f();
    }
}

bool expected(lib::XStatus status, std::optional<XErrc> code) {
    EXPECT(status.applied() == (status.code() == ok));
    return EXPECT(code ? status.code() == *code : status.code() == ok || status.code() == XErrc::no_memory) &&
           status.code() == ok;
}

// The cells of one row. Each starts with a new buffer.
template <class Message>
void row(const Row& row) {
    const auto cell = [&](const char* call, const std::function<void(Subject<Message>&)>& f) {
        test::gWhere = std::string(call) + ", " + row.name + (test::IS_MARKED<Message> ? ", marked" : "");
        Subject<Message> subject;
        in_state(row.state, subject, [&] {
            EXPECT(test::content_in(subject.buffer) == test::content_of(subject.model));
            f(subject);
            EXPECT(test::content_in(subject.buffer) == test::content_of(subject.model));
        });
        test::verify(subject.buffer, subject.model);
        test::verify(subject.other, subject.other_model);
        test::gWhere.clear();
    };
    const bool open = row.state == State::in_edit || row.state == State::in_transact;

    cell("read", [](auto&) {});
    cell("edit", [&](auto& subject) {
        const auto change = [](auto& unit) {
            unit.name = "a name from the call that is tested, and longer";
            unit.items.emplace_back().id = 77;
        };
        bool ran = false;
        const lib::XStatus status = subject.buffer.edit([&](Message& unit) {
            ran = true;
            change(unit);
        });
        EXPECT(status.code() == row.edit);
        EXPECT(ran == status.applied());
        EXPECT(status.applied() == (row.edit == ok || row.edit == XErrc::over_limit));
        if (ran) {
            change(subject.model);
        }
    });
    cell("borrow", [&](auto& subject) {
        const lib::XWire wire = subject.buffer.borrow();
        EXPECT(wire.status().code() == row.borrow);
        EXPECT(bool(wire) == (wire.data() != nullptr));
        if (wire) {
            check_message<Message>(wire, subject.model);
        }
    });
    cell("pack", [&](auto& subject) {
        std::string text = "earlier content";
        if (expected(subject.buffer.pack(text), row.pack)) {
            check_message<Message>(text, subject.model);
        }
        std::vector<std::byte> bytes(3);
        if (expected(subject.buffer.pack(bytes), row.pack)) {
            EXPECT(test::text_of(bytes) == text);
        }
    });
    cell("pack_into", [&](auto& subject) {
        std::vector<std::byte> room(subject.buffer.pack_room());
        const lib::XWire wire = subject.buffer.pack_into(room);
        EXPECT(wire.status().code() == row.pack);
        const lib::XWire none = subject.buffer.pack_into({});
        EXPECT(none.status().code() == (row.pack == ok ? XErrc::no_space : row.pack));
        EXPECT(none.data() == nullptr && lib::XBytes(none).empty());
        if (wire) {
            EXPECT(wire.data() == room.data() && wire.size() <= room.size());
            check_message<Message>(wire, subject.model);
            // size() says how much is enough.
            std::vector<std::byte> exact(none.size());
            const lib::XWire again = subject.buffer.pack_into(exact);
            EXPECT(again && test::text_of(again) == test::text_of(wire));
        }
    });
#if TEST_WITH_TRANSACT
    for (const bool keep : {true, false}) {
        cell(keep ? "transact" : "transact that is refused", [&](auto& subject) {
            bool ran = false;
            const lib::XStatus status = transact(subject.buffer, [&](const Message& unit, lib::XWriter& writer) {
                ran = true;
                writer.write(unit.name) = "short";
                writer.write(unit.team) = 3;
                return keep;
            });
            EXPECT(ran == (row.transact == ok));
            if (expected(status, row.transact == ok && !keep ? XErrc::refused : row.transact)) {
                subject.model.name = "short";
                subject.model.team = 3;
            }
        });
    }
#endif
    const auto becomes_other = [&](auto& subject, lib::XStatus status) {
        if (expected(status, row.target)) {
            subject.model = subject.other_model;
        }
    };
    cell("load, trusted", [&](auto& subject) {
        becomes_other(subject, Trusted(test::LARGE_LIMIT).load(subject.buffer, std::as_bytes(std::span(subject.image))));
    });
    cell("load, untrusted", [&](auto& subject) {
        becomes_other(subject, Untrusted(test::LARGE_LIMIT).load(subject.buffer, subject.compact));
    });
    cell("commit", [&](auto& subject) { becomes_other(subject, subject.incoming.commit(subject.buffer)); });
    cell("prepare", [&](auto& subject) {
        auto incoming = Trusted(test::LARGE_LIMIT).prepare(subject.buffer, subject.compact.size());
        EXPECT(bool(incoming) == bool(incoming.status()));
        if (expected(incoming.status(), row.target)) {
            subject.model = {};  // no call sees what is arriving
            EXPECT(incoming.size() == subject.compact.size());
            std::copy_n(subject.compact.data(), subject.compact.size(), reinterpret_cast<char*>(incoming.data()));
            EXPECT(test::content_in(subject.buffer) == test::content_of(subject.model));
            becomes_other(subject, incoming.commit(subject.buffer));
        }
    });
    cell("copy_from", [&](auto& subject) { becomes_other(subject, subject.buffer.copy_from(subject.other)); });
    cell("copy_from itself", [&](auto& subject) { EXPECT(subject.buffer.copy_from(subject.buffer).code() == (open ? busy : ok)); });
    cell("copied from", [&](auto& subject) {
        const lib::XStatus status = subject.other.copy_from(subject.buffer);
        if (expected(status, open ? busy : row.target)) {
            subject.other_model = subject.model;
        }
    });
    cell("clear", [&](auto& subject) {
        if (expected(subject.buffer.clear(), row.target)) {
            subject.model = {};
        }
    });
    cell("reserve", [&](auto& subject) { (void)expected(subject.buffer.reserve(400), row.target); });
    cell("sizes", [&](auto& subject) {
        const std::size_t size = subject.buffer.size_bytes();
        EXPECT(subject.buffer.pack_room() >= size);
        EXPECT(subject.buffer.limit() == (row.state == State::over_limit ? 500 : test::LARGE_LIMIT));
#if !TEST_ON_2X
        EXPECT(subject.buffer.pack_room() == size + 32);
        const bool empty = row.state == State::empty || row.state == State::moved_from;
        EXPECT(empty ? subject.buffer.memory_bytes() == 0 : subject.buffer.memory_bytes() >= size || open);
#endif
        std::string compact;
        if (subject.buffer.pack(compact)) {
            EXPECT(size >= compact.size());
        }
    });
#if !TEST_ON_2X
    // The open edit() or transact() goes along, and the buffer it was taken from is an empty one.
    cell("move constructor", [&](auto& subject) {
        static lib::XBuffer<Message> last;
        lib::XBuffer<Message> second(std::move(subject.buffer));
        EXPECT(test::content_in(second) == test::content_of(subject.model));
        EXPECT(subject.buffer.memory_bytes() == 0);
        EXPECT(test::content_in(subject.buffer) == test::content_of(test::EMPTY<Model>));
        last = std::move(second);
        EXPECT(test::content_in(last) == test::content_of(subject.model));
        subject.buffer = std::move(last);
    });
    cell("swap", [&](auto& subject) {
        std::swap(subject.buffer, subject.other);
        EXPECT(test::content_in(subject.other) == test::content_of(subject.model));
        EXPECT(test::content_in(subject.buffer) == test::content_of(subject.other_model));
        std::swap(subject.model, subject.other_model);
        if (open) {  // what follows in the open function belongs to the content
            std::swap(subject.buffer, subject.other);
            std::swap(subject.model, subject.other_model);
        }
    });
#endif
}

#if !TEST_ON_2X
// A server keeps its objects in a vector, and handling one of them creates another.
template <class Message>
void vector_grows_inside_edit() {
    for (const bool in_transact : {false, true}) {
        if (in_transact && !test::WITH_TRANSACT) {
            continue;
        }
        std::vector<lib::XBuffer<Message>> objects(1);
        std::vector<Model> models(1);
        const auto grow = [&] {
            for (std::uint32_t i = 1; i != 20; ++i) {
                objects.emplace_back();
                EXPECT(objects.back().edit([&](Message& unit) { fill(unit, i); }));
                fill(models.emplace_back(), i);
            }
        };
        const auto after = [](auto& unit) { fill(unit, 30); };
        if (in_transact) {
#if TEST_WITH_TRANSACT
            EXPECT(transact(objects[0], [&](const Message& unit, lib::XWriter& writer) {
                grow();
                after(writer.write(unit));
                return true;
            }));
#endif
        } else {
            EXPECT(objects[0].edit([&](Message& unit) {
                unit.level = 1;
                grow();
                after(unit);
                unit.level = 0;
            }));
        }
        after(models[0]);
        for (std::size_t i = 0; i != objects.size(); ++i) {
            test::verify(objects[i], models[i]);
        }
    }
}
#endif

template <class Message>
[[maybe_unused]] std::string image_of(lib::XBuffer<Message>& buffer) {
    return std::string(test::text_of(buffer.borrow()));
}

template <class Message>
void limits() {
    Model model{};
    lib::XBuffer<Message> buffer(4096);
    // edit() keeps a change that is too large and says so.
    const auto large = [](auto& unit) { fill(unit, 100); };
#if !TEST_ON_2X
    const lib::XStatus status = buffer.edit(large);
    EXPECT(status.code() == XErrc::over_limit && status.applied());
#else
    buffer.set_limit(test::LARGE_LIMIT);
    EXPECT(buffer.edit(large));
    buffer.set_limit(4096);
#endif
    large(model);
    test::verify(buffer, model);
    EXPECT(buffer.size_bytes() > buffer.limit());

    // It is sent as usual. The limit of the receiver decides, and one that refuses keeps what it has.
    lib::XBuffer<Message> other(4096);
    Model other_model{};
    EXPECT(other.edit([](Message& unit) { fill(unit, 3); }));
    fill(other_model, 3);
    const std::string message = test::packed(buffer);
    EXPECT(Untrusted(message.size() - 1).load(other, message).code() == XErrc::over_limit);
    EXPECT(Trusted(message.size() - 1).load(other, message).code() == XErrc::over_limit);
    test::verify(other, other_model);
    EXPECT(Untrusted(message.size()).load(other, message));
    test::verify(other, model);
    EXPECT(other.limit() == 4096);
#if !TEST_ON_2X
    EXPECT(other.edit([](Message&) {}).code() == XErrc::over_limit);
#endif

    // transact() refuses to make it larger, and commits what makes it smaller, although it is still over the limit.
#if TEST_WITH_TRANSACT && !TEST_ON_2X
    const std::string before = image_of(buffer);
    EXPECT(transact(buffer, [](const Message& unit, lib::XWriter& writer) {
               writer.append(unit.lines) = "one more line, longer than the record";
               return true;
           }).code() == XErrc::over_limit);
    EXPECT(image_of(buffer) == before);
#endif
#if TEST_WITH_TRANSACT
    EXPECT(transact(buffer, [](const Message& unit, lib::XWriter& writer) {
        writer.erase(unit.items, unit.items.begin());
        return true;
    }));
#else
    EXPECT(buffer.edit([](Message& unit) { unit.items.erase(unit.items.begin()); }).applied());
#endif
    model.items.erase(model.items.begin());
    test::verify(buffer, model);
    EXPECT(test::packed(buffer).size() > buffer.limit());
#if !TEST_ON_2X
    EXPECT(buffer.edit([](Message& unit) { unit.level = 1; }).code() == XErrc::over_limit);
    model.level = 1;

    // Inside an open edit() the new limit counts at its end.
    EXPECT(buffer.edit([&](Message& unit) {
        unit.level = 2;
        buffer.set_limit(1 << 20);
    }));
    EXPECT(buffer.edit([&](Message& unit) {
                     unit.level = 3;
                     buffer.set_limit(1000);
                 }).code() == XErrc::over_limit);
    model.level = 3;
    test::verify(buffer, model);
#endif

    // With a limit of exactly the compact size, removing never reports it.
    test::Random random(5);
    const std::string compact = test::packed(buffer);
    buffer.set_limit(compact.size());
    EXPECT(Untrusted(compact.size()).load(buffer, compact));
    while (!model.items.empty()) {
        const std::size_t at = random() % model.items.size();
        const auto shrink = [&](auto& unit) {
            switch (at % 3) {
                case 0:
                    unit.items.erase(unit.items.begin() + static_cast<std::ptrdiff_t>(at));
                    break;
                case 1:
                    unit.items[at].name = "x";
                    unit.counts.erase(static_cast<std::int16_t>(at));
                    break;
                default:
                    unit.items[at].marks.clear();
                    unit.items.pop_back();
            }
        };
        EXPECT(buffer.edit(shrink));
        shrink(model);
        test::verify(buffer, model);
    }

    // The content as large as the limit fits, in either form, and one byte less does not.
    Model small{};
    fill(small, 9);
    lib::XBuffer<Message> exact(test::LARGE_LIMIT);
    EXPECT(exact.edit([](Message& unit) { fill(unit, 9); }));
    const std::size_t size = test::packed(exact).size();
    exact.set_limit(size);
    EXPECT(exact.edit([](Message& unit) { unit.level = 0; }));
#if !TEST_ON_2X
    exact.set_limit(size - 1);
    EXPECT(exact.edit([](Message& unit) { unit.level = 0; }).code() == XErrc::over_limit);
#endif
    test::verify(exact, small);
}

template <class Message>
void limits_that_move() {
    constexpr std::size_t MOST = 0x7ffffff8;
    lib::XBuffer<Message> first(5000), second(7000);
    EXPECT(first.edit([](Message& unit) { fill(unit, 2); }));
    EXPECT(second.copy_from(first));
    EXPECT(second.limit() == 7000);  // that of the target
    second = std::move(first);
    EXPECT(second.limit() == 5000);  // it belongs to the content
    EXPECT(first.limit() == 5000);
    first.set_limit(6000);
    EXPECT(Trusted(test::LARGE_LIMIT).load(first, test::packed(second)));
    EXPECT(first.limit() == 6000);
    EXPECT(first.clear());
    EXPECT(first.limit() == 6000);
    EXPECT(first.reserve(6001).code() == XErrc::over_limit);
    EXPECT(first.reserve(6000));
#if !TEST_ON_2X
    EXPECT(lib::XBuffer<Message>().limit() == MOST);
    EXPECT(lib::XBuffer<Message>(~std::size_t{0}).limit() == MOST);
    EXPECT(lib::XBuffer<Message>().reserve(MOST + 1).code() == XErrc::over_limit);
    first.set_limit(MOST + 8);
    EXPECT(first.limit() == MOST);

    // Growing after reserve() and after clear() takes no other memory.
    lib::XBuffer<Message> reserved;
    EXPECT(reserved.reserve(20000));
    const std::size_t memory = reserved.memory_bytes();
    EXPECT(memory >= 20000);
    for (int i = 0; i != 3; ++i) {
        EXPECT(reserved.edit([](Message& unit) { fill(unit, 100); }));
        EXPECT(reserved.size_bytes() > 8000 && reserved.size_bytes() < 20000);
        EXPECT(reserved.memory_bytes() == memory);
        EXPECT(reserved.clear());
        EXPECT(reserved.memory_bytes() == memory);
    }
#else
    (void)MOST;
#endif
}

void results() {
    const lib::XWire none;
    EXPECT(!none && none.status().code() == XErrc::wrong_type && none.size() == 0 && lib::XBytes(none).empty());
    const lib::XWire small(XErrc::no_space, 40);
    EXPECT(!small && small.size() == 40 && lib::XBytes(small).size() == 0);
    const std::string text = "12345678";
    const lib::XWire wire{lib::XBytes(text)};
    EXPECT(wire && wire.size() == 8 && test::text_of(wire) == text);
    EXPECT(lib::XStatus().applied() && !lib::XStatus(XErrc::busy).applied());
#if !TEST_ON_2X
    for (int code = 0; code <= static_cast<int>(XErrc::need_whole); ++code) {
        const char* const message = lib::XStatus(static_cast<XErrc>(code)).message();
        EXPECT(message != nullptr && std::string(message).size() > 1);
    }
#endif
}

template <class Message>
void all() {
    for (const Row& each : TABLE) {
        row<Message>(each);
    }
    limits<Message>();
    limits_that_move<Message>();
#if !TEST_ON_2X
    vector_grows_inside_edit<Message>();
#endif
}

}  // namespace

int main() {
    all<game::Unit<game::Lib>>();
    all<game::Unit<game::Marked>>();
    results();
    return test::finish("test_buffer");
}
