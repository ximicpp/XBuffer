// The state of one edit(): which memory its containers take and give back. Old content is never moved while it is open.
// docs/rewrite/API.md, "Memory", has the rules that a program can see.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/memory.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace xbuffer::image {

struct Table;

// XBuffer<T> without its type. All code that does not need the type works on this. The members belong to the core;
// extensions go through xbuffer/image.hpp.
struct Buffer {
    Buffer(const Table& table, std::size_t limit) noexcept;  // allocates nothing
    Buffer(Buffer&& other) noexcept;                         // an open edit() goes along
    Buffer& operator=(Buffer&& other) noexcept;
    ~Buffer();

    // What every edit() reads comes first, so that it is one cache line for most buffers.
    std::byte* data = nullptr;     // the message, with COPY_SLACK bytes behind it
    Piece* pieces = nullptr;       // not null: the content is in pieces, because it has grown or there was no memory to join it
    std::uint32_t room = 0;
    std::uint32_t zeroed = 0;      // bytes behind this have not been used since they were allocated
    std::uint32_t used = 0;        // these two are those of the header, which is often not in the cache
    std::uint32_t dead = 0;
    std::uint64_t change = 0;      // the same number: the same bytes. Unique in the process
    std::uint32_t limit = MAX_USED;
    bool clean;                    // the type is marked: bytes that are given up become 0 at once
    bool grown = false;            // it has been given a larger block before
    bool reserved = false;         // reserve() decided its size
    const Table* table;
    Release release = nullptr;     // of the library that allocated `data`

    XBUFFER_INLINE Header& header() noexcept { return *object_at<Header>(data); }
    XBUFFER_INLINE const Header& header() const noexcept { return *object_at<Header>(data); }
};

// Opening it writes a few words. The rest is set when the first container takes or gives back a block.
struct Scope {
    Scope() noexcept {}

    static constexpr std::uint32_t LARGE_SIZES = 22;

    std::byte* message;
    Scope* outer;              // of the same thread
    Buffer* buffer;            // which can be moved while the scope is open
    std::uint32_t room;        // of the message
    std::uint32_t reach;       // bytes at `near`, 0 as long as the rest is not set
    std::byte* near;           // the message or the piece in which the last container was

    std::byte* top;            // the next new block starts here, in the message or in the last piece,
    std::byte* end;            // and has to end here
    std::uint32_t dead;        // bytes in blocks that are not in use
    std::uint32_t known;       // `chains` has all that are smaller than this one. If it is 0 nobody has looked at the message
    std::uint32_t unread;      // the first chain in the message that is not in `chains` yet, as an offset / 8, or 0
    bool clean;                // bytes that are given up become 0 at once
    // The list that was emptied last, and the bytes it had. It gets as many again when it is filled.
    std::uint32_t emptied_bytes;
    const void* emptied;
    // Blocks that can be used again. Offsets from the message, divided by 8: such a chain can stay in the message.
    std::uint64_t chained;     // bit i: there is a block of 8 * (i + 1) bytes, and chains[i] is the first one
    std::int64_t chains[CHAINS];
    // Larger ones by powers of two. They hold addresses, and only this scope knows them.
    std::uint32_t large;       // bit i: there is a block of 2^(i + 9) bytes or more, and larger[i] is the first one
    std::byte* larger[LARGE_SIZES];
};
struct LargeBlock {
    std::byte* next;
    std::uint64_t bytes;
};

XBUFFER_THREAD Scope* current_scope = nullptr;

// ---------------------------------------------------------------- which scope

