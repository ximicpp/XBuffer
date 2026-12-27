// XBuffer: one message that lies in memory the way it is sent. edit() changes it, read() reads it, borrow() and pack()
// send it. docs/rewrite/API.md has the table of what every call does in every state of a buffer.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/type.hpp>

#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace xbuffer {

namespace image {

struct Table;  // the layout of a record as the library walks it, made from its description
struct Block;  // memory taken by a scope when the message itself was full

template <class T>
const Table& table_of() noexcept;

// XBuffer<T> without its type. All code that does not need the type works on this. The members belong to the core;
// extensions go through xbuffer/image.hpp.
struct Buffer {
    Buffer(const Table& table, std::size_t limit) noexcept;  // allocates nothing
    Buffer(Buffer&& other) noexcept;                         // an open edit() goes along
    Buffer& operator=(Buffer&& other) noexcept;
    ~Buffer();

    const Table* table;
    std::byte* data = nullptr;           // the message, with COPY_SLACK bytes behind it
    void (*release)(void*) = nullptr;    // of the library that allocated `data`
    Block* pieces = nullptr;             // not null: the content is in pieces, because there was no memory to join them
    std::uint64_t change = 0;            // the same number: the same bytes. Unique in the process
    std::uint32_t room = 0;
    std::uint32_t zeroed = 0;            // bytes behind this have not been used since they were allocated
    std::uint32_t limit = MAX_USED;
    bool grown = false;                  // it has been given a larger block before
    bool reserved = false;               // reserve() decided its size
};

// The state of one edit() or transact(), on the stack of its caller.
struct Scope {
    Scope() noexcept {}

    alignas(8) std::byte state[1024];
};

// One edit(): opened before the program's function runs and closed after it, also when the function throws.
class Edit {
public:
    explicit Edit(Buffer& buffer) noexcept;
    Edit(const Edit&) = delete;
    Edit& operator=(const Edit&) = delete;
    ~Edit();

    void* root() const noexcept;  // null: not opened, and close() says why
    XStatus close() noexcept;

private:
    Scope mScope;
    void* mRoot;
    XStatus mStatus;
};

}  // namespace image

template <class T>
class XBuffer {
public:
    // Allocates nothing: the first edit() does. The limit is compared with the size of the message after every edit(); one
    // above 2 GiB - 8 counts as 2 GiB - 8. It moves along with the content.
    XBuffer() noexcept : XBuffer(image::MAX_USED) {}
    explicit XBuffer(std::size_t limit) noexcept : mBuffer(image::table_of<T>(), limit) {}
    XBuffer(XBuffer&& other) noexcept = default;
    XBuffer& operator=(XBuffer&& other) noexcept = default;

    // Calls f(T&). References into the content are valid until edit() returns, except those into a container that grew.
    template <class F>
    XStatus edit(F&& f) {
        static_assert(std::is_void_v<std::invoke_result_t<F, T&>>,
                      "edit(): the function returns nothing; to give up a change use transact()");
        image::Edit scope(mBuffer);
        if (void* const root = scope.root()) {
            std::forward<F>(f)(*static_cast<T*>(root));
        }
        return scope.close();
    }

    // Calls f(const T&) and returns its result. Never changes the buffer: any number of threads may read.
    template <class F>
    std::invoke_result_t<F, const T&> read(F&& f) const {
        using R = std::invoke_result_t<F, const T&>;
        static_assert(!std::is_reference_v<R> && !std::is_pointer_v<R> && !std::ranges::borrowed_range<R>,
                      "read(): the result would point into the buffer; return a value");
        return std::forward<F>(f)(root());
    }

    // The image, without a copy: for the same machine, and for a peer that goes on changing the message. Only trusted peers
    // read this form. Valid until the next change. It may have to join the content first, so it is not for a const buffer:
    // one thread borrows and hands the XWire to the others.
    XWire borrow() noexcept;
    XWire borrow() const = delete;

    // The compact form: the smallest, and the same bytes for the same content. For players, for storage and for most other
    // machines. Never changes the buffer. The earlier content of `out` is replaced.
    XStatus pack(std::string& out) const;
    XStatus pack(std::vector<std::byte>& out) const;
    // Returns the part of `out` that was written. pack_room() bytes are enough in every state; with less the result can be
    // no_space, and size() is what to provide.
    XWire pack_into(std::span<std::byte> out) const noexcept;
    std::size_t pack_room() const noexcept;

    XStatus copy_from(const XBuffer& other) noexcept;  // the limit stays
    XStatus clear() noexcept;                          // the content is T{}; the memory stays
    XStatus reserve(std::size_t bytes) noexcept;       // room for a message of this size

    std::size_t limit() const noexcept;
    void set_limit(std::size_t limit) noexcept;  // counts from the end of the next edit() on
    std::size_t size_bytes() const noexcept;     // of the image
    std::size_t memory_bytes() const noexcept;   // taken from the heap

private:
    const T& root() const noexcept;

    image::Buffer mBuffer;
};

// The program's last word when a container grows inside an edit() or transact() and there is no memory: true to try again,
// for example after freeing something. It must not touch a buffer inside its own edit(). Without a handler the program ends
// with a message. Returns the handler before, or null.
using XMemoryHandler = bool (*)(std::size_t bytes);
XMemoryHandler set_memory_handler(XMemoryHandler handler) noexcept;

}  // namespace xbuffer
