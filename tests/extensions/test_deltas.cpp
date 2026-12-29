// Deltas: whatever happens to the buffer of the sender, to the frames on their way and to the buffer of a receiver, a receiver
// has the content as of a frame it took, or says need_whole and keeps what it had.
//
//   test_deltas [SEED [ROUNDS]]
#include "heap.hpp"
#include "random_transaction.hpp"
#include "verify.hpp"

#include <xbuffer/ext/delta.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

using lib::XErrc;
using test::Random;
using Model = game::Unit<game::Std>;
using Unmarked = game::Unit<game::Lib>;
using Marked = game::Unit<game::Marked>;

constexpr std::size_t LIMIT = test::LARGE_LIMIT;

// A buffer that follows a sender, and what it has to hold.
template <class Message>
struct Copy {
    lib::XBuffer<Message> buffer{LIMIT};
    lib::XDeltaReceiver<Message> receiver;
    Model model{};

    XErrc apply(std::string_view frame, std::size_t limit = LIMIT) {
        const std::string image = test::borrowed(buffer);
        const std::vector<char> exact(frame.begin(), frame.end());   // ASan sees a read behind it
        const XErrc code = receiver.apply(buffer, std::string_view(exact.data(), exact.size()), limit).code();
        EXPECT(code == XErrc::ok || test::text_of(buffer.borrow()) == image);
        return code;
    }
    void takes(std::string_view frame, const Model& now) {
        EXPECT(apply(frame) == XErrc::ok);
        model = now;
        test::verify(buffer, model);
    }
    void refuses(std::string_view frame, XErrc code = XErrc::need_whole, std::size_t limit = LIMIT) {
        EXPECT(apply(frame, limit) == code);
        test::verify(buffer, model);
    }
};

template <class Message>
std::string next(lib::XDeltaSender<Message>& sender, lib::XBuffer<Message>& buffer) {
    std::string frame = "what was in the string before";
    const lib::XDeltaFrame result = sender.next(buffer, frame);
    EXPECT(result && result.size() == frame.size());
    return frame;
}

// What the sender did not name although it changed it is the same content all the same, but another image: so old content could
// stay with the receiver. The ledger of a debug build writes into dead blocks when it gives them back, and tells nobody.
template <class Message>
bool same_image(const lib::XBuffer<Message>& a, const lib::XBuffer<Message>& b) {
    const lib::image::Space &from = lib::image::space_of(a), &to = lib::image::space_of(b);
    constexpr std::uint32_t SKIPPED = lib::image::DELTA_SKIPPED;
    if (from.ledger != nullptr) {
        return true;
    }
    lib::image::open(from.windows.first, from.end);
    lib::image::open(to.windows.first, to.end);
    return from.end == to.end && std::memcmp(from.windows.first + SKIPPED, to.windows.first + SKIPPED, from.end - SKIPPED) == 0;
}

// The same change to the message and to its model: f(in, unit).
template <class Message, class F>
void both(lib::XBuffer<Message>& buffer, Model& model, F&& f) {
    f(buffer, *buffer);
    const game::Direct direct;
    f(direct, model);
}
template <class Message>
void set(lib::XBuffer<Message>& buffer, Model& model, std::uint32_t items) {
    both(buffer, model, [&](auto& in, auto& unit) {
        in[unit.items].clear();
        in[unit.notes].clear();
        in[unit.name] = "a name that is longer than the record";
        for (std::uint32_t i = 0; i != items; ++i) {
            auto& item = in[unit.items].emplace_back();
            const std::string name = "item number " + std::to_string(i);
            item.id = i;
            in[item.name] = name;
            in[unit.notes][name] = 7;
        }
        in[unit.steps].resize(items);
    });
}
template <class Message>
void raise(lib::XBuffer<Message>& buffer, Model& model) {
    both(buffer, model, [](auto&, auto& unit) { unit.level += 1; });
}

// The program reads a buffer that follows a sender, in every way there is, also in those that could write.
template <class Message>
void read(Copy<Message>& copy) {
    EXPECT(copy.buffer->level == copy.model.level);
    EXPECT(copy.buffer[copy.buffer->items].size() == copy.model.items.size());
    for (auto& item : copy.buffer[copy.buffer->items]) {
        EXPECT(copy.buffer[item.name].size() <= 1000000);
    }
    EXPECT(test::content_in(copy.buffer) == test::content_of(copy.model));
    (void)test::packed(copy.buffer);
    (void)test::borrowed(copy.buffer);
}

// ---------------------------------------------------------------- everything at random

template <class Message>
class Link {
public:
    explicit Link(std::uint64_t seed) : mRandom(seed) {}

