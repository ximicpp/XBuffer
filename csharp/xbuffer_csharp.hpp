#ifndef XBUFFER_CSHARP_HPP
#define XBUFFER_CSHARP_HPP

// Writes the C# code of message types (csharp/README.md). For a small program
// of the build, not for the game; xbuffer.hpp does not include it:
//
//   int main(int, char** argv) {
//       return xbuffer::csharp::generate<WorldView, PlayerState>(argv[1]);
//   }
//
// The C++ types stay the only source: the output is the same text with every
// compiler, so it can be committed and compared.

#include "xbuffer.hpp"
#include "xbuffer_schema_names.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// The C# name of a record, enum or variant; without it, the last part of the
// C++ name. Global scope. Use an alias for a type name containing commas.
#define XBUFFER_CSHARP_NAME(Type, literal)                                     \
    XBUFFER_CHECK_GLOBAL_NAMESPACE_("XBUFFER_CSHARP_NAME")                     \
    template <> struct xbuffer::csharp::name<Type> {                           \
        static constexpr std::string_view value = literal;                     \
    };

// The enumerators of an enum, by name. Needed when a value lies outside
// -128..127 (0..255 when unsigned), which is what generate() finds by itself.
#define XBUFFER_CSHARP_ENUM(Type, ...)                                         \
    XBUFFER_CHECK_GLOBAL_NAMESPACE_("XBUFFER_CSHARP_ENUM")                     \
    template <> struct xbuffer::csharp::enumerators<Type> {                    \
        static constexpr std::string_view names = #__VA_ARGS__;                \
        static std::vector<Type> values() {                                    \
            using enum Type;                                                   \
            return {__VA_ARGS__};                                              \
        }                                                                      \
    };

namespace xbuffer::csharp {
    struct Options {
        std::string_view name_space = "Messages";   // of the generated types
    };

    template <typename T> struct name { static constexpr std::string_view value = ""; };
    template <typename T> struct enumerators { static constexpr std::string_view names = ""; };

    namespace gen {
        namespace xd = ::xbuffer::detail;

        enum class Kind { scalar, boolean, enumeration, string, vector, set, map, optional, variant, array, spare, record, unknown };

        struct Type;
        struct Member {
            std::string name;
            std::size_t offset;
            Type* type;
            std::string start = {};     // where a default member initializer starts it, unless at 0
        };

        // A C++ type as the writer sees it.
        struct Type {
            Kind kind = Kind::unknown;
            std::string cpp;            // the C++ name in this compiler's spelling: for messages only
            std::size_t size = 0, align = 1;
            const char* scalar = "";    // the C# type of a scalar or of an enum's values
            const char* problem = nullptr;
            bool plain_char = false;    // C++ char: XT.Char
            bool own_order = false;     // an enum with a comparison of its own
            bool scanned = false;       // enumerators found by value
            Type* key = nullptr;
            Type* element = nullptr;    // or a map's value
            std::size_t count = 0;      // array: the length; map: the size of an entry
            std::size_t at = 0;         // where the value of a map entry or the index of a variant lies
            std::vector<Member> members;    // of a record; the alternatives of a variant
            std::vector<std::pair<std::string, std::string>> values;    // of an enum
            // A root.
            std::string schema_name;
            std::uint64_t schema_hash = 0, type_id = 0;
            std::vector<std::uint64_t> digests;

            // Filled in by the writer.
            bool resolved = false, tabled = false;
            bool view = false;          // C# reads it in place; else it is a C# value
            bool has_bool = false;
            bool value_array = false;   // an array inside a value: gets a struct of its own
            std::string given, name;    // the C# name
        };

        // ---- from C++ types to the model ----

        // Clang: "... [T = int]"; GCC: "... [with T = int; std::string_view = ...]".
        constexpr std::size_t argument_end(std::string_view text, std::size_t from) {
            const auto semicolon = text.find(';', from);
            return semicolon != std::string_view::npos ? semicolon : text.rfind(']');
        }

        template <typename T>
        constexpr std::string_view spelled() {
#if defined(_MSC_VER) && !defined(__clang__)
            constexpr std::string_view text = __FUNCSIG__;
            constexpr auto from = text.find("spelled<") + 8;
            constexpr auto to = text.rfind(">(");
#else
            constexpr std::string_view text = __PRETTY_FUNCTION__;
            constexpr auto from = text.find("T = ") + 4;
            constexpr auto to = argument_end(text, from);
#endif
            return text.substr(from, to - from);
        }

