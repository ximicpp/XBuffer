// transact(): a change that is kept whole or not at all. The function reads the content as a constant one and names what it
// writes; only this is saved, so the cost does not depend on the size of the message.
// docs/API.md, "Transactions".
#pragma once

#include <xbuffer/ext/changes.hpp>
#include <xbuffer/xbuffer.hpp>

#include <algorithm>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <ranges>
#include <string_view>
#include <type_traits>
#include <utility>

namespace xbuffer {

class XWriter;

namespace image {

// Where an image may differ from an older one, in blocks of 64 bytes: XDeltaSender compares only these. A transaction adds what
// it changed.
struct ChangedRanges {
    static constexpr std::uint32_t BLOCK = 64;

    std::uint64_t* blocks = nullptr;   // a bit for each block
    std::uint32_t size = 0;            // bytes of the image that they stand for. Nothing is said about what lies behind
    std::uint64_t change = 0;          // the image of which this is right
    const std::byte* copy = nullptr;   // of that image, which is compared next

    XBUFFER_INLINE void add(std::uint32_t offset, std::uint32_t bytes) noexcept {
        if (offset < size && bytes != 0) {
            const std::uint32_t last = std::min(offset + bytes, size) - 1;
            for (std::uint32_t block = offset / BLOCK; block <= last / BLOCK; ++block) {
                blocks[block / 64] |= std::uint64_t{1} << block % 64;
                XBUFFER_PREFETCH(copy + std::size_t{block} * BLOCK);
            }
        }
    }
};

// What a transaction has to know to go back, in the order in which it happened: bytes of the message before they were changed, and
// blocks that nobody uses any more. Behind each entry stands which part of the message it is about. The first ones lie in the
// object, the others in pieces of memory that never move.
class SavedBytes {
public:
    SavedBytes() noexcept : mAt(mFirst), mEnd(mFirst + sizeof(mFirst)) {}
    SavedBytes(const SavedBytes&) = delete;
    SavedBytes& operator=(const SavedBytes&) = delete;
    ~SavedBytes() {
        while (mPieces != nullptr) {
            HEAP.give_back(std::exchange(mPieces, mPieces->before));
        }
    }

    // These bytes, which the message has at `offset`.
    XBUFFER_INLINE void add(const std::byte* place, std::uint32_t offset, std::uint32_t size) {
        expect(size);
        write(place, offset, size);
    }
    XBUFFER_INLINE bool try_add(const std::byte* place, std::uint32_t offset, std::uint32_t size) noexcept {
        if (!has_room(size) && !add_piece(entry_of(size), Need::wish)) {
            return false;
        }
        write(place, offset, size);
        return true;
    }
    XBUFFER_INLINE void add_block(std::uint32_t offset, std::uint32_t bytes) noexcept {
        if (has_room(0) || add_piece(entry_of(0), Need::wish)) {
            mAt += entry_of(0);
            store(mAt - sizeof(Range), range_of(offset, bytes | IS_BLOCK));
        }
    }
    // There was no memory for something, or what the program's handler threw has ended a change in the middle. The way back is
    // whole all the same, for nothing changes before it is saved.
    bool has_gap() const noexcept { return mHasGap; }
    // Memory for so many bytes in a few entries. Asks the program's handler, and throws what that throws.
    XBUFFER_INLINE void expect(std::size_t bytes) {
        if (!has_room(bytes)) [[unlikely]] {
            static_cast<void>(add_piece(entry_of(bytes), Need::must));
        }
    }
    // changed(bytes, offset, size) and dead(offset, bytes), the last one first: so ranges that overlap come back right.
    template <class Changed, class IsDead>
    XBUFFER_INLINE void backwards(Changed changed, IsDead dead) const noexcept {
        const std::byte* at = mAt;
        for (Memory* piece = mPieces;; piece = piece->before) {
            const std::byte* const start = start_of(piece);
            while (at != start) {
                const Range range = load<Range>(at - sizeof(Range));
                const std::uint32_t offset = static_cast<std::uint32_t>(range);
                const std::uint32_t size = static_cast<std::uint32_t>(range >> 32);
                if ((size & IS_BLOCK) != 0) {
                    at -= entry_of(0);
                    dead(offset, size & ~IS_BLOCK);
                } else {
                    at -= entry_of(size);
                    changed(at, offset, size);
                }
            }
            if (piece == nullptr) {
                return;
            }
            at = start_of(piece->before) + piece->place;
        }
    }
    void put_back(std::byte* message) const noexcept {
        backwards([message](const std::byte* bytes, std::uint32_t offset, std::uint32_t size) { std::memcpy(message + offset, bytes, size); },
                  [](std::uint32_t, std::uint32_t) {});
    }

private:
    // An offset and, above it, a size. As one number: written in two halves and read as a whole a moment later, each entry of a
    // short transaction would cost the processor 5 ns.
    using Range = std::uint64_t;
    static constexpr Range range_of(std::uint32_t offset, std::uint32_t size) noexcept { return offset | Range{size} << 32; }
    static constexpr std::uint32_t IS_BLOCK = 1u << 31;   // more than any size
    struct alignas(BLOCK_ALIGN) Memory {
        Memory* before;
        std::size_t place;   // how much of the one before is in use
    };

