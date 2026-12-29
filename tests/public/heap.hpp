// The heap of the library in the hands of a test. While a NoMemory exists the library's allocations fail, with fail_at(n) only
// the n-th one does; the program's own memory, operator new as std uses it, stays. With gFill all new memory comes filled with
// one byte, as if something else had been there before.
//
// The linker replaces malloc() and its relatives in this program (--wrap), so it works on Linux only: CMakeLists.txt sets
// TEST_HEAP where it does.
#pragma once

#include <xbuffer/xbuffer.hpp>

#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>

#ifndef TEST_HEAP
#define TEST_HEAP 0
#endif

namespace test {

inline bool gNoMemory = false;
inline long gAllocations = 0;  // of the library, those that failed too
inline long gFailAt = -1;      // the number of the one that fails
inline int gFill = -1;         // the byte, or -1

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

inline bool next_allocation_fails() {
    const bool fails = gAllocations++ == gFailAt || gNoMemory;
#if XBUFFER_POISON   // until take_reserve() does this
    if (fails && !xbuffer::image::last_reserve.taken.load()) {
        __asan_unpoison_memory_region(xbuffer::image::last_reserve.memory, sizeof(xbuffer::image::last_reserve.memory));
    }
#endif
    return fails;
}

inline void* fill(void* memory, std::size_t bytes) {
    return memory != nullptr && gFill >= 0 ? std::memset(memory, gFill, bytes) : memory;
}

}  // namespace test

#if TEST_HEAP
extern "C" {
void* __real_malloc(std::size_t);
void* __real_calloc(std::size_t, std::size_t);
void* __real_realloc(void*, std::size_t);
void* __real_aligned_alloc(std::size_t, std::size_t);

void* __wrap_malloc(std::size_t bytes) {
    return test::next_allocation_fails() ? nullptr : test::fill(__real_malloc(bytes), bytes);
}
void* __wrap_calloc(std::size_t count, std::size_t bytes) {
    return test::next_allocation_fails() ? nullptr : __real_calloc(count, bytes);
}
void* __wrap_realloc(void* old, std::size_t bytes) {
    return test::next_allocation_fails() ? nullptr : __real_realloc(old, bytes);
}
void* __wrap_aligned_alloc(std::size_t align, std::size_t bytes) {
    return test::next_allocation_fails() ? nullptr : test::fill(__real_aligned_alloc(align, bytes), bytes);
}
}

// Not inline: GCC would see malloc() on one side and operator delete on the other, and warn.
[[gnu::noinline]] void* operator new(std::size_t bytes) {
    if (void* const memory = __real_malloc(bytes)) {
        return test::fill(memory, bytes);
    }
    std::abort();
}
[[gnu::noinline]] void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept {
    return test::next_allocation_fails() ? nullptr : test::fill(__real_malloc(bytes), bytes);
}
[[gnu::noinline]] void operator delete(void* memory) noexcept { std::free(memory); }
[[gnu::noinline]] void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
#endif
