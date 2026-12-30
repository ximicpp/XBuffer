// The walks over the content of a message along its table: pack() writes it in order, inspect() accepts exactly what pack()
// writes. Neither takes memory.
#pragma once

#include <array>
#include <xbuffer/format.hpp>
#include <xbuffer/keys.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/status.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace xbuffer::image {

// ---------------------------------------------------------------- pack

// compact: nothing but the content, and only one way to write it. growing: for a buffer that is changed further; what has
// grown before keeps some room, so that the next elements do not need a new block at once.
enum class Form { compact, growing };

// wide: the output is one new piece of memory, written from front to back, and COPY_SLACK bytes behind it and behind the
// source can be touched. tight: nothing is touched but the content.
enum class Copies { wide, tight };

// 1 to SHORT_COPY bytes. The places can overlap: all is read before any of it is written.
constexpr std::uint32_t SHORT_COPY = 64;
using Pair = std::array<std::uint64_t, 2>;   // GCC guards the stack of a function that copies larger ones
template <class Part>
XBUFFER_INLINE void copy_both_ends(std::byte* to, const std::byte* from, std::size_t size) noexcept {
    const Part a = load<Part>(from);
    const Part b = load<Part>(from + size - sizeof(Part));
    store(to, a);
    store(to + size - sizeof(Part), b);
}
XBUFFER_INLINE void copy_short(std::byte* to, const std::byte* from, std::size_t size) noexcept {
    if (size > 32) {
        const Pair b = load<Pair>(from + 16);
        const Pair c = load<Pair>(from + size - 32);
        copy_both_ends<Pair>(to, from, size);
        store(to + 16, b);
        store(to + size - 32, c);
    } else if (size > 16) {
        copy_both_ends<Pair>(to, from, size);
    } else if (size >= 8) {
        copy_both_ends<std::uint64_t>(to, from, size);
    } else if (size >= 4) {
        copy_both_ends<std::uint32_t>(to, from, size);
    } else {
        const std::byte middle = from[size / 2];
        copy_both_ends<std::byte>(to, from, size);
        to[size / 2] = middle;
    }
}

// Bytes of a block, a multiple of 8 and not 0.
template <Copies COPIES>
XBUFFER_INLINE void copy_block(std::byte* to, const std::byte* from, std::uint64_t bytes, std::uint64_t content) noexcept {
    if constexpr (COPIES == Copies::wide) {
        if (bytes <= COPY_SLACK) [[likely]] {
            std::memcpy(to, from, COPY_SLACK);
        } else {
            std::memcpy(to, from, static_cast<std::size_t>(bytes));
        }
        // From the source: what was just copied to `to` may still be on its way there.
        store(to + bytes - 8, load<std::uint64_t>(from + bytes - 8) & ~last_bytes(bytes - content));
    } else {
        store(to + bytes - 8, std::uint64_t{0});
        if (content <= SHORT_COPY) [[likely]] {
            copy_short(to, from, static_cast<std::size_t>(content));
        } else {
            std::memcpy(to, from, static_cast<std::size_t>(content));
        }
    }
}

// Up to 7 characters as a word that is stored as it is; the bytes behind them are 0.
XBUFFER_INLINE std::uint64_t word_of_text(const char* text, std::uint32_t length) noexcept {
    if constexpr (std::endian::native != std::endian::little) {
        std::uint64_t word = 0;
        std::memcpy(&word, text, length);
        return word;
    }
    const std::byte* const from = reinterpret_cast<const std::byte*>(text);
    if (length >= 4) {
        return load<std::uint32_t>(from) | std::uint64_t{load<std::uint32_t>(from + length - 4)} << 8 * (length - 4);
    }
    if (length != 0) {
        return load<std::uint8_t>(from) | std::uint64_t{load<std::uint8_t>(from + length / 2)} << 8 * (length / 2) |
               std::uint64_t{load<std::uint8_t>(from + length - 1)} << 8 * (length - 1);
    }
    return 0;
}

