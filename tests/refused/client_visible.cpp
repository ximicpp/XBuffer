// Must not compile: a send of an XBUFFER_CLIENT_VISIBLE type that could carry
// old memory to a client (docs/DEPLOYMENT.md section 4.1). One case per build,
// chosen by CASE_<case>; tests/CMakeLists.txt checks each
// diagnostic. The sends that compile are in tests/test_client_visible.cpp.
#undef XBUFFER_SCRUB
#if defined(CASE_record_scrubbed) || defined(CASE_record_image)
#define XBUFFER_SCRUB 1
#else
#define XBUFFER_SCRUB 0
#endif
#include "xbuffer.hpp"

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
#if defined(CASE_record) || defined(CASE_record_scrubbed) || \
    defined(CASE_record_image)
    XVector<Hit> hits;
#elif defined(CASE_alternative)
    XVector<XVariant<Hit, std::uint32_t>> hits;
#elif defined(CASE_entry)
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
#if defined(CASE_save)
    out = view.save_verified();
#elif defined(CASE_save_into) || defined(CASE_record_image)
    view.save_verified_into(out);
#elif defined(CASE_borrow)
    return view.borrow_wire().has_value();
#elif defined(CASE_delta)
    XDeltaBaseline sent;
    view.save_delta_into(out, sent);
#elif defined(CASE_delta_span)
    XDeltaBaseline sent;
    char room[4096];
    return static_cast<int>(view.save_delta_into(std::span<char>(room), sent));
#else   // RECORD, RECORD_SCRUBBED, ALTERNATIVE, ENTRY: these stop save_compact too
    view.save_compact_into(out);
#endif
    return static_cast<int>(out.size());
}
