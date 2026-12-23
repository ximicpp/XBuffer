// contrib/portable (contrib/portable/README.md): the conversion between a
// little-endian wire and a big-endian host's image, on any host.
//
//   layout:   a wire of every kind of field, reversed: each multi-byte value
//             has its bytes reversed (header words, scalars and enums, array
//             elements, container heads and their elements, the held
//             alternative of an XVariant, the value of an XOptional whatever
//             its state, the free directory and each free block's first
//             two words) and every other byte is the same (one-byte values,
//             characters, inline strings, a string's capacity word, an
//             XVariant of an unknown index, padding, free block bodies);
//             capacity slack is reversed as elements whose heads are not
//             followed;
//   identity: reversed and reversed back is the wire, for churned images
//             (free blocks of several sizes), compact wires and every root
//             type here;
//   api:      try_save_verified / try_save_compact give little-endian wires
//             that try_load reads back to the same bytes; to_host and to_wire
//             do nothing on a little-endian host; peek and the handshake agree
//             with the core;
//   densify:  a sparse wire (free runs skipped, an extent table) becomes the
//             dense image, which try_load also takes directly;
//   reject:   a wire that is not one (short, bad magic, another type, sparse
//             for to_host, used past the end) and corrupted images (a block
//             out of bounds, two heads on one block, a free stack that
//             loops, a directory out of bounds) are refused without reading
//             outside the image.
#include "../contrib/portable/xbuffer_portable.hpp"  // first: it includes the library

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace xo = xbuffer;
namespace portable = xbuffer::portable;

static int g_failures = 0;
#define CHECK(cond)                                                                   \
    do {                                                                              \
        if (!(cond)) {                                                                \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                             \
        }                                                                             \
    } while (0)

namespace pt {
enum class Small : std::uint8_t { a, b, c };
enum class Wide : std::uint16_t { x = 0x1234, y = 0x5678 };
enum class Big : std::uint64_t { p = 0x0102030405060708ull };

struct Vec3 { float x{}, y{}, z{}; };
struct Scalars {
    std::uint8_t u8{};
    std::uint16_t u16{};
    std::uint32_t u32{};
    std::uint64_t u64{};
    std::int16_t i16{};
    std::int32_t i32{};
    std::int64_t i64{};
    float f32{};
    double f64{};
    bool flag{};
    std::byte raw{};
    char ch{};
    Small small{};
    Wide wide{};
    Big big{};
    std::array<std::uint16_t, 3> arr{};
    std::int32_t grid[2]{};
};
struct Item {
    std::uint32_t id{};
    xo::XString name;
    xo::XVector<std::uint16_t> stats;
};
using Event = xo::XVariant<std::uint16_t, std::uint64_t, Vec3, xo::XVariantSpare<16, 8>>;
struct Root {
    Scalars s;
    xo::XString inline_text;
    xo::XString heap_text;
    xo::XString empty_text;
    xo::XVector<std::uint32_t> words;
    xo::XVector<std::uint8_t> bytes;
    xo::XVector<xo::XString> labels;
    xo::XSet<std::int64_t> keys;
    xo::XMap<std::uint16_t, xo::XString> names;
    xo::XVector<xo::XVector<std::uint16_t>> nested;
    xo::XVector<Item> items;
    xo::XOptional<std::uint32_t> present;
    xo::XOptional<std::uint32_t> absent;
    xo::XOptional<xo::XString> opt_text;
    Event held;
    Event unknown;
    Event empty_event;
    xo::XVector<Event> log;
    xo::XSpare<8> spare;
    std::uint32_t tail{};
};
// A root of byte-sized fields only: nothing past the header to reverse.
struct Plain {
    std::uint8_t a{};
    char text[7]{};
    xo::XVector<std::byte> blob;
};
} // namespace pt
XBUFFER_RECORD(pt::Vec3, x, y, z)
XBUFFER_RECORD(pt::Scalars, u8, u16, u32, u64, i16, i32, i64, f32, f64, flag, raw, ch, small, wide, big, arr, grid)
XBUFFER_RECORD(pt::Item, id, name, stats)
XBUFFER_RECORD(pt::Root, s, inline_text, heap_text, empty_text, words, bytes, labels, keys, names, nested, items,
               present, absent, opt_text, held, unknown, empty_event, log, spare, tail)
XBUFFER_RECORD(pt::Plain, a, text, blob)
XBUFFER_REGISTER_SCHEMA_NAME(pt::Root, "test.portable.root")
XBUFFER_REGISTER_SCHEMA_NAME(pt::Plain, "test.portable.plain")

