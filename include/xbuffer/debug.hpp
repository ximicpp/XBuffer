// What builds with XBUFFER_DEBUG look at in addition. docs/rewrite/API.md, "Settings", has the list.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/keys.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/walk.hpp>

#include <cstddef>
#include <cstdint>

namespace xbuffer::image {

// compare_keys() for a type that is known only at run time.
template <class I>
int compare_numbers(const std::byte* a, const std::byte* b) noexcept {
    return (load<I>(a) > load<I>(b)) - (load<I>(a) < load<I>(b));
}
XBUFFER_COLD int compare_keys(const Type& key, const std::byte* a, const std::byte* b) noexcept {
    if (key.kind == Kind::string) {
        return compare_texts(text_at(a), text_at(b));
    }
    if (key.kind == Kind::record) {
        int result = 0;
        for (std::uint32_t i = 0; i != key.count && result == 0; ++i) {
            result = compare_keys(*key.fields[i].type, a + key.fields[i].offset, b + key.fields[i].offset);
        }
        return result;
    }
    switch (key.size * 2 + is_signed(key)) {
    case 2: return compare_numbers<std::uint8_t>(a, b);
    case 3: return compare_numbers<std::int8_t>(a, b);
    case 4: return compare_numbers<std::uint16_t>(a, b);
    case 5: return compare_numbers<std::int16_t>(a, b);
    case 8: return compare_numbers<std::uint32_t>(a, b);
    case 9: return compare_numbers<std::int32_t>(a, b);
    case 16: return compare_numbers<std::uint64_t>(a, b);
    default: return compare_numbers<std::int64_t>(a, b);
    }
}

// Do the signposts of a map lead to each entry once, in the order of the keys? The entries themselves are right.
XBUFFER_COLD bool signs_are_sound(const std::byte* data, std::uint32_t size, const Table& entry, const Type& key) noexcept {
    const std::byte* before = nullptr;
    for (std::uint32_t i = 0; i != size; ++i) {
        const std::byte* const sign = signpost_at(data, i, entry.signpost);
        const std::uint32_t place = entry_of(sign, entry.signpost);
        if (place >= std::uint64_t{size} * entry.size || place % entry.size != 0) {
            return false;
        }
        const std::byte* const at = data + place;
        const bool copied = key.kind == Kind::string ? first_highest(load<std::uint64_t>(sign)) == start_of(text_at(at))
                                                     : std::memcmp(sign, at, entry.signpost - 4) == 0;
        if (!copied || (before != nullptr && compare_keys(key, before, at) >= 0)) {
            return false;
        }
        before = at;
    }
    return true;
}

// The bytes of all blocks below these elements, or more than `end` if something in them is wrong: a block that is not in the
// message, a flag that is not 0 or 1, a text without its final zero, keys that do not ascend.
XBUFFER_COLD std::uint64_t sound_bytes(const std::byte* message, std::uint64_t end, const std::byte* element, std::uint32_t count,
                                       const Table& table, const Type& key) noexcept {
    const std::uint64_t wrong = end + 1;
    std::uint64_t all = 0;
    for (std::uint32_t i = 0; i != count; ++i, element += table.size) {
        std::uint64_t bad = 0;
        for (std::uint32_t flag = 0; flag != table.flag_count; ++flag) {
            bad |= inspect_flag(element, table.flags[flag]);
        }
        for (std::uint32_t gap = 0; gap != table.gap_count; ++gap) {
            bad |= inspect_gap(element, table.gaps[gap]);
        }
        for (const Slot* slot = table.slots; slot != table.slots + table.slot_count && bad == 0 && all <= end; ++slot) {
            const std::byte* const place = element + slot->offset;
            const std::uint64_t word = Head::word_at(place);
            const std::uint32_t size = Head::size_at(place);
            const State state = static_cast<State>(word & 3);
            if ((word & 1) == 0) {
                bad = state == State::inline_string && slot->text != 0 ? inspect_inline_string(word, size) : word | size;
                continue;
            }
            const std::uint64_t room = state == State::roomy ? sizeof(Room) : 0;
            const std::uint64_t at = static_cast<std::uint64_t>(place - message) + (word & ~std::uint64_t{3}) - room;
            if (at % BLOCK_ALIGN != 0 || at < sizeof(Header) || at >= end) {
                return wrong;
            }
            const std::byte* const data = message + at + room;
            const std::uint64_t capacity = room != 0 ? load<std::uint32_t>(message + at) : std::uint64_t{size} + slot->text;
            const std::uint64_t front = room != 0 ? front_at(data) : 0;
            const bool has_signs = room != 0 && has_signs_at(data);
            const std::uint64_t bytes = room + round_up(capacity * slot->stride);
            if (bytes > end - at || std::uint64_t{size} + slot->text > capacity || front > at - sizeof(Header) ||
                ((front != 0 || has_signs) &&
                 (slot->element->signpost == 0 || front != front_size(capacity, slot->element->signpost))) ||
                (slot->text != 0 && load<std::uint8_t>(data + size) != 0)) {
                return wrong;
            }
            all += front + bytes +
                   sound_bytes(message, end, data, size, *slot->element, slot->sorted && !has_signs ? *slot->key : NO_KEY);
            if (all <= end && has_signs && !signs_are_sound(data, size, *slot->element, *slot->key)) {
                return wrong;
            }
        }
        if (bad != 0 || all > end || (&key != &NO_KEY && i != 0 && compare_keys(key, element - table.size, element) >= 0)) {
            return wrong;
        }
    }
    return all;
}
// What a trusted link and all other code take for granted. inspect_header() accepts the message.
XBUFFER_COLD bool is_sound(XBytes message, const Table& table) noexcept {
    const Header header = load<Header>(message.data());
    const std::byte* const root = message.data() + sizeof(Header);
    return root_end(table) + sound_bytes(message.data(), header.used, root, 1, table, NO_KEY) + header.dead == header.used &&
           std::uint64_t{header.free} * BLOCK_ALIGN < header.used;
}

XBUFFER_COLD bool has_padding(const Type& type) noexcept {
    bool found = type.kind == Kind::record && padded_field(type) != type.count;
    for (std::uint32_t i = 0; type.kind == Kind::record && i != type.count && !found; ++i) {
        found = has_padding(*type.fields[i].type);
    }
    return found || (type.has_element() && has_padding(*type.element)) || (type.has_value() && has_padding(*type.value));
}

}  // namespace xbuffer::image
