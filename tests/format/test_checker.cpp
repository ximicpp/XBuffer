// The checker against the examples of docs/rewrite/FINGERPRINT.md, messages written by hand, and itself.
#include "random_messages.hpp"

#include <cstdio>
#include <cstdlib>
#include <map>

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

// One message byte by byte: the compact form and an image of the same content.
const Message HAND = parse("hand.Written {id u32, name string, list [u16], long string, best ?u16, last u8, more u32}");
const std::string HAND_COMPACT = bytes_of(
    "58 42 01 01  70 00 00 00  00 00 00 00 00 00 00 00 "  // the header; stamped() writes the fingerprint
    "00 00 00 00  00 00 00 00  00 00 00 00 00 00 00 00 "  // 16: dead, free, reserved
    "07 00 00 00 "                          // 32: id = 7
    "0a 48 69 00 00 00 00 00 00 00 00 00 "  // 36: name = "Hi", 2 | 2 << 2
    "29 00 00 00 00 00 00 00 03 00 00 00 "  // 48: list, 40 bytes on, 3 elements
    "25 00 00 00 00 00 00 00 0b 00 00 00 "  // 60: long, 36 bytes on, 11 characters
    "09 00 01 00 "                          // 72: best = 9
    "05 00 00 00 06 00 00 00 "              // 76: last = 5, padding, more = 6
    "00 00 00 00 "                          // 84: padding behind the root
    "01 00 02 00 03 00 00 00 "              // 88: the elements 1, 2, 3
    "68 65 6c 6c 6f 20 77 6f 72 6c 64 00 00 00 00 00");  // 96: "hello world" and its zero

std::string stamped(std::string message) {
    write(message, 4, message.size(), 4);
    write(message, 8, fingerprint(HAND), 8);
    return message;
}

const Value HAND_CONTENT = parts({number(7, 4), text("Hi"), parts({number(1, 2), number(2, 2), number(3, 2)}),
                                  text("hello world"), parts({number(9, 2)}), number(5, 1), number(6, 4)});

void test_by_hand() {
    const u64 type = fingerprint(HAND);
    const std::string message = stamped(HAND_COMPACT);
    const Result result = check_compact(HAND, type, message);
    expect(result.verdict == Verdict::ok, "the message by hand: " + result.reason);
    expect(result.content == HAND_CONTENT, "its content");
    expect(pack(HAND, type, HAND_CONTENT) == message, "its bytes, packed");
    expect(dump(*HAND.root, HAND_CONTENT) ==
               "{id 7, name \"Hi\", list [1, 2, 3], long \"hello world\", best [9], last 5, more 6}",
           "its content as text");

    const auto changed = [&](const char* what, std::size_t at, int value, Verdict verdict) {
        std::string damaged = message;
        damaged[at] = static_cast<char>(value);
        const Result r = check_compact(HAND, type, damaged);
        expect(r.verdict == verdict, std::string(what) + ": " + name_of(r.verdict) + ", " + r.reason);
    };
    changed("mark", 0, 'Y', Verdict::wrong_type);
    changed("version", 2, 2, Verdict::wrong_type);
    changed("fingerprint", 9, message[9] ^ 1, Verdict::wrong_type);
    changed("used", 4, 0x68, Verdict::damaged);
    changed("flag CLEAN", 3, 0, Verdict::not_compact);
    changed("another flag", 3, 3, Verdict::damaged);
    changed("dead", 16, 8, Verdict::not_compact);
    changed("free", 20, 11, Verdict::not_compact);
    changed("reserved", 31, 1, Verdict::damaged);
    changed("id", 32, 0xff, Verdict::ok);
    changed("the length of an inline string", 36, 2 | 1 << 2, Verdict::damaged);
    changed("the rest of an inline string", 47, 1, Verdict::damaged);
    changed("a zero in a text", 37, 0, Verdict::ok);
    changed("a block at another place", 48, 0x31, Verdict::damaged);
    changed("the size of a vector", 56, 2, Verdict::damaged);  // 3 is then a byte behind the elements
    changed("a vector whose block ends elsewhere", 56, 5, Verdict::damaged);
    changed("an empty head that is not 0", 48, 0, Verdict::damaged);
    changed("has", 74, 2, Verdict::damaged);
    changed("a value without has", 74, 0, Verdict::damaged);
    changed("padding of an optional", 75, 1, Verdict::damaged);
    changed("padding of the record", 77, 1, Verdict::ok);
    changed("padding behind the root", 84, 1, Verdict::damaged);
    changed("padding of a block", 94, 1, Verdict::damaged);
    changed("the final zero", 107, 1, Verdict::damaged);
    changed("bytes behind it", 111, 1, Verdict::damaged);
    expect(check_compact(HAND, type, message, 0x68).verdict == Verdict::over_limit, "the limit");
    expect(check_compact(HAND, type, message, 0x70).verdict == Verdict::ok, "just the limit");
    expect(check_compact(HAND, type, std::string_view(message).substr(0, 31)).verdict == Verdict::damaged, "too short");
    std::string longer = message + std::string(8, '\0');
    write(longer, 4, longer.size(), 4);
    expect(check_compact(HAND, type, longer).verdict == Verdict::damaged, "bytes behind the last block");
}

