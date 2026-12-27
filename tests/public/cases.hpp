// Mistakes that end a program. The test starts itself once for each case, with the name of the case as argument, and looks at
// what the case wrote to stderr.
#pragma once

#include "support.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>

#ifdef _MSC_VER
#include <crtdbg.h>
#endif

namespace test {

struct Case {
    const char* name;
    void (*run)();
    bool asks_handler = false;
};

inline constexpr const char* AFTER = "the program goes on";

// `last`: there are no other cases to look for.
template <class Cases>
int run_case(const Cases& cases, const char* name, bool last = true) {
#ifdef _MSC_VER
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    for (const Case& each : cases) {
        if (std::strcmp(each.name, name) == 0) {
            each.run();
        }
    }
    if (last) {
        std::fprintf(stderr, "%s\n", AFTER);
    }
    return 0;
}

// What the program wrote to stderr, and whether it ended well.
inline std::pair<std::string, bool> start(const std::string& program, const char* name) {
    const std::string file = program + "." + name + ".txt";
    std::string command = "\"" + program + "\" " + name + " 2> \"" + file + "\"";
#ifdef _WIN32
    command = "\"" + command + "\"";
#endif
    const bool well = std::system(command.c_str()) == 0;
    std::string text;
    {
        std::ifstream stream(file);
        text.assign(std::istreambuf_iterator<char>(stream), {});
    }
    std::remove(file.c_str());
    return {text, well};
}
inline void expect_no_mistake(const std::string& program) {
    const auto [text, well] = start(program, "none");
    EXPECT_THAT(well && text.find(AFTER) == 0, "a program without a mistake does not end well: " + text);
}

}  // namespace test
