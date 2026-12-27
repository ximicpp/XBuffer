// XString: text inside a buffer. Up to 10 characters lie in the record itself, longer ones in a block of the message.
// docs/rewrite/API.md, "Containers", has the rules that all four containers share.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/keys.hpp>
#include <xbuffer/text.hpp>
#include <xbuffer/type.hpp>

#include <compare>
#include <cstdint>
#include <string_view>

namespace xbuffer {

class XString {
public:
    constexpr XString() noexcept = default;

    // The text may be a part of this very string.
    XString& operator=(const XString& other);
    XString& operator=(std::string_view text);
    void assign(std::string_view text);
    void append(std::string_view text);
    void clear() noexcept;

    std::string_view view() const noexcept;
    operator std::string_view() const noexcept;
    const char* c_str() const noexcept;  // ends with a zero; shorter than size() if the text itself has one
    std::uint32_t size() const noexcept;
    bool empty() const noexcept;

    // Bytes compared as unsigned numbers, then the lengths: the order of a map's keys.
    friend bool operator==(const XString& a, const XString& b) noexcept;
    friend bool operator==(const XString& a, std::string_view b) noexcept;
    friend std::strong_ordering operator<=>(const XString& a, const XString& b) noexcept;
    friend std::strong_ordering operator<=>(const XString& a, std::string_view b) noexcept;

private:
    XString(const XString&) noexcept = default;  // private: a container cannot leave its buffer

    image::Head mHead;
};

inline XString& XString::operator=(const XString& other) {
    image::set_string(mHead, other.view());
    return *this;
}
inline XString& XString::operator=(std::string_view text) {
    image::set_string(mHead, text);
    return *this;
}
inline void XString::assign(std::string_view text) { image::set_string(mHead, text); }
inline void XString::append(std::string_view text) { image::append_string(mHead, text); }
inline void XString::clear() noexcept { image::clear_string(mHead); }

XBUFFER_INLINE std::string_view XString::view() const noexcept { return image::string_at(mHead); }
XBUFFER_INLINE XString::operator std::string_view() const noexcept { return view(); }
XBUFFER_INLINE const char* XString::c_str() const noexcept { return view().data(); }
XBUFFER_INLINE std::uint32_t XString::size() const noexcept {
#if defined(__GNUC__) && !defined(__clang__)
    // GCC makes a branch of it, and in a loop over long texts without this two jumps, which doubles the time of a short one.
    if (mHead.in_block()) [[likely]] {
        return mHead.size;
    }
#endif
    // In this order Clang gives a long text in a loop no jump more than a short one.
    std::uint32_t size = mHead.size;
    if (!mHead.in_block()) {
        size = mHead.inline_length();
    }
    return size;
}
XBUFFER_INLINE bool XString::empty() const noexcept { return size() == 0; }

inline bool operator==(const XString& a, const XString& b) noexcept { return a.view() == b.view(); }
inline bool operator==(const XString& a, std::string_view b) noexcept { return a.view() == b; }
inline std::strong_ordering operator<=>(const XString& a, const XString& b) noexcept { return a.view() <=> b.view(); }
inline std::strong_ordering operator<=>(const XString& a, std::string_view b) noexcept { return a.view() <=> b; }

}  // namespace xbuffer
