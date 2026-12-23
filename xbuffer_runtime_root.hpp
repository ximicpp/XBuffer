#ifndef XBUFFER_RUNTIME_ROOT_HPP
#define XBUFFER_RUNTIME_ROOT_HPP

// A buffer whose message type is known only at run time: the core of the C#
// library (csharp/native), which holds no message type. RuntimeType says what
// the library reads from T at compile time elsewhere; the receive, save,
// delta and relayout code is the same (detail::RuntimeRoot stands for T).
// Internal: no compatibility promise.

#include "xbuffer_receiver.hpp"

namespace xbuffer::detail {

// A root type at run time. `shape` is the walks' own description of it. Every
// type is little-endian, at most 8-byte aligned and admitted as a wire type.
struct RuntimeType {
    std::uint64_t schema_hash;
    std::uint64_t root_type_id;
    std::uint32_t root_bytes;  // sizeof the root object
    const void* shape;
    // The full check below the root block, which is registered (validate_wire_value).
    vstatus (*validate)(XBufferCore&, const void* root, WireValidationContext&);
    // The compact wire (write_compact_image, measure_compact_image).
    CompactImageOps compact;
    // The root's own spare bytes (root_spare_value); null: not read.
    std::int64_t (*root_spare)(XBufferCore&) noexcept;
    // The two walks of a relayout at the maximum (GrowthOps).
    void (*measure_growth)(XBufferCore&, GrowthMeasure&) noexcept;
    void (*write_growth)(XBufferCore&, GrowthWriter&) noexcept;
    // A relayout replaced the image by what the last of these walks, or of
    // compact.write, wrote. Null: nobody asks.
    void (*relaid)(XBufferCore&) noexcept = nullptr;
};

// The buffer of a RuntimeType. Its address is its identity to the templates,
// so it is neither moved nor swapped.
class RuntimeBuffer : public XUntypedBuffer {
public:
    RuntimeBuffer(const RuntimeType& type, MaximumCapacity cap) noexcept
        : type_(type), cap_(cap), key_{true, &relayout_root_of, nullptr},
          ops_{type.schema_hash, type.root_type_id, &VerifiedPathsAccess::keyed<RuntimeRoot>,
               &image_holds_root<RuntimeRoot>, &image_free_blocks<RuntimeRoot>, type.compact, type.root_spare,
               std::uint32_t(root_at + type.root_bytes)},
          growth_{type.measure_growth, &write_growth_of, type.root_bytes,
                  std::uint32_t(root_at + arena_header::block_size(type.root_bytes))} {}
    RuntimeBuffer(const RuntimeBuffer&) = delete;
    RuntimeBuffer& operator=(const RuntimeBuffer&) = delete;

    const RuntimeType& type() const noexcept { return type_; }
    bool has_root() const noexcept { return this->root_is<RuntimeRoot>(); }
    char* image() noexcept { return this->data(); }
    std::uint32_t used() const noexcept { return this->arena() ? this->arena()->used_end : 0u; }

    // XBuffer<T>::create and reset: an empty root of zero bytes.
    vstatus reset() {
        if (this->data() == nullptr)
            XBUFFER_VTRY(this->create_receiver_storage((std::min)(initial_bytes, std::size_t(cap_.value)), cap_));
        const std::uint32_t block = arena_header::block_size(type_.root_bytes);
        if (has_root()) [[likely]] {
            std::memset(this->template reset_keeping_root<true>(block), 0, block);
            return vok();
        }
        this->reset_arena(this->home_size());
        const XErrc room = this->arena() ? this->make_room(block) : XErrc::out_of_storage;
        if (room != XErrc::ok) XBUFFER_VFAIL(XBadAlloc, room, arena_failure_message);
        void* raw = nullptr;
        XBUFFER_TRY {
            raw = this->allocate_block(block, 8);
        } XBUFFER_CATCH(const std::bad_alloc&) {
            XBUFFER_VFAIL(XBadAlloc, XErrc::out_of_storage, arena_failure_message);
        }
        std::memset(raw, 0, block);
        flags_.typed_root_access_allowed = true;
        this->template bind_root<RuntimeRoot>();
        this->template write_fingerprint<RuntimeRoot>();
        return vok();
    }

    // XReceiver's reload, prepare, commit and apply_delta. Admit: on a trusted
    // link, where a maximum the sender outgrew is raised; else the full check.
    template <bool Admit>
    XStatus reload(std::span<const std::byte> wire) {
        return XReceiver<XLink::from_server>(cap_)
            .template reload<RuntimeRoot, Admit ? XCheck::admit : XCheck::full>(*this, wire);
    }
    template <bool Admit>
    XResult<std::span<std::byte>> prepare(std::size_t bytes) {
        std::span<std::byte> room;
        return try_v_into(room, [&] { return ReceiverAccess::prepare<raises<Admit>>(*this, bytes, cap_, room); });
    }
    template <bool Admit>
    XStatus commit(std::size_t bytes) {
        return try_v([&] { return ReceiverAccess::commit<RuntimeRoot, raises<Admit>, raises<Admit>>(*this, bytes, cap_); },
                     "XReceiver::commit<T>()");
    }
    template <bool Admit>
    XStatus apply_delta(std::span<const std::byte> delta, XDeltaCursor& cursor) {
        return XReceiver<XLink::from_server>(cap_)
            .template apply_delta<RuntimeRoot, Admit ? XCheck::admit : XCheck::full>(*this, delta, cursor);
    }

