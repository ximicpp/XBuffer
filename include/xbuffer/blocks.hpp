// The memory of a message where it is not a matter of a few instructions: its pieces, the chains of dead blocks, who watches it,
// and coming in for the first time.
#pragma once

#include <xbuffer/config.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/memory.hpp>
#include <xbuffer/space.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace xbuffer::image {

XBUFFER_COLD void fail_too_large() noexcept { fail("a message has at most 2 GiB - 8 bytes"); }

// ---------------------------------------------------------------- pieces

// All but the first piece. Its bytes follow this.
struct alignas(BLOCK_ALIGN) Piece {
    Piece* before;
    Own from;         // the offset at which it begins
    Own first_room;   // bytes of the first piece, which has nothing like this

    std::byte* memory() const noexcept { return bytes_at(const_cast<Piece*>(this) + 1); }
};

// The memory of a message starts on a cache line, with a Room in front of it, and has COPY_SLACK bytes behind it. Copying a short
// message to a place that is not on a line takes a quarter longer, and twice as long if a page ends inside it.
inline constexpr std::uint32_t MESSAGE_ALIGN = 64;
inline constexpr std::uint32_t MESSAGE_EXTRA = MESSAGE_ALIGN + sizeof(Room) + COPY_SLACK;
XBUFFER_INLINE std::byte* message_in(void* memory) noexcept {
    std::byte* const place = bytes_at(memory) + sizeof(Room);
    return place + ((std::uintptr_t{0} - address_of(place)) & (MESSAGE_ALIGN - 1));
}

// The first offset at which a block can lie.
XBUFFER_INLINE std::uint32_t start_of_blocks(const Space& space) noexcept { return root_end(*space.table); }

XBUFFER_INLINE Units units_of(Offset bytes) noexcept { return static_cast<Units>(static_cast<std::uint32_t>(bytes) / BLOCK_ALIGN); }
// While somebody watches, every view and every push has to go its slow way.
XBUFFER_INLINE void show_windows(Space& space) noexcept {
    const bool plain = space.watchers == nullptr;
    space.stamp = plain ? space.current : Stamp{0};
    space.windows.room_first = plain && space.room != 0 ? units_of(space.windows.first_bytes) : Units{0};
    space.room_last = plain ? units_of(space.windows.last_bytes) : Units{0};
    if (space.ledger != nullptr) [[unlikely]] {
        space.ledger->calls->moves(*space.ledger, space);
    }
}
XBUFFER_INLINE void give_back(Space& space, void* memory, std::size_t bytes) noexcept {
    if (space.ledger != nullptr) [[unlikely]] {
        return space.ledger->calls->keeps(*space.ledger, *space.memory, memory, bytes);
    }
    space.memory->give_back(memory);
}
// `owned` is the only piece, with this room for a message, of which there are `end` bytes. All before has been given back.
XBUFFER_INLINE void use_memory(Space& space, void* owned, std::uint32_t room, std::uint32_t end) noexcept {
    space.owned = owned;
    space.windows.first = message_in(owned);
    ::new (space.windows.first - sizeof(Room)) Room{};
    space.windows.first_bytes = Offset{room};
    space.room = room;
    space.end = end;
    space.lowest = start_of_blocks(space);
    show_windows(space);
}

// The message is one piece again, and what was in the others is lost.
XBUFFER_NOINLINE void give_back_pieces(Space& space) noexcept {
    std::uint32_t room = space.room;
    while (Piece* const piece = space.pieces) {
        const std::size_t bytes = sizeof(Piece) + std::size_t{room - piece->from} + COPY_SLACK;
        room = piece->from;
        space.pieces = piece->before;
        if (space.pieces == nullptr) {
            room = piece->first_room;
        }
        open(piece, bytes);
        give_back(space, piece, bytes);
    }
    space.windows.last = nullptr;
    space.windows.last_from = space.windows.last_bytes = Offset{0};
    space.windows.first_bytes = Offset{room};
    space.room = room;
    space.lowest = start_of_blocks(space);
    show_windows(space);
}