// The head of a string of 1 to INLINE_LENGTH characters.
XBUFFER_INLINE Head inline_head(const char* text, std::uint32_t length) noexcept {
    const std::uint32_t first = static_cast<std::uint32_t>(State::inline_string) | length << 2;
    if constexpr (std::endian::native != std::endian::little) {
        std::byte bytes[sizeof(Head)]{static_cast<std::byte>(first)};
        std::memcpy(bytes + 1, text, length);
        return load<Head>(bytes);
    }
    // In registers: reading back single bytes that were just written takes longer than all the rest.
    std::uint64_t start;
    std::uint64_t rest = 0;
    if (length >= 8) {
        const std::byte* const from = reinterpret_cast<const std::byte*>(text);
        start = load<std::uint64_t>(from);
        rest = load<std::uint64_t>(from + length - 8) >> 8 * (15 - length) >> 8;
    } else {
        start = word_of_text(text, length);
    }
    Head head;
    head.set_word(first | start << 8);
    head.size = static_cast<std::uint32_t>(start >> 56 | rest << 8);
    return head;
}

// Room behind `size` elements in the growing form, in elements; for a string in bytes. 0: a block of exact size.
constexpr std::uint32_t MIN_BYTES_WITH_ROOM = 64;
constexpr std::uint32_t MIN_BYTES_FOR_DOUBLE = 4096;
inline std::uint32_t growing_capacity(const Slot& slot, std::uint32_t size, std::uint32_t capacity) noexcept {
    // What has grown keeps its room, up to half its size, and a long list up to its size. Taking all of it away would make the
    // next change grow it again, which leaves a free block behind, which soon calls for the next tidying up. All others get
    // none, also a list that is full: the room travels with the message, and most lists of a message that came from elsewhere
    // or was filled once never change.
    const std::uint64_t bytes = std::uint64_t{size} * slot.stride;
    if (capacity == 0 || (slot.text == 0 && (capacity == size || bytes < MIN_BYTES_WITH_ROOM))) {
        return 0;
    }
    const std::uint64_t least = std::uint64_t{size} + (slot.text != 0 ? 1 : size / 8);
    const std::uint64_t most = std::uint64_t{size} + (slot.text == 0 && bytes >= MIN_BYTES_FOR_DOUBLE ? size : size / 2);
    std::uint64_t kept = capacity < most ? capacity : most;
    kept = kept > least ? kept : least;
    return static_cast<std::uint32_t>(slot.text != 0 ? round_up(kept) : kept);
}

// The entries of a map that has signposts, with all that is below them: like copy_block() and pack_below(), but one by one in
// the order of their keys. `capacity` is that of the new block, whose signposts follow from it; 0 if it has none.
template <Form FORM, Copies COPIES>
std::byte* pack_signed(const std::byte* data, std::byte* block, std::uint32_t size, const Table& entry, std::uint32_t capacity,
                       std::byte* out, const std::byte* end) noexcept;

