// The native library of the C# version. It has no knowledge of its own: xbuffer/content.hpp, message.hpp and ext/untyped.hpp do
// the work, and this file gives them a C interface.
#include "xbuffer_core.h"

#include <xbuffer/content.hpp>
#include <xbuffer/debug.hpp>
#include <xbuffer/entries.hpp>
#include <xbuffer/ext/changes.hpp>
#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/handshake.hpp>
#include <xbuffer/ext/share.hpp>
#include <xbuffer/ext/transact.hpp>
#include <xbuffer/ext/untyped.hpp>
#include <xbuffer/message.hpp>
#include <xbuffer/search.hpp>
#include <xbuffer/version.hpp>
#include <xbuffer/xbuffer.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

// ---------------------------------------------------------------- from C and back

std::byte* at(void* place) noexcept { return static_cast<std::byte*>(place); }
const std::byte* at(const void* place) noexcept { return static_cast<const std::byte*>(place); }
std::uint32_t code_of(XErrc error) noexcept { return static_cast<std::uint32_t>(error); }

const MadeType& type_of(const XType* type) noexcept { return *reinterpret_cast<const MadeType*>(type); }
const XType* handle_of(const MadeType& type) noexcept { return reinterpret_cast<const XType*>(&type); }
const Type* described_by(const XType* type) noexcept { return type != nullptr ? &type_of(type).type : nullptr; }
const Table& message_of(const XMessage* message) noexcept { return *reinterpret_cast<const Table*>(message); }

SharedSpace& shared_of(XCtl* c) noexcept { return *reinterpret_cast<SharedSpace*>(c); }
Space& space_of(XCtl* c) noexcept { return shared_of(c).space; }
// For calls that change content.
Space& changing(XCtl* c) noexcept {
    clean_registers();
    return space_of(c);
}
Handle& container_at(void* handle) noexcept { return *static_cast<Handle*>(handle); }
const Handle& container_at(const void* handle) noexcept { return *static_cast<const Handle*>(handle); }

static_assert(offsetof(XCtl, first) == offsetof(Space, windows) + offsetof(Windows, first));
static_assert(offsetof(XCtl, last) == offsetof(Space, windows) + offsetof(Windows, last));
static_assert(offsetof(XCtl, first_bytes) == offsetof(Space, windows) + offsetof(Windows, first_bytes));
static_assert(offsetof(XCtl, last_from) == offsetof(Space, windows) + offsetof(Windows, last_from));
static_assert(offsetof(XCtl, last_bytes) == offsetof(Space, windows) + offsetof(Windows, last_bytes));
static_assert(offsetof(XCtl, room_first) == offsetof(Space, windows) + offsetof(Windows, room_first));
static_assert(offsetof(XCtl, room_last) == offsetof(Space, room_last) && offsetof(XCtl, stamp) == offsetof(Space, stamp));
static_assert(offsetof(XCtl, current) == offsetof(Space, current) && offsetof(XCtl, enter) == offsetof(Space, enter));
static_assert(offsetof(XCtl, version) == offsetof(Space, version));
static_assert(static_cast<std::uint32_t>(EMPTY_BUFFER) == XC_EMPTY && static_cast<std::uint32_t>(UNTOUCHED) == XC_UNTOUCHED);
static_assert(static_cast<std::uint32_t>(HELD) == XC_HELD && static_cast<std::uint32_t>(GONE) == XC_GONE);

const Field* copy_of(const XField* fields, std::uint32_t count) noexcept {
    Field* const result = take_constants<Field>(count);
    for (std::uint32_t i = 0; i != count; ++i) {
        char* const name = take_constants<char>(fields[i].name_length + std::size_t{1});
        std::memcpy(name, fields[i].name, fields[i].name_length);
        new (result + i) Field{{name, fields[i].name_length}, fields[i].offset, described_by(fields[i].type)};
    }
    return result;
}

// ---------------------------------------------------------------- checks

// Knows which places have ended by rule 2 since the last call of rule 1, whichever side ended them. A view has the number that
// was the current one when it was taken; each place that ends gets this number too and makes the next one current. The numbers
// count down from the highest one, and the stamps, which views of the root have, count up from 1: so the two do not meet.
struct Checks : Watcher {
    explicit Checks(const Watches& functions) noexcept : Watcher{&functions} {}
    std::uint32_t users = 1;