// The offsets go on in this piece.
XBUFFER_INLINE void use_piece(Space& space, Piece* piece, std::uint32_t room) noexcept {
    space.pieces = piece;
    space.windows.last = piece->memory();
    space.windows.last_from = static_cast<Offset>(std::uint32_t{piece->from});
    space.windows.last_bytes = Offset{room};
    space.room = piece->from + room;
    show_windows(space);
}
enum class Need : bool { must, wish };
// Room for a block of this many bytes at the end. The first piece ends where the message ends now. False only for a wish, and
// then nothing has changed.
XBUFFER_NOINLINE bool add_piece(Space& space, std::uint64_t bytes, Need need) {
    const std::uint32_t from = space.end;
    if (bytes > MAX_USED - from) [[unlikely]] {
        if (need == Need::wish) {
            return false;
        }
        fail_too_large();
    }
    constexpr std::size_t EXTRA = sizeof(Piece) + COPY_SLACK;
    // What lies between the first and the last piece takes longer to reach. So a small message gets one that is large for it.
    const std::uint64_t much = from + bytes < 16384 ? 4 * std::uint64_t{from} + 2 * bytes : 2 * std::uint64_t{from};
    const std::uint64_t wish = std::min<std::uint64_t>(std::max<std::uint64_t>(much, bytes + 1024), MAX_USED - from);
    std::size_t taken = static_cast<std::size_t>(wish) + EXTRA;
    void* memory;
    if (need == Need::must) {
        memory = insist_on_memory(*space.memory, static_cast<std::size_t>(bytes) + EXTRA, taken, taken);
    } else {
        memory = space.memory->take(taken);
        if (memory == nullptr) {
            return false;
        }
    }
    const std::uint32_t room = static_cast<std::uint32_t>(std::min<std::size_t>(taken - EXTRA, MAX_USED - from));
    const std::uint32_t first_room = space.pieces == nullptr ? space.room : space.pieces->first_room;
    if (space.pieces == nullptr) {
        space.windows.first_bytes = Offset{from};
    }
    space.lowest = from;
    use_piece(space, ::new (memory) Piece{space.pieces, from, first_room}, room);
    close(space.windows.last, room);
    return true;
}
// So that blocks of this many bytes together can be taken without asking for memory.
XBUFFER_INLINE bool make_room(Space& space, std::uint64_t bytes, Need need) {
    return bytes <= space.room - space.end || add_piece(space, bytes, need);
}

// The last block is alone in the last piece and grows to this many bytes. The heap keeps its pages, so nothing is copied. False:
// it cannot. Not where a debug build or a watcher needs the old bytes.
inline constexpr std::uint32_t MIN_BYTES_TO_REMAP = 64u << 10;
XBUFFER_NOINLINE bool lengthen_piece(Space& space, std::uint32_t bytes) noexcept {
    Piece* const piece = space.pieces;
    const std::uint32_t from = piece->from;
    if (!is_usual(space) || bytes > MAX_USED - from) {
        return false;
    }
    const std::uint32_t room = std::min(static_cast<std::uint32_t>(round_up(bytes + bytes / 2)), MAX_USED - from);
    void* const memory = space.memory->grow(piece, sizeof(Piece) + std::size_t{room} + COPY_SLACK);
    if (memory == nullptr) {
        return false;
    }
    use_piece(space, static_cast<Piece*>(memory), room);
    return true;
}

XBUFFER_NOINLINE std::byte* place_between(const Windows& windows, std::uint32_t offset) noexcept {
    if (windows.last != nullptr) {   // then these are the windows of a buffer, and not of an XView
        const Space& space = reinterpret_cast<const Space&>(windows);
        for (const Piece* piece = space.pieces->before; piece != nullptr && offset < static_cast<std::uint32_t>(windows.last_from);
             piece = piece->before) {
            if (offset >= piece->from) {
                return piece->memory() + (offset - piece->from) / BLOCK_ALIGN * BLOCK_ALIGN;
            }
        }
    }
    fail("a field of another message, or of a record that was moved out of its message by hand");
}

// ---------------------------------------------------------------- the first and the only memory

// How much room a message of this size gets: small changes then stay in the first piece.
constexpr std::uint32_t FIRST_ROOM = 896;   // of a buffer whose size nobody has given
constexpr std::uint32_t with_room(std::uint64_t used) noexcept {
    // Heaps such as jemalloc have four sizes between 2^n and 2^(n + 1). A little less room is better than most of the next size.
    const std::uint64_t all = MESSAGE_EXTRA + round_up(used + std::max<std::uint64_t>(256, used / 8));
    const std::uint64_t less = all / (std::bit_floor(all) / 4) * (std::bit_floor(all) / 4);
    return static_cast<std::uint32_t>(std::min<std::uint64_t>((less >= MESSAGE_EXTRA + used + used / 16 ? less : all) - MESSAGE_EXTRA, MAX_USED));
}
XBUFFER_INLINE void* memory_for(const Space& space, std::uint32_t room) noexcept {
    return space.memory->take(std::size_t{room} + MESSAGE_EXTRA);
}
// The memory of a message that is somewhere else now, or not needed. The pieces are gone already.
XBUFFER_INLINE void give_back_memory(Space& space) noexcept {
    if (space.owned != nullptr) {
        const std::size_t bytes = std::size_t{space.room} + MESSAGE_EXTRA;
        open(space.owned, bytes);
        give_back(space, std::exchange(space.owned, nullptr), bytes);
    }
}

