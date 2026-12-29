// Changes of the content without its C++ type: what the containers do when they have no room, when elements go, and everything
// else that is not done in a few instructions. There is one copy of this code for all types, along their tables, and C# and
// Python call the same functions.
//
// Rules for all of them:
// - `handle` belongs to a message of this space, or to a record that was taken out of it.
// - What an argument leads to can be a part of what changes: it is read before that is given back or written over.
// - They tell the watchers, see space.hpp.
// - Without memory they ask the program's handler, and end the program if that has none either. Before that nothing has changed.
//   Those that return a bool return false instead.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/type.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace xbuffer::image {

// ---------------------------------------------------------------- lists

// The slow way of a push: a new element behind the last one, with room for more. `from` leads to its bytes, or is null for T{}.
// It finishes the push. If it came back into the fast way, a loop could not keep the size and the address in registers.
std::byte* push_slowly(Space& space, Handle& list, const Contents& contents, const void* from);
// `count` new elements in front of this index, with the bytes at `from`, or T{} for null. Returns the first one.
std::byte* insert(Space& space, Handle& list, const Contents& contents, std::uint32_t index, std::uint32_t count, const void* from);
void erase(Space& space, Handle& list, const Contents& contents, std::uint32_t index, std::uint32_t count) noexcept;
// The same, but what is below the elements stays: the caller has taken them out.
void take_out(Space& space, Handle& list, const Contents& contents, std::uint32_t index, std::uint32_t count) noexcept;
void resize(Space& space, Handle& list, const Contents& contents, std::uint64_t count);
// Of a list, a map or a text: room for `count` in total.
void reserve(Space& space, Handle& container, const Contents& contents, std::uint64_t count);
bool try_reserve(Space& space, Handle& container, const Contents& contents, std::uint64_t count) noexcept;
std::uint32_t capacity_of(const Space& space, const Handle& container) noexcept;

// Of any container. clear() keeps a block with room, release() gives everything back.
void clear(Space& space, Handle& container, const Contents& contents) noexcept;
void release(Space& space, Handle& container, const Contents& contents) noexcept;
// What is below `count` values of this type. The values themselves do not change, and their handles lead to nothing.
void release_below(Space& space, const std::byte* values, std::size_t count, const Table& table) noexcept;

// ---------------------------------------------------------------- texts

void set_text(Space& space, Handle& handle, std::string_view text);
void append_text(Space& space, Handle& handle, std::string_view text);

// ---------------------------------------------------------------- maps

// A key as a program gives it: the bytes of a number or a record, or a text.
struct NewKey {
    const std::byte* bytes;
    std::uint32_t size;
};
// A new entry; `index` is the place of its key among the others. Returns its value, which is V{}.
std::byte* insert_entry(Space& space, Handle& map, const Contents& contents, std::uint32_t index, NewKey key);
void erase_entry(Space& space, Handle& map, const Contents& contents, std::uint32_t index) noexcept;
// The value of the key at this index.
std::byte* value_at(const Windows& windows, const Handle& map, const Contents& contents, std::uint32_t index) noexcept;

// ---------------------------------------------------------------- values

// XOptional: `value` is the table of what it holds. emplace() returns the value, which is T{}.
std::byte* emplace(Space& space, std::byte* optional, const Table& value) noexcept;
void reset(Space& space, std::byte* optional, const Table& value) noexcept;

// XSpace::copy() for a value of this type. `source` can be the windows of `space`.
void copy(Space& space, std::byte* to, const Windows& source, const std::byte* from, const Table& table);

}  // namespace xbuffer::image
