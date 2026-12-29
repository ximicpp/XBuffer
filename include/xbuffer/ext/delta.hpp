// Byte deltas: XDeltaSender sends the bytes of an image that changed since its last frame, XDeltaReceiver applies them.
// For trusted links, such as a server and its players' clients; what a client sends goes through pack().
// docs/API.md, "Deltas".
#pragma once

#include <xbuffer/ext/changes.hpp>
#include <xbuffer/ext/delta_blocks.hpp>
#include <xbuffer/ext/transact.hpp>
#include <xbuffer/xbuffer.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <string>
#include <utility>

namespace xbuffer {

// What one call wrote.
class [[nodiscard]] XDeltaFrame {
public:
    constexpr XDeltaFrame(XStatus status, std::size_t size, bool whole = false, bool empty = false) noexcept
        : mSize(size), mStatus(status), mWhole(whole), mEmpty(empty) {}

    constexpr explicit operator bool() const noexcept { return bool(mStatus); }
    constexpr XStatus status() const noexcept { return mStatus; }
    constexpr std::size_t size() const noexcept { return mSize; }   // bytes written; with no_space the bytes needed
    constexpr bool whole() const noexcept { return mWhole; }        // it starts from nothing
    constexpr bool empty() const noexcept { return mEmpty; }        // it carries no change: sending it is optional

private:
    std::size_t mSize;
    XStatus mStatus;
    bool mWhole;
    bool mEmpty;
};

namespace image {

// ---------------------------------------------------------------- a frame

// A frame has the bytes in which two images differ, a whole one those in which an image differs from zeros.
//
//   'X' 'D', DELTA_VERSION, flags
//   8 bytes   the stream: every sender takes a random one, and another one with each restart()
//   number    of the frame in the stream. A whole frame for a receiver that joins repeats the last one
//   8 bytes   WHOLE only: the fingerprint of the message
//   number    SIZE only: the bytes of the image, divided by 8
//   BLOCKS only, for each block of 64 bytes that differs:
//     number  2 * blocks between this one and the one before + 1 if another one follows
//     bytes   delta_blocks.hpp
//
// A number has 7 bits in each byte, the lowest first, and the highest bit says that another byte follows. The first 16 bytes
// of an image are not compared: they follow from the frame and the type of the receiver. docs/FORMAT.md, "Delta frames".
inline constexpr std::uint8_t DELTA_VERSION = 1;
inline constexpr std::uint8_t DELTA_WHOLE = 1;
inline constexpr std::uint8_t DELTA_SIZE = 2;
inline constexpr std::uint8_t DELTA_BLOCKS = 4;
inline constexpr std::uint8_t DELTA_CLEAN = 8;   // the image has CLEAN
inline constexpr std::uint32_t DELTA_SKIPPED = 16;
static_assert(DELTA_BLOCK == ChangedRanges::BLOCK && DELTA_SKIPPED == offsetof(Header, dead));

inline constexpr std::uint32_t NUMBER_ROOM = 5;   // for any number
constexpr std::uint32_t number_size(std::uint32_t number) noexcept {
    return number < 0x80 ? 1 : (static_cast<std::uint32_t>(std::bit_width(number)) + 6) / 7;
}
XBUFFER_INLINE std::byte* put_number(std::byte* to, std::uint32_t number) noexcept {
    for (; number >= 0x80; number >>= 7) {
        *to++ = static_cast<std::byte>(number | 0x80);
    }
    *to++ = static_cast<std::byte>(number);
    return to;
}
// False: the frame ends in it, or it has more than 32 bits.
XBUFFER_INLINE bool get_number(const std::byte*& from, const std::byte* end, std::uint32_t& number) noexcept {
    if (from != end && *from < std::byte{0x80}) [[likely]] {
        number = std::to_integer<std::uint32_t>(*from++);
        return true;
    }
    if (end - from >= 2 && from[1] < std::byte{0x80}) [[likely]] {
        number = (std::to_integer<std::uint32_t>(from[0]) & 0x7f) | std::to_integer<std::uint32_t>(from[1]) << 7;
        from += 2;
        return true;
    }
    number = 0;
    for (std::uint32_t shift = 0; from != end && shift != 35; shift += 7) {
        const std::uint32_t byte = std::to_integer<std::uint32_t>(*from++);
        number |= (byte & 0x7f) << shift;
        if (byte < 0x80) {
            return shift != 28 || byte < 0x10;
        }
    }
    return false;
}

struct DeltaHeader {
    std::uint8_t flags = 0;
    std::uint32_t number = 0;
    std::uint64_t stream = 0;
    std::uint64_t type = 0;
    std::uint64_t used = 0;

