// The frame of the instruction gate's small programs (tools/perf_gate, docs/PERF_GATE.md). A program
// names its rows and gives check() and run(); on the command line:
//
//   PROGRAM --list            the rows
//   PROGRAM --check           the rows do what they should (the gate runs it first)
//   PROGRAM --row NAME [N]    N measured calls (default 20) after one warm-up; built with IR_COUNT=1,
//                             callgrind collects only inside them (--collect-atstart=no)
#ifndef XBUFFER_BENCH_IR_ROWS_HPP
#define XBUFFER_BENCH_IR_ROWS_HPP

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string_view>

#if IR_COUNT
#include <valgrind/callgrind.h>
#define IR_COLLECT(...) do { CALLGRIND_TOGGLE_COLLECT; __VA_ARGS__; CALLGRIND_TOGGLE_COLLECT; } while (0)
#else
#define IR_COLLECT(...) do { __VA_ARGS__; } while (0)
#endif

[[noreturn]] inline void die(const char* what) {
    std::fprintf(stderr, "failed: %s\n", what);
    std::exit(1);
}

inline int rows_main(int argc, char** argv, std::span<const std::string_view> rows, void (*check)(),
                     int (*run)(std::string_view row, int calls)) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    if (mode == "--list") {
        for (const std::string_view row : rows) std::printf("%.*s\n", int(row.size()), row.data());
        return 0;
    }
    if (mode == "--check") {
        check();
        return 0;
    }
    if (mode != "--row" || argc < 3 || std::find(rows.begin(), rows.end(), argv[2]) == rows.end()) {
        std::fprintf(stderr, "usage: %s --list | --check | --row NAME [N]\n", argv[0]);
        return 2;
    }
    return run(argv[2], argc > 3 ? std::atoi(argv[3]) : 20);
}

#endif // XBUFFER_BENCH_IR_ROWS_HPP
