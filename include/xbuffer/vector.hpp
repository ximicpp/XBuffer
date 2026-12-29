// XVector: a list of a record, and XVectorAccess, which reads and changes it: message[unit.heroes].emplace_back().
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/string.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <type_traits>
#include <utility>

namespace xbuffer {

// A handle, see XString: it cannot be copied, and moving it takes the elements along, within one message.
template <class T>
class XVector {
public:
    using value_type = T;

    constexpr XVector() noexcept = default;
    XVector(XVector&& other) noexcept : mHandle(std::exchange(other.mHandle, {})) {}
    XVector& operator=(XVector&& other) noexcept {
        std::swap(mHandle, other.mHandle);
        return *this;
    }
    constexpr ~XVector() { image::let_go(mHandle); }

private:
    friend struct image::HandleOf;
    XVector(const XVector&) noexcept = default;   // private, see XString

    image::Handle mHandle;
};

// A record with containers that was taken out of a list and belongs to the same message as before. It goes into any list of that
// message without a copy, and into one of another message with a copy of its content. If it goes nowhere, its content is given
// back. It ends as references do, see buffer.hpp: after a call of rule 1 it can only be dropped. It must be gone before its buffer.
template <class T>
class [[nodiscard]] XTaken {
public:
    XTaken(XTaken&& other) noexcept
        : mSpace(std::exchange(other.mSpace, nullptr)), mStamp(other.mStamp), mRecord(std::move(other.mRecord)) {}
    XTaken& operator=(XTaken&&) = delete;
    ~XTaken();

    T& operator*() noexcept { return mRecord; }
    T* operator->() noexcept { return &mRecord; }

private:
    template <class>
    friend class XVectorAccess;
    XTaken(image::Space& space, T&& record) noexcept : mSpace(&space), mStamp(space.current), mRecord(std::move(record)) {}

    image::Space* mSpace;   // null: the record is somewhere else now
    image::Stamp mStamp;
    T mRecord;
};

// Positions are pointers. A reference to an element ends when elements come or go in front of it, or when the list has to grow.
// All functions are const: they change the list, not the access.
template <class T>
class XVectorAccess {
public:
    using value_type = T;
    using size_type = std::uint32_t;
    using difference_type = std::ptrdiff_t;
    using reference = T&;
    using iterator = T*;

    XVectorAccess(const XVectorAccess&) noexcept = default;
    XVectorAccess& operator=(const XVectorAccess&) = delete;   // XSpace::copy() copies the elements

    T* data() const noexcept;
    T* begin() const noexcept;
    T* end() const noexcept;
    T& operator[](std::size_t index) const noexcept;
    T& front() const noexcept;
    T& back() const noexcept;
    std::uint32_t size() const noexcept;
    bool empty() const noexcept;
    std::uint32_t capacity() const noexcept;

    // Every argument may be an element, or a part, of this very list.
    T& emplace_back() const;   // T{}: fill it in place
    template <class A>
        requires image::Takes<T, A>
    T& emplace_back(A&& value) const;
    void push_back(const T& value) const
        requires std::is_trivially_copyable_v<T>;
    void push_back(XTaken<T>&& record) const;
    void pop_back() const noexcept;
    T* emplace(const T* at) const;   // T{}
    template <class A>
        requires image::Takes<T, A>
    T* insert(const T* at, A&& value) const;
    T* insert(const T* at, XTaken<T>&& record) const;
    template <std::input_iterator I, std::sentinel_for<I> S>
        requires image::Takes<T, std::iter_reference_t<I>>
    T* insert(const T* at, I first, S last) const;
    T* erase(const T* at) const noexcept;
    T* erase(const T* first, const T* last) const noexcept;
    // Takes an element out and returns it: a T without containers, otherwise an XTaken<T>.
    using taken_type = std::conditional_t<std::is_trivially_copyable_v<T>, T, XTaken<T>>;
    [[nodiscard]] taken_type extract(const T* at) const noexcept;
    template <std::ranges::input_range R>
        requires image::Takes<T, std::ranges::range_reference_t<R>>
    void assign(R&& elements) const;
    template <std::ranges::input_range R>
        requires image::Takes<T, std::ranges::range_reference_t<R>>
    void append(R&& elements) const;

    // A position, not an index: v.erase(v.begin() + i).
    T* emplace(int at) const = delete;
    template <class A>
    T* insert(int at, A&& value) const = delete;
    T* erase(int at) const = delete;
    taken_type extract(int at) const = delete;

    void resize(std::size_t count) const;   // new elements are T{}
    void reserve(std::size_t count) const;
    void clear() const noexcept;
    // For a count that came from outside. False, and nothing done, if it cannot fit under the limit of the buffer or there is no
    // memory.
    [[nodiscard]] bool try_resize(std::size_t count) const;

private:
    friend class XSpace;
    XVectorAccess(image::Space& space, image::Handle& handle) noexcept : mSpace(&space), mHandle(&handle) {}

    image::Space* mSpace;
    image::Handle* mHandle;
};

// Removes the elements for which the predicate is true and keeps the order of the others. Returns how many were removed.
template <class T, std::predicate<const T&> P>
std::size_t erase_if(const XVectorAccess<T>& list, P predicate) {
    const std::uint32_t before = list.size();
    T* to = list.begin();
    for (T& element : list) {
        if (!predicate(std::as_const(element))) {
            if (to != &element) {
                *to = std::move(element);   // the ones to remove go to the end, with what is below them
            }
            ++to;
        }
    }
    list.erase(to, list.end());
    return before - list.size();
}

}  // namespace xbuffer

// Its positions stay valid without it.
template <class T>
inline constexpr bool std::ranges::enable_borrowed_range<xbuffer::XVectorAccess<T>> = true;
