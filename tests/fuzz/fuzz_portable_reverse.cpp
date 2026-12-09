// libFuzzer target for contrib/portable's byte-order conversion
// (contrib/portable/README.md). The first input byte picks one of six
// schemas (fixed arrays and enums, nested maps, nested vectors, optional
// values, one-of values, the handshake hello) and, in bit 7, the byte order
// the rest is in: 0 a little-endian wire, 1 a big-endian host's image. The
// rest goes through reverse_image as untrusted bytes:
//
//   - nothing is read or written outside the input (ASan) and no undefined
//     behaviour happens (UBSan);
//   - a conversion that succeeds converts back to the input byte for byte;
//   - when the conversion gives this host's order, the core's full check
//     (XBuffer<T>::try_load) runs on the result, and an accepted image
//     re-saves densely to the same bytes.
//
// Built as the fuzzer and, linked with replay_main.cpp, as
// fuzz_portable_reverse_replay (any compiler; --write-seeds writes the seed
// corpus: real images of each schema in both orders).
#include "../../contrib/portable/xbuffer_portable.hpp"  // first: it includes the library

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <random>
#include <string>
#include <vector>

namespace xo = xbuffer;
namespace portable = xbuffer::portable;

namespace pr {
enum class Color : std::uint8_t { red, green, blue };
enum class Rank : std::uint32_t { low = 1, high = 0x01020304 };
struct Cell {
    Color color{};
    std::uint8_t reserved[3]{};
    std::int32_t value{};
};
struct Fixed {
    std::uint64_t arr[3]{};
    Cell cells[2]{};
    Rank rank{};
    xo::XVector<Cell> grid;
    xo::XSet<std::int16_t> marks;
    xo::XVector<std::byte> blob;
};
struct Inner {
    xo::XString name;
    xo::XSet<std::uint32_t> tags;
    double score{};
};
struct Maps {
    xo::XMap<xo::XString, xo::XVector<xo::XString>> index;
    xo::XMap<std::uint64_t, Inner> by_id;
};
struct Deep {
    xo::XVector<xo::XVector<xo::XVector<std::uint16_t>>> cube;
    xo::XString text;
    bool flag{};
    float ratio{};
};
struct Opt {
    xo::XOptional<std::int64_t> level;
    xo::XOptional<bool> flag;
    xo::XOptional<xo::XString> name;
    xo::XOptional<Inner> inner;
    xo::XVector<xo::XOptional<std::int32_t>> marks;
    xo::XOptional<xo::XVector<std::uint16_t>> list;
};
struct Hit {
    std::int32_t amount{};
    std::uint16_t source{};
    Color color{};
    std::uint8_t crit{};
};
using Event = xo::XVariant<Hit, std::int64_t, Color, std::array<std::uint16_t, 3>, xo::XVariantSpare<16, 8>>;
struct Var {
    Event ev;
    xo::XVector<Event> log;
    xo::XVariant<std::uint8_t, double> small;
    xo::XOptional<xo::XVariant<std::int32_t, Cell>> last;
    xo::XSpare<4> spare;
    std::uint64_t tail{};
};
} // namespace pr
XBUFFER_RECORD(pr::Cell, color, reserved, value)
XBUFFER_RECORD(pr::Fixed, arr, cells, rank, grid, marks, blob)
XBUFFER_RECORD(pr::Inner, name, tags, score)
XBUFFER_RECORD(pr::Maps, index, by_id)
XBUFFER_RECORD(pr::Deep, cube, text, flag, ratio)
XBUFFER_RECORD(pr::Opt, level, flag, name, inner, marks, list)
XBUFFER_RECORD(pr::Hit, amount, source, color, crit)
XBUFFER_RECORD(pr::Var, ev, log, small, last, spare, tail)
XBUFFER_REGISTER_SCHEMA_NAME(pr::Fixed, "fuzz.portable.fixed")
XBUFFER_REGISTER_SCHEMA_NAME(pr::Maps, "fuzz.portable.maps")
XBUFFER_REGISTER_SCHEMA_NAME(pr::Deep, "fuzz.portable.deep")
XBUFFER_REGISTER_SCHEMA_NAME(pr::Opt, "fuzz.portable.optional")
XBUFFER_REGISTER_SCHEMA_NAME(pr::Var, "fuzz.portable.variant")

