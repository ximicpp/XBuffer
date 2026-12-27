// Fixed messages: a record without containers and a header of 16 bytes, written and read without a buffer.
// docs/rewrite/API.md, "Fixed messages".
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/receiver.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/type.hpp>
#include <xbuffer/walk.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>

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

template <class T>
inline constexpr std::array<std::uint64_t, 2> FIXED_HEADER = std::bit_cast<std::array<std::uint64_t, 2>>(
    FixedHeader{{'X', 'F'}, FORMAT_VERSION, 0, static_cast<std::uint32_t>(sizeof(T)), fingerprint<T>()});

// Shows the sink what is not free in the bytes of a value at offset `at`: padding(Gap) for the padding in its records, and
// flag(Flag) for a bool or the state of an XOptional. All of it is one function in the end, with constants for the offsets.
template <const Type& TYPE, class Sink>
XBUFFER_INLINE void show_fixed(std::uint32_t at, Sink& sink) noexcept;

template <const Type& RECORD, std::uint32_t FIELD, class Sink>
XBUFFER_INLINE void show_field(std::uint32_t at, Sink& sink) noexcept {
    constexpr Field field = RECORD.fields[FIELD];
    constexpr std::uint32_t end = field.offset + field.type->size;
    constexpr std::uint32_t next = FIELD + 1 != RECORD.count ? RECORD.fields[FIELD + 1].offset : RECORD.size;
    show_fixed<*RECORD.fields[FIELD].type>(at + field.offset, sink);
    if constexpr (end != next) {
        sink.padding({at + end, next - end});
    }
}
template <const Type& RECORD, class Sink, std::uint32_t... FIELD>
XBUFFER_INLINE void show_fields(std::uint32_t at, Sink& sink, std::integer_sequence<std::uint32_t, FIELD...>) noexcept {
    // A list, because Clang folds no more than 256 operators.
    static_cast<void>(std::initializer_list<int>{(show_field<RECORD, FIELD>(at, sink), 0)...});
}
template <const Type& TYPE, class Sink>
XBUFFER_INLINE void show_fixed([[maybe_unused]] std::uint32_t at, [[maybe_unused]] Sink& sink) noexcept {
    if constexpr (TYPE.kind == Kind::boolean) {
        sink.flag({at, 1, 0, 0});
    } else if constexpr (TYPE.kind == Kind::optional) {
        constexpr std::uint32_t value = TYPE.element->size;
        show_fixed<*TYPE.element>(at, sink);
        sink.flag({at + value, 1, value, TYPE.size - value - 1});
    } else if constexpr (TYPE.kind == Kind::array) {
        for (std::uint32_t i = 0; i != TYPE.count; ++i) {
            show_fixed<*TYPE.element>(at + i * TYPE.element->size, sink);
        }
    } else if constexpr (TYPE.kind == Kind::record) {
        show_fields<TYPE>(at, sink, std::make_integer_sequence<std::uint32_t, TYPE.count>{});
    }
}
struct ClearPadding {
    std::byte* record;
    XBUFFER_INLINE void padding(Gap gap) noexcept { std::memset(record + gap.offset, 0, gap.size); }
    XBUFFER_INLINE void flag(Flag) noexcept {}
};
struct InspectFixed {
    const std::byte* record;
    std::uint64_t bad = 0;  // not 0: a byte has a value that write_fixed() does not write
    XBUFFER_INLINE void padding(Gap gap) noexcept { bad |= inspect_gap(record, gap); }
    XBUFFER_INLINE void flag(Flag flag) noexcept { bad |= inspect_flag(record, flag); }
};

}  // namespace image

// A message whose record, with all records in it, has no container except XOptional.
template <class T>
concept XFixed = std::is_class_v<T> && std::is_trivially_copyable_v<T> && alignof(T) <= 8;

template <XFixed T>
inline constexpr std::size_t fixed_size = sizeof(image::FixedHeader) + sizeof(T);

// Writes the header and the value, with zeros in its padding. Returns fixed_size<T>, or 0 if `out` is too small.
template <XFixed T>
std::size_t write_fixed(std::span<std::byte> out, const T& value) noexcept {
    static_assert(std::endian::native == std::endian::little || sizeof(T) == 0,
                  "XBuffer: fixed messages are not converted, so a big-endian host does not write them");
    if (out.size() < fixed_size<T>) {
        return 0;
    }
    std::byte* const record = out.data() + sizeof(image::FixedHeader);
    std::memcpy(out.data(), &image::FIXED_HEADER<T>, sizeof(image::FixedHeader));
    std::memcpy(record, &value, sizeof(T));
    image::ClearPadding clear{record};
    image::show_fixed<image::Described<T>::type>(0, clear);
    return fixed_size<T>;
}

// The value where it lies, or null: another message, not fixed_size<T> bytes, or not at a multiple of 8. On an untrusted
// link bool, XOptional and padding are checked too.
template <XLink L, XFixed T>
const T* view_fixed(XBytes message) noexcept {
    static_assert(std::endian::native == std::endian::little || sizeof(T) == 0,
                  "XBuffer: fixed messages are not converted, so a big-endian host does not read them");
    if (message.size() != fixed_size<T> || image::address_of(message.data()) % image::BLOCK_ALIGN != 0) {
        return nullptr;
    }
    constexpr std::array<std::uint64_t, 2> header = image::FIXED_HEADER<T>;
    if (((image::load<std::uint64_t>(message.data()) ^ header[0]) |
         (image::load<std::uint64_t>(message.data() + 8) ^ header[1])) != 0) {
        return nullptr;
    }
    const std::byte* const record = message.data() + sizeof(image::FixedHeader);
    if constexpr (L == XLink::untrusted) {
        image::InspectFixed inspection{record};
        image::show_fixed<image::Described<T>::type>(0, inspection);
        if (inspection.bad != 0) {
            return nullptr;
        }
    }
    return image::object_at<T>(record);
}
// The bytes would be gone when the value is read.
template <XLink L, XFixed T, class R>
    requires(std::ranges::range<R> && !std::is_lvalue_reference_v<R> && !std::ranges::borrowed_range<R>)
const T* view_fixed(R&& temporary) = delete;

}  // namespace xbuffer
