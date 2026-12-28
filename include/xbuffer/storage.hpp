// The memory of a buffer and what is done with a message as a whole: taking the first block, closing an edit(), laying the
// content out again, copying, sending. One copy of the code for all types.
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/debug.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/memory.hpp>
#include <xbuffer/scope.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/walk.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace xbuffer::image {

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
XBUFFER_INLINE bool has_numbers() noexcept { return (last_change & ((1u << NUMBERS_BITS) - 1)) != 0; }
XBUFFER_INLINE std::uint64_t next_change() noexcept {
    return last_change = (has_numbers() ? last_change : more_numbers()) + 1;
}

// ---------------------------------------------------------------- the memory of a buffer

inline constexpr std::uint32_t SMALL_ROOT = 256;            // so much is copied without a call
inline constexpr std::uint32_t FIRST_ROOM = 896;            // of a buffer whose size nobody has given
inline constexpr std::uint32_t MIN_ROOM_TO_REDUCE = 16384;  // a smaller buffer never gets a smaller block

// The content in pieces goes. All of the message was in use.
XBUFFER_INLINE void forget_pieces(Buffer& buffer) noexcept {
    drop_pieces(std::exchange(buffer.pieces, nullptr));
    buffer.used = buffer.room;
    buffer.zeroed = buffer.room;
}
// The message moves to a new block, and `used` and `free` stay as they are. What the buffer had before is released.
XBUFFER_INLINE void replace_memory(Buffer& buffer, std::byte* data, std::uint32_t room, std::uint32_t zeroed) noexcept {
    if (buffer.data != nullptr) {
        buffer.release(buffer.data);
    }
    if (buffer.pieces != nullptr) [[unlikely]] {
        drop_pieces(std::exchange(buffer.pieces, nullptr));
    }
    buffer.data = data;
    buffer.release = &release_message;
    buffer.room = room;
    buffer.zeroed = zeroed;
}
// Nothing is left, and the buffer is empty.
XBUFFER_NOINLINE void drop_memory(Buffer& buffer) noexcept {
    replace_memory(buffer, nullptr, 0, 0);
    buffer.used = 0;
    buffer.free = {};
    buffer.change = 0;
    buffer.grown = false;
    buffer.reserved = false;
    buffer.unclean = false;
}

XBUFFER_INLINE void set_used(Buffer& buffer, std::uint32_t used, const FreeBlocks& free) noexcept {
    if (used > buffer.zeroed) {
        buffer.zeroed = used;
    }
    buffer.used = used;
    buffer.free = free;
}
// A message of this size was written over the old one, which ends at buffer.used.
XBUFFER_INLINE void set_written(Buffer& buffer, std::uint32_t used, const FreeBlocks& free = {}) noexcept {
    if (used < buffer.used && buffer.clean) {
        std::memset(buffer.data + used, 0, buffer.used - used);
    }
    set_used(buffer, used, free);
}

inline Buffer::Buffer(const Table& type, std::size_t most) noexcept
    : limit(static_cast<std::uint32_t>(std::min<std::size_t>(most, MAX_USED))), clean(type.message->to_players), careful(clean || XBUFFER_POISON), table(&type) {}
