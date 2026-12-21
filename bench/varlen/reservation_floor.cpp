// Compare OS work in isolation. No XBuffer, owner map publication,
// tracking, zero-tail accounting or reusable object lifetime here.
#include "xbuffer.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <vector>
using Clock = std::chrono::steady_clock;
using Q = std::uint64_t;
constexpr Q stride = 4u << 20;
static void check(bool ok) { if (!ok) std::abort(); }
static double ns(Clock::time_point t, Q n) {
    return double(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count()) / n;
}
static void run(int mode, Q n, int turn) {
    // 0: independent reservations, 1: one sparse reservation,
    // 2: packed page control that has no growth space.
    std::vector<char*> p(n);
    auto start = Clock::now();
    if (mode == 0) {
        for (Q i = 0; i < n; ++i) {
            if (i) {
                auto addr = reinterpret_cast<std::uintptr_t>(p[i-1]) + stride;
                p[i] = static_cast<char*>(VirtualAlloc(reinterpret_cast<void*>(addr), stride,
                                                        MEM_RESERVE, PAGE_NOACCESS));
            }
            if (!p[i]) p[i] = static_cast<char*>(xbuffer::detail::reserve_aligned_windows(
                                                  stride, stride, MEM_RESERVE, PAGE_NOACCESS));
            check(p[i] != nullptr);
        }
    } else {
        const auto step = mode == 1 ? stride : 4096;
        auto* slab = static_cast<char*>(xbuffer::detail::reserve_aligned_windows(
                                      n * step, stride, MEM_RESERVE, PAGE_NOACCESS));
        check(slab != nullptr);
        for (Q i = 0; i < n; ++i) p[i] = slab + i * step;
    }
    const auto reserve = ns(start, n);
    start = Clock::now();
    if (mode == 2) {
        check(VirtualAlloc(p[0], n * 4096, MEM_COMMIT, PAGE_READWRITE) == p[0]);
    } else {
        for (auto* a : p) check(VirtualAlloc(a, 4096, MEM_COMMIT, PAGE_READWRITE) == a);
    }
    const auto commit = ns(start, n);
    auto touch = [&](char value) {
        const auto t = Clock::now();
        for (auto* a : p) {
            auto* v = static_cast<volatile char*>(a);
            v[56] = value;
            v[64] = value;
            v[128] = value;
        }
        return ns(t, n);
    };
    const auto cold = touch(1);
    double samples[9];
    for (int k = 0; k != 9; ++k) samples[k] = touch(char(k+2));
    std::sort(samples, samples+9);
    start = Clock::now();
    if (mode == 0) {
        for (auto* a : p) check(!!VirtualFree(a, 0, MEM_RELEASE));
    } else check(!!VirtualFree(p[0], 0, MEM_RELEASE));
    const auto free = ns(start, n);
    std::printf("%llu,%d,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n",
                n, turn, mode, reserve, commit, cold, reserve+commit+cold, samples[4], free);
}
int main() {
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    check(info.dwPageSize == 4096 && !!SetProcessAffinityMask(GetCurrentProcess(), 1ull << 6));
    std::puts("n,turn,mode,reserve_ns,commit_ns,cold_touch_ns,sum_ns,hot_touch_ns,release_ns");
    for (auto count : {2048,16384,65536}) for (int i = 0; i < 6; ++i)
        for (int j = 0; j < 3; ++j) run((i+(i < 3 ? j : 2-j)) % 3, count, i);
}