    static constexpr std::uint32_t start(std::uint8_t flags) noexcept {
        return std::bit_cast<std::uint32_t>(std::array<std::uint8_t, 4>{'X', 'D', DELTA_VERSION, flags});
    }
    bool has(std::uint8_t flag) const noexcept { return (flags & flag) != 0; }
    bool says_nothing() const noexcept { return !has(DELTA_WHOLE | DELTA_SIZE | DELTA_BLOCKS); }

    std::uint32_t size() const noexcept {
        return 12 + number_size(number) + (has(DELTA_WHOLE) ? 8 : 0) +
               (has(DELTA_SIZE) ? number_size(static_cast<std::uint32_t>(used / BLOCK_ALIGN)) : 0);
    }
    std::byte* write(std::byte* to) const noexcept {
        store(to, start(flags));
        store(to + 4, stream);
        to = put_number(to + 12, number);
        if (has(DELTA_WHOLE)) {
            store(to, type);
            to += 8;
        }
        return has(DELTA_SIZE) ? put_number(to, static_cast<std::uint32_t>(used / BLOCK_ALIGN)) : to;
    }
    XErrc read(const std::byte*& from, const std::byte* end, std::uint64_t right_type) noexcept {
        if (end - from < 13) {
            return XErrc::damaged;
        }
        constexpr std::uint32_t OTHERS = ~(start(0) ^ start(DELTA_WHOLE | DELTA_SIZE | DELTA_BLOCKS | DELTA_CLEAN));
        if ((load<std::uint32_t>(from) & OTHERS) != start(0)) {
            return XErrc::wrong_type;
        }
        flags = std::to_integer<std::uint8_t>(from[3]);
        stream = load<std::uint64_t>(from + 4);
        from += 12;
        if (!get_number(from, end, number)) {
            return XErrc::damaged;
        }
        if (has(DELTA_WHOLE)) {
            if (end - from < 8 || !has(DELTA_SIZE)) {
                return XErrc::damaged;
            }
            type = load<std::uint64_t>(from);
            if (type != right_type) {
                return XErrc::wrong_type;
            }
            from += 8;
        }
        std::uint32_t units = 0;
        if (has(DELTA_SIZE) && !get_number(from, end, units)) {
            return XErrc::damaged;
        }
        used = std::uint64_t{units} * BLOCK_ALIGN;
        return XErrc::ok;
    }
};

// ---------------------------------------------------------------- the sender

// The blocks that differ, and the bytes they take in the frame.
class ChangedBlocks {
public:
    struct Block {
        std::uint64_t differ;   // bit i: byte i
        std::uint32_t index;
    };

    ChangedBlocks() noexcept : mBlocks(mFew) {}
    ChangedBlocks(const ChangedBlocks&) = delete;
    ChangedBlocks& operator=(const ChangedBlocks&) = delete;
    ~ChangedBlocks() {
        if (mBlocks != mFew) {
            HEAP.give_back(mBlocks);
        }
    }

    const Block* begin() const noexcept { return mBlocks; }
    const Block* end() const noexcept { return mBlocks + mCount; }
    std::size_t bytes() const noexcept { return mBytes; }

    // Compares the blocks from `first` up to `end` of an image with those `STEP` bytes apart. False: there is no memory.
    template <std::uint32_t STEP = DELTA_BLOCK>
    XBUFFER_INLINE bool compare(const std::byte* image, std::uint32_t used, const std::byte* before, std::uint32_t first,
                                std::uint32_t end) noexcept {
        const std::uint32_t full = std::min(end, used / DELTA_BLOCK);
        std::uint32_t i = first;
        for (; i < full; ++i) {
            const std::uint64_t differ = compare_blocks(image + std::size_t{i} * DELTA_BLOCK, before + std::size_t{i} * STEP);
            if (differ != 0 && !add(i, differ, used)) [[unlikely]] {
                return false;
            }
        }
        if (i < end) {   // the last one, which is not complete
            const std::uint64_t differ = compare_words(image + std::size_t{i} * DELTA_BLOCK, before + std::size_t{i} * STEP,
                                                       used % DELTA_BLOCK / DELTA_WORDS);
            return differ == 0 || add(i, differ, used);
        }
        return true;
    }

private:
    static constexpr std::uint32_t FEW = 64;