XBUFFER_COLD void scope_follows(const Buffer& from, Buffer& to) noexcept {
    if (Scope* const scope = scope_of_buffer(from)) {
        scope->buffer = &to;
    }
}
XBUFFER_INLINE void take_content(Buffer& from, Buffer& to) noexcept {
    to.data = std::exchange(from.data, nullptr);
    to.release = from.release;
    to.pieces = std::exchange(from.pieces, nullptr);
    to.change = std::exchange(from.change, 0);
    to.room = std::exchange(from.room, 0u);
    to.zeroed = std::exchange(from.zeroed, 0u);
    to.used = std::exchange(from.used, 0u);
    to.free = std::exchange(from.free, FreeBlocks{});
    to.limit = from.limit;
    to.grown = std::exchange(from.grown, false);
    to.reserved = std::exchange(from.reserved, false);
    to.unclean = std::exchange(from.unclean, false);
    if (current_scope() != nullptr) [[unlikely]] {
        scope_follows(from, to);
        to.set_held(from.held);
        from.set_held(false);
    }
}
inline Buffer::Buffer(Buffer&& other) noexcept : clean(other.clean), careful(clean || XBUFFER_POISON), table(other.table) { take_content(other, *this); }
inline Buffer& Buffer::operator=(Buffer&& other) noexcept {
    if (this != &other) {
        if (is_open(*this)) [[unlikely]] {
            fail("a buffer is replaced inside its own edit()");
        }
        drop_memory(*this);
        take_content(other, *this);
    }
    return *this;
}
inline Buffer::~Buffer() {
    if (is_open(*this)) [[unlikely]] {
        fail("a buffer is destroyed inside its own edit()");
    }
    if (data != nullptr) {
        release(data);
    }
    if (pieces != nullptr) [[unlikely]] {
        drop_pieces(pieces);
    }
}

// The content becomes T{}. The first block is written with sizes that the compiler knows if the caller's table is a constant.
XBUFFER_INLINE bool take_first_block(Buffer& buffer, const Table& table, std::uint64_t bytes) noexcept {
    std::byte* const data = take_message(bytes);
    if (data == nullptr) [[unlikely]] {
        return false;
    }
    std::memcpy(data, table.empty, root_end(table));
    buffer.data = data;
    buffer.release = &release_message;
    buffer.room = static_cast<std::uint32_t>(bytes);
    buffer.zeroed = root_end(table);
    buffer.used = root_end(table);
    buffer.free = {};
    return true;
}
constexpr std::uint32_t first_room(const Table& table) noexcept { return std::max(FIRST_ROOM, root_end(table)); }

// ---------------------------------------------------------------- sizes

// The bytes that are in use. The compact form is never larger.
XBUFFER_INLINE std::uint64_t live_bytes(const Buffer& buffer) noexcept {
    std::uint64_t bytes = std::uint64_t{buffer.used} - buffer.free.bytes;
    if (buffer.pieces != nullptr) [[unlikely]] {
        bytes += buffer.room;
        for (Piece* piece = buffer.pieces->before; piece != nullptr; piece = piece->before) {
            bytes += piece->bytes;
        }
    }
    return bytes;
}
// Of the image, or if there is none a size that it cannot exceed.
XBUFFER_NOINLINE std::size_t size_bytes(const Buffer& buffer) noexcept {
    if (buffer.data == nullptr) {
        return root_end(*buffer.table);
    }
    if (buffer.pieces == nullptr) {
        return buffer.used;
    }
    std::uint64_t bytes = buffer.room;
    for (Piece* piece = buffer.pieces; piece != nullptr; piece = piece->before) {
        bytes += piece->bytes;
    }
    return static_cast<std::size_t>(bytes);
}
XBUFFER_NOINLINE std::size_t memory_bytes(const Buffer& buffer) noexcept {
    std::uint64_t bytes = buffer.room;
    for (Piece* piece = buffer.pieces; piece != nullptr; piece = piece->before) {
        bytes += piece->bytes;
    }
    return static_cast<std::size_t>(bytes);
}
XBUFFER_INLINE const std::byte* root_of(const Buffer& buffer) noexcept {
    return (buffer.data != nullptr ? buffer.data : bytes_at(buffer.table->empty)) + sizeof(Header);
}
// What pack() would write now. It works inside a scope too.
XBUFFER_NOINLINE std::size_t compact_size(const Buffer& buffer) noexcept {
    return static_cast<std::size_t>(root_end(*buffer.table) + compact_below(root_of(buffer), 1, *buffer.table));
}

// ---------------------------------------------------------------- laying the content out again

