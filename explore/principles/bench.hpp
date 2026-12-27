// A timer for loops of a few nanoseconds: the median of many samples, in ns and in cycles of the core. A chain of additions
// tells how long a cycle is, because the clock of a virtual machine does not say how fast the core runs.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace measure {

template <class T>
inline void keep(const T& value) {
    asm volatile("" : : "r,m"(value) : "memory");
}
inline void clobber() { asm volatile("" : : : "memory"); }

inline double now_ns() {
    return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ns per call of run(), the median of 31 samples of at least `least` ns.
template <class F>
double time_of(F&& run, double least = 200'000) {
    std::size_t times = 1;
    for (;; times *= 2) {
        const double start = now_ns();
        for (std::size_t i = 0; i != times; ++i) {
            run();
        }
        if (now_ns() - start >= least) {
            break;
        }
    }
    std::vector<double> samples(31);
    for (double& sample : samples) {
        const double start = now_ns();
        for (std::size_t i = 0; i != times; ++i) {
            run();
        }
        sample = (now_ns() - start) / static_cast<double>(times);
    }
    std::sort(samples.begin(), samples.end());
    return samples[samples.size() / 2];
}

// ns of one cycle.
inline double cycle() {
    static const double ns = time_of([] {
        std::uint64_t x = 1;
        for (int i = 0; i != 1000; ++i) {
            asm volatile("add $1, %0" : "+r"(x));
        }
        keep(x);
    }) / 1000;
    return ns;
}

}  // namespace measure
