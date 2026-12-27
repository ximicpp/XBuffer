// C++26: records without XBUFFER_RECORD lines. The compiler lists their fields, and the description, the fingerprint and the
// messages are the same as with the lines. A record that has a line anyway keeps it. Messages still need their XBUFFER_MESSAGE
// or XBUFFER_CLIENT_MESSAGE: it has the name that both ends know.
//
// GCC 16 needs -std=c++26 -freflection for this header; the CMake target XBuffer::reflection sets it.
#pragma once

#include <xbuffer/type.hpp>

#include <cstddef>
#include <cstdint>
#include <meta>
#include <string_view>
#include <type_traits>
#include <utility>

namespace xbuffer::image {

template <class T>
consteval std::meta::info reflected_field(std::size_t index) {
    return std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked())[index];
}
template <class T>
inline constexpr std::size_t REFLECTED_FIELDS =
    std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked()).size();

template <class T, std::size_t I>
struct ReflectedField {
    static constexpr std::meta::info INFO = reflected_field<T>(I);
    static_assert(!std::meta::is_bit_field(INFO), "XBuffer: a record has no bit-fields, no packing and no alignas");
    static_assert(std::meta::has_identifier(INFO), "XBuffer: every field of a record has a name");

    using type = typename [:std::meta::type_of(INFO):];
    static constexpr Member<type> member{std::meta::identifier_of(INFO),
                                         static_cast<std::uint32_t>(std::meta::offset_of(INFO).bytes)};
};

// What XBUFFER_RECORD writes, for a record that has no such line.
template <class T>
    requires std::is_class_v<T>
struct Record<T> {
    template <class F>
    static constexpr void each(F&& f) {
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (f(ReflectedField<T, I>::member), ...);
        }(std::make_index_sequence<REFLECTED_FIELDS<T>>{});
    }
};

}  // namespace xbuffer::image
