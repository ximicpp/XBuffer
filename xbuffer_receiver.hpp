#ifndef XBUFFER_RECEIVER_HPP
#define XBUFFER_RECEIVER_HPP

// XReceiver: receives wires and deltas with the check its link type calls
// for (docs/USER_GUIDE.md section 8, docs/V2_THREAT_MODEL.md). server_peer
// and from_server default to XCheck::admit; from_client checks what a client
// sends (bounds for a view, full for a mutable result) and admit does not
// compile there unless XBUFFER_CHECK_UPLINK=0. A client connection built as
// server_peer is not caught by the types. XBUFFER_FORCE_FULL_CHECK=1
// (default without NDEBUG and under sanitizers) runs the full check wherever
// admit was chosen. Admit runs the full check's parse and copy and skips the
// graph walk and free-block check.

#include "xbuffer.hpp"
#include "xbuffer_shared_delta.hpp"

namespace xbuffer {

enum class XLink : std::uint8_t { server_peer, from_server, from_client };
enum class XCheck : std::uint8_t {
    // The wire framing only: magic, header size, root type id and schema hash,
    // used_bytes within the maximum, the extent table and length, the root inside
    // the image; no graph walk, free blocks taken as they are. A delta: its
    // framing, stream and version, every run or block inside [32, used), the root
    // inside. For a sender that is our own code over a protected transport with the
    // same schema. The result is mutable.
    admit,
    // Read-only: admit's framing, then one walk from the root over every head
    // it reaches: each block inside the used payload and aligned, size <=
    // capacity, heap strings end in NUL, inline strings at most 10 bytes,
    // bools 0 or 1, walked bytes at most the payload (blocks may overlap).
    // Not checked: overlap, coverage, key order, padding. The result is an
    // XView.
    bounds,
    // load_verified / reload_verified: every check.
    full
};

/// The check a receiver for link L applies to a mutable result when none is named.
template <XLink L>
inline constexpr XCheck default_mutable_check =
    XBUFFER_CHECK_UPLINK && L == XLink::from_client ? XCheck::full : XCheck::admit;

/// The check a receiver for link L applies to a view when none is named.
template <XLink L>
inline constexpr XCheck default_view_check =
    XBUFFER_CHECK_UPLINK && L == XLink::from_client ? XCheck::bounds : XCheck::admit;

/// A read-only view of a wire's root in the wire's own bytes (XReceiver::view):
/// nothing copied, only const access compiles; to change data, reload() it into a
/// buffer (the full check on from_client). The bytes must stay alive and unchanged
/// while it is used.
template <typename T>
class XView {
public:
    const T& root() const noexcept { return *root_; }
    const T& operator*() const noexcept { return *root_; }
    const T* operator->() const noexcept { return root_; }
    /// The wire the view reads.
    std::span<const std::byte> wire() const noexcept { return wire_; }
    /// The check tier it passed (XCheck::admit or XCheck::bounds).
    XCheck tier() const noexcept { return check_; }

private:
    template <XLink> friend class XReceiver;
    XView(const T* root, std::span<const std::byte> wire, XCheck check) noexcept
        : root_(root), wire_(wire), check_(check) {}

    const T* root_;
    std::span<const std::byte> wire_;
    XCheck check_;
};

namespace detail {
    inline constexpr bool force_full_check = XBUFFER_FORCE_FULL_CHECK != 0;