    XBUFFER_INLINE bool add(std::uint32_t index, std::uint64_t differ, std::uint32_t used) noexcept {
        if (index == 0) {
            differ &= ~std::uint64_t{0} << DELTA_SKIPPED;
            if (differ == 0) {
                return true;
            }
        }
        if (mCount == mRoom && !take_room(used / DELTA_BLOCK + 1)) [[unlikely]] {
            return false;
        }
        mBytes += number_size(2 * (index - mNext) + 1) + packed_size(differ);
        mNext = index + 1;
        mBlocks[mCount++] = {differ, index};
        return true;
    }
    XBUFFER_NOINLINE bool take_room(std::uint32_t most) noexcept {
        void* const memory = HEAP.take(std::size_t{most} * sizeof(Block));
        if (memory == nullptr) {
            return false;
        }
        mBlocks = static_cast<Block*>(std::memcpy(memory, mFew, sizeof(mFew)));
        mRoom = most;
        return true;
    }

    Block* mBlocks;
    std::uint32_t mCount = 0;
    std::uint32_t mRoom = FEW;
    std::uint32_t mNext = 0;
    std::size_t mBytes = 0;
    Block mFew[FEW];
};

// What a sender knows of its receivers. Behind it lie the bits of `changed`, and then the bytes of the image that they have, with
// zeros up to `room` and for a block more.
struct alignas(DELTA_BLOCK) Stream {
    std::uint64_t id;
    std::uint64_t sent;         // the change number of the image they have
    std::uint32_t number;       // of the next frame
    std::uint32_t used = 0;     // of the image. 0: they have none
    std::uint32_t room;
    ChangedRanges changed;      // since `sent`
    void* owned;
    const MemoryFunctions* memory;   // of the library that made it

    static std::uint64_t bytes_of_bits(std::uint64_t room) noexcept { return (room / DELTA_BLOCK / 64 / 8 + 1) * 64; }
    std::byte* image() noexcept { return bytes_at(this + 1) + bytes_of_bits(room); }
    const std::byte* image() const noexcept { return bytes_at(this + 1) + bytes_of_bits(room); }
};

// A frame that is ready to be written.
struct DeltaPlan {
    DeltaHeader header;
    ChangedBlocks blocks;

    std::size_t size() const noexcept { return header.size() + blocks.bytes(); }
};

XBUFFER_COLD std::uint64_t new_stream_id() noexcept {
    // Both change with time, and with the place where the process has the library.
    return random_start() ^ static_cast<std::uint64_t>(next_change()) * 0x9e37'79b9'7f4a'7c15;
}
// With over_limit the message is there all the same, and so is the frame.
constexpr bool has_message(XErrc result) noexcept { return result == XErrc::ok || result == XErrc::over_limit; }

// XDeltaSender and XDeltaReceiver without the type of the message.
class DeltaSender {
public:
    DeltaSender() noexcept = default;
    DeltaSender(DeltaSender&& other) noexcept : mStream(std::exchange(other.mStream, nullptr)) {}
    DeltaSender& operator=(DeltaSender&& other) noexcept {
        std::swap(mStream, other.mStream);
        return *this;
    }
    ~DeltaSender() { drop(mStream); }

    XDeltaFrame next(Space& space, std::string& out) {
        DeltaPlan plan;
        const XErrc result = compare(space, plan);
        if (!has_message(result)) [[unlikely]] {
            return {result, 0};
        }
        out.resize(plan.size());   // may throw. Nothing has changed yet
        return send(space, plan, reinterpret_cast<std::byte*>(out.data()), result);
    }
    XDeltaFrame next(Space& space, std::span<std::byte> out) noexcept {
        DeltaPlan plan;
        const XErrc result = compare(space, plan);
        if (!has_message(result)) [[unlikely]] {
            return {result, 0};
        }
        return plan.size() <= out.size() ? send(space, plan, out.data(), result) : XDeltaFrame(XErrc::no_space, plan.size());
    }
    XDeltaFrame whole(std::string& out) const {
        DeltaPlan plan;
        if (const XErrc error = compare_with_nothing(plan); error != XErrc::ok) {
            return {error, 0};
        }
        out.resize(plan.size());
        return repeat(plan, reinterpret_cast<std::byte*>(out.data()));
    }
    XDeltaFrame whole(std::span<std::byte> out) const noexcept {
        DeltaPlan plan;
        if (const XErrc error = compare_with_nothing(plan); error != XErrc::ok) {
            return {error, 0};
        }
        return plan.size() <= out.size() ? repeat(plan, out.data()) : XDeltaFrame(XErrc::no_space, plan.size());
    }
    void restart() noexcept {
        if (mStream != nullptr) {
            std::memset(mStream->image(), 0, mStream->used);
            forget_ranges();
            mStream->used = 0;
            mStream->number = 0;
            mStream->id = new_stream_id();
        }
    }

