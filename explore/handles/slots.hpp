// Prototype S: a handle is the number of a slot, 4 bytes, and only the directory of slots knows where a block lies and how
// long it is, 8 bytes per slot. As in the page of a database: blocks move without a change in any record, and packing,
// joining and comparing a message need no types.
//
// With MIM_SPLICE (prototype P) the message is always compact: a block that grows pushes everything behind it aside.
#pragma once
#ifndef MIM_SLOTS
#define MIM_SLOTS
#endif
#include "types.hpp"

namespace mim {

class Core {
protected:
    struct Slot {        // blocks are aligned to 8; bit 0 of `at`: {bytes of room, 0} lies in front of the block
        Own at = 0;      // 0 for an empty one
        Own bytes = 0;   // in use; for a free slot the number of the next free one
    };

    Core(u64 type, u32 root_bytes, const Table& root)
        : mType(type), mRootEnd(round_up(sizeof(Header) + root_bytes)), mRoot(&root) {}
    ~Core() {
        release_pieces();
        std::free(mBase);
    }

    // ------------------------------------------------ access

    MIM_INLINE Bytes at(u32 offset) const {
#ifdef MIM_SPLICE
        return mBase + offset;
#else
        return offset >= static_cast<u32>(mLimit) ? far(offset) : mBase + offset;
#endif
    }
    MIM_NOINLINE Bytes far(u32 offset) const {
        const Piece* p = mLast;
        while (offset < p->from) {
            p = p->before;
        }
        return p->bytes() + (offset - p->from);
    }
    MIM_INLINE Slot& slot(const Handle& h) const { return reinterpret_cast<Slot*>(mSlots)[h.slot]; }
    MIM_INLINE Bytes data(const Handle& h) const { return at(slot(h).at & ~7u); }
    MIM_INLINE u32 size(const Handle& h, u32 stride) const { return slot(h).bytes / stride; }
    MIM_INLINE std::string_view text(const Handle& h) const {
        const Slot s = slot(h);
        return {reinterpret_cast<const char*>(at(s.at & ~7u)), s.bytes};
    }
    MIM_INLINE static bool roomy(const Slot& s) { return (s.at & 1) != 0; }
    MIM_INLINE static Own& room_of(Bytes data) { return reinterpret_cast<Own*>(data)[-2]; }

    // The handle itself, for what follows: it stays the same when the record that it lies in moves.
    MIM_INLINE Handle named(Handle& h) {
        if (h.slot == 0) [[unlikely]] {
            const u32 free = free_slot(h);
            return {free};
        }
        return h;
    }
    MIM_INLINE u32 free_slot(Handle& h) {
        const std::ptrdiff_t place = reinterpret_cast<Bytes>(&h) - mBase;
        const Bytes base = mBase;
        if (mFreeSlot == 0) [[unlikely]] {
            add_slots();
        }
        const u32 free = mFreeSlot;
        const bool moved = mBase != base && static_cast<u64>(place) < mEnd;
        (moved ? reinterpret_cast<Handle&>(mBase[place]) : h).slot = free;
        mFreeSlot = slot({free}).bytes;
        slot({free}) = {};
        return free;
    }
    MIM_INLINE void forget(const Handle& h) {
        slot(h) = {0, mFreeSlot};
        mFreeSlot = h.slot;
    }