    struct ReceiverAccess {
        // `cap`: the receiver's MaximumCapacity, for a destination without
        // storage (XReceiver::reload).
        template <typename T>
        static vstatus reload_full(XUntypedBuffer& dst, std::span<const std::byte> wire,
                                   const XUntypedBuffer::MaximumCapacity& cap) {
            return dst.template reload_into<T>(wire, nullptr, cap);
        }
        template <typename T>
        static vstatus reload_admit(XUntypedBuffer& dst, std::span<const std::byte> wire,
                                    const XUntypedBuffer::MaximumCapacity& cap) {
            return dst.template reload_admit_v<T>(wire, cap);
        }
        template <typename T>
        static vstatus load_admit(XUntypedBuffer& dst, std::span<const std::byte> wire, XUntypedBuffer::MaximumCapacity cap) {
            return dst.template load_admit_v<T>(wire, cap);
        }
        // A trusted receiver's answer to capacity_exceeded: what the sender
        // sent (`needed` used bytes) gets room. dst with storage takes a
        // larger maximum (XBufferCore::raise_maximum_for), a dst without
        // storage, or a new buffer, a larger `cap`. False: nothing to raise
        // (the refusal stands).
        static bool raise_for(XUntypedBuffer& dst, std::size_t needed, XUntypedBuffer::MaximumCapacity& cap) noexcept {
            if (needed == 0 || needed > XBufferCore::MAX_PAYLOAD) return false;
            if (static_cast<XBufferCore&>(dst).data() != nullptr) return dst.raise_maximum_for(needed) == XErrc::ok;
            return raise_cap(needed, cap);
        }
        // A raise whose second call failed: the maximum `own` again, where
        // the content still fits it (a buffer without storage has none).
        static void restore_maximum(XUntypedBuffer& dst, std::size_t own) noexcept {
            if (own != 0 && static_cast<XBufferCore&>(dst).data() != nullptr && dst.maximum_capacity() > own)
                (void)dst.maximum_to(own, true);
        }
        static bool raise_cap(std::size_t needed, XUntypedBuffer::MaximumCapacity& cap) noexcept {
            if (needed == 0 || needed > XBufferCore::MAX_PAYLOAD || needed <= cap.value) return false;
            const std::size_t doubled =
                cap.value > XBufferCore::MAX_PAYLOAD / 2 ? std::size_t(XBufferCore::MAX_PAYLOAD) : cap.value * 2;
            cap.value = needed > doubled ? needed : doubled;
            return true;
        }
        // The used size a wire's header claims (0: no readable header).
        static std::size_t wire_used(std::span<const std::byte> wire) {
            XWireHeader header{};
            const XStatus status =
                try_v([&] { return read_wire_header(wire.data(), wire.size_bytes(), "XReceiver", header); });
            return status ? static_cast<std::size_t>(header.used_bytes) : 0u;
        }
    };

    inline std::span<const std::byte> as_wire(std::string_view data) noexcept {
        return {reinterpret_cast<const std::byte*>(data.data()), data.size()};
    }

    // ---- XCheck::bounds (views of client uplinks) -------------------------
    // One walk from the root over the heads it reaches, in the wire's bytes; addresses are image offsets
    // from `base`, held as an integer. Every block a head names must lie in [40, used) and be aligned;
    // nothing is read before it is checked. Blocks may overlap (a view only reads), so walked element
    // bytes count against `budget` (the payload size): a small wire cannot make the walk revisit one
    // block many times.
    struct BoundsWalk {
        std::uintptr_t base;
        std::uint64_t used;
        std::uint64_t budget;
        const char* why = nullptr;

        bool fail(const char* reason) noexcept {
            why = reason;
            return false;
        }

        // The block of `bytes` at head-relative `delta` (head at &delta).
        template <std::size_t Align>
        XBUFFER_DETAIL_INLINE bool block(const std::int32_t& delta, std::uint64_t bytes, const char*& out) noexcept {
            return block_at<Align>(&delta, delta, bytes, out);
        }
        // The block of `bytes` at origin + delta.
        template <std::size_t Align>
        XBUFFER_DETAIL_INLINE bool block_at(const void* origin, std::int32_t delta, std::uint64_t bytes,
                                            const char*& out) noexcept {
            const std::uint64_t head = reinterpret_cast<std::uintptr_t>(origin) - base;
            const std::int64_t off = std::int64_t(head) + delta;
            if (off < std::int64_t(XWIRE_PAYLOAD_BEGIN) || std::uint64_t(off) > used ||
                bytes > used - std::uint64_t(off) || (std::uint64_t(off) & 7u) != 0) [[unlikely]]
                return fail("block out of bounds");
            const auto address = base + std::uint64_t(off);
            if constexpr (Align > 8) {
                if ((address & (Align - 1u)) != 0) [[unlikely]] return fail("misaligned block");
            }
            out = reinterpret_cast<const char*>(address);
            return true;
        }
    };

    template <typename T>
    XBUFFER_DETAIL_INLINE bool bounds_value(const T& value, BoundsWalk& walk) noexcept;

    XBUFFER_DETAIL_INLINE bool bounds_string(const XString& value, BoundsWalk& walk) noexcept {
        if (value.is_inline()) [[likely]] {
            // Bytes past the length are not read; the length must stay in the head.
            if (((value.capacity_ >> 24) & 0x7fu) > XString::inline_max) [[unlikely]]
                return walk.fail("inline string length exceeds 10");
            return true;
        }
        if (value.size_ > value.capacity_) [[unlikely]] return walk.fail("string size exceeds capacity");
        if (value.data_delta == 0) return value.size_ == 0 || walk.fail("empty string with a size");
        const char* data;
        if (!walk.block<8>(value.data_delta, std::uint64_t(value.capacity_) + 1u, data)) [[unlikely]] return false;
        // c_str() stops at the terminator inside the block.
        return data[value.size_] == '\0' || walk.fail("string missing terminator");
    }

