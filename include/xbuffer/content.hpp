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

#include <xbuffer/blocks.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/type.hpp>
#include <xbuffer/walk.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>

namespace xbuffer::image {

// ---------------------------------------------------------------- lists

// The slow way of a push: a new element behind the last one, with room for more. `from` leads to its bytes, or is null for T{}.
// It finishes the push. If it came back into the fast way, a loop could not keep the size and the address in registers.
std::byte* push_slowly(Space& space, Handle& list, const Contents& contents, const void* from);
// `count` new elements in front of this index, with the bytes at `from`, or T{} for null. Returns the first one.
std::byte* insert(Space& space, Handle& list, const Contents& contents, std::uint32_t index, std::uint32_t count, const void* from);
void insert_text(Space& space, Handle& list, std::uint32_t index, std::string_view text);   // into a list of texts
// A record that was taken out of the message `from`, which had this stamp then. It has no blocks afterwards.
std::byte* insert_taken(Space& space, Handle& list, const Contents& contents, std::uint32_t index, Space& from, Stamp stamp,
                        std::byte* record);
void erase(Space& space, Handle& list, const Contents& contents, std::uint32_t index, std::uint32_t count) noexcept;
// The same, but what is below the elements stays: the caller has taken them out.
void take_out(Space& space, Handle& list, const Contents& contents, std::uint32_t index, std::uint32_t count) noexcept;
void resize(Space& space, Handle& list, const Contents& contents, std::uint64_t count);
// The list has these elements and no others. They can be some of its own.
void assign(Space& space, Handle& list, const Contents& contents, const void* from, std::uint64_t count);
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
// A new entry; `index` is the place of its key among the others. Returns the place of its value, which the caller writes.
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

// ---------------------------------------------------------------- sizes and places

XBUFFER_INLINE std::uint32_t checked_count(std::uint64_t count) {
    if (count > MAX_USED) [[unlikely]] {
        fail_too_large();
    }
    return static_cast<std::uint32_t>(count);
}

// A block that a container has outgrown. It goes back at the end of a function, because what an argument leads to can lie in it.
class Outgrown {
public:
    explicit Outgrown(Space& space) noexcept : mSpace(space) {}
    Outgrown(const Outgrown&) = delete;
    Outgrown& operator=(const Outgrown&) = delete;
    ~Outgrown() {
        if (mBlock.bytes != 0) {
            give(mSpace, mBlock.offset, mBlock.bytes);
        }
    }
    void hold(const Extent& block) noexcept { mBlock = block; }

private:
    Space& mSpace;
    Extent mBlock{0, 0};
};

// T{} at a place that has any bytes.
XBUFFER_INLINE void write_new(std::byte* to, std::uint64_t count, const Table& table) noexcept {
    if (table.start == nullptr) {
        std::memset(to, 0, static_cast<std::size_t>(count * table.size));
        return;
    }
    for (; count != 0; --count, to += table.size) {
        std::memcpy(to, table.start, table.size);
    }
}

XBUFFER_INLINE std::byte* value_at(const Windows& windows, const Handle& map, const Contents& contents, std::uint32_t index) noexcept {
    return parts_of(windows, map, contents.map).value(index, contents.map);
}

XBUFFER_NOINLINE std::uint32_t capacity_of(const Space& space, const Handle& container) noexcept {
    if (container.has_room()) {
        return room_at(content_of(space.windows, container)).capacity;
    }
    return container.in_block() ? std::uint32_t{container.size} : 0;
}

// ---------------------------------------------------------------- giving back

// From the last one to the first: the block that dies last is the first that is used again. So a program that fills a record like
// the one it has erased gets the same block for the same field, and a delta has less to say.
void release_block(Space& space, const Handle& container, const Contents& contents) noexcept;
XBUFFER_NOINLINE void release_below(Space& space, const std::byte* values, std::size_t count, const Table& table) noexcept {
    for (const std::byte* value = values + count * table.size; value != values;) {
        value -= table.size;
        for (std::uint32_t i = table.slot_count; i != 0; --i) {
            const Slot& slot = table.slots[i - 1];
            const Handle& container = *object_at<Handle>(value + slot.offset);
            if (container.in_block()) {
                release_block(space, container, slot.contents);
            }
        }
    }
}
// The blocks belong to somebody else now.
XBUFFER_INLINE void forget_blocks(std::byte* record, const Table& table) noexcept {
    for (std::uint32_t i = 0; i != table.slot_count; ++i) {
        store(record + table.slots[i].offset, Handle{});
    }
}
XBUFFER_INLINE void release_elements(Space& space, const Handle& container, const Contents& contents) noexcept {
    if (contents.plain) {
        return;
    }
    if (contents.kind == Kind::vector) {
        return release_below(space, content_of(space.windows, container), container.size, *contents.element);
    }
    const Parts parts = parts_of(space.windows, container, contents.map);
    if (contents.element->slot_count != 0) {
        release_below(space, parts.keys, container.size, *contents.element);
    }
    if (contents.value->slot_count != 0) {
        for (std::uint32_t i = container.size; i != 0; --i) {
            release_below(space, parts.value(i - 1, contents.map), 1, *contents.value);
        }
    }
}
XBUFFER_NOINLINE void release_slowly(Space& space, const Handle& container, const Contents& contents) noexcept {
    release_elements(space, container, contents);
    const Extent block = extent_of(space.windows, container, contents);
    give(space, block.offset, block.bytes);
}
XBUFFER_NOINLINE void release_block(Space& space, const Handle& container, const Contents& contents) noexcept {
    const std::byte* const content = place_of<true>(space.windows, container.at / BLOCK_ALIGN);
    if (!contents.plain || !container.has_room() || content == nullptr) {
        return release_slowly(space, container, contents);
    }
    const Extent block = extent_with_room(container, contents, content);
    give(space, block.offset, block.bytes);
}
XBUFFER_NOINLINE void release(Space& space, Handle& container, const Contents& contents) noexcept {
    const Handle before = container;
    will_write(space, &container, sizeof(Handle));
    container = Handle{};
    if (before.in_block()) {
        release_block(space, before, contents);
    }
}
XBUFFER_NOINLINE void clear(Space& space, Handle& container, const Contents& contents) noexcept {
    if (!container.has_room()) {
        return release(space, container, contents);
    }
    std::byte* const content = content_of(space.windows, container);
    Room& room = room_at(content);
    if (space.careful != 0) [[unlikely]] {
        const std::size_t bytes = static_cast<std::size_t>(bytes_for(contents, room.capacity, true));
        will_write(space, &container, sizeof(Handle));
        will_write(space, &room, sizeof(Room));
        will_end(space, content, bytes);
        release_elements(space, container, contents);
        if ((space.careful & IS_CLEAN) != 0) {
            will_write(space, content, bytes);
            std::memset(content, 0, bytes);
        }
    } else {
        release_elements(space, container, contents);
    }
    room.free = 0;
    container.size = 0;
}

// ---------------------------------------------------------------- growing

// Room for one more, and for more behind it: twice as much as before. A block without room, as messages from elsewhere have them,
// first becomes a quarter larger: most of them get one or two elements more, and the room travels with the message.
constexpr std::uint32_t MIN_BYTES_FOR_QUARTER = 256;
constexpr std::uint32_t FIRST_ELEMENTS = 4;
XBUFFER_INLINE std::uint64_t capacity_for(const Handle& list, std::uint32_t capacity, std::uint64_t needed, std::uint32_t stride) noexcept {
    const bool quarter = !list.has_room() && std::uint64_t{capacity} * stride >= MIN_BYTES_FOR_QUARTER;
    const std::uint64_t more = std::uint64_t{capacity} + (quarter ? capacity / 4 : capacity);
    return std::max<std::uint64_t>(std::max<std::uint64_t>(more, FIRST_ELEMENTS), needed);
}

// A block for `wanted` elements, or for `needed` ones if that would be too large. Returns its bytes with the Room.
XBUFFER_INLINE std::uint32_t block_for(const Contents& contents, std::uint64_t needed, std::uint64_t& wanted) noexcept {
    std::uint64_t bytes = wanted <= MAX_USED ? bytes_for(contents, wanted, true) + sizeof(Room) : MAX_USED + 1ull;
    if (bytes > MAX_USED) [[unlikely]] {
        wanted = needed;
        bytes = wanted <= MAX_USED ? bytes_for(contents, wanted, true) + sizeof(Room) : MAX_USED + 1ull;
        if (bytes > MAX_USED) {
            fail_too_large();
        }
    }
    return static_cast<std::uint32_t>(bytes);
}

// How many elements there is room for in a block for this many: a text finds more at its end.
XBUFFER_INLINE std::uint32_t capacity_in(std::uint32_t bytes, std::uint32_t stride, std::uint64_t count) noexcept {
    return stride == 1 ? bytes - std::uint32_t{sizeof(Room)} : static_cast<std::uint32_t>(count);
}
XBUFFER_INLINE std::byte* begin_list(Handle& list, NewBlock block, std::uint32_t capacity, std::uint32_t size) noexcept {
    ::new (block.place) Room{capacity, 0};
    list = Handle{block.offset + std::uint32_t{sizeof(Room)}, size};
    return block.place + sizeof(Room);
}
XBUFFER_NOINLINE std::byte* first_block_slowly(Space& space, Handle& list, std::uint32_t stride, std::uint64_t count,
                                               std::uint32_t size) {
    const std::uint64_t bytes = count <= MAX_USED ? round_up(count * stride) + sizeof(Room) : MAX_USED + 1ull;
    if (bytes > MAX_USED) {
        fail_too_large();
    }
    const NewBlock block = take(space, static_cast<std::uint32_t>(bytes));
    will_write(space, &list, sizeof(Handle));
    return begin_list(list, block, capacity_in(static_cast<std::uint32_t>(bytes), stride, count), size);
}
// The first block of a list or a text, with room for `count` elements, of which the caller writes the first `size` ones. Returns
// its content.
XBUFFER_NOINLINE std::byte* first_block(Space& space, Handle& list, std::uint32_t stride, std::uint64_t count, std::uint32_t size) {
    const std::uint64_t bytes = round_up(count * stride) + sizeof(Room);
    if (count <= MAX_SMALL_BLOCK && bytes <= MAX_SMALL_BLOCK) [[likely]] {
        if (const NewBlock block = take_quickly(space, static_cast<std::uint32_t>(bytes)); block.place != nullptr) [[likely]] {
            return begin_list(list, block, capacity_in(static_cast<std::uint32_t>(bytes), stride, count), size);
        }
    }
    return first_block_slowly(space, list, stride, count, size);
}
// A list or a text gets a block with room for `needed` elements, if possible for `wanted` ones, and its elements come along.
// Returns its content. `from` leads to what an argument leads to, or is null.
XBUFFER_NOINLINE std::byte* grow(Space& space, Handle& list, const Contents& contents, std::uint64_t needed, std::uint64_t wanted,
                                 const void* from, Outgrown& old) {
    const std::uint32_t stride = contents.stride;
    const std::uint32_t bytes = block_for(contents, needed, wanted);
    const std::uint32_t capacity = capacity_in(bytes, stride, wanted);
    const bool had = list.in_block();
    if (list.has_room()) {
        const Extent before = extent_of(space.windows, list, contents);
        const bool in_the_way = from != nullptr && space.pieces != nullptr &&   // lengthen_piece() moves it
                                address_of(from) - address_of(space.windows.last) < space.room - space.pieces->from;
        will_write(space, at(space.windows, before.offset), sizeof(Room));
        if (!(in_the_way && bytes >= MIN_BYTES_TO_REMAP) && extend_block(space, before.offset, before.bytes, bytes)) {
            std::byte* const content = content_of(space.windows, list);
            room_at(content).capacity = capacity;
            return content;
        }
    }
    const auto [offset, place] = take(space, bytes);
    std::byte* const content = place + sizeof(Room);
    ::new (content - sizeof(Room)) Room{capacity, 0};
    will_write(space, &list, sizeof(Handle));
    if (had) {
        std::byte* const before = content_of(space.windows, list);
        const std::size_t used = std::size_t{list.size} * stride;
        will_end(space, before, used);
        std::memcpy(content, before, used);
        old.hold(extent_of(space.windows, list, contents));
    } else {
        list.size = 0;
    }
    list.at = offset + std::uint32_t{sizeof(Room)};
    return content;
}

// The same for a map that is the last block and whose entries are in the order of their keys: it grows where it is. Null if it is
// not, or cannot.
XBUFFER_NOINLINE std::byte* grow_last_map(Space& space, Handle& map, const Contents& contents, std::uint32_t wanted, const void* from) noexcept {
    std::byte* content = content_of(space.windows, map);
    const std::uint32_t capacity = room_at(content).capacity;
    const std::uint64_t had = contents.map.bytes(capacity, true) + sizeof(Room);
    const std::uint64_t bytes = contents.map.bytes(wanted, true) + sizeof(Room);
    if (room_at(content).free != 0 || address_of(from) - address_of(content) < had || bytes > MAX_USED ||
        !extend_block(space, map.content() - std::uint32_t{sizeof(Room)}, static_cast<std::uint32_t>(had), static_cast<std::uint32_t>(bytes))) {
        return nullptr;
    }
    content = content_of(space.windows, map);
    room_at(content).capacity = wanted;
    std::memmove(content + contents.map.values(wanted, true), content + contents.map.values(capacity, true),
                 std::size_t{map.size} * contents.map.value);
    return content;
}
// A map gets a block with more room, and its entries are in the order of their keys then. `from` as above.
XBUFFER_NOINLINE std::byte* grow_map(Space& space, Handle& map, const Contents& contents, std::uint64_t needed, std::uint64_t wanted,
                                     const void* from, Outgrown& old) {
    const MapShape& shape = contents.map;
    const std::uint32_t bytes = block_for(contents, needed, wanted);
    if (map.has_room() && space.careful == 0) {
        std::byte* const content = grow_last_map(space, map, contents, static_cast<std::uint32_t>(wanted), from);
        if (content != nullptr) {
            return content;
        }
    }
    const auto [offset, place] = take(space, bytes);
    std::byte* const content = place + sizeof(Room);
    ::new (content - sizeof(Room)) Room{static_cast<std::uint32_t>(wanted), 0};
    will_write(space, &map, sizeof(Handle));
    if (map.in_block()) {
        const std::size_t size = map.size;
        const Parts before = parts_of(space.windows, map, shape);
        const Extent block = extent_of(space.windows, map, contents);
        will_end(space, at(space.windows, block.offset), block.bytes);
        std::memcpy(content, before.keys, size * shape.key);
        std::byte* to = content + shape.values(wanted, true);
        if (before.places == nullptr) {
            std::memcpy(to, before.values, size * shape.value);
        } else {
            for (std::uint32_t i = 0; i != size; ++i, to += shape.value) {
                std::memcpy(to, before.value(i, shape), shape.value);
            }
        }
        old.hold(block);
    }
    map.at = offset + std::uint32_t{sizeof(Room)};
    return content;
}

XBUFFER_NOINLINE void reserve(Space& space, Handle& container, const Contents& contents, std::uint64_t count) {
    if (count <= capacity_of(space, container)) {
        return;
    }
    Outgrown old(space);
    if (contents.kind == Kind::map) {
        static_cast<void>(grow_map(space, container, contents, count, count, nullptr, old));
    } else {
        static_cast<void>(grow(space, container, contents, count, count, nullptr, old));
    }
}
XBUFFER_NOINLINE bool try_reserve(Space& space, Handle& container, const Contents& contents, std::uint64_t count) noexcept {
    if (count <= capacity_of(space, container)) {
        return true;
    }
    const std::uint64_t bytes = count <= MAX_USED ? bytes_for(contents, count, true) + sizeof(Room) : MAX_USED + 1ull;
    if (bytes > MAX_USED || !make_room(space, bytes, Need::wish)) {
        return false;
    }
    reserve(space, container, contents, count);
    return true;
}

// 8 bytes or more. Up to 32 of them are two moves, which overlap, without a call.
XBUFFER_INLINE void copy_text(std::byte* to, const char* text, std::uint32_t size) noexcept {
    const std::byte* const from = reinterpret_cast<const std::byte*>(text);
    struct Half {
        std::uint64_t a, b;
    };
    if (size <= 16) {
        const std::uint64_t last = load<std::uint64_t>(from + size - 8);
        store(to, load<std::uint64_t>(from));
        store(to + size - 8, last);
    } else if (size <= 32) {
        const Half last = load<Half>(from + size - 16);
        store(to, load<Half>(from));
        store(to + size - 16, last);
    } else {
        std::memcpy(to, from, size);
    }
}
// Another text, in a block without room.
XBUFFER_INLINE Handle make_text(Space& space, std::string_view text) {
    if (text.size() <= LENGTH_IN_PLACE) {
        return text_in_place(text.data(), static_cast<std::uint32_t>(text.size()));
    }
    if (text.size() > MAX_USED) [[unlikely]] {
        fail_too_large();
    }
    const std::uint32_t size = static_cast<std::uint32_t>(text.size());
    const std::uint32_t bytes = static_cast<std::uint32_t>(round_up(size));
    const auto [offset, block] = take(space, bytes, Fill::all);
    store(block + bytes - 8, std::uint64_t{0});
    copy_text(block, text.data(), size);
    return {offset + EXACT, size};
}

// ---------------------------------------------------------------- lists

// Room for `count` more elements. Returns the content.
XBUFFER_NOINLINE std::byte* room_for_more(Space& space, Handle& list, const Contents& contents, std::uint32_t count, const void* from,
                                          Outgrown& old) {
    std::byte* const content = content_of(space.windows, list);
    const std::uint32_t size = list.size;
    const std::uint32_t capacity = list.has_room() ? std::uint32_t{room_at(content).capacity} : size;
    const std::uint64_t needed = std::uint64_t{size} + count;
    if (list.has_room() && needed <= capacity) {
        return content;
    }
    return grow(space, list, contents, needed, count == 1 || size != 0 ? capacity_for(list, capacity, needed, contents.stride) : needed,
                from, old);
}
// The elements from `index` on make place for `count` others, which count from now on. There is room for them. A watcher can throw,
// and then nothing has changed.
XBUFFER_INLINE std::byte* make_place(Space& space, Handle& list, const Contents& contents, std::byte* content, std::uint32_t index,
                                     std::uint32_t count) {
    const std::uint32_t size = list.size;
    const std::size_t stride = contents.stride;
    std::byte* const place = content + index * stride;
    const std::size_t moved = (size - index) * stride;
    if (space.watchers != nullptr) [[unlikely]] {
        tell_writes(space, &list, sizeof(Handle));
        tell_writes(space, place, count * stride + moved);
        tell_ends(space, place, moved);
    }
    if (moved != 0) {
        std::memmove(place + count * stride, place, moved);
    }
    list.size = size + count;
    return place;
}
XBUFFER_NOINLINE std::byte* insert_anyhow(Space& space, Handle& list, const Contents& contents, std::uint32_t index,
                                          std::uint32_t count, const void* from) {
    const std::size_t stride = contents.stride;
    if (count == 0) {
        return content_of(space.windows, list) + index * stride;
    }
    const std::size_t before = list.size * stride;
    Outgrown old(space);
    std::byte* const content = room_for_more(space, list, contents, count, from, old);
    std::byte* const place = make_place(space, list, contents, content, index, count);
    const std::size_t bytes = count * stride;
    const std::byte* const source = static_cast<const std::byte*>(from);
    if (source == nullptr) {
        write_new(place, count, *contents.element);
    } else if (address_of(source) - address_of(content) >= before) {
        std::memcpy(place, source, bytes);
    } else {   // elements of this list: those behind the gap have moved
        const std::size_t in_front = source < place ? std::min(bytes, static_cast<std::size_t>(place - source)) : 0;
        std::memcpy(place, source, in_front);
        std::memmove(place + in_front, source + in_front + bytes, bytes - in_front);
    }
    return place;
}
XBUFFER_NOINLINE std::byte* insert_between(std::byte* place, std::size_t behind, const void* from, std::size_t bytes) noexcept {
    std::memmove(place + bytes, place, behind);
    if (bytes == 4) {
        std::memcpy(place, from, 4);
        return place;
    }
    return static_cast<std::byte*>(std::memcpy(place, from, bytes));
}
// The usual case, without a stack frame: the list has room, the elements come from elsewhere, and nobody watches.
XBUFFER_NOINLINE std::byte* insert(Space& space, Handle& list, const Contents& contents, std::uint32_t index, std::uint32_t count,
                                   const void* from) {
    const std::uint32_t size = list.size;
    std::byte* const content = content_with_room(space, list);   // null also if somebody watches
    if (content != nullptr && from != nullptr) [[likely]] {
        const std::size_t stride = contents.stride;
        if (count <= room_at(content).capacity - size && address_of(from) - address_of(content) >= size * stride) [[likely]] {
            std::byte* const place = content + index * stride;
            list.size = size + count;
            if (index != size) {
                return insert_between(place, (size - index) * stride, from, count * stride);
            }
            return static_cast<std::byte*>(std::memcpy(place, from, count * stride));
        }
    }
    return insert_anyhow(space, list, contents, index, count, from);
}
XBUFFER_NOINLINE void insert_text(Space& space, Handle& list, std::uint32_t index, std::string_view text) {
    Outgrown old(space);
    std::byte* const content = room_for_more(space, list, TEXTS, 1, text.data(), old);
    const Handle made = make_text(space, text);   // before anything moves: it can lie in an element
    store(make_place(space, list, TEXTS, content, index, 1), made);
}
void copy_below(Space& space, const Windows& source, const std::byte* from, std::byte* to, std::size_t count, const Table& table) noexcept;
XBUFFER_NOINLINE std::byte* insert_taken(Space& space, Handle& list, const Contents& contents, std::uint32_t index, Space& from,
                                         Stamp stamp, std::byte* record) {
    if (stamp != from.current) {
        fail("a record that was taken out of a message goes into a list after its message was sent, tidied or replaced");
    }
    const Table& table = *contents.element;
    std::byte* place;
    if (&from == &space) {
        place = insert(space, list, contents, index, 1, record);
    } else {
        Outgrown old(space);
        std::byte* const content = room_for_more(space, list, contents, 1, record, old);
        make_room(space, measure<Form::compact>(from.windows, record, 1, table), Need::must);
        place = make_place(space, list, contents, content, index, 1);
        std::memcpy(place, record, table.size);
        copy_below(space, from.windows, record, place, 1, table);
        release_below(from, record, 1, table);
    }
    forget_blocks(record, table);
    return place;
}
XBUFFER_NOINLINE std::byte* push_anyhow(Space& space, Handle& list, const Contents& contents) {
    Outgrown old(space);
    std::byte* const content = room_for_more(space, list, contents, 1, nullptr, old);
    return make_place(space, list, contents, content, list.size, 1);
}
XBUFFER_NOINLINE std::byte* push_with_room(Space& space, Handle& list, const Contents& contents) {
    const std::uint32_t size = list.size;
    if (list.has_room() && space.careful == 0 && !XBUFFER_POISON) [[likely]] {
        std::byte* const content = content_of(space.windows, list);
        const std::size_t used = std::size_t{size} * contents.stride;
        if (size < room_at(content).capacity) {   // it lies between the first and the last piece
            list.size = size + 1;
            return content + used;
        }
        if (size >= FIRST_ELEMENTS && used <= MAX_SMALL_BLOCK) {
            const std::uint32_t bytes = static_cast<std::uint32_t>(round_up(2 * used)) + std::uint32_t{sizeof(Room)};
            if (const NewBlock block = take_quickly(space, bytes); block.place != nullptr) {
                const Handle before = list;
                std::byte* const now = begin_list(list, block, capacity_in(bytes, contents.stride, 2 * std::uint64_t{size}), size + 1);
                std::memcpy(now, content, used);
                give(space, before.content() - std::uint32_t{sizeof(Room)}, static_cast<std::uint32_t>(round_up(used)) + sizeof(Room));
                return now + used;
            }
        }
    }
    return push_anyhow(space, list, contents);
}
// A place for one more element at the end, which counts from now on. The caller writes it. What a short list needs most often
// is here, without a stack frame: its first block, and more room in the last block of the message.
XBUFFER_NOINLINE std::byte* push_slowly(Space& space, Handle& list, const Contents& contents) {
    const std::uint32_t stride = contents.stride;
    if (list.at == 0) {
        return first_block(space, list, stride, FIRST_ELEMENTS, 1);
    }
    const std::uint32_t begin = list.content();
    const std::uint32_t size = list.size;
    const std::size_t used = std::size_t{size} * stride;
    if (list.has_room() && size >= FIRST_ELEMENTS && used <= MAX_SMALL_BLOCK && begin + round_up(used) == space.end &&
        begin > space.lowest && space.careful == 0 && !XBUFFER_POISON) {
        const std::uint32_t bytes = static_cast<std::uint32_t>(round_up(2 * used));
        std::byte* const content = place_of<true>(space.windows, begin / BLOCK_ALIGN);
        if (content != nullptr && size == room_at(content).capacity && bytes <= space.room - begin) {
            space.end = begin + bytes;
            room_at(content).capacity = capacity_in(bytes + sizeof(Room), stride, 2 * std::uint64_t{size});
            list.size = size + 1;
            return content + used;
        }
    }
    return push_with_room(space, list, contents);
}

// The list has `size` elements from now on, and what is behind them is not there any more.
XBUFFER_INLINE void set_smaller_size(Space& space, Handle& list, const Contents& contents, std::byte* content, std::uint32_t size) noexcept {
    const std::uint32_t before = list.size;
    if (list.has_room()) {
        if ((space.careful & IS_CLEAN) != 0) {
            const std::size_t stride = contents.stride;
            std::memset(content + size * stride, 0, (before - size) * stride);
        }
        list.size = size;
        return;
    }
    const std::uint32_t offset = list.content();
    const std::uint32_t used = size * contents.stride;
    const std::uint32_t had = static_cast<std::uint32_t>(round_up(std::uint64_t{before} * contents.stride));
    const std::uint32_t bytes = static_cast<std::uint32_t>(round_up(used));
    if (used != bytes) {   // behind the end of an exact block there are zeros
        std::memset(content + used, 0, bytes - used);
    }
    if (size == 0) {
        list.at = 0;
        give(space, offset, had);
    } else if (bytes != had) {
        shorten_block(space, offset, had, bytes);
    }
    list.size = size;
}
XBUFFER_NOINLINE void take_out(Space& space, Handle& list, const Contents& contents, std::uint32_t index, std::uint32_t count) noexcept {
    if (count == 0) {
        return;
    }
    const std::size_t stride = contents.stride;
    std::byte* const content = content_of(space.windows, list);
    std::byte* const place = content + index * stride;
    const std::size_t bytes = count * stride;
    const std::size_t moved = (std::size_t{list.size} - index - count) * stride;
    will_write(space, &list, sizeof(Handle));
    will_write(space, place, bytes + moved);
    will_end(space, place, bytes + moved);
    std::memmove(place, place + bytes, moved);
    set_smaller_size(space, list, contents, content, list.size - count);
}
XBUFFER_NOINLINE void erase(Space& space, Handle& list, const Contents& contents, std::uint32_t index, std::uint32_t count) noexcept {
    if (!contents.plain) {
        release_below(space, content_of(space.windows, list) + std::size_t{index} * contents.stride, count, *contents.element);
    }
    take_out(space, list, contents, index, count);
}
XBUFFER_NOINLINE void resize(Space& space, Handle& list, const Contents& contents, std::uint64_t count) {
    const std::uint32_t size = list.size;
    if (count <= size && list.has_room() && space.careful == 0 && contents.plain) {
        list.size = static_cast<std::uint32_t>(count);
    } else if (count < size) {
        erase(space, list, contents, static_cast<std::uint32_t>(count), size - static_cast<std::uint32_t>(count));
    } else if (count > MAX_USED) {
        fail_too_large();
    } else {
        static_cast<void>(insert(space, list, contents, size, static_cast<std::uint32_t>(count) - size, nullptr));
    }
}
XBUFFER_NOINLINE void assign(Space& space, Handle& list, const Contents& contents, const void* from, std::uint64_t count) {
    const std::uint32_t size = list.size;
    if (count == 0) {
        return clear(space, list, contents);
    }
    Outgrown old(space);
    std::byte* content = content_of(space.windows, list);
    if (count > (list.has_room() ? std::uint32_t{room_at(content).capacity} : size)) {
        content = grow(space, list, contents, count, count, from, old);
    }
    const std::size_t bytes = static_cast<std::size_t>(count) * contents.stride;
    will_write(space, &list, sizeof(Handle));
    will_write(space, content, std::max(bytes, std::size_t{size} * contents.stride));
    std::memmove(content, from, bytes);
    if (count < size) {
        set_smaller_size(space, list, contents, content, static_cast<std::uint32_t>(count));
    } else {
        list.size = static_cast<std::uint32_t>(count);
    }
}

// ---------------------------------------------------------------- texts

XBUFFER_NOINLINE void change_text(Space& space, Handle& handle, std::string_view text) {
    if (handle.in_block()) {
        std::byte* const content = content_of(space.windows, handle);
        const std::uint32_t before = handle.size;
        const std::uint32_t capacity =
            handle.has_room() ? std::uint32_t{room_at(content).capacity} : static_cast<std::uint32_t>(round_up(before));
        if (text.size() <= capacity && (text.size() > LENGTH_IN_PLACE || handle.has_room())) {
            const std::uint32_t size = static_cast<std::uint32_t>(text.size());
            will_write(space, &handle, sizeof(Handle));
            will_write(space, content, capacity);
            if (size != 0) {   // else its address can be null
                std::memmove(content, text.data(), size);   // it can be a part of this text
            }
            if (size < before) {
                set_smaller_size(space, handle, TEXT, content, size);
            } else {
                handle.size = size;
            }
            return;
        }
    }
    const Handle made = make_text(space, text);   // before the old block goes, in which the text can lie
    will_write(space, &handle, sizeof(Handle));
    const Handle old = std::exchange(handle, made);
    if (old.in_block()) {
        const Extent block = extent_of(space.windows, old, TEXT);
        give(space, block.offset, block.bytes);
    }
}
// A handle without a block, as in a new record, and a short text need little.
XBUFFER_NOINLINE void set_text(Space& space, Handle& handle, std::string_view text) {
    if (!handle.in_block() && (space.careful & ~IS_CLEAN) == 0 && text.size() <= MAX_SMALL_BLOCK) [[likely]] {
        const std::uint32_t size = static_cast<std::uint32_t>(text.size());
        if (size <= LENGTH_IN_PLACE) {
            handle = text_in_place(text.data(), size);
            return;
        }
        const std::uint32_t bytes = static_cast<std::uint32_t>(round_up(size));
        if (const auto [offset, block] = take_quickly(space, bytes, Fill::all); block != nullptr) [[likely]] {
            handle = {offset + EXACT, size};
            store(block + bytes - 8, std::uint64_t{0});
            return copy_text(block, text.data(), size);
        }
    }
    change_text(space, handle, text);
}
XBUFFER_NOINLINE void append_text(Space& space, Handle& handle, std::string_view text) {
    if (text.empty()) {
        return;
    }
    const std::string_view before = text_of(space.windows, handle);
    const std::uint64_t size = std::uint64_t{before.size()} + text.size();
    if (before.empty() && !handle.in_block()) {
        return set_text(space, handle, text);
    }
    Outgrown old(space);
    if (!handle.in_block()) {
        will_write(space, &handle, sizeof(Handle));
        if (size <= LENGTH_IN_PLACE) {
            char both[LENGTH_IN_PLACE + 1];
            std::memcpy(both, before.data(), before.size());
            std::memcpy(both + before.size(), text.data(), text.size());
            handle = text_in_place(both, static_cast<std::uint32_t>(size));
            return;
        }
        Handle made;   // the text can lie in the old handle
        std::byte* const content = grow(space, made, TEXT, size, size + size / 2, text.data(), old);
        std::memcpy(content, before.data(), before.size());
        std::memcpy(content + before.size(), text.data(), text.size());
        made.size = static_cast<std::uint32_t>(size);
        handle = made;
        return;
    }
    std::byte* content = content_of(space.windows, handle);
    if (size > (handle.has_room() ? std::uint64_t{room_at(content).capacity} : round_up(before.size()))) {
        content = grow(space, handle, TEXT, size, size + size / 2, text.data(), old);
    }
    will_write(space, &handle, sizeof(Handle));
    will_write(space, content + before.size(), text.size());
    std::memcpy(content + before.size(), text.data(), text.size());
    handle.size = static_cast<std::uint32_t>(size);
}

// ---------------------------------------------------------------- values

XBUFFER_NOINLINE std::byte* emplace(Space& space, std::byte* optional, const Table& value) noexcept {
    reset(space, optional, value);
    if (value.start != nullptr) {
        std::memcpy(optional, value.start, value.size);
    }
    store(optional + value.size, std::uint8_t{1});
    return optional;
}
XBUFFER_NOINLINE void reset(Space& space, std::byte* optional, const Table& value) noexcept {
    will_write(space, optional, std::size_t{value.size} + 1);
    will_end(space, optional, value.size);
    if (load<std::uint8_t>(optional + value.size) != 0) {
        release_below(space, optional, 1, value);
    }
    std::memset(optional, 0, std::size_t{value.size} + 1);
}

// The records at `to` have the bytes of those at `from`. Now each container gets a block of its own, without room. There is
// memory for all of them.
XBUFFER_NOINLINE void copy_below(Space& space, const Windows& source, const std::byte* from, std::byte* to, std::size_t count,
                                 const Table& table) noexcept {
    for (; count != 0; --count, from += table.size, to += table.size) {
        for (const Slot *slot = table.slots, *const end = slot + table.slot_count; slot != end; ++slot) {
            const Handle& theirs = *object_at<Handle>(from + slot->offset);
            if (!theirs.in_block()) {
                continue;
            }
            const Contents& contents = slot->contents;
            const std::uint32_t size = theirs.size;
            const std::byte* const content = content_of(source, theirs);
            std::byte* const mine = to + slot->offset;
            if (fits_in_place(theirs, contents)) {
                store(mine, text_in_place(reinterpret_cast<const char*>(content), size));
                continue;
            }
            const std::uint32_t bytes = static_cast<std::uint32_t>(bytes_for(contents, size, false));
            const auto [offset, block] = take(space, bytes);
            store(mine, Handle{offset + EXACT, size});
            if (contents.kind != Kind::map) {
                store(block + bytes - 8, std::uint64_t{0});
                std::memcpy(block, content, std::size_t{size} * contents.stride);
                if (!contents.plain) {
                    copy_below(space, source, content, block, size, *contents.element);
                }
                continue;
            }
            const Parts parts = parts_of(source, theirs, contents.map);
            copy_entries(block, parts, size, 0, contents.map);
            if (contents.element->slot_count != 0) {
                copy_below(space, source, parts.keys, block, size, *contents.element);
            }
            if (contents.value->slot_count != 0) {
                std::byte* value = block + contents.map.places(size);
                for (std::uint32_t i = 0; i != size; ++i, value += contents.map.value) {
                    copy_below(space, source, parts.value(i, contents.map), value, 1, *contents.value);
                }
            }
        }
    }
}
XBUFFER_INLINE bool has_blocks(const std::byte* record, const Table& table) noexcept {
    bool result = false;
    for (std::uint32_t i = 0; i != table.slot_count; ++i) {
        result = result || object_at<Handle>(record + table.slots[i].offset)->in_block();
    }
    return result;
}
XBUFFER_NOINLINE void copy(Space& space, std::byte* to, const Windows& source, const std::byte* from, const Table& table) {
    if (to == from) {
        return;
    }
    // What `to` has now goes last, because `from` can be a part of it. Till then the copy lies in a block of its own.
    const bool aside = has_blocks(to, table);
    const std::uint32_t bytes = static_cast<std::uint32_t>(round_up(table.size));
    make_room(space, measure<Form::compact>(source, from, 1, table) + (aside ? bytes : 0), Need::must);
    const auto [offset, made] = aside ? take(space, bytes) : NewBlock{0, to};
    will_write(space, to, table.size);
    std::memcpy(made, from, table.size);
    copy_below(space, source, from, made, 1, table);
    if (aside) {
        release_below(space, to, 1, table);
        std::memcpy(to, made, table.size);
        give(space, offset, bytes);
    }
}

}  // namespace xbuffer::image
