// The state of one edit(): which memory its containers take and give back. Old content is never moved while it is open.
// docs/API.md, "Memory", has the rules that a program can see.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/memory.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <type_traits>
#include <utility>

namespace xbuffer::image {

struct Table;

// The free blocks of a message.
struct FreeBlocks {
    std::uint32_t bytes = 0;       // all that is not in use, also what is too small to be used again
    std::uint32_t first = 0;       // the first chain in the message, as an offset / 8, or 0
    std::uint64_t sizes = 0;       // bit i: there may be a chain of blocks of 8 * (i + 1) bytes. So nobody looks for one in vain
};
XBUFFER_INLINE FreeBlocks free_blocks_of(const Header& header) noexcept {
    return {header.dead, header.free, header.free != 0 ? ~std::uint64_t{0} : 0};
}
XBUFFER_INLINE FreeBlocks free_blocks_at(const std::byte* message) noexcept {
    const std::uint32_t first = load<std::uint32_t>(message + offsetof(Header, free));
    return {load<std::uint32_t>(message + offsetof(Header, dead)), first, first != 0 ? ~std::uint64_t{0} : 0};
}

// XBuffer<T> without its type. All code that does not need the type works on this. The members belong to the core;
// extensions go through xbuffer/image.hpp.
//
// What is in use and what is free is written here while a scope is open; the message, which is often not in the cache, only
// gets it at the end. If the content is in pieces, `used` and `zeroed` are those of the last one, and `free` counts for all.
struct alignas(64) Buffer {
    Buffer(const Table& table, std::size_t limit) noexcept;  // allocates nothing
    Buffer(Buffer&& other) noexcept;                         // an open edit() goes along
    Buffer& operator=(Buffer&& other) noexcept;
    ~Buffer();

    // All that an edit() reads is in the first of two cache lines: in a server most buffers are not in the cache.
    std::byte* data = nullptr;     // the message, with COPY_SLACK bytes behind it
    Piece* pieces = nullptr;       // not null: the content is in pieces, because it has grown or there was no memory to join it
    std::uint32_t used = 0;
    std::uint32_t zeroed = 0;      // bytes behind this have not been used since they were allocated
    std::uint32_t room = 0;
    std::uint32_t limit = MAX_USED;
    FreeBlocks free;
    std::uint64_t change = 0;      // the same number: the same bytes. Unique in the process
    bool clean;                    // the type is marked: bytes that are given up become 0 at once
    bool held = false;             // the open scope can be put back: it has a Held
    bool careful;                  // a block does not just go: one of the two, or AddressSanitizer is there
    bool grown = false;            // it has been given a larger block before
    bool reserved = false;         // reserve() decided its size
    bool unclean = false;          // a marked type, but a delta from a program without the mark may have left removed content
    const Table* table;
    Release release = nullptr;     // of the library that allocated `data`

    XBUFFER_INLINE void set_held(bool yes) noexcept {
        held = yes;
        careful = clean || yes || XBUFFER_POISON;
    }
    XBUFFER_INLINE Header& header() noexcept { return *object_at<Header>(data); }
    XBUFFER_INLINE const Header& header() const noexcept { return *object_at<Header>(data); }
};
// The message and all pieces.
XBUFFER_NOINLINE std::size_t memory_bytes(const Buffer& buffer) noexcept {
    std::size_t bytes = buffer.room;
    for (Piece* piece = buffer.pieces; piece != nullptr; piece = piece->before) {
        bytes += piece->bytes;
    }
    return bytes;
}

// Blocks that can be used again only later.
struct Noted {
    Noted() noexcept {}
    Noted(const Noted&) = delete;
    Noted& operator=(const Noted&) = delete;
    ~Noted() {
        if (blocks != few) {
            release(blocks);
        }
    }

    Extent* blocks = few;
    std::uint32_t count = 0;
    std::uint32_t room = FEW;
    Release release = nullptr;
    static constexpr std::uint32_t FEW = 8;
    Extent few[FEW];
};
// What a scope that can be put back has on top: a transaction. It writes no byte that was in the message before, unless the
// program does. So it cannot use old free blocks, and the old blocks that it gives up are only noted.
struct Held : Noted {
    FreeBlocks free;             // Buffer::free and Buffer::change before the scope
    std::uint64_t change;
    bool lost = false;           // there was no memory to note one
};

struct Scope {
    Scope() noexcept {}

