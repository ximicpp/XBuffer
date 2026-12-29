// Messages whose C++ type the program does not have: C# and Python describe their types at run time. This makes from the
// description the tables that the compiler makes from a C++ type; content.hpp and message.hpp then work with such a message as
// with all others. What the functions there do not have, because in C++ it is made for each type, is at the end.
// No application includes this.
#pragma once

#include <xbuffer/check.hpp>
#include <xbuffer/content.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/keys.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/memory.hpp>
#include <xbuffer/search.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/type.hpp>
#include <xbuffer/walk.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <type_traits>

namespace xbuffer::image {

// ---------------------------------------------------------------- types

// A type with its tables. It is made once and stays for the rest of the process, as the constants of a C++ type do.
struct MadeType {
    Type type;                          // `element`, `value` and the types of the fields are those of a MadeType too
    Table table;                        // of a value of this type
    Contents contents;                  // of a string, a vector or a map
    const std::byte* start = nullptr;   // T{}, or null if it is all zeros
};
static_assert(std::is_standard_layout_v<MadeType> && offsetof(MadeType, type) == 0);

XBUFFER_INLINE const MadeType& made_of(const Type& type) noexcept { return *reinterpret_cast<const MadeType*>(&type); }

template <class T>
T* take_constants(std::size_t count) noexcept {
    T* const memory = count != 0 ? static_cast<T*>(std::calloc(count, sizeof(T))) : nullptr;
    if (memory == nullptr && count != 0) {
        fail("no memory for the description of a type");
    }
    return memory;
}

// contents_of() in layout.hpp, for a type that is known only now.
inline Contents made_contents(const Type& container) noexcept {
    if (container.kind == Kind::string) {
        return TEXT;
    }
    const Table& elements = made_of(*container.element).table;
    return container.kind != Kind::map ? list_of(*container.element, elements)
                                       : map_of(*container.element, elements, *container.value, made_of(*container.value).table);
}

// What show() finds, like TableParts in layout.hpp.
struct MadeParts {
    Slot* slots;
    Flag* flags;
    TableSize next;

