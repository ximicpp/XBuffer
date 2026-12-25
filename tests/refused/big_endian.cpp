// Big-endian hosts (XBUFFER_PORTABLE=1): delta sync must fail at the little-endian-only
// static assertion (XBUFFER_DETAIL_REFUSE_BIG_ENDIAN, xbuffer_delta.hpp).
// CASE_whole_image must build: whole images work there.
#include "xbuffer_receiver.hpp"

#include <cstdint>
#include <string>

namespace refusal {
struct Unit {
    std::uint32_t id{};
    std::int32_t hp{};
};
} // namespace refusal
XBUFFER_RECORD(refusal::Unit, id, hp)
XBUFFER_REGISTER_SCHEMA_NAME(refusal::Unit, "test.portable_big_endian_refusal.unit")

int main() {
    namespace xb = xbuffer;
#if defined(CASE_delta)
    // Delta sync, sender side.
    auto buffer = xb::XBuffer<refusal::Unit>::create();
    xb::XDeltaBaseline baseline;
    return int(buffer.save_delta(baseline).size());
#elif defined(CASE_delta_apply)
    // Delta sync, receiver side.
    xb::XReceiver<xb::XLink::from_server> rx(xb::XUntypedBuffer::maximum_capacity(std::size_t(1) << 20));
    xb::XUntypedBuffer replica;
    xb::XDeltaCursor cursor;
    return rx.apply_delta<refusal::Unit>(replica, std::string(), cursor) ? 0 : 1;
#else
    // Positive control: a whole image saves and loads.
    auto buffer = xb::XBuffer<refusal::Unit>::create();
    buffer.plain_root().hp = 7;
    const std::string wire = buffer.save_verified();
    xb::XReceiver<xb::XLink::from_server> rx(xb::XUntypedBuffer::maximum_capacity(std::size_t(1) << 20));
    return rx.load<refusal::Unit>(wire) ? 0 : 1;
#endif
}