// The entry of a map belongs to the library: only the padding inside the program's records may have any value.
void test_padding() {
    const Message message = parse("test.Padding {records <u8 {a u8, b u16, c u8}>, bytes <u32 u8>}");
    const Value content = parts({parts({parts({number(1, 1), parts({number(2, 1), number(3, 2), number(4, 1)})})}),
                                 parts({parts({number(5, 4), number(6, 1)})})});
    const std::string bytes = pack(message, fingerprint(message), content);
    const std::size_t entries = HEADER + 2 * HEAD;  // of eight bytes, one behind the other
    for (const auto& [at, right] : std::map<std::size_t, bool>
             {{1, false}, {3, true}, {7, true}, {8 + 5, false}, {8 + 7, false}}) {
        std::string other = bytes;
        other[entries + at] = 1;
        const Result result = check_compact(message, fingerprint(message), other);
        expect((result.verdict == Verdict::ok) == right, "a byte that is no content at " + std::to_string(at));
        expect(!right || (result.content == content && without_padding(result, other) == bytes), "the content without it");
        other[3] = 0;   // the same bytes as an image
        expect(check_image(message, fingerprint(message), other, false).faults.empty() == right,
               "a byte that is no content in an image at " + std::to_string(at));
    }
}

void test_image_by_hand() {
    // The list has room for 7 elements; its old block of 8 bytes at 88 and one of 16 bytes at 136 are free and in chains.
    const u64 type = fingerprint(HAND);
    std::string image = stamped(HAND_COMPACT).substr(0, 88);
    image += bytes_of("00 00 00 00 00 00 00 00  68 65 6c 6c 6f 20 77 6f 72 6c 64 00 00 00 00 00 "  // 88, 96
                      "07 00 00 00 00 00 00 00  01 00 02 00 03 00 00 00 00 00 00 00 00 00 00 00 "  // 112: room, elements
                      "00 00 00 00 00 00 00 00  00 00 00 00 00 00 00 00");                         // 136
    write(image, 4, image.size(), 4);
    write(image, 16, 24, 4);
    write(image, 20, 88 / 8, 4);
    write(image, 48, (120 - 48) | 3, 8);
    write(image, 88, u64{136 / 8} << 28, 8);  // the chain of 8 bytes leads to that of 16 bytes
    write(image, 136, u64{1} << 56, 8);
    const Image good = check_image(HAND, type, image, true);
    expect(good.faults.empty(), "the image by hand: " + (good.faults.empty() ? "" : good.faults[0]));
    expect(good.content == HAND_CONTENT, "the content of the image");
    expect(check_compact(HAND, type, image).verdict == Verdict::not_compact, "an image at the untrusted link");
    const auto changed = [&](const char* what, std::size_t at, u64 value, u32 bytes, bool marked) {
        std::string damaged = image;
        write(damaged, at, value, bytes);
        expect(!check_image(HAND, type, damaged, marked).faults.empty(), what);
    };
    changed("not marked", 0, 'X', 1, false);
    changed("dead bytes that are missing", 16, 16, 4, true);
    changed("a chain through a live block", 136, u64{1} << 56 | 96 / 8, 8, true);
    changed("levels that do not ascend", 136, u64{1} << 56 | u64{88 / 8} << 28, 8, true);
    changed("capacity below the size", 112, 2, 4, true);
    changed("a block over another one", 60, (112 - 60) | 1, 4, true);
    changed("an old byte in a free block", 145, 1, 1, true);
    changed("an old byte in the room of a vector", 126, 1, 1, true);
    changed("a head that points into the root", 48, ~u64{7} | 1, 8, true);

    // Three free blocks of one size. Only the first one says more than where the next one is.
    std::string chain = image;
    chain[3] = 0;
    write(chain, 88, 136 / 8, 8);
    write(chain, 136, 144 / 8, 8);
    const auto chained = [&](const char* what, std::size_t at, u64 value, u32 bytes, bool right) {
        std::string other = chain;
        write(other, at, value, bytes);
        expect(check_image(HAND, type, other, false).faults.empty() == right, what);
    };
    chained("a chain of three blocks", 0, 'X', 1, true);
    chained("the size of blocks in the second one", 143, 1, 1, false);
    chained("the next chain in the third one", 144, u64{1} << 28, 8, false);
    // What an image may have where a compact message has zeros, and where not.
    chained("behind the root", 84, 1, 1, true);
    chained("padding of the record", 77, 1, 1, true);
    chained("the room of a vector", 126, 1, 1, true);
    chained("behind has", 75, 1, 1, false);
}

void test_with_itself(int rounds) {
    Random random(1);
    long accepted = 0, damaged = 0;
    for (const auto& [name, schema] : EXAMPLES) {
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
                write(other, 16, 0, 8);
                check_image(message, type, other, false);  // reads nothing outside, whatever it finds
            }
        }
    }
    expect(accepted > damaged / 50 && damaged > accepted / 50, "both verdicts are tested");
    std::printf("%ld messages accepted, %ld refused\n", accepted, damaged);
}

}  // namespace

int main() {
    test_fingerprints();
    test_by_hand();
    test_padding();
    test_image_by_hand();
    test_with_itself(100);
    std::printf(gFailures == 0 ? "ok\n" : "%d failures\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
