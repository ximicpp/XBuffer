#pragma once
// UL.send of the XBuffer runners: a march order written straight into a prepared
// frame. For each small element count a frame keeps its wire header and vector
// head; the record's scalars and the elements are copied into it. The bytes are
// those of save_compact without slack. (In the library until 2.5.0.)
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <type_traits>
#include <utility>
#include <xbuffer.hpp>

namespace slg {
namespace xd = xbuffer::detail;
namespace xs = xbuffer::schema;

// Root's member number Member is its only container, an XVector<Element>; Prefix
// is a plain struct with the scalar members before it.
template <class Root, class Prefix, std::size_t Member, class Element>
class PreparedFrameWriter {
    using Field = xs::member_t<Root, Member>;
    template <class T> using Indexes = std::make_index_sequence<xs::member_count_v<T>>;

    static_assert(xbuffer::is_wire_admitted_v<Root> && xd::compact_direct_supported<Root>());
    static_assert(std::is_same_v<typename Field::type, xbuffer::XVector<Element>>);
    static_assert(std::is_trivially_copyable_v<Element> && !xd::compact_has_heads<Element>());
    static_assert(std::is_standard_layout_v<Prefix> && std::is_trivially_copyable_v<Prefix>);
    static_assert(Member + 1 == xs::member_count_v<Root> && Field::offset + sizeof(typename Field::type) == sizeof(Root));
    static_assert(xs::member_count_v<Prefix> == Member && sizeof(Prefix) >= Field::offset);
    static_assert([]<std::size_t... I>(std::index_sequence<I...>) {
        return ((std::is_same_v<xs::member_type_t<Root, I>, xs::member_type_t<Prefix, I>> &&
                 xs::member_t<Root, I>::offset == xs::member_t<Prefix, I>::offset &&
                 !xd::compact_has_heads<xs::member_type_t<Root, I>>()) && ...);
    }(Indexes<Prefix>{}));
    XBUFFER_DETAIL_CHECK_SENT_COMPACT(Root);

    static constexpr auto root_bytes = xd::compact_root_end<Root>() - xbuffer::XWIRE_PAYLOAD_BEGIN;
    static constexpr auto max_bytes = (xbuffer::XBufferCore::MAX_PAYLOAD - xd::compact_root_end<Root>()) & ~std::size_t(7u);
    static constexpr auto elements_delta = static_cast<std::int32_t>(root_bytes - Field::offset);
    static constexpr std::align_val_t wire_alignment{64};

    struct Delete {
        void operator()(char* wire) const noexcept { ::operator delete(wire, wire_alignment); }
    };
    using Frame = std::unique_ptr<char, Delete>;
    std::array<Frame, 5> frames_;  // by element count
    Frame grown_;                  // for larger counts, refilled
    std::uint32_t grown_limit_ = 0;  // counts below it fit grown_
    const char* current_ = nullptr;

    static constexpr std::size_t element_bytes(std::size_t count) noexcept {
        return (count * sizeof(Element) + 7u) & ~std::size_t(7u);
    }
    static constexpr std::size_t used_bytes(std::size_t count) noexcept {
        return xbuffer::XWIRE_PAYLOAD_BEGIN + root_bytes + element_bytes(count);
    }

    static Frame make_frame(std::size_t count) {
        Frame frame(static_cast<char*>(::operator new(used_bytes(count), wire_alignment)));
        std::memset(frame.get(), 0, used_bytes(count));
        const auto header = xd::make_wire_header<Root>(used_bytes(count));
        std::memcpy(frame.get(), &header, sizeof(header));
        return frame;
    }
    XBUFFER_DETAIL_NOINLINE static char* open_frame(Frame& frame, std::size_t count) {
        frame = make_frame(count);
        const auto size = static_cast<std::uint32_t>(count);
        xd::write_container_head(frame.get() + sizeof(xbuffer::XWireHeader), Field::offset,
                                 size == 0 ? 0 : elements_delta, size, size);
        return frame.get();
    }
    XBUFFER_DETAIL_NOINLINE void grow(std::size_t count) {
        if (count > max_bytes / sizeof(Element))
            throw xbuffer::XException(xbuffer::XErrc::capacity_exceeded, "uplink frame exceeds the wire limit");
        grown_ = make_frame(count);
        grown_limit_ = static_cast<std::uint32_t>(count + 1);
    }

public:
    PreparedFrameWriter() = default;
    PreparedFrameWriter(const PreparedFrameWriter&) = delete;
    PreparedFrameWriter& operator=(const PreparedFrameWriter&) = delete;

    std::span<const std::byte> wire() const noexcept {
        if (!current_) return {};
        std::uint32_t used;
        std::memcpy(&used, current_ + offsetof(xbuffer::XWireHeader, used_bytes), sizeof(used));
        return {reinterpret_cast<const std::byte*>(current_), used};
    }

    // prepare(Prefix&) fills the scalars and returns the element count;
    // generate(i) gives element i. Returns the wire's size.
    template <class Prepare, class Generate>
        requires std::is_invocable_r_v<std::size_t, Prepare&, Prefix&> &&
                 std::is_nothrow_invocable_r_v<Element, Generate&, std::size_t>
    XBUFFER_DETAIL_INLINE std::size_t write(Prepare prepare, Generate generate) {
        Prefix root{};
        const auto count = std::size_t(prepare(root));
        char* output;
        if (count < frames_.size()) [[likely]] {
            auto& frame = frames_[count];
            output = frame ? frame.get() : open_frame(frame, count);
        } else {
            if (count >= grown_limit_) [[unlikely]] grow(count);
            output = grown_.get();
        }
        char* body = output + sizeof(xbuffer::XWireHeader);
        [&]<std::size_t... I>(std::index_sequence<I...>) XBUFFER_DETAIL_LAMBDA_INLINE {
            ((std::memcpy(body + xs::member_t<Prefix, I>::offset, &xs::member_t<Prefix, I>::get(root),
                          sizeof(typename xs::member_t<Prefix, I>::type))), ...);
        }(Indexes<Prefix>{});
        xd::zero_padding_bytes<Root>(body);
        if constexpr (root_bytes != sizeof(Root)) std::memset(body + sizeof(Root), 0, root_bytes - sizeof(Root));
        if (count >= frames_.size())
            xd::write_container_head(body, Field::offset, elements_delta, static_cast<std::uint32_t>(count),
                                     static_cast<std::uint32_t>(count));
        char* data = body + root_bytes;
        for (std::size_t i = 0; i < count; ++i) {
            char* element = data + i * sizeof(Element);
            ::new (static_cast<void*>(element)) Element(generate(i));
            xd::zero_padding_bytes<Element>(element);
        }
        if constexpr (sizeof(Element) % 8 != 0)
            std::memset(data + count * sizeof(Element), 0, element_bytes(count) - count * sizeof(Element));
        const auto used = static_cast<std::uint32_t>(used_bytes(count));
        if (count >= frames_.size())
            std::memcpy(output + offsetof(xbuffer::XWireHeader, used_bytes), &used, sizeof(used));
        current_ = output;
        return used;
    }
};
} // namespace slg
