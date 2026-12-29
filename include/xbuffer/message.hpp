// What a buffer does with its message as a whole, without the C++ type of the root: its life, sending and receiving. XBuffer,
// XReceiver and the C interface of the other languages are thin layers on this.
#pragma once

#include <xbuffer/blocks.hpp>
#include <xbuffer/config.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/memory.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/walk.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace xbuffer::image {

// ---------------------------------------------------------------- the life of a buffer

// An empty one, which has no memory: `first` leads to the constant T{} of the type.
void set_up(Space& space, const Table& table, std::size_t limit, const MemoryFunctions& memory = HEAP) noexcept;
void tear_down(Space& space) noexcept;
// `to` gives up what it had. `from` is empty then and keeps its limit.
void take_over(Space& to, Space& from) noexcept;

XBUFFER_INLINE bool has_memory(const Space& space) noexcept { return space.room != 0; }
// Do these bytes lie in the message, in any of its pieces?
bool is_inside(const Space& space, const std::byte* place, std::size_t bytes) noexcept;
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
XWire borrow(Space& space, For whom = For::borrow) noexcept;

// The compact form, along the tables of the type: the same bytes that XBuffer<T>::pack() writes with code made for T.
std::size_t compact_size(const Space& space) noexcept;
XWire pack_into(const Space& space, std::byte* out, std::size_t bytes) noexcept;

// ---------------------------------------------------------------- receiving

// Steps 2 to 5 of a receiver, see receiver.hpp: the header.
XErrc inspect_header(XBytes message, const Table& table, std::size_t limit) noexcept;
// Steps 6 and 7, along the tables of the type: is it what pack() writes?
template <const Table* KNOWN = nullptr>   // the same table, if the compiler knows it: faster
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

// apply() of a delta changes the image itself. This is the image, in one piece and with room for `used` bytes; what is there
// stays, and new bytes behind its end are 0. busy, or no_memory, and then nothing has changed.
XErrc open_image(Space& space, std::uint32_t used, std::byte*& image) noexcept;
// The image and its header have been written. The buffer has the content of its sender from now on, see FOLLOWS.
void image_written(Space& space) noexcept;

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
};
// Then `enter` is HELD, and every call of rule 1 in buffer.hpp returns busy.
XErrc hold(Space& space, Held& held) noexcept;   // busy, or no_memory if the message is in pieces and cannot be joined
// What has changed stays, with new numbers. The watcher gives back the blocks after this. `enter` is UNTOUCHED again only if it
// was so before and nobody has come in.
void keep(Space& space, const Held& held) noexcept;
// Everything new is dropped, after the watcher has put back the old bytes, and the numbers and `enter` are the old ones.
void go_back(Space& space, const Held& held) noexcept;

// ---------------------------------------------------------------- change numbers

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
XBUFFER_INLINE std::uint64_t change_of(Space& space) noexcept {
    end_references(space);
    if (has_memory(space) && (enter_of(space) != UNTOUCHED || space.change == Change{0})) {
        space.change = next_change();
        set_enter(space, UNTOUCHED);
    }
    return static_cast<std::uint64_t>(space.change);
}

// ---------------------------------------------------------------- the life of a buffer

XBUFFER_INLINE bool is_held(const Space& space) noexcept { return (space.careful & IS_HELD) != 0; }
XBUFFER_INLINE bool is_clean(const Space& space) noexcept { return (space.careful & IS_CLEAN) != 0; }

