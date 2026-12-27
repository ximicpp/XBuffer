// Where memory comes from: the heap, a piece that each thread keeps for its next edit(), and a reserve for bad times. The only
// place that calls the heap. docs/rewrite/API.md, "Memory", has the order in which they are asked.
#pragma once

#include <xbuffer/config.hpp>
#include <xbuffer/format.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace xbuffer {

// The program's last word when a container grows inside an edit() or transact() and there is no memory: true to try again,
// for example after freeing something. It must not touch a buffer inside its own edit(). Without a handler the program ends
// with a message. Returns the handler before, or null.
using XMemoryHandler = bool (*)(std::size_t bytes);
XMemoryHandler set_memory_handler(XMemoryHandler handler) noexcept;

namespace image {

// Ends the program and says why.
[[noreturn]] XBUFFER_COLD void fail(const char* reason) noexcept {
    std::fprintf(stderr, "XBuffer: %s\n", reason);
    std::abort();
}

// No mistake for certain, but worth a look. Only builds with XBUFFER_DEBUG say it, and only once for each `said`.
XBUFFER_COLD void hint(std::atomic<bool>& said, const char* text) noexcept {
    if (!said.exchange(true, std::memory_order_relaxed)) {
        std::fprintf(stderr, "XBuffer: %s (said once)\n", text);
    }
}

// ---------------------------------------------------------------- the heap

// Whoever holds memory also holds the function that releases it. It is a function of the library that allocated: on Windows
// each library can have a heap of its own.
using Release = void (*)(void*) noexcept;
XBUFFER_NOINLINE void release_to_heap(void* memory) noexcept { std::free(memory); }

// The memory of a message starts on a cache line and has COPY_SLACK bytes behind it. Copying a short message to a place that is
// not on a line takes a quarter longer, and twice as long if a page ends inside it. What the heap returned is noted in front.
inline constexpr std::uint32_t MESSAGE_ALIGN = 64;
inline constexpr std::uint32_t MESSAGE_EXTRA = MESSAGE_ALIGN + COPY_SLACK;   // that a message takes besides its room
XBUFFER_INLINE std::byte* message_in(void* memory) noexcept {
    // At least the pointer fits in front, for memory from the heap is aligned like one.
    std::byte* const message = bytes_at(memory) + (MESSAGE_ALIGN - address_of(memory) % MESSAGE_ALIGN);
    store(message - sizeof(void*), memory);
    return message;
}
XBUFFER_INLINE void* memory_of(const std::byte* message) noexcept { return load<void*>(message - sizeof(void*)); }
XBUFFER_NOINLINE void release_message(void* message) noexcept { std::free(memory_of(bytes_at(message))); }

// Null: there is none.
XBUFFER_INLINE std::byte* take_message(std::uint64_t bytes) noexcept {
    void* const memory = std::malloc(static_cast<std::size_t>(bytes + MESSAGE_EXTRA));
    return memory != nullptr ? message_in(memory) : nullptr;
}
// Gives back what is behind `bytes`. The memory may move; if the heap cannot do it, nothing changes.
XBUFFER_INLINE bool shorten_message(std::byte*& message, std::uint64_t bytes) noexcept {
    void* const before = memory_of(message);
    const std::ptrdiff_t place = message - bytes_at(before);
    void* const shorter = std::realloc(before, static_cast<std::size_t>(bytes + MESSAGE_EXTRA));
    if (shorter == nullptr) {
        return false;
    }
    message = bytes_at(shorter) + place;   // off its line if the memory has moved, which only makes it slower
    store(message - sizeof(void*), shorter);
    return true;
}

// ---------------------------------------------------------------- pieces

// Memory that a scope takes when the message is full. The usable part follows this.
struct alignas(8) Piece {
    Piece* before;         // the one that was full before this one
    Release release;
    std::uint32_t bytes;   // of the usable part
    std::uint32_t place;   // while they are joined: where it goes in the new message

