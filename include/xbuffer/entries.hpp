// Entries of a map that come and go, without the types of the key and the value: see content.hpp, which declares these functions.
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

namespace xbuffer::image {

// From now on a key that comes or goes moves keys and places, and no value.
XBUFFER_INLINE void number_places(std::byte* places, std::uint32_t count, std::uint32_t stride) noexcept {
    for (std::uint32_t i = 0; i != count; ++i) {
        store(places + std::size_t{i} * 4, i * stride);
    }
}
// Tells the watchers what is about to change besides a value that stays: the entries from `index` on make place for one more, or
// come nearer. `end` is their number with the one that comes or goes.
XBUFFER_COLD void tell_map(Space& space, Handle& map, const Contents& contents, std::uint32_t index, std::uint32_t end) {
    const MapShape& shape = contents.map;
    std::byte* const content = content_of(space.windows, map);
    const std::size_t in_front = std::size_t{index} * shape.key;
    will_write(space, &map, sizeof(Handle));
    if (!map.has_room()) {   // the values begin somewhere else afterwards
        const std::size_t bytes = static_cast<std::size_t>(shape.bytes(map.size, false));
        will_write(space, content + in_front, bytes - in_front);
        return will_end(space, content, bytes);
    }
    const Room& room = room_at(content);
    const std::uint32_t capacity = room.capacity;
    will_write(space, &room_at(content), sizeof(Room));
    will_write(space, content + in_front, std::size_t{end - index} * shape.key);
    std::byte* const values = content + shape.values(capacity, true);
    if (!shape.stays) {
        will_write(space, values + std::size_t{index} * shape.value, std::size_t{end - index} * shape.value);
    } else if (room.free != 0 || index + 1 != end) {
        const std::uint32_t first = room.free != 0 ? index : 0;   // if they are not in use yet, all of them get a number
        will_write(space, content + shape.places(capacity) + std::size_t{first} * 4, std::size_t{end - first} * 4);
    }
    will_end(space, content, static_cast<std::size_t>(shape.stays ? shape.values(capacity, true) : shape.bytes(capacity, true)));
}

// Values that move with their keys are doubled. The others are large, so half as much again.
constexpr std::uint32_t MIN_ENTRIES_FOR_QUARTER = 16;
constexpr std::uint32_t MIN_MORE_ENTRIES = 4;
XBUFFER_INLINE void store_key(std::byte* to, NewKey key, std::uint32_t size) noexcept {
    if (size == 4) {
        store(to, load<std::uint32_t>(key.bytes));
    } else if (size == 8) {
        store(to, load<std::uint64_t>(key.bytes));
    } else {
        std::memcpy(to, key.bytes, size);
    }
}
XBUFFER_NOINLINE std::byte* insert_anyhow(Space& space, Handle& map, const Contents& contents, std::uint32_t index, NewKey key) {
    const MapShape& shape = contents.map;
    const std::uint32_t size = map.size;
    Outgrown old(space);   // the key can lie in it
    std::byte* content = content_of(space.windows, map);
    if (!map.has_room() || size == room_at(content).capacity) {
        const std::uint32_t more = !map.has_room() && size > MIN_ENTRIES_FOR_QUARTER ? size / 4 : shape.stays ? size / 2 : size;
        const std::uint64_t wanted = std::uint64_t{size} + std::max(more, MIN_MORE_ENTRIES);
        content = grow_map(space, map, contents, std::uint64_t{size} + 1, wanted, key.bytes, old);
    }
    const bool is_text = contents.key->kind == Kind::string;
    const Handle text = is_text ? make_text(space, {reinterpret_cast<const char*>(key.bytes), key.size}) : Handle{};
    if (space.watchers != nullptr) [[unlikely]] {
        tell_map(space, map, contents, index, size + 1);
    }
    Room& room = room_at(content);
    std::uint32_t free = room.free;
    if (free == 0 && shape.stays && index != size) {
        number_places(content + shape.places(room.capacity), size, shape.value);
        free = PLACES_IN_USE;
    }
    std::byte* const values = content + shape.values(room.capacity, true);
    const std::size_t behind = size - index;
    std::byte* const at_key = content + std::size_t{index} * shape.key;
    if (behind != 0) {
        std::memmove(at_key + shape.key, at_key, behind * shape.key);
    }
    if (is_text) {
        store(at_key, text);
    } else {
        store_key(at_key, key, shape.key);   // before the values move: it can be one of them
    }
    std::size_t slot = index;
    if (free != 0) {
        slot = size;
        if (free != PLACES_IN_USE) {
            slot = slot_of_hole(free);
            free = load<std::uint32_t>(values + slot * shape.value);
        }
        std::byte* const place = content + shape.places(room.capacity) + std::size_t{index} * 4;
        std::memmove(place + 4, place, behind * 4);
        store(place, static_cast<std::uint32_t>(slot * shape.value));
        room.free = free;
    } else if (behind != 0) {
        std::byte* const from = values + slot * shape.value;
        std::memmove(from + shape.value, from, behind * shape.value);
    }
    std::byte* const value = values + slot * shape.value;
    if (shape.stays) {
        will_write(space, value, shape.value);
    }
    map.size = size + 1;
    return value;
}
// The end of the usual case: what is behind the new entry makes place for it.
XBUFFER_NOINLINE std::byte* insert_in_front(std::byte* at_key, std::byte* value, std::size_t behind, const MapShape& shape, NewKey key) noexcept {
    std::memmove(at_key + shape.key, at_key, behind * shape.key);
    store_key(at_key, key, shape.key);   // before the values move: it can be one of them
    std::memmove(value + shape.value, value, behind * shape.value);
    return value;
}
// The usual case is a map with room, or one that can grow where it is, whose values lie in the order of the keys.
XBUFFER_NOINLINE std::byte* insert_entry(Space& space, Handle& map, const Contents& contents, std::uint32_t index, NewKey key) {
    const MapShape& shape = contents.map;
    const std::uint32_t size = map.size;
    if ((space.careful & ~IS_CLEAN) == 0 && !shape.stays && contents.key->kind != Kind::string) {
        std::byte* content = nullptr;
        if (map.has_room()) {
            content = content_of(space.windows, map);
            if (size == room_at(content).capacity) {
                content = size >= MIN_MORE_ENTRIES ? grow_last_map(space, map, contents, 2 * size, key.bytes) : nullptr;
            }
        } else if (!map.in_block()) {
            const std::uint64_t bytes = shape.bytes(MIN_MORE_ENTRIES, true);
            content = first_block(space, map, static_cast<std::uint32_t>(bytes / MIN_MORE_ENTRIES), MIN_MORE_ENTRIES, 0);
        }
        if (content != nullptr) {
            std::byte* const at_key = content + std::size_t{index} * shape.key;
            std::byte* const value = content + shape.values(room_at(content).capacity, true) + std::size_t{index} * shape.value;
            map.size = size + 1;
            if (index != size) {
                return insert_in_front(at_key, value, size - index, shape, key);
            }
            store_key(at_key, key, shape.key);
            return value;
        }
    }
    return insert_anyhow(space, map, contents, index, key);
}

// What is below a key and its value.
XBUFFER_INLINE void release_entry(Space& space, const Contents& contents, const std::byte* key, const std::byte* value) noexcept {
    if (contents.element->slot_count != 0) {
        release_below(space, key, 1, *contents.element);
    }
    if (contents.value->slot_count != 0) {
        release_below(space, value, 1, *contents.value);
    }
}
XBUFFER_NOINLINE void erase_exact(Space& space, Handle& map, const Contents& contents, std::uint32_t index) noexcept {
    const MapShape& shape = contents.map;
    const std::uint32_t size = map.size;
    const std::uint32_t left = size - 1;
    // Where values are to stay the map gets places for them, but not if this takes memory that is not there.
    if (shape.stays && left != 0 && make_room(space, shape.bytes(size, true) + sizeof(Room), Need::wish)) {
        Outgrown old(space);
        static_cast<void>(grow_map(space, map, contents, size, size, nullptr, old));
        return erase_entry(space, map, contents, index);
    }
    // The block loses the entry where it is. All other values move, those behind this one twice as far.
    if (space.watchers != nullptr) [[unlikely]] {
        tell_map(space, map, contents, index, size);
    }
    std::byte* const keys = content_of(space.windows, map);
    const std::byte* const from = keys + shape.places(size);
    std::byte* const to = keys + shape.places(left);
    const std::uint32_t had = static_cast<std::uint32_t>(shape.bytes(size, false));
    const std::uint32_t bytes = static_cast<std::uint32_t>(shape.bytes(left, false));
    const std::size_t in_front = std::size_t{index} * shape.value;
    std::byte* const at_key = keys + std::size_t{index} * shape.key;
    release_entry(space, contents, at_key, from + in_front);
    std::memmove(at_key, at_key + shape.key, std::size_t{left - index} * shape.key);
    std::memset(keys + std::size_t{left} * shape.key, 0, static_cast<std::size_t>(to - keys) - std::size_t{left} * shape.key);
    std::memmove(to, from, in_front);
    std::memmove(to + in_front, from + in_front + shape.value, std::size_t{left - index} * shape.value);
    std::byte* const end = to + std::size_t{left} * shape.value;
    std::memset(end, 0, static_cast<std::size_t>(keys + bytes - end));
    const std::uint32_t offset = map.content();
    map.size = left;
    if (left == 0) {
        map.at = 0;
        give(space, offset, had);
    } else if (bytes != had) {
        shorten_block(space, offset, had, bytes);
    }
}
XBUFFER_NOINLINE void erase_entry(Space& space, Handle& map, const Contents& contents, std::uint32_t index) noexcept {
    if (!map.has_room()) {
        return erase_exact(space, map, contents, index);
    }
    const MapShape& shape = contents.map;
    const std::uint32_t left = map.size - 1;
    if (space.watchers != nullptr) [[unlikely]] {
        tell_map(space, map, contents, index, left + 1);
    }
    Parts parts = parts_with_room(content_of(space.windows, map), shape);
    std::byte* const at_key = parts.keys + std::size_t{index} * shape.key;
    release_entry(space, contents, at_key, parts.value(index, shape));
    Room& room = room_at(parts.keys);
    const bool clean = (space.careful & IS_CLEAN) != 0;
    if (parts.places == nullptr && shape.stays && index != left) {
        parts.places = parts.keys + shape.places(room.capacity);
        number_places(parts.places, left + 1, shape.value);
        room.free = PLACES_IN_USE;
    }
    const std::size_t behind = left - index;
    std::byte* const value = parts.value(index, shape);
    if (space.watchers != nullptr && shape.stays) [[unlikely]] {   // else tell_map() has told it
        tell_writes(space, value, shape.value);
        tell_ends(space, value, shape.value);
    }
    if (parts.places != nullptr) {
        if (clean) {
            std::memset(value, 0, shape.value);
        }
        store(value, std::uint32_t{room.free});
        room.free = hole_at(static_cast<std::uint32_t>(value - parts.values) / shape.value);
        std::byte* const place = parts.places + std::size_t{index} * 4;
        std::memmove(place, place + 4, behind * 4);
        if (clean) {
            store(parts.places + std::size_t{left} * 4, std::uint32_t{0});
        }
    } else {
        std::memmove(value, value + shape.value, behind * shape.value);
        if (clean) {
            std::memset(value + behind * shape.value, 0, shape.value);
        }
    }
    std::memmove(at_key, at_key + shape.key, behind * shape.key);
    if (clean) {
        std::memset(at_key + behind * shape.key, 0, shape.key);
    }
    if (left == 0) {   // then the next keys can come in their order again
        if (clean && room.free != 0) {
            const std::size_t bytes = static_cast<std::size_t>(shape.bytes(room.capacity, true));
            will_write(space, parts.keys, bytes);
            std::memset(parts.keys, 0, bytes);
        }
        room.free = 0;
    }
    map.size = left;
}

}  // namespace xbuffer::image
