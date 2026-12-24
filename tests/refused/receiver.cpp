// Must not compile: unchecked data and deltas from a client, and a write through a view.
#undef XBUFFER_CHECK_UPLINK
#define XBUFFER_CHECK_UPLINK 1   // the default, also in a build that turns it off
#include "../support/portable_first.hpp"   // contrib/portable first on a big-endian host
#include "xbuffer_receiver.hpp"

using namespace xbuffer;

struct Root {
    std::uint32_t x{};
    XVector<std::uint32_t> values;
};
struct Record { std::uint32_t x{}; };
XBUFFER_RECORD(Root, x, values)
XBUFFER_RECORD(Record, x)
XBUFFER_REGISTER_SCHEMA_NAME(Root, "test.refused.receiver")

struct Target {
    using tables = std::tuple<Record>;
    template <unsigned K> static constexpr bool keyed = false;
    Record rec;
    template <unsigned K> std::int64_t find(std::uint32_t id) { return id == 0 ? 0 : -1; }
    template <unsigned K> Record& record(std::int64_t) { return rec; }
};

int main() {
    XReceiver<XLink::from_client> rx(maximum_capacity(4096));
    [[maybe_unused]] auto buffer = XBuffer<Root>::create(4096, maximum_capacity(4096));
    const std::string wire;
#if defined(CASE_admit)
    return rx.reload<XCheck::admit>(buffer, wire) ? 0 : 1;
#elif defined(CASE_commit_admit)
    auto room = rx.prepare(buffer, 100);
    return room && rx.commit<XCheck::admit>(buffer, 100) ? 0 : 1;
#elif defined(CASE_view_admit)
    return rx.view<Root, XCheck::admit>(wire) ? 0 : 1;
#elif defined(CASE_delta)
    XDeltaCursor cursor;
    return rx.apply_delta(buffer, wire, cursor) ? 0 : 1;
#elif defined(CASE_sync)
    xsync::XSyncCursor cursor;
    Target target;
    return rx.apply_sync<XCheck::full>(std::string_view("XS"), cursor, target) ? 0 : 1;
#elif defined(CASE_view_write)
    // GCC and Clang quote this line, MSVC names its const errors (C2662, C3490, C3892).
    auto v = rx.view<Root>(wire);
    if (v) { (*v)->values.push_back(1); (*v)->x = 2; /* VIEW_WRITE_MARKER */ }
#else
#error "define one CASE_<case>"
#endif
}
