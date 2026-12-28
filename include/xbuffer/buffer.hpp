// XBuffer: one message that lies in memory the way it is sent. edit() changes it, read() reads it, borrow() and pack()
// send it. docs/API.md has the table of what every call does in every state of a buffer.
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
#include <memory>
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

// The scopes of edit() are not on the stack: compilers guard a function that has one there, which takes longer than a small
// change. Each thread keeps memory for some inside each other, from its first edit() on. As thread_local objects they would be
// too large: a system has little room for those of a library that is loaded while the program runs.
constexpr std::size_t KEPT = 4;
XBUFFER_THREAD Scope* kept_scopes = nullptr;

struct ScopeKeeper {
    ~ScopeKeeper() {
        spare_piece.ended = true;
        if (current_scope() == nullptr) {   // it is not if the program calls exit() inside an edit()
            release_message(std::exchange(kept_scopes, nullptr));
        }
    }
};
// For the first edit() of a thread and for one inside an edit() of another buffer. Null: there is no memory.
XBUFFER_NOINLINE Scope* other_scope() noexcept {
    Scope* const kept = kept_scopes;
    std::size_t used = kept != nullptr ? 0 : KEPT;
    for (const Scope* open = current_scope(); open != nullptr && used == 0; open = open->outer) {
        if (is_within(open, bytes_at(kept), KEPT * sizeof(Scope))) {
            used = static_cast<std::size_t>(open - kept) + 1;
        }
    }
    if (used != KEPT) {
        return kept + used;
    }
    std::byte* const memory = take_message(KEPT * sizeof(Scope));
    if (memory == nullptr) {
        return nullptr;
    }
    Scope* const scopes = object_at<Scope>(memory);
    std::uninitialized_default_construct_n(scopes, KEPT);
    scopes->temporary = kept != nullptr || spare_piece.ended || MAX_SPARE == 0;
    if (!scopes->temporary) {
        static thread_local ScopeKeeper keeper;
        static_cast<void>(&keeper);
        kept_scopes = scopes;
    }
    return scopes;
}

// Null: there is no memory, or this is inside another edit() of the buffer or in its transaction.
template <const Table& TABLE>
XBUFFER_NOINLINE Scope* open_slowly(Buffer& buffer) noexcept {
    if ((buffer.data == nullptr && !take_first_block(buffer, TABLE, first_room(TABLE))) || is_busy(buffer)) {
        return nullptr;
    }
    Scope* const scope = other_scope();
    if (scope != nullptr) {
        buffer.change = next_change();
        open_scope(*scope, buffer);
        scope->free_changes += scope->temporary;   // then finish_scope() runs, which gives it back
    }
    return scope;
}
// Most often this is the only edit() of the thread. The compiler sees no call here: so it saves no registers.
template <const Table& TABLE>
XBUFFER_INLINE Scope* open_edit(Buffer& buffer) {
    Scope* const scope = kept_scopes;
    if (XBUFFER_DEBUG != 0 || scope == nullptr || current_scope() != nullptr || !has_numbers() || buffer.data == nullptr ||
        buffer.pieces != nullptr) [[unlikely]] {
        return open_slowly<TABLE>(buffer);
    }
    buffer.change = ++last_change;
    open_scope(*scope, buffer);
    return scope;
}

// One edit(): opened before the program's function runs and closed after it, also when the function throws. Inside another
// edit() of the same buffer it does nothing: it has no scope.
struct Edit {
    XBUFFER_INLINE explicit Edit(Scope* opened) noexcept : scope(opened) {}
    Edit(const Edit&) = delete;
    Edit& operator=(const Edit&) = delete;
    XBUFFER_INLINE ~Edit() { static_cast<void>(close()); }
    XBUFFER_INLINE XErrc close() noexcept {
        Scope* const open = std::exchange(scope, nullptr);
        return open != nullptr ? close_scope(*open) : XErrc::ok;
    }

    Scope* scope;
};

struct Inside {
    template <class Whole>
    static auto& of(Whole& whole) noexcept { return whole.mBuffer; }
};
template <class T>
Buffer& buffer_of(XBuffer<T>& buffer) noexcept { return Inside::of(buffer); }
template <class T>
const Buffer& buffer_of(const XBuffer<T>& buffer) noexcept { return Inside::of(buffer); }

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
        image::Scope* const opened = image::open_edit<TABLE>(mBuffer);
        if (opened == nullptr && (mBuffer.held || !image::is_open(mBuffer))) [[unlikely]] {
            return mBuffer.held ? XErrc::busy : XErrc::no_memory;   // a transaction cannot have edit() in it
        }
        image::Edit scope(opened);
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
        using Noted = std::conditional_t<XBUFFER_DEBUG != 0, const image::Reading, const image::Buffer&>;
        [[maybe_unused]] Noted reading(mBuffer);
        return std::forward<F>(f)(root());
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
    friend struct image::Inside;

    static constexpr const image::Table& TABLE = image::MessageLayout<T>::TABLE;

    // A call, or GCC chooses one of two addresses without a branch, and each read() has to wait for both.
    XBUFFER_COLD static const T& empty_root() noexcept { return image::MessageLayout<T>::EMPTY.root; }
    XBUFFER_INLINE const T& root() const noexcept {
        if (mBuffer.data == nullptr) [[unlikely]] {
            return empty_root();
        }
        return *image::object_at<T>(static_cast<const std::byte*>(mBuffer.data) + sizeof(image::Header));
    }

    image::Buffer mBuffer;
};

}  // namespace xbuffer
