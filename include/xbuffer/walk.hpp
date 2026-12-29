// The walks over the content of a message along the table of its type, which change nothing: how large it is, and writing it anew.
// One copy of the code for all types. pack.hpp has the same for a type that the compiler knows.
#pragma once

#include <xbuffer/config.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/space.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace xbuffer::image {

// ---------------------------------------------------------------- the block of a container

// The bytes of a content of this many elements, or with room for this many: a multiple of 8.
constexpr std::uint64_t bytes_for(const Contents& contents, std::uint64_t count, bool room) noexcept {
    return contents.kind == Kind::map ? contents.map.bytes(count, room) : round_up(count * contents.stride);
}
struct Extent {
    std::uint32_t offset;
    std::uint32_t bytes;
};
XBUFFER_INLINE Extent extent_of(const Windows& windows, const Handle& handle, const Contents& contents) noexcept {
    if (handle.has_room()) {
        return {handle.content() - std::uint32_t{sizeof(Room)},
                static_cast<std::uint32_t>(bytes_for(contents, room_at(content_of(windows, handle)).capacity, true) + sizeof(Room))};
    }
    return {handle.content(), static_cast<std::uint32_t>(bytes_for(contents, handle.size, false))};
}

// The three arrays of a map. `places` is null while value i belongs to key i.
struct Parts {
    std::byte* keys;
    std::byte* places;
    std::byte* values;

    XBUFFER_INLINE std::uint32_t place(std::uint32_t index, const MapShape& shape) const noexcept {
        return places != nullptr ? load<std::uint32_t>(places + std::size_t{index} * 4) : index * shape.value;
    }
    XBUFFER_INLINE std::byte* value(std::uint32_t index, const MapShape& shape) const noexcept { return values + place(index, shape); }
};
XBUFFER_INLINE Parts parts_with_room(std::byte* content, const MapShape& shape) noexcept {
    const Room& room = room_at(content);
    return {content, room.free != 0 ? content + shape.places(room.capacity) : nullptr, content + shape.values(room.capacity, true)};
}
XBUFFER_INLINE Parts parts_of(const Windows& windows, const Handle& map, const MapShape& shape) noexcept {
    std::byte* const content = content_of(windows, map);
    return map.has_room() ? parts_with_room(content, shape) : Parts{content, nullptr, content + shape.places(map.size)};
}

// 1 to LENGTH_IN_PLACE bytes, or none, in the handle itself.
XBUFFER_INLINE Handle text_in_place(const char* text, std::uint32_t size) noexcept {
    const std::byte* const from = reinterpret_cast<const std::byte*>(text);
    std::uint64_t word = 0;   // in registers: reading back bytes that were just written takes longer than all the rest
    if (size >= 4) {
        word = load<std::uint32_t>(from) | std::uint64_t{load<std::uint32_t>(from + size - 4)} << 8 * (size - 4);
    } else if (size != 0) {
        word = load<std::uint8_t>(from) | std::uint64_t{load<std::uint8_t>(from + size / 2)} << 8 * (size / 2) |
               std::uint64_t{load<std::uint8_t>(from + size - 1)} << 8 * (size - 1);
    } else {
        return {};
    }
    word = word << 8 | 2 | size << 2;
    return {static_cast<std::uint32_t>(word), static_cast<std::uint32_t>(word >> 32)};
}

// ---------------------------------------------------------------- how large it is

// compact: nothing but the content, and only one way to write it. growing: for a buffer that is changed further. What has grown
// before keeps some room, so that the next elements do not need another block at once.
enum class Form { compact, growing };

// In the growing form: for how many elements a block has room. 0: for no more than there are. What has grown keeps its room, up to
// half its size, and a long one up to its size. Taking all of it away would make the next change grow it again, which leaves a
// dead block behind, which soon calls for the next tidying. All others get none, also what is full: room travels with the
// message, and most lists of a message that came from elsewhere or was filled once never change.
constexpr std::uint32_t MIN_BYTES_WITH_ROOM = 64;
constexpr std::uint32_t MIN_BYTES_FOR_DOUBLE = 4096;
constexpr std::uint32_t kept_capacity(const Contents& contents, std::uint32_t size, std::uint32_t capacity) noexcept {
    const std::uint64_t bytes = std::uint64_t{size} * (contents.kind == Kind::map ? contents.map.key + contents.map.value : contents.stride);
    if (capacity == size || bytes < MIN_BYTES_WITH_ROOM) {
        return 0;
    }
    const std::uint64_t most = std::uint64_t{size} + (bytes >= MIN_BYTES_FOR_DOUBLE ? size : size / 2);
    return static_cast<std::uint32_t>(std::max<std::uint64_t>(std::min<std::uint64_t>(capacity, most), size + size / 8));
}
template <Form FORM>
XBUFFER_INLINE std::uint32_t new_capacity(const Handle& handle, const Contents& contents, const std::byte* content) noexcept {
    return FORM == Form::growing && handle.has_room() ? kept_capacity(contents, handle.size, room_at(content).capacity) : 0;
}
XBUFFER_INLINE bool fits_in_place(const Handle& handle, const Contents& contents) noexcept {
    return handle.size <= (contents.kind == Kind::string ? LENGTH_IN_PLACE : 0);
}

