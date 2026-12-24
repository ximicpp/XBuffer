// The C# code generator (xbuffer_csharp.hpp):
//   - every compiler writes the committed text for messages.hpp and for the example;
//   - a type without a C# counterpart is reported with the field that has it;
//   - a field that C++ does not start at 0 has a comment.
//
//   test_csharp_generator Messages/Messages.g.cs ../examples/world/World.g.cs [--write]
// compares the files, or writes them again.
#include "committed.hpp"
#include "messages.hpp"
#include "../../experimental/xbuffer_hash_map.hpp"

#include <cstring>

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
namespace fresh {
    enum class Side : std::uint8_t { none, left, right };
    struct Body { std::int32_t hp = 100; std::int32_t armor; float speed = 1.5f; Side side = Side::right; bool alive = true; };
    struct Root { XString name; std::int64_t gold = -5; Side side = Side::left; bool ready = true; std::int32_t zero = 0; Body body; };
}
XBUFFER_RECORD(fresh::Body, hp, armor, speed, side, alive)
XBUFFER_RECORD(fresh::Root, name, gold, side, ready, zero, body)
XBUFFER_REGISTER_SCHEMA_NAME(fresh::Root, "fresh.Root")
XBUFFER_RECORD(first::Same, x)
XBUFFER_RECORD(second::Same, y)
XBUFFER_RECORD(bad::Pair<std::int32_t>, a, b)
XBUFFER_RECORD(bad::Speed, Speed)
XBUFFER_RECORD(bad::Root, fine, table, letter, backwards, bits, names, pair, same1, same2, speed, bytes)
XBUFFER_REGISTER_SCHEMA_NAME(bad::Root, "bad.Root")

namespace {
    int failures = 0;

    // The same as examples/world/generate.cpp.
    int generate_example(const char* path) {
        return xbuffer::csharp::generate<WorldView, MoveOrder>(path, {.name_space = "Game"});
    }

    void starts() {
        namespace gen = xbuffer::csharp::gen;
        gen::Model model;
        model.add_root<fresh::Root>();
        const std::string text = gen::Writer(model.order, "Game").text();
        std::size_t comments = 0;
        for (std::size_t at = 0; (at = text.find("// starts at ", at)) != text.npos; ++at) ++comments;
        const char* const expected[][2] = {
            {"public int hp;", "100"}, {"public float speed;", "1.5"}, {"public Side side;", "right"}, {"public XBool alive;", "true"},
            {"public long gold {", "-5"}, {"public Side side {", "left"}, {"public bool ready {", "true"},
        };
        for (const auto& [field, start] : expected) {
            const std::size_t at = text.find(field);
            const std::string line = at == text.npos ? "" : text.substr(at, text.find('\n', at) - at);
            if (line.find(std::string("    // starts at ") + start + " in C++") == line.npos)
                ++failures, std::printf("no comment: %s %s: %s\n", field, start, line.c_str());
        }
        if (comments != std::size(expected)) ++failures, std::printf("%zu comments\n", comments);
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
    if (argc == 4 && std::strcmp(argv[3], "--write") == 0) return generate_messages(argv[1]) | generate_example(argv[2]);
    if (argc != 3) return 2;
    failures += committed::compare(argv[1], generate_messages) + committed::compare(argv[2], generate_example);
    starts();
    reports();
    std::printf("test_csharp_generator: %s\n", failures == 0 ? "passed" : "FAILED");
    return failures != 0;
}
