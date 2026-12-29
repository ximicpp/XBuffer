// What every call does in every state of a buffer: the table "States" of docs/DESIGN.md, one case for each cell. Then the
// limits, moving, when references end, and the sizes a buffer tells. What ends the program is in test_ends_program.cpp, and what
// happens inside transact() in tests/extensions.
#include "heap.hpp"
#include "verify.hpp"

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using game::Direct;
using lib::XErrc;
using test::LARGE_LIMIT;
using test::Trusted;
using test::Untrusted;
using Model = game::Unit<game::Std>;

template <class In, class U>
void fill(In&& in, U& u, std::uint32_t items) {
    u.id = 1000 + items;
    in[u.name] = "a name that is longer than its handle";
    for (std::uint32_t i = 0; i != items; ++i) {
        auto& item = in[u.items].emplace_back();
        item.id = i;
        in[item.name] = "item number " + std::to_string(i);
        in[item.marks].resize(i % 7);
        in[u.counts][static_cast<std::int16_t>(static_cast<int>(i) - 5)] = i;
    }
    in[u.title] = "title";
}

// What borrow() or pack() gave has the content of the model. The check itself gets memory.
template <class Message>
void check_message(lib::XBytes message, const Model& model) {
    struct Memory {
        bool before = std::exchange(test::gNoMemory, false);
        ~Memory() { test::gNoMemory = before; }
    } memory;
    lib::XBuffer<Message> other(LARGE_LIMIT);
    EXPECT(Trusted(LARGE_LIMIT).load(other, message));
    test::verify(other, model);
}

enum class State { empty, moved_from, cleared, with_content, in_pieces, without_memory, over_limit };

struct Row {
    const char* name;
    State state;
    XErrc borrow, tidy, pack;
    std::optional<XErrc> target;  // load(), commit(), prepare(), copy_from(), clear(), reserve(). None: ok or no_memory
};

constexpr XErrc ok = XErrc::ok, over = XErrc::over_limit;
constexpr Row TABLE[] = {
    //                                      borrow  tidy  pack   as a target
    {"empty", State::empty, ok, ok, ok, ok},
    {"moved from", State::moved_from, ok, ok, ok, ok},
    {"cleared", State::cleared, ok, ok, ok, ok},
    {"with content", State::with_content, ok, ok, ok, ok},
#if TEST_HEAP
    {"in pieces", State::in_pieces, ok, ok, ok, ok},
    {"in pieces, no memory", State::without_memory, XErrc::no_memory, XErrc::no_memory, ok, std::nullopt},
#endif
    {"over its limit", State::over_limit, over, over, over, ok},
};

template <class Message>
struct Subject {
    lib::XBuffer<Message> buffer{LARGE_LIMIT};
    Model model{};  // the content of `buffer`

    // Another message, made before the buffer comes into its state.
    lib::XBuffer<Message> other{LARGE_LIMIT};
    Model other_model{};
    std::string compact, image;
    lib::XIncoming<Message> incoming = incoming_message();

private:
    lib::XIncoming<Message> incoming_message() {
        fill(other, *other, 4);
        fill(Direct{}, other_model, 4);
        compact = test::packed(other);
        image = test::borrowed(other);
        lib::XBuffer<Message> reuse(LARGE_LIMIT);
        auto result = Untrusted(LARGE_LIMIT).prepare(reuse, compact.size());
        REQUIRE(result);
        std::copy_n(reinterpret_cast<const std::byte*>(compact.data()), compact.size(), result.data());
        return result;
    }
};

