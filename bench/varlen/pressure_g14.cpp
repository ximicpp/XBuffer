// Untimed prefix and exhaustion comparisons on all revisions. Never retain
// references into a previous image across a proxy write.
#include <cstddef>
// Inject counters only into disposable copies of the headers.
static std::size_t layouts, layout_bytes, replacements, replacement_bytes;
#include "xbuffer.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

using namespace xbuffer;
using U = std::uint32_t;
struct Pressure { XVector<XString> fields; };
XBUFFER_RECORD(Pressure, fields)
XBUFFER_REGISTER_SCHEMA_NAME(Pressure, "sample.pressure")
using B = XBuffer<Pressure>;

static void check(bool ok) { if (!ok) std::abort(); }

static void run(bool skew, bool bounded) {
    constexpr U limit = 49152;
#ifdef TEST_STABLE
    trim_stable_cache();
    auto b = B::create(256, stable(bounded ? limit : 4 * 1024 * 1024 - 64));
#else
    auto b = bounded ? B::create(256, maximum_capacity(limit)) : B::create(256);
#endif
    auto v = b.root().fields();
    check(v.reserve(9));
    for (int k = 0; k < 9; ++k) check(v.emplace_back().valid());
    std::string expected[9], chunks[9];
    layouts = layout_bytes = replacements = replacement_bytes = 0;
    for (int k = 0; k < 9; ++k) chunks[k].assign(31, char('a' + k));
    U local = 0, moved = 0, copied = 0, whole = 0, grows = 0, epochs = 0, pages = 0;
    for (U j = 0; j < 8192; ++j) {
        const U i = !skew ? j % 9 : (j % 5 ? 0 : 1 + (j / 5) % 8);
        const auto base = reinterpret_cast<std::uintptr_t>(b.raw().data());
        const auto prev = b.raw().epoch();
        const auto previous_layouts = layouts;
        const auto used = b.raw().arena()->used_end;
        const auto size = b.raw().get_size(), open = b.raw().accessible_bytes();
        auto offset = [&](U k) {
            return reinterpret_cast<std::uintptr_t>(b.plain_root().fields[k].data()) -
                   reinterpret_cast<std::uintptr_t>(b.raw().data());
        };
        const auto at = offset(i);
        const auto len = expected[i].size();
        const bool ok = v[i].append(chunks[i]);
        const bool relocated = base != reinterpret_cast<std::uintptr_t>(b.raw().data());
        if (relocated) { ++moved; whole += used; }
        if (prev != b.raw().epoch()) ++epochs;
        grows += size < b.raw().get_size();
        pages += open < b.raw().accessible_bytes();
#ifdef TEST_STABLE
        check(moved == 0 && epochs == 0);
#endif
        if (ok) {
            expected[i] += chunks[i];
            if (len && layouts == previous_layouts && at != offset(i)) {
                ++local;
                copied += static_cast<U>(len);
            }
        } else {
            check(bounded && b.error() != XErrc::ok);
        }
        const U count = j + U(ok);
        if (ok && count != 400 && count != 1024 && count != 8192) continue;
        for (U k = 0; k < 9; ++k) check(b.plain_root().fields[k].view() == expected[k]);
        check(replacements == moved && replacement_bytes == whole && epochs == layouts + moved);
        std::printf("%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%zu,%zu,%zu,%zu,%zu\n",
                    unsigned(bounded), unsigned(skew), unsigned(!ok), count, count * 31, grows, pages,
                    moved, whole, epochs, local, copied, b.raw().arena()->used_end, b.raw().arena()->free_bytes,
                    b.raw().get_size(), b.raw().accessible_bytes(), b.raw().reserved_bytes(), layouts, layout_bytes);
        if (!ok) { b.clear_error(); check(bool(b.try_save_verified())); return; }
    }
    check(!bounded && b.ok() && bool(b.try_save_verified()));
}

int main() {
    for (bool skew : {false, true}) for (bool bounded : {false, true}) run(skew, bounded);
}