// The most that the growing form of so many live bytes can take: 1/8 of room, a Room and rounding for each block of 64 bytes
// or more.
constexpr std::uint64_t growing_bound(std::uint64_t live) noexcept { return round_up(live + live / 8 * 3 + 64); }
// Compact if room could take the message over 2 GiB.
constexpr Form form_that_fits(Form wanted, std::uint64_t live) noexcept {
    return growing_bound(live) <= MAX_USED ? wanted : Form::compact;
}

// The room of a buffer that has just grown to this size. The first time a sixteenth more, because many objects grow once. After
// that at least a quarter, because this one keeps growing, and up to a size that heaps hand out, {4, 5, 6, 7} * 2^n.
constexpr std::uint32_t room_after_growth(std::uint32_t used, bool grown_before) noexcept {
    std::uint64_t block = std::uint64_t{used} + used / (grown_before ? 4 : 16) + 64 + MESSAGE_EXTRA;
    if (grown_before) {
        const std::uint64_t unit = std::bit_floor(block) / 4;
        block = (block + unit - 1) / unit * unit;
    }
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(round_up(block) - MESSAGE_EXTRA, MAX_USED));
}

// The room that a buffer gets at least when its content was in pieces: it has grown for about as much before, and that was not
// enough. A larger block, or this happens again and again.
XBUFFER_INLINE std::uint32_t least_room(const Buffer& buffer, std::uint64_t live) noexcept {
    const std::uint32_t least = buffer.reserved ? buffer.room : 0;
    if (buffer.pieces == nullptr || !buffer.grown || live <= buffer.room / 2) {
        return least;
    }
    return std::max(least, static_cast<std::uint32_t>(std::min<std::uint64_t>(round_up(buffer.room / 4 * 5ull), MAX_USED)));
}

XBUFFER_INLINE std::uint32_t pack_content(const std::byte* root, std::byte* out, const Buffer& buffer, Form form) noexcept {
    return form == Form::growing ? pack_message<Form::growing>(root, out, *buffer.table, buffer.clean)
                                 : pack_message<Form::compact>(root, out, *buffer.table, buffer.clean);
}

// Packs the content into a new block of its own. False: there is no memory, and nothing has changed.
XBUFFER_NOINLINE bool move_content(Buffer& buffer, Form form, std::uint32_t least = 0) noexcept {
    const std::uint64_t live = live_bytes(buffer);
    least = std::max(least, least_room(buffer, live));
    form = form_that_fits(form, live);
    const std::uint64_t bound = std::max<std::uint64_t>(form == Form::growing ? growing_bound(live) : live, least);
    std::byte* data = take_message(bound);
    if (data == nullptr) [[unlikely]] {
        return false;
    }
    const std::uint32_t used = pack_content(root_of(buffer), data, buffer, form);
    std::uint64_t room = std::max(room_after_growth(used, buffer.grown), least);
    if (room >= bound || !shorten_message(data, room)) {
        room = bound;
    }
    replace_memory(buffer, data, static_cast<std::uint32_t>(room), used);
    buffer.used = used;
    buffer.free = {};
    buffer.grown = true;
    return true;
}

// Lays the content of a message out again where it is, or in a smaller block if it is much too large and `reduce` allows it.
// Without memory for that it stays as it is, and the result is false.
XBUFFER_NOINLINE bool tidy(Buffer& buffer, Form form, bool reduce) noexcept {
    const std::uint64_t live = live_bytes(buffer);
    const std::uint64_t bound = form == Form::growing ? growing_bound(live) : live;
    const bool too_large = reduce && buffer.room >= MIN_ROOM_TO_REDUCE && !buffer.reserved && bound <= buffer.room / 4;
    if (buffer.pieces != nullptr || bound > std::min(buffer.room, MAX_SPARE) || too_large) {
        return move_content(buffer, form);
    }
    Piece* piece = take_spare(bound);
    if (piece == nullptr) {
        piece = take_piece(std::max<std::uint64_t>(bound, FIRST_ROOM));
        if (piece == nullptr) [[unlikely]] {
            return false;
        }
    }
    std::byte* const out = piece->memory();
    const std::uint32_t used = pack_content(root_of(buffer), out, buffer, form);
    std::memcpy(buffer.data, out, used);
    set_written(buffer, used);
    drop_piece(piece);
    return true;
}

