// The native library of the C# version. It has no knowledge of its own: xbuffer/ext/untyped.hpp and untyped_content.hpp do the
// work, and this file gives them a C interface.
#include "xbuffer_core.h"

#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/handshake.hpp>
#include <xbuffer/ext/share.hpp>
#include <xbuffer/ext/untyped_content.hpp>
#include <xbuffer/image.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <span>
#include <utility>
#include <vector>

#include <xbuffer/version.hpp>

#if defined(__x86_64__) || defined(__i386__)
#define XC_X86 1
#elif defined(_M_X64) || defined(_M_IX86)
#define XC_X86 1
#include <immintrin.h>
#include <intrin.h>
#else
#define XC_X86 0
#endif

namespace {

using namespace xbuffer::image;
using xbuffer::XBytes;
using xbuffer::XErrc;
using xbuffer::XWire;

// ---------------------------------------------------------------- registers

// A C# method that has copied 32 bytes at once can leave the upper halves of the vector registers in use when it calls another
// one that calls us (.NET 11). This library is compiled for processors without them, and its instructions wait for these halves:
// removing an element took 130 ns instead of 20. So whatever changes, reads or writes content puts them out of use first.
#if XC_X86
bool has_upper_halves() noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    int cpu[4];
    __cpuid(cpu, 1);
    constexpr int SAVED_BY_SYSTEM = 1 << 27, AVX = 1 << 28;
    return (cpu[2] & SAVED_BY_SYSTEM) != 0 && (cpu[2] & AVX) != 0 && (_xgetbv(0) & 6) == 6;
#else
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx") != 0;
#endif
}
const bool gUpperHalves = has_upper_halves();
inline void clean_registers() noexcept {
    if (gUpperHalves) {
#if defined(_MSC_VER) && !defined(__clang__)
        _mm256_zeroupper();
#else
        __asm__ volatile("vzeroupper");
#endif
    }
}
#else
inline void clean_registers() noexcept {}
#endif

// ---------------------------------------------------------------- types

const MadeType& type_of(const XType* type) noexcept { return *reinterpret_cast<const MadeType*>(type); }
const XType* handle_of(const MadeType& type) noexcept { return reinterpret_cast<const XType*>(&type); }
const Type* described_by(const XType* type) noexcept { return type != nullptr ? &type_of(type).type : nullptr; }
const Table& message_of(const XMessage* message) noexcept { return *reinterpret_cast<const Table*>(message); }

const Field* copy_of(const XField* fields, std::uint32_t count) noexcept {
    Field* const result = take_constants<Field>(count);
    for (std::uint32_t i = 0; i != count; ++i) {
        char* const name = take_constants<char>(fields[i].name_length + std::size_t{1});
        std::memcpy(name, fields[i].name, fields[i].name_length);
        new (result + i) Field{{name, fields[i].name_length}, fields[i].offset, described_by(fields[i].type)};
    }
    return result;
}

// ---------------------------------------------------------------- buffers

// A place that a view must not use any more if it was taken before this version.
struct Ended {
    std::uintptr_t start, end;
    std::uint32_t version;
};

struct Core {
    explicit Core(const Table& table, std::uint32_t limit) noexcept : buffer(table, limit), incoming{Buffer(table, limit)} {}
    Core(const Core&) = delete;
    Core& operator=(const Core&) = delete;
    ~Core() { std::free(packed); }

    Buffer buffer;                 // not in use for one that belongs to C++, see buffer_in()
    Incoming incoming;
    Scope scope;
    std::byte* packed = nullptr;   // the last message of xc_pack()
    std::size_t packed_room = 0;
    std::uint32_t first = 0;       // the version with which the edit began
    std::vector<Ended> ended;      // since then

    // Of a shared buffer.
    Visit visit;                   // while an edit is open
    bool joined = false;           // that edit is a part of one that C++ has open
    std::uint64_t seen = 0;        // the change that C# knows of
};
Core& core_of(const XCtl* c) noexcept { return *static_cast<Core*>(c->core); }
// In the core or, if it is shared, in the C++ program.
Buffer& buffer_in(const XCtl* c) noexcept { return *static_cast<Buffer*>(c->buffer); }
Shared* shared_in(const XCtl* c) noexcept { return static_cast<Shared*>(c->shared); }