    void container(const Type& type, std::uint32_t at) noexcept {
        slots[next.slots] = {at, made_of(type).contents};
        next.container(type, at);
    }
    void boolean(std::uint32_t at) noexcept {
        const std::uint32_t before = next.flags;
        next.boolean(at);
        if (next.flags != before) {
            flags[before] = {at, 1, 0, 0};
        } else {
            ++flags[before - 1].count;
        }
    }
    void optional(const Type& type, std::uint32_t at) noexcept {
        const std::uint32_t value = type.element->size;
        flags[next.flags] = {at + value, 1, value, type.size - value - 1};
        next.optional(type, at);
    }
};

// The types in the description have been made before. `start` has the bytes of T{} for a record, or is null; it is copied.
inline const MadeType& make_type(const Type& type, const std::byte* start = nullptr) noexcept {
    MadeType& made = *take_constants<MadeType>(1);
    made.type = type;
    const bool array = type.kind == Kind::array;
    const std::byte* const from = array ? made_of(*type.element).start : start;
    if (from != nullptr) {
        std::byte* const all = take_constants<std::byte>(type.size);
        const std::uint32_t size = array ? type.element->size : type.size;
        for (std::uint32_t at = 0; at != type.size; at += size) {
            std::memcpy(all + at, from, size);
        }
        made.start = all;
    }
    made.type.start = made.start;
    if (type.kind == Kind::string || type.kind == Kind::vector || type.kind == Kind::map) {
        made.contents = made_contents(type);
    }
    TableSize size;
    show(made.type, 0, size);
    MadeParts parts{take_constants<Slot>(size.slots), take_constants<Flag>(size.flags), {}};
    show(made.type, 0, parts);
    made.table = {type.size, size.slots, size.flags, parts.slots, parts.flags, made.start};
    return made;
}

// The table that a buffer needs, as MessageLayout has it. The name in the message stays.
inline const Table& make_message(const Message& message) noexcept {
    struct Made {
        Message message;
        Table table;
    };
    const MadeType& root = made_of(*message.type);
    Made& made = *take_constants<Made>(1);
    made.message = message;
    made.table = root.table;
    made.table.message = &made.message;
    made.table.fingerprint = fingerprint_of(message);
    // As EmptyMessage: a Room in front of the header, and zeros behind the root for copies that read a little more.
    const std::uint32_t end = root_end(root.table);
    std::byte* const memory = reinterpret_cast<std::byte*>(take_constants<std::uint64_t>((sizeof(Room) + end + COPY_SLACK) / 8));
    std::byte* const empty = memory + sizeof(Room);
    store(empty, make_header(made.table.fingerprint, end, message.to_players));
    if (root.start != nullptr) {
        std::memcpy(empty + sizeof(Header), root.start, root.type.size);
    }
    made.table.empty = object_at<Header>(empty);
    return made.table;
}

// ---------------------------------------------------------------- lists

// Removes the elements of which the bit in `gone` is set, that of element i in gone[i / 64], and keeps the order of the others:
// erase_if() of vector.hpp.
inline void erase_marked(Space& space, Handle& list, const Contents& contents, const std::uint64_t* gone) noexcept {
    const std::uint32_t size = list.size;
    const std::uint32_t stride = contents.stride;
    const auto is_gone = [&](std::uint32_t i) { return (gone[i / 64] >> i % 64 & 1) != 0; };
    std::uint32_t kept = 0;
    while (kept != size && !is_gone(kept)) {
        ++kept;
    }
    if (kept == size) {
        return;
    }
    std::byte* const elements = content_of(space.windows, list);
    will_write(space, elements + std::size_t{kept} * stride, (size - kept) * stride);
    will_end(space, elements + std::size_t{kept} * stride, (size - kept) * stride);
    for (std::uint32_t i = kept; i != size;) {
        std::uint32_t end = i;
        while (end != size && !is_gone(end)) {
            ++end;
        }
        if (end == i) {
            ++i;
            continue;
        }
        std::byte* to = elements + std::size_t{kept} * stride;
        std::byte* from = elements + std::size_t{i} * stride;
        if (contents.plain) {
            std::memmove(to, from, std::size_t{end - i} * stride);
        }
        for (; !contents.plain && i != end; ++i, ++kept, from += stride, to += stride) {
            std::swap_ranges(from, from + stride, to);   // one by one: what is below those to remove goes to the end with them
        }
        kept += end - i;
        i = end;
    }
    erase(space, list, contents, kept, size - kept);
}

// ---------------------------------------------------------------- maps

// search() of search.hpp.
XBUFFER_NOINLINE Found find_key(const Windows& windows, const Handle& map, const Contents& contents, NewKey key) noexcept {
    std::byte* const keys = content_of(windows, map);
    const std::uint32_t size = map.size;
    const Type& type = *contents.key;
    if (type.kind == Kind::string) {
        return search<XString>(windows, keys, size, {reinterpret_cast<const char*>(key.bytes), key.size});
    }
    if (type.kind != Kind::record) {
        return with_integer(type, [&]<class I>() { return search<I>(windows, keys, size, load<I>(key.bytes)); });
    }
    if (size == 0) {
        return {0, false};
    }
    const std::byte* const place = last_not_above(keys, size, type.size, [&](const std::byte* stored) {
        return compare_any_keys(type, stored, key.bytes) <= 0;
    });
    const int order = compare_any_keys(type, place, key.bytes);
    return found_at(place, keys, type.size, order);
}
// The value of the key at this index.
XBUFFER_INLINE std::byte* value_at(const Windows& windows, const Handle& map, const Contents& contents, std::uint32_t index) noexcept {
    return parts_of(windows, map, contents.map).value(index, contents.map);
}

}  // namespace xbuffer::image
