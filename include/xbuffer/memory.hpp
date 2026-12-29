// Where memory comes from: three functions that each buffer carries with it, those that take it from the heap, and what
// happens when the heap has none.
#pragma once

#include <xbuffer/config.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

namespace xbuffer {

// The program's last word when a message grows and there is no memory: true to try again, for example after freeing something.
// It must not touch the buffer that grows. It can throw: nothing has been changed yet. Without a handler, or if it returns
// false, the program ends with a message. Returns the handler before, or null. Asked are only changes of the content; every
// call that returns an XStatus reports no_memory instead.
using XMemoryHandler = bool (*)(std::size_t bytes);
XMemoryHandler set_memory_handler(XMemoryHandler handler) noexcept;

namespace image {

// Ends the program and says why.
[[noreturn]] XBUFFER_COLD void fail(const char* reason) noexcept {
    std::fprintf(stderr, "XBuffer: %s\n", reason);
    std::abort();
}
// What a debug build looks at.
XBUFFER_INLINE void expects([[maybe_unused]] bool condition, [[maybe_unused]] const char* otherwise) noexcept {
    if constexpr (XBUFFER_DEBUG != 0) {
        if (!condition) {
            fail(otherwise);
        }
    }
}

// AddressSanitizer reports who touches bytes that are closed.
XBUFFER_INLINE void open([[maybe_unused]] void* place, [[maybe_unused]] std::size_t bytes) noexcept {
#if XBUFFER_POISON
    __asan_unpoison_memory_region(place, bytes);
#endif
}
XBUFFER_INLINE void close([[maybe_unused]] void* place, [[maybe_unused]] std::size_t bytes) noexcept {
#if XBUFFER_POISON
    __asan_poison_memory_region(place, bytes);
#endif
}

// The functions of the side that made a buffer. Whoever changes the message uses them, so C++ and C#, or two libraries, can
// each have a heap of their own. They have to stay loaded as long as the buffer.
struct MemoryFunctions {
    void* (*take)(std::size_t bytes) noexcept;                 // null: there is none
    void* (*grow)(void* memory, std::size_t bytes) noexcept;   // like realloc(): null changes nothing
    void (*give_back)(void* memory) noexcept;
    const void* reserve;                                       // what take() gives when the heap has none: a Reserve
};

// 64 KB that every process has from the start, for one buffer at a time.
struct Reserve {
    alignas(std::max_align_t) std::byte memory[64u << 10];
    std::atomic<bool> taken{false};
};
inline constinit Reserve last_reserve{};

XBUFFER_COLD void* take_reserve(std::size_t bytes) noexcept {
    if (bytes > sizeof(last_reserve.memory) || last_reserve.taken.exchange(true, std::memory_order_acquire)) {
        return nullptr;
    }
    open(last_reserve.memory, sizeof(last_reserve.memory));
    return last_reserve.memory;
}

// The heap of this library, and the reserve when that has none.
XBUFFER_NOINLINE void* take_from_heap(std::size_t bytes) noexcept {
    void* const memory = std::malloc(bytes);
    return memory != nullptr ? memory : take_reserve(bytes);
}
XBUFFER_NOINLINE void* grow_on_heap(void* memory, std::size_t bytes) noexcept {
    return memory != last_reserve.memory ? std::realloc(memory, bytes) : nullptr;
}
XBUFFER_NOINLINE void give_to_heap(void* memory) noexcept {
    if (memory == last_reserve.memory) [[unlikely]] {
        last_reserve.taken.store(false, std::memory_order_release);
    } else {
        std::free(memory);
    }
}
inline constexpr MemoryFunctions HEAP{&take_from_heap, &grow_on_heap, &give_to_heap, &last_reserve};

inline constinit std::atomic<XMemoryHandler> memory_handler{nullptr};

// Memory for at least `least` bytes, for `wish` if it can be had; `taken` says how many. Asks the program's handler, and does
// not return without memory.
XBUFFER_NOINLINE void* insist_on_memory(const MemoryFunctions& memory, std::size_t least, std::size_t wish, std::size_t& taken) {
    for (;;) {
        for (const std::size_t bytes : {wish, least}) {
            if (void* const found = memory.take(bytes)) [[likely]] {
                taken = found != memory.reserve ? bytes : sizeof(Reserve::memory);
                return found;
            }
        }
        const XMemoryHandler handler = memory_handler.load(std::memory_order_acquire);
        if (handler == nullptr || !handler(least)) {
            fail("no memory for a message that grows; set_memory_handler() can free some, reserve() avoids it");
        }
    }
}

}  // namespace image

inline XMemoryHandler set_memory_handler(XMemoryHandler handler) noexcept {
    return image::memory_handler.exchange(handler, std::memory_order_acq_rel);
}

}  // namespace xbuffer