    // ------------------------------------------------ blocks

#ifndef MIM_SPLICE
    MIM_INLINE u32 take(u32 bytes) {
        if (bytes <= 512) {
            const u32 chain = bytes / 8 - 1;
            if (mChains >> chain & 1) {
                const u32 found = mFree[chain];
                mFree[chain] = load<u32>(at(found));
                mChains &= ~(u64{mFree[chain] == 0} << chain);
                mDead -= bytes;
                return found;
            }
        }
        if (bytes > mRoom - mEnd) [[unlikely]] {
            add_piece(bytes);
        }
        const u32 offset = mEnd;
        mEnd += bytes;
        return offset;
    }
    MIM_INLINE void give(u32 offset, u32 bytes) {
        if (offset + bytes == mEnd && offset >= mLowest) {
            mEnd = offset;
            return;
        }
        mDead += bytes;
        if (bytes <= 512) {
            const u32 chain = bytes / 8 - 1;
            store(at(offset), mChains >> chain & 1 ? mFree[chain] : 0);
            mFree[chain] = offset;
            mChains |= u64{1} << chain;
        }
    }
    MIM_INLINE void give_block(const Slot& s) {
        const u32 start = s.at & ~7u;
        if (start == 0) {
            return;
        }
        if (roomy(s)) {
            give(start - 8, room_of(at(start)) + 8);
        } else {
            give(start, round_up(s.bytes));
        }
    }
    MIM_NOINLINE Bytes grow(const Handle& h, u64 count, u32 keep) {   // both in bytes
        const u32 bytes = round_up(count) + 8;
        const Slot s = slot(h);
        const Bytes old = at(s.at & ~7u);
        if (roomy(s)) {
            const u32 start = (s.at & ~7u) - 8, before = room_of(old) + 8;
            if (start + before == mEnd && start >= mLowest && bytes - before <= mRoom - mEnd) {
                mEnd = start + bytes;
                room_of(old) = bytes - 8;
                return old;
            }
        }
        const u32 offset = take(bytes);
        const Bytes to = at(offset) + 8;
        store(to - 8, u64{bytes - 8});
        std::memcpy(to, old, keep);
        give_block(s);
        slot(h).at = (offset + 8) | 1;
        return to;
    }
    MIM_INLINE Bytes room_for_one(const Handle& h, u32 stride) {
        const u32 start = slot(h).at, bytes = slot(h).bytes;   // one by one, because `bytes` was often just written
        if (start & 1) [[likely]] {
            const Bytes to = at(start & ~7u);
            if (bytes + stride <= room_of(to)) [[likely]] {
                return to;
            }
        }
        return grow(h, std::max<u64>(4 * stride, std::max<u64>(grown(bytes, !(start & 1)), bytes + stride)), bytes);
    }
    MIM_INLINE Bytes room_for(const Handle& h, u32 stride, u32 count) {
        const Slot s = slot(h);
        const Bytes to = at(s.at & ~7u);
        if (count * stride <= (roomy(s) ? u32{room_of(to)} : u32{s.bytes})) {
            return to;
        }
        return grow(h, u64{count} * stride, s.bytes);
    }
    MIM_INLINE void set_size(const Handle& h, u32 stride, u32 count) { slot(h).bytes = count * stride; }
    MIM_INLINE void shrink(const Handle& h, u32 stride, u32 count) {
        Slot& s = slot(h);
        if (!roomy(s)) {   // an exact block is as long as its size says
            const u32 before = round_up(s.bytes), after = round_up(count * stride);
            if (before != after) {
                give(s.at + after, before - after);
            }
            if (count == 0) {
                slot(h).at = 0;
            }
        }
        slot(h).bytes = count * stride;
    }