    static constexpr std::size_t entry_of(std::size_t size) noexcept { return static_cast<std::size_t>(round_up(size)) + sizeof(Range); }
    XBUFFER_INLINE bool has_room(std::size_t bytes) const noexcept { return entry_of(bytes) <= static_cast<std::size_t>(mEnd - mAt); }
    XBUFFER_INLINE void write(const std::byte* place, std::uint32_t offset, std::uint32_t size) noexcept {
        std::memcpy(mAt, place, size);
        mAt += entry_of(size);
        store(mAt - sizeof(Range), range_of(offset, size));
    }
    const std::byte* start_of(const Memory* piece) const noexcept { return piece != nullptr ? bytes_at(piece + 1) : mFirst; }
    XBUFFER_NOINLINE bool add_piece(std::size_t bytes, Need need) {
        const std::size_t before = static_cast<std::size_t>(mAt - start_of(mPieces));
        const std::size_t least = sizeof(Memory) + bytes;
        std::size_t taken = std::max<std::size_t>({least, 2 * before, 4096});
        void* memory = HEAP.take(taken);
        if (memory == nullptr) [[unlikely]] {
            const bool before_this = std::exchange(mHasGap, true);   // and it stays so if the handler throws
            taken = least;
            memory = need == Need::must ? insist_on_memory(HEAP, least, least, taken) : HEAP.take(least);
            if (memory == nullptr) {
                return false;
            }
            mHasGap = before_this;
        }
        mPieces = ::new (memory) Memory{mPieces, before};
        mAt = bytes_at(mPieces + 1);
        mEnd = bytes_at(memory) + taken / BLOCK_ALIGN * BLOCK_ALIGN;
        return true;
    }

    std::byte* mAt;
    std::byte* mEnd;
    Memory* mPieces = nullptr;
    bool mHasGap = false;
    alignas(BLOCK_ALIGN) std::byte mFirst[1024];
};

// One transaction. What it saved belongs to it, so transactions on different buffers can nest.
//
// It watches the message: see hold() in changes.hpp and Watches in space.hpp. So it hears of all that the containers do, whoever
// calls them, and only what C++ writes into numbers has to be named. A program that takes the root in another way than from the
// function's argument can write everywhere: then the whole message is saved, once.
class Transaction : private Watcher {
public:
    explicit Transaction(Space& space) noexcept : Watcher{&CALLS}, mSpace(&space), mStatus(hold(space, mHeld)) {
        if (mStatus) [[likely]] {
            watch(space, *this);
            mMessage = space.windows.first;
            mToSave = mHeld.end;
        }
    }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    ~Transaction() {   // not committed, also when the function throws: everything is put back
        if (is_open()) {
            put_back();
        }
    }

    const std::byte* root() const noexcept { return is_open() ? mMessage + sizeof(Header) : nullptr; }   // null: commit() says why
    XStatus commit(ChangedRanges* changed = nullptr) noexcept;
    XStatus refuse() noexcept {
        if (is_open()) {
            put_back();
            mStatus = XErrc::refused;
        }
        return mStatus;
    }