// Takes over chains of free blocks that the scope before this one has left in the message, up to the one of this size: most
// scopes need one or two small ones.
XBUFFER_NOINLINE void read_chains(Scope& scope, std::uint32_t wanted) noexcept {
    const std::uint64_t used = scope.buffer->used;
    if (scope.known == 0) {
        scope.unread = scope.buffer->header().free;
    }
    while (scope.unread != 0) {
        const std::uint64_t at = std::uint64_t{scope.unread} * BLOCK_ALIGN;
        if (at + BLOCK_ALIGN > used) [[unlikely]] {
            break;
        }
        const std::uint64_t link = load<std::uint64_t>(scope.message + at);
        const std::uint32_t chain = chain_of(link);
        if (chain < scope.known || chain >= CHAINS || at + (chain + 1) * BLOCK_ALIGN > used) [[unlikely]] {
            break;   // not a chain that this library wrote. Forgetting it is always allowed
        }
        if (chain > wanted) {
            scope.known = chain;
            return;
        }
        store(scope.message + at, next_in_chain(link));
        scope.chains[chain] = static_cast<std::int64_t>(scope.unread);
        scope.chained |= std::uint64_t{1} << chain;
        scope.known = chain + 1;
        scope.unread = static_cast<std::uint32_t>(next_chain(link));
    }
    scope.unread = 0;
    scope.known = CHAINS;
}
XBUFFER_INLINE void wake(Scope& scope) noexcept {
    const Buffer& buffer = *scope.buffer;
    scope.clean = buffer.clean;
    scope.chained = 0;
    scope.large = 0;
    scope.emptied = nullptr;
    if (Piece* const piece = buffer.pieces) [[unlikely]] {
        scope.top = piece->memory() + piece->used;
        scope.end = scope.top;
        scope.dead = piece->dead;
        scope.unread = 0;
        scope.known = CHAINS;
        return;
    }
    scope.top = scope.message + buffer.used;
    scope.end = scope.message + buffer.zeroed;
    scope.dead = buffer.dead;
    scope.unread = 0;
    scope.known = buffer.dead != 0 ? 0 : CHAINS;
}

XBUFFER_INLINE bool is_within(const void* place, const std::byte* start, std::size_t bytes) noexcept {
    return address_of(place) - address_of(start) < bytes;
}
// `bytes` at `start` are the message or the piece that the container is in.
XBUFFER_INLINE Scope* found(Scope* scope, std::byte* start, std::uint32_t bytes) noexcept {
    if (scope->reach == 0) {
        wake(*scope);   // calls nothing, so find_scope() needs no registers to be saved
    }
    scope->near = start;
    scope->reach = bytes;
    return scope;
}
XBUFFER_NOINLINE Scope* search_scopes(const void* container) noexcept {
    for (Scope* scope = current_scope; scope != nullptr; scope = scope->outer) {
        if (is_within(container, scope->message, scope->room)) {
            return found(scope, scope->message, scope->room);
        }
        for (Piece* piece = scope->buffer->pieces; piece != nullptr; piece = piece->before) {
            if (is_within(container, piece->memory(), piece->bytes)) {
                return found(scope, piece->memory(), piece->bytes);
            }
        }
    }
    fail("a container is changed outside the edit() of its buffer; new elements are made in place, with emplace_back()");
}
XBUFFER_NOINLINE Scope* find_scope(const void* container) noexcept {
    Scope* const scope = current_scope;
    if (scope != nullptr && is_within(container, scope->message, scope->room)) [[likely]] {
        return found(scope, scope->message, scope->room);
    }
    return search_scopes(container);
}
// The scope of the buffer that this container is in.
XBUFFER_INLINE Scope& scope_of(const void* container) noexcept {
    Scope* scope = current_scope;
    if (scope == nullptr || !is_within(container, scope->near, scope->reach)) [[unlikely]] {
        scope = find_scope(container);
    }
    return *scope;
}
XBUFFER_INLINE bool is_in_scope(const void* container) noexcept {
    const Scope* const scope = current_scope;
    return scope != nullptr && (is_within(container, scope->message, scope->room) ||
                                is_within(container, scope->near, scope->reach));
}
// For a change that needs no memory: ends the program all the same if the container is not in the buffer of an open edit().
XBUFFER_INLINE void require_scope(const void* container) noexcept {
    if (!is_in_scope(container)) [[unlikely]] {
        static_cast<void>(find_scope(container));
    }
}

// Do places that are given up become 0 here? Does not wake the scope.
XBUFFER_INLINE bool gives_up_zeros(const void* container) noexcept {
    const Scope* const scope = current_scope;
    if (scope != nullptr && is_within(container, scope->message, scope->room)) [[likely]] {
        return scope->buffer->clean;
    }
    return find_scope(container)->clean;
}