// The blocks that the containers in these values take in this form.
template <Form FORM>
XBUFFER_NOINLINE std::uint64_t measure(const Windows& windows, const std::byte* values, std::size_t count, const Table& table) noexcept {
    std::uint64_t result = 0;
    for (; count != 0; --count, values += table.size) {
        for (const Slot *slot = table.slots, *const end = slot + table.slot_count; slot != end; ++slot) {
            const Handle& handle = *object_at<Handle>(values + slot->offset);
            const Contents& contents = slot->contents;
            if (!handle.in_block() || fits_in_place(handle, contents)) {
                continue;
            }
            const std::uint32_t size = handle.size;
            const std::uint32_t capacity =
                FORM == Form::growing ? new_capacity<FORM>(handle, contents, content_of(windows, handle)) : 0;
            result += capacity != 0 ? bytes_for(contents, capacity, true) + sizeof(Room) : bytes_for(contents, size, false);
            if (contents.plain) {
                continue;
            }
            if (contents.kind == Kind::vector) {
                result += measure<FORM>(windows, content_of(windows, handle), size, *contents.element);
                continue;
            }
            const Parts parts = parts_of(windows, handle, contents.map);
            if (contents.element->slot_count != 0) {
                result += measure<FORM>(windows, parts.keys, size, *contents.element);
            }
            if (contents.value->slot_count != 0) {
                for (std::uint32_t i = 0; i != size; ++i) {
                    result += measure<FORM>(windows, parts.value(i, contents.map), 1, *contents.value);
                }
            }
        }
    }
    return result;
}

