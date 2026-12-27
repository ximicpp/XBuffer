// What the core offers to extensions: buffers, scopes and content without their C++ type. No application includes this.
// docs/rewrite/API.md, "Hooks", says which extension uses what. The description of types is in type.hpp, the structs of the
// message in format.hpp.
#pragma once

#include <xbuffer/xbuffer.hpp>

#include <cstddef>
#include <cstdint>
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

const Message& message_of(const Buffer& buffer) noexcept;     // its name, its record, its mark
std::uint64_t fingerprint_of(const Buffer& buffer) noexcept;  // computed once for each type
// The same number: the same bytes of the image. 0 only for an empty buffer.
std::uint64_t change_of(const Buffer& buffer) noexcept;
// The image; of an empty buffer that of T{}, in memory that is not the buffer's. If the content is in pieces there is
// none, and the bytes are empty: lay_out() joins them, as borrow() does.
XBytes bytes_of(const Buffer& buffer) noexcept;
XErrc lay_out(Buffer& buffer) noexcept;
// The whole message for writing, with a new size and a new number: in other memory if it does not fit, and with zeros in
// what is new.
XErrc open_image(Buffer& buffer, std::size_t used, std::size_t limit, std::byte*& data) noexcept;

XErrc clear(Buffer& buffer) noexcept;
XErrc reserve(Buffer& buffer, std::size_t bytes) noexcept;
XErrc copy(Buffer& target, const Buffer& source) noexcept;
XErrc load(Buffer& target, XBytes message, XLink link, std::size_t limit) noexcept;
XErrc prepare(Incoming& incoming, Buffer& reuse, std::size_t bytes, XLink link, std::size_t limit) noexcept;
XErrc commit(Incoming& incoming, Buffer& target, std::size_t actual) noexcept;
XWire pack(const Buffer& buffer, std::span<std::byte> out) noexcept;
std::size_t pack_room(const Buffer& buffer) noexcept;
// What pack() would write now. Exact, and it works inside a scope: a transaction compares it with the limit.
std::size_t compact_size(const Buffer& buffer) noexcept;

// ---------------------------------------------------------------- a scope without a C++ function around it

// busy inside another scope of the same buffer. With `hold` the core writes no byte that was there before: nothing old is
// used again or extended, and what a marked type gives up is zeroed by end().
XErrc begin(Scope& scope, Buffer& buffer, bool hold) noexcept;
// What end() did to the image on its own. For XDeltaSender, which otherwise compares only what the program named.
struct EndReport {
    bool laid_out = false;  // the whole content was laid out again: any byte may differ, and what wrote() got means nothing
    // Called for each range of bytes from before the scope that end() wrote: the zeros in what a marked type gave up, and the
    // chains of free blocks. Not for the header and not for what lies behind the old end.
    void (*wrote)(void* context, std::uint32_t offset, std::uint32_t size) noexcept = nullptr;
    void* context = nullptr;
};
// Joins the content, tidies up, compares with the limit. With `hold`, no_memory leaves the scope open and all old bytes in
// place: put back what was written and call give_up().
XStatus end(Scope& scope, EndReport* report = nullptr) noexcept;
// With `hold` only: drops everything new. The caller has put back the old bytes it changed.
void give_up(Scope& scope) noexcept;

// The buffer the scope belongs to, also after it was moved.
Buffer& buffer_of(const Scope& scope) noexcept;
void* root_of(const Scope& scope) noexcept;
enum class Place : std::uint8_t {
    old,        // in the message since before the scope
    added,      // in memory that the scope handed out
    elsewhere,  // not in this buffer
};
Place place_of(const Scope& scope, const void* data, std::size_t size) noexcept;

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
