// The memory of a buffer and what is done with a message as a whole: taking the first block, closing an edit(), laying the
// content out again, copying, sending. One copy of the code for all types.
#pragma once

#include <xbuffer/content.hpp>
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
XBUFFER_INLINE std::uint64_t next_change() noexcept {
    std::uint64_t number = last_change;
    if ((number & ((1u << NUMBERS_BITS) - 1)) == 0) [[unlikely]] {
        number = more_numbers();
    }
    return last_change = number + 1;
}

// ---------------------------------------------------------------- the memory of a buffer

inline constexpr std::uint32_t FIRST_ROOM = 960;            // of a buffer whose size nobody has given
inline constexpr std::uint32_t MIN_ROOM_TO_REDUCE = 16384;  // a smaller buffer never gets a smaller block

// The message moves to a new block. What the buffer had before is released.
XBUFFER_INLINE void replace_memory(Buffer& buffer, std::byte* data, std::uint32_t room, std::uint32_t zeroed) noexcept {
    if (buffer.data != nullptr) {
        buffer.release(buffer.data);
    }
    if (buffer.pieces != nullptr) [[unlikely]] {
        drop_pieces(std::exchange(buffer.pieces, nullptr));
    }
    buffer.data = data;
    buffer.release = &release_to_heap;
    buffer.room = room;
    buffer.zeroed = zeroed;
}
// Nothing is left, and the buffer is empty.
XBUFFER_NOINLINE void drop_memory(Buffer& buffer) noexcept {
    replace_memory(buffer, nullptr, 0, 0);
    buffer.change = 0;
    buffer.grown = false;
    buffer.reserved = false;
}

// A message of this size is written over the old one, which ends at `before`.
XBUFFER_INLINE void set_written(Buffer& buffer, std::uint32_t before, std::uint32_t used) noexcept {
    if (used < before && buffer.table->message->to_players) {
        std::memset(buffer.data + used, 0, before - used);
    }
    buffer.zeroed = std::max(buffer.zeroed, used);
}

inline Buffer::Buffer(const Table& type, std::size_t most) noexcept
    : table(&type), limit(static_cast<std::uint32_t>(std::min<std::size_t>(most, MAX_USED))) {}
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
    to.limit = from.limit;
    to.grown = std::exchange(from.grown, false);
    to.reserved = std::exchange(from.reserved, false);
    if (current_scope != nullptr) [[unlikely]] {
        scope_follows(from, to);
    }
}
inline Buffer::Buffer(Buffer&& other) noexcept : table(other.table) { take_content(other, *this); }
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
    buffer.release = &release_to_heap;
    buffer.room = static_cast<std::uint32_t>(bytes);
    buffer.zeroed = root_end(table);
    return true;
}
constexpr std::uint32_t first_room(const Table& table) noexcept { return std::max(FIRST_ROOM, root_end(table)); }

// ---------------------------------------------------------------- sizes

