// What a build with XBUFFER_DEBUG finds in addition, and with AddressSanitizer: references that a change has ended. The program
// starts itself once for each mistake.
//
//   test_debug [CASE]
#include "cases.hpp"
#include "random_change.hpp"
#include "verify.hpp"

#include <xbuffer/image.hpp>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

struct Padded {
    std::uint8_t small;
    std::uint32_t large;
};
XBUFFER_RECORD(Padded, small, large)
XBUFFER_MESSAGE(Padded, "test.Padded")

namespace {

namespace image = lib::image;
using lib::XErrc;
using test::Case;
using Message = game::Unit<game::Lib>;
using Buffer = lib::XBuffer<Message>;

constexpr const char* LONG = "a text that is longer than the record";

template <class T>
void use(const T& value) {
    [[maybe_unused]] static volatile T sink;
    sink = value;
}

// The library itself finds these.
const Case ENDS_PROGRAM[] = {
    {"scopes_in_disorder",
     [] {
         Buffer first, second;
         image::Scope outer, inner;
         (void)image::begin(outer, image::buffer_of(first));
         (void)image::begin(inner, image::buffer_of(second));
         (void)image::end(outer);
     }},
#if TEST_WITH_TRANSACT
    {"keys_in_disorder_after_transact",
     [] {
         Buffer buffer;
         (void)buffer.edit([](Message& unit) { unit.counts[1] = unit.counts[2] = 5; });
         (void)transact(buffer, [](const Message& unit, lib::XWriter& writer) {
             writer.write(unit.counts.begin()->first) = 3;
             return true;
         });
     }},
#endif
};

// And AddressSanitizer these, in the line that uses the reference.
const Case STALE[] = {
    {"element_after_growth",
     [] {
         Buffer buffer;
         (void)buffer.edit([](Message& unit) {
             std::uint16_t& first = unit.steps.emplace_back();
             unit.lines.emplace_back() = LONG;
             unit.steps.resize(100);
             use(first);
         });
     }},
    {"text_after_assignment",
     [] {
         Buffer buffer;
         (void)buffer.edit([](Message& unit) {
             unit.name = LONG;
             const std::string_view name = unit.name;
             unit.name = "";
             use(name[20]);
         });
     }},
    {"text_of_an_erased_element",
     [] {
         Buffer buffer;
         (void)buffer.edit([](Message& unit) {
             unit.lines.emplace_back() = LONG;
             unit.lines.emplace_back() = LONG;
             const std::string_view line = unit.lines[0];
             unit.lines.erase(unit.lines.begin());
             use(line[20]);
         });
     }},
    {"entry_after_insert",
     [] {
         Buffer buffer;
         (void)buffer.edit([](Message& unit) {
             unit.counts.reserve(8);
             std::int64_t& count = unit.counts[7];
             unit.counts[3] = 1;
             use(count);
         });
     }},
#if TEST_WITH_TRANSACT
    {"new_element_after_growth_in_transact",
     [] {
         Buffer buffer;
         (void)transact(buffer, [](const Message& unit, lib::XWriter& writer) {
             std::uint16_t& first = writer.append(unit.steps);
             writer.append(unit.lines) = LONG;
             writer.write(unit.steps).resize(100);
             use(first);
             return true;
         });
     }},
    {"reference_after_transact",
     [] {
         Buffer buffer;
         const Message* kept = nullptr;
         (void)transact(buffer, [&](const Message& unit, lib::XWriter&) {
             kept = &unit;
             return true;
         });
         use(kept->level);
     }},
#endif
    {"reference_after_edit",
     [] {
         Buffer buffer;
         const Message* kept = nullptr;
         (void)buffer.edit([&](Message& unit) { kept = &unit; });
         use(kept->level);
     }},
    {"reference_in_the_next_edit",
     [] {
         Buffer buffer;
         const Message* kept = nullptr;
         (void)buffer.edit([&](Message& unit) { kept = &unit; });
         (void)buffer.edit([&](Message& unit) { unit.level = kept->level + 1; });
     }},
    {"wire_after_edit",
     [] {
         Buffer buffer;
         (void)buffer.edit([](Message& unit) { unit.level = 1; });
         const lib::XBytes wire = buffer.borrow();
         (void)buffer.edit([](Message& unit) { unit.level = 2; });
         use(wire.data()[40]);
     }},
};

// These only say something, once.
const Case HINTS[] = {
    {"count_from_outside",
     [] {
         Buffer buffer(1000);
         for (int i = 0; i != 2; ++i) {
             (void)buffer.edit([](Message& unit) { unit.steps.resize(100'000); });
             (void)buffer.clear();
         }
     }},
    {"padding",
     [] {
         lib::XBuffer<Padded> buffer(1000);
         std::string out;
         (void)buffer.pack(out);
         (void)buffer.pack(out);
     }},
#if TEST_WITH_TRANSACT
    {"much_named_at_once",
     [] {
         Buffer buffer(test::LARGE_LIMIT);
         (void)buffer.edit([](Message& unit) { unit.steps.resize(10'000); });
         for (int i = 0; i != 2; ++i) {
             (void)transact(buffer, [](const Message& unit, lib::XWriter& writer) {
                 writer.write(unit).level += 1;
                 return true;
             });
         }
     }},
#endif
};

bool is_sound(const Buffer& buffer) {
    const image::Buffer& inside = image::buffer_of(buffer);
    return image::is_sound(image::bytes_of(inside), *inside.table);
}

void good_images_are_sound(std::uint64_t seed) {
    test::Random random(seed);
    Buffer buffer(test::LARGE_LIMIT);
    EXPECT(is_sound(buffer));
    for (int round = 0; round != 2000; ++round) {
        test::gWhere = "round " + std::to_string(round);
        EXPECT(buffer.edit([&](Message& unit) {
            for (std::size_t n = random() % 4 + 1; n != 0; --n) {
                test::change(unit, random);
            }
        }));
        EXPECT(is_sound(buffer));
        EXPECT(is_sound(buffer) && lib::XReceiver<lib::XLink::trusted>(test::LARGE_LIMIT).view<Message>(buffer.borrow()));
    }
}

void add_4_gib(image::Head& head) {
    head.set_word(head.word() + (std::uint64_t{1} << 32));
}

// An image from a trusted link is damaged in one place.
void damage_is_found() {
    Buffer buffer;
    EXPECT(buffer.edit([](Message& unit) {
        unit.name = LONG;
        unit.title.emplace() = "short";
        unit.alive = true;
        unit.steps.push_back(1);
        unit.counts[1] = 1;
        unit.counts[2] = 2;
        unit.notes["a"] = 1;
        unit.notes["b"] = 2;
        unit.lines.emplace_back() = LONG;
        unit.rows.resize(2);
        unit.lines.emplace_back() = std::string(300, 'l');
        unit.lines.pop_back();
        unit.level = 1;
    }));
    struct Damage {
        const char* name;
        void (*make)(Message& unit, image::Header& header, image::Head* (*head)(void*));
    };
    const Damage damages[] = {
        {"nothing", [](Message&, image::Header&, auto) {}},
        {"a flag that is 2", [](Message& unit, image::Header&, auto) { std::memset(&unit.alive, 2, 1); }},
        {"a text without its final zero",
         [](Message& unit, image::Header&, auto) { const_cast<char&>(unit.name.view().data()[unit.name.size()]) = 'x'; }},
        {"a text that is longer than its block",
         [](Message& unit, image::Header&, auto head) { head(&unit.name)->size = 1000; }},
        {"a short text with bytes behind it", [](Message& unit, image::Header&, auto head) { head(&*unit.title)->size = 0x01000000; }},
        {"a list with more elements than its block",
         [](Message& unit, image::Header&, auto head) { head(&unit.steps)->size = 100; }},
        {"an empty list with a size", [](Message& unit, image::Header&, auto head) { head(&unit.items)->size = 1; }},
        {"a block that is not in the message",
         [](Message& unit, image::Header&, auto head) { add_4_gib(*head(&unit.steps)); }},
        {"a block at a wrong place",
         [](Message& unit, image::Header&, auto head) { head(&unit.lines)->set_word(head(&unit.lines)->word() + 4); }},
        {"a list below a list", [](Message& unit, image::Header&, auto head) { add_4_gib(*head(&unit.lines[0])); }},
        {"numbers as keys in disorder",
         [](Message& unit, image::Header&, auto) { const_cast<std::int16_t&>(unit.counts.begin()->first) = 3; }},
        {"texts as keys in disorder",
         [](Message& unit, image::Header&, auto) { const_cast<char*>(unit.notes.begin()->first.view().data())[0] = 'c'; }},
        {"a wrong count of free bytes", [](Message&, image::Header& header, auto) { header.dead = header.dead + 8; }},
        {"free blocks that are not in the message", [](Message&, image::Header& header, auto) { header.free = header.used; }},
    };
    const std::string_view image = test::text_of(buffer.borrow());
    for (const Damage& damage : damages) {
        test::gWhere = damage.name;
        std::vector<std::uint64_t> words(image.size() / 8);
        std::memcpy(words.data(), image.data(), image.size());
        std::byte* const bytes = reinterpret_cast<std::byte*>(words.data());
        damage.make(*image::object_at<Message>(bytes + sizeof(image::Header)), *image::object_at<image::Header>(bytes),
                    [](void* container) { return static_cast<image::Head*>(container); });
        Buffer copy;
        const XErrc expected = damage.make == damages[0].make ? XErrc::ok : XErrc::damaged;
        const lib::XReceiver<lib::XLink::trusted> receiver(test::LARGE_LIMIT);
        EXPECT(receiver.load(copy, lib::XBytes(bytes, image.size())).code() == expected);
        EXPECT(receiver.view<Message>(lib::XBytes(bytes, image.size())).status().code() == expected);
    }
}

}  // namespace

int main(int argc, char** argv) {
    test::gRun = [](const char* name) {
        test::run_case(ENDS_PROGRAM, name, false);
        test::run_case(STALE, name, false);
        return test::run_case(HINTS, name);
    };
    if (argc > 1) {
        return test::gRun(argv[1]);
    }
    test::expect_no_mistake(argv[0]);
    good_images_are_sound(1);
    damage_is_found();
    for (const Case& each : ENDS_PROGRAM) {
        test::gWhere = each.name;
        const auto [text, ended_well] = test::start(argv[0], each.name);
        EXPECT_THAT(!ended_well && text.find("XBuffer: ") == 0 && text.find(test::AFTER) == std::string::npos, text);
    }
#if XBUFFER_POISON
    for (const Case& each : STALE) {
        test::gWhere = each.name;
        const auto [text, ended_well] = test::start(argv[0], each.name);
        EXPECT_THAT(!ended_well && text.find("ERROR: AddressSanitizer") != std::string::npos, text);
        // The line at the top is the one with the mistake, not one of the library.
        const std::size_t top = text.find("#0 ");
        EXPECT_THAT(top != std::string::npos && text.substr(top, text.find('\n', top) - top).find("include/xbuffer") == std::string::npos, text);
    }
#endif
    for (const Case& each : HINTS) {
        test::gWhere = each.name;
        const auto [text, ended_well] = test::start(argv[0], each.name);
        const std::size_t hint = text.find("(said once)");
        EXPECT_THAT(ended_well && hint != std::string::npos && text.find("(said once)", hint + 1) == std::string::npos, text);
    }
    return test::finish("test_debug");
}
