// Byte deltas: XDeltaSender sends the bytes of an image that changed since its last frame, XDeltaReceiver applies them.
// For trusted links, such as a server and its players' clients; what a client sends goes through pack().
// docs/rewrite/API.md, "Deltas".
#pragma once

#include <xbuffer/ext/transact.hpp>
#include <xbuffer/image.hpp>
#include <xbuffer/xbuffer.hpp>

#include <cstddef>
#include <cstdint>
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
    constexpr std::size_t size() const noexcept { return mSize; }  // bytes written; with no_space the bytes needed
    constexpr bool whole() const noexcept { return mWhole; }       // it starts from nothing
    constexpr bool empty() const noexcept { return mEmpty; }       // it carries no change: sending it is optional

private:
    std::size_t mSize;
    XStatus mStatus;
    bool mWhole;
    bool mEmpty;
};

namespace image {

struct Stream;  // the bytes the receivers have, the number of the stream, and what to compare next

// XDeltaSender and XDeltaReceiver without the type of the message.
class DeltaSender {
public:
    DeltaSender() noexcept = default;
    DeltaSender(DeltaSender&& other) noexcept;
    DeltaSender& operator=(DeltaSender&& other) noexcept;
    ~DeltaSender();

    XDeltaFrame next(Buffer& buffer, std::string& out);
    XDeltaFrame next(Buffer& buffer, std::span<std::byte> out) noexcept;
    XDeltaFrame whole(std::string& out) const;
    XDeltaFrame whole(std::span<std::byte> out) const noexcept;
    void restart() noexcept;
    ChangedRanges* changed(const Buffer& buffer) noexcept;  // where a transaction notes its ranges; null: compare all

private:
    Stream* mStream = nullptr;
};

struct DeltaReceiver {
    XStatus apply(Buffer& buffer, XBytes frame, std::size_t limit) noexcept;

    std::uint64_t stream = 0;
    std::uint64_t change = 0;  // of the buffer after the last frame
    std::uint32_t next = 0;
};

}  // namespace image

// One per buffer and audience. It holds a copy of the content the receivers have. It can be moved but not copied: two
// senders with the same stream number would send different content under it.
template <class T>
class XDeltaSender {
public:
    // What changed since the last call; the first frame is whole. The earlier content of `out` is replaced. If the result is
    // not ok, nothing was sent and nothing is lost: call again.
    XDeltaFrame next(XBuffer<T>& buffer, std::string& out) { return mSender.next(image::buffer_of(buffer), out); }
    XDeltaFrame next_into(XBuffer<T>& buffer, std::span<std::byte> out) noexcept {
        return mSender.next(image::buffer_of(buffer), out);
    }
    // For a receiver that joins: the content as of the last next(). The other receivers do not notice. need_whole if there was
    // no next() yet, or none since restart().
    XDeltaFrame whole(std::string& out) const { return mSender.whole(out); }
    XDeltaFrame whole_into(std::span<std::byte> out) const noexcept { return mSender.whole(out); }
    // A receiver reported need_whole: the next frame is whole, for all receivers.
    void restart() noexcept { mSender.restart(); }

    // The same as xbuffer::transact(). If nothing else changes the buffer, next() then compares only what f named.
    template <class F>
    XStatus transact(XBuffer<T>& buffer, F&& f) {
        return image::transact(buffer, std::forward<F>(f), mSender.changed(image::buffer_of(buffer)));
    }

private:
    image::DeltaSender mSender;
};

// One per buffer. It has no memory of its own; a copy goes with a buffer made by copy_from().
template <class T>
class XDeltaReceiver {
public:
    // If the result is not ok, the buffer is as before. need_whole: a frame is missing, it belongs to another stream, or the
    // buffer was changed in between; ask the sender to restart().
    XStatus apply(XBuffer<T>& buffer, XBytes frame, std::size_t limit) noexcept {
        return mReceiver.apply(image::buffer_of(buffer), frame, limit);
    }

private:
    image::DeltaReceiver mReceiver;
};

}  // namespace xbuffer
