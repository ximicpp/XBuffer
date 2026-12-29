// XVector: a list of a record, and XVectorAccess, which reads and changes it: message[unit.heroes].emplace_back().
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/string.hpp>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <new>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace xbuffer {

namespace image {
// Elements that one call can copy.
template <class T, class I, class S>
inline constexpr bool IS_ARRAY_OF = std::contiguous_iterator<I> && std::sized_sentinel_for<S, I> &&
                                    std::is_same_v<std::iter_value_t<I>, T> && std::is_trivially_copyable_v<T>;
}  // namespace image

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
    std::byte* bytes() noexcept { return image::bytes_at(&mRecord); }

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
    XVectorAccess(image::Space& space, image::Handle& handle) noexcept : mSpace(space), mHandle(&handle) {}

    static constexpr const image::Contents& contents() noexcept { return image::CONTENTS_OF<XVector<T>>; }
    std::uint32_t index_of(const T* at) const noexcept;
    T& push(const T& value) const;
    XBUFFER_INLINE void* open_gap(std::uint32_t index) const {
        return image::open_gap(mSpace, *mHandle, contents(), index) - sizeof(T);
    }
    template <class I, class S>
    void append_each(I first, S last) const;

    image::Space& mSpace;   // as a reference it tells GCC that what comes from here outlives the access: -Wdangling-reference
    image::Handle* mHandle;
};

// ---------------------------------------------------------------- access

template <class T>
XBUFFER_INLINE XVectorAccess<T> XSpace::operator[](XVector<T>& list) noexcept {
    image::look_at(&mSpace, &list, &image::CONTENTS_OF<XVector<T>>);
    return {mSpace, image::handle_of(list)};
}
template <class T>
XBUFFER_INLINE const std::span<const T> XConstSpace::operator[](const XVector<T>& list) const noexcept {
    image::look_at(mSpace, &list, &image::CONTENTS_OF<XVector<T>>);
    const image::Handle& handle = image::handle_of(list);
    return {image::object_at<T>(static_cast<const std::byte*>(image::content_of(*mWindows, handle))), handle.size};
}

template <class T>
XBUFFER_INLINE T* XVectorAccess<T>::data() const noexcept {
    return image::object_at<T>(image::content_of(mSpace.windows, *mHandle));
}
template <class T>
XBUFFER_INLINE T* XVectorAccess<T>::begin() const noexcept {
    return data();
}
template <class T>
XBUFFER_INLINE T* XVectorAccess<T>::end() const noexcept {
    return data() + mHandle->size;
}
template <class T>
XBUFFER_INLINE T& XVectorAccess<T>::operator[](std::size_t index) const noexcept {
    image::expects(index < mHandle->size, "an index is not below the size of its list");
    return data()[index];
}
template <class T>
XBUFFER_INLINE T& XVectorAccess<T>::front() const noexcept {
    return (*this)[0];
}
template <class T>
XBUFFER_INLINE T& XVectorAccess<T>::back() const noexcept {
    return (*this)[std::size_t{mHandle->size} - 1];
}
template <class T>
XBUFFER_INLINE std::uint32_t XVectorAccess<T>::size() const noexcept {
    return mHandle->size;
}
template <class T>
XBUFFER_INLINE bool XVectorAccess<T>::empty() const noexcept {
    return mHandle->size == 0;
}
template <class T>
inline std::uint32_t XVectorAccess<T>::capacity() const noexcept {
    return image::capacity_of(mSpace, *mHandle);
}
template <class T>
XBUFFER_INLINE std::uint32_t XVectorAccess<T>::index_of(const T* at) const noexcept {
    const std::size_t index = static_cast<std::size_t>(at - data());
    image::expects(index <= mHandle->size, "a position belongs to another list, or its list has changed since");
    return static_cast<std::uint32_t>(index);
}

// ---------------------------------------------------------------- one element