// False also if that takes a search.
XBUFFER_INLINE bool is_in_unmarked(const void* container) noexcept {
    const Scope* const scope = current_scope;
    return scope != nullptr && is_within(container, scope->message, scope->room) &&
           (object_at<Header>(scope->message)->flags & CLEAN) == 0;
}

XBUFFER_NOINLINE Scope* scope_of_buffer(const Buffer& buffer) noexcept {
    Scope* scope = current_scope;
    while (scope != nullptr && scope->buffer != &buffer) {
        scope = scope->outer;
    }
    return scope;
}
XBUFFER_INLINE bool is_open(const Buffer& buffer) noexcept {
    return current_scope != nullptr && scope_of_buffer(buffer) != nullptr;
}

// One read() of this thread. Only debug builds make it: changing a buffer inside its own read() ends the references into it.
struct Reading;
XBUFFER_THREAD const Reading* current_reading = nullptr;
struct Reading {
    explicit Reading(const Buffer& read) noexcept : buffer(&read), outer(current_reading) { current_reading = this; }
    Reading(const Reading&) = delete;
    Reading& operator=(const Reading&) = delete;
    ~Reading() { current_reading = outer; }

    const Buffer* buffer;
    const Reading* outer;
};
// For everything that changes the content as a whole or opens an edit().
XBUFFER_INLINE bool is_busy(const Buffer& target) noexcept {
    if constexpr (XBUFFER_DEBUG != 0) {
        for (const Reading* reading = current_reading; reading != nullptr; reading = reading->outer) {
            if (reading->buffer == &target) {
                fail("a buffer is changed inside its own read()");
            }
        }
    }
    return is_open(target);
}

// ---------------------------------------------------------------- free blocks

// 0 for 513 to 1023 bytes, 1 up to 2047, and so on.
XBUFFER_INLINE std::uint32_t large_size(std::uint32_t bytes) noexcept {
    const std::uint32_t size = static_cast<std::uint32_t>(std::bit_width(bytes));
    return size < 10 ? 0 : size - 10;
}

XBUFFER_INLINE void add_free(Scope& scope, std::byte* block, std::uint32_t bytes) noexcept {
    if (bytes <= MAX_CHAINED) {
        const std::uint32_t chain = bytes / BLOCK_ALIGN - 1;
        if (chain >= scope.known) [[unlikely]] {
            read_chains(scope, chain);
        }
        const std::uint64_t bit = std::uint64_t{1} << chain;
        store(block, (scope.chained & bit) != 0 ? scope.chains[chain] : std::int64_t{0});
        scope.chains[chain] = (block - scope.message) / BLOCK_ALIGN;
        scope.chained |= bit;
    } else {
        const std::uint32_t size = large_size(bytes);
        const std::uint32_t bit = 1u << size;
        store(block, LargeBlock{(scope.large & bit) != 0 ? scope.larger[size] : nullptr, bytes});
        scope.larger[size] = block;
        scope.large |= bit;
    }
}

// From a larger block, and what is left of it becomes a free block again. Null: there is none.
XBUFFER_NOINLINE std::byte* take_large(Scope& scope, std::uint32_t bytes) noexcept {
    constexpr int TRIES = 8;   // of each size, so that a long list costs no time
    for (std::uint32_t sizes = scope.large >> large_size(bytes) << large_size(bytes); sizes != 0; sizes &= sizes - 1) {
        const std::uint32_t size = static_cast<std::uint32_t>(std::countr_zero(sizes));
        std::byte* before = nullptr;
        std::byte* block = scope.larger[size];
        for (int i = 0; i != TRIES && block != nullptr; ++i) {
            const LargeBlock found = load<LargeBlock>(block);
            if (found.bytes >= bytes) {
                if (before != nullptr) {
                    store(before, found.next);
                } else {
                    scope.larger[size] = found.next;
                    scope.large &= ~(std::uint32_t{found.next == nullptr} << size);
                }
                store(block, LargeBlock{});
                scope.dead -= bytes;
                if (found.bytes != bytes) {
                    add_free(scope, block + bytes, static_cast<std::uint32_t>(found.bytes) - bytes);
                }
                return block;
            }
            before = block;
            block = found.next;
        }
    }
    return nullptr;
}