XBUFFER_INLINE void show_empty(Space& space) noexcept {
    const std::uint32_t end = root_end(*space.table);
    space.windows = {const_cast<std::byte*>(bytes_at(space.table->empty)), nullptr, static_cast<Units>(end / BLOCK_ALIGN), Units{0}, Units{0}, Units{0}};
    space.room_last = Units{0};
    space.end = space.lowest = space.counted = end;
    space.room = space.dead = 0;
    space.careful &= ~(IS_HELD | FOLLOWS);
    space.chains = Chains{0};
    space.change = space.base = Change{0};
    space.pieces = nullptr;
    space.owned = nullptr;
    set_enter(space, EMPTY_BUFFER);
    if (space.ledger != nullptr) [[unlikely]] {
        space.ledger->calls->forgets(*space.ledger);
        space.ledger->calls->moves(*space.ledger, space);
    }
}
XBUFFER_INLINE void set_up(Space& space, const Table& table, std::size_t limit, const MemoryFunctions& memory) noexcept {
    space.table = &table;
    space.memory = &memory;
    space.limit = static_cast<std::uint32_t>(std::min<std::size_t>(limit, MAX_USED));
    space.careful = table.message->to_players ? IS_CLEAN : 0;
    space.stamp = space.current = Stamp{1};
    space.version = SHARED_VERSION;
    space.watchers = nullptr;
    space.ledger = nullptr;   // before show_empty()
    space.drops = &dropped;
    space.drops_seen = 0;
    show_empty(space);
}
XBUFFER_COLD void fail_held() noexcept { fail("a buffer is moved or destroyed inside its own transact()"); }
// All memory goes back.
XBUFFER_NOINLINE void give_back_all(Space& space) noexcept {
    if (space.pieces != nullptr) {
        give_back_pieces(space);
    }
    give_back_memory(space);
}
XBUFFER_INLINE void tear_down(Space& space) noexcept {
    if (is_held(space)) [[unlikely]] {
        fail_held();
    }
    if (space.ledger != nullptr) [[unlikely]] {
        space.ledger->calls->settles(*space.ledger, space);
        space.ledger->calls->ends(*std::exchange(space.ledger, nullptr));
    }
    if (has_memory(space)) {
        give_back_all(space);
    }
}
XBUFFER_NOINLINE void take_over(Space& to, Space& from) noexcept {
    if (is_held(from) || is_held(to)) {
        fail_held();
    }
    end_references(from);
    end_references(to);
    give_back_all(to);
    if (from.chains != Chains{0}) {
        std::memcpy(to.heads, from.heads, sizeof(to.heads));
    }
    to.windows = from.windows;
    to.end = from.end;
    to.room = from.room;
    to.dead = from.dead;
    to.lowest = from.lowest;
    to.limit = from.limit;
    to.careful = (from.careful & ~IS_TOLD) | (to.careful & IS_TOLD);
    to.drops_seen = from.drops_seen;
    to.counted = from.counted;
    to.chains = from.chains;
    to.change = from.change;
    to.base = from.base;
    to.table = from.table;
    to.memory = from.memory;
    to.pieces = from.pieces;
    to.owned = from.owned;
    to.drops = from.drops;
    set_enter(to, enter_of(from));
    show_empty(from);
    forget_blocks_of(to);
    show_windows(to);
    move_memory(to);
}

XBUFFER_NOINLINE bool take_first_memory(Space& space) noexcept {
    const std::uint32_t room = first_room(*space.table);
    void* const owned = memory_for(space, room);
    if (owned == nullptr) {
        return false;
    }
    begin_content(space, owned, room);
    return true;
}

XBUFFER_NOINLINE bool is_inside(const Space& space, const std::byte* place, std::size_t bytes) noexcept {
    std::uint32_t end = space.end;
    for (const Piece* piece = space.pieces; piece != nullptr; piece = piece->before) {
        const std::uintptr_t at = address_of(place) - address_of(piece->memory());
        if (at < end - piece->from) {
            return bytes <= end - piece->from - at;
        }
        end = piece->from;
    }
    const std::uintptr_t at = address_of(place) - address_of(space.windows.first);
    return has_memory(space) && at < end && bytes <= end - at;
}

// ---------------------------------------------------------------- another content