// These and pop_back() write the size on both ways: only then does a loop keep it in a register.
template <class T>
XBUFFER_INLINE T& XVectorAccess<T>::emplace_back() const {
    std::byte* place = image::content_with_room(mSpace, *mHandle);
    std::uint32_t size = mHandle->size;
    if (place != nullptr) [[likely]] {
        place += std::size_t{size} * sizeof(T);
        ++size;
    } else {
        place = image::push_slowly(mSpace, *mHandle, contents());
        size = mHandle->size;
    }
    mHandle->size = size;
    return *::new (static_cast<void*>(place)) T{};
}
template <class T>
XBUFFER_INLINE T& XVectorAccess<T>::push(const T& value) const {
    std::byte* const content = image::content_with_room(mSpace, *mHandle);
    std::uint32_t size = mHandle->size;
    T* element;
    if (content != nullptr) [[likely]] {
        element = ::new (static_cast<void*>(content + std::size_t{size} * sizeof(T))) T(value);
        ++size;
    } else {
        const T made = value;   // it can be an element of this list, which moves
        element = ::new (static_cast<void*>(image::push_slowly(mSpace, *mHandle, contents()))) T(made);
        size = mHandle->size;
    }
    mHandle->size = size;
    return *element;
}
template <class T>
template <class A>
    requires image::Takes<T, A>
XBUFFER_INLINE T& XVectorAccess<T>::emplace_back(A&& value) const {
    if constexpr (std::is_same_v<T, XString>) {
        image::insert_text(mSpace, *mHandle, mHandle->size, std::string_view(std::forward<A>(value)));
        return back();
    } else {
        return push(image::made_from<T>(std::forward<A>(value)));
    }
}
template <class T>
XBUFFER_INLINE void XVectorAccess<T>::push_back(const T& value) const
    requires std::is_trivially_copyable_v<T>
{
    static_cast<void>(push(value));
}
template <class T>
inline void XVectorAccess<T>::push_back(XTaken<T>&& record) const {
    static_cast<void>(insert(end(), std::move(record)));
}
template <class T>
XBUFFER_INLINE void XVectorAccess<T>::pop_back() const noexcept {
    image::expects(!empty(), "pop_back() of an empty list");
    std::uint32_t size = mHandle->size - 1;
    if (mSpace.careful == 0 && (mHandle->at & 3) == 0) [[likely]] {   // it has room: as it is not empty, `at` is not 0
        if constexpr (!image::IS_PLAIN<T>) {
            image::release_below(mSpace, image::bytes_at(data() + size), 1, image::TABLE_OF<T>);
        }
    } else {
        image::erase(mSpace, *mHandle, contents(), size, 1);
        size = mHandle->size;
    }
    mHandle->size = size;
}
template <class T>
inline T* XVectorAccess<T>::emplace(const T* at) const {
    return ::new (open_gap(index_of(at))) T{};
}
template <class T>
template <class A>
    requires image::Takes<T, A>
inline T* XVectorAccess<T>::insert(const T* at, A&& value) const {
    const std::uint32_t index = index_of(at);
    if constexpr (std::is_same_v<T, XString>) {
        image::insert_text(mSpace, *mHandle, index, std::string_view(std::forward<A>(value)));
        return data() + index;
    } else {
        const T made = image::made_from<T>(std::forward<A>(value));
        return ::new (open_gap(index)) T(made);
    }
}
template <class T>
inline T* XVectorAccess<T>::insert(const T* at, XTaken<T>&& record) const {
    image::Space* const from = record.mSpace;
    if (from == nullptr) [[unlikely]] {
        image::fail("an XTaken goes into a list twice");
    }
    std::byte* const place =
        image::insert_taken(mSpace, *mHandle, contents(), index_of(at), *from, record.mStamp, record.bytes());
    record.mSpace = nullptr;
    return image::object_at<T>(place);
}
template <class T>
inline T* XVectorAccess<T>::erase(const T* at) const noexcept {
    return erase(at, at + 1);
}
template <class T>
inline auto XVectorAccess<T>::extract(const T* at) const noexcept -> taken_type {
    const std::uint32_t index = index_of(at);
    T& element = (*this)[index];
    if constexpr (std::is_trivially_copyable_v<T>) {
        const T result = element;
        image::take_out(mSpace, *mHandle, contents(), index, 1);
        return result;
    } else {
        XTaken<T> result(mSpace, std::move(element));
        image::take_out(mSpace, *mHandle, contents(), index, 1);
        return result;
    }
}
template <class T>
XTaken<T>::~XTaken() {
    if (mSpace != nullptr && mStamp == mSpace->current) {
        image::release_below(*mSpace, bytes(), 1, image::TABLE_OF<T>);
        image::forget_blocks(bytes(), image::TABLE_OF<T>);
    }   // else ~T() notes that a record was dropped, if it has a block
}