// Is there a larger free block to take the first part of? For a small one that pays when an eighth of the message is free. In
// pieces it never does: they will be joined.
XBUFFER_INLINE bool may_have_larger(const Scope& scope, std::uint64_t bytes) noexcept {
    if (bytes > MAX_CHAINED) {
        return scope.large != 0;
    }
    return scope.chained >> (bytes / BLOCK_ALIGN - 1) != 0 &&
           std::uint64_t{scope.dead} * 8 >= static_cast<std::uint64_t>(scope.top - scope.message);
}
// False if there is certainly no free block for so many bytes.
XBUFFER_INLINE bool may_have_free(const Scope& scope, std::uint64_t bytes) noexcept {
    if (bytes <= MAX_CHAINED) {
        const std::uint32_t chain = static_cast<std::uint32_t>(bytes / BLOCK_ALIGN - 1);
        if (chain >= scope.known || (scope.chained >> chain & 1) != 0) {
            return true;
        }
    }
    return may_have_larger(scope, bytes);
}

// Takes all blocks out of the lists, with zeros where their links were, and shows them: use(block, bytes).
template <class F>
void take_all_free(Scope& scope, bool chains, F use) noexcept {
    for (; scope.large != 0; scope.large &= scope.large - 1) {
        for (std::byte* block = scope.larger[std::countr_zero(scope.large)]; block != nullptr;) {
            const LargeBlock found = load<LargeBlock>(block);
            store(block, LargeBlock{});
            use(block, static_cast<std::uint32_t>(found.bytes));
            block = found.next;
        }
    }
    if (chains) {
        read_chains(scope, CHAINS);
    }
    for (; chains && scope.chained != 0; scope.chained &= scope.chained - 1) {
        const std::uint32_t chain = static_cast<std::uint32_t>(std::countr_zero(scope.chained));
        for (std::int64_t next = scope.chains[chain]; next != 0;) {
            std::byte* const block = scope.message + next * BLOCK_ALIGN;
            next = load<std::int64_t>(block);
            store(block, std::uint64_t{0});
            use(block, (chain + 1) * BLOCK_ALIGN);
        }
    }
}

// Makes one block of neighbors. For a scope that is mostly free blocks, none of which has the right size.
XBUFFER_COLD void join_free(Scope& scope) noexcept {
    struct Free {
        std::byte* block;
        std::uint32_t bytes;
    };
    // At most one for every 8 bytes, but then there is no point in it: half as many are looked at.
    const std::size_t most = scope.dead / (2 * BLOCK_ALIGN);
    Free* const all = static_cast<Free*>(std::malloc(most * sizeof(Free)));
    if (all == nullptr) {
        return;
    }
    std::size_t count = 0;
    take_all_free(scope, true, [&](std::byte* block, std::uint32_t bytes) {
        if (count != most) {
            all[count++] = {block, bytes};
        }
    });
    std::sort(all, all + count, [](const Free& a, const Free& b) { return a.block < b.block; });
    for (std::size_t i = 0; i != count;) {
        Free joined = all[i];
        while (++i != count && all[i].block == joined.block + joined.bytes) {
            joined.bytes += all[i].bytes;
        }
        add_free(scope, joined.block, joined.bytes);
    }
    std::free(all);
}

// ---------------------------------------------------------------- taking and giving back

// must: the program ends if there is no memory. wish: null then, and nothing has happened. exact: must, and no more than that.
enum class Need { must, wish, exact };