// The blocks that they have now.
XBUFFER_NOINLINE std::uint64_t count_in_use(const Windows& windows, const std::byte* values, std::size_t count, const Table& table) noexcept {
    std::uint64_t result = 0;
    for (; count != 0; --count, values += table.size) {
        for (const Slot *slot = table.slots, *const end = slot + table.slot_count; slot != end; ++slot) {
            const Handle& handle = *object_at<Handle>(values + slot->offset);
            const Contents& contents = slot->contents;
            if (!handle.in_block()) {
                continue;
            }
            result += extent_of(windows, handle, contents).bytes;
            if (contents.plain) {
                continue;
            }
            const std::uint32_t size = handle.size;
            if (contents.kind == Kind::vector) {
                result += count_in_use(windows, content_of(windows, handle), size, *contents.element);
                continue;
            }
            const Parts parts = parts_of(windows, handle, contents.map);
            result += count_in_use(windows, parts.keys, size, *contents.element);
            for (std::uint32_t i = 0; contents.value->slot_count != 0 && i != size; ++i) {
                result += count_in_use(windows, parts.value(i, contents.map), 1, *contents.value);
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------- writing it anew

// Keys and values one array behind the other, in the order of the keys, to a block with room for `capacity` entries, or if that is
// 0 to one without room. What is not a key or a value becomes 0.
XBUFFER_NOINLINE void copy_entries(std::byte* to, const Parts& parts, std::uint32_t size, std::uint32_t capacity, const MapShape& shape) noexcept {
    const bool room = capacity != 0;
    const std::uint32_t places = room ? capacity : size;
    const std::size_t keys = std::size_t{size} * shape.key;
    const std::size_t values = static_cast<std::size_t>(shape.values(places, room));
    const std::size_t end = static_cast<std::size_t>(shape.bytes(places, room));
    std::memcpy(to, parts.keys, keys);
    std::memset(to + keys, 0, values - keys);
    std::byte* value = to + values;
    if (parts.places == nullptr) {
        std::memcpy(value, parts.values, std::size_t{size} * shape.value);
        value += std::size_t{size} * shape.value;
    } else {
        for (std::uint32_t i = 0; i != size; ++i, value += shape.value) {
            std::memcpy(value, parts.value(i, shape), shape.value);
        }
    }
    std::memset(value, 0, static_cast<std::size_t>(to + end - value));
}

// An XOptional without a value has zeros in its place, whatever a program has left there.
XBUFFER_INLINE void clear_absent(std::byte* record, const Table& table) noexcept {
    for (std::uint32_t i = 0; i != table.flag_count; ++i) {
        const Flag& flag = table.flags[i];
        if (flag.value != 0 && load<std::uint8_t>(record + flag.offset) == 0) {
            std::memset(record + flag.offset - flag.value, 0, flag.value);
        }
    }
}

// The records at `to` have the bytes of those at `from`. Gives each container in them a block of its own, in the order of the
// fields, each one followed by what is below its elements. The first one goes to `out`; returns the end of the last one. `start`
// is byte 0 of the new message.
template <Form FORM>
XBUFFER_NOINLINE std::byte* lay_out(const Windows& windows, const std::byte* from, std::byte* to, std::size_t count, const Table& table,
                                    std::byte* out, std::byte* start) noexcept {
    for (; count != 0; --count, from += table.size, to += table.size) {
        for (const Slot *slot = table.slots, *const end = slot + table.slot_count; slot != end; ++slot) {
            const Handle& theirs = *object_at<Handle>(from + slot->offset);
            if (!theirs.in_block()) {
                continue;   // it came along with its record
            }
            const Contents& contents = slot->contents;
            const std::uint32_t size = theirs.size;
            const std::byte* const content = content_of(windows, theirs);
            std::byte* const mine = to + slot->offset;
            if (fits_in_place(theirs, contents)) {
                store(mine, text_in_place(reinterpret_cast<const char*>(content), size));
                continue;
            }
            const std::uint32_t capacity = new_capacity<FORM>(theirs, contents, content);
            const std::size_t bytes = static_cast<std::size_t>(bytes_for(contents, capacity != 0 ? capacity : size, capacity != 0));
            if (capacity != 0) {
                const std::uint32_t whole = contents.kind == Kind::map ? capacity : static_cast<std::uint32_t>(bytes / contents.stride);
                store(out, Room{whole, 0});
                out += sizeof(Room);
            }
            std::byte* const block = out;
            out += bytes;
            store(mine, Handle{static_cast<std::uint32_t>(block - start) + (capacity != 0 ? 0 : EXACT), size});
            if (contents.kind != Kind::map) {
                const std::size_t used = std::size_t{size} * contents.stride;
                std::memcpy(block, content, used);
                std::memset(block + used, 0, bytes - used);
                if (contents.element->flag_count != 0) {
                    for (std::uint32_t i = 0; i != size; ++i) {
                        clear_absent(block + std::size_t{i} * contents.stride, *contents.element);
                    }
                }
                if (!contents.plain) {
                    out = lay_out<FORM>(windows, content, block, size, *contents.element, out, start);
                }
                continue;
            }
            const MapShape& shape = contents.map;
            const Parts parts = parts_of(windows, theirs, shape);
            copy_entries(block, parts, size, capacity, shape);
            if (contents.element->slot_count != 0) {
                out = lay_out<FORM>(windows, parts.keys, block, size, *contents.element, out, start);
            }
            if (contents.value->slot_count + contents.value->flag_count != 0) {
                std::byte* value = block + shape.values(capacity != 0 ? capacity : size, capacity != 0);
                for (std::uint32_t i = 0; i != size; ++i, value += shape.value) {
                    clear_absent(value, *contents.value);
                    out = lay_out<FORM>(windows, parts.value(i, shape), value, 1, *contents.value, out, start);
                }
            }
        }
    }
    return out;
}
// The whole message, from its header on. Returns its size.
template <Form FORM>
std::uint32_t lay_out_message(const Windows& windows, std::byte* out, const Table& table, bool clean) noexcept {
    const std::byte* const root = windows.first + sizeof(Header);
    std::byte* const to = out + sizeof(Header);
    std::byte* const blocks = out + root_end(table);
    store(blocks - 8, std::uint64_t{0});
    std::memcpy(to, root, table.size);
    clear_absent(to, table);
    const std::uint32_t used = static_cast<std::uint32_t>(lay_out<FORM>(windows, root, to, 1, table, blocks, out) - out);
    store(out, make_header(table.fingerprint, used, clean));
    return used;
}

}  // namespace xbuffer::image
