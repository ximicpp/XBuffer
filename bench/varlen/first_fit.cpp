// Compare complete used images across revisions. No instrumentation or timing.
#include "xbuffer.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace xbuffer;
using U = std::uint32_t;
struct Fit {
    XString old, guard, target;
    XVector<U> numbers;
};
XBUFFER_RECORD(Fit, old, guard, target, numbers)
XBUFFER_REGISTER_SCHEMA_NAME(Fit, "layout.Fit")

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d\n", __LINE__); std::abort(); } } while (0)

static void probe(std::FILE* images, U hole, U bytes, U path) {
    auto b = XBuffer<Fit>::create(32768, stable(32768));
    const auto* base = b.raw().data();
    auto root = b.root();
    const auto& r = b.plain_root();
    // First retirement leaves the directory at the end of the old block.
    CHECK(root.old().assign(std::string(hole + 71, 'a')));
    const auto previous = r.old.data() - base;
    CHECK(root.guard().assign(std::string(64, 'g')));
    CHECK(root.old().assign(std::string(hole + 255, 'b')));
    CHECK(b.raw().free_block_bytes() == hole);
    const U used = b.raw().arena()->used_end;
    std::ptrdiff_t at;
    if (path == 0) {
        const std::string value(bytes - 1, 'x');
        CHECK(root.target().assign(value) && r.target.view() == value);
        at = r.target.data() - base;
    } else {
        const U n = bytes / sizeof(U);
        if (path == 1) CHECK(root.numbers().reserve(n));
        else CHECK(b.edit([&](Fit& rec) { rec.numbers.reserve(n); }));
        CHECK(r.numbers.capacity() == n && r.numbers.empty());
        at = reinterpret_cast<const char*>(r.numbers.data()) - base;
    }
    const bool fits = hole >= bytes;
    CHECK(b.ok() && base == b.raw().data());
    CHECK(at == (fits ? previous : used));
    CHECK(b.raw().arena()->used_end == used + (fits ? 0 : bytes));
    CHECK(b.raw().free_block_bytes() == (fits ? hole - bytes : hole));
    CHECK(r.guard.view() == std::string(64, 'g') && b.try_save_verified());
    const U length = b.raw().arena()->used_end;
    CHECK(std::fwrite(&length, sizeof(length), 1, images) == 1);
    CHECK(std::fwrite(base, 1, length, images) == length);
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    std::FILE* images = nullptr;
    CHECK(!fopen_s(&images, argv[1], "wb"));
    U cases = 0;
    for (U path : {0u, 1u, 2u}) {
        for (U k = 0; k <= 40; ++k) {
            const U hole = k <= 32 ? k * 8 : (k - 32) * 1024;
            for (U bytes = 16; bytes <= 256; bytes += 8) {
                probe(images, hole, bytes, path);
                ++cases;
            }
            if (k > 32) {
                for (U bytes : {hole - 8, hole, hole + 8}) {
                    probe(images, hole, bytes, path);
                    ++cases;
                }
            }
        }
    }
    CHECK(std::fclose(images) == 0);
    std::printf("%u verified\n", cases);
}
