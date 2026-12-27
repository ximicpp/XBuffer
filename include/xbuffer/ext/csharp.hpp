// Writes the C# code of message types; for a small program of the build, not for the game. docs/CSHARP.md has the rest.
//
//     int main(int, char** argv) {
//         return xbuffer::csharp::generate<WorldView, PlayerState>(argv[1]);
//     }
#pragma once

#include <xbuffer/xbuffer.hpp>

#include <algorithm>
#include <array>
#include <bit>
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

// The C# name of a record or enum. Without it: the last part of the C++ name.
#define XBUFFER_CSHARP_NAME(T, NAME)                       \
    template <>                                            \
    struct xbuffer::csharp::Named<T> {                     \
        static constexpr std::string_view value = NAME;    \
    };

// The enumerators of an enum. Needed if values lie outside -128 to 127, or 0 to 255 without a sign: the others are found.
#define XBUFFER_CSHARP_ENUM(T, ...)                               \
    template <>                                                   \
    struct xbuffer::csharp::Enumerators<T> {                      \
        static constexpr std::string_view names = #__VA_ARGS__;   \
        static std::vector<T> values() {                          \
            using enum T;                                         \
            return {__VA_ARGS__};                                 \
        }                                                         \
    };

namespace xbuffer::csharp {

struct Options {
    std::string_view name_space = "Messages";   // of the C# types
};

template <class T>
struct Named {
    static constexpr std::string_view value{};
};
template <class T>
struct Enumerators {
    static constexpr std::string_view names{};
};

namespace writer {

using image::Kind;
using image::Member;

// ---------------------------------------------------------------- names of C++

// Clang: "... [T = int]"; GCC: "... [with T = int; std::string_view = ...]".
constexpr std::size_t end_of_argument(std::string_view text, std::size_t from) {
    const std::size_t semicolon = text.find(';', from);
    return semicolon != text.npos ? semicolon : text.rfind(']');
}
template <class T>
constexpr std::string_view spelled() {
#if defined(_MSC_VER) && !defined(__clang__)
    constexpr std::string_view text = __FUNCSIG__;
    constexpr std::size_t from = text.find("spelled<") + 8;
    constexpr std::size_t to = text.rfind(">(");
#else
    constexpr std::string_view text = __PRETTY_FUNCTION__;
    constexpr std::size_t from = text.find("T = ") + 4;
    constexpr std::size_t to = end_of_argument(text, from);
#endif
    return text.substr(from, to - from);
}
// MSVC: "struct Unit".
constexpr std::string_view without_tag(std::string_view name) {
    for (const std::string_view tag : {"struct ", "class ", "enum "}) {
        if (name.starts_with(tag)) {
            return name.substr(tag.size());
        }
    }
    return name;
}

constexpr bool is_identifier(std::string_view name) {
    for (const char c : name) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return !name.empty() && !(name[0] >= '0' && name[0] <= '9');
}
// What is behind the last "::", or nothing if that is no identifier.
constexpr std::string_view last_part(std::string_view name) {
    name.remove_prefix(name.rfind(':') + 1);
    return is_identifier(name) ? name : std::string_view{};
}
// The name of this value, or nothing.
template <class E, E VALUE>
constexpr std::string_view enumerator() {
#if defined(_MSC_VER) && !defined(__clang__)
    constexpr std::string_view text = __FUNCSIG__;
    constexpr std::size_t to = text.rfind(">(");
    constexpr std::size_t from = text.rfind(',', to) + 1;
#else
    constexpr std::string_view text = __PRETTY_FUNCTION__;
    constexpr std::size_t from = text.find("VALUE = ") + 8;
    constexpr std::size_t to = end_of_argument(text, from);
#endif
    return last_part(text.substr(from, to - from));
}

// ---------------------------------------------------------------- the types

struct Type;
struct Field {
    std::string name;
    std::uint32_t offset;
    Type* type;
};
struct Type {
    // From C++.
    bool declared = false;                      // C# gets a type with this name: a record or an enum
    Kind kind = Kind::record;
    std::string cpp;                            // its name as this compiler writes it: for messages only
    std::uint32_t size = 0;
    std::uint32_t align = 0;
    std::uint32_t count = 0;                    // of an array
    Type* element = nullptr;                    // or the key of a map
    Type* value = nullptr;
    std::vector<Field> fields;
    Type* before = nullptr;                     // the version before this one
    std::string number;                         // the C# type of a number, or of those of an enum
    std::vector<std::pair<std::uint32_t, unsigned>> start;   // the bytes of T{} that are not 0
    std::vector<std::pair<std::string, std::string>> enumerators;
    bool found = false;                         // the enumerators are those of the values that were tried
    std::string_view given;                     // XBUFFER_CSHARP_NAME
    const image::Message* message = nullptr;    // of a root