// A message of this size has been written to the first piece, which is the only one.
XBUFFER_INLINE void begin_with(Space& space, std::uint32_t used, std::uint32_t dead) noexcept {
    space.end = used;
    space.dead = dead;
    space.counted = used - dead;
    space.drops_seen = space.drops != nullptr ? space.drops->load(std::memory_order_relaxed) : 0;
    space.chains = Chains{0};
    space.careful &= ~FOLLOWS;
    space.change = space.base = next_change();
    set_enter(space, FREE_TO_CHANGE);
    forget_blocks_of(space);
}
// Memory for a message of this size that replaces the content: what the buffer has, or new one. False: there is none, and nothing
// has changed.
XBUFFER_INLINE bool provide(Space& space, std::uint32_t bytes) noexcept {
    const std::uint32_t room = space.pieces != nullptr ? std::uint32_t{space.pieces->first_room} : std::uint32_t{space.room};
    if (space.ledger != nullptr) [[unlikely]] {
        forget_blocks_of(space);
        if (bytes <= room) {   // other memory all the same, see move_memory()
            if (void* const owned = memory_for(space, room)) {
                give_back_all(space);
                use_memory(space, owned, room, bytes);
                return true;
            }
        }
    }
    if (bytes <= room) [[likely]] {
        if (space.pieces != nullptr) [[unlikely]] {
            give_back_pieces(space);
        }
        open(space.windows.first, space.room);
        return true;
    }
    const std::uint32_t wanted = with_room(bytes);
    void* const owned = memory_for(space, wanted);
    if (owned == nullptr) {
        return false;
    }
    give_back_all(space);
    use_memory(space, owned, wanted, bytes);
    return true;
}

XBUFFER_NOINLINE XErrc clear(Space& space) noexcept {
    if (is_held(space)) {
        return XErrc::busy;
    }
    end_references(space);
    if (!has_memory(space)) {
        return XErrc::ok;
    }
    const std::uint32_t used = start_of_blocks(space);
    if (!provide(space, used)) {
        return XErrc::no_memory;
    }
    std::memcpy(space.windows.first, space.table->empty, used);
    begin_with(space, used, 0);
    return XErrc::ok;
}
XBUFFER_NOINLINE XErrc reserve(Space& space, std::size_t bytes) noexcept {
    if (is_held(space)) {
        return XErrc::busy;
    }
    if (bytes > space.limit) {
        return XErrc::over_limit;
    }
    end_references(space);
    const std::uint32_t room = std::max(static_cast<std::uint32_t>(round_up(bytes)), start_of_blocks(space));
    if (!has_memory(space)) {
        void* const owned = memory_for(space, room);
        if (owned == nullptr) {
            return XErrc::no_memory;
        }
        begin_content(space, owned, room);
        return XErrc::ok;
    }
    if (space.pieces == nullptr && room <= space.room) {
        move_memory(space);
        return XErrc::ok;
    }
    return join(space, std::max<std::uint32_t>(room, space.end)) ? XErrc::ok : XErrc::no_memory;
}

// The content anew, without dead blocks. In the growing form if that is not larger than `most`. False: there is no memory, and
// nothing has changed.
inline constexpr std::uint32_t MIN_ROOM_TO_REDUCE = 16384;
XBUFFER_NOINLINE bool lay_out_anew(Space& space, std::uint32_t most = MAX_USED) noexcept {
    const Table& table = *space.table;
    const std::byte* const root = space.windows.first + sizeof(Header);
    const std::uint64_t growing = root_end(table) + measure<Form::growing>(space.windows, root, 1, table);
    const bool grows = growing <= most;
    const std::uint64_t bytes = grows ? growing : root_end(table) + measure<Form::compact>(space.windows, root, 1, table);
    std::uint32_t room = with_room(bytes);
    if (space.pieces == nullptr && space.room > room && (space.room < MIN_ROOM_TO_REDUCE || room > space.room / 4)) {
        room = space.room;   // else it is a much larger one than needed
    }
    void* const owned = memory_for(space, room);
    if (owned == nullptr) {
        return false;
    }
    std::byte* const to = message_in(owned);
    const std::uint32_t used = grows ? lay_out_message<Form::growing>(space.windows, to, bytes + COPY_SLACK, table, is_clean(space))
                                     : lay_out_message<Form::compact>(space.windows, to, bytes + COPY_SLACK, table, is_clean(space));
    if (used != bytes) {
        fail("internal error: a message has another size than was measured");
    }
    const Enter reason = enter_of(space);
    give_back_all(space);
    use_memory(space, owned, room, used);
    begin_with(space, used, 0);
    set_enter(space, reason);
    return true;
}

