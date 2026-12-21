// Win64 x64 VM-only control. Run one configuration per fresh process.
#include "xbuffer.hpp"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

static void check(bool ok) {
    if (!ok) {
        std::fprintf(stderr, "Win32 error %lu\n", GetLastError());
        std::abort();
    }
}

struct Memory {
    long long priv, ws, faults;
};
static Memory memory() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    return {static_cast<long long>(m.PrivateUsage), static_cast<long long>(m.WorkingSetSize), m.PageFaultCount};
}
using Clock = std::chrono::steady_clock;
static double ns(Clock::time_point start, unsigned n) {
    return std::chrono::duration<double, std::nano>(Clock::now() - start).count() / n;
}

int main(int argc, char** argv) {
    check(argc == 5);
    const unsigned n = std::atoi(argv[1]), rw = std::atoi(argv[2]), mode = std::atoi(argv[3]);
    const unsigned batch = std::atoi(argv[4]);
    constexpr unsigned width = 4u << 20, group = 16, span = group * width, page = 4096;
    check(n && n % group == 0 && n <= 65536 && rw <= 1 && mode <= 3 &&
          batch && batch <= group && group % batch == 0);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    check(info.dwPageSize == page);
    using Prefetch = decltype(&PrefetchVirtualMemory);
    auto prefetch = reinterpret_cast<Prefetch>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                                             "PrefetchVirtualMemory"));
    check(mode != 1 || prefetch != nullptr);
    char* bases[65536 / group]{};
    const auto protection = rw ? PAGE_READWRITE : PAGE_NOACCESS;
    const auto before = memory();
    auto start = Clock::now();
    std::uintptr_t next = 0;
    unsigned runs = 0;
    for (unsigned i = 0; i < n / group; ++i) {
        char* base = nullptr;
        if (next) base = static_cast<char*>(VirtualAlloc(reinterpret_cast<void*>(next), span, MEM_RESERVE, protection));
        if (!base) base = static_cast<char*>(xbuffer::detail::reserve_aligned_windows(span, span, MEM_RESERVE, protection));
        check(base != nullptr);
        runs += reinterpret_cast<std::uintptr_t>(base) != next;
        bases[i] = base;
        next = reinterpret_cast<std::uintptr_t>(base) + span;
    }
    const auto reserved = ns(start, n);
    const auto empty = memory();
    for (unsigned round = 0; round < 2; ++round) {
        unsigned hints = 0;
        const auto base_mem = memory();
        start = Clock::now();
        for (unsigned i = 0; i < n / group; ++i) {
            for (unsigned j = 0; j < group; j += batch) {
                WIN32_MEMORY_RANGE_ENTRY pages[group];
                for (unsigned k = 0; k < batch; ++k) {
                    auto* p = bases[i] + (j + k) * width;
                    check(VirtualAlloc(p, page, MEM_COMMIT, PAGE_READWRITE) == p);
                    if (mode == 1) pages[k] = {p, page};
                    if (mode == 2) *static_cast<volatile char*>(p + 56) = 1;
                    if (mode == 3) check(*static_cast<volatile char*>(p + 56) == 0);
                }
                if (mode == 1 && prefetch(GetCurrentProcess(), batch, pages, 0)) ++hints;
                for (unsigned k = 0; k < batch; ++k) {
                    volatile char* p = bases[i] + (j + k) * width;
                    p[56] = 1;
                    p[64] = 2;
                    p[128] = 3;
                }
            }
        }
        const auto opened = ns(start, n);
        const auto live = memory();
        for (unsigned i = 0; i < n / group; ++i) {
            for (unsigned j = 0; j < group; ++j) {
                volatile char* p = bases[i] + j * width;
                check(p[56] == 1 && p[64] == 2 && p[128] == 3);
            }
        }
        start = Clock::now();
        for (unsigned i = 0; i < n / group; ++i) {
            for (unsigned j = 0; j < group; ++j)
                check(!!VirtualFree(bases[i] + j * width, page, MEM_DECOMMIT));
        }
        const auto closed = ns(start, n);
        const auto after = memory();
        std::printf("%u,%u,%u,%u,%u,%u,%u,%.3f,%.3f,%.3f,%lld,%lld,%lld,%lld,%lld\n",
                    n, rw, mode, batch, round, runs, hints, reserved, opened, closed,
                    empty.priv - before.priv, live.priv - before.priv, live.ws - before.ws,
                    live.faults - base_mem.faults, after.priv - before.priv);
    }
    for (unsigned i = 0; i < n / group; ++i) check(!!VirtualFree(bases[i], 0, MEM_RELEASE));
}
