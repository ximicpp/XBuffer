// Is a message that anybody can have written what pack() writes? And for one that is only read: does everything that a program can
// reach lie inside of it? Both go along the table of the type and take no memory.
#pragma once

#include <xbuffer/config.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/keys.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/message.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/status.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace xbuffer::image {

// ---------------------------------------------------------------- the order of the keys, by their description

template <class I>
int compare_numbers(const std::byte* a, const std::byte* b) noexcept {
    const I x = load<I>(a);
    const I y = load<I>(b);
    return (x > y) - (x < y);
}
// Calls f<I>() for the type of the numbers that this one holds.
template <class F>
XBUFFER_INLINE auto with_integer(const Type& number, F f) noexcept {
    const bool negative = is_signed(number);
    switch (number.size) {
    case 1:
        return negative ? f.template operator()<std::int8_t>() : f.template operator()<std::uint8_t>();
    case 2:
        return negative ? f.template operator()<std::int16_t>() : f.template operator()<std::uint16_t>();
    case 4:
        return negative ? f.template operator()<std::int32_t>() : f.template operator()<std::uint32_t>();
    default:
        return negative ? f.template operator()<std::int64_t>() : f.template operator()<std::uint64_t>();
    }
}
XBUFFER_NOINLINE int compare_any_keys(const Type& key, const std::byte* a, const std::byte* b) noexcept {
    if (key.kind != Kind::record) {
        return with_integer(key, [&]<class I>() { return compare_numbers<I>(a, b); });
    }
    for (std::uint32_t i = 0; i != key.count; ++i) {
        const Field& field = key.fields[i];
        if (const int order = compare_any_keys(*field.type, a + field.offset, b + field.offset); order != 0) {
            return order;
        }
    }
    return 0;
}
// Not for strings.
XBUFFER_NOINLINE bool keys_ascend(const Type& key, const std::byte* first, std::uint32_t count) noexcept {
    if (key.kind != Kind::record) {
        return with_integer(key, [&]<class I>() { return ascending_numbers<I>(first, count, sizeof(I)); });
    }
    for (; --count != 0; first += key.size) {
        if (compare_any_keys(key, first, first + key.size) >= 0) {
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------- is it what pack() writes?

// Every block stands where pack() puts it. So the handle of a container has one right value, and one comparison shows that the
// block is there, inside the message, and apart from all others.
struct Check {
    const std::byte* message;
    std::uint64_t blocks;    // where the first block can be
    std::uint64_t end;       // the size of the message
    std::uint64_t at;        // where the next block has to be
    std::uint64_t bad = 0;   // not 0: a byte has a value that pack() does not write
    bool room = false;       // the check has ended at a block with room: the sender has sent an image
};

// The bytes behind the end of a content, up to the next multiple of 8.
XBUFFER_INLINE std::uint64_t behind(const std::byte* content, std::uint64_t bytes) noexcept {
    const std::uint64_t rest = -bytes & 7;
    return rest != 0 ? load<std::uint64_t>(content + bytes + rest - 8) >> (64 - 8 * rest) : 0;
}
XBUFFER_INLINE std::uint64_t check_flag(const std::byte* element, const Flag& flag) noexcept {
    std::uint64_t bad = 0;
    const std::byte* const at = element + flag.offset;
    for (std::uint32_t i = 0; i != flag.count; ++i) {
        bad |= load<std::uint8_t>(at + i) & 0xfeu;
    }
    for (std::uint32_t i = 0; i != flag.rest; ++i) {
        bad |= load<std::uint8_t>(at + 1 + i);
    }
    if (flag.value != 0 && load<std::uint8_t>(at) == 0) {
        for (std::uint32_t i = 0; i != flag.value; ++i) {
            bad |= load<std::uint8_t>(at - flag.value + i);
        }
    }
    return bad;
}
// A text of 1 to 7 bytes in its handle.
XBUFFER_INLINE std::uint64_t check_text_in_place(std::uint64_t word) noexcept {
    const std::uint32_t length = static_cast<std::uint32_t>(word >> 2 & 0x3f);
    return length - 1 < LENGTH_IN_PLACE ? word >> 8 * length >> 8 : 1;
}
// The keys are texts, and all of them are known to lie inside the message.
XBUFFER_NOINLINE bool texts_ascend(const std::byte* message, const std::byte* first, std::uint32_t count) noexcept {
    const auto text_at = [&](std::uint32_t i) -> std::string_view {
        const std::byte* const place = first + std::size_t{i} * sizeof(Handle);   // which can be any address
        const Handle text = load<Handle>(place);
        return text.in_place() ? std::string_view(reinterpret_cast<const char*>(place + 1), text.length_in_place())
                               : std::string_view(reinterpret_cast<const char*>(message + text.content()), text.size);
    };
    std::string_view before = text_at(0);
    for (std::uint32_t i = 1; i != count; ++i) {
        const std::string_view next = text_at(i);
        if (compare_texts(before, next) >= 0) {
            return false;
        }
        before = next;
    }
    return true;
}

// `count` values, and all that is below them. False: a block is not where it has to be.
XBUFFER_NOINLINE bool check_values(Check& check, const std::byte* value, std::uint32_t count, const Table& table) noexcept {
    const Slot* const slots_end = table.slots + table.slot_count;
    for (; count != 0; --count, value += table.size) {
        for (std::uint32_t i = 0; i != table.flag_count; ++i) {
            check.bad |= check_flag(value, table.flags[i]);
        }
        for (const Slot* slot = table.slots; slot != slots_end; ++slot) {
            const Contents& contents = slot->contents;
            const std::uint64_t word = load<std::uint64_t>(value + slot->offset);
            const std::uint32_t size = static_cast<std::uint32_t>(word >> 32);
            if (static_cast<std::uint32_t>(word) != (check.at | EXACT)) {
                if (word == 0) {
                    continue;
                }
                if (contents.kind == Kind::string && (word & 3) == 2) {
                    check.bad |= check_text_in_place(word);
                    continue;
                }
                const std::uint64_t place = (word & 0xffff'ffff) - sizeof(Room);
                check.room = (word & 7) == 0 && place - check.blocks < check.end - check.blocks;
                return false;
            }
            const std::byte* const content = check.message + check.at;
            const std::uint64_t left = check.end - check.at;
            if (contents.kind != Kind::map) {
                const std::uint64_t used = std::uint64_t{size} * contents.stride;
                const std::uint64_t bytes = round_up(used);
                if (bytes - 1 >= left) {   // more than there are, or none
                    return false;
                }
                check.at += bytes;
                check.bad |= behind(content, used) | (contents.kind == Kind::string && size <= LENGTH_IN_PLACE);
                if (contents.element->slot_count + contents.element->flag_count != 0 &&
                    !check_values(check, content, size, *contents.element)) {
                    return false;
                }
                continue;
            }
            const MapShape& shape = contents.map;
            const std::uint64_t bytes = shape.bytes(size, false);
            if (bytes - 1 >= left) {
                return false;
            }
            check.at += bytes;
            const std::byte* const values = content + shape.places(size);
            check.bad |= behind(content, std::uint64_t{size} * shape.key) | behind(values, std::uint64_t{size} * shape.value);
            if (contents.key->kind == Kind::string) {
                if (!check_values(check, content, size, *contents.element)) {
                    return false;
                }
                if (check.bad == 0) {   // or a text can lie anywhere
                    check.bad = !texts_ascend(check.message, content, size);
                }
            } else {
                check.bad |= !keys_ascend(*contents.key, content, size);
            }
            if (contents.value->slot_count + contents.value->flag_count != 0 && !check_values(check, values, size, *contents.value)) {
                return false;
            }
        }
    }
    return true;
}

// Step 6: an image is not taken.
XBUFFER_INLINE bool may_be_compact(const Header& header) noexcept { return (header.flags & CLEAN) != 0 && header.dead == 0; }

XBUFFER_NOINLINE XErrc inspect_content(XBytes message, const Table& table) noexcept {
    const Header header = load<Header>(message.data());
    if (!may_be_compact(header)) {
        return XErrc::not_compact;
    }
    const std::byte* const root = message.data() + sizeof(Header);
    Check check{message.data(), root_end(table), message.size(), root_end(table)};
    check.bad = (std::uint64_t{header.flags} - CLEAN) | header.free | header.reserved | behind(root, table.size);
    if (!check_values(check, root, 1, table)) {
        return check.room && check.bad == 0 ? XErrc::not_compact : XErrc::damaged;
    }
    return check.at == check.end && check.bad == 0 ? XErrc::ok : XErrc::damaged;
}

// ---------------------------------------------------------------- can it be read?

// Blocks may share bytes here, and keys may stand in any order, in which find() can miss. But all blocks together are not larger
// than the message, so no walk through the content is longer than it either.
struct Reach {
    const std::byte* message;
    std::uint64_t end;
    std::uint64_t sum = 0;   // the bytes of the blocks so far
    bool room = false;       // see Check
};
XBUFFER_NOINLINE bool reach_values(Reach& reach, const std::byte* value, std::uint32_t count, const Table& table) noexcept {
    const Slot* const slots_end = table.slots + table.slot_count;
    for (; count != 0; --count, value += table.size) {
        for (std::uint32_t i = 0; i != table.flag_count; ++i) {
            for (std::uint32_t k = 0; k != table.flags[i].count; ++k) {
                if (load<std::uint8_t>(value + table.flags[i].offset + k) > 1) {
                    return false;
                }
            }
        }
        for (const Slot* slot = table.slots; slot != slots_end; ++slot) {
            const Contents& contents = slot->contents;
            const std::uint64_t word = load<std::uint64_t>(value + slot->offset);
            if (word == 0) {
                continue;
            }
            if (contents.kind == Kind::string && (word & 3) == 2) {
                if ((word & 0xff) >> 2 > LENGTH_IN_PLACE) {
                    return false;
                }
                continue;
            }
            const std::uint32_t size = static_cast<std::uint32_t>(word >> 32);
            const std::uint64_t at = word & 0xffff'fff8;
            const std::uint64_t bytes = bytes_for(contents, size, false);
            if ((word & 7) != EXACT || at >= reach.end || bytes - 1 >= reach.end - at) {
                reach.room = (word & 7) == 0 && at < reach.end;
                return false;
            }
            reach.sum += bytes;
            if (reach.sum > reach.end) {
                return false;
            }
            const std::byte* const content = reach.message + at;
            if (contents.element->slot_count + contents.element->flag_count != 0 &&
                !reach_values(reach, content, size, *contents.element)) {
                return false;
            }
            if (contents.kind == Kind::map && contents.value->slot_count + contents.value->flag_count != 0 &&
                !reach_values(reach, content + contents.map.places(size), size, *contents.value)) {
                return false;
            }
        }
    }
    return true;
}
XBUFFER_NOINLINE XErrc inspect_reach(XBytes message, const Table& table) noexcept {
    if (!may_be_compact(load<Header>(message.data()))) {
        return XErrc::not_compact;
    }
    Reach reach{message.data(), message.size()};
    if (reach_values(reach, message.data() + sizeof(Header), 1, table)) {
        return XErrc::ok;
    }
    return reach.room ? XErrc::not_compact : XErrc::damaged;
}

}  // namespace xbuffer::image