    template <typename E>
    XBUFFER_DETAIL_INLINE bool bounds_vector(const XVectorCore<E>& value, BoundsWalk& walk) noexcept {
        if (value.size_ > value.capacity_) [[unlikely]] return walk.fail("vector size exceeds capacity");
        if (value.data_delta == 0) return value.size_ == 0 || walk.fail("empty vector with a size");
        const char* raw;
        if (!walk.block<(alignof(E) > 8 ? alignof(E) : 8)>(
                value.data_delta, std::uint64_t(value.capacity_) * sizeof(E), raw)) [[unlikely]]
            return false;
        if constexpr (wire_value_needs_validation_v<E>) {
            const std::uint64_t bytes = std::uint64_t(value.size_) * sizeof(E);
            if (bytes > walk.budget) [[unlikely]] return walk.fail("walk exceeds the payload (overlapping blocks)");
            walk.budget -= bytes;
            const auto* data = reinterpret_cast<const E*>(raw);
            for (std::uint32_t i = 0; i < value.size_; ++i)
                if (!bounds_value(data[i], walk)) [[unlikely]] return false;
        }
        return true;
    }

    // A segmented vector as a view reads it: its directory (count and the
    // entries of extents holding live elements) and those extents. The
    // tail offset is used only by appends, which a view does not make.
    template <typename E, std::uint32_t X>
    inline bool bounds_seg_vector(const XSegVector<E, X>& value, BoundsWalk& walk) noexcept {
        using V = XSegVector<E, X>;
        const std::uint32_t size = value.size_;
        if (size > value.capacity_) [[unlikely]] return walk.fail("vector size exceeds capacity");
        if (value.dir_delta == 0) return size == 0 || walk.fail("empty vector with a size");
        auto elements = [&](const char* raw, std::uint32_t count) {
            if constexpr (wire_value_needs_validation_v<E>) {
                const std::uint64_t bytes = std::uint64_t(count) * sizeof(E);
                if (bytes > walk.budget) [[unlikely]] return walk.fail("walk exceeds the payload (overlapping blocks)");
                walk.budget -= bytes;
                const auto* data = reinterpret_cast<const E*>(raw);
                for (std::uint32_t i = 0; i < count; ++i)
                    if (!bounds_value(data[i], walk)) [[unlikely]] return false;
            } else {
                (void)raw;
                (void)count;
            }
            return true;
        };
        const char* raw;
        if (!(value.dir_delta & 1)) {
            if (value.capacity_ > V::extent_elements) [[unlikely]] return walk.fail("direct vector above one extent");
            if (!walk.block<8>(value.dir_delta, std::uint64_t(value.capacity_) * sizeof(E), raw)) [[unlikely]]
                return false;
            return elements(raw, size);
        }
        const std::int32_t dir_delta = value.dir_delta & ~std::int32_t(3);
        if (!walk.block_at<8>(&value, dir_delta, 32u, raw)) [[unlikely]] return false;
        std::int32_t count;
        std::memcpy(&count, raw, 4);
        const auto n = static_cast<std::uint32_t>(count);
        if (n < 2u || n > (V::max_size() >> V::extent_shift) ||
            ((std::uint64_t(size) + V::extent_elements - 1u) >> V::extent_shift) > n) [[unlikely]]
            return walk.fail("vector directory count out of range");
        if (!walk.block_at<8>(&value, dir_delta, std::uint64_t(fixed_detail::seg_dir_words(n)) * 4u, raw)) [[unlikely]]
            return false;
        const auto* const dir = reinterpret_cast<const std::int32_t*>(raw);
        for (std::uint32_t k = 0, left = size; left != 0; ++k) {
            const std::uint32_t run = left < V::extent_elements ? left : V::extent_elements;
            const char* ext;
            if (!walk.block_at<8>(dir, dir[1 + k], std::uint64_t(run) * sizeof(E), ext)) [[unlikely]] return false;
            if (!elements(ext, run)) [[unlikely]] return false;
            left -= run;
        }
        return true;
    }

