// The schema fingerprint goes into every wire header, so it is part of the
// wire format: two builds that compute different ones refuse each other's
// messages. The numbers below were written by release 2.1.1 (this file built
// against its headers, run with --print) and never change; a new kind of field
// gets a new line. Built in every configuration: every compiler, with the
// field lists and with C++26 reflection, computes the same numbers.
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "../xbuffer.hpp"
#include "../xbuffer_handshake.hpp"
#include "../xbuffer_schema_family.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace xbuffer;

namespace fp {
enum class Small : std::uint8_t { a, b };
enum class Wide : std::int32_t { a, b };
struct Point { std::int32_t x; std::int32_t y; };
struct Named { std::uint64_t id; XString name; std::uint32_t level; };
struct Nest { Point at; Named who; XVector<Point> path; };
struct alignas(8) Raised { std::int32_t a; std::int32_t b; };
struct Holes { std::uint8_t a; std::uint32_t b; std::uint8_t c; std::uint64_t d; std::uint16_t e; };   // implicit padding
} // namespace fp
XBUFFER_RECORD(fp::Point, x, y)
XBUFFER_RECORD(fp::Named, id, name, level)
XBUFFER_RECORD(fp::Nest, at, who, path)
XBUFFER_RECORD(fp::Raised, a, b)
XBUFFER_RECORD(fp::Holes, a, b, c, d, e)

// One root per kind of field: X(name, fingerprint, the field's type).
#define FIELD_KINDS(X)                                                                              \
    X(Bool, 0x135f861509595de6ull, bool)                                                            \
    X(Char, 0x21c485d35041ca7eull, char)                                                            \
    X(I8, 0xca89f85b99cffb30ull, std::int8_t)                                                       \
    X(U8, 0x09af030024b94e48ull, std::uint8_t)                                                      \
    X(Byte, 0x69d0386e024e1792ull, std::byte)                                                       \
    X(I16, 0x3373fbbf72462bf2ull, std::int16_t)                                                     \
    X(U16, 0xe5a379c005b52fdaull, std::uint16_t)                                                    \
    X(I32, 0x150e4664036e54caull, std::int32_t)                                                     \
    X(U32, 0x7413e111a45a5a5aull, std::uint32_t)                                                    \
    X(I64, 0x25c40bcd6a1f49feull, std::int64_t)                                                     \
    X(U64, 0xf5e09815f97a756eull, std::uint64_t)                                                    \
    X(F32, 0x1e7731e2eba697d2ull, float)                                                            \
    X(F64, 0xdaba2ba66bc341d6ull, double)                                                           \
    X(EnumU8, 0xe005c0059bd8cf7aull, fp::Small)                                                     \
    X(EnumI32, 0x66bf37ec5b36e2c8ull, fp::Wide)                                                     \
    X(Array, 0x0e18843fa65673d8ull, std::array<std::int16_t, 5>)                                    \
    X(ArrayOfArray, 0x6438080b6bd427bcull, std::array<std::array<float, 3>, 4>)                     \
    X(ArrayOfRecord, 0x8ec501ad52e9a60aull, std::array<fp::Point, 2>)                               \
    X(Record, 0xcda4a34bb90d81eaull, fp::Point)                                                     \
    X(RecordNested, 0x6b5e7bf319a8bcd8ull, fp::Nest)                                                \
    X(RecordAligned, 0xf2cae4b419a074c2ull, fp::Raised)                                             \
    X(RecordPadded, 0x58f1a553e632b93aull, fp::Holes)                                               \
    X(String, 0xedae36c7439d2699ull, XString)                                                       \
    X(VectorScalar, 0xce612b687326e9c7ull, XVector<std::uint32_t>)                                  \
    X(VectorByte, 0x3c2ea38c318265a9ull, XVector<std::byte>)                                        \
    X(VectorString, 0x9a871494d022adc5ull, XVector<XString>)                                        \
    X(VectorRecord, 0xfb84cea8f568396dull, XVector<fp::Named>)                                      \
    X(VectorVector, 0xe47ed636e23cfff1ull, XVector<XVector<std::uint16_t>>)                         \
    X(SetInteger, 0x2a2ad77c8ac6c39eull, XSet<std::int32_t>)                                        \
    X(SetEnum, 0x25906802edbdf371ull, XSet<fp::Small>)                                              \
    X(SetString, 0x7a1716c206534f74ull, XSet<XString>)                                              \
    X(MapInteger, 0xdc43c16ad5121c5bull, XMap<std::uint32_t, fp::Point>)                            \
    X(MapString, 0xb3bd8817f21f5676ull, XMap<XString, XVector<fp::Named>>)                          \
    X(MapMap, 0xc27fafec34f7ba3bull, XMap<std::int64_t, XMap<XString, double>>)                     \
    X(OptionalScalar, 0xa085411f642c7d83ull, XOptional<std::int64_t>)                               \
    X(OptionalRecord, 0xf2c7e65fd1e2f100ull, XOptional<fp::Named>)                                  \
    X(OptionalVector, 0xbdd2453d8d5b1d77ull, XOptional<XVector<fp::Point>>)                         \
    X(Variant, 0x174749983e583ac2ull, XVariant<fp::Point, std::int64_t, fp::Small>)                 \
    X(VariantSpare, 0xc516fd8af2f551bcull, XVariant<std::uint16_t, XVariantSpare<16, 8>>)           \
    X(VariantOptional, 0x6e6caf04275303deull, XOptional<XVariant<std::int32_t, std::array<float, 2>>>)\
    X(Spare, 0xcdb8573f95a3fdafull, XSpare<12>)