        constexpr bool identifier(std::string_view s) {
            if (s.empty() || (s[0] >= '0' && s[0] <= '9')) return false;
            for (const char c : s) {
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
            }
            return true;
        }

        // What follows the last "::"; empty when that is no plain identifier.
        constexpr std::string_view last_part(std::string_view spelling) {
            const auto colon = spelling.rfind(':');
            if (colon != std::string_view::npos) spelling.remove_prefix(colon + 1);
            return identifier(spelling) ? spelling : std::string_view{};
        }

        // MSVC: "struct Unit".
        constexpr std::string_view without_tag(std::string_view spelling) {
            for (const std::string_view tag : {"struct ", "class ", "enum "})
                if (spelling.substr(0, tag.size()) == tag) return spelling.substr(tag.size());
            return spelling;
        }

        // The name of the enumerator with value V, empty when there is none.
        template <typename E, E V>
        constexpr std::string_view enumerator() {
#if defined(_MSC_VER) && !defined(__clang__)
            constexpr std::string_view text = __FUNCSIG__;
            constexpr auto to = text.rfind(">(");
            constexpr auto from = text.rfind(',', to) + 1;
#else
            constexpr std::string_view text = __PRETTY_FUNCTION__;
            constexpr auto from = text.find("V = ") + 4;
            constexpr auto to = argument_end(text, from);
#endif
            return last_part(text.substr(from, to - from));
        }

        template <typename T>
        consteval const char* csharp_scalar() {
            if constexpr (std::is_same_v<T, float>) return "float";
            else if constexpr (std::is_same_v<T, double>) return "double";
            else if constexpr (std::is_same_v<T, std::byte> || std::is_same_v<T, char>) return "byte";
            else if constexpr (std::is_signed_v<T>)
                return sizeof(T) == 1 ? "sbyte" : sizeof(T) == 2 ? "short" : sizeof(T) == 4 ? "int" : "long";
            else return sizeof(T) == 1 ? "byte" : sizeof(T) == 2 ? "ushort" : sizeof(T) == 4 ? "uint" : "ulong";
        }

        class Model {
        public:
            std::vector<Type*> order;       // each type once, where it is first met

            template <typename T>
            void add_root() {
                Type& t = *add<T>();
                t.schema_name = schema_name<T>::value;
                t.schema_hash = wire_schema_hash_v<T>();
                t.type_id = wire_root_type_id_v<T>();
                t.digests.assign(schema_family_digests_v<T>.begin(), schema_family_digests_v<T>.end());
            }

        private:
            std::map<std::string_view, std::unique_ptr<Type>> types_;

            template <typename Declared>
            Type* add() {
                using T = std::remove_cv_t<Declared>;
                auto& slot = types_[spelled<T>()];
                if (slot) return slot.get();
                slot = std::make_unique<Type>();
                Type& t = *slot;
                order.push_back(&t);
                t.cpp = without_tag(spelled<T>());
                t.given = name<T>::value;
                t.size = sizeof(T);
                t.align = alignof(T);
                if constexpr (std::is_same_v<T, bool>) {
                    t.kind = Kind::boolean;
                } else if constexpr (xd::fixed_size_scalar<T>) {
                    t.kind = Kind::scalar;
                    t.scalar = csharp_scalar<T>();
                    t.plain_char = std::is_same_v<T, char>;
                } else if constexpr (std::is_enum_v<T>) {
                    add_enum<T>(t);
                } else if constexpr (std::is_array_v<T>) {
                    t.kind = Kind::array;
                    t.count = std::extent_v<T>;
                    t.element = add<std::remove_extent_t<T>>();
                } else if constexpr (xd::schema_names::is_std_array<T>::value) {
                    t.kind = Kind::array;
                    t.count = std::tuple_size_v<T>;
                    t.element = add<typename T::value_type>();
                } else if constexpr (xd::is_spare_v<T>) {
                    t.kind = Kind::spare;
                } else if constexpr (xd::is_xoptional_v<T>) {
                    t.kind = Kind::optional;
                    t.element = add<typename T::value_type>();
                } else if constexpr (xd::is_xvariant_v<T>) {
                    t.kind = Kind::variant;
                    t.at = T::storage_size;
                    add_alternatives(t, static_cast<typename T::alternatives*>(nullptr));
                } else if constexpr (xd::is_fixed_string_v<T>) {
                    t.kind = Kind::string;
                } else if constexpr (xd::is_fixed_flat_map_v<T>) {
                    using Entry = typename T::value_type;
                    t.kind = Kind::map;
                    t.key = add<typename T::key_type>();
                    t.element = add<typename T::mapped_type>();
                    t.count = sizeof(Entry);
                    t.at = offsetof(Entry, second);
                } else if constexpr (xd::is_fixed_flat_set_v<T>) {
                    t.kind = Kind::set;
                    t.key = add<typename T::value_type>();
                } else if constexpr (xd::is_fixed_vector_v<T>) {
                    t.kind = Kind::vector;
                    t.element = add<typename T::value_type>();
                } else if constexpr (xd::has_signature_tag<T>) {
                    t.problem = "this library type is not available in C#";
                } else {
                    t.kind = Kind::record;
                    add_members<T>(t, std::make_index_sequence<schema::member_count_v<T>>{});
                }
                return &t;
            }