    // For C#.
    bool in_use = false;                        // not only a version before
    bool is_view = false;                       // read in place; the others are C# values
    bool in_value = false;                      // an array in a value or in a list: a struct of its own
    bool has_optional = false;                  // a C# value that needs a clean-up when it is stored
    bool has_table = false;
    std::string name;
};

template <class T>
constexpr const char* number_type() {
    if constexpr (std::is_same_v<T, bool>) {
        return "XBool";
    } else if constexpr (std::is_floating_point_v<T>) {
        return sizeof(T) == 4 ? "float" : "double";
    } else if constexpr (std::is_same_v<T, char>) {
        return "byte";
    } else if constexpr (std::is_signed_v<T>) {
        return sizeof(T) == 1 ? "sbyte" : sizeof(T) == 2 ? "short" : sizeof(T) == 4 ? "int" : "long";
    } else {
        return sizeof(T) == 1 ? "byte" : sizeof(T) == 2 ? "ushort" : sizeof(T) == 4 ? "uint" : "ulong";
    }
}

// All types of some messages, each once, in the order in which they are met.
class Types {
public:
    template <class T>
    void add_message() {
        add<T>().message = &image::message_of<T>();
    }
    const std::vector<Type*>& all() const { return mOrder; }

private:
    template <class T>
    Type& add() {
        std::unique_ptr<Type>& slot = mTypes[spelled<T>()];
        if (slot != nullptr) {
            return *slot;
        }
        slot = std::make_unique<Type>();
        Type& type = *slot;
        mOrder.push_back(&type);
        constexpr Kind kind = image::kind_of<T>();
        type.kind = kind;
        type.cpp = without_tag(spelled<T>());
        type.size = sizeof(T);
        type.align = alignof(T);
        type.given = Named<T>::value;
        if constexpr (std::is_enum_v<T>) {
            type.number = number_type<std::underlying_type_t<T>>();
            type.declared = !std::is_same_v<T, std::byte>;
            if (type.declared) {
                add_enumerators<T>(type);
            }
        } else if constexpr (std::is_arithmetic_v<T>) {
            type.number = number_type<T>();
        } else if constexpr (kind == Kind::record) {
            type.declared = true;
            add_record<T>(type);
        } else if constexpr (kind != Kind::string && kind != Kind::spare) {
            type.element = &add<typename image::Container<T>::element>();
        }
        if constexpr (kind == Kind::map) {
            type.value = &add<typename image::Container<T>::value>();
        }
        if constexpr (kind == Kind::array) {
            type.count = image::Container<T>::count;
        }
        return type;
    }

