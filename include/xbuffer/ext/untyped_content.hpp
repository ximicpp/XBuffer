// Changes of containers whose element type is known only at run time. Each does what the function of the C++ container does that
// it names, so both leave the same bytes: tests/public/test_untyped.cpp compares them. Everything here belongs to an open scope,
// and the rules at the top of content.hpp hold. No application includes this.
#pragma once

#include <xbuffer/ext/untyped.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace xbuffer::image {

// ---------------------------------------------------------------- elements

// `count` values T{}.
XBUFFER_INLINE void make_new_ones(std::byte* at, std::size_t count, const MadeType& type) noexcept {
    if (type.start == nullptr) {
        std::memset(at, 0, count * type.type.size);
        return;
    }
    for (; count != 0; --count, at += type.type.size) {
        std::memcpy(at, type.start, type.type.size);
    }
}

// Values that come from a program in another language: bool becomes 0 or 1, and an XOptional without a value all zeros. The
// core and the receivers take that for granted.
XBUFFER_NOINLINE void clean_values(std::byte* value, std::size_t count, const Table& table) noexcept {
    for (; count != 0; --count, value += table.size) {
        for (const Flag *flag = table.flags, *const end = flag + table.flag_count; flag != end; ++flag) {
            std::byte* const at = value + flag->offset;
            for (std::uint32_t i = 0; i != flag->count; ++i) {
                at[i] = std::byte{at[i] != std::byte{0}};
            }
            if (flag->value != 0) {
                std::memset(at + 1, 0, flag->rest);
                if (at[0] == std::byte{0}) {
                    std::memset(at - flag->value, 0, flag->value);
                }
            }
        }
    }
}

// slide() of content.hpp: `count` elements go `moved` bytes up or down, at least the size of one.
XBUFFER_NOINLINE void slide(std::byte* elements, std::uint32_t count, std::ptrdiff_t moved, const Table& table) noexcept {
    const std::uint32_t slots = table.slot_count;
    if (slots == 0) {
        std::memmove(elements + moved, elements, std::size_t{count} * table.size);
        return;
    }
    const bool up = moved > 0;
    std::uint64_t words[MANY];
    for (std::uint32_t i = 0; i != count; ++i) {
        std::byte* const from = elements + std::size_t{up ? count - 1 - i : i} * table.size;
        for (std::uint32_t slot = 0; slot != slots; ++slot) {
            std::byte* const head = from + table.slots[slot].offset;
            const std::uint64_t word = Head::moved(Head::word_at(head), moved);
            if (slots <= MANY) {
                words[slot] = word;
            } else {
                Head::store_word(head, word);
            }
        }
        std::memcpy(from + moved, from, table.size);
        for (std::uint32_t slot = 0; slots <= MANY && slot != slots; ++slot) {
            Head::store_word(from + moved + table.slots[slot].offset, words[slot]);
        }
    }
}

// ---------------------------------------------------------------- lists

// XVector::emplace_back()
XBUFFER_NOINLINE std::byte* append(Head& head, const MadeType& element) {
    const std::uint32_t size = head.size;
    const std::uint64_t word = head.word();
    std::byte* data = Head::has_room(word) ? head.roomy_data(word) : nullptr;
    if (data == nullptr || size >= room_at(data)) {
        data = make_room_for_one(head, element.table, word);
    }
    std::byte* const place = data + std::size_t{size} * element.type.size;
    make_new_ones(place, 1, element);
    head.size = size + 1;
    return place;
}
// XVector::emplace(), and insert() for elements without containers
XBUFFER_NOINLINE std::byte* insert(Head& head, const MadeType& element, std::uint32_t index) {
    const Table& table = element.table;
    const std::uint32_t size = head.size;
    Outgrown old;
    if (table.slot_count == 0) {
        const std::uint64_t word = head.word();
        if (!Head::has_room(word) || size >= room_at(head.roomy_data(word))) {
            make_room_for_one(head, table, word);
        }
    } else if (size == (head.in_block() ? capacity_of(head, head.data()) : 0)) {
        static_cast<void>(grow(head, table, std::max(std::uint64_t{size} + 1, std::uint64_t{table.first_count}), size, old));
    }
    std::byte* const place = head.data() + std::size_t{index} * table.size;
    slide(place, size - index, table.size, table);
    make_new_ones(place, 1, element);
    head.size = size + 1;
    return place;
}