    MIM_INLINE void set_text(const Handle& h, std::string_view s) {
        const u32 n = static_cast<u32>(s.size());
        Slot& p = slot(h);
        if (p.at != 0) {
            const Bytes to = data(h);
            const u32 room = roomy(p) ? u32{room_of(to)} : round_up(p.bytes);
            if (n <= room && n != 0) {
                std::memcpy(to, s.data(), n);
                if (!roomy(p) && round_up(n) != room) {
                    give(p.at + round_up(n), room - round_up(n));
                }
                p.bytes = n;
                return;
            }
            give_block(p);
            p.at = 0;
        }
        p.bytes = n;
        if (n != 0) {
            const u32 offset = take(round_up(n));
            std::memcpy(at(offset), s.data(), n);
            slot(h).at = offset;   // take() can move nothing, but the compiler must not keep `p`
        }
    }
    void add_slots() {   // the directory is a block like others; it grows by half
        const u32 before = mSlotCount, after = before == 0 ? 8 : before + std::max(8u, before / 2);
        const u32 offset = take(8 * after);
        Slot* const to = reinterpret_cast<Slot*>(at(offset));
        std::memcpy(static_cast<void*>(to), mSlots, 8 * before);
        if (before != 0) {
            give(mSlotsAt, 8 * before);
        }
        mSlots = reinterpret_cast<Bytes>(to);
        mSlotsAt = offset;
        chain_slots(before, after);
    }
#else
    // Nothing is ever dead. The directory lies behind the blocks and moves with them.
    MIM_INLINE void shift(u32 from, u32 by) {   // `by` can stand for a negative number
        if (static_cast<std::int32_t>(by) > 0 && by > mRoom - mEnd) [[unlikely]] {
            enlarge(by);
        }
        std::memmove(mBase + static_cast<u32>(from + by), mBase + from, mEnd - from);
        mEnd += by;
        mSlotsAt += by;
        mSlots = mBase + mSlotsAt;
        u32* const words = reinterpret_cast<u32*>(mSlots);
        const u32 n = 2 * mSlotCount;
        for (u32 i = 0; i != n; i += 2) {
            words[i] += words[i] >= from ? by : 0;
        }
    }
    MIM_NOINLINE void enlarge(u32 by) {
        mRoom = std::max(2 * mEnd, mEnd + by + 256);
        mBase = static_cast<Bytes>(std::realloc(mBase, mRoom + SLACK));
    }
    // Makes the block of a slot `bytes` long.
    MIM_NOINLINE void fit(const Handle& h, u32 bytes) {
        Slot& s = slot(h);
        const u32 before = round_up(s.bytes), after = round_up(bytes);
        s.bytes = bytes;
        if (s.at == 0) {
            if (bytes != 0) {
                const u32 offset = mSlotsAt;
                shift(offset, after);
                slot(h).at = offset;
            }
        } else if (before != after) {
            const u32 end = s.at + before;
            if (bytes == 0) {
                s.at = 0;
            }
            shift(end, after - before);
        }
    }
    MIM_INLINE Bytes room_for_one(const Handle& h, u32 stride) {
        const u32 bytes = slot(h).bytes;
        if (round_up(bytes) - bytes < stride) {
            fit(h, bytes + stride);
        }
        return data(h);
    }
    MIM_INLINE Bytes room_for(const Handle& h, u32 stride, u32 count) {
        if (count * stride > slot(h).bytes) {
            fit(h, count * stride);
        }
        return data(h);
    }
    MIM_INLINE void set_size(const Handle& h, u32 stride, u32 count) { fit(h, count * stride); }
    MIM_INLINE void shrink(const Handle& h, u32 stride, u32 count) { fit(h, count * stride); }
    MIM_INLINE void set_text(const Handle& h, std::string_view s) {
        fit(h, static_cast<u32>(s.size()));
        std::memcpy(data(h), s.data(), s.size());
    }
    MIM_INLINE void give_block(const Slot&) {}
    void add_slots() {
        const u32 before = mSlotCount, after = before == 0 ? 8 : before + 8;
        if (8 * (after - before) > mRoom - mEnd) {
            enlarge(8 * (after - before));
            mSlots = mBase + mSlotsAt;
        }
        mEnd += 8 * (after - before);
        chain_slots(before, after);
    }
#endif
    void chain_slots(u32 before, u32 after) {
        Slot* const all = reinterpret_cast<Slot*>(mSlots);
        if (before == 0) {
            all[0] = {};
            before = 1;
        }
        for (u32 i = before; i != after; ++i) {
            all[i] = {0, i + 1 == after ? u32{mFreeSlot} : i + 1};
        }
        mFreeSlot = before;
        mSlotCount = after;
    }

    MIM_NOINLINE void add_piece(u32 bytes) {
        const u32 room = std::max(2 * mEnd, bytes + 1024);
        Piece* const p = static_cast<Piece*>(std::malloc(sizeof(Piece) + room + SLACK));
        *p = {mLast, mEnd, 0};
        if (mLast == nullptr) {
            mLimit = static_cast<Limit>(u32{mEnd});
            mBaseRoom = mRoom;
        }
        mLast = p;
        mLowest = mEnd;
        mRoom = mEnd + room;
    }
    MIM_NOINLINE void start(u32 room) {
        release_pieces();
        room = std::max(round_up(room), mRootEnd + 128);
        if (room > mRoom || mBase == nullptr) {
            std::free(mBase);
            mBase = static_cast<Bytes>(std::malloc(room + SLACK));
            mRoom = room;
        }
        std::memset(mBase, 0, mRootEnd);
        mEnd = mLowest = mRootEnd;
        mDead = 0;
        mChains = 0;
        mSlotCount = mFreeSlot = 0;
        mSlotsAt = mEnd;
        mSlots = mBase + mEnd;
        add_slots();
    }

    // ------------------------------------------------ whole subtrees