#define FIELD_ROOT(name, number, ...) namespace fp { struct R_##name { __VA_ARGS__ v; }; }
#define FIELD_DESCRIBE(name, number, ...)         \
    XBUFFER_RECORD(fp::R_##name, v)               \
    XBUFFER_REGISTER_SCHEMA_NAME(fp::R_##name, "test.fingerprint." #name)
FIELD_KINDS(FIELD_ROOT)
FIELD_KINDS(FIELD_DESCRIBE)

// Several fields in one root, and two versions of one family: the later one
// carries the first one's number.
namespace fp {
struct Mixed {
    std::uint64_t id;
    Small kind;
    std::uint8_t flags;
    std::uint16_t count;
    float speed;
    XString title;
    XVector<Named> units;
    XMap<XString, Point> places;
    XSet<std::uint64_t> seen;
    XOptional<XString> note;
    XVariant<Point, Wide> last;
};
struct Hero1 { std::int32_t hp; XSpare<12> spare; };
struct Hero2 { std::int32_t hp; std::int32_t mp; XSpare<8> spare; };
} // namespace fp
XBUFFER_RECORD(fp::Mixed, id, kind, flags, count, speed, title, units, places, seen, note, last)
XBUFFER_RECORD(fp::Hero1, hp, spare)
XBUFFER_RECORD(fp::Hero2, hp, mp, spare)
XBUFFER_REGISTER_SCHEMA_NAME(fp::Mixed, "test.fingerprint.Mixed")
XBUFFER_REGISTER_SCHEMA_NAME(fp::Hero1, "test.fingerprint.Hero")
XBUFFER_REGISTER_SCHEMA_NAME(fp::Hero2, "test.fingerprint.Hero")
XBUFFER_SCHEMA_FAMILY(fp::Hero2, fp::Hero1)

namespace {
struct Row {
    const char* name;
    std::uint64_t recorded, computed;
};
constexpr std::uint64_t mixed = 0x70935aec7128abdeull, hero = 0xfe2e20f9a50b04cfull;
#define FIELD_ROW(name, number, ...) Row{#name, number, wire_schema_hash_v<fp::R_##name>()},
const Row rows[] = {
    FIELD_KINDS(FIELD_ROW)
    Row{"Mixed", mixed, wire_schema_hash_v<fp::Mixed>()},
    Row{"Hero1", hero, wire_schema_hash_v<fp::Hero1>()},
    Row{"Hero2", hero, wire_schema_hash_v<fp::Hero2>()},
};
} // namespace

int main(int argc, char** argv) {
    const bool print = argc > 1 && std::strcmp(argv[1], "--print") == 0;
    int failures = 0;
    for (const Row& r : rows) {
        if (print) std::printf("%-16s 0x%016llxull\n", r.name, static_cast<unsigned long long>(r.computed));
        else if (r.recorded != r.computed) {
            std::fprintf(stderr, "%s: recorded 0x%016llx, computed 0x%016llx\n", r.name,
                         static_cast<unsigned long long>(r.recorded), static_cast<unsigned long long>(r.computed));
            ++failures;
        }
    }
    // The header a buffer writes carries the same number.
    auto b = XBuffer<fp::Mixed>::create(4096);
    if (peek_wire_fingerprint(b.save_compact()).fingerprint != wire_fingerprint_v<fp::Mixed>) {
        std::fprintf(stderr, "the wire header carries another fingerprint\n");
        ++failures;
    }
    if (failures == 0 && !print) std::puts("schema fingerprints: as release 2.1.1 wrote them");
    return failures == 0 ? 0 : 1;
}