// The elements were copied from `from` to `to`, byte for byte. Gives each container in them a block of its own at `out`, in
// the order of the fields, each followed by the blocks of its own elements. Returns the end of the last one. A tight copy stops
// at `end` and returns null if there is more.
template <Form FORM, Copies COPIES>
std::byte* pack_below(const std::byte* from, std::byte* to, std::uint32_t count, const Table& table, std::byte* out,
                      const std::byte* end = nullptr) noexcept {
    const Slot* const slots = table.slots;
    const Slot* const slots_end = slots + table.slot_count;
    for (; count != 0; --count, from += table.size, to += table.size) {
        for (const Slot* slot = slots; slot != slots_end; ++slot) {
            const Head& source = *object_at<Head>(from + slot->offset);
            std::byte* const target = to + slot->offset;
            const State state = source.state();
            if (state == State::inline_string) {
                continue;   // it came along with its record
            }
            const std::uint32_t size = source.size;
            if (size <= (FORM == Form::compact ? INLINE_LENGTH * slot->text : 0)) [[unlikely]] {
                store(target, size == 0 ? Head{} : inline_head(reinterpret_cast<const char*>(source.data()), size));
                continue;
            }
            const std::byte* const data = source.data();
            const std::uint64_t content = std::uint64_t{size} * slot->stride;
            const std::uint64_t bytes = round_up(content + slot->text);
            const bool signed_order = state == State::roomy && has_signs_at(data);
            std::uint32_t capacity = 0;
            if constexpr (FORM == Form::growing) {
                capacity = growing_capacity(*slot, size, state == State::roomy ? room_at(data) : 0);
            }
            if (COPIES == Copies::tight && bytes > static_cast<std::size_t>(end - out)) [[unlikely]] {
                return nullptr;
            }
            const std::uint64_t signs = capacity != 0 && signed_order ? front_size(capacity, slot->element->signpost) : 0;
            std::byte* const block = out + signs + (capacity != 0 ? sizeof(Room) : 0);
            if (!signed_order) [[likely]] {
                copy_block<COPIES>(block, data, bytes, content);
            }
            out = block + bytes;
            if (capacity != 0) {
                const std::uint64_t room = round_up(std::uint64_t{capacity} * slot->stride);
                std::memset(out, 0, static_cast<std::size_t>(room - bytes));
                out = block + room;
                set_room(block, capacity, static_cast<std::uint32_t>(signs) | (signed_order ? IN_USE : 0));
            }
            Head::store_word(target, Head::word_of(static_cast<std::uint64_t>(block - target),
                                                   capacity != 0 ? State::roomy : State::exact));
            if (!slot->plain) {
                out = !signed_order ? pack_below<FORM, COPIES>(data, block, size, *slot->element, out, end)
                                 : pack_signed<FORM, COPIES>(data, block, size, *slot->element, capacity, out, end);
                if (COPIES == Copies::tight && out == nullptr) [[unlikely]] {
                    return nullptr;
                }
            }
        }
    }
    return out;
}

template <Form FORM, Copies COPIES>
XBUFFER_NOINLINE std::byte* pack_signed(const std::byte* data, std::byte* block, std::uint32_t size, const Table& entry,
                                        std::uint32_t capacity, std::byte* out, const std::byte* end) noexcept {
    const std::uint32_t signpost = entry.signpost;
    const std::byte* sign = signpost_at(data, 0, signpost);
    std::byte* new_sign = signpost_at(block, 0, signpost);
    std::byte* to = block;
    store(block + round_up(std::uint64_t{size} * entry.size) - 8, std::uint64_t{0});
    if (capacity != 0) {
        const std::size_t used = std::size_t{size} * signpost;
        const std::size_t front = static_cast<std::size_t>(front_size(capacity, signpost));
        std::memset(new_sign + signpost - front, 0, front - used);
        std::memcpy(new_sign + signpost - used, signpost_at(data, size - 1, signpost), used);
    }
    for (std::uint32_t i = 0; i != size && (COPIES == Copies::wide || out != nullptr); ++i) {
        const std::byte* const from = data + entry_of(sign, signpost);
        std::memcpy(to, from, entry.size);
        out = pack_below<FORM, COPIES>(from, to, 1, entry, out, end);
        if (capacity != 0) {
            set_entry(new_sign, signpost, static_cast<std::uint32_t>(to - block));
            new_sign -= signpost;
        }
        sign -= signpost;
        to += entry.size;
    }
    return out;
}
// The elements of a container and all that is below them, to a block of exact size and behind it.
template <Form FORM, Copies COPIES>
std::byte* pack_elements(const Head& from, std::byte* block, const Table& element, std::uint64_t bytes, const std::byte* end) noexcept {
    const std::byte* const data = from.data();
    if (from.state() == State::roomy && has_signs_at(data)) {
        return pack_signed<FORM, COPIES>(data, block, from.size, element, 0, block + bytes, end);
    }
    copy_block<COPIES>(block, data, bytes, std::uint64_t{from.size} * element.size);
    return pack_below<FORM, COPIES>(data, block, from.size, element, block + bytes, end);
}

// What the blocks below the elements take in the compact form.
inline std::uint64_t compact_below(const std::byte* elements, std::uint32_t count, const Table& table) noexcept {
    std::uint64_t result = 0;
    for (; count != 0; --count, elements += table.size) {
        for (const Slot *slot = table.slots, *const end = slot + table.slot_count; slot != end; ++slot) {
            const Head& head = *object_at<Head>(elements + slot->offset);
            if (head.in_block() && head.size > INLINE_LENGTH * slot->text) {
                result += round_up(std::uint64_t{head.size} * slot->stride + slot->text);
                if (slot->element->slot_count != 0) {
                    result += compact_below(head.data(), head.size, *slot->element);
                }
            }
        }
    }
    return result;
}

