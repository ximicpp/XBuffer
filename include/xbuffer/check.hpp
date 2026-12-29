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
#include <utility>

namespace xbuffer::image {

// ---------------------------------------------------------------- is it what pack() writes?

// Every block stands where pack() puts it. So the handle of a container has one right value, and one comparison shows that the
// block is there, inside the message, and apart from all others.
struct Check {
    const std::byte* message;
    std::uint64_t at;        // where the next block has to be
    std::uint64_t blocks;    // where the first block can be. Between two that are often written: GCC would load both with one
    std::uint64_t end;       // the size of the message            instruction, which has to wait for the writes
    std::uint64_t bad = 0;   // not 0: a byte has a value that pack() does not write
    bool room = false;       // the check has ended at a block with room: the sender has sent an image
};

// The bytes behind the end of a content, up to the next multiple of 8. There is at least one byte of content.
XBUFFER_INLINE std::uint64_t behind(const std::byte* content, std::uint64_t bytes) noexcept {
    return load<std::uint64_t>(content + round_up(bytes) - 8) >> 1 >> (8 * bytes - 1) % 64;   // by 64 if there are none behind it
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

// Where the check is and what it has found so far, in registers: a walk over short texts changes both all the time.
struct Spot {
    std::uint64_t at;
    std::uint64_t bad;

    explicit Spot(const Check& check) noexcept : at(check.at), bad(check.bad) {}
    void put_back(Check& check) const noexcept {
        check.at = at;
        check.bad = bad;
    }
};
// A handle that is not what it has to be.
XBUFFER_NOINLINE bool refuse(Check& check, std::uint64_t word, std::uint64_t bad) noexcept {
    const std::uint64_t place = (word & 0xffff'ffff) - sizeof(Room);
    check.room = (word & 7) == 0 && place - check.blocks < check.end - check.blocks;
    check.bad = bad;
    return false;
}

// Everything goes through these three: the containers in `count` values, one container, and the block of a list or a map, which
// stands where it has to, with all that is below it. False: a block is not where it has to be.
//
// KNOWN is the table if the compiler knows it. Then the loop over the containers and all questions about them are gone from the
// code. It is null for the types of other languages, and for tables with very many containers.
template <const Table* KNOWN>
inline constexpr bool IS_KNOWN = KNOWN->slot_count <= MANY;   // to GCC with -fsanitize=undefined `KNOWN != nullptr` is no constant
template <>
inline constexpr bool IS_KNOWN<nullptr> = false;
template <const Table* KNOWN>
bool check_values(Check& check, const std::byte* value, std::uint32_t count, const Table& table) noexcept;

template <const Table* KNOWN>
XBUFFER_INLINE bool check_below(Check& check, const std::byte* values, std::uint32_t count, const Table& table) noexcept {
    return table.slot_count + table.flag_count == 0 || check_values<IS_KNOWN<KNOWN> ? KNOWN : nullptr>(check, values, count, table);
}
template <const Table* ELEMENT, const Table* VALUE>
bool check_block(Check& check, const Contents& contents, std::uint32_t size) noexcept {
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
        return check_below<ELEMENT>(check, content, size, *contents.element);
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
        if (!check_below<ELEMENT>(check, content, size, *contents.element)) {
            return false;
        }
        if (check.bad == 0) {   // or a text can lie anywhere
            check.bad = !texts_ascend(check.message, content, size);
        }
    } else {
        check.bad |= !keys_ascend(*contents.key, content, size);
    }
    return check_below<VALUE>(check, values, size, *contents.value);
}
template <const Table* ELEMENT, const Table* VALUE>
XBUFFER_INLINE bool check_container(Check& check, Spot& spot, const std::byte* value, const Slot& slot) noexcept {
    const Contents& contents = slot.contents;
    const std::uint64_t word = load<std::uint64_t>(value + slot.offset);
    const std::uint32_t size = static_cast<std::uint32_t>(word >> 32);
    if (static_cast<std::uint32_t>(word) == (spot.at | EXACT)) [[likely]] {
        if (contents.least == 0) {
            spot.put_back(check);
            const bool fine = check_block<ELEMENT, VALUE>(check, contents, size);
            spot = Spot(check);
            return fine;
        }
        const std::uint64_t used = std::uint64_t{size} * contents.stride;
        const std::uint64_t bytes = round_up(used);
        if (bytes - 1 >= check.end - spot.at) {
            return false;
        }
        spot.bad |= behind(check.message + spot.at, used) | (used < contents.least);
        spot.at += bytes;
        return true;
    }
    if (contents.kind == Kind::string && (word & 3) == 2) {
        spot.bad |= check_text_in_place(word);
        return true;
    }
    return word == 0 || refuse(check, word, spot.bad);
}
template <const Table* KNOWN>
bool check_values(Check& check, const std::byte* value, std::uint32_t count, const Table& table) noexcept {
    Spot spot(check);
    for (; count != 0; --count, value += table.size) {
        if (table.flag_count != 0) {
            spot.bad |= check_flags(value, table);
        }
        bool fine = true;
        if constexpr (IS_KNOWN<KNOWN>) {
            fine = [&]<std::size_t... I>(std::index_sequence<I...>) XBUFFER_INLINE_LAMBDA {
                constexpr const Slot* SLOTS = KNOWN->slots;   // MSVC 19.44 cannot use KNOWN in the next line
                return (check_container<SLOTS[I].contents.element, SLOTS[I].contents.value>(check, spot, value, SLOTS[I]) && ...);
            }(std::make_index_sequence<KNOWN->slot_count>{});
        } else {
            for (const Slot *slot = table.slots, *const end = slot + table.slot_count; fine && slot != end; ++slot) {
                fine = check_container<nullptr, nullptr>(check, spot, value, *slot);
            }
        }
        if (!fine) {
            return false;
        }
    }
    spot.put_back(check);
    return true;
}

// Step 6: an image is not taken.
XBUFFER_INLINE bool may_be_compact(const Header& header) noexcept { return (header.flags & CLEAN) != 0 && header.dead == 0; }

template <const Table* KNOWN>
XErrc inspect_content(XBytes message, const Table& table) noexcept {
    const Header header = load<Header>(message.data());
    if (!may_be_compact(header)) {
        return XErrc::not_compact;
    }
    const std::byte* const root = message.data() + sizeof(Header);
    Check check{message.data(), root_end(table), root_end(table), message.size()};
    check.bad = (std::uint64_t{header.flags} - CLEAN) | header.free | header.reserved | behind(root, table.size);
    if (!check_values<IS_KNOWN<KNOWN> ? KNOWN : nullptr>(check, root, 1, table)) {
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
    std::uint64_t most;         // so many bytes lie behind the root
    std::uint32_t first;        // what the handle of the first block there begins with
    bool room = false;          // see Check
    std::uint64_t sum = 0;      // the bytes of the blocks so far
};
// Does the handle lead to a block of this size behind the root? In front of its end `from_there` is larger than a message can be.
XBUFFER_INLINE bool reach_block(Reach& reach, std::uint64_t word, std::uint64_t bytes) noexcept {
    const std::uint32_t from_there = static_cast<std::uint32_t>(word) - reach.first;
    if ((from_there & 7) != 0 || bytes == 0 || from_there + bytes > reach.most) [[unlikely]] {
        reach.room = (word & 7) == 0 && (word & 0xffff'fff8) < reach.end;
        return false;
    }
    return true;
}
XBUFFER_INLINE bool reach_texts(Reach& reach, const std::byte* handle, const std::byte* end, std::size_t stride) noexcept {
    std::uint64_t sum = reach.sum;
    std::uint32_t states = 0;   // 0 if all are EXACT, and 7 if there is one with room
    for (; handle < end; handle += stride) {
        const std::uint64_t word = load<std::uint64_t>(handle);
        if ((word & 3) == 2) {
            if ((word & 0xff) >> 2 > LENGTH_IN_PLACE) {
                return false;
            }
        } else if (word != 0) {
            const std::uint64_t bytes = round_up(word >> 32);
            const std::uint32_t from_there = static_cast<std::uint32_t>(word) - reach.first;
            sum += bytes;
            states |= from_there;
            if (bytes == 0 || from_there + bytes > reach.most) [[unlikely]] {
                return reach_block(reach, word, bytes);
            }
        }
    }
    reach.sum = sum;
    reach.room = (states & 7) == 7;
    return (states & 7) == 0 && sum <= reach.end;
}
// A map of an image: are its keys in their order, and what lies below its values, which can have places?
template <bool IMAGE>
bool reach_values(Reach& reach, const std::byte* value, std::uint32_t count, const Table& table) noexcept;
inline bool reach_map(Reach& reach, const std::byte* content, const Contents& contents, std::uint32_t size, const Room& room, bool has_room) noexcept {
    const MapShape& shape = contents.map;
    const std::byte* const places = has_room && room.free != 0 ? content + shape.places(room.capacity) : nullptr;
    const std::byte* const values = content + shape.values(room.capacity, has_room);
    for (std::uint32_t i = 0; i != size; ++i) {
        const std::uint32_t place = places != nullptr ? load<std::uint32_t>(places + std::size_t{i} * 4) : i * shape.value;
        if (place % shape.value != 0 || place / shape.value >= room.capacity || !reach_values<true>(reach, values + place, 1, *contents.value)) {
            return false;
        }
    }
    return (places == nullptr || shape.stays) && (size == 0 || (contents.key->kind == Kind::string ? texts_ascend(reach.message, content, size)
                                                                                                   : keys_ascend(*contents.key, content, size)));
}
// `count` values, and all that is below them, field by field. An IMAGE comes from our own servers: its blocks can have room and
// stand in any order.
template <bool IMAGE>
XBUFFER_NOINLINE bool reach_values(Reach& reach, const std::byte* value, std::uint32_t count, const Table& table) noexcept {
    const std::byte* const end = value + std::size_t{count} * table.size;
    for (std::uint32_t i = 0; i != table.flag_count; ++i) {
        const Flag& flag = table.flags[i];
        for (const std::byte* at = value + flag.offset; at < end; at += table.size) {
            for (std::uint32_t k = 0; k != flag.count; ++k) {
                if (load<std::uint8_t>(at + k) > 1) {
                    return false;
                }
            }
        }
    }
    for (const Slot *slot = table.slots, *const slots_end = slot + table.slot_count; slot != slots_end; ++slot) {
        const Contents& contents = slot->contents;
        const std::byte* handle = value + slot->offset;
        if (!IMAGE && contents.kind == Kind::string) {
            if (!reach_texts(reach, handle, end, table.size)) {
                return false;
            }
            continue;
        }
        for (; handle < end; handle += table.size) {
            std::uint64_t word = load<std::uint64_t>(handle);
            if (word == 0 || (IMAGE && contents.kind == Kind::string && (word & 3) == 2 && check_text_in_place(word) == 0)) {
                continue;
            }
            const std::uint32_t size = static_cast<std::uint32_t>(word >> 32);
            const std::uint64_t at = word & 0xffff'fff8;
            const std::byte* const content = reach.message + at;
            Room room{size, 0};
            const bool has_room = IMAGE && (word & 7) == 0;
            if (has_room && at >= reach.first - EXACT + sizeof(Room) && at < reach.end) {
                room = load<Room>(content - sizeof(Room));
                reach.sum += sizeof(Room);
                word |= EXACT;
            }
            const std::uint64_t bytes = bytes_for(contents, room.capacity, has_room);
            reach.sum += bytes;
            if (!reach_block(reach, word, bytes) || reach.sum > reach.end || (IMAGE && size > room.capacity)) {
                return false;
            }
            if (contents.element->slot_count + contents.element->flag_count != 0 &&
                !reach_values<IMAGE>(reach, content, size, *contents.element)) {
                return false;
            }
            if constexpr (IMAGE) {
                if (contents.kind == Kind::map && !reach_map(reach, content, contents, size, room, has_room)) {
                    return false;
                }
            } else if (contents.kind == Kind::map && contents.value->slot_count + contents.value->flag_count != 0 &&
                !reach_values<false>(reach, content + contents.map.places(size), size, *contents.value)) {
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
    Reach reach{message.data(), message.size(), message.size() - root_end(table), root_end(table) | EXACT};
    if (reach_values<false>(reach, message.data() + sizeof(Header), 1, table)) {
        return XErrc::ok;
    }
    return reach.room ? XErrc::not_compact : XErrc::damaged;
}
// A trusted link carries images. In a debug build a receiver goes through them all the same.
XBUFFER_COLD bool is_sound(XBytes message, const Table& table) noexcept {
    Reach reach{message.data(), message.size(), message.size() - root_end(table), root_end(table) | EXACT};
    return reach_values<true>(reach, message.data() + sizeof(Header), 1, table);
}

}  // namespace xbuffer::image
