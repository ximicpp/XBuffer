// Receiving: XReceiver reads a message where it lies, copies it into a buffer, or provides the memory it arrives in.
// On an untrusted link load() and commit() take only what pack() writes, and view() what can be read without reaching out of the
// message. docs/rewrite/API.md, "Receiving".
#pragma once

#include <xbuffer/buffer.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/storage.hpp>
#include <xbuffer/walk.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ranges>
#include <type_traits>
#include <utility>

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

// Steps 2 to 7 of the table in docs/rewrite/API.md, "Receiving". The code that walks through a type exists only in programs
// that take it from an untrusted link.
template <XLink L, class T, bool ONLY_READ = false>
XErrc inspect(XBytes message, std::size_t limit) noexcept {
    const XErrc header = inspect_header(message, MessageLayout<T>::TABLE, limit);
    if constexpr (L == XLink::untrusted) {
        if (header != XErrc::ok) {
            return header;
        }
        if constexpr (ONLY_READ) {
            return inspect_reach<MessageLayout<T>::TABLE>(message);
        } else {
            return inspect_content<MessageLayout<T>::TABLE>(message);
        }
    } else {
        if constexpr (XBUFFER_DEBUG != 0) {
            // The peer is trusted, but not every program that writes images is finished.
            return header == XErrc::ok && !is_sound(message, MessageLayout<T>::TABLE) ? XErrc::damaged : header;
        }
        return header;
    }
}

using Inspect = XErrc (*)(XBytes message, std::size_t limit) noexcept;

// A view leaves the message where it arrived, often in no cache of this processor. The program then goes from one part to the
// next and waits for each of them, longer than a copy would have taken. A small message is mostly read as a whole: the
// processor starts to load all of it at once. The header comes first, because the program waits for it, and a processor
// loads only 10 to 16 lines at the same time.
XBUFFER_INLINE void start_to_load(XBytes message) noexcept {
    constexpr std::size_t LINE = 64, SMALL = 32 * LINE;
    if (message.size() <= SMALL) {
        const std::byte* const end = message.data() + message.size();
        for (const std::byte* line = message.data() - address_of(message.data()) % LINE; line < end; line += LINE) {
            XBUFFER_PREFETCH(line);
        }
    }
}

// The buffer takes over an image or a compact message, whose bytes can start anywhere.
XBUFFER_NOINLINE XStatus load(Buffer& buffer, XBytes message, std::size_t limit, Inspect inspect) noexcept {
    if (is_busy(buffer)) {
        return XErrc::busy;
    }
    if constexpr (XBUFFER_DEBUG != 0) {
        if (is_within(message.data(), buffer.data, buffer.room)) {
            fail("load() gets bytes that lie in the buffer that it loads them into");
        }
    }
    const XErrc result = inspect(message, limit);
    return result == XErrc::ok ? replace_with_message(buffer, message) : result;
}
// The usual case: a message from a trusted link, and a buffer with room that no scope can be using. Its last step is to copy
// the bytes, so nothing has to be kept in registers for later. False: nothing has happened.
XBUFFER_INLINE bool load_in_place(Buffer& buffer, XBytes message, const Table& table, std::size_t limit) noexcept {
    const bool clean = table.message->to_players;
    if (XBUFFER_DEBUG != 0 || current_scope() != nullptr || message.size() > buffer.room || buffer.pieces != nullptr ||
        !has_numbers() || inspect_header(message, table, limit) != XErrc::ok ||
        (clean && (flags_at(message.data()) != CLEAN || message.size() < buffer.used))) [[unlikely]] {
        return false;
    }
    write_message(buffer, message, clean ? CLEAN : std::uint8_t{0}, ++last_change, clean);  // has_numbers()
    return true;
}

// The memory of XIncoming, without the type of the message. It is a buffer whose content is not to be trusted yet.
struct Incoming {
    Buffer memory;
    std::uint32_t size = 0;                                            // that the message can have
    Inspect inspect = nullptr;
};