    XBUFFER_INLINE std::byte* memory() noexcept { return bytes_at(this + 1); }
};
static_assert(sizeof(Piece) % BLOCK_ALIGN == 0);

// A piece of up to 1 MiB stays with its thread, so most growth asks the heap for nothing but the new message. Without a
// destructor: a static buffer can be changed after the thread's own objects are gone.
#if defined(__MINGW32__) && defined(__GNUC__) && !defined(__clang__) && __GNUC__ < 16
inline constexpr std::uint32_t MAX_SPARE = 0;   // the memory of spare_piece is gone before the destructor runs: GCC bug 80816
#else
inline constexpr std::uint32_t MAX_SPARE = 1u << 20;
#endif
struct SparePiece {
    Piece* piece;
    bool ended;   // the thread is about to end
};
XBUFFER_THREAD SparePiece spare_piece{};

struct SpareKeeper {
    ~SpareKeeper() {
        if (Piece* const piece = std::exchange(spare_piece.piece, nullptr)) {
            piece->release(piece);
        }
        spare_piece.ended = true;
    }
};
XBUFFER_NOINLINE void keep_spare(Piece* piece) noexcept {
    static thread_local SpareKeeper keeper;
    static_cast<void>(&keeper);
    spare_piece.piece = piece;
}

// Null: the heap has none.
XBUFFER_NOINLINE Piece* take_piece(std::uint64_t bytes) noexcept {
    void* const memory = std::malloc(static_cast<std::size_t>(sizeof(Piece) + bytes + COPY_SLACK));
    if (memory == nullptr) {
        return nullptr;
    }
    return ::new (memory) Piece{nullptr, &release_to_heap, static_cast<std::uint32_t>(bytes), 0};
}
// The thread's own piece if it is large enough.
XBUFFER_INLINE Piece* take_spare(std::uint64_t bytes) noexcept {
    Piece* const piece = spare_piece.piece;
    if (piece == nullptr || piece->bytes < bytes) {
        return nullptr;
    }
    spare_piece.piece = nullptr;
    return piece;
}
XBUFFER_NOINLINE void drop_piece(Piece* piece) noexcept {
    // Another library's piece goes back to it: it may be unloaded before this thread ends.
    if (piece->release == &release_to_heap && piece->bytes <= MAX_SPARE && !spare_piece.ended &&
        (spare_piece.piece == nullptr || spare_piece.piece->bytes < piece->bytes)) {
        Piece* const smaller = spare_piece.piece;
        keep_spare(piece);
        piece = smaller;
    }
    if (piece != nullptr) {
        piece->release(piece);
    }
}
XBUFFER_INLINE void drop_pieces(Piece* piece) noexcept {
    while (piece != nullptr) {
        drop_piece(std::exchange(piece, piece->before));
    }
}

// ---------------------------------------------------------------- when the heap has none

// 64 KB that every process has from the start, for one scope at a time.
inline constexpr std::uint32_t RESERVE = 64u << 10;
struct Reserve {
    alignas(Piece) std::byte memory[sizeof(Piece) + RESERVE + COPY_SLACK];
    std::atomic<bool> taken{false};
};
inline constinit Reserve reserve_piece{};

XBUFFER_COLD Piece* take_reserve() noexcept {
    if (reserve_piece.taken.exchange(true, std::memory_order_acquire)) {
        return nullptr;
    }
    const Release release = [](void*) noexcept { reserve_piece.taken.store(false, std::memory_order_release); };
    return ::new (reserve_piece.memory) Piece{nullptr, release, RESERVE, 0};
}

inline constinit std::atomic<XMemoryHandler> memory_handler{nullptr};

// A piece for a block of `least` bytes, larger if the heap allows it. Does not return without one. Nothing has been changed
// when the program's handler runs, so it may throw.
XBUFFER_COLD Piece* insist_on_piece(std::uint64_t least) {
    constexpr std::uint64_t SMALL = 4096;
    for (;;) {
        if (Piece* const piece = take_piece(least < SMALL ? SMALL : least)) {
            return piece;
        }
        if (least <= RESERVE) {
            if (Piece* const piece = take_reserve()) {
                return piece;
            }
        }
        const XMemoryHandler handler = memory_handler.load(std::memory_order_acquire);
        if (handler == nullptr || !handler(static_cast<std::size_t>(least))) {
            fail("no memory for a container that grows; set_memory_handler() can free some, reserve() avoids it");
        }
    }
}

}  // namespace image

inline XMemoryHandler set_memory_handler(XMemoryHandler handler) noexcept {
    return image::memory_handler.exchange(handler, std::memory_order_acq_rel);
}

}  // namespace xbuffer
