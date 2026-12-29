// Receiving: XReceiver reads a message where it lies, copies it into a buffer, or provides the memory it arrives in.
//
//                                  XLink::trusted                XLink::untrusted
//     takes                        images and compact messages    what pack() writes; an image is not_compact
//     load() and commit() check    steps 2 to 5                  everything
//     view() checks                steps 1 to 5                  that everything a program can read lies inside the message
//
// The first check that fails decides the result:
//     1  only view(): the bytes start at a multiple of 8                                      misaligned
//     2  there are at least 32 bytes, the header                                              damaged
//     3  mark, format version and fingerprint are those of the type                           wrong_type
//     4  `used` is the number of bytes, a multiple of 8, and has room for the root            damaged
//     5  `used` is within the limit of the receiver                                           over_limit
//     6  untrusted: the flag CLEAN is set, and `dead` is 0                                    not_compact
//     7  untrusted: the content, by walking through it                                        damaged, or not_compact
//     8  there is memory for the content                                                      no_memory
//
// In a debug build a message from a trusted link whose blocks, flags or keys are wrong is damaged too: otherwise nobody looks at
// that.
#pragma once

#include <xbuffer/buffer.hpp>
#include <xbuffer/check.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/map.hpp>
#include <xbuffer/message.hpp>
#include <xbuffer/optional.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/string.hpp>
#include <xbuffer/vector.hpp>

#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace xbuffer {

enum class XLink : std::uint8_t {
    trusted,    // written by a program of our own and carried by a channel that nobody else writes to
    untrusted,  // anything can arrive
};

template <XLink L>
class XReceiver;

// A message read where it lies, like a constant buffer: view->gold, view[view->name]. Valid as long as its bytes are. A unit of
// it goes into a buffer with buffer.copy(to, view, view[view->units][0]).
template <class T>
class [[nodiscard]] XView {
public:
    XView() noexcept = default;

    explicit operator bool() const noexcept { return bool(mStatus); }
    XStatus status() const noexcept { return mStatus; }
    // Only with a message:
    XBUFFER_INLINE const T* operator->() const noexcept { return image::object_at<T>(mWindows.first + sizeof(image::Header)); }
    XBUFFER_INLINE const T& operator*() const noexcept { return *operator->(); }
    operator XConstSpace() const noexcept { return XConstSpace(mWindows); }
    const std::string_view operator[](const XString& text) const noexcept { return XConstSpace(*this)[text]; }
    template <class E>
    const std::span<const E> operator[](const XVector<E>& list) const noexcept {
        return XConstSpace(*this)[list];
    }
    template <class K, class V>
    XMapView<K, V> operator[](const XMap<K, V>& map) const noexcept {
        return XConstSpace(*this)[map];
    }

private:
    template <XLink L>
    friend class XReceiver;

    image::Windows mWindows{};
    XStatus mStatus = XErrc::wrong_type;
};

namespace image {

// Steps 2 to 7. The code that walks through a type exists only in programs that take it from an untrusted link.
template <XLink L, class T, bool ONLY_READ = false>
XErrc inspect(XBytes message, std::size_t limit) noexcept {
    constexpr const Table& TABLE = MessageLayout<T>::TABLE;
    if (const XErrc error = inspect_header(message, TABLE, limit); error != XErrc::ok) {
        return error;
    }
    if constexpr (L == XLink::trusted) {
#if XBUFFER_DEBUG
        return is_sound(message, TABLE) ? XErrc::ok : XErrc::damaged;
#else
        return XErrc::ok;
#endif
    }
    return ONLY_READ ? inspect_reach(message, TABLE) : inspect_content<&TABLE>(message, TABLE);
}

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
    std::byte* data() noexcept { return image::space_of(mMemory).windows.first; }
    std::size_t size() const noexcept { return mSize; }

    // Checks the message and hands it to the target. If the result is not ok, the target is as before and the bytes stay
    // here. `actual` is the size of the message if it is smaller than size(); a larger one is damaged.
    XStatus commit(XBuffer<T>& target) noexcept { return commit(target, size()); }
    XStatus commit(XBuffer<T>& target, std::size_t actual) noexcept {
        if (actual > mSize) {
            return XErrc::damaged;
        }
        image::start_checks(image::space_of(target));
        return image::commit(image::space_of(mMemory), image::space_of(target), actual, mMemory.limit(), mInspect);
    }

private:
    template <XLink L>
    friend class XReceiver;
    XIncoming(std::size_t limit, image::Inspect inspect) noexcept : mMemory(limit), mInspect(inspect) {}

    XBuffer<T> mMemory;   // its content is not to be trusted yet, and its limit is that of the receiver
    std::size_t mSize = 0;
    image::Inspect mInspect;
    XStatus mStatus;
};

// One number and no other state: threads can share it.
template <XLink L>
class XReceiver {
public:
    // Messages above the limit are refused; the limit of the target counts only when it is sent. Between servers choose the
    // limit well above that of the objects, or an object that is over its own limit can be stored but not loaded again.
    explicit constexpr XReceiver(std::size_t limit) noexcept : mLimit(limit) {}

    constexpr std::size_t limit() const noexcept { return mLimit; }

    // The buffer gets a copy of the message, whose bytes can start anywhere but not in the buffer itself.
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
    image::start_checks(image::space_of(target));
    return image::load(image::space_of(target), message, mLimit, &image::inspect<L, T>);
}
template <XLink L>
template <class T>
XView<T> XReceiver<L>::view(XBytes message) const noexcept {
    image::start_to_load(message);
    XView<T> result;
    result.mStatus = image::address_of(message.data()) % image::BLOCK_ALIGN != 0 ? XErrc::misaligned
                                                                                 : image::inspect<L, T, true>(message, mLimit);
    if (result) {
        result.mWindows.first = const_cast<std::byte*>(message.data());
        result.mWindows.first_units = static_cast<image::Units>(message.size() / image::BLOCK_ALIGN);
    }
    return result;
}
template <XLink L>
template <class T>
XIncoming<T> XReceiver<L>::prepare(XBuffer<T>& reuse, std::size_t bytes) const noexcept {
    XIncoming<T> result(mLimit, &image::inspect<L, T>);
    result.mStatus = image::prepare(image::space_of(result.mMemory), image::space_of(reuse), bytes);
    result.mSize = result ? bytes : 0;
    return result;
}

}  // namespace xbuffer
