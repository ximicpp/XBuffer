// pack() for a type that the compiler knows: every step is a constant. The walk along the tables in walk.hpp writes the same
// bytes; small messages take twice as long with it.
#pragma once

#include <xbuffer/config.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/memory.hpp>
#include <xbuffer/message.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/walk.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>

namespace xbuffer::image {

// A string grows by filling it with zeros, which takes as long as packing a small message. Mostly it holds an earlier message
// of about this size: that one is written over, and the string grows only when a block does not fit.
struct Target {
    const Windows& source;
    std::byte* start;   // of the message
    std::byte* end;     // of what can be written so far
    void* bytes;        // a string or a vector with the capacity for `most`
    std::size_t most;   // all that the message can need, and COPY_SLACK
    std::byte* (*resize)(void* bytes, std::size_t size) noexcept;
};

// The functions write from `out` on and return where the next block goes.
//
// There are `bytes` behind `out` afterwards.
XBUFFER_INLINE void need_room(const std::byte* out, std::uint64_t bytes, Target& target) noexcept {
    if (bytes > static_cast<std::size_t>(target.end - out)) [[unlikely]] {
        target.end = target.resize(target.bytes, target.most) + target.most;
    }
}
// A block where there is no room for the slack: the last blocks of most messages. Or with AddressSanitizer, which knows where a
// block ends.
XBUFFER_NOINLINE std::byte* pack_last_block(const std::byte* content, std::uint64_t used, std::byte* out, Target& target) noexcept {
    const std::uint64_t bytes = round_up(used);
    need_room(out, bytes, target);
    store(out + bytes - 8, std::uint64_t{0});
    std::memcpy(out, content, static_cast<std::size_t>(used));
    return out + bytes;
}
// The content of a container, and its handle at `to`.
XBUFFER_INLINE std::byte* pack_block(const std::byte* content, std::byte* to, std::uint32_t size, std::uint64_t used, std::byte* out,
                                     Target& target) noexcept {
    const std::uint64_t bytes = round_up(used);
    store(to, Handle{static_cast<std::uint32_t>(out - target.start) + EXACT, size});
    if (XBUFFER_POISON || bytes + COPY_SLACK > static_cast<std::size_t>(target.end - out)) {
        return pack_last_block(content, used, out, target);
    }
    if (bytes <= COPY_SLACK) [[likely]] {
        std::memcpy(out, content, COPY_SLACK);
    } else {
        std::memcpy(out, content, static_cast<std::size_t>(bytes));
    }
    // From the source: what was just copied to `out` may still be on its way there.
    store(out + bytes - 8, load<std::uint64_t>(content + bytes - 8) & ~std::uint64_t{0} >> 8 * (bytes - used));
    return out + bytes;
}

// One copy of the code for all types: a text that is not in its handle, and the elements of a list, whose own containers are not
// looked at.
XBUFFER_NOINLINE std::byte* pack_text(const Handle& source, std::byte* to, std::byte* out, Target& target) noexcept {
    const std::uint32_t size = source.size;
    const std::byte* const content = content_of(target.source, source);
    if (size <= LENGTH_IN_PLACE) [[unlikely]] {
        store(to, text_in_place(reinterpret_cast<const char*>(content), size));
        return out;
    }
    return pack_block(content, to, size, size, out, target);
}
XBUFFER_INLINE std::byte* pack_list(const Handle& source, std::byte* to, std::byte* out, Target& target, std::uint32_t stride) noexcept {
    const std::uint32_t size = source.size;
    if (size == 0) {
        store(to, Handle{});
        return out;
    }
    return pack_block(content_of(target.source, source), to, size, std::uint64_t{size} * stride, out, target);
}
XBUFFER_NOINLINE std::byte* pack_any_list(const Handle& source, std::byte* to, std::byte* out, Target& target, std::uint32_t stride) noexcept {
    return pack_list(source, to, out, target, stride);
}
XBUFFER_NOINLINE std::byte* pack_map(const Handle& source, std::byte* to, std::byte* out, Target& target, const MapShape& shape) noexcept {
    const std::uint32_t size = source.size;
    if (size == 0) {
        store(to, Handle{});
        return out;
    }
    const std::uint64_t bytes = shape.bytes(size, false);
    need_room(out, bytes, target);
    store(to, Handle{static_cast<std::uint32_t>(out - target.start) + EXACT, size});
    copy_entries(out, parts_of(target.source, source, shape), size, 0, shape);
    return out + bytes;
}

// The first container that differs from this one only in its place.
constexpr std::size_t first_like(const Table& table, std::size_t slot) {
    const Contents& same = table.slots[slot].contents;
    std::size_t i = 0;
    while (table.slots[i].contents.kind != same.kind || table.slots[i].contents.element != same.element ||
           table.slots[i].contents.value != same.value) {
        ++i;
    }
    return i;
}
// The code for a type is written out for each container. Of more than this many, say an array of 300 texts, it is a loop:
// otherwise a compiler takes minutes, and Clang folds no more than 256.
constexpr std::uint32_t MANY = 32;

template <const Table& TABLE>
std::byte* pack_known(const std::byte* from, std::byte* to, std::uint32_t count, std::byte* out, Target& target) noexcept;
template <const Table& TABLE>
XBUFFER_INLINE std::byte* pack_slots(const std::byte* from, std::byte* to, std::byte* out, Target& target) noexcept;

// The entries of a map were copied in the order of their keys to `block`: now what is below them.
template <const Table& KEY, const Table& VALUE>
std::byte* pack_below_map(const Handle& source, std::byte* block, std::byte* out, Target& target) noexcept {
    constexpr MapShape SHAPE{KEY.size, VALUE.size, VALUE.slot_count != 0 || VALUE.size > MAX_MOVED_VALUE};
    const std::uint32_t size = source.size;
    const Parts parts = parts_of(target.source, source, SHAPE);
    if constexpr (KEY.slot_count != 0) {
        out = pack_known<KEY>(parts.keys, block, size, out, target);
    }
    if constexpr (VALUE.slot_count + VALUE.flag_count != 0) {
        std::byte* to = block + SHAPE.places(size);
        for (std::uint32_t i = 0; i != size; ++i, to += VALUE.size) {
            out = pack_known<VALUE>(parts.value(i, SHAPE), to, 1, out, target);
        }
    }
    return out;
}

// One container. Its record was copied from `from` to `to`, byte for byte.
template <const Table& TABLE, std::size_t SLOT>
XBUFFER_INLINE std::byte* pack_slot(const std::byte* from, std::byte* to, std::byte* out, Target& target) noexcept {
    constexpr Contents CONTENTS = TABLE.slots[SLOT].contents;
    const Handle& source = *object_at<Handle>(from);
    if (!source.in_block()) {
        return out;   // it came along with its record
    }
    if constexpr (CONTENTS.kind == Kind::string) {
        return pack_text(source, to, out, target);
    } else if constexpr (CONTENTS.kind == Kind::vector) {
        constexpr bool BELOW = CONTENTS.element->slot_count + CONTENTS.element->flag_count != 0;
        if constexpr (!BELOW && TABLE.fingerprint != 0) {   // a root: the lists of a short message are mostly in its root: there a call counts
            return pack_list(source, to, out, target, CONTENTS.stride);
        }
        std::byte* const end = pack_any_list(source, to, out, target, CONTENTS.stride);
        if constexpr (BELOW) {
            return pack_known<*CONTENTS.element>(content_of(target.source, source), out, source.size, end, target);
        }
        return end;
    } else {
        std::byte* const end = pack_map(source, to, out, target, CONTENTS.map);
        if constexpr (CONTENTS.element->slot_count + CONTENTS.value->slot_count + CONTENTS.value->flag_count != 0) {
            return pack_below_map<*CONTENTS.element, *CONTENTS.value>(source, out, end, target);
        }
        return end;
    }
}
template <const Table& TABLE, std::size_t... SLOT>
XBUFFER_INLINE std::byte* pack_each_slot(const std::byte* from, std::byte* to, std::byte* out, Target& target,
                                         std::index_sequence<SLOT...>) noexcept {
    if constexpr (TABLE.slot_count > MANY) {
        static constexpr decltype(&pack_slot<TABLE, 0>) STEPS[]{&pack_slot<TABLE, first_like(TABLE, SLOT)>...};
        for (std::uint32_t i = 0; i != TABLE.slot_count; ++i) {
            out = STEPS[i](from + TABLE.slots[i].offset, to + TABLE.slots[i].offset, out, target);
        }
    } else {
        ((out = pack_slot<TABLE, SLOT>(from + TABLE.slots[SLOT].offset, to + TABLE.slots[SLOT].offset, out, target)), ...);
    }
    return out;
}
constexpr bool has_optionals(const Table& table) {
    bool result = false;
    for (std::uint32_t i = 0; i != table.flag_count; ++i) {
        result = result || table.flags[i].value != 0;
    }
    return result;
}
template <const Table& TABLE>
XBUFFER_INLINE std::byte* pack_slots(const std::byte* from, std::byte* to, std::byte* out, Target& target) noexcept {
    if constexpr (has_optionals(TABLE)) {
        clear_absent(to, TABLE);
    }
    return pack_each_slot<TABLE>(from, to, out, target, std::make_index_sequence<TABLE.slot_count>{});
}
template <const Table& TABLE>
std::byte* pack_known(const std::byte* from, std::byte* to, std::uint32_t count, std::byte* out, Target& target) noexcept {
    if constexpr (TABLE.slot_count != 0 || has_optionals(TABLE)) {
        for (; count != 0; --count, from += TABLE.size, to += TABLE.size) {
            out = pack_slots<TABLE>(from, to, out, target);
        }
    }
    return out;
}

// The whole message, where at least the root has room. Returns its size.
template <const Table& TABLE>
XBUFFER_INLINE std::uint32_t pack_message(Target& target) noexcept {
    constexpr std::uint64_t BYTES = round_up(TABLE.size);
    const std::byte* const root = target.source.first + sizeof(Header);
    std::byte* const to = target.start + sizeof(Header);
    store(to + BYTES - 8, std::uint64_t{0});
    std::memcpy(to, root, TABLE.size);
    const std::byte* const end = pack_slots<TABLE>(root, to, to + BYTES, target);
    const std::uint32_t used = static_cast<std::uint32_t>(end - target.start);
    store(target.start, make_header(TABLE.fingerprint, used, true));
    return used;
}

// What is written at most: pack() never writes more than there is.
XBUFFER_INLINE std::size_t pack_bound(const Space& space) noexcept { return std::size_t{space.end} + COPY_SLACK; }

// A program that packs and never calls tidy(), borrow() or next() keeps all that is dead. A debug build says so once.
constexpr std::uint32_t MIN_BYTES_TO_SAY = 16384;
XBUFFER_COLD void say_untidy() noexcept {
    static std::atomic<bool> said{false};
    if (!said.exchange(true, std::memory_order_relaxed)) {
        std::fputs("XBuffer: pack() writes less than a quarter of a message, because the rest is not in use. "
                   "tidy() after each round of changes gives it back (said once)\n",
                   stderr);
    }
}
XBUFFER_INLINE void look_at_pack([[maybe_unused]] const Space& space, [[maybe_unused]] std::uint32_t used) noexcept {
    if constexpr (XBUFFER_DEBUG != 0) {
        if (space.end >= MIN_BYTES_TO_SAY && used < space.end / 4) {
            say_untidy();
        }
    }
}

// Into a string or a vector of the program, which can throw when it takes memory.
template <class Bytes>
XBUFFER_NOINLINE void make_size(Bytes& out, std::size_t bytes) {
    out.resize(bytes);
}
template <const Table& TABLE, class Bytes>
XErrc pack_to(const Space& space, Bytes& out) {
    if (is_held(space)) [[unlikely]] {
        return XErrc::busy;
    }
    const std::size_t most = pack_bound(space);
    if (out.capacity() < most || out.size() < most / 2 || out.size() < root_end(TABLE)) [[unlikely]] {
        make_size(out, most);
    }
    std::byte* const start = reinterpret_cast<std::byte*>(out.data());
    Target target{space.windows, start, start + out.size(), &out, most, [](void* bytes, std::size_t size) noexcept {
                      Bytes& it = *static_cast<Bytes*>(bytes);
                      const auto* const before = it.data();
                      it.resize(size);   // takes no memory: it has the capacity
                      if (it.data() != before) [[unlikely]] {
                          fail("a string moved its characters although it had the capacity");
                      }
                      return reinterpret_cast<std::byte*>(it.data());
                  }};
    const std::uint32_t used = pack_message<TABLE>(target);
    look_at_pack(space, used);
    if (out.size() != used) {
        out.resize(used);
    }
    return used <= space.limit ? XErrc::ok : XErrc::over_limit;
}
template <const Table& TABLE>
XWire pack_into(const Space& space, std::byte* out, std::size_t bytes) noexcept {
    if (is_held(space) || bytes < pack_bound(space)) [[unlikely]] {
        return pack_into(space, out, bytes);
    }
    Target target{space.windows, out, out + bytes, nullptr, 0, nullptr};
    const std::uint32_t used = pack_message<TABLE>(target);
    look_at_pack(space, used);
    return XWire(XBytes(out, used), used <= space.limit ? XErrc::ok : XErrc::over_limit);
}

}  // namespace xbuffer::image
