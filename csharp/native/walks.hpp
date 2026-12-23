#ifndef XBUFFER_CSHARP_WALKS_HPP
#define XBUFFER_CSHARP_WALKS_HPP

// The library's walks over a message, driven by an XType table instead of a
// C++ type: the full check, the compact wire and the relayouts. Each does what
// its template does, in the same order, so verdicts and bytes are the same
// (csharp/tests/native compares them). Strings have one type, so their part is
// the template itself.

#include "moves.hpp"
#include "../../xbuffer_runtime_root.hpp"

#if XBUFFER_DETAIL_BIG_ENDIAN
#error "XBuffer: the C# version has no big-endian build"
#endif

namespace xbuffer::csharp {

struct Head {
    std::int32_t delta;
    std::uint32_t size, capacity;
};
static_assert(sizeof(Head) == sizeof(XString) && sizeof(Head) == sizeof(XVector<int>));

template <class T>
XBUFFER_DETAIL_INLINE T load(const char* at) noexcept {
    T value;
    std::memcpy(&value, at, sizeof(T));
    return value;
}
inline const char* data_of(const char* head) noexcept { return head + load<std::int32_t>(head); }
inline const XString& text_at(const char* head) noexcept { return *reinterpret_cast<const XString*>(head); }
inline XString& text_at(char* head) noexcept { return *reinterpret_cast<XString*>(head); }

constexpr std::size_t block_bytes(std::size_t bytes) noexcept { return (bytes + 7u) & ~std::size_t(7u); }
inline std::size_t max_count(const XType& e) noexcept { return (XBufferCore::MAX_PAYLOAD - 8u) / std::uint32_t(e.size); }

// ---- the full check (detail::validate_wire_value) ---------------------------

template <class T>
bool ascending(const char* first, std::uint32_t count, std::uint32_t stride) noexcept {
    for (std::uint32_t i = 1; i < count; ++i)
        if (!fixed_detail::ordered_less(load<T>(first + std::size_t(i - 1) * stride), load<T>(first + std::size_t(i) * stride)))
            return false;
    return true;
}
inline bool ascending(std::int32_t order, const char* first, std::uint32_t count, std::uint32_t stride) noexcept {
    switch (order) {
        case XS_I8: return ascending<std::int8_t>(first, count, stride);
        case XS_U8: return ascending<std::uint8_t>(first, count, stride);
        case XS_I16: return ascending<std::int16_t>(first, count, stride);
        case XS_U16: return ascending<std::uint16_t>(first, count, stride);
        case XS_I32: return ascending<std::int32_t>(first, count, stride);
        case XS_U32: return ascending<std::uint32_t>(first, count, stride);
        case XS_I64: return ascending<std::int64_t>(first, count, stride);
        case XS_U64: return ascending<std::uint64_t>(first, count, stride);
        case XS_F32: return ascending<float>(first, count, stride);
        case XS_F64: return ascending<double>(first, count, stride);
        default:
            for (std::uint32_t i = 1; i < count; ++i)
                if (!fixed_detail::ordered_less(text_at(first + std::size_t(i - 1) * stride), text_at(first + std::size_t(i) * stride)))
                    return false;
            return true;
    }
}

void check_value(const XType& type, const char* at, detail::WireValidationContext& ctx);

XBUFFER_DETAIL_INLINE void check_member(const XType& type, const char* at, detail::WireValidationContext& ctx) {
    if (type.kind == XK_String) detail::validate_wire_value(text_at(at), ctx);
    else check_value(type, at, ctx);
}
inline void check_fields(const XType& type, const char* at, detail::WireValidationContext& ctx) {
    for (std::int32_t i = 0; i < type.fieldCount; ++i) check_member(*type.fieldType[i], at + type.fieldAt[i], ctx);
}

// The elements of a container of records, most of the work of a check: the
// table is read once, and one string per record (a name) needs no dispatch.
inline void check_records(const XType& type, const char* at, std::uint32_t count, detail::WireValidationContext& ctx) {
    const XType* const* const field = type.fieldType;
    const std::int32_t* const offset = type.fieldAt;
    const std::size_t stride = std::uint32_t(type.size), fields = std::uint32_t(type.fieldCount);
    if (fields == 1 && field[0]->kind == XK_String) {
        for (at += offset[0]; count != 0; --count, at += stride) detail::validate_wire_value(text_at(at), ctx);
        return;
    }
    for (; count != 0; --count, at += stride)
        for (std::size_t i = 0; i < fields; ++i) check_member(*field[i], at + offset[i], ctx);
}

inline void check_container(const XType& type, const char* at, detail::WireValidationContext& ctx) {
    const Head head = load<Head>(at);
    const XType& e = *type.elem;
    if (head.size > head.capacity || head.capacity > max_count(e)) [[unlikely]]
        detail::wire_reject("wire validation failed: container size exceeds capacity");
    if (head.capacity == 0) {
        if (head.delta != 0) detail::wire_reject("wire validation failed: empty container has invalid payload");
        return;
    }
    const std::size_t bytes = std::size_t(head.capacity) * std::uint32_t(e.size), block = block_bytes(bytes);
    const std::int32_t& delta = *reinterpret_cast<const std::int32_t*>(at);
    const char* first = nullptr;
    detail::checked_block(delta, block, ctx, first);
    if (!first) [[unlikely]] {
        detail::checked_relative(delta, ctx, first);
        detail::validate_storage_range(first, bytes, std::size_t(e.align), ctx,
                                       "wire validation failed: container payload out of bounds");
        detail::register_allocation(first, block, 8, ctx);
    }
    const std::uint32_t stride = std::uint32_t(e.size);
    if (e.check) {
        if (e.kind == XK_Record)
            check_records(e, first, head.size, ctx);
        else
            for (std::uint32_t i = 0; i < head.size; ++i) check_member(e, first + std::size_t(i) * stride, ctx);
    }
    if (type.kind != XK_Vector && !ascending(type.order, first, head.size, stride)) [[unlikely]]
        detail::wire_reject("wire validation: keys not strictly ordered");
}

inline void check_value(const XType& type, const char* at, detail::WireValidationContext& ctx) {
    switch (type.kind) {
        case XK_Plain:
        case XK_Char: return;
        case XK_Bool:
            if (load<unsigned char>(at) > 1) detail::wire_reject("wire validation: invalid bool representation");
            return;
        case XK_String: return detail::validate_wire_value(text_at(at), ctx);
        case XK_Record: return check_fields(type, at, ctx);
        default: return check_container(type, at, ctx);
    }
}

// ---- the compact wire and the relayouts --------------------------------------

inline std::uint32_t capacity_for(const XType& element, std::uint32_t count, std::uint32_t slack_div) noexcept {
    return element.kind == XK_Char ? count : detail::compact_capacity<int>(count, slack_div);
}

// detail::compact_value: the bytes of the blocks that `type` at `at` reaches.
template <class W>
void measure_value(const XType& type, const char* at, W& w) noexcept {
    for (std::int32_t i = 0; i < type.headCount; ++i) {
        const XType& t = *type.headType[i];
        const char* const head = at + type.headAt[i];
        if (t.kind == XK_String) {
            detail::compact_string(text_at(head), w);
            continue;
        }
        const XType& e = *t.elem;
        const std::uint32_t count = load<Head>(head).size;
        if (count == 0) continue;
        const std::size_t bytes = std::size_t(capacity_for(e, count, w.slack_div)) * std::uint32_t(e.size);
        if constexpr (std::is_same_v<W, detail::GrowthMeasure>) {
            if (!w.block_of(head, bytes)) continue;
        } else {
            if (!w.block(bytes)) continue;
        }
        if (e.headCount == 0) continue;
        const char* element = data_of(head);
        for (std::uint32_t k = 0; k < count; ++k, element += e.size) measure_value(e, element, w);
    }
}

// detail::direct_value: writes those blocks and the heads in the copy of `type`
// at w.base + `to`. `moves` gets the ranges of elements that views may name.
struct Source {
    const char* image;
    Moves* moves;   // null: the image stays, this is what is sent
};
template <class W>
void write_value(const XType& type, const char* at, std::size_t to, W& w, const Source& source) noexcept {
    for (std::int32_t i = 0; i < type.headCount; ++i) {
        const XType& t = *type.headType[i];
        const char* const head = at + type.headAt[i];
        const std::size_t head_to = to + std::uint32_t(type.headAt[i]);
        if (t.kind == XK_String) {
            detail::direct_string(text_at(head), head_to, w);
            continue;
        }
        const XType& e = *t.elem;
        const std::size_t size = std::uint32_t(e.size);
        const std::uint32_t count = load<Head>(head).size;
        if (count == 0) {
            detail::write_container_head(w.base, head_to, 0, 0, 0);
            continue;
        }
        const std::size_t live = count * size, words = block_bytes(live);
        std::uint32_t capacity;
        if constexpr (std::is_same_v<W, detail::GrowthWriter>) capacity = std::uint32_t(w.block_for(head, live) / size);
        else capacity = capacity_for(e, count, w.slack_div);
        const std::size_t bytes = block_bytes(capacity * size);
        std::size_t data;
        if (!w.take(bytes, data)) continue;
        const char* const from = data_of(head);
        char* const block = w.base + data;
        std::memcpy(block, from, live);
        std::memset(block + live, 0, words - live);
        detail::direct_zero_words(block + words, bytes - words);
        detail::write_container_head(w.base, head_to, std::int32_t(data - head_to), count, capacity);
        if (e.headCount == 0) continue;
        if (source.moves)
            source.moves->collect(std::uint32_t(from - source.image), live, std::uint32_t(sizeof(XBufferCore::arena_header) + data));
        for (std::uint32_t k = 0; k < count; ++k) write_value(e, from + k * size, data + k * size, w, source);
    }
}

// The walks of detail::RuntimeType.
struct Walks {
    static const XType& type_of(const XBufferCore& core) noexcept {
        return *static_cast<const XType*>(detail::runtime_type(core).shape);
    }
    static const char* image_of(XBufferCore& core) noexcept { return static_cast<const char*>(core.get_address()); }
    static const char* root_of(XBufferCore& core) noexcept { return image_of(core) + XBufferCore::root_at; }
    static std::size_t root_end(const XType& type) noexcept {
        return XBufferCore::root_at + block_bytes(std::uint32_t(type.size));
    }