// Writes a whole message: header, root and blocks. `root` is where the content lies now, with COPY_SLACK bytes behind it. Returns
// the size. A tight copy ends at `limit`, and the message has to fit.
template <Form FORM, Copies COPIES = Copies::wide>
std::uint32_t pack_message(const std::byte* root, std::byte* out, const Table& table, bool clean,
                           const std::byte* limit = nullptr) noexcept {
    std::byte* const to = out + sizeof(Header);
    const std::uint64_t bytes = round_up(table.size);
    copy_block<COPIES>(to, root, bytes, table.size);
    const std::byte* const end = pack_below<FORM, COPIES>(root, to, 1, table, to + bytes, limit);
    const std::uint32_t used = static_cast<std::uint32_t>(end - out);
    write_header(out, table.fingerprint, used, clean);
    return used;
}

// ---------------------------------------------------------------- inspect

// Steps 2 to 5 of the table in docs/API.md, "Receiving": all that a trusted link checks.
XBUFFER_INLINE XErrc inspect_header(XBytes message, const Table& table, std::size_t limit) noexcept {
    if (message.size() < sizeof(Header)) {
        return XErrc::damaged;
    }
    if (!has_mark(message.data()) || type_at(message.data()) != table.fingerprint) {
        return XErrc::wrong_type;
    }
    const std::uint32_t used = used_at(message.data());
    if (used != message.size() || used % BLOCK_ALIGN != 0 || used < root_end(table) || used > MAX_USED) {
        return XErrc::damaged;
    }
    return used > limit ? XErrc::over_limit : XErrc::ok;
}

// Accepts exactly the compact form: every block stands where pack() puts it. So the word of a head has one right value, and
// one comparison shows that the block is there, inside the message, and apart from all others.
struct Inspection {
    const std::byte* message;
    std::uint64_t blocks;    // where the first block can be
    std::uint64_t end;       // the size of the message
    std::uint64_t at;        // where the next block has to be
    std::uint64_t bad = 0;   // not 0: a byte has a value that pack() does not write
};

// The bits of a string without a block that have to be 0, by the bits 1 to 5 of its word: with 1 to 10 characters those behind
// them, else all. A table, because a wrong guess at the length of a text would take longer than all the rest.
struct ZeroBits {
    std::uint64_t word[32], last[32];
};
inline constexpr ZeroBits ZERO_BITS = [] {
    ZeroBits zero{};
    for (std::uint32_t i = 0; i != 32; ++i) {
        const std::uint32_t length = i % 2 != 0 && i / 2 <= INLINE_LENGTH ? i / 2 : 0;   // odd for State::inline_string
        zero.word[i] = length == 0 ? ~std::uint64_t{0} : 0xc0 | (length < 7 ? ~std::uint64_t{0} << 8 * (length + 1) : 0);
        zero.last[i] = ~std::uint64_t{0} << (length < 7 ? 0 : 8 * (length - 7));
    }
    return zero;
}();
XBUFFER_INLINE std::uint64_t inspect_inline_string(std::uint64_t word, std::uint32_t last) noexcept {
    const std::uint32_t i = static_cast<std::uint32_t>(word >> 1 & 31);
    return (word & ZERO_BITS.word[i]) | (little(last) & ZERO_BITS.last[i]);
}

