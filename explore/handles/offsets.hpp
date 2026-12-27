// Prototype H: a handle is {offset from the start of the message, size}, 8 bytes.
//
// Freed blocks up to 512 bytes are used again by blocks of the same size; everything else is added at the end. When the
// memory is full, another piece continues the offsets, so nothing moves; join() puts the pieces one behind the other, for
// which no handle changes and no type is needed. Only pack(), check() and release() follow the table of a type.
#pragma once
#include "types.hpp"

namespace mim {

class Core {
protected:
    Core(u64 type, u32 root_bytes, const Table& root)
        : mType(type), mRootEnd(round_up(sizeof(Header) + root_bytes)), mRoot(&root) {}
    ~Core() {
        release_pieces();
        std::free(mBase);
    }

    // ------------------------------------------------ access

    MIM_INLINE Bytes at(u32 offset) const {
        return offset >= static_cast<u32>(mLimit) ? far(offset) : mBase + offset;
    }
    MIM_NOINLINE Bytes far(u32 offset) const {   // in the newest pieces, mostly
        const Piece* p = mLast;
        while (offset < p->from) {
            p = p->before;
        }
        return p->bytes() + (offset - p->from);
    }
    MIM_INLINE Bytes data(const Handle& h) const { return at(h.at & ~7u); }
    MIM_INLINE static u32 size(const Handle& h, u32) { return h.size; }
    MIM_INLINE std::string_view text(const Handle& h) const {
        if (h.at & 2) {
            return {reinterpret_cast<const char*>(&h) + 1, (h.at & 0xff) >> 2};
        }
        return {reinterpret_cast<const char*>(data(h)), h.size};
    }
    MIM_INLINE static Handle& named(Handle& h) { return h; }   // for slots.hpp it is more
    MIM_INLINE static bool roomy(const Handle& h) { return (h.at & 1) != 0; }
    MIM_INLINE static bool in_block(const Handle& h) { return h.at > 7 && (h.at & 2) == 0; }
    MIM_INLINE static Own& room_of(Bytes data) { return reinterpret_cast<Own*>(data)[-2]; }

    // ------------------------------------------------ blocks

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
    MIM_INLINE void give_block(const Handle& h, u32 stride) {
        const u32 start = h.at & ~7u;
        if (roomy(h)) {
            give(start - 8, round_up(u64{room_of(at(start))} * stride) + 8);
        } else {
            give(start, round_up(u64{h.size} * stride));
        }
    }
    // A block with room for `count` elements; the first `keep` ones come along.
    MIM_NOINLINE Bytes grow(Handle& h, u32 stride, u64 count, u32 keep) {
        const u32 bytes = round_up(count * stride) + 8;
        const bool had = in_block(h);
        Bytes old = nullptr;
        if (had) {
            old = data(h);
            if (roomy(h)) {
                const u32 start = (h.at & ~7u) - 8, before = round_up(u64{room_of(old)} * stride) + 8;
                if (start + before == mEnd && start >= mLowest && bytes - before <= mRoom - mEnd) {
                    mEnd = start + bytes;
                    room_of(old) = (bytes - 8) / stride;
                    return old;
                }
            }
        }
        const u32 offset = take(bytes);
        const Bytes to = at(offset) + 8;
        store(to - 8, u64{(bytes - 8) / stride});
        if (had) {
            std::memcpy(to, old, std::size_t{keep} * stride);
            give_block(h, stride);
        }
        h.at = (offset + 8) | 1;
        return to;
    }
    MIM_INLINE Bytes room_for_one(Handle& h, u32 stride) {
        const u32 size = h.size;
        if (roomy(h)) [[likely]] {
            const Bytes to = data(h);
            if (size < room_of(to)) [[likely]] {
                return to;
            }
        }
        return grow(h, stride, std::max<u64>(size < 2 ? 4 : size + 1, grown(size * stride, !roomy(h)) / stride), size);
    }
    MIM_INLINE Bytes room_for(Handle& h, u32 stride, u32 count) {
        if (in_block(h)) {
            const Bytes to = data(h);
            if (count <= (roomy(h) ? u32{room_of(to)} : u32{h.size})) {
                return to;
            }
        }
        return grow(h, stride, count, h.size);
    }
    MIM_INLINE static void set_size(Handle& h, u32, u32 count) { h.size = count; }
    MIM_INLINE void shrink(Handle& h, u32 stride, u32 count) {
        if (!roomy(h)) {   // an exact block is as long as its size says
            const u32 before = round_up(u64{h.size} * stride), after = round_up(u64{count} * stride);
            if (before != after) {
                give(h.at + after, before - after);
            }
            if (count == 0) {
                h.at = 0;
            }
        }
        h.size = count;
    }