    static void validate(XBufferCore& core, const void* root, detail::WireValidationContext& ctx) {
        check_value(type_of(core), static_cast<const char*>(root), ctx);
    }

    // detail::measure_compact and compact_measure.
    static std::size_t measure_in(XBufferCore& core, std::size_t limit, std::uint32_t slack_div) noexcept {
        const XType& type = type_of(core);
        if (limit < root_end(type)) return 0;
        detail::CompactMeasure w{root_end(type), limit, slack_div};
        measure_value(type, root_of(core), w);
        return w.overflow ? 0 : w.cursor;
    }
    static std::size_t measure(XBufferCore& core, std::uint32_t& slack_div) noexcept {
        const std::size_t maximum = core.maximum_capacity();
        const std::size_t size = measure_in(core, XBufferCore::MAX_PAYLOAD, slack_div);
        if (slack_div == 0 || (size != 0 && size <= maximum)) return size;
        const std::size_t plain = measure_in(core, maximum, 0);
        if (plain == 0) return size;
        slack_div = 0;
        return plain;
    }

    // detail::write_compact_wire and compact_emit.
    static std::size_t write_in(XBufferCore& core, char* out, std::size_t limit, std::uint32_t slack_div, Moves* moves) noexcept {
        const XType& type = type_of(core);
        constexpr std::size_t header = sizeof(XWireHeader);
        const std::size_t size = std::uint32_t(type.size), root = block_bytes(size);
        if (limit < header + root) return 0;
        if (moves) moves->begin();
        detail::DirectWriter<false> w{out + header, root, limit - header, slack_div};
        std::memcpy(w.base, root_of(core), size);
        std::memset(w.base + size, 0, root - size);
        write_value(type, root_of(core), 0, w, {image_of(core), moves});
        if (w.overflow) return 0;
        const detail::RuntimeType& known = detail::runtime_type(core);
        const XWireHeader wire = detail::make_wire_header_of(header + w.cursor, 0, 0, known.schema_hash, known.root_type_id);
        std::memcpy(out, &wire, header);
        return header + w.cursor;
    }
    static std::size_t write_wire(XBufferCore& core, char* out, std::size_t limit, std::uint32_t slack_div, Moves* moves) noexcept {
        if (slack_div != 0) {
            const std::size_t size = write_in(core, out, limit, slack_div, moves);
            if (size <= core.maximum_capacity()) return size;
        }
        return write_in(core, out, limit, 0, moves);
    }

