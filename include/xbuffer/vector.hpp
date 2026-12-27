// XVector: a list inside a buffer. Positions are pointers, and the rules for them are those of std::vector.
// docs/rewrite/API.md, "Containers", has the rules that all four containers share.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/type.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <type_traits>

namespace xbuffer {

template <class T>
class XVector {
public:
    using value_type = T;
    using size_type = std::uint32_t;
    using difference_type = std::ptrdiff_t;
    using reference = T&;
    using const_reference = const T&;
    using iterator = T*;
    using const_iterator = const T*;

    constexpr XVector() noexcept = default;
    XVector& operator=(const XVector& other);

    T* data() noexcept;
    const T* data() const noexcept;
    T* begin() noexcept;
    const T* begin() const noexcept;
    T* end() noexcept;
    const T* end() const noexcept;
    T& operator[](std::size_t index) noexcept;
    const T& operator[](std::size_t index) const noexcept;
    T& front() noexcept;
    const T& front() const noexcept;
    T& back() noexcept;
    const T& back() const noexcept;

    std::uint32_t size() const noexcept;
    bool empty() const noexcept;
    std::uint32_t capacity() const noexcept;

    // Every argument may be an element, or a part, of this very container.
    T& emplace_back();  // T{}: fill it in place. A record with containers is not built outside and moved in
    template <class A>
        requires std::is_assignable_v<T&, A>
    T& emplace_back(A&& value);
    void push_back(const T& value);
    void pop_back() noexcept;
    T* insert(const T* at, const T& value);
    template <std::input_iterator I, std::sentinel_for<I> S>
        requires std::is_assignable_v<T&, std::iter_reference_t<I>>
    T* insert(const T* at, I first, S last);
    T* emplace(const T* at);
    T* erase(const T* at) noexcept;
    T* erase(const T* first, const T* last) noexcept;
    template <std::ranges::input_range R>
        requires std::is_assignable_v<T&, std::ranges::range_reference_t<R>>
    void assign(R&& elements);
    template <std::ranges::input_range R>
        requires std::is_assignable_v<T&, std::ranges::range_reference_t<R>>
    void append(R&& elements);

    // A position, not an index: v.erase(v.begin() + i).
    T* insert(int at, const T& value) = delete;
    T* emplace(int at) = delete;
    T* erase(int at) = delete;

    void resize(std::size_t count);  // new elements are T{}
    void reserve(std::size_t count);
    void clear() noexcept;
    // For a count that came from outside. False, and nothing done, if it cannot fit under the limit of the buffer or there
    // is no memory.
    [[nodiscard]] bool try_resize(std::size_t count);

private:
    XVector(const XVector&) noexcept = default;  // private: a container cannot leave its buffer

    image::Head mHead;
};

// Removes the elements for which the predicate is true and keeps the order of the others. Returns how many were removed.
template <class T, std::predicate<const T&> P>
std::size_t erase_if(XVector<T>& vector, P predicate) {
    const std::size_t before = vector.size();
    for (const T* at = vector.begin(); at != vector.end();) {
        at = predicate(*at) ? vector.erase(at) : at + 1;
    }
    return before - vector.size();
}

}  // namespace xbuffer