// C# begins and ends an edit without us as long as it only writes values (XCtl.untold). The core hears of that here, before
// anything that could depend on it.
XBUFFER_NOINLINE void tell(XCtl* c) noexcept {
    c->untold = 0;
    if (c->writing != 0) {
        if (c->shared != nullptr) {
            core_of(c).visit.begin(*shared_in(c), true);
        }
        Scope& scope = core_of(c).scope;
        static_cast<void>(begin(scope, buffer_in(c)));   // cannot fail: there is memory, and no scope
#if defined(XBUFFER_CORE_STATIC)
        // The C++ program can have the same list. What it has opened since this edit began ends first, and must not take this
        // scope off the list then: so it goes to the end.
        if (Scope* last = std::exchange(scope.outer, nullptr); last != nullptr) {
            current_scope() = last;
            while (last->outer != nullptr) {
                last = last->outer;
            }
            last->outer = &scope;
        }
#endif
    } else {
        buffer_in(c).change = next_change();
    }
}
XCtl* told(XCtl* c) noexcept {
    if (c->untold != 0) {
        tell(c);
    }
    return c;
}
// For calls that only read, which several threads can do at once: they have to know if an edit is open, and nothing more.
XCtl* read_of(XCtl* c) noexcept { return c->writing != 0 ? told(c) : c; }

// The control blocks of freed buffers.
std::mutex gUnusedLock;
XCtl* gUnused = nullptr;

void next_version(XCtl* c) noexcept {
    c->version += c->version != std::numeric_limits<std::uint32_t>::max() ? 1 : 2;   // 0 is no version
}
// Is C++ at work in the buffer? Then C# asks first, because only we can see what C++ does.
XBUFFER_NOINLINE void look_at_owner(XCtl* c) noexcept {
    const Shared& shared = *shared_in(c);
    core_of(c).seen = shared.buffer->change;
    c->ask = shared.at_work != nullptr && !shared.guest_at_work;
    if (c->ask != 0) {
        c->quiet = 0;
        c->sendable = 0;
    }
}
// What C# can do without us: as finish_scope() for an edit that changed nothing here, and as borrow(). Without branches, which
// took longer than all the rest of a small delta.
XBUFFER_INLINE void look_at_state(XCtl* c) noexcept {
    const Buffer& buffer = buffer_in(c);
    const std::uint32_t used = buffer.used, dead = buffer.free.bytes;
    const bool whole = (buffer.data != nullptr) & (buffer.pieces == nullptr);
    const bool quiet = whole & (c->checks == 0) & (used <= buffer.limit) & !is_mostly_free(used, dead);
    const bool sendable = whole & !buffer.unclean & !is_untidy(used, dead);
    c->quiet = std::uint32_t{quiet};
    c->sendable = used & (0 - std::uint32_t{sendable});
    if (c->shared != nullptr) [[unlikely]] {
        look_at_owner(c);
    }
}
// The buffer has changed, or its memory is another one.
std::uint32_t changed(XCtl* c, XErrc result = XErrc::ok) noexcept {
    const Buffer& buffer = buffer_in(c);
    const std::byte* const start = buffer.data != nullptr ? buffer.data : bytes_at(buffer.table->empty);
    c->root = reinterpret_cast<std::uint8_t*>(const_cast<std::byte*>(start)) + sizeof(Header);
    next_version(c);
    look_at_state(c);
    return static_cast<std::uint32_t>(result);
}
// For a call that needs a closed buffer or changes it as a whole, made while C++ is at work in it (XCtl.ask). It begins again
// here, and now sees what C++ has open: in the middle of an edit() it is `busy`.
template <class Call>
XBUFFER_COLD auto during_cpp(XCtl* c, Call call) noexcept {
    Visit visit;
    visit.begin(*shared_in(c), true);
    c->ask = 0;
    const auto result = call();
    visit.end(*shared_in(c));
    look_at_state(c);
    return result;
}
// The same for calls that change nothing at all, which several threads can make at once.
bool is_open_in_cpp(const XCtl* c) noexcept {
    const Shared* const shared = shared_in(c);
    if (shared == nullptr || shared->at_work == nullptr) {
        return false;
    }
    const Scope* scope = *shared->at_work;
    while (scope != nullptr && scope->buffer != shared->buffer) {
        scope = scope->outer;
    }
    return scope != nullptr;
}
// Laying out the content for a peer can have to join it first, which moves the root: the views of before end then.
class WatchLayout {
public:
    explicit WatchLayout(XCtl* c) noexcept
        : mControl(told(c)), mBuffer(buffer_in(c)), mBefore(mBuffer.data), mChange(mBuffer.change),
          mPieces(mBuffer.pieces != nullptr) {}
    WatchLayout(const WatchLayout&) = delete;
    WatchLayout& operator=(const WatchLayout&) = delete;
    ~WatchLayout() {
        if (mControl->writing == 0 && (mPieces || mBuffer.data != mBefore || mBuffer.change != mChange)) {
            changed(mControl);
        }
    }

private:
    XCtl* const mControl;
    const Buffer& mBuffer;
    const std::byte* const mBefore;
    const std::uint64_t mChange;
    const bool mPieces;
};
const void* message_or_null(XCtl* c, const XWire& wire, std::uint32_t* bytes) noexcept {
    c->error = static_cast<std::uint32_t>(wire.status().code());
    *bytes = static_cast<std::uint32_t>(wire.size());
    return wire ? wire.data() : nullptr;
}