    static constexpr std::uint32_t LARGE_SIZES = 22;

    // In an order in which compilers set two of them at once, and no two are read at once that were set one by one.
    Scope* outer;              // of the same thread
    const void* emptied;       // the list that was emptied last. It gets as many bytes again when it is filled: emptied_bytes
    Buffer* buffer;            // which can be moved while the scope is open
    std::byte* start;          // the message or its last piece: new blocks come from its end
    std::byte* near;           // the message or the piece in which the last container was, and its size
    std::uint32_t reach;
    // The header still says what is right if Buffer::used is what it was in the beginning and no free block came or went.
    std::uint32_t used;
    std::uint64_t free_changes;   // how many came or went
    // Blocks that can be used again. Offsets from the message, divided by 8: such a chain can stay in the message. chains[i]
    // is the first block of 8 * (i + 1) bytes if both Buffer::free.sizes and `known` have the bit.
    std::uint64_t known;       // the bits up to some size: chains of larger blocks are still in the message
    std::uint32_t large;       // see `larger`
    std::uint32_t emptied_bytes;
    Held* held;                // only if Buffer::held
    bool temporary = false;    // its end releases its memory, see other_scope()
    std::int64_t chains[CHAINS];
    // Larger ones by powers of two. They hold addresses, and only this scope knows them. Bit i of `large`: there is a block of
    // 2^(i + 9) bytes or more, and larger[i] is the first one.
    std::byte* larger[LARGE_SIZES];
#if XBUFFER_POISON
    Noted poisoned;            // what was given up: nobody may touch it before the scope ends
    std::uint64_t poisoned_bytes = 0;
#endif
};
struct LargeBlock {
    std::byte* next;
    std::size_t bytes;
};
static_assert(std::has_unique_object_representations_v<LargeBlock>);   // padding would leave bytes of the stack in a message

// The innermost open scope of this thread.
#if XBUFFER_SHARED_SCOPES == 0
XBUFFER_THREAD Scope* open_scopes = nullptr;
XBUFFER_INLINE Scope*& current_scope() noexcept { return open_scopes; }
#else
extern "C" XBUFFER_SCOPES_API Scope** xbuffer_open_scopes() noexcept;
XBUFFER_THREAD Scope** open_scopes = nullptr;
XBUFFER_INLINE Scope*& current_scope() noexcept {
    if (open_scopes == nullptr) [[unlikely]] {
        open_scopes = xbuffer_open_scopes();
    }
    return *open_scopes;
}
#define XBUFFER_DEFINE_SHARED_SCOPES                                        \
    xbuffer::image::Scope** xbuffer::image::xbuffer_open_scopes() noexcept { \
        static constinit thread_local Scope* innermost = nullptr;           \
        return &innermost;                                                  \
    }
#endif

// ---------------------------------------------------------------- which scope

XBUFFER_INLINE bool is_within(const void* place, const std::byte* start, std::size_t bytes) noexcept {
    return address_of(place) - address_of(start) < bytes;
}
XBUFFER_NOINLINE Scope* find_scope(const void* container) noexcept {
    const auto found = [](Scope* scope, std::byte* start, std::uint32_t bytes) {
        scope->near = start;
        scope->reach = bytes;
        return scope;
    };
    for (Scope* scope = current_scope(); scope != nullptr; scope = scope->outer) {
        const Buffer& buffer = *scope->buffer;
        if (is_within(container, buffer.data, buffer.room)) {
            return found(scope, buffer.data, buffer.room);
        }
        for (Piece* piece = buffer.pieces; piece != nullptr; piece = piece->before) {
            if (is_within(container, piece->memory(), piece->bytes)) {
                return found(scope, piece->memory(), piece->bytes);
            }
        }
    }
    fail("a container is changed outside the edit() of its buffer; new elements are made in place, with emplace_back()");
}
// The scope of the buffer that this container is in, if that needs no search.
XBUFFER_INLINE Scope* near_scope(const void* container) noexcept {
    Scope* const scope = current_scope();
    return scope != nullptr && is_within(container, scope->near, scope->reach) ? scope : nullptr;
}
XBUFFER_INLINE Scope& scope_of(const void* container) noexcept {
    Scope* const scope = near_scope(container);
    return scope != nullptr ? *scope : *find_scope(container);
}
// For a change that needs no memory: ends the program all the same if the container is not in the buffer of an open edit().
XBUFFER_INLINE void require_scope(const void* container) noexcept { static_cast<void>(scope_of(container)); }
// Do places that are given up become 0 here?
XBUFFER_INLINE bool gives_up_zeros(const void* container) noexcept { return scope_of(container).buffer->clean; }

XBUFFER_NOINLINE Scope* scope_of_buffer(const Buffer& buffer) noexcept {
    Scope* scope = current_scope();
    while (scope != nullptr && scope->buffer != &buffer) {
        scope = scope->outer;
    }
    return scope;
}
XBUFFER_INLINE bool is_open(const Buffer& buffer) noexcept {
    return current_scope() != nullptr && scope_of_buffer(buffer) != nullptr;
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

// The bits of all chains up to this one.
constexpr std::uint64_t up_to(std::uint32_t chain) noexcept { return (std::uint64_t{2} << chain) - 1; }

// Takes over chains that the scope before this one has left in the message, up to the one of this size: most scopes need one
// or two small ones. Then the bits of these sizes are right.
XBUFFER_NOINLINE void read_chains(Scope& scope, std::uint32_t wanted) noexcept {
    Buffer& buffer = *scope.buffer;
    FreeBlocks& free = buffer.free;
    ++scope.free_changes;   // the end of the scope has to write them back, even if none of their blocks is taken
    while (free.first != 0) {
        const std::uint64_t at = std::uint64_t{free.first} * BLOCK_ALIGN;
        if (at + BLOCK_ALIGN > buffer.room) [[unlikely]] {
            break;
        }
        const std::uint64_t link = load<std::uint64_t>(buffer.data + at);
        const std::uint32_t chain = chain_of(link);
        if (chain >= CHAINS || (scope.known >> chain & 1) != 0 || at + (chain + 1) * BLOCK_ALIGN > buffer.room) [[unlikely]] {
            break;   // not a chain that this library wrote. Forgetting it is always allowed
        }
        const std::uint64_t smaller = up_to(chain) >> 1;
        free.sizes &= ~smaller | scope.known;
        scope.known = smaller;
        if (chain > wanted) {
            return;
        }
        store(buffer.data + at, next_in_chain(link));
        scope.chains[chain] = static_cast<std::int64_t>(free.first);
        scope.known = up_to(chain);
        free.sizes |= std::uint64_t{1} << chain;
        free.first = static_cast<std::uint32_t>(next_chain(link));
        if (chain == wanted && free.first != 0) {
            return;
        }
    }
    free.first = 0;
    free.sizes &= scope.known;
    scope.known = ~std::uint64_t{0};
}

// As long as nobody has read a chain, the one of the smallest blocks can be changed where it lies. That is all that a scope
// with a small change does. For more changes it is cheaper to read the chains. False: this is not that chain.
constexpr std::uint64_t CHANGES_IN_MESSAGE = 4;
XBUFFER_INLINE bool add_to_message(Scope& scope, std::byte* block, std::uint32_t chain) noexcept {
    Buffer& buffer = *scope.buffer;
    FreeBlocks& free = buffer.free;
    const std::uint64_t bit = std::uint64_t{1} << chain;
    if (scope.known != 0 || scope.free_changes > CHANGES_IN_MESSAGE || (free.sizes & (bit - 1)) != 0 || buffer.pieces != nullptr) {
        return false;
    }
    std::uint64_t next = 0;
    std::uint64_t larger = free.first;
    if ((free.sizes & bit) != 0) {
        std::byte* const first = buffer.data + std::uint64_t{free.first} * BLOCK_ALIGN;
        const std::uint64_t link = load<std::uint64_t>(first);
        if (chain_of(link) != chain) [[unlikely]] {
            return false;
        }
        store(first, next_in_chain(link));
        next = free.first;
        larger = next_chain(link);
    }
    store(block, chain_link(next, larger, chain));
    free.first = static_cast<std::uint32_t>((block - buffer.data) / std::ptrdiff_t{BLOCK_ALIGN});
    free.sizes |= bit;
    return true;
}
XBUFFER_INLINE std::byte* take_from_message(Scope& scope, std::uint32_t chain) noexcept {
    Buffer& buffer = *scope.buffer;
    FreeBlocks& free = buffer.free;
    const std::uint64_t bit = std::uint64_t{1} << chain;
    if (scope.known != 0 || scope.free_changes > CHANGES_IN_MESSAGE || (free.sizes & up_to(chain)) != bit) {
        return nullptr;
    }
    std::byte* const block = buffer.data + std::uint64_t{free.first} * BLOCK_ALIGN;
    const std::uint64_t link = load<std::uint64_t>(block);
    if (chain_of(link) != chain) [[unlikely]] {
        return nullptr;
    }
    const std::uint64_t next = next_in_chain(link);
    if (next != 0) {
        std::byte* const second = buffer.data + next * BLOCK_ALIGN;
        store(second, chain_link(load<std::uint64_t>(second), next_chain(link), chain));
    } else {
        free.sizes = next_chain(link) != 0 ? free.sizes ^ bit : 0;   // the bits of larger blocks can be there for no reason
    }
    free.first = static_cast<std::uint32_t>(next != 0 ? next : next_chain(link));
    free.bytes -= (chain + 1) * BLOCK_ALIGN;
    ++scope.free_changes;
    return block;
}

// The caller counts the bytes.
XBUFFER_INLINE void add_free(Scope& scope, std::byte* block, std::uint32_t bytes) noexcept {
    if (bytes <= MAX_CHAINED) {
        Buffer& buffer = *scope.buffer;
        const std::uint32_t chain = bytes / BLOCK_ALIGN - 1;
        const std::uint64_t bit = std::uint64_t{1} << chain;
        if ((scope.known & bit) == 0) {
            if (add_to_message(scope, block, chain)) {
                return;
            }
            if ((buffer.free.sizes & ~scope.known & up_to(chain)) != 0) {
                read_chains(scope, chain);
            } else {
                scope.known = up_to(chain);   // the message has none of these sizes
            }
        }
        store(block, (buffer.free.sizes & bit) != 0 ? scope.chains[chain] : std::int64_t{0});
        scope.chains[chain] = (block - buffer.data) / std::ptrdiff_t{BLOCK_ALIGN};
        buffer.free.sizes |= bit;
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
                scope.buffer->free.bytes -= bytes;
                ++scope.free_changes;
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

// False if there is no free block to take so many bytes from. The first part of a larger one is taken when an eighth of the
// message is free, and only from a chain that has been read: looking for one costs more than the end of the message.
XBUFFER_INLINE bool may_have_free(const Scope& scope, std::uint64_t bytes) noexcept {
    if (bytes > MAX_CHAINED) {
        return scope.large != 0;
    }
    const Buffer& buffer = *scope.buffer;
    const std::uint64_t sizes = buffer.free.sizes;
    const std::uint64_t smallest = bytes / BLOCK_ALIGN - 1;
    return (sizes >> smallest & 1) != 0 ||
           ((sizes & scope.known) >> smallest != 0 && std::uint64_t{buffer.free.bytes} * 8 >= buffer.used);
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
        read_chains(scope, CHAINS - 1);
    }
    Buffer& buffer = *scope.buffer;
    for (; chains && buffer.free.sizes != 0; buffer.free.sizes &= buffer.free.sizes - 1) {
        const std::uint32_t chain = static_cast<std::uint32_t>(std::countr_zero(buffer.free.sizes));
        for (std::int64_t next = scope.chains[chain]; next != 0;) {
            std::byte* const block = buffer.data + next * BLOCK_ALIGN;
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
    const std::size_t most = scope.buffer->free.bytes / (2 * BLOCK_ALIGN);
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

// must: the program ends if there is no memory. wish: null then, and nothing has happened. The exact ones: no more than that.
enum class Need { must, wish, exact, exact_wish };

// A new block from the end of the message or its last piece. Null: that is full, or the rest of it is not zeroed yet.
XBUFFER_INLINE std::byte* take_from_end(Scope& scope, std::uint64_t bytes) noexcept {
    Buffer& buffer = *scope.buffer;
    if (bytes > buffer.zeroed - buffer.used) [[unlikely]] {
        return nullptr;
    }
    return scope.start + std::exchange(buffer.used, buffer.used + static_cast<std::uint32_t>(bytes));
}
// Zeros more of it. Memory from the heap becomes 0 step by step, shortly before it is used, so a small message does not pay
// for a large block, and nothing that is sent comes from elsewhere in the process.
XBUFFER_INLINE bool zero_more(Scope& scope, std::uint64_t bytes) noexcept {
    Buffer& buffer = *scope.buffer;
    const std::uint64_t room = buffer.pieces != nullptr ? buffer.pieces->bytes : buffer.room;
    if (bytes > room - buffer.used) {
        return false;
    }
    const std::uint64_t zeroed = buffer.zeroed;
    const std::uint64_t step = std::clamp<std::uint64_t>(zeroed / 4, 256, 1024);
    const std::uint64_t target = std::min(std::max(buffer.used + bytes, zeroed + step), room);
    std::memset(scope.start + zeroed, 0, static_cast<std::size_t>(target - zeroed));
    buffer.zeroed = static_cast<std::uint32_t>(target);
    return true;
}

XBUFFER_NOINLINE std::byte* allocate_new(Scope& scope, std::uint32_t bytes, Need need) {
    if (zero_more(scope, bytes)) {
        return take_from_end(scope, bytes);
    }
    Buffer& buffer = *scope.buffer;
    const std::uint64_t all = memory_bytes(buffer);
    // Block sizes that change a little each time would never be used again.
    if (all > (256u << 10) && buffer.free.bytes > all / 4 * 3) {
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
    if constexpr (XBUFFER_DEBUG != 0) {
        static constinit std::atomic<bool> said{false};
        if (bytes / 16 > buffer.limit) {
            hint(said, "a container takes 16 times as much as its buffer may send; try_resize() refuses such a count from outside");
        }
    }
    const std::uint32_t room = buffer.pieces != nullptr ? buffer.pieces->bytes : buffer.room;
    std::uint64_t wanted = std::max<std::uint64_t>(1024, 2 * std::uint64_t{room});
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
    piece->bytes = static_cast<std::uint32_t>(std::min<std::uint64_t>(piece->bytes, left));
    if (const std::uint32_t rest = room - buffer.used; rest != 0) {
        std::memset(scope.start + buffer.zeroed, 0, room - buffer.zeroed);
        buffer.free.bytes += rest;
        add_free(scope, scope.start + buffer.used, rest);
    }
    piece->before = buffer.pieces;
    buffer.pieces = piece;
    ++scope.free_changes;   // or a scope that ends with as many bytes in use as before would look as if nothing had changed
    buffer.used = 0;
    buffer.zeroed = 0;
    scope.start = piece->memory();
    static_cast<void>(zero_more(scope, bytes));   // it fits
    return take_from_end(scope, bytes);
}

// The first block of a chain that has been read.
XBUFFER_INLINE std::byte* take_first(Scope& scope, std::uint32_t chain) noexcept {
    Buffer& buffer = *scope.buffer;
    std::byte* const block = buffer.data + scope.chains[chain] * BLOCK_ALIGN;
    const std::int64_t next = load<std::int64_t>(block);
    scope.chains[chain] = next;
    buffer.free.sizes &= ~(std::uint64_t{next == 0} << chain);
    buffer.free.bytes -= (chain + 1) * BLOCK_ALIGN;
    ++scope.free_changes;
    return block;
}
XBUFFER_NOINLINE std::byte* allocate_slowly(Scope& scope, std::uint32_t bytes, Need need) {
    if (bytes > MAX_CHAINED) {
        if (std::byte* const block = scope.large != 0 ? take_large(scope, bytes) : nullptr) {
            return block;
        }
    }
    while (bytes <= MAX_CHAINED && may_have_free(scope, bytes)) {
        // If it is a larger one, the first part of it. What a growing list leaves behind goes to its neighbors that way, and
        // the list stays the last block, which can grow where it lies.
        const std::uint32_t smallest = bytes / BLOCK_ALIGN - 1;
        const std::uint64_t sizes = scope.buffer->free.sizes >> smallest;
        const std::uint64_t known = scope.known >> smallest;
        const std::uint32_t chain = smallest + static_cast<std::uint32_t>(std::countr_zero((sizes & 1) != 0 ? sizes : sizes & known));
        std::byte* block = take_from_message(scope, chain);
        if (block == nullptr) {
            if ((scope.known >> chain & 1) == 0) {
                read_chains(scope, chain);
                continue;
            }
            block = take_first(scope, chain);
        }
        const std::uint32_t rest = (chain - smallest) * BLOCK_ALIGN;
        scope.buffer->free.bytes += rest;
        if (rest > 2 * BLOCK_ALIGN) {   // hardly anything would fit into less
            add_free(scope, block + bytes, rest);
        }
        return block;
    }
    std::byte* const block = take_from_end(scope, bytes);
    return block != nullptr ? block : allocate_new(scope, bytes, need);
}

// A block of so many bytes, a multiple of 8 and not 0. Its bytes can have any value, but they never come from elsewhere in the
// process, and in a message of a marked type all but the first 8 are 0. try_allocate() calls nothing, so that a function which
// has nothing else to do needs no registers to be saved: null if it takes more than that.
XBUFFER_INLINE std::byte* try_allocate(Scope& scope, std::uint32_t bytes) noexcept {
    if (!may_have_free(scope, bytes)) [[likely]] {
        return take_from_end(scope, bytes);
    }
    const std::uint32_t chain = bytes / BLOCK_ALIGN - 1;
    return chain < CHAINS && ((scope.buffer->free.sizes & scope.known) >> chain & 1) != 0 ? take_first(scope, chain) : nullptr;
}
XBUFFER_INLINE std::byte* allocate(Scope& scope, std::uint32_t bytes, Need need = Need::must) {
    std::byte* const block = try_allocate(scope, bytes);
    return block != nullptr ? block : allocate_slowly(scope, bytes, need);
}

XBUFFER_INLINE bool is_last(const Scope& scope, const std::byte* block_end) noexcept {
    return block_end == scope.start + scope.buffer->used;
}
// Was this in the message before a scope that can be put back?
XBUFFER_INLINE bool is_held(const Scope& scope, const std::byte* block) noexcept {
    return scope.buffer->held && is_within(block, scope.buffer->data, scope.used);
}
// Makes the last block longer where it lies.
XBUFFER_INLINE bool extend_block(Scope& scope, const std::byte* block_end, std::uint32_t bytes) noexcept {
    return is_last(scope, block_end) && !is_held(scope, block_end - 1) &&
           (take_from_end(scope, bytes) != nullptr || (zero_more(scope, bytes) && take_from_end(scope, bytes) != nullptr));
}

// Notes a block for later. False: there is no memory for the list.
XBUFFER_NOINLINE bool note(Noted& noted, std::byte* block, std::uint32_t bytes) noexcept {
    if (noted.count == noted.room) {
        const std::size_t size = noted.count * sizeof(Extent);
        Extent* const more = static_cast<Extent*>(std::malloc(2 * size));
        if (more == nullptr) {
            return false;
        }
        std::memcpy(more, noted.blocks, size);
        if (noted.blocks != noted.few) {
            noted.release(noted.blocks);
        }
        noted.blocks = more;
        noted.release = &release_to_heap;
        noted.room *= 2;
    }
    noted.blocks[noted.count++] = {block, bytes};
    return true;
}
// A block that no container has any more.
XBUFFER_INLINE void use_again(Scope& scope, std::byte* block, std::uint32_t bytes) noexcept {
    Buffer& buffer = *scope.buffer;
    if (is_last(scope, block + bytes)) {
        buffer.used -= bytes;
        return;
    }
    ++scope.free_changes;
    buffer.free.bytes += bytes;
    add_free(scope, block, bytes);
}

#if XBUFFER_POISON
XBUFFER_NOINLINE void use_poisoned_again(Scope& scope) noexcept {
    while (scope.poisoned.count != 0) {
        const Extent block = scope.poisoned.blocks[--scope.poisoned.count];
        ASAN_UNPOISON_MEMORY_REGION(block.start, block.bytes);
        scope.buffer->free.bytes -= block.bytes;
        use_again(scope, block.start, block.bytes);
    }
    scope.poisoned_bytes = 0;
    std::destroy_at(&scope.poisoned);   // a long list goes back to the heap
    std::construct_at(&scope.poisoned);
}
// Until then AddressSanitizer reports whoever still has a reference into the block. A long scope may not take any amount of
// memory for that.
XBUFFER_NOINLINE bool poison(Scope& scope, std::byte* block, std::uint32_t bytes) noexcept {
    if (scope.poisoned_bytes > (std::uint64_t{64} << 20)) {
        use_poisoned_again(scope);
    }
    if (!note(scope.poisoned, block, bytes)) {
        return false;
    }
    ASAN_POISON_MEMORY_REGION(block, bytes);
    scope.poisoned_bytes += bytes;
    scope.buffer->free.bytes += bytes;
    ++scope.free_changes;
    return true;
}
#else
XBUFFER_INLINE void use_poisoned_again(Scope&) noexcept {}
XBUFFER_INLINE bool poison(Scope&, std::byte*, std::uint32_t) noexcept { return false; }
#endif

// Before a block becomes free. False if it has to stay as it is; then it counts as free already.
XBUFFER_NOINLINE bool release_later(Scope& scope, std::byte* block, std::uint32_t bytes) noexcept {
    if (is_held(scope, block)) {
        scope.held->lost |= !note(*scope.held, block, bytes);
        scope.buffer->free.bytes += bytes;
        ++scope.free_changes;
        return false;
    }
    if (scope.buffer->clean) {
        std::memset(block, 0, bytes);
    }
    return !poison(scope, block, bytes);
}
// Can a block of this buffer have to stay?
XBUFFER_INLINE bool may_stay(const Buffer& buffer) noexcept { return buffer.held || XBUFFER_POISON; }
XBUFFER_INLINE bool release_carefully(Scope& scope, std::byte* block, std::uint32_t bytes) noexcept {
    if (may_stay(*scope.buffer)) [[unlikely]] {
        return release_later(scope, block, bytes);
    }
    fill_zero(block, block + bytes);
    return true;
}

XBUFFER_INLINE void release(Scope& scope, std::byte* block, std::uint32_t bytes) noexcept {
    if (scope.buffer->careful && !release_carefully(scope, block, bytes)) [[unlikely]] {
        return;
    }
    use_again(scope, block, bytes);
}
XBUFFER_NOINLINE void use_block_again(Scope& scope, std::byte* block, std::uint32_t bytes) noexcept {
    use_again(scope, block, bytes);
}
// The end of a block that stays. A few bytes are not worth a place in a chain: to find it costs a look at one free block of
// each smaller size, which are seldom in the cache. So they are lost until the message is laid out again.
XBUFFER_INLINE void release_tail(Scope& scope, std::byte* block, std::uint32_t bytes) noexcept {
    if (bytes >= 64 || is_last(scope, block + bytes)) {
        return release(scope, block, bytes);
    }
    if (scope.buffer->careful && !release_carefully(scope, block, bytes)) [[unlikely]] {
        return;
    }
    scope.buffer->free.bytes += bytes;
    ++scope.free_changes;
}

// ---------------------------------------------------------------- the end

// Writes the chains that the scope has read back into the message.
XBUFFER_NOINLINE void write_chains(Scope& scope) noexcept {
    Buffer& buffer = *scope.buffer;
    std::uint64_t first = buffer.free.first;
    for (std::uint64_t left = buffer.free.sizes & scope.known; left != 0;) {
        const std::uint32_t chain = 63 - static_cast<std::uint32_t>(std::countl_zero(left));
        left ^= std::uint64_t{1} << chain;
        const std::uint64_t at = static_cast<std::uint64_t>(scope.chains[chain]);
        std::byte* const block = buffer.data + at * BLOCK_ALIGN;
        store(block, chain_link(load<std::uint64_t>(block), first, chain));
        first = at;
    }
    buffer.free.first = static_cast<std::uint32_t>(first);
}
// All content is in the message, and no large block is free: writes into the message what is in use, and the chains.
XBUFFER_INLINE void write_state(Scope& scope) noexcept {
    if (scope.known != 0) [[unlikely]] {
        write_chains(scope);
    }
    Buffer& buffer = *scope.buffer;
    Header& header = buffer.header();
    header.used = buffer.used;
    header.dead = buffer.free.bytes;
    header.free = buffer.free.first;
}

}  // namespace xbuffer::image
