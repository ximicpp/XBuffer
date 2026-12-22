// Windows x64. Separate page faults on the host allocation from Stable acquisition.
#include "xbuffer.hpp"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

using namespace xbuffer;
using U = std::uint32_t;
using Q = unsigned long long;
using Clock = std::chrono::steady_clock;
struct Small { U id{}, score{}; XString name; XVector<U> ids; };
XBUFFER_RECORD(Small, id, score, name, ids)
XBUFFER_REGISTER_SCHEMA_NAME(Small, "sample.ordinary.Small")
using B = XBuffer<Small>;
constexpr U count = 65536;
constexpr std::size_t bytes = count * sizeof(B);
constexpr auto alignment = std::align_val_t(alignof(B));

static void check(bool ok) { if (!ok) std::abort(); }
static Q ns(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}
static U faults() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    check(!!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m));
    return m.PageFaultCount;
}

int main(int argc, char** argv) {
    check(argc == 3 && detail::OwnerMap::ready());
    const U direct = std::atoi(argv[1]), mode = std::atoi(argv[2]);
    check(direct <= 1 && mode <= 3);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    check(info.dwPageSize == 4096);
    struct Stats {
        Q reserve, touch, create, work, destroy, release;
        U alloc_faults, touch_faults, create_faults, work_faults;
    } t[4]{};
    std::byte* data = nullptr;
    auto owner = [&](U i) {
        return std::launder(reinterpret_cast<B*>(data + i * sizeof(B)));
    };
    for (auto& w : t) {
        auto f = faults();
        auto start = Clock::now();
        if (!data) data = ::new (::operator new(bytes, alignment)) std::byte[bytes];
        w.reserve = ns(start);
        auto g = faults();
        w.alloc_faults = g - f;
        start = Clock::now();
        // Work only inside our byte array, before any owner exists.
        if (mode == 1) {
            for (std::size_t i = 0; i < bytes; i += info.dwPageSize) data[i] = std::byte{};
            data[bytes - 1] = std::byte{};
        }
        if (mode == 2) std::memset(data, 0, bytes);
        w.touch = ns(start);
        f = faults();
        w.touch_faults = f - g;
        start = Clock::now();
        if (direct) {
            for (U i = 0; i < count; ++i) ::new (data + i * sizeof(B)) B(B::create());
        } else {
            for (U i = 0; i < count; ++i)
                std::construct_at(reinterpret_cast<B*>(data + i * sizeof(B)), B::create());
        }
        w.create = ns(start);
        g = faults();
        w.create_faults = g - f;
        start = Clock::now();
        for (U i = 0; i < count; ++i) {
            auto& b = *owner(i);
            check(b.ok() && !b.plain_root().id && b.plain_root().name.empty());
            b.root().id() = i + 1;
            check(b.root().name().assign("alice"));
        }
        for (U i = 0; i < count; ++i) {
            auto& b = *owner(i);
            check(b.plain_root().id == i + 1 && b.plain_root().name.view() == "alice");
            check(b.raw().arena()->used_end == 72);
        }
        w.work = ns(start);
        w.work_faults = faults() - g;
        start = Clock::now();
        for (U i = 0; i < count; ++i) std::destroy_at(owner(i));
        w.destroy = ns(start);
        start = Clock::now();
        if (mode != 3 || &w == &t[3]) {
            ::operator delete(data, alignment);
            data = nullptr;
        }
        w.release = ns(start);
    }
    check(!data);
    U i = 0;
    for (auto w : t)
        std::printf("%u,%u,%u,%u,%u,%zu,%llu,%llu,%llu,%llu,%llu,%llu,%u,%u,%u,%u\n",
                    U(XBUFFER_NO_EXCEPTIONS), count, direct, mode, i++, sizeof(B),
                    w.reserve, w.touch, w.create, w.work, w.destroy, w.release,
                    w.alloc_faults, w.touch_faults, w.create_faults, w.work_faults);
}