// Without an open scope: the bytes that are in use. The compact form is never larger.
XBUFFER_INLINE std::uint64_t live_bytes(const Buffer& buffer) noexcept {
    if (buffer.pieces == nullptr) [[likely]] {
        return std::uint64_t{buffer.header().used} - buffer.header().dead;
    }
    std::uint64_t bytes = std::uint64_t{buffer.room} + buffer.pieces->used - buffer.pieces->dead;
    for (Piece* piece = buffer.pieces->before; piece != nullptr; piece = piece->before) {
        bytes += piece->bytes;
    }
    return bytes;
}
// Of the image, or if there is none a size that it cannot exceed.
XBUFFER_NOINLINE std::size_t size_bytes(const Buffer& buffer) noexcept {
    if (buffer.data == nullptr) {
        return root_end(*buffer.table);
    }
    if (buffer.pieces == nullptr && !is_open(buffer)) {
        return buffer.header().used;
    }
    std::uint64_t bytes = buffer.room;
    for (Piece* piece = buffer.pieces; piece != nullptr; piece = piece->before) {
        bytes += piece->bytes;
    }
    return static_cast<std::size_t>(bytes);
}
XBUFFER_NOINLINE std::size_t memory_bytes(const Buffer& buffer) noexcept {
    std::uint64_t bytes = buffer.data != nullptr ? std::uint64_t{buffer.room} + COPY_SLACK : 0;
    for (Piece* piece = buffer.pieces; piece != nullptr; piece = piece->before) {
        bytes += piece->bytes + sizeof(Piece) + COPY_SLACK;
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

// The room of a buffer that has just grown to this size: a quarter more, and then one of the sizes that heaps hand out,
// {4, 5, 6, 7} * 2^n. The first time the smaller one if some room is left, because many objects grow once. After that the
// larger one, because this one keeps growing and its block takes that much anyway.
constexpr std::uint32_t room_after_growth(std::uint32_t used, bool grown_before) noexcept {
    const std::uint64_t wanted = std::uint64_t{used} + used / 4 + 64 + COPY_SLACK;
    const std::uint64_t unit = std::bit_floor(wanted) / 4;
    std::uint64_t block = wanted / unit * unit;
    if (grown_before) {
        block = (wanted + unit - 1) / unit * unit;
    } else if (block < std::uint64_t{used} + used / 16 + 64 + COPY_SLACK) {
        block = wanted;
    }
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(round_up(block) - COPY_SLACK, MAX_USED));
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

// Packs the content into a new block of its own. False: there is no memory, and nothing has changed.
XBUFFER_NOINLINE bool move_content(Buffer& buffer, Form form, std::uint32_t least = 0) noexcept {
    const std::uint64_t live = live_bytes(buffer);
    least = std::max(least, least_room(buffer, live));
    const std::uint64_t bound = std::max<std::uint64_t>(form == Form::growing ? growing_bound(live) : live, least);
    std::byte* data = take_message(bound);
    if (data == nullptr) [[unlikely]] {
        return false;
    }
    const bool clean = buffer.table->message->to_players;
    const std::uint32_t used = form == Form::growing ? pack_message<Form::growing>(root_of(buffer), data, *buffer.table, clean)
                                                     : pack_message<Form::compact>(root_of(buffer), data, *buffer.table, clean);
    std::uint64_t room = std::max(room_after_growth(used, buffer.grown), least);
    if (room >= bound || !shorten_message(data, room)) {
        room = bound;
    }
    replace_memory(buffer, data, static_cast<std::uint32_t>(room), used);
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
    const bool clean = buffer.table->message->to_players;
    std::byte* const out = piece->memory();
    const std::uint32_t before = buffer.header().used;
    const std::uint32_t used = form == Form::growing ? pack_message<Form::growing>(root_of(buffer), out, *buffer.table, clean)
                                                     : pack_message<Form::compact>(root_of(buffer), out, *buffer.table, clean);
    std::memcpy(buffer.data, out, used);
    set_written(buffer, before, used);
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
    scope.message = buffer.data;
    scope.outer = current_scope;
    scope.buffer = &buffer;
    scope.room = buffer.room;
    scope.reach = 0;
    scope.near = buffer.data;
    current_scope = &scope;
}
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 12
#pragma GCC diagnostic pop
#endif

// So much is not in use that it pays to lay the content out again before it is sent.
constexpr bool is_untidy(std::uint32_t used, std::uint32_t dead) noexcept {
    return dead > used / 4 || (dead >= 256 && dead >= used / 8);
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
void join_below(const Buffer& buffer, const std::byte* to, const Part& part, const std::byte* from, std::uint32_t count,
                const Table& table) noexcept {
    const Slot* const slots_end = table.slots + table.slot_count;
    for (; count != 0; --count, from += table.size) {
        for (const Slot* slot = table.slots; slot != slots_end; ++slot) {
            const Head& head = *object_at<Head>(from + slot->offset);
            const std::uint64_t word = head.word();
            const std::byte* const data = place_at(address_of(&head) + (word & ~std::uint64_t{3}));
            const bool elsewhere = !is_within(data, part.start, part.bytes);
            if ((word & 1 & std::uint64_t{elsewhere}) != 0) [[unlikely]] {
                const Part other = part_of(buffer, to, data);
                Head::store_word(place_at(address_of(&head) + part.moved), word + other.moved - part.moved);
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
    const std::uint64_t used = live + scope.dead;
    if (used > MAX_USED || is_untidy(static_cast<std::uint32_t>(used), scope.dead)) {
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
        const std::uint32_t bytes = piece == buffer.pieces ? piece->used : piece->bytes;
        end -= bytes;
        piece->place = static_cast<std::uint32_t>(end);
        std::memcpy(to + end, piece->memory(), bytes);
    }
    std::memcpy(to, buffer.data, buffer.room);
    join_below(buffer, to, part_of(buffer, to, buffer.data), root_of(buffer), 1, *buffer.table);

    Scope joined;
    joined.message = to;
    joined.buffer = &buffer;
    joined.top = to + used;
    joined.end = joined.top;
    joined.dead = scope.dead;
    joined.unread = 0;
    joined.known = CHAINS;
    joined.chained = 0;
    take_all_free(scope, true, [&](std::byte* block, std::uint32_t bytes) {
        std::byte* const moved = place_at(address_of(block) + part_of(buffer, to, block).moved);
        fill_zero(moved, moved + std::min<std::uint32_t>(bytes, sizeof(LargeBlock)));
        if (bytes <= MAX_CHAINED) {
            add_free(joined, moved, bytes);
        }
    });
    replace_memory(buffer, to, room, static_cast<std::uint32_t>(used));
    static_cast<void>(write_back(joined));
    buffer.grown = true;
    return true;
}

// The content is in pieces, or much of the message is not in use, or it is over the limit.
XBUFFER_NOINLINE XErrc settle(Scope& scope) noexcept {
    Buffer& buffer = *scope.buffer;
    if (buffer.pieces == nullptr && scope.reach != 0 && scope.large != 0) {
        take_all_free(scope, false, [](std::byte*, std::uint32_t) {});   // they count as dead, and nobody can use them again
        static_cast<void>(write_back(scope));
    }
    if (buffer.pieces != nullptr) {
        if (scope.reach != 0) {
            buffer.pieces->used = static_cast<std::uint32_t>(scope.top - buffer.pieces->memory());
            buffer.pieces->dead = scope.dead;
        }
        if (scope.reach == 0 || !join_pieces(scope)) {
            if (!move_content(buffer, Form::growing) && scope.reach != 0) {
                // It stays in pieces, and nobody will know these blocks any more.
                take_all_free(scope, true, [](std::byte*, std::uint32_t) {});
            }
        }
    } else if (is_mostly_free(buffer.header().used, buffer.header().dead)) {
        static_cast<void>(tidy(buffer, Form::growing, false));   // without memory a later edit() does it
    }
    if (buffer.pieces == nullptr && buffer.header().used <= buffer.limit) [[likely]] {
        return XErrc::ok;
    }
    // Only the content counts, not the room that the library has added.
    if (compact_size(buffer) > buffer.limit) {
        return XErrc::over_limit;
    }
    if (buffer.pieces == nullptr) {
        static_cast<void>(tidy(buffer, Form::compact, false));
    }
    return XErrc::ok;
}
// Containers have taken or given back memory, or there is something else to do.
XBUFFER_NOINLINE XErrc finish_scope(Scope& scope) noexcept {
    const Buffer& buffer = *scope.buffer;
    if (buffer.pieces == nullptr && scope.reach != 0 && scope.large == 0) [[likely]] {
        const std::uint32_t used = write_back(scope);
        if (!is_mostly_free(used, scope.dead) && used <= buffer.limit) [[likely]] {
            return XErrc::ok;
        }
    }
    return settle(scope);
}
XBUFFER_INLINE XErrc close_scope(Scope& scope) noexcept {
    current_scope = scope.outer;
    const Buffer& buffer = *scope.buffer;
    if (scope.reach != 0 || buffer.pieces != nullptr || buffer.header().used > buffer.limit) {
        return finish_scope(scope);
    }
    return XErrc::ok;
}

// ---------------------------------------------------------------- changing a buffer as a whole

XBUFFER_NOINLINE XErrc clear(Buffer& buffer) noexcept {
    if (is_busy(buffer)) {
        return XErrc::busy;
    }
    if (buffer.data == nullptr) {
        return XErrc::ok;
    }
    const std::uint32_t before = buffer.pieces == nullptr ? buffer.header().used : buffer.room;
    if (buffer.pieces != nullptr) {
        drop_pieces(std::exchange(buffer.pieces, nullptr));   // and all of the message was in use
    }
    const std::uint32_t used = root_end(*buffer.table);
    std::memcpy(buffer.data, buffer.table->empty, used);
    set_written(buffer, before, used);
    buffer.change = next_change();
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
        const std::uint32_t used = buffer.header().used;
        std::memcpy(data, buffer.data, used);
        replace_memory(buffer, data, room, used);
    }
    buffer.reserved = true;
    return XErrc::ok;
}

// Memory for a message of this size that replaces the content. If the result is true the old content is gone, and all that is
// left of it is Header::used: how far it went.
XBUFFER_INLINE bool provide(Buffer& buffer, std::uint64_t bytes) noexcept {
    if (bytes <= buffer.room) [[likely]] {
        if (buffer.pieces != nullptr) [[unlikely]] {
            drop_pieces(std::exchange(buffer.pieces, nullptr));
            store(buffer.data + offsetof(Header, used), buffer.room);
        }
        return true;
    }
    const std::uint32_t room = static_cast<std::uint32_t>(std::min<std::uint64_t>(round_up(bytes + bytes / 8 + 64), MAX_USED));
    std::byte* const data = take_message(room);
    if (data == nullptr) [[unlikely]] {
        return false;
    }
    replace_memory(buffer, data, room, 0);
    store(data + offsetof(Header, used), std::uint32_t{0});
    return true;
}

// Packs content that lies somewhere else, with COPY_SLACK bytes behind it, into the buffer.
XBUFFER_NOINLINE XErrc take_packed(Buffer& buffer, const std::byte* root, std::uint64_t live) noexcept {
    if (!provide(buffer, growing_bound(live))) {
        return XErrc::no_memory;
    }
    const std::uint32_t before = buffer.header().used;
    const bool clean = buffer.table->message->to_players;
    const std::uint32_t used = pack_message<Form::growing>(root, buffer.data, *buffer.table, clean);
    set_written(buffer, before, used);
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

XBUFFER_INLINE void write_message(Buffer& buffer, XBytes message, const Table& table) noexcept {
    const bool clean = table.message->to_players;
    const std::uint32_t size = static_cast<std::uint32_t>(message.size());
    const std::uint32_t before = clean ? static_cast<std::uint32_t>(buffer.header().used) : 0;
    const bool same_flags = load<Header>(message.data()).flags == (clean ? CLEAN : 0);
    std::byte* const data = buffer.data;
    std::memcpy(data, message.data(), message.size());
    if (size < before) {
        std::memset(data + size, 0, before - size);
    }
    if (!same_flags) {
        object_at<Header>(data)->flags = clean ? CLEAN : std::uint8_t{0};
    }
    buffer.zeroed = std::max(buffer.zeroed, size);
    buffer.change = next_change();
}
XBUFFER_NOINLINE XErrc replace_with_message(Buffer& buffer, XBytes message) noexcept {
    const bool clean = buffer.table->message->to_players;
    const std::uint8_t flags = load<Header>(message.data()).flags;
    if (clean && (flags & CLEAN) == 0) [[unlikely]] {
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
    write_message(buffer, message, *buffer.table);
    return XErrc::ok;
}
// The buffer takes over an image or a compact message, whose bytes can start anywhere. The checks are done.
XBUFFER_INLINE XErrc take_message_bytes(Buffer& buffer, XBytes message, const Table& table) noexcept {
    if (message.size() <= buffer.room && buffer.pieces == nullptr &&
        (!table.message->to_players || (load<Header>(message.data()).flags & CLEAN) != 0)) [[likely]] {
        write_message(buffer, message, table);
        return XErrc::ok;
    }
    return replace_with_message(buffer, message);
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
    const std::uint32_t used = source.header().used;
    if (!provide(target, used)) {
        return XErrc::no_memory;
    }
    const std::uint32_t before = target.header().used;
    std::memcpy(target.data, source.data, used);
    set_written(target, before, used);
    target.change = source.change;
    return XErrc::ok;
}

// ---------------------------------------------------------------- sending

// Can the message be sent as it lies there?
XBUFFER_INLINE bool is_laid_out(const Buffer& buffer, const Table& table) noexcept {
    const Header& header = buffer.header();
    return buffer.pieces == nullptr && (!table.message->to_players || (header.flags & CLEAN) != 0) &&
           !is_untidy(header.used, header.dead);
}
// Joins the content if it is in pieces, removes old content that came with an image of a program without the mark, and leaves
// out the free blocks if there are many. Only this last step can fail without a consequence.
XBUFFER_NOINLINE XErrc lay_out(Buffer& buffer) noexcept {
    if (is_open(buffer)) {
        return XErrc::busy;
    }
    if (buffer.data != nullptr && !is_laid_out(buffer, *buffer.table)) {
        if (tidy(buffer, Form::growing, true)) {
            buffer.change = next_change();
        } else if (buffer.pieces != nullptr || (buffer.table->message->to_players && (buffer.header().flags & CLEAN) == 0)) {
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
    return XWire(XBytes(buffer.data, buffer.header().used));
}
XBUFFER_INLINE XWire borrow(Buffer& buffer, const Table& table) noexcept {
    if (current_scope == nullptr && buffer.data != nullptr && is_laid_out(buffer, table)) [[likely]] {
        return XWire(XBytes(buffer.data, buffer.header().used));
    }
    return lay_out_and_borrow(buffer);
}

// Room for pack() in the state the buffer is in, with the bytes behind the end that it may touch.
XBUFFER_INLINE std::size_t pack_bound(const Buffer& buffer) noexcept {
    const std::uint64_t live = buffer.data != nullptr ? live_bytes(buffer) : root_end(*buffer.table);
    return static_cast<std::size_t>(live + COPY_SLACK);
}
XBUFFER_NOINLINE std::uint32_t pack(const Buffer& buffer, std::byte* out) noexcept {
    return pack_message<Form::compact>(root_of(buffer), out, *buffer.table, true);
}
// Into a string or a vector of the program, which can throw when it grows.
template <class Bytes>
XErrc pack_to(const Buffer& buffer, Bytes& out) {
    if (is_open(buffer)) {
        return XErrc::busy;
    }
    out.resize(pack_bound(buffer));
    out.resize(pack(buffer, reinterpret_cast<std::byte*>(out.data())));
    return XErrc::ok;
}
XBUFFER_NOINLINE XWire pack_into(const Buffer& buffer, std::byte* out, std::size_t bytes) noexcept {
    if (is_open(buffer)) {
        return XWire(XErrc::busy);
    }
    if (bytes >= pack_bound(buffer)) {
        return XWire(XBytes(out, pack(buffer, out)));
    }
    const std::uint64_t needed = compact_size(buffer);
    if (needed > bytes) {
        return XWire(XErrc::no_space, static_cast<std::size_t>(needed));
    }
    return XWire(XBytes(out, pack_message<Form::compact, Copies::tight>(root_of(buffer), out, *buffer.table, true)));
}

}  // namespace xbuffer::image
