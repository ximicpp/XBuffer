#ifndef XBUFFER_SCHEMA_NAMES_HPP
#define XBUFFER_SCHEMA_NAMES_HPP

// Field-name fingerprint of a wire type (schema evolution, handshake):
// schema_hash covers no member names, so this digest tells apart versions that
// only swap or rename same-typed fields. It travels in the handshake only,
// never in a wire header. The signature text (docs/SCHEMA_EVOLUTION.md
// section 4) is part of the handshake compatibility promise.

#include "xbuffer.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace xbuffer {
    namespace detail::schema_names {
        template <typename T>
        consteval void append_signature(std::string& out);

        template <typename T> struct is_std_array : std::false_type {};
        template <typename E, std::size_t N> struct is_std_array<std::array<E, N>> : std::true_type {};

        consteval void append_decimal(std::string& out, std::size_t value) {
            char digits[20];
            std::size_t n = 0;
            do {
                digits[n++] = static_cast<char>('0' + value % 10);
                value /= 10;
            } while (value != 0);
            while (n != 0) out += digits[--n];
        }

        template <typename U, std::size_t I>
        consteval void append_member(std::string& out) {
            using member = schema::member_t<U, I>;
            if constexpr (I != 0) out += ',';
            out += member::name;
            out += ':';
            append_decimal(out, member::offset);
            append_signature<typename member::type>(out);
        }

        template <typename A>
        consteval void append_alternative(std::string& out, bool& first) {
            if constexpr (!is_xvariant_spare_v<A>) {
                if (!first) out += '|';
                first = false;
                append_signature<A>(out);
            }
        }

        template <typename... As>
        consteval void append_alternatives(std::string& out, variant_detail::list<As...>*) {
            bool first = true;
            (append_alternative<As>(out, first), ...);
        }

        template <typename U, std::size_t... Is>
        consteval void append_record(std::string& out, std::index_sequence<Is...>) {
            out += '{';
            (append_member<U, Is>(out), ...);
            out += '}';
        }

        template <typename T>
        consteval void append_signature(std::string& out) {
            using U = std::remove_cv_t<T>;
            if constexpr (fixed_size_scalar<U> || std::is_enum_v<U> || is_fixed_string_v<U>) {
            } else if constexpr (std::is_array_v<U>) {
                out += '[';
                append_signature<std::remove_extent_t<U>>(out);
                out += ']';
            } else if constexpr (is_std_array<U>::value) {
                // Like a built-in array: the member's name is the standard
                // library's (__elems_, _M_elems, _Elems), not the schema's.
                out += '[';
                append_signature<typename U::value_type>(out);
                out += ']';
            } else if constexpr (is_fixed_flat_map_v<U>) {
                out += '<';
                append_signature<typename U::key_type>(out);
                out += ',';
                append_signature<typename U::mapped_type>(out);
                out += '>';
            } else if constexpr (is_fixed_vector_v<U> || is_fixed_flat_set_v<U> || is_seg_vector_v<U>) {
                out += '<';
                append_signature<typename U::value_type>(out);
                out += '>';
            } else if constexpr (is_xoptional_v<U>) {
                // '?' and the value's names; the library's own member names
                // (head_, value_) never appear.
                out += '?';
                append_signature<typename U::value_type>(out);
            } else if constexpr (is_xvariant_v<U>) {
                // The alternatives' names in '(' a | b ')'; reserves and the
                // library's member name (bytes_) never appear.
                out += '(';
                append_alternatives(out, static_cast<typename U::alternatives*>(nullptr));
                out += ')';
            } else if constexpr (std::is_class_v<U>) {
                static_assert(schema::base_count_v<U> == 0,
                    "schema name signature: wire records have no base classes");
                append_record<U>(out, std::make_index_sequence<schema::member_count_v<U>>{});
            } else {
                static_assert(sizeof(U) == 0, "schema name signature: non-admitted wire type");
            }
        }

        // The functions below build the signature in a local std::string and use it
        // there; none of them returns one by value. Clang 18.1.0 with libstdc++ 13.2
        // rejects moving a short (SSO) std::string out of a constant evaluation
        // ("construction of subobject of member '_M_local_buf' of union with active
        // member '_M_allocated_capacity'"), which made schema_name_digest_v fail there.
        template <typename T>
        consteval std::string name_signature() {
            std::string out;
            append_signature<T>(out);
            return out;
        }

        template <typename T>
        consteval std::size_t name_signature_size() {
            std::string out;
            append_signature<T>(out);
            return out.size();
        }

        template <typename T, std::size_t N>
        consteval std::array<char, N + 1> name_signature_text() {
            std::string out;
            append_signature<T>(out);
            std::array<char, N + 1> text{};
            for (std::size_t i = 0; i < N && i < out.size(); ++i) text[i] = out[i];
            return text;
        }

        template <typename T>
        consteval std::uint64_t name_digest() {
            std::string out;
            append_signature<T>(out);
            return fnv1a(out);
        }

        template <typename A, typename B>
        consteval bool same_names() {
            std::string a;
            append_signature<A>(a);
            std::string b;
            append_signature<B>(b);
            return a == b;
        }
    } // namespace detail::schema_names

    // fnv1a of the name signature above.
    template <typename T>
    inline constexpr std::uint64_t schema_name_digest_v = detail::schema_names::name_digest<T>();

    namespace detail::schema_names {
        template <typename T>
        consteval std::size_t family_length() {
            if constexpr (in_schema_family_v<T>) return 1 + family_length<typename xschema_family<T>::previous>();
            else return 1;
        }

        template <typename T, std::size_t N>
        constexpr void family_digests(std::array<std::uint64_t, N>& out, std::size_t at) {
            out[at] = name_digest<T>();
            if constexpr (in_schema_family_v<T>) family_digests<typename xschema_family<T>::previous>(out, at - 1);
        }
    } // namespace detail::schema_names

    // The field-name digests of T's family (XBUFFER_SCHEMA_FAMILY), from the
    // first version to T; {schema_name_digest_v<T>} when T declares none.
    template <typename T>
    inline constexpr auto schema_family_digests_v = [] {
        std::array<std::uint64_t, detail::schema_names::family_length<std::remove_cv_t<T>>()> out{};
        detail::schema_names::family_digests<std::remove_cv_t<T>>(out, out.size() - 1);
        return out;
    }();

    // Is digest the field-name digest of T or of an earlier version of its family?
    template <typename T>
    constexpr bool schema_family_has_digest(std::uint64_t digest) noexcept {
        for (const std::uint64_t d : schema_family_digests_v<T>)
            if (d == digest) return true;
        return false;
    }

    // The name signature as text (diagnostics, the schema lock file).
    template <typename T>
    std::string schema_name_signature() {
        constexpr std::size_t n = detail::schema_names::name_signature_size<T>();
        static constexpr auto text = detail::schema_names::name_signature_text<T, n>();
        return std::string(text.data(), n);
    }
} // namespace xbuffer

#endif // XBUFFER_SCHEMA_NAMES_HPP