// XVector::erase()
XBUFFER_NOINLINE void erase(Head& head, const Table& element, std::uint32_t index, std::uint32_t count) noexcept {
    const std::uint32_t before = head.size;
    const std::uint32_t size = before - count;
    std::byte* const data = head.data();
    std::byte* const place = data + std::size_t{index} * element.size;
    const std::size_t gap = std::size_t{count} * element.size;
    if (count == 0) {
        return;
    }
    if (element.slot_count != 0) {
        release_below(scope_of(&head), place, count, element);
    }
    slide(place + gap, size - index, -static_cast<std::ptrdiff_t>(gap), element);
    head.size = size;
    if (count == 1 && element.slot_count == 0 && element.size <= 64) {
        std::memset(data + std::size_t{size} * element.size, 0, element.size);
    } else {
        wipe_tail(head, element, before);
    }
    after_removal(head, data, element, before);
}
// erase_if(), where the caller has asked its predicate before: bit i of `gone` is that of element i.
XBUFFER_NOINLINE void erase_marked(Head& head, const Table& element, const std::uint64_t* gone) noexcept {
    std::byte* const data = head.data();
    const std::uint32_t before = head.size;
    std::uint32_t written = 0;
    for (std::uint32_t read = 0; read != before; ++read) {
        std::byte* const at = data + std::size_t{read} * element.size;
        if ((gone[read / 64] >> read % 64 & 1) != 0) {
            release_below(scope_of(&head), at, 1, element);
            continue;
        }
        if (read != written) {
            slide(at, 1, -static_cast<std::ptrdiff_t>(std::size_t{read - written} * element.size), element);
        }
        ++written;
    }
    if (written != before) {
        head.size = written;
        wipe_tail(head, element, before);
        after_removal(head, data, element, before);
    }
}

// XVector::resize()
XBUFFER_NOINLINE void resize(Head& head, const MadeType& element, std::uint32_t count) {
    const std::uint32_t before = head.size;
    if (count < before) {
        return remove_tail_slowly(head, element.table, count);
    }
    if (count > (head.in_block() ? capacity_of(head, head.data()) : 0)) {
        make_room(head, element.table, count);
    }
    if (count != before) {
        make_new_ones(head.data() + std::size_t{before} * element.type.size, count - before, element);
        head.size = count;
    }
}
XBUFFER_NOINLINE void clear(Head& head, const Table& element) noexcept {
    require_scope(&head);
    clear_elements(head, element);
}
// XVector::assign() of a block of elements without containers, which can be a part of this very list
XBUFFER_NOINLINE void assign_block(Head& head, const Table& element, const void* from, std::uint32_t count) {
    if (count == 0) {
        return clear(head, element);
    }
    const std::uint32_t before = head.size;
    Outgrown old;
    if (count > (head.in_block() ? capacity_of(head, head.data()) : 0)) {
        static_cast<void>(grow(head, element, count, 0, old));
    }
    std::memmove(head.data(), from, std::size_t{count} * element.size);
    head.size = count;
    if (count < before) {
        wipe_tail(head, element, before);
        after_removal(head, head.data(), element, before);
    }
}

// ---------------------------------------------------------------- maps

XBUFFER_INLINE bool has_signs(const Head& head) noexcept { return head.state() == State::roomy && has_signs_at(head.data()); }
// The entry at this place in the order of the keys.
XBUFFER_INLINE std::byte* entry_at(Head& head, const Table& entry, std::uint32_t index) noexcept {
    std::byte* const data = head.data();
    return data + (has_signs(head) ? entry_of(signpost_at(data, index, entry.signpost), entry.signpost)
                                   : std::size_t{index} * entry.size);
}

// XMap::FEW_TO_MOVE and MANY_TO_MOVE
constexpr std::uint32_t few_to_move(const Table& entry) noexcept { return 512 / entry.size; }
constexpr std::uint32_t MANY_TO_MOVE = 128;

