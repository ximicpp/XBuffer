// XVector: a list inside a buffer. Positions are pointers, and the rules for them are those of std::vector.
// docs/rewrite/API.md, "Containers", has the rules that all four containers share.
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/type.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <ranges>
#include <type_traits>
#include <utility>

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

    static constexpr const image::Table& table() { return image::elements_of<XVector>(); }
    static constexpr bool is_plain() { return table().slot_count == 0; }  // its elements can be copied as bytes

    // Can they be copied as they lie there?
    template <class R>
    static constexpr bool is_block_of_elements() {
        if constexpr (std::ranges::contiguous_range<R> && std::ranges::sized_range<R>) {
            return is_plain() && std::is_trivially_copyable_v<T> && std::is_same_v<std::ranges::range_value_t<R>, T>;
        } else {
            return false;
        }
    }

    std::byte* place(std::size_t index) noexcept { return mHead.data() + index * sizeof(T); }
    void take_room_for_one(image::Outgrown& old);
    void add_new_ones(std::size_t count);
    template <class P>
    std::uint32_t remove_if(P& predicate) {
        return image::erase_elements_if<image::elements_of<XVector>(), T>(mHead, predicate);
    }
    template <class U, std::predicate<const U&> P>
    friend std::size_t erase_if(XVector<U>& vector, P predicate);

    image::Head mHead;
};

// ---------------------------------------------------------------- access

template <class T>
XBUFFER_INLINE T* XVector<T>::data() noexcept {
    return image::object_at<T>(mHead.data());   // of an empty one some address, with no element there
}
template <class T>
XBUFFER_INLINE const T* XVector<T>::data() const noexcept {
    return image::object_at<T>(mHead.data());
}
template <class T>
XBUFFER_INLINE T* XVector<T>::begin() noexcept {
    return data();
}
template <class T>
XBUFFER_INLINE const T* XVector<T>::begin() const noexcept {
    return data();
}
template <class T>
XBUFFER_INLINE T* XVector<T>::end() noexcept {
    return data() + mHead.size;
}
template <class T>
XBUFFER_INLINE const T* XVector<T>::end() const noexcept {
    return data() + mHead.size;
}
template <class T>
XBUFFER_INLINE T& XVector<T>::operator[](std::size_t index) noexcept {
    return data()[index];
}
template <class T>
XBUFFER_INLINE const T& XVector<T>::operator[](std::size_t index) const noexcept {
    return data()[index];
}
template <class T>
XBUFFER_INLINE T& XVector<T>::front() noexcept {
    return *data();
}
template <class T>
XBUFFER_INLINE const T& XVector<T>::front() const noexcept {
    return *data();
}
template <class T>
XBUFFER_INLINE T& XVector<T>::back() noexcept {
    return data()[mHead.size - 1];
}
template <class T>
XBUFFER_INLINE const T& XVector<T>::back() const noexcept {
    return data()[mHead.size - 1];
}
template <class T>
XBUFFER_INLINE std::uint32_t XVector<T>::size() const noexcept {
    return mHead.size;
}
template <class T>
XBUFFER_INLINE bool XVector<T>::empty() const noexcept {
    return mHead.size == 0;
}
template <class T>
XBUFFER_INLINE std::uint32_t XVector<T>::capacity() const noexcept {
    return mHead.in_block() ? image::capacity_of(mHead, mHead.data()) : 0;
}

// ---------------------------------------------------------------- at the end

template <class T>
void XVector<T>::take_room_for_one(image::Outgrown& old) {
    const std::uint64_t needed = mHead.in_block() ? std::uint64_t{mHead.size} + 1 : table().first_count;
    static_cast<void>(image::grow(mHead, table(), needed, mHead.size, old));
}

template <class T>
XBUFFER_INLINE T& XVector<T>::emplace_back() {
    using namespace image;
    // The size is stored last: then a loop has it in a register.
    const std::uint32_t size = mHead.size;
    const std::uint64_t word = mHead.word();
    if (Head::has_room(word)) [[likely]] {
        std::byte* const data = mHead.roomy_data(word);
        if (size < room_at(data)) [[likely]] {
            T& element = make_new<T>(data + std::size_t{size} * sizeof(T));
            mHead.size = size + 1;
            return element;
        }
    }
    T& element = make_new<T>(make_room_for_one(mHead, table(), word) + std::size_t{size} * sizeof(T));
    mHead.size = size + 1;
    return element;
}
template <class T>
template <class A>
    requires std::is_assignable_v<T&, A>