    template <class T>
    void add_record(Type& type) {
        image::Record<T>::each([&]<class V>(Member<V> member) {
            type.fields.push_back({std::string(member.name), member.offset, &add<V>()});
        });
        std::vector<std::byte> start(sizeof(T));
        copy_values(*std::make_unique<T>(), start.data());
        for (std::uint32_t at = 0; at != start.size(); ++at) {
            if (start[at] != std::byte{0}) {
                type.start.emplace_back(at, std::to_integer<unsigned>(start[at]));
            }
        }
        if constexpr (!std::is_void_v<image::VersionBefore<T>>) {
            type.before = &add<image::VersionBefore<T>>();
        }
    }
    // Without the padding. Containers start empty, as zeros.
    template <class T>
    static void copy_values(const T& value, std::byte* to) {
        constexpr Kind kind = image::kind_of<T>();
        if constexpr (kind == Kind::record) {
            image::Record<T>::each([&]<class V>(Member<V> member) {
                copy_values(*image::object_at<V>(image::bytes_at(&value) + member.offset), to + member.offset);
            });
        } else if constexpr (kind == Kind::array) {
            for (const auto& element : value) {
                copy_values(element, to);
                to += sizeof(element);
            }
        } else if constexpr (std::is_scalar_v<T> || kind == Kind::spare) {
            std::memcpy(to, &value, sizeof(T));
        }
    }

    template <class E>
    static void add_enumerators(Type& type) {
        using Number = std::underlying_type_t<E>;
        std::string_view names = Enumerators<E>::names;
        type.found = names.empty();
        if constexpr (Enumerators<E>::names.empty()) {
            constexpr int first = std::is_signed_v<Number> ? -128 : 0;
            [&]<int... I>(std::integer_sequence<int, I...>) {
                (add_enumerator(type, enumerator<E, static_cast<E>(first + I)>(), first + I), ...);
            }(std::make_integer_sequence<int, 256>{});
        } else {
            for (const E value : Enumerators<E>::values()) {
                const std::size_t comma = std::min(names.find(','), names.size());
                std::string_view name = names.substr(0, comma);
                names.remove_prefix(std::min(comma + 1, names.size()));
                name.remove_prefix(std::min(name.find_first_not_of(" \t\n"), name.size()));
                name.remove_suffix(name.size() - 1 - name.find_last_not_of(" \t\n"));
                add_enumerator(type, last_part(name), static_cast<Number>(value));
            }
        }
    }
    template <class Number>
    static void add_enumerator(Type& type, std::string_view name, Number value) {
        if (!name.empty()) {
            type.enumerators.emplace_back(name, std::to_string(+value));
        }
    }

    std::map<std::string_view, std::unique_ptr<Type>> mTypes;
    std::vector<Type*> mOrder;
};

// ---------------------------------------------------------------- the text

class Writer {
public:
    explicit Writer(const std::vector<Type*>& types) : mTypes(types) {
        for (Type* const type : types) {
            if (type->message != nullptr) {
                use(*type);
            }
        }
        for (const Type* const type : types) {
            if (type->in_use) {
                examine(*type);
            }
        }
    }

    // Why there is no text.
    const std::vector<std::string>& problems() const { return mProblems; }

    std::string text(std::string_view name_space) {
        mText.clear();
        line(0, "// <auto-generated/>");
        line(0, "// The messages of XBuffer in C#, written by xbuffer/ext/csharp.hpp from the C++ types. Do not edit.");
        line(0, "#pragma warning disable");
        line(0, "using System.Runtime.CompilerServices;");
        line(0, "using XBufferNet;");
        line(0, "");
        line(0, "namespace " + std::string(name_space) + " {");
        for (Type* const type : mTypes) {
            type->has_table = false;
            if (!type->in_use) {
                continue;
            }
            if (type->kind == Kind::array && type->in_value) {
                write_array(*type);
            } else if (type->declared) {
                type->kind != Kind::record ? write_enum(*type) : type->is_view ? write_view(*type) : write_value(*type);
            }
        }
        line(1, "// What the native library has to know of these types.");
        line(1, "static unsafe class __Types {");
        for (Type* const type : mTypes) {
            write_table(*type);
        }
        line(1, "}");
        line(0, "}");
        return std::move(mText);
    }

private:
    static std::string number(std::uint32_t value) { return std::to_string(value); }