    template <const Table& T>
    MIM_INLINE void release_below(Bytes record) {
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            const Handle all[] = {load<Handle>(record + T.links[I].at)..., Handle{}};
            (release(all[I], *T.links[I].element), ...);
        }(std::make_index_sequence<T.count>());
    }
    MIM_INLINE void release(const Handle h, const Table& element) {
        if (h.slot != 0) {
            release_used(h, element);
        }
    }
    MIM_NOINLINE void release_used(const Handle h, const Table& element) {
        if (element.count != 0) {
            for (u32 done = 0; done != slot(h).bytes; done += element.size) {
                for (u32 k = 0; k != element.count; ++k) {
                    // With MIM_SPLICE the release of a child moves blocks, so the place is looked up again.
                    release(load<Handle>(data(h) + done + element.links[k].at), *element.links[k].element);
                }
            }
        }
#ifdef MIM_SPLICE
        fit(h, 0);
#else
        give_block(slot(h));
#endif
        forget(h);
    }

    // The compact form, without knowing any type: the directory names every block, and no record changes.
    template <bool ROOM = false>
    MIM_NOINLINE u32 pack_to(Bytes out) const {
        std::memcpy(out, mBase, mRootEnd);
        const Slot* const from = reinterpret_cast<const Slot*>(mSlots);
        const u32 count = mSlotCount;
#ifdef MIM_SPLICE
        const u32 slots_at = mEnd - 8 * count;   // nothing is dead, so the blocks are as long together as they were
        u32 next = mRootEnd;
        static thread_local std::string directory;   // copy_block() writes behind the end, so the directory comes last
        directory.resize(8 * count);
        char* const slots = directory.data();
#else
        const u32 slots_at = mRootEnd;
        u32 next = mRootEnd + 8 * count;
        const Bytes slots = out + slots_at;
#endif
        for (u32 i = 0; i != count; ++i) {
            const Slot s = from[i];
            if (s.at == 0 || s.bytes == 0) {
                store(slots + 8 * i, s.at == 0 ? s : Slot{});
                continue;
            }
            const Bytes block = at(s.at & ~7u);
            u32 room = 0;
            if constexpr (ROOM) {
                room = roomy(s) ? kept_room(s.bytes, room_of(block)) : 0;
                if (room != 0) {
                    store(out + next, u64{room});
                    next += 8;
                }
            }
            copy_block(out + next, block, s.bytes);
            clear_padding(out + next, s.bytes);
            store(slots + 8 * i, Slot{next | (room != 0), s.bytes});
            next += room != 0 ? room : round_up(s.bytes);
        }
#ifdef MIM_SPLICE
        std::memcpy(out + slots_at, slots, 8 * count);
        const u32 used = mEnd;
#else
        const u32 used = next;
#endif
        store(out, Header{MARK, used, mType, 0, {slots_at, count, mFreeSlot}});
        return used;
    }
    // Is it the compact form? First the directory without types, then that every handle has a slot of its own.
    bool is_compact(const std::byte* message, std::size_t bytes) const {
        const Header h = bytes < mRootEnd ? Header{} : load<Header>(message);
        const u64 directory = u64{h.extra[1]} * 8;
        if (h.dead != 0 || h.extra[1] == 0 || directory + mRootEnd > bytes) {
            return false;
        }
#ifdef MIM_SPLICE
        const u64 slots_at = bytes - directory;
        u64 next = mRootEnd;
#else
        const u64 slots_at = mRootEnd;
        u64 next = mRootEnd + directory;
#endif
        if (h.extra[0] != slots_at) {
            return false;
        }
        const Slot* const slots = reinterpret_cast<const Slot*>(message + slots_at);
        for (u32 i = 0; i != h.extra[1]; ++i) {
            const Slot s = slots[i];
            if (s.at == 0) {
                continue;
            }
            const u32 pad = round_up(s.bytes) - s.bytes;
            if (s.at != next || s.bytes == 0 || s.bytes > bytes - next || s.bytes + u64{pad} > bytes - next) {
                return false;
            }
            next += round_up(s.bytes);
            if (pad != 0 && load<u64>(message + next - 8) >> (64 - 8 * pad) != 0) {
                return false;
            }
        }
#ifdef MIM_SPLICE
        next += directory;
#endif
        if (next != bytes || slots[0].at != 0) {
            return false;
        }
        static thread_local std::string seen;
        seen.assign(h.extra[1], '\0');
        seen[0] = 1;
        for (u32 i = h.extra[2]; i != 0; i = slots[i].bytes) {
            if (i >= h.extra[1] || seen[i] || slots[i].at != 0) {
                return false;
            }
            seen[i] = 1;
        }
        return check_below(message, slots, h.extra[1], message + sizeof(Header), *mRoot, seen.data()) &&
               seen.find('\0') == std::string::npos;
    }
    static bool check_below(const std::byte* message, const Slot* slots, u32 count, const std::byte* record, const Table& t,
                            char* seen) {
        for (u32 i = 0; i != t.count; ++i) {
            const u32 n = reinterpret_cast<const Handle&>(record[t.links[i].at]).slot;
            if (n == 0) {
                continue;
            }
            if (n >= count || seen[n]) {
                return false;
            }
            seen[n] = 1;
            const Table& element = *t.links[i].element;
            const Slot s = slots[n];
            if (s.at == 0 ? s.bytes != 0 : element.size != 1 && s.bytes % element.size != 0) {
                return false;
            }
            for (u32 done = 0; element.count != 0 && done != s.bytes; done += element.size) {
                if (!check_below(message, slots, count, message + s.at + done, element, seen)) {
                    return false;
                }
            }
        }
        return true;
    }