    // Before a transaction: the number of the image if nobody can have changed it since the last next() but transactions of this
    // sender, else 0. changed() then says where it can note what it changes. Null: next() will compare all of it, as it does
    // too if somebody comes in after this.
    std::uint64_t expect_change(const Space& space) const noexcept {
        if (mStream != nullptr) {   // next() follows: what both read of the stream comes while the program changes the content
            XBUFFER_PREFETCH(mStream);
            XBUFFER_PREFETCH(mStream + 1);
        }
        return enter_of(space) == UNTOUCHED ? static_cast<std::uint64_t>(space.change) : 0;
    }
    ChangedRanges* changed(std::uint64_t change) noexcept {
        return mStream != nullptr && mStream->used != 0 && change != 0 && mStream->changed.change == change ? &mStream->changed : nullptr;
    }

private:
    static void drop(Stream* stream) noexcept {
        if (stream != nullptr) {
            stream->memory->give_back(stream->owned);
        }
    }
    void forget_ranges() noexcept {
        std::memset(mStream->changed.blocks, 0, (mStream->used / DELTA_BLOCK / 64 + 1) * sizeof(std::uint64_t));
    }
    bool provide(std::uint32_t used) noexcept;
    XErrc compare(Space& space, DeltaPlan& plan) noexcept;
    XErrc compare_with_nothing(DeltaPlan& plan) const noexcept;
    XDeltaFrame send(const Space& space, const DeltaPlan& plan, std::byte* out, XErrc result) noexcept;
    XDeltaFrame repeat(const DeltaPlan& plan, std::byte* out) const noexcept;