// A slice of a record that cuts a multi-byte value is refused (the shared
// delta's big-endian reversal checks each of its slices with this).
using ScalarsCodec = xbuffer::detail::portable_codec<pt::Scalars>;
static_assert(ScalarsCodec::slice_is_whole(0, sizeof(pt::Scalars)));
static_assert(ScalarsCodec::slice_is_whole(offsetof(pt::Scalars, u16), offsetof(pt::Scalars, u64) - offsetof(pt::Scalars, u16)));
static_assert(!ScalarsCodec::slice_is_whole(offsetof(pt::Scalars, u16) + 1, offsetof(pt::Scalars, u64) - offsetof(pt::Scalars, u16) - 1));
static_assert(!ScalarsCodec::slice_is_whole(offsetof(pt::Scalars, u32), offsetof(pt::Scalars, u64) - offsetof(pt::Scalars, u32) + 2));

namespace {
using Bytes = std::vector<std::byte>;

Bytes bytes_of(const std::string& s) {
    Bytes out(s.size());
    std::memcpy(out.data(), s.data(), s.size());
    return out;
}

std::uint32_t le32(const Bytes& b, std::size_t at) {
    return std::uint32_t(std::to_integer<std::uint8_t>(b[at])) |
           (std::uint32_t(std::to_integer<std::uint8_t>(b[at + 1])) << 8) |
           (std::uint32_t(std::to_integer<std::uint8_t>(b[at + 2])) << 16) |
           (std::uint32_t(std::to_integer<std::uint8_t>(b[at + 3])) << 24);
}
void put_le32(Bytes& b, std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b[at + i] = std::byte(static_cast<std::uint8_t>(v >> (8 * i)));
}

// [at, at + n) of `r` is [at, at + n) of `w` reversed.
bool reversed(const Bytes& w, const Bytes& r, std::size_t at, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i)
        if (r[at + i] != w[at + n - 1 - i]) return false;
    return true;
}
bool same(const Bytes& w, const Bytes& r, std::size_t at, std::size_t n) {
    return std::memcmp(w.data() + at, r.data() + at, n) == 0;
}

// The block a little-endian head at `head` of wire `w` points to.
std::size_t block_of(const Bytes& w, std::size_t head) {
    return head + static_cast<std::size_t>(static_cast<std::int32_t>(le32(w, head)));
}

template <class T>
Bytes reverse_copy(const Bytes& in, std::endian from) {
    Bytes out = in;
    xo::XStatus s = portable::detail::reverse_image<T>(out, from);
    CHECK(s);
    if (!s) std::fprintf(stderr, "  reverse_image: %s\n", s.error().message.c_str());
    return out;
}

std::string text(std::mt19937_64& rng, std::size_t n) {
    std::string s(n, ' ');
    for (auto& c : s) c = static_cast<char>('a' + rng() % 26);
    return s;
}

void fill(pt::Root& r, std::mt19937_64& rng, int round) {
    r.s.u8 = 0xA5;
    r.s.u16 = 0x1122;
    r.s.u32 = 0x33445566u;
    r.s.u64 = 0x778899AABBCCDDEEull;
    r.s.i16 = -2;
    r.s.i32 = -300000;
    r.s.i64 = -5000000000ll;
    r.s.f32 = 1.5f;
    r.s.f64 = -2.25;
    r.s.flag = true;
    r.s.raw = std::byte{0x7E};
    r.s.ch = 'q';
    r.s.small = pt::Small::c;
    r.s.wide = pt::Wide::y;
    r.s.big = pt::Big::p;
    r.s.arr = {0x0102, 0x0304, 0x0506};
    r.s.grid[0] = 0x0A0B0C0D;
    r.s.grid[1] = -1;
    r.inline_text = "short";
    r.heap_text = "a string that does not fit inline " + std::to_string(round);
    r.empty_text = "";
    for (int i = 0; i < 9 + round; ++i) r.words.push_back(0x01020304u * std::uint32_t(i + 1));
    r.words.pop_back();   // leaves its bytes in the slack
    for (int i = 0; i < 13; ++i) r.bytes.push_back(static_cast<std::uint8_t>(i * 7));
    for (int i = 0; i < 4; ++i) r.labels.emplace_back(text(rng, i % 2 ? 4 : 24));
    for (int i = 0; i < 6; ++i) r.keys.insert(std::int64_t(rng() % 100000) - 50000);
    for (int i = 0; i < 5; ++i) r.names[static_cast<std::uint16_t>(rng() % 1000)] = text(rng, 3 + i * 5);
    for (int i = 0; i < 3; ++i) {
        auto& row = r.nested.emplace_back();
        for (int j = 0; j <= i * 3; ++j) row.push_back(static_cast<std::uint16_t>(rng()));
    }
    for (int i = 0; i < 3; ++i) {
        auto& item = r.items.emplace_back();
        item.id = static_cast<std::uint32_t>(rng());
        item.name = text(rng, i == 1 ? 6 : 18);
        for (int j = 0; j < 4; ++j) item.stats.push_back(static_cast<std::uint16_t>(rng()));
    }
    // A fourth item, popped: its bytes stay in the slack, heads naming blocks
    // that are free now.
    auto& gone = r.items.emplace_back();
    gone.id = 0x0BADF00Du;
    gone.name = text(rng, 30);
    for (int j = 0; j < 5; ++j) gone.stats.push_back(static_cast<std::uint16_t>(rng()));
    r.items.pop_back();
    r.present = 0xCAFEBABEu;
    r.absent.reset();
    r.opt_text = text(rng, 20);
    r.held.emplace<pt::Vec3>(pt::Vec3{1.0f, 2.0f, 3.0f});
    r.empty_event = pt::Event{};
    r.log.push_back(pt::Event{});
    r.log.back().emplace<std::uint64_t>(0x1122334455667788ull);
    r.log.push_back(pt::Event{});
    r.log.back().emplace<std::uint16_t>(static_cast<std::uint16_t>(0xBEEF));
    r.tail = 0xDEADBEEFu;
}

