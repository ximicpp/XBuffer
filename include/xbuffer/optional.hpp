// XOptional: a value that may be missing, stored in place. A missing value is all zeros.
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/string.hpp>

#include <cstddef>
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
        requires(!std::is_trivially_copyable_v<T>);
    XOptional& operator=(XOptional&& other) noexcept   // the two change places
        requires(!std::is_trivially_copyable_v<T>);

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
    XOptional& operator=(A&& value);
    T& emplace() noexcept   // T{}, in place of what was there
        requires std::is_trivially_copyable_v<T>;
    void reset() noexcept
        requires std::is_trivially_copyable_v<T>;

    bool has_value() const noexcept;
    explicit operator bool() const noexcept;
    T& operator*() noexcept;
    const T& operator*() const noexcept;
    T* operator->() noexcept;
    const T* operator->() const noexcept;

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
    const XOptionalAccess& operator=(A&& value) const;
    T& emplace() const;   // T{}, in place of what was there
    void reset() const noexcept;

    bool has_value() const noexcept;
    explicit operator bool() const noexcept;
    T& operator*() const noexcept;
    T* operator->() const noexcept;

private:
    friend class XSpace;
    XOptionalAccess(image::Space& space, XOptional<T>& optional) noexcept : mSpace(&space), mOptional(&optional) {}

    image::Space* mSpace;
    XOptional<T>* mOptional;
};

}  // namespace xbuffer