// ---------------------------------------------------------------- the end of a scope

// GCC warns if the program's function never returns, for then the scope is never closed.
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 12
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdangling-pointer"
#endif
XBUFFER_INLINE void open_scope(Scope& scope, Buffer& buffer) noexcept {
    scope.outer = current_scope();
    scope.buffer = &buffer;
    scope.start = buffer.pieces == nullptr ? buffer.data : buffer.pieces->memory();
    scope.near = buffer.data;
    scope.reach = buffer.room;
    scope.used = buffer.used;
    scope.free_changes = 0;
    scope.known = 0;
    scope.large = 0;
    scope.emptied = nullptr;
    current_scope() = &scope;
}
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 12
#pragma GCC diagnostic pop
#endif

#if XBUFFER_DEBUG
// A coroutine that goes on in another thread, or longjmp() out of an edit(), leaves the list of open scopes in disorder.
XBUFFER_NOINLINE void require_last(const Scope& scope) noexcept {
    if (current_scope() != &scope) {
        fail("an edit() ends in another order than it began: its function was left with longjmp(), or a coroutine went on elsewhere");
    }
}
#endif
// What refers to the content from before the end of the scope, refers to nothing now. So that AddressSanitizer sees it, the
// message moves to other memory.
XBUFFER_NOINLINE void leave_memory([[maybe_unused]] Buffer& buffer) noexcept {
#if XBUFFER_POISON
    if (buffer.data != nullptr && buffer.pieces == nullptr) {
        if (std::byte* const data = take_message(buffer.room)) {
            std::memcpy(data, buffer.data, buffer.zeroed);
            replace_memory(buffer, data, buffer.room, buffer.zeroed);
        }
    }
#endif
}

// So much is not in use that it pays to lay the content out again before it is sent.
constexpr bool is_untidy(std::uint32_t used, std::uint32_t dead) noexcept {
    return dead > used / 4 || (dead >= 1024 && dead >= used / 8);
}
// The same for a message that may not be sent before the next change, which can use the free blocks again.
constexpr bool is_mostly_free(std::uint32_t used, std::uint32_t dead) noexcept { return dead > used / 4 * 3; }

// ---------------------------------------------------------------- joining the pieces

// The message or one of its pieces, and how far it moves.
struct Part {
    const std::byte* start;
    std::uint64_t bytes;
    std::uint64_t moved;
};
XBUFFER_NOINLINE Part part_of(const Buffer& buffer, const std::byte* to, const std::byte* block) noexcept {
    for (Piece* piece = buffer.pieces; piece != nullptr; piece = piece->before) {
        if (is_within(block, piece->memory(), piece->bytes)) {
            return {piece->memory(), piece->bytes, address_of(to) + piece->place - address_of(piece->memory())};
        }
    }
    return {buffer.data, buffer.room, address_of(to) - address_of(buffer.data)};
}

// The elements and all that is below them have been copied with their parts. Changes the heads whose block is in another part.
XBUFFER_NOINLINE void join_below(const Buffer& buffer, const std::byte* to, const Part& part, const std::byte* from,
                                 std::uint32_t count, const Table& table) noexcept {
    const Slot* const slots_end = table.slots + table.slot_count;
    for (; count != 0; --count, from += table.size) {
        for (const Slot* slot = table.slots; slot != slots_end; ++slot) {
            const Head& head = *object_at<Head>(from + slot->offset);
            const std::uint64_t word = head.word();
            const std::byte* const data = place_at(address_of(&head) + static_cast<std::uintptr_t>(word & ~std::uint64_t{3}));
            const bool elsewhere = !is_within(data, part.start, static_cast<std::size_t>(part.bytes));
            if ((word & 1 & std::uint64_t{elsewhere}) != 0) [[unlikely]] {
                const Part other = part_of(buffer, to, data);
                Head::store_word(place_at(address_of(&head) + static_cast<std::uintptr_t>(part.moved)),
                                 Head::from_sum(word + other.moved - part.moved));
                if (!slot->plain) {
                    join_below(buffer, to, other, data, head.size, *slot->element);
                }
            } else if (!slot->plain) {
                join_below(buffer, to, part, data, head.size, *slot->element);
            }
        }
    }
}

