// What containers do with their blocks: grow, shrink, copy, move elements. One copy of the code for all types: it works on the
// head of a container and the table of its elements. Everything here belongs to an open scope.
//
// Two rules make every argument safe that lies in the container itself: memory is taken before anything changes, and a block
// is released only when the new content is complete.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/scope.hpp>
#include <xbuffer/walk.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <type_traits>
#include <utility>

namespace xbuffer::image {

// ---------------------------------------------------------------- elements

// T{} as it lies in memory, with zeros between its fields.
template <class T>
struct NewValue {
    static constexpr T VALUE{};
};
template <class T>
XBUFFER_INLINE T& make_new(std::byte* at) noexcept {
    std::memcpy(at, &NewValue<T>::VALUE, sizeof(T));
    return *object_at<T>(at);
}

// value = argument, where the program would write the conversion of a number itself.
template <class T, class A>
XBUFFER_INLINE void set_value(T& value, A&& argument) {
    if constexpr (std::is_arithmetic_v<T> && std::is_arithmetic_v<std::remove_cvref_t<A>>) {
        value = static_cast<T>(argument);
    } else {
        value = std::forward<A>(argument);
    }
}

// Elements were copied to a place `moved` bytes further on, and the blocks below them stayed.
XBUFFER_INLINE void follow_move(std::byte* elements, std::uint32_t count, const Table& table, std::ptrdiff_t moved) noexcept {
    const Slot* const slots = table.slots;
    const Slot* const slots_end = slots + table.slot_count;
    for (; count != 0; --count, elements += table.size) {
        for (const Slot* slot = slots; slot != slots_end; ++slot) {
            std::byte* const head = elements + slot->offset;
            Head::store_word(head, Head::moved(Head::word_at(head), moved));
        }
    }
}

// Moves elements up or down by a few places. Each head is corrected while its element is copied: doing it afterwards would
// read words that were just written in another width, which is much slower.
template <const Table& TABLE, bool UP>
XBUFFER_NOINLINE void slide(std::byte* elements, std::uint32_t count, std::uint32_t places) noexcept {
    const std::ptrdiff_t moved = (UP ? 1 : -1) * static_cast<std::ptrdiff_t>(std::uint64_t{places} * TABLE.size);
    if constexpr (TABLE.slot_count == 0) {
        std::memmove(elements + moved, elements, std::size_t{count} * TABLE.size);
    } else {
        constexpr std::ptrdiff_t NEXT = UP ? -std::ptrdiff_t{TABLE.size} : std::ptrdiff_t{TABLE.size};
        std::byte* from = UP ? elements + std::uint64_t{count} * TABLE.size + NEXT : elements;
        for (; count != 0; --count, from += NEXT) {
            [&]<std::size_t... I>(std::index_sequence<I...>) {
                const std::uint64_t words[]{Head::moved(Head::word_at(from + TABLE.slots[I].offset), moved)...};
                std::memcpy(from + moved, from, TABLE.size);
                (Head::store_word(from + moved + TABLE.slots[I].offset, words[I]), ...);
            }(std::make_index_sequence<TABLE.slot_count>{});
        }
    }
}

// Gives back every block below the elements. Their heads keep their old values.
void release_below(Scope& scope, std::byte* elements, std::uint32_t count, const Table& table) noexcept;

// The same for one container that has a block, and for the one element that goes when a program removes a single one.
XBUFFER_NOINLINE void release_container(Head& head, const Slot& slot) noexcept {
    Scope& scope = scope_of(&head);
    if (slot.element->slot_count != 0) {
        release_below(scope, head.data(), head.size, *slot.element);
    }
    const Extent block = extent_of(head, slot.stride, slot.text);
    release(scope, block.start, block.bytes);
}
template <const Table& TABLE>
XBUFFER_INLINE void release_below_one(std::byte* element) noexcept {
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        (void(object_at<Head>(element + TABLE.slots[I].offset)->in_block()
                  ? release_container(*object_at<Head>(element + TABLE.slots[I].offset), TABLE.slots[I])
                  : void()),
         ...);
    }(std::make_index_sequence<TABLE.slot_count>{});
}

XBUFFER_NOINLINE void release_below(Scope& scope, std::byte* elements, std::uint32_t count, const Table& table) noexcept {
    for (; count != 0; --count, elements += table.size) {
        for (const Slot *slot = table.slots, *const end = slot + table.slot_count; slot != end; ++slot) {
            Head& head = *object_at<Head>(elements + slot->offset);
            if (head.in_block()) {
                if (slot->element->slot_count != 0) {
                    release_below(scope, head.data(), head.size, *slot->element);
                }
                const Extent block = extent_of(head, slot->stride, slot->text);
                release(scope, block.start, block.bytes);
            }
        }
    }
}

