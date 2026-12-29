// What a debug build finds in addition: fields of another message, records that were moved by hand, and references that a change
// has ended. With AddressSanitizer the last ones in the line that uses them. The program starts itself once for each mistake.
//
//   test_debug [CASE]
#include "cases.hpp"
#include "random_change.hpp"
#include "verify.hpp"

#include <xbuffer/debug.hpp>
#include <xbuffer/message.hpp>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace image = lib::image;
using lib::XErrc;
using test::LARGE_LIMIT;
using Message = game::Unit<game::Lib>;
using Item = game::Item<game::Lib>;
using Buffer = lib::XBuffer<Message>;

constexpr const char* LONG = "a text that is longer than the record";

template <class T>
void use(const T& value) {
    [[maybe_unused]] static volatile T sink;
    sink = value;
}
void put(std::uint32_t& to, std::uint32_t value) { *const_cast<volatile std::uint32_t*>(&to) = value; }

void fill(Buffer& b) {
    b[b->name] = LONG;
    b[b->steps].resize(100);
    for (std::uint32_t i = 0; i != 3; ++i) {
        Item& item = b[b->items].emplace_back();
        b[item.name] = LONG;
        b[b[b->bag][i].name] = LONG;
    }
}

struct Mistake {
    const char* name;
    const char* says;
    void (*run)(Buffer& a, Buffer& b);   // two messages with the same content
};

// The library itself finds these, with AddressSanitizer or without.
constexpr const char* BY_HAND = "moved by hand";
constexpr const char* OTHER = "a field of another message";
const Mistake MISTAKES[] = {
    {"text_of_another_message", OTHER, [](Buffer& a, Buffer& b) { a[b->name] = "x"; }},
    {"constant_text_of_another_message", OTHER, [](Buffer& a, Buffer& b) { use(std::as_const(a)[std::as_const(b)->name].size()); }},
    {"list_of_another_message", OTHER, [](Buffer& a, Buffer& b) { a[b->steps].push_back(1); }},
    {"map_of_another_message", OTHER, [](Buffer& a, Buffer& b) { a[b->bag][7].id = 1; }},
    {"optional_of_another_message", OTHER, [](Buffer& a, Buffer& b) { a[b->title] = "x"; }},
    {"copy_to_another_message", OTHER, [](Buffer& a, Buffer& b) { a.copy(b->name, b, b->name); }},
    {"copy_from_another_message", OTHER, [](Buffer& a, Buffer& b) { a.copy(a->name, a, b->name); }},
    {"field_of_a_view_as_that_of_a_buffer", OTHER,
     [](Buffer& a, Buffer& b) {
         const auto view = test::Trusted(LARGE_LIMIT).view<Message>(b.borrow());
         use(std::as_const(a)[view->name].size());
     }},
    {"record_moved_by_hand", BY_HAND,
     [](Buffer& a, Buffer& b) {
         a[a->items].clear();
         a[a->items].emplace_back() = std::move(b[b->items][1]);
         use(a[a[a->items][0].name].size());
     }},
    {"record_moved_by_hand_and_sent", BY_HAND,
     [](Buffer& a, Buffer& b) {
         a[a->items].clear();
         a[a->items].emplace_back() = std::move(b[b->items][1]);
         (void)a.borrow();
     }},
    {"record_moved_by_hand_and_erased", BY_HAND,
     [](Buffer& a, Buffer& b) {
         a[a->rows].resize(1);
         b[b->rows].resize(1);
         b[b[b->rows][0]].resize(1000);
         a[a->steps].resize(5000);   // its block lies where that one is in the other message
         a[a->rows][0] = std::move(b[b->rows][0]);
         a[a->rows].clear();
     }},
    {"record_copied_by_hand", "the same block",
     [](Buffer& a, Buffer&) {
         std::memcpy(static_cast<void*>(&a[a->items][0].name), &a[a->items][1].name, sizeof(lib::XString));
         (void)a.borrow();
     }},
    {"record_copied_by_hand_and_erased", "twice",
     [](Buffer& a, Buffer&) {
         std::memcpy(static_cast<void*>(&a[a->items][0].name), &a[a->items][1].name, sizeof(lib::XString));
         a[a->items].clear();
     }},
    {"index_behind_the_end", "an index", [](Buffer& a, Buffer&) { use(a[a->steps][100]); }},
    {"front_of_an_empty_list", "an index", [](Buffer& a, Buffer&) { use(a[a->rows].size() + a[a[a->rows].front()].size()); }},
    {"pop_back_of_an_empty_list", "pop_back()", [](Buffer& a, Buffer&) { a[a->rows].pop_back(); }},
    {"position_in_another_list", "a position", [](Buffer& a, Buffer& b) { a[a->steps].erase(b[b->steps].begin()); }},
    {"position_in_another_map", "a position", [](Buffer& a, Buffer& b) { a[a->bag].erase(b[b->bag].begin()); }},
    {"value_of_an_empty_optional", "XOptional", [](Buffer& a, Buffer&) { use(a->place->x); }},
    {"record_taken_out_goes_in_after_tidy", "taken out",
     [](Buffer& a, Buffer&) {
         auto taken = a[a->items].extract(a[a->items].begin());
         (void)a.tidy();
         a[a->items].push_back(std::move(taken));
     }},
    {"load_of_bytes_in_the_buffer", "load()",
     [](Buffer& a, Buffer&) { (void)test::Trusted(LARGE_LIMIT).load(a, a.borrow()); }},
};

