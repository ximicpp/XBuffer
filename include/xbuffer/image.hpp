// What the core offers to extensions: buffers, scopes and content without their C++ type. No application includes this.
// docs/rewrite/API.md, "Hooks", says which extension uses what. The description of types is in type.hpp, the structs of the
// message in format.hpp.
#pragma once

#include <xbuffer/xbuffer.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace xbuffer::image {

// ---------------------------------------------------------------- types known only at run time

// The table of a description made at run time, or null without memory. The description has to outlive the table.
const Table* make_table(const Message& message) noexcept;
const Table* make_table(const Type& record) noexcept;
void drop_table(const Table* table) noexcept;
// The elements of the container at this offset of a record: of a map its entries, a record {first, second}.
const Table& element_table(const Table& record, std::uint32_t offset) noexcept;

// ---------------------------------------------------------------- a buffer

template <class T>
Buffer& buffer_of(XBuffer<T>& buffer) noexcept;
template <class T>
const Buffer& buffer_of(const XBuffer<T>& buffer) noexcept;

XBUFFER_INLINE const Message& message_of(const Buffer& buffer) noexcept { return *buffer.table->message; }
XBUFFER_INLINE std::uint64_t fingerprint_of(const Buffer& buffer) noexcept { return buffer.table->fingerprint; }
// The same number: the same bytes of the image. 0 only for the content T{} of a buffer that nobody has changed.
XBUFFER_INLINE std::uint64_t change_of(const Buffer& buffer) noexcept { return buffer.change; }
// The image; of an empty buffer that of T{}, in memory that is not the buffer's. If the content is in pieces there is
// none, and the bytes are empty: lay_out() joins them, as borrow() does.
XBUFFER_INLINE XBytes bytes_of(const Buffer& buffer) noexcept {
    if (buffer.data == nullptr) {
        return {bytes_at(buffer.table->empty), root_end(*buffer.table)};
    }
    return buffer.pieces == nullptr ? XBytes(buffer.data, buffer.used) : XBytes();
}
XErrc lay_out(Buffer& buffer) noexcept;
// The whole message for writing, with a new size and a new number: in other memory if it does not fit, and with zeros in
// what is new. The caller writes the header too, and calls image_written() after that.
XBUFFER_NOINLINE XErrc open_image(Buffer& buffer, std::size_t used, std::size_t limit, std::byte*& data) noexcept {
    if (is_busy(buffer)) {
        return XErrc::busy;
    }
    if (used > std::min<std::size_t>(limit, MAX_USED)) {
        return XErrc::over_limit;
    }
    const XBytes before = bytes_of(buffer);
    const std::uint32_t kept = static_cast<std::uint32_t>(std::min(before.size(), used));
    if (used > buffer.room) {
        const std::uint32_t room = room_after_growth(static_cast<std::uint32_t>(used), buffer.grown);
        std::byte* const larger = take_message(room);
        if (larger == nullptr) {
            return XErrc::no_memory;
        }
        if (kept != 0) {
            std::memcpy(larger, before.data(), kept);
        }
        replace_memory(buffer, larger, room, kept);
        buffer.grown = true;
    } else if (buffer.pieces != nullptr) {
        forget_pieces(buffer);
    }
    std::memset(buffer.data + kept, 0, std::max<std::size_t>(used, buffer.clean ? buffer.used : 0) - kept);
    buffer.used = static_cast<std::uint32_t>(used);
    buffer.zeroed = std::max(buffer.zeroed, buffer.used);
    buffer.change = next_change();
    data = buffer.data;
    return XErrc::ok;
}
// `clean`: the flag CLEAN in the header, if the type is marked.
XBUFFER_INLINE void image_written(Buffer& buffer, bool clean) noexcept {
    buffer.free = free_blocks_of(buffer.header());
    buffer.unclean = buffer.clean && !clean;
}
// The same for a message that keeps its size and its flags, and that nobody has changed since image_written(). Cannot fail.
XBUFFER_INLINE std::byte* open_same_image(Buffer& buffer) noexcept {
    buffer.change = next_change();
    return buffer.data;
}