// Moves the end of the usable part of the message or piece. Memory from the heap becomes 0 step by step, shortly before it is
// used, so a small message does not pay for a large block, and nothing that is sent comes from elsewhere in the process.
XBUFFER_INLINE bool extend_message(Scope& scope, std::uint64_t bytes) noexcept {
    Piece* const piece = scope.buffer->pieces;
    std::byte* const start = piece != nullptr ? piece->memory() : scope.message;
    const std::uint64_t room = piece != nullptr ? piece->bytes : scope.room;
    const std::uint64_t used = static_cast<std::uint64_t>(scope.top - start);
    if (bytes > room - used) {
        return false;
    }
    const std::uint64_t zeroed = static_cast<std::uint64_t>(scope.end - start);
    std::uint64_t target = std::max({used + bytes, zeroed + zeroed / 2, zeroed + 256});
    target = std::min<std::uint64_t>(target, room);
    std::memset(scope.end, 0, target - zeroed);
    scope.end = start + target;
    return true;
}

XBUFFER_NOINLINE std::byte* allocate_new(Scope& scope, std::uint32_t bytes, Need need) {
    if (extend_message(scope, bytes)) {
        std::byte* const block = scope.top;
        scope.top += bytes;
        return block;
    }
    Buffer& buffer = *scope.buffer;
    std::uint64_t all = scope.room;
    for (Piece* piece = buffer.pieces; piece != nullptr; piece = piece->before) {
        all += piece->bytes;
    }
    // Block sizes that change a little each time would never be used again.
    if (all > (256u << 10) && scope.dead > all / 4 * 3) {
        join_free(scope);
        if (std::byte* const block = take_large(scope, bytes)) {
            return block;
        }
    }
    // Together they stay below 2 GiB, so that 32 bits are enough for every size and 28 for every place in a chain.
    const std::uint64_t left = all < MAX_USED ? MAX_USED - all : 0;
    if (bytes > left) [[unlikely]] {
        if (need == Need::wish) {
            return nullptr;
        }
        fail("the content of one edit() would take more than 2 GiB");
    }
    std::uint64_t wanted = std::max<std::uint64_t>(1024, 2 * std::uint64_t{buffer.pieces ? buffer.pieces->bytes : scope.room});
    wanted = std::min(std::max<std::uint64_t>(wanted, std::bit_ceil(bytes)), left) / BLOCK_ALIGN * BLOCK_ALIGN;
    Piece* piece = take_spare(wanted);
    if (piece == nullptr) {
        piece = take_piece(wanted);
    }
    if (piece == nullptr) [[unlikely]] {
        piece = need == Need::wish ? take_piece(bytes) : insist_on_piece(bytes);
        if (piece == nullptr) {
            return nullptr;
        }
    }
    std::byte* const end = buffer.pieces != nullptr ? buffer.pieces->memory() + buffer.pieces->bytes : scope.message + scope.room;
    if (const std::uint32_t rest = static_cast<std::uint32_t>(end - scope.top)) {
        std::memset(scope.end, 0, static_cast<std::size_t>(end - scope.end));
        scope.dead += rest;
        add_free(scope, scope.top, rest);
    }
    piece->before = buffer.pieces;
    buffer.pieces = piece;
    scope.end = piece->memory();
    scope.top = scope.end;
    static_cast<void>(extend_message(scope, bytes));   // it fits
    return std::exchange(scope.top, scope.top + bytes);
}

// There is a larger free block, or the message is full.
XBUFFER_NOINLINE std::byte* allocate_slowly(Scope& scope, std::uint32_t bytes, Need need) {
    if (bytes > MAX_CHAINED) {
        if (std::byte* const block = scope.large != 0 ? take_large(scope, bytes) : nullptr) {
            return block;
        }
    } else if (const std::uint32_t chain = bytes / BLOCK_ALIGN - 1; scope.chained >> chain != 0) {
        // The first part of the smallest one. What a growing list leaves behind goes to its neighbors that way, and the list
        // stays the last block, which can grow where it lies.
        const std::uint32_t larger = chain + static_cast<std::uint32_t>(std::countr_zero(scope.chained >> chain));
        std::byte* const block = scope.message + scope.chains[larger] * BLOCK_ALIGN;
        const std::int64_t next = load<std::int64_t>(block);
        scope.chains[larger] = next;
        scope.chained &= ~(std::uint64_t{next == 0} << larger);
        scope.dead -= bytes;
        add_free(scope, block + bytes, (larger - chain) * BLOCK_ALIGN);
        return block;
    }
    if (bytes <= static_cast<std::size_t>(scope.end - scope.top)) {
        return std::exchange(scope.top, scope.top + bytes);
    }
    return allocate_new(scope, bytes, need);
}

