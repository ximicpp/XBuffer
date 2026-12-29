// The layout of a type as the library walks it: where its containers are, and which of its bytes have only some values. Made
// from the description in type.hpp, flat, so that a walk over an element is one loop.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/type.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace xbuffer::image {

struct Table;

// A container, at a fixed place of the type.
struct Slot {
    std::uint32_t offset;
    std::uint32_t stride;    // from one element to the next; 1 for a string
    const Table* element;    // of a map its entries; for a string a table with nothing in it
    const Type* key;         // of a map; for all others a type that is no key
    std::uint8_t text;       // 1 for a string, whose final zero takes a byte, 0 for all others
    bool sorted;             // a map
    bool plain;              // the elements have no containers: their bytes are all there is
};
// Bytes between the key and the value of an entry or behind them, which the library keeps at 0. The padding in the records of
// a program is not here: it goes along as the program left it, and nobody looks at it.
struct Gap {
    std::uint32_t offset;
    std::uint32_t size;
};
// Bytes that are 0 or 1: `count` bool, or the one that says whether an XOptional has a value. Then `value` is the size of the
// value in front of it, and `rest` that of the zeros behind it.
struct Flag {
    std::uint32_t offset;
    std::uint32_t count;
    std::uint32_t value;
    std::uint32_t rest;
};

// Elements in the first block of a container that grows element by element: 32 bytes of small ones, 4 of others, fewer of
// large ones. Most lists have more than one element, and each step on the way costs a copy and leaves a hole.
constexpr std::uint32_t first_count_of(std::uint32_t stride) noexcept {
    return stride < 8 ? 32 / stride : stride <= 64 ? 4 : stride < 256 ? 256 / stride : 1;
}

struct Table {
    std::uint32_t size;
    std::uint32_t signpost;      // of the entries of a map whose values have containers: signpost_size(). 0 for all others
    std::uint32_t first_count;   // elements in the first block of a container that grows
    std::uint32_t slot_count;
    std::uint32_t gap_count;
    std::uint32_t flag_count;
    const Slot* slots;
    const Gap* gaps;
    const Flag* flags;
    // Of a message:
    const Message* message = nullptr;
    const Header* empty = nullptr;   // the image of T{}
    std::uint64_t fingerprint = 0;
};

// The code for a type is written out for each container and each flag. Of more than this many, say an array of 300 texts, it is
// a loop: otherwise a compiler takes minutes, and Clang folds no more than 256.
constexpr std::uint32_t MANY = 32;
// The first container that differs from this one only in its place.
constexpr std::size_t first_like(const Table& table, std::size_t slot) {
    const Slot& same = table.slots[slot];
    std::size_t i = 0;
    while (table.slots[i].element != same.element || table.slots[i].key != same.key || table.slots[i].text != same.text) {
        ++i;
    }
    return i;
}

inline constexpr Type NO_KEY{Kind::record, 0, 1};
inline constexpr Table NO_ELEMENTS{1, 0, 1, 0, 0, 0, nullptr, nullptr, nullptr};

// ---------------------------------------------------------------- from the description to the table

// An entry of a map is a record {first, second}.
constexpr std::uint32_t value_offset(const Type& map) { return align_up(map.element->size, map.value->align); }
constexpr std::uint32_t entry_size(const Type& map) {
    const std::uint32_t align = map.element->align > map.value->align ? map.element->align : map.value->align;
    return align_up(value_offset(map) + map.value->size, align);
}
constexpr std::uint32_t stride_of(const Type& container) {
    switch (container.kind) {
    case Kind::string:
        return 1;
    case Kind::map:
        return entry_size(container);
    default:
        return container.element->size;
    }
}

// Shows the sink everything in a type that a table has, in the order of the bytes: container(type, offset), boolean(offset),
// optional(type, offset).
template <class Sink>
constexpr void show(const Type& type, std::uint32_t at, Sink& sink) {
    switch (type.kind) {
    case Kind::string:
    case Kind::vector:
    case Kind::map:
        sink.container(type, at);
        break;
    case Kind::boolean:
        sink.boolean(at);
        break;
    case Kind::optional:
        show(*type.element, at, sink);
        sink.optional(type, at);
        break;
    case Kind::array:
        for (std::uint32_t i = 0; i != type.count; ++i) {
            show(*type.element, at + i * type.element->size, sink);
        }
        break;
    case Kind::record:
        for (std::uint32_t i = 0; i != type.count; ++i) {
            show(*type.fields[i].type, at + type.fields[i].offset, sink);
        }
        break;
    default:
        break;
    }
}
// The same for an entry of a map, with gap(offset, size).
template <class Sink>
constexpr void show_entry(const Type& map, Sink& sink) {
    show(*map.element, 0, sink);
    if (map.element->size != value_offset(map)) {
        sink.gap(map.element->size, value_offset(map) - map.element->size);
    }
    show(*map.value, value_offset(map), sink);
    const std::uint32_t end = value_offset(map) + map.value->size;
    if (end != entry_size(map)) {
        sink.gap(end, entry_size(map) - end);
    }
}

// The two sinks: one counts, the other writes. Neighboring bool are one flag.
struct TableSize {
    std::uint32_t slots = 0;
    std::uint32_t gaps = 0;
    std::uint32_t flags = 0;
    std::uint32_t boolean_end = 0;

