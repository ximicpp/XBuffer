// The frame of the programs in this directory: each defines cells(), which calls cell() for every operation it measures.
// One source, two programs: BENCH_SUBJECT is subject_new.hpp or subject_2x.hpp. compare.py builds, runs and compares them.
//
//   PROGRAM --list            the cells
//   PROGRAM --sizes           the bytes of the messages they use
//   PROGRAM CELL              the median time of one operation in ns, and the fastest
//   PROGRAM CELL --count      a fixed number of operations for callgrind; prints how many
//
// HEAP_SHIFT=n moves everything that is allocated afterwards by 16 * n bytes.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if __has_include(<valgrind/callgrind.h>)
#include <valgrind/callgrind.h>
#else
#define CALLGRIND_TOGGLE_COLLECT
#endif

namespace bench {

[[noreturn]] inline void fail(const char* what) {
    std::fprintf(stderr, "failed: %s\n", what);
    std::exit(1);
}
inline void need(bool ok, const char* what) {
    if (!ok) [[unlikely]] {
        fail(what);
    }
}

// The compiler has to take the object at `p` for used and changed.
inline void keep(const void* p) {
#if defined(__GNUC__) || defined(__clang__)
    asm volatile("" : : "r"(p) : "memory");
#else
    static const void* volatile sink;
    sink = p;
#endif
}

enum class Mode { list, sizes, time, count };
inline Mode gMode = Mode::list;
inline std::string_view gCell;

inline void size(const std::string& name, std::size_t bytes) {
    if (gMode == Mode::sizes) {
        std::printf("%s %zu\n", name.c_str(), bytes);
    }
}

// run(i) for i = 0, 1, ... does `per` operations.
template <class F>
void cell(const std::string& name, std::size_t per, F&& run) {
    if (gMode == Mode::list) {
        std::printf("%s\n", name.c_str());
    }
    if (gCell != name) {
        return;
    }
    if (gMode == Mode::count) {
        const std::size_t warm = per > 64 ? 2 : 64;
        const std::size_t runs = per > 64 ? 4 : 256;
        for (std::size_t i = 0; i != warm; ++i) {
            run(i);
        }
        CALLGRIND_TOGGLE_COLLECT;
        for (std::size_t i = warm; i != warm + runs; ++i) {
            run(i);
        }
        CALLGRIND_TOGGLE_COLLECT;
        std::printf("%s %zu\n", name.c_str(), runs * per);
        return;
    }
    using Clock = std::chrono::steady_clock;
    const auto time = [&](std::size_t runs) {
        const auto start = Clock::now();
        for (std::size_t i = 0; i != runs; ++i) {
            run(i);
        }
        return std::chrono::duration<double, std::nano>(Clock::now() - start).count();
    };
    std::size_t runs = per > 64 ? 1 : 64;
    while (time(runs) < 2e6) {
        runs *= 2;
    }
    std::vector<double> times(25);
    for (double& t : times) {
        t = time(runs) / static_cast<double>(runs * per);
    }
    std::sort(times.begin(), times.end());
    std::printf("%s %.2f %.2f\n", name.c_str(), times[times.size() / 2], times.front());
}
template <class F>
void cell(const std::string& name, F&& run) {
    cell(name, 1, std::forward<F>(run));
}

}  // namespace bench

#ifndef BENCH_OWN_MAIN
void cells();

int main(int argc, char** argv) {
    using namespace bench;
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s --list | --sizes | CELL [--count]\n", argv[0]);
        return 2;
    }
    if (const char* shift = std::getenv("HEAP_SHIFT")) {
        keep(std::malloc(static_cast<std::size_t>(std::atoi(shift)) * 16 + 8));
    }
    gCell = argv[1];
    gMode = gCell == "--list" ? Mode::list : gCell == "--sizes" ? Mode::sizes : argc > 2 ? Mode::count : Mode::time;
    cells();
    return 0;
}
#endif

#include BENCH_SUBJECT