// These use a reference that has ended: with AddressSanitizer it says so in that line. Without it the library finds what was
// written, at the latest when the memory is given back.
constexpr const char* WRITTEN = "written through a reference that had ended";
const Mistake STALE[] = {
    {"write_after_growth", WRITTEN,
     [](Buffer& a, Buffer&) {
         Item& first = a[a->items][0];
         a[a->items].resize(100);
         put(first.id, 5);
         (void)a.borrow();
     }},
    {"write_into_an_erased_list", WRITTEN,
     [](Buffer& a, Buffer&) {
         auto& marks = a[a->items][0].marks;
         a[marks].resize(5);
         std::uint32_t& mark = a[marks][2];
         a[a->items].erase(a[a->items].begin());
         put(mark, 5);
         (void)a.tidy();
     }},
    {"write_after_borrow", WRITTEN,
     [](Buffer& a, Buffer&) {
         Message& unit = *a;
         (void)a.borrow();
         put(unit.level, 5);
     }},
    {"write_after_the_buffer_was_moved", WRITTEN,
     [](Buffer& a, Buffer&) {
         Message& unit = *a;
         const Buffer moved = std::move(a);
         put(unit.level, 5);
     }},
    {"write_after_load", WRITTEN,
     [](Buffer& a, Buffer& b) {
         Message& unit = *a;
         (void)test::Trusted(LARGE_LIMIT).load(a, b.borrow());
         put(unit.level, 5);
     }},
    {"write_after_clear", WRITTEN,
     [](Buffer& a, Buffer&) {
         Message& unit = *a;
         (void)a.clear();
         put(unit.level, 5);
     }},
    {"write_after_commit", WRITTEN,
     [](Buffer& a, Buffer& b) {
         const lib::XBytes wire = b.borrow();
         auto incoming = test::Trusted(LARGE_LIMIT).prepare(a, wire.size());
         std::byte* const memory = incoming.data();
         std::memcpy(memory, wire.data(), wire.size());
         (void)incoming.commit(a);
         put(*reinterpret_cast<std::uint32_t*>(memory + 40), 5);
     }},
    {"field_of_an_element_after_growth", "a reference that has ended",
     [](Buffer& a, Buffer&) {
         Item& first = a[a->items][0];
         a[a->items].resize(100);
         a[first.name] = "x";
     }},
    {"field_after_borrow", "a reference that has ended",
     [](Buffer& a, Buffer&) {
         Item& first = a[a->items][0];
         (void)a.borrow();
         a[first.name] = "x";
     }},
};

// AddressSanitizer alone finds who only reads.
const Mistake READS[] = {
    {"element_after_growth", "",
     [](Buffer& a, Buffer&) {
         const std::uint16_t& first = a[a->steps][0];
         a[a->steps].resize(1000);
         use(first);
     }},
    {"text_after_assignment", "",
     [](Buffer& a, Buffer&) {
         const std::string_view name = a[a->name];
         a[a->name] = std::string(100, 'x');
         use(name[20]);
     }},
    {"text_of_an_erased_element", "",
     [](Buffer& a, Buffer&) {
         const std::string_view name = a[a[a->items][0].name];
         a[a->items].erase(a[a->items].begin());
         use(name[20]);
     }},
    {"value_after_growth", "",
     [](Buffer& a, Buffer&) {
         Item& item = a[a->bag][1];
         a[a->bag].reserve(100);
         use(item.id);
     }},
    {"wire_after_the_next_one", "",
     [](Buffer& a, Buffer&) {
         const lib::XBytes wire = a.borrow();
         (void)a.borrow();
         use(wire.data()[40]);
     }},
};