            template <typename T, std::size_t... I>
            void add_members(Type& t, std::index_sequence<I...>) {
                (t.members.push_back({std::string(schema::member_t<T, I>::name), schema::member_t<T, I>::offset,
                                      add<typename schema::member_t<T, I>::type>()}), ...);
                if constexpr (std::is_default_constructible_v<T>) {
                    const T fresh{};
                    (note_start<typename schema::member_t<T, I>::type>(t.members[I], &fresh), ...);
                }
            }
            template <typename F>
            static void note_start(Member& m, const void* record) {
                if constexpr (std::is_arithmetic_v<F> || std::is_enum_v<F>) {
                    F value;
                    std::memcpy(&value, static_cast<const char*>(record) + m.offset, sizeof(F));
                    if (value == F{}) return;
                    if constexpr (std::is_same_v<F, bool>) {
                        m.start = "true";
                    } else if constexpr (std::is_floating_point_v<F>) {
                        char text[32];
                        std::snprintf(text, sizeof(text), "%g", static_cast<double>(value));
                        m.start = text;
                    } else if constexpr (std::is_enum_v<F>) {
                        m.start = std::to_string(+static_cast<std::underlying_type_t<F>>(value));
                        for (const auto& [name, number] : m.type->values)
                            if (number == m.start) { m.start = name; break; }
                    } else {
                        m.start = std::to_string(+value);
                    }
                }
            }

            template <typename... As>
            void add_alternatives(Type& t, variant_detail::list<As...>*) {
                (add_alternative<As>(t), ...);
            }
            template <typename A>
            void add_alternative(Type& t) {
                if constexpr (!xd::is_xvariant_spare_v<A>) t.members.push_back({"", 0, add<A>()});
            }

            template <typename E>
            void add_enum(Type& t) {
                using U = std::underlying_type_t<E>;
                t.kind = Kind::enumeration;
                t.scalar = csharp_scalar<U>();
                t.own_order = requires(const E& a, const E& b) { operator<(a, b); } ||
                              requires(const E& a, const E& b) { operator<=>(a, b); };
                if constexpr (std::is_same_v<U, bool> || std::is_same_v<U, char>)
                    t.problem = "an enum of bool or plain char has no C# counterpart; give it std::uint8_t";
                if constexpr (enumerators<E>::names.empty()) {
                    t.scanned = true;
                    scan<E, std::is_signed_v<U> ? -128 : 0>(t, std::make_index_sequence<256>{});
                } else {
                    std::string_view names = enumerators<E>::names;
                    for (const E value : enumerators<E>::values()) {
                        const auto comma = names.find(',');
                        t.values.emplace_back(last_part(trimmed(names.substr(0, comma))), std::to_string(+static_cast<U>(value)));
                        names.remove_prefix(comma == std::string_view::npos ? names.size() : comma + 1);
                    }
                }
            }
            template <typename E, int From, std::size_t... I>
            static void scan(Type& t, std::index_sequence<I...>) {
                (found(t, enumerator<E, static_cast<E>(From + static_cast<int>(I))>(), From + static_cast<int>(I)), ...);
            }
            static void found(Type& t, std::string_view enumerator, int value) {
                if (!enumerator.empty()) t.values.emplace_back(enumerator, std::to_string(value));
            }
            static std::string_view trimmed(std::string_view s) {
                while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
                while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
                return s;
            }
        };