// ---------------------------------------------------------------- checks

// Of a string or a container, inside an edit.
void before_change(XCtl* c) noexcept {
    clean_registers();
    static_cast<void>(told(c));
}

// Collects the places that a change of a buffer with checks takes away from their elements. Views of all other places stay.
class Watch {
public:
    explicit Watch(XCtl* c) noexcept : mControl(c->checks != 0 ? c : nullptr) { before_change(c); }
    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;
    ~Watch() {
        if (mEnded) {
            next_version(mControl);
            mControl->writing = mControl->version;
        }
    }

    void ends(const std::byte* place, std::size_t bytes) noexcept {
        if (mControl != nullptr && bytes != 0) {
            core_of(mControl).ended.push_back({address_of(place), address_of(place) + bytes, mControl->version});
            mEnded = true;
        }
    }
    // What lies in blocks below these elements. Before the change.
    void ends_below(const std::byte* element, std::uint32_t count, const Table& table) noexcept {
        for (; mControl != nullptr && count != 0 && table.slot_count != 0; --count, element += table.size) {
            for (std::uint32_t i = 0; i != table.slot_count; ++i) {
                const Slot& slot = table.slots[i];
                const Head& head = *object_at<Head>(element + slot.offset);
                if (slot.text == 0 && head.in_block()) {
                    ends_below(head.data(), head.size, *slot.element);
                    ends(head.data(), std::size_t{head.size} * slot.stride);
                }
            }
        }
    }

private:
    XCtl* const mControl;
    bool mEnded = false;
};
// The same for a change of one container.
class WatchElements : public Watch {
public:
    WatchElements(XCtl* c, const Head& head, const Table& element) noexcept
        : Watch(c), mHead(head), mElement(element), mData(head.data()), mSize(head.size) {}

    // Before the change: these elements go.
    void removes(std::uint32_t index, std::uint32_t count) noexcept {
        ends_below(mData + std::size_t{index} * mElement.size, count, mElement);
    }
    // After the change: the elements from this one on have moved, or all of them if they are in another block now.
    void moves_from(std::uint32_t index) noexcept {
        index = mHead.data() != mData ? 0 : index;
        ends(mData + std::size_t{index} * mElement.size, std::size_t{mSize - index} * mElement.size);
    }
    std::uint32_t size() const noexcept { return mSize; }   // before the change

private:
    const Head& mHead;
    const Table& mElement;
    const std::byte* const mData;
    const std::uint32_t mSize;
};

Head& head_of(void* head) noexcept { return *static_cast<Head*>(head); }
std::byte* at(void* place) noexcept { return static_cast<std::byte*>(place); }
const std::byte* at(const void* place) noexcept { return static_cast<const std::byte*>(place); }

}  // namespace

// ---------------------------------------------------------------- the interface

uint64_t XC_CALL xc_abi(void) {
    return std::uint64_t{XC_INTERFACE} << 32 | XBUFFER_VERSION_MAJOR << 16 | XBUFFER_VERSION_MINOR << 8 | XBUFFER_VERSION_PATCH;
}

