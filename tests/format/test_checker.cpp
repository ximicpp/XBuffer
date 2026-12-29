// The checker against the examples of docs/FINGERPRINT.md and docs/FORMAT.md, messages written by hand, and itself.
#include "any_image.hpp"
#include "frames.hpp"
#include "random_messages.hpp"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>

using namespace checker;

namespace {

int gFailures = 0;

void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what.c_str());
        ++gFailures;
    }
}

const std::map<std::string, std::string> EXAMPLES = {
    {"Scalars", "example.Scalars {a u8, b i16, c u32, d i64, e f32, f f64, g bool, h char}"},
    {"Signed", "example.Number {value i32}"},
    {"Unsigned", "example.Number {value u32}"},
    {"Enums", "example.Enums {color enum_u8, mode enum_i32}"},
    {"Padded", "example.Padded {a u8, b u32, c u8}"},
    {"Text", "example.Text {text string}"},
    {"Lists", "example.Lists {ids [u32], names [string], rows [[i16]]}"},
    {"Nested", "example.Nested {first {x f32, y f32}, id u32, second {x f32, y f32}}"},
    {"NestedRenamed", "example.Nested {first {x f32, y f32}, id u32, second {x f32, y f32}}"},
    {"OtherName", "example.OtherName {first {x f32, y f32}, id u32, second {x f32, y f32}}"},
    {"Maps", "example.Maps {counts <u32 i32>, places <string {x f32, y f32}>, colors <enum_u8 [u8]>}"},
    {"RecordKey", "example.RecordKey {tiles <{x i32, y i32, layer enum_u32} u64>}"},
    {"Optionals", "example.Optionals {level ?i32, place ?{x f32, y f32}, title ?string}"},
    {"Arrays", "example.Arrays {rgb 3*u16, matrix 2*2*f32, names 2*string}"},
    {"Spare1", "example.Spare {id u64, spare spare16}"},
    {"Spare2", "example.Spare {id u64, level i32, spare spare12} from {id u64, spare spare16}"},
    {"Spare3", "example.Spare {id u64, level i32, wins u16, losses u16, spare spare8} "
               "from {id u64, level i32, spare spare12} from {id u64, spare spare16}"},
    {"Rows1", "example.Rows {rows [{id u32, spare spare8}]}"},
    {"Rows2", "example.Rows {rows [{id u32, count u32, spare spare4} from {id u32, spare spare8}]}"},
    {"Unit", "game.Unit {id u64, pos {x f32, y f32}, heroes [{id u32, hp i32, name string, skills [u32]}], items <u32 i32>, "
             "march ?{target u64, arrives u32}, spare spare16}"},
};

