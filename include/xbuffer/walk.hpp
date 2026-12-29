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
XBUFFER_INLINE Extent extent_with_room(const Handle& handle, const Contents& contents, const std::byte* content) noexcept {
    return {handle.content() - std::uint32_t{sizeof(Room)},
            static_cast<std::uint32_t>(bytes_for(contents, room_at(content).capacity, true) + sizeof(Room))};
}
XBUFFER_INLINE Extent extent_of(const Windows& windows, const Handle& handle, const Contents& contents) noexcept {
    if (handle.has_room()) {
        return extent_with_room(handle, contents, content_of(windows, handle));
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
XBUFFER_INLINE Parts parts_of(std::byte* content, const Handle& map, const MapShape& shape) noexcept {
    return map.has_room() ? parts_with_room(content, shape) : Parts{content, nullptr, content + shape.places(map.size)};
}
XBUFFER_INLINE Parts parts_of(const Windows& windows, const Handle& map, const MapShape& shape) noexcept {
    return parts_of(content_of(windows, map), map, shape);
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

// The content of a block without room, and zeros behind it up to the next multiple of 8. Most blocks are short: those are copied with
// what lies behind them, which takes no loop. So COPY_SLACK bytes behind the block must be there to be written; behind the content
// of a message they always are there to be read.
XBUFFER_INLINE void copy_with_slack(std::byte* to, const std::byte* content, std::uint64_t used) noexcept {
    const std::uint64_t bytes = round_up(used);
    if (bytes <= COPY_SLACK) [[likely]] {
        std::memcpy(to, content, COPY_SLACK);
    } else {
        std::memcpy(to, content, static_cast<std::size_t>(bytes));
    }
    // From the source: what was just copied to `to` may still be on its way there.
    store(to + bytes - 8, load<std::uint64_t>(content + bytes - 8) & ~std::uint64_t{0} >> 8 * (bytes - used));
}
// The same where not so much may be written, or with AddressSanitizer, which knows where a block ends.
XBUFFER_NOINLINE void copy_exactly(std::byte* to, const std::byte* content, std::uint64_t used) noexcept {
    store(to + round_up(used) - 8, std::uint64_t{0});
    std::memcpy(to, content, static_cast<std::size_t>(used));
}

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

// Where the new message is written.
struct Fresh {
    std::byte* start;       // its byte 0
    const std::byte* end;   // of what may be written
};
// The three write to `out` on and return where the next block goes. The container `theirs` gets a block of its own, and `mine`, which
// has the same bytes so far, is its new handle.
//
// The content of a block without room.
XBUFFER_INLINE std::byte* lay_out_exact(const std::byte* content, std::byte* mine, std::uint32_t size, std::uint64_t used,
                                        std::byte* out, const Fresh& fresh) noexcept {
    const std::uint64_t bytes = round_up(used);
    store(mine, Handle{static_cast<std::uint32_t>(out - fresh.start) + EXACT, size});
    if (XBUFFER_POISON || bytes + COPY_SLACK > static_cast<std::size_t>(fresh.end - out)) [[unlikely]] {
        copy_exactly(out, content, used);
    } else {
        copy_with_slack(out, content, used);
    }
    return out + bytes;
}
// A text that gets no room.
XBUFFER_INLINE std::byte* lay_out_text(const Windows& windows, const Handle& theirs, std::byte* mine, std::byte* out,
                                       const Fresh& fresh) noexcept {
    const std::uint32_t size = theirs.size;
    const std::byte* const content = content_of(windows, theirs);
    if (size <= LENGTH_IN_PLACE) [[unlikely]] {
        store(mine, text_in_place(reinterpret_cast<const char*>(content), size));
        return out;
    }
    return lay_out_exact(content, mine, size, size, out, fresh);
}
// Any container, with all that is below its elements.
template <Form FORM>
std::byte* lay_out_block(const Windows& windows, const Handle& theirs, std::byte* mine, const Contents& contents, std::byte* out,
                         const Fresh& fresh) noexcept;

// The records at `to` have the bytes of those at `from`. Gives each container in them a block of its own, in the order of the
// fields, each one followed by what is below its elements.
template <Form FORM>
XBUFFER_INLINE bool gets_no_room(const Handle& text) noexcept {
    return FORM == Form::compact || !text.has_room();
}
template <Form FORM>
XBUFFER_NOINLINE std::byte* lay_out(const Windows& windows, const std::byte* from, std::byte* to, std::size_t count, const Table& table,
                                    std::byte* out, const Fresh& fresh) noexcept {
    for (; count != 0; --count, from += table.size, to += table.size) {
        for (const Slot *slot = table.slots, *const end = slot + table.slot_count; slot != end; ++slot) {
            const Handle& theirs = *object_at<Handle>(from + slot->offset);
            if (!theirs.in_block()) {
                continue;   // it came along with its record
            }
            if (slot->contents.kind == Kind::string && gets_no_room<FORM>(theirs)) [[likely]] {
                out = lay_out_text(windows, theirs, to + slot->offset, out, fresh);
            } else {
                out = lay_out_block<FORM>(windows, theirs, to + slot->offset, slot->contents, out, fresh);
            }
        }
    }
    return out;
}
// The same for records with one text and no other container, such as those with a name.
template <Form FORM>
XBUFFER_NOINLINE std::byte* lay_out_texts(const Windows& windows, const std::byte* from, std::byte* to, std::uint32_t count,
                                          std::uint32_t stride, const Contents& text, std::byte* out, const Fresh& fresh) noexcept {
    for (; count != 0; --count, from += stride, to += stride) {
        const Handle& theirs = *object_at<Handle>(from);
        if (!theirs.in_block()) {
            continue;
        }
        out = gets_no_room<FORM>(theirs) ? lay_out_text(windows, theirs, to, out, fresh)
                                         : lay_out_block<FORM>(windows, theirs, to, text, out, fresh);
    }
    return out;
}
// The elements of a list, or the keys of a map, were copied to `block`.
template <Form FORM>
XBUFFER_INLINE std::byte* lay_out_below(const Windows& windows, const std::byte* content, std::byte* block, std::uint32_t size,
                                        const Table& element, std::byte* out, const Fresh& fresh) noexcept {
    if (element.slot_count == 1 && element.flag_count == 0 && element.slots->contents.kind == Kind::string) {
        const Slot& text = *element.slots;
        return lay_out_texts<FORM>(windows, content + text.offset, block + text.offset, size, element.size, text.contents, out, fresh);
    }
    for (std::uint32_t i = 0; element.flag_count != 0 && i != size; ++i) {
        clear_absent(block + std::size_t{i} * element.size, element);
    }
    return element.slot_count == 0 ? out : lay_out<FORM>(windows, content, block, size, element, out, fresh);
}
template <Form FORM>
XBUFFER_NOINLINE std::byte* lay_out_block(const Windows& windows, const Handle& theirs, std::byte* mine, const Contents& contents,
                                          std::byte* out, const Fresh& fresh) noexcept {
    const std::uint32_t size = theirs.size;
    if (fits_in_place(theirs, contents)) {
        store(mine, text_in_place(reinterpret_cast<const char*>(content_of(windows, theirs)), size));
        return out;
    }
    const std::byte* const content = content_of(windows, theirs);
    const std::uint32_t capacity = new_capacity<FORM>(theirs, contents, content);
    if (capacity == 0 && contents.kind != Kind::map) {
        std::byte* const end = lay_out_exact(content, mine, size, std::uint64_t{size} * contents.stride, out, fresh);
        return lay_out_below<FORM>(windows, content, out, size, *contents.element, end, fresh);
    }
    const std::size_t bytes = static_cast<std::size_t>(bytes_for(contents, capacity != 0 ? capacity : size, capacity != 0));
    if (capacity != 0) {
        const std::uint32_t whole = contents.kind == Kind::map ? capacity : static_cast<std::uint32_t>(bytes / contents.stride);
        store(out, Room{whole, 0});
        out += sizeof(Room);
    }
    std::byte* const block = out;
    out += bytes;
    store(mine, Handle{static_cast<std::uint32_t>(block - fresh.start) + (capacity != 0 ? 0 : EXACT), size});
    if (contents.kind != Kind::map) {
        const std::size_t used = std::size_t{size} * contents.stride;
        std::memcpy(block, content, used);
        std::memset(block + used, 0, bytes - used);
        return lay_out_below<FORM>(windows, content, block, size, *contents.element, out, fresh);
    }
    const MapShape& shape = contents.map;
    const Parts parts = parts_of(windows, theirs, shape);
    copy_entries(block, parts, size, capacity, shape);
    out = lay_out_below<FORM>(windows, parts.keys, block, size, *contents.element, out, fresh);
    if (contents.value->slot_count + contents.value->flag_count != 0) {
        std::byte* value = block + shape.values(capacity != 0 ? capacity : size, capacity != 0);
        for (std::uint32_t i = 0; i != size; ++i, value += shape.value) {
            clear_absent(value, *contents.value);
            out = lay_out<FORM>(windows, parts.value(i, shape), value, 1, *contents.value, out, fresh);
        }
    }
    return out;
}
// The whole message, from its header on. Returns its size. `room` is all that may be written.
template <Form FORM>
std::uint32_t lay_out_message(const Windows& windows, std::byte* out, std::uint64_t room, const Table& table, bool clean) noexcept {
    const std::byte* const root = windows.first + sizeof(Header);
    std::byte* const to = out + sizeof(Header);
    std::byte* const blocks = out + root_end(table);
    store(blocks - 8, std::uint64_t{0});
    std::memcpy(to, root, table.size);
    clear_absent(to, table);
    const std::uint32_t used = static_cast<std::uint32_t>(lay_out<FORM>(windows, root, to, 1, table, blocks, {out, out + room}) - out);
    store(out, make_header(table.fingerprint, used, clean));
    return used;
}

}  // namespace xbuffer::image
