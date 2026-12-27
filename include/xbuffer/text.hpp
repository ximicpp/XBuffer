// What strings do with their blocks. A text of up to 10 characters lies in the head; a string that has changed keeps some room
// in its block. The rules at the top of content.hpp hold here too.
#pragma once

#include <xbuffer/content.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/keys.hpp>
#include <xbuffer/scope.hpp>
#include <xbuffer/walk.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace xbuffer::image {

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

// A string that has no block yet.
XBUFFER_NOINLINE void first_text_slowly(Head& head, std::string_view text) {
    if (text.size() <= INLINE_LENGTH) {
        require_scope(&head);
        head = short_string(text);
        return;
    }
    head.point(new_text(scope_of(&head), text), State::exact);
    head.size = static_cast<std::uint32_t>(text.size());
}
XBUFFER_NOINLINE void first_text(Head& head, std::string_view text) {
    // Most names. Calls nothing, so no registers have to be saved.
    Scope* const scope = near_scope(&head);
    if (scope != nullptr && text.size() > INLINE_LENGTH && text.size() <= SHORT_COPY) [[likely]] {
        const std::uint32_t size = static_cast<std::uint32_t>(text.size());
        const std::uint32_t bytes = static_cast<std::uint32_t>(round_up(size + 1));
        if (std::byte* const block = try_allocate(*scope, bytes)) [[likely]] {
            copy_block<Copies::tight>(block, reinterpret_cast<const std::byte*>(text.data()), bytes, size);
            head.point(block, State::exact);
            head.size = size;
            return;
        }
    }
    first_text_slowly(head, text);
}

XBUFFER_NOINLINE void replace_text(Head& head, std::string_view text) {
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
    } else {
        return first_text(head, text);
    }
    return replace_text(head, text);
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