// An empty buffer gets memory with T{} in it.
XBUFFER_INLINE void begin_content(Space& space, void* owned, std::uint32_t room) noexcept {
    const std::uint32_t end = start_of_blocks(space);
    use_memory(space, owned, room, end);
    std::memcpy(space.windows.first, space.table->empty, end);
    set_enter(space, FREE_TO_CHANGE);
}
constexpr std::uint32_t first_room(const Table& table) noexcept { return std::max(FIRST_ROOM, root_end(table)); }

XBUFFER_NOINLINE void enter_slowly(Space& space) {
    const Enter reason = enter_of(space);
    expect_drops(space);
    if (reason == EMPTY_BUFFER) {
        const std::uint32_t room = first_room(*space.table);
        std::size_t taken;
        void* const owned = insist_on_memory(*space.memory, room + MESSAGE_EXTRA, room + MESSAGE_EXTRA, taken);
        begin_content(space, owned, static_cast<std::uint32_t>(taken - MESSAGE_EXTRA));
        return;
    }
    if (reason == GONE) {
        fail("a buffer is used after its owner has given it back");
    }
    if (reason == HELD) {
        std::uint32_t end = space.end;
        for (const Piece* piece = space.pieces; piece != nullptr; piece = piece->before) {
            will_write(space, piece->memory(), end - piece->from);
            end = piece->from;
        }
        will_write(space, space.windows.first, end);
    }
    set_enter(space, FREE_TO_CHANGE);
}

// All pieces behind each other in one memory with this room, or a little more if not `exact`. No handle changes. False: there is
// none. That of the last piece will do, which is faster, but not the reserve: the heap takes back what is too much.
XBUFFER_NOINLINE bool join(Space& space, std::uint32_t room, bool exact = false) noexcept {
    const std::uint32_t used = space.end;
    const std::uint32_t has = space.pieces == nullptr || space.pieces == space.memory->reserve ? 0 : space.room - space.pieces->from;
    void* const last = !XBUFFER_POISON && space.ledger == nullptr && has >= room + MESSAGE_EXTRA ? space.pieces : nullptr;
    void* owned = last != nullptr ? last : memory_for(space, room);
    if (owned == nullptr) {
        return false;
    }
    std::byte* const to = message_in(owned);
    std::uint32_t end = used;
    for (const Piece* piece = space.pieces; piece != nullptr; piece = piece->before) {
        open(piece->memory(), end - piece->from);
        std::memmove(to + piece->from, piece->memory(), end - piece->from);
        end = piece->from;
    }
    open(space.windows.first, end);
    if (last != nullptr) {
        space.pieces = static_cast<Piece*>(last)->before;   // it is overwritten now
    }
    std::memcpy(to, space.windows.first, end);
    give_back_pieces(space);
    give_back_memory(space);
    if (last != nullptr) {
        if (void* const less = exact || has / 3 * 2 > room ? space.memory->grow(owned, std::size_t{room} + MESSAGE_EXTRA) : nullptr) {
            std::memmove(message_in(less), bytes_at(less) + (to - bytes_at(owned)), less != owned ? used : 0);
            owned = less;
        } else {
            room = has - MESSAGE_EXTRA;
        }
    }
    use_memory(space, owned, room, used);
    return true;
}
// Whoever goes on with a reference that has ended finds other bytes there, if there is a ledger.
XBUFFER_INLINE void move_memory(Space& space) noexcept {
    if (space.ledger != nullptr && space.room != 0) [[unlikely]] {
        static_cast<void>(join(space, space.room));
    }
}
XBUFFER_INLINE void forget_blocks_of(Space& space) noexcept {
    if (space.ledger != nullptr) [[unlikely]] {
        space.ledger->calls->forgets(*space.ledger);
    }
}

// ---------------------------------------------------------------- blocks

