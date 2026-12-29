// Writes the Python module of message types; for a small program of the build, not for the game. python/README.md has the rest.
//
//     int main(int, char** argv) {
//         return xbuffer::python::generate<WorldView, PlayerState>(argv[1]);
//     }
//
// It goes through the C++ types with the generator for C#: what XBUFFER_CSHARP_NAME and XBUFFER_CSHARP_ENUM say is the same in
// both languages.
#pragma once

#include <xbuffer/ext/csharp.hpp>

#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace xbuffer::python {

namespace writer {

using csharp::writer::Field;
using csharp::writer::Type;
using image::Kind;

class Writer {
public:
    explicit Writer(const std::vector<Type*>& types) {
        for (const Type* const type : types) {
            if (type->message != nullptr) {
                write(*type);
            }
        }
    }

    // Why there is no text.
    const std::vector<std::string>& problems() const { return mProblems; }

    std::string text() const {
        return "# Written by xbuffer/ext/python.hpp from the C++ types. Do not edit.\n"
               "\"\"\"The messages of XBuffer in Python.\"\"\"\n"
               "from __future__ import annotations\n"
               "\n"
               "import enum\n"
               "\n"
               "from xbuffer import declare as _x\n" +
               mText;
    }

private:
    static std::string number(std::uint32_t value) { return std::to_string(value); }

    // A Python keyword gets an underscore to be a name.
    static std::string escaped(std::string_view name) {
        static const std::set<std::string_view> keywords{
            "False", "None", "True", "and", "as", "assert", "async", "await", "break", "class", "continue", "def", "del", "elif",
            "else", "except", "finally", "for", "from", "global", "if", "import", "in", "is", "lambda", "nonlocal", "not", "or",
            "pass", "raise", "return", "try", "while", "with", "yield"};
        return std::string(name) + (keywords.contains(name) ? "_" : "");
    }
    static std::string quoted(std::string_view text) {
        std::string result = "\"";
        for (const char c : text) {
            result += c == '"' || c == '\\' ? "\\" : "";
            result += c;
        }
        return result + "\"";
    }

    void line(std::size_t depth, const std::string& text) { mText.append(4 * depth, ' ').append(text).append("\n"); }
    void problem(const std::string& where, const std::string& what) { mProblems.push_back(where + ": " + what); }

    // A type comes behind those that it names. Those before it can be older versions, which get no class.
    void write(const Type& type) {
        if (!mWritten.insert(&type).second) {
            return;
        }
        for (const Type* const inner : {type.element, type.value}) {
            if (inner != nullptr) {
                write(*inner);
            }
        }
        for (const Field& field : type.fields) {
            write(*field.type);
        }
        if (!type.declared) {
            return;
        }
        if (type.before != nullptr) {
            write_version(*type.before);
        }
        name(type);
        type.kind == Kind::record ? write_record(type) : write_enum(type);
    }
    void name(const Type& type) {
        const std::string name = escaped(!type.given.empty() ? type.given : csharp::writer::last_part(type.cpp));
        if (!csharp::writer::is_identifier(name)) {
            problem(type.cpp, "Python needs a name for this type: XBUFFER_CSHARP_NAME(type, \"Name\")");
        }
        if (name == "_x" || name == "annotations") {
            problem(type.cpp, "the generated code needs this name for itself; rename the type with XBUFFER_CSHARP_NAME");
        }
        const auto [first, added] = mTypeOf.emplace(name, &type);
        if (!added) {
            problem(type.cpp, "it would have the Python name of " + first->second->cpp + ", " + name +
                                  "; rename one with XBUFFER_CSHARP_NAME");
        }
        mNames[&type] = name;
    }

    void write_enum(const Type& type) {
        mText += "\n\n";
        line(0, "@_x.enum(" + integer(type) + ")");
        line(0, "class " + mNames[&type] + "(enum.IntEnum):");
        for (const auto& [name, value] : type.enumerators) {
            // Python has another meaning for a member `mro`.
            line(1, (name == "mro" ? "mro_" : escaped(name)) + " = " + value);
        }
        if (type.found && type.size > 1) {
            line(1, std::string("# XBUFFER_CSHARP_ENUM names values outside ") +
                        (type.kind == Kind::signed_enum ? "-128 to 127." : "0 to 255."));
        }
        if (type.enumerators.empty()) {
            line(1, "pass");
        }
    }

    void write_record(const Type& type) {
        std::vector<std::string> options{"_x.Record", "size=" + number(type.size), "align=" + number(type.align)};
        if (!type.start.empty()) {   // the bytes of T{} that are not 0
            const std::size_t first = options.size();
            for (const auto& [at, byte] : type.start) {
                options.push_back(number(at) + ": " + number(byte));
            }
            options[first].insert(0, "start={");
            options.back() += "}";
        }
        if (type.before != nullptr) {
            options.push_back("before=" + expression(*type.before));
        }
        if (type.message != nullptr) {
            char fingerprint[24];
            std::snprintf(fingerprint, sizeof fingerprint, "0x%016llx",
                          static_cast<unsigned long long>(image::fingerprint_of(*type.message)));
            options.push_back("message=" + quoted(type.message->name));
            options.push_back(std::string("fingerprint=") + fingerprint);
            options.push_back(type.message->to_players ? "to_players=True" : "to_players=False");
        }
        mText += "\n\n";
        const std::string head = "class " + mNames[&type] + "(";
        std::string text = head;
        for (std::size_t i = 0; i != options.size(); ++i) {
            const std::string option = options[i] + (i + 1 != options.size() ? "," : "):");
            if (text.size() + option.size() > 120) {
                line(0, text);
                text = std::string(head.size() - 1, ' ');
            }
            text += (text.back() == '(' ? "" : " ") + option;
        }
        line(0, text);
        std::set<std::string> names;
        for (const Field& field : type.fields) {
            const std::string name = escaped(field.name);
            if (is_ours(name) || !names.insert(name).second) {
                problem(type.cpp + "::" + field.name, "the generated code needs this name for itself");
            }
            const std::string hint = field.type->kind == Kind::spare ? "" : ": " + annotation(*field.type);
            const std::string other = name != field.name ? ", " + quoted(field.name) : "";
            line(1, name + hint + " = _x.at(" + number(field.offset) + ", " + expression(*field.type) + other + ")");
        }
    }
    static bool is_ours(std::string_view name) {
        static const std::set<std::string_view> ours{"_c", "_v", "_type", "_show", "_message", "_message_name", "_whole", "_x"};
        return ours.contains(name) || name.starts_with("__") ||
               (name.size() > 1 && name[0] == '_' && name.find_first_not_of("0123456789", 1) == name.npos);
    }

