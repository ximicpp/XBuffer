// Must not compile: unchecked data and deltas from a client, and a write through a view.
#undef XBUFFER_CHECK_UPLINK
#define XBUFFER_CHECK_UPLINK 1   // the default, also in a build that turns it off
#include "../support/portable_first.hpp"   // contrib/portable first on a big-endian host
#include "xbuffer_receiver.hpp"
#include "contrib/delta/xbuffer_delta.hpp"

using namespace xbuffer;

struct Root {
    std::uint32_t x{};
    XVector<std::uint32_t> values;
};
XBUFFER_RECORD(Root, x, values)
XBUFFER_REGISTER_SCHEMA_NAME(Root, "test.refused.receiver")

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
    return apply_delta(rx, buffer, wire, cursor) ? 0 : 1;
#elif defined(CASE_view_write)
    // GCC and Clang quote this line, MSVC names its const errors (C2662, C3490, C3892).
    auto v = rx.view<Root>(wire);
    if (v) { (*v)->values.push_back(1); (*v)->x = 2; /* VIEW_WRITE_MARKER */ }
#else
#error "define one CASE_<case>"
#endif
}
