// XOptional: a value that may be missing, stored in place. A missing value is all zeros.
// docs/rewrite/API.md, "Containers", has the rules that all four containers share.
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/type.hpp>

#include <cstddef>
#include <cstring>
#include <type_traits>
#include <utility>

namespace xbuffer {

template <class T>
class XOptional {
public:
    constexpr XOptional() noexcept = default;
    XOptional& operator=(const XOptional& other);
    XOptional& operator=(const XOptional& other) noexcept
        requires std::is_trivially_copyable_v<T>
    = default;
    // The value may be a part of this very object.
    template <class A>
        requires(!std::is_same_v<std::remove_cvref_t<A>, XOptional> && std::is_assignable_v<T&, A>)
    XOptional& operator=(A&& value) {
        if (!has_value()) {
            image::make_new<T>(mValue);
            mHas[0] = std::byte{1};
        }
        image::set_value(**this, std::forward<A>(value));
        return *this;
    }

    // Without containers in it, it can be copied out of the buffer.
    XOptional(const XOptional&) noexcept
        requires std::is_trivially_copyable_v<T>
    = default;

    T& emplace();  // T{}, in place of what was there
    void reset() noexcept;
    bool has_value() const noexcept;
    explicit operator bool() const noexcept;
    T& operator*() noexcept;
    const T& operator*() const noexcept;
    T* operator->() noexcept;
    const T* operator->() const noexcept;

private:
    XOptional(const XOptional&) noexcept = default;  // private: a container cannot leave its buffer

    static constexpr const image::Table& table() { return image::Layout<image::Described<T>::type>::TABLE; }

    alignas(T) std::byte mValue[sizeof(T)]{};
    std::byte mHas[alignof(T)]{};  // byte 0 is 0 or 1, the others are 0: no padding, so a copy has none to bring along
};

template <class T>
XBUFFER_INLINE bool XOptional<T>::has_value() const noexcept {
    return mHas[0] != std::byte{0};
}
template <class T>
XBUFFER_INLINE XOptional<T>::operator bool() const noexcept {
    return has_value();
}
template <class T>
XBUFFER_INLINE T& XOptional<T>::operator*() noexcept {
    return *image::object_at<T>(mValue);
}
template <class T>
XBUFFER_INLINE const T& XOptional<T>::operator*() const noexcept {
    return *image::object_at<T>(mValue);
}
template <class T>
XBUFFER_INLINE T* XOptional<T>::operator->() noexcept {
    return image::object_at<T>(mValue);
}
template <class T>
XBUFFER_INLINE const T* XOptional<T>::operator->() const noexcept {
    return image::object_at<T>(mValue);
}

template <class T>
void XOptional<T>::reset() noexcept {
    if constexpr (table().slot_count != 0) {
        if (has_value()) {
            image::release_below(image::scope_of(this), mValue, 1, table());
        }
    }
    std::memset(mValue, 0, sizeof(mValue));
    mHas[0] = std::byte{0};
}
template <class T>
T& XOptional<T>::emplace() {
    reset();
    mHas[0] = std::byte{1};
    return image::make_new<T>(mValue);
}
template <class T>
XOptional<T>& XOptional<T>::operator=(const XOptional& other) {
    if (other.has_value()) {
        *this = *other;
    } else {
        reset();
    }
    return *this;
}

}  // namespace xbuffer
