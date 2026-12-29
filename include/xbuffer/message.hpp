// What a buffer does with its message as a whole, without the C++ type of the root: its life, sending and receiving. XBuffer,
// XReceiver and the C interface of the other languages are thin layers on this.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/status.hpp>

#include <cstddef>
#include <cstdint>

namespace xbuffer::image {

// ---------------------------------------------------------------- the life of a buffer

// An empty one, which has no memory: `first` leads to the constant T{} of the type.
void set_up(Space& space, const Table& table, std::size_t limit, const MemoryFunctions& memory = HEAP) noexcept;
void tear_down(Space& space) noexcept;
// `to` has been torn down, or never had memory. `from` is empty then and keeps its limit.
void take_over(Space& to, Space& from) noexcept;

XBUFFER_INLINE bool has_memory(const Space& space) noexcept { return space.room != 0; }
// The first memory of an empty buffer. False: there is none. enter_slowly() asks the program's handler then, as a list that
// grows does.
bool take_first_memory(Space& space) noexcept;

// Two images with the same number, unique in the process, have the same bytes; 0 is that of a buffer that nobody has changed. The
// number stands for the content only as long as `enter` is UNTOUCHED. So this gives a new one if somebody has come in, and ends
// all references: only next() can call it. copy_message() copies both.
std::uint64_t change_of(Space& space) noexcept;
// The same for who receives deltas: a new number whenever a call writes the content or lays it out anew. Not when somebody comes
// in: a program may read through a buffer that is not constant between two frames. If it writes there, that is a mistake, which
// debug builds find. And not when pieces are joined, for that changes no byte of the message.
XBUFFER_INLINE std::uint64_t base_of(const Space& space) noexcept { return static_cast<std::uint64_t>(space.base); }

XErrc clear(Space& space) noexcept;                            // the content is T{}; the memory stays
XErrc reserve(Space& space, std::size_t bytes) noexcept;       // for a message of this size
XErrc copy_message(Space& to, const Space& from) noexcept;     // the limit of `to` stays

// ---------------------------------------------------------------- sending

// Counts what is in use if a record was dropped, writes the content anew if too much of it is dead, and makes one piece of all.
// over_limit: the content is larger than the limit without anything dead, and all is as it would be with a higher one.
enum class For : std::uint8_t {
    program,   // more than three quarters are dead
    borrow,    // a quarter, or an eighth that is at least 1 KB; or anything, if the message is over its limit
    delta,     // three quarters, because a delta does not want bytes to move; or anything, over the limit
};
XErrc tidy(Space& space, For whom) noexcept;

// The message in one piece of memory, tidied up if that is worth it, with its header.
XWire borrow(Space& space) noexcept;

// The compact form, along the tables of the type: the same bytes that XBuffer<T>::pack() writes with code made for T.
std::size_t compact_size(const Space& space) noexcept;
XWire pack_into(const Space& space, std::byte* out, std::size_t bytes) noexcept;

// ---------------------------------------------------------------- receiving

// Steps 2 to 5 of a receiver, see receiver.hpp: the header.
XErrc inspect_header(XBytes message, const Table& table, std::size_t limit) noexcept;
// Steps 6 and 7, along the tables of the type: is it what pack() writes?
XErrc inspect_content(XBytes message, const Table& table) noexcept;
// That everything a program can read lies inside the message, for one that is only read.
XErrc inspect_reach(XBytes message, const Table& table) noexcept;

using Inspect = XErrc (*)(XBytes message, std::size_t limit) noexcept;
// The buffer gets a copy of a message, whose bytes can start anywhere, after `inspect` has accepted it.
XErrc load(Space& space, XBytes message, std::size_t limit, Inspect inspect) noexcept;

// `memory` takes that of `reuse`, or new memory with room for changes, and has `bytes` that can be written from byte 0 on.
XErrc prepare(Space& memory, Space& reuse, std::size_t bytes) noexcept;
// After `inspect` has accepted the bytes in `memory`, they are the message of `target`, and `memory` has nothing.
XErrc commit(Space& memory, Space& target, std::size_t bytes, std::size_t limit, Inspect inspect) noexcept;

// ---------------------------------------------------------------- a state to go back to, for transactions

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
    Piece* pieces;
};
// Then `enter` is HELD, and every call of rule 1 in buffer.hpp returns busy.
XErrc hold(Space& space, Held& held) noexcept;   // busy, or no_memory if the message is in pieces and cannot be joined
// What has changed stays, with new numbers. The watcher gives back the blocks after this. `enter` is UNTOUCHED again only if it
// was so before and nobody has come in.
void keep(Space& space, const Held& held) noexcept;
// Everything new is dropped, after the watcher has put back the old bytes, and the numbers and `enter` are the old ones.
void go_back(Space& space, const Held& held) noexcept;

}  // namespace xbuffer::image
