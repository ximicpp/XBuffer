// The frame of the programs in this directory: each defines cells(), which calls cell() for every operation it measures.
// One source, two programs: BENCH_SUBJECT is subject_new.hpp or subject_2x.hpp. compare.py builds, runs and compares them.
//
//   PROGRAM --list            the cells
//   PROGRAM --sizes           the bytes of the messages they use
//   PROGRAM CELL              the median time of one operation in ns, and the fastest
//   PROGRAM CELL --count      a fixed number of operations for callgrind; prints how many
//
// PLACE=n puts the data at other addresses. A bare memmove of 2 KB takes 22 ns, but 30 where its last bytes cross the border
// of a page, and the two libraries have their data at different ones. compare.py runs both at many places.
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <random>
#include <string>
#include <string_view>
#include <type_traits>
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

// Every cell gets the message `m` beside a record of it, and writes m[unit.name] = "x". For 2.x that is the field itself.
struct Direct {
    constexpr Direct() noexcept {}
    template <class T>
    T& operator[](T& field) const {
        return field;
    }
};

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

inline std::minstd_rand gPlaces;
inline bool gPlaced = false;

// A multiple of `step` up to a page; 0 without PLACE.
inline std::size_t distance(std::size_t step) { return gPlaced ? gPlaces() % (4096 / step) * step : 0; }
// Moves what is allocated on the heap afterwards.
inline void move_heap() { keep(std::malloc(distance(16) + 8)); }

// A string with room for `bytes` that begins `place` bytes behind a cache line and, if it is short, lies in one page. The heap
// gives each string a place by luck, and with it a copy of a whole message a time that differs by a third.
inline std::string message_at(std::size_t bytes, std::size_t place) {
    static std::vector<std::string> others;  // they stay, or the heap would give the same place again
    for (std::size_t i = 0;; ++i) {
        std::string string;
        string.reserve(bytes);
        const std::size_t in_page = reinterpret_cast<std::uintptr_t>(string.data()) % 4096;
        if (in_page % 64 == place && (bytes > 2048 || in_page + bytes <= 4096)) {
            return string;
        }
        need(i != 1000, "a place for a message");
        others.push_back(std::move(string));
        keep(std::malloc(8 + i % 4 * 16));
    }
}

// Four strings at the four places the heap has, which take turns.
class Messages {
public:
    explicit Messages(std::size_t bytes) {
        for (std::size_t i = 0; i != mStrings.size(); ++i) {
            mStrings[i] = message_at(bytes, i * 16);
        }
    }
    // Every 64 runs the next one: a run then mostly finds it in the first cache, and 256 runs have used all four.
    std::string& of_run(std::size_t i) { return mStrings[i / 64 % mStrings.size()]; }

private:
    std::array<std::string, 4> mStrings;
};

inline void size(const std::string& name, std::size_t bytes) {
    if (gMode == Mode::sizes) {
        std::printf("%s %zu\n", name.c_str(), bytes);
    }
}

// Is one of these cells measured? For data that takes long to prepare.
inline bool measures(std::initializer_list<std::string> names) {
    return std::find(names.begin(), names.end(), gCell) != names.end();
}

// Each run is a function of its own, as in a program that calls edit() where it handles an event. In one loop with all other
// cells of a program GCC prepares a part of edit() before the loop, or does not, depending on what else the program measures.
template <class F>
[[gnu::noinline]] void once(F run, std::size_t i) {
    run(i);
}

// How once() gets the variables of a cell: two registers hold up to two of them, and a function has its variables there. More
// go by reference. A copy on the stack would be read right after it was written in other pieces, which takes longer than
// some of the operations.
template <class F>
using Passed = std::conditional_t<sizeof(F) <= 2 * sizeof(void*) && std::is_trivially_copyable_v<F>, F, const F&>;

// run(i) for i = 0, 1, ... does `per` operations.
template <class F>
void cell(const std::string& name, std::size_t per, F&& run) {
    using Run = Passed<std::decay_t<F>>;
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
            once<Run>(run, i);
        }
        CALLGRIND_TOGGLE_COLLECT;
        for (std::size_t i = warm; i != warm + runs; ++i) {
            once<Run>(run, i);
        }
        CALLGRIND_TOGGLE_COLLECT;
        std::printf("%s %zu\n", name.c_str(), runs * per);
        return;
    }
    using Clock = std::chrono::steady_clock;
    const auto time = [&](std::size_t runs) {
        const auto start = Clock::now();
        for (std::size_t i = 0; i != runs; ++i) {
            once<Run>(run, i);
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
    if (const char* place = std::getenv("PLACE")) {
        gPlaced = true;
        gPlaces.seed(static_cast<unsigned>(std::atoi(place)));
    }
    move_heap();
    gCell = argv[1];
    gMode = gCell == "--list" ? Mode::list : gCell == "--sizes" ? Mode::sizes : argc > 2 ? Mode::count : Mode::time;
    cells();
    return 0;
}
#endif

#include BENCH_SUBJECT

// A container has 12 bytes in 2.x and 8 bytes here, and a marked type must not have padding: each library gets the records that
// a program would write for it, with a field where there is a gap.
#if BENCH_2X
#define ONLY_2X(...) __VA_ARGS__
#define ONLY_NEW(...)
#else
#define ONLY_2X(...)
#define ONLY_NEW(...) __VA_ARGS__
#endif