// ---------------------------------------------------------------- blocks of elements

constexpr std::uint64_t MAX_BLOCK = MAX_USED - sizeof(Room);
[[noreturn]] XBUFFER_COLD void fail_large_container() noexcept { fail("a container of more than 2 GiB"); }

// The block a container had before it got a larger one.
class Outgrown {
public:
    Outgrown() noexcept = default;
    Outgrown(const Outgrown&) = delete;
    Outgrown& operator=(const Outgrown&) = delete;
    XBUFFER_INLINE ~Outgrown() {
        if (mBlock.bytes != 0) {
            release(*mScope, mBlock.start, mBlock.bytes);
        }
    }
    XBUFFER_INLINE void hold(Scope& scope, Extent block) noexcept {
        mScope = &scope;
        mBlock = block;
    }

private:
    Scope* mScope = nullptr;
    Extent mBlock{nullptr, 0};
};

constexpr std::uint64_t LARGE_BLOCK = 64u << 10;
// Would a new block of this size lie in a piece and not in the message?
XBUFFER_INLINE bool is_temporary(const Scope& scope, std::uint64_t bytes) noexcept {
    return scope.buffer->pieces != nullptr || bytes > scope.room - static_cast<std::uint64_t>(scope.top - scope.message);
}

// Room for `needed` elements, and usually for twice as many as there was. A block of exact size, as a message from elsewhere
// has them, first becomes a quarter larger: most of them get one or two elements more, and the room travels with the message.
constexpr std::uint32_t MIN_BYTES_FOR_QUARTER = 256;
// The first `kept` elements come along; the old block
// stays readable as long as `old` lives. False only if it was a wish.
XBUFFER_NOINLINE bool grow(Head& head, const Table& element, std::uint64_t needed, std::uint32_t kept, Outgrown& old,
                           Need need = Need::must) {
    Scope& scope = scope_of(&head);
    std::byte* const before = head.in_block() ? head.data() : nullptr;
    const std::uint32_t capacity = before != nullptr ? capacity_of(head, before) : 0;
    const std::uint64_t least = needed <= MAX_BLOCK ? round_up(needed * element.size) : MAX_USED;
    if (least > MAX_BLOCK) [[unlikely]] {
        if (need == Need::wish) {
            return false;
        }
        fail_large_container();
    }
    const bool first = head.state() == State::exact && std::uint64_t{capacity} * element.size >= MIN_BYTES_FOR_QUARTER;
    std::uint64_t wanted = std::max(std::uint64_t{capacity} + (first ? capacity / 4 : capacity), needed);
    std::uint64_t bytes = round_up(wanted * element.size);
    if (bytes >= LARGE_BLOCK && is_temporary(scope, bytes)) {
        // It is left behind at the end of the scope. So room that is not used costs no memory, but every copy on the way to
        // the final size does.
        wanted = std::max(4 * std::uint64_t{capacity}, needed);
        bytes = round_up(wanted * element.size);
    }
    if (bytes > MAX_BLOCK) [[unlikely]] {
        wanted = needed;
        bytes = least;
    }
    if (head.state() == State::roomy) {
        const std::uint64_t had = round_up(std::uint64_t{capacity} * element.size);
        if (extend_block(scope, before + had, static_cast<std::uint32_t>(bytes - had))) {
            set_room(before, static_cast<std::uint32_t>(wanted));
            return true;
        }
    }
    std::byte* block = allocate(scope, static_cast<std::uint32_t>(bytes + sizeof(Room)), bytes == least ? need : Need::wish);
    if (block == nullptr) [[unlikely]] {
        wanted = needed;
        block = bytes == least ? nullptr : allocate(scope, static_cast<std::uint32_t>(least + sizeof(Room)), need);
        if (block == nullptr) {
            return false;
        }
    }
    block += sizeof(Room);
    if (before != nullptr) {
        std::memcpy(block, before, std::size_t{kept} * element.size);
        if (element.slot_count != 0) {
            follow_move(block, kept, element, block - before);
        }
        old.hold(scope, extent_of(head, element.size, 0));
    }
    set_room(block, static_cast<std::uint32_t>(wanted));
    head.point(block, State::roomy);
    return true;
}
// The first block of an empty container: there is nothing to move and nothing to give back.
XBUFFER_INLINE void take_first_block(Head& head, std::uint32_t stride, std::uint64_t count) {
    const std::uint64_t bytes = count <= MAX_BLOCK ? round_up(count * stride) : MAX_USED;
    if (bytes > MAX_BLOCK) [[unlikely]] {
        fail_large_container();
    }
    std::byte* const block = allocate(scope_of(&head), static_cast<std::uint32_t>(bytes + sizeof(Room))) + sizeof(Room);
    set_room(block, static_cast<std::uint32_t>(count));
    head.point(block, State::roomy);
}
XBUFFER_NOINLINE void grow_block(Head& head, const Table& element, std::uint64_t needed) {
    Outgrown old;
    static_cast<void>(grow(head, element, needed, head.size, old));
}
XBUFFER_NOINLINE void make_room_slowly(Head& head, const Table& element, std::uint64_t needed) {
    if (head.in_block()) {
        return grow_block(head, element, needed);
    }
    take_first_block(head, element.size, needed);
}
// Room for `needed` elements, where nothing that the caller still needs lies in the old block.
XBUFFER_NOINLINE void make_room(Head& head, const Table& element, std::uint64_t needed) {
    // The first block, while nothing in the message is free: that is how a new message is filled. Calls nothing, so it needs
    // no registers to be saved.
    Scope* const scope = current_scope;
    if (!head.in_block() && scope != nullptr && is_within(&head, scope->near, scope->reach) && scope->dead == 0 &&
        needed <= MAX_BLOCK) [[likely]] {
        const std::uint64_t bytes = round_up(needed * element.size) + sizeof(Room);
        std::byte* const block = scope->top;
        if (bytes <= static_cast<std::size_t>(scope->end - block)) [[likely]] {
            scope->top = block + bytes;
            set_room(block + sizeof(Room), static_cast<std::uint32_t>(needed));
            head.point(block + sizeof(Room), State::roomy);
            return;
        }
    }
    make_room_slowly(head, element, needed);
}
// What the head and its Room are after a list has grown.
struct Grown {
    std::uint64_t word;
    std::uint32_t capacity;
};
XBUFFER_NOINLINE Grown grow_for_one(Head& head, const Table& element) {
    if (head.in_block()) {
        grow_block(head, element, std::uint64_t{head.size} + 1);
    } else {
        take_first_block(head, element.size, element.first_count);
    }
    return {head.word(), room_at(head.data())};
}
XBUFFER_INLINE std::byte* make_room_for_one(Head& head, const Table& element) {
    const std::uint32_t size = head.size;
    const Grown grown = grow_for_one(head, element);
    // They are there already. Writing them again tells the compiler what they are, so that a loop with a push_back() in it
    // has them in registers on both ways.
    head.set_word(grown.word);
    head.size = size;
    std::byte* const data = head.data(State::roomy);
    set_room(data, grown.capacity);
    return data;
}

