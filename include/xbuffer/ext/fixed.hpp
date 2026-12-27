// Fixed messages: a record without containers and a header of 16 bytes, written and read without a buffer.
// docs/rewrite/API.md, "Fixed messages".
#pragma once

#include <xbuffer/receiver.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/type.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

namespace xbuffer {

namespace image {

struct FixedHeader {
    std::uint8_t mark[2];    // 'X' 'F'
    std::uint8_t version;    // FORMAT_VERSION
    std::uint8_t reserved;   // 0
    std::uint32_t size;      // of the record
    std::uint64_t type;      // fingerprint<T>()
};
static_assert(sizeof(FixedHeader) == 16);

}  // namespace image

// A message whose record, with all records in it, has no container except XOptional.
template <class T>
concept XFixed = std::is_class_v<T> && std::is_trivially_copyable_v<T> && alignof(T) <= 8;

template <XFixed T>
inline constexpr std::size_t fixed_size = sizeof(image::FixedHeader) + sizeof(T);

// Writes the header and the value, with zeros in its padding. Returns fixed_size<T>, or 0 if `out` is too small.
template <XFixed T>
std::size_t write_fixed(std::span<std::byte> out, const T& value) noexcept;

// The value where it lies, or null: another message, not fixed_size<T> bytes, or not at a multiple of 8. On an untrusted
// link bool, XOptional and padding are checked too.
template <XLink L, XFixed T>
const T* view_fixed(XBytes message) noexcept;

}  // namespace xbuffer
