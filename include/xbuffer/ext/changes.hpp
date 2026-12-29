// What transactions and deltas need of a message as a whole: numbers that tell one content from another, a state to go back to, and
// the image itself, for who writes it.
#pragma once

#include <xbuffer/blocks.hpp>
#include <xbuffer/config.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/memory.hpp>
#include <xbuffer/message.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/status.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>

// A variable that every thread has for itself. In a shared library on glibc this model saves a call at each use; the other
// C libraries do not allow it for a library that is loaded later.
#if defined(__GLIBC__)
#define XBUFFER_THREAD [[gnu::tls_model("initial-exec")]] inline constinit thread_local
#else
#define XBUFFER_THREAD inline constinit thread_local
#endif

namespace xbuffer::image {

// ---------------------------------------------------------------- numbers

// Each thread takes 2^20 numbers at a time from one counter. The counter starts at a random place, because every shared
// library that hides its symbols has one of its own, and two libraries must not give the same number to different bytes.
inline constexpr int NUMBERS_BITS = 20;
XBUFFER_THREAD std::uint64_t last_change = 0;
inline constinit std::atomic<std::uint64_t> change_counter{0};

XBUFFER_COLD std::uint64_t random_start() noexcept {
    std::uint64_t mixed = static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    mixed ^= static_cast<std::uint64_t>(std::chrono::system_clock::now().time_since_epoch().count()) << 20;
    mixed ^= std::uint64_t{address_of(&change_counter)} << 32 | address_of(&change_counter);
    mixed = (mixed ^ mixed >> 30) * 0xbf58476d1ce4e5b9u;
    mixed = (mixed ^ mixed >> 27) * 0x94d049bb133111ebu;
    return (mixed ^ mixed >> 31) >> NUMBERS_BITS | 1;
}
XBUFFER_COLD std::uint64_t more_numbers() noexcept {
    std::uint64_t none = 0;
    if (change_counter.load(std::memory_order_relaxed) == 0) {
        change_counter.compare_exchange_strong(none, random_start(), std::memory_order_relaxed);
    }
    return change_counter.fetch_add(1, std::memory_order_relaxed) << NUMBERS_BITS;
}
XBUFFER_INLINE Change next_change() noexcept {
    if ((last_change & ((1u << NUMBERS_BITS) - 1)) == 0) [[unlikely]] {
        last_change = more_numbers();
    }
    return static_cast<Change>(++last_change);
}
// Two images with the same number, unique in the process, have the same bytes. 0 is that of a buffer that nobody has changed. The
// number stands for the content only as long as `enter` is UNTOUCHED, and Change{0} in a buffer with memory says that nobody has
// asked for it yet. So this gives a new one if somebody has come in, and ends all references: only next() can call it.
// copy_message() copies the number along with the bytes.
XBUFFER_INLINE std::uint64_t change_of(Space& space) noexcept {
    end_references(space);
    if (has_memory(space) && (enter_of(space) != UNTOUCHED || space.change == Change{0})) {
        space.change = next_change();
        set_enter(space, UNTOUCHED);
    }
    return static_cast<std::uint64_t>(space.change);
}
// The same for who receives deltas: another number, or 0, whenever a call has written the content or laid it out anew. Not when
// somebody comes in: a program may read through a buffer that is not constant between two frames. If it writes there, that is a
// mistake, which debug builds find. And not when pieces are joined, for that changes no byte of the message.
XBUFFER_INLINE std::uint64_t base_of(const Space& space) noexcept { return static_cast<std::uint64_t>(space.base); }

// ---------------------------------------------------------------- a state to go back to, for transactions

// The first memory of an empty buffer. False: there is none. enter_slowly() asks the program's handler then, as a list that
// grows does.
XBUFFER_NOINLINE bool take_first_memory(Space& space) noexcept {
    const std::uint32_t room = first_room(*space.table);
    void* const owned = memory_for(space, room);
    if (owned == nullptr) {
        return false;
    }
    begin_content(space, owned, room);
    return true;
}

// While a space is held, no byte that it had before changes but in ways that a watcher is told of: dead blocks are not used
// again, nothing in front of the old end grows where it is, and the end does not come back in front of it. So the watcher only
// has to keep the bytes that were there, and the blocks that die.
struct Held {
    Own end;
    Own dead;
    Own lowest;
    Chains chains;
    Change change;
    Change base;
    Enter enter;
};
// Then `enter` is HELD, and every call of rule 1 in buffer.hpp returns busy. Here: busy, or no_memory if the message is in pieces
// and cannot be joined.
XBUFFER_NOINLINE XErrc hold(Space& space, Held& held) noexcept {
    if (is_held(space)) {
        return XErrc::busy;
    }
    end_references(space);
    if (has_memory(space) ? space.pieces != nullptr && !join(space, with_room(space.end)) : !take_first_memory(space)) {
        return XErrc::no_memory;
    }
    move_memory(space);
    held = {space.end, space.dead, space.lowest, space.chains, space.change, space.base, enter_of(space)};
    space.careful |= IS_HELD;
    space.lowest = space.end;
    space.chains = Chains{0};
    set_enter(space, HELD);
    return XErrc::ok;
}
// What has changed stays, with new numbers. The watcher gives back the blocks after this. `enter` is UNTOUCHED again only if it
// was so before and nobody has come in.
XBUFFER_NOINLINE void keep(Space& space, const Held& held) noexcept {
    end_references(space);
    space.careful &= ~(IS_HELD | FOLLOWS);
    space.chains = held.chains;
    space.lowest = space.pieces != nullptr ? std::uint32_t{space.pieces->from} : std::uint32_t{held.lowest};
    space.change = space.base = next_change();
    if (enter_of(space) == HELD) {
        set_enter(space, held.enter);
    }
    move_memory(space);
}
// Everything new is dropped, after the watcher has put back the old bytes, and the numbers and `enter` are the old ones.
XBUFFER_NOINLINE void go_back(Space& space, const Held& held) noexcept {
    forget_blocks_of(space);
    end_references(space);
    if (space.pieces != nullptr) {
        give_back_pieces(space);
    }
    space.careful &= ~IS_HELD;
    space.end = held.end;
    space.dead = held.dead;
    space.lowest = held.lowest;
    space.chains = held.chains;
    space.change = held.change;
    space.base = held.base;
    set_enter(space, held.enter);
    move_memory(space);
}

// ---------------------------------------------------------------- the image, for deltas

// apply() of a delta changes the image itself. This is the image, in one piece and with room for `used` bytes; what is there
// stays, and new bytes behind its end are 0. busy, or no_memory, and then nothing has changed.
XBUFFER_NOINLINE XErrc open_image(Space& space, std::uint32_t used, std::byte*& image) noexcept {
    if (is_held(space)) {
        return XErrc::busy;
    }
    end_references(space);
    if (!has_memory(space) && !take_first_memory(space)) {
        return XErrc::no_memory;
    }
    if (space.pieces == nullptr && used <= space.room) {
        move_memory(space);
    } else if (!join(space, with_room(std::max<std::uint32_t>(used, space.end)))) {
        return XErrc::no_memory;
    }
    forget_blocks_of(space);
    image = space.windows.first;
    open(image, space.room);
    if (used > space.end) {
        std::memset(image + space.end, 0, used - space.end);
    }
    return XErrc::ok;
}
// The image and its header have been written. The buffer has the content of its sender from now on, see FOLLOWS.
XBUFFER_NOINLINE void image_written(Space& space) noexcept {
    const Header& header = *object_at<Header>(space.windows.first);
    begin_with(space, header.used, header.dead);
    space.careful |= FOLLOWS;
    space.change = space.base = next_change();
    set_enter(space, UNTOUCHED);
}

}  // namespace xbuffer::image