// The block of a container goes back, and what is below its elements too.
XBUFFER_NOINLINE void clear_elements(Head& head, const Table& element) noexcept {
    if (!head.in_block()) {
        return;
    }
    Scope& scope = scope_of(&head);
    if (element.slot_count != 0) {
        release_below(scope, head.data(), head.size, element);
    }
    const Extent block = extent_of(head, element.size, 0);
    release(scope, block.start, block.bytes);
    head = Head{};
}

// Elements have gone from the end: `before` were there, head.size are left. A block of exact size ends where its elements
// end. One with room gives back what is over twice its elements when less than a quarter of it is in use: going down to half
// and up again moves nothing.
XBUFFER_NOINLINE void give_back(Head& head, const Table& element, std::uint32_t before) noexcept {
    Scope& scope = scope_of(&head);
    std::byte* const data = head.data();
    const std::uint32_t size = head.size;
    if (size == 0) {
        head.size = before;
        const Extent block = extent_of(head, element.size, 0);
        release(scope, block.start, block.bytes);
        head = Head{};
        return;
    }
    const bool roomy = head.state() == State::roomy;
    const std::uint32_t kept = !roomy ? size : std::max(2 * size, element.first_count);
    const std::uint32_t had = static_cast<std::uint32_t>(round_up(std::uint64_t{roomy ? room_at(data) : before} * element.size));
    const std::uint32_t rest = static_cast<std::uint32_t>(round_up(std::uint64_t{kept} * element.size));
    if (rest < had) {
        if (roomy) {
            set_room(data, kept);
        }
        release(scope, data + rest, had - rest);
    }
}
constexpr std::uint32_t KEPT_ROOM = 64;   // bytes that a container never gives back while it has elements
XBUFFER_INLINE void after_removal(Head& head, std::byte* data, const Table& element, std::uint32_t before) noexcept {
    if (!head.has_room() || 4 * std::uint64_t{head.size} + KEPT_ROOM / element.size < room_at(data)) [[unlikely]] {
        give_back(head, element, before);
    }
}
// The places that removed elements had at the end become 0 in a message of a marked type.
XBUFFER_INLINE void wipe_tail(Head& head, const Table& element, std::uint32_t before) noexcept {
    const std::size_t bytes = std::size_t{before - head.size} * element.size;
    if (bytes != 0 && scope_of(&head).clean) {
        std::memset(head.data() + std::size_t{head.size} * element.size, 0, bytes);
    }
}
XBUFFER_NOINLINE void remove_tail(Head& head, const Table& element, std::uint32_t size) noexcept {
    const std::uint32_t before = head.size;
    if (element.slot_count != 0) {
        release_below(scope_of(&head), head.data() + std::size_t{size} * element.size, before - size, element);
    }
    head.size = size;
    wipe_tail(head, element, before);
    after_removal(head, head.data(), element, before);
}

