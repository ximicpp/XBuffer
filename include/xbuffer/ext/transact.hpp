// transact(): a change that is kept whole or not at all. The function reads the content and names every place it writes;
// only these places are saved, so the cost does not depend on the size of the message.
// docs/rewrite/API.md, "Transactions".
#pragma once

#include <xbuffer/image.hpp>
#include <xbuffer/xbuffer.hpp>

#include <algorithm>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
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
    bool all = false;                  // any byte may differ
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

// Bytes of a message before they were changed, in the order in which they were saved. Behind each range stands where it was.
// The first ones lie in the object, the others in pieces that never move.
class SavedBytes {
public:
    SavedBytes() noexcept : mAt(mFirst), mEnd(mFirst + sizeof(mFirst)) {}
    SavedBytes(const SavedBytes&) = delete;
    SavedBytes& operator=(const SavedBytes&) = delete;
    ~SavedBytes() {
        if (mPieces != nullptr) {
            drop_pieces(mPieces);
        }
    }

    // False only if it was a wish and there is no memory.
    XBUFFER_INLINE bool add(const std::byte* message, std::uint32_t offset, std::uint32_t size, Need need = Need::must) {
        const std::size_t bytes = static_cast<std::size_t>(round_up(size)) + sizeof(Range);
        if (bytes > static_cast<std::size_t>(mEnd - mAt) && !add_piece(bytes, need)) [[unlikely]] {
            return false;
        }
        std::memcpy(mAt, message + offset, size);
        mAt += bytes;
        store(mAt - sizeof(Range), Range{offset, size});
        return true;
    }
    // use(bytes, offset, size), the last one first: so ranges that overlap come back right.
    template <class F>
    XBUFFER_INLINE void backwards(F use) const noexcept {
        const std::byte* at = mAt;
        for (Piece* piece = mPieces;; piece = piece->before) {
            const std::byte* const start = start_of(piece);
            while (at != start) {
                const Range range = load<Range>(at - sizeof(Range));
                at -= sizeof(Range) + round_up(range.size);
                use(at, range.offset, range.size);
            }
            if (piece == nullptr) {
                return;
            }
            at = start_of(piece->before) + piece->place;
        }
    }
    std::size_t bytes() const noexcept {
        std::size_t all = static_cast<std::size_t>(mAt - start_of(mPieces));
        for (const Piece* piece = mPieces; piece != nullptr; piece = piece->before) {
            all += piece->place;
        }
        return all;
    }
    void put_back(std::byte* message) const noexcept {
        backwards([message](const std::byte* bytes, std::uint32_t offset, std::uint32_t size) {
            std::memcpy(message + offset, bytes, size);
        });
    }

private:
    struct Range {
        std::uint32_t offset;
        std::uint32_t size;
    };

    const std::byte* start_of(Piece* piece) const noexcept { return piece != nullptr ? piece->memory() : mFirst; }
    XBUFFER_NOINLINE bool add_piece(std::size_t bytes, Need need) {
        const std::size_t before = static_cast<std::size_t>(mAt - start_of(mPieces));
        Piece* piece = take_spare(bytes);
        if (piece == nullptr) {
            piece = take_piece(std::max<std::size_t>({bytes, 2 * before, 4096}));
        }
        if (piece == nullptr) [[unlikely]] {
            piece = need == Need::wish ? take_piece(bytes) : insist_on_piece(bytes);
            if (piece == nullptr) {
                return false;
            }
        }
        piece->before = mPieces;
        piece->place = static_cast<std::uint32_t>(before);
        mPieces = piece;
        mAt = piece->memory();
        mEnd = mAt + piece->bytes;
        return true;
    }

    std::byte* mAt;
    std::byte* mEnd;
    Piece* mPieces = nullptr;
    alignas(BLOCK_ALIGN) std::byte mFirst[512];
};

// One transaction. What it saved belongs to it, so transactions on different buffers can nest.
class Transaction {
public:
    explicit Transaction(Buffer& buffer) noexcept {
        mStatus = begin(mScope, buffer, &mHeld);
        if (mStatus) [[likely]] {
            mMessage = buffer.data;
        }
    }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    ~Transaction() {  // not committed, also when the function throws: everything is put back
        if (is_open()) {
            put_back();
        }
    }

    const void* root() const noexcept { return is_open() ? root_of(mScope) : nullptr; }  // null: commit() says why
    XStatus commit(ChangedRanges* changed = nullptr) noexcept;
    XStatus refuse() noexcept {
        if (is_open()) {
            put_back();
            mStatus = XErrc::refused;
        }
        return mStatus;
    }

private:
    friend class xbuffer::XWriter;

