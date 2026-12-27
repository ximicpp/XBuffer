// Receiving: XReceiver reads a message where it lies, copies it into a buffer, or provides the memory it arrives in.
// An untrusted link takes only what pack() writes, and checks all of it. docs/rewrite/API.md, "Receiving".
#pragma once

#include <xbuffer/buffer.hpp>
#include <xbuffer/status.hpp>

#include <cstddef>
#include <cstdint>
#include <ranges>
#include <type_traits>

namespace xbuffer {

enum class XLink : std::uint8_t {
    trusted,    // written by a program of our own and carried by a channel that nobody else writes to
    untrusted,  // anything can arrive
};

template <XLink L>
class XReceiver;

// A message read where it lies. Valid as long as its bytes are.
template <class T>
class [[nodiscard]] XView {
public:
    XView() noexcept : mStatus(XErrc::wrong_type) {}

    explicit operator bool() const noexcept { return bool(mStatus); }
    XStatus status() const noexcept { return mStatus; }
    const T* operator->() const noexcept { return mRoot; }
    const T& operator*() const noexcept { return *mRoot; }

private:
    template <XLink L>
    friend class XReceiver;

    const T* mRoot = nullptr;
    XStatus mStatus;
};

namespace image {

// The memory of XIncoming, without the type of the message.
struct Incoming {
    Incoming() noexcept = default;
    Incoming(Incoming&& other) noexcept;
    Incoming& operator=(Incoming&& other) noexcept;
    ~Incoming();

    const Table* table = nullptr;
    std::byte* data = nullptr;
    void (*release)(void*) = nullptr;
    XErrc (*inspect)(XBytes, const Table&) noexcept = nullptr;  // of an untrusted link; null: trusted
    std::uint32_t size = 0;
    std::uint32_t room = 0;
};

}  // namespace image

// Memory for a message that is still arriving. It owns the memory and can be kept and moved; without commit() the bytes
// are dropped.
template <class T>
class [[nodiscard]] XIncoming {
public:
    XIncoming(XIncoming&&) noexcept = default;
    XIncoming& operator=(XIncoming&&) noexcept = default;

    explicit operator bool() const noexcept { return bool(mStatus); }
    XStatus status() const noexcept { return mStatus; }
    std::byte* data() noexcept { return mIncoming.data; }
    std::size_t size() const noexcept { return mIncoming.size; }

    // Checks the message and hands it to the target. If the result is not ok, the target is as before and the bytes stay
    // here. `actual` is the size of the message if it is smaller than size(); a larger one is damaged.
    XStatus commit(XBuffer<T>& target) noexcept;
    XStatus commit(XBuffer<T>& target, std::size_t actual) noexcept;

private:
    template <XLink L>
    friend class XReceiver;
    XIncoming() noexcept = default;

    image::Incoming mIncoming;
    XStatus mStatus;
};

// One number and no other state: threads can share it.
template <XLink L>
class XReceiver {
public:
    // Messages above the limit are refused; the limit of the target counts only from its next edit() on. An object may be
    // over its own limit when it is sent, so between servers choose the limit well above that of the objects.
    explicit constexpr XReceiver(std::size_t limit) noexcept : mLimit(limit) {}

    constexpr std::size_t limit() const noexcept { return mLimit; }

    template <class T>
    XStatus load(XBuffer<T>& target, XBytes message) const noexcept;
    template <class T>
    XView<T> view(XBytes message) const noexcept;
    // The bytes would be gone when the view is used.
    template <class T, class R>
        requires(std::ranges::range<R> && !std::is_lvalue_reference_v<R> && !std::ranges::borrowed_range<R>)
    XView<T> view(R&& temporary) const = delete;
    // Takes the memory of `reuse`, which is an empty buffer afterwards, or allocates.
    template <class T>
    XIncoming<T> prepare(XBuffer<T>& reuse, std::size_t bytes) const noexcept;

private:
    std::size_t mLimit;
};

}  // namespace xbuffer
