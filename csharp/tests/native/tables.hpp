#ifndef XBUFFER_CSHARP_TESTS_TABLES_HPP
#define XBUFFER_CSHARP_TESTS_TABLES_HPP

// The XType table of a C++ type: what the generated C# code builds for it
// (xbuffer_csharp.hpp, Runtime/XTypeTable.cs).

#include "../../native/xbuffer_core.h"
#include "../../../xbuffer.hpp"

#include <array>
#include <cstddef>
#include <type_traits>
#include <vector>

namespace tables {

namespace xd = xbuffer::detail;

// A table and the arrays it names.
struct Table {
    XType type{};
    std::vector<std::int32_t> field_at, head_at;
    std::vector<const XType*> field_type, head_type;

    Table(XKind kind, std::size_t size, std::size_t align) {
        type.kind = kind;
        type.size = std::int32_t(size);
        type.align = std::int32_t(align);
    }
    Table(const Table&) = delete;
    void add(std::size_t at, const XType& member) {
        if (member.check) {
            field_at.push_back(std::int32_t(at));
            field_type.push_back(&member);
        }
        for (std::int32_t i = 0; i < member.headCount; ++i) {
            head_at.push_back(std::int32_t(at) + member.headAt[i]);
            head_type.push_back(member.headType[i]);
        }
    }
    void finish() {
        type.check = !field_at.empty();
        type.fieldCount = std::int32_t(field_at.size());
        type.headCount = std::int32_t(head_at.size());
        type.fieldAt = field_at.data();
        type.fieldType = field_type.data();
        type.headAt = head_at.data();
        type.headType = head_type.data();
    }
    // A container head is its own only head.
    void head() {
        type.check = 1;
        type.headCount = 1;
        head_at = {0};
        head_type = {&type};
        type.headAt = head_at.data();
        type.headType = head_type.data();
    }
};

template <class T>
constexpr std::int32_t order_of() {
    if constexpr (std::is_same_v<T, xbuffer::XString>) return XS_Text;
    else if constexpr (std::is_enum_v<T>) return order_of<std::underlying_type_t<T>>();
    else if constexpr (std::is_same_v<T, float>) return XS_F32;
    else if constexpr (std::is_same_v<T, double>) return XS_F64;
    else if constexpr (!std::is_integral_v<T>) return XS_None;
    else return (sizeof(T) == 1 ? XS_I8 : sizeof(T) == 2 ? XS_I16 : sizeof(T) == 4 ? XS_I32 : XS_I64) + (std::is_signed_v<T> ? 0 : 1);
}

template <class T> const XType& table_of();

template <class T, std::size_t... I>
void add_members(Table& t, std::index_sequence<I...>) {
    (t.add(xbuffer::schema::member_t<T, I>::offset, table_of<typename xbuffer::schema::member_t<T, I>::type>()), ...);
}

template <class T>
const Table& build() {
    constexpr XKind kind = std::is_same_v<T, bool> ? XK_Bool : std::is_same_v<T, char> ? XK_Char : XK_Plain;
    if constexpr (xd::is_fixed_string_v<T>) {
        static Table t(XK_String, sizeof(T), alignof(T));
        t.type.order = XS_Text;
        t.head();
        return t;
    } else if constexpr (xd::is_fixed_flat_map_v<T>) {
        using Entry = typename T::value_type;
        static Table entry(XK_Record, sizeof(Entry), alignof(Entry)), t(XK_Map, sizeof(T), alignof(T));
        entry.add(0, table_of<typename T::key_type>());
        entry.add(offsetof(Entry, second), table_of<typename T::mapped_type>());
        entry.finish();
        t.type.order = order_of<typename T::key_type>();
        t.type.elem = &entry.type;
        t.head();
        return t;
    } else if constexpr (xd::is_fixed_flat_set_v<T> || xd::is_fixed_vector_v<T>) {
        using E = typename T::value_type;
        static Table t(xd::is_fixed_flat_set_v<T> ? XK_Set : XK_Vector, sizeof(T), alignof(T));
        if constexpr (xd::is_fixed_flat_set_v<T>) t.type.order = order_of<E>();
        t.type.elem = &table_of<E>();
        t.head();
        return t;
    } else if constexpr (std::is_arithmetic_v<T> || std::is_enum_v<T> || xd::is_spare_v<T> || xd::is_xvariant_v<T>) {
        static Table t(kind, sizeof(T), alignof(T));
        t.type.order = kind == XK_Bool ? std::int32_t(XS_U8) : order_of<T>();
        t.type.check = kind == XK_Bool;
        return t;
    } else {
        static Table t(XK_Record, sizeof(T), alignof(T));
        if constexpr (std::is_array_v<T>) {
            for (std::size_t i = 0; i < std::extent_v<T>; ++i)
                t.add(i * sizeof(std::remove_extent_t<T>), table_of<std::remove_extent_t<T>>());
        } else if constexpr (xd::schema_names::is_std_array<T>::value) {
            for (std::size_t i = 0; i < std::tuple_size_v<T>; ++i)
                t.add(i * sizeof(typename T::value_type), table_of<typename T::value_type>());
        } else if constexpr (xd::is_xoptional_v<T>) {
            t.type.order = XS_Optional;
            t.add(alignof(typename T::value_type), table_of<typename T::value_type>());
        } else {
            add_members<T>(t, std::make_index_sequence<xbuffer::schema::member_count_v<T>>{});
        }
        t.finish();
        return t;
    }
}

template <class Declared>
const XType& table_of() {
    static const Table& t = build<std::remove_cv_t<Declared>>();
    return t.type;
}

} // namespace tables

#endif