    MIM_INLINE void set_text(Handle& h, std::string_view s) {
        const u32 n = static_cast<u32>(s.size());
        if (in_block(h)) {
            const Bytes to = data(h);
            const u32 room = roomy(h) ? u32{room_of(to)} : round_up(h.size);
            if (n <= room && (n > 7 || roomy(h))) {
                std::memcpy(to, s.data(), n);
                if (!roomy(h) && round_up(n) != room) {   // an exact block is as long as its size says
                    give((h.at & ~7u) + round_up(n), room - round_up(n));
                }
                h.size = n;
                return;
            }
            give_text(h);
        }
        if (n <= 7) {
            u64 word = 2 | n << 2;
            std::memcpy(reinterpret_cast<char*>(&word) + 1, s.data(), n);
            store(&h, n == 0 ? 0 : word);
            return;
        }
        const u32 offset = take(round_up(n));
        std::memcpy(at(offset), s.data(), n);
        h.at = offset;
        h.size = n;
    }
    MIM_INLINE void give_text(const Handle& h) { give_block(h, 1); }

    MIM_NOINLINE void add_piece(u32 bytes) {
        if (mBase == nullptr) {
            return start(std::max(mRootEnd + bytes, 256u));
        }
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
        if (room > mRoom || mBase == nullptr) {
            std::free(mBase);
            mBase = static_cast<Bytes>(std::malloc(round_up(room) + SLACK));
            mRoom = round_up(room);
        }
        std::memset(mBase, 0, mRootEnd);
        mEnd = mLowest = mRootEnd;
        mDead = 0;
        mChains = 0;
    }

    // ------------------------------------------------ whole subtrees

    template <const Table& T>
    MIM_INLINE void release_below(Bytes record) {
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (release(reinterpret_cast<Handle&>(record[T.links[I].at]), *T.links[I].element), ...);
        }(std::make_index_sequence<T.count>());
    }
    MIM_INLINE void release(const Handle& h, const Table& element) {
        if (in_block(h)) {
            if (element.count == 0) {
                give_block(h, element.size);
            } else {
                release_records(h, element);
            }
        }
    }
    MIM_NOINLINE void release_records(const Handle& h, const Table& element) {
        Bytes record = data(h);
        for (u32 i = 0; i != h.size; ++i, record += element.size) {
            for (u32 k = 0; k != element.count; ++k) {
                release(reinterpret_cast<const Handle&>(record[element.links[k].at]), *element.links[k].element);
            }
        }
        give_block(h, element.size);
    }