        // ---- from the model to C# ----

        class Writer {
        public:
            Writer(const std::vector<Type*>& types, std::string_view name_space) : types_(types), name_space_(name_space) {}

            // The C# text; empty when there are problems.
            std::string text() {
                for (Type* t : types_) resolve(*t);
                for (Type* t : types_) examine(*t);
                if (!problems.empty()) return {};
                line(0, "// <auto-generated/>");
                line(0, "// XBuffer messages for C#, written by xbuffer_csharp.hpp from the C++ types. Do not edit.");
                line(0, "#pragma warning disable");
                line(0, "using System;");
                line(0, "using System.Runtime.CompilerServices;");
                line(0, "using System.Runtime.InteropServices;");
                line(0, "using XBufferNet;");
                line(0, "");
                line(0, "namespace " + std::string(name_space_) + " {");
                for (Type* t : types_) {
                    if (t->kind == Kind::enumeration) write_enum(*t);
                    else if (t->kind == Kind::variant) write_variant(*t);
                    else if (t->kind == Kind::array && t->value_array) write_array(*t);
                    else if (t->kind == Kind::record && t->view) write_view(*t);
                    else if (t->kind == Kind::record) write_struct(*t);
                }
                line(1, "// What the native core needs to know of these types.");
                line(1, "static partial class __Types {");
                for (Type* t : types_) write_table(*t);
                line(1, "}");
                line(0, "}");
                return std::move(out_);
            }
            std::vector<std::string> problems;

        private:
            const std::vector<Type*>& types_;
            std::string_view name_space_;
            std::string out_;

            void line(int depth, const std::string& text) {
                out_.append(static_cast<std::size_t>(depth) * 4, ' ').append(text).append("\n");
            }
            static std::string number(std::uint64_t n) { return std::to_string(n); }
            static std::string hex(std::uint64_t n) {
                char text[24];
                std::snprintf(text, sizeof text, "0x%016llx", static_cast<unsigned long long>(n));
                return text;
            }

            // A C# keyword needs an @ to be a name.
            static std::string escaped(const std::string& name) {
                static const std::set<std::string_view> keywords = {
                    "abstract", "as", "base", "bool", "break", "byte", "case", "catch", "char", "checked", "class",
                    "const", "continue", "decimal", "default", "delegate", "do", "double", "else", "enum", "event",
                    "explicit", "extern", "false", "finally", "fixed", "float", "for", "foreach", "goto", "if",
                    "implicit", "in", "int", "interface", "internal", "is", "lock", "long", "namespace", "new", "null",
                    "object", "operator", "out", "override", "params", "private", "protected", "public", "readonly",
                    "ref", "return", "sbyte", "sealed", "short", "sizeof", "stackalloc", "static", "string", "struct",
                    "switch", "this", "throw", "true", "try", "typeof", "uint", "ulong", "unchecked", "unsafe",
                    "ushort", "using", "virtual", "void", "volatile", "while"};
                return keywords.count(name) ? "@" + name : name;
            }
            // A type's C# name as part of another name: XOptional<int> is XOptional_int.
            static std::string part(const std::string& name) {
                std::string s;
                for (const char c : name) {
                    if (c == '<') s += '_';
                    else if (c != '>' && c != '@') s += c;
                }
                return s;
            }

            // ---- names, and which types C# reads in place ----