// Puts the message and its pieces into one new block, one behind the other. That is much less work than to pack the content.
// False: so much is free that packing is better, or there is no memory. Then nothing has changed.
XBUFFER_NOINLINE bool join_pieces(Scope& scope) noexcept {
    Buffer& buffer = *scope.buffer;
    const std::uint64_t live = live_bytes(buffer);
    const std::uint64_t used = live + buffer.free.bytes;
    if (used > MAX_USED || is_untidy(static_cast<std::uint32_t>(used), buffer.free.bytes)) {
        return false;
    }
    const std::uint32_t room =
        std::max(room_after_growth(static_cast<std::uint32_t>(used), buffer.grown), least_room(buffer, live));
    std::byte* const to = take_message(room);
    if (to == nullptr) [[unlikely]] {
        return false;
    }
    std::uint64_t end = used;
    for (Piece* piece = buffer.pieces; piece != nullptr; piece = piece->before) {
        const std::uint32_t bytes = piece == buffer.pieces ? buffer.used : piece->bytes;
        end -= bytes;
        piece->place = static_cast<std::uint32_t>(end);
        std::memcpy(to + end, piece->memory(), bytes);
    }
    std::memcpy(to, buffer.data, buffer.room);
    join_below(buffer, to, part_of(buffer, to, buffer.data), root_of(buffer), 1, *buffer.table);

    Buffer joined(*buffer.table, buffer.limit);
    joined.data = to;
    joined.release = &release_message;
    joined.room = room;
    joined.used = static_cast<std::uint32_t>(used);
    joined.free.bytes = buffer.free.bytes;
    Scope blocks;
    blocks.buffer = &joined;
    blocks.free_changes = 0;
    blocks.known = 0;
    take_all_free(scope, true, [&](std::byte* block, std::uint32_t bytes) {
        std::byte* const moved = place_at(address_of(block) + static_cast<std::uintptr_t>(part_of(buffer, to, block).moved));
        fill_zero(moved, moved + std::min<std::uint32_t>(bytes, sizeof(LargeBlock)));
        if (bytes <= MAX_CHAINED) {
            add_free(blocks, moved, bytes);
        }
    });
    write_state(blocks);
    replace_memory(buffer, std::exchange(joined.data, nullptr), room, joined.used);
    buffer.used = joined.used;
    buffer.free = joined.free;
    buffer.grown = true;
    return true;
}

