// Where memory comes from: three functions that each buffer carries with it, those that take it from the heap, and what
// happens when the heap has none.
#pragma once

#include <xbuffer/config.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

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

// The functions of the side that made a buffer. Whoever changes the message uses them, so C++ and C#, or two libraries, can
// each have a heap of their own. They have to stay loaded as long as the buffer.
struct MemoryFunctions {
    void* (*take)(std::size_t bytes) noexcept;                 // null: there is none
    void* (*grow)(void* memory, std::size_t bytes) noexcept;   // like realloc(): null changes nothing
    void (*give_back)(void* memory) noexcept;
};

// The heap of this library. If that has none, `take` gives the reserve: 64 KB that every process has from the start, for one
// buffer at a time.
void* take_from_heap(std::size_t bytes) noexcept;
void* grow_on_heap(void* memory, std::size_t bytes) noexcept;
void give_to_heap(void* memory) noexcept;
inline constexpr MemoryFunctions HEAP{&take_from_heap, &grow_on_heap, &give_to_heap};

// Memory for at least `least` bytes, for `wish` if it can be had; `taken` says how many. Asks the program's handler, and does
// not return without memory.
void* insist_on_memory(const MemoryFunctions& memory, std::size_t least, std::size_t wish, std::size_t& taken);

inline constinit std::atomic<XMemoryHandler> memory_handler{nullptr};

}  // namespace image

inline XMemoryHandler set_memory_handler(XMemoryHandler handler) noexcept {
    return image::memory_handler.exchange(handler, std::memory_order_acq_rel);
}

}  // namespace xbuffer
