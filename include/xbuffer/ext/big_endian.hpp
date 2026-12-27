// Hosts with the highest byte first, such as IBM Z. A buffer there has its numbers in the order of the host, so a program
// reads and writes them as anywhere. The numbers of a message on its way have their lowest byte first: to_little_endian()
// converts the bytes before they are sent, to_host_order() those that have arrived. On all other hosts both do nothing.
// docs/rewrite/API.md, "Big-endian hosts".
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/image.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/receiver.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/type.hpp>
#include <xbuffer/walk.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>

namespace xbuffer {

namespace image {

inline constexpr bool LOWEST_BYTE_FIRST = std::endian::native == std::endian::little;

// ---------------------------------------------------------------- numbers

constexpr std::uint16_t swapped(std::uint16_t value) noexcept { return static_cast<std::uint16_t>(value >> 8 | value << 8); }
constexpr std::uint32_t swapped(std::uint32_t value) noexcept {
    return std::uint32_t{swapped(static_cast<std::uint16_t>(value))} << 16 | swapped(static_cast<std::uint16_t>(value >> 16));
}
constexpr std::uint64_t swapped(std::uint64_t value) noexcept {
    return std::uint64_t{swapped(static_cast<std::uint32_t>(value))} << 32 | swapped(static_cast<std::uint32_t>(value >> 32));
}
template <class I>
XBUFFER_INLINE void swap_numbers(std::byte* at, std::uint32_t count = 1) noexcept {
    for (; count != 0; --count, at += sizeof(I)) {
        store(at, swapped(load<I>(at)));
    }
}

// Every number in `count` values of this type, one behind the other. Of a container that is its size, unless characters are in
// its place: the word of a head has its lowest byte first on every host, and what is in its block is not part of the value.
template <const Type& TYPE>
XBUFFER_INLINE void swap_values(std::byte* at, std::uint32_t count) noexcept;

template <const Type& RECORD, std::uint32_t... FIELD>
XBUFFER_INLINE void swap_fields(std::byte* at, std::integer_sequence<std::uint32_t, FIELD...>) noexcept {
    // A list, because Clang folds no more than 256 operators.
    static_cast<void>(std::initializer_list<int>{
        (swap_values<*RECORD.fields[FIELD].type>(at + RECORD.fields[FIELD].offset, 1), 0)...});
}
template <const Type& TYPE>
XBUFFER_INLINE void swap_values([[maybe_unused]] std::byte* at, [[maybe_unused]] std::uint32_t count) noexcept {
    if constexpr (TYPE.kind == Kind::boolean || TYPE.kind == Kind::character || TYPE.kind == Kind::spare) {
        // A later version may have numbers in the bytes of an XSpare. This one hands them on as they came.
    } else if constexpr (TYPE.kind == Kind::array) {
        swap_values<*TYPE.element>(at, count * TYPE.count);
    } else if constexpr (TYPE.kind == Kind::optional || TYPE.kind == Kind::record) {
        for (; count != 0; --count, at += TYPE.size) {
            if constexpr (TYPE.kind == Kind::optional) {
                swap_values<*TYPE.element>(at, 1);
            } else {
                swap_fields<TYPE>(at, std::make_integer_sequence<std::uint32_t, TYPE.count>{});
            }
        }
    } else if constexpr (TYPE.kind == Kind::string || TYPE.kind == Kind::vector || TYPE.kind == Kind::map) {
        for (; count != 0; --count, at += sizeof(Head)) {
            if (TYPE.kind != Kind::string || (Head::word_at(at) & 3) != static_cast<std::uint32_t>(State::inline_string)) {
                swap_numbers<std::uint32_t>(at + offsetof(Head, size));
            }
        }
    } else if constexpr (TYPE.size == 2) {
        swap_numbers<std::uint16_t>(at, count);
    } else if constexpr (TYPE.size == 4) {
        swap_numbers<std::uint32_t>(at, count);
    } else if constexpr (TYPE.size == 8) {
        swap_numbers<std::uint64_t>(at, count);
    }
}
// The same for the elements of a container.
template <const Type& CONTAINER>
XBUFFER_INLINE void swap_elements([[maybe_unused]] std::byte* at, [[maybe_unused]] std::uint32_t count) noexcept {
    if constexpr (CONTAINER.kind == Kind::vector) {
        swap_values<*CONTAINER.element>(at, count);
    } else if constexpr (CONTAINER.kind == Kind::map) {
        for (; count != 0; --count, at += entry_size(CONTAINER)) {
            swap_values<*CONTAINER.element>(at, 1);
            swap_values<*CONTAINER.value>(at + value_offset(CONTAINER), 1);
        }
    }
}
inline void swap_header(std::byte* message) noexcept {
    swap_numbers<std::uint32_t>(message + offsetof(Header, used));
    swap_numbers<std::uint64_t>(message + offsetof(Header, type));
    swap_numbers<std::uint32_t>(message + offsetof(Header, dead), 2);   // and `free`
    swap_numbers<std::uint64_t>(message + offsetof(Header, reserved));
}

// ---------------------------------------------------------------- a message

// leaves: its numbers are no longer those of this host. arrives: they become so. compact: this too, but every block has to be
// where pack() puts it, and the walk ends at the first one that is not. Up to there inspect_content() goes the same way, so it
// can say what is wrong with the message, as on any other host.
enum class Way { leaves, arrives, arrives_compact };

// Walks through a message and converts it in place. It follows a head only when the numbers there are those of this host: what
// arrives is converted from the root to the leaves, what leaves from the leaves to the root. Nothing outside of the message is
// touched, whatever is in it. The blocks together are not larger than the message, so the walk is no longer than that either.
template <Way WAY>
class Conversion {
public:
    Conversion(std::byte* message, std::uint64_t blocks, std::uint64_t end) noexcept
        : mMessage(message), mInspection{message, blocks, end, blocks} {}

