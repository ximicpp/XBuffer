#ifndef XBUFFER_REGISTRATION_HPP
#define XBUFFER_REGISTRATION_HPP

// Registration macros, for global namespace scope (docs/USER_GUIDE.md), and the library's own
// registrations of its containers.

#include "xbuffer_buffer.hpp"

namespace xbuffer {
template <typename T>
struct is_byte_copy_safe<xbuffer::XVectorCore<T>>
    : std::bool_constant<is_byte_copy_safe_v<T>> {};

template <typename T>
struct is_byte_copy_safe<xbuffer::XVector<T>>
    : std::bool_constant<is_byte_copy_safe_v<T>> {};

template <typename T>
struct is_byte_copy_safe<xbuffer::XSet<T>>
    : std::bool_constant<is_byte_copy_safe_v<T>> {};

template <typename K, typename V>
struct is_byte_copy_safe<xbuffer::XMap<K, V>>
    : std::bool_constant<is_byte_copy_safe_v<K> && is_byte_copy_safe_v<V>> {};
} // namespace xbuffer

struct _XBuffer_NS_Sentinel {};

// Declares the sentinel where it is expanded: inside a namespace that is a new type, and the
// check fails.
#define XBUFFER_CHECK_GLOBAL_NAMESPACE_(macro_name)                            \
    struct _XBuffer_NS_Sentinel;                                               \
    static_assert(                                                             \
        ::std::is_same_v<::_XBuffer_NS_Sentinel, _XBuffer_NS_Sentinel>,       \
        macro_name " must be used at global namespace scope, "                 \
        "not inside any namespace { } block. Move the macro call outside all " \
        "namespace declarations; a type declared in a namespace is named "     \
        "qualified there, for example " macro_name "(game::Unit, ...).");

#define XBUFFER_REGISTER_SCHEMA_NAME(Type, literal)                            \
    XBUFFER_CHECK_GLOBAL_NAMESPACE_("XBUFFER_REGISTER_SCHEMA_NAME")            \
    template<> struct xbuffer::schema_name<Type> {                \
        static constexpr std::string_view value = literal;                     \
    };

// Clients receive wires of T: a send that could carry removed content or padding does not
// compile (docs/DEPLOYMENT.md section 4.1). Put it in the header every program that changes a T
// includes.
#define XBUFFER_CLIENT_VISIBLE(Type)                                           \
    XBUFFER_CHECK_GLOBAL_NAMESPACE_("XBUFFER_CLIENT_VISIBLE")                  \
    template<> struct xbuffer::client_visible<Type> : ::std::true_type {};

// Compile-time pin of a type's wire layout (see schema_pin<T>()). Use an alias for a type name
// containing commas. Computed messages only from C++26: Clang warns about them in C++20.
#if defined(__cpp_static_assert) && __cpp_static_assert >= 202306L && __cplusplus > 202302L
#define XBUFFER_PIN_SCHEMA(Type, signature)                                    \
    static_assert(                                                             \
        ::xbuffer::detail::schema_pin_matches<Type>(signature),   \
        ::xbuffer::detail::schema_pin_message<Type>())
#else
#define XBUFFER_PIN_SCHEMA(Type, signature)                                    \
    static_assert(                                                             \
        ::xbuffer::detail::schema_pin_matches<Type>(signature),   \
        "XBuffer schema pin mismatch (K7): this compiler and target lay " #Type \
        " out differently; schema_pin<T>() prints the layout; update the pin " \
        "only for an intended schema change")
#endif

// Each record has only ordinary members (no bases, unions, bit-fields or
// [[no_unique_address]]): turns on the shift path, stable_erase_if and raw receive. A
// non-overlapping [[no_unique_address]] member passes the check, but is undefined behavior.
#define XBUFFER_ORDINARY_RECORDS(...)                                          \
    XBUFFER_CHECK_GLOBAL_NAMESPACE_("XBUFFER_ORDINARY_RECORDS")                \
    XBUFFER_SCHEMA_DETAIL_FOR_EACH_PLAIN(XBUFFER_DETAIL_ORDINARY_RECORD, , __VA_ARGS__)

#define XBUFFER_DETAIL_ORDINARY_RECORD(Unused, Type)                           \
    static_assert(::std::is_class_v<Type> && !::std::is_union_v<Type>,       \
        "XBUFFER_ORDINARY_RECORDS: " #Type " must be a class type, not a union"); \
    static_assert(::xbuffer::detail::ordinary_record_has_no_bases<Type>(), \
        "XBUFFER_ORDINARY_RECORDS: " #Type " must not have base classes");   \
    static_assert(::xbuffer::detail::ordinary_record_has_no_bit_fields<Type>(), \
        "XBUFFER_ORDINARY_RECORDS: " #Type " must not have bit-fields");     \
    static_assert(::xbuffer::detail::ordinary_record_members_disjoint<Type>(), \
        "XBUFFER_ORDINARY_RECORDS: " #Type " has overlapping members "       \
        "([[no_unique_address]]?); it is not an ordinary record");           \
    XBUFFER_SCHEMA_DETAIL_ORDINARY(Type)

#define XBUFFER_SCHEMA_DETAIL_ORDINARY(Type)                                   \
    template<> struct xbuffer::wire_record_layout<Type> {        \
        static constexpr bool ordinary_members = true;                         \
    };                                                                         \
    template<> struct xbuffer::StableEraseOrdinaryMembers<Type>  \
        : ::std::true_type {};

#endif // XBUFFER_REGISTRATION_HPP