    // A C# keyword needs an @ to be a name.
    static std::string escaped(const std::string& name) {
        static const std::set<std::string_view> keywords{
            "abstract", "as", "base", "bool", "break", "byte", "case", "catch", "char", "checked", "class", "const",
            "continue", "decimal", "default", "delegate", "do", "double", "else", "enum", "event", "explicit", "extern",
            "false", "finally", "fixed", "float", "for", "foreach", "goto", "if", "implicit", "in", "int", "interface",
            "internal", "is", "lock", "long", "namespace", "new", "null", "object", "operator", "out", "override", "params",
            "private", "protected", "public", "readonly", "ref", "return", "sbyte", "sealed", "short", "sizeof", "stackalloc",
            "static", "string", "struct", "switch", "this", "throw", "true", "try", "typeof", "uint", "ulong", "unchecked",
            "unsafe", "ushort", "using", "virtual", "void", "volatile", "while"};
        return keywords.contains(name) ? "@" + name : name;
    }
    // As a part of another name: XOptional<int> becomes XOptional_int.
    static std::string joined(const std::string& name) {
        std::string result;
        for (const char c : name) {
            if (c == '<') {
                result += '_';
            } else if (c != '>' && c != '@') {
                result += c;
            }
        }
        return result;
    }

    // Gives the type its C# name.
    void use(Type& type) {
        if (type.in_use) {
            return;
        }
        type.in_use = true;
        for (Type* const inner : {type.element, type.value}) {
            if (inner != nullptr) {
                use(*inner);
                inner->in_value = true;
                type.has_optional |= inner->has_optional;
            }
        }
        type.is_view = type.message != nullptr;
        type.has_optional |= type.kind == Kind::optional;
        for (const Field& field : type.fields) {
            use(*field.type);
            type.is_view |= field.type->is_view;
            type.has_optional |= field.type->has_optional;
        }
        for (const Field& field : type.fields) {
            field.type->in_value |= !type.is_view;
        }
        switch (type.kind) {
        case Kind::string:
            type.is_view = true;
            type.name = "XString";
            break;
        case Kind::vector:
            type.is_view = true;
            type.name = (type.element->is_view ? "XVectorOf<" : "XVector<") + type.element->name + ">";
            break;
        case Kind::map: {
            const bool text = type.element->kind == Kind::string;
            type.is_view = true;
            type.name = std::string(text ? "XStringMap" : "XMap") + (type.value->is_view ? "Of<" : "<") +
                        (text ? "" : type.element->name + ", ") + type.value->name + ">";
            break;
        }
        case Kind::optional:
            type.is_view = type.element->is_view;
            type.name = (type.is_view ? "XOptionalOf<" : "XOptional<") + type.element->name + ">";
            break;
        case Kind::array:
            type.is_view = type.element->is_view;
            type.name = type.element->kind == Kind::character ? "char" : joined(type.element->name);
            type.name += "_x" + number(type.count);
            break;
        default:
            type.name = type.number;
            if (type.declared) {
                type.name = escaped(std::string(!type.given.empty() ? type.given : last_part(type.cpp)));
            }
            break;
        }
    }

    // ---- what C# does not have

    void problem(const std::string& where, const std::string& what) { mProblems.push_back(where + ": " + what); }
    void examine(const Type& type) {
        for (const Field& field : type.fields) {
            const std::string where = type.cpp + "::" + field.name;
            examine_use(where, *field.type);
            const std::string name = escaped(field.name);
            if (name == type.name) {
                problem(where, "a C# member cannot have the name of its type; rename the type with XBUFFER_CSHARP_NAME");
            } else if (name == "XT" || name == "XCtl") {
                problem(where, "the generated code needs this name for itself");
            }
        }
        if (type.declared && !is_identifier(joined(type.name))) {
            problem(type.cpp, "C# needs a name for this type: XBUFFER_CSHARP_NAME(type, \"Name\")");
        } else if (type.declared || (type.kind == Kind::array && type.in_value)) {
            const auto [first, added] = mNames.emplace(type.name, &type);
            if (!added) {
                problem(type.cpp, "it would have the C# name of " + first->second->cpp + ", " + type.name +
                                      "; rename one with XBUFFER_CSHARP_NAME");
            }
        }
    }
    void examine_use(const std::string& where, const Type& type) {
        if (type.kind == Kind::map && type.element->kind == Kind::record) {
            problem(where, "a key is an integer, an enum or an XString in C#, not a record (" + type.element->cpp + ")");
        }
        for (const Type* const inner : {type.element, type.value}) {
            if (inner != nullptr) {
                examine_use(where, *inner);
                if (inner->kind == Kind::array && inner->is_view) {
                    problem(where, "C# has no arrays of strings or containers inside another container; put the array into a "
                                   "record");
                }
            }
        }
    }