// Only the content counts, not the room that the library has added.
XBUFFER_NOINLINE XErrc compare_with_limit(Buffer& buffer) noexcept {
    if (buffer.pieces == nullptr && buffer.used <= buffer.limit) [[likely]] {
        return XErrc::ok;
    }
    if (compact_size(buffer) > buffer.limit) {
        return XErrc::over_limit;
    }
    if (buffer.pieces == nullptr) {
        static_cast<void>(tidy(buffer, Form::compact, false));
    }
    return XErrc::ok;
}
// The content is in pieces, or much of the message is not in use, or it is over the limit.
XBUFFER_NOINLINE XErrc settle(Scope& scope) noexcept {
    Buffer& buffer = *scope.buffer;
    const auto forget = [](std::byte*, std::uint32_t) {};   // they still count as free, but nobody can use them again
    if (buffer.pieces == nullptr) {
        take_all_free(scope, false, forget);
        write_state(scope);
        if (is_mostly_free(buffer.used, buffer.free.bytes)) {
            static_cast<void>(tidy(buffer, Form::growing, false));   // without memory a later edit() does it
        }
    } else if (!join_pieces(scope) && !move_content(buffer, Form::growing)) {
        take_all_free(scope, true, forget);   // the content stays in pieces
    }
    return compare_with_limit(buffer);
}
XBUFFER_NOINLINE XErrc finish_scope(Scope& scope) noexcept {
    const Buffer& buffer = *scope.buffer;
    if (buffer.pieces != nullptr || scope.large != 0 || buffer.used > buffer.limit ||
        is_mostly_free(buffer.used, buffer.free.bytes)) [[unlikely]] {
        return settle(scope);
    }
    write_state(scope);
    return XErrc::ok;
}
// Most scopes only change values, and then there is nothing to do. Not even the header has to be read.
XBUFFER_INLINE XErrc close_plainly(Scope& scope) noexcept {
    current_scope() = scope.outer;
    const Buffer& buffer = *scope.buffer;
    if (buffer.used == scope.used && scope.free_changes == 0 && buffer.pieces == nullptr && buffer.used <= buffer.limit) {
        return XErrc::ok;
    }
    return finish_scope(scope);
}
#if XBUFFER_DEBUG
XBUFFER_NOINLINE XErrc close_scope(Scope& scope) noexcept {
    require_last(scope);
    use_poisoned_again(scope);
    const XErrc result = close_plainly(scope);
    Buffer& buffer = *scope.buffer;
    const Header& header = buffer.header();
    if (buffer.pieces == nullptr &&
        (header.used != buffer.used || header.dead != buffer.free.bytes || header.free != buffer.free.first)) {
        fail("internal error: the header was not written");
    }
    leave_memory(buffer);
    return result;
}
#else
XBUFFER_INLINE XErrc close_scope(Scope& scope) noexcept { return close_plainly(scope); }
#endif

// ---------------------------------------------------------------- changing a buffer as a whole

XBUFFER_INLINE void write_empty(Buffer& buffer, const Table& table) noexcept {
    std::memcpy(buffer.data, table.empty, root_end(table));
    set_written(buffer, root_end(table));
    buffer.change = next_change();
}
XBUFFER_NOINLINE XErrc clear(Buffer& buffer) noexcept {
    if (is_busy(buffer)) {
        return XErrc::busy;
    }
    if (buffer.data == nullptr) {
        return XErrc::ok;
    }
    if (buffer.pieces != nullptr) {
        forget_pieces(buffer);
    }
    write_empty(buffer, *buffer.table);
    return XErrc::ok;
}
// The same if the compiler knows the type. For the small object of a message that is sent again and again, a call would cost
// more than what it does.
template <const Table& TABLE>
XBUFFER_INLINE XErrc clear_to(Buffer& buffer) noexcept {
    if (XBUFFER_DEBUG != 0 || root_end(TABLE) > SMALL_ROOT || current_scope() != nullptr || buffer.data == nullptr ||
        buffer.pieces != nullptr) [[unlikely]] {
        return clear(buffer);
    }
    write_empty(buffer, TABLE);
    return XErrc::ok;
}

XBUFFER_NOINLINE XErrc reserve(Buffer& buffer, std::size_t bytes) noexcept {
    if (is_busy(buffer)) {
        return XErrc::busy;
    }
    if (bytes > buffer.limit) {
        return XErrc::over_limit;
    }
    const std::uint32_t room = std::max(static_cast<std::uint32_t>(round_up(bytes)), root_end(*buffer.table));
    if (buffer.data == nullptr) {
        if (!take_first_block(buffer, *buffer.table, room)) {
            return XErrc::no_memory;
        }
        buffer.change = next_change();
    } else if (buffer.pieces != nullptr) {
        if (!move_content(buffer, Form::growing, room)) {
            return XErrc::no_memory;
        }
        buffer.change = next_change();
    } else if (room > buffer.room) {
        std::byte* const data = take_message(room);
        if (data == nullptr) {
            return XErrc::no_memory;
        }
        std::memcpy(data, buffer.data, buffer.used);
        replace_memory(buffer, data, room, buffer.used);
    }
    buffer.reserved = true;
    return XErrc::ok;
}