    // Before a program changes `size` bytes here. What is new does not have to be saved. Ends the program if the place is not in
    // this message.
    XBUFFER_INLINE void save(const void* place, std::uint32_t size) {
        const std::uintptr_t offset = address_of(place) - address_of(mMessage);
        if (offset < mToSave) [[likely]] {
            add({static_cast<std::uint32_t>(offset), size});
        } else {
            check_new(place, size);
        }
    }
    // Of these values, whose own bytes are saved already: the blocks of all containers in them, with their room, and so on.
    void save_below(const std::byte* values, std::size_t count, const Table& table);
    XBUFFER_INLINE void check(const void* place, std::uint32_t size) const noexcept {
        if (address_of(place) - address_of(mMessage) >= mHeld.end) [[unlikely]] {
            check_new(place, size);
        }
    }
    // Before the entry at `index` of a map goes.
    XBUFFER_INLINE void expect_erase(const Handle& map, const Contents& contents, std::uint32_t index) {
        const std::uint32_t size = map.size;
        const MapShape& shape = contents.map;
        if (!map.has_room()) {
            expect(static_cast<std::size_t>(shape.bytes(size, false)));
        } else if (size == 1) {   // of a map without entries everything becomes 0
            expect_block(map, contents);
        } else {
            const std::size_t behind = size - index;
            expect(behind * shape.key + (shape.stays ? std::size_t{size} * 4 + shape.value : behind * shape.value));
        }
    }
    // A new last element of a list that has room for it, or null.
    XBUFFER_INLINE std::byte* push(Handle& list, std::uint32_t stride) {
        if (!list.has_room() || before != nullptr) {
            return nullptr;
        }
        std::byte* const content = content_of(mSpace->windows, list);
        const std::uint32_t size = list.size;
        if (size == room_at(content).capacity) {
            return nullptr;
        }
        std::byte* const place = content + std::size_t{size} * stride;
        save(&list, sizeof(Handle));
        save(place, stride);
        list.size = size + 1;
        return place;
    }
    // Before the entries of a map from `index` on make place for one more or come nearer. `end` is their number with the one that
    // comes or goes. If the block stays and only entries move in it, this saves all of it and calls change() without a word to
    // the watcher that this is: that takes half the time.
    template <class F>
    XBUFFER_INLINE auto move_entries(Handle& map, const Contents& contents, std::uint32_t index, std::uint32_t end, F change) {
        const MapShape& shape = contents.map;
        if (!contents.plain || shape.stays || !map.has_room() || before != nullptr) {
            return change();
        }
        std::byte* const content = content_of(mSpace->windows, map);
        const std::uint32_t capacity = room_at(content).capacity;
        if (end > capacity) {
            return change();
        }
        save(&map, sizeof(Handle));
        save(content + std::size_t{index} * shape.key, (end - index) * shape.key);
        save(content + shape.values(capacity, true) + std::size_t{index} * shape.value, (end - index) * shape.value);
        mSpace->watchers = nullptr;
        const auto result = change();
        mSpace->watchers = this;
        return result;
    }
    // Before a change by a function that is noexcept, which saves so many bytes and a few numbers. So what the program's memory
    // handler throws goes through the functions of an XWriter; with those of the buffer it can end the program.
    XBUFFER_INLINE void expect(std::size_t bytes) { mSaved.expect(bytes + 256); }
    // Before one that saves the whole block, or none of it.
    XBUFFER_INLINE void expect_block(const Handle& container, const Contents& contents) {
        if (container.has_room()) {
            expect(static_cast<std::size_t>(bytes_for(contents, room_at(content_of(mSpace->windows, container)).capacity, true)));
        } else {
            expect(0);
        }
    }

private:
    static const Watches CALLS;

    bool is_open() const noexcept { return mMessage != nullptr; }
    XBUFFER_NOINLINE void put_back() noexcept {
        mSaved.put_back(std::exchange(mMessage, nullptr));
        stop_watching(*mSpace, *this);
        go_back(*mSpace, mHeld);
    }
    std::size_t size_before() noexcept;
    XErrc check_limit() noexcept;

    struct Part {
        std::uint32_t offset;
        std::uint32_t size;
    };
    // Both ways meet before the bytes are copied. If GCC knew there that they are few, it would copy them with `rep movs`, which
    // takes 30 ns to begin.
    XBUFFER_INLINE void add(Part part) {
        if (part.size >= LONG) [[unlikely]] {
            part = not_saved(part);
        }
        mSaved.add(mMessage + part.offset, part.offset, part.size);
    }
    // A program that adds ten entries to a map of 1,000 moves the last ones ten times. They are saved once.
    XBUFFER_NOINLINE Part not_saved(Part part) {
        mSaved.expect(std::size_t{part.size} + 32);   // for two entries: what throws comes before the note that they are saved
        const std::uint32_t end = part.offset + part.size;
        for (Saved& saved : mLong) {
            if (part.offset <= saved.end && end >= saved.offset) {
                if (end > saved.end) {
                    mSaved.add(mMessage + saved.end, saved.end, end - saved.end);
                    saved.end = end;
                }
                const std::uint32_t start = saved.offset;
                saved.offset = std::min(start, part.offset);
                return {saved.offset, start - saved.offset};
            }
        }
        mLong[mNextLong++ % std::size(mLong)] = {part.offset, end};
        return part;
    }