    void run(int rounds) {
        for (int i = 0; i != rounds && test::gFailures == 0; ++i) {
            test::gWhere = "round " + std::to_string(i) + (test::IS_MARKED<Message> ? ", marked" : "");
            for (std::uint64_t n = below(4); n != 0; --n) {
                change();
            }
            send();
        }
        test::gWhere.clear();
        EXPECT_THAT(mLost > rounds / 20 && mAskedAgain > rounds / 40, std::to_string(mAskedAgain) + " times need_whole");
    }

private:
    std::uint64_t below(std::uint64_t n) { return mRandom() % n; }

    void change() {
        const Random random(mRandom());
        switch (below(24)) {
            default: {  // the sender's own transaction: the only one whose places it knows
                const bool keep = below(4) != 0;
                transact(keep, 1 + below(4), [&](auto&& f) { return mSender.transact(mBuffer, f); });
                break;
            }
            case 0:
            case 1:
            case 2:  // changes that the sender is not told about
                transact(true, 1, [&](auto&& f) { return lib::transact(mBuffer, f); });
                break;
            case 3:
            case 4:
            case 5:
            case 6:
                both(mBuffer, mModel, [&](auto& in, auto& unit) { test::change(in, unit, random); });
                break;
            case 7: {  // the same content as other bytes
                const std::string message = test::packed(mBuffer);
                EXPECT(test::Untrusted(LIMIT).load(mBuffer, message));
                break;
            }
            case 8:
                EXPECT(mBuffer.reserve(static_cast<std::size_t>(below(50000))));
                break;
            case 9:
                EXPECT(mBuffer.borrow());
                break;
            case 10: {  // another buffer takes its place
                lib::XBuffer<Message> other(LIMIT);
                if (below(2) == 0) {
                    EXPECT(other.copy_from(mBuffer));
                    mBuffer = std::move(other);
                } else {
                    other = std::move(mBuffer);
                    mBuffer = std::move(other);
                }
                break;
            }
            case 11:
                std::swap(mBuffer, mSpare);
                std::swap(mModel, mSpareModel);
                break;
            case 12:
                if (below(4) == 0) {
                    EXPECT(mBuffer.clear());
                    mModel = {};
                }
                break;
            case 13: {  // the sender moves, for example with the object that has it
                lib::XDeltaSender<Message> other = std::move(mSender);
                mSender = std::move(other);
                break;
            }
        }
    }

    template <class F>
    void transact(bool keep, std::uint64_t count, F&& run) {
        std::vector<Random> changes;
        for (; count != 0; --count) {
            changes.emplace_back(mRandom());
        }
        EXPECT(run([&](const Message& unit, lib::XWriter& writer) {
                   for (const Random& each : changes) {
                       test::change_named(mBuffer, writer, unit, each);
                   }
                   return keep;
               }).code() == (keep ? XErrc::ok : XErrc::refused));
        for (const Random& each : changes) {
            test::ModelWriter writer;
            game::Direct direct;
            if (keep) {
                test::change_named(direct, writer, std::as_const(mModel), each);
            }
        }
    }

    void send() {
        std::string frame;
        if (below(4) == 0) {  // into memory that is too small, and then large enough
            std::vector<std::byte> bytes(static_cast<std::size_t>(below(200)));
            lib::XDeltaFrame result = mSender.next_into(mBuffer, bytes);
            if (!result) {
                EXPECT(result.status().code() == XErrc::no_space && result.size() > bytes.size());
                bytes.resize(result.size());
                result = mSender.next_into(mBuffer, bytes);
                EXPECT(result && result.size() == bytes.size());
            }
            frame = test::text_of(std::span(bytes).first(result.size()));
        } else {
            const lib::XDeltaFrame result = mSender.next(mBuffer, frame);
            EXPECT(result && result.size() == frame.size());
            EXPECT(!result.empty() || !result.whole());
        }
        EXPECT(test::content_in(mBuffer) == test::content_of(mModel));

        bool restart = false;
        for (Copy<Message>& copy : mCopies) {
            if (below(12) == 0) {
                ++mLost;
                continue;
            }
            if (below(8) == 0) {
                read(copy);   // which changes nothing
            }
            if (below(16) == 0) {
                lib::XBuffer<Message> moved = std::move(copy.buffer);
                copy.buffer = std::move(moved);
            }
            if (below(16) == 0) {   // another content comes in between
                EXPECT(copy.buffer.copy_from(mSpare));
                copy.model = mSpareModel;
            }
            const XErrc code = copy.apply(frame);
            if (code == XErrc::ok) {
                copy.model = mModel;
                EXPECT(same_image(mBuffer, copy.buffer));
            } else {
                EXPECT(code == XErrc::need_whole);
                ++mAskedAgain;
            }
            test::verify(copy.buffer, copy.model);
            if (code != XErrc::ok && below(2) == 0) {
                std::string whole;
                const lib::XDeltaFrame result = mSender.whole(whole);
                EXPECT(result && result.whole() && result.size() == whole.size());
                copy.takes(whole, mModel);
            } else if (code != XErrc::ok) {
                restart = true;  // and until then it refuses what comes
            }
        }
        if (restart && below(3) == 0) {
            mSender.restart();
        }
    }