    // Everything behind the header. False: something leads out of the message, or the walk has ended before.
    template <const Type& ROOT>
    bool run(const Header& header) noexcept {
        std::byte* const root = mMessage + sizeof(Header);
        if constexpr (WAY != Way::leaves) {
            swap_values<ROOT>(root, 1);
        }
        const bool whole = containers<ROOT>(root) && (WAY == Way::arrives_compact || free_blocks(header));
        if constexpr (WAY == Way::leaves) {
            swap_values<ROOT>(root, 1);
        }
        return whole;
    }

private:
    // The containers in a value.
    template <const Type& TYPE>
    bool containers([[maybe_unused]] std::byte* at) noexcept {
        if constexpr (Layout<TYPE>::PLAIN) {
            return true;
        } else if constexpr (TYPE.kind == Kind::optional) {
            return containers<*TYPE.element>(at);
        } else if constexpr (TYPE.kind == Kind::array) {
            for (std::uint32_t i = 0; i != TYPE.count; ++i) {
                if (!containers<*TYPE.element>(at + std::size_t{i} * TYPE.element->size)) {
                    return false;
                }
            }
            return true;
        } else if constexpr (TYPE.kind == Kind::record) {
            return fields<TYPE>(at, std::make_integer_sequence<std::uint32_t, TYPE.count>{});
        } else {
            return container<TYPE>(at);
        }
    }
    template <const Type& RECORD, std::uint32_t... FIELD>
    bool fields(std::byte* at, std::integer_sequence<std::uint32_t, FIELD...>) noexcept {
        bool whole = true;
        static_cast<void>(std::initializer_list<bool>{
            (whole = whole && containers<*RECORD.fields[FIELD].type>(at + RECORD.fields[FIELD].offset))...});
        return whole;
    }
    template <const Type& TYPE>
    bool container(std::byte* place) noexcept {
        constexpr Slot slot = Layout<TYPE>::TABLE.slots[0];
        std::uint32_t size = Head::size_at(place);
        std::byte* data;
        if constexpr (WAY == Way::arrives_compact) {
            const std::byte* found = nullptr;
            if (const Found head = inspect_head(mInspection, slot, place, found, size); head != Found::elements) {
                return head == Found::done;
            }
            data = mMessage + (found - mMessage);
        } else {
            if ((Head::word_at(place) & 1) == 0) {
                return true;
            }
            data = block<TYPE>(place, size);
            if (data == nullptr) {
                return false;
            }
        }
        if constexpr (WAY != Way::leaves) {
            swap_elements<TYPE>(data, size);
        }
        bool whole = true;
        if constexpr (!slot.plain) {
            std::byte* element = data;
            for (std::uint32_t i = 0; i != size && whole; ++i, element += slot.stride) {
                whole = containers<*TYPE.element>(element);
                if constexpr (slot.sorted) {
                    whole = whole && containers<*TYPE.value>(element + value_offset(TYPE));
                }
            }
        }
        if constexpr (WAY == Way::leaves) {
            swap_elements<TYPE>(data, size);
        }
        return whole;
    }