    // The result of xc_look().
    std::uint32_t look(const Space& space, const void* place, std::uint32_t view, std::uint32_t& why) noexcept {
        const std::lock_guard<std::mutex> lock(mLock);   // several threads can read
        start_again_if_all_ended(space);
        if (view == static_cast<std::uint32_t>(space.current)) {
            return mNumber;
        }
        if (view < mNumber || view > mFirst) {
            why = XC_ENDED;
            return 0;
        }
        for (auto ended = mEnded.rbegin(); ended != mEnded.rend() && ended->number <= view; ++ended) {
            if (address_of(place) - ended->start < ended->bytes) {
                why = XC_ELEMENT_ENDED;
                return 0;
            }
        }
        return mNumber;
    }
    // Before a change of the content, so by one thread.
    void ends(const Space& space, const std::byte* place, std::uint32_t bytes) noexcept {
        const std::lock_guard<std::mutex> lock(mLock);
        start_again_if_all_ended(space);
        if (bytes != 0) {
            mEnded.push_back({address_of(place), bytes, mNumber});
            --mNumber;
        }
    }

private:
    struct Ended {
        std::uintptr_t start;
        std::uint32_t bytes;
        std::uint32_t number;
    };
    void start_again_if_all_ended(const Space& space) noexcept {
        if (mStamp != space.current) {
            mStamp = space.current;
            mFirst = --mNumber;
            mEnded.clear();
        }
    }

    std::mutex mLock;
    Stamp mStamp{0};
    std::uint32_t mFirst = 0;
    std::uint32_t mNumber = 0;   // the current one
    std::vector<Ended> mEnded;
};

constexpr Watches CHECKS{
    [](Watcher&, Space&, std::byte*, std::uint32_t) noexcept {},
    [](Watcher& self, Space& space, std::byte* place, std::uint32_t bytes) noexcept {
        static_cast<Checks&>(self).ends(space, place, bytes);
    },
    [](Watcher&, Space&, std::uint32_t, std::uint32_t) noexcept {},
    [](Watcher&, Space&, std::uint32_t, std::uint32_t) noexcept { return false; },
};

Checks* checks_of(XCtl* c) noexcept { return static_cast<Checks*>(shared_of(c).checks); }

}  // namespace

// ---------------------------------------------------------------- transactions

struct XSender {
    XSender() noexcept = default;
    XSender(const XSender&) = delete;
    XSender& operator=(const XSender&) = delete;
    ~XSender() { std::free(memory); }

    DeltaSender sender;
    std::byte* memory = nullptr;   // the last frame
    std::size_t room = 0;
    std::uint32_t transactions = 0;   // that are open
};

namespace {

// A transaction of C#. What a view gives out can be written to afterwards, so it is saved first: the lines of 64 bytes that it
// lies in, each of them once, however often a program looks there. The functions that change containers save by themselves.
class OpenTransaction {
public:
    OpenTransaction(SharedSpace& shared, XSender* sender) noexcept
        : mShared(shared),
          mSender(sender),
          mChange(sender != nullptr ? sender->sender.expect_change(shared.space) : 0),
          mTransaction(shared.space),
          mEnd(shared.space.end) {
        if (is_open()) {
            shared.transaction = this;
            if (sender != nullptr) {
                ++sender->transactions;
            }
            const std::size_t words = mEnd / (LINE * 64) + std::size_t{1};
            mSeen = words <= std::size(mFirst) ? mFirst : static_cast<std::uint64_t*>(std::calloc(words, sizeof(std::uint64_t)));
        }
    }
    OpenTransaction(const OpenTransaction&) = delete;
    OpenTransaction& operator=(const OpenTransaction&) = delete;
    ~OpenTransaction() {
        if (mSeen != mFirst) {
            std::free(mSeen);
        }
    }

    bool is_open() const noexcept { return mTransaction.root() != nullptr; }
    XErrc end(bool keep) noexcept {
        if (is_open()) {
            mShared.transaction = nullptr;
            if (mSender != nullptr) {
                --mSender->transactions;
            }
        }
        if (!keep) {
            return mTransaction.refuse().code();
        }
        return mTransaction.commit(mSender != nullptr ? mSender->sender.changed(mChange) : nullptr).code();
    }