    // What the containers change, which can reach over the old end and can lie outside of the message.
    XBUFFER_INLINE void save_old(std::byte* place, std::uint32_t bytes) {
        const std::uintptr_t offset = address_of(place) - address_of(mMessage);
        if (offset >= mToSave) {
            return;
        }
        const std::uint32_t old = mHeld.end - static_cast<std::uint32_t>(offset);
        const bool all = offset == 0 && bytes >= mHeld.end;   // C++ comes in: nobody sees what it writes from now on
        if (all) {
            open(place, old);   // dead blocks as well
        }
        add({static_cast<std::uint32_t>(offset), std::min(bytes, old)});
        if (all) {
            mToSave = 0;
        }
    }
    // An old block goes back only when the transaction has succeeded. Without memory to note it down it cannot succeed.
    bool keep_block(std::uint32_t offset, std::uint32_t bytes) noexcept {
        if (offset >= mHeld.end) {
            return false;
        }
        mKept += bytes;
        mSaved.add_block(offset, bytes);
        return true;
    }
    XBUFFER_NOINLINE void check_new(const void* place, std::uint32_t size) const noexcept {
        if (!is_inside(*mSpace, bytes_at(place), size)) {
            fail("transact(): a place is named that is not in the content of this buffer");
        }
    }

    Space* mSpace;
    std::byte* mMessage = nullptr;   // the first piece, as long as the transaction is open. It does not move
    static constexpr std::uint32_t LONG = 1024;
    struct Saved {
        std::uint32_t offset;
        std::uint32_t end;
    };
    std::uint32_t mToSave = 0;       // bytes from there on that have to be saved before they change: up to the old end, or none
    std::uint32_t mKept = 0;         // bytes of the old blocks that nobody uses any more
    std::uint32_t mNextLong = 0;
    Saved mLong[4]{};                // the last long parts that are saved
    Held mHeld;
    XStatus mStatus;
    SavedBytes mSaved;
};

inline constexpr Watches Transaction::CALLS{
    [](Watcher& self, Space&, std::byte* place, std::uint32_t bytes) { static_cast<Transaction&>(self).save_old(place, bytes); },
    [](Watcher&, Space&, std::byte*, std::uint32_t) noexcept {},
    [](Watcher&, Space&, std::uint32_t, std::uint32_t) noexcept {},
    [](Watcher& self, Space&, std::uint32_t offset, std::uint32_t bytes) noexcept {
        return static_cast<Transaction&>(self).keep_block(offset, bytes);
    }};

XBUFFER_NOINLINE void Transaction::save_below(const std::byte* values, std::size_t count, const Table& table) {
    const Windows& windows = mSpace->windows;
    for (; count != 0; --count, values += table.size) {
        for (const Slot *slot = table.slots, *const end = slot + table.slot_count; slot != end; ++slot) {
            const Handle& container = *object_at<Handle>(values + slot->offset);
            const Contents& contents = slot->contents;
            if (!container.in_block()) {
                continue;
            }
            const Extent block = extent_of(windows, container, contents);
            save(at(windows, block.offset), block.bytes);
            if (contents.plain) {
                continue;
            }
            const std::uint32_t size = container.size;
            if (contents.kind == Kind::vector) {
                save_below(content_of(windows, container), size, *contents.element);
                continue;
            }
            const Parts parts = parts_of(windows, container, contents.map);
            save_below(parts.keys, size, *contents.element);
            for (std::uint32_t i = 0; contents.value->slot_count != 0 && i != size; ++i) {
                save_below(parts.value(i, contents.map), 1, *contents.value);
            }
        }
    }
}

// The compact size of the content before the transaction, or 0 without memory to find out: everything is put back for a moment.
XBUFFER_COLD std::size_t Transaction::size_before() noexcept {
    SavedBytes now;
    bool done = true;
    mSaved.backwards(
        [&](const std::byte* bytes, std::uint32_t offset, std::uint32_t size) {
            done = done && now.try_add(mMessage + offset, offset, size);
            if (done) {
                std::memcpy(mMessage + offset, bytes, size);
            }
        },
        [](std::uint32_t, std::uint32_t) {});
    const std::size_t size = done ? compact_size(*mSpace) : 0;
    now.put_back(mMessage);
    return size;
}
// What is over the limit may stay if it was at least as large before.
XBUFFER_COLD XErrc Transaction::check_limit() noexcept {
    const std::size_t size = compact_size(*mSpace);
    if (size <= mSpace->limit) {
        return XErrc::ok;
    }
    const std::size_t was = size_before();
    return was == 0 ? XErrc::no_memory : size <= was ? XErrc::ok : XErrc::over_limit;
}

XBUFFER_NOINLINE XStatus Transaction::commit(ChangedRanges* changed) noexcept {
    if (!is_open()) {
        return mStatus;
    }
    Space& space = *mSpace;
    if (mSaved.has_gap() || space.end - space.dead - mKept > space.limit) [[unlikely]] {   // with the room in blocks: can be too many
        if (const XErrc error = mSaved.has_gap() ? XErrc::no_memory : check_limit(); error != XErrc::ok) {
            put_back();
            return mStatus = error;
        }
    }
    ChangedRanges nobody;
    ChangedRanges& ranges = changed != nullptr ? *changed : nobody;
    ranges.add(mHeld.end, space.end - mHeld.end);
    mMessage = nullptr;
    stop_watching(space, *this);
    keep(space, mHeld);
    const bool clean = is_clean(space);
    mSaved.backwards([&](const std::byte*, std::uint32_t offset, std::uint32_t size) { ranges.add(offset, size); },
                     [&](std::uint32_t offset, std::uint32_t bytes) {
                         ranges.add(offset, clean ? bytes : std::uint32_t{sizeof(Dead)});
                         give(space, offset, bytes);
                     });
    ranges.change = static_cast<std::uint64_t>(space.change);
    return mStatus;
}

}  // namespace image

// ---------------------------------------------------------------- the writer

// What an XWriter gives for a text of the content: all functions of XStringAccess.
class XStringWriter : private XStringAccess {
public:
    XStringWriter(const XStringWriter&) noexcept = default;
    // The text can be a part of this very string.
    const XStringWriter& operator=(std::string_view text) const {
        assign(text);
        return *this;
    }
    const XStringWriter& operator=(const XStringWriter& other) const { return *this = other.view(); }
    using XStringAccess::append;
    using XStringAccess::assign;
    void clear() const {
        mTransaction->expect_block(*mHandle, image::TEXT);
        XStringAccess::clear();
    }
    using XStringAccess::empty;
    using XStringAccess::size;
    using XStringAccess::view;
    operator std::string_view() const noexcept { return view(); }
    friend bool operator==(const XStringWriter& a, const XStringWriter& b) noexcept { return a.view() == b.view(); }
    friend bool operator==(const XStringWriter& a, std::string_view b) noexcept { return a.view() == b; }
    friend std::strong_ordering operator<=>(const XStringWriter& a, const XStringWriter& b) noexcept { return a.view() <=> b.view(); }
    friend std::strong_ordering operator<=>(const XStringWriter& a, std::string_view b) noexcept { return a.view() <=> b; }

private:
    friend class XWriter;
    XStringWriter(image::Transaction& transaction, XSpace& space, XString& text) noexcept
        : XStringAccess(space[text]), mTransaction(&transaction), mHandle(&image::handle_of(text)) {}