    template <typename T, std::size_t... Bs, std::size_t... Ms>
    XBUFFER_DETAIL_INLINE bool bounds_record(const T& value, BoundsWalk& walk, std::index_sequence<Bs...>,
                                             std::index_sequence<Ms...>) noexcept {
        auto member = [&]<std::size_t N>(std::integral_constant<std::size_t, N>) XBUFFER_DETAIL_LAMBDA_INLINE {
            using M = schema::member_t<T, N>;
            if constexpr (wire_value_needs_validation_v<typename M::type>) return bounds_value(M::get(value), walk);
            else return true;
        };
        return (bounds_value(static_cast<const schema::base_t<T, Bs>&>(value), walk) && ...) &&
               (member(std::integral_constant<std::size_t, Ms>{}) && ...);
    }

    template <typename T>
    XBUFFER_DETAIL_INLINE bool bounds_value(const T& value, BoundsWalk& walk) noexcept {
        using CleanT = std::remove_cv_t<T>;
        if constexpr (std::is_same_v<CleanT, bool>) {
            unsigned char bits;
            std::memcpy(&bits, &value, 1);
            return bits <= 1 || walk.fail("invalid bool");
        } else if constexpr (std::is_array_v<CleanT>) {
            if constexpr (wire_value_needs_validation_v<std::remove_extent_t<CleanT>>)
                for (const auto& element : value)
                    if (!bounds_value(element, walk)) [[unlikely]] return false;
            return true;
        } else if constexpr (is_fixed_string_v<CleanT>) {
            return bounds_string(value, walk);
        } else if constexpr (is_fixed_vector_v<CleanT> || is_fixed_flat_set_v<CleanT> ||
                             is_fixed_flat_map_v<CleanT>) {
            // Sets and maps: their key order is not checked; a lookup in a
            // misordered one stays inside [0, size) and may miss.
            return bounds_vector(static_cast<const XVectorCore<typename CleanT::value_type>&>(value), walk);
        } else if constexpr (is_seg_vector_v<CleanT>) {
            return bounds_seg_vector(value, walk);
        } else if constexpr (std::is_class_v<CleanT> && wire_value_needs_validation_v<CleanT>) {
            return bounds_record(value, walk, std::make_index_sequence<schema::base_count_v<CleanT>>{},
                                 std::make_index_sequence<schema::member_count_v<CleanT>>{});
        } else {
            return true;
        }
    }

    // The header words of a wire for T that do not depend on the image:
    // the magic and header size, then the fingerprint.
    template <typename T>
    constexpr std::array<std::uint64_t, 3> view_wire_image() noexcept {
        return {XBufferCore::image_magic, wire_schema_hash<T>(), wire_root_type_id<T>()};
    }

    // The framing a view needs, as a status with the error the full check
    // would give for the same header (only reached when the fast test fails).
    template <typename T>
    vstatus view_framing_error(std::span<const std::byte> wire, std::size_t cap, const char* who) {
        XWireHeader header;
        XBUFFER_VTRY(read_wire_header(wire.data(), wire.size_bytes(), who, header));
        if (header.root_type_id != wire_root_type_id<T>())
            XBUFFER_VFAIL(XException, XErrc::root_type_mismatch, std::string(who) + ": root type id mismatch");
        if (header.schema_hash != wire_schema_hash<T>())
            XBUFFER_VFAIL(XException, XErrc::schema_mismatch, std::string(who) + ": schema hash mismatch");
        XBUFFER_VTRY(check_wire_extent(header, who));
        XBUFFER_VTRY(require_wire_within_capacity(header.used_bytes, cap, true, who));
        if (header.extent_count != 0)
            XBUFFER_VFAIL(XException, XErrc::invalid_argument,
                          std::string(who) + ": a view needs a dense wire (no extent table); use reload");
        XBUFFER_VFAIL(XException, XErrc::size_mismatch, std::string(who) + ": used size mismatch");
    }
} // namespace detail

template <XLink L>
class XReceiver {
public:
    static constexpr XLink link = L;

    /// `cap` describes every buffer this receiver gives storage to: load(),
    /// and reload() or a key delta into a destination without storage,
    /// which get its limit, growth policy, pool and storage kind. A
    /// destination with storage has its own maximum. A wire or delta above
    /// the maximum is refused (capacity_exceeded) from a client
    /// (XLink::from_client), and with XCheck::full on any link (also an admit
    /// that XBUFFER_FORCE_FULL_CHECK turns into one): there the maximum is a
    /// guard. On the trusted links (server_peer, from_server)
    /// with XCheck::admit, their default, the sender's content is taken
    /// whatever its size, up to the format limit: the maximum it outgrew
    /// (the destination's, or this receiver's for new storage) is raised to
    /// the larger of what it needs and twice its value, and the call runs
    /// once more. Only the value changes; storage is chosen by content, as
    /// for a buffer created with that maximum. When the second call fails
    /// too, the destination's maximum is put back.
    explicit XReceiver(MaximumCapacity cap) noexcept : cap_(cap) {}