            void resolve(Type& t) {
                if (t.resolved) return;
                t.resolved = true;
                if (t.key) resolve(*t.key);
                if (t.element) resolve(*t.element);
                t.view = !t.schema_name.empty();
                t.has_bool = t.kind == Kind::boolean || (t.element && t.element->has_bool);
                const bool own_name = t.kind == Kind::record || t.kind == Kind::enumeration || t.kind == Kind::variant;
                if (own_name && t.name.empty()) t.name = escaped(t.given.empty() ? std::string(last_part(t.cpp)) : t.given);
                for (Member& m : t.members) {
                    // A variant is named after the first member that holds one.
                    Type* inner = m.type;
                    while (inner->element) inner = inner->element;
                    if (inner->kind == Kind::variant && !inner->resolved && inner->given.empty())
                        inner->name = part(t.name) + "_" + m.name;
                    resolve(*m.type);
                    if (t.kind == Kind::record) t.view |= m.type->view;
                    t.has_bool |= m.type->has_bool;
                }
                if (t.element) as_value(*t.element);
                if (!t.view) for (Member& m : t.members) as_value(*m.type);
                switch (t.kind) {
                    case Kind::scalar: t.name = t.scalar; break;
                    case Kind::boolean: t.name = "XBool"; break;
                    case Kind::string: t.view = true; t.name = "XString"; break;
                    case Kind::vector:
                        t.view = true;
                        t.name = (t.element->view ? "XVectorOf<" : "XVector<") + t.element->name + ">";
                        break;
                    case Kind::set:
                        t.view = true;
                        t.name = t.key->kind == Kind::string ? "XStringSet" : "XSet<" + t.key->name + ">";
                        break;
                    case Kind::map:
                        t.view = true;
                        t.name = (t.key->kind == Kind::string ? "XStringMap" : "XMap") + std::string(t.element->view ? "Of<" : "<") +
                                 (t.key->kind == Kind::string ? "" : t.key->name + ", ") + t.element->name + ">";
                        break;
                    case Kind::optional:
                        t.view = t.element->view;
                        t.name = (t.view ? "XOptionalOf<" : "XOptional<") + t.element->name + ">";
                        break;
                    case Kind::array:
                        t.view = t.element->view;
                        t.name = part(t.element->name) + "_x" + number(t.count);
                        break;
                    default: break;
                }
            }
            static void as_value(Type& t) {
                if (t.kind == Kind::array) t.value_array = true;
            }

            // ---- what has no C# counterpart ----

            void examine(const Type& t) {
                if (t.kind == Kind::record) {
                    for (const Member& m : t.members) {
                        const std::string where = t.cpp + "::" + m.name;
                        examine_use(where, *m.type);
                        const std::string own = escaped(m.name);
                        if (own == t.name)
                            problem(where, "a C# member cannot have the name of its type; rename the type with XBUFFER_CSHARP_NAME");
                        if (own == "XT" || own == "XCtl") problem(where, "the generated code needs this name for itself");
                    }
                }
                const bool declared = t.kind == Kind::record || t.kind == Kind::enumeration || t.kind == Kind::variant;
                if (declared && !identifier(part(t.name))) {
                    problem(t.cpp, "C# needs a name for this type: add XBUFFER_CSHARP_NAME(type, \"Name\")");
                } else if (declared || t.value_array) {
                    const auto [first, added] = names_.emplace(t.name, &t);
                    if (!added)
                        problem(t.cpp, "would have the same C# name as " + first->second->cpp + ", " + t.name +
                                           "; rename one with XBUFFER_CSHARP_NAME");
                }
            }

            // t as the type of a member, and the types inside it.
            void examine_use(const std::string& where, const Type& t) {
                if (t.problem) problem(where, std::string(t.problem) + " (" + t.cpp + ")");
                if (t.key) {
                    if (t.key->problem) examine_use(where, *t.key);
                    else if (t.key->own_order) problem(where, "an enum with a comparison operator of its own cannot be a key in C#");
                    else if (t.key->kind != Kind::scalar && t.key->kind != Kind::enumeration && t.key->kind != Kind::string)
                        problem(where, "a key must be a number, an enum or an XString in C# (" + t.key->cpp + ")");
                }
                if (t.element) {
                    examine_use(where, *t.element);
                    if (t.element->kind == Kind::array && t.element->view)
                        problem(where, "an array of strings or containers inside another container is not available in C#; "
                                       "put the array into a record");
                }
                if (t.kind == Kind::variant) {
                    std::set<std::string> seen;
                    for (const Member& m : t.members) {
                        examine_use(where, *m.type);
                        if (m.type->view) problem(where, "a root type cannot be an alternative of a variant in C# (" + m.type->cpp + ")");
                        if (!seen.insert(alternative(*m.type)).second)
                            problem(where, "two alternatives of this variant are the same type in C#, " + m.type->name);
                    }
                }
            }
            std::map<std::string, const Type*> names_;

            void problem(const std::string& where, const std::string& what) { problems.push_back(where + ": " + what); }

