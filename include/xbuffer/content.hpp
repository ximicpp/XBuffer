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

// `count` new elements one behind the other. The compilers make a memset of it if T{} is all zeros.
template <class T>
XBUFFER_INLINE void make_new_ones(std::byte* at, std::size_t count) noexcept {
    for (std::byte* const end = at + count * sizeof(T); at != end; at += sizeof(T)) {
        std::memcpy(at, &NewValue<T>::VALUE, sizeof(T));
    }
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

// Elements were copied to a place `moved` bytes further on, and the blocks below them stayed. The heads are read in the old
// place: the processor has to wait for bytes that were just written in another width.
XBUFFER_INLINE void follow_move(std::byte* elements, std::uint32_t count, const Table& table, std::ptrdiff_t moved) noexcept {
    const Slot* const slots = table.slots;
    const Slot* const slots_end = slots + table.slot_count;
    for (; count != 0; --count, elements += table.size) {
        for (const Slot* slot = slots; slot != slots_end; ++slot) {
            std::byte* const head = elements + slot->offset;
            Head::store_word(head, Head::moved(Head::word_at(head - moved), moved));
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
            if constexpr (TABLE.slot_count > MANY) {
                std::uint64_t words[TABLE.slot_count];
                for (std::uint32_t i = 0; i != TABLE.slot_count; ++i) {
                    words[i] = Head::moved(Head::word_at(from + TABLE.slots[i].offset), moved);
                }
                std::memcpy(from + moved, from, TABLE.size);
                for (std::uint32_t i = 0; i != TABLE.slot_count; ++i) {
                    Head::store_word(from + moved + TABLE.slots[i].offset, words[i]);
                }
            } else {
                [&]<std::size_t... I>(std::index_sequence<I...>) {
                    const std::uint64_t words[]{Head::moved(Head::word_at(from + TABLE.slots[I].offset), moved)...};
                    std::memcpy(from + moved, from, TABLE.size);
                    (Head::store_word(from + moved + TABLE.slots[I].offset, words[I]), ...);
                }(std::make_index_sequence<TABLE.slot_count>{});
            }
        }
    }
}

// Gives back every block below the elements. Their heads keep their old values.
void release_below(Scope& scope, std::byte* elements, std::uint32_t count, const Table& table) noexcept;

// The same for one container that has a block, and for the one element that goes when a program removes a single one.
XBUFFER_NOINLINE void release_container_slowly(Head& head, const Slot& slot) noexcept {
    Scope& scope = scope_of(&head);
    if (slot.element->slot_count != 0) {
        release_below(scope, head.data(), head.size, *slot.element);
    }
    const Extent block = extent_of(head, slot.stride, slot.text);
    release(scope, block.start, block.bytes);
}
XBUFFER_NOINLINE void release_container(Head& head, const Slot& slot) noexcept {
    // Often the last block goes, which was the last one to come. Calls nothing, so no registers have to be saved.
    Scope* const scope = near_scope(&head);
    if (scope != nullptr && !scope->buffer->careful && slot.element->slot_count == 0) {
        const Extent block = extent_of(head, slot.stride, slot.text);
        if (is_last(*scope, block.start + block.bytes)) {
            scope->buffer->used -= block.bytes;
            return;
        }
        return release_block(*scope, block.start, block.bytes);
    }
    release_container_slowly(head, slot);
}
template <const Table& TABLE>
XBUFFER_INLINE void release_below_one(std::byte* element) noexcept {
    if constexpr (TABLE.slot_count > MANY) {
        release_below(scope_of(element), element, 1, TABLE);
    } else {
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (void(object_at<Head>(element + TABLE.slots[I].offset)->in_block()
                      ? release_container(*object_at<Head>(element + TABLE.slots[I].offset), TABLE.slots[I])
                      : void()),
             ...);
        }(std::make_index_sequence<TABLE.slot_count>{});
    }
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
    return scope.buffer->pieces != nullptr || bytes > scope.buffer->room - scope.buffer->used;
}