    Random mRandom;
    lib::XBuffer<Message> mBuffer{LIMIT}, mSpare{LIMIT};
    Model mModel{}, mSpareModel{};
    lib::XDeltaSender<Message> mSender;
    std::vector<Copy<Message>> mCopies = std::vector<Copy<Message>>(3);
    int mLost = 0, mAskedAgain = 0;
};

// ---------------------------------------------------------------- one rule after the other

template <class Message>
void stream() {
    lib::XBuffer<Message> buffer(LIMIT);
    Model model{};
    lib::XDeltaSender<Message> sender;
    Copy<Message> copy, late;
    std::string frame;

    // Before the first next() there is no content that receivers have.
    EXPECT(sender.whole(frame).status().code() == XErrc::need_whole);
    set(buffer, model, 30);
    lib::XDeltaFrame result = sender.next(buffer, frame);
    EXPECT(result && result.whole() && !result.empty());
    copy.takes(frame, model);

    // Without a change there is a frame that says so.
    result = sender.next(buffer, frame);
    EXPECT(result && result.empty() && !result.whole());
    copy.takes(frame, model);

    raise(buffer, model);
    result = sender.next(buffer, frame);
    EXPECT(result && !result.empty() && !result.whole());
    EXPECT_THAT(frame.size() < 64, std::to_string(frame.size()) + " bytes for one number");
    late.refuses(frame);  // it has nothing yet
    copy.takes(frame, model);
    copy.refuses(frame);  // twice

    // whole() is what the receivers have, without what changed since.
    const Model sent = model;
    raise(buffer, model);
    result = sender.whole(frame);
    EXPECT(result && result.whole() && !result.empty());
    late.takes(frame, sent);
    (void)next(sender, buffer);  // this one is lost
    copy.refuses(next(sender, buffer));  // a frame without a change tells it
    EXPECT(sender.whole(frame));
    copy.takes(frame, model);

    // restart(): the next frame is whole, and frames of the time before are refused.
    raise(buffer, model);
    const std::string old = next(sender, buffer);
    sender.restart();
    EXPECT(sender.whole(frame).status().code() == XErrc::need_whole);
    result = sender.next(buffer, frame);
    EXPECT(result && result.whole());
    copy.takes(frame, model);
    late.takes(frame, model);
    copy.refuses(old);
    raise(buffer, model);
    frame = next(sender, buffer);
    copy.takes(frame, model);
    late.takes(frame, model);
}

// Every frame of a sequence is lost once: the next one that says something is refused, and whole() helps.
template <class Message>
void lost_frames() {
    lib::XBuffer<Message> buffer(LIMIT);
    lib::XDeltaSender<Message> sender;
    std::vector<std::string> frames, wholes;
    std::vector<Model> models;
    Model model{};
    set(buffer, model, 10);
    Random random(3);
    for (int i = 0; i != 12; ++i) {
        frames.push_back(next(sender, buffer));
        EXPECT(sender.whole(wholes.emplace_back()));
        models.push_back(model);
        raise(buffer, model);
        const Random each(random());
        both(buffer, model, [&](auto& in, auto& unit) { test::change(in, unit, each); });
    }
    for (std::size_t lost = 0; lost + 1 != frames.size(); ++lost) {
        Copy<Message> copy;
        for (std::size_t i = 0; i != lost; ++i) {
            copy.takes(frames[i], models[i]);
        }
        copy.refuses(frames[lost + 1]);
        if (lost + 2 != frames.size()) {
            copy.refuses(frames[lost + 2]);
        }
        copy.takes(frames[lost], models[lost]);  // late, but in order
        copy.takes(wholes[lost + 1], models[lost + 1]);
        for (std::size_t i = lost + 2; i != frames.size(); ++i) {
            copy.takes(frames[i], models[i]);
        }
    }
}