    // ------------------------------------------------ the memory

    struct Piece {
        Piece* before;
        u32 from;
        u32 unused;
        Bytes bytes() const { return reinterpret_cast<Bytes>(const_cast<Piece*>(this) + 1); }
    };
    void release_pieces() {
        if (mLast != nullptr) {
            mRoom = mBaseRoom;
        }
        while (mLast != nullptr) {
            std::free(std::exchange(mLast, mLast->before));
        }
        mLimit = Limit::none;
    }
    MIM_NOINLINE void join() {
        const u32 room = round_up(mEnd + mEnd / 4);
        const Bytes to = static_cast<Bytes>(std::malloc(room + SLACK));
        u32 end = mEnd;
        for (const Piece* p = mLast; p != nullptr; p = p->before) {
            std::memcpy(to + p->from, p->bytes(), end - p->from);
            end = p->from;
        }
        std::memcpy(to, mBase, end);
        adopt(to, mEnd, room, mSlotsAt);
    }
    MIM_NOINLINE void tidy() {
        const u32 room = std::max(u32{mRoom}, 2 * mEnd + 1024);   // more than pack_to() needs with all the room it leaves
        const Bytes to = static_cast<Bytes>(std::malloc(room + SLACK));
        adopt(to, pack_to<true>(to), room, mRootEnd);
        mDead = 0;
        mChains = 0;
    }
    void adopt(Bytes memory, u32 used, u32 room, u32 slots_at) {
        release_pieces();
        std::free(std::exchange(mBase, memory));
        mEnd = used;
        mRoom = room;
        mLowest = mRootEnd;
        mSlotsAt = slots_at;
        mSlots = mBase + slots_at;
    }
    MIM_INLINE void settle() {
        if (mLast != nullptr) [[unlikely]] {
            join();
        }
        if (mDead > mEnd / 4 || (mDead >= 1024 && mDead >= mEnd / 8)) [[unlikely]] {
            tidy();
        }
        *reinterpret_cast<Header*>(mBase) = {MARK, mEnd, mType, mDead, {mSlotsAt, mSlotCount, mFreeSlot}};
    }
    MIM_INLINE void receive(const std::byte* message, u32 bytes) {
        if (bytes > mRoom || mLast != nullptr) [[unlikely]] {
            start(bytes);
        }
        std::memcpy(mBase, message, bytes);
        const Header& h = *reinterpret_cast<const Header*>(mBase);
        mEnd = bytes;
        mLowest = mRootEnd;
        mDead = h.dead;
        mChains = 0;
        mSlotsAt = h.extra[0];
        mSlots = mBase + mSlotsAt;
        mSlotCount = h.extra[1];
        mFreeSlot = h.extra[2];
    }

    Bytes mBase = nullptr;
    Bytes mSlots = nullptr;
    Limit mLimit = Limit::none;
    Own mEnd = 0;
    Own mRoom = 0;
    Own mBaseRoom = 0;
    Own mDead = 0;
    Own mLowest = 0;
    Own mSlotsAt = 0, mSlotCount = 0, mFreeSlot = 0;
    u64 mChains = 0;
    Piece* mLast = nullptr;
    u64 mType;
    Own mRootEnd;
    const Table* mRoot;
    Own mFree[64];
};

}  // namespace mim
