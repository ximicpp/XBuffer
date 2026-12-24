// The native library under the C# version: what xbuffer_core.h declares, for
// every message type. No exception leaves a function here.

#include "containers.hpp"

#include <mutex>
#include <type_traits>

#if XBUFFER_NO_EXCEPTIONS
#error "XBuffer: the C# library is built with exceptions"
#endif

using namespace xbuffer;
using xbuffer::csharp::Core;
using xbuffer::csharp::Place;

struct XBase {
    XDeltaBaseline baseline;
    std::string delta;
};

namespace {

// The layouts that C# declares too (XTypeTable.cs, XControl.cs).
constexpr std::size_t pointer = sizeof(void*);
static_assert(offsetof(XType, order) == 12 && offsetof(XType, headCount) == 24 &&
              offsetof(XType, elem) == (pointer == 8 ? 32u : 28u) &&
              offsetof(XType, headType) == offsetof(XType, elem) + 4 * pointer);
static_assert(offsetof(XCtl, version) == pointer && offsetof(XCtl, rootEnd) == pointer + 4u &&
              offsetof(XCtl, error) == pointer + 8u && offsetof(XCtl, core) == (pointer == 8 ? 24u : 16u) &&
              offsetof(XCtl, next) == offsetof(XCtl, core) + pointer);

Core& core_of(XCtl* c) noexcept { return *static_cast<Core*>(c->core); }

// The blocks of freed buffers.
class Spares {
public:
    XCtl* take() noexcept {
        const std::lock_guard lock(mutex_);
        XCtl* const c = first_;
        if (c) first_ = c->next;
        return c;
    }
    void give(XCtl* c) noexcept {
        const std::lock_guard lock(mutex_);
        c->next = first_;
        first_ = c;
    }

private:
    std::mutex mutex_;
    XCtl* first_ = nullptr;
};
Spares& spares() noexcept {
    static Spares& all = *new Spares;   // never destroyed: a buffer may be freed while the process ends
    return all;
}

// step(): its code, or that of what it throws.
template <class Step>
XErrc run(Step&& step) noexcept {
    try {
        return step();
    } catch (const XException& e) {
        return e.code();
    } catch (const std::bad_alloc&) {
        return XErrc::host_allocation_failed;
    } catch (...) {
        return XErrc::unspecified;
    }
}
template <class Result>
XErrc code_of(const Result& result) noexcept {
    return result ? XErrc::ok : result.error().code;
}

// What C# reads, as a call leaves it. A failure recorded in the buffer is
// reported once, by the call it happened in.
XErrc finish(XCtl* c, XErrc code) noexcept {
    Core& core = core_of(c);
    c->image = reinterpret_cast<std::uint8_t*>(core.image());
    if (code == XErrc::ok) return code;
    if (core.error() != XErrc::ok) core.clear_error();
    c->error = std::uint32_t(code);
    return code;
}
// After a call that may have replaced the content.
std::uint32_t received(XCtl* c, XErrc code) noexcept {
    Core& core = core_of(c);
    core.moves.replaced(*c);
    c->rootEnd = core.has_root() ? std::uint32_t(csharp::Walks::root_end(csharp::Walks::type_of(core))) : 0u;
    return std::uint32_t(finish(c, code));
}
std::uint32_t changed(XCtl* c, XErrc code) noexcept { return finish(c, code) == XErrc::ok ? 0u : XC_FAILED; }

// The bytes of the image that are in use.
std::size_t used_of(const Core& core) noexcept {
    const auto* const arena = core.arena();
    return arena ? static_cast<std::size_t>(arena->used_end) : 0u;
}

std::span<const std::byte> bytes_of(const void* data, std::uint32_t bytes) noexcept {
    return {static_cast<const std::byte*>(data), bytes};
}

} // namespace

