// XOptional: a value that may be missing, stored in place. A missing value is all zeros.
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/string.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <string_view>
#include <type_traits>
#include <utility>

namespace xbuffer {

// Without containers in T it is a plain value: it can be copied, and changed directly. With containers it can only be moved, and
// is changed through the message, which gives back what is below the value: message[hero.title].reset().
template <class T>
class XOptional {
public:
    constexpr XOptional() noexcept = default;
    XOptional(const XOptional&) noexcept
        requires std::is_trivially_copyable_v<T>
    = default;
    XOptional& operator=(const XOptional&) noexcept
        requires std::is_trivially_copyable_v<T>
    = default;
    XOptional(XOptional&& other) noexcept   // `other` has no value then
        requires(!std::is_trivially_copyable_v<T>)
    {
        *this = std::move(other);
    }
    XOptional& operator=(XOptional&& other) noexcept   // the two change places
        requires(!std::is_trivially_copyable_v<T>)
    {
        std::swap(mValue, other.mValue);   // as bytes, which is all there is to moving a record
        std::swap(mHas, other.mHas);
        return *this;
    }

    ~XOptional()
        requires std::is_trivially_copyable_v<T>
    = default;
    constexpr ~XOptional()   // see ~XString()
        requires(!std::is_trivially_copyable_v<T>)
    {
        if (!std::is_constant_evaluated() && has_value()) {
            (**this).~T();
        }
    }

    template <class A>
        requires(std::is_trivially_copyable_v<T> && !std::is_same_v<std::remove_cvref_t<A>, XOptional> &&
                 std::is_assignable_v<T&, A>)
    XOptional& operator=(A&& value) {
        const T made = image::made_from<T>(std::forward<A>(value));
        emplace() = made;
        return *this;
    }
    T& emplace() noexcept   // T{}, in place of what was there
        requires std::is_trivially_copyable_v<T>
    {
        mHas[0] = std::byte{1};
        return *::new (static_cast<void*>(mValue)) T{};
    }
    void reset() noexcept
        requires std::is_trivially_copyable_v<T>
    {
        std::memset(mValue, 0, sizeof(mValue));
        mHas[0] = std::byte{0};
    }

    XBUFFER_INLINE bool has_value() const noexcept { return mHas[0] != std::byte{0}; }
    XBUFFER_INLINE explicit operator bool() const noexcept { return has_value(); }
    XBUFFER_INLINE T& operator*() noexcept {
        image::expects(has_value(), "the value of an XOptional that has none");
        return *image::object_at<T>(mValue);
    }
    XBUFFER_INLINE const T& operator*() const noexcept {
        image::expects(has_value(), "the value of an XOptional that has none");
        return *image::object_at<T>(mValue);
    }
    XBUFFER_INLINE T* operator->() noexcept { return &**this; }
    XBUFFER_INLINE const T* operator->() const noexcept { return &**this; }

private:
    XOptional(const XOptional&) noexcept = default;   // private, see XString

    alignas(T) std::byte mValue[sizeof(T)]{};
    std::byte mHas[alignof(T)]{};   // byte 0 is 0 or 1, the others are 0: no padding, so a copy has none to bring along
};

template <class T>
class XOptionalAccess {
public:
    XOptionalAccess(const XOptionalAccess&) noexcept = default;
    XOptionalAccess& operator=(const XOptionalAccess&) = delete;   // XSpace::copy() copies the value

    template <class A>
        requires image::Takes<T, A>
    const XOptionalAccess& operator=(A&& value) const {
        if constexpr (std::is_same_v<T, XString>) {   // an XOptional without a text has an empty one
            image::set_text(mSpace, *image::object_at<image::Handle>(bytes()), std::string_view(std::forward<A>(value)));
            image::will_write(mSpace, bytes() + sizeof(T), 1);
            image::store(bytes() + sizeof(T), std::uint8_t{1});
        } else {
            const T made = image::made_from<T>(std::forward<A>(value));
            emplace() = made;
        }
        return *this;
    }
    T& emplace() const {   // T{}, in place of what was there
        return *image::object_at<T>(image::emplace(mSpace, bytes(), image::TABLE_OF<T>));
    }
    void reset() const noexcept { image::reset(mSpace, bytes(), image::TABLE_OF<T>); }

    bool has_value() const noexcept { return mOptional->has_value(); }
    explicit operator bool() const noexcept { return has_value(); }
    T& operator*() const noexcept { return **mOptional; }
    T* operator->() const noexcept { return &**mOptional; }

private:
    friend class XSpace;
    XOptionalAccess(image::Space& space, XOptional<T>& optional) noexcept : mSpace(space), mOptional(&optional) {}
    std::byte* bytes() const noexcept { return image::bytes_at(mOptional); }   // the value, and then the byte that says that there is one

    image::Space& mSpace;   // as a reference it tells GCC that what comes from here outlives the access: -Wdangling-reference
    XOptional<T>* mOptional;
};

template <class T>
XBUFFER_INLINE XOptionalAccess<T> XSpace::operator[](XOptional<T>& optional) noexcept {
    image::look_at(&mSpace, &optional);
    return {mSpace, optional};
}

}  // namespace xbuffer
