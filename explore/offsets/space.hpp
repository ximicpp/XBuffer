// Space: the memory of a message, its blocks, and the block of a container. Nothing here knows a type of the program.
//
// The first piece of memory holds a message. When it is full, another piece continues the offsets, so that no reference ends
// while a program changes the message; settle() puts the pieces one behind the other, for which no handle changes.
#pragma once

#include "types.hpp"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string_view>
#include <unordered_set>

namespace off {

inline constexpr u32 SLACK = 32;            // bytes behind the end of a message that a copy may read or write
inline constexpr u64 LARGEST = (u64{1} << 31) - 64;

template <class T>
class ListOf;
template <class K, class V>
class MapOf;
class TextOf;

class Space {
public:
    Space(const Space&) = delete;
    Space& operator=(const Space&) = delete;

    // The way to everything that is not a number: message[hero.name].
    template <class T>
    ListOf<T> operator[](List<T>& list);
    template <class K, class V>
    MapOf<K, V> operator[](Map<K, V>& map);
    TextOf operator[](Text& text);
    template <class T>
    auto operator[](const List<T>& list) const;
    template <class K, class V>
    auto operator[](const Map<K, V>& map) const;
    std::string_view operator[](const Text& text) const;

    // Gives `to` the content of `from`, which may belong to another message. A record of any type.
    template <class T>
    void copy(T& to, const Space& source, const T& from);

    u32 size_bytes() const { return mEnd; }
    u32 dead_bytes() const { return mDead; }

protected:
    template <class>
    friend class ListOf;
    template <class, class>
    friend class MapOf;
    template <class, class, class>
    friend class Entries;
    friend class TextOf;
    friend struct MapBlocks;
    friend struct Walk;

    explicit Space(u32 root_end) : mRootEnd(root_end) {}
    ~Space() {
        release_pieces();
        release(mOwned);
    }

    // ------------------------------------------------ where things are

    OFF_INLINE Bytes at(u32 offset) const {
        if (offset < static_cast<u32>(mLimit)) [[likely]] {
            return mBase + offset;
        }
        const u32 there = offset - static_cast<u32>(mLastFrom);
        return there < static_cast<u32>(mLastRoom) ? mLastBase + there : far(offset);
    }
    OFF_NOINLINE Bytes far(u32 offset) const {
        if (offset >= mEnd) {
            fail("a container of another message");
        }
        const Piece* p = mLast;
        while (p != nullptr && offset < p->from) {
            p = p->before;
        }
        return p == nullptr ? mBase + offset : p->bytes() + (offset - p->from);
    }
    OFF_INLINE Bytes data(const Handle& h) const {
        return at(mine(h).block());
    }
    OFF_INLINE static Room& room_of(Bytes data) { return reinterpret_cast<Room*>(data)[-1]; }
    OFF_INLINE std::string_view text(const Text& t) const {
        if (t.in_place()) {
            return {reinterpret_cast<const char*>(&t) + 1, (t.at & 0xff) >> 2};
        }
        return {reinterpret_cast<const char*>(data(t)), t.size};
    }

    // ------------------------------------------------ blocks

    // Free blocks of up to 256 bytes wait in chains of one size, larger ones in chains for sizes from 2^n on and from
    // 1.5 * 2^n on. The first 8 bytes of a free block name the next one and its own size.
    struct Free {
        u32 next;
        u32 bytes;
    };
    static constexpr u32 SMALL = 256;
    static constexpr u32 CHAINS = 64;
    OFF_INLINE static u32 chain_of(u32 bytes) {
        if (bytes <= SMALL) {
            return bytes / 8 - 1;
        }
        const u32 log = 31 - static_cast<u32>(std::countl_zero(bytes));   // 8 and more
        return std::min(32 + (log - 8) * 2 + (bytes >> (log - 1) & 1), CHAINS - 1);
    }

