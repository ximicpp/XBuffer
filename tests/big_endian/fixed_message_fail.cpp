// Big-endian hosts (XBUFFER_PORTABLE=1): every entry of fixed messages
// (contrib/trading/xbuffer_fixed_message.hpp) that writes or reads one must
// fail at its compile-time refusal: a fixed message is a record's host-order
// bytes with nothing to convert them by. Built by the
// big_endian_refuses_fixed_* tests (tests/CMakeLists.txt) once per
// FIXED_FAMILY; 0 is the positive control: the header, the traits and the
// sizes still compile there. Every family compiles on a little-endian host.
#include "../../contrib/trading/xbuffer_fixed_message.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace fixed_refusal {
struct Level {
    std::int64_t price;
    std::uint32_t qty;
    std::uint32_t orders;
};
} // namespace fixed_refusal
XBUFFER_RECORD(fixed_refusal::Level, price, qty, orders)
XBUFFER_REGISTER_SCHEMA_NAME(fixed_refusal::Level, "test.big_endian_fixed_refusal.level")

int main() {
    namespace xb = xbuffer;
    using Level = fixed_refusal::Level;
    static_assert(xb::is_fixed_message_v<Level>);
    alignas(8) std::byte bytes[64]{};
    const std::span<std::byte> out(bytes, sizeof bytes);
    const std::span<const std::byte> in(bytes, sizeof(Level));
    (void)out;
    (void)in;
#if FIXED_FAMILY == 0
    return int(xb::fixed_batch_bytes<Level>(2) + xb::fixed_message_tag_v<Level> % 2) == 0;
#elif FIXED_FAMILY == 1
    return int(xb::write_fixed_message<Level>(out, Level{}));
#elif FIXED_FAMILY == 2
    const Level values[2]{};
    return int(xb::write_fixed_batch<Level>(out, std::span<const Level>(values, 2)));
#elif FIXED_FAMILY == 3
    return xb::place_fixed_batch<Level>(out, 1) ? 0 : 1;
#elif FIXED_FAMILY == 4
    return xb::view_fixed_message<Level>(in) ? 0 : 1;
#elif FIXED_FAMILY == 5
    return xb::view_fixed_batch<Level>(in) ? 0 : 1;
#elif FIXED_FAMILY == 6
    return int(xb::peek_fixed_batch_tag(in));
#else
#  error "FIXED_FAMILY must be 0 to 6"
#endif
}