// A root with free blocks: built, then shrunk and partly rebuilt so the
// directory holds several sizes.
xo::XBuffer<pt::Root> churned(std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    auto buffer = xo::XBuffer<pt::Root>::create(
        64 * 1024, xo::XUntypedBuffer::maximum_capacity(16u << 20).with_growth(xo::XGrowPolicy::Automatic));
    for (int round = 0; round < 3; ++round) {
        CHECK(buffer.edit([&](pt::Root& r) {
            fill(r, rng, round);
            if (round < 2) {
                r.heap_text = "";
                r.labels.clear();
                r.nested.pop_back();
                r.items.erase(r.items.begin());
                r.opt_text.reset();
            }
        }));
    }
    return buffer;
}

// An unknown index (a later version's alternative) in r.unknown: set in the
// wire's bytes, since no program here writes one.
std::size_t unknown_event_at() {
    return xo::XWIRE_PAYLOAD_BEGIN + offsetof(pt::Root, unknown);
}

void test_layout() {
    auto buffer = churned(11);
    auto saved = portable::try_save_verified(buffer, xo::XSaveOptions{xo::XWireEmission::dense});
    CHECK(saved);
    Bytes w = bytes_of(*saved);
    // The unknown alternative: index 9, bytes 01..10 in the storage.
    const std::size_t ev = unknown_event_at();
    for (std::size_t i = 0; i < 16; ++i) w[ev + i] = std::byte(static_cast<std::uint8_t>(i + 1));
    w[ev + pt::Event::storage_size] = std::byte{9};
    const Bytes r = reverse_copy<pt::Root>(w, std::endian::little);
    CHECK(r != w);

    // Header.
    CHECK(reversed(w, r, 0, 8) && reversed(w, r, 8, 8) && reversed(w, r, 16, 8));
    for (std::size_t at : {24u, 28u, 32u, 36u}) CHECK(reversed(w, r, at, 4));

    // Scalars (each by its size), arrays by element.
    const std::size_t s = xo::XWIRE_PAYLOAD_BEGIN + offsetof(pt::Root, s);
    CHECK(same(w, r, s + offsetof(pt::Scalars, u8), 1));
    CHECK(reversed(w, r, s + offsetof(pt::Scalars, u16), 2));
    CHECK(reversed(w, r, s + offsetof(pt::Scalars, u32), 4));
    CHECK(reversed(w, r, s + offsetof(pt::Scalars, u64), 8));
    CHECK(reversed(w, r, s + offsetof(pt::Scalars, i16), 2));
    CHECK(reversed(w, r, s + offsetof(pt::Scalars, i32), 4));
    CHECK(reversed(w, r, s + offsetof(pt::Scalars, i64), 8));
    CHECK(reversed(w, r, s + offsetof(pt::Scalars, f32), 4));
    CHECK(reversed(w, r, s + offsetof(pt::Scalars, f64), 8));
    CHECK(same(w, r, s + offsetof(pt::Scalars, flag), 1));
    CHECK(same(w, r, s + offsetof(pt::Scalars, raw), 1));
    CHECK(same(w, r, s + offsetof(pt::Scalars, ch), 1));
    CHECK(same(w, r, s + offsetof(pt::Scalars, small), 1));
    CHECK(reversed(w, r, s + offsetof(pt::Scalars, wide), 2));
    CHECK(reversed(w, r, s + offsetof(pt::Scalars, big), 8));
    for (std::size_t i = 0; i < 3; ++i) CHECK(reversed(w, r, s + offsetof(pt::Scalars, arr) + 2 * i, 2));
    for (std::size_t i = 0; i < 2; ++i) CHECK(reversed(w, r, s + offsetof(pt::Scalars, grid) + 4 * i, 4));

    // Strings: an inline one is 12 bytes left alone; a heap one has data
    // and size reversed, capacity (little-endian everywhere) and characters
    // kept.
    const std::size_t root = xo::XWIRE_PAYLOAD_BEGIN;
    const std::size_t inl = root + offsetof(pt::Root, inline_text);
    CHECK((le32(w, inl + 8) & 0x80000000u) != 0);
    CHECK(same(w, r, inl, 12));
    const std::size_t heap = root + offsetof(pt::Root, heap_text);
    CHECK((le32(w, heap + 8) & 0x80000000u) == 0 && le32(w, heap + 8) != 0);
    CHECK(reversed(w, r, heap, 4) && reversed(w, r, heap + 4, 4) && same(w, r, heap + 8, 4));
    CHECK(same(w, r, block_of(w, heap), le32(w, heap + 8) + 1));
    CHECK(same(w, r, root + offsetof(pt::Root, empty_text), 12));

    // Vectors: head words reversed; u32 elements reversed, slack included
    // (erase leaves old elements there); u8 elements kept.
    const std::size_t words = root + offsetof(pt::Root, words);
    for (std::size_t k = 0; k < 3; ++k) CHECK(reversed(w, r, words + 4 * k, 4));
    const std::size_t wb = block_of(w, words);
    const std::uint32_t wsize = le32(w, words + 4), wcap = le32(w, words + 8);
    CHECK(wcap > wsize);
    for (std::uint32_t i = 0; i < wcap; ++i) CHECK(reversed(w, r, wb + 4 * i, 4));
    const std::size_t bytes = root + offsetof(pt::Root, bytes);
    for (std::size_t k = 0; k < 3; ++k) CHECK(reversed(w, r, bytes + 4 * k, 4));
    CHECK(same(w, r, block_of(w, bytes), le32(w, bytes + 8)));

    // A vector of strings: each element head as a string.
    const std::size_t labels = root + offsetof(pt::Root, labels);
    const std::size_t lb = block_of(w, labels);
    for (std::uint32_t i = 0; i < le32(w, labels + 4); ++i) {
        const std::size_t h = lb + 12 * i;
        if (le32(w, h + 8) & 0x80000000u) CHECK(same(w, r, h, 12));
        else CHECK(reversed(w, r, h, 4) && reversed(w, r, h + 4, 4) && same(w, r, h + 8, 4));
    }
    // Set of i64, map of u16 -> string.
    const std::size_t keys = root + offsetof(pt::Root, keys);
    for (std::uint32_t i = 0; i < le32(w, keys + 4); ++i) CHECK(reversed(w, r, block_of(w, keys) + 8 * i, 8));
    const std::size_t names = root + offsetof(pt::Root, names);
    using Entry = xo::XKeyValue<std::uint16_t, xo::XString>;
    for (std::uint32_t i = 0; i < le32(w, names + 4); ++i) {
        const std::size_t e = block_of(w, names) + sizeof(Entry) * i;
        CHECK(reversed(w, r, e + offsetof(Entry, first), 2));
        const std::size_t h = e + offsetof(Entry, second);
        if (le32(w, h + 8) & 0x80000000u) CHECK(same(w, r, h, 12));
        else CHECK(reversed(w, r, h, 4) && reversed(w, r, h + 4, 4) && same(w, r, h + 8, 4));
    }
    // Nested vectors: every inner head and element.
    const std::size_t nested = root + offsetof(pt::Root, nested);
    for (std::uint32_t i = 0; i < le32(w, nested + 4); ++i) {
        const std::size_t h = block_of(w, nested) + 12 * i;
        for (std::size_t k = 0; k < 3; ++k) CHECK(reversed(w, r, h + 4 * k, 4));
        for (std::uint32_t j = 0; j < le32(w, h + 4); ++j) CHECK(reversed(w, r, block_of(w, h) + 2 * j, 2));
    }
    // Records in a vector.
    const std::size_t items = root + offsetof(pt::Root, items);
    for (std::uint32_t i = 0; i < le32(w, items + 4); ++i) {
        const std::size_t e = block_of(w, items) + sizeof(pt::Item) * i;
        CHECK(reversed(w, r, e + offsetof(pt::Item, id), 4));
        const std::size_t st = e + offsetof(pt::Item, stats);
        for (std::uint32_t j = 0; j < le32(w, st + 4); ++j) CHECK(reversed(w, r, block_of(w, st) + 2 * j, 2));
    }
    // The popped item in the slack: its own bytes reversed (id, heap string
    // head, stats head), the blocks its heads name not walked (they are on
    // the free stacks, whose first two words are reversed once).
    const std::uint32_t isize = le32(w, items + 4);
    CHECK(le32(w, items + 8) > isize);
    const std::size_t popped = block_of(w, items) + sizeof(pt::Item) * isize;
    CHECK(le32(w, popped + offsetof(pt::Item, id)) == 0x0BADF00Du);
    CHECK(reversed(w, r, popped + offsetof(pt::Item, id), 4));
    for (std::size_t k = 0; k < 2; ++k) CHECK(reversed(w, r, popped + offsetof(pt::Item, name) + 4 * k, 4));
    CHECK(same(w, r, popped + offsetof(pt::Item, name) + 8, 4));
    for (std::size_t k = 0; k < 3; ++k) CHECK(reversed(w, r, popped + offsetof(pt::Item, stats) + 4 * k, 4));
    // Optionals: state bytes kept, the value reversed whatever the state.
    const std::size_t present = root + offsetof(pt::Root, present);
    CHECK(same(w, r, present, 4) && reversed(w, r, present + 4, 4));
    const std::size_t absent = root + offsetof(pt::Root, absent);
    CHECK(same(w, r, absent, 4) && reversed(w, r, absent + 4, 4));
    // Variants: the held Vec3's floats reversed, the index kept; an unknown
    // index and an empty one leave the storage alone.
    const std::size_t held = root + offsetof(pt::Root, held);
    for (std::size_t k = 0; k < 3; ++k) CHECK(reversed(w, r, held + 4 * k, 4));
    CHECK(same(w, r, held + 12, sizeof(pt::Event) - 12));
    CHECK(same(w, r, ev, sizeof(pt::Event)));
    CHECK(same(w, r, root + offsetof(pt::Root, empty_event), sizeof(pt::Event)));
    const std::size_t log = block_of(w, root + offsetof(pt::Root, log));
    CHECK(reversed(w, r, log, 8) && same(w, r, log + 8, sizeof(pt::Event) - 8));
    CHECK(reversed(w, r, log + sizeof(pt::Event), 2) &&
          same(w, r, log + sizeof(pt::Event) + 2, sizeof(pt::Event) - 2));
    // Spare bytes kept; the u32 after them reversed.
    CHECK(same(w, r, root + offsetof(pt::Root, spare), 8));
    CHECK(reversed(w, r, root + offsetof(pt::Root, tail), 4));

    // The free directory and each free block's first two words reversed,
    // its body kept.
    const std::uint32_t dir = le32(w, 32);
    CHECK(dir != 0);
    if (dir != 0) {
        const std::uint32_t n = le32(w, dir), cap = le32(w, dir + 4);
        CHECK(n >= 2);
        for (std::uint32_t k = 0; k < 2 + 2 * cap; ++k) CHECK(reversed(w, r, dir + 4 * k, 4));
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint32_t size = le32(w, dir + 8 + 8 * i);
            for (std::uint32_t b = le32(w, dir + 12 + 8 * i); b != 0; b = le32(w, b)) {
                CHECK(reversed(w, r, b, 4) && reversed(w, r, b + 4, 4));
                CHECK(same(w, r, b + 8, size - 8));
            }
        }
    }

    // A root of byte-sized fields: only the header changes.
    auto plain = xo::XBuffer<pt::Plain>::create();
    CHECK(plain.edit([](pt::Plain& p) {
        p.a = 3;
        std::memcpy(p.text, "abcdef", 7);
        for (int i = 0; i < 20; ++i) p.blob.push_back(std::byte(static_cast<std::uint8_t>(i)));
    }));
    auto ps = portable::try_save_verified(plain, xo::XSaveOptions{xo::XWireEmission::dense});
    CHECK(ps);
    const Bytes pw = bytes_of(*ps);
    const Bytes pr = reverse_copy<pt::Plain>(pw, std::endian::little);
    CHECK(same(pw, pr, 40, 8));
    const std::size_t blob = 40 + offsetof(pt::Plain, blob);
    for (std::size_t k = 0; k < 3; ++k) CHECK(reversed(pw, pr, blob + 4 * k, 4));
    CHECK(same(pw, pr, blob + 12, pw.size() - blob - 12));
}

