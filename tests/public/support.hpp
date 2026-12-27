// What the tests of the public interface share: expectations and random numbers that tell their seed when something fails.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <string_view>

namespace test {

using Random = std::mt19937_64;

inline int gFailures = 0;
inline std::string gWhere;  // printed with every failure: the seed and the step of a random test

inline bool expect(bool ok, const char* text, const char* file, int line, std::string_view more = {}) {
    if (!ok && ++gFailures <= 20) {
        std::printf("%s:%d: %s%s%s%s%s\n", file, line, text, more.empty() ? "" : ": ", std::string(more).c_str(),
                    gWhere.empty() ? "" : "  ", gWhere.c_str());
        std::fflush(stdout);
    }
    return ok;
}

inline int finish(const char* name) {
    std::printf(gFailures == 0 ? "%s: ok\n" : "%s: %d failures\n", name, gFailures);
    return gFailures == 0 ? 0 : 1;
}

// Argument number `index` of the program, a number, or `otherwise`.
inline std::uint64_t argument(int argc, char** argv, int index, std::uint64_t otherwise) {
    return argc > index ? std::strtoull(argv[index], nullptr, 10) : otherwise;
}

}  // namespace test

#define EXPECT(...) ::test::expect(bool(__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__)
#define EXPECT_THAT(OK, MORE) ::test::expect(bool(OK), #OK, __FILE__, __LINE__, MORE)
// Ends the test: what follows would only fail as well.
#define REQUIRE(...) \
    do { \
        if (!EXPECT(__VA_ARGS__)) std::exit(1); \
    } while (false)
