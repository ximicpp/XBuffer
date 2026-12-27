// What a call reports, and the bytes it takes and gives: XErrc, XStatus, XBytes, XWire.
// The core and the extensions share one list of codes. The library itself never throws.
// docs/rewrite/API.md says which call returns which code, and what is in the buffer then.
#pragma once

#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <string>
#include <type_traits>

namespace xbuffer {

enum class XErrc : std::uint8_t {
    ok,
    over_limit,   // edit(): done and kept, but the content is larger than the limit. Any other call: nothing changed
    no_memory,    // nothing changed
    busy,         // nothing changed: the buffer is inside its own edit() or transact()
    refused,      // transact(): the function returned false, and nothing changed
    no_space,     // the caller's memory is too small; size() says how much is needed
    wrong_type,   // another message, another version of its fields, or no XBuffer message
    not_compact,  // an image came over an untrusted link: the sender has to use pack()
    damaged,      // not a whole message, or on an untrusted link not what pack() writes
    misaligned,   // view(): the bytes do not start at a multiple of 8
    need_whole,   // delta: the frame does not follow from what the receiver holds; whole(): there was no next() yet
};

class [[nodiscard]] XStatus {
public:
    constexpr XStatus(XErrc code = XErrc::ok) noexcept : mCode(code), mApplied(code == XErrc::ok) {}
    constexpr XStatus(XErrc code, bool applied) noexcept : mCode(code), mApplied(applied) {}

    constexpr explicit operator bool() const noexcept { return mCode == XErrc::ok; }
    constexpr XErrc code() const noexcept { return mCode; }
    // Is the work of the call in the buffer? Yes for ok, and for over_limit of edit().
    constexpr bool applied() const noexcept { return mApplied; }
    // One English sentence for a log. Never null.
    const char* message() const noexcept;

private:
    XErrc mCode;
    bool mApplied;
};

namespace image {

template <class V>
concept ByteLike = std::is_same_v<V, char> || std::is_same_v<V, unsigned char> || std::is_same_v<V, std::byte>;

// Memory that holds bytes: std::string, std::string_view, std::span, std::vector, std::array. Not a C array: a string
// literal would bring its final zero.
template <class R>
concept ByteRange = std::ranges::contiguous_range<R> && std::ranges::sized_range<R> &&
                    ByteLike<std::ranges::range_value_t<R>> && !std::is_array_v<std::remove_cvref_t<R>>;

}  // namespace image

// Bytes somebody else owns. Every function that takes a message takes this.
class XBytes {
public:
    constexpr XBytes() noexcept = default;
    constexpr XBytes(const std::byte* data, std::size_t size) noexcept : mData(data), mSize(size) {}
    template <class R>
        requires(image::ByteRange<const R&> && !std::is_same_v<R, XBytes>)
    XBytes(const R& bytes) noexcept
        : mData(reinterpret_cast<const std::byte*>(std::ranges::data(bytes))), mSize(std::ranges::size(bytes)) {}

    constexpr const std::byte* data() const noexcept { return mData; }
    constexpr std::size_t size() const noexcept { return mSize; }
    constexpr bool empty() const noexcept { return mSize == 0; }
    constexpr operator std::span<const std::byte>() const noexcept { return {mData, mSize}; }

private:
    const std::byte* mData = nullptr;
    std::size_t mSize = 0;
};

// A message ready to send, in memory somebody else owns: valid until that memory changes.
class [[nodiscard]] XWire {
public:
    constexpr XWire() noexcept : mStatus(XErrc::wrong_type) {}  // no message
    constexpr explicit XWire(XBytes bytes) noexcept : mData(bytes.data()), mSize(static_cast<std::uint32_t>(bytes.size())) {}
    constexpr explicit XWire(XErrc error, std::size_t needed = 0) noexcept
        : mSize(static_cast<std::uint32_t>(needed)), mStatus(error) {}

    constexpr explicit operator bool() const noexcept { return bool(mStatus); }
    constexpr XStatus status() const noexcept { return mStatus; }
    constexpr const std::byte* data() const noexcept { return mData; }  // null without a message
    constexpr std::size_t size() const noexcept { return mSize; }       // with no_space the bytes needed
    constexpr operator XBytes() const noexcept { return {mData, mData ? mSize : 0}; }

private:
    const std::byte* mData = nullptr;
    std::uint32_t mSize = 0;  // no message is larger; so an XWire fits into two registers
    XStatus mStatus;
};

inline const char* XStatus::message() const noexcept {
    switch (mCode) {
    case XErrc::ok:
        return "ok";
    case XErrc::over_limit:
        return mApplied ? "the change is done, but the content is larger than the limit of the buffer"
                        : "the message is larger than the limit";
    case XErrc::no_memory:
        return "there is not enough memory; nothing has changed";
    case XErrc::busy:
        return "the buffer is inside its own edit() or transact(); nothing has changed";
    case XErrc::refused:
        return "the function of transact() returned false; nothing has changed";
    case XErrc::no_space:
        return "the memory for the message is too small; size() says how much is needed";
    case XErrc::wrong_type:
        return "not a message of this type, or its fields are those of another version";
    case XErrc::not_compact:
        return "an image came over an untrusted link; the sender has to use pack()";
    case XErrc::damaged:
        return "the message is damaged or not complete";
    case XErrc::misaligned:
        return "the message does not start at a multiple of 8 bytes; load() accepts it";
    case XErrc::need_whole:
        return "the delta does not follow from the content of the receiver; the sender has to send a whole one";
    }
    return "unknown";
}

}  // namespace xbuffer
