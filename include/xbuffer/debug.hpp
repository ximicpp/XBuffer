// The ledger of a buffer: what a debug build knows about its blocks, to find the mistakes of a program that docs/DESIGN.md names.
// It works in every build, for the checks of C# with a released library. XBUFFER_DEBUG decides whether an XBuffer has one.
//
// - It knows where each block begins and how long it is. Whoever goes from a container to its content comes by here.
// - A block or a piece of memory that nobody needs any more is filled with a pattern and kept for a while. When it is given back
//   the pattern has to be there still: else somebody has written through a reference that had ended.
//
// Without memory for all this it finds less, and nothing else happens.
#pragma once

#include <xbuffer/blocks.hpp>
#include <xbuffer/check.hpp>
#include <xbuffer/config.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/keys.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/memory.hpp>
#include <xbuffer/message.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/walk.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <type_traits>

namespace xbuffer::image {

// ---------------------------------------------------------------- what it remembers

// Numbers or addresses, one behind the other. It does not throw: without memory add() is false.
template <class T>
class Notes {
    static_assert(std::is_trivially_copyable_v<T>);

public:
    Notes() noexcept = default;
    Notes(const Notes&) = delete;
    Notes& operator=(const Notes&) = delete;
    ~Notes() { std::free(mItems); }

    std::size_t size() const noexcept { return mSize; }
    T& operator[](std::size_t index) noexcept { return mItems[index]; }
    void clear() noexcept { mSize = 0; }
    void drop_last() noexcept { --mSize; }
    // The first ones go, the others keep their order.
    void drop_first(std::size_t count) noexcept {
        if (count != 0) {
            mSize -= count;
            std::memmove(mItems, mItems + count, mSize * sizeof(T));
        }
    }
    bool add(const T& item) noexcept {
        if (mSize == mRoom && !make_room(mSize + 1)) {
            return false;
        }
        mItems[mSize++] = item;
        return true;
    }
    // At least this many; new ones are zeros.
    bool extend(std::size_t size) noexcept {
        if (size > mRoom && !make_room(size)) {
            return false;
        }
        if (size > mSize) {
            std::memset(mItems + mSize, 0, (size - mSize) * sizeof(T));
            mSize = size;
        }
        return true;
    }

private:
    bool make_room(std::size_t size) noexcept {
        const std::size_t room = 2 * size + 16;
        void* const items = std::realloc(mItems, room * sizeof(T));
        if (items != nullptr) {
            mItems = static_cast<T*>(items);
            mRoom = room;
        }
        return items != nullptr;
    }