    // ---- lines

    void line(std::size_t depth, const std::string& text) { mText.append(4 * depth, ' ').append(text).append("\n"); }
    // head item, item, ... tail; long ones in several lines.
    void list(std::size_t depth, const std::string& head, const std::vector<std::string>& items, const std::string& tail) {
        std::string text = head;
        std::size_t at = depth;
        for (std::size_t i = 0; i != items.size(); ++i) {
            const std::string item = items[i] + (i + 1 != items.size() ? "," : tail);
            if (text.size() + item.size() > 110) {
                line(at, text);
                text.clear();
                at = depth + 1;
            }
            text += (text.empty() || text.back() == '(' ? "" : " ") + item;
        }
        line(at, text);
    }

    void write_enum(const Type& type) {
        line(1, "public enum " + type.name + " : " + type.number + " {");
        for (const auto& [name, value] : type.enumerators) {
            line(2, escaped(name) + " = " + value + ",");
        }
        if (type.found && type.size > 1) {
            line(2, std::string("// XBUFFER_CSHARP_ENUM names values outside ") +
                        (type.kind == Kind::signed_enum ? "-128 to 127." : "0 to 255."));
        }
        line(1, "}");
    }

    // A record without containers: a C# value that lies in memory as in C++.
    void write_value(const Type& type) {
        line(1, "public unsafe struct " + type.name + " : IXValue {");
        bool has_default = false;
        for (const Field& field : type.fields) {
            has_default |= field.name == "Default";
            if (field.type->kind == Kind::spare) {
                line(2, "fixed byte __" + field.name + "[" + number(field.type->size) + "];");
            } else {
                line(2, "public " + field.type->name + " " + escaped(field.name) + ";");
            }
        }
        if (!type.start.empty() && !has_default) {
            line(2, "// As C++ starts it; `new` and `default` are all zeros.");
            line(2, "public static " + type.name + " Default => XT.Default<" + type.name + ">();");
        }
        line(2, "XTypeRef IXValue.Type => __Types." + table_name(type) + ";");
        line(1, "}");
    }
    void write_array(const Type& type) {
        const std::string& element = type.element->name;
        const bool numbers = !type.element->number.empty() && element != "XBool" && !type.element->declared;
        line(1, "public unsafe struct " + type.name + " : IXValue {");
        if (numbers) {
            line(2, "fixed " + element + " __e[" + number(type.count) + "];");
        } else {
            std::vector<std::string> fields;
            for (std::uint32_t i = 0; i != type.count; ++i) {
                fields.push_back("__e" + number(i));
            }
            list(2, element, fields, ";");
        }
        const std::string pointer = "fixed (" + element + "* e = " + (numbers ? "__e" : "&__e0") + ") ";
        line(2, "public int Length => " + number(type.count) + ";");
        line(2, "public " + element + " this[int index] {");
        line(3, "get { XT.CheckIndex(index, Length); " + pointer + "return e[index]; }");
        line(3, "set { XT.CheckIndex(index, Length); " + pointer + "e[index] = value; }");
        line(2, "}");
        line(2, "XTypeRef IXValue.Type => __Types." + table_name(type) + ";");
        line(1, "}");
    }