    Stream* mStream = nullptr;
};

// Room for an image of this size. False: there is no memory, and nothing has changed.
XBUFFER_NOINLINE bool DeltaSender::provide(std::uint32_t used) noexcept {
    const std::uint64_t wanted = mStream != nullptr ? with_room(std::uint64_t{used} + used / 2) : with_room(used);
    const std::uint64_t room = (wanted + DELTA_BLOCK - 1) / DELTA_BLOCK * DELTA_BLOCK;
    const std::uint64_t bits = Stream::bytes_of_bits(room);
    void* const owned = HEAP.take(static_cast<std::size_t>(alignof(Stream) + sizeof(Stream) + bits + room + DELTA_BLOCK));
    if (owned == nullptr) {
        return false;
    }
    Stream* const stream = ::new (bytes_at(owned) + ((0 - address_of(owned)) & (alignof(Stream) - 1))) Stream;
    Stream* const before = mStream;
    const std::size_t kept = before != nullptr ? before->used : 0;
    if (before != nullptr) {
        *stream = *before;
    } else {
        stream->id = new_stream_id();
        stream->number = 0;
    }
    stream->room = static_cast<std::uint32_t>(room);
    stream->owned = owned;
    stream->memory = &HEAP;
    std::byte* const image = stream->image();
    std::memset(image + kept, 0, static_cast<std::size_t>(room + DELTA_BLOCK - kept));
    std::uint64_t* const blocks = object_at<std::uint64_t>(bytes_at(stream + 1));
    std::memset(blocks, 0, static_cast<std::size_t>(bits));
    if (before != nullptr) {
        std::memcpy(image, before->image(), kept);
        std::memcpy(blocks, before->changed.blocks, (kept / DELTA_BLOCK / 64 + 1) * sizeof(std::uint64_t));
    }
    stream->changed.blocks = blocks;
    stream->changed.copy = image;
    drop(before);
    mStream = stream;
    return true;
}

// What next() would write now. Changes nothing that a receiver could see.
XBUFFER_NOINLINE XErrc DeltaSender::compare(Space& space, DeltaPlan& plan) noexcept {
    const std::uint8_t clean = is_clean(space) ? DELTA_CLEAN : std::uint8_t{0};
    // 0 says nothing: borrow() has not given the content a number, and what was sent can be an empty buffer.
    if (mStream != nullptr && enter_of(space) == UNTOUCHED && space.change != Change{0} &&
        mStream->sent == static_cast<std::uint64_t>(space.change) && mStream->used != 0) {
        end_references(space);   // nobody has come in since the last frame
        plan.header = {clean, mStream->number, mStream->id, 0, 0};
        return space.end <= space.limit ? XErrc::ok : XErrc::over_limit;
    }
    // A whole frame has all bytes anyway, so then the dead ones go first.
    const XWire wire = borrow(space, mStream == nullptr || mStream->used == 0 ? For::borrow : For::delta);
    const XErrc result = wire.status().code();
    if (!has_message(result)) [[unlikely]] {
        return result;
    }
    const std::byte* const image = wire.data();
    const std::uint32_t used = static_cast<std::uint32_t>(wire.size());
    if ((mStream == nullptr || used > mStream->room) && !provide(used)) [[unlikely]] {
        return XErrc::no_memory;
    }
    const Stream& stream = *mStream;
    plan.header = {clean, stream.number, stream.id, space.table->fingerprint, used};
    const std::uint64_t change = change_of(space);
    if (stream.used == 0) {
        plan.header.flags |= DELTA_WHOLE;
    } else if (change == stream.sent) {
        return result;
    }
    if (used != stream.used) {
        plan.header.flags |= DELTA_SIZE;
    }
    const std::uint32_t end = (used + DELTA_BLOCK - 1) / DELTA_BLOCK;
    std::uint32_t first = 0;
    if (stream.used != 0 && change == stream.changed.change) {
        // The blocks that are named, the one with the header, and all from where the image ended before.
        first = stream.used == used ? end : std::min(stream.used, used) / DELTA_BLOCK;
        for (std::uint32_t at = 0; at < first; at += 64) {
            for (std::uint64_t bits = stream.changed.blocks[at / 64] | std::uint64_t{at == 0}; bits != 0; bits &= bits - 1) {
                const std::uint32_t block = at + static_cast<std::uint32_t>(std::countr_zero(bits));
                if (block < first && !plan.blocks.compare(image, used, stream.image(), block, block + 1)) [[unlikely]] {
                    return XErrc::no_memory;
                }
            }
        }
    }
    if (!plan.blocks.compare(image, used, stream.image(), first, end)) [[unlikely]] {
        return XErrc::no_memory;
    }
    if (plan.blocks.bytes() != 0) {
        plan.header.flags |= DELTA_BLOCKS;
    }
    return result;
}
XBUFFER_NOINLINE XErrc DeltaSender::compare_with_nothing(DeltaPlan& plan) const noexcept {
    alignas(16) static constexpr std::byte ZEROS[DELTA_BLOCK]{};
    if (mStream == nullptr || mStream->used == 0) {
        return XErrc::need_whole;
    }
    const Stream& stream = *mStream;
    const Header header = load<Header>(stream.image());
    plan.header = {static_cast<std::uint8_t>(DELTA_WHOLE | DELTA_SIZE | ((header.flags & CLEAN) != 0 ? DELTA_CLEAN : 0)),
                   stream.number - 1, stream.id, header.type, stream.used};
    if (!plan.blocks.compare<0>(stream.image(), stream.used, ZEROS, 0, (stream.used + DELTA_BLOCK - 1) / DELTA_BLOCK)) {
        return XErrc::no_memory;
    }
    if (plan.blocks.bytes() != 0) {
        plan.header.flags |= DELTA_BLOCKS;
    }
    return XErrc::ok;
}

// The frame, with the bytes of this image. `copy` is an image that gets the same bytes, or null.
template <bool FAST>
XBUFFER_INLINE void write_frame_with(const DeltaPlan& plan, std::byte* to, const std::byte* image, std::byte* copy) noexcept {
    constexpr std::size_t ROOM = NUMBER_ROOM + PUT_ROOM;   // for a block
    std::size_t rest = plan.blocks.bytes();   // of the frame, not yet written
    std::byte end[ROOM + 8];                  // its last bytes, when there is no more room for a whole block
    std::byte* place_of_end = nullptr;
    to = plan.header.write(to);
    std::uint32_t next = 0;
    std::byte* last = nullptr;
    for (const ChangedBlocks::Block& block : plan.blocks) {
        if (FAST && rest < ROOM && place_of_end == nullptr) {
            place_of_end = to;
            to = end;
        }
        last = to;
        const std::size_t at = std::size_t{block.index} * DELTA_BLOCK;
        to = put_number(to, 2 * (block.index - next) + 1);
        to = put_block<FAST>(to, image + at, block.differ);
        rest -= static_cast<std::size_t>(to - last);
        next = block.index + 1;
        if (copy != nullptr) {
            if (at + DELTA_BLOCK <= plan.header.used) [[likely]] {
                std::memcpy(copy + at, image + at, DELTA_BLOCK);
            } else {
                std::memcpy(copy + at, image + at, static_cast<std::size_t>(plan.header.used - at));
            }
        }
    }
    if (last != nullptr) {
        *last &= std::byte{0xfe};
    }
    if (place_of_end != nullptr) {
        std::memcpy(place_of_end, end, static_cast<std::size_t>(to - end));
    }
}
XBUFFER_FAST XBUFFER_NOINLINE void write_frame_fast(const DeltaPlan& plan, std::byte* to, const std::byte* image, std::byte* copy) noexcept {
    write_frame_with<HAS_SHUFFLE>(plan, to, image, copy);
}
XBUFFER_NOINLINE void write_frame_plain(const DeltaPlan& plan, std::byte* to, const std::byte* image, std::byte* copy) noexcept {
    write_frame_with<false>(plan, to, image, copy);
}
XBUFFER_INLINE void write_frame(const DeltaPlan& plan, std::byte* to, const std::byte* image, std::byte* copy) noexcept {
    can_shuffle() ? write_frame_fast(plan, to, image, copy) : write_frame_plain(plan, to, image, copy);
}
XBUFFER_NOINLINE XDeltaFrame DeltaSender::send(const Space& space, const DeltaPlan& plan, std::byte* out, XErrc result) noexcept {
    Stream& stream = *mStream;
    const std::byte* const image = space.windows.first;
    write_frame(plan, out, image, stream.image());
    if (const std::uint64_t change = static_cast<std::uint64_t>(space.change); change != stream.sent || stream.used == 0) {
        const std::uint32_t used = static_cast<std::uint32_t>(plan.header.used);
        std::memcpy(stream.image(), image, DELTA_SKIPPED);
        if (used < stream.used) {
            std::memset(stream.image() + used, 0, stream.used - used);
        }
        forget_ranges();
        stream.used = used;
        stream.changed.size = used;
        stream.changed.change = stream.sent = change;
    }
    const bool empty = plan.header.says_nothing();
    stream.number += !empty;
    return {result, plan.size(), plan.header.has(DELTA_WHOLE), empty};
}
XBUFFER_NOINLINE XDeltaFrame DeltaSender::repeat(const DeltaPlan& plan, std::byte* out) const noexcept {
    write_frame(plan, out, mStream->image(), nullptr);
    return {XErrc::ok, plan.size(), true, false};
}

// ---------------------------------------------------------------- the receiver

// In a message of 4 KB to 16 KB the next changed block is as likely less than 64 blocks away, which takes a number of one
// byte, as more. The processor can't guess that, and a wrong guess costs more than reading both bytes without a branch.
XBUFFER_INLINE bool is_width_random(std::uint32_t used) noexcept {
    return used / DELTA_BLOCK - 64 < 192;
}
XBUFFER_INLINE bool get_number_of_random_width(const std::byte*& from, const std::byte* end, std::uint32_t& number) noexcept {
    if (end - from >= 2) [[likely]] {
        const std::uint32_t low = std::to_integer<std::uint32_t>(from[0]);
        const std::uint32_t high = std::to_integer<std::uint32_t>(from[1]);
        const std::uint32_t more = low >> 7;
        if ((more & high >> 7) == 0) [[likely]] {
            number = (low & 0x7f) | (high << 7 & (0 - more));
            from += 1 + more;
            return true;
        }
    }
    return get_number(from, end, number);
}

// The blocks of a frame that was checked. The numbers of the first ones are not read again.
struct BlocksOfFrame {
    static constexpr std::uint32_t FEW = 8;

