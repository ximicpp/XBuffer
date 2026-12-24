// Big-endian hosts (XBUFFER_PORTABLE=1): every entry of fixed messages
// (xbuffer_fixed_message.hpp) that writes or reads one must fail at its
// compile-time refusal: a fixed message is a record's host-order bytes with
// nothing to convert them by. CASE_header must build: the header, the traits
// and the sizes.
#include "xbuffer_fixed_message.hpp"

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
#if defined(CASE_header)
    return int(xb::fixed_batch_bytes<Level>(2) + xb::fixed_message_tag_v<Level> % 2) == 0;
#elif defined(CASE_write_message)
    return int(xb::write_fixed_message<Level>(out, Level{}));
#elif defined(CASE_write_batch)
    const Level values[2]{};
    return int(xb::write_fixed_batch<Level>(out, std::span<const Level>(values, 2)));
#elif defined(CASE_place_batch)
    return xb::place_fixed_batch<Level>(out, 1) ? 0 : 1;
#elif defined(CASE_view_message)
    return xb::view_fixed_message<Level>(in) ? 0 : 1;
#elif defined(CASE_view_batch)
    return xb::view_fixed_batch<Level>(in) ? 0 : 1;
#elif defined(CASE_peek_batch_tag)
    return int(xb::peek_fixed_batch_tag(in));
#else
#  error "define one CASE_<case>"
#endif
}
