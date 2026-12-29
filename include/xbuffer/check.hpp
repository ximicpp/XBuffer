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

// The bytes behind the end of a content, up to the next multiple of 8. There is at least one byte of content.
XBUFFER_INLINE std::uint64_t behind(const std::byte* content, std::uint64_t bytes) noexcept {
    return load<std::uint64_t>(content + round_up(bytes) - 8) & ~(~std::uint64_t{0} >> 8 * ((0 - bytes) & 7));
}
XBUFFER_NOINLINE std::uint64_t check_flags(const std::byte* value, const Table& table) noexcept {
    std::uint64_t bad = 0;
    for (const Flag *flag = table.flags, *const end = flag + table.flag_count; flag != end; ++flag) {
        const std::byte* const at = value + flag->offset;
        for (std::uint32_t i = 0; i != flag->count; ++i) {
            bad |= load<std::uint8_t>(at + i) & 0xfeu;
        }
        for (std::uint32_t i = 0; i != flag->rest; ++i) {
            bad |= load<std::uint8_t>(at + 1 + i);
        }
        if (flag->value != 0 && load<std::uint8_t>(at) == 0) {
            for (std::uint32_t i = 0; i != flag->value; ++i) {
                bad |= load<std::uint8_t>(at - flag->value + i);
            }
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

// The text whose handle says that its block is the next one. `at` and `bad` are those of the check, in registers: a walk over short
// texts changes them all the time.
XBUFFER_INLINE bool check_text(const Check& check, std::uint32_t size, std::uint64_t& at, std::uint64_t& bad) noexcept {
    const std::uint64_t bytes = round_up(size);
    if (bytes - 1 >= check.end - at) {   // more than there are, or none
        return false;
    }
    bad |= behind(check.message + at, size) | (size <= LENGTH_IN_PLACE);
    at += bytes;
    return true;
}
// A handle that is not what it has to be.
XBUFFER_NOINLINE bool refuse(Check& check, std::uint64_t word, std::uint64_t bad) noexcept {
    const std::uint64_t place = (word & 0xffff'ffff) - sizeof(Room);
    check.room = (word & 7) == 0 && place - check.blocks < check.end - check.blocks;
    check.bad = bad;
    return false;
}

// Everything goes through these two: the containers in `count` values, and the block of a list or a map, which stands where it has
// to, with all that is below it. False: a block is not where it has to be. The second is on its own because most containers in a
// message are texts, and a loop over them needs few registers.
bool check_values(Check& check, const std::byte* value, std::uint32_t count, const Table& table) noexcept;

// Values with one text and nothing else to look at: texts, and records with a name.
XBUFFER_NOINLINE bool check_texts(Check& check, const std::byte* handle, std::uint32_t count, std::uint32_t stride) noexcept {
    std::uint64_t at = check.at;
    std::uint64_t bad = check.bad;
    for (; count != 0; --count, handle += stride) {
        const std::uint64_t word = load<std::uint64_t>(handle);
        if ((word & 3) == 2) {
            bad |= check_text_in_place(word);
        } else if (static_cast<std::uint32_t>(word) == (at | EXACT)) {
            if (!check_text(check, static_cast<std::uint32_t>(word >> 32), at, bad)) {
                return false;
            }
        } else if (word != 0) {
            return refuse(check, word, bad);
        }
    }
    check.at = at;
    check.bad = bad;
    return true;
}
XBUFFER_INLINE bool check_below(Check& check, const std::byte* values, std::uint32_t count, const Table& table) noexcept {
    if (table.slot_count == 1 && table.flag_count == 0 && table.slots->contents.kind == Kind::string) {
        return check_texts(check, values + table.slots->offset, count, table.size);
    }
    return table.slot_count + table.flag_count == 0 || check_values(check, values, count, table);
}
XBUFFER_NOINLINE bool check_block(Check& check, const Contents& contents, std::uint32_t size) noexcept {
    const std::byte* const content = check.message + check.at;
    const std::uint64_t left = check.end - check.at;
    if (contents.kind != Kind::map) {
        const std::uint64_t used = std::uint64_t{size} * contents.stride;
        const std::uint64_t bytes = round_up(used);
        if (bytes - 1 >= left) {   // more than there are, or none
            return false;
        }
        check.at += bytes;
        check.bad |= behind(content, used);
        return check_below(check, content, size, *contents.element);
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
        if (!check_below(check, content, size, *contents.element)) {
            return false;
        }
        if (check.bad == 0) {   // or a text can lie anywhere
            check.bad = !texts_ascend(check.message, content, size);
        }
    } else {
        check.bad |= !keys_ascend(*contents.key, content, size);
    }
    return check_below(check, values, size, *contents.value);
}
XBUFFER_NOINLINE bool check_values(Check& check, const std::byte* value, std::uint32_t count, const Table& table) noexcept {
    const Slot* const slots_end = table.slots + table.slot_count;
    std::uint64_t at = check.at;
    std::uint64_t bad = check.bad;
    for (; count != 0; --count, value += table.size) {
        if (table.flag_count != 0) {
            bad |= check_flags(value, table);
        }
        for (const Slot* slot = table.slots; slot != slots_end; ++slot) {
            const Contents& contents = slot->contents;
            const std::uint64_t word = load<std::uint64_t>(value + slot->offset);
            const std::uint32_t size = static_cast<std::uint32_t>(word >> 32);
            if (static_cast<std::uint32_t>(word) == (at | EXACT)) {
                if (contents.kind == Kind::string) [[likely]] {
                    if (!check_text(check, size, at, bad)) {
                        return false;
                    }
                    continue;
                }
                check.at = at;
                check.bad = bad;
                if (!check_block(check, contents, size)) {
                    return false;
                }
                at = check.at;
                bad = check.bad;
            } else if (word != 0) {
                if (contents.kind != Kind::string || (word & 3) != 2) {
                    return refuse(check, word, bad);
                }
                bad |= check_text_in_place(word);
            }
        }
    }
    check.at = at;
    check.bad = bad;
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