    // A message, or a record with containers: read and changed where it lies.
    void write_view(const Type& type) {
        const std::string& name = type.name;
        const std::string view = "IXView<" + name + ">";
        line(1, "public readonly unsafe struct " + name + " : " + view + (type.message != nullptr ? ", IXMessage" : "") + " {");
        for (const Field& field : type.fields) {
            write_property(field);
        }
        line(2, "readonly XCtl* __c;");
        line(2, "readonly byte* __p;");
        line(2, "readonly uint __v;");
        line(2, "byte* __r { [MethodImpl(XT.Inline)] get => XCtl.Read(__c, __p, __v); }");
        line(2, "byte* __w { [MethodImpl(XT.Inline)] get => XCtl.Write(__c, __p, __v); }");
        line(2, "[MethodImpl(XT.Inline)]");
        line(2, "public " + name + "(XCtl* c, byte* place, uint version) { __c = c; __p = place; __v = version; }");
        line(2, "[MethodImpl(XT.Inline)]");
        line(2, name + " " + view + ".At(XCtl* c, byte* place, uint version) => new " + name + "(c, place, version);");
        line(2, "int " + view + ".Stride { [MethodImpl(XT.Inline)] get => " + number(type.size) + "; }");
        line(2, "int " + view + ".Align { [MethodImpl(XT.Inline)] get => " + number(type.align) + "; }");
        line(2, "XTypeRef " + view + ".Type => __Types." + table_name(type) + ";");
        if (type.message != nullptr) {
            char fingerprint[24];
            std::snprintf(fingerprint, sizeof fingerprint, "0x%016llx",
                          static_cast<unsigned long long>(image::fingerprint_of(*type.message)));
            line(2, "string IXMessage.Name => \"" + in_quotes(type.message->name) + "\";");
            line(2, std::string("ulong IXMessage.Fingerprint => ") + fingerprint + ";");
            line(2, std::string("bool IXMessage.ToPlayers => ") + (type.message->to_players ? "true;" : "false;"));
        }
        line(1, "}");
    }
    static std::string in_quotes(std::string_view text) {
        std::string result;
        for (const char c : text) {
            result += c == '"' || c == '\\' ? "\\" : "";
            result += c;
        }
        return result;
    }
    void write_property(const Field& field) {
        const Type& type = *field.type;
        const std::string at = number(field.offset);
        const std::string get = " " + escaped(field.name) + " { [MethodImpl(XT.Inline)] get => ";
        const std::string set = "; [MethodImpl(XT.Inline)] set => ";
        if (type.kind == Kind::spare) {
            return;
        }
        if (type.kind == Kind::array) {
            const std::string view = (type.is_view ? "XArrayOf<" : "XArray<") + type.element->name + ">";
            line(2, "public " + view + get + "new " + view + "(__c, __p + " + at + ", __v, " + number(type.count) + "); }");
        } else if (type.is_view) {
            line(2, "public " + type.name + get + "new " + type.name + "(__c, __p + " + at + ", __v); }");
        } else if (type.kind == Kind::boolean) {
            line(2, "public bool" + get + "__r[" + at + "] != 0" + set + "__w[" + at + "] = value ? (byte)1 : (byte)0; }");
        } else {
            const std::string pointer = "(" + type.name + "*)";
            line(2, "public " + type.name + get + "*" + pointer + "(__r + " + at + ")" + set +
                        (type.has_optional ? "XT.Put(__w + " + at + ", value); }"
                                           : "*" + pointer + "(__w + " + at + ") = value; }"));
        }
    }

    // ---- tables

    std::string table_name(const Type& type) {
        if (type.in_use) {
            return "__" + joined(type.name);
        }
        const auto [at, added] = mBefore.emplace(&type, mBefore.size() + 1);
        return "__Before" + std::to_string(at->second);
    }
    std::string table(const Type& type) {
        switch (type.kind) {
        case Kind::spare:
            return "XT.Spare(" + number(type.size) + ")";
        case Kind::unsigned_int:
        case Kind::signed_int:
        case Kind::floating:
            return std::string("XT.") + (type.kind == Kind::unsigned_int ? "U" : type.kind == Kind::signed_int ? "I" : "F") +
                   number(8 * type.size);
        case Kind::boolean:
            return "XT.Bool";
        case Kind::character:
            return "XT.Char";
        case Kind::unsigned_enum:
        case Kind::signed_enum:
            return "XT.Enum<" + type.number + ">()";
        case Kind::string:
            return "XT.String";
        case Kind::vector:
            return "XT.Vector(" + table(*type.element) + ")";
        case Kind::map:
            return "XT.Map(" + table(*type.element) + ", " + table(*type.value) + ")";
        case Kind::optional:
            return "XT.Optional(" + table(*type.element) + ")";
        case Kind::array:
            if (!has_own_table(type)) {
                return "XT.Array(" + table(*type.element) + ", " + number(type.count) + ")";
            }
            [[fallthrough]];
        case Kind::record:
            break;
        }
        return table_name(type);
    }
    static bool has_own_table(const Type& type) {
        return type.kind == Kind::record || (type.kind == Kind::array && type.in_use && type.in_value && !type.is_view);
    }