    // XBuffer<T>::borrow_wire(scratch): the image itself when it is the wire,
    // else the wire saved into `scratch`.
    XResult<std::span<const char>> save(std::string& scratch, XWireEmission emission = XWireEmission::automatic) {
        std::span<const char> wire;
        return try_v_into(wire, [&]() -> vstatus {
            XBUFFER_VTRY(this->refuse_pinned_emit_v("save_verified<T>()", &scratch));
            if (this->block_failed()) [[unlikely]] return this->refuse_failed_emit_v(scratch);
            if (has_root() && !this->image_unsendable() && image_is_wire(emission)) {
                wire = {this->data(), this->arena()->used_end};
                return vok();
            }
            XBUFFER_VTRY(VerifiedPathsAccess::save_general_v(*this, scratch, emission, ops_));
            wire = {scratch.data(), scratch.size()};
            return vok();
        });
    }

    XResult<XDeltaStats> save_delta(std::string& out, XDeltaBaseline& baseline, XDeltaOptions options = {}) {
        return this->template try_save_delta_into<RuntimeRoot>(out, baseline, options);
    }

    XStatus relayout() {
        const std::uint64_t before = this->epoch();
        XStatus status = this->relayout_image(has_root(), type_.compact);
        if (this->epoch() != before) tell_relaid();
        return status;
    }

    // Whether the image holds a verified root and its free blocks and graph
    // pass the full check now (XCheck::full's walk, in place). Nothing in the
    // image is trusted, the free blocks' links neither: a caller that writes
    // through old pointers finds out here.
    vstatus verify_image() {
        const RuntimeRoot* root = has_root() ? find_root<RuntimeRoot>(*this) : nullptr;
        if (!root) XBUFFER_VFAIL(XException, XErrc::no_root, "verify_image(): the buffer holds no root");
        if (!this->free_table_complete()) return verify_structural_wire_graph(*root, static_cast<XBufferCore&>(*this));
        return verify_loaded_image(*root, static_cast<XBufferCore&>(*this), default_wire_upstream(), nullptr, "verify_image()");
    }

private:
    friend class ::xbuffer::XBufferCore;
    friend const RuntimeType& runtime_type(const XBufferCore&) noexcept;
    friend const RootTypeOps& runtime_root_ops(const XBufferCore&) noexcept;

    template <bool Admit>
    static constexpr bool raises = Admit && !force_full_check;
    static constexpr std::size_t initial_bytes = 4096;

    // VerifiedPathsAccess::image_is_wire<T>, past image_unsendable().
    bool image_is_wire(XWireEmission emission) noexcept {
        if (emission == XWireEmission::dense) return true;
        if (this->arena()->free_bytes >= wire_free_run_min_gap) return false;
        return emission != XWireEmission::automatic || !VerifiedPathsAccess::auto_compact(*this, ops_, true);
    }
    // The content's epoch tells whether the image was replaced, whatever came
    // of the room asked for after it. So the storage gets longer, which may
    // move it to a new epoch too, at the end of the walk that wrote the image.
    static XErrc relayout_root_of(XBufferCore& core, const GrowthRequest& request) noexcept {
        auto& self = static_cast<RuntimeBuffer&>(core);
        self.written_ = 0;
        const XErrc room = self.relayout_growing(request, self.has_root(), self.growth_);
        if (self.written_ != 0 && self.epoch() != self.written_) self.tell_relaid();
        return room;
    }
    static void write_growth_of(XBufferCore& core, GrowthWriter& w) noexcept {
        auto& self = static_cast<RuntimeBuffer&>(core);
        self.type_.write_growth(core, w);
        const std::size_t size = sizeof(arena_header) + w.cursor;
        if (w.overflow || (size > self.raw_size() && self.make_room(size - self.used()) != XErrc::ok)) return;
        self.written_ = self.epoch();
    }
    void tell_relaid() noexcept {
        if (type_.relaid) type_.relaid(*this);
    }

    RuntimeType type_;
    MaximumCapacity cap_;
    RootKey key_;
    RootTypeOps ops_;
    GrowthOps growth_;
    std::uint64_t written_ = 0;  // the epoch write_growth_of ended in, 0: it failed
};

inline const RuntimeType& runtime_type(const XBufferCore& core) noexcept {
    return static_cast<const RuntimeBuffer&>(core).type_;
}
inline const RootTypeOps& runtime_root_ops(const XBufferCore& core) noexcept {
    return static_cast<const RuntimeBuffer&>(core).ops_;
}
inline std::uint64_t runtime_schema_hash(const XBufferCore& core) noexcept { return runtime_type(core).schema_hash; }
inline std::uint64_t runtime_root_type_id(const XBufferCore& core) noexcept { return runtime_type(core).root_type_id; }
inline std::uint32_t runtime_root_bytes(const XBufferCore& core) noexcept { return runtime_type(core).root_bytes; }
inline vstatus runtime_root_validate(XBufferCore& core, WireValidationContext& ctx) {
    return runtime_type(core).validate(core, static_cast<const char*>(core.get_address()) + XBufferCore::root_at, ctx);
}

} // namespace xbuffer::detail

inline const xbuffer::XBufferCore::RootKey* xbuffer::XBufferCore::runtime_root_key() const noexcept {
    return &static_cast<const detail::RuntimeBuffer&>(*this).key_;
}

#endif
