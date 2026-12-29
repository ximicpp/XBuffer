// XString: a text of a record, and XStringAccess, which changes it: message[hero.name] = "Ada".
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/walk.hpp>

#include <compare>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>

namespace xbuffer {

// A handle: only the message knows the text. Up to 7 bytes lie in the handle itself. It cannot be copied, because one text
// would have two owners; XSpace::copy() makes another text. Moving it takes the text along, within one message: see XTaken.
class XString {
public:
    constexpr XString() noexcept = default;
    XString(XString&& other) noexcept : mHandle(std::exchange(other.mHandle, {})) {}   // `other` is empty then
    XString& operator=(XString&& other) noexcept {   // `other` gets the text that this one had, so nothing is lost
        std::swap(mHandle, other.mHandle);
        return *this;
    }
    constexpr ~XString() { image::let_go(mHandle); }

private:
    friend struct image::HandleOf;
    XString(const XString&) noexcept = default;   // private. Because of it the bytes of a message can become an XString

    image::Handle mHandle;
};

namespace image {

struct HandleOf {
    template <class C>
    static constexpr Handle& in(C& container) noexcept { return container.mHandle; }
    template <class C>
    static constexpr const Handle& in(const C& container) noexcept { return container.mHandle; }
};
// Of an XString, an XVector or an XMap.
template <class C>
constexpr auto& handle_of(C& container) noexcept { return HandleOf::in(container); }

static_assert(sizeof(XString) == sizeof(Handle) && alignof(XString) == alignof(Handle) && std::is_standard_layout_v<XString>);

// What can be given to an element or a field: whatever can be assigned to its type, if that has no containers, and any text to
// an XString.
template <class T, class A>
concept Takes = (std::is_trivially_copyable_v<T> && std::is_assignable_v<T&, A>) ||
                (std::is_same_v<T, XString> && std::is_convertible_v<A, std::string_view>);
// A new T with this value, made before anything changes: the value can be a part of what changes.
template <class T, class A>
XBUFFER_INLINE T made_from(A&& value) {
    if constexpr (std::is_same_v<T, std::remove_cvref_t<A>>) {
        return value;
    } else if constexpr (std::is_arithmetic_v<T> && std::is_arithmetic_v<std::remove_cvref_t<A>>) {
        return static_cast<T>(value);   // as `field = value` does it, but without a compiler's warning from inside this library
    } else {
        T made{};
        made = std::forward<A>(value);
        return made;
    }
}

}  // namespace image

// Text is any bytes; no zero is behind it. All functions are const: they change the text, not the access.
class XStringAccess {
public:
    XStringAccess(const XStringAccess&) noexcept = default;

    // The text can be a part of this very string.
    const XStringAccess& operator=(std::string_view text) const;
    const XStringAccess& operator=(const XStringAccess& other) const;   // the text of the other one
    void assign(std::string_view text) const;
    void append(std::string_view text) const;
    void clear() const noexcept;

    std::string_view view() const noexcept;   // until the text changes, or references end
    operator std::string_view() const noexcept;
    std::uint32_t size() const noexcept;
    bool empty() const noexcept;

    // Bytes compared as unsigned numbers, then the lengths: the order of a map's keys.
    friend bool operator==(const XStringAccess& a, const XStringAccess& b) noexcept { return a.view() == b.view(); }
    friend bool operator==(const XStringAccess& a, std::string_view b) noexcept { return a.view() == b; }
    friend std::strong_ordering operator<=>(const XStringAccess& a, const XStringAccess& b) noexcept { return a.view() <=> b.view(); }
    friend std::strong_ordering operator<=>(const XStringAccess& a, std::string_view b) noexcept { return a.view() <=> b; }

private:
    friend class XSpace;
    XStringAccess(image::Space& space, image::Handle& handle) noexcept : mSpace(&space), mHandle(&handle) {}

    image::Space* mSpace;
    image::Handle* mHandle;
};

XBUFFER_INLINE std::string_view XStringAccess::view() const noexcept { return image::text_of(mSpace->windows, *mHandle); }
XBUFFER_INLINE XStringAccess::operator std::string_view() const noexcept { return view(); }
XBUFFER_INLINE std::uint32_t XStringAccess::size() const noexcept {
    return mHandle->in_place() ? mHandle->length_in_place() : std::uint32_t{mHandle->size};
}
XBUFFER_INLINE bool XStringAccess::empty() const noexcept { return size() == 0; }

XBUFFER_INLINE void XStringAccess::assign(std::string_view text) const {
    if (text.size() <= image::LENGTH_IN_PLACE && !mHandle->in_block() && mSpace->watchers == nullptr) {
        *mHandle = image::text_in_place(text.data(), static_cast<std::uint32_t>(text.size()));
        return;
    }
    image::set_text(*mSpace, *mHandle, text);
}
XBUFFER_INLINE const XStringAccess& XStringAccess::operator=(std::string_view text) const {
    assign(text);
    return *this;
}
XBUFFER_INLINE const XStringAccess& XStringAccess::operator=(const XStringAccess& other) const {
    assign(other.view());
    return *this;
}
inline void XStringAccess::append(std::string_view text) const { image::append_text(*mSpace, *mHandle, text); }
inline void XStringAccess::clear() const noexcept { image::clear(*mSpace, *mHandle, image::TEXT); }

XBUFFER_INLINE XStringAccess XSpace::operator[](XString& text) noexcept {
    image::look_at(&mSpace, &text, &image::TEXT);
    return {mSpace, image::handle_of(text)};
}
XBUFFER_INLINE const std::string_view XConstSpace::operator[](const XString& text) const noexcept {
    image::look_at(mSpace, &text, &image::TEXT);
    return image::text_of(*mWindows, image::handle_of(text));
}

}  // namespace xbuffer