    MaximumCapacity maximum_capacity() const noexcept { return cap_; }

    /// Loads `wire` into `dst`, reusing its mapping (low level, like
    /// reload_verified<T>): on success dst holds the sender's payload with
    /// typed root access; on failure it is empty without it. References into
    /// dst are invalidated. Dense wires allocate nothing per message once
    /// dst's free table has its size. A dst without storage is loaded as
    /// load() would; one with storage keeps its own maximum.
    template <typename T, XCheck C = default_mutable_check<L>>
    [[nodiscard]] XStatus reload(XUntypedBuffer& dst, std::span<const std::byte> wire) {
        check_mutable<C>();
        if constexpr (raises<C>) {
            XStatus status = reload_with<T, C>(dst, wire, cap_);
            if (!status) [[unlikely]] reload_raised<T, C>(dst, wire, status);
            return status;
        } else {
            return reload_with<T, C>(dst, wire, cap_);
        }
    }

    template <typename T, XCheck C = default_mutable_check<L>>
    [[nodiscard]] XStatus reload(XUntypedBuffer& dst, const std::string& wire) {
        return reload<T, C>(dst, detail::as_wire(wire));
    }

    /// The same for a typed buffer: rx.reload(buffer, wire), rx.reload<XCheck::full>(buffer, wire).
    template <XCheck C = default_mutable_check<L>, typename T>
    [[nodiscard]] XStatus reload(XBuffer<T>& dst, std::span<const std::byte> wire) {
        return reload<T, C>(dst.raw(), wire);
    }

    template <XCheck C = default_mutable_check<L>, typename T>
    [[nodiscard]] XStatus reload(XBuffer<T>& dst, const std::string& wire) {
        return reload<T, C>(dst.raw(), detail::as_wire(wire));
    }

    /// A new buffer holding `wire` (at most maximum_capacity()), with the
    /// check C. Maps fresh memory every call: use reload() on a hot path.
    template <typename T, XCheck C = default_mutable_check<L>>
    [[nodiscard]] XResult<XBuffer<T>> load(std::span<const std::byte> wire) {
        auto loaded = load_untyped<T, C>(wire);
        if (!loaded) return loaded.error();
        return XResult<XBuffer<T>>(XBuffer<T>(std::move(*loaded)));
    }

    template <typename T, XCheck C = default_mutable_check<L>>
    [[nodiscard]] XResult<XBuffer<T>> load(const std::string& wire) {
        return load<T, C>(detail::as_wire(wire));
    }

    /// load() as a low-level XUntypedBuffer (like load_verified<T>).
    template <typename T, XCheck C = default_mutable_check<L>>
    [[nodiscard]] XResult<XUntypedBuffer> load_untyped(std::span<const std::byte> wire) {
        check_mutable<C>();
        if constexpr (raises<C>) {
            XResult<XUntypedBuffer> loaded = load_with<T, C>(wire, cap_);
            if (!loaded) [[unlikely]] load_raised<T, C>(wire, loaded);
            return loaded;
        } else {
            return load_with<T, C>(wire, cap_);
        }
    }

    template <typename T, XCheck C = default_mutable_check<L>>
    [[nodiscard]] XResult<XUntypedBuffer> load_untyped(const std::string& wire) {
        return load_untyped<T, C>(detail::as_wire(wire));
    }

    /// Applies `delta` to `dst`, the replica `cursor` follows, like
    /// apply_delta_verified<T> (docs/DELTA_SYNC.md): a key delta replaces the
    /// content, others patch in place. With admit (default on server_peer and
    /// from_server) the framing is checked as for full (format, stream and
    /// version against the cursor, root type and fingerprint, every run or block
    /// inside [32, used)) plus the root inside the payload; the bytes are the
    /// sender's. No map of checked bytes is kept, so a later full apply verifies
    /// the whole payload once. On failure dst keeps its content (a failed key
    /// delta leaves it empty). A key delta into a dst without storage creates it
    /// with this receiver's capacity (above it: capacity_exceeded, nothing
    /// changed); a dst with storage keeps its own maximum.
    template <typename T, XCheck C = default_mutable_check<L>>
    [[nodiscard]] XStatus apply_delta(XUntypedBuffer& dst, std::span<const std::byte> delta, XDeltaCursor& cursor) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        check_mutable<C>();
        if constexpr (raises<C>) {
            XStatus status = apply_with<T, C>(dst, delta, cursor, cap_);
            if (!status) [[unlikely]] apply_raised<T, C>(dst, cursor, status);
            return status;
        } else {
            return apply_with<T, C>(dst, delta, cursor, cap_);
        }
    }