            // ---- the parts of the file ----

            // `head`, the items separated by commas, `tail`; long lists are wrapped.
            void list(int depth, const std::string& head, const std::vector<std::string>& items, const std::string& tail) {
                std::string text = head;
                int at = depth;
                for (std::size_t i = 0; i < items.size(); ++i) {
                    const std::string item = items[i] + (i + 1 < items.size() ? "," : tail);
                    if (text.size() + item.size() > 108) {
                        line(at, text);
                        text.clear();
                        at = depth + 1;
                    }
                    text += (text.empty() || text.back() == '(' ? "" : " ") + item;
                }
                line(at, text);
            }

            void write_enum(const Type& t) {
                line(1, "public enum " + t.name + " : " + t.scalar + " {");
                for (const auto& [name, value] : t.values) line(2, escaped(name) + " = " + value + ",");
                if (t.scanned && t.size > 1)
                    line(2, "// XBUFFER_CSHARP_ENUM names the values outside " +
                                std::string(t.scalar[0] == 'u' ? "0..255" : "-128..127") + ".");
                line(1, "}");
            }

            // A record without containers: a C# value with the layout of C++.
            void write_struct(const Type& t) {
                std::size_t align = 1;
                for (const Member& m : t.members) align = m.type->align > align ? m.type->align : align;
                const bool raised = t.align > align;    // alignas on the record
                if (raised) line(1, "[StructLayout(LayoutKind.Explicit, Size = " + number(t.size) + ")]");
                line(1, "public unsafe struct " + t.name + " {");
                if (raised) line(2, aligner(t.align));
                for (const Member& m : t.members) {
                    const std::string at = raised ? "[FieldOffset(" + number(m.offset) + ")] " : "";
                    if (m.type->kind == Kind::spare) line(2, at + "fixed byte __" + m.name + "[" + number(m.type->size) + "];");
                    else line(2, at + "public " + m.type->name + " " + escaped(m.name) + ";" + start(m));
                }
                line(1, "}");
            }
            static std::string aligner(std::size_t align) {
                return std::string("[FieldOffset(0)] readonly ") + (align == 8 ? "long" : align == 4 ? "int" : align == 2 ? "short" : "byte") +
                       " __align;";
            }

            void write_array(const Type& t) {
                const std::string& e = t.element->name;
                const bool scalar = t.element->kind == Kind::scalar;
                line(1, "public unsafe struct " + t.name + " {");
                if (scalar) {
                    line(2, "fixed " + e + " __e[" + number(t.count) + "];");
                } else {
                    std::vector<std::string> fields;
                    for (std::size_t i = 0; i < t.count; ++i) fields.push_back("__e" + number(i));
                    list(2, e, fields, ";");
                }
                line(2, "public int Length => " + number(t.count) + ";");
                line(2, "public " + e + " this[int index] {");
                const std::string check = " { XT.CheckIndex(index, " + number(t.count) + "); ";
                const std::string first = scalar ? "__e" : "&__e0";
                line(3, "get" + check + "fixed (" + e + "* e = " + first + ") return e[index]; }");
                line(3, "set" + check + "fixed (" + e + "* e = " + first + ") e[index] = value; }");
                line(2, "}");
                line(1, "}");
            }

            // The name of an alternative in Is... and As...
            static std::string alternative(const Type& t) {
                std::string s = part(t.name);
                if (t.kind == Kind::scalar) s[0] = static_cast<char>(s[0] - 'a' + 'A');
                return s;
            }

            void write_variant(const Type& t) {
                line(1, "// One of the values below, or empty.");
                line(1, "[StructLayout(LayoutKind.Explicit, Size = " + number(t.size) + ")]");
                line(1, "public unsafe struct " + t.name + " {");
                line(2, aligner(t.align));
                line(2, "[FieldOffset(0)] fixed byte __bytes[" + number(t.at) + "];");
                for (std::size_t i = 0; i < t.members.size(); ++i)
                    line(2, "[FieldOffset(0)] " + t.members[i].type->name + " __a" + number(i + 1) + ";");
                line(2, "[FieldOffset(" + number(t.at) + ")] byte __index;");
                line(2, "// 0: empty; above " + number(t.members.size()) + ": a value that only newer code knows.");
                line(2, "public int Index => __index;");
                for (std::size_t i = 0; i < t.members.size(); ++i) {
                    const std::string& type = t.members[i].type->name;
                    const std::string n = number(i + 1), as = alternative(*t.members[i].type);
                    line(2, "public bool Is" + as + " => __index == " + n + ";");
                    line(2, "public " + type + " As" + as + " { get { XT.CheckAlternative(__index, " + n + "); return __a" + n + "; } }");
                    line(2, "public static implicit operator " + t.name + "(" + type + " value) {");
                    line(3, "var v = default(" + t.name + ");");
                    line(3, "v.__a" + n + " = value;");
                    line(3, "v.__index = " + n + ";");
                    line(3, "return v;");
                    line(2, "}");
                }
                line(1, "}");
            }