template <class T>
void check_identity(const Bytes& w) {
    const Bytes r = reverse_copy<T>(w, std::endian::little);
    const Bytes back = reverse_copy<T>(r, std::endian::big);
    CHECK(back == w);
}

void test_identity() {
    for (std::uint64_t seed = 1; seed <= 20; ++seed) {
        auto buffer = churned(seed);
        auto dense = portable::try_save_verified(buffer, xo::XSaveOptions{xo::XWireEmission::dense});
        CHECK(dense);
        check_identity<pt::Root>(bytes_of(*dense));
        for (std::uint32_t slack : {0u, 8u}) {
            auto compact = portable::try_save_compact(buffer, xo::XCompactOptions{slack});
            CHECK(compact);
            check_identity<pt::Root>(bytes_of(*compact));
        }
    }
}

void test_api() {
    auto buffer = churned(5);
    for (auto emission : {xo::XWireEmission::dense, xo::XWireEmission::automatic, xo::XWireEmission::free_runs}) {
        auto wire = portable::try_save_verified(buffer, xo::XSaveOptions{emission});
        CHECK(wire);
        auto loaded = portable::try_load<pt::Root>(*wire);
        CHECK(loaded);
        if (!loaded) {
            std::fprintf(stderr, "  try_load: %s\n", loaded.error().message.c_str());
            continue;
        }
        auto again = portable::try_save_verified(*loaded, xo::XSaveOptions{xo::XWireEmission::dense});
        auto first = portable::try_save_verified(buffer, xo::XSaveOptions{xo::XWireEmission::dense});
        CHECK(again && first);
        // A compact form loads as the same contents in a new layout: its
        // own re-save is the same bytes; the other forms load as the image.
        if (emission == xo::XWireEmission::automatic) {
            auto compact_again = portable::try_save_compact(*loaded);
            CHECK(compact_again);
        } else {
            CHECK(*again == *first);
        }
        // A loaded buffer reads the same values.
        const pt::Root& a = buffer.plain_root();
        const pt::Root& b = loaded->plain_root();
        CHECK(a.s.u64 == b.s.u64 && a.s.f64 == b.s.f64 && a.s.wide == b.s.wide && a.s.big == b.s.big);
        CHECK(a.heap_text.view() == b.heap_text.view() && a.inline_text.view() == b.inline_text.view());
        CHECK(a.words.size() == b.words.size() && a.words.back() == b.words.back());
        CHECK(a.names.size() == b.names.size() && a.keys.size() == b.keys.size());
        CHECK(*b.present == 0xCAFEBABEu && !b.absent.has_value());
        CHECK(b.held.get_if<pt::Vec3>() && b.held.get_if<pt::Vec3>()->z == 3.0f);
        CHECK(a.tail == b.tail);
    }
    auto compact = portable::try_save_compact(buffer);
    CHECK(compact);
    auto from_compact = portable::try_load<pt::Root>(*compact);
    CHECK(from_compact);
    if (from_compact) {
        auto again = portable::try_save_compact(*from_compact);
        CHECK(again && *again == *compact);
    }

    // On a little-endian host the conversions do nothing and every call is
    // the core's.
    if constexpr (portable::host_is_wire_order) {
        auto core = buffer.try_save_verified(xo::XSaveOptions{xo::XWireEmission::dense});
        auto ported = portable::try_save_verified(buffer, xo::XSaveOptions{xo::XWireEmission::dense});
        CHECK(core && ported && *core == *ported);
        std::string copy = *core;
        CHECK(portable::to_wire<pt::Root>(copy) && copy == *core);
        Bytes b = bytes_of(copy);
        CHECK(portable::to_host<pt::Root>(b) && b == bytes_of(*core));
    }

    // peek reads the little-endian header on every host.
    auto wire = portable::try_save_verified(buffer);
    CHECK(wire);
    const auto peek = portable::peek_wire_fingerprint(*wire);
    CHECK(peek && peek.fingerprint == xo::wire_fingerprint_v<pt::Root>);
    CHECK(!portable::peek_wire_fingerprint(std::string("XO")));

    // Handshake round trip.
    const std::string hello = portable::make_schema_hello<pt::Root>("client", xo::XSchemaRole::client);
    CHECK(portable::peek_wire_fingerprint(hello).fingerprint == xo::wire_fingerprint_v<xo::XSchemaHello>);
    std::string ack;
    auto accepted = portable::accept_schema_hello<pt::Root>(hello, ack, "server");
    CHECK(accepted.valid && accepted.accepted() && accepted.label == "client");
    CHECK(portable::read_schema_ack<pt::Root>(ack));
    std::string ack2;
    auto refused = portable::accept_schema_hello<pt::Plain>(hello, ack2, "server");
    CHECK(refused.valid && !refused.accepted());
    CHECK(!portable::read_schema_ack<pt::Root>(ack2));
}