XBUFFER_INLINE T& XVector<T>::emplace_back(A&& value) {
    using namespace image;
    if constexpr (std::is_arithmetic_v<T>) {
        push_back(static_cast<T>(value));
        return back();
    } else {
        Outgrown old;   // the value can lie in it
        if (!mHead.has_room() || mHead.size == room_at(mHead.data())) [[unlikely]] {
            take_room_for_one(old);
        }
        T& element = make_new<T>(place(mHead.size++));
        element = std::forward<A>(value);
        return element;
    }
}
template <class T>
XBUFFER_INLINE void XVector<T>::push_back(const T& value) {
    using namespace image;
    if constexpr (is_plain() && std::is_trivially_copyable_v<T>) {
        const std::uint32_t size = mHead.size;
        const std::uint64_t word = mHead.word();
        if (Head::has_room(word)) [[likely]] {
            std::byte* const data = mHead.roomy_data(word);
            if (size < room_at(data)) [[likely]] {
                object_at<T>(data)[size] = value;
                mHead.size = size + 1;
                return;
            }
        }
        const T copy = value;
        object_at<T>(make_room_for_one(mHead, table(), word))[size] = copy;
        mHead.size = size + 1;
    } else {
        static_cast<void>(emplace_back(value));
    }
}
template <class T>
XBUFFER_INLINE void XVector<T>::pop_back() noexcept {
    using namespace image;
    const std::uint32_t size = mHead.size - 1;
    std::byte* const data = mHead.data();
    if (holds_too_much(mHead, data, table(), size)) [[unlikely]] {
        return remove_tail_slowly(mHead, table(), size);
    }
    std::byte* const last = data + std::size_t{size} * sizeof(T);
    if constexpr (!is_plain()) {
        mHead.size = size;   // before the calls, so that nothing has to be kept for it
        release_below_one<elements_of<XVector>()>(last);
    }
    if (sizeof(T) <= 64 || gives_up_zeros(&mHead)) {   // up to 64 bytes it is cheaper than to find out
        std::memset(last, 0, sizeof(T));
    }
    if constexpr (is_plain()) {
        mHead.size = size;   // last, as in emplace_back()
    }
}

template <class T>
template <std::ranges::input_range R>
    requires std::is_assignable_v<T&, std::ranges::range_reference_t<R>>
void XVector<T>::append(R&& elements) {
    using namespace image;
    if constexpr (is_block_of_elements<R>()) {
        append_block(mHead, table(), std::ranges::data(elements), std::ranges::size(elements));
    } else {
        Outgrown old;   // the elements can lie in it
        auto at = std::ranges::begin(elements);
        const auto last = std::ranges::end(elements);
        if constexpr (std::ranges::sized_range<R> || std::ranges::forward_range<R>) {
            const std::uint64_t count = static_cast<std::uint64_t>(std::ranges::distance(at, last));
            if (count > capacity() - mHead.size) {
                static_cast<void>(grow(mHead, table(), mHead.size + count, mHead.size, old));
            }
        }
        for (; at != last; ++at) {
            static_cast<void>(emplace_back(*at));   // a range can have more elements than it says
        }
    }
}
template <class T>
template <std::ranges::input_range R>
    requires std::is_assignable_v<T&, std::ranges::range_reference_t<R>>
void XVector<T>::assign(R&& elements) {
    using namespace image;
    const std::uint32_t before = mHead.size;
    if constexpr (is_block_of_elements<R>()) {
        const T* const from = std::ranges::data(elements);
        const std::uint64_t count = std::ranges::size(elements);
        if (count == 0) {
            clear();
            return;
        }
        Outgrown old;   // the elements can lie in it
        if (count > capacity()) {
            static_cast<void>(grow(mHead, table(), count, 0, old));
        }
        std::memmove(mHead.data(), from, static_cast<std::size_t>(count) * sizeof(T));
        mHead.size = static_cast<std::uint32_t>(count);
        if (count < before) {
            wipe_tail(mHead, table(), before);
            after_removal(mHead, mHead.data(), table(), before);
        }
        return;
    }
    append(std::forward<R>(elements));   // the old elements stay until all new ones are there, some of which can be parts of them
    if (before != 0) {
        erase_elements<elements_of<XVector>()>(mHead, 0, before);
    }
}