const XType* XC_CALL xc_type(const XDescription* d) {
    Type type{static_cast<Kind>(d->kind), d->size, d->align, d->count, described_by(d->element), described_by(d->value)};
    if (d->fields != nullptr) {
        type.fields = copy_of(d->fields, d->count);
    }
    type.evolves = d->before != nullptr;
    type.evolves_from = described_by(d->before);
    return handle_of(make_type(type, at(d->start)));
}
void XC_CALL xc_entry(const XType* map, XEntry* entry) {
    const MadeType& type = type_of(map);
    *entry = {type.entries.size, value_offset(type.type), type.entries.signpost};
}
const XMessage* XC_CALL xc_message(const char* name, uint32_t length, const XType* root, uint32_t to_players,
                                   uint64_t* fingerprint) {
    char* const copy = take_constants<char>(length + std::size_t{1});
    std::memcpy(copy, name, length);
    const Table* const table = &make_message({{copy, length}, described_by(root), to_players != 0});
    *fingerprint = table->fingerprint;
    return reinterpret_cast<const XMessage*>(table);
}

// ---------------------------------------------------------------- buffers

namespace {

XCtl* new_control(Core* core, Shared* shared, std::uint32_t checks) noexcept {
    if (core == nullptr) {
        return nullptr;
    }
    XCtl* c;
    {
        const std::lock_guard<std::mutex> lock(gUnusedLock);
        c = gUnused;
        if (c != nullptr) {
            gUnused = c->next;
        }
    }
    if (c == nullptr) {
        c = static_cast<XCtl*>(std::calloc(1, sizeof(XCtl)));
        if (c == nullptr) {
            delete core;
            return nullptr;
        }
    }
    c->core = core;
    c->shared = shared;
    c->buffer = shared != nullptr ? shared->buffer : &core->buffer;
    c->checks = checks;
    c->untold = 0;
    c->ask = 0;
    c->shares = 1;
    changed(c);
    return c;
}
// Views of the buffer throw from now on.
void drop_core(XCtl* c) noexcept {
    delete &core_of(c);
    c->core = nullptr;
    c->buffer = nullptr;
    c->shared = nullptr;
    c->root = nullptr;
    c->writing = 0;
    c->quiet = 0;
    c->sendable = 0;
    c->ask = 1;
    next_version(c);
}

// What C++ tells us of a shared buffer. Inside an Edit nothing moves and no view ends, so there is nothing to do.
void owner_enters(void* guest) noexcept {
    XCtl* const c = static_cast<XCtl*>(guest);
    told(c);
    if (c->writing == 0) {
        next_version(c);
        c->ask = 1;
        c->quiet = 0;
        c->sendable = 0;
    }
}
void owner_leaves(void* guest) noexcept {
    XCtl* const c = static_cast<XCtl*>(guest);
    if (c->writing == 0) {
        changed(c);
    }
}
void owner_ends(void* guest) noexcept { drop_core(static_cast<XCtl*>(guest)); }

}  // namespace

XCtl* XC_CALL xc_new(const XMessage* message, uint32_t limit, uint32_t checks) {
    return new_control(new (std::nothrow) Core(message_of(message), limit), nullptr, checks);
}
XCtl* XC_CALL xc_attach(const XMessage* message, void* handle, uint32_t checks, uint32_t* error) {
    Shared& shared = *static_cast<Shared*>(handle);
    if (shared.layout != SHARED_LAYOUT || (shared.guest != nullptr && shared.enters != &owner_enters)) {
        *error = static_cast<std::uint32_t>(XErrc::refused);
        return nullptr;
    }
    if (fingerprint_of(*shared.buffer) != message_of(message).fingerprint) {
        *error = static_cast<std::uint32_t>(XErrc::wrong_type);
        return nullptr;
    }
    XCtl* c = static_cast<XCtl*>(shared.guest);
    if (c != nullptr) {
        ++c->shares;
        return c;
    }
    c = new_control(new (std::nothrow) Core(message_of(message), 0), &shared, checks);
    if (c == nullptr) {
        *error = static_cast<std::uint32_t>(XErrc::no_memory);
        return nullptr;
    }
    shared.enters = &owner_enters;
    shared.leaves = &owner_leaves;
    shared.ends = &owner_ends;
    shared.guest = c;
    return c;
}
void XC_CALL xc_look(XCtl* c) {
    const Buffer& buffer = buffer_in(c);
    const std::byte* const root = root_of(buffer);
    if (c->writing == 0 && (core_of(c).seen != buffer.change || reinterpret_cast<const std::byte*>(c->root) != root)) {
        changed(c);
    }
}
void XC_CALL xc_free(XCtl* c) {
    if (--c->shares != 0) {
        return;
    }
    if (c->core != nullptr) {
        if (Shared* const shared = shared_in(told(c)); shared != nullptr) {
            shared->guest = nullptr;
        }
        drop_core(c);
    }
    const std::lock_guard<std::mutex> lock(gUnusedLock);
    c->next = gUnused;
    gUnused = c;
}