    // The first element of a block in an image, or null if the block is not in it. Converts what lies in front of the elements.
    template <const Type& TYPE>
    std::byte* block(const std::byte* place, std::uint32_t size) noexcept {
        constexpr Slot slot = Layout<TYPE>::TABLE.slots[0];
        constexpr std::uint32_t signpost = slot.element->signpost;
        const std::uint64_t word = Head::word_at(place);
        const std::uint64_t at = static_cast<std::uint64_t>(place - mMessage) + (word & ~std::uint64_t{3});
        const std::uint64_t bytes = std::uint64_t{size} * slot.stride + slot.text;
        const std::uint64_t end = mInspection.end;
        const bool roomy = Head::has_room(word);
        const std::uint64_t start = mInspection.blocks + (roomy ? sizeof(Room) : 0);
        if (at % BLOCK_ALIGN != 0 || at < start || at > end || bytes > end - at || bytes > end - mBytes) {
            return nullptr;
        }
        mBytes += bytes;
        std::byte* const data = mMessage + at;
        if (roomy) {
            if constexpr (WAY != Way::leaves) {
                swap_numbers<std::uint32_t>(data - sizeof(Room), 2);
            }
            if constexpr (signpost != 0) {
                if (has_signs_at(data)) {
                    if (std::uint64_t{size} * signpost > at - start) {
                        return nullptr;
                    }
                    for (std::uint32_t i = 0; i != size; ++i) {
                        std::byte* const sign = signpost_at(data, i, signpost);
                        if constexpr (slot.key->kind != Kind::string) {   // the first characters of a text are no number
                            swap_values<*slot.key>(sign, 1);
                        }
                        swap_numbers<std::uint32_t>(sign + signpost - 4);
                    }
                }
            }
            if constexpr (WAY == Way::leaves) {
                swap_numbers<std::uint32_t>(data - sizeof(Room), 2);
            }
        }
        return data;
    }

    // The first words of the free blocks that lie in chains.
    bool free_blocks(const Header& header) noexcept {
        std::uint64_t free = header.dead;
        std::uint64_t chain = header.free;   // the first block of the next one
        if (free > mInspection.end) {
            return false;
        }
        while (chain != 0) {
            std::uint64_t next = chain;
            std::uint64_t size = 0;
            for (bool first = true; next != 0; first = false) {
                const std::uint64_t at = next * BLOCK_ALIGN;
                if (at < mInspection.blocks || at >= mInspection.end) {
                    return false;
                }
                const std::uint64_t before = load<std::uint64_t>(mMessage + at);
                const std::uint64_t after = swapped(before);
                const std::uint64_t link = WAY == Way::leaves ? before : after;
                store(mMessage + at, after);
                if (first) {
                    size = (std::uint64_t{chain_of(link)} + 1) * BLOCK_ALIGN;
                    chain = next_chain(link);
                }
                if (size > free) {
                    return false;   // more of them than bytes that are free: they lead in a circle
                }
                free -= size;
                next = next_in_chain(link);
            }
        }
        return true;
    }