    // Exact blocks in the order of the fields, nothing dead; or, to go on with, room for what has grown.
    template <bool ROOM>
    Bytes pack_below(Bytes out, Bytes start, Bytes record, u32 count, const Table& t) const {
        const Link* const links_end = t.links + t.count;
        for (; count != 0; --count, record += t.size) {
            for (const Link* link = t.links; link != links_end; ++link) {
                Handle& h = reinterpret_cast<Handle&>(record[link->at]);
                if (!in_block(h)) {
                    continue;
                }
                const Table& element = *link->element;
                const u32 size = h.size, bytes = size * element.size;
                if (size == 0) {
                    h.at = 0;
                    continue;
                }
                const Bytes from = data(h);
                u32 room = 0;
                if constexpr (ROOM) {
                    room = roomy(h) ? kept_room(bytes, room_of(from) * element.size) : 0;
                    if (room != 0) {
                        store(out, u64{room / element.size});
                        out += 8;
                    }
                }
                copy_block(out, from, bytes);
                clear_padding(out, bytes);
                h.at = static_cast<u32>(out - start) | (room != 0);
                const Bytes block = out;
                out += room != 0 ? room : round_up(bytes);
                if (element.count != 0) {
                    out = pack_below<ROOM>(out, start, block, size, element);
                }
            }
        }
        return out;
    }
    template <bool ROOM = false>
    MIM_NOINLINE u32 pack_to(Bytes out) const {
        std::memcpy(out, mBase, mRootEnd);
        const u32 used = static_cast<u32>(pack_below<ROOM>(out + mRootEnd, out, out + sizeof(Header), 1, *mRoot) - out);
        store(out, Header{MARK, used, mType, 0, {}});
        return used;
    }
    // Is it the compact form of some content? Then every block lies where pack() would put it, so none overlap.
    static const std::byte* check_below(const std::byte* next, const std::byte* start, const std::byte* end,
                                        const std::byte* record, u32 count, const Table& t) {
        const Link* const links_end = t.links + t.count;
        for (; count != 0; --count, record += t.size) {
            for (const Link* link = t.links; link != links_end; ++link) {
                const Handle& h = reinterpret_cast<const Handle&>(record[link->at]);
                const Table& element = *link->element;
                const u32 at = h.at, size = h.size;
                if (at <= 7 || (at & 2) != 0) {
                    if (at != 0 && !(element.text && (at & 3) == 2 && (at & 0xff) <= (2 | 7 << 2))) {
                        return nullptr;
                    }
                    continue;
                }
                const u64 bytes = u64{size} * element.size;
                if (at != static_cast<u32>(next - start) || size == 0 || bytes > static_cast<u64>(end - next)) {
                    return nullptr;
                }
                const std::byte* const block = next;
                next += round_up(bytes);
                const u32 pad = static_cast<u32>(round_up(bytes) - bytes);
                if (pad != 0 && load<u64>(next - 8) >> (64 - 8 * pad) != 0) {
                    return nullptr;
                }
                if (element.count != 0) {
                    next = check_below(next, start, end, block, size, element);
                    if (next == nullptr) {
                        return nullptr;
                    }
                }
            }
        }
        return next;
    }
    bool is_compact(const std::byte* message, std::size_t bytes) const {
        const std::byte* const end = message + bytes;
        return bytes >= mRootEnd && bytes % 8 == 0 && load<Header>(message).dead == 0 &&
               check_below(message + mRootEnd, message, end, message + sizeof(Header), 1, *mRoot) == end;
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
        adopt(to, mEnd, room);
    }
    MIM_NOINLINE void tidy() {
        const u32 room = std::max(u32{mRoom}, 2 * mEnd + 1024);   // more than pack_to() needs with all the room it leaves
        const Bytes to = static_cast<Bytes>(std::malloc(room + SLACK));
        adopt(to, pack_to<true>(to), room);
        mDead = 0;
        mChains = 0;
    }
    void adopt(Bytes memory, u32 used, u32 room) {
        release_pieces();
        std::free(std::exchange(mBase, memory));
        mEnd = used;
        mRoom = room;
        mLowest = mRootEnd;
    }
    // Makes one contiguous message of it, with at most a quarter of dead bytes.
    MIM_INLINE void settle() {
        if (mLast != nullptr) [[unlikely]] {
            join();
        }
        if (mDead > mEnd / 4 || (mDead >= 1024 && mDead >= mEnd / 8)) [[unlikely]] {
            tidy();
        }
        *reinterpret_cast<Header*>(mBase) = {MARK, mEnd, mType, mDead, {}};
    }
    MIM_INLINE void receive(const std::byte* message, u32 bytes) {
        if (bytes > mRoom || mLast != nullptr) [[unlikely]] {
            start(bytes);
        }
        std::memcpy(mBase, message, bytes);
        mEnd = bytes;
        mLowest = mRootEnd;
        mDead = reinterpret_cast<Header*>(mBase)->dead;
        mChains = 0;
    }

    Bytes mBase = nullptr;
    Limit mLimit = Limit::none;    // the first offset that is not in mBase
    Own mEnd = 0;            // of the used bytes
    Own mRoom = 0;           // where the memory ends
    Own mBaseRoom = 0;       // where mBase ends, while there are other pieces
    Own mDead = 0;
    Own mLowest = 0;         // blocks below are not taken back from the end
    u64 mChains = 0;         // which chains of free blocks are not empty
    Piece* mLast = nullptr;
    u64 mType;
    Own mRootEnd;
    const Table* mRoot;
    Own mFree[64];
};

}  // namespace mim
