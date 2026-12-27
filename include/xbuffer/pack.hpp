// pack() for a type that the compiler knows: every step is a constant. The walk along the tables in walk.hpp writes the same
// bytes; small messages take twice as long with it.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/memory.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/storage.hpp>
#include <xbuffer/walk.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace xbuffer::image {

// A string grows by filling it with zeros, which takes as long as packing a small message. Mostly it holds an earlier message
// of about this size: that one is written over, and the string grows only when a block does not fit.
struct Target {
    std::byte* end;    // of what can be written so far
    void* bytes;       // a string or a vector with the capacity for `most`
    std::size_t most;  // all that the message can need, and COPY_SLACK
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
// A block where there is no room for the slack: the last blocks of most messages.
XBUFFER_NOINLINE std::byte* pack_last_block(const std::byte* data, std::uint64_t bytes, std::uint64_t content, std::byte* out,
                                            Target& target) noexcept {
    need_room(out, bytes, target);
    copy_block<Copies::tight>(out, data, bytes, content);
    return out + bytes;
}
// The elements of a container, and its head at `to`.
XBUFFER_INLINE std::byte* pack_block(const std::byte* data, std::byte* to, std::uint64_t bytes, std::uint64_t content,
                                     std::byte* out, Target& target) noexcept {
    Head::store_word(to, Head::word_of(static_cast<std::uint64_t>(out - to), State::exact));
    if (bytes + COPY_SLACK > static_cast<std::size_t>(target.end - out)) {
        return pack_last_block(data, bytes, content, out, target);
    }
    copy_block<Copies::wide>(out, data, bytes, content);
    return out + bytes;
}

// One copy of the code for all types: a string that is not in its head, and the elements of a list or a map, whose own
// containers are not looked at.
XBUFFER_NOINLINE std::byte* pack_string(const Head& source, std::byte* to, std::byte* out, Target& target) noexcept {
    const std::uint32_t size = source.size;
    if (size <= INLINE_LENGTH) [[unlikely]] {
        store(to, size == 0 ? Head{} : inline_head(reinterpret_cast<const char*>(source.data()), size));
        return out;
    }
    return pack_block(source.data(), to, round_up(std::uint64_t{size} + 1), size, out, target);
}
XBUFFER_INLINE std::byte* pack_list(const Head& source, std::byte* to, std::byte* out, Target& target,
                                    std::uint32_t stride) noexcept {
    const std::uint64_t content = std::uint64_t{source.size} * stride;
    if (content == 0) {
        store(to, Head{});
        return out;
    }
    return pack_block(source.data(), to, round_up(content), content, out, target);
}
XBUFFER_NOINLINE std::byte* pack_any_list(const Head& source, std::byte* to, std::byte* out, Target& target,
                                          std::uint32_t stride) noexcept {
    return pack_list(source, to, out, target, stride);
}

template <const Table& TABLE>
std::byte* pack_known(const std::byte* from, std::byte* to, std::uint32_t count, std::byte* out, Target& target) noexcept;
template <const Table& TABLE>
std::byte* pack_in_order(const Head& source, std::byte* to, std::byte* out, Target& target) noexcept;

// One container. Its record was copied from `from` to `to`, byte for byte.
template <const Table& TABLE, std::size_t SLOT>
XBUFFER_INLINE std::byte* pack_slot(const std::byte* from, std::byte* to, std::byte* out, Target& target) noexcept {
    constexpr Slot slot = TABLE.slots[SLOT];
    const Head& source = *object_at<Head>(from);
    if constexpr (slot.text != 0) {
        // A short one came along with its record.
        return source.state() == State::inline_string ? out : pack_string(source, to, out, target);
    } else if constexpr (slot.plain) {
        // The lists of a short message are mostly in its root, and there a call counts.
        return TABLE.message != nullptr ? pack_list(source, to, out, target, slot.stride)
                                        : pack_any_list(source, to, out, target, slot.stride);
    } else {
        if constexpr (slot.element->signpost != 0) {
            if (source.state() == State::roomy && source.size != 0 && has_signs_at(source.data())) {
                return pack_in_order<*slot.element>(source, to, out, target);
            }
        }
        std::byte* const end = pack_any_list(source, to, out, target, slot.stride);
        return pack_known<*slot.element>(source.data(), out, source.size, end, target);
    }
}
template <const Table& TABLE, std::size_t... SLOT>
XBUFFER_INLINE std::byte* pack_slots(const std::byte* from, std::byte* to, std::byte* out, Target& target,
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
template <const Table& TABLE>
std::byte* pack_known(const std::byte* from, std::byte* to, std::uint32_t count, std::byte* out, Target& target) noexcept {
    for (; count != 0; --count, from += TABLE.size, to += TABLE.size) {
        out = pack_slots<TABLE>(from, to, out, target, std::make_index_sequence<TABLE.slot_count>{});
    }
    return out;
}

// A map whose signposts tell the order of its entries.
template <const Table& TABLE>
std::byte* pack_in_order(const Head& source, std::byte* to, std::byte* out, Target& target) noexcept {
    const std::uint64_t bytes = round_up(std::uint64_t{source.size} * TABLE.size);
    need_room(out, bytes, target);
    Head::store_word(to, Head::word_of(static_cast<std::uint64_t>(out - to), State::exact));
    to = out;
    out += bytes;
    store(out - 8, std::uint64_t{0});
    const std::byte* const data = source.data();
    const std::byte* sign = signpost_at(data, 0, TABLE.signpost);
    for (std::uint32_t count = source.size; count != 0; --count, sign -= TABLE.signpost, to += TABLE.size) {
        const std::byte* const from = data + entry_of(sign, TABLE.signpost);
        std::memcpy(to, from, TABLE.size);
        out = pack_known<TABLE>(from, to, 1, out, target);
    }
    return out;
}

// The whole message at `start`, where at least the root has room. Returns its size.
template <const Table& TABLE>
XBUFFER_INLINE std::uint32_t pack_message(const std::byte* root, std::byte* start, Target& target) noexcept {
    constexpr std::uint64_t bytes = round_up(TABLE.size);
    std::byte* const to = start + sizeof(Header);
    store(to + bytes - 8, std::uint64_t{0});
    std::memcpy(to, root, TABLE.size);
    const std::byte* const end = pack_slots<TABLE>(root, to, to + bytes, target, std::make_index_sequence<TABLE.slot_count>{});
    const std::uint32_t used = static_cast<std::uint32_t>(end - start);
    write_header(start, TABLE.fingerprint, used, true);
    return used;
}

// Into a string or a vector of the program, which can throw when it takes memory.
template <class Bytes>
XBUFFER_NOINLINE void make_room(Bytes& out, std::size_t bytes) {
    out.resize(bytes);
}
template <const Table& TABLE, class Bytes>
XErrc pack_to(const Buffer& buffer, Bytes& out) {
    if (is_open(buffer)) [[unlikely]] {
        return XErrc::busy;
    }
    hint_at_padding(buffer);
    const std::size_t most = pack_bound(buffer);
    if (out.capacity() < most || out.size() < most / 2 || out.size() < root_end(TABLE)) [[unlikely]] {
        make_room(out, most);
    }
    std::byte* const start = reinterpret_cast<std::byte*>(out.data());
    Target target{start + out.size(), &out, most, [](void* bytes, std::size_t size) noexcept {
                      Bytes& it = *static_cast<Bytes*>(bytes);
                      const auto* const before = it.data();
                      it.resize(size);  // takes no memory: it has the capacity
                      if (it.data() != before) [[unlikely]] {
                          fail("a string moved its characters although it had the capacity");
                      }
                      return reinterpret_cast<std::byte*>(it.data());
                  }};
    const std::uint32_t used = pack_message<TABLE>(root_of(buffer), start, target);
    if (out.size() != used) {
        out.resize(used);
    }
    return XErrc::ok;
}
template <const Table& TABLE>
XWire pack_into(const Buffer& buffer, std::byte* out, std::size_t bytes) noexcept {
    if (is_open(buffer) || bytes < pack_bound(buffer)) [[unlikely]] {
        return pack_into(buffer, out, bytes);
    }
    hint_at_padding(buffer);
    Target target{out + bytes, nullptr, 0, nullptr};
    return XWire(XBytes(out, pack_message<TABLE>(root_of(buffer), out, target)));
}

}  // namespace xbuffer::image