    // With checks each access has to be seen.
    XSaved saved() const noexcept { return {mShared.checks == nullptr && XBUFFER_POISON == 0 ? mSeen : nullptr, mEnd}; }
    void gives_out(std::byte* place, std::uint32_t bytes) {
        Space& space = mShared.space;
        const std::uintptr_t offset = address_of(place) - address_of(space.windows.first);
        if (offset >= mEnd || bytes == 0) {
            return;   // it is new
        }
        // With AddressSanitizer the rest of a line can be a dead block, which nobody may read. Without memory for the bits
        // everything is saved each time.
        if (XBUFFER_POISON || mSeen == nullptr) {
            return will_write(space, place, bytes);
        }
        const std::uint32_t last = static_cast<std::uint32_t>(std::min<std::uint64_t>(offset + bytes, mEnd) - 1) / LINE;
        for (std::uint32_t line = static_cast<std::uint32_t>(offset) / LINE; line <= last; ++line) {
            const std::uint32_t first = line;
            while (line <= last && !is_seen(line)) {
                mSeen[line / 64] |= std::uint64_t{1} << line % 64;
                ++line;
            }
            if (line != first) {
                will_write(space, space.windows.first + std::size_t{first} * LINE, std::min(line * LINE, mEnd) - first * LINE);
            }
        }
    }

private:
    static constexpr std::uint32_t LINE = 64;
    bool is_seen(std::uint32_t line) const noexcept { return (mSeen[line / 64] >> line % 64 & 1) != 0; }

    SharedSpace& mShared;
    XSender* mSender;
    std::uint64_t mChange;       // before the transaction
    Transaction mTransaction;
    std::uint32_t mEnd;          // of the message before it. It does not move meanwhile
    std::uint64_t* mSeen = nullptr;   // a bit for each line
    std::uint64_t mFirst[32]{};       // for messages of up to 128 KB
};
OpenTransaction* transaction_of(XCtl* c) noexcept { return static_cast<OpenTransaction*>(shared_of(c).transaction); }
// The memory comes from another language, which may align it less.
OpenTransaction* transaction_at(void* memory) noexcept {
    static_assert(sizeof(OpenTransaction) + alignof(OpenTransaction) <= XC_TRANSACTION);
    std::byte* const place = at(memory);
    return reinterpret_cast<OpenTransaction*>(place + (-address_of(place) & (alignof(OpenTransaction) - 1)));
}

// ---------------------------------------------------------------- receiving

XErrc take_as_it_is(XBytes, std::size_t) noexcept { return XErrc::ok; }   // it has been looked at

XErrc inspect(const Space& target, XBytes message, std::uint32_t untrusted, std::uint32_t limit) noexcept {
    if ((target.careful & IS_HELD) != 0) {
        return XErrc::busy;
    }
    if (const XErrc error = inspect_header(message, *target.table, limit); error != XErrc::ok) {
        return error;
    }
    return untrusted != 0 ? inspect_content(message, *target.table) : XErrc::ok;
}

}  // namespace

// ---------------------------------------------------------------- types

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
const XMessage* XC_CALL xc_message(const char* name, uint32_t length, const XType* root, uint32_t to_players,
                                   uint64_t* fingerprint) {
    char* const copy = take_constants<char>(length + std::size_t{1});
    std::memcpy(copy, name, length);
    const Table* const table = &make_message({{copy, length}, described_by(root), to_players != 0});
    *fingerprint = table->fingerprint;
    return reinterpret_cast<const XMessage*>(table);
}
void XC_CALL xc_shape(const XType* map, XShape* shape) {
    const MapShape& entries = type_of(map).contents.map;
    *shape = {entries.key, entries.value, std::uint32_t{entries.stays}};
}

// ---------------------------------------------------------------- a buffer

XCtl* XC_CALL xc_new(const XMessage* message, uint32_t limit) { return reinterpret_cast<XCtl*>(new_shared(message_of(message), limit)); }
uint32_t XC_CALL xc_free(XCtl* c) {
    if ((space_of(c).careful & IS_HELD) != 0) {
        return code_of(XErrc::busy);
    }
    give_back(shared_of(c));
    return code_of(XErrc::ok);
}
uint32_t XC_CALL xc_attach(void* address, const XMessage* message) {
    XCtl* const c = static_cast<XCtl*>(address);
    if (c->version != SHARED_VERSION) {
        return XC_OTHER_LIBRARY;
    }
    if (c->enter == XC_GONE || space_of(c).table->fingerprint != message_of(message).fingerprint) {
        return code_of(XErrc::wrong_type);
    }
    shared_of(c).users.fetch_add(1, std::memory_order_relaxed);
    return code_of(XErrc::ok);
}
void XC_CALL xc_detach(XCtl* c) { leave(shared_of(c)); }