    // A table comes behind those that it names.
    void write_table(Type& type) {
        if (type.has_table) {
            return;
        }
        type.has_table = true;
        for (Type* const inner : {type.element, type.value, type.before}) {
            if (inner != nullptr) {
                write_table(*inner);
            }
        }
        for (const Field& field : type.fields) {
            write_table(*field.type);
        }
        if (!has_own_table(type)) {
            return;
        }
        const std::string head = "internal static readonly XTypeRef " + table_name(type) + " = ";
        const bool is_value = type.in_use && !type.is_view;
        const std::string start = is_value ? "XT.Value<" + type.name + ">(" : "";
        const std::string tail = is_value ? "));" : ");";
        if (type.kind == Kind::array) {
            line(2, head + start + "XT.Array(" + table(*type.element) + ", " + number(type.count) + tail);
            return;
        }
        std::vector<std::string> bytes;
        for (const auto& [at, byte] : type.start) {
            bytes.push_back("(" + number(at) + ", " + number(byte) + ")");
        }
        std::vector<std::string> items{number(type.size), number(type.align)};
        if (!bytes.empty()) {
            list(2, "static readonly (int, byte)[] " + table_name(type) + "_start = {", bytes, " };");
        }
        items.push_back(!bytes.empty() ? table_name(type) + "_start" : "null");
        items.push_back(type.before != nullptr ? table_name(*type.before) : "default");
        for (const Field& field : type.fields) {
            items.push_back("(\"" + field.name + "\", " + number(field.offset) + ", " + table(*field.type) + ")");
        }
        list(2, head + start + "XT.Record(", items, tail);
    }

    const std::vector<Type*>& mTypes;
    std::map<std::string, const Type*> mNames;
    std::map<const Type*, std::size_t> mBefore;
    std::vector<std::string> mProblems;
    std::string mText;
};

// Leaves a file that has this text already as it is: a build does not see it change.
inline bool save(const char* path, const std::string& text) {
    if (std::ifstream old(path, std::ios::binary); old && std::string(std::istreambuf_iterator<char>(old), {}) == text) {
        return true;
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    if (!file) {
        std::fprintf(stderr, "xbuffer::csharp: cannot write %s\n", path);
    }
    return !file.fail();
}

}  // namespace writer

// Writes one C# file with these messages and all types in them. The result is for main() to return: 0, or 1 after it has
// written to stderr why there is no file.
template <class... MESSAGES>
int generate(const char* path, const Options& options = {}) {
    static_assert(sizeof...(MESSAGES) != 0, "generate<MESSAGES...>: it needs the types of the messages");
    static_assert(std::endian::native == std::endian::little || sizeof...(MESSAGES) == 0,
                  "XBuffer: C# runs on little-endian hosts; write its code on one of them");
    writer::Types types;
    (types.add_message<MESSAGES>(), ...);
    writer::Writer writer(types.all());
    for (const std::string& problem : writer.problems()) {
        std::fprintf(stderr, "xbuffer::csharp: %s\n", problem.c_str());
    }
    if (path == nullptr) {
        std::fprintf(stderr, "xbuffer::csharp: it needs the name of the file to write\n");
        return 1;
    }
    return writer.problems().empty() && writer::save(path, writer.text(options.name_space)) ? 0 : 1;
}

}  // namespace xbuffer::csharp