// `count` places for new elements in front of the one at `index`. What is in them is still to be written.
template <const Table& TABLE>
XBUFFER_INLINE std::byte* open_gap(Head& head, std::uint32_t index, std::uint32_t count, Outgrown& old) {
    const std::uint32_t capacity = head.in_block() ? capacity_of(head, head.data()) : 0;
    if (count > capacity - head.size) {
        const std::uint64_t needed = std::uint64_t{head.size} + count;
        static_cast<void>(grow(head, TABLE, std::max<std::uint64_t>(needed, TABLE.first_count), head.size, old));
    }
    std::byte* const place = head.data() + std::size_t{index} * TABLE.size;
    slide<TABLE, true>(place, head.size - index, count);
    head.size += count;
    return place;
}
template <const Table& TABLE>
XBUFFER_INLINE void erase_elements(Head& head, std::uint32_t index, std::uint32_t count) noexcept {
    const std::uint32_t before = head.size;
    std::byte* const place = head.data() + std::size_t{index} * TABLE.size;
    if (count == 1) [[likely]] {
        release_below_one<TABLE>(place);
    } else if constexpr (TABLE.slot_count != 0) {
        release_below(scope_of(&head), place, count, TABLE);
    }
    slide<TABLE, false>(place + std::size_t{count} * TABLE.size, before - index - count, count);
    head.size = before - count;
    if (std::uint64_t{count} * TABLE.size <= KEPT_ROOM) {
        // Cheaper than to find out whether the message needs it.
        fill_zero(head.data() + std::size_t{head.size} * TABLE.size, head.data() + std::size_t{before} * TABLE.size);
    } else {
        wipe_tail(head, TABLE, before);
    }
    after_removal(head, head.data(), TABLE, before);
}

// A deep copy, from this or another message. The new content is one block for all, in the compact form.
XBUFFER_NOINLINE void copy_elements(Head& to, const Head& from, const Table& element) {
    if (&to == &from) {
        return;
    }
    const std::uint32_t size = from.size;
    if (size == 0) {
        clear_elements(to, element);
        return;
    }
    const std::byte* const source = from.data();
    const std::uint64_t content = std::uint64_t{size} * element.size;
    if (element.slot_count == 0 && to.state() == State::roomy && size <= room_at(to.data())) {
        const std::uint32_t before = to.size;
        std::memcpy(to.data(), source, content);
        to.size = size;
        if (size < before) {
            wipe_tail(to, element, before);
            after_removal(to, to.data(), element, before);
        }
        return;
    }
    const std::uint64_t bytes = round_up(content);
    const std::uint64_t all = bytes + (element.slot_count != 0 ? compact_below(source, size, element) : 0);
    if (all > MAX_BLOCK) [[unlikely]] {
        fail_large_container();
    }
    std::byte* const block = allocate(scope_of(&to), static_cast<std::uint32_t>(all));
    copy_block<Copies::tight>(block, source, bytes, content);
    if (element.slot_count != 0) {
        pack_below<Form::compact, Copies::tight>(source, block, size, element, block + bytes);
    }
    clear_elements(to, element);
    to.point(block, State::exact);
    to.size = size;
}