            // A root, or a record with containers: read and changed in the buffer.
            void write_view(const Type& t) {
                const bool root = !t.schema_name.empty();
                const std::string& n = t.name;
                line(1, "public readonly unsafe struct " + n + " : IXView<" + n + ">" + (root ? ", IXRoot" : "") + " {");
                for (const Member& m : t.members) write_property(m);
                line(2, "readonly XCtl* __c;");
                line(2, "readonly uint __o, __v;");
                line(2, "byte* __p { [MethodImpl(XT.Inline)] get => XCtl.At(__c, __o, __v); }");
                line(2, "[MethodImpl(XT.Inline)]");
                line(2, "public " + n + "(XCtl* c, uint offset, uint version) { __c = c; __o = offset; __v = version; }");
                const std::string view = "IXView<" + n + ">.";
                line(2, "[MethodImpl(XT.Inline)]");
                line(2, n + " " + view + "At(XCtl* c, uint offset, uint version) => new " + n + "(c, offset, version);");
                line(2, "int " + view + "Stride { [MethodImpl(XT.Inline)] get => " + number(t.size) + "; }");
                line(2, "int " + view + "Align { [MethodImpl(XT.Inline)] get => " + number(t.align) + "; }");
                line(2, "XTypeRef " + view + "Type => __Types." + table_name(t) + ";");
                if (root) {
                    line(2, "string IXRoot.SchemaName => \"" + t.schema_name + "\";");
                    line(2, "ulong IXRoot.SchemaHash => " + hex(t.schema_hash) + ";");
                    line(2, "ulong IXRoot.TypeId => " + hex(t.type_id) + ";");
                    std::vector<std::string> digests;
                    for (const std::uint64_t d : t.digests) digests.push_back(hex(d));
                    line(2, "ReadOnlySpan<ulong> IXRoot.NameDigests => __digests;");
                    list(2, "static readonly ulong[] __digests = {", digests, " };");
                }
                line(1, "}");
            }

            // New content is all zero bytes in C#.
            static std::string start(const Member& m) {
                return m.start.empty() ? "" : "    // starts at " + m.start + " in C++, not in C#";
            }

            void write_property(const Member& m) {
                const Type& t = *m.type;
                if (t.kind == Kind::spare) return;
                const std::string name = " " + escaped(m.name), at = number(m.offset);
                const std::string get = " { [MethodImpl(XT.Inline)] get => ", set = "; [MethodImpl(XT.Inline)] set => ";
                if (t.view || t.kind == Kind::array) {
                    const bool array = t.kind == Kind::array;
                    const std::string type = array ? (t.view ? "XArrayOf<" : "XArray<") + t.element->name + ">" : t.name;
                    line(2, "public " + type + name + get + "new " + type + "(__c, __o + " + at + ", __v" +
                                (array ? ", " + number(t.count) : "") + "); }");
                } else if (t.kind == Kind::boolean) {
                    line(2, "public bool" + name + get + "__p[" + at + "] != 0" + set + "__p[" + at + "] = value ? (byte)1 : (byte)0; }" + start(m));
                } else {
                    const std::string place = "*(" + t.name + "*)(__p + " + at + ")";
                    line(2, "public " + t.name + name + get + place + set + place + " = value; }" + start(m));
                }
            }

            // ---- type tables ----

            static std::string table_name(const Type& t) { return "__" + part(t.name); }