    bool is_open() const noexcept { return mMessage != nullptr; }
    XBUFFER_NOINLINE void put_back() noexcept {
        mSaved.put_back(std::exchange(mMessage, nullptr));
        give_up(mScope);
    }
    std::size_t size_before() noexcept;
    XErrc check_limit() noexcept;

    // Before the bytes at this place change. New content does not have to be saved.
    XBUFFER_INLINE void save(const void* place, std::uint32_t size) {
        const std::uintptr_t offset = address_of(place) - address_of(mMessage);
        if (offset < mScope.used) [[likely]] {
            mSaved.add(mMessage, static_cast<std::uint32_t>(offset), size);
        } else {
            check_new(place, size);
        }
    }
    XBUFFER_NOINLINE void check_new(const void* place, std::uint32_t size) const noexcept {
        if (place_of(mScope, place, size) == Place::elsewhere) {
            fail("transact(): a place is named that is not in the content of this buffer");
        }
    }
    void save_below(const std::byte* elements, std::uint32_t count, const Table& table);
    void save_for_insert(const Head& head, std::uint32_t stride, std::uint32_t index);
    void save_for_erase(const Head& head, std::uint32_t stride, std::uint32_t index);

    std::byte* mMessage = nullptr;   // the message before the transaction, as long as it is open
    XStatus mStatus;
    Scope mScope;
    SavedBytes mSaved;
    Held mHeld;
};

// The blocks of all containers in these elements, with the room in them, and everything below.
XBUFFER_NOINLINE void Transaction::save_below(const std::byte* elements, std::uint32_t count, const Table& table) {
    for (; count != 0; --count, elements += table.size) {
        for (const Slot *slot = table.slots, *const end = slot + table.slot_count; slot != end; ++slot) {
            Head& head = *const_cast<Head*>(object_at<Head>(elements + slot->offset));
            if (head.in_block()) {
                const Extent block = extent_of(head, slot->stride, slot->text);
                save(block.start, block.bytes);
                if (!slot->plain) {
                    save_below(head.data(), head.size, *slot->element);
                }
            }
        }
    }
}
// Before one element comes in front of the one at `index`. If there is no room for it, all of them go to a new block.
XBUFFER_NOINLINE void Transaction::save_for_insert(const Head& head, std::uint32_t stride, std::uint32_t index) {
    save(&head, sizeof(Head));
    if (head.in_block()) {
        const std::byte* const data = head.data();
        const std::uint32_t size = head.size;
        if (size < capacity_of(head, data)) {
            save(data + std::size_t{index} * stride, (size + 1 - index) * stride);
        }
    }
}
// Before elements from the one at `index` on go or move. A block that is mostly empty then gives back a part.
XBUFFER_NOINLINE void Transaction::save_for_erase(const Head& head, std::uint32_t stride, std::uint32_t index) {
    const std::byte* const data = head.data();
    save(&head, sizeof(Head));
    if (head.has_room()) {
        save(data - sizeof(Room), sizeof(Room));
    }
    save(data + std::size_t{index} * stride, (head.size - index) * stride);
}

// The compact size of the content before the transaction, or 0 without memory to find out: everything is put back for a moment.
XBUFFER_COLD std::size_t Transaction::size_before() noexcept {
    SavedBytes now;
    bool done = true;
    mSaved.backwards([&](const std::byte* bytes, std::uint32_t offset, std::uint32_t size) {
        done = done && now.add(mMessage, offset, size, Need::wish);
        if (done) {
            std::memcpy(mMessage + offset, bytes, size);
        }
    });
    const std::size_t size = done ? compact_size(*mScope.buffer) : 0;
    now.put_back(mMessage);
    return size;
}
// What is over the limit may stay if it was at least as large before.
XBUFFER_COLD XErrc Transaction::check_limit() noexcept {
    const std::size_t size = compact_size(*mScope.buffer);
    if (size <= mScope.buffer->limit) {
        return XErrc::ok;
    }
    const std::size_t before = size_before();
    return before == 0 ? XErrc::no_memory : size <= before ? XErrc::ok : XErrc::over_limit;
}

XBUFFER_NOINLINE XStatus Transaction::commit(ChangedRanges* changed) noexcept {
    if (!is_open()) {
        return mStatus;
    }
    const Buffer& buffer = *mScope.buffer;
    XErrc error = live_bytes(buffer) <= buffer.limit ? XErrc::ok : check_limit();
    if (error == XErrc::ok) [[likely]] {
        EndReport report;
        if (changed != nullptr) {
            report.context = changed;
            report.wrote = [](void* context, std::uint32_t offset, std::uint32_t size) noexcept {
                static_cast<ChangedRanges*>(context)->add(offset, size);
            };
        }
        if (end(mScope, &report) != XErrc::no_memory) [[likely]] {   // over_limit was decided above
            mMessage = nullptr;
            if constexpr (XBUFFER_DEBUG != 0) {
                if (!is_sound(bytes_of(buffer), *buffer.table)) {
                    fail("transact(): the function has written something that is no content, or changed the order of the keys of a map");
                }
            }
            if (changed != nullptr) {
                changed->change = buffer.change;
                changed->all |= report.laid_out;
                mSaved.backwards([changed](const std::byte*, std::uint32_t offset, std::uint32_t size) { changed->add(offset, size); });
            }
            return mStatus;
        }
        error = XErrc::no_memory;
    }
    put_back();
    return mStatus = error;
}

}  // namespace image