    image::Transaction* mTransaction;
    image::Handle* mHandle;
};

// What an XWriter gives for a list of the content: all functions of XVectorAccess. An element before which it stands is saved when
// it is given out, with everything below it, and a walk gives constants.
template <class T>
class XVectorWriter : private XVectorAccess<T> {
    using Access = XVectorAccess<T>;

public:
    using value_type = T;
    using size_type = std::uint32_t;
    using difference_type = std::ptrdiff_t;
    using reference = const T&;
    using iterator = const T*;

    const T* data() const noexcept { return Access::data(); }
    const T* begin() const noexcept { return Access::begin(); }
    const T* end() const noexcept { return Access::end(); }
    using Access::capacity;
    using Access::empty;
    using Access::size;

    T& operator[](std::size_t index) const;
    T& front() const { return (*this)[0]; }
    T& back() const { return (*this)[std::size_t{size()} - 1]; }

    T& emplace_back() const;   // T{}: fill it in place
    template <class A>
        requires image::Takes<T, A>
    T& emplace_back(A&& value) const;
    void push_back(const T& value) const
        requires std::is_trivially_copyable_v<T>
    {
        static_cast<void>(emplace_back(value));
    }
    void push_back(XTaken<T>&& record) const { Access::push_back(std::move(record)); }
    using Access::append;
    template <std::ranges::input_range R>
        requires image::Takes<T, std::ranges::range_reference_t<R>>
    void assign(R&& elements) const;
    using Access::emplace;
    using Access::insert;
    using Access::reserve;
    void resize(std::size_t count) const;
    bool try_resize(std::size_t count) const;
    void pop_back() const;
    const T* erase(const T* at) const { return erase(at, at + 1); }
    const T* erase(const T* first, const T* last) const;
    const T* erase(int at) const = delete;   // a position, not an index
    [[nodiscard]] typename Access::taken_type extract(const T* at) const;
    typename Access::taken_type extract(int at) const = delete;
    void clear() const;

private:
    friend class XWriter;
    template <class U, std::predicate<const U&> P>
    friend std::size_t erase_if(const XVectorWriter<U>& list, P predicate);
    XVectorWriter(image::Transaction& transaction, XSpace& space, XVector<T>& list) noexcept
        : Access(space[list]), mTransaction(&transaction), mHandle(&image::handle_of(list)) {}