const test::Case HINTS[] = {
    {"much_that_is_not_in_use",
     [] {
         Buffer buffer;
         buffer[buffer->steps].resize(100'000);
         buffer[buffer->steps].assign(std::vector<std::uint16_t>(3));
         buffer[buffer->steps].reserve(200'000);
         std::string out;
         (void)buffer.pack(out);
         (void)buffer.pack(out);
     }},
};

template <std::size_t N>
void run(const Mistake (&mistakes)[N], const char* name) {
    for (const Mistake& mistake : mistakes) {
        if (std::strcmp(mistake.name, name) == 0) {
            Buffer a, b;
            fill(a);
            fill(b);
            mistake.run(a, b);
        }
    }
}

// References that did not end: nothing is reported.
void uses_that_are_right() {
    Buffer a, b;
    fill(a);
    fill(b);
    // A list grows elsewhere, and the memory gets another piece.
    Item& item = a[a->items][0];
    a[a->steps].resize(50'000);
    a[item.name] = "still here";
    EXPECT(a[item.name] == "still here");
    // A record goes away for a while and comes back into its own message, also after its list has moved.
    Item aside = std::move(a[a->items][1]);
    a[a->items].resize(50);
    EXPECT(a[aside.name] == LONG);
    a[a->items][7] = std::move(aside);
    EXPECT(a[a[a->items][7].name] == LONG);
    // Values that stay where they are.
    Item& value = a[a->bag][1];
    a[a->bag].erase(0u);
    a[value.name] = "stays";
    // Constant messages, one without memory.
    const Buffer empty;
    EXPECT(empty[empty->name].empty() && empty[empty->items].empty());
    EXPECT(std::as_const(a)[value.name] == "stays");
    std::swap(a, b);
    a = std::move(b);
    EXPECT(a[a[a->bag][1].name] == "stays");
    a.copy(a->items, b, b->items);
    EXPECT(a[a->items].empty());
    EXPECT(a.borrow() && b.borrow() && a.tidy());
    lib::XIncoming<Message> incoming = test::Trusted(LARGE_LIMIT).prepare(b, a.size_bytes());
    std::byte* const memory = incoming.data();
    lib::XIncoming<Message> later = std::move(incoming);
    EXPECT(later.data() == memory);   // so that somebody can go on receiving into it
    const lib::XBytes wire = a.borrow();
    std::memcpy(memory, wire.data(), wire.size());
    EXPECT(later.commit(b));
    EXPECT(b[b[b->bag][1].name] == "stays");
}

void images_are_sound(std::uint64_t seed) {
    test::Random random(seed);
    Buffer buffer(LARGE_LIMIT);
    for (int round = 0; round != 2000; ++round) {
        test::gWhere = "round " + std::to_string(round);
        for (std::size_t n = random() % 4 + 1; n != 0; --n) {
            test::change(buffer, *buffer, random);
        }
        const lib::XBytes wire = buffer.borrow();
        EXPECT(image::is_sound(wire, image::MessageLayout<Message>::TABLE));
        EXPECT(test::Trusted(LARGE_LIMIT).view<Message>(wire));
    }
}

// An image from a trusted link is damaged in one place.
struct Damage {
    const char* name;
    void (*make)(Message& unit, std::byte* message);
    bool is_wrong = true;
};
image::Handle& handle(auto& container) { return image::handle_of(container); }
template <class T>
T* content(std::byte* message, auto& container) {
    return reinterpret_cast<T*>(message + handle(container).content());
}
image::Room& room(std::byte* message, auto& container) { return content<image::Room>(message, container)[-1]; }

const Damage DAMAGES[] = {
    {"nothing", [](Message&, std::byte*) {}, false},
    {"a flag that is 2", [](Message& unit, std::byte*) { std::memset(&unit.alive, 2, 1); }},
    {"a text that is longer than its block", [](Message& unit, std::byte*) { handle(unit.name).size = 100'000; }},
    {"a short text with bytes behind it", [](Message& unit, std::byte*) { std::memset(reinterpret_cast<char*>(&unit.title) + 7, 1, 1); }},
    {"a list with more elements than its block", [](Message& unit, std::byte*) { handle(unit.steps).size = 100'000; }},
    {"an empty list with a size", [](Message& unit, std::byte*) { handle(unit.rows).size = 1; }},
    {"a block behind the message", [](Message& unit, std::byte*) { handle(unit.steps).at += 1u << 30; }},
    {"a block in the header", [](Message& unit, std::byte*) { handle(unit.steps).at = 8; }},
    {"a block at a wrong place", [](Message& unit, std::byte*) { handle(unit.lines).at += 4; }},
    {"a block with too much room", [](Message& unit, std::byte* message) { room(message, unit.lines).capacity = 1u << 20; }},
    {"a list below a list",
     [](Message& unit, std::byte* message) { handle(content<lib::XString>(message, unit.lines)[0]).at += 1u << 30; }},
    {"numbers as keys in disorder", [](Message& unit, std::byte* message) { content<std::int16_t>(message, unit.counts)[0] = 3; }},
    {"texts as keys in disorder",
     [](Message& unit, std::byte* message) {
         std::swap(content<image::Handle>(message, unit.notes)[0], content<image::Handle>(message, unit.notes)[1]);
     }},
    {"a value behind the last one",
     [](Message& unit, std::byte* message) {
         const std::uint32_t capacity = room(message, unit.bag).capacity;
         *reinterpret_cast<std::uint32_t*>(content<std::byte>(message, unit.bag) + image::round_up(capacity * 4)) = capacity * sizeof(Item);
     }},
};
void damage_is_found() {
    Buffer buffer;
    fill(buffer);
    buffer[buffer->title] = "short";
    buffer->alive = true;
    buffer[buffer->items].clear();
    buffer.copy(buffer->steps, buffer, buffer->steps);
    buffer[buffer->steps].resize(0);
    buffer[buffer->steps].push_back(1);
    buffer[buffer->counts][1] = 1;
    buffer[buffer->counts][2] = 2;
    buffer[buffer->notes]["a"] = 1;
    buffer[buffer->notes]["b"] = 2;
    buffer[buffer->lines].emplace_back(LONG);
    buffer[buffer->bag][20].id = 1;
    buffer[buffer->bag][10].id = 1;   // from now on the values have places
    const std::string_view wire = test::text_of(buffer.borrow());
    for (const Damage& damage : DAMAGES) {
        test::gWhere = damage.name;
        const test::Aligned copy(wire);
        std::byte* const bytes = const_cast<std::byte*>(copy.bytes().data());
        damage.make(*image::object_at<Message>(bytes + sizeof(image::Header)), bytes);
        const XErrc expected = damage.is_wrong ? XErrc::damaged : XErrc::ok;
        Buffer loaded;
        EXPECT(test::Trusted(LARGE_LIMIT).load(loaded, copy.bytes()).code() == expected);
        EXPECT(test::Trusted(LARGE_LIMIT).view<Message>(copy.bytes()).status().code() == expected);
    }
}

template <std::size_t N>
void expect_found(const char* program, const Mistake (&mistakes)[N], bool by_the_library) {
    for (const Mistake& mistake : mistakes) {
        test::gWhere = mistake.name;
        const auto [text, ended_well] = test::start(program, mistake.name);
        EXPECT_THAT(!ended_well && text.find(test::AFTER) == std::string::npos, text);
        if (by_the_library) {
            EXPECT_THAT(text.find("XBuffer: ") == 0 && text.find(mistake.says) != std::string::npos, text);
        } else {   // the line at the top is the one with the mistake, or the call in it
            EXPECT_THAT(text.find("ERROR: AddressSanitizer") != std::string::npos, text);
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    test::gRun = [](const char* name) {
        run(MISTAKES, name);
        run(STALE, name);
        run(READS, name);
        return test::run_case(HINTS, name);
    };
    if (argc > 1) {
        return test::gRun(argv[1]);
    }
    test::expect_no_mistake(argv[0]);
    uses_that_are_right();
    images_are_sound(1);
    damage_is_found();
    expect_found(argv[0], MISTAKES, true);
    expect_found(argv[0], STALE, XBUFFER_POISON == 0);
#if XBUFFER_POISON
    expect_found(argv[0], READS, false);
#endif
    for (const test::Case& each : HINTS) {
        test::gWhere = each.name;
        const auto [text, ended_well] = test::start(argv[0], each.name);
        const std::size_t hint = text.find("(said once)");
        EXPECT_THAT(ended_well && hint != std::string::npos && text.find("(said once)", hint + 1) == std::string::npos, text);
    }
    return test::finish("test_debug");
}
