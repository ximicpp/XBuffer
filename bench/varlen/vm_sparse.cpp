// Windows x64 OS control only. No XBuffer allocations. Both kinds of
// mapping use OS placement without enforcing extra application alignment.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>
#pragma comment(lib, "psapi.lib")

using Tick = std::chrono::steady_clock;
using I = long long;

static void need(bool ok) {
    if (!ok) {
        std::fprintf(stderr, "Windows error %lu\n", GetLastError());
        std::abort();
    }
}

struct Sample {
    I priv, ws, system;
};

static Sample sample() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    PERFORMANCE_INFORMATION p{};
    need(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    need(!!GetPerformanceInfo(&p, sizeof p));
    return {I(m.PrivateUsage), I(m.WorkingSetSize), I(p.CommitTotal) * I(p.PageSize)};
}

int main(int argc, char** argv) {
    need(argc == 3);
    const unsigned mode = std::atoi(argv[1]), n = std::atoi(argv[2]);
    constexpr unsigned group = 16, stride = 4u << 20, span = stride * group;
    SYSTEM_INFO sys{};
    GetSystemInfo(&sys);
    need(sys.dwPageSize == 4096 && mode < 4 && n && n % group == 0 && n <= 32768);
    need(!!SetProcessAffinityMask(GetCurrentProcess(), 1ull << 6));
    std::vector<char*> roots(n / group);
    (void)sample();
    const auto start = sample();
    auto t = Tick::now();
    auto ns = [&]() { return std::chrono::duration<double, std::nano>(Tick::now() - t).count() / n; };
    for (auto& p : roots) {
        if (mode == 3) {
            HANDLE file = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_RESERVE, 0, span, nullptr);
            need(file != nullptr);
            p = static_cast<char*>(MapViewOfFile(file, FILE_MAP_WRITE, 0, 0, span));
            need(!!CloseHandle(file));
        } else {
            p = static_cast<char*>(VirtualAlloc(nullptr, span, MEM_RESERVE, PAGE_NOACCESS));
        }
        need(p != nullptr);
    }
    const auto reserve = ns();
    const auto empty = sample();
    t = Tick::now();
    for (auto* base : roots) {
        for (unsigned j = 0; j < group; ++j) {
            auto* p = base + stride * j;
            need(VirtualAlloc(p, 4096, MEM_COMMIT, PAGE_READWRITE) == p);
            volatile char* q = p;
            q[56] = 1;
            q[64] = 2;
            q[128] = 3;
        }
    }
    const auto opened = ns();
    const auto live = sample();
    t = Tick::now();
    if (mode == 1) {
        for (auto* base : roots)
            for (unsigned j = 0; j < group; ++j)
                need(!!VirtualFree(base + stride * j, 4096, MEM_DECOMMIT));
    } else if (mode == 2) {
        for (auto* base : roots) need(!!VirtualFree(base, span, MEM_DECOMMIT));
    }
    const auto decommit = ns();
    t = Tick::now();
    for (auto* base : roots)
        need(mode == 3 ? !!UnmapViewOfFile(base) : !!VirtualFree(base, 0, MEM_RELEASE));
    const auto release = ns();
    const auto end = sample();
    std::printf("%u,%u,%.3f,%.3f,%.3f,%.3f,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld\n",
                mode, n, reserve, opened, decommit, release, empty.priv - start.priv, empty.system - start.system,
                live.priv - start.priv, live.ws - start.ws, live.system - start.system,
                end.priv - start.priv, end.ws - start.ws, end.system - start.system);
}