    image::Transaction* mTransaction;
    image::Handle* mHandle;
};

// The same for a map.
template <class K, class V>
class XMapWriter : private XMapAccess<K, V> {
    using Access = XMapAccess<K, V>;

public:
    using key_type = K;
    using mapped_type = V;
    using size_type = std::uint32_t;
    using key_argument = image::KeyArgument<K>;
    using const_iterator = XMapIterator<K, const V>;
    using iterator = const_iterator;

    V& operator[](key_argument key) const;   // the value of the key; a new entry with V{} if there is none
    const_iterator find(key_argument key) const noexcept { return Access::find(key); }
    const_iterator begin() const noexcept { return Access::begin(); }
    const_iterator end() const noexcept { return Access::end(); }
    using Access::contains;
    using Access::empty;
    using Access::reserve;
    using Access::size;
    bool erase(key_argument key) const;                    // was there an entry?
    const_iterator erase(const_iterator at) const;   // the entry behind it
    void clear() const;

private:
    friend class XWriter;
    XMapWriter(image::Transaction& transaction, XSpace& space, XMap<K, V>& map) noexcept
        : Access(space[map]), mTransaction(&transaction), mSpace(&image::space_of(space)), mHandle(&image::handle_of(map)) {}
    void erase_entry(std::uint32_t index) const;

    image::Transaction* mTransaction;
    image::Space* mSpace;
    image::Handle* mHandle;
};

// The same for an XOptional.
template <class T>
class XOptionalWriter : private XOptionalAccess<T> {
    using Access = XOptionalAccess<T>;

public:
    template <class A>
        requires image::Takes<T, A>
    const XOptionalWriter& operator=(A&& value) const {
        mTransaction->expect(sizeof(XOptional<T>));
        Access::operator=(std::forward<A>(value));
        return *this;
    }
    XOptionalWriter(const XOptionalWriter&) noexcept = default;
    XOptionalWriter& operator=(const XOptionalWriter&) = delete;

    T& emplace() const;   // T{}, in place of what was there
    using Access::has_value;
    using Access::operator bool;
    void reset() const;
    T& operator*() const;
    T* operator->() const { return &**this; }

private:
    friend class XWriter;
    XOptionalWriter(image::Transaction& transaction, const Access& access) noexcept : Access(access), mTransaction(&transaction) {}

    image::Transaction* mTransaction;
};

// Gives out places to write, and saves them first. A place in another buffer ends the program. References are valid until the
// function returns, except those into a list or a map that has changed: see XVectorAccess and XMapAccess.
class XWriter {
public:
    XWriter(image::Transaction& transaction, XSpace& space) noexcept : mTransaction(&transaction), mSpace(&space) {}
    XWriter(const XWriter&) = delete;
    XWriter& operator=(const XWriter&) = delete;
    operator XConstSpace() const noexcept { return *mSpace; }   // for a function that reads a part of any message

    // The value and everything below it: what the program does with the reference, also through the buffer, is undone if need be.
    template <class X>
    XBUFFER_INLINE X& write(const X& value) {
        return write(*mTransaction, value);
    }
    template <class X>
    void write(const X&&) = delete;   // a temporary is not in the buffer

    // The same as buffer[field], but each change is undone if need be.
    XStringWriter operator[](const XString& text) { return {*mTransaction, *mSpace, named(text)}; }
    template <class T>
    XVectorWriter<T> operator[](const XVector<T>& list) {
        return {*mTransaction, *mSpace, named(list)};
    }
    template <class K, class V>
    XMapWriter<K, V> operator[](const XMap<K, V>& map) {
        return {*mTransaction, *mSpace, named(map)};
    }
    template <class T>
    XOptionalWriter<T> operator[](const XOptional<T>& optional) {
        return {*mTransaction, (*mSpace)[named(optional)]};
    }

