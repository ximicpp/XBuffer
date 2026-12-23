#ifndef XBUFFER_REGISTRATION_HPP
#define XBUFFER_REGISTRATION_HPP

// Registration macros used at global scope (XBUFFER_REGISTER_SCHEMA_NAME,
// XBUFFER_CLIENT_VISIBLE, XBUFFER_PIN_SCHEMA, XBUFFER_ORDINARY_RECORDS) and
// the library's own registrations of its containers. Part of xbuffer.hpp;
// include that header. Usage: docs/USER_GUIDE.md.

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

// ============================================================================
// Registration macros. Must be placed at global namespace scope.
// ============================================================================

// Namespace sentinel -- detects accidental use inside a namespace block.
struct _XBuffer_NS_Sentinel {};

// The macro declares the sentinel where it is expanded: at global scope that
// is the one above, inside a namespace a new type, and the check fails.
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

// XBUFFER_CLIENT_VISIBLE(T): clients receive wires of the root type T. A send
// of T that could carry removed content, earlier content or padding then does
// not compile: save_verified, borrow_wire and save_delta need XBUFFER_SCRUB=1,
// save_compact does not (docs/DEPLOYMENT.md section 4.1). The mark is on the
// type and not at the send because the old bytes come from the program that
// changes the object, often another one than the one the client is connected
// to: put it in the header that all of them include.
#define XBUFFER_CLIENT_VISIBLE(Type)                                           \
    XBUFFER_CHECK_GLOBAL_NAMESPACE_("XBUFFER_CLIENT_VISIBLE")                  \
    template<> struct xbuffer::client_visible<Type> : ::std::true_type {};

// K7: compile-time pin of a type's wire layout (see schema_pin<T>()). Valid at
// namespace or block scope. Use an alias for a type name containing commas.
// The diagnostic shows the computed layout where static_assert takes a
// computed message (C++26); otherwise schema_pin<T>() prints it. Clang offers
// computed messages in C++20 too, but warns (-Wc++26-extensions) for every pin,
// so they are used only from C++26, as XBUFFER_SCHEMA_FAMILY does.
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

// XBUFFER_ORDINARY_RECORDS(A, B, ...): each record has only ordinary members
// (no bases, unions, bit-fields or [[no_unique_address]]; members never
// overlap). Specializes wire_record_layout<T>::ordinary_members and
// StableEraseOrdinaryMembers<T>, turning on the shift path (one memmove plus an
// inline-head rebase), stable_erase_if and raw receive; wire bytes are
// unchanged. Checked at compile time: a class without bases or bit-fields with
// physically disjoint members (a non-overlapping [[no_unique_address]] member
// still passes, so declaring it is undefined behavior). At global scope after
// the definitions, before use in containers.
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

// The declaration part, shared with XBUFFER_RECORD.
#define XBUFFER_SCHEMA_DETAIL_ORDINARY(Type)                                   \
    template<> struct xbuffer::wire_record_layout<Type> {        \
        static constexpr bool ordinary_members = true;                         \
    };                                                                         \
    template<> struct xbuffer::StableEraseOrdinaryMembers<Type>  \
        : ::std::true_type {};

#endif // XBUFFER_REGISTRATION_HPP