    template <typename T, XCheck C = default_mutable_check<L>>
    [[nodiscard]] XStatus apply_delta(XUntypedBuffer& dst, const std::string& delta, XDeltaCursor& cursor) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        return apply_delta<T, C>(dst, detail::as_wire(delta), cursor);
    }

    /// The same for a typed buffer: rx.apply_delta(buffer, delta, cursor).
    template <XCheck C = default_mutable_check<L>, typename T>
    [[nodiscard]] XStatus apply_delta(XBuffer<T>& dst, std::span<const std::byte> delta, XDeltaCursor& cursor) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        return apply_delta<T, C>(dst.raw(), delta, cursor);
    }

    template <XCheck C = default_mutable_check<L>, typename T>
    [[nodiscard]] XStatus apply_delta(XBuffer<T>& dst, const std::string& delta, XDeltaCursor& cursor) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        return apply_delta<T, C>(dst.raw(), detail::as_wire(delta), cursor);
    }

    /// Applies the shared delta `msg` (XS 2.0) to the records `target` keeps
    /// for the stream `cursor` follows. The Target contract and apply rules:
    /// docs/SHARED_DELTA.md ("The target", section 3). admit (default)
    /// checks the head, stream and version, every section's table and kind
    /// and every op's id; bodies are the sender's, and a message rejected
    /// after the head may be partly applied (the cursor is then empty). full
    /// checks every body and id before anything applies, so a rejected
    /// message changes nothing and the records' buffer stays one
    /// load_verified<T> accepts.
    template <XCheck C = default_mutable_check<L>, class Target>
    [[nodiscard]] XStatus apply_sync(std::span<const std::byte> msg, xsync::XSyncCursor& cursor, Target& target) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(Target);
        using Access = xsync::sd_detail::SyncAccess;
        return sync_apply<C>(msg, Access::state(cursor), target, Access::scratch(cursor));
    }

    template <XCheck C = default_mutable_check<L>, class Target>
    [[nodiscard]] XStatus apply_sync(std::string_view msg, xsync::XSyncCursor& cursor, Target& target) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(Target);
        return apply_sync<C>(detail::as_wire(msg), cursor, target);
    }

    /// A read-only view of `wire`'s root in its own bytes (XView<T>). XCheck::bounds (default on
    /// from_client unless XBUFFER_CHECK_UPLINK=0) walks the containers once so no const access
    /// reads outside the payload; XCheck::admit (default otherwise) checks that the root lies in
    /// the payload. Either way the framing is checked as for reload (magic, header size, root
    /// type and fingerprint, used_bytes within maximum_capacity() and equal to the length). The
    /// wire must be dense, without an extent table (the default emission is dense unless it
    /// skips free runs of 4 KiB or more; XWireEmission::dense always is), 8-byte aligned, and
    /// outlive the view. With XBUFFER_FORCE_FULL_CHECK the full check also runs on a copy and
    /// what it rejects is rejected.
    template <typename T, XCheck C = default_view_check<L>>
    [[nodiscard]] XBUFFER_DETAIL_INLINE XResult<XView<T>> view(std::span<const std::byte> wire) const {
        check_view<C>();
        static_assert(::xbuffer::detail::explain_wire_admission<std::remove_cvref_t<T>>(), "XReceiver::view<T>() requires an admitted fixed-schema wire type.");
        constexpr const char* who = C == XCheck::bounds ? "XReceiver::view<T, bounds>()" : "XReceiver::view<T, admit>()";
        constexpr auto image = detail::view_wire_image<T>();
        constexpr std::size_t head = sizeof(XWireHeader);
        if (wire.size_bytes() < head) [[unlikely]] return framing_error<T>(wire, who);
        const std::byte* const raw = wire.data();
        const std::uint64_t used = wire.size_bytes();
        // A view copies nothing, so each line's first read falls in the
        // caller's loops, one miss after another. A small wire (a few
        // lines) has all its lines requested here, so the misses overlap
        // each other and the checks; larger wires are left to the hardware
        // prefetcher.
        if (used <= view_prefetch_bytes) {
            // Every line after the first (the header read below loads it).
            const auto first = reinterpret_cast<std::uintptr_t>(raw) & ~std::uintptr_t(63);
            const auto last = reinterpret_cast<std::uintptr_t>(raw) + used - 1;
            for (auto line = first + 64; line <= last; line += 64)
                XBUFFER_DETAIL_PREFETCH_WITH_MSVC(reinterpret_cast<const void*>(line), 0);
        }
        // Scalar loads avoid a local array on the stack (which triggers MSVC /GS cookies).
        std::uint64_t w0, w1, w2, w3;
        std::memcpy(&w0, raw, 8);
        std::memcpy(&w1, raw + 8, 8);
        std::memcpy(&w2, raw + 16, 8);
        std::memcpy(&w3, raw + 24, 8);
        // Words 0..2: magic and header size, fingerprint; word 3: used_bytes
        // and extent_count (0: dense), the wire's size with nothing else.
        // (Big-endian: used_bytes is the high half of the host-order word.)
        const std::uint64_t used_word =
            detail::host_big_endian ? detail::word_of(static_cast<std::uint32_t>(used), 0) : used;
        const std::uint64_t diff = (w0 ^ image[0]) | (w1 ^ image[1]) | (w2 ^ image[2]) | (w3 ^ used_word);
        if (diff != 0 || used <= XWIRE_PAYLOAD_BEGIN || used > cap_.value || (used & 7u) != 0) [[unlikely]]
            return framing_error<T>(wire, who);
        if ((reinterpret_cast<std::uintptr_t>(raw) & 7u) != 0) [[unlikely]]
            return view_error(XErrc::invalid_argument, who, "the wire must start on an 8-byte boundary");
        // The wire is the image: offset 0 is its first byte.
        const auto base = reinterpret_cast<std::uintptr_t>(raw);
        constexpr std::uint64_t root = XWIRE_PAYLOAD_BEGIN;
        if (sizeof(T) > used - root) [[unlikely]]
            return view_error(XErrc::root_mismatch, who, "root not found");
        const auto* object = reinterpret_cast<const T*>(base + root);
        if constexpr (C == XCheck::bounds) {
            detail::BoundsWalk walk{base, used, used};
            if (!detail::bounds_value(*object, walk)) [[unlikely]]
                return view_error(XErrc::invalid_payload, who, walk.why);
        }
        if constexpr (detail::force_full_check) {
            auto full = XUntypedBuffer::try_load_verified<T>(wire, cap_);
            if (!full) return std::move(full).error();
        }
        return XView<T>(object, wire, C);
    }

    template <typename T, XCheck C = default_view_check<L>>
    [[nodiscard]] XResult<XView<T>> view(const std::string& wire) const {
        return view<T, C>(detail::as_wire(wire));
    }