void test_fingerprints() {
#define EXAMPLE(TYPE, SIZE, FINGERPRINT) \
    expect(fingerprint(parse(EXAMPLES.at(#TYPE))) == FINGERPRINT, "the fingerprint of " #TYPE); \
    expect(parse(EXAMPLES.at(#TYPE)).root->size == SIZE, "the size of " #TYPE);
#include "fingerprints.inc"
#undef EXAMPLE
}

std::string bytes_of(std::string_view hex) {
    std::string out;
    for (std::size_t i = 0; i != hex.size();) {
        if (hex[i] == ' ') {
            ++i;
        } else {
            out.push_back(static_cast<char>(std::stoi(std::string(hex.substr(i, 2)), nullptr, 16)));
            i += 2;
        }
    }
    return out;
}

// The examples of docs/FORMAT.md, as they stand there.
const Message UNIT = parse("example.Unit {id u32, name string, path [u16], notes <u8 string>, target ?u32}");
const Value UNIT_CONTENT =
    parts({number(7, 4), text("Ada"), parts({number(1, 2), number(2, 2), number(768, 2)}),
           parts({parts({number(1, 1), text("short")}), parts({number(2, 1), text("a note that is long")})}),
           parts({number(9, 4)})});
const std::string UNIT_MESSAGE = bytes_of(
    "58 4f 01 01  80 00 00 00  fd 60 45 5c 8e 5e d7 a6 "
    "00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 "
    "07 00 00 00  0e 41 64 61 00 00 00 00  49 00 00 00 03 00 00 00  51 00 00 00 02 00 00 00 "
    "09 00 00 00 01 00 00 00  00 00 00 00 "
    "01 00 02 00 00 03 00 00  01 02 00 00 00 00 00 00 "
    "16 73 68 6f 72 74 00 00  69 00 00 00 13 00 00 00 "
    "61 20 6e 6f 74 65 20 74 68 61 74 20 69 73 20 6c  6f 6e 67 00 00 00 00 00");
const Message PLACE = parse("example.Place {x i32, y i32, safe bool, level u8, rest spare2} "
                            "from {x i32, y i32, safe bool, rest spare3}");

void test_the_message_of_the_page() {
    const u64 type = 0xa6d75e8e5c4560fd;
    expect(fingerprint(UNIT) == type, "the fingerprint of the example");
    expect(UNIT.root->size == 36, "the size of its record");
    const Result result = check_compact(UNIT, type, UNIT_MESSAGE);
    expect(result.verdict == Verdict::ok, "the example: " + result.reason);
    expect(result.content == UNIT_CONTENT, "its content");
    expect(pack(UNIT, type, UNIT_CONTENT) == UNIT_MESSAGE, "its bytes, packed");
}

// The block of a map with a capacity of 4 into which the keys 7, 3 and 5 came in this order; and then without the key 5.
void test_the_map_of_the_page() {
    const Message message = parse("example.Map {map <u16 string>}");
    const u64 type = fingerprint(message);
    std::string image = std::string(HEADER, '\0') + bytes_of(
        "30 00 00 00 03 00 00 00 "                         // 32: the handle leads to 48
        "04 00 00 00 01 00 00 00  03 00 05 00 07 00 00 00 "  // room, keys
        "08 00 00 00 10 00 00 00  00 00 00 00 00 00 00 00 "  // places
        "16 73 65 76 65 6e 00 00  16 74 68 72 65 65 00 00  12 66 69 76 65 00 00 00  00 00 00 00 00 00 00 00");
    write_header(image, type, true);
    const auto entry = [](u64 key, std::string_view value) { return parts({number(key, 2), text(value)}); };
    const Image three = check_image(message, type, image, true);
    expect(three.faults.empty(), "the map: " + (three.faults.empty() ? "" : three.faults[0]));
    expect(three.content == parts({parts({entry(3, "three"), entry(5, "five"), entry(7, "seven")})}), "its entries");
    expect(three.places_in_use == 1 && three.holes == 0 && three.live == image.size(), "its places");
    write(image, 36, 2, 4);
    image.replace(44, 4, bytes_of("07 00 00 00"));
    image.replace(48, 8, bytes_of("03 00 07 00 00 00 00 00"));
    image.replace(56, 8, bytes_of("08 00 00 00 00 00 00 00"));
    image.replace(88, 8, bytes_of("01 00 00 00 00 00 00 00"));
    const Image two = check_image(message, type, image, true);
    expect(two.faults.empty(), "the map with a hole: " + (two.faults.empty() ? "" : two.faults[0]));
    expect(two.content == parts({parts({entry(3, "three"), entry(7, "seven")})}), "its entries then");
    expect(two.holes == 1, "its hole");
}

void test_the_rest_of_the_page() {
    const Value place = parts({number(~u64{0}, 4), number(2, 4), number(1, 1), number(4, 1), number(0, 2)});
    const std::string fixed = bytes_of("58 46 01 00 0c 00 00 00 13 3d 04 31 63 9b de 65 ff ff ff ff 02 00 00 00 01 04 00 00");
    expect(write_fixed(PLACE, fingerprint(PLACE), place) == fixed, "the fixed message");
    const Result read = check_fixed(PLACE, fingerprint(PLACE), fixed);
    expect(read.verdict == Verdict::ok && read.content == place, "the fixed message, read: " + read.reason);

    const std::string hello = bytes_of(
        "58 48 01 01 02 00 00 00 "
        "0d 65 78 61 6d 70 6c 65 2e 50 6c 61 63 65  13 3d 04 31 63 9b de 65  01 00 00 00 5d c5 e0 46 84 e7 03 e8 "
        "0c 65 78 61 6d 70 6c 65 2e 55 6e 69 74  fd 60 45 5c 8e 5e d7 a6  00 00 00 00");
    expect(write_hello(hello_of({PLACE, UNIT})) == hello, "the hello");
    const std::optional<Hello> theirs = read_hello(hello);
    expect(theirs && write_hello(*theirs) == hello && can_exchange(*theirs, hello_of({UNIT, PLACE})), "the hello, read");

    // A whole frame with the message: the words 0 and 1 of the first block are not in it.
    const std::string start = bytes_of("58 44 01 04 a1 31 40 3f 59 2a 29 b6");
    std::string whole = start + '\0';
    whole[3] = 15;
    append_number(whole, fingerprint(UNIT), 8);
    whole += bytes_of("10 01 fc ff ff ff ff ff ff") + UNIT_MESSAGE.substr(16, 48) + bytes_of("00 00") + UNIT_MESSAGE.substr(64);
    DeltaReader reader(UNIT, fingerprint(UNIT));
    expect(reader.apply(whole) == DeltaReader::Answer::ok && reader.image() == UNIT_MESSAGE, "a whole frame");
    expect(reader.apply(start + bytes_of("01 02 02 0c 05 04")) == DeltaReader::Answer::ok, "the frame");
    Value changed = UNIT_CONTENT;
    changed.parts[2].parts[1] = number(0x0405, 2);
    expect(reader.image() == pack(UNIT, fingerprint(UNIT), changed), "what it changes");
}

// Every rule, broken alone in the message of the page.
void test_rules() {
    const u64 type = fingerprint(UNIT);
    const auto changed = [&](const char* rule, const char* what, std::size_t at, int value, Verdict verdict) {
        std::string damaged = UNIT_MESSAGE;
        damaged[at] = static_cast<char>(value);
        const Result r = check_compact(UNIT, type, damaged);
        expect(r.verdict == verdict && r.reason.starts_with(rule),
               std::string(what) + ": " + name_of(r.verdict) + ", " + r.reason);
    };
    changed("header", "mark", 1, 'B', Verdict::wrong_type);
    changed("header", "version", 2, 2, Verdict::wrong_type);
    changed("header", "fingerprint", 9, UNIT_MESSAGE[9] ^ 1, Verdict::wrong_type);
    changed("header", "used", 4, 0x78, Verdict::damaged);
    changed("[C1]", "flag CLEAN", 3, 0, Verdict::not_compact);
    changed("[C1]", "another flag", 3, 3, Verdict::not_compact);
    changed("[C1]", "dead", 16, 8, Verdict::not_compact);
    changed("[C1]", "free", 20, 11, Verdict::damaged);
    changed("[C1]", "reserved", 31, 1, Verdict::damaged);
    changed("", "id", 32, 0xff, Verdict::ok);
    changed("[B1]", "the length of a string in place", 36, 2 + 4 * 2, Verdict::damaged);
    changed("[B1]", "one that is too long", 36, 2 + 4 * 8, Verdict::damaged);
    changed("[B1]", "one without characters", 36, 2, Verdict::damaged);
    changed("[B1]", "the rest of it", 43, 1, Verdict::damaged);
    changed("[B1]", "a handle with other low bits", 36, 0x0f, Verdict::damaged);
    changed("", "a zero in a text", 37, 0, Verdict::ok);
    changed("[B1]", "a list in place", 44, 0x0a, Verdict::damaged);
    changed("[C4]", "a block at another place", 44, 0x51, Verdict::damaged);
    changed("[C2]", "the size of a list", 48, 2, Verdict::damaged);     // 768 is then behind the elements
    changed("[C4]", "a list whose block ends elsewhere", 48, 5, Verdict::damaged);
    changed("[B1]", "an empty handle with a size", 44, 0, Verdict::damaged);
    changed("[B3]", "a block without elements", 48, 0, Verdict::damaged);
    changed("[B2]", "a block in the root", 44, 0x21, Verdict::damaged);
    changed("[B2]", "a block behind the end", 45, 1, Verdict::damaged);
    changed("[B2]", "more elements than there are bytes", 49, 1, Verdict::damaged);
    changed("[C5]", "has", 64, 2, Verdict::damaged);
    changed("[C5]", "a value without has", 64, 0, Verdict::damaged);
    changed("[C5]", "the bytes behind has", 67, 1, Verdict::damaged);
    changed("[C2]", "the bytes behind the root", 68, 1, Verdict::damaged);
    changed("[C2]", "the bytes behind a list", 78, 1, Verdict::damaged);
    changed("[P3]", "keys that do not ascend", 81, 1, Verdict::damaged);
    changed("[C2]", "the bytes behind the keys", 82, 1, Verdict::damaged);
    changed("[C2]", "the bytes behind a string", 123, 1, Verdict::damaged);
    changed("[C3]", "a short string in a block", 100, 7, Verdict::damaged);

    // The path is in a block with room: 8 bytes more in front of its elements.
    std::string roomy = UNIT_MESSAGE.substr(0, 72) + bytes_of("04 00 00 00 00 00 00 00") + UNIT_MESSAGE.substr(72);
    write_handle(roomy, 44, State::roomy, 80, 3);
    write_handle(roomy, 52, State::exact, 88, 2);
    write_handle(roomy, 104, State::exact, 112, 19);
    write_header(roomy, type, true);
    const Result not_compact = check_compact(UNIT, type, roomy);
    expect(not_compact.verdict == Verdict::not_compact && not_compact.content == UNIT_CONTENT, "a block with room");
    expect(check_image(UNIT, type, roomy, true).faults.empty(), "the same as an image");

    const auto verdict = [&](std::string_view message, u64 limit = MAX_USED) {
        return check_compact(UNIT, type, message, limit).verdict;
    };
    expect(verdict(UNIT_MESSAGE, 0x78) == Verdict::over_limit, "the limit");
    expect(verdict(UNIT_MESSAGE, 0x80) == Verdict::ok, "just the limit");
    expect(verdict(std::string_view(UNIT_MESSAGE).substr(0, 31)) == Verdict::damaged, "too short for a header");
    std::string other = UNIT_MESSAGE.substr(0, 64);
    write(other, 4, other.size(), 4);
    expect(verdict(other) == Verdict::damaged, "too short for the root");
    other = UNIT_MESSAGE + std::string(8, '\0');
    write(other, 4, other.size(), 4);
    expect(verdict(other) == Verdict::damaged, "bytes behind the last block");
    other = UNIT_MESSAGE + std::string(4, '\0');
    write(other, 4, other.size(), 4);
    expect(verdict(other) == Verdict::damaged, "a size that is no multiple of 8");

    // What may be read without a copy: blocks can share bytes and keys can be out of order.
    const auto reach = [&](const char* what, std::size_t at, int value, bool right) {
        std::string damaged = UNIT_MESSAGE;
        damaged[at] = static_cast<char>(value);
        expect((check_reach(UNIT, type, damaged).verdict == Verdict::ok) == right, what);
    };
    reach("two handles of one block", 44, 0x51, true);
    reach("keys that do not ascend", 81, 1, true);
    reach("a block in the root, read", 44, 0x21, false);
    reach("a block behind the end, read", 45, 1, false);
    reach("more elements than there are bytes, read", 49, 1, false);
    reach("has, read", 64, 2, false);
}

// Only the padding inside the program's records may have any value: a map keeps its keys and values in arrays of their own.
void test_padding() {
    const Message message = parse("test.Padding {records <u8 {a u8, b u16, c u8}>, bytes <u32 u8>}");
    const Value content = parts({parts({parts({number(1, 1), parts({number(2, 1), number(3, 2), number(4, 1)})})}),
                                 parts({parts({number(5, 4), number(6, 1)})})});
    const std::string bytes = pack(message, fingerprint(message), content);
    const std::size_t blocks = HEADER + 2 * HANDLE;   // keys, values, keys, values: 8 bytes each
    expect(bytes.size() == blocks + 32, "the blocks of two maps");
    for (const auto& [at, right] : std::map<std::size_t, bool>
             {{1, false}, {7, false}, {8 + 1, true}, {8 + 5, true}, {8 + 6, false}, {16 + 4, false}, {24 + 1, false}}) {
        std::string other = bytes;
        other[blocks + at] = 1;
        const Result result = check_compact(message, fingerprint(message), other);
        expect((result.verdict == Verdict::ok) == right, "a byte that is no content at " + std::to_string(at));
        expect(!right || (result.content == content && without_padding(result, other) == bytes), "the content without it");
        expect(check_image(message, fingerprint(message), other, true).faults.empty() == right, "the same with CLEAN alone");
        other[3] = 0;   // the same bytes as an image without CLEAN
        expect(check_image(message, fingerprint(message), other, false).faults.empty(),
               "a byte that is no content in an image at " + std::to_string(at));
    }
}

// The rules for images, broken alone.
void test_image_by_hand() {
    // The numbers from 1 to 3 in a block with room for 7, a dead block of 16 bytes in front of it and one of 8 bytes behind; and a
    // map with places in use and a hole.
    const Message message = parse("hand.Written {list [u16], map <u8 string>, best ?{name string, number u32}, last u8}");
    const u64 type = fingerprint(message);
    std::string image = std::string(HEADER, '\0') + bytes_of(
        "58 00 00 00 03 00 00 00 "                           // 32: list at 88
        "78 00 00 00 02 00 00 00 "                           // 40: map at 120
        "00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 "   // 48: best
        "05 00 00 00 00 00 00 00 "                           // 64: last. 68: behind the root
        "68 00 00 00 08 00 00 00 "                           // 72: 8 bytes of a dead block. Its room at 80
        "07 00 00 00 00 00 00 00  01 00 02 00 03 00 00 00 00 00 00 00 00 00 00 00 "   // 80: room; 88: elements
        "00 00 00 00 00 00 00 00 "                           // 104: dead
        "04 00 00 00 05 00 00 00 "                           // 112: room, hole 1
        "01 02 00 00 00 00 00 00 "                           // 120: keys
        "10 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 "   // 128: places
        "0a 48 69 00 00 00 00 00  01 00 00 00 00 00 00 00  0a 59 6f 00 00 00 00 00  00 00 00 00 00 00 00 00");   // 144: values
    write_header(image, type, true, 16);
    const Value content = parts({parts({number(1, 2), number(2, 2), number(3, 2)}),
                                 parts({parts({number(1, 1), text("Yo")}), parts({number(2, 1), text("Hi")})}), parts({}),
                                 number(5, 1)});
    const Image good = check_image(message, type, image, true);
    expect(good.faults.empty(), "the image by hand: " + (good.faults.empty() ? "" : good.faults[0]));
    expect(good.content == content, "its content");
    expect(good.live + 16 == image.size() && good.roomy == 2 && good.holes == 1, "its blocks");
    expect(good.links == std::vector<u32>{72}, "its dead bytes");
    expect(check_compact(message, type, image).verdict == Verdict::not_compact, "an image at the untrusted link");
    const auto changed = [&](const char* rule, const char* what, std::size_t at, u64 value, u32 bytes, bool marked = true) {
        std::string other = image;
        write(other, at, value, bytes);
        if (!marked) {
            other[3] = 0;
        }
        const Image seen = check_image(message, type, other, marked);
        const std::string fault = seen.faults.empty() ? "" : seen.faults[0];
        expect(*rule == '\0' ? fault.empty() : fault.starts_with(rule), std::string(what) + ": " + fault);
    };
    changed("the flags", "CLEAN is missing", 3, 0, 1);
    changed("the reserved", "free", 20, 8, 4);
    changed("[F1]", "more dead bytes than there are", 16, 24, 4);
    changed("", "fewer dead bytes than there are", 16, 8, 4);
    changed("[B4]", "a capacity below the size", 80, 2, 4);
    changed("[B2]", "a block that ends outside", 80, 1000, 4);
    changed("[B2]", "a room in the root", 32, 0x48, 4);
    changed("[P1]", "the second number in the room of a list", 84, 1, 4);
    changed("[P2]", "an even number for a hole", 116, 4, 4);
    changed("[P2]", "a hole outside", 116, 11, 4);
    changed("[P2]", "a hole that has a value", 116, 3, 4);
    changed("[P2]", "a hole that is missing", 116, 1, 4);
    changed("[P2]", "a hole that leads to itself", 152, 5, 4);
    changed("[P2]", "a place that is no multiple of a value", 128, 4, 4);
    changed("[P2]", "a place outside", 128, 32, 4);
    changed("[P2]", "two keys with one value", 128, 0, 4);
    changed("[P3]", "keys that do not ascend", 120, 2, 1);
    changed("[C5]", "a handle in an optional without a value", 48, 0x59, 4);
    changed("[C5]", "a bool that is neither", 60, 2, 1);
    changed("", "a number in an optional without a value", 56, 7, 4, false);
    changed("a byte at 56", "the same with CLEAN", 56, 7, 4);
    changed("[C5]", "the bytes behind has", 61, 7, 1);
    changed("a byte at 98", "an old byte in the room of a list", 98, 1, 1);
    changed("a byte at 157", "an old byte in a hole", 157, 1, 1);
    changed("", "the same without CLEAN", 157, 1, 1, false);
    changed("", "the first bytes of a dead block", 104, 7, 8);
    changed("a byte at 68", "an old byte behind the root", 68, 7, 1);
    changed("a byte at 122", "an old key", 122, 7, 1);
    changed("a byte at 168", "a value in the space for one more", 168, 7, 1);
    changed("", "the place of a key that is not there", 136, 7, 4);
    changed("[B2]", "a block over the keys of the map", 32, 0x79, 4);
}

// The string of a key has the same form in every message.
void test_keys_in_images() {
    const Message message = parse("test.Keys {map <string u8>}");
    const u64 type = fingerprint(message);
    const auto fault = [&](const char* handle, const char* block) {
        std::string image = std::string(HEADER, '\0') + bytes_of("29 00 00 00 01 00 00 00 ") + bytes_of(handle) +
                            bytes_of("07 00 00 00 00 00 00 00") + bytes_of(block);
        write_header(image, type, false);
        const Image seen = check_image(message, type, image, false);
        return seen.faults.empty() ? std::string() : seen.faults[0];
    };
    expect(fault("0e 61 62 63 00 00 00 00", "") == "", "a short key in its handle");
    expect(fault("39 00 00 00 08 00 00 00", "61 62 63 64 65 66 67 68") == "", "a longer key in an exact block");
    expect(fault("39 00 00 00 03 00 00 00", "61 62 63 00 00 00 00 00").starts_with("[P4]"), "a short key in a block");
    expect(fault("40 00 00 00 08 00 00 00", "08 00 00 00 00 00 00 00 61 62 63 64 65 66 67 68").starts_with("[P4]"),
           "a key in a roomy block");
}

u64 gHoles = 0, gPlaces = 0, gRooms = 0;

// Images of this content that are right, and what is left of them after some damage.
void test_images(const Message& message, u64 type, const Value& content, Random& random) {
    for (const bool clean : {false, true}) {
        const std::string image = AnyImage(message, type, random, clean).write(content);
        const Image seen = check_image(message, type, image, clean);
        expect(seen.faults.empty(), message.name + ": any image: " + (seen.faults.empty() ? "" : seen.faults[0]));
        expect(seen.content == content, message.name + ": the content of any image");
        gHoles += seen.holes;
        gPlaces += seen.places_in_use;
        gRooms += seen.roomy;
        for (int k = 0; k != 5; ++k) {
            std::string other = image;
            damage(other, {}, random);
            check_image(message, type, other, clean);
            write(other, 3, 1, 1);
            write(other, 16, 0, 4);
            check_compact(message, type, other);
            check_reach(message, type, other);
        }
    }
}

void test_with_itself(int rounds) {
    Random random(1);
    long accepted = 0, damaged = 0;
    std::map<std::string, std::string> schemas = EXAMPLES;
    schemas["Stays"] = "test.Stays {a <u16 string>, b <string {x u8, y [u32]}>, c <enum_i8 5*u64>, d <u8 <u32 ?string>>}";
    for (const auto& [name, schema] : schemas) {
        const Message message = parse(schema);
        const u64 type = fingerprint(message);
        for (int i = 0; i != rounds; ++i) {
            const Value content = random_value(*message.root, random);
            const std::string bytes = pack(message, type, content);
            const Result result = check_compact(message, type, bytes);
            expect(result.verdict == Verdict::ok && result.content == content,
                   name + ": packed and checked: " + result.reason);
            for (int k = 0; k != 20; ++k) {
                std::string other = bytes;
                damage(other, result.spots, random);
                const Result r = check_compact(message, type, other);
                if (r.verdict == Verdict::ok) {
                    ++accepted;
                    expect(pack(message, type, r.content) == without_padding(r, other),
                           name + ": an accepted message packs to the same bytes");
                } else {
                    ++damaged;
                }
                expect(r.verdict != Verdict::ok || check_reach(message, type, other).verdict == Verdict::ok,
                       name + ": what is compact can be read");
                write(other, 16, 0, 8);
                check_image(message, type, other, false);  // reads nothing outside, whatever it finds
            }
            test_images(message, type, content, random);
        }
    }
    expect(accepted > damaged / 50 && damaged > accepted / 50, "both verdicts are tested");
    expect(gHoles > 100 && gPlaces > 100 && gRooms > 1000,
           "images with everything that they can have: " + std::to_string(gHoles) + ", " + std::to_string(gPlaces));
    std::printf("%ld messages accepted, %ld refused\n", accepted, damaged);
}

}  // namespace

int main() {
    test_fingerprints();
    test_the_message_of_the_page();
    test_the_map_of_the_page();
    test_the_rest_of_the_page();
    test_rules();
    test_padding();
    test_image_by_hand();
    test_keys_in_images();
    test_with_itself(100);
    std::printf(gFailures == 0 ? "ok\n" : "%d failures\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
