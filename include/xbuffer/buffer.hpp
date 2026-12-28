// XBuffer: one message that lies in memory the way it is sent. edit() changes it, read() reads it, borrow() and pack()
// send it. docs/rewrite/API.md has the table of what every call does in every state of a buffer.
#pragma once

#include <xbuffer/layout.hpp>
#include <xbuffer/memory.hpp>
#include <xbuffer/pack.hpp>
#include <xbuffer/scope.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/storage.hpp>
#include <xbuffer/type.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace xbuffer {

template <class T>
class XBuffer;

namespace image {

// One edit(): opened before the program's function runs and closed after it, also when the function throws. Inside another
// edit() of the same buffer it does nothing. The scope is an object of its own, because containers know its address: so the
// compiler keeps in a register whether it is open.
class Edit {
public:
    XBUFFER_INLINE Edit(Buffer& buffer, Scope& scope) noexcept : mScope(is_busy(buffer) ? nullptr : &scope) {
        if (mScope != nullptr) [[likely]] {
            buffer.change = next_change();
            open_scope(scope, buffer);
        }
    }
    Edit(const Edit&) = delete;
    Edit& operator=(const Edit&) = delete;
    XBUFFER_INLINE ~Edit() {
        if (mScope != nullptr) {
            static_cast<void>(close_scope(*mScope));
        }
    }

    XBUFFER_INLINE bool is_part_of_another() const noexcept { return mScope == nullptr; }

    XBUFFER_INLINE XErrc close() noexcept {
        Scope* const scope = std::exchange(mScope, nullptr);
        return scope != nullptr ? close_scope(*scope) : XErrc::ok;
    }

private:
    Scope* mScope;
};

template <class T>
Buffer& buffer_of(XBuffer<T>& buffer) noexcept;
template <class T>
const Buffer& buffer_of(const XBuffer<T>& buffer) noexcept;

}  // namespace image

template <class T>
class XBuffer {
public:
    // Allocates nothing: the first edit() does. The limit is compared with the size of the message after every edit(); one
    // above 2 GiB - 8 counts as 2 GiB - 8. It moves along with the content.
    XBuffer() noexcept : XBuffer(image::MAX_USED) {}
    explicit XBuffer(std::size_t limit) noexcept : mBuffer(TABLE, limit) {}
    XBuffer(XBuffer&& other) noexcept = default;
    XBuffer& operator=(XBuffer&& other) noexcept = default;

    // Calls f(T&). References into the content are valid until edit() returns, except those into a container that grew.
    template <class F>
    XStatus edit(F&& f) {
        static_assert(std::is_void_v<std::invoke_result_t<F, T&>>,
                      "edit(): the function returns nothing; to give up a change use transact()");
        if (mBuffer.data == nullptr && !image::take_first_block(mBuffer, TABLE, image::first_room(TABLE))) [[unlikely]] {
            return XErrc::no_memory;
        }
        image::Scope memory;
        image::Edit scope(mBuffer, memory);
        if (scope.is_part_of_another() && mBuffer.held) [[unlikely]] {   // a transaction cannot have edit() in it
            return XErrc::busy;
        }
        std::forward<F>(f)(*image::object_at<T>(mBuffer.data + sizeof(image::Header)));
        return XStatus(scope.close(), true);
    }

    // Calls f(const T&) and returns its result. Never changes the buffer: any number of threads may read.
    template <class F>
    std::invoke_result_t<F, const T&> read(F&& f) const {
        using R = std::invoke_result_t<F, const T&>;
        static_assert(!std::is_reference_v<R> && !std::is_pointer_v<R> && !std::ranges::borrowed_range<R> &&
                          !std::input_or_output_iterator<R>,
                      "read(): the result would point into the buffer; return a value");
        if constexpr (XBUFFER_DEBUG != 0) {
            const image::Reading reading(mBuffer);
            return std::forward<F>(f)(root());
        } else {
            return std::forward<F>(f)(root());
        }
    }

    // The image, without a copy: for the same machine, and for a peer that goes on changing the message. Only trusted peers
    // read this form. Valid until the next change. It may have to join the content first, so it is not for a const buffer:
    // one thread borrows and hands the XWire to the others.
    XWire borrow() noexcept { return image::borrow(mBuffer); }
    XWire borrow() const = delete;

    // The compact form: the smallest, and the same bytes for the same content if its records have no padding. For players,
    // for storage and for most other machines. Never changes the buffer. The earlier content of `out` is replaced.
    XStatus pack(std::string& out) const { return image::pack_to<TABLE>(mBuffer, out); }
    XStatus pack(std::vector<std::byte>& out) const { return image::pack_to<TABLE>(mBuffer, out); }
    // Returns the part of `out` that was written. pack_room() bytes are enough in every state; with less the result can be
    // no_space, and size() is what to provide.
    XWire pack_into(std::span<std::byte> out) const noexcept { return image::pack_into<TABLE>(mBuffer, out.data(), out.size()); }
    std::size_t pack_room() const noexcept { return size_bytes() + image::COPY_SLACK; }

    // The limit stays.
    XStatus copy_from(const XBuffer& other) noexcept { return image::copy(mBuffer, other.mBuffer); }
    XStatus clear() noexcept { return image::clear_to<TABLE>(mBuffer); }  // the content is T{}; the memory stays
    XStatus reserve(std::size_t bytes) noexcept { return image::reserve(mBuffer, bytes); }  // room for a message of this size

    std::size_t limit() const noexcept { return mBuffer.limit; }
    void set_limit(std::size_t limit) noexcept {  // counts from the end of the next edit() on
        mBuffer.limit = static_cast<std::uint32_t>(std::min<std::size_t>(limit, image::MAX_USED));
    }
    std::size_t size_bytes() const noexcept { return image::size_bytes(mBuffer); }      // of the image
    std::size_t memory_bytes() const noexcept { return image::memory_bytes(mBuffer); }  // room for a message of this size

private:
    template <class U>
    friend image::Buffer& image::buffer_of(XBuffer<U>& buffer) noexcept;
    template <class U>
    friend const image::Buffer& image::buffer_of(const XBuffer<U>& buffer) noexcept;

    static constexpr const image::Table& TABLE = image::MessageLayout<T>::TABLE;

    XBUFFER_INLINE const T& root() const noexcept {
        if (mBuffer.data == nullptr) [[unlikely]] {
            return image::MessageLayout<T>::EMPTY.root;
        }
        return *image::object_at<T>(static_cast<const std::byte*>(mBuffer.data) + sizeof(image::Header));
    }

    image::Buffer mBuffer;
};

namespace image {

template <class T>
Buffer& buffer_of(XBuffer<T>& buffer) noexcept {
    return buffer.mBuffer;
}
template <class T>
const Buffer& buffer_of(const XBuffer<T>& buffer) noexcept {
    return buffer.mBuffer;
}

}  // namespace image

}  // namespace xbuffer