    T* mItems = nullptr;
    std::size_t mSize = 0;
    std::size_t mRoom = 0;
};

struct KeptMemory {
    void (*give_back)(void* memory) noexcept;
    void* memory;
    std::size_t bytes;
};
struct Book : Ledger {
    std::mutex mutex;                 // threads that only read look things up as well
    std::atomic<bool> known{false};   // `blocks` has all of them
    Notes<std::uint32_t> blocks;      // for each 8 bytes of the message: the size of the block that begins there
    Notes<Extent> kept;               // blocks that nobody uses, the oldest one first
    std::size_t kept_bytes = 0;
    Notes<KeptMemory> memories;
    std::byte pattern{0xdd};          // of blocks. Read as a handle, it leads out of every message
};
inline constexpr std::byte OLD_MEMORY{0xdd};
inline constexpr std::uint32_t GIVEN = 1;          // in `blocks`: a block that was here has been given back
inline constexpr std::uint32_t SEEN = 1u << 31;    // there too, for a moment
inline constexpr std::size_t MOST_KEPT = 256u << 10;       // bytes of blocks between two calls that end all references
inline constexpr std::size_t MOST_MEMORIES = 2;            // of each buffer
inline constexpr std::size_t MOST_BYTES = 16u << 20;       // a larger one is given back at once

// The memory of all buffers that have a ledger: does a field lie in another message? It stays until the process ends, for
// buffers that are destroyed late.
struct Everywhere {
    struct Range {
        std::uintptr_t begin;
        std::size_t bytes;
        const Ledger* owner;
    };
    std::mutex mutex;
    Notes<Range> ranges;
};
XBUFFER_COLD Everywhere& everywhere() noexcept {
    alignas(Everywhere) static std::byte memory[sizeof(Everywhere)];
    static Everywhere* const result = ::new (static_cast<void*>(memory)) Everywhere;
    return *result;
}
// Under the mutex.
inline void forget_ranges(Everywhere& all, const Ledger& owner) noexcept {
    for (std::size_t i = all.ranges.size(); i-- != 0;) {
        if (all.ranges[i].owner == &owner) {
            all.ranges[i] = all.ranges[all.ranges.size() - 1];
            all.ranges.drop_last();
        }
    }
}

// ---------------------------------------------------------------- blocks

// The size of the block that begins here, 0 if none does, or GIVEN.
XBUFFER_INLINE std::uint32_t& size_at(Book& book, std::uint32_t offset) noexcept { return book.blocks[offset / BLOCK_ALIGN]; }
XBUFFER_INLINE bool knows(Book& book, const Extent& block) noexcept {
    return block.offset / BLOCK_ALIGN < book.blocks.size() && (size_at(book, block.offset) & ~SEEN) == block.bytes;
}
// The block of a container, if what is in front of the content can be read.
XBUFFER_COLD Extent block_of(Book& book, const Space& space, const Handle& handle, const Contents& contents) noexcept {
    const std::uint32_t begin = handle.content() - (handle.has_room() ? std::uint32_t{sizeof(Room)} : 0);
    if (handle.content() < space.end && begin / BLOCK_ALIGN < book.blocks.size() && size_at(book, begin) > GIVEN) {
        return extent_of(space.windows, handle, contents);
    }
    return {0, 0};
}

// Calls f(handle, contents) for every container with a block, and goes below it if that says true.
template <class F>
void each_block(const Windows& windows, const std::byte* values, std::size_t count, const Table& table, F& f) noexcept {
    for (; count != 0; --count, values += table.size) {
        for (std::uint32_t i = 0; i != table.slot_count; ++i) {
            const Handle& handle = *object_at<Handle>(values + table.slots[i].offset);
            const Contents& contents = table.slots[i].contents;
            if (!handle.in_block() || !f(handle, contents) || contents.plain) {
                continue;
            }
            if (contents.kind == Kind::vector) {
                each_block(windows, content_of(windows, handle), handle.size, *contents.element, f);
                continue;
            }
            const Parts parts = parts_of(windows, handle, contents.map);
            each_block(windows, parts.keys, handle.size, *contents.element, f);
            for (std::uint32_t k = 0; contents.value->slot_count != 0 && k != handle.size; ++k) {
                each_block(windows, parts.value(k, contents.map), 1, *contents.value, f);
            }
        }
    }
}
// Finds all blocks by a walk through the content. False: there is no memory for what it finds.
XBUFFER_COLD bool learn(Book& book, const Space& space) noexcept {
    if (book.known.load(std::memory_order_acquire)) {
        return true;
    }
    const std::lock_guard lock(book.mutex);
    if (book.known.load(std::memory_order_relaxed)) {
        return true;
    }
    book.blocks.clear();
    if (!book.blocks.extend(space.end / BLOCK_ALIGN)) {
        return false;
    }
    const auto note = [&](const Handle& handle, const Contents& contents) {
        const Extent block = extent_of(space.windows, handle, contents);
        size_at(book, block.offset) = block.bytes;
        return true;
    };
    each_block(space.windows, space.windows.first + sizeof(Header), 1, *space.table, note);
    book.known.store(true, std::memory_order_release);
    return true;
}
// Has every container of the message a block of its own, which the message knows?
XBUFFER_COLD void look_at_all(Book& book, const Space& space) noexcept {
    const std::byte* const root = space.windows.first + sizeof(Header);
    const auto mark = [&](const Handle& handle, const Contents& contents) {
        const Extent block = block_of(book, space, handle, contents);
        if (block.bytes == 0 || !knows(book, block)) {
            fail("a container has a block of another message: its record was moved by hand");
        }
        std::uint32_t& size = size_at(book, block.offset);
        if ((size & SEEN) != 0) {
            fail("two containers have the same block");
        }
        size |= SEEN;
        return true;
    };
    each_block(space.windows, root, 1, *space.table, mark);
    const auto unmark = [&](const Handle& handle, const Contents& contents) {
        size_at(book, extent_of(space.windows, handle, contents).offset) &= ~SEEN;
        return true;
    };
    each_block(space.windows, root, 1, *space.table, unmark);
}

// ---------------------------------------------------------------- the pattern

XBUFFER_COLD void look_at_pattern(const std::byte* place, std::size_t bytes, std::byte pattern) noexcept {
    for (std::size_t i = 0; i != bytes; ++i) {
        if (place[i] != pattern) {
            fail("something was written through a reference that had ended");
        }
    }
}
XBUFFER_COLD void give_back_kept(Book& book, Space& space, std::size_t most) noexcept {
    std::size_t count = 0;
    for (; count != book.kept.size() && book.kept_bytes > most; ++count) {
        const Extent block = book.kept[count];
        std::byte* const place = at(space.windows, block.offset);
        open(place, block.bytes);
        look_at_pattern(place, block.bytes, book.pattern);
        book.kept_bytes -= block.bytes;
    }
    for (std::size_t i = 0; i != count; ++i) {
        const Extent block = book.kept[i];
        space.dead -= block.bytes;
        give_untold(space, block.offset, block.bytes);
    }
    book.kept.drop_first(count);
}
XBUFFER_COLD void give_back_memories(Book& book, std::size_t most) noexcept {
    while (book.memories.size() > most) {
        const KeptMemory old = book.memories[0];
        look_at_pattern(bytes_at(old.memory), old.bytes, OLD_MEMORY);
        old.give_back(old.memory);
        book.memories.drop_first(1);
    }
}

// ---------------------------------------------------------------- what the library calls

struct BookCalls {
    static Book& of(Ledger& self) noexcept { return static_cast<Book&>(self); }