// A unit that moves to another server: its new sender has another stream.
template <class Message>
void new_sender() {
    lib::XBuffer<Message> buffer(LIMIT);
    Model model{};
    set(buffer, model, 10);
    lib::XDeltaSender<Message> here, there;
    Copy<Message> copy;
    copy.takes(next(here, buffer), model);
    lib::XBuffer<Message> moved(LIMIT);
    EXPECT(moved.copy_from(buffer));
    const std::string first = next(there, moved);
    raise(moved, model);
    const std::string second = next(there, moved);
    copy.refuses(second);  // the same number as the next one of the old sender
    Model before = model;
    before.level -= 1;
    copy.takes(first, before);
    copy.takes(second, model);
}

// The program sends the message in other ways too, before and between the frames. An empty buffer has the number 0, and one whose
// content was borrowed but has no number yet has it as well.
template <class Message>
void borrowed_in_between() {
    lib::XBuffer<Message> buffer(LIMIT);
    Model model{};
    lib::XDeltaSender<Message> sender;
    Copy<Message> copy;
    copy.takes(next(sender, buffer), model);
    for (int round = 0; round != 4; ++round) {
        test::gWhere = "round " + std::to_string(round);
        raise(buffer, model);
        EXPECT(buffer.borrow());
        copy.takes(next(sender, buffer), model);
        EXPECT(buffer.borrow() && (round != 2 || buffer.clear()));
        if (round == 2) {
            model = test::EMPTY<Model>;
        }
        copy.takes(next(sender, buffer), model);
    }
    test::gWhere.clear();
}

// Shrinks and grows again: the bytes in between are 0 until they are written.
template <class Message>
void sizes() {
    lib::XBuffer<Message> buffer(LIMIT);
    Model model{};
    lib::XDeltaSender<Message> sender;
    Copy<Message> copy;
    for (const std::uint32_t items : std::initializer_list<std::uint32_t>{0, 300, 1, 40, 0, 2000, 3, 2000}) {
        test::gWhere = std::to_string(items) + " items";
        set(buffer, model, items);
        copy.takes(next(sender, buffer), model);
        EXPECT(test::Untrusted(LIMIT).load(buffer, test::packed(buffer)));
        copy.takes(next(sender, buffer), model);
        if (items < 100) {
            EXPECT(buffer.clear());
            copy.takes(next(sender, buffer), test::EMPTY<Model>);
        }
    }
    test::gWhere.clear();
}

template <class Message>
void small_memory() {
    lib::XBuffer<Message> buffer(LIMIT);
    Model model{};
    lib::XDeltaSender<Message> sender;
    Copy<Message> copy;
    set(buffer, model, 5);
    for (int i = 0; i != 3; ++i) {
        test::gWhere = "frame " + std::to_string(i);
        std::vector<std::byte> bytes(4000, std::byte{0x77});
        const std::size_t needed = sender.next_into(buffer, {}).size();
        for (const std::size_t room : {std::size_t{1}, needed / 2, needed - 1}) {
            const lib::XDeltaFrame result = sender.next_into(buffer, std::span(bytes).first(room));
            EXPECT(!result && result.status().code() == XErrc::no_space && result.size() == needed);
            EXPECT(std::all_of(bytes.begin() + static_cast<std::ptrdiff_t>(room), bytes.end(),
                               [](std::byte b) { return b == std::byte{0x77}; }));
        }
        raise(buffer, model);  // the frame that was not sent takes this along
        const lib::XDeltaFrame result = sender.next_into(buffer, bytes);
        EXPECT(result && result.whole() == (i == 0));
        EXPECT(result.size() == bytes.size() || bytes[result.size()] == std::byte{0x77});
        copy.takes(test::text_of(std::span(bytes).first(result.size())), model);
        EXPECT(sender.whole_into(std::span(bytes).first(20)).status().code() == XErrc::no_space);
        const lib::XDeltaFrame whole = sender.whole_into(bytes);
        EXPECT(whole && whole.whole());
        Copy<Message> late;
        late.takes(test::text_of(std::span(bytes).first(whole.size())), model);
        raise(buffer, model);
    }
    test::gWhere.clear();
}