// XMap::write_sign() and write_signs()
XBUFFER_INLINE void write_sign(std::byte* data, std::uint32_t index, std::uint32_t place, const MadeType& map) noexcept {
    const std::uint32_t signpost = map.entries.signpost;
    std::byte* const sign = signpost_at(data, index, signpost);
    const std::byte* const key = data + place;
    if (map.type.element->kind == Kind::string) {
        store(sign, load<std::uint64_t>(bytes_at(text_at(key).data())));
    } else {
        store(sign + signpost - 8, std::uint32_t{0});   // behind a key of 1 or 2 bytes
        std::memcpy(sign, key, map.type.element->size);
    }
    set_entry(sign, signpost, place);
}
XBUFFER_NOINLINE void write_signs(Head& head, const MadeType& map) noexcept {
    std::byte* const data = head.data();
    for (std::uint32_t i = 0; i != head.size; ++i) {
        write_sign(data, i, i * map.entries.size, map);
    }
    set_room(data, room_at(data), front_at(data) | IN_USE);
}
// The signpost of an entry of this map. Not with last_not_above(): then GCC writes the searches of C++ maps in another way.
XBUFFER_NOINLINE std::byte* sign_of(Head& head, const MadeType& map, const std::byte* entry) noexcept {
    std::uint32_t first = 0;
    for (std::uint32_t end = head.size; end - first > 1;) {
        const std::uint32_t middle = first + (end - first) / 2;
        const bool above = compare_keys(*map.type.element, entry_at(head, map.entries, middle), entry) > 0;
        (above ? end : first) = middle;
    }
    return signpost_at(head.data(), first, map.entries.signpost);
}

// The key of a new entry: the bytes of a number, or a text.
struct NewKey {
    const std::byte* bytes;
    std::uint32_t length;
};

// XMap::insert(), and what operator[] does at the end. `index` is where the key belongs. Returns the new entry.
XBUFFER_NOINLINE std::byte* insert_entry(Head& head, const MadeType& map, std::uint32_t index, NewKey key) {
    const Table& table = map.entries;
    const bool text = map.type.element->kind == Kind::string;
    const std::uint32_t size = head.size;
    const std::uint32_t capacity = head.in_block() ? capacity_of(head, head.data()) : 0;
    const bool had_signs = has_signs(head);
    const bool signs = table.signpost != 0 && (had_signs || size - index > few_to_move(table));
    Outgrown old;   // the key can lie in it, or in an entry that moves
    alignas(8) std::byte copy[sizeof(Head)]{};
    std::byte* block = nullptr;
    if (!text) {
        std::memcpy(copy, key.bytes, key.length);   // up to 8 bytes
    }
    if (!text && !had_signs && index == size) {
        if (!head.has_room() || size == capacity) {
            make_room_for_one(head, table, head.word());
        }
    } else if (size == capacity) {
        const std::uint64_t needed = std::max(std::uint64_t{size} + 1, std::uint64_t{table.first_count});
        static_cast<void>(grow(head, table, needed, size, old, Need::must, signs));
    } else if (signs && front_at(head.data()) == 0) {
        static_cast<void>(grow(head, table, capacity, size, old, Need::exact, signs));
    } else {
        leave_block(head, table, old);
    }
    if (signs && !had_signs) {
        write_signs(head, map);
    }
    std::byte* const data = head.data();
    if (text) {
        const std::string_view characters(reinterpret_cast<const char*>(key.bytes), key.length);
        Head stored = short_string(characters.substr(0, characters.size() <= INLINE_LENGTH ? characters.size() : 0));
        if (characters.size() > INLINE_LENGTH) {
            block = new_text(scope_of(&head), characters);
            stored.size = key.length;
        }
        store(copy, stored);
    }
    std::byte* const entry = data + std::size_t{signs ? size : index} * table.size;
    if (!signs) {
        slide(entry, size - index, table.size, table);
    }
    std::memset(entry, 0, table.size);
    std::memcpy(entry, copy, map.type.element->size);
    make_new_ones(entry + value_offset(map.type), 1, made_of(*map.type.value));
    if (block != nullptr) {
        object_at<Head>(entry)->point(block, State::exact);
    }
    if (signs) {
        std::byte* const last = signpost_at(data, size, table.signpost);
        std::memmove(last, last + table.signpost, std::size_t{size - index} * table.signpost);
        write_sign(data, index, size * table.size, map);
    }
    head.size = size + 1;
    return entry;
}

