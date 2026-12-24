#ifndef XBUFFER_RECEIVER_HPP
#define XBUFFER_RECEIVER_HPP

// XReceiver: receives wires and deltas with the check its link type calls for
// (docs/USER_GUIDE.md section 4, docs/V2_THREAT_MODEL.md). A client connection built as
// server_peer is not caught by the types. XBUFFER_FORCE_FULL_CHECK=1 (default without NDEBUG
// and under sanitizers) runs the full check wherever admit was chosen.

#include "xbuffer.hpp"
#include "xbuffer_shared_delta.hpp"

namespace xbuffer {
enum class XLink : std::uint8_t { server_peer, from_server, from_client };
enum class XCheck : std::uint8_t {
    // The wire framing only, no graph walk: for a sender that is our own code over a protected
    // transport. For a delta its framing, stream and version, and every run or block inside
    // [32, used).
    admit,
    // Read-only: the framing, then one walk that keeps every const access inside the payload. Not
    // checked: overlap, coverage, key order, padding.
    bounds,
    // Every check, as load_verified.
    full
};

template <XLink L>
inline constexpr XCheck default_mutable_check =
    XBUFFER_CHECK_UPLINK && L == XLink::from_client ? XCheck::full : XCheck::admit;

template <XLink L>
inline constexpr XCheck default_view_check =
    XBUFFER_CHECK_UPLINK && L == XLink::from_client ? XCheck::bounds : XCheck::admit;

/// A read-only view of a wire's root in the wire's own bytes, which must stay alive and
/// unchanged. To change data, reload() it into a buffer.
template <typename T>
class XView {
public:
    const T& root() const noexcept { return *root_; }
    const T& operator*() const noexcept { return *root_; }
    const T* operator->() const noexcept { return root_; }
    std::span<const std::byte> wire() const noexcept { return wire_; }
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
        // `cap`: for a destination without storage.
        template <typename T>
        static vstatus reload_full(XUntypedBuffer& dst, std::span<const std::byte> wire,
                                   const XUntypedBuffer::MaximumCapacity& cap) {
            return dst.template reload_into<T>(wire, cap);
        }
        template <typename T>
        static vstatus reload_admit(XUntypedBuffer& dst, std::span<const std::byte> wire,
                                    const XUntypedBuffer::MaximumCapacity& cap) {
            return dst.template reload_admit_v<T>(wire, cap);
        }
        template <bool Raise>
        static vstatus prepare(XUntypedBuffer& dst, std::size_t bytes, const XUntypedBuffer::MaximumCapacity& cap,
                               std::span<std::byte>& out) {
            return dst.template prepare_v<Raise>(bytes, cap, out);
        }
        template <typename T, bool Admit, bool Raise>
        static vstatus commit(XUntypedBuffer& dst, std::size_t bytes, const XUntypedBuffer::MaximumCapacity& cap) {
            return dst.template commit_v<T, Admit, Raise>(bytes, cap);
        }
        template <typename T>
        static vstatus load_full(XUntypedBuffer& dst, std::span<const std::byte> wire, XUntypedBuffer::MaximumCapacity cap,
                                 const char* who) {
            return dst.template load_verified_v<T>(wire, cap, who);
        }
        template <typename T>
        static vstatus load_admit(XUntypedBuffer& dst, std::span<const std::byte> wire, XUntypedBuffer::MaximumCapacity cap) {
            return dst.template load_admit_v<T>(wire, cap);
        }
        // What a trusted sender sent gets room: a larger maximum for dst, or a larger `cap` when it has
        // no storage. False: nothing to raise, the refusal stands.
        static bool raise_for(XUntypedBuffer& dst, std::size_t needed, XUntypedBuffer::MaximumCapacity& cap) noexcept {
            if (needed == 0 || needed > XBufferCore::MAX_PAYLOAD) return false;
            if (static_cast<XBufferCore&>(dst).data() != nullptr) return dst.raise_maximum_for(needed) == XErrc::ok;
            return XUntypedBuffer::raise_cap(needed, cap);
        }
        // The maximum `own` again, where the content still fits it.
        static void restore_maximum(XUntypedBuffer& dst, std::size_t own) noexcept {
            if (own != 0 && static_cast<XBufferCore&>(dst).data() != nullptr && dst.maximum_capacity() > own)
                (void)dst.maximum_to(own);
        }
        static bool raise_cap(std::size_t needed, XUntypedBuffer::MaximumCapacity& cap) noexcept {
            return XUntypedBuffer::raise_cap(needed, cap);
        }
    };

