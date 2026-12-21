// Win64. Isolate address selection from the owner directory, root,
// cache and page activation. Run each row in a fresh process.
#include "xbuffer.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

static void check(bool condition) {
    if (!condition) std::abort();
}

static long long private_kib() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    return static_cast<long long>(m.PrivateUsage / 1024);
}

int main(int argc, char** argv) {
    check(argc == 5);
    const unsigned n = std::atoi(argv[1]), period = std::atoi(argv[2]);
    const unsigned mode = std::atoi(argv[3]), reverse = std::atoi(argv[4]);
    check(n && n <= 4096 && mode <= 2 && reverse <= 1);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    check(info.dwPageSize == 4096);
    constexpr std::size_t width = 4u << 20, span = 16 * width;
    char* groups[4096]{};
    unsigned automatic = 0, runs = 0;
    std::uintptr_t next = 0;
    const auto initial = private_kib();
    for (unsigned i = 0; i < n; ++i) {
        char* p = nullptr;
        if (next && (!period || i % period))
            p = static_cast<char*>(VirtualAlloc(reinterpret_cast<void*>(next), span, MEM_RESERVE, PAGE_NOACCESS));
        if (!p) {
            ++automatic;
            p = static_cast<char*>(xbuffer::detail::reserve_aligned_windows(span, span, MEM_RESERVE, PAGE_NOACCESS));
        }
        check(p != nullptr);
        if (reinterpret_cast<std::uintptr_t>(p) != next) ++runs;
        groups[i] = p;
        if (mode) {
            for (unsigned j = 0; j < 16; ++j) {
                char* page = p + j * width;
                check(VirtualAlloc(page, 4096, MEM_COMMIT, PAGE_READWRITE) == page);
                if (mode == 2) *static_cast<volatile char*>(page) = 'x';
            }
        }
        next = reinterpret_cast<std::uintptr_t>(p) + span;
    }
    const auto peak = private_kib() - initial;
    for (unsigned i = 0; i < n; ++i) {
        char* p = groups[reverse ? n - i - 1 : i];
        if (mode) {
            for (unsigned j = 0; j < 16; ++j)
                check(!!VirtualFree(p + j * width, 4096, MEM_DECOMMIT));
        }
        check(!!VirtualFree(p, 0, MEM_RELEASE));
    }
    const auto idle = private_kib() - initial;
    std::printf("%u,%u,%u,%u,%u,%u,%lld,%lld\n", n, period, mode, reverse, automatic, runs, peak, idle);
}