// Hands out places to write. Each call saves what it hands out; a value of another buffer ends the program. References are
// valid until the function returns, except those into a container that grew.
class XWriter {
public:
    explicit XWriter(image::Transaction& transaction) noexcept : mTransaction(&transaction) {}
    XWriter(const XWriter&) = delete;
    XWriter& operator=(const XWriter&) = delete;

    template <class X>
    X& write(const X& value) {  // the value and everything below it
        [[maybe_unused]] const std::size_t before = XBUFFER_DEBUG != 0 ? mTransaction->mSaved.bytes() : 0;
        mTransaction->save(&value, sizeof(X));
        if constexpr (!std::is_arithmetic_v<X> && !std::is_enum_v<X>) {
            if constexpr (constexpr const image::Table& TABLE = image::Layout<image::Described<X>::type>::TABLE; TABLE.slot_count != 0) {
                mTransaction->save_below(image::bytes_at(&value), 1, TABLE);
            }
        }
        if constexpr (XBUFFER_DEBUG != 0) {
            static constinit std::atomic<bool> said{false};
            if (mTransaction->mSaved.bytes() - before > (16u << 10)) {
                image::hint(said, "one write() of a transaction saves more than 16 KB; it is faster to name only what changes");
            }
        }
        return const_cast<X&>(value);
    }
    template <class X>
    void write(const X&&) = delete;  // a temporary is not in the buffer

    template <class X>
    X& append(const XVector<X>& vector) {  // a new last element, X{}
        mTransaction->save_for_insert(head_of(vector), sizeof(X), vector.size());
        return const_cast<XVector<X>&>(vector).emplace_back();
    }
    template <class X>
    X& insert(const XVector<X>& vector, const X* at) {  // a new element X{} in front of `at`
        mTransaction->save_for_insert(head_of(vector), sizeof(X), index_of(vector, at));
        return *const_cast<XVector<X>&>(vector).emplace(at);
    }
    template <class X>
    void erase(const XVector<X>& vector, const X* at) {
        mTransaction->save_for_erase(head_of(vector), sizeof(X), index_of(vector, at));
        static_cast<void>(const_cast<XVector<X>&>(vector).erase(at));
    }
    template <class X, std::predicate<const X&> P>
    std::size_t erase_if(const XVector<X>& vector, P predicate) {
        const X* first = vector.begin();
        while (first != vector.end() && !predicate(*first)) {
            ++first;
        }
        if (first == vector.end()) {
            return 0;
        }
        mTransaction->save_for_erase(head_of(vector), sizeof(X), index_of(vector, first));
        // The predicate has seen the elements up to the first one that goes. It is not asked about them again.
        return xbuffer::erase_if(const_cast<XVector<X>&>(vector), [&](const X& element) {
            return &element == first || (&element > first && predicate(element));
        });
    }
    // A position, not an index.
    template <class X>
    X& insert(const XVector<X>& vector, int at) = delete;
    template <class X>
    void erase(const XVector<X>& vector, int at) = delete;

    template <class K, class V>
    V& entry(const XMap<K, V>& map, typename XMap<K, V>::key_argument key) {  // a new entry with V{} if there is none
        const auto place = map.search(key);
        if (place.found) {
            return write(place.at->second);
        }
        const std::uint32_t index = map.index_of(place.at) + place.below;
        save_for_insert(map, index);
        return const_cast<XMap<K, V>&>(map).insert(index, key);
    }
    template <class K, class V>
    bool erase(const XMap<K, V>& map, typename XMap<K, V>::key_argument key) {  // was there an entry?
        const auto place = map.search(key);
        if (place.found) {
            const std::uint32_t index = map.index_of(place.at);
            save_for_erase(map, index);
            const_cast<XMap<K, V>&>(map).erase_at(index);
        }
        return place.found;
    }

private:
    template <class C>
    static const image::Head& head_of(const C& container) noexcept {   // all that a container is
        static_assert(sizeof(C) == sizeof(image::Head));
        return *image::object_at<image::Head>(image::bytes_at(&container));
    }
    template <class X>
    static std::uint32_t index_of(const XVector<X>& vector, const X* at) noexcept {
        return static_cast<std::uint32_t>(at - vector.begin());
    }
    // What XMap::insert() and erase_at() write to the blocks that are there. A place can be saved twice, and one that does not
    // change.
    template <class K, class V>
    void save_for_insert(const XMap<K, V>& map, std::uint32_t index);
    template <class K, class V>
    void save_for_erase(const XMap<K, V>& map, std::uint32_t index);