    OFF_INLINE u32 take(u32 bytes) {
        if (bytes <= SMALL && (mChains >> (bytes / 8 - 1) & 1) != 0) {
            return unchain(bytes / 8 - 1, bytes);
        }
        return bytes <= SMALL && bytes <= mRoom - mEnd ? take_end(bytes) : take_large(bytes);
    }
    OFF_INLINE u32 unchain(u32 chain, u32 bytes) {
        const u32 found = mFree[chain];
        open(at(found), bytes);
        const u32 next = load<Free>(at(found)).next;
        mFree[chain] = next;
        mChains &= ~(u64{next == 0} << chain);
        mDead -= bytes;
        mLedger.note(found);
        return found;
    }
    OFF_INLINE u32 take_end(u32 bytes) {
        const u32 offset = mEnd;
        mEnd += bytes;
        mLedger.note(offset);
        return offset;
    }
    OFF_NOINLINE u32 take_large(u32 bytes) {
        // In its own chain only the first one is looked at; one of a later chain is always long enough. Something small
        // takes a part of a larger one only when the memory is full.
        const u32 own = chain_of(bytes);
        u64 chains = mChains >> own << own;
        if (bytes > SMALL && (chains >> own & 1) != 0 && load_free(own).bytes < bytes) {
            chains &= chains - 1;
        }
        if (chains != 0 && (bytes > SMALL || bytes > mRoom - mEnd)) {
            const u32 chain = static_cast<u32>(std::countr_zero(chains));
            const u32 all = load_free(chain).bytes;
            const u32 found = unchain(chain, all);
            if (all != bytes) {
                mLedger.note(found);
                give(found + bytes, all - bytes);
            }
            return found;
        }
        if (bytes > mRoom - mEnd) {
            add_piece(bytes);
        }
        return take_end(bytes);
    }
    Free load_free(u32 chain) const {
        open(at(mFree[chain]), 8);
        return load<Free>(at(mFree[chain]));
    }
    OFF_INLINE void give(u32 offset, u32 bytes) {
        mLedger.forget(offset);
        if (offset + bytes == mEnd && offset >= mLowest) {
            mEnd = offset;
            return;
        }
        mDead += bytes;
        const u32 chain = chain_of(bytes);
        const Bytes block = at(offset);
        store(block, Free{(mChains >> chain & 1) != 0 ? u32{mFree[chain]} : 0, bytes});
        mFree[chain] = offset;
        mChains |= u64{1} << chain;
        close(block, bytes);
    }

    // ------------------------------------------------ the block of a text or a list

    OFF_INLINE void give_block(const Handle& h, u32 stride) {
        const u32 start = h.block();
        if (h.roomy()) {
            give(start - sizeof(Room), static_cast<u32>(round_up(u64{room_of(data(h)).capacity} * stride) + sizeof(Room)));
        } else {
            give(start, static_cast<u32>(round_up(u64{h.size} * stride)));
        }
    }
    // A block with room for `count` elements, and more to the next multiple of 8. The present ones come along.
    OFF_NOINLINE Bytes grow(Handle& h, u32 stride, u64 count) {
        const u64 all = round_up(count * stride) + sizeof(Room);
        if (all > LARGEST) {
            fail("a message is at most 2 GB");
        }
        const u32 bytes = static_cast<u32>(all);
        const bool had = h.in_block();
        const Bytes old = had ? data(h) : nullptr;
        if (had && h.roomy()) {   // the last block grows where it is
            const u32 start = h.block() - sizeof(Room);
            const u32 before = static_cast<u32>(round_up(u64{room_of(old).capacity} * stride) + sizeof(Room));
            if (start + before == mEnd && start >= mLowest && bytes - before <= mRoom - mEnd) {
                mEnd = start + bytes;
                mLedger.note(start);
                room_of(old).capacity = (bytes - static_cast<u32>(sizeof(Room))) / stride;
                return old;
            }
            if (start + before == mEnd && mLast != nullptr && start == mLast->from) {   // alone in the last piece
                longer_piece(bytes);
                mLedger.note(start);
                Room& room = room_of(data(h));
                room.capacity = (bytes - static_cast<u32>(sizeof(Room))) / stride;
                return reinterpret_cast<Bytes>(&room + 1);
            }
        }
        const u32 offset = take(bytes);
        const Bytes to = at(offset) + sizeof(Room);
        new (to - sizeof(Room)) Room{(bytes - static_cast<u32>(sizeof(Room))) / stride, 0};
        if (had) {
            std::memcpy(to, old, std::size_t{h.size} * stride);
            give_block(h, stride);
        }
        h.at = offset + static_cast<u32>(sizeof(Room));
        return to;
    }
    static constexpr u64 grown(u32 bytes, bool exact) {   // a block without room first becomes a quarter larger
        return u64{bytes} + (exact && bytes >= 256 ? bytes / 4 : bytes);
    }
    // The place of the element behind the last one if the list has room, else null. One comparison finds out that the block has
    // room and lies in the first piece: an exact block has a bit set that is now the highest one. An empty list says 0, and in
    // front of the message stands a capacity of 0.
    OFF_INLINE Bytes room_near(const Handle& h) const {
        const u32 near = std::rotr(static_cast<u32>(mine(h).at), 3);
        Bytes to;
        if (near < static_cast<u32>(mNear)) [[likely]] {
            to = mBase + std::size_t{near} * 8;
        } else {
            const u32 there = near - static_cast<u32>(mLastFrom8);
            if (there >= static_cast<u32>(mLastRoom8)) {
                return nullptr;
            }
            to = mLastBase + std::size_t{there} * 8;
        }
        if (h.size < room_of(to).capacity) [[likely]] {
            return to;
        }
        return nullptr;
    }
    OFF_NOINLINE Bytes room_for_one_slow(Handle& h, u32 stride) {
        const u32 size = h.size;
        if (h.roomy()) {
            const Bytes to = data(h);
            if (size < room_of(to).capacity) {
                return to;
            }
        }
        return grow(h, stride, std::max<u64>(size < 2 ? 4 : size + 1, grown(size * stride, !h.roomy()) / stride));
    }
    OFF_INLINE Bytes room_for_one(Handle& h, u32 stride) {
        const Bytes to = room_near(h);
        return to != nullptr ? to : room_for_one_slow(h, stride);
    }
    OFF_INLINE Bytes room_for(Handle& h, u32 stride, u64 count) {
        if (h.in_block()) {
            const Bytes to = data(h);
            if (count <= (h.roomy() ? u32{room_of(to).capacity} : u32{h.size})) {
                return to;
            }
        }
        return count == 0 ? nullptr : grow(h, stride, count);
    }
    // For fewer elements. A block without room is as long as its content, so it gets shorter.
    OFF_INLINE void shrink(Handle& h, u32 stride, u32 count) {
        if (!h.roomy()) {
            const u32 before = static_cast<u32>(round_up(u64{h.size} * stride));
            const u32 after = static_cast<u32>(round_up(u64{count} * stride));
            if (before != after) {
                if (count != 0) {
                    mLedger.note(h.block());
                }
                give(h.block() + after, before - after);
            }
            if (count == 0) {
                h.at = 0;
            }
        }
        h.size = count;
    }