void test_densify() {
    auto buffer = churned(3);
    auto dense = portable::try_save_verified(buffer, xo::XSaveOptions{xo::XWireEmission::dense});
    CHECK(dense);
    const Bytes w = bytes_of(*dense);
    // A sparse wire made by hand: the body of the largest free block left
    // out (it loads as zeros).
    const std::uint32_t dir = le32(w, 32), used = le32(w, 24);
    CHECK(dir != 0);
    if (dir == 0) return;
    std::uint32_t best = 0, best_size = 0;
    for (std::uint32_t i = 0; i < le32(w, dir); ++i) {
        const std::uint32_t size = le32(w, dir + 8 + 8 * i), head = le32(w, dir + 12 + 8 * i);
        if (head != 0 && size > best_size) { best = head; best_size = size; }
    }
    CHECK(best_size >= 16);
    if (best_size < 16) return;
    const std::uint32_t gap_at = best + 8, gap_end = best + best_size;
    for (std::uint32_t i = gap_at; i < gap_end; ++i) CHECK(w[i] == std::byte{0});
    Bytes sparse(w.begin(), w.begin() + 40);
    put_le32(sparse, 28, 2);
    sparse.resize(40 + 16);
    put_le32(sparse, 40, 40);
    put_le32(sparse, 44, gap_at - 40);
    put_le32(sparse, 48, gap_end);
    put_le32(sparse, 52, used - gap_end);
    sparse.insert(sparse.end(), w.begin() + 40, w.begin() + gap_at);
    sparse.insert(sparse.end(), w.begin() + gap_end, w.end());
    auto image = portable::densify(sparse);
    CHECK(image && *image == w);
    auto loaded = portable::try_load<pt::Root>(std::span<const std::byte>(sparse));
    CHECK(loaded);
    if (loaded) {
        auto again = portable::try_save_verified(*loaded, xo::XSaveOptions{xo::XWireEmission::dense});
        CHECK(again && bytes_of(*again) == w);
    }
    // A dense wire densifies to itself; a bad table does not.
    auto self = portable::densify(w);
    CHECK(self && *self == w);
    Bytes bad = sparse;
    put_le32(bad, 48, gap_at - 8);  // overlaps the first extent
    CHECK(!portable::densify(bad));
    Bytes short_wire = sparse;
    short_wire.pop_back();
    CHECK(!portable::densify(short_wire));
    // A sparse wire from the core's free-run emission (little-endian hosts
    // emit one when a run of free blocks is long enough).
    auto runs = portable::try_save_verified(buffer, xo::XSaveOptions{xo::XWireEmission::free_runs});
    CHECK(runs);
    auto dense_runs = portable::densify(bytes_of(*runs));
    CHECK(dense_runs && *dense_runs == w);
}