// Looks at the head of a container. This decides everything about its place, and leaves the elements to the caller.
enum class Found {
    done,      // empty, or a string: there are no elements to look at
    elements,  // `size` elements at `data`, and the next block has to follow them
    stray,     // its block is somewhere else, or not all there. `bad` is not 0 if it is one with room to spare
};
// Where the Room of this head has to be, or 0 if its block has none.
XBUFFER_COLD std::uint64_t room_at(const std::byte* message, const std::byte* place, std::uint64_t word) noexcept {
    const std::uint64_t room = static_cast<std::uint64_t>(place - message) + (word & ~std::uint64_t{3}) - sizeof(Room);
    return (word & 3) == static_cast<std::uint32_t>(State::roomy) && room % BLOCK_ALIGN == 0 ? room : 0;
}
// If it lies among the blocks, which start at `blocks`, the sender has sent an image, and nothing is damaged so far.
XBUFFER_INLINE bool is_among_blocks(std::uint64_t room, std::uint64_t blocks, std::uint64_t end) noexcept {
    return room - blocks < end - blocks;
}
XBUFFER_INLINE Found inspect_head(Inspection& inspection, const Slot& slot, const std::byte* place, const std::byte*& data,
                                  std::uint32_t& size) noexcept {
    const std::uint64_t word = Head::word_at(place);
    size = Head::size_at(place);
    const std::uint64_t distance = inspection.at - static_cast<std::uint64_t>(place - inspection.message);
    if (word == Head::word_of(distance, State::exact)) [[likely]] {
        const std::uint64_t content = std::uint64_t{size} * slot.stride;
        const std::uint64_t bytes = round_up(content + slot.text);
        if (bytes > inspection.end - inspection.at || size == 0) [[unlikely]] {
            inspection.bad = 0;
            return Found::stray;
        }
        data = inspection.message + inspection.at;
        inspection.at += bytes;
        if (slot.text != 0 || slot.stride % 8 != 0) {
            inspection.bad |= tail_of(data + bytes, bytes - content);
        }
        if (slot.text != 0) {
            inspection.bad |= size <= INLINE_LENGTH;
            return Found::done;
        }
        return Found::elements;
    }
    if (slot.text != 0 && (word & 3) == static_cast<std::uint32_t>(State::inline_string)) {
        inspection.bad |= inspect_inline_string(word, size);
        return Found::done;
    }
    if ((word | size) != 0) [[unlikely]] {
        inspection.bad =
            inspection.bad == 0 && is_among_blocks(room_at(inspection.message, place, word), inspection.blocks, inspection.end);
        return Found::stray;
    }
    return Found::done;
}