uint32_t XC_CALL xc_start_checks(XCtl* c) {
    if (Checks* const checks = checks_of(c)) {
        ++checks->users;
        return code_of(XErrc::ok);
    }
    Checks* const checks = new (std::nothrow) Checks(CHECKS);
    if (checks == nullptr) {
        return code_of(XErrc::no_memory);
    }
    shared_of(c).checks = checks;
    Space& space = space_of(c);
    if (space.ledger == nullptr) {   // it finds what a `ref` writes after its end, and stays with the buffer
        start_ledger(space);
    }
    if (space.watchers == nullptr) {
        watch(space, *checks);
    } else {   // a transaction is open and has to be the one that came last
        Watcher* first = space.watchers;
        while (first->before != nullptr) {
            first = first->before;
        }
        first->before = checks;
    }
    return code_of(XErrc::ok);
}
void XC_CALL xc_stop_checks(XCtl* c) {
    Checks* const checks = checks_of(c);
    if (--checks->users != 0) {
        return;
    }
    Space& space = space_of(c);
    if (space.watchers == checks) {
        stop_watching(space, *checks);
    } else {   // below a transaction, or the owner has given the message back and nobody watches it
        for (Watcher* watcher = space.watchers; watcher != nullptr; watcher = watcher->before) {
            if (watcher->before == checks) {
                watcher->before = checks->before;
                break;
            }
        }
    }
    shared_of(c).checks = nullptr;
    delete checks;
}

uint32_t XC_CALL xc_take_memory(XCtl* c) {
    Space& space = space_of(c);
    if (!has_memory(space) && !take_first_memory(space)) {
        return code_of(XErrc::no_memory);
    }
    if (enter_of(space) == EMPTY_BUFFER) {
        set_enter(space, FREE_TO_CHANGE);
    }
    return code_of(XErrc::ok);
}
void* XC_CALL xc_at(XCtl* c, uint32_t offset) { return at(space_of(c).windows, offset); }

uint32_t XC_CALL xc_look(XCtl* c, const void* place, uint32_t bytes, uint32_t number, uint32_t* why) {
    Space& space = space_of(c);
    std::uint32_t result = number;
    if (Checks* const checks = checks_of(c)) {
        result = checks->look(space, place, number, *why);
    } else if (number != static_cast<std::uint32_t>(space.current)) {
        *why = XC_ENDED;
        result = 0;
    }
    if (result == 0) {
        return 0;
    }
    std::byte* const asked = const_cast<std::byte*>(at(place));
    if (OpenTransaction* const transaction = transaction_of(c)) {
        transaction->gives_out(asked, bytes);
    } else {   // nobody watches but the checks, or C++ has opened a transaction
        will_write(space, asked, bytes);
    }
    return result;
}

// ---------------------------------------------------------------- the message as a whole

uint32_t XC_CALL xc_borrow(XCtl* c, const void** start, uint32_t* bytes) {
    const XWire wire = borrow(changing(c));
    *start = wire.data();
    *bytes = static_cast<std::uint32_t>(wire.size());
    return code_of(wire.status().code());
}
uint32_t XC_CALL xc_tidy(XCtl* c) { return code_of(tidy(changing(c), For::program)); }
uint32_t XC_CALL xc_pack_into(XCtl* c, void* out, uint32_t* bytes) {
    const XWire wire = pack_into(changing(c), at(out), *bytes);
    *bytes = static_cast<std::uint32_t>(wire.size());
    return code_of(wire.status().code());
}

uint32_t XC_CALL xc_load(XCtl* c, const void* message, uint32_t bytes, uint32_t untrusted, uint32_t limit) {
    Space& space = changing(c);
    const XBytes all(at(message), bytes);
    if (const XErrc error = inspect(space, all, untrusted, limit); error != XErrc::ok) {
        return code_of(error);
    }
    return code_of(load(space, all, limit, &take_as_it_is));
}
uint32_t XC_CALL xc_prepare(XCtl* incoming, XCtl* reuse, uint32_t bytes, uint32_t limit, void** memory) {
    if (bytes > limit) {
        return code_of(XErrc::over_limit);
    }
    const XErrc error = prepare(space_of(incoming), space_of(reuse), bytes);
    *memory = error == XErrc::ok ? space_of(incoming).windows.first : nullptr;
    return code_of(error);
}
uint32_t XC_CALL xc_commit(XCtl* incoming, XCtl* to, uint32_t bytes, uint32_t untrusted, uint32_t limit) {
    Space& memory = changing(incoming);
    if (bytes > memory.room) {
        return code_of(XErrc::damaged);
    }
    if (const XErrc error = inspect(space_of(to), {memory.windows.first, bytes}, untrusted, limit); error != XErrc::ok) {
        return code_of(error);
    }
    return code_of(commit(memory, space_of(to), bytes, limit, &take_as_it_is));
}