template <class T>
xo::XErrc reverse_code(Bytes b, std::endian from = std::endian::little) {
    return portable::detail::reverse_image<T>(b, from).code();
}

void test_reject() {
    auto buffer = churned(7);
    auto dense = portable::try_save_verified(buffer, xo::XSaveOptions{xo::XWireEmission::dense});
    CHECK(dense);
    const Bytes w = bytes_of(*dense);
    CHECK(reverse_code<pt::Root>(w) == xo::XErrc::ok);
    CHECK(reverse_code<pt::Root>(Bytes(w.begin(), w.begin() + 39)) == xo::XErrc::truncated);
    Bytes b = w;
    b[0] = std::byte{'Y'};
    CHECK(reverse_code<pt::Root>(b) == xo::XErrc::bad_magic);
    // The same bytes read in the other order are not an image.
    CHECK(reverse_code<pt::Root>(w, std::endian::big) == xo::XErrc::bad_magic);
    b = w;
    b[2] = std::byte{2};
    CHECK(reverse_code<pt::Root>(b) == xo::XErrc::unsupported_version);
    CHECK(reverse_code<pt::Plain>(w) == xo::XErrc::schema_mismatch);
    b = w;
    put_le32(b, 28, 1);
    CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_argument);
    CHECK(!portable::to_host<pt::Root>(b) || portable::host_is_wire_order);
    CHECK(reverse_code<pt::Root>(Bytes(w.begin(), w.end() - 8)) == xo::XErrc::size_mismatch);
    b = w;
    put_le32(b, 24, 40);
    CHECK(reverse_code<pt::Root>(b) == xo::XErrc::size_mismatch);

    const std::size_t root = xo::XWIRE_PAYLOAD_BEGIN;
    const std::size_t words = root + offsetof(pt::Root, words);
    // A block past the image.
    b = w;
    put_le32(b, words, std::uint32_t(w.size()));
    CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
    // A block before offset 40 (the header).
    b = w;
    put_le32(b, words, std::uint32_t(-std::int32_t(words)));
    CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
    // An unaligned block.
    b = w;
    put_le32(b, words, le32(w, words) + 4);
    CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
    // Size above capacity.
    b = w;
    put_le32(b, words + 4, le32(w, words + 8) + 1);
    CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
    // A capacity whose block runs past the image.
    b = w;
    put_le32(b, words + 8, 0x10000000u);
    CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
    // Two heads on one block: `items`'s first stats vector pointed at
    // `words`'s block (both reversible).
    b = w;
    const std::size_t item0 = block_of(w, root + offsetof(pt::Root, items));
    const std::size_t stats = item0 + offsetof(pt::Item, stats);
    put_le32(b, stats, std::uint32_t(std::int32_t(block_of(w, words)) - std::int32_t(stats)));
    CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
    // A head inside the root's own block.
    b = w;
    put_le32(b, words, std::uint32_t(std::int32_t(root) - std::int32_t(words)));
    put_le32(b, words + 8, 2);
    put_le32(b, words + 4, 1);
    CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
    // A cycle: the first inner vector of `nested` names the block that holds
    // it (wire admission refuses recursive types, so a cycle takes a head
    // whose block contains the head). Also one that names its own outer
    // vector's block as a block of u16.
    const std::size_t nested = root + offsetof(pt::Root, nested);
    const std::size_t inner0 = block_of(w, nested);
    b = w;
    put_le32(b, inner0, 0);  // data_delta 0: the head's own address
    put_le32(b, inner0 + 4, 1);
    put_le32(b, inner0 + 8, 6);
    CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
    b = w;
    const std::size_t inner1 = inner0 + 12;
    put_le32(b, inner1, std::uint32_t(std::int32_t(inner0) - std::int32_t(inner1)));
    CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);

    // The free state.
    const std::uint32_t dir = le32(w, 32);
    CHECK(dir != 0);
    if (dir != 0) {
        b = w;
        put_le32(b, 32, std::uint32_t(w.size()));
        CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
        b = w;
        put_le32(b, 32, 36);
        CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
        b = w;
        put_le32(b, dir + 4, 0x10000000u);  // cap past the image
        CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
        b = w;
        put_le32(b, dir, le32(w, dir + 4));  // n == cap
        CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
        // A stack that loops: its first block links to itself.
        std::uint32_t head = 0;
        for (std::uint32_t i = 0; i < le32(w, dir) && head == 0; ++i) head = le32(w, dir + 12 + 8 * i);
        CHECK(head != 0);
        b = w;
        put_le32(b, head, head);
        CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
        // A free block that is also a live one.
        b = w;
        put_le32(b, head, std::uint32_t(block_of(w, words)));
        CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
        // A size of 0.
        b = w;
        put_le32(b, dir + 8, 0);
        CHECK(reverse_code<pt::Root>(b) == xo::XErrc::invalid_payload);
    }

    // Random corruption: no crash, no read outside the image (checked by
    // the sanitizer builds), and what converts converts back.
    std::mt19937_64 rng(99);
    for (int i = 0; i < 20000; ++i) {
        b = w;
        for (int k = 0; k < 1 + int(rng() % 4); ++k) b[rng() % b.size()] = std::byte(static_cast<std::uint8_t>(rng()));
        Bytes r = b;
        if (portable::detail::reverse_image<pt::Root>(r, std::endian::little)) {
            Bytes back = r;
            CHECK(portable::detail::reverse_image<pt::Root>(back, std::endian::big));
            CHECK(back == b);
        }
    }
}
} // namespace

int main() {
    test_layout();
    test_identity();
    test_api();
    test_densify();
    test_reject();
    if (g_failures != 0) {
        std::fprintf(stderr, "test_portable: %d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("test_portable: OK\n");
    return 0;
}