inline constexpr std::uint32_t LAST_CHAIN = Space::CHAIN_COUNT - 1;   // it has everything from 4 MB on
constexpr std::uint32_t chain_of(std::uint32_t bytes) noexcept {
    const std::uint32_t power = 31 - static_cast<std::uint32_t>(std::countl_zero(bytes));
    return bytes <= MAX_SMALL_BLOCK ? bytes / BLOCK_ALIGN - 1 : std::min(32 + (power - 8) / 2, LAST_CHAIN);
}
static_assert(chain_of(MAX_SMALL_BLOCK) == 31 && chain_of(MAX_SMALL_BLOCK + 8) == 32 && chain_of(1024) == 33);
static_assert(chain_of((4u << 20) - 8) == LAST_CHAIN - 1 && chain_of(4u << 20) == LAST_CHAIN && chain_of(MAX_USED) == LAST_CHAIN);

XBUFFER_INLINE Dead dead_at(const Space& space, std::uint32_t offset) noexcept {
    std::byte* const block = at(space.windows, offset);
    open(block, sizeof(Dead));
    const Dead dead = load<Dead>(block);
    close(block, sizeof(Dead));
    return dead;
}
XBUFFER_INLINE void put_into_chain(Space& space, std::uint32_t offset, std::uint32_t bytes) noexcept {
    space.dead += bytes;
    const std::uint32_t chain = chain_of(bytes);
    const std::uint64_t chains = static_cast<std::uint64_t>(space.chains);
    std::byte* const block = at(space.windows, offset);
    store(block, Dead{(chains >> chain & 1) != 0 ? std::uint32_t{space.heads[chain]} : 0, bytes});
    close(block, bytes);
    space.heads[chain] = offset;
    space.chains = static_cast<Chains>(chains | std::uint64_t{1} << chain);
}
// One of the first few in the chain of this size, or else the first one of a chain in which all are larger. 0 if there is none.
// Something small takes a part of something larger only when the memory is full.
constexpr std::uint32_t MOST_DEAD_TO_LOOK_AT = 8;
XBUFFER_INLINE std::uint32_t take_dead(Space& space, std::uint32_t bytes) noexcept {
    const std::uint32_t own = chain_of(bytes);
    std::uint64_t chains = static_cast<std::uint64_t>(space.chains) >> own << own;
    if (chains == 0 || (bytes <= MAX_SMALL_BLOCK && (chains >> own & 1) == 0 && bytes <= space.room - space.end)) {
        return 0;
    }
    std::uint32_t before = 0;   // the block that leads to `found`, or 0 for the head of the chain
    std::uint32_t found = space.heads[std::countr_zero(chains)];
    Dead dead = dead_at(space, found);
    for (std::uint32_t looked = 1; dead.bytes < bytes; ++looked) {
        if (looked < MOST_DEAD_TO_LOOK_AT && dead.next != 0) {
            before = std::exchange(found, dead.next);
        } else if (chains &= chains - 1; chains != 0) {
            before = 0;
            found = space.heads[std::countr_zero(chains)];
        } else {
            return 0;
        }
        dead = dead_at(space, found);
    }
    if (before == 0) {
        take_from_chain(space, static_cast<std::uint32_t>(std::countr_zero(chains)), dead.bytes, dead.next);
    } else {
        std::byte* const link = at(space.windows, before);
        open(link, sizeof(Dead));
        store(link, dead.next);
        close(link, sizeof(Dead));
        space.dead -= dead.bytes;
    }
    std::byte* const block = at(space.windows, found);
    open(block, dead.bytes);
    store(block, std::uint64_t{0});   // in a message for players the rest is 0 already
    if (dead.bytes != bytes) {
        put_into_chain(space, found + bytes, dead.bytes - bytes);
    }
    return found;
}

XBUFFER_COLD void tell_takes(Space& space, std::uint32_t offset, std::uint32_t bytes) noexcept {
    for (Watcher* watcher = space.watchers; watcher != nullptr; watcher = watcher->before) {
        watcher->calls->takes(*watcher, space, offset, bytes);
    }
    if (space.ledger != nullptr) {
        space.ledger->calls->takes(*space.ledger, space, offset, bytes);
    }
}
// True: somebody keeps the block for a while.
XBUFFER_COLD bool tell_gives(Space& space, std::uint32_t offset, std::uint32_t bytes) noexcept {
    for (Watcher* watcher = space.watchers; watcher != nullptr; watcher = watcher->before) {
        if (watcher->calls->gives(*watcher, space, offset, bytes)) {
            return true;
        }
    }
    return space.ledger != nullptr && space.ledger->calls->gives(*space.ledger, space, offset, bytes);
}

