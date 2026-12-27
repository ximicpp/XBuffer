// Receiving: load(), view(), prepare() and commit() over both links, the order of the checks in docs/rewrite/API.md, and what
// is left in the target when a message is refused. What the links do with a damaged content is in test_damaged_messages.cpp.
#include "heap.hpp"
#include "verify.hpp"

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace game {

// The same message as another program knows it, with another name for a field.
template <class In>
struct Older {
    std::uint32_t id;
    std::uint32_t rank;
};
template <class In>
struct Newer {
    std::uint32_t id;
    std::uint32_t level;
};
GAME_FIELDS(Older, a, b)
GAME_FIELDS(Newer, a, b)

// Records with padding, inside and at the end.
template <class In>
struct Gaps {
    std::uint8_t small;
    std::uint64_t large;
    std::uint16_t last;
};
template <class In>
struct Loose {
    typename In::template Vector<Gaps<In>> list;
    typename In::template Map<std::uint16_t, Gaps<In>> map;
    Gaps<In> one;
};
GAME_FIELDS(Gaps, a, b, c)
GAME_FIELDS(Loose, a, b, c)

}  // namespace game

GAME_RECORD(game::Older, id, rank)
GAME_RECORD(game::Newer, id, level)
XBUFFER_RECORD(game::Gaps<game::Lib>, small, large, last)
XBUFFER_RECORD(game::Loose<game::Lib>, list, map, one)
TEST_MESSAGE(game::Older<game::Lib>, "test.Versions")
TEST_MESSAGE(game::Newer<game::Lib>, "test.Versions")
TEST_MESSAGE(game::Loose<game::Lib>, "test.Loose")