XBUFFER_NOINLINE XErrc copy_message(Space& to, const Space& from) noexcept {
    if (is_held(to) || is_held(from)) {
        return XErrc::busy;
    }
    if (&to == &from) {
        return XErrc::ok;
    }
    end_references(to);
    if (!has_memory(from)) {
        give_back_all(to);
        show_empty(to);
        return XErrc::ok;
    }
    if (from.pieces != nullptr) {
        const std::byte* const root = from.windows.first + sizeof(Header);
        const std::uint64_t bytes = root_end(*from.table) + measure<Form::compact>(from.windows, root, 1, *from.table);
        if (!provide(to, static_cast<std::uint32_t>(bytes))) {
            return XErrc::no_memory;
        }
        begin_with(to, lay_out_message<Form::compact>(from.windows, to.windows.first, bytes + COPY_SLACK, *from.table, is_clean(to)), 0);
        return XErrc::ok;
    }
    if (!provide(to, from.end)) {
        return XErrc::no_memory;
    }
    open(from.windows.first, from.end);
    std::memcpy(to.windows.first, from.windows.first, from.end);
    begin_with(to, from.end, from.dead);
    to.counted = from.counted;
    to.drops_seen = from.drops == to.drops ? std::uint32_t{from.drops_seen} : drops_so_far(to) - 1;
    to.base = from.base;
    to.careful |= from.careful & (FOLLOWS | IS_SHARED);
    if (enter_of(from) == UNTOUCHED) {
        to.change = from.change;
        set_enter(to, UNTOUCHED);
    }
    return XErrc::ok;
}

// ---------------------------------------------------------------- sending

// So much is dead that it pays to lay the content out again before it is sent.
constexpr bool is_untidy(std::uint32_t used, std::uint32_t dead) noexcept {
    return dead > used / 4 || (dead >= 1024 && dead >= used / 8);
}
// Counts what is in use if a record may have been dropped. True: the message has old content that nobody may see.
XBUFFER_NOINLINE bool count_drops(Space& space) noexcept {
    const std::uint32_t now = drops_so_far(space);
    const std::uint32_t known = space.end - space.dead;
    if (now == space.drops_seen || (known <= space.counted + space.counted / 4 + 1024 && space.end <= space.limit && !is_clean(space))) {
        return false;
    }
    const std::uint32_t blocks = start_of_blocks(space);
    const std::uint32_t in_use =
        blocks + static_cast<std::uint32_t>(count_in_use(space.windows, space.windows.first + sizeof(Header), 1, *space.table));
    space.drops_seen = now;
    space.counted = in_use;
    space.dead = space.end - in_use;
    return is_clean(space) && in_use != known;
}
XBUFFER_INLINE XErrc tidy_up(Space& space, For whom) noexcept {
    if (has_memory(space)) {
        const bool from_unmarked = is_clean(space) && (object_at<Header>(space.windows.first)->flags & CLEAN) == 0;
        // What came with a delta keeps its header, for the next one changes that too. A delta can come from a program without the
        // mark.
        const bool follows = (space.careful & FOLLOWS) != 0;
        const bool has_old_content = ((!follows || is_clean(space)) && count_drops(space)) || from_unmarked;
        const bool much = whom == For::borrow ? is_untidy(space.end, space.dead) : space.dead > space.end / 4 * 3;
        if (((much && !follows) || has_old_content) && !lay_out_anew(space) && has_old_content) {
            object_at<Header>(space.windows.first)->flags = 0;   // the next call comes here again, and sees that it is not CLEAN
            --space.drops_seen;
            return XErrc::no_memory;
        }
        if (space.pieces != nullptr && !join(space, with_room(space.end))) {
            return XErrc::no_memory;
        }
        if (space.end > space.limit && !follows && compact_size(space) <= space.limit) {
            return lay_out_anew(space, space.limit) ? XErrc::ok : XErrc::no_memory;
        }
    }
    return space.end <= space.limit ? XErrc::ok : XErrc::over_limit;
}
XBUFFER_NOINLINE XErrc tidy(Space& space, For whom) noexcept {
    if (is_held(space)) {
        return XErrc::busy;
    }
    end_references(space);
    const void* const before = space.owned;
    const XErrc result = tidy_up(space, whom);
    if (space.owned == before) {
        move_memory(space);
    }
    return result;
}