template <class T>
void XVector<T>::resize(std::size_t count) {
    if (count < mHead.size) {
        return image::remove_tail<image::elements_of<XVector>()>(mHead, static_cast<std::uint32_t>(count));
    }
    add_new_ones(count);
}
template <class T>
XBUFFER_NOINLINE void XVector<T>::add_new_ones(std::size_t count) {
    if (count > capacity()) {
        image::make_room(mHead, table(), count);
    }
    image::make_new_ones<T>(place(mHead.size), count - mHead.size);
    mHead.size = static_cast<std::uint32_t>(count);
}
template <class T>
bool XVector<T>::try_resize(std::size_t count) {
    using namespace image;
    if (count > capacity()) {
        const std::uint64_t limit = scope_of(this).buffer->limit;
        Outgrown old;
        if (count > (limit - sizeof(Header)) / sizeof(T) || !grow(mHead, table(), count, mHead.size, old, Need::wish)) {
            return false;
        }
    }
    resize(count);
    return true;
}
template <class T>
void XVector<T>::reserve(std::size_t count) {
    if (count > mHead.size) {
        image::reserve(mHead, table(), count);
    }
}
template <class T>
void XVector<T>::clear() noexcept {
    if (mHead.in_block()) {
        image::clear_elements(mHead, table());
    }
}
template <class T>
XVector<T>& XVector<T>::operator=(const XVector& other) {
    image::copy_elements(mHead, other.mHead, table());
    return *this;
}

// ---------------------------------------------------------------- in the middle

template <class T>
T* XVector<T>::emplace(const T* at) {
    using namespace image;
    Outgrown old;
    return &make_new<T>(open_gap<elements_of<XVector>()>(mHead, static_cast<std::uint32_t>(at - data()), 1, old));
}
template <class T>
T* XVector<T>::insert(const T* at, const T& value) {
    using namespace image;
    if constexpr (is_plain() && std::is_trivially_copyable_v<T>) {
        const T copy = value;
        const std::size_t index = static_cast<std::size_t>(at - data());
        const std::uint32_t size = mHead.size;
        const std::uint64_t word = mHead.word();
        std::byte* elements = mHead.roomy_data(word);
        if (!Head::has_room(word) || size >= room_at(elements)) [[unlikely]] {
            elements = make_room_for_one(mHead, table(), word);
        }
        T* const place = object_at<T>(elements) + index;
        std::memmove(place + 1, place, (size - index) * sizeof(T));
        *place = copy;
        mHead.size = size + 1;
        return place;
    } else {
        const T* const values = &value;
        return insert(at, values, values + 1);
    }
}
template <class T>
template <std::input_iterator I, std::sentinel_for<I> S>
    requires std::is_assignable_v<T&, std::iter_reference_t<I>>
T* XVector<T>::insert(const T* at, I first, S last) {
    using namespace image;
    const std::uint32_t index = static_cast<std::uint32_t>(at - data());
    const std::uint32_t before = mHead.size;
    // First behind all others, where nothing that the arguments may lie in has moved yet. Then the two parts change places.
    append(std::ranges::subrange(std::move(first), std::move(last)));
    const std::uint32_t count = mHead.size - before;
    if (index != before && count != 0) {
        const std::uint32_t moved = before - index;
        Outgrown old;
        if (count > capacity() - mHead.size) {
            static_cast<void>(grow(mHead, table(), std::uint64_t{mHead.size} + count, mHead.size, old));
        }
        slide<elements_of<XVector>(), true>(place(index), moved + count, count);
        slide<elements_of<XVector>(), false>(place(std::size_t{before} + count), count, count + moved);
        const std::uint32_t all = mHead.size + count;
        wipe_tail(mHead, table(), all);
    }
    return data() + index;
}
template <class T>
T* XVector<T>::erase(const T* first, const T* last) noexcept {
    const std::uint32_t index = static_cast<std::uint32_t>(first - data());
    if (first != last) {
        image::erase_elements<image::elements_of<XVector>()>(mHead, index, static_cast<std::uint32_t>(last - first));
    }
    return data() + index;
}
template <class T>
T* XVector<T>::erase(const T* at) noexcept {
    if constexpr (is_plain()) {
        const std::size_t index = static_cast<std::size_t>(at - data());
        T* const place = data() + index;
        std::memmove(place, place + 1, (mHead.size - 1 - index) * sizeof(T));
        pop_back();
        return data() + index;
    } else {
        return erase(at, at + 1);
    }
}

// Removes the elements for which the predicate is true and keeps the order of the others. Returns how many were removed.
template <class T, std::predicate<const T&> P>
std::size_t erase_if(XVector<T>& vector, P predicate) {
    return vector.remove_if(predicate);
}

}  // namespace xbuffer
