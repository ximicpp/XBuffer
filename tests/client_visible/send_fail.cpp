// Must not compile: a send of an XBUFFER_CLIENT_VISIBLE type that could carry
// old memory to a client (docs/DEPLOYMENT.md section 4.1). One case per build,
// chosen by CLIENT_VISIBLE_FAIL_<CASE>; tests/CMakeLists.txt checks each
// diagnostic. The sends that compile are in tests/test_client_visible.cpp.
#undef XBUFFER_SCRUB
#if defined(CLIENT_VISIBLE_FAIL_RECORD_SCRUBBED) || defined(CLIENT_VISIBLE_FAIL_RECORD_IMAGE)
#define XBUFFER_SCRUB 1
#else
#define XBUFFER_SCRUB 0
#endif
#include "../../xbuffer.hpp"

#include <cstdint>
#include <span>
#include <string>

using namespace xbuffer;

struct Unit {
    std::uint64_t id{};
    XString name;
    XSpare<4> spare{};
};
struct Hit { std::uint32_t amount{}; std::uint8_t kind{}; };   // 3 bytes no field covers
struct View {
    std::uint64_t tick{};
    XVector<Unit> units;
#if defined(CLIENT_VISIBLE_FAIL_RECORD) || defined(CLIENT_VISIBLE_FAIL_RECORD_SCRUBBED) || \
    defined(CLIENT_VISIBLE_FAIL_RECORD_IMAGE)
    XVector<Hit> hits;
#elif defined(CLIENT_VISIBLE_FAIL_ALTERNATIVE)
    XVector<XVariant<Hit, std::uint32_t>> hits;
#elif defined(CLIENT_VISIBLE_FAIL_ENTRY)
    XMap<std::uint32_t, std::uint64_t> hits;                    // 4 bytes between key and value
#else
    XVector<std::uint32_t> hits;
#endif
};
XBUFFER_RECORD(Unit, id, name, spare)
XBUFFER_RECORD(Hit, amount, kind)
XBUFFER_RECORD(View, tick, units, hits)
XBUFFER_REGISTER_SCHEMA_NAME(View, "test.client_visible_fail.View")
XBUFFER_CLIENT_VISIBLE(View)

int main() {
    auto view = XBuffer<View>::create(4096);
    std::string out;
#if defined(CLIENT_VISIBLE_FAIL_SAVE)
    out = view.save_verified();
#elif defined(CLIENT_VISIBLE_FAIL_SAVE_INTO) || defined(CLIENT_VISIBLE_FAIL_RECORD_IMAGE)
    view.save_verified_into(out);
#elif defined(CLIENT_VISIBLE_FAIL_BORROW)
    return view.borrow_wire().has_value();
#elif defined(CLIENT_VISIBLE_FAIL_DELTA)
    XDeltaBaseline sent;
    view.save_delta_into(out, sent);
#elif defined(CLIENT_VISIBLE_FAIL_DELTA_SPAN)
    XDeltaBaseline sent;
    char room[4096];
    return static_cast<int>(view.save_delta_into(std::span<char>(room), sent));
#else   // RECORD, RECORD_SCRUBBED, ALTERNATIVE, ENTRY: these stop save_compact too
    view.save_compact_into(out);
#endif
    return static_cast<int>(out.size());
}