    static void measure_growth(XBufferCore& core, detail::GrowthMeasure& w) noexcept {
        measure_value(type_of(core), root_of(core), w);
    }
    static void write_growth(XBufferCore& core, detail::GrowthWriter& w, Moves& moves) noexcept {
        moves.begin();
        write_value(type_of(core), root_of(core), 0, w, {image_of(core), &moves});
    }

    // detail::root_spare_value, and root_spare_scanned: whether it is asked.
    static std::int64_t root_spare(XBufferCore& core) noexcept {
        const XType& type = type_of(core);
        std::int64_t total = 0;
        for (std::int32_t i = 0; i < type.headCount; ++i) {
            const XType& t = *type.headType[i];
            if (t.kind == XK_String) continue;
            const Head head = load<Head>(root_of(core) + type.headAt[i]);
            const std::int64_t count = head.size, kept = t.elem->kind == XK_Char ? count : count + (count >> 3) + 1;
            total += (std::int64_t(head.capacity) - kept) * t.elem->size;
        }
        return total;
    }
    static bool reads_root_spare(const XType& type) noexcept {
        std::size_t heads = 0;
        for (std::int32_t i = 0; i < type.headCount; ++i) heads += type.headType[i]->kind != XK_String;
        return heads != 0 && heads <= detail::wire_spare_scan_max_heads;
    }
};

} // namespace xbuffer::csharp

#endif
