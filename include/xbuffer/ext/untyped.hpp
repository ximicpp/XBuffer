// Messages whose C++ type the program does not have: C# describes its types at run time. This makes from the description the
// tables that the compiler makes from a C++ type; the core then packs, copies and compares such messages as all others.
// Changes of the content are in untyped_content.hpp. No application includes this; docs/rewrite/API.md, "Hooks".
#pragma once

#include <xbuffer/debug.hpp>
#include <xbuffer/image.hpp>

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
    Table entries;                      // of a map: of its entries
    const std::byte* start = nullptr;   // T{}, what new elements and values have; null if it is all zeros
};
static_assert(std::is_standard_layout_v<MadeType> && offsetof(MadeType, type) == 0);

XBUFFER_INLINE const MadeType& made_of(const Type& type) noexcept { return *reinterpret_cast<const MadeType*>(&type); }
// The table of the elements of a container.
inline const Table& elements_of(const MadeType& container) noexcept {
    return container.type.kind == Kind::string ? NO_ELEMENTS
           : container.type.kind == Kind::map  ? container.entries
                                               : made_of(*container.type.element).table;
}

template <class T>
T* take_constants(std::size_t count) noexcept {
    T* const memory = count != 0 ? static_cast<T*>(std::calloc(count, sizeof(T))) : nullptr;
    if (memory == nullptr && count != 0) {
        fail("no memory for the description of a type");
    }
    return memory;
}

// What show() finds, like TableParts in layout.hpp.
struct MadeParts {
    Slot* slots;
    Gap* gaps;
    Flag* flags;
    TableSize next;

    void container(const Type& type, std::uint32_t at) noexcept {
        const bool text = type.kind == Kind::string;
        const bool map = type.kind == Kind::map;
        const Table& elements = elements_of(made_of(type));
        slots[next.slots] = {at,  stride_of(type), &elements, map ? type.element : &NO_KEY, std::uint8_t{text},
                             map, elements.slot_count == 0};
        next.container(type, at);
    }
    void gap(std::uint32_t at, std::uint32_t size) noexcept {
        gaps[next.gaps] = {at, size};
        next.gap(at, size);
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
template <class Show>
Table table_of(std::uint32_t stride, Show show_in) noexcept {
    TableSize size;
    show_in(size);
    MadeParts parts{take_constants<Slot>(size.slots), take_constants<Gap>(size.gaps), take_constants<Flag>(size.flags), {}};
    show_in(parts);
    return {stride, 0, first_count_of(stride), size.slots, size.gaps, size.flags, parts.slots, parts.gaps, parts.flags};
}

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
    made.table = table_of(type.size, [&](auto& sink) { show(made.type, 0, sink); });
    if (type.kind == Kind::map) {
        made.entries = table_of(entry_size(type), [&](auto& sink) { show_entry(made.type, sink); });
        const bool text = type.element->kind == Kind::string;
        if (made.entries.slot_count > (text ? 1u : 0u)) {
            made.entries.signpost = signpost_size(text ? 8 : type.element->size);
        }
    }
    return made;
}

// The table that a Buffer needs. The name in the message stays.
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
    const std::uint32_t end = root_end(root.table);
    std::byte* const empty = reinterpret_cast<std::byte*>(take_constants<std::uint64_t>((end + COPY_SLACK) / 8));
    store(empty, make_header(made.table.fingerprint, end, message.to_players));
    if (root.start != nullptr) {
        std::memcpy(empty + sizeof(Header), root.start, root.type.size);
    }
    made.table.empty = object_at<Header>(empty);
    return made.table;
}

// ---------------------------------------------------------------- checks

// inspect_elements() of walk.hpp for a table that is known only now. `key` is NO_KEY if the elements are not entries.
bool inspect_elements(Inspection& inspection, const std::byte* element, std::uint32_t count, const Table& table,
                      const Type& key) noexcept;