    // More than IN_PLACE characters. Those of up to 32 are two overlapping moves, without a call.
    OFF_INLINE static void copy_text(Bytes to, const char* from, u32 n) {
        if (n <= 16) {
            const u64 last = load<u64>(from + n - 8);
            std::memcpy(to, from, 8);
            store(to + n - 8, last);
        } else if (n <= 32) {
            struct Half {
                u64 a, b;
            };
            const Half last = load<Half>(from + n - 16);
            std::memcpy(to, from, 16);
            store(to + n - 16, last);
        } else {
            std::memcpy(to, from, n);
        }
    }
    OFF_INLINE void set_text(Text& t, std::string_view s) {
        if (s.size() > LARGEST) {
            fail("a message is at most 2 GB");
        }
        const u32 n = static_cast<u32>(s.size());
        if (t.in_block()) {
            const Bytes to = data(t);
            const u32 room = t.roomy() ? u32{room_of(to).capacity} : static_cast<u32>(round_up(t.size));
            if (n <= room && (n > IN_PLACE || t.roomy())) {
                std::memmove(to, s.data(), n);   // it may be a part of this text
                if (!t.roomy() && round_up(n) != room) {
                    mLedger.note(t.block());
                    give(t.block() + static_cast<u32>(round_up(n)), room - static_cast<u32>(round_up(n)));
                }
                t.size = n;
                return;
            }
        }
        if (n <= IN_PLACE) {
            u64 word = n == 0 ? 0 : 2 | n << 2;
            std::memcpy(reinterpret_cast<char*>(&word) + 1, s.data(), n);
            if (t.in_block()) {
                give_block(t, 1);
            }
            t.at = static_cast<u32>(word);
            t.size = static_cast<u32>(word >> 32);
            return;
        }
        const u32 bytes = static_cast<u32>(round_up(n));
        const u32 offset = take(bytes);   // before the old block goes: `s` may lie in it
        copy_text(at(offset), s.data(), n);
        if (t.in_block()) {
            give_block(t, 1);
        }
        t.at = offset | 1;
        t.size = n;
    }