    // Gives `to` the content of `from`, see XSpace::copy().
    template <class X>
    void copy(const X& to, XConstSpace source, const X& from) {
        mTransaction->save(&to, sizeof(X));
        mSpace->copy(const_cast<X&>(to), source, from);
    }

private:
    template <class>
    friend class XVectorWriter;
    template <class, class>
    friend class XMapWriter;
    template <class>
    friend class XOptionalWriter;

    template <class X>
    XBUFFER_INLINE static X& write(image::Transaction& transaction, const X& value) {
        transaction.save(&value, sizeof(X));
        if constexpr (!image::IS_PLAIN<X>) {
            transaction.save_below(image::bytes_at(&value), 1, image::TABLE_OF<X>);
        }
        return const_cast<X&>(value);
    }
    template <class C>
    XBUFFER_INLINE C& named(const C& field) const noexcept {
        mTransaction->check(&field, sizeof(C));
        return const_cast<C&>(field);
    }

    image::Transaction* mTransaction;
    XSpace* mSpace;
};

template <class T>
inline T& XVectorWriter<T>::operator[](std::size_t index) const {
    return XWriter::write(*mTransaction, Access::operator[](index));
}
// The most frequent change does without the way over the functions that tell the watchers.
template <class T>
XBUFFER_INLINE T& XVectorWriter<T>::emplace_back() const {
    std::byte* const place = mTransaction->push(*mHandle, sizeof(T));
    return place != nullptr ? *::new (static_cast<void*>(place)) T{} : Access::emplace_back();
}
template <class T>
template <class A>
    requires image::Takes<T, A>
XBUFFER_INLINE T& XVectorWriter<T>::emplace_back(A&& value) const {
    if constexpr (std::is_same_v<T, XString>) {
        return Access::emplace_back(std::forward<A>(value));
    } else {
        const T made = image::made_from<T>(std::forward<A>(value));
        std::byte* const place = mTransaction->push(*mHandle, sizeof(T));
        return place != nullptr ? *::new (static_cast<void*>(place)) T(made) : Access::emplace_back(made);
    }
}
template <class T>
template <std::ranges::input_range R>
    requires image::Takes<T, std::ranges::range_reference_t<R>>
void XVectorWriter<T>::assign(R&& elements) const {
    if constexpr (image::IS_ARRAY_OF<T, std::ranges::iterator_t<R>, std::ranges::sentinel_t<R>>) {
        mTransaction->expect_block(*mHandle, image::CONTENTS_OF<XVector<T>>);
        Access::assign(std::forward<R>(elements));
    } else {
        const std::uint32_t before = size();
        append(std::forward<R>(elements));
        erase(begin(), begin() + before);
    }
}
template <class T>
inline void XVectorWriter<T>::resize(std::size_t count) const {
    if (count < size()) {
        erase(begin() + count, end());
    } else {
        Access::resize(count);
    }
}
template <class T>
inline bool XVectorWriter<T>::try_resize(std::size_t count) const {
    if (count < size()) {
        resize(count);
        return true;
    }
    return Access::try_resize(count);
}
template <class T>
inline void XVectorWriter<T>::pop_back() const {
    mTransaction->expect(sizeof(T));
    Access::pop_back();
}
template <class T>
inline const T* XVectorWriter<T>::erase(const T* first, const T* last) const {
    mTransaction->expect(static_cast<std::size_t>(image::bytes_at(end()) - image::bytes_at(first)));
    return Access::erase(first, last);
}
template <class T>
inline auto XVectorWriter<T>::extract(const T* at) const -> typename Access::taken_type {
    if constexpr (!std::is_trivially_copyable_v<T>) {
        static_cast<void>(XWriter::write(*mTransaction, *at));   // it goes on with the program, which can change it
    }
    mTransaction->expect(static_cast<std::size_t>(image::bytes_at(end()) - image::bytes_at(at)));
    return Access::extract(at);
}
template <class T>
inline void XVectorWriter<T>::clear() const {
    mTransaction->expect_block(*mHandle, image::CONTENTS_OF<XVector<T>>);
    Access::clear();
}

template <class K, class V>
inline V& XMapWriter<K, V>::operator[](key_argument key) const {
    using namespace image;
    constexpr const Contents& CONTENTS = CONTENTS_OF<XMap<K, V>>;
    const Found place = search<K>(mSpace->windows, content_of(mSpace->windows, *mHandle), mHandle->size, key);
    if (place.found) {
        return XWriter::write(*mTransaction, *object_at<V>(parts_of(mSpace->windows, *mHandle, CONTENTS.map).value(place.index, CONTENTS.map)));
    }
    std::byte* const value = mTransaction->move_entries(*mHandle, CONTENTS, place.index, mHandle->size + 1, [&] {
        return insert_entry(*mSpace, *mHandle, CONTENTS, place.index, new_key<K>(key));
    });
    return *::new (static_cast<void*>(value)) V{};
}
template <class K, class V>
inline void XMapWriter<K, V>::erase_entry(std::uint32_t index) const {
    using namespace image;
    constexpr const Contents& CONTENTS = CONTENTS_OF<XMap<K, V>>;
    mTransaction->expect_erase(*mHandle, CONTENTS, index);
    static_cast<void>(mTransaction->move_entries(*mHandle, CONTENTS, index, mHandle->size, [&] {
        image::erase_entry(*mSpace, *mHandle, CONTENTS, index);
        return true;
    }));
}
template <class K, class V>
inline bool XMapWriter<K, V>::erase(key_argument key) const {
    const image::Found place = image::search<K>(mSpace->windows, image::content_of(mSpace->windows, *mHandle), mHandle->size, key);
    if (place.found) {
        erase_entry(place.index);
    }
    return place.found;
}
template <class K, class V>
inline auto XMapWriter<K, V>::erase(const_iterator at) const -> const_iterator {
    const std::uint32_t index = static_cast<std::uint32_t>(at - begin());
    image::expects(index < size(), "a position belongs to another map, or its map has changed since");
    erase_entry(index);
    return begin() + index;
}
template <class K, class V>
inline void XMapWriter<K, V>::clear() const {
    mTransaction->expect_block(*mHandle, image::CONTENTS_OF<XMap<K, V>>);
    Access::clear();
}

template <class T>
inline T& XOptionalWriter<T>::operator*() const {
    return XWriter::write(*mTransaction, Access::operator*());
}
template <class T>
inline T& XOptionalWriter<T>::emplace() const {
    mTransaction->expect(sizeof(XOptional<T>));
    return Access::emplace();
}
template <class T>
inline void XOptionalWriter<T>::reset() const {
    mTransaction->expect(sizeof(XOptional<T>));
    Access::reset();
}

// Removes the elements for which the predicate is true, and keeps the order of the others. Returns how many were removed.
template <class T, std::predicate<const T&> P>
std::size_t erase_if(const XVectorWriter<T>& list, P predicate) {
    const T* const first = std::ranges::find_if(list, std::ref(predicate));
    if (first == list.end()) {
        return 0;
    }
    const std::uint32_t bytes = static_cast<std::uint32_t>(image::bytes_at(list.end()) - image::bytes_at(first));
    list.mTransaction->save(first, bytes);
    list.mTransaction->expect(bytes);
    // The predicate has seen the elements up to the first one that goes. It is not asked about them again.
    return erase_if(static_cast<const XVectorAccess<T>&>(list), [&](const T& element) {
        return &element == first || (&element > first && predicate(element));
    });
}

namespace image {

// changed() is asked before the commit where to note what changed: null for nowhere.
template <class T, class F, class C>
XStatus transact(XBuffer<T>& buffer, F&& f, C changed) {
    static_assert(std::is_same_v<std::invoke_result_t<F, const T&, XWriter&>, bool>,
                  "transact(): the function returns bool, true to keep the changes");
    Transaction transaction(space_of(buffer));
    if (const std::byte* const root = transaction.root()) {
        XWriter writer(transaction, buffer);
        if (!std::forward<F>(f)(*object_at<T>(root), writer)) {
            return transaction.refuse();
        }
    }
    return transaction.commit(changed());
}

}  // namespace image

// Calls f(const T&, XWriter&). If the result is not ok, the message is byte for byte the one before: f returned false
// (refused), the content is over the limit and larger than before (over_limit), or there is no memory (no_memory).
template <class T, class F>
XStatus transact(XBuffer<T>& buffer, F&& f) {
    return image::transact(buffer, std::forward<F>(f), []() -> image::ChangedRanges* { return nullptr; });
}

}  // namespace xbuffer

template <class T>
inline constexpr bool std::ranges::enable_borrowed_range<xbuffer::XVectorWriter<T>> = true;
template <class K, class V>
inline constexpr bool std::ranges::enable_borrowed_range<xbuffer::XMapWriter<K, V>> = true;
