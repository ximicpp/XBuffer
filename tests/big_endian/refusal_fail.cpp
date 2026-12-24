// Big-endian hosts (XBUFFER_PORTABLE=1): every family of delta sync, shared
// deltas and the publisher must fail at the little-endian-only static
// assertion (XBUFFER_DETAIL_REFUSE_BIG_ENDIAN, xbuffer_delta.hpp). Built by
// the big_endian_* tests (tests/CMakeLists.txt) once per REFUSAL_FAMILY; 0
// is the positive control: whole images still compile. Every family
// compiles on a little-endian host.
#include "../../xbuffer_receiver.hpp"
#include "../../experimental/xbuffer_shared_publisher.hpp"

#include <cstdint>
#include <string>
#include <tuple>

namespace refusal {
struct Unit {
    std::uint32_t id{};
    std::int32_t hp{};
};
// A shared-delta target with one record (table 0, the root).
struct Target {
    using tables = std::tuple<Unit>;
    template <unsigned K> static constexpr bool keyed = false;
    Unit root;
    template <unsigned K> std::int64_t find(std::uint32_t id) { return id == 0 ? 0 : -1; }
    template <unsigned K> Unit& record(std::int64_t) { return root; }
    template <unsigned K> std::int64_t enter(std::uint32_t) { return -1; }
    template <unsigned K> void leave(std::uint32_t, std::int64_t) {}
};
} // namespace refusal
XBUFFER_RECORD(refusal::Unit, id, hp)
XBUFFER_REGISTER_SCHEMA_NAME(refusal::Unit, "test.portable_big_endian_refusal.unit")

int main() {
    namespace xb = xbuffer;
    namespace xs = xbuffer::xsync;
#if REFUSAL_FAMILY == 1
    // Delta sync, sender side.
    auto buffer = xb::XBuffer<refusal::Unit>::create();
    xb::XDeltaBaseline baseline;
    return int(buffer.save_delta(baseline).size());
#elif REFUSAL_FAMILY == 2
    // Delta sync, receiver side.
    xb::XReceiver<xb::XLink::from_server> rx(xb::XUntypedBuffer::maximum_capacity(std::size_t(1) << 20));
    xb::XUntypedBuffer replica;
    xb::XDeltaCursor cursor;
    return rx.apply_delta<refusal::Unit>(replica, std::string(), cursor) ? 0 : 1;
#elif REFUSAL_FAMILY == 3
    // Shared deltas, record bodies.
    xs::XSyncOut out;
    return int(xs::put_whole_op(out, 1, refusal::Unit{}));
#elif REFUSAL_FAMILY == 4
    // Shared deltas, receiver side.
    xb::XReceiver<xb::XLink::from_server> rx(xb::XUntypedBuffer::maximum_capacity(std::size_t(1) << 20));
    xs::XSyncCursor cursor;
    refusal::Target target;
    return rx.apply_sync(std::string_view(), cursor, target) ? 0 : 1;
#elif REFUSAL_FAMILY == 5
    // Publisher tables.
    xs::XSyncDirtyTable<1, refusal::Unit> table;
    return int(table.size());
#else
    // Positive control: a whole image saves and loads.
    auto buffer = xb::XBuffer<refusal::Unit>::create();
    buffer.plain_root().hp = 7;
    const std::string wire = buffer.save_verified();
    xb::XReceiver<xb::XLink::from_server> rx(xb::XUntypedBuffer::maximum_capacity(std::size_t(1) << 20));
    return rx.load<refusal::Unit>(wire) ? 0 : 1;
#endif
}