    image::Transaction* mTransaction;
};

template <class K, class V>
void XWriter::save_for_insert(const XMap<K, V>& map, std::uint32_t index) {
    using namespace image;
    using Map = XMap<K, V>;
    using Entry = typename Map::Entry;
    const Head& head = map.mHead;
    const std::uint32_t size = head.size;
    mTransaction->save(&head, sizeof(head));
    if (!head.in_block() || size == capacity_of(head, head.data())) {
        return;   // it gets another block
    }
    const std::byte* const data = head.data();
    if constexpr (constexpr std::uint32_t SIGN = Map::signpost(); SIGN != 0) {
        const bool had_signs = map.has_signs();
        if (had_signs || size - index > Map::FEW_TO_MOVE) {
            if (front_at(data) != 0) {
                // The signposts from `index` on move by one. If there were none, all of them are written, and the Room says so.
                const std::uint32_t first = had_signs ? index : 0;
                mTransaction->save(signpost_at(data, size, SIGN),
                                   (size + 1 - first) * SIGN + (had_signs ? 0 : std::uint32_t{sizeof(Room)}));
                mTransaction->save(data + std::size_t{size} * sizeof(Entry), sizeof(Entry));
            }
            return;
        }
    }
    mTransaction->save(data + std::size_t{index} * sizeof(Entry), (size + 1 - index) * std::uint32_t{sizeof(Entry)});
}

template <class K, class V>
void XWriter::save_for_erase(const XMap<K, V>& map, std::uint32_t index) {
    using namespace image;
    using Map = XMap<K, V>;
    using Entry = typename Map::Entry;
    const Head& head = map.mHead;
    const std::uint32_t size = head.size;
    const std::byte* const data = head.data();
    mTransaction->save(&head, sizeof(head));
    if (head.has_room()) {
        mTransaction->save(data - sizeof(Room), sizeof(Room));   // a block that is mostly empty gives back a part
    }
    if constexpr (constexpr std::uint32_t SIGN = Map::signpost(); SIGN != 0) {
        const bool had_signs = map.has_signs();
        if (had_signs || (size - 1 - index > Map::FEW_TO_MOVE && head.has_room() && front_at(data) != 0)) {
            const std::byte* const last = data + std::size_t{size - 1} * sizeof(Entry);
            std::uint32_t first = 0;
            std::size_t gap = std::size_t{index} * sizeof(Entry);
            if (had_signs) {
                // Those from `index` on move by one, and that of the last entry gets the place of the gap.
                first = index;
                gap = entry_of(signpost_at(data, index, SIGN), SIGN);
                const auto sign_of = [&](typename Map::key_argument key) {
                    return signpost_at(data, map.index_of(map.search(key).at), SIGN);
                };
                if constexpr (std::is_same_v<K, XString>) {
                    mTransaction->save(sign_of(text_at(last)), SIGN);
                } else {
                    mTransaction->save(sign_of(object_at<Entry>(last)->first), SIGN);
                }
            }
            mTransaction->save(signpost_at(data, size - 1, SIGN), (size - first) * SIGN);
            mTransaction->save(data + gap, sizeof(Entry));
            mTransaction->save(last, sizeof(Entry));
            return;
        }
    }
    mTransaction->save(data + std::size_t{index} * sizeof(Entry), (size - index) * std::uint32_t{sizeof(Entry)});
}

namespace image {

// changed() is asked before the commit where to note what changed: null for nowhere.
template <class T, class F, class C>
XStatus transact(XBuffer<T>& buffer, F&& f, C changed) {
    static_assert(std::is_same_v<std::invoke_result_t<F, const T&, XWriter&>, bool>,
                  "transact(): the function returns bool, true to keep the changes");
    Transaction transaction(buffer_of(buffer));
    if (const void* const root = transaction.root()) {
        XWriter writer(transaction);
        if (!std::forward<F>(f)(*static_cast<const T*>(root), writer)) {
            return transaction.refuse();
        }
    }
    return transaction.commit(changed());
}

}  // namespace image

// Calls f(const T&, XWriter&). If the result is not ok, the image is byte for byte the one before: f returned false
// (refused), the content is over the limit and larger than before (over_limit), or there is no memory (no_memory).
template <class T, class F>
XStatus transact(XBuffer<T>& buffer, F&& f) {
    return image::transact(buffer, std::forward<F>(f), []() -> image::ChangedRanges* { return nullptr; });
}

}  // namespace xbuffer