namespace {

// Edits of several buffers end in the opposite order of their beginning, but the core may have heard of an outer one last.
void make_innermost(Scope& scope) noexcept {
    Scope*& innermost = current_scope();
    if (innermost == &scope) {
        return;
    }
    Scope* inner = innermost;
    while (inner != nullptr && inner->outer != &scope) {
        inner = inner->outer;
    }
    if (inner == nullptr) {
        fail("an Edit was used by several threads");
    }
    inner->outer = scope.outer;
    scope.outer = innermost;
    innermost = &scope;
}

}  // namespace

uint32_t XC_CALL xc_begin(XCtl* c) {
    Buffer& buffer = buffer_in(told(c));
    Core& core = core_of(c);
    if (c->shared != nullptr) {
        core.visit.begin(*shared_in(c), true);
        core.joined = !buffer.held && is_open(buffer);
    }
    const XErrc error = core.joined ? XErrc::ok : begin(core.scope, buffer);
    if (error == XErrc::ok) {
        changed(c);
        c->writing = c->version;
        core.first = c->version;
        core.ended.clear();
    } else if (c->shared != nullptr) {
        core.visit.end(*shared_in(c));
        look_at_state(c);
    }
    return static_cast<std::uint32_t>(error);
}
uint32_t XC_CALL xc_end(XCtl* c) {
    clean_registers();
    c->writing = 0;
    Core& core = core_of(c);
    XErrc result = XErrc::ok;
    if (!core.joined) {
        make_innermost(core.scope);
        result = end(core.scope);
    }
    if (c->shared != nullptr) {
        core.visit.end(*shared_in(c));
        core.joined = false;
    }
    return changed(c, result);
}

const void* XC_CALL xc_borrow(XCtl* c, uint32_t* bytes) {
    if (c->ask != 0) [[unlikely]] {
        return during_cpp(c, [&] { return xc_borrow(c, bytes); });
    }
    clean_registers();
    const WatchLayout watch(c);
    return message_or_null(c, borrow(buffer_in(c)), bytes);
}
const void* XC_CALL xc_pack(XCtl* c, uint32_t* bytes) {
    if (c->ask != 0) [[unlikely]] {
        return during_cpp(c, [&] { return xc_pack(c, bytes); });
    }
    clean_registers();
    const Buffer& buffer = buffer_in(told(c));
    Core& core = core_of(c);
    const std::size_t room = size_bytes(buffer) + COPY_SLACK;
    if (room > core.packed_room) {
        std::free(core.packed);
        core.packed = static_cast<std::byte*>(std::malloc(room));
        core.packed_room = core.packed != nullptr ? room : 0;
    }
    return message_or_null(c, core.packed != nullptr ? pack_into(buffer, core.packed, core.packed_room) : XWire(XErrc::no_memory),
                           bytes);
}
uint32_t XC_CALL xc_pack_into(XCtl* c, void* out, uint32_t* bytes) {
    clean_registers();
    const Buffer& buffer = buffer_in(read_of(c));
    const XWire wire = is_open_in_cpp(c) ? XWire(XErrc::busy) : pack_into(buffer, at(out), *bytes);
    *bytes = static_cast<std::uint32_t>(wire.size());
    return static_cast<std::uint32_t>(wire.status().code());
}

uint32_t XC_CALL xc_load(XCtl* c, const void* message, uint32_t bytes, uint32_t care, uint32_t limit) {
    if (c->ask != 0) [[unlikely]] {
        return during_cpp(c, [&] { return xc_load(c, message, bytes, care, limit); });
    }
    clean_registers();
    const XErrc error = load(buffer_in(told(c)), XBytes(at(message), bytes), static_cast<Care>(care), limit);
    return error == XErrc::ok ? changed(c) : static_cast<std::uint32_t>(error);
}
uint32_t XC_CALL xc_prepare(XCtl* c, uint32_t bytes, uint32_t limit, void** memory) {
    if (c->ask != 0) [[unlikely]] {
        return during_cpp(c, [&] { return xc_prepare(c, bytes, limit, memory); });
    }
    Buffer& buffer = buffer_in(told(c));
    Core& core = core_of(c);
    Incoming incoming{Buffer(*buffer.table, limit)};
    *memory = nullptr;
    if (const XErrc error = prepare(incoming, buffer, bytes); error != XErrc::ok) {
        return static_cast<std::uint32_t>(error);
    }
    core.incoming = std::move(incoming);
    *memory = core.incoming.memory.data;
    return changed(c);
}
uint32_t XC_CALL xc_commit(XCtl* from, XCtl* to, uint32_t bytes, uint32_t care) {
    if (to->ask != 0) [[unlikely]] {
        return during_cpp(to, [&] { return xc_commit(from, to, bytes, care); });
    }
    clean_registers();
    const XErrc error = commit(core_of(from).incoming, buffer_in(told(to)), bytes, static_cast<Care>(care));
    return error == XErrc::ok ? changed(to) : static_cast<std::uint32_t>(error);
}