template <class Message>
void other_changes() {
    lib::XBuffer<Message> buffer(LIMIT);
    Model model{};
    lib::XDeltaSender<Message> sender;
    set(buffer, model, 8);
    Copy<Message> copy;
    copy.takes(next(sender, buffer), model);

    // A transaction of the sender before and behind changes that it was not told about.
    const auto level = [](const Message& unit, lib::XWriter& writer) {
        writer.write(unit.level) += 1;
        return true;
    };
    const auto rename = [](auto& in, auto& unit) { in[in[unit.items][3].name] = "another name, with more characters"; };
    for (int order = 0; order != 6; ++order) {
        test::gWhere = "order " + std::to_string(order);
        if (order % 2 != 0) {
            EXPECT(sender.transact(buffer, level));
            model.level += 1;
        }
        if (order / 2 == 0) {
            both(buffer, model, rename);
        } else if (order / 2 == 1) {
            EXPECT(lib::transact(buffer, [](const Message& unit, lib::XWriter& writer) {
                writer[unit.items][5].id = 77;
                return true;
            }));
            model.items[5].id = 77;
        } else {
            set(buffer, model, 9);
        }
        EXPECT(sender.transact(buffer, level));
        model.level += 1;
        copy.takes(next(sender, buffer), model);
        set(buffer, model, 8);
        copy.takes(next(sender, buffer), model);
    }
    test::gWhere.clear();

    // What is read or sent changes nothing; copies follow the same frames.
    Copy<Message> twin;
    EXPECT(twin.buffer.copy_from(copy.buffer));
    twin.receiver = copy.receiver;
    twin.model = copy.model;
    (void)test::packed(copy.buffer);
    EXPECT(copy.buffer.borrow());
    EXPECT(copy.buffer.reserve(100000));
    raise(buffer, model);
    std::string frame = next(sender, buffer);
    twin.takes(frame, model);
    copy.takes(frame, model);

    // What gives the copy another content does.
    lib::XBuffer<Message> other(LIMIT);
    Model other_model{};
    set(other, other_model, 2);
    const std::string message = test::packed(other);
    for (int way = 0; way != 5; ++way) {
        test::gWhere = "way " + std::to_string(way);
        Copy<Message> changed;
        EXPECT(sender.whole(frame));
        changed.takes(frame, model);
        lib::XDeltaReceiver<Message> second;
        switch (way) {
            case 0:
                EXPECT(transact(changed.buffer, [](const Message& unit, lib::XWriter& writer) {
                    writer.write(unit.weight) = 8;
                    return true;
                }));
                changed.model.weight = 8;
                break;
            case 1:
                EXPECT(test::Trusted(LIMIT).load(changed.buffer, message));
                changed.model = other_model;
                break;
            case 2:
                EXPECT(changed.buffer.clear());
                changed.model = {};
                break;
            case 3:
                EXPECT(changed.buffer.copy_from(other));
                changed.model = other_model;
                break;
            default:
                EXPECT(second.apply(changed.buffer, frame, LIMIT));
        }
        raise(buffer, model);
        changed.refuses(next(sender, buffer));
        EXPECT(sender.whole(frame));
        changed.takes(frame, model);
    }
    test::gWhere.clear();
}

template <class Message>
void refused_frames() {
    lib::XBuffer<Message> buffer(LIMIT);
    Model model{};
    lib::XDeltaSender<Message> sender;
    set(buffer, model, 3);
    Copy<Message> copy;
    const std::string first = next(sender, buffer);
    EXPECT(copy.apply({}) != XErrc::ok);
    for (std::size_t size = 1; size != first.size(); ++size) {
        const XErrc code = copy.apply(std::string_view(first).substr(0, size));
        EXPECT_THAT(code == XErrc::damaged, std::to_string(size));
    }
    copy.refuses(first + '\0', XErrc::damaged);
    copy.takes(first, model);

    const Model small = model;
    set(buffer, model, 300);
    const std::string second = next(sender, buffer);
    for (std::size_t size = 1; size < second.size(); size += 1 + size / 40) {
        EXPECT(copy.apply(std::string_view(second).substr(0, size)) != XErrc::ok);
    }
    test::verify(copy.buffer, small);
    copy.refuses("no frame at all, but long enough for the header of one", XErrc::wrong_type);
    copy.refuses(second, XErrc::over_limit, buffer.size_bytes() - 8);
    EXPECT(copy.apply(second, buffer.size_bytes()) == XErrc::ok);
    copy.model = model;
    test::verify(copy.buffer, model);

    // Damage inside does no harm outside; what it says is not checked, so a copy that took it is thrown away.
    Random random(5);
    raise(buffer, model);
    for (int i = 0; i != 3000; ++i) {
        const bool whole = i % 2 == 0;
        std::string damaged = whole ? first : second;
        for (std::uint64_t n = 1 + random() % 3; n != 0; --n) {
            const std::size_t at = random() % (random() % 2 == 0 ? std::size_t{40} : damaged.size());
            damaged[at] = static_cast<char>(random() % 3 == 0 ? 0xff : random());
        }
        auto target = std::make_unique<Copy<Message>>();
        if (!whole) {
            EXPECT(target->apply(first) == XErrc::ok);
        }
        if (target->apply(damaged) != XErrc::ok) {
            target->model = whole ? test::EMPTY<Model> : small;
            test::verify(target->buffer, target->model);
        }
    }
}

