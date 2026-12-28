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
    if (scope != nullptr && slot.element->slot_count == 0 && !may_stay(*scope->buffer)) {
        const Extent block = extent_of(head, slot.stride, slot.text);
        if (scope->buffer->clean) {
            fill_zero(block.start, block.start + block.bytes);
        }
        if (is_last(*scope, block.start + block.bytes)) {
            scope->buffer->used -= block.bytes;
            return;
        }
        return use_block_again(*scope, block.start, block.bytes);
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

XBUFFER_NOINLINE void release_outgrown(Scope& scope, std::byte* block, std::uint32_t bytes) noexcept { release(scope, block, bytes); }
// The block a container had before it got a larger one.
class Outgrown {
public:
    Outgrown() noexcept = default;
    Outgrown(const Outgrown&) = delete;
    Outgrown& operator=(const Outgrown&) = delete;
    XBUFFER_INLINE ~Outgrown() {
        if (mBlock.bytes != 0) {
            release_outgrown(*mScope, mBlock.start, mBlock.bytes);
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

// The entries of a map with signposts, to a new block with place for them. There they lie in the order of their keys, so that a
// walk goes through the memory in one direction again.
XBUFFER_NOINLINE void move_in_order(const std::byte* from, std::byte* to, std::uint32_t count, const Table& entry) noexcept {
    const std::uint32_t signpost = entry.signpost;
    for (std::uint32_t i = 0; i != count; ++i) {
        const std::byte* const sign = signpost_at(from, i, signpost);
        const std::byte* const old = from + entry_of(sign, signpost);
        const std::uint32_t place = i * entry.size;
        std::memcpy(to + place, old, entry.size);
        follow_move(to + place, 1, entry, to + place - old);
        std::memcpy(signpost_at(to, i, signpost), sign, signpost - 4);
        set_entry(signpost_at(to, i, signpost), signpost, place);
    }
}

// Room for `needed` elements, and usually for twice as many as there was. A block of exact size, as a message from elsewhere
// has them, first becomes a quarter larger: most of them get one or two elements more, and the room travels with the message.
// The first `kept` elements come along; the old block stays readable as long as `old` lives. False only if it was a wish.
// The new block of a map has place for signposts if it had some, which come along, or `with_signs`: then the caller writes them.
// Such a map grows by half: each entry of its room costs a signpost too, and all of the room travels with the message.
constexpr std::uint32_t MIN_BYTES_FOR_QUARTER = 256;
XBUFFER_NOINLINE bool grow(Head& head, const Table& element, std::uint64_t needed, std::uint32_t kept, Outgrown& old,
                           Need need = Need::must, bool with_signs = false) {
    Scope& scope = scope_of(&head);
    std::byte* const before = head.in_block() ? head.data() : nullptr;
    const std::uint32_t capacity = before != nullptr ? capacity_of(head, before) : 0;
    const bool exact = need == Need::exact || need == Need::exact_wish;
    const bool may_fail = need == Need::wish || need == Need::exact_wish;
    const bool had_signs = head.state() == State::roomy && has_signs_at(before);
    const std::uint32_t signpost = with_signs || had_signs ? element.signpost : 0;
    const auto bytes_for = [&](std::uint64_t count) { return round_up(count * element.size) + front_size(count, signpost); };
    const std::uint64_t least = needed <= MAX_BLOCK ? bytes_for(needed) : MAX_USED;
    if (least > MAX_BLOCK) [[unlikely]] {
        if (may_fail) {
            return false;
        }
        fail_large_container();
    }
    const bool first = head.state() == State::exact && std::uint64_t{capacity} * element.size >= MIN_BYTES_FOR_QUARTER;
    std::uint64_t wanted = needed;
    if (!exact) {
        wanted = std::max(std::uint64_t{capacity} + (first ? capacity / 4 : signpost != 0 ? capacity / 2 : capacity), needed);
    }
    if (scope.emptied == &head) [[unlikely]] {
        wanted = std::max<std::uint64_t>(wanted, scope.emptied_bytes / element.size);
        scope.emptied = nullptr;
    }
    std::uint64_t bytes = bytes_for(wanted);
    if (bytes >= LARGE_BLOCK && !exact && is_temporary(scope, bytes)) {
        // This memory is not kept after the scope. So room that is not used costs little, but every copy on the way to the
        // final size does.
        wanted = std::max(4 * std::uint64_t{capacity}, needed);
        bytes = bytes_for(wanted);
    }
    if (bytes > MAX_BLOCK) [[unlikely]] {
        wanted = needed;
        bytes = least;
    }
    if (head.state() == State::roomy && signpost == 0 && front_at(before) == 0) {
        const std::uint64_t had = round_up(std::uint64_t{capacity} * element.size);
        if (extend_block(scope, before + had, static_cast<std::uint32_t>(bytes - had))) {
            set_room(before, static_cast<std::uint32_t>(wanted));
            return true;
        }
    }
    std::byte* block = allocate(scope, static_cast<std::uint32_t>(bytes + sizeof(Room)), may_fail || bytes != least ? Need::wish : Need::must);
    if (block == nullptr) [[unlikely]] {
        wanted = needed;
        block = bytes == least ? nullptr : allocate(scope, static_cast<std::uint32_t>(least + sizeof(Room)), may_fail ? Need::wish : Need::must);
        if (block == nullptr) {
            return false;
        }
    }
    const std::uint32_t front = static_cast<std::uint32_t>(front_size(wanted, signpost));
    block += front + sizeof(Room);
    if (before != nullptr) {
        if (had_signs) {
            move_in_order(before, block, kept, element);
        } else {
            std::memcpy(block, before, std::size_t{kept} * element.size);
            if (element.slot_count != 0) {
                follow_move(block, kept, element, block - before);
            }
        }
        old.hold(scope, extent_of(head, element.size, 0));
    }
    set_room(block, static_cast<std::uint32_t>(wanted), front | (had_signs ? IN_USE : 0));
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
// The same for elements. False also if it has a block.
XBUFFER_INLINE bool try_first_room(Head& head, const Table& element, std::uint64_t count) noexcept {
    return !head.in_block() && count <= MAX_BLOCK &&
           try_first_block(head, round_up(count * element.size) + sizeof(Room), static_cast<std::uint32_t>(count)) != nullptr;
}
// Room for `needed` elements, where nothing that the caller still needs lies in the old block.
XBUFFER_NOINLINE void make_room(Head& head, const Table& element, std::uint64_t needed) {
    if (!try_first_room(head, element, needed)) {
        make_room_slowly(head, element, needed);
    }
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
XBUFFER_NOINLINE void grow_exactly(Head& head, const Table& element, std::size_t count) {
    Outgrown old;
    static_cast<void>(grow(head, element, count, head.size, old, Need::exact));
}
XBUFFER_NOINLINE void reserve(Head& head, const Table& element, std::size_t count) {
    if (count == 0 || try_first_room(head, element, count)) {
        return;
    }
    if (!head.in_block()) {
        make_room_slowly(head, element, count);
    } else if (count > capacity_of(head, head.data())) {
        grow_exactly(head, element, count);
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
        if (capacity != 0 && front_at(data) == 0 && is_last(*scope, data + had) && !is_held(*scope, data) && take_from_end(*scope, more) != nullptr) {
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
    std::uint32_t front = 0;
    if (head.state() == State::roomy) {
        front = front_at(head.data());
        set_room(head.data(), room_at(head.data()), front);
    } else {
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
        std::memset(block.start, 0, front);
        std::memset(block.start + front + sizeof(Room), 0, used - front - sizeof(Room));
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
            const std::uint32_t front = front_at(data);
            const std::uint32_t signs = front != 0 ? static_cast<std::uint32_t>(front_size(kept, element.signpost)) : 0;
            set_room(data, kept, signs | (has_signs_at(data) ? IN_USE : 0));
            release(scope, data + rest, had - rest);
            if (front != signs) {
                release(scope, data - sizeof(Room) - front, front - signs);
            }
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
XBUFFER_NOINLINE void wipe(std::byte* from, std::byte* to) noexcept { fill_zero(from, to); }
// The places that removed elements had at the end become 0 in a message of a marked type.
XBUFFER_INLINE void wipe_tail(Head& head, const Table& element, std::uint32_t before) noexcept {
    const std::size_t bytes = std::size_t{before - head.size} * element.size;
    if (bytes != 0 && gives_up_zeros(&head)) {
        std::byte* const from = head.data() + std::size_t{head.size} * element.size;
        fill_zero(from, from + bytes);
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
    std::byte* const data = head.data();
    if (scope != nullptr && !holds_too_much(head, data, TABLE, size)) [[likely]] {
        const std::uint32_t before = head.size;
        head.size = size;
        if (scope->buffer->clean) {
            wipe(data + std::size_t{size} * TABLE.size, data + std::size_t{before} * TABLE.size);
        }
        return;
    }
    remove_tail_slowly(head, TABLE, size);
}

// An entry that comes or goes ends the references to the others. For AddressSanitizer all of them go to another block.
XBUFFER_INLINE void leave_block([[maybe_unused]] Head& head, [[maybe_unused]] const Table& entry,
                                [[maybe_unused]] Outgrown& old) noexcept {
#if XBUFFER_POISON
    Scope& scope = scope_of(&head);
    const Extent before = extent_of(head, entry.size, 0);
    std::byte* const block = before.bytes <= LARGE_BLOCK ? allocate(scope, before.bytes, Need::wish) : nullptr;
    if (block != nullptr) {   // else it takes too long, or there is no memory
        std::byte* const data = block + (head.data() - before.start);
        std::memcpy(block, before.start, before.bytes);
        follow_move(data, head.size, entry, block - before.start);
        head.point(data, head.state());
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
XBUFFER_NOINLINE std::byte* pack_at_top(Scope& scope, const Head& from, const Table& element, std::uint64_t bytes) noexcept {
    Buffer& buffer = *scope.buffer;
    std::byte* const block = scope.start + buffer.used;
    std::byte* const limit = scope.start + buffer.zeroed;
    if (buffer.free.bytes != 0 || bytes > buffer.zeroed - buffer.used) {
        return nullptr;
    }
    std::byte* const end = pack_elements<Form::compact, Copies::tight>(from, block, element, bytes, limit);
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
        block = pack_at_top(scope_of(&to), from, element, bytes);
    }
    if (block == nullptr) {
        const std::uint64_t all = bytes + (element.slot_count != 0 ? compact_below(source, size, element) : 0);
        if (all > MAX_BLOCK) [[unlikely]] {
            fail_large_container();
        }
        block = allocate(scope_of(&to), static_cast<std::uint32_t>(all));
        pack_elements<Form::compact, Copies::tight>(from, block, element, bytes, block + all);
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

}  // namespace xbuffer::image