XBUFFER_NOINLINE XErrc prepare_to_borrow(Space& space, For whom) noexcept {
    const XErrc result = tidy(space, whom);
    if (result == XErrc::ok || result == XErrc::over_limit) {
        open(space.windows.first, space.end);
    }
    return result;
}
XBUFFER_INLINE XWire borrow(Space& space, For whom) noexcept {
    XErrc result = XErrc::ok;
    const std::uint32_t used = space.end;
    if (XBUFFER_POISON != 0 || space.pieces != nullptr || !has_memory(space) || used > space.limit || (space.careful & (IS_HELD | IS_TOLD | FOLLOWS)) != 0 ||
        is_untidy(used, space.dead) || drops_so_far(space) != space.drops_seen) [[unlikely]] {
        result = prepare_to_borrow(space, whom);
        if (result != XErrc::ok && result != XErrc::over_limit) {
            return XWire(result);
        }
    } else {
        end_references(space);
    }
    if (enter_of(space) == FREE_TO_CHANGE) {
        space.change = Change{0};   // no number yet
        set_enter(space, UNTOUCHED);
    }
    // Written only if something changes: copying the message right after such a small write would have to wait for it.
    Header& header = *object_at<Header>(space.windows.first);
    if (header.used != space.end || header.dead != space.dead) {
        header.used = space.end;
        header.dead = space.dead;
    }
    return XWire(XBytes(space.windows.first, space.end), result);
}

XBUFFER_NOINLINE std::size_t compact_size(const Space& space) noexcept {
    return static_cast<std::size_t>(root_end(*space.table) +
                                    measure<Form::compact>(space.windows, space.windows.first + sizeof(Header), 1, *space.table));
}
XBUFFER_NOINLINE XWire pack_into(const Space& space, std::byte* out, std::size_t bytes) noexcept {
    if (is_held(space)) {
        return XWire(XErrc::busy);
    }
    if (bytes < space.end) {
        const std::size_t needed = compact_size(space);
        if (needed > bytes) {
            return XWire(XErrc::no_space, needed);
        }
    }
    const std::uint32_t used = lay_out_message<Form::compact>(space.windows, out, bytes, *space.table, true);
    return XWire(XBytes(out, used), used <= space.limit ? XErrc::ok : XErrc::over_limit);
}

// ---------------------------------------------------------------- receiving

XBUFFER_INLINE XErrc inspect_header(XBytes message, const Table& table, std::size_t limit) noexcept {
    if (message.size() < sizeof(Header)) {
        return XErrc::damaged;
    }
    const std::byte* const bytes = message.data();
    const std::uint32_t mark = load<std::uint32_t>(bytes) & 0xff'ffff;   // and the version
    if (mark != ('X' | 'O' << 8 | std::uint32_t{FORMAT_VERSION} << 16) ||
        load<std::uint64_t>(bytes + offsetof(Header, type)) != table.fingerprint) {
        return XErrc::wrong_type;
    }
    const std::uint32_t used = load<std::uint32_t>(bytes + offsetof(Header, used));
    if (used != message.size() || used % BLOCK_ALIGN != 0 || used < root_end(table) || used > MAX_USED) {
        return XErrc::damaged;
    }
    return used > limit ? XErrc::over_limit : XErrc::ok;
}