private:
    // Trusted links with the admit check: a maximum the sender outgrew is
    // raised, not a guard.
    template <XCheck C>
    static constexpr bool raises = L != XLink::from_client && C == XCheck::admit && !detail::force_full_check;

    template <typename T, XCheck C>
    XStatus reload_with(XUntypedBuffer& dst, std::span<const std::byte> wire, const MaximumCapacity& cap) {
        if constexpr (C == XCheck::full || detail::force_full_check) {
            return detail::try_v([&] { return detail::ReceiverAccess::reload_full<T>(dst, wire, cap); });
        } else {
            return detail::try_v([&] { return detail::ReceiverAccess::reload_admit<T>(dst, wire, cap); });
        }
    }
    template <typename T, XCheck C>
    XResult<XUntypedBuffer> load_with(std::span<const std::byte> wire, const MaximumCapacity& cap) {
        if constexpr (C == XCheck::full || detail::force_full_check) {
            return XUntypedBuffer::try_load_verified<T>(wire, cap);
        } else {
            return detail::try_v_emplace<XUntypedBuffer>([&](XUntypedBuffer& out) {
                return detail::ReceiverAccess::load_admit<T>(out, wire, cap);
            });
        }
    }
    template <typename T, XCheck C>
    XStatus apply_with(XUntypedBuffer& dst, std::span<const std::byte> delta, XDeltaCursor& cursor,
                       const MaximumCapacity& cap) {
        if constexpr (C == XCheck::full || detail::force_full_check) {
            return detail::try_v([&] { return detail::DeltaAccess::apply<T, false>(dst, delta, cursor, cap); });
        } else {
            return detail::try_v([&] { return detail::DeltaAccess::apply<T, true>(dst, delta, cursor, cap); });
        }
    }
    // Trusted links, after a failed call (`result`): when it was refused for
    // the maximum and that maximum can be raised, the call once more, whose
    // result replaces `result`; otherwise `result` stays. Out of line, so the
    // calls above keep the shape (and inlining) of a call without raising.
    template <typename T, XCheck C>
    XBUFFER_DETAIL_COLD void reload_raised(XUntypedBuffer& dst, std::span<const std::byte> wire, XStatus& result) {
        if (result.error().code != XErrc::capacity_exceeded) return;
        MaximumCapacity cap = cap_;
        const std::size_t own = dst.maximum_capacity();
        if (!detail::ReceiverAccess::raise_for(dst, detail::ReceiverAccess::wire_used(wire), cap)) return;
        result = reload_with<T, C>(dst, wire, cap);
        if (!result) detail::ReceiverAccess::restore_maximum(dst, own);
    }
    template <typename T, XCheck C>
    XBUFFER_DETAIL_COLD void load_raised(std::span<const std::byte> wire, XResult<XUntypedBuffer>& result) {
        if (result.error().code != XErrc::capacity_exceeded) return;
        MaximumCapacity cap = cap_;
        if (!detail::ReceiverAccess::raise_cap(detail::ReceiverAccess::wire_used(wire), cap)) return;
        result = load_with<T, C>(wire, cap);
    }
    // (The delta comes back from the cursor, which a refusal for the
    // maximum gives it: the caller keeps no copy of it across the call.)
    template <typename T, XCheck C>
    XBUFFER_DETAIL_COLD void apply_raised(XUntypedBuffer& dst, XDeltaCursor& cursor, XStatus& result) {
        const auto refused = detail::DeltaAccess::take_refused(cursor);
        if (result.error().code != XErrc::capacity_exceeded || refused.used == 0) return;
        MaximumCapacity cap = cap_;
        const std::size_t own = dst.maximum_capacity();
        if (!detail::ReceiverAccess::raise_for(dst, refused.used, cap)) return;
        result = apply_with<T, C>(dst, refused.delta, cursor, cap);
        if (!result) detail::ReceiverAccess::restore_maximum(dst, own);
    }

    // The largest wire view() prefetches whole (16 lines).
    static constexpr std::size_t view_prefetch_bytes = 1024;

    XBUFFER_DETAIL_COLD static XError view_error(XErrc code, const char* who, const char* detail) {
        return XError{code, std::string(who) + ": " + detail};
    }

    template <typename T>
    XBUFFER_DETAIL_COLD XError framing_error(std::span<const std::byte> wire, const char* who) const {
        XStatus status = detail::try_v([&] { return detail::view_framing_error<T>(wire, cap_.value, who); });
        if (!status) return std::move(status).error();
        return XError{XErrc::unspecified, std::string(who) + ": framing"};
    }

    template <XCheck C>
    static constexpr void check_view() noexcept {
        static_assert(C != XCheck::full,
                      "XReceiver::view: a view is read-only (XCheck::bounds or XCheck::admit); "
                      "the full check gives a mutable XUntypedBuffer through reload or load");
        static_assert(!(XBUFFER_CHECK_UPLINK && L == XLink::from_client && C == XCheck::admit),
                      "XReceiver<XLink::from_client>: data from a client is never admitted unchecked; "
                      "view it with XCheck::bounds");
    }

    template <XCheck C>
    static constexpr void check_mutable() noexcept {
        static_assert(C != XCheck::bounds,
                      "XReceiver: XCheck::bounds gives a read-only result (view()); "
                      "a mutable result takes XCheck::admit or XCheck::full");
        static_assert(!(XBUFFER_CHECK_UPLINK && L == XLink::from_client && C == XCheck::admit),
                      "XReceiver<XLink::from_client>: data from a client is never admitted unchecked; "
                      "use XCheck::full");
    }

    // apply_sync on a cursor's state and scratch. A cursor is not bound to
    // its target: the target may be at another address for each message.
    template <XCheck C, class Target>
    XStatus sync_apply(std::span<const std::byte> msg, xsync::sd_detail::SyncStreamState& state, Target& target,
                       xsync::sd_detail::SyncScratch& scratch) {
        static_assert(L != XLink::from_client,
                      "XReceiver<XLink::from_client>::apply_sync: shared deltas go from a server to its clients "
                      "and between servers; a client's uplink is not read as one");
        check_mutable<C>();
        const char* const p = reinterpret_cast<const char*>(msg.data());
        const char* const end = p + msg.size();
        return detail::try_v([&] {
            if constexpr (C == XCheck::full || detail::force_full_check)
                return xsync::sd_detail::SyncAccess::full(p, end, state, target, scratch);
            else
                return xsync::sd_detail::SyncAccess::admit(p, end, state, target);
        });
    }

    MaximumCapacity cap_;
};

} // namespace xbuffer

#endif