    std::uint32_t count = 0;
    std::uint32_t index[FEW];
    const std::byte* from[FEW];   // behind the number
};

// Does every block lie in an image of this size, and does the frame end with the last one?
template <bool FAST>
XBUFFER_INLINE bool check_blocks(const std::byte* from, const std::byte* end, std::uint32_t used,
                                 BlocksOfFrame& blocks) noexcept {
    const std::uint32_t full = used / DELTA_BLOCK;
    const bool random_width = is_width_random(used);
    std::uint32_t forbidden = (1u << DELTA_SKIPPED / DELTA_WORDS) - 1;   // words of the block, here of the first one
    for (std::uint64_t index = 0;; ++index) {
        std::uint32_t number;
        if (!(random_width ? get_number_of_random_width(from, end, number) : get_number(from, end, number)) || from == end)
            [[unlikely]] {
            return false;
        }
        index += number / 2;
        forbidden = index == 0 ? forbidden : 0;
        if (index >= full) [[unlikely]] {
            forbidden |= index == full ? 0xffu << used % DELTA_BLOCK / DELTA_WORDS : 0xffu;
        }
        if (blocks.count < BlocksOfFrame::FEW) {
            blocks.index[blocks.count] = static_cast<std::uint32_t>(index);
            blocks.from[blocks.count] = from;
        }
        ++blocks.count;
        const std::uint32_t words = std::to_integer<std::uint32_t>(*from++);
        const std::size_t left = static_cast<std::size_t>(end - from);
        std::size_t bytes = DELTA_BLOCK;
        if (words != 0) [[likely]] {
            const std::uint32_t masks = BITS_IN_BYTE[words];
            bytes = masks + count_bits<FAST>(load_before(from, end) << 8 * (DELTA_WORDS - masks));
        } else if (forbidden != 0) {
            return false;   // it says that all bytes of the block follow
        }
        if ((words & forbidden) != 0 || bytes > left) [[unlikely]] {
            return false;
        }
        from += bytes;
        if (number % 2 == 0) {
            return from == end;
        }
    }
}
// Writes the blocks. Is the one with the header of the image among them?
template <bool FAST>
XBUFFER_INLINE bool put_blocks(std::byte* image, const BlocksOfFrame& blocks, const std::byte* end) noexcept {
    const std::byte* from = nullptr;
    std::uint32_t index = 0;
    for (std::uint32_t i = 0; i != blocks.count; ++i) {
        if (i < BlocksOfFrame::FEW) [[likely]] {
            index = blocks.index[i];
            from = blocks.from[i];
        } else {
            std::uint32_t number;
            static_cast<void>(get_number(from, end, number));
            index += 1 + number / 2;
        }
        from = get_block<FAST>(image + std::size_t{index} * DELTA_BLOCK, from, end);
    }
    return blocks.index[0] == 0;
}

// Of the bytes behind the header.
XBUFFER_COLD std::uint64_t hash_of_image(const Space& space) noexcept {
    open(space.windows.first, space.end);   // also a block that the program gave back by mistake
    std::uint64_t hash = 1;
    for (std::uint32_t at = sizeof(Header); at != space.end; at += 8) {
        hash = (hash ^ load<std::uint64_t>(space.windows.first + at)) * 0x9e37'79b9'7f4a'7c15;
        hash ^= hash >> 32;
    }
    return hash;
}

struct DeltaReceiver {
    // `checks`: end the program if somebody has written into the buffer since the last frame. Else what comes out of that and of
    // the frame is no content of anybody.
    XStatus apply(Space& space, XBytes frame, std::size_t limit, bool checks = XBUFFER_DEBUG != 0) noexcept {
        if (checks && hash != 0 && is_as_before(space) && hash_of_image(space) != hash) [[unlikely]] {
            fail("apply(): the program has written into a buffer that receives deltas. Such a buffer is only read, or changed with "
                 "transact(), after which it needs a whole frame");
        }
        const XErrc result = can_shuffle() ? apply_fast(space, frame, limit) : apply_plain(space, frame, limit);
        if (result == XErrc::ok) {
            hash = checks ? hash_of_image(space) : 0;
        }
        return result;
    }