// The bytes of a message lie in the first piece. Its flags become those of this buffer.
XBUFFER_INLINE void begin_with_message(Space& space, std::uint32_t used) noexcept {
    Header& header = *object_at<Header>(space.windows.first);
    const std::uint8_t flags = is_clean(space) ? CLEAN : std::uint8_t{0};
    if (header.flags != flags) {
        header.flags = flags;
    }
    begin_with(space, used, header.dead);
}
// `from` has a message that has been accepted, and nothing afterwards.
XBUFFER_NOINLINE XErrc hand_over(Space& from, Space& to) noexcept {
    const std::uint32_t used = from.end;
    const bool lay_out = is_clean(from) && (object_at<Header>(from.windows.first)->flags & CLEAN) == 0;
    begin_with_message(from, used);
    if (lay_out && !lay_out_anew(from)) {   // from a program without the mark: it can have old content between the blocks
        object_at<Header>(from.windows.first)->flags = 0;
        return XErrc::no_memory;
    }
    const std::uint32_t limit = to.limit;
    take_over(to, from);
    to.limit = limit;
    return XErrc::ok;
}
XBUFFER_NOINLINE XErrc load_aside(Space& space, XBytes message) noexcept {
    Space aside;
    set_up(aside, *space.table, MAX_USED, *space.memory);
    if (!provide(aside, static_cast<std::uint32_t>(message.size()))) {
        return XErrc::no_memory;
    }
    std::memcpy(aside.windows.first, message.data(), message.size());
    const XErrc result = hand_over(aside, space);
    tear_down(aside);
    return result;
}
XBUFFER_NOINLINE XErrc load(Space& space, XBytes message, std::size_t limit, Inspect inspect) noexcept {
    if (is_held(space)) {
        return XErrc::busy;
    }
    if ((XBUFFER_DEBUG != 0 || space.ledger != nullptr) && is_inside(space, message.data(), 1)) {
        fail("load() gets bytes that lie in the buffer that it loads them into");
    }
    if (const XErrc error = inspect(message, limit); error != XErrc::ok) {
        return error;
    }
    end_references(space);
    if (is_clean(space) && (load<std::uint8_t>(message.data() + offsetof(Header, flags)) & CLEAN) == 0) [[unlikely]] {
        return load_aside(space, message);
    }
    const std::uint32_t used = static_cast<std::uint32_t>(message.size());
    if (!provide(space, used)) {
        return XErrc::no_memory;
    }
    std::memcpy(space.windows.first, message.data(), used);
    begin_with_message(space, used);
    return XErrc::ok;
}

XBUFFER_NOINLINE XErrc prepare(Space& memory, Space& reuse, std::size_t bytes) noexcept {
    if (is_held(reuse)) {
        return XErrc::busy;
    }
    if (bytes > memory.limit) {
        return XErrc::over_limit;
    }
    end_references(reuse);
    if (!provide(reuse, std::max(static_cast<std::uint32_t>(round_up(bytes)), start_of_blocks(reuse)))) {
        return XErrc::no_memory;
    }
    const std::uint32_t limit = memory.limit;
    take_over(memory, reuse);
    memory.limit = limit;
    open(memory.windows.first, memory.room);
    return XErrc::ok;
}
XBUFFER_NOINLINE XErrc commit(Space& memory, Space& target, std::size_t bytes, std::size_t limit, Inspect inspect) noexcept {
    if (!has_memory(memory)) {
        return XErrc::wrong_type;
    }
    if (is_held(target)) {
        return XErrc::busy;
    }
    if (const XErrc error = inspect(XBytes(memory.windows.first, bytes), limit); error != XErrc::ok) {
        return error;
    }
    memory.end = static_cast<std::uint32_t>(bytes);
    return hand_over(memory, target);
}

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
XBUFFER_NOINLINE void image_written(Space& space) noexcept {
    const Header& header = *object_at<Header>(space.windows.first);
    begin_with(space, header.used, header.dead);
    space.careful |= FOLLOWS;
    set_enter(space, UNTOUCHED);
}

// ---------------------------------------------------------------- transactions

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

}  // namespace xbuffer::image