uint32_t XC_CALL xc_clear(XCtl* c) { return code_of(clear(changing(c))); }
uint32_t XC_CALL xc_reserve(XCtl* c, uint32_t bytes) { return code_of(reserve(changing(c), bytes)); }
uint32_t XC_CALL xc_copy(XCtl* to, XCtl* from) { return code_of(copy_message(changing(to), space_of(from))); }
void XC_CALL xc_set_limit(XCtl* c, uint32_t limit) { space_of(c).limit = std::min(limit, MAX_USED); }
uint32_t XC_CALL xc_size(XCtl* c) { return space_of(c).end; }
uint32_t XC_CALL xc_memory(XCtl* c) { return space_of(c).room; }

// ---------------------------------------------------------------- transactions and deltas

uint32_t XC_CALL xc_begin_transaction(XCtl* c, XSender* sender, void* memory, XSaved* saved) {
    clean_registers();
    OpenTransaction* const made = new (transaction_at(memory)) OpenTransaction(shared_of(c), sender);
    if (made->is_open()) {
        *saved = made->saved();
        return code_of(XErrc::ok);
    }
    const XErrc why = made->end(true);
    made->~OpenTransaction();
    return code_of(why);
}
uint32_t XC_CALL xc_end_transaction(void* memory, uint32_t keep) {
    clean_registers();
    OpenTransaction* const made = transaction_at(memory);
    const XErrc result = made->end(keep != 0);
    made->~OpenTransaction();
    return code_of(result);
}

namespace {

// `write` makes a frame in the room that it gets, or says how much it needs.
template <class Write>
std::uint32_t frame_of(XSender& sender, XFrame* out, Write write) noexcept {
    xbuffer::XDeltaFrame frame = write(std::span(sender.memory, sender.room));
    if (frame.status().code() == XErrc::no_space) {
        const std::size_t room = frame.size() + frame.size() / 2;
        std::free(sender.memory);
        sender.memory = static_cast<std::byte*>(std::malloc(room));
        sender.room = sender.memory != nullptr ? room : 0;
        frame = sender.memory != nullptr ? write(std::span(sender.memory, sender.room)) : xbuffer::XDeltaFrame(XErrc::no_memory, 0);
    }
    *out = {reinterpret_cast<const std::uint8_t*>(sender.memory), static_cast<std::uint32_t>(frame.size()), frame.whole(), frame.empty()};
    return code_of(frame.status().code());
}

}  // namespace

XSender* XC_CALL xc_new_sender(void) { return new (std::nothrow) XSender; }
uint32_t XC_CALL xc_free_sender(XSender* sender) {
    if (sender != nullptr && sender->transactions != 0) {
        return code_of(XErrc::busy);
    }
    delete sender;
    return code_of(XErrc::ok);
}
uint32_t XC_CALL xc_next(XSender* sender, XCtl* c, XFrame* frame) {
    Space& space = changing(c);
    return frame_of(*sender, frame, [&](std::span<std::byte> room) { return sender->sender.next(space, room); });
}
uint32_t XC_CALL xc_whole(XSender* sender, XFrame* frame) {
    clean_registers();
    return frame_of(*sender, frame, [&](std::span<std::byte> room) { return sender->sender.whole(room); });
}
void XC_CALL xc_restart(XSender* sender) { sender->sender.restart(); }

static_assert(std::is_standard_layout_v<DeltaReceiver> && sizeof(DeltaReceiver) == sizeof(XStream));
static_assert(offsetof(DeltaReceiver, stream) == offsetof(XStream, id) && offsetof(DeltaReceiver, base) == offsetof(XStream, base));
static_assert(offsetof(DeltaReceiver, hash) == offsetof(XStream, hash) && offsetof(DeltaReceiver, next) == offsetof(XStream, next));
static_assert(offsetof(DeltaReceiver, used) == offsetof(XStream, used));
uint32_t XC_CALL xc_apply(XCtl* c, XStream* stream, const void* frame, uint32_t bytes, uint32_t limit, uint32_t checks) {
    DeltaReceiver& receiver = *reinterpret_cast<DeltaReceiver*>(stream);
    return code_of(receiver.apply(changing(c), XBytes(at(frame), bytes), limit, checks != 0).code());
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
    return code_of(fits ? XErrc::ok : XErrc::no_space);
}
uint32_t XC_CALL xc_check_hello(const XMessage* const* messages, uint32_t count, const void* hello, uint32_t bytes,
                                uint8_t* different) {
    std::vector<std::string_view> names;
    const Greetings greetings(messages, count);
    const XErrc result = read_hello(greetings.all, {at(hello), bytes}, &names).code();
    for (std::uint32_t i = 0; i != count; ++i) {
        different[i] = std::find(names.begin(), names.end(), greetings.all[i].name) != names.end();
    }
    return code_of(result);
}