    std::uint64_t stream = 0;
    std::uint64_t base = 0;     // of the buffer after the last frame
    std::uint64_t hash = 0;     // of its image, for `checks`; or 0
    std::uint32_t next = 0;     // the number of the next frame
    std::uint32_t used = 0;     // of the image

private:
    // Has no call given the buffer another content? The size is one more sign, and with it all frames stay inside the memory,
    // whatever a program has done.
    bool is_as_before(const Space& space) const noexcept {
        return base_of(space) == base && space.end == used && space.pieces == nullptr && has_memory(space);
    }
    XErrc apply_fast(Space& space, XBytes frame, std::size_t limit) noexcept;
    XErrc apply_plain(Space& space, XBytes frame, std::size_t limit) noexcept;
    template <bool FAST>
    XErrc apply_with(Space& space, XBytes frame, std::size_t limit) noexcept;
};

// A whole frame, or one for an image of another size than before.
template <bool FAST>
XBUFFER_INLINE XErrc write_resized(Space& space, const DeltaHeader& header, const std::byte* from, const std::byte* end, std::size_t limit) noexcept {
    if (header.used > std::min<std::size_t>(limit, MAX_USED)) {
        return XErrc::over_limit;
    }
    const std::uint32_t used = static_cast<std::uint32_t>(header.used);
    BlocksOfFrame blocks;
    if (used < root_end(*space.table) || !(header.has(DELTA_BLOCKS) ? check_blocks<FAST>(from, end, used, blocks) : from == end)) {
        return XErrc::damaged;
    }
    std::byte* image;
    if (const XErrc error = open_image(space, used, image); error != XErrc::ok) {
        return error;
    }
    if (header.has(DELTA_WHOLE)) {
        std::memset(image, 0, used);
    }
    if (header.has(DELTA_BLOCKS)) {
        static_cast<void>(put_blocks<FAST>(image, blocks, end));
    }
    // CLEAN only if both programs have the mark. Without it borrow() lays the content of a message for players out anew.
    Header start = make_header(space.table->fingerprint, used, is_clean(space) && header.has(DELTA_CLEAN));
    std::memcpy(image, &start, DELTA_SKIPPED);
    image_written(space);
    return XErrc::ok;
}

template <bool FAST>
XBUFFER_INLINE XErrc DeltaReceiver::apply_with(Space& space, XBytes frame, std::size_t limit) noexcept {
    if (is_held(space)) [[unlikely]] {
        return XErrc::busy;
    }
    const std::byte* from = frame.data();
    const std::byte* const end = from + frame.size();
    DeltaHeader header;
    if (const XErrc error = header.read(from, end, space.table->fingerprint); error != XErrc::ok) [[unlikely]] {
        return error;
    }
    if (!header.has(DELTA_WHOLE) && (header.stream != stream || header.number != next || !is_as_before(space))) [[unlikely]] {
        return XErrc::need_whole;
    }
    if (header.has(DELTA_WHOLE | DELTA_SIZE)) {
        if (const XErrc error = write_resized<FAST>(space, header, from, end, limit); error != XErrc::ok) {
            return error;
        }
    } else {
        if (used > limit) [[unlikely]] {
            return XErrc::over_limit;
        }
        if (!header.has(DELTA_BLOCKS)) {
            return from == end ? XErrc::ok : XErrc::damaged;
        }
        BlocksOfFrame blocks;
        if (!check_blocks<FAST>(from, end, used, blocks)) [[unlikely]] {
            return XErrc::damaged;
        }
        end_references(space);
        static_cast<void>(put_blocks<FAST>(space.windows.first, blocks, end));
        image_written(space);
    }
    stream = header.stream;
    next = header.number + 1;
    base = base_of(space);
    used = space.end;
    return XErrc::ok;
}
XBUFFER_FAST XBUFFER_NOINLINE XErrc DeltaReceiver::apply_fast(Space& space, XBytes frame, std::size_t limit) noexcept {
    return apply_with<HAS_SHUFFLE>(space, frame, limit);
}
XBUFFER_NOINLINE XErrc DeltaReceiver::apply_plain(Space& space, XBytes frame, std::size_t limit) noexcept {
    return apply_with<false>(space, frame, limit);
}

}  // namespace image

// One per buffer and audience. It holds a copy of the content the receivers have. It can be moved but not copied: two
// senders with the same stream number would send different content under it.
template <class T>
class XDeltaSender {
public:
    // What changed since the last call; the first frame is whole. The earlier content of `out` is replaced. With over_limit the
    // content is larger than the limit of the buffer, and the frame is there all the same: send it, or call restart(). With any
    // other result than these two nothing was written and nothing is lost: call again.
    XDeltaFrame next(XBuffer<T>& buffer, std::string& out) { return mSender.next(image::space_of(buffer), out); }
    XDeltaFrame next_into(XBuffer<T>& buffer, std::span<std::byte> out) noexcept { return mSender.next(image::space_of(buffer), out); }
    // For a receiver that joins: the content as of the last next(). The other receivers do not notice. need_whole if there was
    // no next() yet, or none since restart().
    XDeltaFrame whole(std::string& out) const { return mSender.whole(out); }
    XDeltaFrame whole_into(std::span<std::byte> out) const noexcept { return mSender.whole(out); }
    // A receiver reported need_whole: the next frame is whole, for all receivers.
    void restart() noexcept { mSender.restart(); }

    // The same as xbuffer::transact(). If nothing else changes the buffer, next() then compares only what f changed.
    template <class F>
    XStatus transact(XBuffer<T>& buffer, F&& f) {
        const std::uint64_t change = mSender.expect_change(image::space_of(buffer));
        return image::transact(buffer, std::forward<F>(f), [&] { return mSender.changed(change); });
    }

private:
    image::DeltaSender mSender;
};

// One per buffer, whose content is that of the sender: the program only reads it. It has no memory of its own; a copy goes with a
// buffer made by copy_from().
template <class T>
class XDeltaReceiver {
public:
    // If the result is not ok, the buffer is as before. need_whole: a frame is missing, it belongs to another stream, or a call has
    // given the buffer another content in between; ask the sender to restart().
    XStatus apply(XBuffer<T>& buffer, XBytes frame, std::size_t limit) noexcept {
        return mReceiver.apply(image::space_of(buffer), frame, limit);
    }

private:
    image::DeltaReceiver mReceiver;
};

}  // namespace xbuffer