XErrc clear(Buffer& buffer) noexcept;
XErrc reserve(Buffer& buffer, std::size_t bytes) noexcept;
XErrc copy(Buffer& target, const Buffer& source) noexcept;
XErrc load(Buffer& target, XBytes message, XLink link, std::size_t limit) noexcept;
XErrc prepare(Incoming& incoming, Buffer& reuse, std::size_t bytes, XLink link, std::size_t limit) noexcept;
XErrc commit(Incoming& incoming, Buffer& target, std::size_t actual) noexcept;
XWire pack_into(const Buffer& buffer, std::byte* out, std::size_t bytes) noexcept;
// What pack() would write now. Exact, and it works inside a scope: a transaction compares it with the limit.
std::size_t compact_size(const Buffer& buffer) noexcept;

// ---------------------------------------------------------------- a scope without a C++ function around it

XBUFFER_INLINE Buffer& buffer_of(const Scope& scope) noexcept { return *scope.buffer; }   // also after it was moved
XBUFFER_INLINE void* root_of(const Scope& scope) noexcept { return scope.buffer->data + sizeof(Header); }

enum class Place : std::uint8_t {
    old,        // in the message since before the scope
    added,      // in memory that the scope handed out
    elsewhere,  // not in this buffer
};
XBUFFER_NOINLINE Place place_of(const Scope& scope, const void* data, std::size_t size) noexcept {
    const Buffer& buffer = *scope.buffer;
    const auto lies_in = [&](const std::byte* start, std::size_t bytes) {
        return address_of(data) - address_of(start) <= bytes && size <= bytes - (address_of(data) - address_of(start));
    };
    if (lies_in(buffer.data, scope.used)) {
        return Place::old;
    }
    if (is_within(data, buffer.data, scope.used)) {
        return Place::elsewhere;   // it begins there, but it does not end there
    }
    if (lies_in(buffer.data, buffer.room)) {
        return Place::added;
    }
    for (Piece* piece = buffer.pieces; piece != nullptr; piece = piece->before) {
        if (lies_in(piece->memory(), piece->bytes)) {
            return Place::added;
        }
    }
    return Place::elsewhere;
}

// busy inside another scope of the same buffer. With `held` the scope can be put back: the core writes no byte that was there
// before, except in containers that the caller changes, with the Room in front of their elements.
XBUFFER_NOINLINE XErrc begin(Scope& scope, Buffer& buffer, Held* held = nullptr) noexcept {
    if (is_busy(buffer)) {
        return XErrc::busy;
    }
    if (buffer.data == nullptr) {
        if (!take_first_block(buffer, *buffer.table, first_room(*buffer.table))) {
            return XErrc::no_memory;
        }
    } else if (held != nullptr && buffer.pieces != nullptr) {
        if (const XErrc error = lay_out(buffer); error != XErrc::ok) {
            return error;
        }
    }
    open_scope(scope, buffer);
    if (held != nullptr) {
        held->free = buffer.free;
        held->change = buffer.change;
        buffer.free.first = 0;
        buffer.free.sizes = 0;
        scope.known = ~std::uint64_t{0};
        scope.held = held;
        buffer.set_held(true);
    }
    buffer.change = next_change();
    return XErrc::ok;
}

// What end() did to the image on its own. For XDeltaSender, which otherwise compares only what the program named.
struct EndReport {
    bool laid_out = false;  // the whole content was laid out again: any byte may differ, and what wrote() got means nothing
    // Called for each range of bytes from before the scope that end() wrote: the zeros in what a marked type gave up, and the
    // chains of free blocks. Not for the header and not for what lies behind the old end.
    void (*wrote)(void* context, std::uint32_t offset, std::uint32_t size) noexcept = nullptr;
    void* context = nullptr;
};