    static void takes(Ledger& self, const Space&, std::uint32_t offset, std::uint32_t bytes) noexcept {
        Book& book = of(self);
        if (!book.known.load(std::memory_order_relaxed)) {
            return;
        }
        if (!book.blocks.extend((std::size_t{offset} + bytes) / BLOCK_ALIGN)) {
            book.known.store(false, std::memory_order_relaxed);
            return;
        }
        std::memset(&size_at(book, offset), 0, std::size_t{bytes} / BLOCK_ALIGN * sizeof(std::uint32_t));
        size_at(book, offset) = bytes;
    }
    // Nobody has a right to this block, or to this end of one.
    static void look_at_gift(Book& book, const Extent& block) noexcept {
        if (block.offset / BLOCK_ALIGN < book.blocks.size()) {
            const std::uint32_t size = size_at(book, block.offset);
            if (size == block.bytes) {
                return;
            }
            if (size == GIVEN) {
                fail("a block is given back twice: a record was copied or moved by hand");
            }
            if (size == 0) {   // the end of a block that has become shorter
                std::uint32_t before = block.offset / BLOCK_ALIGN;
                while (before != 0 && book.blocks[--before] == 0) {
                }
                if (before * BLOCK_ALIGN + book.blocks[before] <= block.offset) {
                    return;
                }
            }
        }
        fail("a block of another message is given back: its record was moved by hand");
    }
    static bool gives(Ledger& self, Space& space, std::uint32_t offset, std::uint32_t bytes) noexcept {
        Book& book = of(self);
        const bool known = book.known.load(std::memory_order_relaxed);
        if (known) {
            look_at_gift(book, {offset, bytes});
            size_at(book, offset) = GIVEN;
        }
        // In a transaction the old bytes may be needed again.
        if (is_held(space) || !book.kept.add({offset, bytes})) {
            return false;
        }
        std::byte* const place = at(space.windows, offset);
        std::memset(place, static_cast<int>(book.pattern), bytes);
        close(place, bytes);
        space.dead += bytes;
        book.kept_bytes += bytes;
        if (book.kept_bytes > MOST_KEPT) {
            give_back_kept(book, space, MOST_KEPT / 2);
        }
        return true;
    }
    static void looks(Ledger& self, const Space& space, const void* field, const Contents* contents) noexcept {
        Book& book = of(self);
        const std::uintptr_t place = address_of(field);
        const bool is_empty = !has_memory(space);
        if (!(is_empty ? place - address_of(space.windows.first) < space.end : is_within(space, place))) {
            Everywhere& all = everywhere();
            const std::lock_guard lock(all.mutex);
            for (std::size_t i = 0; i != all.ranges.size(); ++i) {
                if (all.ranges[i].owner != &self && place - all.ranges[i].begin < all.ranges[i].bytes) {
                    fail("a field of another message");
                }
            }
        }
        if (contents == nullptr || is_empty || !learn(book, space)) {
            return;
        }
        const Handle& handle = *static_cast<const Handle*>(field);
        if (handle.in_block()) {
            const Extent block = block_of(book, space, handle, *contents);
            if (block.bytes == 0 || !knows(book, block)) {
                fail("a field of another message, of a record that was moved by hand, or a reference that has ended");
            }
        }
    }
    static void settles(Ledger& self, Space& space) noexcept {
        Book& book = of(self);
        if (!has_memory(space)) {
            return;
        }
        if (book.known.load(std::memory_order_relaxed)) {
            look_at_all(book, space);
        }
        give_back_kept(book, space, 0);
    }
    static void forgets(Ledger& self) noexcept {
        Book& book = of(self);
        book.known.store(false, std::memory_order_relaxed);
        book.blocks.clear();
        book.kept.clear();
        book.kept_bytes = 0;
    }
    static void moves(Ledger& self, const Space& space) noexcept {
        Everywhere& all = everywhere();
        const std::lock_guard lock(all.mutex);
        forget_ranges(all, self);
        if (has_memory(space)) {
            const std::size_t first = std::size_t{static_cast<std::uint32_t>(space.windows.first_units)} * BLOCK_ALIGN;
            static_cast<void>(all.ranges.add({address_of(space.windows.first), first, &self}));
            std::uint32_t end = space.room;
            for (const Piece* piece = space.pieces; piece != nullptr; piece = piece->before) {
                static_cast<void>(all.ranges.add({address_of(piece->memory()), end - piece->from, &self}));
                end = piece->from;
            }
        }
    }
    static void keeps(Ledger& self, const MemoryFunctions& functions, void* memory, std::size_t bytes) noexcept {
        Book& book = of(self);
        if (XBUFFER_POISON != 0 || bytes > MOST_BYTES || memory == last_reserve.memory ||   // AddressSanitizer keeps it by itself
            !book.memories.add({functions.give_back, memory, bytes})) {
            return functions.give_back(memory);
        }
        std::memset(memory, static_cast<int>(OLD_MEMORY), bytes);
        give_back_memories(book, MOST_MEMORIES);
    }
    static void ends(Ledger& self) noexcept {
        Book& book = of(self);
        {
            Everywhere& all = everywhere();
            const std::lock_guard lock(all.mutex);
            forget_ranges(all, self);
        }
        give_back_memories(book, 0);
        book.~Book();
        std::free(&book);
    }