// ONLY_HEADS: there is nothing to look at but the heads of the containers, as in most records. The rest needs so many registers
// that it would take as long as the heads do, even where there is none of it.
template <bool ONLY_HEADS>
bool inspect_elements_as(Inspection& outer, const std::byte* element, std::uint32_t count, const Table& table,
                         const Type& key) noexcept {
    // A copy, so that the compiler can keep it in registers: it has to take the bytes of the message for a part of `outer`.
    Inspection inspection = outer;
    const std::uint32_t stride = table.size;
    const Slot *const slots = table.slots, *const slots_end = slots + table.slot_count;
    for (std::uint32_t i = 0; i != count; ++i, element += stride) {
        for (std::uint32_t gap = 0; !ONLY_HEADS && gap != table.gap_count; ++gap) {
            inspection.bad |= inspect_gap(element, table.gaps[gap]);
        }
        for (std::uint32_t flag = 0; !ONLY_HEADS && flag != table.flag_count; ++flag) {
            inspection.bad |= inspect_flag(element, table.flags[flag]);
        }
        for (const Slot* slot = slots; slot != slots_end; ++slot) {
            const std::byte* data;
            std::uint32_t size;
            const Found found = inspect_head(inspection, *slot, element + slot->offset, data, size);
            if (found == Found::done) {
                continue;
            }
            outer = inspection;
            if (found == Found::stray) [[unlikely]] {
                return false;
            }
            if (slot->sorted && slot->key->kind != Kind::string) {
                for (std::uint32_t entry = 1; entry < size; ++entry) {
                    const std::byte* const at = data + std::size_t{entry} * slot->stride;
                    outer.bad |= compare_keys(*slot->key, at - slot->stride, at) >= 0;
                }
            }
            if ((!slot->plain || slot->element->gap_count != 0 || slot->element->flag_count != 0) &&
                !inspect_elements(outer, data, size, *slot->element, *slot->key)) {
                return false;
            }
            inspection = outer;
        }
        if (!ONLY_HEADS && key.kind == Kind::string && i != 0 && inspection.bad == 0) {
            inspection.bad = compare_keys(key, element - stride, element) >= 0;
        }
    }
    outer = inspection;
    return true;
}
inline bool inspect_elements(Inspection& inspection, const std::byte* element, std::uint32_t count, const Table& table,
                             const Type& key) noexcept {
    const bool only_heads = table.gap_count == 0 && table.flag_count == 0 && key.kind != Kind::string;
    return only_heads ? inspect_elements_as<true>(inspection, element, count, table, key)
                      : inspect_elements_as<false>(inspection, element, count, table, key);
}
// inspect_content() of walk.hpp: steps 6 and 7 of the table in docs/rewrite/API.md, "Receiving".
XBUFFER_NOINLINE XErrc inspect_content(XBytes message, const Table& table) noexcept {
    const Header header = load<Header>(message.data());
    if ((header.flags & CLEAN) == 0 || header.dead != 0 || header.free != 0) {
        return XErrc::not_compact;
    }
    const std::byte* const root = message.data() + sizeof(Header);
    Inspection inspection{message.data(), root_end(table), header.used, root_end(table)};
    inspection.bad = (std::uint64_t{header.flags} - CLEAN) | header.reserved;
    for (std::uint64_t i = table.size; i != round_up(table.size); ++i) {
        inspection.bad |= load<std::uint8_t>(root + i);
    }
    if (!inspect_elements(inspection, root, 1, table, NO_KEY)) {
        return inspection.bad != 0 ? XErrc::not_compact : XErrc::damaged;
    }
    return inspection.at == header.used && inspection.bad == 0 ? XErrc::ok : XErrc::damaged;
}

// How much of a message is looked at. sound: for a trusted link, what debug builds of a C++ program do.
enum class Care : std::uint8_t { header, sound, content };
XBUFFER_NOINLINE XErrc inspect(XBytes message, const Table& table, Care care, std::size_t limit) noexcept {
    if (const XErrc error = inspect_header(message, table, limit); error != XErrc::ok) {
        return error;
    }
    if (care == Care::content) {
        return inspect_content(message, table);
    }
    return care == Care::header || is_sound(message, table) ? XErrc::ok : XErrc::damaged;
}

// ---------------------------------------------------------------- receiving

inline XErrc take_as_it_is(XBytes, std::size_t) noexcept { return XErrc::ok; }   // it has been looked at

// Like XReceiver::load(), prepare() and XIncoming::commit(). The limit of an Incoming is that of its memory.
XBUFFER_NOINLINE XErrc load(Buffer& buffer, XBytes message, Care care, std::size_t limit) noexcept {
    if (care == Care::header && load_in_place(buffer, message, *buffer.table, limit)) {
        return XErrc::ok;
    }
    if (is_busy(buffer)) {
        return XErrc::busy;
    }
    if (const XErrc error = inspect(message, *buffer.table, care, limit); error != XErrc::ok) {
        return error;
    }
    return load(buffer, message, limit, &take_as_it_is).code();
}
XBUFFER_NOINLINE XErrc commit(Incoming& incoming, Buffer& target, std::size_t actual, Care care) noexcept {
    const Buffer& memory = incoming.memory;
    if (memory.data != nullptr && !is_busy(target) && actual <= incoming.size) {
        if (const XErrc error = inspect({memory.data, actual}, *memory.table, care, memory.limit); error != XErrc::ok) {
            return error;
        }
    }
    incoming.inspect = &take_as_it_is;
    return commit(incoming, target, actual);
}

}  // namespace xbuffer::image