// ---------------------------------------------------------------- content

void* XC_CALL xc_push(XCtl* c, const XType* list, void* handle, const void* from) {
    Handle& container = container_at(handle);
    return insert(changing(c), container, type_of(list).contents, container.size, 1, from);
}
void* XC_CALL xc_insert(XCtl* c, const XType* list, void* handle, uint32_t index, uint32_t count, const void* from) {
    return insert(changing(c), container_at(handle), type_of(list).contents, index, count, from);
}
void XC_CALL xc_insert_text(XCtl* c, void* handle, uint32_t index, const void* text, uint32_t length) {
    insert_text(changing(c), container_at(handle), index, {static_cast<const char*>(text), length});
}
void XC_CALL xc_assign(XCtl* c, const XType* list, void* handle, const void* from, uint32_t count) {
    assign(changing(c), container_at(handle), type_of(list).contents, from, count);
}
void XC_CALL xc_erase(XCtl* c, const XType* list, void* handle, uint32_t index, uint32_t count) {
    erase(changing(c), container_at(handle), type_of(list).contents, index, count);
}
void XC_CALL xc_erase_marked(XCtl* c, const XType* list, void* handle, const uint64_t* gone) {
    erase_marked(changing(c), container_at(handle), type_of(list).contents, gone);
}
void XC_CALL xc_resize(XCtl* c, const XType* list, void* handle, uint32_t count) {
    resize(changing(c), container_at(handle), type_of(list).contents, count);
}

void* XC_CALL xc_find(XCtl* c, const XType* map, const void* handle, const void* key, uint32_t length, uint32_t* index) {
    const Windows& windows = changing(c).windows;
    const Contents& contents = type_of(map).contents;
    const Found place = find_key(windows, container_at(handle), contents, {at(key), length});
    *index = place.index;
    return place.found ? value_at(windows, container_at(handle), contents, place.index) : nullptr;
}
void* XC_CALL xc_value(XCtl* c, const XType* map, const void* handle, uint32_t index) {
    return value_at(space_of(c).windows, container_at(handle), type_of(map).contents, index);
}
void* XC_CALL xc_insert_entry(XCtl* c, const XType* map, void* handle, uint32_t index, const void* key, uint32_t length) {
    const Contents& contents = type_of(map).contents;
    std::byte* const value = insert_entry(changing(c), container_at(handle), contents, index, {at(key), length});
    write_new(value, 1, *contents.value);
    return value;
}
void XC_CALL xc_erase_entry(XCtl* c, const XType* map, void* handle, uint32_t index) {
    erase_entry(changing(c), container_at(handle), type_of(map).contents, index);
}

void XC_CALL xc_reserve_elements(XCtl* c, const XType* container, void* handle, uint32_t count) {
    reserve(changing(c), container_at(handle), type_of(container).contents, count);
}
void XC_CALL xc_clear_elements(XCtl* c, const XType* container, void* handle) {
    clear(changing(c), container_at(handle), type_of(container).contents);
}

void XC_CALL xc_set_text(XCtl* c, void* handle, const void* text, uint32_t length) {
    set_text(changing(c), container_at(handle), {static_cast<const char*>(text), length});
}
void XC_CALL xc_append_text(XCtl* c, void* handle, const void* text, uint32_t length) {
    append_text(changing(c), container_at(handle), {static_cast<const char*>(text), length});
}

void* XC_CALL xc_emplace(XCtl* c, const XType* optional, void* place) {
    return emplace(changing(c), at(place), made_of(*type_of(optional).type.element).table);
}
void XC_CALL xc_reset(XCtl* c, const XType* optional, void* place) {
    reset(changing(c), at(place), made_of(*type_of(optional).type.element).table);
}

void XC_CALL xc_copy_value(XCtl* c, const XType* type, void* to, XCtl* source, const void* from) {
    copy(changing(c), at(to), space_of(source).windows, at(from), type_of(type).table);
}