// Brings the buffer into the state and calls f().
template <class Message>
void in_state(State state, Subject<Message>& subject, const std::function<void()>& f) {
    auto& buffer = subject.buffer;
    if (state != State::empty) {
        fill(buffer, *buffer, 20);
        fill(Direct{}, subject.model, 20);
    }
    switch (state) {
        case State::moved_from: {
            const lib::XBuffer<Message> taken(std::move(buffer));
            EXPECT(test::content_in(taken) == test::content_of(subject.model));
            subject.model = {};
            return f();
        }
        case State::cleared:
            EXPECT(buffer.clear());
            subject.model = {};
            return f();
        case State::in_pieces:
        case State::without_memory: {
            const std::string text(400000, 'g');
            subject.model.title = text;
            buffer[buffer->title] = text;
            test::gNoMemory = true;  // the pieces cannot be joined
            EXPECT_THAT(buffer.borrow().status().code() == XErrc::no_memory, "the content is not in pieces");
            test::gNoMemory = state == State::without_memory;
            f();
            test::gNoMemory = false;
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

    cell("a root to change", [&](auto& subject) {
        const auto change = [](auto&& in, auto& unit) {
            unit.level += 5;
            in[unit.name] = "a name from the call that is tested, and longer";
            in[unit.items].emplace_back().id = 77;
        };
        change(subject.buffer, *subject.buffer);
        change(Direct{}, subject.model);
    });
    cell("a constant root", [&](auto& subject) {
        const std::size_t memory = subject.buffer.memory_bytes(), size = subject.buffer.size_bytes();
        const lib::XBuffer<Message>& constant = subject.buffer;
        EXPECT(constant->level == subject.model.level && constant[constant->name] == subject.model.name);
        EXPECT(constant[constant->items].size() == subject.model.items.size());
        const lib::XConstSpace part = constant;
        EXPECT(part[constant->notes].empty());
        EXPECT(subject.buffer.memory_bytes() == memory && subject.buffer.size_bytes() == size);
    });
    cell("borrow", [&](auto& subject) {
        const lib::XWire wire = subject.buffer.borrow();
        EXPECT(wire.status().code() == row.borrow);
        EXPECT(bool(wire) == (row.borrow == ok));
        EXPECT(test::has_bytes(wire.status()) == (wire.data() != nullptr));
        if (wire.data() != nullptr) {
            EXPECT(wire.size() == subject.buffer.size_bytes());
            check_message<Message>(wire, subject.model);
        }
    });
    cell("tidy", [&](auto& subject) { EXPECT(subject.buffer.tidy().code() == row.tidy); });
    cell("pack", [&](auto& subject) {
        const std::size_t size = subject.buffer.size_bytes();
        std::string text = "earlier content";
        EXPECT(subject.buffer.pack(text).code() == row.pack);
        check_message<Message>(text, subject.model);
        std::vector<std::byte> bytes(3);
        EXPECT(subject.buffer.pack(bytes).code() == row.pack);
        EXPECT(test::text_of(bytes) == text);
        EXPECT(subject.buffer.size_bytes() == size);
    });
    cell("pack_into", [&](auto& subject) {
        std::vector<std::byte> room(subject.buffer.pack_room());
        const lib::XWire wire = subject.buffer.pack_into(room);
        EXPECT(wire.status().code() == row.pack);
        EXPECT(wire.data() == room.data() && wire.size() <= room.size());
        check_message<Message>(wire, subject.model);
        const lib::XWire none = subject.buffer.pack_into({});
        EXPECT(none.status().code() == XErrc::no_space);
        EXPECT(none.data() == nullptr && lib::XBytes(none).empty());
        // size() says how much is enough, and one byte less is not.
        EXPECT(none.size() == wire.size());
        std::vector<std::byte> exact(none.size());
        const lib::XWire again = subject.buffer.pack_into(exact);
        EXPECT(again.status().code() == row.pack && test::text_of(again) == test::text_of(wire));
        const lib::XWire less = subject.buffer.pack_into(std::span(exact).first(exact.size() - 1));
        EXPECT(less.status().code() == XErrc::no_space && less.size() == exact.size());
    });
    const auto becomes_other = [&](auto& subject, lib::XStatus status) {
        if (expected(status, row.target)) {
            subject.model = subject.other_model;
        }
    };
    cell("load, trusted", [&](auto& subject) {
        becomes_other(subject, Trusted(LARGE_LIMIT).load(subject.buffer, subject.image));
    });
    cell("load, untrusted", [&](auto& subject) {
        becomes_other(subject, Untrusted(LARGE_LIMIT).load(subject.buffer, subject.compact));
    });
    cell("commit", [&](auto& subject) { becomes_other(subject, subject.incoming.commit(subject.buffer)); });
    cell("prepare", [&](auto& subject) {
        auto incoming = Trusted(LARGE_LIMIT).prepare(subject.buffer, subject.compact.size());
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
    cell("copy_from itself", [&](auto& subject) { EXPECT(subject.buffer.copy_from(subject.buffer)); });
    cell("copied from", [&](auto& subject) {
        if (expected(subject.other.copy_from(subject.buffer), row.target)) {
            subject.other_model = subject.model;
        }
    });
    cell("copy() of a record into it, and out of it", [&](auto& subject) {
        subject.buffer.copy(subject.buffer->items, subject.other, subject.other->items);
        subject.model.items = subject.other_model.items;
        subject.other.copy(subject.other->counts, subject.buffer, subject.buffer->counts);
        subject.other_model.counts = subject.model.counts;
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
        EXPECT(subject.buffer.limit() == (row.state == State::over_limit ? 500 : LARGE_LIMIT));
        const bool empty = row.state == State::empty || row.state == State::moved_from;
        EXPECT(empty ? subject.buffer.memory_bytes() == 0 : subject.buffer.memory_bytes() >= size);
        EXPECT(size >= test::packed(subject.buffer).size());
    });
    // The buffer it was taken from is an empty one, which can be used again.
    cell("move constructor", [&](auto& subject) {
        static lib::XBuffer<Message> last;
        lib::XBuffer<Message> second(std::move(subject.buffer));
        EXPECT(test::content_in(second) == test::content_of(subject.model));
        EXPECT(subject.buffer.memory_bytes() == 0);
        EXPECT(test::content_in(subject.buffer) == test::content_of(test::EMPTY<Model>));
        subject.buffer->level = 3;
        EXPECT(second->level == subject.model.level);
        last = std::move(second);
        EXPECT(test::content_in(last) == test::content_of(subject.model));
        subject.buffer = std::move(last);
    });
    cell("swap", [&](auto& subject) {
        std::swap(subject.buffer, subject.other);
        EXPECT(test::content_in(subject.other) == test::content_of(subject.model));
        EXPECT(test::content_in(subject.buffer) == test::content_of(subject.other_model));
        std::swap(subject.model, subject.other_model);
    });
    cell("destroyed, and replaced by assignment", [&](auto& subject) {
        { const lib::XBuffer<Message> gone(std::move(subject.buffer)); }
        subject.buffer = std::move(subject.other);
        subject.model = subject.other_model;
        subject.other_model = {};
    });
}

template <class Message>
void limits() {
    Model model{};
    lib::XBuffer<Message> buffer(4096);
    // A change that is too large is made. What sends it says so, and gives the bytes.
    fill(buffer, *buffer, 100);
    fill(Direct{}, model, 100);
    EXPECT(buffer.size_bytes() > buffer.limit());
    EXPECT(buffer.borrow().status().code() == over && buffer.tidy().code() == over);
    test::verify(buffer, model);

    // The limit of the receiver decides whether it arrives, and one that refuses keeps what it has.
    lib::XBuffer<Message> other(4096);
    Model other_model{};
    fill(other, *other, 3);
    fill(Direct{}, other_model, 3);
    const std::string message = test::packed(buffer);
    EXPECT(Untrusted(message.size() - 1).load(other, message).code() == over);
    EXPECT(Trusted(message.size() - 1).load(other, message).code() == over);
    test::verify(other, other_model);
    EXPECT(Untrusted(message.size()).load(other, message));
    test::verify(other, model);
    EXPECT(other.limit() == 4096);
    EXPECT(other.borrow().status().code() == over);

    // With a limit of exactly the compact size, removing never reports it: over the limit borrow() lays out anew whatever is dead.
    test::Random random(5);
    const std::string compact = test::packed(buffer);
    buffer.set_limit(compact.size());
    EXPECT(Untrusted(compact.size()).load(buffer, compact));
    while (!model.items.empty()) {
        const std::size_t at = random() % model.items.size();
        const auto shrink = [&](auto&& in, auto& unit) {
            switch (at % 4) {
                case 0:
                    test::erase_at(in[unit.items], at);
                    break;
                case 1:
                    in[in[unit.items][at].name] = "x";
                    in[unit.counts].erase(static_cast<std::int16_t>(at));
                    break;
                case 2:
                    in[unit.items][at] = {};   // nobody counts what is below it
                    break;
                default:
                    in[in[unit.items][at].marks].clear();
                    in[unit.items].pop_back();
            }
        };
        shrink(buffer, *buffer);
        shrink(Direct{}, model);
        EXPECT(buffer.borrow());
        test::verify(buffer, model);
    }

    // The content as large as the limit fits, in either form, and one byte less does not.
    Model small{};
    fill(Direct{}, small, 9);
    lib::XBuffer<Message> exact(LARGE_LIMIT);
    fill(exact, *exact, 9);
    const std::size_t size = test::packed(exact).size();
    std::string text;
    exact.set_limit(size);
    EXPECT(exact.borrow() && exact.tidy() && exact.pack(text));
    exact.set_limit(size - 1);
    EXPECT(exact.borrow().status().code() == over && exact.tidy().code() == over && exact.pack(text).code() == over);
    std::vector<std::byte> room(size);
    EXPECT(exact.pack_into(room).status().code() == over && test::text_of(room) == text);
    test::verify(exact, small);
}

template <class Message>
void limits_that_move() {
    constexpr std::size_t MOST = 0x7ffffff8;
    lib::XBuffer<Message> first(5000), second(7000);
    fill(first, *first, 2);
    EXPECT(second.copy_from(first));
    EXPECT(second.limit() == 7000);  // that of the target
    second = std::move(first);
    EXPECT(second.limit() == 5000);  // it belongs to the content
    EXPECT(first.limit() == 5000);
    first.set_limit(6000);
    EXPECT(Trusted(LARGE_LIMIT).load(first, test::packed(second)));
    EXPECT(first.limit() == 6000);
    EXPECT(first.clear());
    EXPECT(first.limit() == 6000);
    EXPECT(first.reserve(6001).code() == over);
    EXPECT(first.reserve(6000));
    auto incoming = Trusted(LARGE_LIMIT).prepare(first, 100);
    EXPECT(incoming && first.limit() == 6000);
    EXPECT(lib::XBuffer<Message>().limit() == MOST);
    EXPECT(lib::XBuffer<Message>(~std::size_t{0}).limit() == MOST);
    EXPECT(lib::XBuffer<Message>().reserve(MOST + 1).code() == over);
    first.set_limit(MOST + 8);
    EXPECT(first.limit() == MOST);

    // Growing after reserve() and after clear() takes no other memory.
    lib::XBuffer<Message> reserved;
    EXPECT(reserved.reserve(20000));
    const std::size_t memory = reserved.memory_bytes();
    EXPECT(memory >= 20000);
    for (int i = 0; i != 3; ++i) {
        fill(reserved, *reserved, 100);
        EXPECT(reserved.size_bytes() > 8000 && reserved.size_bytes() < 20000);
        EXPECT(reserved.memory_bytes() == memory);
        EXPECT(reserved.clear());
        EXPECT(reserved.memory_bytes() == memory);
    }
}

// Rules 2 and 3 of "When references end": what stays where it is while other things change. Rule 1 is in test_debug.cpp.
template <class Message>
void references() {
    lib::XBuffer<Message> buffer(LARGE_LIMIT);
    Model model{};
    fill(buffer, *buffer, 10);
    fill(Direct{}, model, 10);
    Message& root = *buffer;
    auto& item = buffer[root.items][3];
    auto& mark = buffer[item.marks][1];
    buffer[root.bag].reserve(100);
    auto& value = buffer[root.bag][5];
    const std::string_view name = buffer[item.name];
    // New pieces, other lists, other elements behind it, and what is below other elements.
    for (std::uint32_t i = 0; i != 60; ++i) {
        buffer[root.lines].emplace_back(std::string(100 * i, 'x'));
        model.lines.emplace_back(std::string(100 * i, 'x'));
        buffer[root.bag][100 - i].id = i;
        model.bag[100 - i].id = i;
        if (i % 7 == 6) {
            EXPECT(buffer[root.bag].erase(100 - i + 3));
            model.bag.erase(100 - i + 3);
        }
        buffer[buffer[root.items][4].name].append("a longer name");
        model.items[4].name.append("a longer name");
    }
    buffer[root.items].pop_back();
    model.items.pop_back();
    root.level = 4;
    item.id = 1000;
    mark = 2000;
    value.id = 3000;
    buffer[value.name] = "still there";
    model.level = 4;
    model.items[3].id = 1000;
    model.items[3].marks[1] = 2000;
    model.bag[5].id = 3000;
    model.bag[5].name = "still there";
    EXPECT(name == "item number 3");
    test::verify(buffer, model);
}

// What a function gets that works on a part of any message.
void rename(lib::XSpace& in, lib::XString& name, std::string_view to) { in[name] = to; }
std::size_t letters(lib::XConstSpace in, const lib::XVector<lib::XString>& lines) {
    std::size_t result = 0;
    for (const lib::XString& line : in[lines]) {
        result += in[line].size();
    }
    return result;
}
template <class Message>
void parts_of_any_message() {
    lib::XBuffer<Message> buffer(LARGE_LIMIT);
    rename(buffer, buffer->name, "a name that a function has given");
    rename(buffer, buffer[buffer->lines].emplace_back(), "12345678");
    rename(buffer, buffer[buffer->lines].emplace_back(), "123");
    EXPECT(letters(buffer, buffer->lines) == 11);
    const test::Aligned aligned(test::packed(buffer));
    const auto view = Untrusted(LARGE_LIMIT).template view<Message>(aligned.bytes());
    REQUIRE(view);
    EXPECT(letters(view, view->lines) == 11);
    EXPECT(view[view->name] == "a name that a function has given" && view[view->items].empty() && view[view->bag].size() == 0);
    // From a view into a message.
    buffer.copy(buffer->lines, view, view->lines);
    buffer.copy(buffer[buffer->lines][0], view, view->name);
    EXPECT(letters(buffer, buffer->lines) == view[view->name].size() + 3);
}

void results() {
    const lib::XWire none;
    EXPECT(!none && none.status().code() == XErrc::wrong_type && none.size() == 0 && lib::XBytes(none).empty());
    const lib::XWire small(XErrc::no_space, 40);
    EXPECT(!small && small.size() == 40 && lib::XBytes(small).size() == 0);
    const std::string text = "12345678";
    const lib::XWire wire{lib::XBytes(text)};
    EXPECT(wire && wire.size() == 8 && test::text_of(wire) == text);
    const lib::XWire large(lib::XBytes(text), over);
    EXPECT(!large && large.data() != nullptr && test::text_of(large) == text);
    for (int code = 0; code <= static_cast<int>(XErrc::need_whole); ++code) {
        const char* const message = lib::XStatus(static_cast<XErrc>(code)).message();
        EXPECT(message != nullptr && std::string(message).size() > 1);
    }
}

template <class Message>
void all() {
    for (const Row& each : TABLE) {
        row<Message>(each);
    }
    limits<Message>();
    limits_that_move<Message>();
    references<Message>();
    parts_of_any_message<Message>();
}

}  // namespace

int main() {
    all<game::Unit<game::Lib>>();
    all<game::Unit<game::Marked>>();
    results();
    return test::finish("test_buffer");
}