// Inside a transaction, and what a transaction does to the numbers by which next() and apply() know a buffer again.
template <class Message>
void transactions() {
    lib::XBuffer<Message> buffer(LIMIT);
    Model model{};
    lib::XDeltaSender<Message> sender;
    Copy<Message> copy;
    set(buffer, model, 30);
    copy.takes(next(sender, buffer), model);
    std::string frame;
    const auto empty = [&] {
        const lib::XDeltaFrame result = sender.next(buffer, frame);
        EXPECT(result && result.empty());
        copy.takes(frame, model);
    };
    const auto refused = [&](auto&& change) {
        EXPECT(sender.transact(buffer, [&](const Message& unit, lib::XWriter& writer) {
                   change(unit, writer);
                   EXPECT(sender.next(buffer, frame).status().code() == XErrc::busy);
                   return false;
               }).code() == XErrc::refused);
    };
    const auto name = [](const Message& unit, lib::XWriter& writer) { writer[unit.name] = "a name that nobody will see"; };
    const auto by_root = [&](const Message&, lib::XWriter&) { buffer->weight = 99; };

    // A refused one: nobody has changed anything, and the sender compares nothing.
    refused(name);
    EXPECT(lib::image::enter_of(lib::image::space_of(buffer)) == lib::image::UNTOUCHED);
    empty();
    refused(by_root);
    EXPECT(lib::image::enter_of(lib::image::space_of(buffer)) == lib::image::UNTOUCHED);
    empty();
    // What was changed before it is sent after it.
    raise(buffer, model);
    refused(name);
    copy.takes(next(sender, buffer), model);

    // A committed one that names all it does, and one that also writes through the root: in both cases everything arrives.
    for (int kind = 0; kind != 6; ++kind) {
        test::gWhere = "kind " + std::to_string(kind);
        if (kind / 2 == 1) {   // somebody was there before
            buffer->id = 5;
            model.id = 5;
        }
        EXPECT(sender.transact(buffer, [&](const Message& unit, lib::XWriter& writer) {
            writer.write(unit.level) += 1;
            if (kind % 2 != 0) {
                buffer->weight += 1;
            }
            return true;
        }));
        model.level += 1;
        model.weight += kind % 2;
        if (kind / 2 == 2) {   // and afterwards
            buffer->id = 6;
            model.id = 6;
        }
        copy.takes(next(sender, buffer), model);
        empty();
    }
    test::gWhere.clear();

    // Two of them between two frames: the first one gives the end of the message back, and the second one takes it again.
    const std::string first(400, 'a'), second(400, 'b');
    both(buffer, model, [&](auto& in, auto& unit) { in[unit.title] = first; });
    copy.takes(next(sender, buffer), model);
    const std::uint32_t end = lib::image::space_of(buffer).end;
    EXPECT(sender.transact(buffer, [](const Message& unit, lib::XWriter& writer) { return writer[unit.title].reset(), true; }));
    EXPECT(XBUFFER_DEBUG != 0 || lib::image::space_of(buffer).end < end);
    EXPECT(sender.transact(buffer, [&](const Message& unit, lib::XWriter& writer) { return writer[unit.tags[1]] = second, true; }));
    EXPECT(XBUFFER_DEBUG != 0 || lib::image::space_of(buffer).end == end);
    model.title.reset();
    model.tags[1] = second;
    copy.takes(next(sender, buffer), model);
    EXPECT(same_image(buffer, copy.buffer));

    // On the buffer of a receiver. A refused one is no reason to ask for everything.
    raise(buffer, model);
    frame = next(sender, buffer);
    EXPECT(transact(copy.buffer, [&](const Message& unit, lib::XWriter& writer) {
               writer.write(unit.level) = 7;
               EXPECT(copy.receiver.apply(copy.buffer, frame, LIMIT).code() == XErrc::busy);
               return false;
           }).code() == XErrc::refused);
    copy.takes(frame, model);

    // Two buffers: what one of them does concerns only itself.
    raise(buffer, model);
    frame = next(sender, buffer);
    EXPECT(sender.transact(buffer, [&](const Message& unit, lib::XWriter& writer) {
        copy.takes(frame, model);
        writer.write(unit.level) += 1;
        return true;
    }));
    model.level += 1;
    copy.takes(next(sender, buffer), model);
}