namespace {
using Bytes = std::vector<std::byte>;
constexpr std::size_t kLimit = std::size_t(1) << 22;
constexpr std::size_t kSchemas = 6;

[[noreturn]] void fail(const char* what) {
    std::fprintf(stderr, "fuzz_portable_reverse FAILED: %s\n", what);
    std::abort();
}

template <class T>
void check(const Bytes& input, std::endian from) {
    Bytes converted = input;
    if (!portable::detail::reverse_image<T>(converted, from)) return;
    const std::endian to = from == std::endian::little ? std::endian::big : std::endian::little;
    Bytes back = converted;
    if (!portable::detail::reverse_image<T>(back, to)) fail("a converted image does not convert back");
    if (back != input) fail("converting back does not give the input");
    if (to != std::endian::native) return;
    auto loaded = xo::XBuffer<T>::try_load(std::span<const std::byte>(converted),
                                           xo::XUntypedBuffer::maximum_capacity(kLimit));
    if (!loaded) return;
    auto saved = loaded->try_save_verified(xo::XSaveOptions{xo::XWireEmission::dense});
    if (!saved) fail("an accepted image does not save");
    if (saved->size() != converted.size() || std::memcmp(saved->data(), converted.data(), converted.size()) != 0)
        fail("an accepted image does not re-save to the same bytes");
}

std::string text(std::mt19937_64& rng, std::size_t max_len) {
    std::string s(rng() % (max_len + 1), ' ');
    for (auto& c : s) c = static_cast<char>('a' + rng() % 26);
    return s;
}

void edit(pr::Fixed& r, std::mt19937_64& rng) {
    r.arr[rng() % 3] = rng();
    r.cells[rng() % 2].value = std::int32_t(rng());
    r.rank = rng() % 2 ? pr::Rank::low : pr::Rank::high;
    if (!r.grid.empty() && rng() % 2) r.grid.pop_back();
    auto& c = r.grid.emplace_back();
    c.color = pr::Color(rng() % 3);
    c.value = std::int32_t(rng());
    r.marks.insert(std::int16_t(rng()));
    r.blob.resize(rng() % 64);
}
void edit(pr::Maps& r, std::mt19937_64& rng) {
    r.index[text(rng, 20)].emplace_back(text(rng, 20));
    auto& inner = r.by_id[rng() % 16];
    inner.name = text(rng, 30);
    inner.tags.insert(std::uint32_t(rng() % 100));
    inner.score = double(rng() % 1000) / 7.0;
    if (rng() % 3 == 0 && !r.by_id.empty()) r.by_id.erase(r.by_id.begin()->first);
}
void edit(pr::Deep& r, std::mt19937_64& rng) {
    if (r.cube.empty() || rng() % 3 == 0) r.cube.emplace_back();
    auto& plane = r.cube[rng() % r.cube.size()];
    if (plane.empty() || rng() % 2) plane.emplace_back();
    auto& row = plane[rng() % plane.size()];
    for (int i = int(rng() % 8); i > 0; --i) row.push_back(std::uint16_t(rng()));
    if (rng() % 4 == 0) row.clear();
    r.text = text(rng, 30);
    r.flag = rng() % 2;
    r.ratio = float(rng() % 100) / 3.0f;
}
void edit(pr::Opt& r, std::mt19937_64& rng) {
    if (rng() % 4 == 0) r.level.reset(); else r.level = std::int64_t(rng());
    if (rng() % 3 == 0) r.flag.reset(); else r.flag = rng() % 2 == 0;
    if (rng() % 3 == 0) r.name.reset(); else r.name = text(rng, 30);
    if (rng() % 4 == 0) {
        r.inner.reset();
    } else {
        auto& inner = r.inner.has_value() ? *r.inner : r.inner.emplace();
        inner.name = text(rng, 30);
        inner.tags.insert(std::uint32_t(rng() % 100));
    }
    xo::XOptional<std::int32_t> m;
    if (rng() % 2) m = std::int32_t(rng());
    r.marks.push_back(m);
    if (rng() % 4 == 0) {
        r.list.reset();
    } else {
        auto& list = r.list.has_value() ? *r.list : r.list.emplace();
        for (int i = int(rng() % 6); i > 0; --i) list.push_back(std::uint16_t(rng()));
    }
}
void set(pr::Event& e, std::mt19937_64& rng) {
    switch (rng() % 5) {
    case 0: e.reset(); break;
    case 1: e = pr::Hit{std::int32_t(rng()), std::uint16_t(rng()), pr::Color(rng() % 3), std::uint8_t(rng() % 2)}; break;
    case 2: e = std::int64_t(rng()); break;
    case 3: e = pr::Color(rng() % 3); break;
    default: {
        auto& a = e.emplace<std::array<std::uint16_t, 3>>();
        for (auto& x : a) x = std::uint16_t(rng());
        break;
    }
    }
}
void edit(pr::Var& r, std::mt19937_64& rng) {
    set(r.ev, rng);
    if (!r.log.empty() && rng() % 3 == 0) r.log.pop_back();
    set(r.log.emplace_back(), rng);
    if (rng() % 2) r.small = std::uint8_t(rng()); else r.small = double(rng() % 1000) / 7.0;
    if (rng() % 4 == 0) {
        r.last.reset();
    } else {
        auto& last = r.last.has_value() ? *r.last : r.last.emplace();
        if (rng() % 2) last = std::int32_t(rng());
        else last = pr::Cell{pr::Color(rng() % 3), {}, std::int32_t(rng())};
    }
    r.tail = rng();
}

template <class T>
Bytes image(std::mt19937_64& rng) {
    auto b = xo::XBuffer<T>::create(4096, xo::XUntypedBuffer::maximum_capacity(kLimit).with_growth(xo::XGrowPolicy::Automatic));
    for (int i = int(1 + rng() % 12); i > 0; --i) edit(b.plain_root(), rng);
    auto s = portable::try_save_verified(b, xo::XSaveOptions{xo::XWireEmission::dense});
    if (!s) fail("seed: save");
    Bytes out(s->size());
    std::memcpy(out.data(), s->data(), s->size());
    return out;
}
Bytes hello(std::mt19937_64& rng) {
    const std::string h = portable::make_schema_hello<pr::Fixed, pr::Maps, pr::Var>(text(rng, 40), xo::XSchemaRole::client);
    Bytes out(h.size());
    std::memcpy(out.data(), h.data(), h.size());
    return out;
}

void run(std::size_t schema, const Bytes& input, std::endian from) {
    switch (schema) {
    case 0: check<pr::Fixed>(input, from); break;
    case 1: check<pr::Maps>(input, from); break;
    case 2: check<pr::Deep>(input, from); break;
    case 3: check<pr::Opt>(input, from); break;
    case 4: check<pr::Var>(input, from); break;
    default: check<xo::XSchemaHello>(input, from); break;
    }
}

template <class T>
Bytes to_big(Bytes wire) {
    if (!portable::detail::reverse_image<T>(wire, std::endian::little)) fail("seed: reverse");
    return wire;
}

// Seeds: 10 images of each schema, as a little-endian wire and as a
// big-endian image. Returns the number written.
int write_seeds(const std::string& dir) {
    std::filesystem::create_directories(dir);
    std::mt19937_64 rng(20261208);
    int written = 0;
    for (int i = 0; i < 60; ++i) {
        const std::size_t schema = std::size_t(i) % kSchemas;
        Bytes le, be;
        switch (schema) {
        case 0: le = image<pr::Fixed>(rng); be = to_big<pr::Fixed>(le); break;
        case 1: le = image<pr::Maps>(rng); be = to_big<pr::Maps>(le); break;
        case 2: le = image<pr::Deep>(rng); be = to_big<pr::Deep>(le); break;
        case 3: le = image<pr::Opt>(rng); be = to_big<pr::Opt>(le); break;
        case 4: le = image<pr::Var>(rng); be = to_big<pr::Var>(le); break;
        default: le = hello(rng); be = to_big<xo::XSchemaHello>(le); break;
        }
        for (int order = 0; order < 2; ++order) {
            const Bytes& body = order == 0 ? le : be;
            run(schema, body, order == 0 ? std::endian::little : std::endian::big);
            const auto tag = static_cast<unsigned char>(schema | (order == 0 ? 0u : 0x80u));
            const auto path = dir + "/seed-" + std::to_string(i) + (order == 0 ? "-le" : "-be") + ".bin";
            std::FILE* f = std::fopen(path.c_str(), "wb");
            if (!f || std::fwrite(&tag, 1, 1, f) != 1 || std::fwrite(body.data(), 1, body.size(), f) != body.size() ||
                std::fclose(f) != 0)
                fail("cannot write a seed");
            ++written;
        }
    }
    return written;
}
} // namespace

extern "C" int XBufferFuzzWriteSeeds(const char* dir) {
    std::cout << "fuzz_portable_reverse: wrote " << write_seeds(dir) << " seeds to " << dir << "\n";
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) return 0;
    const std::size_t schema = std::size_t(data[0] & 0x7Fu) % kSchemas;
    const std::endian from = (data[0] & 0x80u) != 0 ? std::endian::big : std::endian::little;
    Bytes input(size - 1);
    if (size > 1) std::memcpy(input.data(), data + 1, size - 1);
    run(schema, input, from);
    return 0;
}