    // ------------------------------------------------ the memory

    struct Piece {
        Piece* before;
        u32 from;
        u32 unused;
        Bytes bytes() const { return reinterpret_cast<Bytes>(const_cast<Piece*>(this) + 1); }
    };
    static Bytes allocate(std::size_t bytes) {
        void* const memory = std::malloc(bytes);
        if (memory == nullptr) {
            fail("no memory");
        }
        return static_cast<Bytes>(memory);
    }
    void set_limit(u32 to) {
        mLimit = static_cast<Limit>(to);
        mNear = static_cast<Limit>(to / 8);
        see_last();
    }
    void see_last() {
        const u32 from = mLast != nullptr ? mLast->from : 0;
        const u32 room = mLast != nullptr ? mRoom - from : 0;
        mLastBase = mLast != nullptr ? mLast->bytes() : nullptr;
        mLastFrom = static_cast<Limit>(from);
        mLastRoom = static_cast<Limit>(room);
        mLastFrom8 = static_cast<Limit>(from / 8);
        mLastRoom8 = static_cast<Limit>(room / 8);
    }
    // Messages lie on cache lines.
    void adopt(Bytes owned, u32 used, u32 room) {
        release(std::exchange(mOwned, owned));
        mBase = on_line(owned);
        mLedger.enter(owned, std::size_t{room} + 72 + SLACK);
        mEnd = used;
        mRoom = room;
        set_limit(room);
        mLowest = mRootEnd;
    }
    static Bytes on_line(Bytes owned) {
        const Bytes base = owned + 8 + (-(reinterpret_cast<std::uintptr_t>(owned) + 8) & 63);
        store(base - 8, u64{0});
        return base;
    }
    static Bytes allocate_base(u32 room) { return allocate(std::size_t{room} + 72 + SLACK); }

    OFF_NOINLINE void add_piece(u32 bytes) {
        if (u64{mEnd} + bytes > LARGEST) {
            fail("a message is at most 2 GB");
        }
        const u32 room = static_cast<u32>(std::min<u64>(std::max<u64>(2 * u64{mEnd}, bytes + 1024), LARGEST - mEnd));
        Piece* const p = new (allocate(sizeof(Piece) + room + SLACK)) Piece{mLast, mEnd, 0};
        mLedger.enter(p, sizeof(Piece) + room);
        if (mLast == nullptr) {
            set_limit(mEnd);
            mBaseRoom = mRoom;
        }
        mLast = p;
        mLowest = mEnd;
        mRoom = mEnd + room;
        see_last();
    }
    // For a block that is alone in the last piece and grows: a long one keeps its pages, so nothing is copied.
    void longer_piece(u32 bytes) {
        if (u64{mLast->from} + bytes > LARGEST) {
            fail("a message is at most 2 GB");
        }
        const u32 room = static_cast<u32>(std::min<u64>(u64{bytes} + bytes / 2, LARGEST - mLast->from));
        mLedger.leave(mLast);
        void* const memory = std::realloc(static_cast<void*>(mLast), sizeof(Piece) + room + SLACK);
        if (memory == nullptr) {
            fail("no memory");
        }
        mLast = static_cast<Piece*>(memory);
        mLedger.enter(memory, sizeof(Piece) + room);
        mEnd = mLast->from + bytes;
        mRoom = mLast->from + room;
        see_last();
    }
    void release_pieces() {
        if (mLast != nullptr) {
            mRoom = mBaseRoom;
        }
        while (mLast != nullptr) {
            release(std::exchange(mLast, mLast->before));
        }
        set_limit(mRoom);
    }
    // An empty message, or, with `used`, room for one that arrives.
    void start(u32 room) {
        release_pieces();
        if (room > mRoom || mBase == nullptr) {
            room = static_cast<u32>(round_up(room));
            adopt(allocate_base(room), 0, room);
        }
        open(mBase, mRoom);
        mLedger.clear();
        mEnd = mLowest = mRootEnd;
        mDead = 0;
        mChains = 0;
    }
    OFF_NOINLINE void join() {
        const u32 room = static_cast<u32>(round_up(mEnd + mEnd / 4));
        const Bytes owned = allocate_base(room);
        const Bytes to = on_line(owned);
        copy_out(to);
        const u32 used = mEnd;
        release_pieces();
        adopt(owned, used, room);
    }
    void copy_out(Bytes to) const {
        u32 end = mEnd;
        for (const Piece* p = mLast; p != nullptr; p = p->before) {
            open(p->bytes(), end - p->from);
            std::memcpy(to + p->from, p->bytes(), end - p->from);
            end = p->from;
        }
        open(mBase, end);
        std::memcpy(to, mBase, end);
    }

