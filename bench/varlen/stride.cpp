// VM-only control. Arguments count owners, spacing in pages, committed
// pages per owner and reservation mode (0 grouped, 1 independent,
// 2 grouped with one bulk commit). No XBuffer objects or cache.
#include "xbuffer.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
using Q = unsigned long long;
using Clock = std::chrono::steady_clock;
void check(bool ok) {
    if (!ok)
        std::abort();
}
struct Counter {
    Q priv, ws, faults;
};
Counter now() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&m),
                                 sizeof m));
    return {m.PrivateUsage, m.WorkingSetSize, m.PageFaultCount};
}
int main(int argc, char **argv) {
    check(argc == 5);
    Q n = std::atoi(argv[1]), step = Q(std::atoi(argv[2])) * 4096, each = Q(std::atoi(argv[3])) * 4096,
      kind = std::atoi(argv[4]);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    check(info.dwPageSize == 4096 && n && n <= 131072 && step <= 8388608 && each && each <= step &&
          n <= SIZE_MAX / step && each <= 4194304 &&
          kind <= 2 && (kind != 1 || step == 4194304) && (kind != 2 || step == each));
    check(!!SetProcessAffinityMask(GetCurrentProcess(), 1ull << 6));
    std::vector<char *> p(n, nullptr);
    (void)now();
    std::puts("n,stride,pages,independent,phase,private,working_set,faults,ns");
    auto t = Clock::now();
    auto base = now();
    auto row = [&](const char *name) {
        auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count();
        auto m = now();
        std::printf("%llu,%llu,%llu,%llu,%s,%lld,%lld,%lld,%.3f\n", n, step, each / 4096, kind, name,
                    (long long)(m.priv - base.priv), (long long)(m.ws - base.ws),
                    (long long)(m.faults - base.faults), double(ns) / n);
        t = Clock::now();
    };
    t = Clock::now();
    if (kind == 1) {
        for (Q i = 0; i < n; ++i) {
            if (i)
                p[i] = (char *)VirtualAlloc(
                    reinterpret_cast<void *>(reinterpret_cast<std::uintptr_t>(p[i - 1]) + step), step,
                    MEM_RESERVE, PAGE_NOACCESS);
            if (!p[i])
                p[i] =
                    (char *)xbuffer::detail::reserve_aligned_windows(step, step, MEM_RESERVE, PAGE_NOACCESS);
            check(p[i] != nullptr);
        }
    } else {
        auto *head =
            (char *)xbuffer::detail::reserve_aligned_windows(step * n, 4194304, MEM_RESERVE, PAGE_NOACCESS);
        check(head != nullptr);
        for (Q i = 0; i < n; ++i)
            p[i] = head + step * i;
    }
    row("reserve");
    if (kind == 2)
        check(VirtualAlloc(p[0], n * each, MEM_COMMIT, PAGE_READWRITE) == p[0]);
    else
        for (auto *a : p)
            check(VirtualAlloc(a, each, MEM_COMMIT, PAGE_READWRITE) == a);
    row("commit");
    for (auto *a : p)
        *reinterpret_cast<volatile char *>(a) = 1;
    row("touch_one");
    for (auto *a : p)
        for (Q j = 0; j < each; j += 4096)
            *reinterpret_cast<volatile char *>(a + j) = 2;
    row("touch_all");
    for (int k = 0; k < 7; ++k) {
        for (auto *a : p) {
            auto *v = reinterpret_cast<volatile char *>(a);
            v[56] = 1;
            v[64] = 2;
            v[128] = 3;
        }
        row("hot");
    }
    if (kind == 2)
        check(!!VirtualFree(p[0], n * each, MEM_DECOMMIT));
    else
        for (auto *a : p)
            check(!!VirtualFree(a, each, MEM_DECOMMIT));
    row("decommit");
    if (kind == 1) {
        for (auto *a : p)
            check(!!VirtualFree(a, 0, MEM_RELEASE));
    } else
        check(!!VirtualFree(p[0], 0, MEM_RELEASE));
    row("release");
}
