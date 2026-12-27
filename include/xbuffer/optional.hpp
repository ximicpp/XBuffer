// XOptional: a value that may be missing, stored in place. A missing value is all zeros.
// docs/rewrite/API.md, "Containers", has the rules that all four containers share.
#pragma once

#include <xbuffer/type.hpp>

#include <cstddef>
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
    XOptional& operator=(A&& value);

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

    alignas(T) std::byte mValue[sizeof(T)]{};
    std::byte mHas[alignof(T)]{};  // byte 0 is 0 or 1, the others are 0: no padding, so a copy has none to bring along
};

}  // namespace xbuffer