    // ------------------------------------------------ for finding mistakes

    // OFF_DEBUG knows the memory of all messages, so a handle that lies in one is used with that one only. It also knows the
    // blocks of each, so a handle outside of all messages, such as one in a record on the stack, names a block that exists.
    struct NoLedger {
        void clear() {}
        void note(u32) {}
        void forget(u32) {}
        bool knows(const Handle&) const { return true; }
        bool owns(const Handle&) const { return true; }
        void enter(const void*, std::size_t) {}
        void leave(const void*) {}
    };
    struct Ledger {
        struct Range {
            std::uintptr_t end;
            u64 owner;
        };
        struct All {
            std::mutex mutex;
            std::map<std::uintptr_t, Range> ranges;
            u64 last = 0;
        };
        static All& all() {
            static All* const one = new All;   // never gone, because messages may be static objects
            return *one;
        }
        static u64 new_owner() {
            const std::lock_guard lock(all().mutex);
            return ++all().last;
        }
        std::unordered_set<u32> blocks;
        u64 owner = new_owner();

        void clear() { blocks.clear(); }
        void note(u32 at) { blocks.insert(at); }
        void forget(u32 at) { blocks.erase(at); }
        bool knows(const Handle& h) const {
            return blocks.contains(h.block() - (h.roomy() ? static_cast<u32>(sizeof(Room)) : 0));
        }
        bool owns(const Handle& h) const {
            const auto at = reinterpret_cast<std::uintptr_t>(&h);
            const std::lock_guard lock(all().mutex);
            auto range = all().ranges.upper_bound(at);
            return range == all().ranges.begin() || at >= (--range)->second.end || range->second.owner == owner;
        }
        void enter(const void* memory, std::size_t bytes) {
            const auto at = reinterpret_cast<std::uintptr_t>(memory);
            const std::lock_guard lock(all().mutex);
            all().ranges[at] = {at + bytes, owner};
        }
        void leave(const void* memory) {
            const std::lock_guard lock(all().mutex);
            all().ranges.erase(reinterpret_cast<std::uintptr_t>(memory));
        }
    };
    // Every way from a handle to its content goes through here once.
    template <class H>
    OFF_INLINE H& mine(H& h) const {
        if constexpr (OFF_DEBUG) {
            if (!mLedger.owns(h) || (h.in_block() && !mLedger.knows(h))) {
                fail("a container of another message, or of one that is gone");
            }
        }
        return h;
    }
    void release(void* memory) {
        mLedger.leave(memory);
        std::free(memory);
    }
    OFF_INLINE static void close([[maybe_unused]] Bytes block, [[maybe_unused]] u32 bytes) {
#if OFF_ASAN
        __asan_poison_memory_region(block, bytes);
#endif
    }
    OFF_INLINE static void open([[maybe_unused]] Bytes block, [[maybe_unused]] u32 bytes) {
#if OFF_ASAN
        __asan_unpoison_memory_region(block, bytes);
#endif
    }

    enum class Limit : u32 {};   // no field of a program has this type either

    Bytes mBase = nullptr;
    Limit mLimit{};          // the first offset that is not in mBase
    Limit mNear{};           // the same divided by 8
    Bytes mLastBase = nullptr;   // the last piece, if there is one
    Limit mLastFrom{}, mLastRoom{}, mLastFrom8{}, mLastRoom8{};
    Own mEnd = 0;            // of the used bytes
    Own mRoom = 0;           // where the memory ends
    Own mBaseRoom = 0;       // where mBase ends, while there are other pieces
    Own mDead = 0;           // the bytes in free blocks
    Own mLowest = 0;         // blocks below are not taken back from the end
    u64 mChains = 0;         // which chains of free blocks are not empty
    Piece* mLast = nullptr;
    Bytes mOwned = nullptr;  // mBase as it was allocated
    Own mRootEnd;
    [[no_unique_address]] std::conditional_t<OFF_DEBUG != 0, Ledger, NoLedger> mLedger;
    Own mFree[CHAINS];
};

}  // namespace off