// ---------------------------------------------------------------- strings

XBUFFER_INLINE std::string_view string_at(const Head& head) noexcept {
    // The word in one access: Clang makes two of Head::data(), which a loop over texts notices.
    const std::uint64_t word = Head::word_at(bytes_at(&head));
    if ((word & 1) != 0) [[likely]] {
        return {reinterpret_cast<const char*>(place_at(address_of(&head) + static_cast<std::uintptr_t>(word & ~std::uint64_t{3}))), head.size};
    }
    return {head.inline_text(), static_cast<std::uint32_t>(word) >> 2 & 0x3f};
}

// Room for a string that has outgrown its block: it will do so again.
constexpr std::uint64_t string_room(std::uint64_t size) noexcept {
    return round_up((size <= KEPT_ROOM ? size : size + size / 4) + 1);
}
constexpr std::uint32_t SHORT_TEXT = 64;
// Writes up to SHORT_TEXT characters into the block of a string, with zeros up to a multiple of 8. The text can be a part of
// this very string: all of it is read before any of it is written.
XBUFFER_INLINE void write_short_text(std::byte* to, const char* text, std::uint32_t size) noexcept {
    struct Pair {
        std::uint64_t first, second;
    };
    const std::byte* const from = reinterpret_cast<const std::byte*>(text);
    std::byte* const last = to + (size & ~7u);   // the word with the final zero
    if (size > 32) {
        const Pair a = load<Pair>(from);
        const Pair b = load<Pair>(from + 16);
        const Pair c = load<Pair>(from + size - 32);
        const Pair d = load<Pair>(from + size - 16);
        store(last, std::uint64_t{0});
        store(to, a);
        store(to + 16, b);
        store(to + size - 32, c);
        store(to + size - 16, d);
    } else if (size >= 16) {
        const Pair a = load<Pair>(from);
        const Pair b = load<Pair>(from + size - 16);
        store(last, std::uint64_t{0});
        store(to, a);
        store(to + size - 16, b);
    } else if (size >= 8) {
        const std::uint64_t a = load<std::uint64_t>(from);
        const std::uint64_t b = load<std::uint64_t>(from + size - 8);
        store(last, std::uint64_t{0});
        store(to, a);
        store(to + size - 8, b);
    } else {
        std::uint64_t word = 0;
        if (size >= 4) {
            word = load<std::uint32_t>(from) | std::uint64_t{load<std::uint32_t>(from + size - 4)} << 8 * (size - 4);
        } else if (size != 0) {
            word = load<std::uint8_t>(from) | std::uint64_t{load<std::uint8_t>(from + size / 2)} << 8 * (size / 2) |
                   std::uint64_t{load<std::uint8_t>(from + size - 1)} << 8 * (size - 1);
        }
        store(to, word);
    }
}

[[noreturn]] XBUFFER_COLD void fail_long_string() noexcept { fail("a string of more than 2 GiB"); }

XBUFFER_INLINE Head short_string(std::string_view text) noexcept {
    return text.empty() ? Head{} : inline_head(text.data(), static_cast<std::uint32_t>(text.size()));
}

// A block of exact size with this text, of more than 10 characters.
XBUFFER_INLINE std::byte* new_text(Scope& scope, std::string_view text) {
    if (text.size() >= MAX_BLOCK) [[unlikely]] {
        fail_long_string();
    }
    const std::uint32_t bytes = static_cast<std::uint32_t>(round_up(text.size() + 1));
    std::byte* const block = allocate(scope, bytes);
    copy_block<Copies::tight>(block, reinterpret_cast<const std::byte*>(text.data()), bytes, text.size());
    return block;
}

