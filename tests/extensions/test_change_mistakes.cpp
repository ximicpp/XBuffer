// Mistakes with transactions and deltas that end the program, or that nobody could explain later. The program starts itself once
// for each of them, and looks at what it wrote to stderr.
//
//   test_change_mistakes [CASE]
#include "cases.hpp"
#include "verify.hpp"

#include <xbuffer/ext/delta.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <utility>

namespace {

using Message = game::Unit<game::Lib>;
using Buffer = lib::XBuffer<Message>;

constexpr std::size_t LIMIT = 1u << 20;

// Changes `buffer` in a transaction; f(const Message&, XWriter&).
template <class F>
void change(Buffer& buffer, F&& f) {
    EXPECT(transact(buffer, [&](const Message& unit, lib::XWriter& writer) {
        f(unit, writer);
        return true;
    }));
}

// A buffer that has followed a sender for two frames, and what the program does to it before the third.
template <class F>
void follow(F&& f) {
    Buffer buffer, copy;
    lib::XDeltaSender<Message> sender;
    lib::XDeltaReceiver<Message> receiver;
    std::string frame;
    for (int i = 0; i != 3; ++i) {
        buffer->level += 1;
        buffer[buffer->name] = "a name that is longer than the record " + std::to_string(i);
        EXPECT(sender.next(buffer, frame));
        if (i == 2) {
            f(copy);
        }
        EXPECT(receiver.apply(copy, frame, LIMIT));
    }
}

struct Mistake {
    const char* name;
    const char* says;
    bool always;   // or only in a debug build
    void (*run)();
};

constexpr const char* MOVED = "moved or destroyed inside its own transact()";
constexpr const char* FOREIGN = "not in the content of this buffer";
constexpr const char* WRITTEN = "written into a buffer that receives deltas";
const Mistake MISTAKES[] = {
    {"destroyed", MOVED, true,
     [] {
         auto buffer = std::make_unique<Buffer>();
         change(*buffer, [&](const Message&, lib::XWriter&) { buffer.reset(); });
     }},
    {"replaced", MOVED, true,
     [] {
         Buffer buffer;
         change(buffer, [&](const Message&, lib::XWriter&) { buffer = Buffer(); });
     }},
    {"moved_away", MOVED, true,
     [] {
         Buffer buffer;
         change(buffer, [&](const Message&, lib::XWriter&) { const Buffer other = std::move(buffer); });
     }},
    {"number_of_another_buffer", FOREIGN, true,
     [] {
         Buffer buffer, other;
         other->level = 1;
         change(buffer, [&](const Message&, lib::XWriter& writer) { writer.write(other->level) = 2; });
     }},
    {"number_of_the_program", FOREIGN, true,
     [] {
         Buffer buffer;
         const std::uint32_t mine = 1;
         change(buffer, [&](const Message&, lib::XWriter& writer) { writer.write(mine) = 2; });
     }},
    {"text_of_another_buffer", FOREIGN, true,
     [] {
         Buffer buffer, other;
         other->level = 1;
         change(buffer, [&](const Message&, lib::XWriter& writer) { writer[other->name] = "x"; });
     }},
    {"list_of_another_buffer", FOREIGN, true,
     [] {
         Buffer buffer, other;
         other->level = 1;
         change(buffer, [&](const Message&, lib::XWriter& writer) { writer[other->steps].push_back(std::uint16_t{1}); });
     }},
    {"receiver_writes_a_number", WRITTEN, false, [] { follow([](Buffer& copy) { copy->level = 0; }); }},
    {"receiver_writes_a_text", WRITTEN, false, [] { follow([](Buffer& copy) { copy[copy->name] = "x"; }); }},
};

}  // namespace

int main(int argc, char** argv) {
    test::gRun = [](const char* name) {
        for (const Mistake& each : MISTAKES) {
            if (each.name == std::string_view(name)) {
                each.run();
            }
        }
        std::fprintf(stderr, "%s\n", test::AFTER);
        return 0;
    };
    if (argc > 1) {
        return test::gRun(argv[1]);
    }
    test::expect_no_mistake(argv[0]);
    follow([](Buffer& copy) {   // reading is none
        EXPECT(copy->level == 2 && copy[copy->name].size() > 20);
        EXPECT(copy.borrow());
    });
    for (const Mistake& each : MISTAKES) {
        test::gWhere = each.name;
        if (each.always || XBUFFER_DEBUG != 0) {
            const auto [text, ended_well] = test::start(argv[0], each.name);
            EXPECT_THAT(!ended_well && text.find(each.says) != std::string::npos, text);
            EXPECT_THAT(text.find(test::AFTER) == std::string::npos, text);
        }
    }
    return test::finish("test_change_mistakes");
}