uint32_t XC_CALL xc_clear(XCtl* c) {
    if (c->ask != 0) [[unlikely]] {
        return during_cpp(c, [&] { return xc_clear(c); });
    }
    const XErrc error = clear(buffer_in(told(c)));
    return error == XErrc::ok ? changed(c) : static_cast<std::uint32_t>(error);
}
uint32_t XC_CALL xc_reserve(XCtl* c, uint32_t bytes) {
    if (c->ask != 0) [[unlikely]] {
        return during_cpp(c, [&] { return xc_reserve(c, bytes); });
    }
    const XErrc error = reserve(buffer_in(told(c)), bytes);
    return error == XErrc::ok ? changed(c) : static_cast<std::uint32_t>(error);
}
uint32_t XC_CALL xc_copy(XCtl* to, XCtl* from) {
    if (to->ask != 0) [[unlikely]] {
        return during_cpp(to, [&] { return xc_copy(to, from); });
    }
    clean_registers();
    const Buffer& source = buffer_in(read_of(from));
    const XErrc error = is_open_in_cpp(from) ? XErrc::busy : copy(buffer_in(told(to)), source);
    return error == XErrc::ok ? changed(to) : static_cast<std::uint32_t>(error);
}
void XC_CALL xc_set_limit(XCtl* c, uint32_t limit) {
    buffer_in(told(c)).limit = std::min(limit, MAX_USED);
    look_at_state(c);
}
uint32_t XC_CALL xc_size(XCtl* c) { return static_cast<std::uint32_t>(size_bytes(buffer_in(c))); }
uint64_t XC_CALL xc_memory(XCtl* c) {
    const Core& core = core_of(c);
    return memory_bytes(buffer_in(c)) + memory_bytes(core.incoming.memory) + core.packed_room;
}

// ---------------------------------------------------------------- deltas

struct XSender {
    XSender() noexcept = default;
    XSender(const XSender&) = delete;
    XSender& operator=(const XSender&) = delete;
    ~XSender() { std::free(memory); }

    DeltaSender sender;
    std::byte* memory = nullptr;   // the last frame
    std::size_t room = 0;
};

namespace {

// `write` makes a frame in the room it gets, or says how much it needs.
template <class Write>
XBUFFER_INLINE std::uint32_t frame_of(XSender& sender, XFrame* out, Write write) noexcept {
    xbuffer::XDeltaFrame frame = write(std::span(sender.memory, sender.room));
    if (frame.status().code() == XErrc::no_space) {
        std::free(sender.memory);
        sender.room = frame.size() + frame.size() / 2;
        sender.memory = static_cast<std::byte*>(std::malloc(sender.room));
        sender.room = sender.memory != nullptr ? sender.room : 0;
        frame = sender.memory != nullptr ? write(std::span(sender.memory, sender.room)) : xbuffer::XDeltaFrame(XErrc::no_memory, 0);
    }
    *out = {sender.memory, frame ? static_cast<std::uint32_t>(frame.size()) : 0, frame.whole(), frame.empty()};
    return static_cast<std::uint32_t>(frame.status().code());
}

}  // namespace