// Room for `needed` elements, and usually for twice as many as there was. A block of exact size, as a message from elsewhere
// has them, first becomes a quarter larger: most of them get one or two elements more, and the room travels with the message.
// The first `kept` elements come along; the old block stays readable as long as `old` lives. False only if it was a wish.
constexpr std::uint32_t MIN_BYTES_FOR_QUARTER = 256;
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
    std::uint64_t wanted = needed;
    if (need != Need::exact) {
        wanted = std::max(std::uint64_t{capacity} + (first ? capacity / 4 : capacity), needed);
    }
    if (scope.emptied == &head) [[unlikely]] {
        wanted = std::max<std::uint64_t>(wanted, scope.emptied_bytes / element.size);
        scope.emptied = nullptr;
    }
    std::uint64_t bytes = round_up(wanted * element.size);
    if (bytes >= LARGE_BLOCK && need != Need::exact && is_temporary(scope, bytes)) {
        // This memory is not kept after the scope. So room that is not used costs little, but every copy on the way to the
        // final size does.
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
// The first block of an empty container, if that is simple: it comes from the end of the message. Calls nothing, so the
// functions below need no registers to be saved. Null if it takes more than that.
XBUFFER_INLINE std::byte* try_first_block(Head& head, std::uint64_t bytes, std::uint32_t count) noexcept {
    Scope* const scope = near_scope(&head);
    if (scope == nullptr || may_have_free(*scope, bytes)) {
        return nullptr;
    }
    std::byte* const block = take_from_end(*scope, bytes);
    if (block == nullptr) [[unlikely]] {
        return nullptr;
    }
    set_room(block + sizeof(Room), count);
    head.point(block + sizeof(Room), State::roomy);
    return block + sizeof(Room);
}
// Room for `needed` elements, where nothing that the caller still needs lies in the old block.
XBUFFER_NOINLINE void make_room(Head& head, const Table& element, std::uint64_t needed) {
    if (!head.in_block() && needed <= MAX_BLOCK) [[likely]] {
        if (try_first_block(head, round_up(needed * element.size) + sizeof(Room), static_cast<std::uint32_t>(needed)) != nullptr) {
            return;
        }
    }
    make_room_slowly(head, element, needed);
}
// Elements without containers below them, which can lie in this container.
XBUFFER_NOINLINE void append_elsewhere(Head& head, const Table& element, const void* from, std::uint64_t count) {
    if (count == 0) {
        return;   // an empty container stays without a block
    }
    Outgrown old;
    static_cast<void>(grow(head, element, head.size + count, head.size, old));
    std::memcpy(head.data() + std::size_t{head.size} * element.size, from, static_cast<std::size_t>(count) * element.size);
    head.size += static_cast<std::uint32_t>(count);
}
// Not inline: GCC makes a string instruction of a memcpy() with a large size that it knows, which is slower than the call.
XBUFFER_NOINLINE void append_block(Head& head, const Table& element, const void* from, std::uint64_t count) {
    const std::uint32_t size = head.size;
    if (!head.has_room() || count - 1 >= room_at(head.data()) - size) [[unlikely]] {   // also without elements
        return append_elsewhere(head, element, from, count);
    }
    head.size = size + static_cast<std::uint32_t>(count);
    std::memcpy(head.data() + std::size_t{size} * element.size, from, static_cast<std::size_t>(count) * element.size);
}
// Exactly this room: the caller knows how much is coming.
XBUFFER_NOINLINE void reserve(Head& head, const Table& element, std::size_t count) {
    if (!head.in_block()) {
        return count != 0 ? make_room(head, element, count) : void();
    }
    if (count > capacity_of(head, head.data())) {
        Outgrown old;
        static_cast<void>(grow(head, element, count, head.size, old, Need::exact));
    }
}
// What the head and its Room are after a list has grown.
struct Grown {
    std::uint64_t word;
    std::uint32_t capacity;
};
XBUFFER_NOINLINE Grown grow_for_one_slowly(Head& head, const Table& element) {
    make_room_slowly(head, element, head.in_block() ? std::uint64_t{head.size} + 1 : element.first_count);
    return {head.word(), room_at(head.data())};
}
// The simple cases of a message that is being filled: a first block, and the last block, which becomes twice as large.
XBUFFER_NOINLINE Grown grow_for_one(Head& head, const Table& element, std::uint64_t word) {
    if ((word & 1) == 0) {
        const std::uint64_t bytes = round_up(std::uint64_t{element.first_count} * element.size) + sizeof(Room);
        if (try_first_block(head, bytes, element.first_count) != nullptr) [[likely]] {
            return {head.word(), element.first_count};
        }
    } else if (Scope* const scope = near_scope(&head); scope != nullptr && Head::has_room(word)) {
        std::byte* const data = head.roomy_data(word);
        const std::uint64_t capacity = 2 * std::uint64_t{room_at(data)};
        const std::uint64_t had = round_up(capacity / 2 * element.size);
        const std::uint64_t more = round_up(capacity * element.size) - had;
        if (capacity != 0 && is_last(*scope, data + had) && !is_held(*scope, data) && take_from_end(*scope, more) != nullptr) {
            set_room(data, static_cast<std::uint32_t>(capacity));
            return {word, static_cast<std::uint32_t>(capacity)};
        }
    }
    return grow_for_one_slowly(head, element);
}
// `word` is that of the head: a loop that has it for this case too keeps it in a register.
XBUFFER_INLINE std::byte* make_room_for_one(Head& head, const Table& element, std::uint64_t word) {
    const std::uint32_t size = head.size;
    const Grown grown = grow_for_one(head, element, word);
    // They are there already. Writing them again tells the compiler what they are, so that a loop with a push_back() in it
    // has them in registers on both ways.
    head.set_word(grown.word);
    head.size = size;
    std::byte* const data = head.roomy_data(grown.word);
    set_room(data, grown.capacity);
    return data;
}

constexpr std::uint32_t KEPT_ROOM = 256;   // bytes that a container never gives back
// An empty list keeps a small block: it will be filled again, and finding a place in the chains for the block costs more than
// all the rest. False: a block of exact size that is too small for a Room.
XBUFFER_INLINE bool keep_block(Head& head, const Table& element, Extent block) noexcept {
    std::uint32_t used = block.bytes;
    if (head.state() == State::exact) {
        const std::uint32_t capacity = (block.bytes - static_cast<std::uint32_t>(sizeof(Room))) / element.size;
        if (capacity == 0) {
            return false;
        }
        set_room(block.start + sizeof(Room), capacity);
        head.point(block.start + sizeof(Room), State::roomy);
        used = static_cast<std::uint32_t>(round_up(capacity * element.size) + sizeof(Room));
    }
    head.size = 0;
    if (gives_up_zeros(&head)) {
        std::memset(block.start + sizeof(Room), 0, used - sizeof(Room));
    }
    if (used != block.bytes) {
        release_tail(scope_of(&head), block.start + used, block.bytes - used);
    }
    return true;
}
XBUFFER_NOINLINE void clear_block(Head& head, const Table& element) noexcept {
    const Extent block = extent_of(head, element.size, 0);
    if (block.bytes <= KEPT_ROOM + sizeof(Room) && keep_block(head, element, block)) {
        return;
    }
    Scope& scope = scope_of(&head);
    scope.emptied = &head;
    scope.emptied_bytes = capacity_of(head, head.data()) * element.size;
    release(scope, block.start, block.bytes);
    head = Head{};
}
// Removes all elements and what is below them. A large block goes back.
XBUFFER_INLINE void clear_elements(Head& head, const Table& element) noexcept {
    if (head.in_block()) {
        if (element.slot_count != 0) {
            release_below(scope_of(&head), head.data(), head.size, element);
        }
        clear_block(head, element);
    }
}

// Elements have gone from the end: `before` were there, head.size are left. A block of exact size ends where its elements
// end. One with room gives back what is over twice its elements when less than a quarter of it is in use: going down to half
// and up again moves nothing.
XBUFFER_NOINLINE void give_back(Head& head, const Table& element, std::uint32_t before) noexcept {
    const std::uint32_t size = head.size;
    if (size == 0) {
        head.size = before;
        return clear_block(head, element);
    }
    Scope& scope = scope_of(&head);
    std::byte* const data = head.data();
    const bool roomy = head.state() == State::roomy;
    const std::uint32_t kept = !roomy ? size : std::max(2 * size, element.first_count);
    const std::uint32_t had = static_cast<std::uint32_t>(round_up(std::uint64_t{roomy ? room_at(data) : before} * element.size));
    const std::uint32_t rest = static_cast<std::uint32_t>(round_up(std::uint64_t{kept} * element.size));
    if (rest < had) {
        if (roomy) {
            set_room(data, kept);
            release(scope, data + rest, had - rest);
        } else {
            release_tail(scope, data + rest, had - rest);
        }
    }
}
XBUFFER_INLINE bool holds_too_much(const Head& head, const std::byte* data, const Table& element, std::uint32_t size) noexcept {
    return !head.has_room() || 4 * std::uint64_t{size} + KEPT_ROOM / element.size < room_at(data);
}
XBUFFER_INLINE void after_removal(Head& head, std::byte* data, const Table& element, std::uint32_t before) noexcept {
    if (holds_too_much(head, data, element, head.size)) [[unlikely]] {
        give_back(head, element, before);
    }
}
// The places that removed elements had at the end become 0 in a message of a marked type.
XBUFFER_INLINE void wipe_tail(Head& head, const Table& element, std::uint32_t before) noexcept {
    const std::size_t bytes = std::size_t{before - head.size} * element.size;
    if (bytes != 0 && gives_up_zeros(&head)) {
        std::memset(head.data() + std::size_t{head.size} * element.size, 0, bytes);
    }
}
XBUFFER_NOINLINE void remove_tail_slowly(Head& head, const Table& element, std::uint32_t size) noexcept {
    const std::uint32_t before = head.size;
    if (element.slot_count != 0) {
        release_below(scope_of(&head), head.data() + std::size_t{size} * element.size, before - size, element);
    }
    head.size = size;
    wipe_tail(head, element, before);
    after_removal(head, head.data(), element, before);
}
template <const Table& TABLE>
XBUFFER_INLINE void remove_tail(Head& head, std::uint32_t size) noexcept {
    // Mostly nothing goes back. Without a call, no registers have to be saved.
    const Scope* const scope = TABLE.slot_count == 0 ? near_scope(&head) : nullptr;
    if (scope != nullptr && !scope->buffer->clean && !holds_too_much(head, head.data(), TABLE, size)) [[likely]] {
        head.size = size;
        return;
    }
    remove_tail_slowly(head, TABLE, size);
}

// An insert moves the entries behind the new one, so it ends the references to them. For AddressSanitizer all go to another block.
XBUFFER_NOINLINE void leave_block([[maybe_unused]] Head& head, [[maybe_unused]] const Table& entry,
                                  [[maybe_unused]] Outgrown& old) noexcept {
#if XBUFFER_POISON
    const std::uint32_t capacity = head.in_block() ? capacity_of(head, head.data()) : 0;
    if (head.size == capacity || std::uint64_t{capacity} * entry.size > LARGE_BLOCK) {
        return;   // it gets one anyway, or this takes too long
    }
    Scope& scope = scope_of(&head);
    const Extent before = extent_of(head, entry.size, 0);
    if (std::byte* const block = allocate(scope, before.bytes, Need::wish)) {
        std::memcpy(block, before.start, before.bytes);
        follow_move(block + sizeof(Room), head.size, entry, block - before.start);
        head.point(block + sizeof(Room), State::roomy);
        old.hold(scope, before);
    }
#endif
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
    wipe_tail(head, TABLE, before);
    after_removal(head, head.data(), TABLE, before);
}

// Removes the elements for which the predicate is true, in one pass. If the predicate throws, those it has not seen stay.
template <const Table& TABLE, class T, class P>
std::uint32_t erase_elements_if(Head& head, P& predicate) {
    struct Rest {
        Head& head;
        std::byte* data;
        std::uint32_t before;
        std::uint32_t read = 0;
        std::uint32_t written = 0;
        ~Rest() {
            if (read == written) {
                return;   // nothing was removed
            }
            slide<TABLE, false>(data + std::size_t{read} * TABLE.size, before - read, read - written);
            head.size = before - (read - written);
            wipe_tail(head, TABLE, before);
            after_removal(head, data, TABLE, before);
        }
    };
    Rest rest{head, head.data(), head.size};
    std::byte* const data = rest.data;
    const std::uint32_t before = rest.before;
    std::uint32_t read = 0;
    std::uint32_t written = 0;
    for (; read != before; ++read) {
        std::byte* const element = data + std::size_t{read} * TABLE.size;
        rest.read = read;
        rest.written = written;
        if (predicate(std::as_const(*object_at<T>(element)))) {
            release_below_one<TABLE>(element);
        } else {
            if (read != written) {
                slide<TABLE, false>(element, 1, read - written);
            }
            ++written;
        }
    }
    rest.read = read;
    rest.written = written;
    return read - written;
}

// Copies elements with all that is below them to the end of a message in which nothing is free, which is how a message is
// composed from parts of others. So the content is walked through once, not first for its size. Null: no room.
XBUFFER_NOINLINE std::byte* pack_at_top(Scope& scope, const std::byte* source, std::uint32_t size, const Table& element,
                                        std::uint64_t bytes) noexcept {
    Buffer& buffer = *scope.buffer;
    std::byte* const block = scope.start + buffer.used;
    std::byte* const limit = scope.start + buffer.zeroed;
    if (buffer.free.bytes != 0 || bytes > buffer.zeroed - buffer.used) {
        return nullptr;
    }
    copy_block<Copies::tight>(block, source, bytes, std::uint64_t{size} * element.size);
    std::byte* const end = pack_below<Form::compact, Copies::tight>(source, block, size, element, block + bytes, limit);
    if (end == nullptr) {
        std::memset(block, 0, static_cast<std::size_t>(limit - block));   // it may be of another message
        return nullptr;
    }
    buffer.used = static_cast<std::uint32_t>(end - scope.start);
    return block;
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
    if (element.slot_count == 0 && to.in_block() && size <= capacity_of(to, to.data())) {
        const std::uint32_t before = to.size;
        std::memcpy(to.data(), source, static_cast<std::size_t>(content));
        to.size = size;
        if (size < before) {
            wipe_tail(to, element, before);
            after_removal(to, to.data(), element, before);
        }
        return;
    }
    const std::uint64_t bytes = round_up(content);
    std::byte* block = nullptr;
    if (element.slot_count != 0) {
        block = pack_at_top(scope_of(&to), source, size, element, bytes);
    }
    if (block == nullptr) {
        const std::uint64_t all = bytes + (element.slot_count != 0 ? compact_below(source, size, element) : 0);
        if (all > MAX_BLOCK) [[unlikely]] {
            fail_large_container();
        }
        block = allocate(scope_of(&to), static_cast<std::uint32_t>(all));
        copy_block<Copies::tight>(block, source, bytes, content);
        if (element.slot_count != 0) {
            pack_below<Form::compact, Copies::tight>(source, block, size, element, block + bytes, block + all);
        }
    }
    if (to.in_block()) {
        Scope& scope = scope_of(&to);
        if (element.slot_count != 0) {
            release_below(scope, to.data(), to.size, element);
        }
        const Extent old = extent_of(to, element.size, 0);
        release(scope, old.start, old.bytes);
    }
    to.point(block, State::exact);
    to.size = size;
}

// ---------------------------------------------------------------- strings

XBUFFER_INLINE std::string_view string_at(const Head& head) noexcept { return text_at(bytes_at(&head)); }

constexpr std::uint32_t SHORT_TEXT = 64;
// Room for a string that has outgrown its block: it will do so again.
constexpr std::uint64_t string_room(std::uint64_t size) noexcept {
    return round_up((size <= 64 ? size : size + size / 4) + 1);
}
// The same for one that grew at its end.
constexpr std::uint64_t string_room_to_append(std::uint64_t size) noexcept {
    return round_up(size + std::min<std::uint64_t>(size, 4096) + 1);
}
constexpr std::uint32_t KEPT_TEXT = 512;   // room that a string never gives back while it has characters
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
        store(to, word_of_text(text, size));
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
        if (size != 0) {
            std::memmove(data, text.data(), size);
        }
        std::uint32_t kept = static_cast<std::uint32_t>(round_up(size + 1));
        fill_zero(data + size, data + std::max(kept, roomy ? before : 0u));
        head.size = size;
        if (roomy) {
            kept = 4 * std::uint64_t{size} + KEPT_TEXT < had ? static_cast<std::uint32_t>(string_room_to_append(size)) : had;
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
    // What happens again and again to a name that changes: a short text in a block that stays, or in the head. Calls nothing,
    // so it needs no registers to be saved.
    if (head.in_block()) {
        if (text.size() <= SHORT_TEXT) [[likely]] {
            const bool roomy = head.has_room();
            std::byte* const data = head.data();
            const std::uint32_t size = static_cast<std::uint32_t>(text.size());
            const std::uint32_t before = head.size;
            const std::uint32_t room = roomy ? room_at(data) : before | 7;
            if (size <= room && (roomy ? size != room && 4 * size + KEPT_TEXT >= room : (size | 7) == room)) [[likely]] {
                write_short_text(data, text.data(), size);
                for (std::uint32_t at = (size & ~7u) + 8; at < before; at += 8) {
                    store(data + at, std::uint64_t{0});
                }
                head.size = size;
                return;
            }
        }
    } else if (text.size() <= INLINE_LENGTH && near_scope(&head) != nullptr) {
        head = short_string(text);
        return;
    }
    return replace_string(head, text);
}

XBUFFER_NOINLINE void append_long(Head& head, std::string_view text) {
    require_scope(&head);
    if (text.empty()) {
        return;
    }
    const std::string_view before = string_at(head);
    const std::uint64_t all = std::uint64_t{before.size()} + text.size();
    if (text.size() > MAX_BLOCK || string_room_to_append(all) > MAX_BLOCK) [[unlikely]] {
        fail_long_string();
    }
    const std::uint32_t size = static_cast<std::uint32_t>(all);
    if (!head.in_block() && size <= INLINE_LENGTH) {
        char joined[INLINE_LENGTH];
        std::memcpy(joined, before.data(), before.size());
        std::memcpy(joined + before.size(), text.data(), text.size());
        head = inline_head(joined, size);
        return;
    }
    const std::uint32_t room = static_cast<std::uint32_t>(string_room_to_append(size));
    if (head.in_block()) {
        std::byte* const data = head.data();
        const bool roomy = head.state() == State::roomy;
        std::uint32_t had = roomy ? room_at(data) : static_cast<std::uint32_t>(round_up(head.size + 1));
        if (roomy && size >= had && extend_block(scope_of(&head), data + had, room - had)) {
            set_room(data, room);
            had = room;
        }
        if (size < had) {
            std::memcpy(data + head.size, text.data(), text.size());
            fill_zero(data + size, data + round_up(size + 1));
            head.size = size;
            return;
        }
    }
    Scope& scope = scope_of(&head);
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
XBUFFER_NOINLINE void append_string(Head& head, std::string_view text) {
    // A few characters where there is room for them, as in set_string().
    if (head.state() == State::roomy && text.size() - 1 < SHORT_TEXT) [[likely]] {
        std::byte* const data = head.roomy_data(head.word());
        const std::uint32_t before = head.size;
        const std::uint32_t size = before + static_cast<std::uint32_t>(text.size());
        if (size < room_at(data)) [[likely]] {
            const std::uint32_t last = size & ~7u;   // the word with the final zero. All behind the old one is 0 up to its end
            if (last > before) {
                store(data + last, std::uint64_t{0});
            }
            copy_short(data + before, reinterpret_cast<const std::byte*>(text.data()), text.size());
            head.size = size;
            return;
        }
    }
    return append_long(head, text);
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
