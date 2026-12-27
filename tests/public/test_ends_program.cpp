// What ends the program: docs/rewrite/API.md says so where it does. Each case runs in a process of its own, and the test looks
// at what it wrote to stderr: one line of the library, and nothing of what comes after the mistake.
//
//   test_ends_program [CASE]
#include "cases.hpp"
#include "heap.hpp"
#include "verify.hpp"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace {

using Message = game::Unit<game::Lib>;
using Marked = game::Unit<game::Marked>;
using Buffer = lib::XBuffer<Message>;

bool asked_and_gives_up(std::size_t) {
    std::fputs("the handler was asked\n", stderr);
    return false;
}

using test::Case;

const Case CASES[] = {
    // A buffer that goes away inside its own edit().
    {"destroyed",
     [] {
         auto buffer = std::make_unique<Buffer>();
         (void)buffer->edit([&](Message& unit) {
             unit.level = 1;
             buffer.reset();
         });
     }},
    {"replaced",
     [] {
         Buffer buffer;
         (void)buffer.edit([&](Message&) { buffer = Buffer(); });
     }},
#if TEST_WITH_TRANSACT
    {"destroyed_in_transact",
     [] {
         auto buffer = std::make_unique<Buffer>();
         (void)transact(*buffer, [&](const Message&, lib::XWriter&) {
             buffer.reset();
             return true;
         });
     }},
    {"replaced_in_transact",
     [] {
         Buffer buffer;
         (void)transact(buffer, [&](const Message&, lib::XWriter&) {
             buffer = Buffer();
             return false;
         });
     }},
    // A value of another buffer, or of none.
    {"write_of_another_buffer",
     [] {
         Buffer buffer, other;
         (void)other.edit([&](Message& unit) {
             (void)transact(buffer, [&](const Message&, lib::XWriter& writer) {
                 writer.write(unit.level) = 1;
                 return true;
             });
         });
     }},
    {"append_to_another_buffer",
     [] {
         Buffer buffer, other;
         (void)other.edit([&](Message& unit) {
             (void)transact(buffer, [&](const Message&, lib::XWriter& writer) {
                 writer.append(unit.items).id = 1;
                 return true;
             });
         });
     }},
    {"write_of_a_local",
     [] {
         Buffer buffer;
         (void)transact(buffer, [&](const Message&, lib::XWriter& writer) {
             const int local = 1;
             writer.write(local) = 2;
             return true;
         });
     }},
#endif
    // Containers that are in no buffer, however short their content is.
    {"text_outside", [] { Message().name = "short"; }},
    {"long_text_outside", [] { Message().name = "a text that is longer than the record"; }},
    {"append_text_outside", [] { Message().name.append("a"); }},
    {"push_back_outside", [] { Message().steps.push_back(1); }},
    {"emplace_back_outside", [] { Message().items.emplace_back().id = 1; }},
    {"resize_outside", [] { Message().steps.resize(3); }},
    {"reserve_outside", [] { Message().steps.reserve(3); }},
    {"key_outside", [] { Message().bag[4].id = 1; }},
    {"text_key_outside", [] { Message().notes["key"] = 1; }},
    {"text_in_optional_outside", [] { Message().title.emplace() = "text"; }},
    {"marked_outside", [] { Marked().name = "short"; }},
    {"after_edit",
     [] {
         Buffer buffer;
         Message* kept = nullptr;
         (void)buffer.edit([&](Message& unit) { kept = &unit; });
         kept->steps.push_back(1);
     }},
    {"in_another_edit",
     [] {
         Buffer buffer, other;
         Message* kept = nullptr;
         (void)buffer.edit([&](Message& unit) { kept = &unit; });
         (void)other.edit([&](Message&) { kept->name = "a text that is longer than the record"; });
     }},
    // More than the format can hold. The handler could not help and is not asked.
    {"block_over_2_gib",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         (void)buffer.edit([](Message& unit) { unit.steps.reserve(0x60000000); });
     }},
    {"count_over_32_bits",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         (void)buffer.edit([](Message& unit) { unit.steps.resize(~std::size_t{0} / 2 + 2); });
     }},
    {"records_over_32_bits",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         (void)buffer.edit([](Message& unit) { unit.items.resize(std::size_t{1} << 31); });
     }},
    {"entries_over_32_bits",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         (void)buffer.edit([](Message& unit) { unit.counts.reserve(std::size_t{1} << 28); });
     }},
    {"blocks_over_2_gib",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         (void)buffer.edit([](Message& unit) {
             unit.rows.resize(5);
             for (auto& row : unit.rows) {
                 row.reserve(std::size_t{896} << 20);
             }
         });
     }},
#if TEST_HEAP
    {"no_memory",
     [] {
         Buffer buffer;
         (void)buffer.edit([](Message& unit) {
             test::gNoMemory = true;
             unit.steps.resize(100000);
         });
     }},
    {"no_memory_with_handler",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         (void)buffer.edit([](Message& unit) {
             test::gNoMemory = true;
             unit.steps.resize(100000);
         });
     },
     true},
#endif
#if XBUFFER_DEBUG
    // Only debug builds look for these.
    {"edit_inside_read",
     [] {
         Buffer buffer;
         (void)buffer.edit([](Message& unit) { unit.level = 1; });
         buffer.read([&](const Message& unit) {
             (void)buffer.edit([](Message& same) { same.level = 2; });
             return unit.level;
         });
     }},
    {"load_from_itself",
     [] {
         Buffer buffer;
         (void)buffer.edit([](Message& unit) { unit.level = 1; });
         const lib::XWire wire = buffer.borrow();
         (void)lib::XReceiver<lib::XLink::trusted>(10000).load(buffer, wire);
     }},
#endif
};

}  // namespace

int main(int argc, char** argv) {
    test::gRun = [](const char* name) { return test::run_case(CASES, name); };
    if (argc > 1) {
        return test::gRun(argv[1]);
    }
    test::expect_no_mistake(argv[0]);
    for (const Case& each : CASES) {
        test::gWhere = each.name;
        const auto [text, ended_well] = test::start(argv[0], each.name);
#if XBUFFER_POISON
        // AddressSanitizer sees the reference that was kept before the library sees where the container is.
        if ((each.name == std::string("after_edit") || each.name == std::string("in_another_edit")) && !ended_well &&
            text.find("ERROR: AddressSanitizer: heap-use-after-free") != std::string::npos) {
            continue;
        }
#endif
        const std::size_t line = text.find("XBuffer: ");
        EXPECT_THAT(!ended_well && line != std::string::npos, text);
        EXPECT_THAT(text.find(test::AFTER) == std::string::npos, text);
        EXPECT((text.find("the handler was asked") != std::string::npos) == each.asks_handler);
        // One line that says more than that it happened.
        EXPECT_THAT(line == std::string::npos || text.find('\n', line) > line + 25, text);
    }
    return test::finish("test_ends_program");
}
