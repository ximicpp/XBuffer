// The C# code generator (xbuffer_csharp.hpp):
//   - every compiler writes the committed text for messages.hpp;
//   - a type without a C# counterpart is reported with the field that has it.
//
//   test_csharp_generator Messages/Messages.g.cs          compares
//   test_csharp_generator Messages/Messages.g.cs --write  writes the file again
#include "messages.hpp"
#include "../../xbuffer_hash_map.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

namespace first { struct Same { std::int32_t x; }; }
namespace second { struct Same { std::int32_t y; }; }
namespace bad {
    enum class Letter : char { a = 'a' };
    enum class Backwards : std::int32_t { one = 1, two = 2 };
    inline bool operator<(Backwards a, Backwards b) { return static_cast<int>(a) > static_cast<int>(b); }
    template <typename T> struct Pair { T a; T b; };
    struct Speed { float Speed; };
    struct Root {
        std::int32_t fine;
        XHashMap<std::uint32_t, std::int32_t> table;
        XOptional<Letter> letter;
        XSet<Backwards> backwards;
        XSet<bool> bits;
        XVector<std::array<XString, 2>> names;
        Pair<std::int32_t> pair;
        first::Same same1;
        second::Same same2;
        Speed speed;
        XVariant<char, std::uint8_t> bytes;
    };
}
XBUFFER_RECORD(first::Same, x)
XBUFFER_RECORD(second::Same, y)
XBUFFER_RECORD(bad::Pair<std::int32_t>, a, b)
XBUFFER_RECORD(bad::Speed, Speed)
XBUFFER_RECORD(bad::Root, fine, table, letter, backwards, bits, names, pair, same1, same2, speed, bytes)
XBUFFER_REGISTER_SCHEMA_NAME(bad::Root, "bad.Root")

namespace {
    int failures = 0;

    std::string read(const char* path) {
        std::ifstream in(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }

    void compare(const char* committed) {
        const char* written = "test_csharp_generator.g.cs";
        failures += generate_messages(written);
        const std::string now = read(written), before = read(committed);
        std::remove(written);
        if (now == before && !now.empty()) return;
        ++failures;
        std::size_t line = 1, at = 0;
        while (at < now.size() && at < before.size() && now[at] == before[at]) line += now[at++] == '\n';
        const auto rest = [&](const std::string& text) {
            const std::size_t start = at == 0 ? 0 : text.rfind('\n', at - 1) + 1;
            return text.substr(start, text.find('\n', at) - start);
        };
        std::printf("%s differs from what this compiler writes, line %zu:\n  file: %s\n  now:  %s\n",
                    committed, line, rest(before).c_str(), rest(now).c_str());
    }

    void reports() {
        namespace gen = xbuffer::csharp::gen;
        gen::Model model;
        model.add_root<bad::Root>();
        gen::Writer writer(model.order, "Game");
        if (!writer.text().empty()) ++failures, std::printf("a type without a C# counterpart was written\n");
        const char* const expected[][2] = {
            {"bad::Root::table: ", "not available in C#"},
            {"bad::Root::letter: ", "plain char"},
            {"bad::Root::backwards: ", "comparison operator of its own"},
            {"bad::Root::bits: ", "a key must be a number, an enum or an XString"},
            {"bad::Root::names: ", "put the array into a record"},
            {"bad::Root::bytes: ", "two alternatives"},
            {"bad::Pair<int>: ", "XBUFFER_CSHARP_NAME"},
            {"second::Same: ", "the same C# name as first::Same"},
            {"bad::Speed::Speed: ", "the name of its type"},
        };
        for (const auto& [where, what] : expected) {
            bool found = false;
            for (const std::string& p : writer.problems) found |= p.rfind(where, 0) == 0 && p.find(what) != p.npos;
            if (!found) ++failures, std::printf("not reported: %s...%s\n", where, what);
        }
        if (writer.problems.size() != std::size(expected)) {
            ++failures;
            for (const std::string& p : writer.problems) std::printf("  %s\n", p.c_str());
        }
    }
}

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[2], "--write") == 0) return generate_messages(argv[1]);
    if (argc != 2) return 2;
    compare(argv[1]);
    reports();
    std::printf("test_csharp_generator: %s\n", failures == 0 ? "passed" : "FAILED");
    return failures != 0;
}