// ---------------------------------------------------------------- several elements

template <class T>
inline T* XVectorAccess<T>::erase(const T* first, const T* last) const noexcept {
    const std::uint32_t index = index_of(first);
    image::expects(first <= last, "erase() gets the end in front of the beginning");
    image::erase(mSpace, *mHandle, contents(), index, index_of(last) - index);
    return data() + index;
}
// A walk that can be repeated is made twice: so the list grows once, and what it leaves behind stays until the end, because the
// elements can come from there.
template <class T>
template <class I, class S>
void XVectorAccess<T>::append_each(I first, S last) const {
    image::Outgrown old(mSpace);
    if constexpr (std::forward_iterator<I>) {
        const std::uint32_t count = image::checked_count(static_cast<std::uint64_t>(std::ranges::distance(first, last)));
        if (count == 0) {
            return;
        }
        static_cast<void>(image::room_for_more(mSpace, *mHandle, contents(), count, data(), old));
    }
    for (; first != last; ++first) {
        static_cast<void>(emplace_back(*first));
    }
}
template <class T>
template <std::input_iterator I, std::sentinel_for<I> S>
    requires image::Takes<T, std::iter_reference_t<I>>
T* XVectorAccess<T>::insert(const T* at, I first, S last) const {
    const std::uint32_t index = index_of(at);
    if constexpr (image::IS_ARRAY_OF<T, I, S>) {
        const std::uint32_t count = image::checked_count(static_cast<std::uint64_t>(last - first));
        return image::object_at<T>(image::insert(mSpace, *mHandle, contents(), index, count, std::to_address(first)));
    } else {
        const std::uint32_t before = mHandle->size;
        append_each(std::move(first), std::move(last));
        image::will_write(mSpace, begin() + index, std::size_t{before - index} * sizeof(T));
        std::rotate(begin() + index, begin() + before, end());
        return begin() + index;
    }
}
template <class T>
template <std::ranges::input_range R>
    requires image::Takes<T, std::ranges::range_reference_t<R>>
void XVectorAccess<T>::assign(R&& elements) const {
    if constexpr (image::IS_ARRAY_OF<T, std::ranges::iterator_t<R>, std::ranges::sentinel_t<R>>) {
        image::assign(mSpace, *mHandle, contents(), std::ranges::data(elements), std::ranges::size(elements));
    } else {
        const std::uint32_t before = mHandle->size;
        append_each(std::ranges::begin(elements), std::ranges::end(elements));
        image::erase(mSpace, *mHandle, contents(), 0, before);
    }
}
template <class T>
template <std::ranges::input_range R>
    requires image::Takes<T, std::ranges::range_reference_t<R>>
void XVectorAccess<T>::append(R&& elements) const {
    if constexpr (image::IS_ARRAY_OF<T, std::ranges::iterator_t<R>, std::ranges::sentinel_t<R>>) {
        const std::uint32_t count = image::checked_count(std::ranges::size(elements));
        static_cast<void>(image::insert(mSpace, *mHandle, contents(), mHandle->size, count, std::ranges::data(elements)));
    } else {
        append_each(std::ranges::begin(elements), std::ranges::end(elements));
    }
}

template <class T>
inline void XVectorAccess<T>::resize(std::size_t count) const {
    image::resize(mSpace, *mHandle, contents(), count);
}
template <class T>
inline bool XVectorAccess<T>::try_resize(std::size_t count) const {
    if (count > mHandle->size &&
        (count > mSpace.limit / sizeof(T) || !image::try_reserve(mSpace, *mHandle, contents(), count))) {
        return false;
    }
    resize(count);
    return true;
}
template <class T>
inline void XVectorAccess<T>::reserve(std::size_t count) const {
    if (mHandle->at == 0 && count != 0) {
        static_cast<void>(image::first_block(mSpace, *mHandle, sizeof(T), count, 0));
    } else {
        image::reserve(mSpace, *mHandle, contents(), count);
    }
}
template <class T>
inline void XVectorAccess<T>::clear() const noexcept {
    image::clear(mSpace, *mHandle, contents());
}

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
