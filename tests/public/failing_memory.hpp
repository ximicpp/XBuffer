// Takes the heap away from the library: while a NoMemory exists its allocations fail, and with fail_at(n) only the n-th one
// does. The program's own memory, operator new as std uses it, stays.
//
// The linker replaces malloc() and its relatives in this program (--wrap), so it works on Linux only: CMakeLists.txt sets
// TEST_FAILING_MEMORY where it does.
#pragma once

#include <cstddef>
#include <cstdlib>
#include <new>

namespace test {

inline bool gNoMemory = false;
inline long gAllocations = 0;  // of the library, those that failed too
inline long gFailAt = -1;      // the number of the one that fails

class NoMemory {
public:
    NoMemory() { gNoMemory = true; }
    NoMemory(const NoMemory&) = delete;
    NoMemory& operator=(const NoMemory&) = delete;
    ~NoMemory() { gNoMemory = false; }
};

inline void fail_at(long number) {
    gAllocations = 0;
    gFailAt = number;
}

inline bool next_allocation_fails() { return gAllocations++ == gFailAt || gNoMemory; }

}  // namespace test

#if TEST_FAILING_MEMORY
extern "C" {
void* __real_malloc(std::size_t);
void* __real_calloc(std::size_t, std::size_t);
void* __real_realloc(void*, std::size_t);
void* __real_aligned_alloc(std::size_t, std::size_t);

void* __wrap_malloc(std::size_t bytes) { return test::next_allocation_fails() ? nullptr : __real_malloc(bytes); }
void* __wrap_calloc(std::size_t count, std::size_t bytes) {
    return test::next_allocation_fails() ? nullptr : __real_calloc(count, bytes);
}
void* __wrap_realloc(void* old, std::size_t bytes) {
    return test::next_allocation_fails() ? nullptr : __real_realloc(old, bytes);
}
void* __wrap_aligned_alloc(std::size_t align, std::size_t bytes) {
    return test::next_allocation_fails() ? nullptr : __real_aligned_alloc(align, bytes);
}
}

void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept {
    return test::next_allocation_fails() ? nullptr : __real_malloc(bytes);
}
void* operator new[](std::size_t bytes, const std::nothrow_t&) noexcept {
    return test::next_allocation_fails() ? nullptr : __real_malloc(bytes);
}
#endif