    // ---- XCheck::bounds (views of client uplinks) -------------------------
    // One walk from the root, in the wire's bytes; addresses are image offsets from `base`. Nothing
    // is read before it is checked. Blocks may overlap, so walked bytes count against `budget`: a
    // small wire cannot make the walk revisit one block many times.
    struct BoundsWalk {
        std::uintptr_t base;
        std::uint64_t used;
        std::uint64_t budget;
        const char* why = nullptr;

        bool fail(const char* reason) noexcept {
            why = reason;
            return false;
        }

        // Head-relative `delta`, head at &delta.
        template <std::size_t Align>
        XBUFFER_DETAIL_INLINE bool block(const std::int32_t& delta, std::uint64_t bytes, const char*& out) noexcept {
            const std::uint64_t head = reinterpret_cast<std::uintptr_t>(&delta) - base;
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
            if (((value.capacity_ >> 24) & 0x7fu) > XString::inline_max) [[unlikely]]
                return walk.fail("inline string length exceeds 10");
            return true;
        }
        if (value.size_ > value.capacity_) [[unlikely]] return walk.fail("string size exceeds capacity");
        if (value.data_delta == 0) return value.size_ == 0 || walk.fail("empty string with a size");
        const char* data;
        if (!walk.block<8>(value.data_delta, std::uint64_t(value.capacity_) + 1u, data)) [[unlikely]] return false;
        // c_str() stops inside the block.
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
            // Key order is not checked: a lookup in a misordered set stays inside [0, size) and may miss.
            return bounds_vector(static_cast<const XVectorCore<typename CleanT::value_type>&>(value), walk);
        } else if constexpr (std::is_class_v<CleanT> && wire_value_needs_validation_v<CleanT>) {
            return bounds_record(value, walk, std::make_index_sequence<schema::base_count_v<CleanT>>{},
                                 std::make_index_sequence<schema::member_count_v<CleanT>>{});
        } else {
            return true;
        }
    }

    // Magic and header size, then the fingerprint.
    template <typename T>
    constexpr std::array<std::uint64_t, 3> view_wire_image() noexcept {
        return {XBufferCore::image_magic, wire_schema_hash<T>(), wire_root_type_id<T>()};
    }

    // The error the full check would give for the same header.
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

    /// `cap` describes every buffer this receiver gives storage to; a destination with storage has
    /// its own maximum. From a client, and with XCheck::full on any link, a wire or delta above the
    /// maximum is refused (capacity_exceeded). On a trusted link with admit the maximum is raised
    /// instead, to the larger of what is needed and twice its value.
    explicit XReceiver(MaximumCapacity cap) noexcept : cap_(cap) {}
    MaximumCapacity maximum_capacity() const noexcept { return cap_; }

    /// Loads `wire` into `dst`, reusing its storage. On failure dst is empty. References into dst are
    /// invalidated.
    template <typename T, XCheck C = default_mutable_check<L>>
    [[nodiscard]] XStatus reload(XUntypedBuffer& dst, XByteView wire) {
        check_mutable<C>();
        if constexpr (raises<C>) {
            XStatus status = reload_with<T, C>(dst, wire, cap_);
            if (!status) [[unlikely]] reload_raised<T, C>(dst, wire, status);
            return status;
        } else {
            return reload_with<T, C>(dst, wire, cap_);
        }
    }

    template <XCheck C = default_mutable_check<L>, typename T>
    [[nodiscard]] XStatus reload(XBuffer<T>& dst, XByteView wire) {
        return reload<T, C>(dst.raw(), wire);
    }

    /// Receive in place, a reload() without its copy: prepare() gives `bytes` bytes of dst's own
    /// storage to write the wire into, in as many parts as it arrives; commit() checks what is there.
    ///
    ///     auto room = rx.prepare(dst, size);     // size from your framing
    ///     // write the wire to room->data(): recv(), a ring, an async read
    ///     if (!rx.commit(dst, size)) ...         // the reload() result
    ///
    /// Until commit() dst has no root. To drop a receive, prepare(), reload() or reset() dst.
    /// `C`: the check commit() will run. Errors leave dst empty, except `borrowed` inside an edit(),
    /// read() or build() of dst, which leaves it unchanged.
    template <XCheck C = default_mutable_check<L>, typename T>
    [[nodiscard]] XResult<std::span<std::byte>> prepare(XBuffer<T>& dst, std::size_t bytes) {
        check_mutable<C>();
        std::span<std::byte> room;
        return detail::try_v_into(room, [&] {
            return detail::ReceiverAccess::prepare<raises<C>>(dst.raw(), bytes, cap_, room);
        });
    }

    /// The first `bytes` bytes written since prepare() are the wire. They are checked where they
    /// lie, so every write to them (an async read, a DMA) must have ended before this call.
    /// invalid_state without such a prepare(), dst unchanged.
    template <XCheck C = default_mutable_check<L>, typename T>
    [[nodiscard]] XStatus commit(XBuffer<T>& dst, std::size_t bytes) {
        check_mutable<C>();
        constexpr bool admit = C == XCheck::admit && !detail::force_full_check;
        return detail::try_v([&] {
            return detail::ReceiverAccess::commit<T, admit, raises<C>>(dst.raw(), bytes, cap_);
        }, "XReceiver::commit<T>()");
    }

    /// A new buffer. Maps fresh memory every call: use reload() on a hot path.
    template <typename T, XCheck C = default_mutable_check<L>>
    [[nodiscard]] XResult<XBuffer<T>> load(XByteView wire) {
        return load_as<XBuffer<T>, T, C>(wire);
    }

    template <typename T, XCheck C = default_mutable_check<L>>
    [[nodiscard]] XResult<XUntypedBuffer> load_untyped(XByteView wire) {
        return load_as<XUntypedBuffer, T, C>(wire);
    }

    /// Applies `delta` to `dst`, the replica `cursor` follows (docs/DELTA_SYNC.md). On failure dst
    /// keeps its content; a failed key delta leaves it empty. With full every delta costs a check of
    /// the whole payload.
    template <typename T, XCheck C = default_mutable_check<L>>
    [[nodiscard]] XStatus apply_delta(XUntypedBuffer& dst, XByteView delta, XDeltaCursor& cursor) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        static_assert(L != XLink::from_client,
                      "XReceiver<XLink::from_client>::apply_delta: deltas go from a server to its clients and between "
                      "servers; a client sends whole messages");
        check_mutable<C>();
        if constexpr (raises<C>) {
            XStatus status = apply_with<T, C>(dst, delta, cursor, cap_);
            if (!status) [[unlikely]] apply_raised<T, C>(dst, cursor, status);
            return status;
        } else {
            return apply_with<T, C>(dst, delta, cursor, cap_);
        }
    }

    template <XCheck C = default_mutable_check<L>, typename T>
    [[nodiscard]] XStatus apply_delta(XBuffer<T>& dst, XByteView delta, XDeltaCursor& cursor) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        return apply_delta<T, C>(dst.raw(), delta, cursor);
    }

    /// Applies the shared delta `msg` to the records `target` keeps for the stream `cursor` follows
    /// (docs/SHARED_DELTA.md section 3). With admit a message rejected after the head may be partly
    /// applied (the cursor is then empty); with full a rejected message changes nothing. When the
    /// target's records lie in an XBuffer, call this inside its edit(), where it can grow.
    template <XCheck C = default_mutable_check<L>, class Target>
    [[nodiscard]] XStatus apply_sync(XByteView msg, xsync::XSyncCursor& cursor, Target& target) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(Target);
        using Access = xsync::sd_detail::SyncAccess;
        return sync_apply<C>(msg, Access::state(cursor), target, Access::scratch(cursor));
    }

    /// A read-only view of `wire`'s root in its own bytes. The wire must be dense (as
    /// XWireEmission::dense always writes it), 8-byte aligned, and outlive the view. With
    /// XBUFFER_FORCE_FULL_CHECK the full check also runs, on a copy.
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
        // A view's first reads would miss one after another in the caller's loops: a small wire has all
        // its lines requested here.
        if (used <= view_prefetch_bytes) {
            const auto first = reinterpret_cast<std::uintptr_t>(raw) & ~std::uintptr_t(63);
            const auto last = reinterpret_cast<std::uintptr_t>(raw) + used - 1;
            for (auto line = first + 64; line <= last; line += 64)
                XBUFFER_DETAIL_PREFETCH_WITH_MSVC(reinterpret_cast<const void*>(line), 0);
        }
        // Not a local array, which triggers MSVC /GS cookies.
        std::uint64_t w0, w1, w2, w3;
        std::memcpy(&w0, raw, 8);
        std::memcpy(&w1, raw + 8, 8);
        std::memcpy(&w2, raw + 16, 8);
        std::memcpy(&w3, raw + 24, 8);
        // Word 3: used_bytes and extent_count (0: dense). On a big-endian host used_bytes is the high
        // half.
        const std::uint64_t used_word =
            detail::host_big_endian ? detail::word_of(static_cast<std::uint32_t>(used), 0) : used;
        const std::uint64_t diff = (w0 ^ image[0]) | (w1 ^ image[1]) | (w2 ^ image[2]) | (w3 ^ used_word);
        if (diff != 0 || used <= XWIRE_PAYLOAD_BEGIN || used > cap_.value || (used & 7u) != 0) [[unlikely]]
            return framing_error<T>(wire, who);
        if ((reinterpret_cast<std::uintptr_t>(raw) & 7u) != 0) [[unlikely]]
            return view_error(XErrc::invalid_argument, who, "the wire must start on an 8-byte boundary");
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
            XUntypedBuffer copy;
            XStatus full = detail::try_v([&] { return detail::ReceiverAccess::load_full<T>(copy, wire, cap_, who); });
            if (!full) return std::move(full).error();
        }
        return XView<T>(object, wire, C);
    }

    template <typename T, XCheck C = default_view_check<L>, typename W>
        requires (!std::is_convertible_v<const W&, std::span<const std::byte>> && std::is_convertible_v<const W&, XByteView>)
    [[nodiscard]] XResult<XView<T>> view(const W& wire) const {
        return view<T, C>(std::span<const std::byte>(XByteView(wire)));
    }

