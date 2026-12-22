// Windows x64 control. Can first-touch work overlap page commits?
// No owners, cache or deferred work beyond the measured activation phase.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>

using Clock = std::chrono::steady_clock;
using U = unsigned;
using Q = unsigned long long;

static void check(bool ok) {
    if (!ok) std::abort();
}

static void pin(U cpu) {
    check(!!SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << cpu));
}

static PROCESS_MEMORY_COUNTERS_EX sample() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    return m;
}

static Q cycles() {
    Q result = 0;
    check(!!QueryProcessCycleTime(GetCurrentProcess(), &result));
    return result;
}

static Q elapsed(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}

int main(int argc, char** argv) {
    check(argc == 5 && sizeof(void*) == 8);
    const U n = std::atoi(argv[1]), stride = std::atoi(argv[2]);
    const U group = std::atoi(argv[3]), parallel = std::atoi(argv[4]);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    check(info.dwPageSize == 4096 && (stride == 4096 || stride == 4194304));
    check(n && n <= 131072 && group && n % group == 0 && parallel <= 2);
    pin(6);
    alignas(64) std::atomic<U> ready{0};
    auto before = sample();
    const auto start = Clock::now();
    auto* base = static_cast<char*>(VirtualAlloc(nullptr, Q(n) * stride, MEM_RESERVE, PAGE_NOACCESS));
    check(base != nullptr);
    const auto reserved = elapsed(start);
    auto at = [&](U i) { return base + Q(i) * stride; };
    auto commit = [&](U i) {
        for (U j = i; j < i + group; ++j)
            check(VirtualAlloc(at(j), 4096, MEM_COMMIT, PAGE_READWRITE) == at(j));
    };
    auto touch = [&](U i) {
        for (U j = i; j < i + group; ++j) {
            volatile char* p = at(j);
            p[56] = 1;
            p[64] = 2;
            p[128] = 3;
        }
    };
    auto produce = [&] {
        for (U i = 0; i < n; i += group) {
            commit(i);
            ready.store(i + group, std::memory_order_release);
            ready.notify_one();
        }
    };
    auto consume = [&] {
        for (U i = 0; i < n; i += group) {
            ready.wait(i, std::memory_order_acquire);
            touch(i);
        }
    };
    const auto first = cycles();
    const auto stamp = Clock::now();
    if (!parallel) {
        for (U i = 0; i < n; i += group) {
            commit(i);
            touch(i);
        }
    } else {
        std::thread helper([&] {
            pin(4);
            if (parallel == 1) produce();
            else consume();
        });
        if (parallel == 1) consume();
        else produce();
        helper.join();
    }
    const auto activation = elapsed(stamp);
    const auto cost = cycles() - first;
    auto live = sample();
    auto verify = Clock::now();
    for (U i = 0; i < n; ++i) {
        volatile char* p = at(i);
        check(p[56] == 1 && p[64] == 2 && p[128] == 3);
    }
    auto checked = elapsed(verify);
    auto end = Clock::now();
    for (U i = 0; i < n; ++i) check(!!VirtualFree(at(i), 4096, MEM_DECOMMIT));
    check(!!VirtualFree(base, 0, MEM_RELEASE));
    const auto retired = elapsed(end);
    std::printf("%u,%u,%u,%u,%llu,%llu,%llu,%llu,%llu,%lld,%lld,%lu\n",
                n, stride, group, parallel, reserved, activation, cost, checked, retired,
                static_cast<long long>(live.PrivateUsage) - static_cast<long long>(before.PrivateUsage),
                static_cast<long long>(live.WorkingSetSize) - static_cast<long long>(before.WorkingSetSize),
                live.PageFaultCount - before.PageFaultCount);
}
