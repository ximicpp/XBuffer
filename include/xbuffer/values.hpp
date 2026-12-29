// Texts, optional values and copies of whole values, without their types: see content.hpp, which declares these functions.
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/walk.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>

namespace xbuffer::image {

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
// The same behind the end of a message, where there is room for the whole one that `from` is a part of. Then nobody has to measure
// first, which would wait for each record to come from memory.
XBUFFER_INLINE void copy_below_to_the_end(Space& space, const Windows& source, const std::byte* from, std::byte* to, std::uint32_t most,
                                          const Table& table) noexcept {
    const std::uint32_t end = space.end;
    std::byte* const out = at(space.windows, end);
    open(out, most);
    space.end = end + static_cast<std::uint32_t>(lay_out<Form::compact>(source, from, to, 1, table, out, {out - end, out + most}) - out);
    close(out + (space.end - end), most - (space.end - end));
}
XBUFFER_INLINE std::uint32_t end_of(const Windows& windows) noexcept {
    return windows.last == nullptr ? static_cast<std::uint32_t>(windows.first_bytes)
                                   : static_cast<std::uint32_t>(windows.last_from) + static_cast<std::uint32_t>(windows.last_bytes);
}
// Whether the blocks that the containers at `to` have are enough for the content of those at `from`. A map without room needs one
// of exactly this size. Containers in containers never are.
XBUFFER_INLINE bool fit_in_their_blocks(const Space& space, const std::byte* to, const std::byte* from, const Table& table) noexcept {
    return std::all_of(table.slots, table.slots + table.slot_count, [&](const Slot& slot) {
        const Handle& mine = *object_at<Handle>(to + slot.offset);
        const Handle& theirs = *object_at<Handle>(from + slot.offset);
        const std::uint32_t capacity = capacity_of(space, mine);
        return slot.contents.plain && (!theirs.in_block() || (slot.contents.kind == Kind::map && !mine.has_room() ? theirs.size == capacity
                                                                                                                  : theirs.size <= capacity));
    });
}
XBUFFER_INLINE void copy_in_place(Space& space, std::byte* to, const Windows& source, const std::byte* from, const Table& table) {
    std::uint32_t done = 0;
    for (const Slot *slot = table.slots, *const end = slot + table.slot_count; slot != end; ++slot) {
        will_write(space, to + done, slot->offset - done);
        std::memcpy(to + done, from + done, slot->offset - done);
        done = slot->offset + std::uint32_t{sizeof(Handle)};
        Handle& mine = *object_at<Handle>(to + slot->offset);
        const Handle& theirs = *object_at<Handle>(from + slot->offset);
        const Contents& contents = slot->contents;
        if (contents.kind == Kind::string) {
            set_text(space, mine, text_of(source, theirs));
        } else if (contents.kind == Kind::vector || theirs.size == 0) {
            assign(space, mine, contents, content_of(source, theirs), theirs.size);
        } else {
            std::byte* const content = content_of(space.windows, mine);
            const std::uint32_t capacity = mine.has_room() ? std::uint32_t{room_at(content).capacity} : 0;
            const std::uint32_t places = capacity != 0 ? capacity : std::uint32_t{theirs.size};
            const std::size_t bytes = static_cast<std::size_t>(bytes_for(contents, places, capacity != 0));
            will_write(space, &mine, sizeof(Handle));
            will_write(space, content, bytes);
            will_end(space, content, bytes);
            copy_entries(content, parts_of(source, theirs, contents.map), theirs.size, capacity, contents.map);
            if (capacity != 0) {
                will_write(space, &room_at(content), sizeof(Room));
                room_at(content).free = 0;
            }
            mine.size = theirs.size;
        }
    }
    will_write(space, to + done, table.size - done);
    std::memcpy(to + done, from + done, table.size - done);
}
XBUFFER_NOINLINE void copy(Space& space, std::byte* to, const Windows& source, const std::byte* from, const Table& table) {
    if (to == from) {
        return;
    }
    const bool aside = has_blocks(to, table);
    if (aside && fit_in_their_blocks(space, to, from, table)) {
        return copy_in_place(space, to, source, from, table);
    }
    // What `to` has now goes last, because `from` can be a part of it. Till then the copy lies elsewhere.
    alignas(BLOCK_ALIGN) std::byte near[256];
    const std::uint32_t own = aside && table.size > sizeof(near) ? static_cast<std::uint32_t>(round_up(table.size)) : 0;
    const std::uint32_t most = end_of(source);
    const bool to_the_end = (space.careful & ~IS_CLEAN) == 0 && space.dead == 0 && std::uint64_t{most} + own <= space.room - space.end;
    if (!to_the_end) {
        make_room(space, measure<Form::compact>(source, from, 1, table) + own, Need::must);
    }
    will_write(space, to, table.size);
    const auto [offset, made] = own != 0 ? take(space, own) : NewBlock{0, aside ? near : to};
    std::memcpy(made, from, table.size);
    if (to_the_end) {
        copy_below_to_the_end(space, source, from, made, most, table);
    } else {
        copy_below(space, source, from, made, 1, table);
    }
    if (aside) {
        release_below(space, to, 1, table);
        std::memcpy(to, made, table.size);
        if (own != 0) {
            give(space, offset, own);
        }
    }
}

}  // namespace xbuffer::image