// XMap::erase_at()
XBUFFER_NOINLINE void erase_entry(Head& head, const MadeType& map, std::uint32_t index) noexcept {
    const Table& table = map.entries;
    const std::uint32_t signpost = table.signpost;
    const std::uint32_t before = head.size;
    const std::uint32_t behind = before - 1 - index;
    if (signpost != 0 && !has_signs(head) && behind > few_to_move(table)) {
        Outgrown in_order;
        if ((head.has_room() && front_at(head.data()) != 0) ||
            (behind > MANY_TO_MOVE && grow(head, table, before, before, in_order, Need::exact_wish, true))) {
            write_signs(head, map);
        }
    }
    Outgrown old;
    leave_block(head, table, old);
    if (!has_signs(head)) {
        // As erase(), without what only lists do.
        std::byte* const place = head.data() + std::size_t{index} * table.size;
        release_below(scope_of(&head), place, 1, table);
        slide(place + table.size, behind, -static_cast<std::ptrdiff_t>(table.size), table);
        head.size = before - 1;
        wipe_tail(head, table, before);
        return after_removal(head, head.data(), table, before);
    }
    std::byte* const data = head.data();
    std::byte* const last = data + std::size_t{before - 1} * table.size;
    const std::uint32_t gap = entry_of(signpost_at(data, index, signpost), signpost);
    if (data + gap != last) {
        set_entry(sign_of(head, map, last), signpost, gap);
        release_below(scope_of(&head), data + gap, 1, table);
        slide(last, 1, data + gap - last, table);
    } else {
        release_below(scope_of(&head), last, 1, table);
    }
    std::byte* const last_sign = signpost_at(data, before - 1, signpost);
    std::memmove(last_sign + signpost, last_sign, std::size_t{behind} * signpost);
    head.size = before - 1;
    if (gives_up_zeros(&head)) {
        std::memset(last, 0, table.size);
        std::memset(last_sign, 0, signpost);
    }
    after_removal(head, data, table, before);
}

// XVector::reserve() and XMap::reserve()
XBUFFER_INLINE void reserve_elements(Head& head, const Table& element, std::uint32_t count) {
    if (count > head.size) {
        reserve(head, element, count);
    }
}
XBUFFER_NOINLINE void reserve_entries(Head& head, const MadeType& map, std::uint32_t count) {
    const Table& table = map.entries;
    if (table.signpost != 0 && count > few_to_move(table) && count > (head.in_block() ? capacity_of(head, head.data()) : 0)) {
        Outgrown old;
        static_cast<void>(grow(head, table, count, head.size, old, Need::exact, true));
    } else {
        reserve_elements(head, table, count);
    }
}

// ---------------------------------------------------------------- values

// XOptional::reset() and emplace(), for a value of this type
XBUFFER_NOINLINE void reset(std::byte* optional, const MadeType& value) noexcept {
    const std::uint32_t has = value.type.size;
    if (optional[has] != std::byte{0}) {
        release_below(scope_of(optional), optional, 1, value.table);
    }
    std::memset(optional, 0, std::size_t{has} + 1);
}
XBUFFER_NOINLINE std::byte* emplace(std::byte* optional, const MadeType& value) noexcept {
    reset(optional, value);
    optional[value.type.size] = std::byte{1};
    make_new_ones(optional, 1, value);
    return optional;
}

// to = from, as C++ assigns it: field by field, and containers with all that is in them.
XBUFFER_NOINLINE void assign(std::byte* to, const std::byte* from, const Type& type) {
    if (to == from) {
        return;
    }
    if (made_of(type).table.slot_count == 0) {
        std::memmove(to, from, type.size);
        return;
    }
    switch (type.kind) {
    case Kind::string:
        return set_string(*object_at<Head>(to), text_at(from));
    case Kind::vector:
    case Kind::map:
        return copy_elements(*object_at<Head>(to), *object_at<Head>(from), elements_of(made_of(type)));
    case Kind::optional: {
        const MadeType& value = made_of(*type.element);
        if (from[value.type.size] == std::byte{0}) {
            return reset(to, value);
        }
        if (to[value.type.size] == std::byte{0}) {
            static_cast<void>(emplace(to, value));
        }
        return assign(to, from, value.type);
    }
    case Kind::array:
        for (std::uint32_t i = 0; i != type.count; ++i) {
            assign(to + i * type.element->size, from + i * type.element->size, *type.element);
        }
        return;
    default:
        for (std::uint32_t i = 0; i != type.count; ++i) {
            assign(to + type.fields[i].offset, from + type.fields[i].offset, *type.fields[i].type);
        }
    }
}

}  // namespace xbuffer::image
