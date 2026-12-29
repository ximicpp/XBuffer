// The layout of a type as the library walks it: where its containers are, what they hold, and which of its bytes have only some
// values. Made from the description in type.hpp, flat, so that a walk over an element is one loop. What is rare goes along these
// tables, one copy of the code for all types; what runs in every round is made for each type from the same tables.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/type.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace xbuffer::image {

struct Table;

// What a container holds.
struct Contents {
    Kind kind;             // string, vector or map
    bool plain;            // no containers in it: its bytes are all there is
    std::uint8_t least;    // the bytes of its shortest block, 0 if a check has to look at more than the bytes behind the end
    MapShape map;          // of a map
    std::uint32_t stride;  // bytes of an element, or of a key; 1 for a string
    const Type* key;       // of a map; for all others a type that is no key
    const Table* element;  // of an element, or of a key; for a string a table with nothing in it
    const Table* value;    // of the value of a map; null for all others
};
// A container, at a fixed place of the type.
struct Slot {
    std::uint32_t offset;
    Contents contents;
};
// Bytes that are 0 or 1: `count` bool, or the one that says whether an XOptional has a value. Then `value` is the size of the
// value in front of it, and `rest` that of the zeros behind it.
struct Flag {
    std::uint32_t offset;
    std::uint32_t count;
    std::uint32_t value;
    std::uint32_t rest;
};

struct Table {
    std::uint32_t size;
    std::uint32_t slot_count;
    std::uint32_t flag_count;
    const Slot* slots;
    const Flag* flags;
    const void* start;               // the bytes of T{}, or null if they are all 0
    // Of a message:
    const Message* message = nullptr;
    const Header* empty = nullptr;   // the image of T{}, which every empty buffer shows
    std::uint64_t fingerprint = 0;
};

// The code for a type is written out for each container. Of more than this many, say an array of 300 texts, it is a loop:
// otherwise a compiler takes minutes, and Clang folds no more than 256.
inline constexpr std::uint32_t MANY = 32;

inline constexpr Type NO_KEY{Kind::record, 0, 1};
inline constexpr Table NO_ELEMENTS{1, 0, 0, nullptr, nullptr, nullptr};

// ---------------------------------------------------------------- from the description to the table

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

// The two sinks: one counts, the other writes. Neighboring bool are one flag.
struct TableSize {
    std::uint32_t slots = 0;
    std::uint32_t flags = 0;
    std::uint32_t boolean_end = 0;

    constexpr void container(const Type&, std::uint32_t) { ++slots; }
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
    std::array<Flag, SIZE.flags + 1> flags{};
    TableSize next;

    constexpr void container(const Type& type, std::uint32_t at) {
        containers[next.slots] = &type;
        offsets[next.slots] = at;
        next.container(type, at);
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

inline constexpr Contents TEXT{Kind::string, true, LENGTH_IN_PLACE + 1, {}, 1, &NO_KEY, &NO_ELEMENTS, nullptr};
inline constexpr Slot ONE_TEXT_SLOT{0, TEXT};
inline constexpr Table ONE_TEXT{sizeof(Handle), 1, 0, &ONE_TEXT_SLOT, nullptr, nullptr};
inline constexpr Contents TEXTS{Kind::vector, false, 0, {}, sizeof(Handle), &NO_KEY, &ONE_TEXT, nullptr};
constexpr Contents list_of(const Type& element, const Table& elements) noexcept {
    const bool plain = elements.slot_count == 0;
    return {Kind::vector, plain, plain && elements.flag_count == 0, {}, element.size, &NO_KEY, &elements, nullptr};
}
constexpr Contents map_of(const Type& key, const Table& keys, const Type& value, const Table& values) noexcept {
    const MapShape shape{key.size, value.size, values.slot_count != 0 || value.size > MAX_MOVED_VALUE};
    return {Kind::map, keys.slot_count + values.slot_count == 0, 0, shape, key.size, &key, &keys, &values};
}

template <const Type& TYPE>
struct Layout;

template <const Type& CONTAINER>
constexpr Contents contents_of() {
    if constexpr (CONTAINER.kind == Kind::string) {
        return TEXT;
    } else if constexpr (CONTAINER.kind != Kind::map) {
        return list_of(*CONTAINER.element, Layout<*CONTAINER.element>::TABLE);
    } else {
        return map_of(*CONTAINER.element, Layout<*CONTAINER.element>::TABLE, *CONTAINER.value, Layout<*CONTAINER.value>::TABLE);
    }
}

// The table of a type.
template <const Type& TYPE>
struct Layout {
    template <class Sink>
    static constexpr Sink shown() {
        Sink sink;
        show(TYPE, 0, sink);
        return sink;
    }
    static constexpr TableSize SIZE = shown<TableSize>();
    static constexpr TableParts<SIZE> PARTS = shown<TableParts<SIZE>>();
    static constexpr bool PLAIN = SIZE.slots == 0;
    static constexpr std::array<Slot, SIZE.slots + 1> SLOTS = []<std::size_t... I>(std::index_sequence<I...>) {
        return std::array<Slot, SIZE.slots + 1>{Slot{PARTS.offsets[I], contents_of<*PARTS.containers[I]>()}...};
    }(std::make_index_sequence<SIZE.slots>{});
    static constexpr Table TABLE{TYPE.size, SIZE.slots, SIZE.flags, SLOTS.data(), PARTS.flags.data(), TYPE.start};
};

// Of a C++ type: its table, whether it has no containers, and what a container of this type holds.
template <class T>
inline constexpr const Table& TABLE_OF = Layout<Described<T>::type>::TABLE;
template <class T>
inline constexpr bool IS_PLAIN = Layout<Described<T>::type>::PLAIN;
template <class C>
inline constexpr Contents CONTENTS_OF = contents_of<Described<C>::type>();

// ---------------------------------------------------------------- of a message

// The bytes from the header to the end of the root.
constexpr std::uint32_t root_end(const Table& table) noexcept {
    return static_cast<std::uint32_t>(sizeof(Header) + round_up(table.size));
}

// What an empty buffer reads and sends, and what its first change starts from. The default values of a message are constants.
template <class T>
struct EmptyMessage {
    alignas(BLOCK_ALIGN) Room none{};
    Header header;
    alignas(BLOCK_ALIGN) Constant<T> root{};
    alignas(BLOCK_ALIGN) std::byte behind[COPY_SLACK]{};   // for copies that read a little more
};

template <class T>
struct MessageLayout {
    static constexpr std::uint32_t ROOT_END = static_cast<std::uint32_t>(sizeof(Header) + round_up(sizeof(T)));
    static constexpr EmptyMessage<T> EMPTY{{}, make_header(xbuffer::fingerprint<T>(), ROOT_END, message_of<T>().to_players)};
    static_assert(offsetof(EmptyMessage<T>, header) == sizeof(Room));
    static_assert(offsetof(EmptyMessage<T>, root) == sizeof(Room) + sizeof(Header));
    static_assert(offsetof(EmptyMessage<T>, behind) == sizeof(Room) + ROOT_END);
    static constexpr Table TABLE = [] {
        Table table = TABLE_OF<T>;
        table.message = &message_of<T>();
        table.empty = &EMPTY.header;
        table.fingerprint = xbuffer::fingerprint<T>();
        return table;
    }();
};

}  // namespace xbuffer::image
