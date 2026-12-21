#include "xbuffer.hpp"
#include <chrono>
#include <vector>
#include <cstdlib>
#include <cstdio>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
using Clock = std::chrono::steady_clock;
using U = unsigned;
using Q = unsigned long long;
static void need(bool a) {
    if (!a)
        std::abort();
}
static Q priv() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    need(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&m),
                                sizeof m));
    return m.PrivateUsage;
}
int main(int argc, char **argv) {
    need(argc == 4);
    U n = std::atoi(argv[1]), g = std::atoi(argv[2]), mode = std::atoi(argv[3]);
    need(n && g && !(n % g));
    need(!!SetProcessAffinityMask(GetCurrentProcess(), 1ull << 6));
    constexpr Q width = 4194304;
    std::vector<char *> p(n);
    auto t = Clock::now();
    auto elapsed = [&]() {
        double ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count() / double(n);
        t = Clock::now();
        return ns;
    };
    auto start = priv();
    elapsed();
    for (U i = 0; i < n; i += g) {
        char *a = nullptr;
        if (i)
            a = (char *)VirtualAlloc(
                reinterpret_cast<void *>(reinterpret_cast<std::uintptr_t>(p[i - g]) + width * g), width * g,
                MEM_RESERVE, PAGE_NOACCESS);
        if (!a)
            a = (char *)xbuffer::detail::reserve_aligned_windows(width * g, width, MEM_RESERVE,
                                                                 PAGE_NOACCESS);
        need(a != nullptr);
        for (U j = 0; j < g; ++j)
            p[i + j] = a + j * width;
    }
    const double reserve = elapsed();
    for (auto a : p) {
        need(VirtualAlloc(a, 4096, MEM_COMMIT, PAGE_READWRITE) == a);
        auto *q = reinterpret_cast<volatile char *>(a);
        q[56] = 1;
        q[64] = 2;
        q[128] = 3;
    }
    const double open = elapsed();
    auto peak = priv() - start;
    elapsed();
    // In mode 2, leave the final member of each group committed for MEM_RELEASE.
    if (mode != 0) {
        for (U i = 0; i < n; ++i)
            if (mode != 2 || i % g != g - 1)
                need(!!VirtualFree(p[i], 4096, MEM_DECOMMIT));
    }
    const double idle = elapsed();
    auto partial = priv() - start;
    elapsed();
    for (U i = 0; i < n; i += g)
        need(!!VirtualFree(p[i], 0, MEM_RELEASE));
    auto release = elapsed();
    printf("%u,%u,%u,%.2f,%.2f,%.2f,%.2f,%llu,%llu,%lld\n", n, g, mode, reserve, open, idle, release, peak,
           partial, (long long)(priv() - start));
}
