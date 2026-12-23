// Exercise both sides of the small-record initialization threshold.
#include "xbuffer.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <type_traits>

using namespace xbuffer;
using Word = std::uint32_t;
template <unsigned N> struct Cell {
    std::uint8_t marker;
    Word values[N];
    XString note;
};
using Below = Cell<59>;
using At = Cell<60>;
using Above = Cell<61>;
static_assert(sizeof(Below) == 252 && sizeof(At) == 256 && sizeof(Above) == 260);
static_assert(!std::is_trivially_copyable_v<At>);

struct Table {
    XVector<Below> below;
    XVector<At> at;
    XVector<Above> above;
};
XBUFFER_RECORD(Below, marker, values, note)
XBUFFER_RECORD(At, marker, values, note)
XBUFFER_RECORD(Above, marker, values, note)
XBUFFER_RECORD(Table, below, at, above)
XBUFFER_REGISTER_SCHEMA_NAME(Table, "bench.nested.init")
static_assert(xbuffer::detail::reflect_default_init_nothrow<At, fixed_detail::allocator_ref>());

#define CHECK(test) do { if (!(test)) { std::fprintf(stderr, "failed at %d\n", __LINE__); std::abort(); } } while (0)

using Buffer = XBuffer<Table>;

template <class Proxy, class Vector>
static void append(Proxy rows, const Vector& stored, Word i) {
    auto row = rows.emplace_back();
    CHECK(row.valid() && stored.size() == i + 1);
    const auto& record = stored[i];
    CHECK(record.marker == 0 && record.note.empty());
    for (auto v : record.values) CHECK(v == 0);
    const auto* bytes = reinterpret_cast<const unsigned char*>(&record);
    CHECK(bytes[1] == 0 && bytes[2] == 0 && bytes[3] == 0);
    row.marker() = std::uint8_t(i + 1);
    const std::string body(i % 3 == 0 ? 64 : 7, char('a' + i % 26));
    CHECK(row.note().assign(body) && record.note.view() == body);
}

static void capture(Buffer& buffer, std::FILE* out) {
    auto wire = buffer.try_save_verified();
    CHECK(wire);
    auto loaded = Buffer::try_load(wire.value());
    CHECK(loaded);
    auto copy = loaded->try_save_verified();
    CHECK(copy && copy.value() == wire.value());
    const Word n = buffer.raw().arena()->used_end;
    CHECK(std::fwrite(&n, sizeof(n), 1, out) == 1);
    CHECK(std::fwrite(buffer.raw().data(), 1, n, out) == n);
    CHECK(std::fwrite(wire->data(), 1, wire->size(), out) == wire->size());
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    std::FILE* out = nullptr;
    CHECK(!fopen_s(&out, argv[1], "wb"));
    for (auto capacity : {256u, 4032u, 32768u}) {
        auto b = Buffer::create(capacity);
        const auto* base = b.raw().data();
        const auto& t = b.plain_root();
        for (int pass = 0; pass < 4; ++pass) {
            auto fill = [&](auto root) {
                for (Word i = 0; i < 64; ++i) {
                    append(root.below(), t.below, i);
                    append(root.at(), t.at, i);
                    append(root.above(), t.above, i);
                }
                return true;
            };
            CHECK(pass % 2 ? bool(b.transact(fill)) : fill(b.root()));
            CHECK(b.ok() && b.raw().data() == base);
            capture(b, out);
            const auto before = b.try_save_verified();
            CHECK(before);
            const auto status = b.transact([&](auto root) {
                append(root.at(), t.at, 64);
                return false;
            });
            const auto after = b.try_save_verified();
            CHECK(!status && after && before.value() == after.value());
            CHECK(b.edit([](Table& table) {
                for (auto& row : table.at) for (auto& v : row.values) v = ~Word(0);
            }));
            b.root().below().clear();
            b.root().at().clear();
            b.root().above().clear();
        }
    }
    CHECK(std::fclose(out) == 0);
}