    std::byte* mMessage;
    Inspection mInspection;      // its `at` and `bad` only for Way::arrives_compact
    std::uint64_t mBytes = 0;    // in the blocks so far, for the others
};

// On every host: so the tests can turn a message around and back on any of them.
template <class T>
XBUFFER_NOINLINE XErrc convert_leaving(std::span<std::byte> message) noexcept {
    constexpr const Table& table = MessageLayout<T>::TABLE;
    if (const XErrc error = inspect_header({message.data(), message.size()}, table, MAX_USED); error != XErrc::ok) {
        return error;
    }
    Conversion<Way::leaves> conversion(message.data(), root_end(table), message.size());
    const bool whole = conversion.template run<Described<T>::type>(load<Header>(message.data()));
    swap_header(message.data());
    return whole ? XErrc::ok : XErrc::damaged;
}
template <XLink L, class T>
XBUFFER_NOINLINE XErrc convert_arriving(std::span<std::byte> message, std::size_t limit) noexcept {
    constexpr const Table& table = MessageLayout<T>::TABLE;
    if (message.size() < sizeof(Header)) {
        return XErrc::damaged;
    }
    swap_header(message.data());
    if (const XErrc error = inspect_header({message.data(), message.size()}, table, limit); error != XErrc::ok) {
        return error;
    }
    constexpr Way way = L == XLink::untrusted ? Way::arrives_compact : Way::arrives;
    Conversion<way> conversion(message.data(), root_end(table), message.size());
    if (conversion.template run<Described<T>::type>(load<Header>(message.data()))) {
        return XErrc::ok;
    }
    // What is in a message that was converted to its end, the receiver checks. This only has to say why the walk has ended.
    if constexpr (L == XLink::untrusted) {
        return inspect<L, T>({message.data(), message.size()}, limit);
    }
    return XErrc::damaged;
}

// ---------------------------------------------------------------- the content of a buffer, for deltas

// The content of a buffer that is laid out, as it travels, in a buffer of the same type that was empty. That one has the same
// change number, and what it knows of its free blocks is right too, but not for reading.
template <class T>
XErrc copy_leaving(const Buffer& buffer, Buffer& copy) noexcept {
    XErrc error = image::copy(copy, buffer);
    if (error == XErrc::ok && copy.data == nullptr) {   // the content is T{}
        std::byte* data;
        error = open_image(copy, root_end(*copy.table), MAX_USED, data);
        copy.change = change_of(buffer);
    }
    return error == XErrc::ok ? convert_leaving<T>({copy.data, copy.used}) : error;
}
// And back, after a delta has changed the copy. Not ok: the buffer is as before.
template <class T>
XErrc copy_arriving(Buffer& copy, Buffer& buffer) noexcept {
    if (const XErrc error = convert_arriving<XLink::trusted, T>({copy.data, copy.used}, MAX_USED); error != XErrc::ok) {
        return error;
    }
    image_written(copy, !copy.unclean);
    return image::copy(buffer, copy);
}

// Bytes that a call can write to: std::string, std::vector, std::span<std::byte>.
template <class R>
concept WritableBytes = ByteRange<R> && !std::is_const_v<std::remove_reference_t<std::ranges::range_reference_t<R>>>;
template <WritableBytes R>
std::span<std::byte> writable_bytes(R& bytes) noexcept {
    return {reinterpret_cast<std::byte*>(std::ranges::data(bytes)), std::ranges::size(bytes)};
}

}  // namespace image

// Before a message is sent: what pack() wrote, or a copy of what borrow() gave. Not ok: it is no message of this type in the
// order of this host, for example because it was converted before.
template <class T, image::WritableBytes R>
XStatus to_little_endian(R&& message) noexcept {
    if constexpr (image::LOWEST_BYTE_FIRST) {
        return XErrc::ok;
    } else {
        return image::convert_leaving<T>(image::writable_bytes(message));
    }
}

// When a message has arrived, before the same receiver takes it with load(), view() or commit(), which check it as on any other
// host. Not ok: it is refused already, with the code that load() has for it there, and its bytes are of no use any more.
template <class T, XLink L, image::WritableBytes R>
XStatus to_host_order(const XReceiver<L>& receiver, R&& message) noexcept {
    if constexpr (image::LOWEST_BYTE_FIRST) {
        return XErrc::ok;
    } else {
        return image::convert_arriving<L, T>(image::writable_bytes(message), receiver.limit());
    }
}

}  // namespace xbuffer