// A block of so many bytes, a multiple of 8 and not 0. Its bytes can have any value, but they never come from elsewhere in the
// process, and in a message of a marked type all but the first 8 are 0.
XBUFFER_INLINE std::byte* allocate(Scope& scope, std::uint32_t bytes, Need need = Need::must) {
    if (bytes <= MAX_CHAINED) {
        const std::uint32_t chain = bytes / BLOCK_ALIGN - 1;
        if (chain >= scope.known) [[unlikely]] {
            read_chains(scope, chain);
        }
        if ((scope.chained >> chain & 1) != 0) {
            std::byte* const block = scope.message + scope.chains[chain] * BLOCK_ALIGN;
            const std::int64_t next = load<std::int64_t>(block);
            scope.chains[chain] = next;
            scope.chained &= ~(std::uint64_t{next == 0} << chain);
            scope.dead -= bytes;
            return block;
        }
    }
    if (!may_have_larger(scope, bytes) && bytes <= static_cast<std::size_t>(scope.end - scope.top)) [[likely]] {
        return std::exchange(scope.top, scope.top + bytes);
    }
    return allocate_slowly(scope, bytes, need);
}

// Makes the last block longer where it lies.
XBUFFER_INLINE bool extend_block(Scope& scope, const std::byte* block_end, std::uint32_t bytes) noexcept {
    if (block_end != scope.top) {
        return false;
    }
    if (bytes > static_cast<std::size_t>(scope.end - scope.top) && !extend_message(scope, bytes)) {
        return false;
    }
    scope.top += bytes;
    return true;
}

XBUFFER_INLINE void release(Scope& scope, std::byte* block, std::uint32_t bytes) noexcept {
    if (scope.clean) [[unlikely]] {
        std::memset(block, 0, bytes);
    }
    if (block + bytes == scope.top) {
        scope.top = block;
        return;
    }
    scope.dead += bytes;
    add_free(scope, block, bytes);
}

// The end of a block that stays. A few bytes are not worth a place in a chain: to find it costs a look at one free block of
// each smaller size, which are seldom in the cache. So they are lost until the message is laid out again.
XBUFFER_INLINE void release_tail(Scope& scope, std::byte* block, std::uint32_t bytes) noexcept {
    if (bytes < 64 && block + bytes != scope.top) {
        if (scope.clean) [[unlikely]] {
            std::memset(block, 0, bytes);
        }
        scope.dead += bytes;
        return;
    }
    release(scope, block, bytes);
}

// ---------------------------------------------------------------- the end

// All content is in the message, and no large block is free: writes down for the next scope what is. Returns Header::used.
XBUFFER_INLINE std::uint32_t write_back(Scope& scope) noexcept {
    std::uint64_t first = scope.unread;
    for (std::uint64_t left = scope.chained; left != 0;) {
        const std::uint32_t chain = 63 - static_cast<std::uint32_t>(std::countl_zero(left));
        left ^= std::uint64_t{1} << chain;
        const std::uint64_t at = static_cast<std::uint64_t>(scope.chains[chain]);
        std::byte* const block = scope.message + at * BLOCK_ALIGN;
        store(block, chain_link(load<std::uint64_t>(block), first, chain));
        first = at;
    }
    const std::uint32_t used = static_cast<std::uint32_t>(scope.top - scope.message);
    Buffer& buffer = *scope.buffer;
    Header& header = buffer.header();
    header.used = buffer.used = used;
    header.dead = buffer.dead = scope.dead;
    if (scope.known != 0) {
        header.free = static_cast<std::uint32_t>(first);
    }
    buffer.zeroed = static_cast<std::uint32_t>(scope.end - scope.message);
    return used;
}

}  // namespace xbuffer::image