XBUFFER_NOINLINE std::uint32_t take_slowly(Space& space, std::uint32_t bytes) {
    std::uint32_t found = take_dead(space, bytes);
    if (found == 0) {
        make_room(space, bytes, Need::must);
        found = space.end;
        std::byte* const block = at(space.windows, found);
        open(block, bytes);
        if (is_clean(space)) {
            std::memset(block, 0, bytes);
        }
        space.end = found + bytes;
    }
    if ((space.careful & IS_TOLD) != 0) {
        tell_takes(space, found, bytes);
    }
    return found;
}
void give_untold(Space& space, std::uint32_t offset, std::uint32_t bytes) noexcept;
XBUFFER_NOINLINE void give_slowly(Space& space, std::uint32_t offset, std::uint32_t bytes) noexcept {
    if ((space.careful & IS_TOLD) == 0 || !tell_gives(space, offset, bytes)) {
        give_untold(space, offset, bytes);
    }
}
// A block that whoever kept it for a while does not need any more.
XBUFFER_NOINLINE void give_untold(Space& space, std::uint32_t offset, std::uint32_t bytes) noexcept {
    if (offset + bytes == space.end && offset >= space.lowest) {
        close(at(space.windows, offset), bytes);
        space.end = offset;
        return;
    }
    if (is_clean(space)) {
        std::memset(at(space.windows, offset), 0, bytes);
    }
    if ((space.careful & IS_HELD) != 0) {
        space.dead += bytes;   // the chains are as they were, for the case that all this is undone
    } else {
        put_into_chain(space, offset, bytes);
    }
}
// The last block, which begins here, grows from `before` bytes to `bytes` where it is. False: it cannot.
XBUFFER_INLINE bool extend_block(Space& space, std::uint32_t offset, std::uint32_t before, std::uint32_t bytes) noexcept {
    if (offset + before != space.end || offset < space.lowest || space.ledger != nullptr) {   // a ledger finds who uses the old place
        return false;
    }
    if (bytes - before > space.room - space.end) {
        if (space.pieces == nullptr || offset != space.pieces->from || bytes < MIN_BYTES_TO_REMAP || !lengthen_piece(space, bytes)) {
            return false;
        }
    }
    space.end = offset + bytes;
    if (XBUFFER_POISON || space.careful != 0) [[unlikely]] {
        std::byte* const more = at(space.windows, offset) + before;
        open(more, bytes - before);
        if (is_clean(space)) {
            std::memset(more, 0, bytes - before);
        }
        if ((space.careful & IS_TOLD) != 0) {
            tell_takes(space, offset, bytes);
        }
    }
    return true;
}
// The end of a block goes back, and it has `after` bytes from now on.
XBUFFER_INLINE void shorten_block(Space& space, std::uint32_t offset, std::uint32_t before, std::uint32_t after) noexcept {
    if ((space.careful & IS_TOLD) != 0) [[unlikely]] {
        tell_takes(space, offset, after);
    }
    give(space, offset + after, before - after);
}

// ---------------------------------------------------------------- references, and who watches them

XBUFFER_INLINE void end_references_unwatched(Space& space) noexcept {   // if IS_TOLD is not set
    const std::uint32_t next = static_cast<std::uint32_t>(space.current) + 1;
    space.stamp = space.current = static_cast<Stamp>(next + (next == 0));
}
XBUFFER_INLINE void end_references(Space& space) noexcept {
    if (space.ledger != nullptr) [[unlikely]] {
        space.ledger->calls->settles(*space.ledger, space);
    }
    end_references_unwatched(space);
    if (space.watchers != nullptr) {
        space.stamp = Stamp{0};
    }
}

XBUFFER_NOINLINE void watch(Space& space, Watcher& watcher) noexcept {
    watcher.before = std::exchange(space.watchers, &watcher);
    space.careful |= IS_TOLD;
    show_windows(space);
}
XBUFFER_NOINLINE void stop_watching(Space& space, Watcher& watcher) noexcept {
    if (space.watchers != &watcher) {
        fail("the watchers of a buffer end in another order than they began");
    }
    space.watchers = watcher.before;
    if (space.watchers == nullptr && space.ledger == nullptr) {
        space.careful &= ~IS_TOLD;
    }
    show_windows(space);
}

}  // namespace xbuffer::image