    static bool is_within(const Space& space, std::uintptr_t place) noexcept {
        std::uint32_t end = space.end;
        for (const Piece* piece = space.pieces; piece != nullptr; piece = piece->before) {
            if (place - address_of(piece->memory()) < end - piece->from) {
                return true;
            }
            end = piece->from;
        }
        return place - address_of(space.windows.first) < end;
    }
};
inline constexpr LedgerCalls BOOK_CALLS{&BookCalls::takes, &BookCalls::gives, &BookCalls::looks, &BookCalls::settles,
                                        &BookCalls::forgets, &BookCalls::moves, &BookCalls::keeps, &BookCalls::ends};

// The space has a ledger from now on, whatever is in it. Without memory it has none.
XBUFFER_COLD void start_ledger(Space& space) noexcept {
    void* const memory = space.ledger == nullptr ? std::malloc(sizeof(Book)) : nullptr;
    if (memory == nullptr) {
        return;
    }
    Book* const book = ::new (memory) Book;
    book->calls = &BOOK_CALLS;
    if ((space.careful & IS_CLEAN) != 0) {   // what is dead in a message for players is 0
        book->pattern = std::byte{0};
    }
    space.ledger = book;
    space.careful |= IS_TOLD;
    BookCalls::moves(*book, space);
}

// ---------------------------------------------------------------- a message from our own servers

// A trusted link carries images, which have blocks with room in any order. In a debug build a receiver goes through them all the
// same: are the blocks inside the message, the flags 0 or 1 and the keys in their order?
struct Sound {
    const std::byte* message;
    std::uint64_t blocks;
    std::uint64_t end;
    std::uint64_t sum = 0;   // as in Reach, so that this ends
};
inline bool are_sound(Sound& sound, const std::byte* values, std::uint32_t count, const Table& table) noexcept;
inline bool is_sound_map(Sound& sound, const std::byte* content, const Contents& contents, std::uint32_t size, const Room* room) noexcept {
    const MapShape& shape = contents.map;
    const std::uint32_t capacity = room != nullptr ? std::uint32_t{room->capacity} : size;
    const std::byte* const places = room != nullptr && room->free != 0 ? content + shape.places(capacity) : nullptr;
    const std::byte* const from = content + shape.values(capacity, room != nullptr);
    if ((places != nullptr && !shape.stays) || (contents.element->slot_count != 0 && !are_sound(sound, content, size, *contents.element))) {
        return false;
    }
    const bool ascend = size == 0 || (contents.key->kind == Kind::string ? texts_ascend(sound.message, content, size)
                                                                         : keys_ascend(*contents.key, content, size));
    for (std::uint32_t i = 0; i != size; ++i) {
        const std::uint32_t place = places != nullptr ? load<std::uint32_t>(places + std::size_t{i} * 4) : i * shape.value;
        if (place % shape.value != 0 || place / shape.value >= capacity || !are_sound(sound, from + place, 1, *contents.value)) {
            return false;
        }
    }
    return ascend;
}
inline bool are_sound(Sound& sound, const std::byte* values, std::uint32_t count, const Table& table) noexcept {
    for (; count != 0; --count, values += table.size) {
        for (std::uint32_t i = 0; i != table.flag_count; ++i) {
            for (std::uint32_t k = 0; k != table.flags[i].count; ++k) {
                if (load<std::uint8_t>(values + table.flags[i].offset + k) > 1) {
                    return false;
                }
            }
        }
        for (std::uint32_t i = 0; i != table.slot_count; ++i) {
            const Contents& contents = table.slots[i].contents;
            const Handle handle = load<Handle>(values + table.slots[i].offset);
            if (contents.kind == Kind::string && handle.in_place()) {
                if (check_text_in_place(load<std::uint64_t>(values + table.slots[i].offset)) != 0) {
                    return false;
                }
                continue;
            }
            if (!handle.in_block()) {
                if (handle.at != 0 || handle.size != 0) {
                    return false;
                }
                continue;
            }
            const std::uint64_t at = handle.content();
            const std::uint64_t front = handle.has_room() ? sizeof(Room) : 0;
            if ((handle.at & 7 & ~EXACT) != 0 || at < sound.blocks + front || at >= sound.end) {
                return false;
            }
            const std::byte* const content = sound.message + at;
            const Room room = front != 0 ? load<Room>(content - sizeof(Room)) : Room{handle.size, 0};
            const std::uint64_t bytes = bytes_for(contents, room.capacity, front != 0);
            sound.sum += front + bytes;
            if (handle.size > room.capacity || bytes > sound.end - at || sound.sum > sound.end) {
                return false;
            }
            if (contents.kind == Kind::map ? !is_sound_map(sound, content, contents, handle.size, front != 0 ? &room : nullptr)
                                           : !are_sound(sound, content, handle.size, *contents.element)) {
                return false;
            }
        }
    }
    return true;
}
XBUFFER_COLD bool is_sound(XBytes message, const Table& table) noexcept {
    Sound sound{message.data(), root_end(table), message.size()};
    return are_sound(sound, message.data() + sizeof(Header), 1, table);
}

}  // namespace xbuffer::image