// The usual life of a copy: it is read between two frames, in every way, and passed on. That never costs a whole frame, also when
// most of the content goes at once.
template <class Message>
void never_whole() {
    lib::XBuffer<Message> buffer(LIMIT), third(LIMIT);
    Model model{};
    lib::XDeltaSender<Message> sender, onward;
    Copy<Message> copy, last;
    set(buffer, model, 100);
    Random random(17);
    for (int i = 0; i != 100; ++i) {
        test::gWhere = "frame " + std::to_string(i);
        std::string frame;
        const lib::XDeltaFrame result = sender.next(buffer, frame);
        EXPECT(result && result.whole() == (i == 0));
        copy.takes(frame, model);
        read(copy);
        const lib::XDeltaFrame second = onward.next(copy.buffer, frame);
        EXPECT(second && second.whole() == (i == 0));
        last.takes(frame, model);
        read(last);
        if (i % 20 == 10) {   // nearly half of the content goes in one frame
            both(buffer, model, [](auto& in, auto& unit) {
                auto&& items = in[unit.items];
                items.erase(items.begin() + 10, items.end());
            });
        } else if (i % 20 == 15) {
            set(buffer, model, 100);
        } else {
            const Random each(random());
            both(buffer, model, [&](auto& in, auto& unit) { test::change(in, unit, each); });
        }
    }
    test::gWhere.clear();
}

// Two buffers change together or not at all, each with a transaction of its sender: the example in API.md.
template <class Message>
void two_buffers() {
    lib::XBuffer<Message> player(LIMIT), city(LIMIT);
    Model player_now{}, city_now{};
    set(player, player_now, 40);
    set(city, city_now, 90);
    lib::XDeltaSender<Message> player_sender, city_sender;
    Copy<Message> player_copy, city_copy;
    player_copy.takes(next(player_sender, player), player_now);
    city_copy.takes(next(city_sender, city), city_now);
    constexpr int MORE = 400;  // also with the content tidied up they are more than the limit below
    XErrc inner = XErrc::ok;
    const auto change = [&](bool agrees) {
        return player_sender.transact(player, [&](const Message& unit, lib::XWriter& writer) {
            writer.write(unit.level) += 1;
            inner = city_sender.transact(city, [&](const Message& place, lib::XWriter& builder) {
                for (int i = 0; i != MORE; ++i) {
                    builder[place.items].emplace_back().id = 4000;
                }
                builder[place.items][7].id = 70;
                return agrees;
            }).code();
            return inner == XErrc::ok;
        }).code();
    };
    const auto check = [&] {
        test::verify(player, player_now);
        test::verify(city, city_now);
        player_copy.takes(next(player_sender, player), player_now);
        city_copy.takes(next(city_sender, city), city_now);
    };
    for (int round = 0; round != 3; ++round) {
        test::gWhere = "round " + std::to_string(round);
        EXPECT(change(false) == XErrc::refused && inner == XErrc::refused);
        check();
        city.set_limit(city.size_bytes());
        EXPECT(change(true) == XErrc::refused && inner == XErrc::over_limit);
        check();
        city.set_limit(LIMIT);
        EXPECT(change(true) == XErrc::ok && inner == XErrc::ok);
        player_now.level += 1;
        for (int i = 0; i != MORE; ++i) {
            city_now.items.emplace_back().id = 4000;
        }
        city_now.items[7].id = 70;
        check();
    }
    test::gWhere.clear();
}

// A server without the mark sends to one with it, which sends to players: nothing that was removed goes along.
void rolling_upgrade() {
    lib::XBuffer<Unmarked> old(LIMIT);
    Model model{};
    lib::XDeltaSender<Unmarked> from_old;
    lib::XDeltaSender<Marked> to_player;
    lib::XBuffer<Marked> relay(LIMIT);
    lib::XDeltaReceiver<Marked> receiver;
    Copy<Marked> player;
    Random random(9);
    int asked = 0;
    set(old, model, 5);
    for (int i = 0; i != 600; ++i) {
        test::gWhere = "step " + std::to_string(i);
        const Random each(random());
        both(old, model, [&](auto& in, auto& unit) { test::change(in, unit, each); });
        XErrc code = receiver.apply(relay, next(from_old, old), LIMIT).code();
        if (code == XErrc::need_whole) {  // the relay laid the content out again before it sent it
            ++asked;
            std::string whole;
            EXPECT(from_old.whole(whole));
            code = receiver.apply(relay, whole, LIMIT).code();
        }
        EXPECT(code == XErrc::ok && test::content_in(relay) == test::content_of(model));
        if (random() % 4 == 0) {
            player.takes(next(to_player, relay), model);
        } else if (random() % 8 == 0) {
            test::verify(relay, model);
        }
    }
    test::gWhere.clear();
    EXPECT(asked < 300);
}