// Memory for a message of this size that replaces the content. If the result is true the old content is gone, and all that is
// left of it is buffer.used: how far it went.
XBUFFER_INLINE bool provide(Buffer& buffer, std::uint64_t bytes) noexcept {
    if (bytes <= buffer.room) [[likely]] {
        if (buffer.pieces != nullptr) [[unlikely]] {
            forget_pieces(buffer);
        }
        return true;
    }
    const std::uint32_t room = static_cast<std::uint32_t>(std::min<std::uint64_t>(round_up(bytes + bytes / 8 + 64), MAX_USED));
    std::byte* const data = take_message(room);
    if (data == nullptr) [[unlikely]] {
        return false;
    }
    replace_memory(buffer, data, room, 0);
    buffer.used = 0;
    return true;
}

// Packs content that lies somewhere else, with COPY_SLACK bytes behind it, into the buffer.
XBUFFER_NOINLINE XErrc take_packed(Buffer& buffer, const std::byte* root, std::uint64_t live) noexcept {
    const Form form = form_that_fits(Form::growing, live);
    if (!provide(buffer, form == Form::growing ? growing_bound(live) : live)) {
        return XErrc::no_memory;
    }
    const std::uint32_t used = pack_content(root, buffer.data, buffer, form);
    if (buffer.clean) {   // the copy writes so much behind the end, and a block that comes there next has to be 0
        std::memset(buffer.data + used, 0, COPY_SLACK);
    }
    set_written(buffer, used);
    buffer.change = next_change();
    return XErrc::ok;
}

// Written only if it changes: copying the message right after such a small write would have to wait for it.
XBUFFER_INLINE void set_flags(Buffer& buffer, bool clean) noexcept {
    const std::uint8_t flags = clean ? CLEAN : std::uint8_t{0};
    if (buffer.header().flags != flags) {
        buffer.header().flags = flags;
    }
}

XBUFFER_NOINLINE void copy_and_set_flags(std::byte* to, XBytes message, std::uint8_t flags) noexcept {
    std::memcpy(to, message.data(), message.size());
    object_at<Header>(to)->flags = flags;
}
// The message replaces the content, of which nothing is left behind it that has to become 0. The bytes are copied last: so
// nothing has to be kept in registers meanwhile. `same`: the message is known to have these flags.
XBUFFER_INLINE void write_message(Buffer& buffer, XBytes message, std::uint8_t flags, std::uint64_t change,
                                  bool same = false) noexcept {
    set_used(buffer, static_cast<std::uint32_t>(message.size()), free_blocks_at(message.data()));
    buffer.change = change;
    if (!same && flags_at(message.data()) != flags) {
        return copy_and_set_flags(buffer.data, message, flags);
    }
    std::memcpy(buffer.data, message.data(), message.size());
}
// The checks are done.
XBUFFER_NOINLINE XErrc replace_with_message(Buffer& buffer, XBytes message) noexcept {
    if (buffer.clean && (flags_at(message.data()) & CLEAN) == 0) [[unlikely]] {
        // From a program without the mark: it can have removed content between the blocks.
        Piece* const piece = take_piece(message.size());
        if (piece == nullptr) {
            return XErrc::no_memory;
        }
        std::memcpy(piece->memory(), message.data(), message.size());
        const Header& header = *object_at<Header>(piece->memory());
        const XErrc result = take_packed(buffer, piece->memory() + sizeof(Header), std::uint64_t{header.used} - header.dead);
        drop_piece(piece);
        return result;
    }
    if (!provide(buffer, message.size())) {
        return XErrc::no_memory;
    }
    if (message.size() < buffer.used && buffer.clean) {
        std::memset(buffer.data + message.size(), 0, buffer.used - message.size());
    }
    write_message(buffer, message, buffer.clean ? CLEAN : std::uint8_t{0}, next_change());
    return XErrc::ok;
}

