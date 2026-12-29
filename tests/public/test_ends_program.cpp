// What ends the program: docs/API.md says so where it does. Each case runs in a process of its own, and the test looks
// at what it wrote to stderr: one line of the library, and nothing of what comes after the mistake.
//
//   test_ends_program [CASE]
#include "cases.hpp"
#include "heap.hpp"
#include "verify.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>

namespace {

using Message = game::Unit<game::Lib>;
using Buffer = lib::XBuffer<Message>;

bool asked_and_gives_up(std::size_t) {
    std::fputs("the handler was asked\n", stderr);
    return false;
}

using test::Case;

// The library must not read it, for only the first bytes are there.
std::string_view text_of_size(std::size_t size) {
    static const std::string TEXT(100, 't');
    return {TEXT.data(), size};
}
constexpr std::size_t GIB = std::size_t{1} << 30;

const Case CASES[] = {
    // More than the format can hold. The handler could not help and is not asked.
    {"block_over_2_gib",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         buffer[buffer->steps].reserve(GIB + GIB / 2);
     }},
    {"count_over_32_bits",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         buffer[buffer->steps].resize(~std::size_t{0} / 2 + 2);
     }},
    {"records_over_32_bits",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         buffer[buffer->items].resize(2 * GIB);
     }},
    {"entries_over_32_bits",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         buffer[buffer->counts].reserve(std::size_t{1} << 28);
     }},
    {"blocks_over_2_gib",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         buffer[buffer->rows].resize(5);
         for (auto& row : buffer[buffer->rows]) {
             buffer[row].reserve(std::size_t{896} << 20);
         }
     }},
    {"text_over_2_gib",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         buffer[buffer->name] = text_of_size(2 * GIB);
     }},
    {"longer_text_over_32_bits",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         buffer[buffer->name] = "a text that is longer than its handle";
         buffer[buffer->name].append(text_of_size(4 * GIB - 30));
     }},
#if SIZE_MAX > 0xffff'ffff   // a 32-bit program has no such sizes
    {"text_over_32_bits",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         buffer[buffer->name] = text_of_size(4 * GIB + 3);
     }},
    {"key_over_32_bits",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         buffer[buffer->notes][text_of_size(4 * GIB + 3)] = 1;
     }},
    {"element_over_32_bits",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         buffer[buffer->lines].emplace_back(text_of_size(4 * GIB + 3));
     }},
#endif
#if TEST_HEAP
    {"no_memory",
     [] {
         Buffer buffer;
         buffer->level = 1;
         test::gNoMemory = true;
         buffer[buffer->steps].resize(100000);
     }},
    {"no_memory_with_handler",
     [] {
         lib::set_memory_handler(&asked_and_gives_up);
         Buffer buffer;
         buffer->level = 1;
         test::gNoMemory = true;
         buffer[buffer->steps].resize(100000);
     },
     true},
    {"no_memory_for_an_empty_buffer",
     [] {
         test::gNoMemory = true;
         Buffer first, second;
         first->level = 1;   // in the memory that the library has from the start
         second->level = 1;
     }},
#endif
    // A record that was taken out goes back in time, and once.
    {"taken_before_borrow",
     [] {
         Buffer buffer;
         buffer[buffer->items].resize(3);
         auto taken = buffer[buffer->items].extract(buffer[buffer->items].begin());
         (void)buffer.borrow();
         buffer[buffer->items].push_back(std::move(taken));
     }},
    {"taken_before_clear_into_another",
     [] {
         Buffer buffer, other;
         buffer[buffer->items].resize(3);
         auto taken = buffer[buffer->items].extract(buffer[buffer->items].begin());
         (void)buffer.clear();
         other[other->items].push_back(std::move(taken));
     }},
    {"taken_before_a_move",
     [] {
         Buffer buffer;
         buffer[buffer->items].resize(3);
         auto taken = buffer[buffer->items].extract(buffer[buffer->items].begin());
         Buffer other = std::move(buffer);
         other[other->items].push_back(std::move(taken));
     }},
    {"taken_twice",
     [] {
         Buffer buffer;
         buffer[buffer->items].resize(3);
         auto taken = buffer[buffer->items].extract(buffer[buffer->items].begin());
         buffer[buffer->items].push_back(std::move(taken));
         buffer[buffer->items].push_back(std::move(taken));
     }},
    // A place that this message does not have.
    {"field_of_a_larger_message",
     [] {
         Buffer large, small;
         large[large->steps].resize(100000);
         large[large->name] = "a text behind all of that";
         small->level = 1;
         (void)std::string(small[large->name]);
     }},
    {"record_moved_by_hand",
     [] {
         Buffer large, small;
         large[large->steps].resize(100000);
         large[large[large->items].emplace_back().name] = "a text behind all of that";
         small[small->items].emplace_back();
         small[small->items][0] = std::move(large[large->items][0]);
         (void)std::string(small[small[small->items][0].name]);
     }},
#if XBUFFER_DEBUG
    {"load_from_itself",
     [] {
         Buffer buffer;
         buffer->level = 1;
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
        const std::size_t line = text.find("XBuffer: ");
        EXPECT_THAT(!ended_well && line != std::string::npos, text);
        EXPECT_THAT(text.find(test::AFTER) == std::string::npos, text);
        EXPECT((text.find("the handler was asked") != std::string::npos) == each.asks_handler);
        // One line that says more than that it happened.
        EXPECT_THAT(line == std::string::npos || text.find('\n', line) > line + 25, text);
    }
    return test::finish("test_ends_program");
}
