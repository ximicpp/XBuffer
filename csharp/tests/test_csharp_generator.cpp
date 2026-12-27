// The generator of the C# code, xbuffer/ext/csharp.hpp: every compiler writes the committed text for messages.hpp and for the
// example, and a type that C# does not have is reported with the field where it stands.
//
//   test_csharp_generator Messages/Messages.g.cs ../examples/world/World.g.cs [--write]
// compares the two files, or writes them again.
#include "messages.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

namespace first {
struct Same {
    std::int32_t x;
};
}  // namespace first
namespace second {
struct Same {
    std::int32_t y;
};
}  // namespace second
namespace bad {
struct Cell {
    std::int32_t x, y;
};
template <class T>
struct Pair {
    T a;
    T b;
};
struct Speed {
    float Speed;
};
struct Root {
    std::int32_t fine;
    xbuffer::XMap<Cell, std::int32_t> cells;
    xbuffer::XVector<std::array<xbuffer::XString, 2>> names;
    Pair<std::int32_t> pair;
    first::Same same1;
    second::Same same2;
    Speed speed;
    std::int32_t XT;
};
}  // namespace bad
XBUFFER_RECORD(first::Same, x)
XBUFFER_RECORD(second::Same, y)
XBUFFER_RECORD(bad::Cell, x, y)
XBUFFER_RECORD(bad::Pair<std::int32_t>, a, b)
XBUFFER_RECORD(bad::Speed, Speed)
XBUFFER_RECORD(bad::Root, fine, cells, names, pair, same1, same2, speed, XT)
XBUFFER_MESSAGE(bad::Root, "bad.Root")

namespace {

std::string read_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
// The first line that differs, if one does.
int compare(const std::string& path, int (*generate)(const char*)) {
    const std::string written = path.substr(path.find_last_of("/\\") + 1) + ".now";
    const int failed = generate(written.c_str());
    const std::string now = read_file(written);
    const std::string before = read_file(path);
    std::remove(written.c_str());
    if (failed == 0 && now == before && !now.empty()) {
        return 0;
    }
    std::size_t at = 0;
    std::size_t start = 0;
    for (; at < now.size() && at < before.size() && now[at] == before[at]; ++at) {
        start = now[at] == '\n' ? at + 1 : start;
    }
    const auto line = [&](const std::string& text) { return text.substr(start, text.find('\n', start) - start); };
    std::printf("%s differs from what this compiler writes:\n  file: %s\n  now:  %s\n", path.c_str(), line(before).c_str(),
                line(now).c_str());
    return 1;
}

int generate_example(const char* path) {
    return xbuffer::csharp::generate<WorldView, MoveOrder>(path, {.name_space = "Game"});   // as generate.cpp there
}

int check_reports() {
    xbuffer::csharp::writer::Types types;
    types.add_message<bad::Root>();
    const xbuffer::csharp::writer::Writer writer(types.all());
    const char* const expected[][2] = {
        {"bad::Root::cells: ", "a key is an integer, an enum or an XString"},
        {"bad::Root::names: ", "put the array into a record"},
        {"bad::Pair<int>: ", "XBUFFER_CSHARP_NAME"},
        {"second::Same: ", "the C# name of first::Same"},
        {"bad::Speed::Speed: ", "the name of its type"},
        {"bad::Root::XT: ", "needs this name for itself"},
    };
    int failures = 0;
    for (const auto& [where, what] : expected) {
        bool found = false;
        for (const std::string& problem : writer.problems()) {
            found |= problem.starts_with(where) && problem.find(what) != problem.npos;
        }
        if (!found) {
            ++failures;
            std::printf("not reported: %s...%s\n", where, what);
        }
    }
    if (writer.problems().size() != std::size(expected)) {
        ++failures;
        for (const std::string& problem : writer.problems()) {
            std::printf("  %s\n", problem.c_str());
        }
    }
    return failures;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 4 && std::strcmp(argv[3], "--write") == 0) {
        return generate_messages(argv[1]) | generate_example(argv[2]);
    }
    if (argc != 3) {
        return 2;
    }
    const int failures = compare(argv[1], generate_messages) + compare(argv[2], generate_example) + check_reports();
    std::printf("test_csharp_generator: %s\n", failures == 0 ? "passed" : "FAILED");
    return failures != 0;
}