XBUFFER_INLINE std::uint64_t inspect_flag(const std::byte* element, const Flag& flag) noexcept {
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
XBUFFER_INLINE std::uint64_t inspect_gap(const std::byte* element, const Gap& gap) noexcept {
    std::uint64_t bad = 0;
    for (std::uint32_t i = 0; i != gap.size; ++i) {
        bad |= load<std::uint8_t>(element + gap.offset + i);
    }
    return bad;
}

// The elements of a container for a type that the compiler knows: every step is a constant. False: a block is not where it
// has to be. KEY is the type of the keys if the elements are entries.
template <const Table& TABLE, const Type& KEY = NO_KEY>
bool inspect_elements(Inspection& outer, const std::byte* element, std::uint32_t count) noexcept;

template <const Table& TABLE, std::size_t SLOT>
XBUFFER_INLINE bool inspect_slot(Inspection& inspection, const std::byte* place) noexcept {
    constexpr Slot slot = TABLE.slots[SLOT];
    const std::byte* data;
    std::uint32_t size;
    const Found found = inspect_head(inspection, slot, place, data, size);
    if (found != Found::elements) {
        return found == Found::done;
    }
    if constexpr (slot.sorted && slot.key->kind != Kind::string) {
        inspection.bad |= !ascending_keys<*slot.key>(data, size, slot.stride);
    }
    if constexpr (!slot.plain || slot.element->gap_count != 0 || slot.element->flag_count != 0) {
        return inspect_elements<*slot.element, *slot.key>(inspection, data, size);
    }
    return true;
}

template <const Table& TABLE, std::size_t... GAP, std::size_t... FLAG>
XBUFFER_INLINE std::uint64_t inspect_bytes([[maybe_unused]] const std::byte* element, std::index_sequence<GAP...>,
                                           std::index_sequence<FLAG...>) noexcept {
    if constexpr (TABLE.flag_count > MANY) {
        std::uint64_t bad = 0;
        for (std::uint32_t i = 0; i != TABLE.gap_count; ++i) {
            bad |= inspect_gap(element, TABLE.gaps[i]);
        }
        for (std::uint32_t i = 0; i != TABLE.flag_count; ++i) {
            bad |= inspect_flag(element, TABLE.flags[i]);
        }
        return bad;
    } else {
        return (std::uint64_t{0} | ... | inspect_gap(element, TABLE.gaps[GAP])) |
               (std::uint64_t{0} | ... | inspect_flag(element, TABLE.flags[FLAG]));
    }
}
template <const Table& TABLE, std::size_t... SLOT>
XBUFFER_INLINE bool inspect_slots([[maybe_unused]] Inspection& inspection, [[maybe_unused]] const std::byte* element,
                                  std::index_sequence<SLOT...>) noexcept {
    if constexpr (TABLE.slot_count > MANY) {
        static constexpr decltype(&inspect_slot<TABLE, 0>) STEPS[]{&inspect_slot<TABLE, first_like(TABLE, SLOT)>...};
        for (std::uint32_t i = 0; i != TABLE.slot_count; ++i) {
            if (!STEPS[i](inspection, element + TABLE.slots[i].offset)) {
                return false;
            }
        }
        return true;
    } else {
        return (inspect_slot<TABLE, SLOT>(inspection, element + TABLE.slots[SLOT].offset) && ...);
    }
}

template <const Table& TABLE, const Type& KEY>
XBUFFER_INLINE bool inspect_elements(Inspection& inspection, const std::byte* element, std::uint32_t count) noexcept {
    for (std::uint32_t i = 0; i != count; ++i, element += TABLE.size) {
        inspection.bad |= inspect_bytes<TABLE>(element, std::make_index_sequence<TABLE.gap_count>{},
                                               std::make_index_sequence<TABLE.flag_count>{});
        if (!inspect_slots<TABLE>(inspection, element, std::make_index_sequence<TABLE.slot_count>{})) [[unlikely]] {
            return false;
        }
        if constexpr (KEY.kind == Kind::string) {
            // Only now is it certain that both texts are inside the message.
            if (i != 0 && inspection.bad == 0) {
                inspection.bad = compare_keys<KEY>(element - TABLE.size, element) >= 0;
            }
        }
    }
    return true;
}

// Steps 6 and 7, after inspect_header(): what an untrusted link checks in addition.
template <const Table& TABLE>
XErrc inspect_content(XBytes message) noexcept {
    const Header header = load<Header>(message.data());
    if ((header.flags & CLEAN) == 0 || header.dead != 0 || header.free != 0) {
        return XErrc::not_compact;
    }
    const std::byte* const root = message.data() + sizeof(Header);
    Inspection inspection{message.data(), root_end(TABLE), header.used, root_end(TABLE)};
    inspection.bad = (std::uint64_t{header.flags} - CLEAN) | header.reserved;
    for (std::uint64_t i = TABLE.size; i != round_up(TABLE.size); ++i) {
        inspection.bad |= load<std::uint8_t>(root + i);
    }
    if (!inspect_elements<TABLE>(inspection, root, 1)) {
        return inspection.bad != 0 ? XErrc::not_compact : XErrc::damaged;
    }
    return inspection.at == header.used && inspection.bad == 0 ? XErrc::ok : XErrc::damaged;
}

// ---------------------------------------------------------------- inspect for reading only

// Enough to read a message where it lies, whoever wrote it: all that a program can reach is inside. Unlike inspect_content()
// this lets blocks share bytes and keys stand in any order, in which find() can miss. The blocks together are not larger than
// the message, so no walk through the content is longer than it either.
struct Reach {
    const std::byte* message;
    std::uint64_t end;      // the size of the message
    std::uint64_t sum = 0;  // the bytes in blocks so far
    std::uint64_t room = 0; // of the block for which the message is refused
    std::uint64_t bad = 0;  // not 0: a head without a block is not as pack() writes it, and a copy would lead anywhere
};

template <const Table& TABLE>
bool reaches_elements(Reach& reach, const std::byte* element, std::uint32_t count) noexcept;

template <const Table& TABLE, std::size_t SLOT>
XBUFFER_INLINE bool reaches_slot(Reach& reach, const std::byte* place) noexcept {
    constexpr Slot slot = TABLE.slots[SLOT];
    const std::uint64_t word = Head::word_at(place);
    const std::uint32_t size = Head::size_at(place);
    if ((word & 1) == 0) {
        reach.bad |= slot.text != 0 ? inspect_inline_string(word, size) : word | size;
        return true;
    }
    if ((word & 3) != static_cast<std::uint32_t>(State::exact)) [[unlikely]] {
        reach.room = room_at(reach.message, place, word);
        return false;
    }
    const std::uint64_t at = static_cast<std::uint64_t>(place - reach.message) + word - static_cast<std::uint32_t>(State::exact);
    const std::uint64_t bytes = std::uint64_t{size} * slot.stride + slot.text;
    static_assert(BLOCK_ALIGN == 8);
    // The rotation makes a large number of a place that is not a multiple of 8.
    if (std::rotr(at, 3) > reach.end / 8 || at + bytes > reach.end) [[unlikely]] {
        return false;
    }
    reach.sum += bytes;
    const std::byte* const data = reach.message + at;
    if constexpr (slot.text != 0) {
        if (load<std::uint8_t>(data + size) != 0) [[unlikely]] {
            return false;
        }
    } else if constexpr (!slot.plain || slot.element->flag_count != 0) {
        return reach.sum <= reach.end && reaches_elements<*slot.element>(reach, data, size);
    }
    return true;
}

XBUFFER_INLINE std::uint32_t values_of(const std::byte* element, const Flag& flag) noexcept {
    std::uint32_t all = 0;
    for (std::uint32_t i = 0; i != flag.count; ++i) {
        all |= load<std::uint8_t>(element + flag.offset + i);
    }
    return all;
}
template <const Table& TABLE, std::size_t... FLAG>
XBUFFER_INLINE bool flags_are_valid([[maybe_unused]] const std::byte* element, std::index_sequence<FLAG...>) noexcept {
    std::uint32_t all = 0;
    if constexpr (TABLE.flag_count > MANY) {
        for (std::uint32_t i = 0; i != TABLE.flag_count; ++i) {
            all |= values_of(element, TABLE.flags[i]);
        }
    } else {
        all = (std::uint32_t{0} | ... | values_of(element, TABLE.flags[FLAG]));
    }
    return all <= 1;
}
template <const Table& TABLE, std::size_t... SLOT>
XBUFFER_INLINE bool reaches_slots([[maybe_unused]] Reach& reach, [[maybe_unused]] const std::byte* element,
                                  std::index_sequence<SLOT...>) noexcept {
    if constexpr (TABLE.slot_count > MANY) {
        static constexpr decltype(&reaches_slot<TABLE, 0>) STEPS[]{&reaches_slot<TABLE, first_like(TABLE, SLOT)>...};
        for (std::uint32_t i = 0; i != TABLE.slot_count; ++i) {
            if (!STEPS[i](reach, element + TABLE.slots[i].offset)) {
                return false;
            }
        }
        return true;
    } else {
        return (reaches_slot<TABLE, SLOT>(reach, element + TABLE.slots[SLOT].offset) && ...);
    }
}

template <const Table& TABLE>
XBUFFER_INLINE bool reaches_elements(Reach& outer, const std::byte* element, std::uint32_t count) noexcept {
    Reach reach = outer;  // a copy that no one else can change stays in registers
    for (const std::byte* const end = element + std::size_t{count} * TABLE.size; element != end; element += TABLE.size) {
        if (!flags_are_valid<TABLE>(element, std::make_index_sequence<TABLE.flag_count>{}) ||
            !reaches_slots<TABLE>(reach, element, std::make_index_sequence<TABLE.slot_count>{})) [[unlikely]] {
            outer.room = reach.room;
            return false;
        }
    }
    outer = reach;
    return true;
}

// Instead of inspect_content() for a view().
template <const Table& TABLE>
XErrc inspect_reach(XBytes message) noexcept {
    const Header header = load<Header>(message.data());
    if ((header.flags & CLEAN) == 0 || header.dead != 0 || header.free != 0) {
        return XErrc::not_compact;
    }
    Reach reach{message.data(), header.used};
    if (reaches_elements<TABLE>(reach, message.data() + sizeof(Header), 1) && reach.sum <= reach.end && reach.bad == 0) {
        return XErrc::ok;
    }
    return is_among_blocks(reach.room, root_end(TABLE), header.used) ? XErrc::not_compact : XErrc::damaged;
}

}  // namespace xbuffer::image
