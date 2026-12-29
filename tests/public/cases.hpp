// Mistakes that end a program. Each case runs in a process of its own, and the test looks at what it wrote to stderr.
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
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace test {

struct Case {
    const char* name;
    void (*run)();
    bool asks_handler = false;
};

inline constexpr const char* AFTER = "the program goes on";

// Runs the case with this name in this process. main() sets it, and calls it if the program has an argument.
inline int (*gRun)(const char* name) = nullptr;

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

// What the case wrote to stderr, and whether it ended well.
#ifdef _WIN32
inline std::pair<std::string, bool> start(const std::string& program, const char* name) {
    const std::string file = program + "." + name + ".txt";
    const std::string command = "\"\"" + program + "\" " + name + " 2> \"" + file + "\"\"";
    const bool well = std::system(command.c_str()) == 0;
    std::string text;
    {
        std::ifstream stream(file);
        text.assign(std::istreambuf_iterator<char>(stream), {});
    }
    std::remove(file.c_str());
    return {text, well};
}
#else
// In a copy of this process: phones and emulators may not start the program again.
inline std::pair<std::string, bool> start(const std::string&, const char* name) {
    int ends[2];
    REQUIRE(pipe(ends) == 0);
    std::fflush(nullptr);
    const pid_t child = fork();
    if (child == 0) {
        dup2(ends[1], STDERR_FILENO);
        _exit(gRun(name));
    }
    close(ends[1]);
    std::string text;
    char part[256];
    for (ssize_t bytes; (bytes = read(ends[0], part, sizeof part)) > 0;) {
        text.append(part, static_cast<std::size_t>(bytes));
    }
    close(ends[0]);
    int status = 1;
    const bool well = child > 0 && waitpid(child, &status, 0) == child && status == 0;
    return {text, well};
}
#endif
inline void expect_no_mistake(const std::string& program) {
    const auto [text, well] = start(program, "none");
    EXPECT_THAT(well && text.find(AFTER) == 0, "a program without a mistake does not end well: " + text);
}

}  // namespace test