extern "C" {

std::uint64_t XC_CALL xc_abi(void) {
    return std::uint64_t(XC_INTERFACE) << 32 | std::uint32_t(XBUFFER_VERSION_MAJOR) << 16 |
           std::uint32_t(XBUFFER_VERSION_MINOR) << 8 | std::uint32_t(XBUFFER_VERSION_PATCH);
}

// ---- buffers ---------------------------------------------------------------

XCtl* XC_CALL xc_new(const XType* root, std::uint64_t schemaHash, std::uint64_t rootTypeId, std::uint32_t maximumCapacity) {
    XCtl* c = spares().take();
    if (!c) c = new (std::nothrow) XCtl{};
    if (!c) return nullptr;
    Core* const core = new (std::nothrow) Core(*c, *root, schemaHash, rootTypeId, maximum_capacity(maximumCapacity));
    if (!core) {
        spares().give(c);
        return nullptr;
    }
    c->core = core;
    c->error = 0;
    (void)received(c, XErrc::ok);
    return c;
}

void XC_CALL xc_free(XCtl* c) {
    if (!c || !c->core) return;
    delete &core_of(c);
    c->core = nullptr;
    c->image = nullptr;
    c->rootEnd = 0;
    ++c->version;
    spares().give(c);
}

std::uint32_t XC_CALL xc_reset(XCtl* c) {
    return received(c, run([&] {
        core_of(c).reset();
        return XErrc::ok;
    }));
}

std::uint32_t XC_CALL xc_load(XCtl* c, const void* wire, std::uint32_t bytes, std::int32_t full) {
    return received(c, run([&] {
        const auto data = bytes_of(wire, bytes);
        return code_of(full ? core_of(c).reload<false>(data) : core_of(c).reload<true>(data));
    }));
}

void* XC_CALL xc_prepare(XCtl* c, std::uint32_t bytes, std::int32_t full) {
    void* room = nullptr;
    const std::uint32_t code = received(c, run([&] {
        const auto to = full ? core_of(c).prepare<false>(bytes) : core_of(c).prepare<true>(bytes);
        if (to) room = to->data();
        return code_of(to);
    }));
    return code == 0 ? room : nullptr;
}
std::uint32_t XC_CALL xc_commit(XCtl* c, std::uint32_t bytes, std::int32_t full) {
    return received(c, run([&] {
        return code_of(full ? core_of(c).commit<false>(bytes) : core_of(c).commit<true>(bytes));
    }));
}

std::uint32_t XC_CALL xc_apply(XCtl* c, const void* delta, std::uint32_t bytes, std::int32_t full) {
    Core& core = core_of(c);
    const auto data = bytes_of(delta, bytes);
    const bool had_root = core.has_root();
    core.changes.before(*c);
    const XErrc code = run([&] {
        return code_of(full ? core.apply_delta<false>(data, core.cursor) : core.apply_delta<true>(data, core.cursor));
    });
    // A refused change leaves the content as it was, unless it was a whole one.
    if (code != XErrc::ok ? core.has_root() != had_root : (std::to_integer<unsigned>(data[3]) & XDELTA_FLAG_KEY) != 0) {
        (void)received(c, code);
    } else {
        if (code == XErrc::ok) core.moves.moved(*c, c->rootEnd, XBufferCore::MAX_PAYLOAD - c->rootEnd, csharp::Moves::gone);
        (void)finish(c, code);
    }
    if (code == XErrc::ok) core.changes.applied(*c, csharp::Walks::type_of(core), used_of(core), data, core.cursor);
    return std::uint32_t(code);
}
std::uint32_t XC_CALL xc_changed(XCtl* c, std::uint32_t first, std::uint32_t stride, std::uint32_t count, std::uint32_t from,
                                 std::uint32_t* end) {
    if (c->core) return core_of(c).changes.next(*c, first, stride, count, from, *end);
    *end = count;
    return (std::min)(from, count);
}
void XC_CALL xc_clear_changes(XCtl* c) {
    Core& core = core_of(c);
    core.changes.clear(*c, csharp::Walks::type_of(core), used_of(core), core.cursor);
}

std::uint32_t XC_CALL xc_verify(XCtl* c) {
    return std::uint32_t(finish(c, run([&] {
        core_of(c).verify_image();
        return XErrc::ok;
    })));
}
std::uint32_t XC_CALL xc_relayout(XCtl* c) {
    Core& core = core_of(c);
    core.laying_out = true;
    const XErrc code = run([&] { return code_of(core.relayout()); });
    core.laying_out = false;
    return std::uint32_t(finish(c, code));
}
std::uint32_t XC_CALL xc_shrink(XCtl* c) {
    return std::uint32_t(finish(c, run([&] {
        core_of(c).shrink_to_fit();
        return core_of(c).error();
    })));
}

const void* XC_CALL xc_wire(XCtl* c, std::uint32_t* bytes) {
    std::span<const char> wire;
    const XErrc code = run([&] {
        const auto saved = core_of(c).save(core_of(c).wire);
        if (saved) wire = *saved;
        return code_of(saved);
    });
    *bytes = std::uint32_t(wire.size());
    return finish(c, code) == XErrc::ok ? wire.data() : nullptr;
}

XBase* XC_CALL xc_base_new(void) { return new (std::nothrow) XBase; }
void XC_CALL xc_base_free(XBase* b) { delete b; }
const void* XC_CALL xc_save_delta(XCtl* c, XBase* b, std::int32_t digest, std::uint32_t* bytes) {
    XDeltaOptions options;
    options.digest = digest != 0;
    b->delta.clear();
    const XErrc code = run([&] { return code_of(core_of(c).save_delta(b->delta, b->baseline, options)); });
    *bytes = code == XErrc::ok ? std::uint32_t(b->delta.size()) : 0u;
    return finish(c, code) == XErrc::ok ? b->delta.data() : nullptr;
}

// ---- content ---------------------------------------------------------------

std::uint32_t XC_CALL xc_follow(XCtl* c, std::uint32_t offset, std::uint32_t version) {
    return c->core ? core_of(c).moves.follow({offset, 1}, version, c->rootEnd).offset : XC_FAILED;
}
std::uint32_t XC_CALL xc_follow_run(XCtl* c, std::uint32_t offset, std::uint32_t version, std::uint32_t* bytes) {
    if (!c->core) return XC_FAILED;
    const auto now = core_of(c).moves.follow({offset, *bytes}, version, c->rootEnd);
    *bytes = now.bytes;
    return now.offset;
}

std::uint32_t XC_CALL xc_open(XCtl* c, const XType* type, std::uint32_t head, std::uint32_t index) {
    std::uint32_t at = 0;
    return changed(c, csharp::open(core_of(c), *type, head, index, nullptr, at)) == 0 ? at : XC_FAILED;
}
std::uint32_t XC_CALL xc_open_text(XCtl* c, const XType* type, std::uint32_t head, std::uint32_t index, const void* key,
                                   std::uint32_t length) {
    std::uint32_t at = 0;
    const std::string_view text(static_cast<const char*>(key), length);
    return changed(c, csharp::open(core_of(c), *type, head, index, &text, at)) == 0 ? at : XC_FAILED;
}
std::uint32_t XC_CALL xc_remove(XCtl* c, const XType* type, std::uint32_t head, std::uint32_t index) {
    const csharp::Elements e(*type->elem);
    csharp::Container(core_of(c), e, Place(core_of(c), head).head()).remove(index);
    return 0;
}
std::uint32_t XC_CALL xc_reserve(XCtl* c, const XType* type, std::uint32_t head, std::uint32_t capacity) {
    return changed(c, csharp::reserve(core_of(c), *type, head, capacity));
}
std::uint32_t XC_CALL xc_assign(XCtl* c, const XType* type, std::uint32_t head, const void* source, std::uint32_t count) {
    return changed(c, csharp::assign(core_of(c), *type, head, source, count));
}
std::uint32_t XC_CALL xc_clear(XCtl* c, const XType* type, std::uint32_t head) {
    const csharp::Elements e(*type->elem);
    csharp::Container(core_of(c), e, Place(core_of(c), head).head()).clear();
    return 0;
}
std::uint32_t XC_CALL xc_destroy(XCtl* c, const XType* type, std::uint32_t offset) {
    char* const at = core_of(c).image() + offset;
    csharp::Container::release(core_of(c), *type, at);
    std::memset(at, 0, std::uint32_t(type->size));
    return 0;
}
std::uint32_t XC_CALL xc_set_text(XCtl* c, std::uint32_t head, const void* text, std::uint32_t length) {
    Core& core = core_of(c);
    XRef<XString, Place> string(proxy_detail::Anchor(core.control()), Place(core, head));
    const bool done = string.assign(std::string_view(static_cast<const char*>(text), length));
    return changed(c, done ? XErrc::ok : core.error());
}

} // extern "C"