            static std::string scalar_table(std::string_view scalar) {
                return scalar == "sbyte" ? "XT.I8" : scalar == "byte" ? "XT.U8" : scalar == "short" ? "XT.I16" :
                       scalar == "ushort" ? "XT.U16" : scalar == "int" ? "XT.I32" : scalar == "uint" ? "XT.U32" :
                       scalar == "long" ? "XT.I64" : scalar == "ulong" ? "XT.U64" : scalar == "float" ? "XT.F32" : "XT.F64";
            }

            std::string table(const Type& t) const {
                switch (t.kind) {
                    case Kind::boolean: return "XT.Bool";
                    case Kind::string: return "XT.String";
                    case Kind::vector: return "XT.Vector(" + table(*t.element) + ")";
                    case Kind::set: return "XT.Set(" + table(*t.key) + ")";
                    case Kind::map:
                        return "XT.Map<" + t.name + ">(" + table(*t.key) + ", " + table(*t.element) + ", " +
                               number(t.count) + ", " + number(t.at) + ")";
                    case Kind::optional:
                        if (t.view) return "XT.Optional(" + number(t.size) + ", " + number(t.align) + ", " + table(*t.element) + ")";
                        return "XT.Plain<" + t.name + ">(" + number(t.size) + ", " + number(t.align) +
                               (t.has_bool ? ", (" + number(t.element->align) + ", " + table(*t.element) + ")" : "") + ")";
                    case Kind::array:
                        if (!t.value_array) return "XT.Array(" + table(*t.element) + ", " + number(t.count) + ")";
                        [[fallthrough]];
                    case Kind::record:
                    case Kind::variant: return table_name(t);
                    default: return t.plain_char ? "XT.Char" : scalar_table(t.scalar);
                }
            }

            // Neither checked nor moved apart from the record it lies in.
            static bool is_bare(const Type& t) {
                return t.kind == Kind::array ? is_bare(*t.element)
                                             : t.kind == Kind::scalar || t.kind == Kind::enumeration || t.kind == Kind::spare;
            }

            // The tables a table names come before it.
            void write_table(Type& t) {
                if (t.tabled) return;
                t.tabled = true;
                if (t.key) write_table(*t.key);
                if (t.element) write_table(*t.element);
                for (Member& m : t.members) write_table(*m.type);
                if (t.kind != Kind::record && t.kind != Kind::variant && !(t.kind == Kind::array && t.value_array)) return;
                std::vector<std::string> items{number(t.size), number(t.align)};
                if (t.kind == Kind::array && t.has_bool)
                    items.push_back("(0, XT.Array(" + table(*t.element) + ", " + number(t.count) + "))");
                for (const Member& m : t.members) {
                    if (t.view ? !is_bare(*m.type) : m.type->has_bool) items.push_back("(" + number(m.offset) + ", " + table(*m.type) + ")");
                }
                list(2, "internal static readonly XTypeRef " + table_name(t) + " = " +
                            (t.view ? "XT.Record(" : "XT.Plain<" + t.name + ">("), items, ");");
            }
        };

        // Leaves a file that already has this text alone, so that a build does
        // not see it change.
        inline int save(const char* path, const std::string& text) {
            {
                std::ifstream old(path, std::ios::binary);
                if (old && std::string(std::istreambuf_iterator<char>(old), {}) == text) return 0;
            }
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
            out.close();
            if (out) return 0;
            std::fprintf(stderr, "xbuffer_csharp: cannot write %s\n", path);
            return 1;
        }

        inline int run(const Model& model, const char* path, const Options& options) {
            Writer writer(model.order, options.name_space);
            const std::string text = writer.text();
            for (const std::string& problem : writer.problems) std::fprintf(stderr, "xbuffer_csharp: %s\n", problem.c_str());
            if (!writer.problems.empty()) return 1;
            if (path != nullptr) return save(path, text);
            std::fprintf(stderr, "xbuffer_csharp: name the file to write\n");
            return 1;
        }
    } // namespace gen

    // Writes one C# file with the types of these messages and every type they
    // use. Returns main's exit code: 0, or 1 after printing to stderr why
    // there is no file.
    template <typename... Roots>
    int generate(const char* path, const Options& options = {}) {
        static_assert(sizeof...(Roots) != 0, "generate<Roots...>: name the message types");
        gen::Model model;
        (model.add_root<Roots>(), ...);
        return gen::run(model, path, options);
    }
} // namespace xbuffer::csharp

#endif