XBUFFER_NOINLINE XErrc copy(Buffer& target, const Buffer& source) noexcept {
    if (is_busy(target) || is_open(source)) {
        return XErrc::busy;
    }
    if (&target == &source) {
        return XErrc::ok;
    }
    if (source.data == nullptr) {
        drop_memory(target);
        return XErrc::ok;
    }
    if (source.pieces != nullptr) {
        return take_packed(target, root_of(source), live_bytes(source));
    }
    if (!provide(target, source.used)) {
        return XErrc::no_memory;
    }
    std::memcpy(target.data, source.data, source.used);
    set_written(target, source.used, source.free);
    target.unclean = source.unclean;
    target.change = source.change;
    return XErrc::ok;
}

// ---------------------------------------------------------------- sending

// Can the message be sent as it lies there?
XBUFFER_INLINE bool is_laid_out(const Buffer& buffer) noexcept {
    return buffer.pieces == nullptr && !buffer.unclean && !is_untidy(buffer.used, buffer.free.bytes);
}
// Joins the content if it is in pieces, and leaves out the free blocks if there are many. Only this step can fail without a
// consequence.
XBUFFER_NOINLINE XErrc lay_out(Buffer& buffer) noexcept {
    if (is_open(buffer)) {
        return XErrc::busy;
    }
    if (buffer.data != nullptr && !is_laid_out(buffer)) {
        if (tidy(buffer, Form::growing, true)) {
            buffer.unclean = false;
            buffer.change = next_change();
        } else if (buffer.pieces != nullptr || buffer.unclean) {
            return XErrc::no_memory;
        }
    }
    return XErrc::ok;
}
XBUFFER_NOINLINE XWire lay_out_and_borrow(Buffer& buffer) noexcept {
    if (const XErrc error = lay_out(buffer); error != XErrc::ok) {
        return XWire(error);
    }
    if (buffer.data == nullptr) {
        return XWire(XBytes(bytes_at(buffer.table->empty), root_end(*buffer.table)));
    }
    return XWire(XBytes(buffer.data, buffer.used));
}
XBUFFER_INLINE XWire borrow(Buffer& buffer) noexcept {
    if (current_scope() == nullptr && buffer.data != nullptr && is_laid_out(buffer)) [[likely]] {
        return XWire(XBytes(buffer.data, buffer.used));
    }
    return lay_out_and_borrow(buffer);
}

// Room for pack() in the state the buffer is in, with the bytes behind the end that it may touch.
XBUFFER_INLINE std::size_t pack_bound(const Buffer& buffer) noexcept {
    const std::uint64_t live = buffer.data != nullptr ? live_bytes(buffer) : root_end(*buffer.table);
    return static_cast<std::size_t>(live + COPY_SLACK);
}
XBUFFER_INLINE void hint_at_padding([[maybe_unused]] const Buffer& buffer) noexcept {
    if constexpr (XBUFFER_DEBUG != 0) {
        static constinit std::atomic<bool> said{false};
        if (!said.load(std::memory_order_relaxed) && has_padding(*buffer.table->message->type)) {
            hint(said, "pack() copies the bytes between the fields of a record as they are, and this type has some; "
                       "XBUFFER_CLIENT_MESSAGE refuses such types");
        }
    }
}
// Along the table, also into less room than pack_bound(). With enough room pack.hpp is faster.
XBUFFER_NOINLINE XWire pack_into(const Buffer& buffer, std::byte* out, std::size_t bytes) noexcept {
    if (is_open(buffer)) {
        return XWire(XErrc::busy);
    }
    hint_at_padding(buffer);
    if (bytes >= pack_bound(buffer)) {
        return XWire(XBytes(out, pack_message<Form::compact>(root_of(buffer), out, *buffer.table, true)));
    }
    const std::uint64_t needed = compact_size(buffer);
    if (needed > bytes) {
        return XWire(XErrc::no_space, static_cast<std::size_t>(needed));
    }
    return XWire(XBytes(out, pack_message<Form::compact, Copies::tight>(root_of(buffer), out, *buffer.table, true, out + bytes)));
}

}  // namespace xbuffer::image