    // An earlier version of a record takes part in the fingerprint.
    void write_version(const Type& type) {
        if (mWritten.contains(&type) || mNames.contains(&type)) {
            return;
        }
        if (type.before != nullptr) {
            write_version(*type.before);
        }
        for (const Field& field : type.fields) {
            write_versions_in(*field.type);
        }
        mNames[&type] = "_before" + std::to_string(++mVersions);
        mText += "\n\n";
        line(0, "# " + type.cpp);
        line(0, mNames[&type] + " = _x.version(");
        line(1, number(type.size) + ", " + number(type.align) + ",");
        for (const Field& field : type.fields) {
            line(1, "_x.at(" + number(field.offset) + ", " + expression(*field.type) + ", " + quoted(field.name) + "),");
        }
        line(1, "before=" + (type.before != nullptr ? expression(*type.before) : "None") + ")");
    }
    void write_versions_in(const Type& type) {
        for (const Type* const inner : {type.element, type.value}) {
            if (inner != nullptr) {
                write_versions_in(*inner);
            }
        }
        if (type.kind == Kind::record) {
            write_version(type);
        } else if (type.declared) {
            write(type);
        }
    }

    static std::string integer(const Type& type) {
        return (type.kind == Kind::signed_int || type.kind == Kind::signed_enum ? "_x.i" : "_x.u") + number(8 * type.size);
    }
    std::string expression(const Type& type) const {
        switch (type.kind) {
        case Kind::spare:
            return "_x.spare(" + number(type.size) + ")";
        case Kind::unsigned_int:
        case Kind::signed_int:
            return integer(type);
        case Kind::floating:
            return type.size == 4 ? "_x.f32" : "_x.f64";
        case Kind::boolean:
            return "_x.boolean";
        case Kind::character:
            return "_x.char";
        case Kind::string:
            return "_x.text";
        case Kind::vector:
            return "_x.vector(" + expression(*type.element) + ")";
        case Kind::map:
            return "_x.map_of(" + expression(*type.element) + ", " + expression(*type.value) + ")";
        case Kind::optional:
            return "_x.optional(" + expression(*type.element) + ")";
        case Kind::array:
            return "_x.array(" + expression(*type.element) + ", " + number(type.count) + ")";
        case Kind::unsigned_enum:
        case Kind::signed_enum:
        case Kind::record:
            break;
        }
        return type.declared ? mNames.at(&type) : "_x.byte";
    }
    // For people and their editors.
    std::string annotation(const Type& type) const {
        switch (type.kind) {
        case Kind::floating:
            return "float";
        case Kind::boolean:
            return "bool";
        case Kind::string:
            return "str";
        case Kind::vector:
            return "_x.List[" + annotation(*type.element) + "]";
        case Kind::map:
            return "_x.Map[" + (type.element->kind == Kind::record ? "tuple" : annotation(*type.element)) + ", " +
                   annotation(*type.value) + "]";
        case Kind::optional:
            return annotation(*type.element) + " | None";
        case Kind::array:
            return "_x.Array[" + annotation(*type.element) + "]";
        default:
            return type.declared ? mNames.at(&type) : "int";
        }
    }

    std::set<const Type*> mWritten;
    std::map<const Type*, std::string> mNames;
    std::map<std::string, const Type*> mTypeOf;
    std::size_t mVersions = 0;
    std::vector<std::string> mProblems;
    std::string mText;
};

}  // namespace writer

// Writes one Python module with these messages and all types in them. The result is for main() to return: 0, or 1 after it has
// written to stderr why there is no file.
template <class... MESSAGES>
int generate(const char* path) {
    static_assert(sizeof...(MESSAGES) != 0, "generate<MESSAGES...>: it needs the types of the messages");
    static_assert(std::endian::native == std::endian::little || sizeof...(MESSAGES) == 0,
                  "XBuffer: Python runs on little-endian hosts; write its code on one of them");
    csharp::writer::Types types;
    (types.add_message<MESSAGES>(), ...);
    const writer::Writer writer(types.all());
    for (const std::string& problem : writer.problems()) {
        std::fprintf(stderr, "xbuffer::python: %s\n", problem.c_str());
    }
    if (path == nullptr) {
        std::fprintf(stderr, "xbuffer::python: it needs the name of the file to write\n");
        return 1;
    }
    return writer.problems().empty() && csharp::writer::save(path, writer.text()) ? 0 : 1;
}

}  // namespace xbuffer::python