    constexpr void container(const Type&, std::uint32_t) { ++slots; }
    constexpr void gap(std::uint32_t, std::uint32_t) { ++gaps; }
    constexpr void boolean(std::uint32_t at) {
        flags += at != boolean_end || at == 0;
        boolean_end = at + 1;
    }
    constexpr void optional(const Type&, std::uint32_t) {
        ++flags;
        boolean_end = 0;
    }
};
template <TableSize SIZE>
struct TableParts {
    // One more than there are: an array has at least one element.
    std::array<const Type*, SIZE.slots + 1> containers{};
    std::array<std::uint32_t, SIZE.slots + 1> offsets{};
    std::array<Gap, SIZE.gaps + 1> gaps{};
    std::array<Flag, SIZE.flags + 1> flags{};
    TableSize next;

    constexpr void container(const Type& type, std::uint32_t at) {
        containers[next.slots] = &type;
        offsets[next.slots] = at;
        next.container(type, at);
    }
    constexpr void gap(std::uint32_t at, std::uint32_t size) {
        gaps[next.gaps] = {at, size};
        next.gap(at, size);
    }
    constexpr void boolean(std::uint32_t at) {
        const std::uint32_t before = next.flags;
        next.boolean(at);
        if (next.flags != before) {
            flags[before] = {at, 1, 0, 0};
        } else {
            ++flags[before - 1].count;
        }
    }
    constexpr void optional(const Type& type, std::uint32_t at) {
        const std::uint32_t value = type.element->size;
        flags[next.flags] = {at + value, 1, value, type.size - value - 1};
        next.optional(type, at);
    }
};

// The table of a type, or with ENTRIES of the entries of a map.
template <const Type& TYPE, bool ENTRIES = false>
struct Layout {
    template <class Sink>
    static constexpr Sink shown() {
        Sink sink;
        if constexpr (ENTRIES) {
            show_entry(TYPE, sink);
        } else {
            show(TYPE, 0, sink);
        }
        return sink;
    }
    static constexpr TableSize SIZE = shown<TableSize>();
    static constexpr TableParts<SIZE> PARTS = shown<TableParts<SIZE>>();
    static constexpr bool PLAIN = SIZE.slots == 0;

    template <const Type& CONTAINER>
    static constexpr Slot slot(std::uint32_t offset) {
        constexpr std::uint32_t stride = stride_of(CONTAINER);
        if constexpr (CONTAINER.kind == Kind::string) {
            return {offset, stride, &NO_ELEMENTS, &NO_KEY, 1, false, true};
        } else if constexpr (CONTAINER.kind == Kind::map) {
            using Entries = Layout<CONTAINER, true>;
            return {offset, stride, &Entries::TABLE, CONTAINER.element, 0, true, Entries::PLAIN};
        } else {
            using Elements = Layout<*CONTAINER.element>;
            return {offset, stride, &Elements::TABLE, &NO_KEY, 0, false, Elements::PLAIN};
        }
    }
    static constexpr std::array<Slot, SIZE.slots + 1> SLOTS = []<std::size_t... I>(std::index_sequence<I...>) {
        return std::array<Slot, SIZE.slots + 1>{slot<*PARTS.containers[I]>(PARTS.offsets[I])...};
    }(std::make_index_sequence<SIZE.slots>{});

    static constexpr std::uint32_t STRIDE = ENTRIES ? entry_size(TYPE) : TYPE.size;
    static constexpr std::uint32_t SIGNPOST = []() -> std::uint32_t {
        if constexpr (ENTRIES) {
            const bool text = TYPE.element->kind == Kind::string;
            return SIZE.slots > (text ? 1 : 0) ? signpost_size(text ? 8 : TYPE.element->size) : 0;
        }
        return 0;
    }();
    static constexpr Table TABLE{STRIDE,    SIGNPOST,   first_count_of(STRIDE), SIZE.slots,        SIZE.gaps,
                                 SIZE.flags, SLOTS.data(), PARTS.gaps.data(),     PARTS.flags.data()};
};

// The table of the elements of a container of this C++ type, for a map that of its entries.
template <class C>
constexpr const Table& elements_of() {
    if constexpr (Container<C>::kind == Kind::map) {
        return Layout<Described<C>::type, true>::TABLE;
    } else {
        return Layout<Described<typename Container<C>::element>::type>::TABLE;
    }
}

// The bytes from the header to the end of the root.
constexpr std::uint32_t root_end(const Table& table) noexcept {
    return static_cast<std::uint32_t>(sizeof(Header) + round_up(table.size));
}

// What an empty buffer reads and sends, and what its first edit() starts from. The default values of a message are constants.
template <class T>
struct EmptyMessage {
    Header header;
    alignas(BLOCK_ALIGN) T root{};
    alignas(BLOCK_ALIGN) std::byte behind[COPY_SLACK]{};   // for copies that read a little more
};

template <class T>
struct MessageLayout {
    static constexpr std::uint32_t ROOT_END = static_cast<std::uint32_t>(sizeof(Header) + round_up(sizeof(T)));
    static constexpr EmptyMessage<T> EMPTY{make_header(xbuffer::fingerprint<T>(), ROOT_END, message_of<T>().to_players)};
    static_assert(offsetof(EmptyMessage<T>, behind) == ROOT_END);
    static constexpr Table TABLE = [] {
        Table table = Layout<Described<T>::type>::TABLE;
        table.message = &message_of<T>();
        table.empty = &EMPTY.header;
        table.fingerprint = xbuffer::fingerprint<T>();
        return table;
    }();
};

}  // namespace xbuffer::image