XSender* XC_CALL xc_new_sender(void) { return new (std::nothrow) XSender; }
void XC_CALL xc_free_sender(XSender* sender) { delete sender; }
uint32_t XC_CALL xc_next(XSender* sender, XCtl* c, XFrame* frame) {
    if (c->ask != 0) [[unlikely]] {
        return during_cpp(c, [&] { return xc_next(sender, c, frame); });
    }
    clean_registers();
    Buffer& buffer = buffer_in(told(c));
    const auto next = [&](std::span<std::byte> room) { return sender->sender.next(buffer, room); };
    if (c->sendable != 0) {
        return frame_of(*sender, frame, next);
    }
    const WatchLayout watch(c);
    return frame_of(*sender, frame, next);
}
uint32_t XC_CALL xc_whole(XSender* sender, XFrame* frame) {
    clean_registers();
    return frame_of(*sender, frame, [&](std::span<std::byte> room) { return sender->sender.whole(room); });
}
void XC_CALL xc_restart(XSender* sender) { sender->sender.restart(); }
uint32_t XC_CALL xc_apply(XCtl* c, XStream* stream, const void* frame, uint32_t bytes, uint32_t limit) {
    if (c->ask != 0) [[unlikely]] {
        return during_cpp(c, [&] { return xc_apply(c, stream, frame, bytes, limit); });
    }
    static_assert(sizeof(DeltaReceiver) == sizeof(XStream) && offsetof(DeltaReceiver, change) == offsetof(XStream, change) &&
                  offsetof(DeltaReceiver, next) == offsetof(XStream, next));
    clean_registers();
    Buffer& buffer = buffer_in(told(c));
    const std::uint64_t change = change_of(buffer);
    const XErrc error = reinterpret_cast<DeltaReceiver*>(stream)->apply(buffer, XBytes(at(frame), bytes), limit).code();
    if (error == XErrc::ok && change_of(buffer) != change) {
        changed(c);
    }
    return static_cast<std::uint32_t>(error);
}

// ---------------------------------------------------------------- the handshake

namespace {

struct Greetings {
    Greetings(const XMessage* const* messages, std::uint32_t count) : added(count) {
        for (std::uint32_t i = 0; i != count; ++i) {
            const Table& table = message_of(messages[i]);
            auto found = [&](std::uint64_t hash) { added[i].push_back(hash); };
            each_added_field(*table.message->type, {}, found);
            std::sort(added[i].begin(), added[i].end());
            all.push_back({table.message->name, table.fingerprint, added[i]});
        }
    }
    std::vector<std::vector<std::uint64_t>> added;
    std::vector<Greeting> all;
};

}  // namespace

uint32_t XC_CALL xc_hello(const XMessage* const* messages, uint32_t count, void* out, uint32_t* bytes) {
    const std::string hello = write_hello(Greetings(messages, count).all);
    const bool fits = hello.size() <= *bytes;
    if (fits) {
        std::memcpy(out, hello.data(), hello.size());
    }
    *bytes = static_cast<std::uint32_t>(hello.size());
    return static_cast<std::uint32_t>(fits ? XErrc::ok : XErrc::no_space);
}
uint32_t XC_CALL xc_check_hello(const XMessage* const* messages, uint32_t count, const void* hello, uint32_t bytes,
                                uint8_t* different) {
    std::vector<std::string_view> names;
    const Greetings greetings(messages, count);
    const XErrc result = read_hello(greetings.all, XBytes(at(hello), bytes), &names).code();
    for (std::uint32_t i = 0; i != count; ++i) {
        different[i] = std::find(names.begin(), names.end(), greetings.all[i].name) != names.end();
    }
    return static_cast<std::uint32_t>(result);
}

// ---------------------------------------------------------------- content

void* XC_CALL xc_add(XCtl* c, const XType* list, void* head) {
    const MadeType& element = made_of(*type_of(list).type.element);
    WatchElements watch(c, head_of(head), element.table);
    std::byte* const place = append(head_of(head), element);
    watch.moves_from(watch.size());
    return place;
}
void* XC_CALL xc_insert(XCtl* c, const XType* list, void* head, uint32_t index) {
    const MadeType& element = made_of(*type_of(list).type.element);
    WatchElements watch(c, head_of(head), element.table);
    std::byte* const place = insert(head_of(head), element, index);
    watch.moves_from(index);
    return place;
}
void XC_CALL xc_erase(XCtl* c, const XType* list, void* head, uint32_t index, uint32_t count) {
    const Table& element = elements_of(type_of(list));
    WatchElements watch(c, head_of(head), element);
    watch.removes(index, count);
    erase(head_of(head), element, index, count);
    watch.moves_from(index);
}
void XC_CALL xc_erase_marked(XCtl* c, const XType* list, void* head, const uint64_t* gone) {
    const Table& element = elements_of(type_of(list));
    WatchElements watch(c, head_of(head), element);
    std::uint32_t first = watch.size();
    for (std::uint32_t i = first; c->checks != 0 && i-- != 0;) {
        if ((gone[i / 64] >> i % 64 & 1) != 0) {
            watch.removes(i, 1);
            first = i;
        }
    }
    erase_marked(head_of(head), element, gone);
    watch.moves_from(first);
}
void XC_CALL xc_resize(XCtl* c, const XType* list, void* head, uint32_t count) {
    const MadeType& element = made_of(*type_of(list).type.element);
    WatchElements watch(c, head_of(head), element.table);
    const std::uint32_t kept = std::min(count, watch.size());
    watch.removes(kept, watch.size() - kept);
    resize(head_of(head), element, count);
    watch.moves_from(kept);
}
void XC_CALL xc_append(XCtl* c, const XType* list, void* head, const void* from, uint32_t count) {
    before_change(c);
    append_block(head_of(head), elements_of(type_of(list)), from, count);
}
void XC_CALL xc_assign(XCtl* c, const XType* list, void* head, const void* from, uint32_t count) {
    before_change(c);
    assign_block(head_of(head), elements_of(type_of(list)), from, count);
}