XBUFFER_NOINLINE void replace_string(Head& head, std::string_view text) {
    if (!head.in_block() && text.size() <= INLINE_LENGTH) {
        require_scope(&head);
        head = short_string(text);
        return;
    }
    if (!head.in_block()) {
        head.point(new_text(scope_of(&head), text), State::exact);
        head.size = static_cast<std::uint32_t>(text.size());
        return;
    }
    if (text.size() > MAX_BLOCK || string_room(text.size()) > MAX_BLOCK) [[unlikely]] {
        fail_long_string();
    }
    const std::uint32_t size = static_cast<std::uint32_t>(text.size());
    std::byte* const data = head.data();
    const bool roomy = head.state() == State::roomy;
    const std::uint32_t before = head.size;
    const std::uint32_t had = roomy ? room_at(data) : static_cast<std::uint32_t>(round_up(before + 1));
    if (size < had) {
        std::memmove(data, text.data(), size);
        std::uint32_t kept = static_cast<std::uint32_t>(round_up(size + 1));
        fill_zero(data + size, data + std::max(kept, roomy ? before : 0u));
        head.size = size;
        if (roomy) {
            kept = 2 * size + KEPT_ROOM < had ? static_cast<std::uint32_t>(string_room(size + size / 4)) : had;
        }
        if (kept < had) {
            if (roomy) {
                set_room(data, kept);
            }
            release(scope_of(&head), data + kept, had - kept);
        }
        return;
    }
    Scope& scope = scope_of(&head);
    const std::uint32_t room = static_cast<std::uint32_t>(string_room(size));
    std::byte* const block = allocate(scope, room + sizeof(Room)) + sizeof(Room);
    copy_block<Copies::tight>(block, reinterpret_cast<const std::byte*>(text.data()), round_up(size + 1), size);
    const Extent old = extent_of(head, 1, 1);
    set_room(block, room);
    head.point(block, State::roomy);
    head.size = size;
    release(scope, old.start, old.bytes);
}

XBUFFER_NOINLINE void set_string(Head& head, std::string_view text) {
    // A short text in a block that stays: what happens again and again to a name that changes. Calls nothing, so it needs no
    // registers to be saved.
    if (head.state() == State::roomy && text.size() <= SHORT_TEXT) [[likely]] {
        std::byte* const data = head.data(State::roomy);
        const std::uint32_t room = room_at(data);
        const std::uint32_t size = static_cast<std::uint32_t>(text.size());
        const std::uint32_t before = head.size;
        if (size < room && 2 * size + KEPT_ROOM >= room) [[likely]] {
            write_short_text(data, text.data(), size);
            for (std::uint32_t at = (size & ~7u) + 8; at < before; at += 8) {
                store(data + at, std::uint64_t{0});
            }
            head.size = size;
            return;
        }
    }
    return replace_string(head, text);
}

XBUFFER_NOINLINE void append_string(Head& head, std::string_view text) {
    if (text.empty()) {
        require_scope(&head);
        return;
    }
    const std::string_view before = string_at(head);
    const std::uint64_t all = std::uint64_t{before.size()} + text.size();
    if (text.size() > MAX_BLOCK || string_room(all) > MAX_BLOCK) [[unlikely]] {
        fail_long_string();
    }
    const std::uint32_t size = static_cast<std::uint32_t>(all);
    if (!head.in_block() && size <= INLINE_LENGTH) {
        require_scope(&head);
        char joined[INLINE_LENGTH];
        std::memcpy(joined, before.data(), before.size());
        std::memcpy(joined + before.size(), text.data(), text.size());
        head = inline_head(joined, size);
        return;
    }
    Scope& scope = scope_of(&head);
    if (head.in_block()) {
        std::byte* const data = head.data();
        const bool roomy = head.state() == State::roomy;
        std::uint32_t had = roomy ? room_at(data) : static_cast<std::uint32_t>(round_up(head.size + 1));
        if (roomy && size >= had) {
            const std::uint32_t room = static_cast<std::uint32_t>(string_room(size));
            if (extend_block(scope, data + had, room - had)) {
                set_room(data, room);
                had = room;
            }
        }
        if (size < had) {
            std::memcpy(data + head.size, text.data(), text.size());
            fill_zero(data + size, data + round_up(size + 1));
            head.size = size;
            return;
        }
    }
    const std::uint32_t room = static_cast<std::uint32_t>(string_room(size));
    std::byte* const block = allocate(scope, room + sizeof(Room)) + sizeof(Room);
    std::memcpy(block, before.data(), before.size());
    std::memcpy(block + before.size(), text.data(), text.size());
    fill_zero(block + size, block + round_up(size + 1));
    const Extent old = head.in_block() ? extent_of(head, 1, 1) : Extent{nullptr, 0};
    set_room(block, room);
    head.point(block, State::roomy);
    head.size = size;
    if (old.bytes != 0) {
        release(scope, old.start, old.bytes);
    }
}

XBUFFER_NOINLINE void clear_string(Head& head) noexcept {
    if (head.in_block()) {
        const Extent block = extent_of(head, 1, 1);
        release(scope_of(&head), block.start, block.bytes);
    } else {
        require_scope(&head);
    }
    head = Head{};
}

}  // namespace xbuffer::image