XBUFFER_NOINLINE XErrc prepare(Incoming& incoming, Buffer& reuse, std::size_t bytes) noexcept {
    if (is_busy(reuse)) {
        return XErrc::busy;
    }
    if (bytes > incoming.memory.limit) {
        return XErrc::over_limit;
    }
    const std::uint32_t limit = incoming.memory.limit;
    const std::uint32_t least = std::max(static_cast<std::uint32_t>(bytes), root_end(*reuse.table));
    if (!provide(reuse, least)) {
        return XErrc::no_memory;
    }
    set_written(reuse, 0);
    incoming.memory = std::move(reuse);
    incoming.memory.limit = limit;
    incoming.size = static_cast<std::uint32_t>(bytes);
    return XErrc::ok;
}

XBUFFER_NOINLINE XErrc commit(Incoming& incoming, Buffer& target, std::size_t actual) noexcept {
    Buffer& memory = incoming.memory;
    if (memory.data == nullptr) {
        return XErrc::wrong_type;
    }
    if (is_busy(target)) {
        return XErrc::busy;
    }
    if (actual > incoming.size) {
        return XErrc::damaged;
    }
    const XBytes message(memory.data, actual);
    if (const XErrc error = incoming.inspect(message, memory.limit); error != XErrc::ok) {
        return error;
    }
    // The network can have written more than the message, so what lies behind it is not zeroed. An edit() does so as it needs.
    memory.used = memory.zeroed = static_cast<std::uint32_t>(actual);
    memory.free = free_blocks_of(memory.header());
    if (memory.clean && (memory.header().flags & CLEAN) == 0) [[unlikely]] {
        // From a program without the mark: it can have removed content between the blocks.
        if (!tidy(memory, Form::growing, true)) {
            return XErrc::no_memory;
        }
    }
    set_flags(memory, memory.clean);
    memory.change = next_change();
    memory.limit = target.limit;
    target = std::move(memory);
    return XErrc::ok;
}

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
    std::byte* data() noexcept { return mIncoming.memory.data; }
    std::size_t size() const noexcept { return mIncoming.size; }

    // Checks the message and hands it to the target. If the result is not ok, the target is as before and the bytes stay
    // here. `actual` is the size of the message if it is smaller than size(); a larger one is damaged.
    XStatus commit(XBuffer<T>& target) noexcept { return commit(target, size()); }
    XStatus commit(XBuffer<T>& target, std::size_t actual) noexcept {
        return image::commit(mIncoming, image::buffer_of(target), actual);
    }

private:
    template <XLink L>
    friend class XReceiver;
    explicit XIncoming(std::size_t limit) noexcept : mIncoming{image::Buffer(image::MessageLayout<T>::TABLE, limit)} {}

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

template <XLink L>
template <class T>
XStatus XReceiver<L>::load(XBuffer<T>& target, XBytes message) const noexcept {
    image::Buffer& buffer = image::buffer_of(target);
    if constexpr (L == XLink::trusted) {
        if (image::load_in_place(buffer, message, image::MessageLayout<T>::TABLE, mLimit)) [[likely]] {
            return XErrc::ok;
        }
    }
    return image::load(buffer, message, mLimit, &image::inspect<L, T>);
}

template <XLink L>
template <class T>
XView<T> XReceiver<L>::view(XBytes message) const noexcept {
    image::start_to_load(message);
    XView<T> result;
    result.mStatus = image::address_of(message.data()) % image::BLOCK_ALIGN != 0 ? XErrc::misaligned
                                                                                 : image::inspect<L, T, true>(message, mLimit);
    if (result) {
        result.mRoot = image::object_at<T>(message.data() + sizeof(image::Header));
    }
    return result;
}

template <XLink L>
template <class T>
XIncoming<T> XReceiver<L>::prepare(XBuffer<T>& reuse, std::size_t bytes) const noexcept {
    XIncoming<T> result(mLimit);
    result.mIncoming.inspect = &image::inspect<L, T>;
    result.mStatus = image::prepare(result.mIncoming, image::buffer_of(reuse), bytes);
    return result;
}

}  // namespace xbuffer