// Each allocation fails once: nothing is sent, nothing is applied, and the same call works afterwards.
template <class Message>
void no_memory() {
    lib::XBuffer<Message> buffer(LIMIT);
    Model model{};
    lib::XDeltaSender<Message> sender;
    Copy<Message> copy;
    std::vector<std::byte> bytes(200000);
    int failed = 0;
    for (const std::uint32_t items : std::initializer_list<std::uint32_t>{3, 100, 100, 5, 800}) {
        set(buffer, model, items);
        lib::XDeltaFrame result(XErrc::no_memory, 0);
        for (long number = 0; !result; ++number) {
            test::gWhere = std::to_string(items) + " items, allocation " + std::to_string(number);
            test::fail_at(number);
            result = sender.next_into(buffer, bytes);
            test::gFailAt = -1;
            EXPECT(result || result.status().code() == XErrc::no_memory);
            EXPECT(test::content_in(buffer) == test::content_of(model));
            failed += !result;
            REQUIRE(number < 100);
        }
        const std::string_view frame = test::text_of(std::span(bytes).first(result.size()));
        for (long number = 0;; ++number) {
            const std::string image(test::text_of(copy.buffer.borrow()));
            test::fail_at(number);
            const XErrc code = copy.receiver.apply(copy.buffer, frame, LIMIT).code();
            test::gFailAt = -1;
            if (code == XErrc::ok) {
                break;
            }
            EXPECT(code == XErrc::no_memory && test::text_of(copy.buffer.borrow()) == image);
            ++failed;
            REQUIRE(number < 100);
        }
        copy.model = model;
        test::verify(copy.buffer, copy.model);
    }
    EXPECT(failed >= 4);
    test::gWhere.clear();
}

bool shows_a_secret(std::string_view bytes) { return bytes.find("SECRET") != bytes.npos; }

// What was removed does not go to players, also if there is no memory to lay the content out anew.
void removed_content_without_memory() {
    lib::XBuffer<Unmarked> server;
    server[server->name] = "a text with a SECRET that is removed again";
    server[server->steps].resize(200000);   // more than any memory that the thread has kept
    server[server->name].clear();
    lib::XBuffer<Marked> players;
    lib::XDeltaSender<Unmarked> sender;
    lib::XDeltaReceiver<Marked> receiver;
    std::string frame;
    EXPECT(XBUFFER_DEBUG != 0 || shows_a_secret(test::text_of(server.borrow())));   // else this test says nothing
    EXPECT(sender.next(server, frame));
    EXPECT(receiver.apply(players, frame, LIMIT));
    lib::XDeltaSender<Marked> to_players;
    const auto shows_nothing = [&](lib::XBuffer<Marked>& buffer) {
        for (int i = 0; i != 2; ++i) {
            const test::NoMemory none;
            const lib::XWire image = buffer.borrow();
            EXPECT(image.status().code() == XErrc::no_memory && !shows_a_secret(test::text_of(image)));
            EXPECT(to_players.next(buffer, frame).status().code() == XErrc::no_memory);
        }
        EXPECT(to_players.next(buffer, frame) && !shows_a_secret(frame));
        EXPECT(!shows_a_secret(test::text_of(buffer.borrow())));
    };
    shows_nothing(players);
    lib::XBuffer<Marked> dropped;
    dropped[dropped->name] = "a text with a SECRET that is dropped";
    dropped[dropped->steps].resize(200000);
    dropped->name = {};
    to_players.restart();
    shows_nothing(dropped);
}

template <class Message>
void all(std::uint64_t seed, int rounds) {
    stream<Message>();
    lost_frames<Message>();
    new_sender<Message>();
    borrowed_in_between<Message>();
    sizes<Message>();
    small_memory<Message>();
    other_changes<Message>();
    refused_frames<Message>();
    transactions<Message>();
    never_whole<Message>();
    two_buffers<Message>();
    if (TEST_HEAP) {
        no_memory<Message>();
    }
    Link<Message>(seed).run(rounds);
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int rounds = static_cast<int>(test::argument(argc, argv, 2, 3000));
    test::gFill = 0xa5;  // memory that has been used for something else
    all<Unmarked>(seed, rounds);
    all<Marked>(seed, rounds);
    rolling_upgrade();
    if (TEST_HEAP) {
        removed_content_without_memory();
    }
    return test::finish("test_deltas");
}