void* XC_CALL xc_insert_entry(XCtl* c, const XType* map, void* head, uint32_t index, const void* key, uint32_t length) {
    const MadeType& type = type_of(map);
    WatchElements watch(c, head_of(head), type.entries);
    std::byte* const place = insert_entry(head_of(head), type, index, {at(key), length});
    watch.moves_from(0);    // the rule, whether they have moved or not
    return place;
}
void XC_CALL xc_erase_entry(XCtl* c, const XType* map, void* head, uint32_t index) {
    const MadeType& type = type_of(map);
    const Table& entry = type.entries;
    WatchElements watch(c, head_of(head), entry);
    watch.ends_below(entry_at(head_of(head), entry, index), 1, entry);
    erase_entry(head_of(head), type, index);
    watch.moves_from(0);
}

void XC_CALL xc_reserve_elements(XCtl* c, const XType* container, void* head, uint32_t count) {
    const MadeType& type = type_of(container);
    WatchElements watch(c, head_of(head), elements_of(type));
    if (type.type.kind == Kind::map) {
        reserve_entries(head_of(head), type, count);
    } else {
        reserve_elements(head_of(head), elements_of(type), count);
    }
    watch.moves_from(watch.size());
}
void XC_CALL xc_clear_elements(XCtl* c, const XType* container, void* head) {
    const Table& element = elements_of(type_of(container));
    WatchElements watch(c, head_of(head), element);
    watch.removes(0, watch.size());
    clear(head_of(head), element);
    watch.moves_from(0);
}

void XC_CALL xc_set_text(XCtl* c, void* head, const void* text, uint32_t length) {
    before_change(c);
    set_string(head_of(head), {static_cast<const char*>(text), length});
}
void XC_CALL xc_clear_text(XCtl* c, void* head) {
    before_change(c);
    clear_string(head_of(head));
}
void XC_CALL xc_append_text(XCtl* c, void* head, const void* text, uint32_t length) {
    before_change(c);
    append_string(head_of(head), {static_cast<const char*>(text), length});
}

void* XC_CALL xc_emplace(XCtl* c, const XType* optional, void* place) {
    const MadeType& value = made_of(*type_of(optional).type.element);
    Watch watch(c);
    watch.ends_below(at(place), 1, value.table);
    return emplace(at(place), value);
}
void XC_CALL xc_reset(XCtl* c, const XType* optional, void* place) {
    const MadeType& value = made_of(*type_of(optional).type.element);
    Watch watch(c);
    watch.ends_below(at(place), 1, value.table);
    // The value starts where its XOptional starts, and maybe a record around both: views of that place stay.
    watch.ends(at(place) + 1, value.type.size - 1);
    reset(at(place), value);
}

void XC_CALL xc_copy_value(XCtl* c, const XType* type, void* to, const void* from) {
    Watch watch(c);
    watch.ends_below(at(to), 1, type_of(type).table);
    assign(at(to), at(from), type_of(type).type);
}
void XC_CALL xc_clean(const XType* type, void* values, uint32_t count) {
    clean_values(at(values), count, type_of(type).table);
}

uint32_t XC_CALL xc_ended(XCtl* c, const void* place, uint32_t version) {
    const Core& core = core_of(c);
    if (c->writing == 0 || version < core.first) {
        return 2;
    }
    for (auto ended = core.ended.rbegin(); ended != core.ended.rend() && ended->version >= version; ++ended) {
        if (address_of(place) - ended->start < ended->end - ended->start) {
            return 1;
        }
    }
    return 0;
}