namespace {

using lib::XErrc;
using lib::XLink;
using Model = game::Unit<game::Std>;
using Unmarked = game::Unit<game::Lib>;
using Marked = game::Unit<game::Marked>;

template <class U>
void fill(U& u, std::uint32_t items) {
    u.name = "a name that is longer than the record";
    for (std::uint32_t i = 0; i != items; ++i) {
        auto& item = u.items.emplace_back();
        item.id = i;
        item.name = "item number " + std::to_string(i);
        u.notes[item.name] = 7;
    }
    u.title.emplace() = "title";
    u.steps.resize(items);
}

template <class Message>
void set(lib::XBuffer<Message>& buffer, Model& model, std::uint32_t items) {
    EXPECT(buffer.edit([&](Message& unit) { fill(unit, items); }));
    fill(model, items);
}

template <class Message>
std::string image_of(lib::XBuffer<Message>& buffer) {
    return std::string(test::text_of(buffer.borrow()));
}

// The three ways to receive, with the same result for a whole message. The view of an untrusted link takes some that load()
// refuses: test_damaged_messages.cpp.
template <XLink L, class Message>
XErrc receive(std::string_view message, std::size_t limit, const Model& expected) {
    const lib::XReceiver<L> receiver(limit);
    // The target keeps what it has when the message is refused.
    lib::XBuffer<Message> target(test::LARGE_LIMIT);
    Model model{};
    set(target, model, 3);
    const test::Aligned aligned(message);

    const lib::XStatus loaded = receiver.load(target, message);
    test::verify(target, loaded ? expected : model);

    const auto view = receiver.template view<Message>(aligned.bytes());
    EXPECT(view.status().code() == loaded.code());
    EXPECT(bool(view) == bool(loaded));
    if (view) {
        EXPECT(test::content_of(*view) == test::content_of(expected));
        EXPECT(view->name.size() == expected.name.size());
    }

    lib::XBuffer<Message> reuse(test::LARGE_LIMIT);
    auto incoming = receiver.prepare(reuse, message.size());
    if (incoming) {
        EXPECT(incoming.size() == message.size() && incoming.status());
        std::copy(message.begin(), message.end(), reinterpret_cast<char*>(incoming.data()));
        lib::XBuffer<Message> second(test::LARGE_LIMIT);
        Model second_model{};
        set(second, second_model, 2);
        const lib::XStatus committed = incoming.commit(second);
        EXPECT(committed.code() == loaded.code());
        test::verify(second, committed ? expected : second_model);
        if (!committed) {  // the bytes are still there
            EXPECT(std::string_view(reinterpret_cast<const char*>(incoming.data()), incoming.size()) == message);
        }
        EXPECT(incoming.commit(second).code() == (committed ? XErrc::wrong_type : committed.code()));
        test::verify(second, committed ? expected : second_model);
    } else {
        EXPECT(incoming.status().code() == XErrc::over_limit && message.size() > limit);
        EXPECT(incoming.commit(target).code() == XErrc::wrong_type);
    }
    return loaded.code();
}

template <class Message>
void both_links() {
    lib::XBuffer<Message> buffer(test::LARGE_LIMIT);
    Model model{};
    set(buffer, model, 10);
    const std::string compact = test::packed(buffer);
    EXPECT(receive<XLink::trusted, Message>(compact, compact.size(), model) == XErrc::ok);
    EXPECT(receive<XLink::untrusted, Message>(compact, compact.size(), model) == XErrc::ok);
    EXPECT(receive<XLink::trusted, Message>(compact, compact.size() - 1, model) == XErrc::over_limit);
    EXPECT(receive<XLink::untrusted, Message>(compact, compact.size() - 1, model) == XErrc::over_limit);

    // An image, with room in its blocks and with removed content.
    const auto change = [](auto& unit) {
        unit.items.erase(unit.items.begin() + 2);
        unit.steps.push_back(3);
        unit.notes.erase("item number 4");
        unit.name = "a name that is longer than the one before, so that it needs another block";
    };
    EXPECT(buffer.edit(change));
    change(model);
    const std::string image = image_of(buffer);
    EXPECT(receive<XLink::trusted, Message>(image, image.size(), model) == XErrc::ok);
#if !TEST_ON_2X
    EXPECT(receive<XLink::untrusted, Message>(image, image.size(), model) == XErrc::not_compact);
#endif

    // load() takes its bytes from any address, and reads none behind them (AddressSanitizer).
    for (std::size_t offset = 0; offset != 8; ++offset) {
        for (const std::string& message : {test::packed(buffer), image}) {
            const std::unique_ptr<std::byte[]> bytes(new std::byte[offset + message.size()]);
            std::memcpy(bytes.get() + offset, message.data(), message.size());
            const lib::XBytes there(bytes.get() + offset, message.size());
            const lib::XReceiver<XLink::trusted> receiver(test::LARGE_LIMIT);
            lib::XBuffer<Message> target(test::LARGE_LIMIT);
            EXPECT(receiver.load(target, there));
            test::verify(target, model);
            const auto view = receiver.template view<Message>(there);
            EXPECT(view.status().code() == (offset == 0 ? XErrc::ok : XErrc::misaligned));
        }
    }
}

#if !TEST_ON_2X
// A message from the network.
template <XLink L, class Message>
XErrc arrive(std::string message, std::size_t limit, const Model& expected) {
    const lib::XStatus status = test::from_wire<Message>(lib::XReceiver<L>(limit), message);
    return status ? receive<L, Message>(message, limit, expected) : status.code();
}

// Several things are wrong with a message; the first check of the table in API.md that fails decides.
template <class Message>
void order_of_checks() {
    lib::XBuffer<Message> buffer;
    Model model{};
    set(buffer, model, 10);
    const std::string good = test::to_wire<Message>(test::packed(buffer));
    enum : std::size_t { MARK = 0, VERSION = 2, FLAGS = 3, USED = 4, TYPE = 8, DEAD = 16, FREE = 20 };
    const auto with = [&](std::initializer_list<std::pair<std::size_t, int>> changes, int more = 0) {
        std::string message = good;
        message.resize(static_cast<std::size_t>(static_cast<int>(message.size()) + more));
        for (const auto& [at, value] : changes) {
            message[at] = static_cast<char>(value);
        }
        return message;
    };
    const std::size_t enough = good.size() + 100;
    const auto check = [&](const std::string& message, std::size_t limit, XErrc untrusted, XErrc trusted) {
        EXPECT((arrive<XLink::untrusted, Message>(message, limit, model) == untrusted));
        EXPECT((arrive<XLink::trusted, Message>(message, limit, model) == trusted));
    };
    // 2: the header is there.
    for (const std::size_t size : std::initializer_list<std::size_t>{0, 1, 8, 31}) {
        check(good.substr(0, size), size == 0 ? enough : size, XErrc::damaged, XErrc::damaged);
    }
    // 3: it is this type. Everything else is wrong, too.
    check(with({{MARK, 'Y'}, {FLAGS, 0}, {USED, 1}}), enough, XErrc::wrong_type, XErrc::wrong_type);
    check(with({{MARK + 1, 'b'}}), enough, XErrc::wrong_type, XErrc::wrong_type);
    check(with({{VERSION, 2}, {DEAD, 8}}, 8), enough, XErrc::wrong_type, XErrc::wrong_type);
    check(with({{TYPE, good[TYPE] ^ 1}, {FLAGS, 0}}, -8), enough, XErrc::wrong_type, XErrc::wrong_type);
    check(with({{TYPE + 7, good[TYPE + 7] ^ 0x40}}), enough, XErrc::wrong_type, XErrc::wrong_type);
    check(good.substr(0, 32).replace(MARK, 1, "x"), enough, XErrc::wrong_type, XErrc::wrong_type);
    // 4: the size.
    check(with({{FLAGS, 0}}, 8), enough, XErrc::damaged, XErrc::damaged);
    check(with({}, -8), enough, XErrc::damaged, XErrc::damaged);
    check(with({}, -1), enough, XErrc::damaged, XErrc::damaged);
    check(with({}, 3), enough, XErrc::damaged, XErrc::damaged);
    check(with({{USED, good[USED] ^ 8}}), enough, XErrc::damaged, XErrc::damaged);
    check(with({{USED + 3, 0x80}}), enough, XErrc::damaged, XErrc::damaged);
    std::string only_header = good.substr(0, 40);
    only_header.replace(USED, 4, std::string("\x28\0\0\0", 4));
    check(only_header, enough, XErrc::damaged, XErrc::damaged);
    std::string odd = good + "\x01\x02\x03\x04";  // `used` is right and no multiple of 8
    checker::write(odd, USED, odd.size(), 4);
    check(odd, enough, XErrc::damaged, XErrc::damaged);
    // 5: the limit.
    check(with({{FLAGS, 0}, {DEAD, 8}, {FREE, 1}}), good.size() - 1, XErrc::over_limit, XErrc::over_limit);
    // 6: it is no image. A trusted link takes one without the bit CLEAN.
    check(with({{FLAGS, 0}}), enough, XErrc::not_compact, XErrc::ok);
    for (const std::size_t field : std::initializer_list<std::size_t>{DEAD, FREE}) {
        std::string message = with({{field, 8}});
        const lib::XReceiver<XLink::untrusted> receiver(enough);
        EXPECT(test::from_wire<Message>(receiver, message));
        EXPECT(receiver.load(buffer, message).code() == XErrc::not_compact);
    }
    // Bits that mean nothing are not sent on, also when the target has the room already.
    lib::XBuffer<Message> target;
    for (const int flags : {1, 1, 0, 2, 3, 0x81, 0xfe, 1}) {
        EXPECT(lib::XReceiver<XLink::trusted>(enough).load(target, test::from_wire<Message>(with({{FLAGS, flags}}))));
        EXPECT(image_of(target)[FLAGS] == (test::IS_MARKED<Message> ? 1 : 0));
        test::verify(target, model);
    }
    // 1: before all of them, for view() only.
    const test::Aligned aligned("12345678" + with({{MARK, 'Y'}}));
    const lib::XBytes shifted = lib::XBytes(aligned.bytes().subspan(4));
    EXPECT(lib::XReceiver<XLink::trusted>(1).view<Message>(shifted).status().code() == XErrc::misaligned);
    EXPECT(lib::XReceiver<XLink::untrusted>(1).view<Message>(shifted).status().code() == XErrc::misaligned);
    EXPECT(lib::XReceiver<XLink::trusted>(1).view<Message>(lib::XBytes()).status().code() == XErrc::damaged);
    test::verify(buffer, model);
}

// An image from a program that does not have the mark yet brings removed content along. The program with the mark must not
// send it on.
void rolling_upgrade() {
    const std::string secrets[] = {"a secret name, longer than the record", "another secret in the list", "SECRET-KEY-0123456789"};
    const auto start = [&](auto& unit) {
        fill(unit, 12);
        unit.steps.resize(1000);  // much that stays, so that the image is not laid out again
        unit.name = secrets[0];
        unit.lines.emplace_back() = secrets[1];
        unit.lines.emplace_back() = "stays";
        unit.notes[secrets[2]] = 1;
    };
    const auto remove = [&](auto& unit) {
        unit.name = "public";
        unit.lines.erase(unit.lines.begin());
        unit.notes.erase(secrets[2]);
    };
    lib::XBuffer<Unmarked> old;
    Model model{};
    EXPECT(old.edit(start));
    EXPECT(old.edit(remove));
    start(model);
    remove(model);
    const std::string image = image_of(old);
    std::size_t found = 0;
    for (const std::string& secret : secrets) {
        found += image.find(secret.substr(8)) != std::string::npos;
    }
    EXPECT_THAT(found != 0, "the image has no removed content, so this tests nothing");

    const auto clean = [&](lib::XBuffer<Marked>& buffer) {
        const std::string sent = image_of(buffer);
        for (const std::string& secret : secrets) {
            EXPECT(sent.find(secret.substr(8)) == std::string::npos);
        }
        EXPECT(sent.size() <= image.size());
        test::verify(buffer, model);  // and no other byte that is not content
        const auto more = [](auto& unit) {
            unit.steps.resize(100);
            unit.items.emplace_back().name = "new, in the room behind the message";
        };
        Model grown = model;
        EXPECT(buffer.edit(more));
        more(grown);
        test::verify(buffer, grown);
    };
    const lib::XReceiver<XLink::trusted> receiver(test::LARGE_LIMIT);
    lib::XBuffer<Marked> loaded;
    EXPECT(receiver.load(loaded, image));
    clean(loaded);
    lib::XBuffer<Marked> committed;
    auto incoming = receiver.prepare(committed, image.size() + 200);
    REQUIRE(incoming);
    std::memset(incoming.data(), 0x5a, incoming.size());  // the network wrote more than the message
    std::copy(image.begin(), image.end(), reinterpret_cast<char*>(incoming.data()));
    EXPECT(incoming.commit(committed, image.size()));
    clean(committed);
    const test::Aligned aligned(image);
    const auto view = receiver.view<Marked>(aligned.bytes());
    EXPECT(view && test::content_of(*view) == test::content_of(model));

    // The other way round there is nothing to do.
    lib::XBuffer<Unmarked> back;
    EXPECT(receiver.load(back, image_of(loaded)));
    EXPECT(lib::XReceiver<XLink::untrusted>(test::LARGE_LIMIT).load(back, test::packed(loaded)));

#if TEST_HEAP && !TEST_ON_2X
    // Without memory to lay it out again the message is refused and the target stays.
    lib::XBuffer<Marked> target;
    Model target_model{};
    set(target, target_model, 2);
    {
        const test::NoMemory no_memory;
        EXPECT(receiver.load(target, image).code() == XErrc::no_memory);
    }
    test::verify(target, target_model);
#endif
}
#endif

template <class Message>
void prepared_memory() {
    const lib::XReceiver<XLink::untrusted> receiver(test::LARGE_LIMIT);
    lib::XBuffer<Message> source(test::LARGE_LIMIT);
    Model model{};
    set(source, model, 30);
    const std::string message = test::packed(source);
    const auto arrive = [&](lib::XIncoming<Message>& incoming) {
        std::memset(incoming.data(), 0x5a, incoming.size());
        std::copy(message.begin(), message.end(), reinterpret_cast<char*>(incoming.data()));
    };

    // The memory is larger than the message, and what arrived behind it never shows up.
    lib::XBuffer<Message> target(5000);
    auto incoming = receiver.prepare(target, message.size() + 5000);
    REQUIRE(incoming);
    arrive(incoming);
    EXPECT(incoming.commit(target).code() == XErrc::damaged);  // as if all of it were the message
    EXPECT(incoming.commit(target, message.size() + 5001).code() == XErrc::damaged);
    EXPECT(incoming.commit(target, message.size() - 8).code() == XErrc::damaged);
    EXPECT(incoming.commit(target, 0).code() == XErrc::damaged);
    // It can wait, move, and be mended.
    std::vector<lib::XIncoming<Message>> waiting;
    waiting.push_back(std::move(incoming));
    std::byte* const last = waiting[0].data() + message.size() - 1;
    *last ^= std::byte{1};
#if !TEST_ON_2X  // does not look at the bytes behind a text
    EXPECT(waiting[0].commit(target, message.size()).code() == XErrc::damaged);
#endif
    *last ^= std::byte{1};
    EXPECT(waiting[0].commit(target, message.size()));
    test::verify(target, model);
    EXPECT(target.limit() == 5000);
    EXPECT(waiting[0].commit(target, message.size()).code() == XErrc::wrong_type);
    target.set_limit(test::LARGE_LIMIT);
    const auto grow = [](auto& unit) {
        unit.steps.resize(500);
        unit.lines.resize(50);
        unit.name = std::string(300, 'n');
    };
    EXPECT(target.edit(grow));
    Model grown = model;
    grow(grown);
    test::verify(target, grown);
    const lib::XWire image = target.borrow();
    REQUIRE(image);
    EXPECT(std::string_view(reinterpret_cast<const char*>(image.data()), image.size()).find(std::string(8, 0x5a)) == std::string_view::npos);

    // Dropped without a commit(): the buffer it came from is empty.
    {
        const auto dropped = receiver.prepare(target, 100);
        EXPECT(bool(dropped));
    }
    test::verify(target, test::EMPTY<Model>);

    // What is refused leaves the buffer alone.
    EXPECT(target.copy_from(source));
    const lib::XReceiver<XLink::untrusted> strict(1000);
    EXPECT(strict.prepare(target, 1001).status().code() == XErrc::over_limit);
    test::verify(target, model);
#if TEST_HEAP && !TEST_ON_2X
    {
        const test::NoMemory no_memory;
        EXPECT(receiver.prepare(target, 1 << 20).status().code() == XErrc::no_memory);
        EXPECT(receiver.load(target, std::string(8, 'x')).code() == XErrc::damaged);
    }
    test::verify(target, model);
    // With enough memory in the buffer that is reused, nothing is allocated.
    EXPECT(target.reserve(message.size()));
    {
        const test::NoMemory no_memory;
        auto again = receiver.prepare(target, message.size());
        REQUIRE(again);
        std::copy(message.begin(), message.end(), reinterpret_cast<char*>(again.data()));
        EXPECT(again.commit(target));
        EXPECT(receiver.load(target, message));
    }
    test::verify(target, model);
#endif
}

// What the checks leave to the program.
void not_checked() {
    lib::XBuffer<Unmarked> buffer;
    Model model{};
    const auto fill_oddly = [](auto& unit) {
        auto& item = unit.items.emplace_back();
        item.rank = static_cast<game::Rank>(4711);
        item.reserved = 9;
        item.name = std::string("a zero \0 and no text \xff\xfe", 23);
    };
    EXPECT(buffer.edit(fill_oddly));
    fill_oddly(model);
    const std::string message = test::packed(buffer);
    EXPECT((receive<XLink::untrusted, Unmarked>(message, message.size(), model) == XErrc::ok));
}

// Padding goes along as the program left it, over both links, and changes nothing.
void padding() {
    using Loose = game::Loose<game::Lib>;
    lib::XBuffer<Loose> buffer;
    EXPECT(buffer.edit([](Loose& root) {
        const auto set = [](auto& gaps, std::uint8_t number) {
            std::memset(static_cast<void*>(&gaps), 0x5a, sizeof gaps);
            gaps.small = number;
            gaps.large = number + 1u;
            gaps.last = static_cast<std::uint16_t>(number + 2);
        };
        for (std::uint8_t n = 0; n != 20; ++n) {
            set(root.list.emplace_back(), n);
            set(root.map[n], n);
        }
        set(root.one, 7);
    }));
    const auto content = test::content_in(buffer);
    const std::string message = test::packed(buffer);
    lib::XBuffer<Loose> trusting, strict, image;
    EXPECT(lib::XReceiver<XLink::trusted>(4000).load(trusting, message));
    EXPECT(lib::XReceiver<XLink::untrusted>(4000).load(strict, message));
    EXPECT(lib::XReceiver<XLink::trusted>(4000).load(image, buffer.borrow()));
    for (auto* received : {&trusting, &strict, &image}) {
        EXPECT(test::content_in(*received) == content);
        EXPECT(test::packed(*received).size() == message.size());
    }
#if !TEST_ON_2X
    const std::string gaps = "{small u8, large u64, last u16}";
    const auto type = checker::parse("test.Loose {list [" + gaps + "], map <u16 " + gaps + ">, one " + gaps + "}");
    const checker::u64 fingerprint = lib::fingerprint<Loose>();
    const std::string sent = test::to_wire<Loose>(message);
    const checker::Result seen = checker::check_compact(type, fingerprint, sent);
    EXPECT_THAT(seen.verdict == checker::Verdict::ok, seen.reason);
    EXPECT(seen.content == content);
    EXPECT(checker::without_padding(seen, sent) == checker::pack(type, fingerprint, content));
    std::string filled = sent;
    for (const checker::Spot& gap : seen.padding) {
        std::fill_n(filled.begin() + gap.at, gap.bytes, 'x');
    }
    EXPECT(filled != checker::without_padding(seen, sent));
    EXPECT(lib::XReceiver<XLink::untrusted>(4000).load(strict, test::from_wire<Loose>(filled)));
    EXPECT(test::content_in(strict) == content);
#endif
}

void other_types() {
    using Older = game::Older<game::Lib>;
    using Newer = game::Newer<game::Lib>;
    lib::XBuffer<Older> older;
    EXPECT(older.edit([](Older& message) { message.id = 4; }));
    const std::string message = test::packed(older);
    lib::XBuffer<Newer> newer;
    lib::XBuffer<Unmarked> unit;
#if !TEST_ON_2X  // does not compare the names of fields
    EXPECT(lib::XReceiver<XLink::trusted>(1000).load(newer, message).code() == XErrc::wrong_type);
    EXPECT(lib::XReceiver<XLink::untrusted>(1000).load(newer, message).code() == XErrc::wrong_type);
#endif
    EXPECT(lib::XReceiver<XLink::untrusted>(1000).load(unit, message).code() == XErrc::wrong_type);
    EXPECT(lib::XReceiver<XLink::untrusted>(1000).load(older, message));
    EXPECT(lib::XReceiver<XLink::trusted>(1000).limit() == 1000);
    const lib::XView<Older> none;
    EXPECT(!none && none.status().code() == XErrc::wrong_type);
}

}  // namespace

int main() {
    both_links<Unmarked>();
    both_links<Marked>();
    prepared_memory<Unmarked>();
    prepared_memory<Marked>();
#if !TEST_ON_2X
    order_of_checks<Unmarked>();
    order_of_checks<Marked>();
    rolling_upgrade();
#endif
    not_checked();
    padding();
    other_types();
    return test::finish("test_receive");
}