// What the scope has given up can be used again from now on, and so can what was free before it.
XBUFFER_NOINLINE void release_held(Scope& scope, EndReport& report) noexcept {
    Buffer& buffer = *scope.buffer;
    Held& held = *scope.held;
    const auto wrote = [&](std::uint64_t offset, std::uint32_t size) {
        if (report.wrote != nullptr) {
            report.wrote(report.context, static_cast<std::uint32_t>(offset), size);
        }
    };
    // One that is not noted for want of memory is lost until the content is laid out again. It is 0 already.
    take_all_free(scope, true, [&](std::byte* block, std::uint32_t bytes) { static_cast<void>(note(held, block, bytes)); });
    buffer.free.first = held.free.first;
    buffer.free.sizes = held.free.sizes;
    scope.known = 0;
    buffer.set_held(false);
    std::uint32_t largest = 0;
    for (const Extent* block = held.blocks; block != held.blocks + held.count; ++block) {
        largest = std::max(largest, block->bytes <= MAX_CHAINED ? block->bytes / BLOCK_ALIGN : 0);
    }
    // The first blocks of the chains up to this size get another link.
    for (std::uint64_t next = buffer.free.first; next != 0 && next * BLOCK_ALIGN + BLOCK_ALIGN <= scope.used;) {
        const std::uint64_t link = load<std::uint64_t>(buffer.data + next * BLOCK_ALIGN);
        if (chain_of(link) >= largest) {
            break;
        }
        wrote(next * BLOCK_ALIGN, BLOCK_ALIGN);
        next = next_chain(link);
    }
    for (const Extent* block = held.blocks; block != held.blocks + held.count; ++block) {
        const std::uint64_t offset = address_of(block->start) - address_of(buffer.data);
        const bool old = offset < scope.used;
        const bool chained = block->bytes <= MAX_CHAINED;
        if (old && buffer.clean) {
            std::memset(block->start, 0, block->bytes);
        }
        if (old && (buffer.clean || chained)) {
            wrote(offset, buffer.clean ? block->bytes : BLOCK_ALIGN);
        }
        if (chained) {
            add_free(scope, block->start, block->bytes);
        }
    }
    write_state(scope);
}

// Joins the content, tidies up, compares with the limit; over_limit changes nothing about that. Only a scope that can be put
// back returns no_memory, and then it is still open and all old bytes are in place: the caller puts back what it has written
// and calls give_up().
XBUFFER_NOINLINE XErrc end(Scope& scope, EndReport* reported = nullptr) noexcept {
    Buffer& buffer = *scope.buffer;
    if (!buffer.held) {
        return close_scope(scope);
    }
    use_poisoned_again(scope);
    EndReport nobody;
    EndReport& report = reported != nullptr ? *reported : nobody;
    if (buffer.pieces != nullptr || (scope.held->lost && buffer.clean)) {
        // To another block, so that the old one stays as it is until nothing can fail.
        if (!move_content(buffer, Form::growing)) {
            return XErrc::no_memory;
        }
        buffer.set_held(false);
        report.laid_out = true;
    } else {
        release_held(scope, report);
        if (is_mostly_free(buffer.used, buffer.free.bytes)) {
            report.laid_out = tidy(buffer, Form::growing, false);
        }
    }
    current_scope() = scope.outer;
    const std::uint32_t used = buffer.used;
    const XErrc result = compare_with_limit(buffer);
    report.laid_out |= buffer.used != used;
    leave_memory(buffer);
    return result;
}

// Drops everything that is new. The caller has put back the old bytes that it changed.
XBUFFER_NOINLINE void give_up(Scope& scope) noexcept {
    Buffer& buffer = *scope.buffer;
    use_poisoned_again(scope);
    if (buffer.pieces != nullptr) {
        forget_pieces(buffer);
    }
    if (buffer.clean) {
        std::memset(buffer.data + scope.used, 0, buffer.used - scope.used);
    }
    buffer.used = scope.used;
    buffer.free = scope.held->free;
    buffer.change = scope.held->change;
    buffer.set_held(false);
    current_scope() = scope.outer;
    leave_memory(buffer);
}

// ---------------------------------------------------------------- content, inside an open scope

// `head` is the head of a container and `element` the table of its elements; for a map these are the entries, and the caller
// keeps them in order.
// The first of the new elements, which are all zeros: a caller with a C++ type writes its default values.
std::byte* insert(Head& head, const Table& element, std::uint32_t at, std::uint32_t count);
void erase(Head& head, const Table& element, std::uint32_t at, std::uint32_t count) noexcept;
void reserve(Head& head, const Table& element, std::size_t count);
// `at` is where the key is, or where it belongs.
bool find_key(const Head& head, const Table& entry, const void* key, std::uint32_t& at) noexcept;
void set_string(Head& head, std::string_view text);
std::string_view string_at(const Head& head) noexcept;
const std::byte* elements_at(const Head& head) noexcept;
void assign(void* to, const void* from, const Table& record);
void clear(void* value, const Table& record) noexcept;  // all zeros

// ---------------------------------------------------------------- checks

XErrc inspect(XBytes message, const Table& table, XLink link, std::size_t limit) noexcept;
// One record without containers: bool and optional are 0 or 1, a missing value and the padding are 0.
bool inspect_value(const void* value, const Table& record) noexcept;

}  // namespace xbuffer::image
