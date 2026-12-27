// What ends the program: docs/rewrite/API.md says so where it does. Each case runs in a process of its own, and the test looks
// at what it wrote to stderr: one line of the library, and nothing of what comes after the mistake.
//
//   test_ends_program [CASE]
#include "heap.hpp"
#include "verify.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#ifdef _MSC_VER
#include <crtdbg.h>
#endif
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

using Message = game::Unit<game::Lib>;
using Marked = game::Unit<game::Marked>;
using Buffer = lib::XBuffer<Message>;

bool asked_and_gives_up(std::size_t) {
    std::fputs("the handler was asked\n", stderr);
    return false;
}

struct Case {
    const char* name;
    void (*run)();
    bool asks_handler = false;
};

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

constexpr const char* AFTER = "the program goes on";

int run_case(const char* name) {
#ifdef _MSC_VER
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    for (const Case& each : CASES) {
        if (std::strcmp(each.name, name) == 0) {
            each.run();
        }
    }
    std::fprintf(stderr, "%s\n", AFTER);
    return 0;
}

// What the case wrote to stderr, and whether it ended well.
#ifdef _WIN32
std::pair<std::string, bool> start(const std::string& program, const char* name) {
    const std::string file = program + "." + name + ".txt";
    const std::string command = "\"\"" + program + "\" " + name + " 2> \"" + file + "\"\"";
    const bool well = std::system(command.c_str()) == 0;
    std::string text;
    {
        std::ifstream stream(file);
        text.assign(std::istreambuf_iterator<char>(stream), {});
    }
    std::remove(file.c_str());
    return {text, well};
}
#else
// Phones and emulators run a copy of the process, but they may not start a program again.
std::pair<std::string, bool> start(const std::string&, const char* name) {
    int ends[2];
    REQUIRE(pipe(ends) == 0);
    std::fflush(nullptr);
    const pid_t child = fork();
    if (child == 0) {
        dup2(ends[1], STDERR_FILENO);
        _exit(run_case(name));
    }
    close(ends[1]);
    std::string text;
    char part[256];
    for (ssize_t bytes; (bytes = read(ends[0], part, sizeof part)) > 0;) {
        text.append(part, static_cast<std::size_t>(bytes));
    }
    close(ends[0]);
    int status = 1;
    const bool well = child > 0 && waitpid(child, &status, 0) == child && status == 0;
    return {text, well};
}
#endif

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) {
        return run_case(argv[1]);
    }
    const auto [nothing, well] = start(argv[0], "none");
    EXPECT_THAT(well && nothing.find(AFTER) == 0, "a program without a mistake does not end well: " + nothing);
    for (const Case& each : CASES) {
        test::gWhere = each.name;
        const auto [text, ended_well] = start(argv[0], each.name);
        const std::size_t line = text.find("XBuffer: ");
        EXPECT_THAT(!ended_well && line != std::string::npos, text);
        EXPECT_THAT(text.find(AFTER) == std::string::npos, text);
        EXPECT((text.find("the handler was asked") != std::string::npos) == each.asks_handler);
        // One line that says more than that it happened.
        EXPECT_THAT(line == std::string::npos || text.find('\n', line) > line + 25, text);
    }
    return test::finish("test_ends_program");
}