private:
    // A maximum the sender outgrew is raised, not a guard.
    template <XCheck C>
    static constexpr bool raises = L != XLink::from_client && C == XCheck::admit && !detail::force_full_check;

    template <typename T, XCheck C>
    XStatus reload_with(XUntypedBuffer& dst, std::span<const std::byte> wire, const MaximumCapacity& cap) {
        if constexpr (C == XCheck::full || detail::force_full_check) {
            return detail::try_v([&] { return detail::ReceiverAccess::reload_full<T>(dst, wire, cap); },
                                 "XReceiver::reload<T, full>()");
        } else {
            return detail::try_v([&] { return detail::ReceiverAccess::reload_admit<T>(dst, wire, cap); });
        }
    }
    // Made in the returned object, no move on the way out: one object at the function's scope,
    // because GCC before 14 moves a local of an inner block.
    template <typename Buffer, typename T, XCheck C>
    XResult<Buffer> load_as(std::span<const std::byte> wire) {
        check_mutable<C>();
        XResult<Buffer> loaded = load_with<Buffer, T, C>(wire, cap_);
        if constexpr (raises<C>)
            if (!loaded) [[unlikely]] load_raised<T, C>(wire, loaded);
        return loaded;
    }
    static XUntypedBuffer& raw_of(XUntypedBuffer& buffer) noexcept { return buffer; }
    template <typename T>
    static XUntypedBuffer& raw_of(XBuffer<T>& buffer) noexcept { return buffer.raw(); }
    template <typename Buffer, typename T, XCheck C>
    XResult<Buffer> load_with(std::span<const std::byte> wire, const MaximumCapacity& cap) {
        return detail::try_v_emplace<Buffer>([&](Buffer& out) {
            if constexpr (C == XCheck::full || detail::force_full_check)
                return detail::ReceiverAccess::load_full<T>(raw_of(out), wire, cap, "XReceiver::load<T, full>()");
            else
                return detail::ReceiverAccess::load_admit<T>(raw_of(out), wire, cap);
        });
    }
    template <typename T, XCheck C>
    XStatus apply_with(XUntypedBuffer& dst, std::span<const std::byte> delta, XDeltaCursor& cursor,
                       const MaximumCapacity& cap) {
        if constexpr (C == XCheck::full || detail::force_full_check) {
            return detail::try_v([&] { return detail::DeltaAccess::apply<T, false>(dst, delta, cursor, cap); },
                                 "XReceiver::apply_delta<T, full>()");
        } else {
            return detail::try_v([&] { return detail::DeltaAccess::apply<T, true>(dst, delta, cursor, cap); });
        }
    }
    // When `result` was refused for the maximum and that can be raised, the call once more. Out of
    // line, so that the calls above inline as before.
    template <typename T, XCheck C>
    XBUFFER_DETAIL_COLD void reload_raised(XUntypedBuffer& dst, std::span<const std::byte> wire, XStatus& result) {
        if (result.error().code != XErrc::capacity_exceeded) return;
        MaximumCapacity cap = cap_;
        const std::size_t own = dst.maximum_capacity();
        if (!detail::ReceiverAccess::raise_for(dst, detail::wire_raise_to(wire), cap)) return;
        result = reload_with<T, C>(dst, wire, cap);
        if (!result) detail::ReceiverAccess::restore_maximum(dst, own);
    }
    template <typename T, XCheck C, typename Buffer>
    XBUFFER_DETAIL_COLD void load_raised(std::span<const std::byte> wire, XResult<Buffer>& result) {
        if (result.error().code != XErrc::capacity_exceeded) return;
        MaximumCapacity cap = cap_;
        if (!detail::ReceiverAccess::raise_cap(detail::wire_raise_to(wire), cap)) return;
        result = load_with<Buffer, T, C>(wire, cap);
    }
    // The delta comes back from the cursor: the caller keeps no copy across the call.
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
